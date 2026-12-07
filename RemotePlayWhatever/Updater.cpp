#include <wx/defs.h>
#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#include <bcrypt.h>
#endif
#include <wx/config.h>
#include <wx/dir.h>
#include <wx/ffile.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/msgdlg.h>
#include <wx/stdpaths.h>
#include <wx/tokenzr.h>
#include <wx/utils.h>
#include <wx/wfstream.h>
#include <wx/zipstrm.h>
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "BuildInfo.h"
#include "Updater.h"

namespace
{
const char* const kInfoFile = "update.txt";
const char* const kProgramName = "RemotePlayWhatever.exe";
// The first check runs a second after the app starts (just after the window
// appears; the request doesn't hold anything up), then every 6 hours.
const int kFirstCheckMs = 1000;
const int kCheckEveryMs = 6 * 60 * 60 * 1000;

wxString Repo()
{
    return wxString::FromUTF8(RPW_UPDATE_REPO);
}

wxString Join(const wxString& dir, const wxString& name)
{
    return dir + wxFILE_SEP_PATH + name;
}

wxString ExePath()
{
    return wxStandardPaths::Get().GetExecutablePath();
}

wxString AppDir()
{
    return wxFileName(ExePath()).GetPath();
}

// Where a downloaded package is unpacked, next to the program so the files
// can be moved into place (a move can't cross drives).
wxString StagingDir()
{
    return Join(AppDir(), "update-staging");
}

wxString PackagePath()
{
    return Join(wxFileName::GetTempDir(), "RemotePlayWhatever-update.zip");
}

// update.txt of the newest release. RPW_UPDATE_INFO_URL can point at another
// release of the same repository instead, to test a branch's test build.
wxString InfoUrl()
{
    const wxString releases = "https://github.com/" + Repo() + "/releases/";
    wxString custom;
    if (wxGetEnv("RPW_UPDATE_INFO_URL", &custom) && custom.StartsWith(releases) && !custom.Contains(".."))
    {
        return custom;
    }
    return releases + "latest/download/" + kInfoFile;
}

// A plain file name (no folders), as in our releases and packages.
bool IsSafeName(const wxString& name)
{
    if (name.empty() || name.length() > 100 || name[0] == '.')
    {
        return false;
    }
    for (wxString::const_iterator it = name.begin(); it != name.end(); ++it)
    {
        wxUniChar c = *it;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '_' || c == '-';
        if (!ok)
        {
            return false;
        }
    }
    return true;
}

bool IsSha256(const wxString& text)
{
    if (text.length() != 64)
    {
        return false;
    }
    for (wxString::const_iterator it = text.begin(); it != text.end(); ++it)
    {
        wxUniChar c = *it;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
        {
            return false;
        }
    }
    return true;
}

void RemoveTree(const wxString& dir)
{
    wxLogNull quiet;
    if (wxDirExists(dir))
    {
        wxFileName::Rmdir(dir, wxPATH_RMDIR_RECURSIVE);
    }
}

#if RPW_HAS_UPDATER
const char* const kBrokenInstall =
    "The update failed part-way, and Windows wouldn't let all of Remote Play Whatever's old files be put back, "
    "so it may not start next time. Download it again from the releases page.";

bool MoveWithRetry(const wxString& from, const wxString& to, int attempts = 10)
{
    // A virus scanner may be looking at a file that was just written.
    for (int attempt = 0; attempt < attempts; ++attempt)
    {
        if (::MoveFileExW(from.wc_str(), to.wc_str(), MOVEFILE_REPLACE_EXISTING))
        {
            return true;
        }
        ::Sleep(200);
    }
    return false;
}

// Put target.old back as target. This one matters most, so it tries for
// longer and falls back to copying.
bool RestoreOld(const wxString& target)
{
    const wxString old = target + ".old";
    return MoveWithRetry(old, target, 50) || ::CopyFileW(old.wc_str(), target.wc_str(), FALSE);
}

// An update whose new version hasn't started properly yet, written next to
// the program as update-pending.txt: the builds, which files it replaced
// (and whether there was an old one, now X.old), and whether a start of the
// new version has tried to get going.
struct PendingUpdate
{
    PendingUpdate() : from(0), to(0), tried(false) {}

    long from;
    long to;
    bool tried;
    std::vector<std::pair<wxString, bool>> files;
};

wxString PendingPath()
{
    return Join(AppDir(), "update-pending.txt");
}

// A file name in the program's folder, nothing more (the program may have
// been renamed, so any name without a folder in it).
bool IsPlainFileName(const wxString& name)
{
    return !name.empty() && name != "." && name != ".." && name.find_first_of("/\\:") == wxString::npos;
}

bool ReadPending(PendingUpdate& pending)
{
    wxLogNull quiet;
    wxFFile file(PendingPath(), "rb");
    wxString text;
    if (!file.IsOpened() || !file.ReadAll(&text, wxConvUTF8))
    {
        return false;
    }
    wxStringTokenizer lines(text, "\r\n", wxTOKEN_STRTOK);
    while (lines.HasMoreTokens())
    {
        const wxString line = lines.GetNextToken();
        const wxString key = line.BeforeFirst('=');
        const wxString value = line.AfterFirst('=');
        if (key == "from")
        {
            value.ToLong(&pending.from);
        }
        else if (key == "to")
        {
            value.ToLong(&pending.to);
        }
        else if (key == "tried")
        {
            pending.tried = value == "1";
        }
        else if (key == "file" && value.length() > 2 && value[1] == '|' && IsPlainFileName(value.Mid(2)))
        {
            pending.files.push_back(std::make_pair(value.Mid(2), value[0] == '1'));
        }
    }
    return !pending.files.empty();
}

bool WritePending(const PendingUpdate& pending)
{
    wxLogNull quiet;
    wxString text = wxString::Format("from=%ld\nto=%ld\n", pending.from, pending.to);
    for (size_t i = 0; i < pending.files.size(); ++i)
    {
        text += wxString::Format("file=%c|", pending.files[i].second ? '1' : '0') + pending.files[i].first + "\n";
    }
    if (pending.tried)
    {
        text += "tried=1\n";
    }
    wxFFile file(PendingPath(), "wb");
    return file.IsOpened() && file.Write(text, wxConvUTF8) && file.Close();
}

// The files a release puts next to the program: the program itself (whatever
// it's called now), its DLLs and version.json. Only those ever get an X.old (an
// update replaced X) or an X.bad (a rollback put a new X aside), so files of
// the user's that happen to end that way are never touched: the package has no
// folder of its own, so the app may well sit in Downloads or on the desktop.
bool IsReleaseFile(const wxString& name)
{
    static const char* const kDllPrefixes[] = { "wx", "opensteamapi", "msvcp140", "vcruntime140", "concrt140",
                                                "vccorlib140" };
    const wxString lower = name.Lower();
    if (lower == wxString(kProgramName).Lower() || lower == wxFileName(ExePath()).GetFullName().Lower() ||
        lower == "version.json")
    {
        return true;
    }
    if (!lower.EndsWith(".dll"))
    {
        return false;
    }
    for (size_t i = 0; i < sizeof(kDllPrefixes) / sizeof(kDllPrefixes[0]); ++i)
    {
        if (lower.StartsWith(kDllPrefixes[i]))
        {
            return true;
        }
    }
    return false;
}

// X.old next to X (what an update renamed), and X.bad (what a rollback put
// aside), for the program's own files (IsReleaseFile); the program they belong
// to isn't running any more.
void RemoveReplacedFiles(bool olds, bool bads)
{
    wxLogNull quiet;
    const wxString dir = AppDir();
    if (!wxDirExists(dir))
    {
        return;
    }
    wxArrayString files;
    if (olds)
    {
        wxDir::GetAllFiles(dir, &files, "*.old", wxDIR_FILES);
    }
    if (bads)
    {
        wxDir::GetAllFiles(dir, &files, "*.bad", wxDIR_FILES);
    }
    for (size_t i = 0; i < files.size(); ++i)
    {
        const wxString target = files[i].Left(files[i].length() - 4);
        if (IsReleaseFile(wxFileName(target).GetFullName()) && wxFileExists(target))
        {
            ::DeleteFileW(files[i].wc_str());
        }
    }
}

bool Sha256File(const wxString& path, wxString& hex)
{
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
    if (BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
        BCRYPT_SUCCESS(::BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0)))
    {
        wxFFile file(path, "rb");
        if (file.IsOpened())
        {
            std::vector<unsigned char> buffer(64 * 1024);
            ok = true;
            for (;;)
            {
                size_t got = file.Read(buffer.data(), buffer.size());
                if (got == 0)
                {
                    break;
                }
                if (!BCRYPT_SUCCESS(::BCryptHashData(hash, buffer.data(), (ULONG)got, 0)))
                {
                    ok = false;
                    break;
                }
            }
            unsigned char digest[32];
            if (ok && !file.Error() && BCRYPT_SUCCESS(::BCryptFinishHash(hash, digest, sizeof(digest), 0)))
            {
                hex.clear();
                for (size_t i = 0; i < sizeof(digest); ++i)
                {
                    hex += wxString::Format("%02x", digest[i]);
                }
            }
            else
            {
                ok = false;
            }
        }
    }
    if (hash)
    {
        ::BCryptDestroyHash(hash);
    }
    if (alg)
    {
        ::BCryptCloseAlgorithmProvider(alg, 0);
    }
    return ok;
}

bool Unpack(const wxString& package, const wxString& dir, std::vector<wxString>& names, wxString& error)
{
    wxFFileInputStream in(package);
    if (!in.IsOk())
    {
        error = "Couldn't read the downloaded file.";
        return false;
    }
    wxZipInputStream zip(in);
    std::unique_ptr<wxZipEntry> entry;
    for (entry.reset(zip.GetNextEntry()); entry; entry.reset(zip.GetNextEntry()))
    {
        if (entry->IsDir())
        {
            continue;
        }
        const wxString name = entry->GetInternalName();
        if (!IsSafeName(name))
        {
            error = "The download contains an unexpected file (" + name + "), so nothing was changed.";
            return false;
        }
        wxFFileOutputStream out(Join(dir, name));
        if (!out.IsOk())
        {
            error = "Couldn't unpack the download into " + dir + ".";
            return false;
        }
        // Reads the whole entry; at its end the zip stream checks the CRC.
        zip.Read(out);
        if (zip.GetLastError() != wxSTREAM_EOF || !out.Close())
        {
            error = "The download couldn't be unpacked (it may be damaged), so nothing was changed.";
            return false;
        }
        names.push_back(name);
    }
    if (zip.GetLastError() == wxSTREAM_READ_ERROR || names.empty())
    {
        error = "The download couldn't be unpacked (it may be damaged), so nothing was changed.";
        return false;
    }
    return true;
}

struct SwappedFile
{
    wxString target;
    bool hadOld;
};

// Put the old files back after a failed swap. False if some couldn't be.
bool Undo(const std::vector<SwappedFile>& done)
{
    bool restored = true;
    for (std::vector<SwappedFile>::const_reverse_iterator it = done.rbegin(); it != done.rend(); ++it)
    {
        if (it->hadOld)
        {
            // Replaces the new file.
            restored = RestoreOld(it->target) && restored;
        }
        else
        {
            // A file the old version didn't have; it's in the way at worst.
            ::DeleteFileW(it->target.wc_str());
        }
    }
    return restored;
}

// Start the new version. It waits for this process to exit before it opens
// (see AppUpdater::WaitForOldCopy), because only one copy may run at a time.
bool StartNewCopy(const wxString& exe, const wxString& dir, const wxString& arguments)
{
    wxString command = wxString::Format("\"%s\" --updated-from %lu", exe, (unsigned long)::GetCurrentProcessId()) + arguments;
    std::wstring line = command.ToStdWstring();
    std::vector<wchar_t> buffer(line.begin(), line.end());
    buffer.push_back(L'\0');

    STARTUPINFOW startup;
    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process;
    ZeroMemory(&process, sizeof(process));
    if (!::CreateProcessW(exe.wc_str(), buffer.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.wc_str(),
                          &startup, &process))
    {
        return false;
    }
    ::AllowSetForegroundWindow(process.dwProcessId);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    return true;
}

bool InstallPackage(const wxString& package, const wxString& sha256, long newBuild, const wxString& arguments,
                    wxString& error)
{
    wxLogNull quiet;

    wxString actual;
    if (!Sha256File(package, actual))
    {
        error = "Couldn't read the downloaded file.";
        return false;
    }
    if (actual.CmpNoCase(sha256) != 0)
    {
        error = "The download was damaged (its checksum didn't match), so nothing was changed.";
        return false;
    }

    const wxString dir = AppDir();
    const wxString staging = StagingDir();
    RemoveTree(staging);
    if (!::CreateDirectoryW(staging.wc_str(), nullptr))
    {
        error = "Couldn't write to the folder Remote Play Whatever is in (" + dir + "). Move that folder somewhere "
                "you can change, like Documents, or download the new version by hand.";
        return false;
    }

    std::vector<wxString> names;
    if (!Unpack(package, staging, names, error))
    {
        RemoveTree(staging);
        return false;
    }
    bool hasProgram = std::find_if(names.begin(), names.end(), [](const wxString& n)
    {
        return n.CmpNoCase(kProgramName) == 0;
    }) != names.end();
    if (!hasProgram)
    {
        RemoveTree(staging);
        error = "The download doesn't contain Remote Play Whatever, so nothing was changed.";
        return false;
    }

    // Windows won't overwrite a running program or a DLL it has loaded, but it
    // lets them be renamed: the current files become *.old (removed once the
    // new version has started properly) and the new ones take their places.
    const wxString exeName = wxFileName(ExePath()).GetFullName();
    std::vector<SwappedFile> done;
    for (size_t i = 0; i < names.size(); ++i)
    {
        SwappedFile file;
        file.target = Join(dir, names[i].CmpNoCase(kProgramName) == 0 ? exeName : names[i]);
        file.hadOld = wxFileExists(file.target);
        if (file.hadOld && !MoveWithRetry(file.target, file.target + ".old"))
        {
            // This file wasn't touched; put back the ones before it.
            const bool undone = Undo(done);
            RemoveTree(staging);
            error = undone ? "Couldn't replace " + wxFileName(file.target).GetFullName() +
                             " (is something else using it?), so nothing was changed."
                           : wxString(kBrokenInstall);
            return false;
        }
        if (!MoveWithRetry(Join(staging, names[i]), file.target))
        {
            const bool restored = !file.hadOld || RestoreOld(file.target);
            const bool undone = Undo(done);
            RemoveTree(staging);
            error = restored && undone ? "Couldn't put the new " + wxFileName(file.target).GetFullName() +
                                         " in place, so nothing was changed."
                                       : wxString(kBrokenInstall);
            return false;
        }
        done.push_back(file);
    }
    RemoveTree(staging);

    // Which files were replaced, so a new version that doesn't start can be
    // undone (AppUpdater::RollBackFailedUpdate). Without it the update still
    // goes ahead, just without that safety net.
    PendingUpdate pending;
    pending.from = AppUpdater::CurrentBuild();
    pending.to = newBuild;
    for (size_t i = 0; i < done.size(); ++i)
    {
        pending.files.push_back(std::make_pair(wxFileName(done[i].target).GetFullName(), done[i].hadOld));
    }
    WritePending(pending);

    if (!StartNewCopy(Join(dir, exeName), dir, arguments))
    {
        ::DeleteFileW(PendingPath().wc_str());
        error = Undo(done) ? wxString("Couldn't start the new version, so the old one was put back.")
                           : wxString(kBrokenInstall);
        return false;
    }
    return true;
}
#endif // RPW_HAS_UPDATER
} // namespace

AppUpdater::AppUpdater(std::function<void()> onChange, std::function<bool()> canRestart) :
    m_onChange(onChange),
    m_canRestart(canRestart),
    m_state(Idle),
    m_manual(false),
    m_atLaunch(false),
    m_checkedOnce(false),
    m_shutdown(false),
    m_availableBuild(0),
    m_timer(this)
#if RPW_HAS_UPDATER
    , m_stage(StageInfo),
    m_requestId(0)
#endif
{
    Bind(wxEVT_TIMER, &AppUpdater::OnTimer, this);
#if RPW_HAS_UPDATER
    Bind(wxEVT_WEBREQUEST_STATE, &AppUpdater::OnRequestState, this);
#endif
}

bool AppUpdater::Supported()
{
    return RPW_HAS_UPDATER && CurrentBuild() > 0 && !Repo().empty();
}

long AppUpdater::CurrentBuild()
{
    return RPW_BUILD_NUMBER;
}

wxString AppUpdater::ReleasesPage()
{
    return ProjectPage() + "/releases/latest";
}

wxString AppUpdater::ProjectPage()
{
    return "https://github.com/" + (Repo().empty() ? wxString("m4dEngi/RemotePlayWhatever") : Repo());
}

bool AppUpdater::AutoChecksEnabled()
{
    wxConfigBase* config = wxConfigBase::Get();
    return !config || config->ReadBool("/Options/CheckForUpdates", true);
}

void AppUpdater::SetAutoChecksEnabled(bool enabled)
{
    wxConfigBase* config = wxConfigBase::Get();
    if (config)
    {
        config->Write("/Options/CheckForUpdates", enabled);
        config->Flush();
    }
}

bool AppUpdater::InstallsOnLaunch()
{
    wxConfigBase* config = wxConfigBase::Get();
    return !config || config->ReadBool("/Options/InstallUpdatesOnLaunch", true);
}

void AppUpdater::SetInstallsOnLaunch(bool enabled)
{
    wxConfigBase* config = wxConfigBase::Get();
    if (config)
    {
        config->Write("/Options/InstallUpdatesOnLaunch", enabled);
        config->Flush();
    }
}

bool AppUpdater::ShouldInstallNow() const
{
    if (m_state != Available || !m_atLaunch || m_manual || !InstallsOnLaunch() || m_availableBuild <= CurrentBuild())
    {
        return false;
    }
    // Installed already, yet this isn't that build: its release must be wrong.
    wxConfigBase* config = wxConfigBase::Get();
    return !config || config->ReadLong("/Options/InstalledBuild", 0) != m_availableBuild;
}

void AppUpdater::StartAutomaticChecks()
{
    if (Supported() && !m_shutdown)
    {
        m_timer.StartOnce(kFirstCheckMs);
    }
}

void AppUpdater::OnTimer(wxTimerEvent&)
{
    if (m_shutdown)
    {
        return;
    }
    if (AutoChecksEnabled() && !Busy())
    {
        StartCheck(false, !m_checkedOnce);
    }
    m_checkedOnce = true;
    m_timer.StartOnce(kCheckEveryMs);
}

void AppUpdater::SetState(State state)
{
    m_state = state;
    if (!m_shutdown && m_onChange)
    {
        m_onChange();
    }
}

void AppUpdater::Fail(const wxString& error)
{
    m_error = error;
    SetState(Failed);
}

void AppUpdater::Shutdown()
{
    m_shutdown = true;
    m_onChange = nullptr;
    m_canRestart = nullptr;
    m_restartArguments = nullptr;
    m_timer.Stop();
#if RPW_HAS_UPDATER
    if (m_request.IsOk() && m_request.GetState() == wxWebRequest::State_Active)
    {
        m_request.Cancel();
    }
#endif
}

void AppUpdater::Check(bool manual)
{
    StartCheck(manual, false);
}

void AppUpdater::StartCheck(bool manual, bool atLaunch)
{
#if RPW_HAS_UPDATER
    if (!Supported() || m_shutdown)
    {
        return;
    }
    // Asked for while an automatic check (the one right after startup, say)
    // is still running: report that check's answer instead.
    if (manual && m_state == Checking)
    {
        m_manual = true;
        return;
    }
    if (Busy())
    {
        return;
    }
    m_manual = manual;
    m_atLaunch = atLaunch;
    m_error.clear();
    if (StartRequest(InfoUrl(), StageInfo))
    {
        SetState(Checking);
    }
#else
    wxUnusedVar(manual);
    wxUnusedVar(atLaunch);
#endif
}

void AppUpdater::Install(bool automatic)
{
#if RPW_HAS_UPDATER
    if (!Supported() || m_shutdown || Busy() || m_availableBuild <= CurrentBuild())
    {
        return;
    }
    // Clicked: whatever happens next, the user is waiting to hear about it.
    m_manual = !automatic;
    m_error.clear();
    {
        wxLogNull quiet;
        if (wxFileExists(PackagePath()))
        {
            wxRemoveFile(PackagePath());
        }
    }
    const wxString url = "https://github.com/" + Repo() + "/releases/download/" + m_tag + "/" + m_file;
    if (StartRequest(url, StagePackage))
    {
        SetState(Downloading);
    }
#endif
}

void AppUpdater::ReadInfo(const wxString& text)
{
    std::map<wxString, wxString> info;
    wxArrayString notes;
    wxStringTokenizer lines(text, "\r\n", wxTOKEN_STRTOK);
    while (lines.HasMoreTokens())
    {
        wxString line = lines.GetNextToken();
        if (line.Contains("="))
        {
            const wxString key = line.BeforeFirst('=').Trim().Trim(false);
            const wxString value = line.AfterFirst('=').Trim().Trim(false);
            // Any number of "note=" lines: what's new, newest change first (the
            // release workflow writes at most ten).
            if (key == "note")
            {
                if (!value.empty() && notes.size() < 10)
                {
                    notes.Add(value.Left(120));
                }
            }
            else
            {
                info[key] = value;
            }
        }
    }

    long build = 0;
    if (!info["build"].ToLong(&build) || build <= 0 || !IsSafeName(info["tag"]) ||
        !IsSafeName(info["file"]) || !info["file"].EndsWith(".zip") || !IsSha256(info["sha256"]))
    {
        Fail("GitHub's update information didn't make sense.");
        return;
    }
    if (build <= CurrentBuild())
    {
        SetState(UpToDate);
        return;
    }
    m_availableBuild = build;
    m_notes = notes;
    m_tag = info["tag"];
    m_file = info["file"];
    m_sha256 = info["sha256"].Lower();
    SetState(Available);
}

wxString AppUpdater::NotesSummary(size_t maxChars) const
{
    wxString summary;
    for (size_t i = 0; i < m_notes.size(); ++i)
    {
        summary += (i ? "; " : "") + m_notes[i];
    }
    if (summary.length() > maxChars && maxChars > 3)
    {
        summary = summary.Left(maxChars - 3).Trim() + "...";
    }
    return summary;
}

wxString AppUpdater::NotesList() const
{
    wxString list;
    for (size_t i = 0; i < m_notes.size(); ++i)
    {
        list += (i ? "\n- " : "- ") + m_notes[i];
    }
    return list;
}

void AppUpdater::FinishInstall()
{
#if RPW_HAS_UPDATER
    if (m_shutdown)
    {
        return;
    }
    // Asked again now, right before the restart: a Remote Play session may
    // have started while the update was downloading.
    if (m_canRestart && !m_canRestart())
    {
        wxLogNull quiet;
        wxRemoveFile(PackagePath());
        SetState(Postponed);
        return;
    }
    SetState(Installing);
    wxString error;
    bool ok = InstallPackage(PackagePath(), m_sha256, m_availableBuild, m_restartArguments ? m_restartArguments() : wxString(),
                             error);
    {
        wxLogNull quiet;
        wxRemoveFile(PackagePath());
    }
    if (!ok)
    {
        Fail(error);
        return;
    }
    // The new version is in place and starting (see ShouldInstallNow).
    wxConfigBase* config = wxConfigBase::Get();
    if (config)
    {
        config->Write("/Options/InstalledBuild", m_availableBuild);
        config->Flush();
    }
    SetState(Restarting);
#endif
}

#if RPW_HAS_UPDATER
bool AppUpdater::StartRequest(const wxString& url, Stage stage)
{
    // Each request gets its own id, so events from an earlier one are ignored.
    m_requestId = m_requestId >= 30000 ? 1 : m_requestId + 1;
    wxWebRequest request = wxWebSession::GetDefault().CreateRequest(this, url, m_requestId);
    if (!request.IsOk())
    {
        Fail("Windows couldn't start a download.");
        return false;
    }
    request.SetHeader("User-Agent", wxString::Format("RemotePlayWhatever/%ld", CurrentBuild()));
    request.SetStorage(stage == StageInfo ? wxWebRequest::Storage_Memory : wxWebRequest::Storage_File);
    m_stage = stage;
    m_request = request;
    request.Start();
    return true;
}

void AppUpdater::OnRequestState(wxWebRequestEvent& event)
{
    if (event.GetId() != m_requestId || m_shutdown)
    {
        return;
    }

    switch (event.GetState())
    {
    case wxWebRequest::State_Completed:
    {
        m_request = wxWebRequest();
        const int status = event.GetResponse().GetStatus();
        if (status != 200)
        {
            Fail(wxString::Format("GitHub answered with an unexpected status (%d).", status));
        }
        else if (m_stage == StageInfo)
        {
            ReadInfo(event.GetResponse().AsString());
        }
        else
        {
            // wx deletes this temporary file as soon as the handler returns.
            wxLogNull quiet;
            const wxString& file = event.GetDataFile();
            if (file.empty() || !(wxRenameFile(file, PackagePath(), true) || wxCopyFile(file, PackagePath(), true)))
            {
                Fail("Couldn't save the download.");
            }
            else
            {
                CallAfter(&AppUpdater::FinishInstall);
            }
        }
        break;
    }
    case wxWebRequest::State_Failed:
    {
        m_request = wxWebRequest();
        const wxWebResponse& response = event.GetResponse();
        if (m_stage == StageInfo && response.IsOk() && response.GetStatus() == 404)
        {
            // The newest release doesn't say which build it is (it's from
            // before the updater existed), so there's nothing newer to offer.
            SetState(UpToDate);
        }
        else
        {
            const wxString why = event.GetErrorDescription();
            Fail(why.empty() ? wxString("Couldn't reach GitHub.") : "Couldn't reach GitHub (" + why + ").");
        }
        break;
    }
    case wxWebRequest::State_Unauthorized:
        Fail("The connection to GitHub asked for a sign-in (a proxy?), so the update couldn't be downloaded.");
        if (m_request.IsOk())
        {
            m_request.Cancel();
        }
        break;
    case wxWebRequest::State_Cancelled:
        m_request = wxWebRequest();
        if (m_state == Checking || m_state == Downloading)
        {
            Fail("The download was cancelled.");
        }
        break;
    default:
        break;
    }
}
#endif // RPW_HAS_UPDATER

void AppUpdater::WaitForOldCopy(unsigned long oldProcessId)
{
#ifdef __WXMSW__
    if (!oldProcessId)
    {
        return;
    }
    HANDLE process = ::OpenProcess(SYNCHRONIZE, FALSE, (DWORD)oldProcessId);
    if (process)
    {
        ::WaitForSingleObject(process, 30000);
        ::CloseHandle(process);
    }
#else
    wxUnusedVar(oldProcessId);
#endif
}

void AppUpdater::CleanUp()
{
#if RPW_HAS_UPDATER
    wxLogNull quiet;
    // The files an update replaced stay until its new version has started
    // properly (MarkStartedOK); what a rollback put aside can always go.
    RemoveReplacedFiles(!wxFileExists(PendingPath()), true);
    RemoveTree(StagingDir());
    if (wxFileExists(PackagePath()))
    {
        wxRemoveFile(PackagePath());
    }
#endif
}

bool AppUpdater::RollBackFailedUpdate(const wxString& arguments)
{
#if RPW_HAS_UPDATER
    wxLogNull quiet;
    if (!wxFileExists(PendingPath()))
    {
        return false;
    }
    PendingUpdate pending;
    if (!ReadPending(pending))
    {
        ::DeleteFileW(PendingPath().wc_str());
        return false;
    }
    if (!pending.tried)
    {
        // This start is the new version's try.
        pending.tried = true;
        WritePending(pending);
        return false;
    }

    // The new version was tried and never got as far as its window: put the
    // old files back, if they're all still there.
    const wxString dir = AppDir();
    for (size_t i = 0; i < pending.files.size(); ++i)
    {
        if (pending.files[i].second && !wxFileExists(Join(dir, pending.files[i].first) + ".old"))
        {
            ::DeleteFileW(PendingPath().wc_str());
            return false;
        }
    }
    std::vector<wxString> moved, restored;      // what has been done so far, to undo it
    bool ok = true;
    for (size_t i = pending.files.size(); i > 0 && ok; --i)
    {
        // The new files go aside as X.bad (a running program can be renamed,
        // not deleted); the old version deletes them when it starts.
        const wxString target = Join(dir, pending.files[i - 1].first);
        if (wxFileExists(target))
        {
            ok = MoveWithRetry(target, target + ".bad");
            if (ok)
            {
                moved.push_back(target);
            }
        }
        if (ok && pending.files[i - 1].second)
        {
            ok = RestoreOld(target);
            if (ok)
            {
                restored.push_back(target);
            }
        }
    }
    if (!ok)
    {
        // Windows wouldn't let a file be moved: leave things as the update
        // left them (the next start tries again), or say so if even that fails.
        bool undone = true;
        for (size_t i = 0; i < restored.size(); ++i)
        {
            undone = MoveWithRetry(restored[i], restored[i] + ".old", 50) && undone;
        }
        for (size_t i = 0; i < moved.size(); ++i)
        {
            undone = MoveWithRetry(moved[i] + ".bad", moved[i], 50) && undone;
        }
        if (undone)
        {
            return false;
        }
        ::DeleteFileW(PendingPath().wc_str());
        wxMessageBox(kBrokenInstall, "Remote Play Whatever", wxOK | wxICON_ERROR);
        return true;
    }
    ::DeleteFileW(PendingPath().wc_str());
    wxConfigBase* config = wxConfigBase::Get();
    if (config)
    {
        config->Write("/Options/RolledBackFrom", pending.to);
        config->Flush();
    }
    // The old version waits for this copy to close before it opens.
    StartNewCopy(Join(dir, wxFileName(ExePath()).GetFullName()), dir, arguments);
    return true;
#else
    wxUnusedVar(arguments);
    return false;
#endif
}

void AppUpdater::UpdateTryInconclusive()
{
#if RPW_HAS_UPDATER
    PendingUpdate pending;
    if (wxFileExists(PendingPath()) && ReadPending(pending) && pending.tried)
    {
        pending.tried = false;
        WritePending(pending);
    }
#endif
}

void AppUpdater::MarkStartedOK()
{
#if RPW_HAS_UPDATER
    wxLogNull quiet;
    if (wxFileExists(PendingPath()))
    {
        // The update's own list of what it replaced, which can name files this
        // build doesn't know (a newer package may bring another DLL).
        PendingUpdate pending;
        const bool listed = ReadPending(pending);
        ::DeleteFileW(PendingPath().wc_str());
        for (size_t i = 0; listed && i < pending.files.size(); ++i)
        {
            const wxString target = Join(AppDir(), pending.files[i].first);
            if (pending.files[i].second && wxFileExists(target) && wxFileExists(target + ".old"))
            {
                ::DeleteFileW((target + ".old").wc_str());
            }
        }
        RemoveReplacedFiles(true, true);
    }
#endif
}

long AppUpdater::TakeRolledBackFrom()
{
    wxConfigBase* config = wxConfigBase::Get();
    long build = 0;
    if (config && config->Read("/Options/RolledBackFrom", &build))
    {
        config->DeleteEntry("/Options/RolledBackFrom");
        config->Flush();
    }
    return build;
}

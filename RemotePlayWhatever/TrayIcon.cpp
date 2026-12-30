#include <wx/config.h>
#include <wx/image.h>
#include <wx/menu.h>
#include <wx/utils.h>
#include <wx/weakref.h>
#include "Updater.h"
#include "TrayIcon.h"
#include "FriendsListFrame.h"
#include "ControlFrame.h"
#include "RemotePlayInviteHandler.h"
#include "UiHelpers.h"
#include "UiWidgets.h"
#ifdef __WXGTK__
#include "DesktopBus.h"
#endif

enum
{
    idTrayOpen = wxID_HIGHEST + 500,
    idTrayControls,
    idTrayCopyLink,
    idTrayEndSession,
    idTraySounds,
    idTrayGuestNotices,
    idTrayUpdate,
    idTrayCheckUpdates,
    idTrayAutoUpdates,
    idTrayInstallOnLaunch,
    idTrayStartWithWindows,
    idTrayThemeAuto,
    idTrayThemeLight,
    idTrayThemeDark,
    idTrayQuit,
};

// The app icon, in every size, with a green dot in the corner.
static wxBitmapBundle SharingIcon()
{
    const wxIconBundle icons = AppIcons();
    wxVector<wxBitmap> bitmaps;
    for (size_t i = 0; i < icons.GetIconCount(); ++i)
    {
        const wxIcon icon = icons.GetIconByIndex(i);
        if (!icon.IsOk())
        {
            continue;
        }
        wxBitmap bitmap;
        bitmap.CopyFromIcon(icon);
        wxImage image = bitmap.ConvertToImage();
        if (!image.IsOk())
        {
            continue;
        }
        Ui::AddCornerDot(image, wxColour(52, 199, 89));
        bitmaps.push_back(wxBitmap(image));
    }
    return bitmaps.empty() ? wxBitmapBundle() : wxBitmapBundle::FromBitmaps(bitmaps);
}

#ifdef __WXGTK__
// The icon in the sizes trays use, as ARGB32 pixels.
static std::vector<DesktopBus::Pixmap> TrayPixmaps(const wxBitmapBundle& icon)
{
    std::vector<DesktopBus::Pixmap> pixmaps;
    const int sizes[] = { 16, 22, 24, 32, 48, 64 };
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s)
    {
        const int size = sizes[s];
        wxImage image = icon.GetBitmap(wxSize(size, size)).ConvertToImage();
        if (!image.IsOk())
        {
            continue;
        }
        if (image.GetWidth() != size || image.GetHeight() != size)
        {
            image.Rescale(size, size, wxIMAGE_QUALITY_HIGH);
        }
        if (!image.HasAlpha())
        {
            image.InitAlpha();
        }
        const unsigned char* rgb = image.GetData();
        const unsigned char* alpha = image.GetAlpha();
        DesktopBus::Pixmap pixmap;
        pixmap.width = size;
        pixmap.height = size;
        pixmap.argb.resize((size_t)size * size * 4);
        for (int i = 0; i < size * size; ++i)
        {
            pixmap.argb[i * 4] = alpha ? alpha[i] : 255;
            pixmap.argb[i * 4 + 1] = rgb[i * 3];
            pixmap.argb[i * 4 + 2] = rgb[i * 3 + 1];
            pixmap.argb[i * 4 + 3] = rgb[i * 3 + 2];
        }
        pixmaps.push_back(pixmap);
    }
    return pixmaps;
}

// The tray menu as the tray reads it.
static std::vector<DesktopBus::MenuItem> TrayMenuItems(const wxMenu* menu)
{
    std::vector<DesktopBus::MenuItem> items;
    for (wxMenuItemList::compatibility_iterator node = menu->GetMenuItems().GetFirst(); node; node = node->GetNext())
    {
        const wxMenuItem* source = node->GetData();
        DesktopBus::MenuItem item;
        item.separator = source->IsSeparator();
        if (!item.separator)
        {
            item.command = source->GetId();
            item.label = std::string(source->GetItemLabelText().utf8_str().data());
            item.enabled = source->IsEnabled();
            item.toggle = source->IsCheck() ? 1 : source->IsRadio() ? 2 : 0;
            item.checked = item.toggle != 0 && source->IsChecked();
            if (source->IsSubMenu())
            {
                item.children = TrayMenuItems(source->GetSubMenu());
            }
        }
        items.push_back(item);
    }
    return items;
}
#endif

bool RpwTrayIcon::Available()
{
#ifdef __WXGTK__
    // A tray that shows the StatusNotifierItem may also start later.
    if (DesktopBus::HasSessionBus())
    {
        return true;
    }
#endif
    return wxTaskBarIcon::IsAvailable();
}

RpwTrayIcon::RpwTrayIcon(FriendsListFrame* main, ControlFrame* controls, RemotePlayInviteHandler* handler) :
    m_main(main),
    m_controls(controls),
    m_handler(handler),
    m_icon(wxBitmapBundle::FromIconBundle(AppIcons())),
    m_tip("Remote Play Whatever"),
    m_sharing(false),
    m_shutDown(false)
{
#ifdef __WXGTK__
    // KDE Plasma's tray and the other app indicator trays get the icon as a
    // StatusNotifierItem, now or whenever one starts. GTK's own icon reaches
    // Plasma only through a bridge that loses clicks on Wayland, so it's only
    // for an older tray that can't show the other kind. The tray calls in from
    // D-Bus callbacks, so its clicks are handled once those return.
    m_gtkIcon = true;
    if (DesktopBus::HasSessionBus())
    {
        DesktopBus::TrayIcon::Handlers handlers;
        handlers.activate = [this]()
        {
            CallAfter([this]() { if (!m_shutDown) m_main->ShowFromTray(); });
        };
        handlers.menu = [this]()
        {
            std::unique_ptr<wxMenu> menu(CreatePopupMenu());
            return menu ? TrayMenuItems(menu.get()) : std::vector<DesktopBus::MenuItem>();
        };
        handlers.command = [this](int id)
        {
            CallAfter([this, id]()
            {
                if (m_shutDown)
                {
                    return;
                }
                // A question is open (End session's, say) and gets answered
                // first: quitting or asking something else under it would pull
                // the app out from under it, so the window only comes up.
                if (DesktopBus::InNestedLoop())
                {
                    m_main->ShowFromTray();
                    return;
                }
                wxWeakRef<RpwTrayIcon> self(this);
                wxCommandEvent event(wxEVT_MENU, id);
                event.SetEventObject(this);
                ProcessEvent(event);
                // A ticked item changed, say (unless that was Quit).
                if (self && !self->m_shutDown)
                {
                    self->RefreshMenu();
                }
            });
        };
        handlers.usableChanged = [this]()
        {
            CallAfter([this]() { OnNativeTrayChanged(); });
        };
        m_native.reset(new DesktopBus::TrayIcon(handlers));
        m_native->SetToolTip("Remote Play Whatever", "");
        m_gtkIcon = !DesktopBus::TrayIcon::Available() && wxTaskBarIcon::IsAvailable();
    }
#endif
    ShowIcon();
    Bind(wxEVT_TASKBAR_LEFT_UP, &RpwTrayIcon::OnLeftClick, this);
    Bind(wxEVT_MENU, &RpwTrayIcon::OnMenu, this);
#if defined(__WXMSW__) && wxUSE_TASKBARICON_BALLOONS
    Bind(wxEVT_TASKBAR_BALLOON_CLICK, [this](wxTaskBarIconEvent&) { m_main->ShowFromTray(); });
#endif
}

RpwTrayIcon::~RpwTrayIcon()
{
}

bool RpwTrayIcon::CanHideWindow() const
{
#ifdef __WXGTK__
    if (m_native && m_native->Usable())
    {
        return true;
    }
    // GTK's own icon may reach a Wayland desktop only through a bridge that
    // doesn't pass clicks (KDE Plasma's), so the window stays out of it there.
    if (!m_gtkIcon || wxGetEnv("WAYLAND_DISPLAY", nullptr))
    {
        return false;
    }
#endif
    return IsIconInstalled();
}

void RpwTrayIcon::RefreshMenu()
{
#ifdef __WXGTK__
    if (m_native && !m_shutDown)
    {
        m_native->MenuChanged();
    }
#endif
}

void RpwTrayIcon::Shutdown()
{
    m_shutDown = true;
#ifdef __WXGTK__
    m_native.reset();
#endif
}

#ifdef __WXGTK__
void RpwTrayIcon::OnNativeTrayChanged()
{
    if (m_shutDown)
    {
        return;
    }
    if (m_native && m_native->Usable())
    {
        // A tray that shows the StatusNotifierItem turned up: GTK's own icon
        // would be a second one.
        if (m_gtkIcon)
        {
            m_gtkIcon = false;
            RemoveIcon();
        }
        return;
    }
    // The tray went away (Plasma restarting, say) while the window was hidden
    // in it: bring the window back rather than leave it out of reach.
    if (!CanHideWindow() && !m_main->IsShown())
    {
        m_main->ShowFromTray();
    }
}
#endif

void RpwTrayIcon::SetStatus(const wxString& status)
{
    // Windows cuts tray tooltips off at 127 characters.
    wxString tip = "Remote Play Whatever\n" + status;
    if (tip.length() > 120)
    {
        tip = tip.Left(117) + "...";
    }
    m_tip = tip;
#ifdef __WXGTK__
    if (m_native)
    {
        m_native->SetToolTip("Remote Play Whatever", std::string(status.utf8_str().data()));
    }
    if (m_gtkIcon)
    {
        SetIcon(m_sharing && m_sharingIcon.IsOk() ? m_sharingIcon : m_icon, m_tip);
    }
#else
    ShowIcon();
#endif
}

void RpwTrayIcon::SetSharing(bool sharing)
{
    if (sharing == m_sharing)
    {
        return;
    }
    m_sharing = sharing;
    if (sharing && !m_sharingIcon.IsOk())
    {
        m_sharingIcon = SharingIcon();
    }
    ShowIcon();
}

void RpwTrayIcon::ShowIcon()
{
    const wxBitmapBundle& icon = m_sharing && m_sharingIcon.IsOk() ? m_sharingIcon : m_icon;
#ifdef __WXGTK__
    if (m_native)
    {
        m_native->SetIcon(TrayPixmaps(icon));
    }
    // Not both where the StatusNotifierItem shows: GTK's icon would be a
    // second one in Plasma's tray (through its bridge).
    if (!m_gtkIcon)
    {
        return;
    }
#endif
    SetIcon(icon, m_tip);
}

void RpwTrayIcon::ShowHiddenHintOnce()
{
#if defined(__WXMSW__) && wxUSE_TASKBARICON_BALLOONS
    wxConfigBase* config = wxConfigBase::Get();
    if (!config || config->ReadBool("/Options/TrayHintShown", false))
    {
        return;
    }
    config->Write("/Options/TrayHintShown", true);
    config->Flush();
    ShowBalloon("Remote Play Whatever is still running",
                "It's by the clock (under ^ if you don't see it). Click it, or open the app again, to bring the window back.",
                0, wxICON_INFORMATION);
#endif
}

void RpwTrayIcon::ShowUpdateBalloon(long build, const wxString& whatsNew)
{
#if defined(__WXMSW__) && wxUSE_TASKBARICON_BALLOONS
    wxConfigBase* config = wxConfigBase::Get();
    if (!config || config->ReadLong("/Options/UpdateNotifiedBuild", 0) >= build)
    {
        return;
    }
    config->Write("/Options/UpdateNotifiedBuild", build);
    config->Flush();
    wxString text = wxString::Format("Build %ld is ready. ", build);
    if (!whatsNew.empty())
    {
        text += "New: " + whatsNew + "\n";
    }
    text += "Click here to open Remote Play Whatever, then click Update.";
    ShowBalloon("A Remote Play Whatever update is available", text, 0, wxICON_INFORMATION);
#else
    wxUnusedVar(build);
    wxUnusedVar(whatsNew);
#endif
}

void RpwTrayIcon::Notify(const wxString& title, const wxString& text, bool warning)
{
#if defined(__WXMSW__) && wxUSE_TASKBARICON_BALLOONS
    ShowBalloon(title, text, 0, warning ? wxICON_WARNING : wxICON_INFORMATION);
#else
    wxUnusedVar(title);
    wxUnusedVar(text);
    wxUnusedVar(warning);
#endif
}

wxMenu* RpwTrayIcon::CreatePopupMenu()
{
    wxMenu* menu = new wxMenu;
    menu->Append(idTrayOpen, "Open Remote Play Whatever");
    menu->Append(idTrayControls, "Show guest controls");
    menu->AppendSeparator();
    menu->Append(idTrayCopyLink, m_main->GuestLinkHotKeyUsable() ? "Copy guest link\tCtrl+Alt+L" : "Copy guest link")
        ->Enable(!m_handler->GuestLink().empty());
    menu->Append(idTrayEndSession, "End session")->Enable(m_handler->IsSessionActive());
    menu->AppendSeparator();
    if (m_main->UpdatesSupported())
    {
        const bool busy = m_main->UpdateBusy();
        if (m_main->AvailableUpdate() > 0)
        {
            menu->Append(idTrayUpdate, wxString::Format("Update to build %ld", m_main->AvailableUpdate()))->Enable(!busy);
        }
        menu->Append(idTrayCheckUpdates, wxString::Format("Check for updates (you have build %ld)", AppUpdater::CurrentBuild()))->Enable(m_main->CanCheckForUpdates());
        menu->AppendCheckItem(idTrayAutoUpdates, "Check for updates automatically")->Check(AppUpdater::AutoChecksEnabled());
        wxMenuItem* install = menu->AppendCheckItem(idTrayInstallOnLaunch, "Install updates on launch");
        install->Check(AppUpdater::InstallsOnLaunch());
        install->Enable(AppUpdater::AutoChecksEnabled());
        menu->AppendSeparator();
    }
#ifdef __WXMSW__
    menu->AppendCheckItem(idTrayStartWithWindows, "Start with Windows")->Check(StartsWithWindows());
#endif
    menu->AppendCheckItem(idTraySounds, "Sounds when guests join or leave")->Check(SoundsEnabled());
    menu->AppendCheckItem(idTrayGuestNotices, "Notifications when guests join or leave")->Check(GuestNoticesEnabled());
    // Light or dark, or the same as Windows (the default).
    wxMenu* theme = new wxMenu;
    const ThemeChoice choice = LoadThemeChoice();
#ifdef __WXMSW__
    theme->AppendRadioItem(idTrayThemeAuto, "Match Windows")->Check(choice == ThemeAuto);
#else
    theme->AppendRadioItem(idTrayThemeAuto, "Match the system")->Check(choice == ThemeAuto);
#endif
    theme->AppendRadioItem(idTrayThemeLight, "Light")->Check(choice == ThemeLight);
    theme->AppendRadioItem(idTrayThemeDark, "Dark")->Check(choice == ThemeDark);
    menu->AppendSubMenu(theme, "Theme");
    menu->AppendSeparator();
    menu->Append(idTrayQuit, "Quit");
    return menu;
}

void RpwTrayIcon::OnLeftClick(wxTaskBarIconEvent&)
{
    m_main->ShowFromTray();
}

void RpwTrayIcon::OnMenu(wxCommandEvent& event)
{
    switch (event.GetId())
    {
    case idTrayOpen:
        m_main->ShowFromTray();
        break;
    case idTrayControls:
        if (m_controls)
        {
            m_controls->Show();
            m_controls->Raise();
        }
        break;
    case idTrayCopyLink:
        m_main->CopyGuestLink();
        break;
    case idTrayEndSession:
        m_main->ConfirmEndSession();
        break;
    case idTraySounds:
        SetSoundsEnabled(!SoundsEnabled());
        break;
    case idTrayGuestNotices:
        SetGuestNoticesEnabled(!GuestNoticesEnabled());
        break;
    case idTrayUpdate:
        m_main->ShowFromTray();
        m_main->StartUpdate();
        break;
    case idTrayCheckUpdates:
        m_main->CheckForUpdates();
        break;
    case idTrayAutoUpdates:
        AppUpdater::SetAutoChecksEnabled(!AppUpdater::AutoChecksEnabled());
        break;
    case idTrayInstallOnLaunch:
        AppUpdater::SetInstallsOnLaunch(!AppUpdater::InstallsOnLaunch());
        break;
    case idTrayStartWithWindows:
        SetStartWithWindows(!StartsWithWindows());
        break;
    case idTrayThemeAuto:
    case idTrayThemeLight:
    case idTrayThemeDark:
        SaveThemeChoice(event.GetId() == idTrayThemeLight ? ThemeLight :
                        event.GetId() == idTrayThemeDark ? ThemeDark : ThemeAuto);
        ApplySavedTheme();
        break;
    case idTrayQuit:
        m_main->Quit();
        break;
    default:
        event.Skip();
        break;
    }
}

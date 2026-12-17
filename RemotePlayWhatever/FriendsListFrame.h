#ifndef FRIENDSLISTFRAME_H
#define FRIENDSLISTFRAME_H
#include <map>
#include <set>
#include <wx/wx.h>
#include <wx/weakref.h>
#include "FriendPanel.h"
#include "QrCodeDialog.h"
#include "RemotePlayInviteHandler.h"
#include "ProgramLauncher.h"

class RpwTrayIcon;
class AppUpdater;
class Card;
class FlatButton;
class SearchBox;
class StatusDot;
class WindowPlace;
class WrapLabel;

// The main window: a menu bar (File, Session, Options, Help), an update bar
// when there's a new version, a card for the game being shared (its picture,
// what's shared, the guest link and session buttons, invites nobody has used
// yet, short messages; with no game running, recent games and programs that
// aren't in Steam to start), then
// the searchable friends list (pinned friends first) with an Invite button
// per friend. When the window is wide the card and the friends list sit side
// by side.
class FriendsListFrame : public wxFrame
{
public:
    // How a short message in the session card looks.
    enum NoticeKind
    {
        NoticeInfo,
        NoticeSuccess,
        NoticeWarning,
    };

    FriendsListFrame(RemotePlayInviteHandler* handler);
    virtual ~FriendsListFrame();

    // Tray icon support: minimizing hides the window to the tray.
    void SetTray(RpwTrayIcon* tray);
    void ShowFromTray();
    void CopyGuestLink();
    // The link of a friend's waiting invite, to send it another way.
    void CopyFriendLink(uint64 steamID);
    void ConfirmEndSession();
    // Quit the app (File > Exit, the tray's Quit, an update restarting it).
    // A dialog of the app's that's open (Play a program that isn't in Steam,
    // say) is cancelled first, and the window closes once that dialog is
    // gone: closing it underneath would delete the dialog while it's in use.
    void Quit();

    // Updating to a newer release (release builds on Windows).
    bool UpdatesSupported() const;
    long AvailableUpdate() const;
    bool UpdateBusy() const;
    bool CanCheckForUpdates() const;
    void CheckForUpdates();
    void StartUpdate();

    // A short message in the session card (e.g. after an update); it goes
    // away by itself after a few seconds.
    void ShowNotice(const wxString& text, NoticeKind kind = NoticeSuccess);

    // Ctrl+Alt+L (copy or create a guest link from inside a game) can be
    // used with this keyboard layout; it's held while a game or session runs.
    bool GuestLinkHotKeyUsable() const { return m_guestLinkKeyUsable; }

#ifdef __WXMSW__
    // A second copy of the app asks this one to show itself with a registered
    // window message (it may be hidden in the tray). The menu bar is drawn
    // dark here in dark mode.
    virtual WXLRESULT MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) override;
#endif

private:
    // The menu bar has the tray menu's options too; ticks, labels and greyed
    // items are brought up to date whenever one of its menus opens.
    void BuildMenuBar();
    void RefreshMenus();
    void ShowGuestControls();
    void ShowAbout();
    // The guest link (the given guest slot's, or the newest unused one) as a
    // QR code, for someone in the room to scan with their phone.
    void ShowGuestLinkQrCode(bool anyLink, uint32 guestID = 0);
    // Show or fold away the friends who appear offline (saved).
    void SetShowOffline(bool show);
    // Pin a friend to the top of the list, or unpin them (saved), and the
    // right-click menu of a friend's row that does it.
    void SetPinned(uint64 friendID, bool pinned);
    void ShowFriendMenu(uint64 friendID, const wxPoint& screenPosition);

    // With no game running, the games played lately, each with a Play button
    // that starts it through Steam; shown or hidden, rebuilt when they change.
    void RefreshRecentGames(bool show, uint32 accountID);
    void StartGame(unsigned long long gameID, const wxString& name);
    // Play a program that isn't in Steam: ask for one and start it, start a
    // remembered one, and its row's right-click menu (change or remove it).
    void AddProgram();
    void StartProgram(const ProgramLauncher::Program& program);
    void ShowProgramMenu(const ProgramLauncher::Program& program, const wxPoint& screenPosition);
    // "<name> joined." / "<name> left.": in the session card, and by the clock
    // when this window isn't in front (Options > Notifications...).
    void UpdateGuestNotices();
    void AnnounceGuests(const wxArrayString& joined, const wxArrayString& left);
    // A session sharing only the game's window (a Steam game), not the screen.
    bool GameOnlySession() const;
    // Someone joined: if this app is in front, the game comes back to the
    // front, as Steam only shows guests the game while it's in front.
    void ShowGameToGuests();

    void BuildUpdateBar(wxSizer* sizer);
    void BuildSessionCard(wxSizer* sizer);
    void BuildFriendsList(wxSizer* sizer);
    // One column, or (wide window) the card beside the friends list.
    void UpdateColumns();
    // A section title in the friends list ("ONLINE (4)"), optionally with a
    // Show/Hide link.
    wxWindow* AddSectionHeader(wxStaticText** label, FlatButton** toggle);

    void AddFreiendPanel(CSteamID friendID);
    void RemoveFriendPanel(CSteamID friendID);
    // Played with recently first, then online friends, then offline ones.
    void ArrangeFriendPanels();
    void ApplyFilter();
    // Each friend's Invite button: ready, no game, sending, sent or joined.
    void RefreshInviteStates(bool canInvite);

    // Before an invite: is a game running (the card says so if not), and, for
    // a non-Steam game, is sharing the whole screen OK (asked once a session).
    bool ReadyToInvite();
    bool ConfirmScreenSharing();
    void InviteFriend(CSteamID invitee);
    void CreateGuestLink();
    // Share my screen (for a game Steam doesn't run), or stop it again.
    void ToggleScreenShare();
    // Play a program that isn't in Steam instead of sharing the screen
    // (offered while the screen is shared and nobody is invited yet): asks
    // for the program, stops the screen share, and the program starts once
    // Steam has seen that stop (OnTick).
    void PlayProgramInstead();

    RemotePlayInviteHandler* m_pRemoteInvite;
    wxPanel* m_body;
    wxBoxSizer* m_columns;          // vertical, or horizontal when wide
    wxBoxSizer* m_leftColumn;       // update bar and session card
    wxBoxSizer* m_rightColumn;      // search box and friends list
    wxWindow* m_columnDivider;
    bool m_wide;

    // Update bar.
    Card* m_updateCard;
    wxStaticText* m_updateTitle;
    WrapLabel* m_updateNotes;
    FlatButton* m_updateButton;

    // Session card.
    Card* m_gameCard;
    StatusDot* m_stateDot;
    wxStaticText* m_stateText;
    WrapLabel* m_stateDetail;
    FlatButton* m_linkButton;
    FlatButton* m_screenButton;
    FlatButton* m_endButton;
    wxBoxSizer* m_waitingSizer;
    wxString m_waitingShown;
    Card* m_noticeCard;
    wxStaticText* m_noticeIcon;
    WrapLabel* m_noticeText;
    // Recent games (no game running): a heading and a row per game, then the
    // programs played with Play a program and the link to play another.
    wxBoxSizer* m_gamesSizer;
    wxString m_gamesShown;              // which games the rows are for ("" = hidden)
    std::map<unsigned long long, FlatButton*> m_gameButtons;
    wxLongLong m_gamesCheckedAt;
    unsigned long long m_startingGame;  // a game just started from the list (CGameID or a program's key, 0 = none)
    wxString m_startingName;
    wxLongLong m_startingSince;
    // Under the buttons, while Share my screen is offered or on: what it
    // means for guests, so it's a clear choice against starting the game
    // through Steam, and (screen shared, nobody invited) a way to do that.
    Card* m_screenHintCard;
    WrapLabel* m_screenHintText;
    FlatButton* m_screenHintButton;
    // The program PlayProgramInstead starts once the screen share's stand-in
    // (this CGameID) has stopped, and since when it's waited for that (0 =
    // not waiting). The stand-in is known by its id: Share my screen forgets
    // it 15 s after stopping it, even if Steam still runs it.
    ProgramLauncher::Program m_programAfterScreen;
    unsigned long long m_programAfterScreenGame;
    wxLongLong m_programAfterScreenSince;

    // Friends list.
    SearchBox* m_search;
    wxScrolledWindow* m_friendsListContainer;
    wxBoxSizer* m_friendsListSizer;
    wxWindow* m_pinnedHeader;
    wxWindow* m_recentHeader;
    wxWindow* m_onlineHeader;
    wxWindow* m_offlineHeader;
    wxStaticText* m_pinnedLabel;
    wxStaticText* m_recentLabel;
    wxStaticText* m_onlineLabel;
    wxStaticText* m_offlineLabel;
    FlatButton* m_offlineToggle;
    wxStaticText* m_noMatches;
    wxBoxSizer* m_pinnedSizer;
    wxBoxSizer* m_recentSizer;
    wxBoxSizer* m_onlineSizer;
    wxBoxSizer* m_offlineSizer;
    bool m_showOffline;

    std::map<uint64, FriendPanel*> m_friendPanels;
    // Friends pinned to the top (saved).
    std::set<uint64> m_pinned;
    // "Played with recently": when friends last joined, and who's shown there.
    std::map<uint64, long> m_joinTimes;
    std::set<uint64> m_recentIDs;
    // Friends whose invite is on its way to Steam, and since when.
    std::map<uint64, wxLongLong> m_sending;
    // Guests connected (by GuestKey) and the names they were announced with,
    // and guests who just joined, waiting (a few seconds) for Steam to say who
    // they are.
    std::map<uint64, wxString> m_guestNames;
    std::map<uint64, wxLongLong> m_pendingJoins;
    bool m_guestsSeen;
    uint32 m_sessionEndsSeen;           // the handler's SessionEnds() last time
    wxLongLong m_sessionSince;          // when the current session started (0 = none)

    void OnFriendInvite(wxCommandEvent& event);
    void OnLinkButton();
    void OnTick(wxTimerEvent& event);
    void OnClose(wxCloseEvent& event);
    void OnIconize(wxIconizeEvent& event);
    void UpdateStatus();
    // Rows for invites nobody has used yet; true if they changed.
    bool RefreshWaitingInvites();
    void OnUpdaterChange();
    void RefreshUpdateButton();
    void OnGuestLinkHotKey();
    void UpdateGuestLinkHotKey();
    bool HotKeyLinkPending() const;
    // Tray notification plus a sound, for when the host is in the game.
    void Announce(const wxString& title, const wxString& text, bool ok = true);

    RpwTrayIcon* m_tray;
    AppUpdater* m_updater;
    WindowPlace* m_place;           // remembers where the window was
    wxString m_menuState;           // what the menu bar was last brought up to date for
    wxWeakRef<QrCodeDialog> m_qrDialog; // the QR code window, while it's open
    wxString m_trayShown;
    wxString m_notice;
    NoticeKind m_noticeKind;
    wxString m_noticeShown;
    NoticeKind m_noticeKindShown;
    wxLongLong m_noticeUntil;
    wxLongLong m_copiedUntil;
    unsigned long long m_bannerGame;    // the game whose picture is shown (CGameID, 0 = none)
    wxLongLong m_linkRequestedAt;       // when the window asked Steam for a guest link (0 = not waiting)
    wxTimer m_tick;
    int m_statusRefreshTicks;
    bool m_askingGroupFallback;
    bool m_inviteQueued;
    uint32 m_rosterSeen;
    bool m_guestLinkKeyUsable;      // Ctrl+Alt+L doesn't type anything here
    bool m_guestLinkHotKey;         // ...and is registered right now
    wxLongLong m_guestLinkKeyRetryAt;
    wxLongLong m_hotKeyLinkSince;   // when Ctrl+Alt+L asked Steam for a link (0 = not waiting)
    wxLongLong m_gameShownAt;       // when ShowGameToGuests last brought the game forward (0 = never)
    bool m_quitWhenFree;            // Quit() is waiting for a dialog to close
    wxWeakRef<wxDialog> m_quitAfter;    // ...this one, which it cancelled
    // A dialog of this window's that's showing modally, if any.
    wxDialog* OpenModalDialog() const;

    STEAM_CALLBACK(FriendsListFrame, OnRemotePlayInviteResult, RemotePlayInviteResult_t, m_remoteInviteResultCb);
    STEAM_CALLBACK(FriendsListFrame, OnPersonaStateChange, PersonaStateChange_t, m_personaStateCb);
};

#endif // FRIENDSLISTFRAME_H

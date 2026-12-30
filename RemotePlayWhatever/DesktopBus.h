#ifndef DESKTOPBUS_H
#define DESKTOPBUS_H

#include <functional>
#include <memory>
#include <string>
#include <vector>

// Linux desktop integration over D-Bus (GIO): opening the app again asks the
// copy that's already running to show its window, and the tray icon is a
// StatusNotifierItem, which KDE Plasma's tray and the other "app indicator"
// trays show natively, with its menu sent as com.canonical.dbusmenu. GTK's own
// tray icon uses the older XEmbed protocol, which Plasma shows only through a
// bridge that doesn't pass clicks on Wayland. Everything here runs on the main
// thread, from GTK's main loop.
namespace DesktopBus
{
    // There's a session bus to talk to the desktop on.
    bool HasSessionBus();
    // True inside a modal dialog's own event loop (GTK's message boxes run
    // one, and wx's dialogs do), where anything that may quit the app or ask
    // another question has to wait.
    bool InNestedLoop();

    // Asks the copy that's already running to show its window. True if it did.
    bool ShowRunningCopy();
    // This copy calls show when another copy asks it to show its window, until
    // StopListening. show runs inside a D-Bus callback, so it shouldn't block.
    void ListenForShow(const std::function<void()>& show);
    void StopListening();

    // One size of the tray icon.
    struct Pixmap
    {
        int width = 0;
        int height = 0;
        std::vector<unsigned char> argb;    // width * height pixels, ARGB32 in network byte order
    };

    // One item of the tray icon's menu.
    struct MenuItem
    {
        int command = 0;                    // what TrayIcon::Handlers::command gets when it's clicked
        std::string label;                  // UTF-8, without a mnemonic
        bool separator = false;
        bool enabled = true;
        int toggle = 0;                     // 0 none, 1 check mark, 2 radio button
        bool checked = false;
        std::vector<MenuItem> children;     // a submenu
    };

    struct TrayIconData;

    class TrayIcon
    {
    public:
        // Calls from the tray. They come from D-Bus callbacks, so the ones that
        // act on the app should post the work instead of doing it right away.
        struct Handlers
        {
            std::function<void()> activate;                     // the icon was clicked
            std::function<std::vector<MenuItem>()> menu;        // the menu as it is now
            std::function<void(int)> command;                   // a menu item was clicked
            std::function<void()> usableChanged;                // Usable() changed
        };

        // A tray that shows these icons is running (its StatusNotifierWatcher is).
        static bool Available();

        // Watches for a tray that shows these icons, now or later, and shows
        // the icon there.
        explicit TrayIcon(const Handlers& handlers);
        ~TrayIcon();

        // The tray has the icon and is showing it, so it can be clicked.
        bool Usable() const;
        void SetIcon(const std::vector<Pixmap>& pixmaps);
        void SetToolTip(const std::string& title, const std::string& text);
        // The menu's items, or whether they're greyed or ticked, may have changed.
        void MenuChanged();

    private:
        TrayIcon(const TrayIcon&) = delete;
        TrayIcon& operator=(const TrayIcon&) = delete;

        std::shared_ptr<TrayIconData> m_data;
    };
}

#endif // DESKTOPBUS_H

#include "DesktopBus.h"

// Only the wxGTK (Linux) build talks to the desktop over D-Bus.
#ifdef __WXGTK__

// Nothing newer than the GLib of Ubuntu 22.04, which the AppImage is built on.
#define GLIB_VERSION_MIN_REQUIRED GLIB_VERSION_2_56
#define GLIB_VERSION_MAX_ALLOWED GLIB_VERSION_2_72
#include <gio/gio.h>
#include <unistd.h>
#include <cstring>

namespace DesktopBus
{
// The tray icon's side of the conversation with the tray.
struct TrayIconData
{
    TrayIcon::Handlers handlers;
    std::weak_ptr<TrayIconData> self;
    GDBusConnection* bus = nullptr;
    std::string name;                   // org.kde.StatusNotifierItem-<pid>-1
    guint itemObject = 0;
    guint menuObject = 0;
    guint nameOwner = 0;
    guint watcherWatch = 0;
    guint watcherSignals = 0;
    bool nameOwned = false;
    bool watcherThere = false;
    bool registering = false;
    bool registered = false;
    bool hostThere = false;
    bool usable = false;                // as last reported to handlers.usableChanged
    // Bumped whenever the watcher or the name changes hands, so replies to
    // calls made before then are ignored.
    guint serial = 0;
    std::vector<Pixmap> pixmaps;
    std::string tipTitle;
    std::string tipText;

    // The menu as last read, its items numbered in order for the tray (0 is
    // the menu itself).
    struct Node
    {
        const MenuItem* item = nullptr;
        std::vector<int> children;
    };
    std::vector<MenuItem> menu;
    std::vector<Node> nodes;
    std::string menuKey;
    guint32 revision = 0;

    bool ReadMenu();
    void Number(const std::vector<MenuItem>& items, int parent);
    void Click(int id);
    void Register();
    void CheckHost();
    void Report();
    void Emit(const char* path, const char* interfaceName, const char* signal, GVariant* parameters);
};
}

namespace
{
using DesktopBus::MenuItem;
using DesktopBus::Pixmap;
using DesktopBus::TrayIconData;

const char kAppName[] = "io.github.casualgamer8001.RemotePlayWhatever";
const char kAppPath[] = "/io/github/casualgamer8001/RemotePlayWhatever";
const char kAppXml[] =
    "<node>"
    "  <interface name='io.github.casualgamer8001.RemotePlayWhatever'>"
    "    <method name='Show'/>"
    "  </interface>"
    "</node>";

const char kWatcherName[] = "org.kde.StatusNotifierWatcher";
const char kWatcherPath[] = "/StatusNotifierWatcher";
const char kItemPath[] = "/StatusNotifierItem";
const char kItemInterface[] = "org.kde.StatusNotifierItem";
const char kItemXml[] =
    "<node>"
    "  <interface name='org.kde.StatusNotifierItem'>"
    "    <property name='Category' type='s' access='read'/>"
    "    <property name='Id' type='s' access='read'/>"
    "    <property name='Title' type='s' access='read'/>"
    "    <property name='Status' type='s' access='read'/>"
    "    <property name='WindowId' type='i' access='read'/>"
    "    <property name='IconThemePath' type='s' access='read'/>"
    "    <property name='IconName' type='s' access='read'/>"
    "    <property name='IconPixmap' type='a(iiay)' access='read'/>"
    "    <property name='OverlayIconName' type='s' access='read'/>"
    "    <property name='OverlayIconPixmap' type='a(iiay)' access='read'/>"
    "    <property name='AttentionIconName' type='s' access='read'/>"
    "    <property name='AttentionIconPixmap' type='a(iiay)' access='read'/>"
    "    <property name='AttentionMovieName' type='s' access='read'/>"
    "    <property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
    "    <property name='ItemIsMenu' type='b' access='read'/>"
    "    <property name='Menu' type='o' access='read'/>"
    "    <method name='ContextMenu'><arg name='x' type='i' direction='in'/><arg name='y' type='i' direction='in'/></method>"
    "    <method name='Activate'><arg name='x' type='i' direction='in'/><arg name='y' type='i' direction='in'/></method>"
    "    <method name='SecondaryActivate'><arg name='x' type='i' direction='in'/><arg name='y' type='i' direction='in'/></method>"
    "    <method name='Scroll'><arg name='delta' type='i' direction='in'/><arg name='orientation' type='s' direction='in'/></method>"
    "    <method name='ProvideXdgActivationToken'><arg name='token' type='s' direction='in'/></method>"
    "    <signal name='NewTitle'/>"
    "    <signal name='NewIcon'/>"
    "    <signal name='NewAttentionIcon'/>"
    "    <signal name='NewOverlayIcon'/>"
    "    <signal name='NewToolTip'/>"
    "    <signal name='NewStatus'><arg name='status' type='s'/></signal>"
    "  </interface>"
    "</node>";

const char kMenuPath[] = "/MenuBar";
const char kMenuInterface[] = "com.canonical.dbusmenu";
const char kMenuXml[] =
    "<node>"
    "  <interface name='com.canonical.dbusmenu'>"
    "    <property name='Version' type='u' access='read'/>"
    "    <property name='TextDirection' type='s' access='read'/>"
    "    <property name='Status' type='s' access='read'/>"
    "    <property name='IconThemePath' type='as' access='read'/>"
    "    <method name='GetLayout'>"
    "      <arg name='parentId' type='i' direction='in'/>"
    "      <arg name='recursionDepth' type='i' direction='in'/>"
    "      <arg name='propertyNames' type='as' direction='in'/>"
    "      <arg name='revision' type='u' direction='out'/>"
    "      <arg name='layout' type='(ia{sv}av)' direction='out'/>"
    "    </method>"
    "    <method name='GetGroupProperties'>"
    "      <arg name='ids' type='ai' direction='in'/>"
    "      <arg name='propertyNames' type='as' direction='in'/>"
    "      <arg name='properties' type='a(ia{sv})' direction='out'/>"
    "    </method>"
    "    <method name='GetProperty'>"
    "      <arg name='id' type='i' direction='in'/>"
    "      <arg name='name' type='s' direction='in'/>"
    "      <arg name='value' type='v' direction='out'/>"
    "    </method>"
    "    <method name='Event'>"
    "      <arg name='id' type='i' direction='in'/>"
    "      <arg name='eventId' type='s' direction='in'/>"
    "      <arg name='data' type='v' direction='in'/>"
    "      <arg name='timestamp' type='u' direction='in'/>"
    "    </method>"
    "    <method name='EventGroup'>"
    "      <arg name='events' type='a(isvu)' direction='in'/>"
    "      <arg name='idErrors' type='ai' direction='out'/>"
    "    </method>"
    "    <method name='AboutToShow'>"
    "      <arg name='id' type='i' direction='in'/>"
    "      <arg name='needUpdate' type='b' direction='out'/>"
    "    </method>"
    "    <method name='AboutToShowGroup'>"
    "      <arg name='ids' type='ai' direction='in'/>"
    "      <arg name='updatesNeeded' type='ai' direction='out'/>"
    "      <arg name='idErrors' type='ai' direction='out'/>"
    "    </method>"
    "    <signal name='ItemsPropertiesUpdated'>"
    "      <arg name='updatedProps' type='a(ia{sv})'/>"
    "      <arg name='removedProps' type='a(ias)'/>"
    "    </signal>"
    "    <signal name='LayoutUpdated'>"
    "      <arg name='revision' type='u'/>"
    "      <arg name='parent' type='i'/>"
    "    </signal>"
    "    <signal name='ItemActivationRequested'>"
    "      <arg name='id' type='i'/>"
    "      <arg name='timestamp' type='u'/>"
    "    </signal>"
    "  </interface>"
    "</node>";

// The session bus, or null when there isn't one (a container, a bare X
// server). GLib isn't left to start one then: its X11 autolaunch would leave a
// bus daemon behind.
GDBusConnection* SessionBus()
{
    static GDBusConnection* bus = nullptr;
    static bool tried = false;
    if (tried)
    {
        return bus;
    }
    tried = true;
    const gchar* address = g_getenv("DBUS_SESSION_BUS_ADDRESS");
    if (!address || !*address)
    {
        const gchar* runtime = g_getenv("XDG_RUNTIME_DIR");
        if (!runtime || !*runtime)
        {
            return nullptr;
        }
        gchar* socket = g_build_filename(runtime, "bus", nullptr);
        const bool exists = g_file_test(socket, G_FILE_TEST_EXISTS);
        g_free(socket);
        if (!exists)
        {
            return nullptr;
        }
    }
    GError* error = nullptr;
    bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
    g_clear_error(&error);
    return bus;
}

// Parsed once and kept for the life of the app.
GDBusInterfaceInfo* InterfaceInfo(const char* xml)
{
    GDBusNodeInfo* node = g_dbus_node_info_new_for_xml(xml, nullptr);
    return node && node->interfaces ? node->interfaces[0] : nullptr;
}

GDBusInterfaceVTable MakeVTable(GDBusInterfaceMethodCallFunc call, GDBusInterfaceGetPropertyFunc get)
{
    GDBusInterfaceVTable vtable;
    std::memset(&vtable, 0, sizeof(vtable));
    vtable.method_call = call;
    vtable.get_property = get;
    return vtable;
}

// GVariant strings must be valid UTF-8.
std::string Utf8(const std::string& text)
{
    if (g_utf8_validate(text.c_str(), -1, nullptr))
    {
        return text;
    }
    gchar* valid = g_utf8_make_valid(text.c_str(), -1);
    const std::string result(valid);
    g_free(valid);
    return result;
}

// Show service: a second copy calls Show on the running one.
std::function<void()>* g_show = nullptr;
guint g_showObject = 0;
guint g_showName = 0;

void ShowCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant*,
              GDBusMethodInvocation* invocation, gpointer)
{
    const bool show = std::strcmp(method, "Show") == 0;
    g_dbus_method_invocation_return_value(invocation, nullptr);
    if (show && g_show && *g_show)
    {
        (*g_show)();
    }
}

// Callbacks get a weak reference to the tray icon's data, so nothing reaches
// it once it's gone.
typedef std::weak_ptr<TrayIconData> DataRef;

gpointer NewRef(const DataRef& data)
{
    return new DataRef(data);
}

void FreeRef(gpointer ref)
{
    delete static_cast<DataRef*>(ref);
}

std::shared_ptr<TrayIconData> Lock(gpointer ref)
{
    return static_cast<DataRef*>(ref)->lock();
}

// A call to the watcher remembers which watcher it went to.
struct WatcherCall
{
    DataRef data;
    guint serial;
};

gpointer NewWatcherCall(const TrayIconData& data)
{
    return new WatcherCall{ data.self, data.serial };
}

// The data, if it's still there and the reply is from the current watcher.
std::shared_ptr<TrayIconData> TakeWatcherCall(gpointer call)
{
    WatcherCall* watcherCall = static_cast<WatcherCall*>(call);
    std::shared_ptr<TrayIconData> data = watcherCall->data.lock();
    const guint serial = watcherCall->serial;
    delete watcherCall;
    return data && data->serial == serial ? data : nullptr;
}

GVariant* PixmapsVariant(const std::vector<Pixmap>& pixmaps)
{
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("a(iiay)"));
    for (const Pixmap& pixmap : pixmaps)
    {
        g_variant_builder_add(&builder, "(ii@ay)", pixmap.width, pixmap.height,
                              g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, pixmap.argb.data(), pixmap.argb.size(), 1));
    }
    return g_variant_builder_end(&builder);
}

// A menu item's properties for the tray (a{sv}).
GVariant* ItemProperties(const TrayIconData::Node& node)
{
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("a{sv}"));
    const MenuItem* item = node.item;
    if (!item || !item->children.empty())
    {
        g_variant_builder_add(&builder, "{sv}", "children-display", g_variant_new_string("submenu"));
    }
    if (item && item->separator)
    {
        g_variant_builder_add(&builder, "{sv}", "type", g_variant_new_string("separator"));
    }
    else if (item)
    {
        // An underscore marks the mnemonic, so real ones are doubled.
        std::string label;
        for (char c : Utf8(item->label))
        {
            if (c == '_')
            {
                label += '_';
            }
            label += c;
        }
        g_variant_builder_add(&builder, "{sv}", "label", g_variant_new_string(label.c_str()));
        // Always said, not only when greyed: Plasma updates the items it
        // keeps only with the properties a new layout has.
        g_variant_builder_add(&builder, "{sv}", "enabled", g_variant_new_boolean(item->enabled ? TRUE : FALSE));
        if (item->toggle)
        {
            g_variant_builder_add(&builder, "{sv}", "toggle-type",
                                  g_variant_new_string(item->toggle == 2 ? "radio" : "checkmark"));
            g_variant_builder_add(&builder, "{sv}", "toggle-state", g_variant_new_int32(item->checked ? 1 : 0));
        }
    }
    return g_variant_builder_end(&builder);
}

// A menu item and, depth levels down (all of them when depth is -1), its
// submenu: (ia{sv}av).
GVariant* Layout(const TrayIconData& data, int id, int depth)
{
    GVariantBuilder children;
    g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
    if (depth != 0)
    {
        for (int child : data.nodes[id].children)
        {
            g_variant_builder_add(&children, "v", Layout(data, child, depth > 0 ? depth - 1 : -1));
        }
    }
    return g_variant_new("(i@a{sv}av)", id, ItemProperties(data.nodes[id]), &children);
}

GVariant* ItemProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* name,
                       GError** error, gpointer ref)
{
    std::shared_ptr<TrayIconData> data = Lock(ref);
    if (!data)
    {
        g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "The tray icon is gone");
        return nullptr;
    }
    if (std::strcmp(name, "Category") == 0)
    {
        return g_variant_new_string("ApplicationStatus");
    }
    if (std::strcmp(name, "Id") == 0)
    {
        return g_variant_new_string("remoteplaywhatever");
    }
    if (std::strcmp(name, "Title") == 0)
    {
        return g_variant_new_string("Remote Play Whatever");
    }
    if (std::strcmp(name, "Status") == 0)
    {
        return g_variant_new_string("Active");
    }
    if (std::strcmp(name, "WindowId") == 0)
    {
        return g_variant_new_int32(0);
    }
    if (std::strcmp(name, "IconPixmap") == 0)
    {
        return PixmapsVariant(data->pixmaps);
    }
    if (std::strcmp(name, "OverlayIconPixmap") == 0 || std::strcmp(name, "AttentionIconPixmap") == 0)
    {
        return PixmapsVariant(std::vector<Pixmap>());
    }
    if (std::strcmp(name, "ToolTip") == 0)
    {
        return g_variant_new("(s@a(iiay)ss)", "", PixmapsVariant(std::vector<Pixmap>()), data->tipTitle.c_str(),
                             data->tipText.c_str());
    }
    if (std::strcmp(name, "ItemIsMenu") == 0)
    {
        return g_variant_new_boolean(FALSE);
    }
    if (std::strcmp(name, "Menu") == 0)
    {
        return g_variant_new_object_path(kMenuPath);
    }
    // IconName, IconThemePath, OverlayIconName, AttentionIconName and
    // AttentionMovieName: none (the tray uses the pixmaps).
    return g_variant_new_string("");
}

void ItemCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant*,
              GDBusMethodInvocation* invocation, gpointer ref)
{
    // A left or middle click brings the window back, and so does a right
    // click on a tray that doesn't show menus; scrolling and activation tokens
    // change nothing.
    const bool show = std::strcmp(method, "Activate") == 0 || std::strcmp(method, "SecondaryActivate") == 0 ||
                      std::strcmp(method, "ContextMenu") == 0;
    g_dbus_method_invocation_return_value(invocation, nullptr);
    std::shared_ptr<TrayIconData> data = Lock(ref);
    if (show && data && data->handlers.activate)
    {
        data->handlers.activate();
    }
}

GVariant* MenuProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* name,
                       GError** error, gpointer)
{
    if (std::strcmp(name, "Version") == 0)
    {
        return g_variant_new_uint32(3);
    }
    if (std::strcmp(name, "TextDirection") == 0)
    {
        return g_variant_new_string("ltr");
    }
    if (std::strcmp(name, "Status") == 0)
    {
        return g_variant_new_string("normal");
    }
    if (std::strcmp(name, "IconThemePath") == 0)
    {
        return g_variant_new_strv(nullptr, 0);
    }
    g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "No property %s", name);
    return nullptr;
}

GVariant* EmptyIntArray()
{
    return g_variant_new_array(G_VARIANT_TYPE_INT32, nullptr, 0);
}

void MenuCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant* parameters,
              GDBusMethodInvocation* invocation, gpointer ref)
{
    std::shared_ptr<TrayIconData> data = Lock(ref);
    if (!data)
    {
        g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.DBus.Error.Failed",
                                                   "The tray icon is gone");
        return;
    }
    // The parameters belong to the invocation, which is gone once it's
    // answered, so everything is read from them first.
    if (std::strcmp(method, "GetLayout") == 0)
    {
        gint32 parent = 0;
        gint32 depth = -1;
        GVariant* names = nullptr;
        g_variant_get(parameters, "(ii@as)", &parent, &depth, &names);
        g_variant_unref(names);
        data->ReadMenu();
        if (parent < 0 || parent >= (gint32)data->nodes.size())
        {
            g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                                  "No menu item %d", (int)parent);
            return;
        }
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(u@(ia{sv}av))", data->revision,
                                                                        Layout(*data, parent, depth)));
    }
    else if (std::strcmp(method, "GetGroupProperties") == 0)
    {
        GVariantIter* ids = nullptr;
        GVariant* names = nullptr;
        g_variant_get(parameters, "(ai@as)", &ids, &names);
        std::vector<gint32> wanted;
        gint32 id = 0;
        while (g_variant_iter_next(ids, "i", &id))
        {
            wanted.push_back(id);
        }
        g_variant_iter_free(ids);
        g_variant_unref(names);
        if (wanted.empty())
        {
            for (size_t i = 0; i < data->nodes.size(); ++i)
            {
                wanted.push_back((gint32)i);
            }
        }
        GVariantBuilder properties;
        g_variant_builder_init(&properties, G_VARIANT_TYPE("a(ia{sv})"));
        for (gint32 item : wanted)
        {
            if (item >= 0 && item < (gint32)data->nodes.size())
            {
                g_variant_builder_add(&properties, "(i@a{sv})", item, ItemProperties(data->nodes[item]));
            }
        }
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(a(ia{sv}))", &properties));
    }
    else if (std::strcmp(method, "GetProperty") == 0)
    {
        gint32 id = 0;
        const gchar* name = nullptr;
        g_variant_get(parameters, "(i&s)", &id, &name);
        GVariant* value = nullptr;
        if (id >= 0 && id < (gint32)data->nodes.size())
        {
            GVariant* properties = g_variant_ref_sink(ItemProperties(data->nodes[id]));
            value = g_variant_lookup_value(properties, name, nullptr);
            g_variant_unref(properties);
        }
        if (!value)
        {
            g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                                  "No property %s for menu item %d", name, (int)id);
            return;
        }
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(v)", value));
        g_variant_unref(value);
    }
    else if (std::strcmp(method, "Event") == 0)
    {
        gint32 id = 0;
        const gchar* event = nullptr;
        GVariant* eventData = nullptr;
        guint32 timestamp = 0;
        g_variant_get(parameters, "(i&s@vu)", &id, &event, &eventData, &timestamp);
        const bool clicked = std::strcmp(event, "clicked") == 0;
        g_variant_unref(eventData);
        g_dbus_method_invocation_return_value(invocation, nullptr);
        if (clicked)
        {
            data->Click(id);
        }
    }
    else if (std::strcmp(method, "EventGroup") == 0)
    {
        GVariantIter* events = nullptr;
        g_variant_get(parameters, "(a(isvu))", &events);
        std::vector<gint32> clicked;
        gint32 id = 0;
        const gchar* event = nullptr;
        GVariant* eventData = nullptr;
        guint32 timestamp = 0;
        while (g_variant_iter_next(events, "(i&s@vu)", &id, &event, &eventData, &timestamp))
        {
            if (std::strcmp(event, "clicked") == 0)
            {
                clicked.push_back(id);
            }
            g_variant_unref(eventData);
        }
        g_variant_iter_free(events);
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(@ai)", EmptyIntArray()));
        for (gint32 item : clicked)
        {
            data->Click(item);
        }
    }
    else if (std::strcmp(method, "AboutToShow") == 0)
    {
        // The menu is read again whenever the tray is about to show it.
        const bool changed = data->ReadMenu();
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(b)", changed ? TRUE : FALSE));
    }
    else if (std::strcmp(method, "AboutToShowGroup") == 0)
    {
        GVariantBuilder needed;
        g_variant_builder_init(&needed, G_VARIANT_TYPE("ai"));
        if (data->ReadMenu())
        {
            g_variant_builder_add(&needed, "i", 0);
        }
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(ai@ai)", &needed, EmptyIntArray()));
    }
    else
    {
        g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.DBus.Error.UnknownMethod", method);
    }
}

void NameAcquired(GDBusConnection*, const gchar*, gpointer ref)
{
    if (std::shared_ptr<TrayIconData> data = Lock(ref))
    {
        data->nameOwned = true;
        data->Register();
    }
}

void NameLost(GDBusConnection*, const gchar*, gpointer ref)
{
    if (std::shared_ptr<TrayIconData> data = Lock(ref))
    {
        ++data->serial;
        data->nameOwned = false;
        data->registering = false;
        data->registered = false;
        data->Report();
    }
}

void WatcherAppeared(GDBusConnection*, const gchar*, const gchar*, gpointer ref)
{
    // Also when a tray starts after the app, or starts again (Plasma
    // restarting): register with it anew.
    if (std::shared_ptr<TrayIconData> data = Lock(ref))
    {
        ++data->serial;
        data->watcherThere = true;
        data->registering = false;
        data->registered = false;
        data->hostThere = false;
        data->Report();
        data->Register();
    }
}

void WatcherVanished(GDBusConnection*, const gchar*, gpointer ref)
{
    if (std::shared_ptr<TrayIconData> data = Lock(ref))
    {
        ++data->serial;
        data->watcherThere = false;
        data->registering = false;
        data->registered = false;
        data->hostThere = false;
        data->Report();
    }
}

void WatcherSignal(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* signal, GVariant*,
                   gpointer ref)
{
    std::shared_ptr<TrayIconData> data = Lock(ref);
    if (!data)
    {
        return;
    }
    // The tray itself (Plasma's panel) coming and going while the watcher
    // stays. Plasma's watcher says a tray is there even when there isn't, so
    // these signals decide; if another tray is still showing the icon, the
    // window merely stays out of it until one registers again.
    if (std::strcmp(signal, "StatusNotifierHostRegistered") == 0)
    {
        data->hostThere = true;
        data->Report();
    }
    else if (std::strcmp(signal, "StatusNotifierHostUnregistered") == 0)
    {
        data->hostThere = false;
        data->Report();
    }
}

void Registered(GObject* source, GAsyncResult* result, gpointer call)
{
    std::shared_ptr<TrayIconData> data = TakeWatcherCall(call);
    GError* error = nullptr;
    GVariant* reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    g_clear_error(&error);
    const bool ok = reply != nullptr;
    if (reply)
    {
        g_variant_unref(reply);
    }
    if (!data)
    {
        return;
    }
    data->registering = false;
    data->registered = ok;
    if (ok)
    {
        data->CheckHost();
    }
    else
    {
        data->Report();
    }
}

void HostChecked(GObject* source, GAsyncResult* result, gpointer call)
{
    std::shared_ptr<TrayIconData> data = TakeWatcherCall(call);
    GError* error = nullptr;
    GVariant* reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    g_clear_error(&error);
    // A watcher that can't say whether a tray shows the icon may have none.
    bool host = false;
    if (reply)
    {
        GVariant* value = nullptr;
        g_variant_get(reply, "(v)", &value);
        if (value && g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN))
        {
            host = g_variant_get_boolean(value) != FALSE;
        }
        if (value)
        {
            g_variant_unref(value);
        }
        g_variant_unref(reply);
    }
    if (data && data->registered)
    {
        data->hostThere = host;
        data->Report();
    }
}

// For telling menus apart: everything the tray shows of them.
void AppendKey(std::string& key, const std::vector<MenuItem>& items)
{
    for (const MenuItem& item : items)
    {
        key += item.separator ? std::string("-") : "+" + item.label;
        key += '\x1f';
        key += std::to_string(item.command);
        key += item.enabled ? 'e' : 'd';
        key += char('0' + item.toggle);
        key += item.checked ? 'c' : 'u';
        key += '[';
        AppendKey(key, item.children);
        key += ']';
    }
}
}

namespace DesktopBus
{
bool TrayIconData::ReadMenu()
{
    std::vector<MenuItem> fresh;
    if (handlers.menu)
    {
        fresh = handlers.menu();
    }
    std::string key;
    AppendKey(key, fresh);
    if (!nodes.empty() && key == menuKey)
    {
        return false;
    }
    menu = std::move(fresh);
    menuKey = key;
    nodes.assign(1, Node());
    Number(menu, 0);
    ++revision;
    return true;
}

void TrayIconData::Number(const std::vector<MenuItem>& items, int parent)
{
    for (const MenuItem& item : items)
    {
        const int id = (int)nodes.size();
        nodes.push_back(Node());
        nodes[id].item = &item;
        nodes[parent].children.push_back(id);
        Number(item.children, id);
    }
}

void TrayIconData::Click(int id)
{
    if (id <= 0 || id >= (int)nodes.size())
    {
        return;
    }
    const MenuItem* item = nodes[id].item;
    if (item && !item->separator && item->children.empty() && item->enabled && handlers.command)
    {
        handlers.command(item->command);
    }
}

void TrayIconData::Register()
{
    if (!bus || !nameOwned || !watcherThere || registering || registered)
    {
        return;
    }
    registering = true;
    g_dbus_connection_call(bus, kWatcherName, kWatcherPath, kWatcherName, "RegisterStatusNotifierItem",
                           g_variant_new("(s)", name.c_str()), nullptr, G_DBUS_CALL_FLAGS_NO_AUTO_START, 5000,
                           nullptr, Registered, NewWatcherCall(*this));
}

void TrayIconData::CheckHost()
{
    g_dbus_connection_call(bus, kWatcherName, kWatcherPath, "org.freedesktop.DBus.Properties", "Get",
                           g_variant_new("(ss)", kWatcherName, "IsStatusNotifierHostRegistered"),
                           G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 5000, nullptr, HostChecked,
                           NewWatcherCall(*this));
}

void TrayIconData::Report()
{
    const bool now = registered && hostThere;
    if (now == usable)
    {
        return;
    }
    usable = now;
    if (handlers.usableChanged)
    {
        handlers.usableChanged();
    }
}

void TrayIconData::Emit(const char* path, const char* interfaceName, const char* signal, GVariant* parameters)
{
    if (bus)
    {
        g_dbus_connection_emit_signal(bus, nullptr, path, interfaceName, signal, parameters, nullptr);
    }
    else if (parameters)
    {
        g_variant_unref(g_variant_ref_sink(parameters));
    }
}

bool HasSessionBus()
{
    return SessionBus() != nullptr;
}

bool InNestedLoop()
{
    // The main loop dispatches at depth 1; a dialog's loop runs inside one of
    // its callbacks.
    return g_main_depth() > 1;
}

bool ShowRunningCopy()
{
    GDBusConnection* bus = SessionBus();
    if (!bus)
    {
        return false;
    }
    GError* error = nullptr;
    GVariant* reply = g_dbus_connection_call_sync(bus, kAppName, kAppPath, kAppName, "Show", nullptr, nullptr,
                                                  G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, nullptr, &error);
    g_clear_error(&error);
    if (!reply)
    {
        return false;
    }
    g_variant_unref(reply);
    return true;
}

void ListenForShow(const std::function<void()>& show)
{
    GDBusConnection* bus = SessionBus();
    static GDBusInterfaceInfo* info = InterfaceInfo(kAppXml);
    static const GDBusInterfaceVTable vtable = MakeVTable(ShowCall, nullptr);
    if (!bus || !info || g_showObject)
    {
        return;
    }
    g_show = new std::function<void()>(show);
    GError* error = nullptr;
    g_showObject = g_dbus_connection_register_object(bus, kAppPath, info, &vtable, nullptr, nullptr, &error);
    g_clear_error(&error);
    if (g_showObject)
    {
        g_showName = g_bus_own_name_on_connection(bus, kAppName, G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE, nullptr,
                                                  nullptr, nullptr, nullptr);
    }
}

void StopListening()
{
    if (g_showName)
    {
        g_bus_unown_name(g_showName);
        g_showName = 0;
    }
    if (g_showObject)
    {
        g_dbus_connection_unregister_object(SessionBus(), g_showObject);
        g_showObject = 0;
    }
    delete g_show;
    g_show = nullptr;
}

bool TrayIcon::Available()
{
    GDBusConnection* bus = SessionBus();
    if (!bus)
    {
        return false;
    }
    GError* error = nullptr;
    GVariant* reply = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                  "org.freedesktop.DBus", "NameHasOwner",
                                                  g_variant_new("(s)", kWatcherName), G_VARIANT_TYPE("(b)"),
                                                  G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, &error);
    g_clear_error(&error);
    if (!reply)
    {
        return false;
    }
    gboolean owned = FALSE;
    g_variant_get(reply, "(b)", &owned);
    g_variant_unref(reply);
    return owned != FALSE;
}

TrayIcon::TrayIcon(const Handlers& handlers) :
    m_data(std::make_shared<TrayIconData>())
{
    TrayIconData& data = *m_data;
    data.self = m_data;
    data.handlers = handlers;
    data.bus = SessionBus();
    static GDBusInterfaceInfo* itemInfo = InterfaceInfo(kItemXml);
    static GDBusInterfaceInfo* menuInfo = InterfaceInfo(kMenuXml);
    static const GDBusInterfaceVTable itemVTable = MakeVTable(ItemCall, ItemProperty);
    static const GDBusInterfaceVTable menuVTable = MakeVTable(MenuCall, MenuProperty);
    if (!data.bus || !itemInfo || !menuInfo)
    {
        return;
    }
    data.name = "org.kde.StatusNotifierItem-" + std::to_string((long)getpid()) + "-1";
    data.ReadMenu();
    GError* error = nullptr;
    data.itemObject = g_dbus_connection_register_object(data.bus, kItemPath, itemInfo, &itemVTable, NewRef(m_data),
                                                        FreeRef, &error);
    g_clear_error(&error);
    data.menuObject = g_dbus_connection_register_object(data.bus, kMenuPath, menuInfo, &menuVTable, NewRef(m_data),
                                                        FreeRef, &error);
    g_clear_error(&error);
    if (!data.itemObject || !data.menuObject)
    {
        return;
    }
    // The tray (Plasma's, say) coming and going.
    data.watcherSignals = g_dbus_connection_signal_subscribe(data.bus, kWatcherName, kWatcherName, nullptr,
                                                             kWatcherPath, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
                                                             WatcherSignal, NewRef(m_data), FreeRef);
    data.nameOwner = g_bus_own_name_on_connection(data.bus, data.name.c_str(), G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,
                                                  NameAcquired, NameLost, NewRef(m_data), FreeRef);
    data.watcherWatch = g_bus_watch_name_on_connection(data.bus, kWatcherName, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                                       WatcherAppeared, WatcherVanished, NewRef(m_data), FreeRef);
}

TrayIcon::~TrayIcon()
{
    TrayIconData& data = *m_data;
    // Nothing calls the handlers (and so the app) from now on.
    data.handlers = Handlers();
    if (data.watcherWatch)
    {
        g_bus_unwatch_name(data.watcherWatch);
    }
    if (data.nameOwner)
    {
        g_bus_unown_name(data.nameOwner);
    }
    if (data.watcherSignals)
    {
        g_dbus_connection_signal_unsubscribe(data.bus, data.watcherSignals);
    }
    if (data.itemObject)
    {
        g_dbus_connection_unregister_object(data.bus, data.itemObject);
    }
    if (data.menuObject)
    {
        g_dbus_connection_unregister_object(data.bus, data.menuObject);
    }
}

bool TrayIcon::Usable() const
{
    return m_data->usable;
}

void TrayIcon::SetIcon(const std::vector<Pixmap>& pixmaps)
{
    m_data->pixmaps = pixmaps;
    m_data->Emit(kItemPath, kItemInterface, "NewIcon", nullptr);
}

void TrayIcon::SetToolTip(const std::string& title, const std::string& text)
{
    const std::string validTitle = Utf8(title);
    const std::string validText = Utf8(text);
    if (validTitle == m_data->tipTitle && validText == m_data->tipText)
    {
        return;
    }
    m_data->tipTitle = validTitle;
    m_data->tipText = validText;
    m_data->Emit(kItemPath, kItemInterface, "NewToolTip", nullptr);
}

void TrayIcon::MenuChanged()
{
    if (m_data->ReadMenu())
    {
        m_data->Emit(kMenuPath, kMenuInterface, "LayoutUpdated", g_variant_new("(ui)", m_data->revision, 0));
    }
}
}

#endif // __WXGTK__

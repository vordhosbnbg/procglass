#include "app/PlasmaTray.hpp"

#include <cstdio>
#include <cstring>

namespace procglass {
namespace {
constexpr char watcherName[] = "org.kde.StatusNotifierWatcher";
constexpr char itemInterface[] = "org.kde.StatusNotifierItem";
constexpr char itemPath[] = "/StatusNotifierItem";
constexpr char menuPath[] = "/MenuBar";
constexpr char itemXml[] = R"xml(<node><interface name="org.kde.StatusNotifierItem">
<property name="Category" type="s" access="read"/><property name="Id" type="s" access="read"/>
<property name="Title" type="s" access="read"/><property name="Status" type="s" access="read"/>
<property name="IconName" type="s" access="read"/><property name="IconPixmap" type="a(iiay)" access="read"/>
<property name="Menu" type="o" access="read"/><property name="ItemIsMenu" type="b" access="read"/>
<method name="Activate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
<method name="SecondaryActivate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
<signal name="NewIcon"/>
</interface></node>)xml";
} // namespace

PlasmaTray::PlasmaTray(std::span<const TrayGraph> graphs, TrayHandler handler, void* context)
    : graphs_(graphs), handler_(handler), context_(context), menu_(handler, context) {}

PlasmaTray::~PlasmaTray() {
    g_clear_object(&watcher_);
    if (object_) {
        g_dbus_connection_unregister_object(bus_, object_);
    }

    g_clear_pointer(&node_, g_dbus_node_info_unref);
    g_clear_object(&bus_);
}

GVariant* PlasmaTray::property(const char* name) const {
    if (std::strcmp(name, "IconPixmap") == 0) {
        GVariantBuilder entries;
        g_variant_builder_init(&entries, G_VARIANT_TYPE("a(iiay)"));
        for (const auto& graph : graphs_) {
            const auto pixels = graph.pixels();
            auto* bytes = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, pixels.data(), pixels.size_bytes(), 1);
            g_variant_builder_add(&entries, "(ii@ay)", graph.extent(), graph.extent(), bytes);
        }
        return g_variant_builder_end(&entries);
    }
    if (std::strcmp(name, "ItemIsMenu") == 0)
        return g_variant_new_boolean(false);
    if (std::strcmp(name, "Menu") == 0)
        return g_variant_new_object_path(menuPath);
    if (std::strcmp(name, "Category") == 0)
        return g_variant_new_string("SystemServices");
    if (std::strcmp(name, "Status") == 0)
        return g_variant_new_string("Active");
    if (std::strcmp(name, "Title") == 0)
        return g_variant_new_string("ProcGlass");
    if (std::strcmp(name, "Id") == 0)
        return g_variant_new_string("procglass");
    return g_variant_new_string("");
}

void PlasmaTray::setAvailable(bool available) {
    const bool lost = available_ && !available;
    available_ = available;
    if (lost)
        handler_(context_, TrayAction::hostLost);
}

void PlasmaTray::registerWithHost() {
    g_autofree gchar* owner = g_dbus_proxy_get_name_owner(watcher_);
    if (!owner) {
        setAvailable(false);
        return;
    }
    // Query the current owner. A restarted watcher invalidates the previous registration.
    g_autoptr(GVariant) result =
        g_dbus_connection_call_sync(bus_, owner, "/StatusNotifierWatcher", "org.freedesktop.DBus.Properties", "Get",
                                    g_variant_new("(ss)", watcherName, "IsStatusNotifierHostRegistered"),
                                    G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, nullptr, nullptr);
    if (!result) {
        setAvailable(false);
        return;
    }
    g_autoptr(GVariant) registered = nullptr;
    g_variant_get(result, "(v)", &registered);
    if (!g_variant_get_boolean(registered)) {
        setAvailable(false);
        return;
    }
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
        bus_, owner, "/StatusNotifierWatcher", watcherName, "RegisterStatusNotifierItem",
        g_variant_new("(s)", itemPath), G_VARIANT_TYPE_UNIT, G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, nullptr, nullptr);
    setAvailable(reply != nullptr);
}

bool PlasmaTray::start() {
    g_autoptr(GError) error = nullptr;
    bus_ = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
    if (!bus_) {
        std::fprintf(stderr, "Session bus: %s\n", error->message);
        return false;
    }
    node_ = g_dbus_node_info_new_for_xml(itemXml, &error);
    if (!node_)
        return false;
    static const GDBusInterfaceVTable methods{
        .method_call =
            [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant*,
               GDBusMethodInvocation* invocation, gpointer data) {
                auto& tray = *static_cast<PlasmaTray*>(data);
                g_dbus_method_invocation_return_value(invocation, nullptr);
                tray.handler_(tray.context_, TrayAction::open);
            },
        .get_property = [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* name, GError**,
                           gpointer data) { return static_cast<PlasmaTray*>(data)->property(name); },
        .set_property = nullptr,
        .padding = {}};
    object_ = g_dbus_connection_register_object(bus_, itemPath, node_->interfaces[0], &methods, this, nullptr, &error);
    if (!object_) {
        std::fprintf(stderr, "Tray item: %s\n", error->message);
        return false;
    }
    if (!menu_.publish(bus_))
        return false;
    watcher_ = g_dbus_proxy_new_sync(bus_, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, nullptr, watcherName,
                                     "/StatusNotifierWatcher", watcherName, nullptr, &error);
    if (!watcher_)
        return false;
    g_signal_connect(watcher_, "notify::g-name-owner", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer data) {
                         static_cast<PlasmaTray*>(data)->registerWithHost();
                     }),
                     this);
    g_signal_connect(watcher_, "g-signal",
                     G_CALLBACK(+[](GDBusProxy*, gchar*, gchar* signal, GVariant*, gpointer data) {
                         if (std::strcmp(signal, "StatusNotifierHostRegistered") == 0 ||
                             std::strcmp(signal, "StatusNotifierHostUnregistered") == 0)
                             static_cast<PlasmaTray*>(data)->registerWithHost();
                     }),
                     this);
    registerWithHost();
    return available_;
}

void PlasmaTray::publish() {
    if (available_)
        g_dbus_connection_emit_signal(bus_, nullptr, itemPath, itemInterface, "NewIcon", nullptr, nullptr);
}
} // namespace procglass

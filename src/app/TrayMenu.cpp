#include "app/TrayMenu.hpp"
#include <cstring>
#include <initializer_list>

namespace procglass {
namespace {
constexpr char xml[] = R"xml(<node><interface name="com.canonical.dbusmenu">
<property name="Version" type="u" access="read"/>
<property name="TextDirection" type="s" access="read"/>
<property name="Status" type="s" access="read"/>
<property name="IconThemePath" type="as" access="read"/>
<method name="GetLayout"><arg type="i" direction="in"/><arg type="i" direction="in"/><arg type="as" direction="in"/>
<arg type="u" direction="out"/><arg type="(ia{sv}av)" direction="out"/></method>
<method name="AboutToShow"><arg type="i" direction="in"/><arg type="b" direction="out"/></method>
<method name="AboutToShowGroup"><arg type="ai" direction="in"/><arg type="ai" direction="out"/><arg type="ai" direction="out"/></method>
<method name="GetGroupProperties"><arg type="ai" direction="in"/><arg type="as" direction="in"/><arg type="a(ia{sv})" direction="out"/></method>
<method name="GetProperty"><arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>
<method name="Event"><arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="in"/><arg type="u" direction="in"/></method>
<method name="EventGroup"><arg type="a(isvu)" direction="in"/><arg type="ai" direction="out"/></method>
</interface></node>)xml";
constexpr int openId = 1, quitId = 2;
bool valid(int id) {
    return id >= 0 && id <= quitId;
}

GVariant* itemProperties(int id, GVariant* names) {
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    const char* key = id ? "label" : "children-display";
    bool include = g_variant_n_children(names) == 0;
    GVariantIter iter;
    g_variant_iter_init(&iter, names);
    const char* name;
    while (g_variant_iter_next(&iter, "&s", &name))
        include |= std::strcmp(name, key) == 0;
    if (include)
        g_variant_builder_add(&props, "{sv}", key,
                              g_variant_new_string(id == 0        ? "submenu"
                                                   : id == openId ? "Open"
                                                                  : "Quit"));
    return g_variant_builder_end(&props);
}
GVariant* layout(int id, int depth, GVariant* names) {
    GVariantBuilder children;
    g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
    if (id == 0 && depth != 0) {
        for (int child : {openId, quitId})
            g_variant_builder_add(&children, "v", layout(child, 0, names));
    }
    return g_variant_new("(i@a{sv}@av)", id, itemProperties(id, names), g_variant_builder_end(&children));
}
} // namespace
TrayMenu::~TrayMenu() {
    if (object_)
        g_dbus_connection_unregister_object(bus_, object_);
    g_clear_object(&bus_);
}

bool TrayMenu::publish(GDBusConnection* bus) {
    static const GDBusInterfaceVTable api{
        .method_call = [](GDBusConnection*, const char*, const char*, const char*, const char* method, GVariant* args,
                          GDBusMethodInvocation* invocation,
                          void* data) { static_cast<TrayMenu*>(data)->handle(method, args, invocation); },
        .get_property =
            [](GDBusConnection*, const char*, const char*, const char*, const char* name, GError**, void*) {
                if (std::strcmp(name, "Version") == 0)
                    return g_variant_new_uint32(3);
                if (std::strcmp(name, "Status") == 0)
                    return g_variant_new_string("normal");
                if (std::strcmp(name, "TextDirection") == 0)
                    return g_variant_new_string("ltr");
                return g_variant_new_strv(nullptr, 0);
            },
        .set_property = nullptr,
        .padding = {}};
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(xml, nullptr);
    object_ = g_dbus_connection_register_object(bus, "/MenuBar", node->interfaces[0], &api, this, nullptr, nullptr);
    if (object_)
        bus_ = G_DBUS_CONNECTION(g_object_ref(bus));
    return object_ != 0;
}

void TrayMenu::handle(const char* method, GVariant* args, GDBusMethodInvocation* invocation) {
    GVariant* reply = nullptr;
    auto activate = [&](GVariant* event) {
        gint32 id;
        const char* name;
        g_variant_get_child(event, 0, "i", &id);
        g_variant_get_child(event, 1, "&s", &name);
        if (valid(id) && id && std::strcmp(name, "clicked") == 0)
            handler_(context_, id == openId ? TrayAction::open : TrayAction::quit);
        return id;
    };
    if (std::strcmp(method, "GetLayout") == 0) {
        int id, depth;
        g_autoptr(GVariant) names = nullptr;
        g_variant_get(args, "(ii@as)", &id, &depth, &names);
        if (valid(id))
            reply = g_variant_new("(u@(ia{sv}av))", 1u, layout(id, depth, names));
    } else if (std::strcmp(method, "AboutToShow") == 0) {
        reply = g_variant_new("(b)", false);
    } else if (std::strcmp(method, "AboutToShowGroup") == 0) {
        reply = g_variant_new("(aiai)", nullptr, nullptr);
    } else if (std::strcmp(method, "GetGroupProperties") == 0) {
        g_autoptr(GVariant) ids = g_variant_get_child_value(args, 0);
        g_autoptr(GVariant) names = g_variant_get_child_value(args, 1);
        GVariantBuilder result;
        g_variant_builder_init(&result, G_VARIANT_TYPE("a(ia{sv})"));
        if (!g_variant_n_children(ids)) {
            for (int id = 0; id <= quitId; ++id)
                g_variant_builder_add(&result, "(i@a{sv})", id, itemProperties(id, names));
        } else {
            GVariantIter iter;
            g_variant_iter_init(&iter, ids);
            int id;
            while (g_variant_iter_next(&iter, "i", &id))
                if (valid(id))
                    g_variant_builder_add(&result, "(i@a{sv})", id, itemProperties(id, names));
        }
        reply = g_variant_new("(@a(ia{sv}))", g_variant_builder_end(&result));
    } else if (std::strcmp(method, "GetProperty") == 0) {
        int id;
        const char* key;
        g_variant_get(args, "(i&s)", &id, &key);
        g_autoptr(GVariant) names = g_variant_ref_sink(g_variant_new_strv(&key, 1));
        g_autoptr(GVariant) props = g_variant_ref_sink(itemProperties(id, names));
        g_autoptr(GVariant) value = g_variant_lookup_value(props, key, nullptr);
        if (valid(id) && value)
            reply = g_variant_new("(v)", value);
    } else if (std::strcmp(method, "EventGroup") == 0) {
        g_autoptr(GVariant) events = g_variant_get_child_value(args, 0);
        GVariantBuilder errors;
        g_variant_builder_init(&errors, G_VARIANT_TYPE("ai"));
        for (gsize i = 0; i < g_variant_n_children(events); ++i) {
            g_autoptr(GVariant) e = g_variant_get_child_value(events, i);
            const auto id = activate(e);
            if (!valid(id))
                g_variant_builder_add(&errors, "i", id);
        }
        reply = g_variant_new("(@ai)", g_variant_builder_end(&errors));
    } else if (std::strcmp(method, "Event") == 0 && valid(activate(args))) {
        reply = g_variant_new("()");
    }
    if (reply)
        g_dbus_method_invocation_return_value(invocation, reply);
    else
        g_dbus_method_invocation_return_dbus_error(invocation, "com.canonical.dbusmenu.InvalidMenuitem",
                                                   "Unknown menu item or property");
}
} // namespace procglass

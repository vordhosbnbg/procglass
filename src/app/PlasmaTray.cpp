#include "app/PlasmaTray.hpp"

#include "app/ContributorName.hpp"
#include "app/GpuReadout.hpp"
#include "app/MetricFormat.hpp"
#include "app/TrayGraph.hpp"
#include "app/TrayReadings.hpp"
#include "core/WorkloadRanking.hpp"

#include <charconv>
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
<property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
<signal name="NewIcon"/><signal name="NewTitle"/><signal name="NewToolTip"/>
</interface></node>)xml";
int trayExtent() {
    if (const char* value = g_getenv("PROCGLASS_TRAY_PIXELS")) {
        const std::string_view text{value};
        int extent{};
        const auto result = std::from_chars(text.data(), text.data() + text.size(), extent);
        if (result.ec == std::errc{} && result.ptr == text.data() + text.size() && extent >= TrayGraph::minExtent &&
            extent <= TrayGraph::maxExtent)
            return extent;
    }
    return TrayGraph::defaultExtent;
}
using namespace std::chrono_literals;
constexpr auto contributorNameLimit = ContributorName::capacity;
using ContributorLines = std::array<char, 2 * (48 + 3 * (contributorNameLimit + Label{}.size() + 4))>;
ContributorLines formatContributors(const WorkloadHistory& work, const HoverContributors& ranking,
                                    const ContributorList& ranked, unsigned count, TrayReading reading,
                                    const ContributorList* memory, bool showSwap) {
    ContributorLines lines{};
    auto* out = lines.data();
    const auto append = [&](const ContributorList& ranked, const char* heading) {
        if (heading && !ranked.rows(count).empty())
            out +=
                std::snprintf(out, lines.data() + lines.size() - out, "%s%s", out == lines.data() ? "" : "\n", heading);
        ContributorName label;
        for (const auto& entry : ranked.rows(count)) {
            auto name = label.format(work, ranking, entry.subject.slot).substr(0, contributorNameLimit);
            const char* valid = name.data();
            if (!name.empty() && !g_utf8_validate(name.data(), name.size(), &valid))
                name = name.substr(0, valid - name.data());
            if (name.empty())
                name = "Process";
            if (out != lines.data())
                *out++ = '\n';
            for (const auto ch : name)
                *out++ = (static_cast<unsigned char>(ch) < 32 || ch == '<' || ch == '>') ? ' ' : ch;
            const auto formatted =
                formatValue(reading.cpuCapacity > 0 ? entry.amount / reading.cpuCapacity : entry.amount, reading.unit);
            const auto len =
                showSwap ? std::snprintf(
                               out, lines.data() + lines.size() - out, " - RSS %s · Swap%s %s", formatted.data(),
                               ranking.memory().estimated() ? " ≈" : "",
                               formatValue(ranking.memory().value(entry.subject.slot, MemoryMetric::swap), Unit::bytes)
                                   .data())
                         : std::snprintf(out, lines.data() + lines.size() - out, " - %s", formatted.data());
            out += std::min<std::ptrdiff_t>(len, lines.data() + lines.size() - out - 1);
        }
    };
    append(ranked, memory ? "Execution · SM activity" : nullptr);
    if (memory)
        append(*memory, "DRAM BW · memory activity");
    return lines;
}
} // namespace

struct PlasmaTray::Item {
    Item(std::optional<GraphSpec> key, TrayHandler callback, void* data, bool light)
        : spec(std::move(key)), handler(callback), context(data), menu(callback, data) {
        if (!spec)
            return;
        id = spec->resource == Resource::cpu ? "procglass" : "procglass-" + std::string(resourceLabel(spec->resource));
        if (!spec->device.empty())
            id += "=" + spec->device;
        graph.emplace(trayExtent(), spec->resource, light);
        std::snprintf(tooltipTitle.data(), tooltipTitle.size(), "%s n/a", resourceLabel(spec->resource));
    }
    ~Item() {
        if (bus) {
            if (object)
                g_dbus_connection_unregister_object(bus.get(), object);
            // The watcher removes this item when its connection leaves the bus.
            g_dbus_connection_close_sync(bus.get(), nullptr, nullptr);
        }
    }
    bool registerWith(const char* owner, const char* address, GDBusInterfaceInfo* interface);
    GVariant* property(const char* name) const;
    void signal(const char* name) const {
        if (bus && !registeredOwner.empty())
            g_dbus_connection_emit_signal(bus.get(), nullptr, itemPath, itemInterface, name, nullptr, nullptr);
    }
    void updateSource(GraphRow source, const DeviceNames& devices);
    std::optional<GraphSpec> spec;
    GraphRow row;
    std::string id{"procglass-launcher"}, title{"ProcGlass"}, registeredOwner;
    std::optional<TrayGraph> graph;
    ContributorScope scope;
    HoverContributors ranking;
    std::array<char, 64> tooltipTitle{};
    ContributorLines tooltipDetails{};
    bool tooltipChanged{};
    TrayHandler handler;
    void* context;
    struct UnrefConnection {
        void operator()(GDBusConnection* connection) const {
            g_object_unref(connection);
        }
    };
    std::unique_ptr<GDBusConnection, UnrefConnection> bus;
    TrayMenu menu;
    guint object{};
    bool retained{};
};

PlasmaTray::PlasmaTray(TrayHandler handler, void* context) : handler_(handler), context_(context) {}

PlasmaTray::~PlasmaTray() {
    g_clear_object(&watcher_);
    items_.clear();
    g_clear_pointer(&node_, g_dbus_node_info_unref);
    g_clear_pointer(&address_, g_free);
    g_clear_object(&bus_);
}

GVariant* PlasmaTray::Item::property(const char* name) const {
    if (std::strcmp(name, "IconPixmap") == 0) {
        if (!graph)
            return g_variant_new_array(G_VARIANT_TYPE("(iiay)"), nullptr, 0);
        const auto pixels = graph->pixels();
        auto* bytes = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, pixels.data(), pixels.size_bytes(), 1);
        auto* bitmap = g_variant_new("(ii@ay)", graph->extent(), graph->extent(), bytes);
        return g_variant_new_array(G_VARIANT_TYPE("(iiay)"), &bitmap, 1);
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
        return g_variant_new_string(title.c_str());
    if (std::strcmp(name, "Id") == 0)
        return g_variant_new_string(id.c_str());
    if (std::strcmp(name, "IconName") == 0)
        return g_variant_new_string(spec ? "" : "utilities-system-monitor");
    if (std::strcmp(name, "ToolTip") == 0)
        return g_variant_new("(s@a(iiay)ss)", "", g_variant_new_array(G_VARIANT_TYPE("(iiay)"), nullptr, 0),
                             spec ? tooltipTitle.data() : "Show or hide the overview", tooltipDetails.data());
    return g_variant_new_string("");
}

void PlasmaTray::setAvailable(bool available) {
    const bool lost = available_ && !available;
    if (!available)
        needsHardware_ = false;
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
    bool available = false;
    needsHardware_ = false;
    for (const auto& item : items_) {
        if (!item->retained || !item->registerWith(owner, address_, node_->interfaces[0]))
            continue;
        available = true;
        needsHardware_ |= item->spec && item->row.resource != Resource::cpu;
    }
    setAvailable(available);
}

bool PlasmaTray::Item::registerWith(const char* owner, const char* address, GDBusInterfaceInfo* interface) {
    if (registeredOwner == owner)
        return true;
    g_autoptr(GError) error = nullptr;
    if (!bus) {
        constexpr auto flags = static_cast<GDBusConnectionFlags>(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                                                 G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION);
        bus.reset(g_dbus_connection_new_for_address_sync(address, flags, nullptr, nullptr, &error));
        if (!bus) {
            std::fprintf(stderr, "Tray connection: %s\n", error->message);
            return false;
        }
        static const GDBusInterfaceVTable methods{
            .method_call =
                [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant*,
                   GDBusMethodInvocation* invocation, gpointer data) {
                    auto& item = *static_cast<Item*>(data);
                    g_dbus_method_invocation_return_value(invocation, nullptr);
                    item.handler(item.context, TrayAction::toggleWindow);
                },
            .get_property = [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* name, GError**,
                               gpointer data) { return static_cast<Item*>(data)->property(name); },
            .set_property = nullptr,
            .padding = {}};
        object = g_dbus_connection_register_object(bus.get(), itemPath, interface, &methods, this, nullptr, &error);
        if (!object || !menu.publish(bus.get())) {
            if (error)
                std::fprintf(stderr, "Tray item: %s\n", error->message);
            if (object)
                g_dbus_connection_unregister_object(bus.get(), std::exchange(object, 0));
            bus.reset();
            return false;
        }
    }
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
        bus.get(), owner, "/StatusNotifierWatcher", watcherName, "RegisterStatusNotifierItem",
        g_variant_new("(s)", itemPath), G_VARIANT_TYPE_UNIT, G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, nullptr, nullptr);
    if (!reply)
        return false;
    registeredOwner = owner;
    return true;
}

bool PlasmaTray::start() {
    g_autoptr(GError) error = nullptr;
    bus_ = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
    if (!bus_) {
        std::fprintf(stderr, "Session bus: %s\n", error->message);
        return false;
    }
    address_ = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SESSION, nullptr, &error);
    if (!address_)
        return false;
    node_ = g_dbus_node_info_new_for_xml(itemXml, &error);
    if (!node_)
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

void PlasmaTray::Item::updateSource(GraphRow source, const DeviceNames& devices) {
    if (graph && (row.slot != source.slot || row.monitor != source.monitor))
        graph->reset();
    row = source;
    const bool primaryDisk = row.resource == Resource::disk && row.slot < devices.disks.size() &&
                             devices.disks[row.slot].name == devices.disk;
    scope = {row.resource,
             {},
             {},
             usesGpuAdapter(row.resource) || row.resource == Resource::network ||
                     (row.resource == Resource::disk && !primaryDisk)
                 ? row.slot
                 : primaryIoDevice};
    scope.gpuBuffers = row.showsBuffers();
    std::string nextTitle = "ProcGlass · ";
    nextTitle += row.label();
    const auto appendDevice = [&](const std::string& name) { nextTitle += " · " + name; };
    if (usesGpuAdapter(row.resource) && row.slot < devices.gpus.size())
        appendDevice(devices.gpus[row.slot].label);
    if (row.resource == Resource::disk && row.slot < devices.disks.size())
        appendDevice(devices.disks[row.slot].name);
    if (row.resource == Resource::network && row.slot < devices.interfaces.size())
        appendDevice(devices.interfaces[row.slot].name);
    if (title != nextTitle) {
        title = std::move(nextTitle);
        signal("NewTitle");
    }
}

void PlasmaTray::configure(const DesktopPreferences& preferences, const DeviceNames& devices, unsigned adapter) {
    for (const auto& item : items_)
        item->retained = false;
    const auto retain = [&](Resource resource, std::string_view device, bool launcher) -> Item& {
        auto existing = std::ranges::find_if(items_, [&](const auto& item) {
            return launcher ? !item->spec
                            : item->spec && item->spec->resource == resource && item->spec->device == device;
        });
        if (existing == items_.end()) {
            auto key = launcher ? std::nullopt : std::optional(GraphSpec{resource, std::string(device)});
            items_.push_back(std::make_unique<Item>(std::move(key), handler_, context_, light_));
            existing = std::prev(items_.end());
        }
        (*existing)->retained = true;
        return **existing;
    };
    const auto resolved = resolveGraphs(preferences.graphs, devices, adapter);
    bool hasGraph = false;
    for (unsigned i = 0; i < resolved.count; ++i) {
        const auto row = resolved.rows[i];
        const std::string_view device =
            preferences.graphs.rows ? (*preferences.graphs.rows)[i].device : std::string_view{};
        if (!preferences.trayEnabled(row.resource, device))
            continue;
        retain(row.resource, device, false).updateSource(row, devices);
        hasGraph = true;
    }
    if (!hasGraph)
        retain(Resource::cpu, {}, true);
    // Keep the surviving icons' identities and connect replacements before retiring the old ones.
    if (watcher_)
        registerWithHost();
    std::erase_if(items_, [](const auto& item) { return !item->retained; });
}

void PlasmaTray::setLightTheme(bool light) {
    if (std::exchange(light_, light) == light)
        return;
    for (const auto& item : items_) {
        if (item->graph) {
            item->graph->setLightTheme(light);
            if (available_)
                item->signal("NewIcon");
        }
    }
}

bool PlasmaTray::tooltipsDue(Milliseconds end, bool refresh) const {
    return available_ && !items_.empty() && items_.front()->graph && (refresh || end >= nextTooltips_);
}

void PlasmaTray::refreshTooltips(const CpuHistory& cpu, const HardwareHistory& hardware, Milliseconds end,
                                 const WorkloadHistory* workloads, unsigned count) {
    nextTooltips_ = (end / 1s + 1) * 1s;
    for (const auto& item : items_) {
        if (!item->graph || item->registeredOwner.empty())
            continue;
        const auto reading = latestReading(cpu, hardware, item->row, end);
        std::array<char, 64> heading{};
        const bool counters = item->row.resource == Resource::gpu && hardware.usingGpuCounters(item->row.slot);
        const bool activity = item->row.showsActivity();
        const auto* title = activity   ? (item->row.monitor == GpuMonitor::clock ? "GPU clock" : "Busiest GPU engine")
                            : counters ? "GPU execution"
                                       : item->row.label();
        std::snprintf(heading.data(), heading.size(), "%s %s", title, formatValue(reading.value, reading.unit).data());
        if (item->row.resource == Resource::memory) {
            const auto* sample = hardware.at(end - 1ms);
            if (sample && sample->end == end && std::isfinite(sample->swapUsedAtEnd))
                std::snprintf(heading.data(), heading.size(), "RAM %s · Swap %s / %s",
                              formatValue(reading.value, reading.unit).data(),
                              formatValue(sample->swapUsedAtEnd, Unit::bytes).data(),
                              formatValue(sample->swapTotalAtEnd, Unit::bytes).data());
        }
        ContributorLines details{};
        // Per-process busy time is not a share of the device instruction rate.
        if (activity) {
            const auto* entry = hardware.liveActivity(item->row.slot, end - 1ms);
            visitGpuFields(entry, true, [&](const char* name, const Label& value) {
                const auto used = std::strlen(details.data());
                std::snprintf(details.data() + used, details.size() - used, "%s%s  %s", used ? "\n" : "", name,
                              value.data());
            });
            if (item->row.monitor == GpuMonitor::clock) {
                const auto used = std::strlen(details.data());
                std::snprintf(details.data() + used, details.size() - used, "%sEngine counters unavailable",
                              used ? "\n" : "");
            }
        } else if (count && workloads && std::isfinite(reading.value) &&
                   (item->row.resource != Resource::cpu || reading.cpuCapacity > 0))
            if (const auto* ranked = trayContributors(item->ranking, *workloads, item->scope, end)) {
                const auto* memory = counters ? trayContributors(item->ranking, *workloads, item->scope, end,
                                                                 ClientMetric::memoryActivity)
                                              : nullptr;
                details = formatContributors(*workloads, item->ranking, *ranked, count, reading, memory,
                                             item->row.resource == Resource::memory && hardware.hasSwap() &&
                                                 item->ranking.memory().observed(MemoryMetric::swap).count());
                if (ranked->partial &&
                    (item->row.resource == Resource::disk || item->row.resource == Resource::network)) {
                    const auto used = std::strlen(details.data());
                    std::snprintf(details.data() + used, details.size() - used, "%sPartial process coverage",
                                  used ? "\n" : "");
                }
            }
        if (item->row.showsBuffers()) {
            const auto used = std::strlen(details.data());
            std::snprintf(details.data() + used, details.size() - used, "%s%s", used ? "\n" : "",
                          workloads ? "Visible clients in system RAM · shared buffers may repeat"
                                    : "Requires workload capture");
        }
        item->tooltipChanged = heading != item->tooltipTitle || details != item->tooltipDetails;
        item->tooltipTitle = heading;
        item->tooltipDetails = details;
    }
}

void PlasmaTray::update(const CpuHistory& cpu, const HardwareHistory& hardware, Milliseconds end) {
    if (!available_)
        return;
    for (const auto& item : items_) {
        if (!item->graph || item->registeredOwner.empty())
            continue;
        const bool advanced = item->row.resource == Resource::cpu ? item->graph->advance(cpu, end)
                                                                  : item->graph->advance(hardware, item->row, end);
        if (advanced)
            item->signal("NewIcon");
        else if (item->tooltipChanged)
            item->signal("NewToolTip");
        item->tooltipChanged = false;
    }
}
} // namespace procglass

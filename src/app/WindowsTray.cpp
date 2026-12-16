#include "app/WindowsTray.hpp"
#include "app/ContributorName.hpp"
#include "app/TrayGraph.hpp"
#include "app/TrayReadings.hpp"
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
#include "collect/windows/AdaReplay.hpp"
#endif
#include "collect/windows/NativeHandle.hpp"

#include <shellapi.h>

#include <SDL3/SDL_events.h>

#include <array>
#include <cstdio>

namespace procglass {
namespace {
constexpr wchar_t trayClass[] = L"ProcGlass.NotificationArea";
constexpr wchar_t activationName[] = L"org.procglass.ProcGlass.OpenTimeline.v1";
constexpr UINT notifyMessage = WM_APP + 1;
constexpr auto registrationGrace = 5s;
bool shellNotify(DWORD command, NOTIFYICONDATAW& data) {
    return Shell_NotifyIconW(command, &data) != FALSE;
}
constexpr int iconExtent = 32;
constexpr UINT openCommand = 1, quitCommand = 2;
struct DestroyOwnedIcon {
    void operator()(HICON handle) const noexcept {
        DestroyIcon(handle);
    }
};
using Icon = std::unique_ptr<std::remove_pointer_t<HICON>, DestroyOwnedIcon>;

Icon graphIcon(const TrayGraph& graph) {
    BITMAPINFO description{};
    description.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    description.bmiHeader.biWidth = iconExtent;
    description.bmiHeader.biHeight = -iconExtent; // Top-down BGRA for the icon DIB.
    description.bmiHeader.biPlanes = 1;
    description.bmiHeader.biBitCount = 32;
    void* bits{};
    const auto color = CreateDIBSection(nullptr, &description, DIB_RGB_COLORS, &bits, nullptr, 0);
    const std::array<std::uint32_t, iconExtent> zeros{};
    const auto mask = CreateBitmap(iconExtent, iconExtent, 1, 1, zeros.data());
    Icon icon;
    if (color && mask && bits) {
        auto* pixel = static_cast<std::uint32_t*>(bits);
        for (const auto& argb : graph.pixels())
            *pixel++ = (std::uint32_t{argb[0]} << 24) | (std::uint32_t{argb[1]} << 16) | (std::uint32_t{argb[2]} << 8) |
                       argb[3];
        ICONINFO info{TRUE, 0, 0, mask, color};
        icon.reset(CreateIconIndirect(&info));
    }
    if (mask)
        DeleteObject(mask);
    if (color)
        DeleteObject(color);
    return icon;
}

void appendTooltip(std::array<wchar_t, 128>& buffer, std::string_view text) {
    const auto end = std::ranges::find(buffer, L'\0');
    const auto spare = buffer.end() - end - 1;
    if (spare <= 0 || text.empty())
        return;
    std::array<wchar_t, 128> wide{};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                          wide.data(), static_cast<int>(wide.size()));
    if (count > 0 && count <= spare)
        std::copy_n(wide.begin(), count, end);
}
} // namespace

struct WindowsTray::State {
    struct Item {
        GraphRow row;
        std::optional<TrayGraph> graph;
        Icon icon;
        HoverContributors ranking;
        std::array<wchar_t, 128> tooltip{};
        UINT id{};
        bool registered{}, iconDirty{true}, tooltipDirty{};
    };
    TrayHandler handler;
    void* context;
    NotifyIcon notify;
    HINSTANCE instance{GetModuleHandleW(nullptr)};
    windows::detail::NativeHandle sessionLock;
    std::wstring sessionName;
    HWND window{};
    UINT taskbarCreated{};
    UINT activation{};
    Uint32 actionEvent{};
    std::vector<Item> items;
    Milliseconds nextTooltips{}, nextRegistration{}, lastUpdate{};
    std::optional<Milliseconds> lostDeadline;
    bool light{}, hardware{}, ownsClass{};

    [[nodiscard]] Milliseconds rowEnd([[maybe_unused]] GraphRow row, [[maybe_unused]] const HardwareHistory& hardware,
                                      Milliseconds end) const {
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
        if (row.resource == Resource::gpu && row.slot == windows::AdaReplay::slot &&
            hardware.usingGpuCounters(row.slot) && sessionName.starts_with(windows::AdaReplay::session))
            return std::max(end, windows::AdaReplay::latestCounterEnd(hardware));
#endif
        return end;
    }
    [[nodiscard]] bool available() const {
        return std::ranges::any_of(items, &Item::registered);
    }
    [[nodiscard]] HICON currentIcon(const Item& item) const {
        if (item.icon)
            return item.icon.get();
        if (auto resource = LoadIconW(instance, MAKEINTRESOURCEW(101)))
            return resource;
        return LoadIconW(nullptr, MAKEINTRESOURCEW(32512)); // IDI_APPLICATION
    }
    [[nodiscard]] NOTIFYICONDATAW data(const Item& item) const {
        NOTIFYICONDATAW notification{};
        notification.cbSize = sizeof(notification);
        notification.hWnd = window;
        notification.uID = item.id;
        notification.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        notification.uCallbackMessage = notifyMessage;
        notification.hIcon = currentIcon(item);
        std::ranges::copy(item.tooltip, notification.szTip);
        return notification;
    }
    void add(Item& item) const {
        if (item.graph && !item.icon)
            item.icon = graphIcon(*item.graph);
        auto notification = data(item);
        // A display change can also announce TaskbarCreated while an icon still exists.
        item.registered = notify(NIM_ADD, notification) || notify(NIM_MODIFY, notification);
        if (item.registered) {
            notification.uVersion = NOTIFYICON_VERSION_4;
            if (!notify(NIM_SETVERSION, notification)) {
                notify(NIM_DELETE, notification);
                item.registered = false;
            }
        }
    }
    void remove(Item& item) const {
        if (item.registered) {
            auto notification = data(item);
            notify(NIM_DELETE, notification);
            item.registered = false;
        }
    }
    void post(TrayAction action) const {
        SDL_Event event{};
        event.type = actionEvent;
        event.user.code = static_cast<Sint32>(action);
        if (SDL_PushEvent(&event) && (action == TrayAction::hostLost || action == TrayAction::quit))
            PostMessageW(window, WM_NULL, 0, 0); // Wake the native wait even before the first SDL window.
    }
    void checkRegistration(bool wasAvailable) {
        if (available()) {
            lostDeadline.reset();
        } else if (wasAvailable) {
            lostDeadline = lastUpdate + registrationGrace;
            nextRegistration = lastUpdate + 1s;
        } else if (lostDeadline && lastUpdate >= *lostDeadline) {
            lostDeadline.reset();
            post(TrayAction::hostLost);
        }
    }
    void menu(Item& item) const {
        HMENU popup = CreatePopupMenu();
        if (!popup)
            return;
        AppendMenuW(popup, MF_STRING, openCommand, L"Open ProcGlass");
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(popup, MF_STRING, quitCommand, L"Quit");
        POINT anchor{};
        NOTIFYICONIDENTIFIER identifier{sizeof(NOTIFYICONIDENTIFIER), window, item.id, {}};
        RECT area{};
        if (SUCCEEDED(Shell_NotifyIconGetRect(&identifier, &area)))
            anchor = {area.left, area.top};
        else
            GetCursorPos(&anchor);
        SetForegroundWindow(window);
        const auto command = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, anchor.x, anchor.y,
                                            0, window, nullptr);
        DestroyMenu(popup);
        PostMessageW(window, WM_NULL, 0, 0);
        auto notification = data(item);
        notify(NIM_SETFOCUS, notification);
        if (command == openCommand)
            post(TrayAction::open);
        else if (command == quitCommand)
            post(TrayAction::quit);
    }
    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto* request = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(request->lpCreateParams));
        }
        auto* self = reinterpret_cast<State*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(window, message, wParam, lParam);
        // Restart Manager can cancel a shutdown after querying other applications.
        if (message == WM_QUERYENDSESSION && (lParam & ENDSESSION_CLOSEAPP))
            return TRUE;
        if (message == WM_ENDSESSION && (lParam & ENDSESSION_CLOSEAPP)) {
            if (wParam)
                self->post(TrayAction::quit);
            return 0;
        }
        if (message == self->taskbarCreated) {
            const bool wasAvailable = self->available();
            for (auto& item : self->items)
                self->add(item);
            self->checkRegistration(wasAvailable);
            return 0;
        }
        if (self->activation && message == self->activation) {
            self->post(TrayAction::open);
            return 0;
        }
        if (message == notifyMessage) {
            const auto item = std::ranges::find(self->items, HIWORD(lParam), &Item::id);
            if (item == self->items.end())
                return 0;
            const auto action = LOWORD(lParam);
            if (action == WM_LBUTTONUP || action == NIN_KEYSELECT)
                self->post(TrayAction::toggleWindow);
            else if (action == WM_CONTEXTMENU)
                self->menu(*item);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }
};

WindowsTray::WindowsTray(TrayHandler handler, void* context, NotifyIcon notify)
    : state_(std::make_unique<State>(handler, context, notify ? notify : shellNotify)) {}
WindowsTray::~WindowsTray() {
    stop();
}
DesktopInstance WindowsTray::claimInstance(std::wstring sessionName) {
    auto& state = *state_;
    state.sessionName = std::move(sessionName);
    state.activation = RegisterWindowMessageW(activationName);
    if (!state.activation)
        return DesktopInstance::unavailable;
    const auto mutex = std::wstring(L"Local\\") + state.sessionName;
    const auto deadline = GetTickCount64() + 3000;
    do {
        const auto candidate = CreateMutexW(nullptr, FALSE, mutex.c_str());
        const auto status = GetLastError();
        auto lock = windows::detail::ownHandle(candidate);
        if (!lock)
            return DesktopInstance::unavailable;
        if (status != ERROR_ALREADY_EXISTS) {
            state.sessionLock = std::move(lock);
            return DesktopInstance::primary;
        }
        lock.reset();
        if (const auto running = FindWindowW(trayClass, state.sessionName.c_str());
            running && PostMessageW(running, state.activation, 0, 0))
            return DesktopInstance::activated;
        Sleep(25);
    } while (GetTickCount64() < deadline);
    return DesktopInstance::unavailable;
}
bool WindowsTray::start() {
    auto& state = *state_;
    if (state.window)
        return available();
    state.actionEvent = SDL_RegisterEvents(1);
    state.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (!state.actionEvent || !state.taskbarCreated)
        return false;
    WNDCLASSEXW description{};
    description.cbSize = sizeof(description);
    description.hInstance = state.instance;
    description.lpszClassName = trayClass;
    description.lpfnWndProc = State::dispatch;
    state.ownsClass = RegisterClassExW(&description) != 0;
    if (!state.ownsClass && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    // Explorer broadcasts TaskbarCreated to top-level windows. This window stays hidden.
    state.window = CreateWindowExW(WS_EX_TOOLWINDOW, trayClass, state.sessionName.c_str(), WS_POPUP, 0, 0, 0, 0,
                                   nullptr, nullptr, state.instance, &state);
    if (state.window)
        for (auto& item : state.items)
            state.add(item);
    return available();
}
void WindowsTray::stop() {
    auto& state = *state_;
    for (auto& item : state.items)
        state.remove(item);
    state.items.clear();
    state.lostDeadline.reset();
    if (state.window)
        DestroyWindow(std::exchange(state.window, nullptr));
    if (std::exchange(state.ownsClass, false))
        UnregisterClassW(trayClass, state.instance);
}
bool WindowsTray::available() const {
    return state_->available();
}
bool WindowsTray::needsHardware() const {
    return state_->hardware;
}
bool WindowsTray::handleEvent(const SDL_Event& event) {
    if (!state_->actionEvent || event.type != state_->actionEvent)
        return false;
    const auto action = static_cast<TrayAction>(event.user.code);
    if (action != TrayAction::hostLost || !available())
        state_->handler(state_->context, action);
    return true;
}
void WindowsTray::configure(const DesktopPreferences& preferences, const DeviceNames& devices, unsigned adapter) {
    auto& state = *state_;
    const bool wasAvailable = available();
    const auto graphs = resolveGraphs(preferences.graphs, devices, adapter);
    std::vector<State::Item> next;
    next.reserve(graphs.count + 1);
    state.hardware = false;
    for (unsigned i = 0; i < graphs.count; ++i) {
        const auto row = graphs.rows[i];
        const auto spec = preferences.graphs.rows ? (*preferences.graphs.rows)[i] : GraphSpec{row.resource, {}};
        if (!preferences.trayEnabled(spec.resource, spec.device))
            continue;
        auto& item = next.emplace_back();
        item.row = row;
        item.graph.emplace(iconExtent, row.resource, state.light);
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
        if (state.sessionName.starts_with(windows::AdaReplay::session))
            appendTooltip(item.tooltip, "Simulated Ada · ");
#endif
        appendTooltip(item.tooltip, resourceLabel(row.resource));
        state.hardware |= row.resource != Resource::cpu;
    }
    if (next.empty())
        appendTooltip(next.emplace_back().tooltip, "ProcGlass");
    for (auto& item : state.items)
        state.remove(item);
    state.items.swap(next);
    for (unsigned i = 0; i < state.items.size(); ++i) {
        auto& item = state.items[i];
        item.id = i + 1;
        if (state.window)
            state.add(item);
    }
    state.nextTooltips = {};
    state.checkRegistration(wasAvailable);
}
void WindowsTray::setLightTheme(bool light) {
    auto& state = *state_;
    if (std::exchange(state.light, light) == light)
        return;
    for (auto& item : state.items)
        if (item.graph) {
            item.graph->setLightTheme(light);
            item.iconDirty = true;
        }
}
bool WindowsTray::tooltipsDue(Milliseconds end, bool refresh) const {
    return available() && (refresh || end >= state_->nextTooltips);
}
void WindowsTray::refreshTooltips(const CpuHistory& cpu, const HardwareHistory& hardware, Milliseconds end,
                                  const WorkloadHistory* workloads, unsigned count) {
    state_->nextTooltips = end + 1s;
    for (auto& item : state_->items) {
        if (!item.graph)
            continue;
        std::array<wchar_t, 128> text{};
        const auto reading = latestReading(cpu, hardware, item.row, state_->rowEnd(item.row, hardware, end));
        const bool counters = item.row.resource == Resource::gpu && hardware.usingGpuCounters(item.row.slot);
#ifdef PROCGLASS_WINDOWS_PM_ADA_REPLAY
        if (state_->sessionName.starts_with(windows::AdaReplay::session))
            appendTooltip(text, "Simulated Ada · ");
#endif
        appendTooltip(text, counters ? "GPU execution" : resourceLabel(item.row.resource));
        appendTooltip(text, " ");
        appendTooltip(text, formatValue(reading.value, reading.unit).data());
        if (workloads && count && std::isfinite(reading.value)) {
            const auto* ranked = trayContributors(item.ranking, *workloads,
                                                  {.resource = item.row.resource, .device = item.row.slot}, end);
            const auto charges = ranked ? TrayCharges{} : trayCharges(item.ranking, *workloads, item.row.resource, end);
            if (charges.list && charges.list->count) {
                ranked = charges.list;
                std::array<char, 80> stamp{};
                std::snprintf(stamp.data(), stamp.size(), "\n%s %.2f-%.2fs%s",
                              item.row.resource == Resource::network ? "All interfaces incl. loopback" : "All disks",
                              charges.begin.count() / 1000., charges.end.count() / 1000.,
                              ranked->partial ? " (partial)" : "");
                appendTooltip(text, stamp.data());
            }
            if (ranked) {
                if (usesGpuAdapter(item.row.resource) && workloads->hasWindowsProcesses()) {
                    const auto* client = workloads->deviceObservation(item.row.resource, item.row.slot, end).reading;
                    if (client) {
                        std::array<char, 64> stamp{};
                        const auto* partial = ranked->partial || ranked->unresolved ? " (partial)" : "";
                        if (client->interval)
                            std::snprintf(stamp.data(), stamp.size(), "\nBusiest engine %.2f-%.2fs%s",
                                          client->begin.count() / 1000000., client->end.count() / 1000000., partial);
                        else
                            std::snprintf(stamp.data(), stamp.size(), "\n%s @ %.2fs%s",
                                          item.row.resource == Resource::gpu ? "Busiest engine" : "Dedicated memory",
                                          client->begin.count() / 1000000., partial);
                        appendTooltip(text, stamp.data());
                    }
                }
                const bool tiedJobs = item.row.resource == Resource::cpu && ranked->tiedForFirst();
                if (tiedJobs)
                    appendTooltip(text, "\nTied jobs by CPU time");
                const bool compareCycles =
                    item.row.resource == Resource::cpu &&
                    (!ranked->count || tiedJobs || item.ranking.tiedForBusiest(ranked->ranked[0].subject.slot));
                for (const auto& contributor : ranked->rows(count)) {
                    ContributorName label;
                    const auto name = label.format(*workloads, item.ranking, contributor.subject.slot);
                    if (name.size() <= 60) {
                        appendTooltip(text, "\n");
                        appendTooltip(text, name);
                        if (item.ranking.tiedForBusiest(contributor.subject.slot))
                            appendTooltip(text, " (tie)");
                        if (charges.list || (usesGpuAdapter(item.row.resource) && workloads->hasWindowsProcesses())) {
                            appendTooltip(text, " ");
                            appendTooltip(text, formatValue(contributor.amount, reading.unit).data());
                        }
                    }
                }
                if (compareCycles) {
                    // Time labels are complete. Reuse the same warmed vectors even on the first tie.
                    const auto* cycles = trayContributors(item.ranking, *workloads,
                                                          {.resource = Resource::cpu, .cpu = CpuMetric::cycles}, end);
                    if (cycles && cycles->count) {
                        const auto job = cycles->ranked[0].subject.slot;
                        ContributorName label;
                        appendTooltip(text, cycles->partial ? "\nBy cycles (partial) " : "\nBy cycles ");
                        appendTooltip(text, label.format(*workloads, item.ranking, job));
                        if (item.ranking.tiedForBusiest(job))
                            appendTooltip(text, " (tie)");
                    }
                }
            }
        }
        if (text != item.tooltip) {
            item.tooltip = text;
            item.tooltipDirty = true;
        }
    }
}
void WindowsTray::update(const CpuHistory& cpu, const HardwareHistory& hardware, Milliseconds end) {
    auto& state = *state_;
    if (!state.window)
        return;
    state.lastUpdate = end;
    const bool wasAvailable = available();
    const bool retry = end >= state.nextRegistration;
    if (retry)
        state.nextRegistration = end + (state.lostDeadline ? 1s : 5s);
    for (auto& item : state.items) {
        const bool changed =
            item.graph && (item.row.resource == Resource::cpu
                               ? item.graph->advance(cpu, end)
                               : item.graph->advance(hardware, item.row, state.rowEnd(item.row, hardware, end)));
        if (item.graph && (changed || item.iconDirty))
            if (auto refreshed = graphIcon(*item.graph))
                item.icon = std::move(refreshed);
        if (!item.registered && retry)
            state.add(item);
        else if (item.registered && (changed || item.iconDirty || item.tooltipDirty)) {
            auto notification = state.data(item);
            item.registered = state.notify(NIM_MODIFY, notification);
        }
        item.iconDirty = item.tooltipDirty = false;
    }
    state.checkRegistration(wasAvailable);
}
} // namespace procglass

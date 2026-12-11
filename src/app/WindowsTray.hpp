#pragma once
#include "app/DesktopPreferences.hpp"
#include "app/TrayAction.hpp"
#include "core/CpuHistory.hpp"
#include <memory>
#include <string>

union SDL_Event;
struct _NOTIFYICONDATAW;

namespace procglass {
class WorkloadHistory;
class WindowsTray {
  public:
    using NotifyIcon = bool (*)(unsigned long command, _NOTIFYICONDATAW& data);
    WindowsTray(TrayHandler handler, void* context, NotifyIcon notify = nullptr);
    ~WindowsTray();
    WindowsTray(const WindowsTray&) = delete;
    WindowsTray& operator=(const WindowsTray&) = delete;
    [[nodiscard]] DesktopInstance claimInstance(std::wstring sessionName);
    [[nodiscard]] bool start();
    void stop();
    [[nodiscard]] bool available() const;
    [[nodiscard]] bool needsHardware() const;
    [[nodiscard]] bool handleEvent(const SDL_Event& event);
    void configure(const DesktopPreferences& preferences, const DeviceNames& devices, unsigned adapter);
    void setLightTheme(bool light);
    [[nodiscard]] bool tooltipsDue(Milliseconds end, bool refresh) const;
    void refreshTooltips(const CpuHistory& cpu, const HardwareHistory& hardware, Milliseconds end,
                         const WorkloadHistory* workloads, unsigned count);
    void update(const CpuHistory& cpu, const HardwareHistory& hardware, Milliseconds end);

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace procglass

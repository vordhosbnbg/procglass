#pragma once

#include "app/DesktopPreferences.hpp"
#include "app/TrayMenu.hpp"
#include "core/CpuHistory.hpp"

#include <memory>

namespace procglass {

class WorkloadHistory;
class PlasmaTray {
  public:
    PlasmaTray(TrayHandler handler, void* context);
    ~PlasmaTray();
    PlasmaTray(const PlasmaTray&) = delete;
    PlasmaTray& operator=(const PlasmaTray&) = delete;

    [[nodiscard]] bool start();
    [[nodiscard]] bool available() const {
        return available_;
    }
    [[nodiscard]] bool needsHardware() const {
        return needsHardware_;
    }
    void configure(const DesktopPreferences& preferences, const DeviceNames& devices, unsigned adapter);
    void setLightTheme(bool light);
    [[nodiscard]] bool tooltipsDue(Milliseconds end, bool refresh) const;
    void refreshTooltips(const CpuHistory& cpu, const HardwareHistory& hardware, Milliseconds end,
                         const WorkloadHistory* workloads, unsigned count);
    void update(const CpuHistory& cpu, const HardwareHistory& hardware, Milliseconds end);

  private:
    struct Item;
    void registerWithHost();
    void setAvailable(bool available);
    TrayHandler handler_;
    void* context_;
    GDBusConnection* bus_{};
    GDBusProxy* watcher_{};
    GDBusNodeInfo* node_{};
    gchar* address_{};
    std::vector<std::unique_ptr<Item>> items_;
    Milliseconds nextTooltips_{};
    bool available_{}, needsHardware_{}, light_{};
};

} // namespace procglass

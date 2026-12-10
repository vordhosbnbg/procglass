#pragma once

#include "app/TrayGraph.hpp"

#include "app/TrayMenu.hpp"
#include <gio/gio.h>

namespace procglass {

class PlasmaTray {
  public:
    PlasmaTray(std::span<const TrayGraph> graphs, TrayHandler handler, void* context);
    ~PlasmaTray();
    PlasmaTray(const PlasmaTray&) = delete;
    PlasmaTray& operator=(const PlasmaTray&) = delete;

    [[nodiscard]] bool start();
    [[nodiscard]] bool available() const {
        return available_;
    }
    void publish();

  private:
    void registerWithHost();
    void setAvailable(bool available);
    GVariant* property(const char* name) const;
    std::span<const TrayGraph> graphs_;
    TrayHandler handler_;
    void* context_;
    GDBusConnection* bus_{};
    GDBusProxy* watcher_{};
    GDBusNodeInfo* node_{};
    TrayMenu menu_;
    guint object_{};
    bool available_{};
};

} // namespace procglass

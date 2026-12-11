#pragma once

#include "app/TrayAction.hpp"
#include <gio/gio.h>

namespace procglass {
class TrayMenu {
  public:
    TrayMenu(TrayHandler handler, void* context) : handler_(handler), context_(context) {}
    ~TrayMenu();
    TrayMenu(const TrayMenu&) = delete;
    TrayMenu& operator=(const TrayMenu&) = delete;
    bool publish(GDBusConnection* bus);

  private:
    void handle(const char* method, GVariant* parameters, GDBusMethodInvocation* invocation);
    TrayHandler handler_;
    void* context_;
    GDBusConnection* bus_{};
    guint object_{};
};
} // namespace procglass

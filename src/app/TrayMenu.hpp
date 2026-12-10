#pragma once

#include <gio/gio.h>

namespace procglass {
enum class TrayAction { open, toggleWindow, quit, hostLost };
using TrayHandler = void (*)(void*, TrayAction);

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

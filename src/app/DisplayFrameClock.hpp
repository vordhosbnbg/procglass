#pragma once

#ifdef _WIN32
struct SDL_Window;

namespace procglass {
// The desktop loop drives Windows frames from display refresh deadlines.
class DisplayFrameClock {
  public:
    void attach(SDL_Window*) {}
    void request() {}
    void cancel() {}
    bool native() const {
        return false;
    }
    bool waiting() const {
        return false;
    }
    bool takeReady() const {
        return false;
    }
};
} // namespace procglass
#else
#include "app/WaylandFrameClock.hpp"

namespace procglass {
using DisplayFrameClock = WaylandFrameClock;
} // namespace procglass
#endif

#pragma once
#include "collect/NvmlTypes.hpp"
#include <dlfcn.h>

namespace procglass::nvml {
// NVML balances nested initialization. A failed profiler probe must
// leave an already active ordinary GPU sampler intact.
struct Library {
    Library() = default;
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    void* library = dlopen("libnvidia-ml.so.1", RTLD_LOCAL | RTLD_LAZY);
    template <class T> T symbol(const char* name) const {
        return library ? reinterpret_cast<T>(dlsym(library, name)) : nullptr;
    }
    int (*init)() = symbol<decltype(init)>("nvmlInit_v2");
    int (*shutdown)() = symbol<decltype(shutdown)>("nvmlShutdown");
    int (*byBus)(const char*, DeviceHandle**) = symbol<decltype(byBus)>("nvmlDeviceGetHandleByPciBusId_v2");
    bool ready = init && shutdown && byBus && init() == 0;
    ~Library() {
        if (ready)
            shutdown();
        if (library)
            dlclose(library);
    }
};
} // namespace procglass::nvml

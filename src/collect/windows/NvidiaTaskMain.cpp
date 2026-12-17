#include "collect/windows/NvidiaSampler.hpp"

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR arguments, int) {
    if (!arguments || *arguments || !SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))
        return 2;
    try {
        return procglass::windows::detail::sampler::serveScheduled();
    } catch (const std::exception&) {
        return 1;
    }
}

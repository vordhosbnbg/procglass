# The reviewed counter program is specific to one physical card and driver.
# Never compile an arbitrary local header or read profiling commands at runtime.
set(dataHome "$ENV{XDG_DATA_HOME}")
if(NOT IS_ABSOLUTE "${dataHome}")
    set(dataHome "$ENV{HOME}/.local/share")
endif()
set(PROCGLASS_NVIDIA_PROFILE "${dataHome}/procglass/nvidia/ga102-620.85.02.hpp"
    CACHE FILEPATH "Validated private NVIDIA counter profile (empty disables the backend)")
set(PROCGLASS_NVIDIA_SOURCE "/usr/src/nvidia-620.85.02" CACHE PATH "Matching open NVIDIA kernel module sources")
set(driver "${PROCGLASS_NVIDIA_SOURCE}/src")
if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64" OR NOT EXISTS "${PROCGLASS_NVIDIA_PROFILE}" OR
   NOT EXISTS "${driver}/common/sdk/nvidia/inc/ctrl/ctrlb0cc/ctrlb0ccprofiler.h")
    message(STATUS "NVIDIA counters unavailable (no matching local profile or driver headers). Using NVML.")
    return()
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROCGLASS_NVIDIA_PROFILE}")
file(READ "${PROCGLASS_NVIDIA_PROFILE}" profile LIMIT 150000)
string(SHA256 digest "${profile}")
if(NOT digest STREQUAL "2665b86ac2bfdf213188f174aff63cc5086ca7b5917ae9eadc68aba767c7270d")
    message(WARNING "Unrecognized NVIDIA counter profile. Using NVML.")
    return()
endif()

# Copy exactly the bytes checked above. Keep the driver headers private to one translation unit.
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/nvidia/CounterProfile.inc" CONTENT "${profile}" @ONLY)
unset(profile)
add_library(procglass_nvidia OBJECT src/collect/linux/NvidiaSession.cpp)
configureProcGlassTarget(procglass_nvidia)
target_include_directories(procglass_nvidia PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/nvidia")
target_include_directories(procglass_nvidia SYSTEM PRIVATE
    "${driver}/common/sdk/nvidia/inc" "${driver}/nvidia/arch/nvalloc/unix/include"
    "${PROCGLASS_NVIDIA_SOURCE}/kernel-open/common/inc" "${driver}/common/inc"
    "${driver}/nvidia/inc" "${driver}/nvidia/generated" "${driver}/common/shared/inc")
target_sources(procglass_linux PRIVATE $<TARGET_OBJECTS:procglass_nvidia>)
target_compile_definitions(procglass_linux PRIVATE PROCGLASS_NVIDIA_COUNTERS=1)
message(STATUS "NVIDIA counters enabled for the validated local GA102 profile")

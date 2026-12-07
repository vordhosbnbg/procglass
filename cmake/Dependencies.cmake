include("${CMAKE_CURRENT_LIST_DIR}/SourcePins.cmake")
foreach(name IN LISTS PROCGLASS_SOURCES)
    set(stamp "${${name}_SOURCE}/.procglass-source-sha256")
    if(NOT EXISTS "${stamp}")
        message(FATAL_ERROR "Missing pinned ${name}. Run cmake -P cmake/Bootstrap.cmake first.")
    endif()
    file(READ "${stamp}" installedHash)
    if(NOT installedHash STREQUAL ${name}_SHA256)
        message(FATAL_ERROR "Unexpected ${name} source stamp. See cmake/SourcePins.cmake.")
    endif()
endforeach()

find_package(Vulkan REQUIRED)
set(VOLK_PULL_IN_VULKAN OFF)
add_subdirectory("${volk_SOURCE}" "${PROJECT_BINARY_DIR}/vendor/volk" EXCLUDE_FROM_ALL)
target_link_libraries(volk PUBLIC Vulkan::Headers)

set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_TRAY ON CACHE BOOL "" FORCE)
set(SDL_VULKAN ON CACHE BOOL "" FORCE)
foreach(feature AUDIO CAMERA DIALOG GPU HAPTIC HIDAPI JOYSTICK RENDER SENSOR TEST_LIBRARY TESTS EXAMPLES INSTALL)
    set(SDL_${feature} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory("${SDL_SOURCE}" "${PROJECT_BINARY_DIR}/vendor/SDL" EXCLUDE_FROM_ALL)

add_library(procglass_imgui STATIC
    "${imgui_SOURCE}/imgui.cpp"
    "${imgui_SOURCE}/imgui_draw.cpp"
    "${imgui_SOURCE}/imgui_tables.cpp"
    "${imgui_SOURCE}/imgui_widgets.cpp"
    "${imgui_SOURCE}/backends/imgui_impl_sdl3.cpp"
    "${imgui_SOURCE}/backends/imgui_impl_vulkan.cpp"
)
target_include_directories(procglass_imgui SYSTEM PUBLIC "${imgui_SOURCE}" "${imgui_SOURCE}/backends")
target_compile_definitions(procglass_imgui PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK)
target_link_libraries(procglass_imgui PUBLIC SDL3::SDL3-static volk::volk)

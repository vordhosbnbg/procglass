# Host-only tools. None of these graphics libraries are linked into the desktop.
add_executable(procglass_icon_renderer tools/renderWindowsIcon.cpp)
configureProcGlassTarget(procglass_icon_renderer)
target_compile_definitions(procglass_icon_renderer PRIVATE _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000003)
target_link_libraries(procglass_icon_renderer PRIVATE d3d11 d2d1 windowscodecs ole32 shlwapi user32 uuid)
if(MINGW)
    target_link_options(procglass_icon_renderer PRIVATE -municode)
endif()
if(BUILD_TESTING)
    add_test(NAME build.windows-icon
        COMMAND "${CMAKE_COMMAND}" "-Drenderer=$<TARGET_FILE:procglass_icon_renderer>" -DnativeRenderer=ON
            "-Dsource=${PROJECT_SOURCE_DIR}/assets/org.procglass.ProcGlass.svg"
            "-DoutputDir=${PROJECT_BINARY_DIR}/generated/icon-check" -P "${PROJECT_SOURCE_DIR}/cmake/PackIcon.cmake")
endif()

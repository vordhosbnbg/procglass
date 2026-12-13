set(externalDir "${PROJECT_SOURCE_DIR}/external")
foreach(sourceFile IN ITEMS SDL/CMakeLists.txt imgui/imgui.cpp volk/CMakeLists.txt inter/docs/font-files/InterVariable.ttf hack/build/ttf/Hack-Regular.ttf)
    if(NOT EXISTS "${externalDir}/${sourceFile}")
        message(FATAL_ERROR "Missing external/${sourceFile}. Run git submodule update --init --recursive from the repository root.")
    endif()
endforeach()

find_package(Vulkan REQUIRED)
set(VOLK_PULL_IN_VULKAN OFF)
add_subdirectory("${externalDir}/volk" "${PROJECT_BINARY_DIR}/vendor/volk" EXCLUDE_FROM_ALL)
target_link_libraries(volk PUBLIC Vulkan::Headers)

set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_TRAY ON CACHE BOOL "" FORCE)
set(SDL_VULKAN ON CACHE BOOL "" FORCE)
foreach(feature AUDIO CAMERA DIALOG GPU HAPTIC HIDAPI JOYSTICK RENDER SENSOR TEST_LIBRARY TESTS EXAMPLES INSTALL)
    set(SDL_${feature} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory("${externalDir}/SDL" "${PROJECT_BINARY_DIR}/vendor/SDL" EXCLUDE_FROM_ALL)
if(PROCGLASS_STAGE_PACKAGES)
    get_target_property(packageSdlSources SDL3-static SOURCES)
    foreach(backend IN ITEMS wayland x11)
        if(NOT "${externalDir}/SDL/src/video/${backend}/SDL_${backend}window.c" IN_LIST packageSdlSources)
            message(FATAL_ERROR "The SDL ${backend} backend is required for packaging. Install its build dependencies.")
        endif()
    endforeach()
endif()
include("${CMAKE_CURRENT_LIST_DIR}/SdlWaylandDamage.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/SdlWaylandCursor.cmake")

set(imguiDir "${externalDir}/imgui")
add_library(procglass_imgui STATIC
    "${imguiDir}/imgui.cpp"
    "${imguiDir}/imgui_draw.cpp"
    "${imguiDir}/imgui_tables.cpp"
    "${imguiDir}/imgui_widgets.cpp"
    "${imguiDir}/backends/imgui_impl_sdl3.cpp"
    "${imguiDir}/backends/imgui_impl_vulkan.cpp"
)
target_include_directories(procglass_imgui SYSTEM PUBLIC "${imguiDir}" "${imguiDir}/backends")
target_compile_definitions(procglass_imgui PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK)
target_link_libraries(procglass_imgui PUBLIC SDL3::SDL3-static volk::volk)

# Keep the original font files intact. Compress them offline for the executable.
if(WIN32)
    if(NOT EXISTS "${externalDir}/zstd/build/cmake/CMakeLists.txt")
        message(FATAL_ERROR "Initialize external/zstd with git submodule update --init external/zstd")
    endif()
    set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_PROGRAMS ON CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(ZSTD_MULTITHREAD_SUPPORT OFF CACHE BOOL "" FORCE)
    set(ZSTD_LEGACY_SUPPORT OFF CACHE BOOL "" FORCE)
    add_subdirectory("${externalDir}/zstd/build/cmake" "${PROJECT_BINARY_DIR}/vendor/zstd" EXCLUDE_FROM_ALL)
    set(zstdLibrary libzstd_static)
    set(zstdExecutable "$<TARGET_FILE:zstd>")
    set(zstdBuildDependency zstd)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ProcGlassZstd REQUIRED IMPORTED_TARGET libzstd)
    find_program(zstdExecutable NAMES zstd REQUIRED)
    set(zstdLibrary PkgConfig::ProcGlassZstd)
endif()
set(fontDir "${CMAKE_CURRENT_BINARY_DIR}/generated/fonts")
file(MAKE_DIRECTORY "${fontDir}")
function(packFont name font notice)
    add_custom_command(OUTPUT "${fontDir}/${name}.inc"
        COMMAND "${zstdExecutable}" -q -19 -f "${externalDir}/${font}" -o "${fontDir}/${name}.ttf.zst"
        COMMAND "${CMAKE_COMMAND}" "-Dinput=${fontDir}/${name}.ttf.zst" "-Doutput=${fontDir}/${name}.inc"
                -P "${PROJECT_SOURCE_DIR}/cmake/PackBytes.cmake"
        DEPENDS "${externalDir}/${font}" "${PROJECT_SOURCE_DIR}/cmake/PackBytes.cmake" ${zstdBuildDependency}
        BYPRODUCTS "${fontDir}/${name}.ttf.zst"
        VERBATIM)
    configure_file("${externalDir}/${notice}" "${CMAKE_CURRENT_BINARY_DIR}/licenses/${name}.txt" COPYONLY)
endfunction()
packFont(inter inter/docs/font-files/InterVariable.ttf inter/LICENSE.txt)
packFont(hack hack/build/ttf/Hack-Regular.ttf hack/LICENSE.md)
add_library(procglass_fonts STATIC src/app/Typography.cpp "${fontDir}/inter.inc" "${fontDir}/hack.inc")
target_include_directories(procglass_fonts PRIVATE "${fontDir}" src)
target_link_libraries(procglass_fonts PUBLIC procglass_imgui PRIVATE ${zstdLibrary})
if(WIN32)
    target_include_directories(procglass_fonts SYSTEM PRIVATE "${externalDir}/zstd/lib")
endif()
configureProcGlassTarget(procglass_fonts)

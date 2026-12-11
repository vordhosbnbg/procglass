# Build the window-scoped Vulkan opt-in without modifying the SDL submodule.
set(sdlWaylandWindow "${externalDir}/SDL/src/video/wayland/SDL_waylandwindow.c")
get_target_property(sdlSources SDL3-static SOURCES)
if(sdlWaylandWindow IN_LIST sdlSources)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${sdlWaylandWindow}")
    file(READ "${sdlWaylandWindow}" sdlSource)
    set(workaround [=[
    if (wl_compositor_get_version(wind->waylandData->compositor) >= WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION) {
        wl_surface_damage_buffer(wind->surface, 0, 0, SDL_MAX_SINT32, SDL_MAX_SINT32);
    } else {
        wl_surface_damage(wind->surface, 0, 0, SDL_MAX_SINT32, SDL_MAX_SINT32);
    }

    wind->pending_state_commit = false;
]=])
    set(windowScopedWorkaround [=[
    /* ProcGlass change: an opted-in Vulkan WSI supplies damage on every present. */
    if (!(wind->sdlwindow->flags & SDL_WINDOW_VULKAN) ||
        !SDL_GetBooleanProperty(wind->sdlwindow->props, "procglass.window.vulkan.present_damage", false)) {
        if (wl_compositor_get_version(wind->waylandData->compositor) >= WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION) {
            wl_surface_damage_buffer(wind->surface, 0, 0, SDL_MAX_SINT32, SDL_MAX_SINT32);
        } else {
            wl_surface_damage(wind->surface, 0, 0, SDL_MAX_SINT32, SDL_MAX_SINT32);
        }
    }

    wind->pending_state_commit = false;
]=])
    string(REPLACE "${workaround}" "${windowScopedWorkaround}" sdlPatchedSource "${sdlSource}")
    if(sdlPatchedSource STREQUAL sdlSource)
        message(FATAL_ERROR "Revisit the ProcGlass present damage change for the updated SDL Wayland backend.")
    endif()
    set(patchedWaylandWindow "${PROJECT_BINARY_DIR}/vendor/SDL/SDL_waylandwindow.c")
    file(CONFIGURE OUTPUT "${patchedWaylandWindow}" CONTENT "@sdlPatchedSource@" @ONLY)
    get_filename_component(sdlWaylandDir "${sdlWaylandWindow}" DIRECTORY)
    set_property(SOURCE "${patchedWaylandWindow}" TARGET_DIRECTORY SDL3-static PROPERTY INCLUDE_DIRECTORIES "${sdlWaylandDir}")
    list(REMOVE_ITEM sdlSources "${sdlWaylandWindow}")
    set_property(TARGET SDL3-static PROPERTY SOURCES "${sdlSources}")
    target_sources(SDL3-static PRIVATE "${patchedWaylandWindow}")
endif()

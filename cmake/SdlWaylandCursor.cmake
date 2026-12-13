# Keep SDL's compositor cursor path free of a second Wayland socket reader.
set(sdlWaylandMouse "${externalDir}/SDL/src/video/wayland/SDL_waylandmouse.c")
get_target_property(sdlSources SDL3-static SOURCES)
if(sdlWaylandMouse IN_LIST sdlSources)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${sdlWaylandMouse}")
    file(READ "${sdlWaylandMouse}" sdlSource)
    set(eagerStart [=[
    if (!Wayland_StartCursorThread(data)) {
        SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "wayland: Failed to start cursor animation event thread");
    }

]=])
    set(animate [=[
            Wayland_CursorStateResetAnimation(state, false);
            Wayland_CursorStateSetFrameCallback(state, state);
]=])
    set(lazyStart [=[
            /* ProcGlass change: only a client-side animation needs the private queue.
             * A static cursor may already own the surface. The next frame callback
             * inherits its queue, so move it before creating the callback. On startup
             * failure SDL continues to dispatch it on the default queue. */
            if (cursor_thread_context.thread || Wayland_StartCursorThread(viddata)) {
                WAYLAND_wl_proxy_set_queue((struct wl_proxy *)state->surface, cursor_thread_context.queue);
            } else {
                SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "wayland: Failed to start cursor animation event thread");
            }
]=])
    string(REPLACE "${eagerStart}" "" withoutWorker "${sdlSource}")
    string(REPLACE "${animate}" "${lazyStart}${animate}" sdlPatchedSource "${withoutWorker}")
    if(withoutWorker STREQUAL sdlSource OR sdlPatchedSource STREQUAL withoutWorker)
        message(FATAL_ERROR "Revisit ProcGlass cursor worker startup for the updated SDL Wayland backend.")
    endif()
    set(patchedWaylandMouse "${PROJECT_BINARY_DIR}/vendor/SDL/SDL_waylandmouse.c")
    file(CONFIGURE OUTPUT "${patchedWaylandMouse}" CONTENT "@sdlPatchedSource@" @ONLY)
    get_filename_component(sdlWaylandDir "${sdlWaylandMouse}" DIRECTORY)
    set_property(SOURCE "${patchedWaylandMouse}" TARGET_DIRECTORY SDL3-static PROPERTY INCLUDE_DIRECTORIES "${sdlWaylandDir}")
    list(REMOVE_ITEM sdlSources "${sdlWaylandMouse}")
    set_property(TARGET SDL3-static PROPERTY SOURCES "${sdlSources}")
    target_sources(SDL3-static PRIVATE "${patchedWaylandMouse}")
endif()

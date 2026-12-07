# Upstream repository, commit, and SHA-256 of the corresponding source archive.
set(PROCGLASS_SOURCES SDL imgui volk)

set(SDL_REPO libsdl-org/SDL)
set(SDL_REV 7071efb6a3a4b3a63d6a1a46516d846ae088ee2c)
set(SDL_SHA256 e2aad53fa89eb8a32145584b927bc09a4be594b065880c49dfdaa95c1155cb6f)

set(imgui_REPO ocornut/imgui)
set(imgui_REV b61e56346a92cfcaf1f43a545ca37b0b32239654)
set(imgui_SHA256 100c1e0a0625c538d79e014dc8e73309c5b25c7ed8183fb91ae621a3681414a4)

set(volk_REPO zeux/volk)
set(volk_REV 916c68bc71a4ea519ed0f20e8975c7a74fc77a2c)
set(volk_SHA256 32ce1f80b560b8143174f85df7b9237c03a18b4733a8df76cac7136ba6abd807)

get_filename_component(PROCGLASS_DEPS_DIR "${CMAKE_CURRENT_LIST_DIR}/../.deps" ABSOLUTE)
foreach(name IN LISTS PROCGLASS_SOURCES)
    set(${name}_SOURCE "${PROCGLASS_DEPS_DIR}/${name}-${${name}_REV}")
endforeach()

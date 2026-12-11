FROM archlinux:base-devel

RUN pacman -Syu --noconfirm --needed --noprogressbar \
        git python clang lld cmake ninja pkgconf \
        vulkan-headers vulkan-icd-loader shaderc librsvg glib2 dbus libglvnd \
        wayland wayland-protocols libxkbcommon libdecor \
        libx11 libxext libxcursor libxfixes libxi libxrandr libxss libxtst \
        libelf zlib zstd systemd hicolor-icon-theme \
    && pacman -Scc --noconfirm \
    && useradd --create-home package-builder

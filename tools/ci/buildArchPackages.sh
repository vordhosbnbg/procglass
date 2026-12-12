#!/usr/bin/env bash
set -euo pipefail

tag=${1:?Pass the version tag for this checkout}
mkdir -p build
# Keep a space in both the extracted source and build paths to exercise libbpf staging.
stage=$(mktemp -d "$PWD/build/arch stage.XXXXXXXX")
python -B tools/prepareArchPackage.py --tag "$tag" --output "$stage"
chown -R package-builder: "$stage"

cd "$stage"
runuser -u package-builder -- makepkg --printsrcinfo > package.srcinfo
mapfile -t dependencies < <(
    awk -F ' = ' '/^[[:space:]]*(make|check)?depends(_x86_64)? = / {print $2}' package.srcinfo | sort -u
)
if ! missing=$(pacman -T -- "${dependencies[@]}"); then
    printf 'Missing recipe dependencies in the Arch CI image\n%s\n' "$missing" >&2
    exit 1
fi
runuser -u package-builder -- makepkg --noconfirm --check

version=${tag#v}
package="procglass-$version-1-x86_64.pkg.tar.zst"
packages=(*.pkg.tar.zst)
test "${#packages[@]}" -eq 1
test "${packages[0]}" = "$package"
pacman -U --noconfirm "$package"
test "$(procglass --version | cut -d ' ' -f 2)" = "$version"
procglass --replay | grep -Fx 'Replay CPU mean 50.0%, coverage 3000 / 4000 ms'
test "$(/usr/lib/procglass/procglass-collector --version)" = "ProcGlass collector $version"
systemd-analyze verify procglass-collector.socket procglass-collector.service
systemctl --root=/ is-enabled --quiet procglass-collector.socket
for executable in /usr/bin/procglass /usr/lib/procglass/procglass-collector; do
    test "$(pacman -Qqo "$executable")" = procglass
    readelf --wide --sections "$executable" > sections.txt
    if grep -Eq '\.symtab|\.debug_' sections.txt; then exit 1; fi
    grep -q '\.dynsym' sections.txt
    grep -q '\.rela.dyn' sections.txt
    grep -q '\.eh_frame ' sections.txt
done

mkdir ../release
cp "$package" "procglass-$version.tar.zst" ../release/
cd ../release
export LC_ALL=C
sha256sum -- *.tar.zst > SHA256SUMS

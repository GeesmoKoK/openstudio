#!/bin/bash
# Usage: package.sh <build dir configured with -DOPENSTUDIO_DEPLOY=ON> <appimagetool> <output dir>
# Makes the AppImage and the .rpm from one installed tree, in a new temporary folder.
set -euo pipefail
src=$(cd "$(dirname "$0")/../.." && pwd); build=$(realpath "$1"); tool=$(realpath "$2"); mkdir -p "$3"; out=$(realpath "$3")
ver=$(sed -n 's/^project(OpenStudio VERSION \([0-9.]*\).*/\1/p' "$src/CMakeLists.txt")
work=$(mktemp -d); tree=$work/tree
cmake --install "$build" --prefix "$tree" --strip
# Libraries that Qt needs and that many systems lack or have in another version
for l in libxcb-cursor.so.0 libxcb-icccm.so.4 libxcb-image.so.0 libxcb-keysyms.so.1 libxcb-render-util.so.0 libxcb-util.so.1 \
         libxkbcommon-x11.so.0 libssl.so.3 libcrypto.so.3 libxkbcommon.so.0 libbrotlidec.so.1 libbrotlicommon.so.1 \
         libxcb-xkb.so.1 libxcb-shape.so.0 libxcb-render.so.0; do
    cp -L "$(ldconfig -p | awk -v l="$l" '$1 == l && /x86-64/ {print $NF; exit}')" "$tree/lib/"
done
mkdir -p "$tree/share/licenses"; cp "$src/LICENSE" "$src/THIRD-PARTY.md" "$tree/share/licenses/"
# Qt's deploy script leaves Wayland out; offscreen is for the tests of the package
qt=$(qtpaths --query QT_INSTALL_PREFIX)
cp "$qt"/plugins/platforms/libq{wayland*,offscreen}.so "$tree/plugins/platforms/"
cp -r "$qt"/plugins/tls "$tree/plugins/"   # for the download in the options
cp -r "$qt"/plugins/wayland-{shell-integration,graphics-integration-client,decoration-client} "$tree/plugins/"
drop=$work/not-shipped; mkdir "$drop"   # for boards without a desktop
for d in egldeviceintegrations qmltooling generic; do [ ! -d "$tree/plugins/$d" ] || mv "$tree/plugins/$d" "$drop/"; done

for f in "$tree"/plugins/sqldrivers/*; do [[ ! -e $f || $f == *sqlite.so ]] || mv "$f" "$drop/"; done   # clients of database servers
rm -f "$tree/plugins/imageformats/libqtiff.so"   # needs libtiff.so.5, which new systems no longer have
# What the system must have: every library that ours name and we do not ship (the GTK theme plugin is optional)
names() { find "$tree" -type f \( -name '*.so*' -o -name openstudio -o -name tram_vst3scan \) ! -name 'libqgtk3.so' -exec objdump -p {} + 2>/dev/null | awk '/NEEDED/ {print $2}' | sort -u; }
for again in 1 2 3; do   # the Qt libraries of the plugins added above, and those that they need
    for l in $(names); do case $l in libQt6*) [ -e "$tree/lib/$l" ] || cp -L "$qt/lib/$l" "$tree/lib/";; esac; done
done
needed=$(names)
requires=
for l in $needed; do
    [ -e "$tree/lib/$l" ] && continue
    case $l in libQt6*) echo "Missing from the package: $l"; exit 1;; ld-linux*|libc.so*|libm.so*|libdl.so*|libpthread.so*|librt.so*) continue;; esac
    requires+="$l()(64bit) "
done
echo "Needs from the system: $requires"

mkdir "$work/AppDir"; cp -a "$tree" "$work/AppDir/usr"
cp "$src/packaging/linux/openstudio.desktop" "$work/AppDir/"; cp "$src/packaging/icon.png" "$work/AppDir/openstudio.png"
ln -s usr/bin/openstudio "$work/AppDir/AppRun"
ARCH=x86_64 "$tool" --appimage-extract-and-run "$work/AppDir" "$out/OpenStudio-$ver-x86_64.AppImage"

rpmbuild -bb --quiet --target x86_64 -D "_topdir $work/rpm" -D "ver $ver" -D "tree $tree" -D "src $src" -D "needs $requires" "$src/packaging/linux/openstudio.spec"
cp "$work"/rpm/RPMS/x86_64/*.rpm "$out/OpenStudio-$ver-x86_64.rpm"

#!/bin/bash
# Builds Flickerless-x86_64.AppImage from linux/ by hand, with the system's own tools: the
# program, Qt 6 (with Wayland and X11 support) and their libraries in one file. The base
# system (glibc, graphics drivers, X and Wayland client libraries, D-Bus) is used from the
# computer it runs on, so build on an old enough distro: the AppImage runs where glibc is at
# least as new as the build machine's.
# Needs: cmake, Qt 6 dev packages (qt6-base-dev, qt6-wayland), patchelf, squashfs-tools, and
# AppImage's runtime (https://github.com/AppImage/type2-runtime/releases) as $RUNTIME.
set -eu
cd "$(dirname "$0")"
RUNTIME=${RUNTIME:?set RUNTIME to the path of runtime-x86_64}
P=$(qmake6 -query QT_INSTALL_PLUGINS)
rm -rf build-app AppDir app.squashfs Flickerless-x86_64.AppImage
cmake -B build-app -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr >/dev/null
cmake --build build-app -j"$(nproc)"
DESTDIR=$PWD/AppDir cmake --install build-app >/dev/null
A=AppDir
for dir in platforms wayland-shell-integration wayland-graphics-integration-client wayland-decoration-client xcbglintegrations imageformats; do
    mkdir -p "$A/usr/plugins/$dir"
done
cp "$P"/platforms/libqwayland-{generic,egl}.so "$P"/platforms/libqxcb.so "$A/usr/plugins/platforms/"
for dir in wayland-shell-integration wayland-graphics-integration-client wayland-decoration-client xcbglintegrations; do
    cp "$P/$dir"/*.so "$A/usr/plugins/$dir/" 2>/dev/null || true
done
cp "$P/imageformats/libqjpeg.so" "$A/usr/plugins/imageformats/" 2>/dev/null || true   # Steam's game icons are JPEGs
mkdir -p "$A/usr/lib"
skip='^(libc|libm|libdl|libpthread|librt|libstdc\+\+|libgcc_s|ld-linux|libGL|libEGL|libGLX|libGLdispatch|libOpenGL|libdrm|libgbm|libwayland-|libX|libxcb|libxkbcommon|libfontconfig|libfreetype|libdbus-1|libz|libexpat|libuuid|libbsd|libmd|libsystemd|libudev|libcap|libgcrypt|liblzma|libzstd|liblz4|libgpg-error|libffi|libglib|libgthread|libpcre)'
for f in "$A/usr/bin/flickerless" $(find "$A/usr/plugins" -name '*.so'); do ldd "$f" | awk '/=>/{print $3}'; done | sort -u |
    while read -r lib; do basename "$lib" | grep -qE "$skip" || cp -L "$lib" "$A/usr/lib/"; done
patchelf --set-rpath '$ORIGIN/../lib' "$A/usr/bin/flickerless"
for l in "$A"/usr/lib/*.so*; do patchelf --set-rpath '$ORIGIN' "$l"; done
for p in $(find "$A/usr/plugins" -name '*.so'); do patchelf --set-rpath '$ORIGIN/../../lib' "$p"; done
printf '[Paths]\nPrefix = ../\nPlugins = plugins\n' > "$A/usr/bin/qt.conf"
cat > "$A/AppRun" <<'RUN'
#!/bin/sh
# Flickerless AppImage: start the bundled program with its own Qt.
HERE="$(dirname "$(readlink -f "$0")")"
export QT_PLUGIN_PATH="$HERE/usr/plugins"
exec "$HERE/usr/bin/flickerless" "$@"
RUN
chmod +x "$A/AppRun"
cp "$A/usr/share/applications/flickerless.desktop" "$A/"
cp "$A/usr/share/icons/hicolor/256x256/apps/flickerless.png" "$A/"
ln -sf flickerless.png "$A/.DirIcon"
mksquashfs "$A" app.squashfs -root-owned -noappend -comp zstd -quiet
cat "$RUNTIME" app.squashfs > Flickerless-x86_64.AppImage
chmod +x Flickerless-x86_64.AppImage
rm app.squashfs
echo "built linux/Flickerless-x86_64.AppImage"

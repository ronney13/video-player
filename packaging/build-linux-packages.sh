#!/usr/bin/env bash
# Gera os pacotes Linux do Video Player: .deb, .rpm e AppImage.
# Requer um build já configurado (build-linux) e as ferramentas do README.
#
# Uso:  bash packaging/build-linux-packages.sh

set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

VERSION="${VERSION:-$(sed -n 's/^project(video_player VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)}"
BUILD="${BUILD:-build-linux}"
OUT="$ROOT/dist-linux"
APP="video_player"

echo "== Video Player $VERSION =="
cmake --build "$BUILD" -j"$(nproc)"

rm -rf "$OUT"
mkdir -p "$OUT"

# os pacotes são montados no filesystem do Linux (o /mnt/c força permissões 777)
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# ---------------------------------------------------------------------------
# instalação em staging
# ---------------------------------------------------------------------------
STAGE="$OUT/stage"
cmake --install "$BUILD" --prefix "$STAGE/usr" >/dev/null
echo "== staging =="
find "$STAGE" -type f | sed "s|$STAGE||"

# ---------------------------------------------------------------------------
# .deb
# ---------------------------------------------------------------------------
echo "== .deb =="
DEB="$WORK/deb"
mkdir -p "$DEB"
cp -r "$STAGE/usr" "$DEB/"
mkdir -p "$DEB/DEBIAN"

# dependências de runtime (Ubuntu 24.04/Mint 22 em diante)
DEPS="libc6, libstdc++6, libsdl2-2.0-0, libsdl2-ttf-2.0-0, libx11-6, libvlc5, libvlccore9, libavformat60, libavcodec60, libavutil58, libswscale7, libswresample4, libpulse0"
SIZE_KB="$(du -sk "$DEB/usr" | cut -f1)"

cat > "$DEB/DEBIAN/control" <<EOF
Package: video-player
Version: $VERSION
Architecture: amd64
Maintainer: ronney13 <ronney13@users.noreply.github.com>
Section: video
Priority: optional
Depends: $DEPS
Installed-Size: $SIZE_KB
Homepage: https://github.com/ronney13/video-player
Description: Player de video em C++ com interface liquid glass
 Player de video para Linux com interface "liquid glass" desenhada
 em SDL2 e backends libVLC e FFmpeg. Aceita praticamente qualquer
 formato de video.
EOF

dpkg-deb --build "$DEB" "$OUT/video-player_${VERSION}_amd64.deb" >/dev/null
chmod 755 "$DEB/DEBIAN" && chmod 644 "$DEB/DEBIAN/control"
dpkg-deb --build "$DEB" "$OUT/video-player_${VERSION}_amd64.deb" >/dev/null
echo "   dist-linux/video-player_${VERSION}_amd64.deb"

# ---------------------------------------------------------------------------
# .rpm
# ---------------------------------------------------------------------------
echo "== .rpm =="
RPMDIR="$WORK/rpmbuild"
mkdir -p "$RPMDIR"/{BUILD,RPMS,SOURCES,SPECS,SRPMS}
rm -rf "$RPMDIR/SOURCES/usr"
cp -r "$STAGE/usr" "$RPMDIR/SOURCES/usr"

cat > "$RPMDIR/SPECS/video-player.spec" <<EOF
Name:           video-player
Version:        $VERSION
Release:        1%{?dist}
Summary:        Player de video em C++ com interface liquid glass
License:        GPL-3.0-or-later
URL:            https://github.com/ronney13/video-player
BuildArch:      x86_64
Requires:       SDL2 SDL2_ttf libX11
# libVLC e FFmpeg: vlc-libs/ffmpeg-libs (Fedora RPM Fusion) ou equivalentes

%description
Player de video para Linux com interface "liquid glass" desenhada em
SDL2 e backends libVLC e FFmpeg. Aceita praticamente qualquer formato.

%install
mkdir -p %{buildroot}
cp -r %{_sourcedir}/usr %{buildroot}/

%files
/usr/bin/video_player
/usr/share/video-player
/usr/share/applications/video-player.desktop
/usr/share/icons/hicolor/256x256/apps/video-player.png
EOF

rpmbuild --define "_topdir $RPMDIR" -bb "$RPMDIR/SPECS/video-player.spec" >/dev/null 2>&1 ||
    rpmbuild --define "_topdir $RPMDIR" -bb "$RPMDIR/SPECS/video-player.spec" | tail -5
cp "$RPMDIR"/RPMS/x86_64/*.rpm "$OUT/" 2>/dev/null || true
echo "   $(ls "$OUT"/*.rpm 2>/dev/null | xargs -n1 basename 2>/dev/null)"

# ---------------------------------------------------------------------------
# AppImage
# ---------------------------------------------------------------------------
echo "== AppImage =="
APPDIR="$WORK/VideoPlayer.AppDir"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/lib" "$APPDIR/usr/share/video-player" \
         "$APPDIR/usr/share/applications" "$APPDIR/usr/share/icons/hicolor/256x256/apps"

cp "$STAGE/usr/bin/$APP" "$APPDIR/usr/bin/"
cp -r "$STAGE/usr/share/video-player/fonts" "$APPDIR/usr/share/video-player/"
cp "$ROOT/packaging/video-player.desktop" "$APPDIR/"
cp "$ROOT/packaging/video-player.desktop" "$APPDIR/usr/share/applications/"
cp "$ROOT/docs/icon.png" "$APPDIR/video-player.png"
cp "$ROOT/docs/icon.png" "$APPDIR/usr/share/icons/hicolor/256x256/apps/video-player.png"

# empacota as bibliotecas de mídia (SDL2, VLC, FFmpeg) mas não as do sistema
BUNDLE_KEEP='^(libSDL2|libav|libsw|libvlc|libvlccore|libpostproc|libswresample)'
BUNDLE_SKIP='^(libc|libm|libdl|libpthread|librt|libstdc|libgcc|libX|libxcb|libGL|libEGL|libdrm|libwayland|libasound|libpulse|libdbus|libsystemd|libfontconfig|libfreetype|libharfbuzz|libz\.|liblzma|libbz2|libpng|libgomp|ld-linux|linux-vdso)'
for lib in $(ldd "$APPDIR/usr/bin/$APP" | awk '/=> \// { print $3 }'); do
    base="$(basename "$lib")"
    if [[ "$base" =~ $BUNDLE_KEEP ]] && ! [[ "$base" =~ $BUNDLE_SKIP ]]; then
        cp -L "$lib" "$APPDIR/usr/lib/" 2>/dev/null || true
    fi
done
# dependências de segundo nível dos bundlados (ex.: libavcodec -> libvpx)
for round in 1 2; do
    for lib in "$APPDIR"/usr/lib/*.so*; do
        [ -f "$lib" ] || continue
        for dep in $(ldd "$lib" 2>/dev/null | awk '/=> \// { print $3 }'); do
            base="$(basename "$dep")"
            if [[ "$base" =~ $BUNDLE_KEEP ]] && ! [[ "$base" =~ $BUNDLE_SKIP ]] &&
               [ ! -f "$APPDIR/usr/lib/$base" ]; then
                cp -L "$dep" "$APPDIR/usr/lib/" 2>/dev/null || true
            fi
        done
    done
done

# plugins do VLC
VLC_PLUGINS="$(find /usr/lib -type d -name plugins -path "*vlc*" | head -1)"
if [ -n "$VLC_PLUGINS" ]; then
    cp -r "$VLC_PLUGINS" "$APPDIR/usr/lib/vlc-plugins"
fi

cat > "$APPDIR/AppRun" <<'EOF'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
export LD_LIBRARY_PATH="$HERE/usr/lib:$LD_LIBRARY_PATH"
[ -d "$HERE/usr/lib/vlc-plugins" ] && export VLC_PLUGIN_PATH="$HERE/usr/lib/vlc-plugins"
exec "$HERE/usr/bin/video_player" "$@"
EOF
chmod +x "$APPDIR/AppRun"

# appimagetool (extrai sem precisar de FUSE)
TOOL_DIR="$OUT/appimagetool"
if [ ! -d "$TOOL_DIR/squashfs-root" ]; then
    mkdir -p "$TOOL_DIR"
    curl -sSL -o "$TOOL_DIR/appimagetool.AppImage" \
        "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage"
    chmod +x "$TOOL_DIR/appimagetool.AppImage"
    ( cd "$TOOL_DIR" && ./appimagetool.AppImage --appimage-extract >/dev/null )
fi

ARCH=x86_64 "$TOOL_DIR/squashfs-root/AppRun" "$APPDIR" "$OUT/VideoPlayer-${VERSION}-x86_64.AppImage" >/dev/null
echo "   dist-linux/VideoPlayer-${VERSION}-x86_64.AppImage"

echo
echo "== pacotes gerados =="
ls -lh "$OUT"/*.deb "$OUT"/*.rpm "$OUT"/*.AppImage 2>/dev/null | awk '{ print "   " $9 " (" $5 ")" }'

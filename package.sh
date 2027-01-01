#!/bin/bash
set -e
ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD="$ROOT/build"
DIST="$ROOT/dist"
DEBROOT="$BUILD/debroot_$(date +%s)"

BIN="$BUILD/FT2Scope"
[ -x "$BIN" ] || { echo "Run ./build.sh first"; exit 1; }

mkdir -p "$DEBROOT/DEBIAN" "$DEBROOT/usr/bin" "$DEBROOT/usr/share/applications" \
         "$DEBROOT/opt/ft2scope/bin" "$DEBROOT/opt/ft2scope/lib" "$DEBROOT/opt/ft2scope/share"

cp "$BIN" "$DEBROOT/opt/ft2scope/bin/FT2Scope"
chmod 755 "$DEBROOT/opt/ft2scope/bin/FT2Scope"

python3 "$ROOT/tools/collect_libs.py" "$BIN" "$DEBROOT/opt/ft2scope/lib"

# UI fonts (not system dependencies).
for f in /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc \
         /usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc; do
    if [ -f "$f" ]; then cp "$f" "$DEBROOT/opt/ft2scope/share/NotoSansCJK-Regular.ttc"; break; fi
done
if [ -f /usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf ]; then
    cp /usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf \
       "$DEBROOT/opt/ft2scope/share/LiberationSans-Regular.ttf"
fi

# Demo and reference modules.
for f in "$ROOT"/assets/*; do
    [ -f "$f" ] && cp "$f" "$DEBROOT/opt/ft2scope/share/"
done

cat > "$DEBROOT/usr/bin/ft2scope" <<'EOF'
#!/bin/sh
SELF=$(readlink -f "$0")
PREFIX=$(dirname "$(dirname "$(dirname "$SELF")")")
APPDIR="$PREFIX/opt/ft2scope"
if [ ! -x "$APPDIR/bin/FT2Scope" ]; then APPDIR=/opt/ft2scope; fi
export LD_LIBRARY_PATH="$APPDIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$APPDIR/bin/FT2Scope" "$@"
EOF
chmod 755 "$DEBROOT/usr/bin/ft2scope"

cat > "$DEBROOT/usr/share/applications/ft2scope.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=FT2Scope
GenericName=FastTracker 2 Player
Comment=FastTracker 2 module player with per-channel oscilloscope
Exec=/usr/bin/ft2scope %f
Icon=multimedia
Terminal=false
Categories=AudioVideo;Audio;Player;
MimeType=audio/xm;
EOF

cat > "$DEBROOT/DEBIAN/control" <<'EOF'
Package: ft2scope
Version: 1.0
Section: multimedia
Priority: optional
Architecture: amd64
Depends: libc6, libgtk-3-0, libcairo2, libgdk-pixbuf-2.0-0
Maintainer: FT2Scope Project <ft2scope@example.com>
Description: FastTracker 2 module player with per-channel oscilloscope
 FT2Scope plays XM/MOD/S3M modules using the ft2-clone audio engine, which is
 ported from the original FastTracker 2 replayer source. It provides all six
 resampler modes and a per-channel oscilloscope with zero-crossing centering,
 resizable and detachable window. Uses native GTK3 widgets on Linux and native
 Win32 controls on Windows; the pattern grid and oscilloscope are a self-drawn
 SDL canvas. Non-glibc runtime libraries are bundled.
EOF

mkdir -p "$DIST"
dpkg-deb --build --root-owner-group "$DEBROOT" "$DIST/ft2scope_1.0_amd64.deb"
echo "DEB: $DIST/ft2scope_1.0_amd64.deb"

# Source archive (vendored upstream code + our front-end + build scripts).
STAGE="$BUILD/source_$(date +%s)"
mkdir -p "$STAGE"
rm -rf "$STAGE/imgui"
cp -a "$ROOT/src" "$STAGE/"
cp -a "$ROOT/tools" "$STAGE/"
cp -a "$ROOT/assets" "$STAGE/"
cp -a "$ROOT/ft2-clone-src/ft2-clone-master" "$STAGE/ft2-clone"
cp -a "$ROOT/deps/sdl2dev/root/usr/include" "$STAGE/sdl2-headers"
cp "$ROOT/build.sh" "$ROOT/build_win64.sh" "$ROOT/package.sh" "$ROOT/README.txt" "$STAGE/" 2>/dev/null || true
rm -f "$DIST/FT2Scope-source.zip"
cd "$STAGE" && zip -qr "$DIST/FT2Scope-source.zip" .
echo "SRC: $DIST/FT2Scope-source.zip"

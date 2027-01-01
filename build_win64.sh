#!/bin/bash
# Cross-build FT2Scope for Windows x64 using MinGW-w64 (posix threads) + SDL2.
# The MinGW toolchain and Windows SDL2 dev headers/libs are kept under deps/
# so this needs no system-wide install and works from the project directory.
set -e
ROOT="$(cd "$(dirname "$0")" && pwd)"
SRC="$ROOT/ft2-clone-src/ft2-clone-master/src"
MW="$ROOT/deps/mingw/root/usr/bin"
SDLW="$ROOT/deps/sdl2win/SDL2-2.32.10/x86_64-w64-mingw32"
BUILD="$ROOT/build_win64"
OUT="$BUILD/FT2Scope.exe"

CC="$MW/x86_64-w64-mingw32-gcc"
CXX="$MW/x86_64-w64-mingw32-g++"
DLLTOOL="$MW/x86_64-w64-mingw32-dlltool"
WINDRES="$MW/x86_64-w64-mingw32-windres"

for t in "$CC" "$CXX"; do
    [ -x "$t" ] || { echo "missing cross compiler: $t" >&2; exit 1; }
done
[ -f "$SDLW/lib/libSDL2.dll.a" ] || { echo "missing Windows SDL2 lib" >&2; exit 1; }

rm -rf "$BUILD/imgui"
mkdir -p "$BUILD/engine" "$BUILD/app"

# ft2-clone engine. Linux build defines __LINUX_ALSA__; Windows uses SDL audio
# internally, so only the headless UI-extensions guard is needed.
CBASE="-DNDEBUG -DFT2SCOPE_HEADLESS -I$SDLW/include -I$SDLW/include/SDL2 -I$SRC -ffast-math -msse2 -mfpmath=sse -w"
for f in "$SRC"/mixer/*.c "$SRC"/ft2_audio.c "$SRC"/ft2_replayer.c; do
    b=$(basename "$f" .c); d=$(basename "$(dirname "$f")")
    o="$BUILD/engine/${d}_${b}.o"
    if [ ! -f "$o" ] || [ "$f" -nt "$o" ]; then
        "$CC" $CBASE -O3 -c "$f" -o "$o"
    fi
done
for f in "$SRC"/*.c "$SRC"/gfxdata/*.c "$SRC"/scopes/*.c "$SRC"/modloaders/*.c "$SRC"/smploaders/*.c; do
    b=$(basename "$f" .c); d=$(basename "$(dirname "$f")")
    [ "$b" = "ft2_main" ] && continue
    case "$f" in */mixer/*|*/ft2_audio.c|*/ft2_replayer.c) continue;; esac
    o="$BUILD/engine/${d}_${b}.o"
    if [ ! -f "$o" ] || [ "$f" -nt "$o" ]; then
        "$CC" $CBASE -O1 -c "$f" -o "$o"
    fi
done

# Front-end. Rebuild when any local header changes.
NEWEST_HDR=$(ls -t "$ROOT"/src/*.h 2>/dev/null | head -1)
CXXAPP="-std=c++17 -I$SDLW/include -I$SDLW/include/SDL2 -I$SRC -O2 -DNDEBUG -w"
for f in "$ROOT"/src/*.cpp "$ROOT"/src/*.c; do
    [ -e "$f" ] || continue
    b=$(basename "$f"); b=${b%.*}
    o="$BUILD/app/${b}.o"
    if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || { [ -n "$NEWEST_HDR" ] && [ "$NEWEST_HDR" -nt "$o" ]; }; then
        if [[ "$f" == *.cpp ]]; then
            "$CXX" $CXXAPP -c "$f" -o "$o"
        else
            "$CC" $CBASE -O2 -c "$f" -o "$o"
        fi
    fi
done

# Embed the application manifest (Common Controls v6 visual styles + DPI awareness).
RES="$BUILD/ft2scope_res.o"
"$WINDRES" -I"$ROOT/src" -i "$ROOT/src/ft2scope.rc" -o "$RES"

# SDL2 statically linked; Windows system libs it depends on.
SYSLIBS="-lmingw32 -lSDL2main -lSDL2 -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lshell32 -lshlwapi -lsetupapi -lcfgmgr32 -lversion -luuid -lpthread -lcomctl32 -lcomdlg32 -luxtheme -ldwmapi"
# GUI build: -mwindows hides the console window.
"$CXX" -static-libgcc -static-libstdc++ -static -mwindows -o "$OUT" \
    "$BUILD"/engine/*.o "$BUILD"/app/*.o "$RES" \
    -L"$SDLW/lib" $SYSLIBS
# Console build: same code, keeps the console for debugging/logs.
"$CXX" -static-libgcc -static-libstdc++ -static -o "$BUILD/FT2Scope_console.exe" \
    "$BUILD"/engine/*.o "$BUILD"/app/*.o "$RES" \
    -L"$SDLW/lib" $SYSLIBS

mkdir -p "$BUILD/dist"
cp -f "$OUT" "$BUILD/dist/FT2Scope.exe"
cp -f "$BUILD/FT2Scope_console.exe" "$BUILD/dist/FT2Scope_console.exe"
cp -f "$SDLW/bin/SDL2.dll" "$BUILD/dist/SDL2.dll"
cp -f "$ROOT/deps/mingw/root/usr/x86_64-w64-mingw32/lib/libwinpthread-1.dll" "$BUILD/dist/libwinpthread-1.dll" 2>/dev/null || true
# Bundle a CJK font next to the exe so Chinese UI text always renders on any
# Windows install (system fonts are still used as a fallback by loadFont()).
for f in /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc \
         /usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc \
         "$BUILD/debroot/opt/ft2scope/share/NotoSansCJK-Regular.ttc"; do
    if [ -f "$f" ]; then cp -f "$f" "$BUILD/dist/NotoSansCJK-Regular.ttc"; break; fi
done
( cd "$BUILD/dist" && zip -q "$BUILD/FT2Scope-win64.zip" FT2Scope.exe FT2Scope_console.exe SDL2.dll libwinpthread-1.dll NotoSansCJK-Regular.ttc )

echo "Built: $OUT"
echo "Package: $BUILD/FT2Scope-win64.zip"

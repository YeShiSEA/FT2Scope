#!/bin/bash
set -e
ROOT="$(cd "$(dirname "$0")" && pwd)"
SRC="$ROOT/ft2-clone-src/ft2-clone-master/src"
SDLROOT="$ROOT/deps/sdl2dev/root"
BUILD="$ROOT/build"
OUT="$BUILD/FT2Scope"

# Clean stale ImGui objects so they never leak into the native build.
rm -rf "$BUILD/imgui"
mkdir -p "$BUILD/engine" "$BUILD/app"

CBASE="-DNDEBUG -DFT2SCOPE_HEADLESS -D__LINUX_ALSA__ -I$SDLROOT/usr/include -I$SDLROOT/usr/include/x86_64-linux-gnu -I$SRC -ffast-math -msse2 -mfpmath=sse -w"

# Audio-critical files are compiled with the exact upstream optimization flags.
for f in "$SRC"/mixer/*.c "$SRC"/ft2_audio.c "$SRC"/ft2_replayer.c; do
    b=$(basename "$f" .c); d=$(basename "$(dirname "$f")")
    o="$BUILD/engine/${d}_${b}.o"
    if [ ! -f "$o" ] || [ "$f" -nt "$o" ]; then
        gcc $CBASE -O3 -c "$f" -o "$o"
    fi
done

# Remaining engine files (GUI/data) do not affect audio bit-exactness.
for f in "$SRC"/*.c "$SRC"/gfxdata/*.c "$SRC"/scopes/*.c "$SRC"/modloaders/*.c "$SRC"/smploaders/*.c; do
    b=$(basename "$f" .c); d=$(basename "$(dirname "$f")")
    [ "$b" = "ft2_main" ] && continue
    case "$f" in */mixer/*|*/ft2_audio.c|*/ft2_replayer.c) continue;; esac
    o="$BUILD/engine/${d}_${b}.o"
    if [ ! -f "$o" ] || [ "$f" -nt "$o" ]; then
        gcc $CBASE -O1 -c "$f" -o "$o"
    fi
done

# Front-end: native GTK3 window/widgets + SDL self-drawn canvas.
# Rebuild an object when any local header changes.
NEWEST_HDR=$(ls -t "$ROOT"/src/*.h 2>/dev/null | head -1)
CXXAPP="-std=c++17 -I$SDLROOT/usr/include -I$SDLROOT/usr/include/x86_64-linux-gnu -I$SRC -O2 -DNDEBUG -w"
for f in "$ROOT"/src/*.cpp "$ROOT"/src/*.c; do
    [ -e "$f" ] || continue
    b=$(basename "$f"); b=${b%.*}
    o="$BUILD/app/${b}.o"
    if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || { [ -n "$NEWEST_HDR" ] && [ "$NEWEST_HDR" -nt "$o" ]; }; then
        if [[ "$f" == *.cpp ]]; then
            g++ $CXXAPP -c "$f" -o "$o"
        else
            gcc $CBASE -O2 -c "$f" -o "$o"
        fi
    fi
done

# GTK3 is loaded dynamically at runtime via dlopen (no dev headers needed).
g++ -o "$OUT" "$BUILD"/engine/*.o "$BUILD"/app/*.o \
    /usr/lib/x86_64-linux-gnu/libSDL2-2.0.so.0 -lm -lpthread -ldl

echo "Built: $OUT"

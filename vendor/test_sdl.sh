#!/bin/sh
# SDL2 test: build demo_sdl, run it under the dummy video driver, require
# the pixel probes to pass and the PPM frame dump to exist.
cd "$(dirname "$0")"

# locate libSDL2.so (dev symlink); fall back to the sandbox linker dir, then
# to linking the runtime soname directly on systems without the dev package
SDL_LDFLAGS="-lSDL2"
if ! ldconfig -p 2>/dev/null | grep -q "libSDL2.so "; then
  if [ -f "/home/z/my-project/lib/libSDL2.so" ]; then
    SDL_LDFLAGS="-lSDL2 -L/home/z/my-project/lib"
  elif ldconfig -p 2>/dev/null | grep -q "libSDL2-2.0.so.0"; then
    SDL_LDFLAGS="-l:libSDL2-2.0.so.0"
  else
    echo "sdl: libSDL2 not found; skipping SDL test"
    exit 0
  fi
fi

./truck demo_sdl.truck $SDL_LDFLAGS -o /tmp/test_sdl_bin || { echo "sdl: compile failed"; exit 1; }

rm -f /tmp/test_sdl.ppm
SDL_VIDEODRIVER=dummy /tmp/test_sdl_bin /tmp/test_sdl.ppm > /tmp/test_sdl_out.txt 2>&1
rc=$?
if [ "$rc" != 0 ]; then
  echo "sdl: demo exited $rc"
  cat /tmp/test_sdl_out.txt
  exit 1
fi
grep -q "sdl demo ok" /tmp/test_sdl_out.txt || { echo "sdl: missing ok line"; cat /tmp/test_sdl_out.txt; exit 1; }
[ -s /tmp/test_sdl.ppm ] || { echo "sdl: ppm missing or empty"; exit 1; }
head -c 2 /tmp/test_sdl.ppm | grep -q "P6" || { echo "sdl: ppm magic wrong"; exit 1; }
sz=$(wc -c < /tmp/test_sdl.ppm)
[ "$sz" = "921615" ] || { echo "sdl: unexpected ppm size $sz (want 640*480*3+15)"; exit 1; }

echo "sdl: render + pixel readback + ppm ok"

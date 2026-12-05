#!/bin/sh
# Builds the Azimuth-DLSS proxy (x86_64 Windows) with Zig.
#   ZIG=/path/to/zig ./build.sh
#   Player candidates are packaged from exact CI builds; see docs/README.md.
#
# azimuth_ngx.dll is built separately with MSVC using bridge/build_bridge.bat.
set -e
cd "$(dirname "$0")"
if [ "${1:-}" = "release" ]; then
    echo "The legacy two-DLL release target is retired on the candidate branch." >&2
    echo "Use the pinned Windows CI player artifact (tools/package_release.py)." >&2
    exit 1
fi
ZIG=${ZIG:-./zig}

mkdir -p build
"$ZIG" cc -target x86_64-windows-gnu -shared -O2 -Wall -Wextra -Wno-unused-parameter -Werror \
    -o build/dxgi.dll \
    src/proxy.c src/hooks.c src/dlss.c src/game_profiles.c \
    src/games/fh2.c src/games/fh3.c src/dxgi.def \
    -luser32 -lkernel32 -lbcrypt
echo "built build/dxgi.dll"

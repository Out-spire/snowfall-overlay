#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${1:-$(uname -m)}"
BUILD="$ROOT/build/linux-$ARCH"
DIST="$ROOT/dist/linux-$ARCH"

mkdir -p "$BUILD/protocols" "$DIST"

XDG_XML="/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml"
LAYER_XML="$ROOT/src/linux/protocols/wlr-layer-shell-unstable-v1.xml"

if [[ ! -f "$XDG_XML" ]]; then
    echo "ERROR: $XDG_XML not found. Install wayland-protocols package." >&2
    exit 1
fi

wayland-scanner client-header "$XDG_XML" "$BUILD/protocols/xdg-shell-client-protocol.h"
wayland-scanner private-code  "$XDG_XML" "$BUILD/protocols/xdg-shell-protocol.c"

wayland-scanner client-header "$LAYER_XML" "$BUILD/protocols/wlr-layer-shell-unstable-v1-client-protocol.h"
wayland-scanner private-code  "$LAYER_XML" "$BUILD/protocols/wlr-layer-shell-unstable-v1-protocol.c"

cc -O2 -I"$BUILD/protocols" -c "$BUILD/protocols/xdg-shell-protocol.c" -o "$BUILD/xdg-shell-protocol.o"
cc -O2 -I"$BUILD/protocols" -c "$BUILD/protocols/wlr-layer-shell-unstable-v1-protocol.c" -o "$BUILD/wlr-layer-shell-protocol.o"

c++ -std=c++17 -O2 -Wall -Wextra -Wno-missing-field-initializers \
    -I"$BUILD/protocols" \
    "$ROOT/src/linux/main_linux.cpp" \
    "$ROOT/src/linux/x11_overlay.cpp" \
    "$ROOT/src/linux/wayland_overlay.cpp" \
    "$BUILD/xdg-shell-protocol.o" \
    "$BUILD/wlr-layer-shell-protocol.o" \
    -o "$DIST/snowfall-overlay" \
    -lX11 -lXrandr -lXext -lXfixes -lGL -lEGL -lGLESv2 -lwayland-client -lwayland-egl -lpthread

strip "$DIST/snowfall-overlay" || true
echo "Built Linux binary: $DIST/snowfall-overlay"
file "$DIST/snowfall-overlay"

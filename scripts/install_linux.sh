#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
BIN_DIR="${XDG_BIN_HOME:-$HOME/.local/bin}"
APP_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
AUTOSTART_DIR="${XDG_CONFIG_HOME:-$HOME/.config}/autostart"

if [[ "${1:-}" == "--uninstall" ]]; then
    rm -f "$BIN_DIR/snowfall-overlay"
    rm -f "$APP_DIR/snowfall-overlay.desktop"
    rm -f "$AUTOSTART_DIR/snowfall-overlay.desktop"
    echo "Snowfall Overlay uninstalled."
    exit 0
fi

if [[ ! -f "$SCRIPT_DIR/snowfall-overlay" ]]; then
    echo "ERROR: snowfall-overlay binary not found next to install.sh" >&2
    exit 1
fi

mkdir -p "$BIN_DIR" "$APP_DIR"
install -m 755 "$SCRIPT_DIR/snowfall-overlay" "$BIN_DIR/snowfall-overlay"

cat > "$APP_DIR/snowfall-overlay.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Snowfall Overlay
Comment=Lightweight native desktop snowfall overlay
Exec=$BIN_DIR/snowfall-overlay
Terminal=false
Categories=Utility;
StartupNotify=false
EOF

if [[ "${1:-}" == "--autostart" ]]; then
    mkdir -p "$AUTOSTART_DIR"
    cp "$APP_DIR/snowfall-overlay.desktop" "$AUTOSTART_DIR/snowfall-overlay.desktop"
    echo "Autostart enabled: $AUTOSTART_DIR/snowfall-overlay.desktop"
fi

echo "Installed: $BIN_DIR/snowfall-overlay"
echo "Launcher:  $APP_DIR/snowfall-overlay.desktop"
echo "Run 'snowfall-overlay' (or '$BIN_DIR/snowfall-overlay'). Use './install.sh --uninstall' to remove."

#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DIST="$ROOT/dist/macos-universal"
APP="$DIST/SnowfallOverlay.app"

rm -rf "$DIST"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"

COMMON_FLAGS=(
    -std=c++17 -O2 -fobjc-arc -Wall -Wextra -Wno-deprecated-declarations
    -mmacosx-version-min=11.0
    -framework Cocoa -framework Metal -framework QuartzCore -framework CoreVideo
)

clang++ "${COMMON_FLAGS[@]}" -arch arm64 \
    "$ROOT/src/macos/main_mac.mm" -o "$DIST/SnowfallOverlay-arm64"

clang++ "${COMMON_FLAGS[@]}" -arch x86_64 \
    "$ROOT/src/macos/main_mac.mm" -o "$DIST/SnowfallOverlay-x86_64"

lipo -create -output "$APP/Contents/MacOS/SnowfallOverlay" \
    "$DIST/SnowfallOverlay-arm64" "$DIST/SnowfallOverlay-x86_64"

rm -f "$DIST/SnowfallOverlay-arm64" "$DIST/SnowfallOverlay-x86_64"
cp "$ROOT/src/macos/Info.plist" "$APP/Contents/Info.plist"

codesign --force --deep --sign - "$APP"

DMG_STAGE="$DIST/dmg_stage"
rm -rf "$DMG_STAGE"
mkdir -p "$DMG_STAGE"
cp -R "$APP" "$DMG_STAGE/"
ln -s /Applications "$DMG_STAGE/Applications"
hdiutil create -volname "Snowfall Overlay" -srcfolder "$DMG_STAGE" -ov -format UDZO \
    "$ROOT/dist/SnowfallOverlay-macos-universal.dmg"
rm -rf "$DMG_STAGE"

echo "Built Universal macOS bundle: $APP"
echo "Built macOS DMG: $ROOT/dist/SnowfallOverlay-macos-universal.dmg"
file "$APP/Contents/MacOS/SnowfallOverlay"

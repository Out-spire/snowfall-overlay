# Snowfall Overlay

Ultra-lightweight, native desktop snowfall overlay for **Windows**, **macOS**, and **Linux** (X11 + Wayland).

> Лёгкая нативная программа, накладывающая плавный падающий снег поверх всех обычных окон с минимальной нагрузкой на ПК и автоматическим скрытием на полноэкранных приложениях.

## Features / Возможности

- **Native GPU rendering on every OS / Нативный GPU-рендеринг:**
  - **Windows:** Direct3D 11 + DirectComposition (`DXGI_ALPHA_MODE_PREMULTIPLIED`)
  - **macOS:** Metal + Cocoa (`CAMetalLayer` + `CVDisplayLink`, Universal arm64 + x86_64)
  - **Linux:** X11 (OpenGL 3.3 Core + GLX 32-bit ARGB + XFixes click-through) & Wayland (`wlr-layer-shell` + EGL + OpenGL ES 3.0)
- **Any refresh rate (<60 Hz, 60 Hz, 120/144/240/360 Hz+):**
  - Frame-rate independent physics (`dt` clamped to `[0.5ms, 100ms]`), so snowflakes fall at the exact same speed at 24/30/48/50 Hz, 60 Hz, and 120/144/240/360 Hz.
  - Synchronized natively to display VSync (`DwmFlush` on Windows, `CVDisplayLink` on macOS, `wl_surface_frame` / GLX VSync + XRandR refresh-rate pacing on Linux).
- **Minimal CPU & GPU usage (~0.1–0.2% CPU):**
  - All snowflakes are simulated entirely on the GPU in a single instanced draw call (`DrawInstanced` / `drawPrimitives` / `glDrawArraysInstanced`) — zero CPU particle loops.
  - Completely sleeps (0% CPU, 0% GPU) when paused, screen-locked, or hidden behind fullscreen apps.
- **Auto-hides on fullscreen apps (per monitor) / Не перекрывает полноэкранные приложения:**
  - **Windows:** detects both exclusive DirectX fullscreen / presentation mode (`SHQueryUserNotificationState`) and borderless fullscreen games, browser F11, YouTube/VLC fullscreen (`DWMWA_EXTENDED_FRAME_BOUNDS`), hiding per monitor.
  - **macOS:** automatically excluded from macOS Fullscreen Spaces and hides per monitor when borderless fullscreen windows are active.
  - **Linux:** X11 checks `_NET_WM_STATE_FULLSCREEN` & monitor bounds per monitor; Wayland places surfaces on `LAYER_TOP` so compliant compositors (Hyprland, Sway, KDE Plasma Wayland, wlroots) natively render fullscreen apps above the snow.
- **100% Click-through & multi-monitor HiDPI support.**
- **System tray / Menu bar controls (Windows & macOS, auto EN/RU UI):**
  - Live status & FPS indicator, Pause/Resume, Intensity (Light / Medium / Heavy), Speed (Slow / Normal / Fast), Brightness (55% / 80% / 100%), Wind toggle, Autostart, Quit.

## Downloads / Скачать

Pre-built binaries for all supported systems are available on the [Releases](../../releases) page:

| Platform | Architecture | File |
|---|---|---|
| **Windows** | x64 (64-bit) | `SnowfallOverlay-windows-x64.exe` / `.zip` |
| **Windows** | ARM64 | `SnowfallOverlay-windows-arm64.exe` / `.zip` |
| **Windows** | x86 (32-bit) | `SnowfallOverlay-windows-x86.exe` / `.zip` |
| **macOS 11+** | Apple Silicon + Intel (Universal) | `SnowfallOverlay-macos-universal.dmg` / `.zip` |
| **Linux** | x64 (X11 + Wayland) | `SnowfallOverlay-linux-x64.tar.gz` |
| **Linux** | ARM64 (X11 + Wayland) | `SnowfallOverlay-linux-arm64.tar.gz` |

### Linux Usage

```bash
# Quick install to ~/.local/bin and desktop menu (add --autostart to start on login):
./install.sh

# Or run directly without installing:
./snowfall-overlay --density medium --speed slow --opacity soft
```

Options: `--density light|medium|heavy`, `--speed slow|normal|fast`, `--opacity soft|normal|bright`, `--no-wind`, `--backend auto|wayland|x11`.
Send `kill -USR1 <pid>` to toggle pause/resume. Optional config file: `~/.config/snowfall-overlay/config.ini`.

> Note for Linux: X11 requires a compositor (picom, KWin, Mutter, XFWM4, etc.) for transparency; Wayland native mode uses `wlr-layer-shell` (Hyprland, Sway, KDE Plasma Wayland, wlroots) and automatically falls back to X11/XWayland on GNOME Wayland.

## Building from Source / Сборка из исходников

### Windows (MSVC + Windows 10/11 SDK)
```bat
scripts\build_windows.bat x64
:: or: scripts\build_windows.bat arm64
:: or: scripts\build_windows.bat x86
```

### macOS (Xcode Command Line Tools)
```bash
./scripts/build_macos.sh
```

### Linux (Ubuntu / Debian)
```bash
sudo apt install build-essential pkg-config libx11-dev libxrandr-dev libxext-dev libxfixes-dev libgl-dev libegl-dev libgles-dev libwayland-dev wayland-protocols
./scripts/build_linux.sh
```

## License

[MIT](LICENSE)

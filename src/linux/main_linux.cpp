#include "backends.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

namespace snow_linux {

std::atomic<bool> gRunning{true};
std::atomic<bool> gTogglePauseRequested{false};

}

namespace {

void HandleSignal(int sig) {
    if (sig == SIGUSR1) {
        snow_linux::gTogglePauseRequested.store(true, std::memory_order_release);
    } else {
        snow_linux::gRunning.store(false, std::memory_order_release);
    }
}

void PrintUsage(const char* prog) {
    std::printf(
        "Snowfall Overlay (Linux X11 + Wayland)\n"
        "Usage: %s [options]\n\n"
        "Options:\n"
        "  --density light|medium|heavy   Snow intensity (default: medium)\n"
        "  --speed   slow|normal|fast     Fall speed (default: slow)\n"
        "  --opacity soft|normal|bright   Snowflake brightness (default: soft)\n"
        "  --no-wind                      Disable wind drift\n"
        "  --backend auto|wayland|x11     Display backend (default: auto)\n"
        "  -h, --help                     Show this help\n\n"
        "Signals:\n"
        "  kill -USR1 <pid>               Toggle pause/resume\n"
        "  Ctrl+C / SIGTERM               Clean exit\n",
        prog
    );
}

void LoadConfigFile(snow::Config& cfg) {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    std::string path;
    if (xdg && xdg[0]) path = std::string(xdg) + "/snowfall-overlay/config.ini";
    else if (home && home[0]) path = std::string(home) + "/.config/snowfall-overlay/config.ini";
    else return;

    std::ifstream in(path);
    if (!in.is_open()) return;

    std::string line;
    while (std::getline(in, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        if (key == "density") cfg.densityLevel = std::clamp(std::atoi(val.c_str()), 0, 2);
        else if (key == "speed") cfg.speedLevel = std::clamp(std::atoi(val.c_str()), 0, 2);
        else if (key == "opacity") cfg.opacityLevel = std::clamp(std::atoi(val.c_str()), 0, 2);
        else if (key == "wind") cfg.windEnabled = (std::atoi(val.c_str()) != 0);
    }
}

}

int main(int argc, char* argv[]) {
    snow::Config cfg;
    LoadConfigFile(cfg);

    std::string backend = "auto";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            PrintUsage(argv[0]);
            return 0;
        } else if (arg == "--no-wind") {
            cfg.windEnabled = false;
        } else if (arg == "--density" && i + 1 < argc) {
            std::string v = argv[++i];
            if (v == "light") cfg.densityLevel = 0;
            else if (v == "medium") cfg.densityLevel = 1;
            else if (v == "heavy") cfg.densityLevel = 2;
        } else if (arg == "--speed" && i + 1 < argc) {
            std::string v = argv[++i];
            if (v == "slow") cfg.speedLevel = 0;
            else if (v == "normal") cfg.speedLevel = 1;
            else if (v == "fast") cfg.speedLevel = 2;
        } else if (arg == "--opacity" && i + 1 < argc) {
            std::string v = argv[++i];
            if (v == "soft") cfg.opacityLevel = 0;
            else if (v == "normal") cfg.opacityLevel = 1;
            else if (v == "bright") cfg.opacityLevel = 2;
        } else if (arg == "--backend" && i + 1 < argc) {
            backend = argv[++i];
        } else {
            std::fprintf(stderr, "Unknown option: %s\n", arg.c_str());
            PrintUsage(argv[0]);
            return 2;
        }
    }

    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);
    std::signal(SIGUSR1, HandleSignal);

    const char* wlEnv = std::getenv("WAYLAND_DISPLAY");
    const char* x11Env = std::getenv("DISPLAY");

    if (backend == "wayland") {
        int r = snow_linux::RunWaylandOverlay(cfg);
        if (r == -1) {
            std::fprintf(stderr, "Wayland layer-shell is not supported by this compositor.\n");
            return 1;
        }
        return r;
    }

    if (backend == "x11") {
        int r = snow_linux::RunX11Overlay(cfg);
        return r < 0 ? 1 : r;
    }

    if (wlEnv && wlEnv[0]) {
        int r = snow_linux::RunWaylandOverlay(cfg);
        if (r != -1) return r;
        std::fprintf(stderr, "Wayland compositor does not advertise wlr-layer-shell; falling back to X11...\n");
    }

    if (x11Env && x11Env[0]) {
        int r = snow_linux::RunX11Overlay(cfg);
        return r < 0 ? 1 : r;
    }

    std::fprintf(stderr, "No supported Wayland or X11 display server found.\n");
    return 1;
}


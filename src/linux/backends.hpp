#pragma once

#include <atomic>

#include "../common/snow_config.hpp"

namespace snow_linux {

extern std::atomic<bool> gRunning;
extern std::atomic<bool> gTogglePauseRequested;

int RunWaylandOverlay(snow::Config& config);
int RunX11Overlay(snow::Config& config);

}


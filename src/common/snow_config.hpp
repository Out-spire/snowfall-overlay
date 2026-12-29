#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace snow {

constexpr int kMaxFlakesPerMonitor = 1600;
constexpr uint32_t kFlakeRngSeed = 20261224u;

struct Config {
    int densityLevel = 1;
    int speedLevel = 0;
    int opacityLevel = 0;
    bool windEnabled = true;
    bool paused = false;

    int BaseFlakeCount() const {
        switch (densityLevel) {
            case 0: return 130;
            case 2: return 540;
            default: return 280;
        }
    }

    float SpeedMultiplier() const {
        switch (speedLevel) {
            case 0: return 0.65f;
            case 2: return 1.50f;
            default: return 1.00f;
        }
    }

    float OpacityMultiplier() const {
        switch (opacityLevel) {
            case 0: return 0.55f;
            case 2: return 1.00f;
            default: return 0.80f;
        }
    }
};

struct alignas(16) FlakeData {
    float startX;
    float startY;
    float speedY;
    float sizePx;
    float swayAmp;
    float swayFreq;
    float phase;
    float alpha;
    float spinSpeed;
    float style;
    float pad0;
    float pad1;
};

static_assert(sizeof(FlakeData) == 48, "FlakeData must remain 48 bytes for GPU buffer layout");

inline std::vector<FlakeData> GenerateFlakes(int count = kMaxFlakesPerMonitor) {
    std::vector<FlakeData> flakes(static_cast<size_t>(count));
    std::mt19937 rng(kFlakeRngSeed);
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);

    for (int i = 0; i < count; ++i) {
        FlakeData& f = flakes[static_cast<size_t>(i)];
        f.startX = u01(rng);
        f.startY = u01(rng);
        f.phase = u01(rng) * 6.2831853f;

        float layerRoll = u01(rng);
        if (layerRoll < 0.48f) {

            f.sizePx = 2.6f + u01(rng) * 2.2f;
            f.speedY = 32.0f + u01(rng) * 24.0f;
            f.swayAmp = 6.0f + u01(rng) * 10.0f;
            f.swayFreq = 0.55f + u01(rng) * 0.55f;
            f.alpha = 0.35f + u01(rng) * 0.22f;
            f.spinSpeed = (u01(rng) - 0.5f) * 0.5f;
            f.style = 0.0f;
        } else if (layerRoll < 0.82f) {

            f.sizePx = 5.0f + u01(rng) * 3.5f;
            f.speedY = 58.0f + u01(rng) * 36.0f;
            f.swayAmp = 14.0f + u01(rng) * 18.0f;
            f.swayFreq = 0.75f + u01(rng) * 0.70f;
            f.alpha = 0.56f + u01(rng) * 0.24f;
            f.spinSpeed = (u01(rng) - 0.5f) * 1.1f;
            f.style = 0.35f + u01(rng) * 0.35f;
        } else {

            f.sizePx = 8.8f + u01(rng) * 5.8f;
            f.speedY = 92.0f + u01(rng) * 54.0f;
            f.swayAmp = 22.0f + u01(rng) * 26.0f;
            f.swayFreq = 0.90f + u01(rng) * 0.75f;
            f.alpha = 0.68f + u01(rng) * 0.26f;
            f.spinSpeed = (u01(rng) - 0.5f) * 1.6f;
            f.style = 0.75f + u01(rng) * 0.25f;
        }
        f.pad0 = 0.0f;
        f.pad1 = 0.0f;
    }

    return flakes;
}

inline int FlakeCountForScreen(int baseFlakes, int widthPx, int heightPx) {
    double areaScale = (static_cast<double>(widthPx) * static_cast<double>(heightPx)) / (1920.0 * 1080.0);
    if (areaScale < 0.05) areaScale = 0.05;
    int count = static_cast<int>(std::lround(baseFlakes * std::sqrt(areaScale)));
    return std::clamp(count, 40, kMaxFlakesPerMonitor);
}

inline double ComputeWindVelocity(double simTime) {
    return 24.0 + 18.0 * std::sin(simTime * 0.23) + 10.0 * std::sin(simTime * 0.61 + 1.4);
}

}


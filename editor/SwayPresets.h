#pragma once

#include "EditorSession.h"

#include <array>
#include <numbers>

namespace aerig
{
struct SwayPreset
{
    const char* name;
    float frequencyHz;
    float amplitudeDegrees;
    float rootRatio;
    float exponent;
    float delaySeconds;
    float lagDegrees;
    float noise;
    float distance;
    float roundness;
};

inline constexpr std::array<SwayPreset, 7> kSwayPresets{{
    {"长发", 0.65f, 30.0f, 0.12f, 1.45f, 0.20f, 40.0f, 0.16f, 0.23f, 0.38f},
    {"刘海", 1.35f, 14.0f, 0.30f, 1.1f, 0.08f, 26.0f, 0.10f, 0.13f, 0.26f},
    {"裙摆", 0.90f, 24.0f, 0.18f, 1.25f, 0.12f, 28.0f, 0.16f, 0.20f, 0.40f},
    {"披风", 0.72f, 36.0f, 0.10f, 1.35f, 0.22f, 45.0f, 0.20f, 0.26f, 0.37f},
    {"旗帜", 1.80f, 28.0f, 0.08f, 1.0f, 0.095f, 55.0f, 0.15f, 0.20f, 0.28f},
    {"绳子", 0.75f, 38.0f, 0.16f, 1.2f, 0.23f, 36.0f, 0.06f, 0.24f, 0.27f},
    {"植物", 0.50f, 18.0f, 0.20f, 1.4f, 0.18f, 34.0f, 0.20f, 0.15f, 0.31f},
}};

inline void ApplySwayPreset(SwayConstraint& sway, const SwayPreset& preset)
{
    constexpr float radiansPerDegree = std::numbers::pi_v<float> / 180.0f;
    sway.frequencyHz = preset.frequencyHz;
    sway.amplitudeRadians = preset.amplitudeDegrees * radiansPerDegree;
    sway.rootAmplitudeRatio = preset.rootRatio;
    sway.falloffExponent = preset.exponent;
    sway.delaySecondsPerBone = preset.delaySeconds;
    sway.phaseLagRadians = preset.lagDegrees * radiansPerDegree;
    sway.noiseStrength = preset.noise;
    sway.motion = SwayMotion::JointOrbit;
    sway.distanceRatio = preset.distance;
    sway.roundness = preset.roundness;
}

struct PinSwayPreset
{
    const char* name;
    PinChainSwayConfig config;
};

inline constexpr std::array<PinSwayPreset, 5> kPinSwayPresets{{
    {"轻柔长发", {.frequencyHz = 0.85f, .tipAmplitudePx = 16.0f, .delayRadiansPerStep = 0.75f,
                  .falloffExponent = 1.6f, .noiseStrength = 0.20f}},
    {"飘带", {.frequencyHz = 1.40f, .tipAmplitudePx = 28.0f, .delayRadiansPerStep = 1.05f,
               .falloffExponent = 1.35f, .noiseStrength = 0.15f}},
    {"短发/刘海", {.frequencyHz = 1.25f, .tipAmplitudePx = 9.0f, .delayRadiansPerStep = 0.55f,
                   .falloffExponent = 1.8f, .noiseStrength = 0.25f}},
    {"裙摆", {.frequencyHz = 0.95f, .tipAmplitudePx = 22.0f, .delayRadiansPerStep = 0.60f,
               .falloffExponent = 1.45f, .noiseStrength = 0.18f}},
    {"旗帜", {.frequencyHz = 1.80f, .tipAmplitudePx = 24.0f, .delayRadiansPerStep = 1.20f,
               .falloffExponent = 1.15f, .noiseStrength = 0.22f}},
}};
} // namespace aerig

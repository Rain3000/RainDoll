#pragma once

#include "RigDocument.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>

namespace aerig
{
struct PhysicsPreset
{
    const char* name = "";
    bool translateX = false;
    bool translateY = false;
    bool rotate = true;
    bool scaleX = false;
    bool shearX = false;
    float inertiaRoot = 0.75f;
    float inertiaTip = 0.75f;
    float strengthRoot = 120.0f;
    float strengthTip = 120.0f;
    float dampingRoot = 8.0f;
    float dampingTip = 8.0f;
    float massRoot = 1.0f;
    float massTip = 1.0f;
    float angleLimitDegRoot = 40.0f;
    float angleLimitDegTip = 40.0f;
    float wind = 0.0f;
    float gravity = 0.0f;
    float speedLimit = 1800.0f;
    float mix = 1.0f;
};

inline std::span<const PhysicsPreset> PhysicsPresets() noexcept
{
    static constexpr std::array<PhysicsPreset, 10> kPresets{{
        {.name = "长发",
         .rotate = true,
         .inertiaRoot = 0.55f,
         .inertiaTip = 0.90f,
         .strengthRoot = 140.0f,
         .strengthTip = 70.0f,
         .dampingRoot = 7.5f,
         .dampingTip = 4.5f,
         .massRoot = 1.0f,
         .massTip = 1.1f,
         .angleLimitDegRoot = 28.0f,
         .angleLimitDegTip = 65.0f,
         .speedLimit = 1800.0f,
         .mix = 1.0f},
        {.name = "短发",
         .rotate = true,
         .inertiaRoot = 0.45f,
         .inertiaTip = 0.72f,
         .strengthRoot = 220.0f,
         .strengthTip = 150.0f,
         .dampingRoot = 10.5f,
         .dampingTip = 8.0f,
         .massRoot = 0.9f,
         .massTip = 0.9f,
         .angleLimitDegRoot = 15.0f,
         .angleLimitDegTip = 32.0f,
         .speedLimit = 1800.0f,
         .mix = 1.0f},
        {.name = "刘海",
         .rotate = true,
         .inertiaRoot = 0.40f,
         .inertiaTip = 0.68f,
         .strengthRoot = 260.0f,
         .strengthTip = 170.0f,
         .dampingRoot = 11.0f,
         .dampingTip = 8.5f,
         .massRoot = 0.8f,
         .massTip = 0.8f,
         .angleLimitDegRoot = 12.0f,
         .angleLimitDegTip = 26.0f,
         .speedLimit = 1800.0f,
         .mix = 1.0f},
        {.name = "马尾",
         .rotate = true,
         .inertiaRoot = 0.65f,
         .inertiaTip = 0.95f,
         .strengthRoot = 130.0f,
         .strengthTip = 65.0f,
         .dampingRoot = 6.0f,
         .dampingTip = 3.8f,
         .massRoot = 1.1f,
         .massTip = 1.2f,
         .angleLimitDegRoot = 35.0f,
         .angleLimitDegTip = 75.0f,
         .speedLimit = 2000.0f,
         .mix = 1.0f},
        {.name = "裙摆",
         .rotate = true,
         .inertiaRoot = 0.50f,
         .inertiaTip = 0.82f,
         .strengthRoot = 160.0f,
         .strengthTip = 95.0f,
         .dampingRoot = 8.0f,
         .dampingTip = 5.5f,
         .massRoot = 1.0f,
         .massTip = 1.1f,
         .angleLimitDegRoot = 22.0f,
         .angleLimitDegTip = 50.0f,
         .speedLimit = 1800.0f,
         .mix = 1.0f},
        {.name = "披风",
         .rotate = true,
         .inertiaRoot = 0.65f,
         .inertiaTip = 0.95f,
         .strengthRoot = 100.0f,
         .strengthTip = 48.0f,
         .dampingRoot = 5.8f,
         .dampingTip = 3.5f,
         .massRoot = 1.2f,
         .massTip = 1.3f,
         .angleLimitDegRoot = 35.0f,
         .angleLimitDegTip = 80.0f,
         .speedLimit = 2000.0f,
         .mix = 1.0f},
        {.name = "耳饰",
         .rotate = true,
         .inertiaRoot = 0.75f,
         .inertiaTip = 0.95f,
         .strengthRoot = 110.0f,
         .strengthTip = 80.0f,
         .dampingRoot = 3.5f,
         .dampingTip = 2.5f,
         .massRoot = 1.3f,
         .massTip = 1.4f,
         .angleLimitDegRoot = 45.0f,
         .angleLimitDegTip = 85.0f,
         .speedLimit = 1800.0f,
         .mix = 1.0f},
        {.name = "尾巴",
         .rotate = true,
         .inertiaRoot = 0.60f,
         .inertiaTip = 0.88f,
         .strengthRoot = 170.0f,
         .strengthTip = 90.0f,
         .dampingRoot = 6.5f,
         .dampingTip = 4.2f,
         .massRoot = 1.0f,
         .massTip = 1.1f,
         .angleLimitDegRoot = 30.0f,
         .angleLimitDegTip = 70.0f,
         .speedLimit = 1800.0f,
         .mix = 1.0f},
        {.name = "胸部",
         .translateY = true,
         .rotate = true,
         .inertiaRoot = 0.60f,
         .inertiaTip = 0.80f,
         .strengthRoot = 210.0f,
         .strengthTip = 180.0f,
         .dampingRoot = 5.5f,
         .dampingTip = 4.8f,
         .massRoot = 1.0f,
         .massTip = 1.0f,
         .angleLimitDegRoot = 12.0f,
         .angleLimitDegTip = 20.0f,
         .speedLimit = 1800.0f,
         .mix = 1.0f},
        {.name = "绳子",
         .rotate = true,
         .inertiaRoot = 0.70f,
         .inertiaTip = 0.96f,
         .strengthRoot = 90.0f,
         .strengthTip = 40.0f,
         .dampingRoot = 4.8f,
         .dampingTip = 2.8f,
         .massRoot = 1.0f,
         .massTip = 1.1f,
         .angleLimitDegRoot = 45.0f,
         .angleLimitDegTip = 95.0f,
         .speedLimit = 2000.0f,
         .mix = 1.0f},
    }};
    return kPresets;
}

inline bool IsValidPhysicsConstraint(const PhysicsConstraint& c) noexcept
{
    return std::isfinite(c.inertia) && c.inertia >= 0.0f && c.inertia <= 1.0f &&
           std::isfinite(c.strength) && c.strength >= 0.0f &&
           std::isfinite(c.damping) && c.damping >= 0.0f &&
           std::isfinite(c.mass) && c.mass > 0.0f &&
           std::isfinite(c.wind) && std::isfinite(c.gravity) &&
           std::isfinite(c.speedLimit) && c.speedLimit >= 0.0f &&
           std::isfinite(c.angleLimitRadians) && c.angleLimitRadians >= 0.0f &&
           std::isfinite(c.mix) && c.mix >= 0.0f && c.mix <= 1.0f;
}

inline bool IsValidPhysicsGlobals(const PhysicsGlobalSettings& g) noexcept
{
    return std::isfinite(g.inertia) && g.inertia >= 0.0f && g.inertia <= 1.0f &&
           std::isfinite(g.strength) && g.strength >= 0.0f &&
           std::isfinite(g.damping) && g.damping >= 0.0f &&
           std::isfinite(g.mass) && g.mass > 0.0f &&
           std::isfinite(g.wind) && std::isfinite(g.gravity) &&
           std::isfinite(g.mix) && g.mix >= 0.0f && g.mix <= 1.0f;
}

inline PhysicsConstraint BuildPhysicsConstraintFromPreset(BoneId boneId,
                                                        const PhysicsPreset& preset,
                                                        float chainT) noexcept
{
    const float t = std::clamp(chainT, 0.0f, 1.0f);
    constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;

    PhysicsConstraint out;
    out.boneId = boneId;
    out.enabled = true;
    out.translateX = preset.translateX;
    out.translateY = preset.translateY;
    out.rotate = preset.rotate;
    out.scaleX = preset.scaleX;
    out.shearX = preset.shearX;
    out.inertia = std::lerp(preset.inertiaRoot, preset.inertiaTip, t);
    out.strength = std::lerp(preset.strengthRoot, preset.strengthTip, t);
    out.damping = std::lerp(preset.dampingRoot, preset.dampingTip, t);
    out.mass = std::lerp(preset.massRoot, preset.massTip, t);
    out.wind = preset.wind;
    out.gravity = preset.gravity;
    out.speedLimit = preset.speedLimit;
    out.angleLimitRadians = std::lerp(preset.angleLimitDegRoot, preset.angleLimitDegTip, t) * kDegToRad;
    out.mix = preset.mix;
    return out;
}
} // namespace aerig

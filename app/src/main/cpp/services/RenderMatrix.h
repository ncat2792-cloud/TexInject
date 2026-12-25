#pragma once

#include <array>

namespace infinite {

using RenderMatrix = std::array<float, 16>;

struct Dropped3DState {
    double ageSeconds = 0.0;
    double phaseOffset = 0.0;
    bool onGround = true;
    bool isBlock = false;
    double settleProgress = 1.0; // 0 = just landed from air, 1 = settled flat on ground
    double airYaw = 0.0;
    double airPitch = 0.0;
    double airRoll = 0.0;
};

struct FirstPersonMotion {
    double idleSeconds = 0.0;
    double walkPhase = 0.0;
    float moveBlend = 0.0f;
    float sprintBlend = 0.0f;
    float landingDip = 0.0f;
    float swing = 0.0f;
    float lookSwayYaw = 0.0f;
    float lookSwayPitch = 0.0f;
    int comboParity = 0;
    bool usingItem = false;
};

RenderMatrix identityMatrix();
RenderMatrix appendDroppedTransform(RenderMatrix matrix, double phase, int scalePercent, int spinPercent,
    int tiltDegrees);
RenderMatrix appendDropped3DTransform(RenderMatrix matrix, const Dropped3DState& state,
    int scalePercent, int spinPercent, int tiltDegrees);
std::array<double, 3> droppedAirborneAngles(double ageSeconds, double phaseOffset,
    int spinPercent, int tiltDegrees);
RenderMatrix appendFirstPersonTransform(RenderMatrix matrix, double phase, float motion, float attack,
    int attackPercent, int swayDegrees);
RenderMatrix appendFirstPersonHandTransform(RenderMatrix matrix, const FirstPersonMotion& motion,
    int attackPercent, int swayDegrees);

}

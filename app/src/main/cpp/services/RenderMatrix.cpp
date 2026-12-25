#include "RenderMatrix.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <numbers>

namespace infinite {
namespace {
constexpr double degreesToRadians = std::numbers::pi / 180.0;
constexpr double percentScale = 100.0;
constexpr double droppedSpinRate = 1.7;
constexpr double droppedTiltRate = 2.3;
constexpr double groundedFlatPitchRadians = -std::numbers::pi * 0.5;
constexpr double firstPersonRollDegrees = 7.5;
constexpr double firstPersonPitchDegrees = 4.5;
constexpr double firstPersonYawDegrees = 6.0;
constexpr double attackPitchDegrees = 46.0;
constexpr double attackYawDegrees = 32.0;
constexpr double attackRollDegrees = 28.0;

RenderMatrix multiply(const RenderMatrix& left, const RenderMatrix& right) {
    RenderMatrix result{};
    for (size_t column = 0; column < 4; ++column) {
        for (size_t row = 0; row < 4; ++row) {
            float value = 0;
            for (size_t axis = 0; axis < 4; ++axis)
                value += left[axis * 4 + row] * right[column * 4 + axis];
            result[column * 4 + row] = value;
        }
    }
    return result;
}

RenderMatrix translate(float x, float y, float z) {
    return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1};
}

RenderMatrix scale(float factor) {
    return {factor, 0, 0, 0, 0, factor, 0, 0, 0, 0, factor, 0, 0, 0, 0, 1};
}

RenderMatrix rotateX(double radians) {
    const float cosine = static_cast<float>(std::cos(radians));
    const float sine = static_cast<float>(std::sin(radians));
    return {1, 0, 0, 0, 0, cosine, sine, 0, 0, -sine, cosine, 0, 0, 0, 0, 1};
}

RenderMatrix rotateY(double radians) {
    const float cosine = static_cast<float>(std::cos(radians));
    const float sine = static_cast<float>(std::sin(radians));
    return {cosine, 0, -sine, 0, 0, 1, 0, 0, sine, 0, cosine, 0, 0, 0, 0, 1};
}

RenderMatrix rotateZ(double radians) {
    const float cosine = static_cast<float>(std::cos(radians));
    const float sine = static_cast<float>(std::sin(radians));
    return {cosine, sine, 0, 0, -sine, cosine, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}

double shortestAngleLerp(double from, double to, double t) {
    constexpr double twoPi = 2.0 * std::numbers::pi;
    double delta = std::fmod(to - from, twoPi);
    if (delta > std::numbers::pi) delta -= twoPi;
    if (delta < -std::numbers::pi) delta += twoPi;
    return from + delta * t;
}
} // namespace

RenderMatrix identityMatrix() {
    return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}

RenderMatrix appendDroppedTransform(RenderMatrix matrix, double phase, int scalePercent, int spinPercent,
    int tiltDegrees) {
    assert(scalePercent >= 100 && scalePercent <= 200);
    assert(spinPercent >= 0 && spinPercent <= 200);
    assert(tiltDegrees >= 0 && tiltDegrees <= 45);
    RenderMatrix local = scale(static_cast<float>(scalePercent) / static_cast<float>(percentScale));
    local = multiply(local, rotateY(phase * droppedSpinRate * spinPercent / percentScale));
    local = multiply(local, rotateX(std::sin(phase * droppedTiltRate) * tiltDegrees * degreesToRadians));
    return multiply(matrix, local);
}

std::array<double, 3> droppedAirborneAngles(double ageSeconds, double phaseOffset,
    int spinPercent, int tiltDegrees) {
    assert(spinPercent >= 0 && spinPercent <= 200);
    assert(tiltDegrees >= 0 && tiltDegrees <= 45);
    const double spinScale = static_cast<double>(spinPercent) / percentScale;
    const double tiltScale = static_cast<double>(tiltDegrees) / 45.0;
    const double yaw = phaseOffset + ageSeconds * (spinScale * 2.2 + 1.4);
    const double pitch = phaseOffset * 1.3 + ageSeconds * (3.2 + tiltScale * 3.8);
    const double roll = phaseOffset * 0.7 + ageSeconds * (2.1 + tiltScale * 2.4);
    return {yaw, pitch, roll};
}

RenderMatrix appendDropped3DTransform(RenderMatrix matrix, const Dropped3DState& state,
    int scalePercent, int spinPercent, int tiltDegrees) {
    assert(scalePercent >= 100 && scalePercent <= 200);
    assert(spinPercent >= 0 && spinPercent <= 200);
    assert(tiltDegrees >= 0 && tiltDegrees <= 45);
    double yaw = 0.0;
    double pitch = 0.0;
    double roll = 0.0;
    if (!state.onGround) {
        const std::array<double, 3> air = droppedAirborneAngles(
            state.ageSeconds, state.phaseOffset, spinPercent, tiltDegrees);
        yaw = air[0];
        pitch = air[1];
        roll = air[2];
    } else {
        // Grounded items rest completely flat & still (zero fidget-spinning on floor) with smooth settle.
        const double targetYaw = state.phaseOffset;
        const double targetPitch = state.isBlock ? 0.0 : groundedFlatPitchRadians;
        const double targetRoll = 0.0;
        const double clamped = std::clamp(state.settleProgress, 0.0, 1.0);
        const double inv = 1.0 - clamped;
        const double ease = 1.0 - inv * inv * inv;
        if (clamped >= 1.0) {
            yaw = targetYaw;
            pitch = targetPitch;
            roll = targetRoll;
        } else {
            yaw = shortestAngleLerp(state.airYaw, targetYaw, ease);
            pitch = shortestAngleLerp(state.airPitch, targetPitch, ease);
            roll = shortestAngleLerp(state.airRoll, targetRoll, ease);
        }
    }
    RenderMatrix local = rotateY(yaw);
    local = multiply(local, rotateX(pitch));
    local = multiply(local, rotateZ(roll));
    local = multiply(local, scale(static_cast<float>(scalePercent) / static_cast<float>(percentScale)));
    return multiply(matrix, local);
}

RenderMatrix appendFirstPersonTransform(RenderMatrix matrix, double phase, float motion, float attack,
    int attackPercent, int swayDegrees) {
    assert(motion >= 0.0f && motion <= 1.3f);
    assert(attack >= 0.0f && attack <= 1.0f);
    assert(attackPercent >= 0 && attackPercent <= 200);
    assert(swayDegrees >= 0 && swayDegrees <= 15);
    const double bob = motion;
    const double swayScale = static_cast<double>(swayDegrees) / 4.0;
    const double attackStrength = attack * attackPercent / percentScale;
    const double roll = (std::sin(phase) * firstPersonRollDegrees * swayScale * bob) -
        attackRollDegrees * attackStrength;
    const double pitch = (std::cos(phase * 2.0) * firstPersonPitchDegrees * swayScale * bob) -
        attackPitchDegrees * attackStrength;
    const double yaw = (std::sin(phase) * firstPersonYawDegrees * swayScale * bob) +
        attackYawDegrees * attackStrength;
    RenderMatrix local = rotateY(yaw * degreesToRadians);
    local = multiply(local, rotateX(pitch * degreesToRadians));
    local = multiply(local, rotateZ(roll * degreesToRadians));
    return multiply(matrix, local);
}

RenderMatrix appendFirstPersonHandTransform(RenderMatrix matrix, const FirstPersonMotion& motion,
    int attackPercent, int swayDegrees) {
    assert(motion.moveBlend >= 0.0f && motion.moveBlend <= 1.3f);
    assert(motion.swing >= 0.0f && motion.swing <= 1.0f);
    assert(attackPercent >= 0 && attackPercent <= 200);
    assert(swayDegrees >= 0 && swayDegrees <= 15);

    const double attackScale = static_cast<double>(attackPercent) / percentScale;
    const double swayScale = static_cast<double>(swayDegrees) / 4.0;
    const double walkBob = static_cast<double>(motion.moveBlend);
    const double sprint = std::clamp(static_cast<double>(motion.sprintBlend), 0.0, 1.0);
    const double landDip = std::clamp(static_cast<double>(motion.landingDip), 0.0, 1.0);

    // Organic idle breathing + sprint stance + landing dip + camera look inertia sway.
    const double breath = std::sin(motion.idleSeconds * 2.1);
    double tx = std::sin(motion.walkPhase) * 0.048 * walkBob * swayScale - 0.045 * sprint -
        static_cast<double>(motion.lookSwayYaw) * 0.16 * swayScale;
    double ty = (std::abs(std::cos(motion.walkPhase)) * 0.042 - 0.018) * walkBob * swayScale +
        0.010 * breath - 0.085 * landDip -
        static_cast<double>(motion.lookSwayPitch) * 0.12 * swayScale;
    double tz = -0.022 * std::abs(std::sin(motion.walkPhase)) * walkBob * swayScale - 0.030 * sprint;

    double yaw = std::sin(motion.walkPhase) * firstPersonYawDegrees * swayScale * walkBob +
        9.5 * sprint - static_cast<double>(motion.lookSwayYaw) * 16.0 * swayScale;
    double pitch = std::cos(motion.walkPhase * 2.0) * firstPersonPitchDegrees * swayScale * walkBob +
        0.9 * breath * swayScale - 6.0 * sprint - 7.5 * landDip -
        static_cast<double>(motion.lookSwayPitch) * 12.0 * swayScale;
    double roll = std::sin(motion.walkPhase) * firstPersonRollDegrees * swayScale * walkBob +
        1.4 * std::cos(motion.idleSeconds * 1.5) * swayScale - 11.0 * sprint +
        static_cast<double>(motion.lookSwayYaw) * 20.0 * swayScale;

    if (motion.swing > 0.0f && attackScale > 0.0) {
        const double c = std::clamp(static_cast<double>(motion.swing), 0.0, 1.0);
        const double sFast = std::sin(std::pow(c, 0.72) * std::numbers::pi);
        const double sDeep = std::sin(c * c * std::numbers::pi);
        const double sArc = std::sin(std::sqrt(c) * 2.0 * std::numbers::pi);
        const double parity = (motion.comboParity & 1) ? -1.0 : 1.0;
        if (!motion.usingItem) {
            // Silky fluid diagonal melee cleave replacing vanilla's stiff swing.
            tx += (-0.30 * sFast + 0.04 * parity * sDeep) * attackScale;
            ty += (0.09 * sArc - 0.05 * sFast) * attackScale;
            tz += -0.22 * sFast * attackScale;
            yaw += (34.0 * sFast - 16.0 * sDeep) * attackScale;
            pitch += (-60.0 * sFast - 14.0 * sDeep) * attackScale;
            roll += (-26.0 * sFast + 8.0 * parity * sDeep) * attackScale;
        } else {
            // Smooth 1.7-style compact swing layered cleanly while blocking/using an item.
            tx += -0.10 * sFast * attackScale;
            ty += 0.04 * sArc * attackScale;
            tz += -0.09 * sFast * attackScale;
            pitch += -22.0 * sFast * attackScale;
            roll += -12.0 * sFast * attackScale;
        }
    }

    RenderMatrix local = translate(static_cast<float>(tx), static_cast<float>(ty), static_cast<float>(tz));
    local = multiply(local, rotateY(yaw * degreesToRadians));
    local = multiply(local, rotateX(pitch * degreesToRadians));
    local = multiply(local, rotateZ(roll * degreesToRadians));
    return multiply(matrix, local);
}

}

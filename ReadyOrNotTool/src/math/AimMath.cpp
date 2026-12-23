#include "AimMath.h"

#include <algorithm>
#include <cmath>

namespace ron::math {

FReal NormalizeAxis(FReal degrees) {
    if (!IsFinite(degrees)) return FReal(0);
    FReal angle = static_cast<FReal>(std::fmod(static_cast<double>(degrees), 360.0));
    if (angle > FReal(180)) {
        angle -= FReal(360);
    } else if (angle < FReal(-180)) {
        angle += FReal(360);
    }
    return angle;
}

FRotator NormalizeRotator(const FRotator& rotation) {
    return {NormalizeAxis(rotation.pitch), NormalizeAxis(rotation.yaw), NormalizeAxis(rotation.roll)};
}

FRotator LookAtRotation(const FVector& from, const FVector& to) {
    const FVector delta = to - from;
    if (!IsFinite(delta)) return {};
    const double horizontal = std::sqrt(static_cast<double>(delta.x) * delta.x +
                                        static_cast<double>(delta.y) * delta.y);
    if (horizontal < 1e-8 && std::fabs(static_cast<double>(delta.z)) < 1e-8) return {};

    FRotator out;
    out.pitch = static_cast<FReal>(std::atan2(static_cast<double>(delta.z), horizontal) * (180.0 / kPi));
    out.yaw = static_cast<FReal>(
        std::atan2(static_cast<double>(delta.y), static_cast<double>(delta.x)) * (180.0 / kPi));
    out.roll = FReal(0);
    return out;
}

FRotator DeltaRotation(const FRotator& current, const FRotator& target) {
    return {NormalizeAxis(target.pitch - current.pitch), NormalizeAxis(target.yaw - current.yaw),
            NormalizeAxis(target.roll - current.roll)};
}

FReal AngleToPositionDeg(const ViewInfo& view, const FVector& target) {
    const FVector forward = RotationToForward(view.rotation);
    const FVector toTarget = (target - view.location).Normalized();
    if (toTarget.LengthSquared() == FReal(0)) return FReal(180);

    const double dot = std::clamp(static_cast<double>(forward.Dot(toTarget)), -1.0, 1.0);
    return static_cast<FReal>(std::acos(dot) * (180.0 / kPi));
}

FReal AngleBetweenDeg(const FRotator& a, const FRotator& b) {
    const FVector fa = RotationToForward(a);
    const FVector fb = RotationToForward(b);
    const double dot = std::clamp(static_cast<double>(fa.Dot(fb)), -1.0, 1.0);
    return static_cast<FReal>(std::acos(dot) * (180.0 / kPi));
}

bool WithinAngularFov(const ViewInfo& view, const FVector& target, FReal coneDegrees) {
    if (!IsFinite(coneDegrees) || !(coneDegrees > FReal(0))) return false;
    if (!IsFinite(target) || !IsFinite(view.location) || !IsFinite(view.rotation)) return false;
    return AngleToPositionDeg(view, target) <= coneDegrees;
}

bool WithinScreenRadius(const ViewInfo& view, const Viewport& viewport, const FVector& target,
                        FReal radiusPixels, FReal* outDistancePixels) {
    if (outDistancePixels) *outDistancePixels = FReal(0);
    if (!IsFinite(radiusPixels) || !(radiusPixels >= FReal(0))) return false;

    FVector2D screen{};
    if (!WorldToScreen(target, view, viewport, screen)) return false;

    const FReal cx = static_cast<FReal>(viewport.width) / FReal(2);
    const FReal cy = static_cast<FReal>(viewport.height) / FReal(2);
    const FReal dx = screen.x - cx;
    const FReal dy = screen.y - cy;
    const FReal distance = static_cast<FReal>(std::sqrt(static_cast<double>(dx) * dx + static_cast<double>(dy) * dy));
    if (outDistancePixels) *outDistancePixels = distance;
    return distance <= radiusPixels;
}

FRotator SmoothStep(const FRotator& current, const FRotator& target, FReal smoothing) {
    if (!IsFinite(current) || !IsFinite(target)) return current;
    const FReal factor = (IsFinite(smoothing) && smoothing > FReal(1)) ? smoothing : FReal(1);

    const FRotator delta = DeltaRotation(current, target);
    FRotator out;
    out.pitch = NormalizeAxis(current.pitch + delta.pitch / factor);
    out.yaw = NormalizeAxis(current.yaw + delta.yaw / factor);
    out.roll = current.roll;
    return out;
}

FRotator SmoothStepDeltaTime(const FRotator& current, const FRotator& target, FReal halfLifeSeconds,
                             FReal deltaSeconds) {
    if (!IsFinite(current) || !IsFinite(target)) return current;
    if (!IsFinite(deltaSeconds) || !(deltaSeconds > FReal(0))) return current;
    if (!IsFinite(halfLifeSeconds) || !(halfLifeSeconds > FReal(0))) {
        return {NormalizeAxis(target.pitch), NormalizeAxis(target.yaw), current.roll};
    }

    // Fraction of the remaining delta consumed this frame.
    const double alpha = 1.0 - std::pow(0.5, static_cast<double>(deltaSeconds) /
                                                 static_cast<double>(halfLifeSeconds));
    const FRotator delta = DeltaRotation(current, target);
    FRotator out;
    out.pitch = NormalizeAxis(current.pitch + delta.pitch * static_cast<FReal>(alpha));
    out.yaw = NormalizeAxis(current.yaw + delta.yaw * static_cast<FReal>(alpha));
    out.roll = current.roll;
    return out;
}

FRotator ClampPitch(const FRotator& rotation, FReal minPitch, FReal maxPitch) {
    FRotator out = rotation;
    out.pitch = std::clamp(NormalizeAxis(rotation.pitch), minPitch, maxPitch);
    return out;
}

FRotator ClampStep(const FRotator& current, const FRotator& next, FReal maxDegreesPerAxis) {
    if (!IsFinite(maxDegreesPerAxis) || !(maxDegreesPerAxis > FReal(0))) return current;
    const FRotator delta = DeltaRotation(current, next);
    FRotator out;
    out.pitch = NormalizeAxis(current.pitch + std::clamp(delta.pitch, -maxDegreesPerAxis, maxDegreesPerAxis));
    out.yaw = NormalizeAxis(current.yaw + std::clamp(delta.yaw, -maxDegreesPerAxis, maxDegreesPerAxis));
    out.roll = current.roll;
    return out;
}

std::ptrdiff_t SelectSmallestAngle(const FReal* angles, std::size_t count) {
    if (angles == nullptr || count == 0) return -1;
    std::ptrdiff_t best = -1;
    FReal bestAngle = FReal(0);
    for (std::size_t i = 0; i < count; ++i) {
        const FReal angle = angles[i];
        if (!IsFinite(angle) || angle < FReal(0)) continue;
        if (best < 0 || angle < bestAngle) {
            best = static_cast<std::ptrdiff_t>(i);
            bestAngle = angle;
        }
    }
    return best;
}

}  // namespace ron::math

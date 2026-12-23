// Pure half of the aim feature. No Windows headers here on purpose: this file
// is linked into tests/test_aim.cpp and checked without a game.
#include "Aim.h"

#include <cmath>
#include <vector>

namespace ron::features {
namespace {

bool PassesGates(const sdk::WorldSnapshot& snapshot, const AimSettings& settings,
                 const sdk::Entity& entity, float& outMetric) {
    outMetric = 0.0f;

    if (settings.minDistanceMetres > 0.0f && entity.distanceMetres < settings.minDistanceMetres) {
        return false;
    }
    if (settings.maxDistanceMetres > 0.0f && entity.distanceMetres > settings.maxDistanceMetres) {
        return false;
    }
    if (settings.requireVisibleHealth) {
        // No health reading means we cannot prove the entity is alive, so with
        // this gate on it is skipped rather than assumed alive.
        if (!entity.hasHealth || !(entity.health > 0.0f)) return false;
    }

    const math::FVector target =
        (settings.point == AimPoint::AimPoint && entity.hasAimPoint) ? entity.aimPoint : entity.origin;
    if (!math::IsFinite(target)) return false;

    if (settings.gate == AimGate::AngularCone) {
        const math::FReal angle = math::AngleToPositionDeg(snapshot.view, target);
        outMetric = static_cast<float>(angle);
        return angle <= static_cast<math::FReal>(settings.coneDegrees);
    }

    math::FReal pixels = 0;
    const bool inside = math::WithinScreenRadius(snapshot.view, snapshot.viewport, target,
                                                 static_cast<math::FReal>(settings.radiusPixels),
                                                 &pixels);
    outMetric = static_cast<float>(pixels);
    return inside;
}

}  // namespace

std::ptrdiff_t SelectTarget(const sdk::WorldSnapshot& snapshot, const AimSettings& settings,
                            uintptr_t previousActor) {
    if (!snapshot.valid || !settings.enabled) return -1;
    if (snapshot.entities.empty()) return -1;

    // Sticky: if last frame's target still passes every gate, keep it, so the
    // aim does not flick between two targets at similar angles.
    if (settings.stickyTarget && previousActor != 0) {
        for (std::size_t i = 0; i < snapshot.entities.size(); ++i) {
            const sdk::Entity& entity = snapshot.entities[i];
            if (entity.actor != previousActor) continue;
            float metric = 0.0f;
            if (PassesGates(snapshot, settings, entity, metric)) {
                return static_cast<std::ptrdiff_t>(i);
            }
            break;
        }
    }

    std::vector<math::FReal> metrics;
    metrics.reserve(snapshot.entities.size());
    for (const sdk::Entity& entity : snapshot.entities) {
        float metric = 0.0f;
        metrics.push_back(PassesGates(snapshot, settings, entity, metric)
                              ? static_cast<math::FReal>(metric)
                              : math::FReal(-1));
    }
    return math::SelectSmallestAngle(metrics.data(), metrics.size());
}

AimDecision ComputeAim(const sdk::WorldSnapshot& snapshot, const AimSettings& settings,
                       const math::FRotator& currentRotation, uintptr_t previousActor,
                       float deltaSeconds) {
    (void)deltaSeconds;  // divisor smoothing is per-frame by definition

    AimDecision decision;
    decision.nextRotation = currentRotation;
    decision.desiredRotation = currentRotation;

    const std::ptrdiff_t index = SelectTarget(snapshot, settings, previousActor);
    if (index < 0) return decision;

    const sdk::Entity& entity = snapshot.entities[static_cast<std::size_t>(index)];
    const math::FVector target =
        (settings.point == AimPoint::AimPoint && entity.hasAimPoint) ? entity.aimPoint : entity.origin;

    decision.hasTarget = true;
    decision.entityIndex = index;
    decision.actor = entity.actor;

    float metric = 0.0f;
    PassesGates(snapshot, settings, entity, metric);
    decision.gateMetric = metric;

    decision.desiredRotation = math::LookAtRotation(snapshot.view.location, target);
    decision.desiredRotation.roll = currentRotation.roll;

    math::FRotator next = math::SmoothStep(currentRotation, decision.desiredRotation,
                                           static_cast<math::FReal>(settings.smoothing));
    if (settings.maxStepDegrees > 0.0f) {
        next = math::ClampStep(currentRotation, next, static_cast<math::FReal>(settings.maxStepDegrees));
    }
    next = math::ClampPitch(next);
    decision.nextRotation = next;

    // Mouse counts. With degreesPerCount unmeasured this stays zero, and the
    // applier refuses to send input rather than guessing a sensitivity.
    if (settings.degreesPerCount > 0.0f && std::isfinite(settings.degreesPerCount)) {
        const math::FRotator step = math::DeltaRotation(currentRotation, next);
        decision.mouseDelta.x =
            static_cast<math::FReal>(step.yaw / static_cast<math::FReal>(settings.degreesPerCount));
        // Screen Y grows downward while UE pitch grows upward.
        decision.mouseDelta.y =
            static_cast<math::FReal>(-step.pitch / static_cast<math::FReal>(settings.degreesPerCount));
    }

    return decision;
}

}  // namespace ron::features

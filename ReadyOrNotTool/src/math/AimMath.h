// Aim geometry: look-at rotations, angular deltas, FOV gating and smoothing.
//
// Units and conventions used throughout:
//   * All angles are DEGREES. Pitch is positive upward, yaw positive clockwise
//     when viewed from above (+X forward, +Y right, Z up -- UE's convention).
//   * "Angular FOV" is the true cone half-angle between the camera's forward
//     axis and the direction to the target, in degrees.
//   * "Screen radius" is a distance in pixels in the projected image, which is
//     what an on-screen FOV circle actually measures. The two are not
//     interchangeable: a 10-degree cone covers a different pixel radius at
//     every FOV and resolution.
//   * Smoothing is a divisor: a step covers delta / smoothing, so 1.0 snaps
//     and larger values take proportionally longer. It is frame-rate dependent
//     by construction; SmoothStepDeltaTime is the frame-rate independent form.
//
// Pure functions only -- covered by tests/test_aimmath.cpp.
#pragma once

#include <cstddef>

#include "Projection.h"
#include "UEMath.h"

namespace ron::math {

// Wraps an angle into [-180, 180], matching UE's FRotator::NormalizeAxis
// (which leaves exactly +/-180 as it is).
FReal NormalizeAxis(FReal degrees);

// Per-axis normalized rotator.
FRotator NormalizeRotator(const FRotator& rotation);

// Rotation that points from one world position at another. Roll is always 0.
// Returns a zero rotator when the two positions coincide.
FRotator LookAtRotation(const FVector& from, const FVector& to);

// Shortest signed rotation from current to target, each axis in [-180, 180].
FRotator DeltaRotation(const FRotator& current, const FRotator& target);

// True angle in degrees between the camera forward axis and the direction to a
// world position. Returns 180 when the position coincides with the camera.
FReal AngleToPositionDeg(const ViewInfo& view, const FVector& target);

// Angle in degrees between two rotations' forward axes.
FReal AngleBetweenDeg(const FRotator& a, const FRotator& b);

// Cone test in degrees. A non-positive or non-finite fov rejects everything.
bool WithinAngularFov(const ViewInfo& view, const FVector& target, FReal coneDegrees);

// Pixel test against a circle centred on the viewport. Returns false when the
// target does not project at all (behind the camera, degenerate viewport).
bool WithinScreenRadius(const ViewInfo& view, const Viewport& viewport, const FVector& target,
                        FReal radiusPixels, FReal* outDistancePixels = nullptr);

// One frame of smoothing. smoothing < 1 is clamped to 1 (snap). The result is
// normalized and keeps roll from current untouched.
FRotator SmoothStep(const FRotator& current, const FRotator& target, FReal smoothing);

// Frame-rate independent smoothing. halfLifeSeconds is the time for the
// remaining delta to halve; <= 0 snaps. deltaSeconds <= 0 returns current.
FRotator SmoothStepDeltaTime(const FRotator& current, const FRotator& target,
                             FReal halfLifeSeconds, FReal deltaSeconds);

// Clamps pitch into a range. The defaults are the usual UE player-controller
// limits; they are a convention, not a value measured from Ready or Not.
FRotator ClampPitch(const FRotator& rotation, FReal minPitch = FReal(-89), FReal maxPitch = FReal(89));

// Caps the per-frame movement so the aim cannot jump further than maxDegrees
// along either axis in one step.
FRotator ClampStep(const FRotator& current, const FRotator& next, FReal maxDegreesPerAxis);

// Index of the smallest finite, non-negative value in angles, or -1 when the
// span is empty or holds no usable entry. Pulled out of target selection so the
// choice rule can be tested without a game.
std::ptrdiff_t SelectSmallestAngle(const FReal* angles, std::size_t count);

}  // namespace ron::math

#include "Projection.h"

namespace ron::math {
namespace {
// Points closer than this to the camera plane project to absurd coordinates.
constexpr FReal kMinViewDepth = FReal(1.0);
}  // namespace

FReal ViewDepth(const FVector& world, const ViewInfo& view) {
    const FRotationAxes axes = RotationToAxes(view.rotation);
    return (world - view.location).Dot(axes.forward);
}

bool WorldToScreen(const FVector& world, const ViewInfo& view, const Viewport& viewport,
                   FVector2D& outScreen) {
    if (!IsFinite(world) || !IsFinite(view.location) || !IsFinite(view.rotation) ||
        !IsFinite(view.fovDegrees)) {
        return false;
    }
    if (viewport.width <= 0 || viewport.height <= 0) return false;
    if (!(view.fovDegrees > FReal(0)) || !(view.fovDegrees < FReal(180))) return false;

    const FRotationAxes axes = RotationToAxes(view.rotation);
    const FVector delta = world - view.location;

    // Camera space: X right, Y up, Z forward.
    const FVector transformed{delta.Dot(axes.right), delta.Dot(axes.up), delta.Dot(axes.forward)};
    if (transformed.z < kMinViewDepth) return false;

    const FReal halfWidth = static_cast<FReal>(viewport.width) / FReal(2);
    const FReal halfHeight = static_cast<FReal>(viewport.height) / FReal(2);

    // tan(FOV/2) with FOV in degrees: FOV * pi / 360.
    const FReal tanHalfFov =
        static_cast<FReal>(std::tan(static_cast<double>(view.fovDegrees) * kPi / 360.0));
    if (!(tanHalfFov > FReal(1e-6))) return false;

    // Both axes are scaled by halfWidth: UE derives the vertical FOV from the
    // horizontal one and the aspect ratio, so the pixels-per-radian factor is
    // the same on both axes.
    const FReal scale = halfWidth / tanHalfFov;

    const FReal sx = halfWidth + transformed.x * scale / transformed.z;
    const FReal sy = halfHeight - transformed.y * scale / transformed.z;
    if (!IsFinite(sx) || !IsFinite(sy)) return false;

    outScreen = {sx, sy};
    return true;
}

}  // namespace ron::math

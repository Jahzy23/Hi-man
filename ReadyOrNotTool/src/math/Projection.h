// World-to-screen projection for Unreal Engine cameras.
//
// This is the POV form: it derives the projection from the camera's location,
// rotation and horizontal FOV rather than reading a view matrix out of the
// renderer. It is pure, so it is covered by tests/test_projection.cpp.
#pragma once

#include "UEMath.h"

namespace ron::math {

// A camera, as UE's FMinimalViewInfo describes one.
// fovDegrees is the HORIZONTAL field of view, which is what UE's
// PlayerCameraManager reports in FMinimalViewInfo::FOV.
struct ViewInfo {
    FVector location;
    FRotator rotation;
    FReal fovDegrees{90};
};

// Render target size in physical pixels. On a DPI-scaled desktop these must be
// the swap chain's backbuffer dimensions, not the window's logical size.
struct Viewport {
    int width{0};
    int height{0};
};

// Projects a world position to screen pixels.
//
// Returns false, leaving outScreen untouched, when the point cannot be drawn:
// behind or level with the camera plane, a degenerate viewport, an FOV outside
// (0, 180), or any non-finite input. A true return guarantees outScreen is
// finite, but NOT that it lies inside the viewport -- callers that need an
// on-screen point must range-check it themselves.
bool WorldToScreen(const FVector& world, const ViewInfo& view, const Viewport& viewport,
                   FVector2D& outScreen);

// Depth of a world position along the camera's forward axis, in world units.
// Negative behind the camera. Useful for distance sorting without a sqrt.
FReal ViewDepth(const FVector& world, const ViewInfo& view);

}  // namespace ron::math

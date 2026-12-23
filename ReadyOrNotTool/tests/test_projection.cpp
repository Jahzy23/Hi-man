#include <cstdio>
#include <limits>

#include "../src/math/Projection.h"
#include "Check.h"

using namespace ron::math;

namespace {

void RotationAxesAreOrthonormal() {
    const FRotationAxes identity = RotationToAxes({0, 0, 0});
    CHECK_NEAR(identity.forward.x, 1.0, 1e-5);
    CHECK_NEAR(identity.forward.y, 0.0, 1e-5);
    CHECK_NEAR(identity.forward.z, 0.0, 1e-5);
    CHECK_NEAR(identity.right.x, 0.0, 1e-5);
    CHECK_NEAR(identity.right.y, 1.0, 1e-5);
    CHECK_NEAR(identity.up.z, 1.0, 1e-5);

    for (int pitch = -80; pitch <= 80; pitch += 20) {
        for (int yaw = -180; yaw <= 180; yaw += 30) {
            for (int roll = -60; roll <= 60; roll += 30) {
                const FRotationAxes axes = RotationToAxes(
                    {static_cast<FReal>(pitch), static_cast<FReal>(yaw), static_cast<FReal>(roll)});
                CHECK_NEAR(axes.forward.Length(), 1.0, 1e-4);
                CHECK_NEAR(axes.right.Length(), 1.0, 1e-4);
                CHECK_NEAR(axes.up.Length(), 1.0, 1e-4);
                CHECK_NEAR(axes.forward.Dot(axes.right), 0.0, 1e-4);
                CHECK_NEAR(axes.forward.Dot(axes.up), 0.0, 1e-4);
                CHECK_NEAR(axes.right.Dot(axes.up), 0.0, 1e-4);
            }
        }
    }

    // RotationToForward must agree with the full matrix.
    for (int pitch = -80; pitch <= 80; pitch += 40) {
        for (int yaw = -180; yaw <= 180; yaw += 45) {
            const FRotator rotation{static_cast<FReal>(pitch), static_cast<FReal>(yaw), 17};
            const FVector a = RotationToForward(rotation);
            const FVector b = RotationToAxes(rotation).forward;
            CHECK_NEAR(a.x, b.x, 1e-5);
            CHECK_NEAR(a.y, b.y, 1e-5);
            CHECK_NEAR(a.z, b.z, 1e-5);
        }
    }
}

void PointAheadLandsOnCentre() {
    const ViewInfo view{{0, 0, 0}, {0, 0, 0}, 90};
    const Viewport viewport{1920, 1080};
    FVector2D screen{};
    CHECK(WorldToScreen({500, 0, 0}, view, viewport, screen));
    CHECK_NEAR(screen.x, 960.0, 1e-3);
    CHECK_NEAR(screen.y, 540.0, 1e-3);

    // Same for a camera that is rotated and translated: a point on its forward
    // axis is always dead centre.
    const ViewInfo turned{{1200, -340, 75}, {25, 130, 0}, 75};
    const FVector forward = RotationToForward(turned.rotation);
    const FVector ahead = turned.location + forward * FReal(900);
    CHECK(WorldToScreen(ahead, turned, viewport, screen));
    CHECK_NEAR(screen.x, 960.0, 1e-2);
    CHECK_NEAR(screen.y, 540.0, 1e-2);
}

void FortyFiveDegreesAtNinetyFovHitsTheEdge() {
    // With a 90 degree horizontal FOV, tan(45) == 1, so a point whose lateral
    // offset equals its depth must land exactly on the right edge.
    const ViewInfo view{{0, 0, 0}, {0, 0, 0}, 90};
    const Viewport viewport{1920, 1080};
    FVector2D screen{};
    CHECK(WorldToScreen({1000, 1000, 0}, view, viewport, screen));
    CHECK_NEAR(screen.x, 1920.0, 1e-3);
    CHECK_NEAR(screen.y, 540.0, 1e-3);

    CHECK(WorldToScreen({1000, -1000, 0}, view, viewport, screen));
    CHECK_NEAR(screen.x, 0.0, 1e-3);

    // Vertical uses the same pixels-per-radian scale as horizontal, so a point
    // 45 degrees up sits halfWidth above centre -- above the top of a 16:9
    // frame, which is correct for a horizontal FOV of 90.
    CHECK(WorldToScreen({1000, 0, 1000}, view, viewport, screen));
    CHECK_NEAR(screen.x, 960.0, 1e-3);
    CHECK_NEAR(screen.y, 540.0 - 960.0, 1e-3);
}

void AspectRatioIsConsistent() {
    // The same world point at two resolutions of equal aspect must sit at the
    // same fractional position.
    const ViewInfo view{{0, 0, 0}, {0, 0, 0}, 90};
    FVector2D a{};
    FVector2D b{};
    CHECK(WorldToScreen({1000, 250, 120}, view, {1920, 1080}, a));
    CHECK(WorldToScreen({1000, 250, 120}, view, {3840, 2160}, b));
    CHECK_NEAR(a.x / 1920.0, b.x / 3840.0, 1e-6);
    CHECK_NEAR(a.y / 1080.0, b.y / 2160.0, 1e-6);
}

void RejectsUnusableInput() {
    const ViewInfo view{{0, 0, 0}, {0, 0, 0}, 90};
    const Viewport viewport{1920, 1080};
    FVector2D screen{99, 99};

    // Behind the camera.
    CHECK(!WorldToScreen({-500, 0, 0}, view, viewport, screen));
    // On the camera plane.
    CHECK(!WorldToScreen({0, 0, 0}, view, viewport, screen));
    // Just inside the near clamp.
    CHECK(!WorldToScreen({FReal(0.5), 0, 0}, view, viewport, screen));
    CHECK(WorldToScreen({FReal(1.5), 0, 0}, view, viewport, screen));

    // Degenerate viewports.
    CHECK(!WorldToScreen({500, 0, 0}, view, {0, 1080}, screen));
    CHECK(!WorldToScreen({500, 0, 0}, view, {1920, 0}, screen));
    CHECK(!WorldToScreen({500, 0, 0}, view, {-1920, 1080}, screen));

    // FOV out of range.
    CHECK(!WorldToScreen({500, 0, 0}, {{0, 0, 0}, {0, 0, 0}, 0}, viewport, screen));
    CHECK(!WorldToScreen({500, 0, 0}, {{0, 0, 0}, {0, 0, 0}, 180}, viewport, screen));
    CHECK(!WorldToScreen({500, 0, 0}, {{0, 0, 0}, {0, 0, 0}, -30}, viewport, screen));

    // Non-finite input must not propagate.
    const FReal nan = std::numeric_limits<FReal>::quiet_NaN();
    const FReal inf = std::numeric_limits<FReal>::infinity();
    CHECK(!WorldToScreen({nan, 0, 0}, view, viewport, screen));
    CHECK(!WorldToScreen({inf, 0, 0}, view, viewport, screen));
    CHECK(!WorldToScreen({500, 0, 0}, {{0, 0, 0}, {nan, 0, 0}, 90}, viewport, screen));
    CHECK(!WorldToScreen({500, 0, 0}, {{0, 0, 0}, {0, 0, 0}, nan}, viewport, screen));

    // A rejected projection must leave the output untouched, so a caller that
    // ignores the return value gets the previous frame's value rather than junk.
    FVector2D sentinel{-12345, -54321};
    CHECK(!WorldToScreen({-500, 0, 0}, view, viewport, sentinel));
    CHECK_NEAR(sentinel.x, -12345.0, 0.0);
    CHECK_NEAR(sentinel.y, -54321.0, 0.0);
}

void ViewDepthSign() {
    const ViewInfo view{{0, 0, 0}, {0, 90, 0}, 90};  // looking along +Y
    CHECK_NEAR(ViewDepth({0, 300, 0}, view), 300.0, 1e-3);
    CHECK_NEAR(ViewDepth({0, -300, 0}, view), -300.0, 1e-3);
    CHECK_NEAR(ViewDepth({300, 0, 0}, view), 0.0, 1e-3);
}

}  // namespace

int main() {
    std::printf("test_projection\n");
    RotationAxesAreOrthonormal();
    PointAheadLandsOnCentre();
    FortyFiveDegreesAtNinetyFovHitsTheEdge();
    AspectRatioIsConsistent();
    RejectsUnusableInput();
    ViewDepthSign();
    return check::Finish("test_projection");
}

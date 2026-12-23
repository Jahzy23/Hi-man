#include <cstdio>
#include <limits>
#include <vector>

#include "../src/math/AimMath.h"
#include "Check.h"

using namespace ron::math;

namespace {

void NormalizeAxisWraps() {
    CHECK_NEAR(NormalizeAxis(0), 0.0, 1e-5);
    CHECK_NEAR(NormalizeAxis(90), 90.0, 1e-5);
    CHECK_NEAR(NormalizeAxis(180), 180.0, 1e-5);
    CHECK_NEAR(NormalizeAxis(-180), -180.0, 1e-5);
    CHECK_NEAR(NormalizeAxis(190), -170.0, 1e-4);
    CHECK_NEAR(NormalizeAxis(-190), 170.0, 1e-4);
    CHECK_NEAR(NormalizeAxis(360), 0.0, 1e-4);
    CHECK_NEAR(NormalizeAxis(450), 90.0, 1e-4);
    CHECK_NEAR(NormalizeAxis(-450), -90.0, 1e-4);
    CHECK_NEAR(NormalizeAxis(36000 + 45), 45.0, 1e-3);
    // Non-finite input must not escape as NaN.
    CHECK_NEAR(NormalizeAxis(std::numeric_limits<FReal>::quiet_NaN()), 0.0, 0.0);
    CHECK_NEAR(NormalizeAxis(std::numeric_limits<FReal>::infinity()), 0.0, 0.0);
}

void LookAtCardinalDirections() {
    const FVector origin{0, 0, 0};
    FRotator r = LookAtRotation(origin, {100, 0, 0});
    CHECK_NEAR(r.pitch, 0.0, 1e-4);
    CHECK_NEAR(r.yaw, 0.0, 1e-4);

    r = LookAtRotation(origin, {0, 100, 0});
    CHECK_NEAR(r.yaw, 90.0, 1e-4);
    CHECK_NEAR(r.pitch, 0.0, 1e-4);

    r = LookAtRotation(origin, {-100, 0, 0});
    CHECK_NEAR(std::fabs(static_cast<double>(r.yaw)), 180.0, 1e-4);

    // Straight up is pitch +90 in UE's convention.
    r = LookAtRotation(origin, {0, 0, 100});
    CHECK_NEAR(r.pitch, 90.0, 1e-4);
    r = LookAtRotation(origin, {0, 0, -100});
    CHECK_NEAR(r.pitch, -90.0, 1e-4);

    // 45 degrees up and to the right.
    r = LookAtRotation(origin, {100, 100, FReal(141.4213562)});
    CHECK_NEAR(r.yaw, 45.0, 1e-3);
    CHECK_NEAR(r.pitch, 45.0, 1e-3);

    // Coincident points give a zero rotator rather than NaN.
    r = LookAtRotation(origin, origin);
    CHECK_NEAR(r.pitch, 0.0, 0.0);
    CHECK_NEAR(r.yaw, 0.0, 0.0);

    // LookAtRotation and RotationToForward must be inverses.
    for (int pitch = -80; pitch <= 80; pitch += 20) {
        for (int yaw = -170; yaw <= 170; yaw += 34) {
            const FRotator source{static_cast<FReal>(pitch), static_cast<FReal>(yaw), 0};
            const FVector target = RotationToForward(source) * FReal(750);
            const FRotator back = LookAtRotation(origin, target);
            CHECK_NEAR(back.pitch, pitch, 1e-2);
            CHECK_NEAR(NormalizeAxis(back.yaw - static_cast<FReal>(yaw)), 0.0, 1e-2);
        }
    }
}

void DeltaTakesTheShortWayRound() {
    FRotator d = DeltaRotation({0, 179, 0}, {0, -179, 0});
    CHECK_NEAR(d.yaw, 2.0, 1e-3);

    d = DeltaRotation({0, -179, 0}, {0, 179, 0});
    CHECK_NEAR(d.yaw, -2.0, 1e-3);

    d = DeltaRotation({10, 350, 0}, {-10, 10, 0});
    CHECK_NEAR(d.yaw, 20.0, 1e-3);
    CHECK_NEAR(d.pitch, -20.0, 1e-3);
}

void SmoothingMovesTheRightFraction() {
    const FRotator current{0, 0, 33};
    const FRotator target{40, 80, 0};

    // Snap.
    FRotator step = SmoothStep(current, target, 1);
    CHECK_NEAR(step.pitch, 40.0, 1e-4);
    CHECK_NEAR(step.yaw, 80.0, 1e-4);
    // Roll is left alone: it is not ours to drive.
    CHECK_NEAR(step.roll, 33.0, 0.0);

    // Below 1 is clamped to a snap rather than overshooting.
    step = SmoothStep(current, target, FReal(0.25));
    CHECK_NEAR(step.pitch, 40.0, 1e-4);
    CHECK_NEAR(step.yaw, 80.0, 1e-4);

    // Divisor semantics.
    step = SmoothStep(current, target, 2);
    CHECK_NEAR(step.pitch, 20.0, 1e-4);
    CHECK_NEAR(step.yaw, 40.0, 1e-4);

    step = SmoothStep(current, target, 10);
    CHECK_NEAR(step.pitch, 4.0, 1e-4);
    CHECK_NEAR(step.yaw, 8.0, 1e-4);

    // Smoothing must cross the +/-180 seam the short way. The midpoint of
    // 179 -> -179 is the seam itself, where +180 and -180 are the same
    // orientation, so compare angular distance rather than the raw sign.
    step = SmoothStep({0, 179, 0}, {0, -179, 0}, 2);
    CHECK_NEAR(std::fabs(static_cast<double>(step.yaw)), 180.0, 1e-3);
    CHECK_NEAR(NormalizeAxis(step.yaw - FReal(-180)), 0.0, 1e-3);
    // One step past the seam must land on the far side, not swing back:
    // the delta 179 -> -176 is +5, so half of it is 181.5 == -178.5.
    step = SmoothStep({0, 179, 0}, {0, -176, 0}, 2);
    CHECK_NEAR(NormalizeAxis(step.yaw - FReal(-178.5)), 0.0, 1e-3);

    // Repeated steps converge and never overshoot.
    FRotator walk{0, 0, 0};
    for (int i = 0; i < 400; ++i) walk = SmoothStep(walk, {35, -120, 0}, 6);
    CHECK_NEAR(walk.pitch, 35.0, 1e-2);
    CHECK_NEAR(walk.yaw, -120.0, 1e-2);

    // Non-finite target leaves the aim where it was.
    const FReal nan = std::numeric_limits<FReal>::quiet_NaN();
    step = SmoothStep({12, 34, 0}, {nan, 0, 0}, 4);
    CHECK_NEAR(step.pitch, 12.0, 0.0);
    CHECK_NEAR(step.yaw, 34.0, 0.0);
}

void DeltaTimeSmoothingHalvesPerHalfLife() {
    const FRotator current{0, 0, 0};
    const FRotator target{0, 100, 0};

    // One half-life consumes half the delta.
    FRotator step = SmoothStepDeltaTime(current, target, FReal(0.1), FReal(0.1));
    CHECK_NEAR(step.yaw, 50.0, 1e-3);

    // Two half-lives in one frame: three quarters.
    step = SmoothStepDeltaTime(current, target, FReal(0.1), FReal(0.2));
    CHECK_NEAR(step.yaw, 75.0, 1e-3);

    // Frame-rate independence: many small frames equal one big frame.
    FRotator fine = current;
    for (int i = 0; i < 100; ++i) fine = SmoothStepDeltaTime(fine, target, FReal(0.1), FReal(0.001));
    const FRotator coarse = SmoothStepDeltaTime(current, target, FReal(0.1), FReal(0.1));
    CHECK_NEAR(fine.yaw, coarse.yaw, 0.2);

    // Degenerate arguments.
    CHECK_NEAR(SmoothStepDeltaTime(current, target, FReal(0.1), 0).yaw, 0.0, 0.0);
    CHECK_NEAR(SmoothStepDeltaTime(current, target, FReal(0.1), -1).yaw, 0.0, 0.0);
    CHECK_NEAR(SmoothStepDeltaTime(current, target, 0, FReal(0.016)).yaw, 100.0, 1e-4);
}

void ClampsBehaveAtTheLimits() {
    CHECK_NEAR(ClampPitch({120, 0, 0}).pitch, 89.0, 1e-4);
    CHECK_NEAR(ClampPitch({-120, 0, 0}).pitch, -89.0, 1e-4);
    CHECK_NEAR(ClampPitch({45, 0, 0}).pitch, 45.0, 1e-4);
    CHECK_NEAR(ClampPitch({45, 0, 0}, -20, 30).pitch, 30.0, 1e-4);

    // 190 normalizes to -170, which then clamps to -89.
    CHECK_NEAR(ClampPitch({190, 0, 0}).pitch, -89.0, 1e-4);

    FRotator capped = ClampStep({0, 0, 7}, {50, -90, 0}, 10);
    CHECK_NEAR(capped.pitch, 10.0, 1e-4);
    CHECK_NEAR(capped.yaw, -10.0, 1e-4);
    CHECK_NEAR(capped.roll, 7.0, 0.0);

    // Within the cap, nothing changes.
    capped = ClampStep({0, 0, 0}, {3, -4, 0}, 10);
    CHECK_NEAR(capped.pitch, 3.0, 1e-4);
    CHECK_NEAR(capped.yaw, -4.0, 1e-4);

    // A non-positive cap freezes the aim instead of letting it jump.
    capped = ClampStep({5, 6, 0}, {50, 60, 0}, 0);
    CHECK_NEAR(capped.pitch, 5.0, 0.0);
    CHECK_NEAR(capped.yaw, 6.0, 0.0);
}

void FovGatesAgree() {
    const ViewInfo view{{0, 0, 0}, {0, 0, 0}, 90};

    CHECK_NEAR(AngleToPositionDeg(view, {100, 0, 0}), 0.0, 1e-3);
    CHECK_NEAR(AngleToPositionDeg(view, {0, 100, 0}), 90.0, 1e-3);
    CHECK_NEAR(AngleToPositionDeg(view, {-100, 0, 0}), 180.0, 1e-3);
    CHECK_NEAR(AngleToPositionDeg(view, {100, 100, 0}), 45.0, 1e-3);
    CHECK_NEAR(AngleToPositionDeg(view, {0, 0, 0}), 180.0, 0.0);

    CHECK(WithinAngularFov(view, {1000, 50, 0}, 10));
    CHECK(!WithinAngularFov(view, {1000, 1000, 0}, 10));
    CHECK(WithinAngularFov(view, {1000, 1000, 0}, 50));
    // A target behind the camera is never inside a sane cone.
    CHECK(!WithinAngularFov(view, {-1000, 0, 0}, 80));
    // Degenerate cone rejects everything.
    CHECK(!WithinAngularFov(view, {1000, 0, 0}, 0));
    CHECK(!WithinAngularFov(view, {1000, 0, 0}, -5));

    CHECK_NEAR(AngleBetweenDeg({0, 0, 0}, {0, 90, 0}), 90.0, 1e-3);
    CHECK_NEAR(AngleBetweenDeg({0, 0, 0}, {0, 0, 0}), 0.0, 1e-3);
    CHECK_NEAR(AngleBetweenDeg({30, 0, 0}, {-30, 0, 0}), 60.0, 1e-3);
}

void ScreenRadiusIsPixels() {
    const ViewInfo view{{0, 0, 0}, {0, 0, 0}, 90};
    const Viewport viewport{1920, 1080};

    FReal distance = -1;
    CHECK(WithinScreenRadius(view, viewport, {1000, 0, 0}, 0, &distance));
    CHECK_NEAR(distance, 0.0, 1e-4);

    // A 45 degree target sits 960 px from centre at this FOV.
    CHECK(WithinScreenRadius(view, viewport, {1000, 1000, 0}, 961, &distance));
    CHECK_NEAR(distance, 960.0, 1e-2);
    CHECK(!WithinScreenRadius(view, viewport, {1000, 1000, 0}, 959, &distance));

    // Behind the camera: no projection, so no match, and the reported distance
    // is reset rather than left stale.
    distance = 777;
    CHECK(!WithinScreenRadius(view, viewport, {-1000, 0, 0}, 5000, &distance));
    CHECK_NEAR(distance, 0.0, 0.0);

    // A negative radius is rejected outright.
    CHECK(!WithinScreenRadius(view, viewport, {1000, 0, 0}, -1, &distance));

    // The same cone covers a different pixel radius at a different FOV --
    // the reason both gates exist.
    FReal wide = 0;
    FReal narrow = 0;
    const ViewInfo wideView{{0, 0, 0}, {0, 0, 0}, 110};
    const ViewInfo narrowView{{0, 0, 0}, {0, 0, 0}, 50};
    CHECK(WithinScreenRadius(wideView, viewport, {1000, 100, 0}, 5000, &wide));
    CHECK(WithinScreenRadius(narrowView, viewport, {1000, 100, 0}, 5000, &narrow));
    CHECK(narrow > wide);
}

void TargetChoiceIsLowestAngle() {
    const std::vector<FReal> angles{12, 3, 40, FReal(3.5)};
    CHECK(SelectSmallestAngle(angles.data(), angles.size()) == 1);

    CHECK(SelectSmallestAngle(nullptr, 0) == -1);
    CHECK(SelectSmallestAngle(angles.data(), 0) == -1);

    // Negative and non-finite entries mean "not a candidate" and are skipped.
    const std::vector<FReal> mixed{-1, std::numeric_limits<FReal>::quiet_NaN(), 25, -8};
    CHECK(SelectSmallestAngle(mixed.data(), mixed.size()) == 2);

    const std::vector<FReal> none{-1, -2, std::numeric_limits<FReal>::infinity()};
    CHECK(SelectSmallestAngle(none.data(), none.size()) == -1);

    // Ties take the first, so the choice is stable frame to frame.
    const std::vector<FReal> tied{7, 7, 7};
    CHECK(SelectSmallestAngle(tied.data(), tied.size()) == 0);
}

}  // namespace

int main() {
    std::printf("test_aimmath\n");
    NormalizeAxisWraps();
    LookAtCardinalDirections();
    DeltaTakesTheShortWayRound();
    SmoothingMovesTheRightFraction();
    DeltaTimeSmoothingHalvesPerHalfLife();
    ClampsBehaveAtTheLimits();
    FovGatesAgree();
    ScreenRadiusIsPixels();
    TargetChoiceIsLowestAngle();
    return check::Finish("test_aimmath");
}

// Covers the parts of ESP and aim that are pure functions of a snapshot.
#include <cstdio>
#include <string>

#include "../src/features/Aim.h"
#include "../src/features/Esp.h"
#include "Check.h"

using namespace ron;
using namespace ron::features;

namespace {

sdk::WorldSnapshot MakeSnapshot() {
    sdk::WorldSnapshot snapshot;
    snapshot.valid = true;
    snapshot.viewport = {1920, 1080};
    snapshot.view.location = {0, 0, 0};
    snapshot.view.rotation = {0, 0, 0};
    snapshot.view.fovDegrees = 90;
    return snapshot;
}

sdk::Entity MakeEntity(uintptr_t actor, math::FVector origin, float distanceMetres) {
    sdk::Entity entity;
    entity.actor = actor;
    entity.origin = origin;
    entity.aimPoint = origin;
    entity.aimPoint.z += 170;
    entity.hasAimPoint = true;
    entity.distanceMetres = distanceMetres;
    entity.displayName = "Suspect";
    entity.className = "BP_Suspect_C";
    return entity;
}

void BoxGeometry() {
    const math::ViewInfo view{{0, 0, 0}, {0, 0, 0}, 90};
    const math::Viewport viewport{1920, 1080};

    // A 170-unit-tall actor 1000 units ahead, standing on the camera plane.
    Rect box{};
    CHECK(BuildBox({1000, 0, 0}, {1000, 0, 170}, view, viewport, 0.45f, box));
    CHECK(box.Height() > 0.0f);
    CHECK_NEAR(box.Width(), box.Height() * 0.45, 1e-3);
    // The actor is straight ahead, so the box straddles the horizontal centre.
    CHECK_NEAR((box.left + box.right) * 0.5, 960.0, 1e-3);
    // Feet at eye level project to the vertical centre.
    CHECK_NEAR(box.bottom, 540.0, 1e-3);
    CHECK(box.top < box.bottom);

    // Twice as far is half as tall.
    Rect far{};
    CHECK(BuildBox({2000, 0, 0}, {2000, 0, 170}, view, viewport, 0.45f, far));
    CHECK_NEAR(far.Height(), box.Height() * 0.5, 1e-2);

    // Behind the camera: no box.
    CHECK(!BuildBox({-1000, 0, 0}, {-1000, 0, 170}, view, viewport, 0.45f, box));
    // Head below feet (a misread, or an actor lying head-away): refused rather
    // than drawn inverted.
    CHECK(!BuildBox({1000, 0, 170}, {1000, 0, 0}, view, viewport, 0.45f, box));
    // Degenerate aspect.
    CHECK(!BuildBox({1000, 0, 0}, {1000, 0, 170}, view, viewport, 0.0f, box));
    CHECK(!BuildBox({1000, 0, 0}, {1000, 0, 170}, view, viewport, -1.0f, box));
    // Zero height.
    CHECK(!BuildBox({1000, 0, 0}, {1000, 0, 0}, view, viewport, 0.45f, box));
}

void DrawListFiltersAndOrders() {
    sdk::WorldSnapshot snapshot = MakeSnapshot();
    snapshot.entities.push_back(MakeEntity(0x1000, {3000, 0, 0}, 30.0f));
    snapshot.entities.push_back(MakeEntity(0x2000, {1000, 0, 0}, 10.0f));
    snapshot.entities.push_back(MakeEntity(0x3000, {-1000, 0, 0}, 10.0f));  // behind
    snapshot.entities.push_back(MakeEntity(0x4000, {200000, 0, 0}, 2000.0f));  // far

    EspSettings settings;
    settings.enabled = true;
    settings.drawDistance = true;
    settings.minBoxHeightPixels = 6.0f;

    std::vector<EspItem> items = BuildDrawList(snapshot, settings);
    // The actor behind the camera is dropped; the very distant one projects
    // below the legibility threshold and is dropped too.
    CHECK(items.size() == 2);
    // Sorted far-to-near so the nearest draws last and sits on top.
    CHECK(items.front().actor == 0x1000);
    CHECK(items.back().actor == 0x2000);
    CHECK(items.back().hasBox);
    CHECK(items.back().label.find("Suspect") != std::string::npos);
    CHECK(items.back().label.find("10m") != std::string::npos);

    // Disabled produces nothing at all.
    settings.enabled = false;
    CHECK(BuildDrawList(snapshot, settings).empty());
    settings.enabled = true;

    // An invalid snapshot produces nothing, whatever the settings say.
    sdk::WorldSnapshot invalid = snapshot;
    invalid.valid = false;
    CHECK(BuildDrawList(invalid, settings).empty());

    // Distance limit.
    settings.maxDistanceMetres = 20.0f;
    items = BuildDrawList(snapshot, settings);
    CHECK(items.size() == 1);
    CHECK(items.front().actor == 0x2000);
    settings.maxDistanceMetres = 0.0f;

    // Health bars only appear when health was actually read.
    settings.drawHealthBar = true;
    items = BuildDrawList(snapshot, settings);
    for (const EspItem& item : items) CHECK(!item.hasHealthBar);

    snapshot.entities[1].hasHealth = true;
    snapshot.entities[1].health = 40.0f;
    snapshot.entities[1].maxHealth = 100.0f;
    items = BuildDrawList(snapshot, settings);
    CHECK(items.back().hasHealthBar);
    CHECK_NEAR(items.back().healthFraction, 0.4, 1e-5);

    // Health above max clamps instead of overdrawing the bar.
    snapshot.entities[1].health = 150.0f;
    items = BuildDrawList(snapshot, settings);
    CHECK_NEAR(items.back().healthFraction, 1.0, 1e-5);
}

void TargetSelectionRespectsGates() {
    sdk::WorldSnapshot snapshot = MakeSnapshot();
    // Dead ahead, far.
    snapshot.entities.push_back(MakeEntity(0xA000, {5000, 0, 0}, 50.0f));
    // Slightly off axis, near.
    snapshot.entities.push_back(MakeEntity(0xB000, {1000, 60, 0}, 10.0f));
    // Far off axis.
    snapshot.entities.push_back(MakeEntity(0xC000, {1000, 1000, 0}, 14.0f));

    AimSettings settings;
    settings.enabled = true;
    settings.gate = AimGate::AngularCone;
    settings.coneDegrees = 10.0f;
    settings.point = AimPoint::Origin;

    // The entity closest to the crosshair wins, not the nearest one.
    std::ptrdiff_t index = SelectTarget(snapshot, settings, 0);
    CHECK(index == 0);

    // Narrow the cone until only the on-axis one qualifies.
    settings.coneDegrees = 1.0f;
    index = SelectTarget(snapshot, settings, 0);
    CHECK(index == 0);

    // A cone that excludes everything yields no target.
    settings.coneDegrees = 0.0001f;
    snapshot.view.rotation = {0, 45, 0};
    CHECK(SelectTarget(snapshot, settings, 0) == -1);
    snapshot.view.rotation = {0, 0, 0};

    // Disabled never selects.
    settings.coneDegrees = 45.0f;
    settings.enabled = false;
    CHECK(SelectTarget(snapshot, settings, 0) == -1);
    settings.enabled = true;

    // Distance gates.
    settings.minDistanceMetres = 20.0f;
    index = SelectTarget(snapshot, settings, 0);
    CHECK(index == 0);  // only the 50 m one survives
    settings.minDistanceMetres = 0.0f;
    settings.maxDistanceMetres = 12.0f;
    index = SelectTarget(snapshot, settings, 0);
    CHECK(index == 1);  // only the 10 m one survives
    settings.maxDistanceMetres = 0.0f;

    // requireVisibleHealth skips entities whose health was never read, rather
    // than assuming they are alive.
    settings.requireVisibleHealth = true;
    CHECK(SelectTarget(snapshot, settings, 0) == -1);
    snapshot.entities[1].hasHealth = true;
    snapshot.entities[1].health = 55.0f;
    snapshot.entities[1].maxHealth = 100.0f;
    CHECK(SelectTarget(snapshot, settings, 0) == 1);
    // A dead entity is not a target.
    snapshot.entities[1].health = 0.0f;
    CHECK(SelectTarget(snapshot, settings, 0) == -1);
    settings.requireVisibleHealth = false;
}

void StickyTargetHolds() {
    sdk::WorldSnapshot snapshot = MakeSnapshot();
    snapshot.entities.push_back(MakeEntity(0xA000, {5000, 0, 0}, 50.0f));     // on axis
    snapshot.entities.push_back(MakeEntity(0xB000, {1000, 60, 0}, 10.0f));    // off axis

    AimSettings settings;
    settings.enabled = true;
    settings.gate = AimGate::AngularCone;
    settings.coneDegrees = 20.0f;
    settings.point = AimPoint::Origin;
    settings.stickyTarget = true;

    // Without a previous target, the closest to the crosshair wins.
    CHECK(SelectTarget(snapshot, settings, 0) == 0);
    // With one, it is kept even though it is not the best.
    CHECK(SelectTarget(snapshot, settings, 0xB000) == 1);
    // Unless it stops qualifying.
    settings.coneDegrees = 1.0f;
    CHECK(SelectTarget(snapshot, settings, 0xB000) == 0);
    // A previous target that has disappeared falls back cleanly.
    settings.coneDegrees = 20.0f;
    CHECK(SelectTarget(snapshot, settings, 0xDEAD) == 0);
    // Sticky off always re-picks.
    settings.stickyTarget = false;
    CHECK(SelectTarget(snapshot, settings, 0xB000) == 0);
}

void ComputeAimProducesBoundedSteps() {
    sdk::WorldSnapshot snapshot = MakeSnapshot();
    snapshot.entities.push_back(MakeEntity(0xA000, {1000, 1000, 0}, 14.0f));  // 45 degrees right

    AimSettings settings;
    settings.enabled = true;
    settings.gate = AimGate::AngularCone;
    settings.coneDegrees = 60.0f;
    settings.point = AimPoint::Origin;
    settings.smoothing = 1.0f;
    settings.maxStepDegrees = 0.0f;

    AimDecision decision = ComputeAim(snapshot, settings, snapshot.view.rotation, 0, 0.016f);
    CHECK(decision.hasTarget);
    CHECK(decision.actor == 0xA000);
    CHECK_NEAR(decision.desiredRotation.yaw, 45.0, 1e-3);
    CHECK_NEAR(decision.nextRotation.yaw, 45.0, 1e-3);

    // Smoothing splits the step.
    settings.smoothing = 5.0f;
    decision = ComputeAim(snapshot, settings, snapshot.view.rotation, 0, 0.016f);
    CHECK_NEAR(decision.nextRotation.yaw, 9.0, 1e-3);

    // The per-frame cap bounds it further and must win over smoothing.
    settings.maxStepDegrees = 3.0f;
    decision = ComputeAim(snapshot, settings, snapshot.view.rotation, 0, 0.016f);
    CHECK_NEAR(decision.nextRotation.yaw, 3.0, 1e-3);

    // Pitch is clamped to the controller limits even if the target is overhead.
    sdk::WorldSnapshot overhead = MakeSnapshot();
    overhead.entities.push_back(MakeEntity(0xB000, {1, 0, 5000}, 50.0f));
    settings.smoothing = 1.0f;
    settings.maxStepDegrees = 0.0f;
    settings.coneDegrees = 179.0f;
    decision = ComputeAim(overhead, settings, overhead.view.rotation, 0, 0.016f);
    CHECK(decision.hasTarget);
    CHECK(decision.nextRotation.pitch <= 89.0f);

    // No target leaves the rotation exactly as it was.
    sdk::WorldSnapshot empty = MakeSnapshot();
    const math::FRotator current{12, 34, 5};
    decision = ComputeAim(empty, settings, current, 0, 0.016f);
    CHECK(!decision.hasTarget);
    CHECK_NEAR(decision.nextRotation.pitch, 12.0, 0.0);
    CHECK_NEAR(decision.nextRotation.yaw, 34.0, 0.0);

    // Roll is never driven.
    decision = ComputeAim(snapshot, settings, {0, 0, 21}, 0, 0.016f);
    CHECK_NEAR(decision.nextRotation.roll, 21.0, 0.0);
}

void MouseDeltaNeedsCalibration() {
    sdk::WorldSnapshot snapshot = MakeSnapshot();
    snapshot.entities.push_back(MakeEntity(0xA000, {1000, 1000, 0}, 14.0f));

    AimSettings settings;
    settings.enabled = true;
    settings.gate = AimGate::AngularCone;
    settings.coneDegrees = 60.0f;
    settings.point = AimPoint::Origin;
    settings.smoothing = 1.0f;
    settings.maxStepDegrees = 0.0f;

    // Uncalibrated: the decision carries no mouse delta at all, so the applier
    // has nothing to send rather than a guessed sensitivity.
    settings.degreesPerCount = 0.0f;
    AimDecision decision = ComputeAim(snapshot, settings, snapshot.view.rotation, 0, 0.016f);
    CHECK(decision.hasTarget);
    CHECK_NEAR(decision.mouseDelta.x, 0.0, 0.0);
    CHECK_NEAR(decision.mouseDelta.y, 0.0, 0.0);

    // Calibrated: 45 degrees of yaw at 0.05 deg/count is 900 counts right.
    settings.degreesPerCount = 0.05f;
    decision = ComputeAim(snapshot, settings, snapshot.view.rotation, 0, 0.016f);
    CHECK_NEAR(decision.mouseDelta.x, 900.0, 1e-1);
    CHECK_NEAR(decision.mouseDelta.y, 0.0, 1e-3);

    // Aiming at a target above the crosshair must move the mouse UP, i.e.
    // negative Y, because screen Y grows downward while UE pitch grows upward.
    sdk::WorldSnapshot above = MakeSnapshot();
    above.entities.push_back(MakeEntity(0xB000, {1000, 0, 1000}, 14.0f));
    decision = ComputeAim(above, settings, above.view.rotation, 0, 0.016f);
    CHECK(decision.hasTarget);
    CHECK(decision.mouseDelta.y < 0);
}

void ScreenRadiusGateUsesPixels() {
    sdk::WorldSnapshot snapshot = MakeSnapshot();
    snapshot.entities.push_back(MakeEntity(0xA000, {1000, 100, 0}, 10.0f));

    AimSettings settings;
    settings.enabled = true;
    settings.gate = AimGate::ScreenRadius;
    settings.point = AimPoint::Origin;

    // 100 units of lateral offset at 1000 units of depth is 96 px at FOV 90.
    settings.radiusPixels = 120.0f;
    AimDecision decision = ComputeAim(snapshot, settings, snapshot.view.rotation, 0, 0.016f);
    CHECK(decision.hasTarget);
    CHECK_NEAR(decision.gateMetric, 96.0, 1.0);

    settings.radiusPixels = 50.0f;
    CHECK(SelectTarget(snapshot, settings, 0) == -1);

    // The same world offset is further from the crosshair in pixels at a
    // narrower FOV, so the pixel gate tightens as the player zooms.
    settings.radiusPixels = 120.0f;
    snapshot.view.fovDegrees = 40;
    CHECK(SelectTarget(snapshot, settings, 0) == -1);
}

}  // namespace

int main() {
    std::printf("test_features\n");
    BoxGeometry();
    DrawListFiltersAndOrders();
    TargetSelectionRespectsGates();
    StickyTargetHolds();
    ComputeAimProducesBoundedSteps();
    MouseDeltaNeedsCalibration();
    ScreenRadiusGateUsesPixels();
    return check::Finish("test_features");
}

// Aim assistance.
//
// Split in three so the parts that can be checked without the game are checked:
//   SelectTarget      pure, picks an entity from a snapshot
//   ComputeAim        pure, turns a target into the next rotation
//   AimApplier        the only part that touches Windows (input and focus)
//
// Nothing here is calibrated against Ready or Not. degreesPerCount in
// particular depends on the game's own sensitivity setting and has NOT been
// measured; it is a tuning knob, not a known constant.
#pragma once

#include <cstdint>

#include "../config/Offsets.h"
#include "../math/AimMath.h"
#include "../sdk/WorldSnapshot.h"

namespace ron::features {

enum class AimPoint { Origin, AimPoint };
enum class AimGate { AngularCone, ScreenRadius };
enum class AimOutput { MouseDelta, WriteRotation };

struct AimSettings {
    bool enabled = false;

    AimGate gate = AimGate::ScreenRadius;
    float coneDegrees = 8.0f;       // used when gate == AngularCone
    float radiusPixels = 120.0f;    // used when gate == ScreenRadius
    AimPoint point = AimPoint::AimPoint;

    // Divisor smoothing, matching math::SmoothStep. 1 snaps.
    float smoothing = 8.0f;
    // Per-frame cap on either axis, degrees. 0 disables the cap.
    float maxStepDegrees = 12.0f;

    float minDistanceMetres = 0.0f;
    float maxDistanceMetres = 0.0f;  // 0 = no limit

    bool requireVisibleHealth = false;  // skip entities with health <= 0

    AimOutput output = AimOutput::MouseDelta;
    // UNCALIBRATED. Degrees of view rotation per one mouse count, at the
    // game's current sensitivity. Must be measured for this install: see
    // docs/OFFSET_RECIPES.md, "Calibrating degreesPerCount".
    float degreesPerCount = 0.0f;

    bool stickyTarget = true;  // keep the current target while it stays valid
};

struct AimDecision {
    bool hasTarget = false;
    std::ptrdiff_t entityIndex = -1;
    uintptr_t actor = 0;

    math::FRotator desiredRotation{};  // where the aim should end up
    math::FRotator nextRotation{};     // one smoothed, capped step toward it
    math::FVector2D mouseDelta{};      // nextRotation expressed as mouse counts
    float gateMetric = 0.0f;           // degrees or pixels, whichever gate ran
};

// Picks a target. previousActor is honoured when stickyTarget is on and that
// actor still passes every gate. Returns -1 when nothing qualifies.
std::ptrdiff_t SelectTarget(const sdk::WorldSnapshot& snapshot, const AimSettings& settings,
                            uintptr_t previousActor);

// Produces the next rotation and the equivalent mouse delta.
// currentRotation is normally the snapshot's camera rotation.
AimDecision ComputeAim(const sdk::WorldSnapshot& snapshot, const AimSettings& settings,
                       const math::FRotator& currentRotation, uintptr_t previousActor,
                       float deltaSeconds);

// Delivers the aim. Everything that can abort a frame -- window focus, the
// activation key, a target that stopped being valid -- is rechecked here,
// immediately before any input is produced.
class AimApplier {
  public:
    // activationKey is a virtual-key code; 0 means always on.
    void Configure(int activationKey, void* gameWindow);

    // Returns true when input was actually produced.
    bool Apply(const AimDecision& decision, const AimSettings& settings,
               const config::OffsetTable& offsets, uintptr_t playerController);

    // Called when the feature is switched off, the window loses focus, or the
    // tool shuts down. Safe to call repeatedly.
    void Release();

    bool IsHolding() const { return holding_; }

  private:
    int activationKey_ = 0;
    void* window_ = nullptr;
    bool holding_ = false;
};

}  // namespace ron::features

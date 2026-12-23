// One frame's view of the world.
//
// Both features read a snapshot rather than the game's memory directly, for
// three reasons: the pointers are re-validated once per frame instead of once
// per use; ESP and aim agree on what they are looking at; and a pointer that
// goes stale mid-frame drops one entity instead of faulting inside a draw call.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../config/Offsets.h"
#include "../core/ModuleInfo.h"
#include "../math/Projection.h"
#include "NameResolver.h"

namespace ron::sdk {

struct Entity {
    uintptr_t actor = 0;
    math::FVector origin{};       // root component translation, i.e. the feet
    math::FVector aimPoint{};     // where aim and the box top go
    bool hasAimPoint = false;

    float health = 0.0f;
    float maxHealth = 0.0f;
    bool hasHealth = false;

    int32_t teamId = 0;
    bool hasTeam = false;

    std::string className;        // empty when names are unavailable
    std::string displayName;

    float distanceMetres = 0.0f;
};

struct WorldSnapshot {
    bool valid = false;
    std::string failureReason;

    math::ViewInfo view{};
    math::Viewport viewport{};

    uintptr_t world = 0;
    uintptr_t playerController = 0;
    uintptr_t localPawn = 0;
    math::FVector localOrigin{};

    std::vector<Entity> entities;

    // Counters, so the menu can show why nothing is being drawn.
    int32_t actorsSeen = 0;
    int32_t actorsRejected = 0;
    int32_t actorsFiltered = 0;
};

struct SnapshotSettings {
    // Hard bound on the actor array walk. A real level is in the hundreds;
    // anything far beyond that means ULevel_Actors points at the wrong field.
    int32_t maxActors = 8192;
    // Vertical offset from the root to the aim point, used when no skeleton is
    // available. UNCALIBRATED: this is a plausible head height for a human
    // pawn in UE units, not a value measured from Ready or Not.
    float fallbackAimHeight = 170.0f;
    // Only actors whose class name contains one of these is kept. Empty means
    // keep everything, which is the mode used to discover the names.
    std::vector<std::string> classFilters;
    bool keepUnclassified = false;
    float maxDistanceMetres = 0.0f;  // 0 = no limit
};

// Builds a snapshot. Never throws and never leaves the game's memory in a
// different state than it found it. A false return fills failureReason.
bool BuildSnapshot(const config::OffsetTable& offsets, const core::ModuleInfo& module,
                   uintptr_t gWorldAddress, NameResolver& names, const SnapshotSettings& settings,
                   const math::Viewport& viewport, WorldSnapshot& out);

}  // namespace ron::sdk

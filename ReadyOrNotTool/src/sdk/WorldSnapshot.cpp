#include "WorldSnapshot.h"

#include <algorithm>
#include <cmath>

#include "../core/Log.h"
#include "../core/SafeMemory.h"

namespace ron::sdk {
namespace {

using core::mem::IsPlausibleObjectPointer;
using core::mem::ReadPointer;

// Unreal measures in centimetres.
constexpr float kUnitsPerMetre = 100.0f;

bool ReadActorOrigin(const config::OffsetTable& offsets, uintptr_t actor, math::FVector& out) {
    uintptr_t rootComponent = 0;
    if (!ReadPointer(actor + offsets.StructOffset(config::Key::AActor_RootComponent), rootComponent)) {
        return false;
    }
    const uintptr_t transform =
        rootComponent + offsets.StructOffset(config::Key::USceneComponent_ComponentToWorld);
    return ReadTransformTranslation(transform,
                                    offsets.StructOffset(config::Key::FTransform_Translation), out);
}

bool MatchesFilter(const std::string& className, const SnapshotSettings& settings) {
    if (settings.classFilters.empty()) return true;
    if (className.empty()) return settings.keepUnclassified;
    for (const std::string& filter : settings.classFilters) {
        if (filter.empty()) continue;
        if (className.find(filter) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

bool BuildSnapshot(const config::OffsetTable& offsets, const core::ModuleInfo& module,
                   uintptr_t gWorldAddress, NameResolver& names, const SnapshotSettings& settings,
                   const math::Viewport& viewport, WorldSnapshot& out) {
    out = WorldSnapshot{};
    out.viewport = viewport;

    if (!offsets.Ready(config::kFeatureEsp)) {
        out.failureReason = "ESP offsets are not all set";
        return false;
    }
    if (!module.IsValid()) {
        out.failureReason = "module information is not valid";
        return false;
    }
    if (!module.Contains(gWorldAddress)) {
        out.failureReason = "GWorld address is outside the module";
        return false;
    }
    if (viewport.width <= 0 || viewport.height <= 0) {
        out.failureReason = "viewport size is not known yet";
        return false;
    }

    uintptr_t world = 0;
    if (!ReadPointer(gWorldAddress, world)) {
        out.failureReason = "GWorld is null -- not in a loaded level";
        return false;
    }
    out.world = world;

    // --- camera -------------------------------------------------------------
    uintptr_t gameInstance = 0;
    if (!ReadPointer(world + offsets.StructOffset(config::Key::UWorld_OwningGameInstance),
                     gameInstance)) {
        out.failureReason = "no owning game instance";
        return false;
    }

    ArrayHeader localPlayers{};
    if (!ReadArrayHeader(gameInstance + offsets.StructOffset(config::Key::UGameInstance_LocalPlayers),
                         localPlayers) ||
        !localPlayers.IsUsable(8)) {
        out.failureReason = "local player array is not usable";
        return false;
    }

    uintptr_t localPlayer = 0;
    if (!ReadArrayPointer(localPlayers, 0, localPlayer)) {
        out.failureReason = "local player 0 is null";
        return false;
    }

    uintptr_t controller = 0;
    if (!ReadPointer(localPlayer + offsets.StructOffset(config::Key::ULocalPlayer_PlayerController),
                     controller)) {
        out.failureReason = "no player controller";
        return false;
    }

    uintptr_t cameraManager = 0;
    if (!ReadPointer(controller + offsets.StructOffset(config::Key::APlayerController_PlayerCameraManager),
                     cameraManager)) {
        out.failureReason = "no camera manager";
        return false;
    }

    out.playerController = controller;

    const uintptr_t cameraCache =
        cameraManager + offsets.StructOffset(config::Key::APlayerCameraManager_CameraCache);

    math::FVector cameraLocation{};
    math::FRotator cameraRotation{};
    float fov = 0.0f;
    if (!core::mem::Read(cameraCache + offsets.StructOffset(config::Key::FMinimalViewInfo_Location),
                         cameraLocation) ||
        !core::mem::Read(cameraCache + offsets.StructOffset(config::Key::FMinimalViewInfo_Rotation),
                         cameraRotation) ||
        !core::mem::Read(cameraCache + offsets.StructOffset(config::Key::FMinimalViewInfo_FOV), fov)) {
        out.failureReason = "could not read the camera cache";
        return false;
    }
    if (!IsPlausibleWorldPosition(cameraLocation) || !math::IsFinite(cameraRotation) ||
        !(fov > 1.0f) || !(fov < 170.0f)) {
        out.failureReason = "camera cache decoded implausible values -- check the POV offsets";
        return false;
    }

    out.view.location = cameraLocation;
    out.view.rotation = cameraRotation;
    out.view.fovDegrees = static_cast<math::FReal>(fov);

    // The local pawn is excluded from the entity list rather than filtered
    // later, so neither feature can target the player.
    ReadPointer(controller + offsets.StructOffset(config::Key::APlayerController_AcknowledgedPawn),
                out.localPawn);
    if (out.localPawn != 0) ReadActorOrigin(offsets, out.localPawn, out.localOrigin);

    // --- actors ---------------------------------------------------------------
    uintptr_t persistentLevel = 0;
    if (!ReadPointer(world + offsets.StructOffset(config::Key::UWorld_PersistentLevel),
                     persistentLevel)) {
        out.failureReason = "no persistent level";
        return false;
    }

    ArrayHeader actors{};
    if (!ReadArrayHeader(persistentLevel + offsets.StructOffset(config::Key::ULevel_Actors), actors)) {
        out.failureReason = "could not read the actor array header";
        return false;
    }
    if (!actors.IsUsable(settings.maxActors)) {
        out.failureReason = "actor array header is implausible -- ULevel_Actors is probably wrong";
        return false;
    }

    const bool namesReady = names.IsReady();
    const bool healthReady = offsets.Ready(config::kFeatureHealth);
    const uint32_t healthOffset = offsets.StructOffset(config::Key::Pawn_Health);
    const uint32_t maxHealthOffset = offsets.StructOffset(config::Key::Pawn_MaxHealth);
    const bool teamReady = offsets.IsSet(config::Key::Pawn_TeamId);
    const uint32_t teamOffset = offsets.StructOffset(config::Key::Pawn_TeamId);

    out.entities.reserve(static_cast<std::size_t>(std::min(actors.count, 512)));

    const int32_t limit = std::min(actors.count, settings.maxActors);
    for (int32_t i = 0; i < limit; ++i) {
        uintptr_t actor = 0;
        if (!ReadArrayPointer(actors, i, actor)) continue;
        ++out.actorsSeen;

        if (actor == out.localPawn) continue;

        Entity entity;
        entity.actor = actor;

        if (!ReadActorOrigin(offsets, actor, entity.origin)) {
            ++out.actorsRejected;
            continue;
        }

        if (namesReady) {
            names.ClassName(actor, entity.className);
        }
        if (!MatchesFilter(entity.className, settings)) {
            ++out.actorsFiltered;
            continue;
        }

        const math::FVector toActor = entity.origin - out.view.location;
        entity.distanceMetres = static_cast<float>(toActor.Length()) / kUnitsPerMetre;
        if (settings.maxDistanceMetres > 0.0f && entity.distanceMetres > settings.maxDistanceMetres) {
            ++out.actorsFiltered;
            continue;
        }

        // No skeleton offsets yet, so the aim point is the root plus a stated,
        // uncalibrated height. It is marked as a fallback so the UI can say so.
        entity.aimPoint = entity.origin;
        entity.aimPoint.z += static_cast<math::FReal>(settings.fallbackAimHeight);
        entity.hasAimPoint = IsPlausibleWorldPosition(entity.aimPoint);

        if (healthReady) {
            float health = 0.0f;
            float maxHealth = 0.0f;
            if (core::mem::Read(actor + healthOffset, health) &&
                core::mem::Read(actor + maxHealthOffset, maxHealth) && std::isfinite(health) &&
                std::isfinite(maxHealth) && maxHealth > 0.0f && health >= 0.0f &&
                health <= maxHealth * 1.5f) {
                entity.health = health;
                entity.maxHealth = maxHealth;
                entity.hasHealth = true;
            }
        }

        if (teamReady) {
            int32_t team = 0;
            if (core::mem::Read(actor + teamOffset, team)) {
                entity.teamId = team;
                entity.hasTeam = true;
            }
        }

        if (namesReady) {
            const uint32_t playerStateOffset = offsets.StructOffset(config::Key::APawn_PlayerState);
            uintptr_t playerState = 0;
            if (ReadPointer(actor + playerStateOffset, playerState)) {
                std::wstring wide;
                if (ReadFString(playerState + offsets.StructOffset(config::Key::APlayerState_PlayerName),
                                wide)) {
                    entity.displayName.reserve(wide.size());
                    for (const wchar_t c : wide) {
                        entity.displayName.push_back(c < 128 ? static_cast<char>(c) : '?');
                    }
                }
            }
        }
        if (entity.displayName.empty()) entity.displayName = entity.className;

        out.entities.push_back(std::move(entity));
    }

    out.valid = true;
    return true;
}

}  // namespace ron::sdk

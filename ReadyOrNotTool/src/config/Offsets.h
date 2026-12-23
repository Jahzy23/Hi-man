// The single place every build-dependent value lives.
//
// RULES THIS FILE ENFORCES
//  * Nothing here ships with a value. Every entry starts Unset, and Unset is
//    represented by a sentinel that is distinguishable from a legitimate 0 --
//    many real struct offsets are 0, so "0" must never mean "missing".
//  * Every entry records what KIND of number it is (file offset, RVA, runtime
//    VA, or struct member offset). Mixing those up is the usual way an offset
//    config silently produces garbage.
//  * Every entry records its provenance: which build and which artifact it was
//    measured from.
//  * Features ask whether their required keys are present before they run.
//    A missing key disables that feature visibly; it never falls back to a
//    guess.
//
// Values are loaded at runtime from offsets.ini (see OffsetsFile.h) so a new
// game build needs a new file, not a recompile.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ron::config {

// Not 0, and not a plausible offset or address either.
inline constexpr uint64_t kUnsetValue = 0xFFFF'FFFF'FFFF'FFFFull;

enum class ValueKind : uint8_t {
    Unset = 0,
    FileOffset,    // offset inside the file on disk
    Rva,           // relative to module base
    RuntimeVa,     // absolute address in the live process
    StructOffset,  // byte offset of a member inside a struct
    Scalar,        // a plain number (a count, a stride, a bit width)
};

const char* ToString(ValueKind kind);

struct Value {
    uint64_t raw = kUnsetValue;
    ValueKind kind = ValueKind::Unset;
    std::string provenance;  // e.g. "Dumper-7, ReadyOrNot 1.0 build 12345"

    bool IsSet() const { return kind != ValueKind::Unset && raw != kUnsetValue; }
};

// Every value the ESP and aim features can need. Adding a key here without a
// descriptor in the table is a compile-time inconsistency caught by a static
// assert in Offsets.cpp.
enum class Key : uint16_t {
    // --- engine globals -------------------------------------------------
    GObjects,                     // FUObjectArray
    FNamePool,                    // FNamePool / TNameEntryArray
    GWorld,                       // UWorld**

    // --- FName decoding --------------------------------------------------
    FNamePool_BlocksOffset,       // offset of the Blocks array inside FNamePool
    FNamePoolBlockBits,           // FNameBlockOffsetBits (16 on stock UE 4.23+)
    FNameEntryHeaderSize,         // bytes before the character data
    FNameEntryStride,             // alignment of entries inside a block

    // --- UObject ----------------------------------------------------------
    UObject_Index,
    UObject_Class,
    UObject_Name,
    UObject_Outer,

    // --- world chain -------------------------------------------------------
    UWorld_PersistentLevel,
    UWorld_OwningGameInstance,
    ULevel_Actors,                // TArray<AActor*>
    UGameInstance_LocalPlayers,   // TArray<ULocalPlayer*>
    ULocalPlayer_PlayerController,
    APlayerController_AcknowledgedPawn,
    APlayerController_PlayerCameraManager,
    APlayerController_ControlRotation,  // only needed to write the aim directly
    APlayerCameraManager_CameraCache,  // FCameraCacheEntry; POV lives inside
    FMinimalViewInfo_Location,         // relative to the CameraCache base
    FMinimalViewInfo_Rotation,         // relative to the CameraCache base
    FMinimalViewInfo_FOV,              // relative to the CameraCache base

    // --- actor / transform ---------------------------------------------------
    AActor_RootComponent,
    USceneComponent_ComponentToWorld,  // FTransform; translation is the position
    FTransform_Translation,            // relative to the FTransform base
    APawn_PlayerState,
    APlayerState_PlayerName,

    // --- skeletal mesh, for bone-accurate ESP and aim points -----------------
    ACharacter_Mesh,
    USkeletalMeshComponent_ComponentSpaceTransforms,
    USkeletalMeshComponent_BoneCount,

    // --- game-specific ---------------------------------------------------------
    Pawn_Health,
    Pawn_MaxHealth,
    Pawn_TeamId,

    Count
};

enum FeatureMask : uint32_t {
    kFeatureNone = 0,
    kFeatureEsp = 1u << 0,
    kFeatureAim = 1u << 1,
    kFeatureBones = 1u << 2,
    kFeatureHealth = 1u << 3,
    kFeatureNames = 1u << 4,
    kFeatureAimWrite = 1u << 5,  // writing rotation, as opposed to moving the mouse
};

struct Descriptor {
    Key key;
    const char* name;          // the key as written in offsets.ini
    ValueKind expectedKind;
    uint32_t usedBy;           // which features cannot run without it
    const char* purpose;
    const char* recipe;        // short form; docs/OFFSET_RECIPES.md has the long one
};

// Descriptor table, indexed by Key.
const Descriptor* Descriptors();
std::size_t DescriptorCount();
const Descriptor& DescriptorFor(Key key);
// Returns nullptr when the name is not a known key.
const Descriptor* DescriptorByName(const std::string& name);

// Holds the loaded values. Default-constructed, everything is Unset.
class OffsetTable {
  public:
    OffsetTable();

    const Value& Get(Key key) const;
    // Rejects a kind that contradicts the descriptor, so an RVA cannot be
    // loaded into a slot the code will treat as a struct offset.
    bool Set(Key key, uint64_t raw, ValueKind kind, std::string provenance, std::string* outError);

    bool IsSet(Key key) const { return Get(key).IsSet(); }

    // Convenience accessors. Both assert-free: the caller is expected to have
    // checked Ready()/IsSet() first, and a miss returns the fallback.
    uint32_t StructOffset(Key key, uint32_t fallback = 0) const;
    uint64_t Raw(Key key, uint64_t fallback = 0) const;

    // True when every key the given features need is set.
    bool Ready(uint32_t featureMask) const;
    // Names of the keys blocking the given features, for logging and the menu.
    std::vector<const Descriptor*> MissingFor(uint32_t featureMask) const;

    // Human-readable dump of what is loaded and where it came from.
    std::string Describe() const;

  private:
    Value values_[static_cast<std::size_t>(Key::Count)];
};

}  // namespace ron::config

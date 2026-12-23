#include "Offsets.h"

#include <cstdio>

namespace ron::config {
namespace {

#define K(name) Key::name, #name

const Descriptor kDescriptors[] = {
    {K(GObjects), ValueKind::Rva, kFeatureNames,
     "FUObjectArray; used to resolve an object's class name.",
     "xref the string \"STAT_UObjectsStatGroupTester\" or scan for the GUObjectArray init; "
     "Dumper-7 reports it directly."},
    {K(FNamePool), ValueKind::Rva, kFeatureNames,
     "FNamePool / TNameEntryArray; FName index -> string.",
     "xref the literal \"None\" or \"ByteProperty\"; the pool pointer is the base the "
     "lookup indexes. Dumper-7 reports it as GNames."},
    {K(GWorld), ValueKind::Rva, kFeatureEsp | kFeatureAim,
     "UWorld**; the root of the actor and camera chains.",
     "xref the string \"SeamlessTravel\" or \"GameNetDriver\"; confirm the pointer changes "
     "between main menu and an active mission."},

    {K(FNamePool_BlocksOffset), ValueKind::StructOffset, kFeatureNames,
     "Offset of the Blocks array inside FNamePool. Stock UE 4.25-4.27 puts it at 0x10, after "
     "the lock, current block index and byte cursor -- confirm against the dump.",
     "In ReClass on the pool pointer, the first entries that look like 8-byte heap pointers "
     "are the blocks; the array starts at the first of them."},
    {K(FNamePoolBlockBits), ValueKind::Scalar, kFeatureNames,
     "FNameBlockOffsetBits. Stock UE 4.23+ is 16; confirm, do not assume.",
     "Decode a handful of known names and check the strings come out clean."},
    {K(FNameEntryHeaderSize), ValueKind::Scalar, kFeatureNames,
     "Bytes between an entry's start and its character data.",
     "In ReClass, walk one block: the header holds the length and a wide flag."},
    {K(FNameEntryStride), ValueKind::Scalar, kFeatureNames,
     "Entry alignment inside a block (stock UE is 2).",
     "Two adjacent entries' distance, minus padding, in a ReClass view of a block."},

    {K(UObject_Index), ValueKind::StructOffset, kFeatureNames,
     "UObject::InternalIndex.", "Dumper-7 header, or ReClass on a known object."},
    {K(UObject_Class), ValueKind::StructOffset, kFeatureNames,
     "UObject::ClassPrivate.", "Dumper-7 header; verify the pointer resolves to a UClass whose "
     "own name reads back sensibly."},
    {K(UObject_Name), ValueKind::StructOffset, kFeatureNames,
     "UObject::NamePrivate (FName).", "Dumper-7 header; verify by decoding a known actor's name."},
    {K(UObject_Outer), ValueKind::StructOffset, kFeatureNone,
     "UObject::OuterPrivate.", "Dumper-7 header."},

    {K(UWorld_PersistentLevel), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "UWorld::PersistentLevel.", "Dumper-7 header; the pointer's class name must read \"Level\"."},
    {K(UWorld_OwningGameInstance), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "UWorld::OwningGameInstance.", "Dumper-7 header; class name must read \"GameInstance\" or a subclass."},
    {K(ULevel_Actors), ValueKind::StructOffset, kFeatureEsp,
     "ULevel::Actors, a TArray<AActor*> (ptr then int32 count then int32 max).",
     "Dumper-7 header. Sanity check: the count is in the hundreds in a loaded mission "
     "and the pointer is 8-byte aligned."},
    {K(UGameInstance_LocalPlayers), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "UGameInstance::LocalPlayers, TArray<ULocalPlayer*>.",
     "Dumper-7 header; count is 1 in single player, more in splitscreen."},
    {K(ULocalPlayer_PlayerController), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "UPlayer::PlayerController.", "Dumper-7 header."},
    {K(APlayerController_AcknowledgedPawn), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "APlayerController::AcknowledgedPawn; identifies the local pawn so it can be skipped.",
     "Dumper-7 header; becomes non-null only once possessed."},
    {K(APlayerController_PlayerCameraManager), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "APlayerController::PlayerCameraManager.", "Dumper-7 header."},
    {K(APlayerController_ControlRotation), ValueKind::StructOffset, kFeatureAimWrite,
     "APlayerController::ControlRotation. Only the write-rotation aim mode needs it; the "
     "mouse-delta mode works without it.",
     "Dumper-7 header. Verify by reading it and comparing against the camera rotation while "
     "turning -- they track each other closely but are not identical."},
    {K(APlayerCameraManager_CameraCache), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "APlayerCameraManager::CameraCachePrivate. POV (FMinimalViewInfo) sits at +0x10 inside "
     "the FCameraCacheEntry on stock UE -- confirm that inner offset too.",
     "Dumper-7 header. Verify by reading the location and watching it track the camera, "
     "and the FOV reading ~90 at default settings."},

    {K(FMinimalViewInfo_Location), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "Offset of FMinimalViewInfo::Location inside the camera cache entry. Stock UE4 puts the "
     "POV at +0x10 and Location first inside it, so 0x10 -- confirm, do not assume.",
     "Read it and walk around: the value must track the camera to within eye height."},
    {K(FMinimalViewInfo_Rotation), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "Offset of FMinimalViewInfo::Rotation inside the camera cache entry (stock UE4: 0x1C).",
     "Look straight ahead, then straight down: pitch must swing to about -90."},
    {K(FMinimalViewInfo_FOV), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "Offset of FMinimalViewInfo::FOV inside the camera cache entry (stock UE4: 0x28).",
     "Must read about 90 at default settings and change when aiming down sights."},

    {K(AActor_RootComponent), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "AActor::RootComponent.", "Dumper-7 header."},
    {K(USceneComponent_ComponentToWorld), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "USceneComponent::ComponentToWorld (FTransform). Translation is the world position; "
     "on UE4 an FTransform is rotation(4) + translation(3+pad) + scale(3+pad) floats.",
     "Dumper-7 header. Verify: the local pawn's translation must match the camera location "
     "to within the eye-height offset, and change as you walk."},
    {K(FTransform_Translation), ValueKind::StructOffset, kFeatureEsp | kFeatureAim,
     "Offset of the translation inside an FTransform. Stock UE4 is rotation (FQuat, 16 bytes) "
     "then translation, so 0x10; UE5 double vectors move it to 0x20.",
     "Read the local pawn's root transform: the translation must equal the camera location "
     "minus eye height, and change as you walk."},

    {K(APawn_PlayerState), ValueKind::StructOffset, kFeatureNames,
     "APawn::PlayerState.", "Dumper-7 header; null for AI pawns in single player."},
    {K(APlayerState_PlayerName), ValueKind::StructOffset, kFeatureNames,
     "APlayerState::PlayerNamePrivate (FString).", "Dumper-7 header."},

    {K(ACharacter_Mesh), ValueKind::StructOffset, kFeatureBones,
     "ACharacter::Mesh (USkeletalMeshComponent*).", "Dumper-7 header."},
    {K(USkeletalMeshComponent_ComponentSpaceTransforms), ValueKind::StructOffset, kFeatureBones,
     "The bone transform array, TArray<FTransform>, in component space.",
     "Dumper-7 header. Verify: transform count equals the skeleton's bone count and the "
     "head bone sits roughly 170 units above the root."},
    {K(USkeletalMeshComponent_BoneCount), ValueKind::Scalar, kFeatureBones,
     "Expected bone count, used only as a plausibility bound on the array.",
     "Read the array count on a live pawn; use it as an upper bound, not an equality test."},

    {K(Pawn_Health), ValueKind::StructOffset, kFeatureHealth,
     "Current health on the game's pawn class. Game-specific, not an engine field.",
     "Cheat Engine: float search while taking damage, then 'what writes this address' to "
     "find the owning class and confirm the offset from the pawn pointer."},
    {K(Pawn_MaxHealth), ValueKind::StructOffset, kFeatureHealth,
     "Maximum health, for the health bar's scale.",
     "Usually adjacent to Pawn_Health; confirm in ReClass."},
    {K(Pawn_TeamId), ValueKind::StructOffset, kFeatureNone,
     "Team or faction id, to tell suspects from civilians and teammates.",
     "Compare the field across a known suspect and a known civilian in the same mission."},
};

#undef K

static_assert(sizeof(kDescriptors) / sizeof(kDescriptors[0]) == static_cast<std::size_t>(Key::Count),
              "every Key needs exactly one Descriptor, in Key order");

}  // namespace

const char* ToString(ValueKind kind) {
    switch (kind) {
        case ValueKind::Unset: return "unset";
        case ValueKind::FileOffset: return "file";
        case ValueKind::Rva: return "rva";
        case ValueKind::RuntimeVa: return "va";
        case ValueKind::StructOffset: return "struct";
        case ValueKind::Scalar: return "scalar";
    }
    return "unset";
}

const Descriptor* Descriptors() { return kDescriptors; }
std::size_t DescriptorCount() { return static_cast<std::size_t>(Key::Count); }

const Descriptor& DescriptorFor(Key key) {
    return kDescriptors[static_cast<std::size_t>(key)];
}

const Descriptor* DescriptorByName(const std::string& name) {
    for (std::size_t i = 0; i < DescriptorCount(); ++i) {
        if (name == kDescriptors[i].name) return &kDescriptors[i];
    }
    return nullptr;
}

OffsetTable::OffsetTable() = default;

const Value& OffsetTable::Get(Key key) const {
    return values_[static_cast<std::size_t>(key)];
}

bool OffsetTable::Set(Key key, uint64_t raw, ValueKind kind, std::string provenance,
                      std::string* outError) {
    const Descriptor& descriptor = DescriptorFor(key);
    if (kind == ValueKind::Unset) {
        if (outError) *outError = std::string(descriptor.name) + ": cannot set kind 'unset'";
        return false;
    }
    if (raw == kUnsetValue) {
        if (outError) *outError = std::string(descriptor.name) + ": value equals the unset sentinel";
        return false;
    }
    if (kind != descriptor.expectedKind) {
        if (outError) {
            *outError = std::string(descriptor.name) + ": expected kind '" +
                        ToString(descriptor.expectedKind) + "', got '" + ToString(kind) + "'";
        }
        return false;
    }
    // A struct offset of a quarter-megabyte is a typo, not a field.
    if (kind == ValueKind::StructOffset && raw > 0x40000ull) {
        if (outError) *outError = std::string(descriptor.name) + ": struct offset implausibly large";
        return false;
    }

    Value& slot = values_[static_cast<std::size_t>(key)];
    slot.raw = raw;
    slot.kind = kind;
    slot.provenance = std::move(provenance);
    return true;
}

uint32_t OffsetTable::StructOffset(Key key, uint32_t fallback) const {
    const Value& value = Get(key);
    if (!value.IsSet() || value.kind != ValueKind::StructOffset) return fallback;
    return static_cast<uint32_t>(value.raw);
}

uint64_t OffsetTable::Raw(Key key, uint64_t fallback) const {
    const Value& value = Get(key);
    return value.IsSet() ? value.raw : fallback;
}

bool OffsetTable::Ready(uint32_t featureMask) const {
    for (std::size_t i = 0; i < DescriptorCount(); ++i) {
        if ((kDescriptors[i].usedBy & featureMask) == 0) continue;
        if (!values_[i].IsSet()) return false;
    }
    return true;
}

std::vector<const Descriptor*> OffsetTable::MissingFor(uint32_t featureMask) const {
    std::vector<const Descriptor*> missing;
    for (std::size_t i = 0; i < DescriptorCount(); ++i) {
        if ((kDescriptors[i].usedBy & featureMask) == 0) continue;
        if (!values_[i].IsSet()) missing.push_back(&kDescriptors[i]);
    }
    return missing;
}

std::string OffsetTable::Describe() const {
    std::string out;
    char line[512];
    for (std::size_t i = 0; i < DescriptorCount(); ++i) {
        const Value& value = values_[i];
        if (value.IsSet()) {
            std::snprintf(line, sizeof(line), "%-46s = 0x%llX  [%s]  %s\n", kDescriptors[i].name,
                          static_cast<unsigned long long>(value.raw), ToString(value.kind),
                          value.provenance.empty() ? "(no provenance recorded)" : value.provenance.c_str());
        } else {
            std::snprintf(line, sizeof(line), "%-46s = UNSET\n", kDescriptors[i].name);
        }
        out += line;
    }
    return out;
}

}  // namespace ron::config

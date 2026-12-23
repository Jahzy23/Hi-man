// Unreal runtime types, as they are laid out in memory.
//
// Only the layouts that are fixed by the engine's own source live here. Every
// offset that varies between builds stays in config/Offsets.h -- nothing in
// this file hardcodes where a field sits inside a game class.
//
// The two layout facts this file does assume, both from stock UE4 source, and
// both worth confirming against a dump:
//   * TArray is { T* Data; int32 Count; int32 Max; }  -- 16 bytes.
//   * FName is { int32 ComparisonIndex; int32 Number; } -- 8 bytes. A build
//     compiled with FNAME_OUTLINE_NUMBER or WITH_CASE_PRESERVING_NAME changes
//     this, so NameResolver checks that decoded names look sane.
#pragma once

#include <cstdint>
#include <string>

#include "../core/SafeMemory.h"
#include "../math/UEMath.h"

namespace ron::sdk {

// A TArray header read out of the game. The element data is NOT owned; reads
// go through core::mem so a stale Data pointer cannot fault.
struct ArrayHeader {
    uintptr_t data = 0;
    int32_t count = 0;
    int32_t max = 0;

    // sanityLimit bounds how many elements the caller is prepared to walk.
    // Count > Max, a negative count or an absurd count all mean this is not
    // really a TArray and the offset is wrong.
    bool IsUsable(int32_t sanityLimit) const {
        if (count <= 0 || max <= 0) return false;
        if (count > max) return false;
        if (count > sanityLimit) return false;
        return core::mem::IsPlausibleObjectPointer(data);
    }
};

inline bool ReadArrayHeader(uintptr_t address, ArrayHeader& out) {
    struct Raw {
        uintptr_t data;
        int32_t count;
        int32_t max;
    } raw{};
    static_assert(sizeof(Raw) == 16, "TArray header must be 16 bytes on x64");
    if (!core::mem::Read(address, raw)) return false;
    out.data = raw.data;
    out.count = raw.count;
    out.max = raw.max;
    return true;
}

// Element i of a TArray<T*>: reads the pointer and validates it.
inline bool ReadArrayPointer(const ArrayHeader& header, int32_t index, uintptr_t& out) {
    if (index < 0 || index >= header.count) return false;
    return core::mem::ReadPointer(header.data + static_cast<uintptr_t>(index) * sizeof(uintptr_t), out);
}

struct FNameRaw {
    int32_t comparisonIndex = 0;
    int32_t number = 0;
};

// FString is a TArray<wchar_t>.
bool ReadFString(uintptr_t address, std::wstring& out, int32_t maxLength = 256);

// An FTransform's translation. The offset of the translation inside the
// transform comes from the config, because UE4 (FQuat first, 16 bytes) and UE5
// (double vectors) differ.
bool ReadTransformTranslation(uintptr_t transformAddress, uint32_t translationOffset,
                              math::FVector& out);

// Rejects coordinates no level ever contains. UE's own WORLD_MAX is 2^21 cm;
// anything beyond that is a misread, not a far-away actor.
inline bool IsPlausibleWorldPosition(const math::FVector& position) {
    constexpr math::FReal kWorldMax = math::FReal(2097152.0);
    if (!math::IsFinite(position)) return false;
    return std::fabs(static_cast<double>(position.x)) < kWorldMax &&
           std::fabs(static_cast<double>(position.y)) < kWorldMax &&
           std::fabs(static_cast<double>(position.z)) < kWorldMax;
}

}  // namespace ron::sdk

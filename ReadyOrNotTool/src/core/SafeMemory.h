// Guarded reads of game memory.
//
// This is an in-process tool, so a "read" is a pointer dereference and a bad
// pointer is an access violation in the game's own thread. Every read here is
// therefore (a) range-checked against what a user-mode pointer can be, and
// (b) wrapped in a structured exception handler as a backstop, so a stale
// pointer costs a dropped frame of ESP rather than the process.
//
// A partial read is treated as a failure, never as a half-filled struct.
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace ron::core::mem {

// The low 64 KiB is never mapped, and x64 user space stops below the
// non-canonical hole. Anything outside that is not a pointer we should chase.
inline constexpr uintptr_t kMinUserAddress = 0x10000ull;
inline constexpr uintptr_t kMaxUserAddress = 0x7FFF'FFFF'FFFFull;

constexpr bool IsPlausiblePointer(uintptr_t address) {
    return address >= kMinUserAddress && address <= kMaxUserAddress;
}

inline bool IsPlausiblePointer(const void* pointer) {
    return IsPlausiblePointer(reinterpret_cast<uintptr_t>(pointer));
}

// A pointer into a game object is always at least 8-byte aligned in practice;
// an unaligned one means we are reading the wrong field.
inline bool IsPlausibleObjectPointer(uintptr_t address) {
    return IsPlausiblePointer(address) && (address % 8) == 0;
}

// Raw guarded copy. Returns false on an access violation or bad arguments.
// Defined in SafeMemory.cpp because the SEH frame cannot live in a function
// that also needs C++ unwinding.
bool ReadRaw(const void* source, void* destination, std::size_t size) noexcept;

template <typename T>
bool Read(uintptr_t address, T& out) {
    static_assert(std::is_trivially_copyable_v<T>, "guarded reads need a trivially copyable type");
    if (!IsPlausiblePointer(address)) return false;
    return ReadRaw(reinterpret_cast<const void*>(address), &out, sizeof(T));
}

template <typename T>
T ReadOr(uintptr_t address, T fallback) {
    T value{};
    return Read(address, value) ? value : fallback;
}

// Reads a pointer field and rejects an implausible result, so callers never
// have to re-check what they get back.
inline bool ReadPointer(uintptr_t address, uintptr_t& out) {
    uintptr_t value = 0;
    if (!Read(address, value)) return false;
    if (!IsPlausibleObjectPointer(value)) return false;
    out = value;
    return true;
}

// Walks base->+off0->+off1->... dereferencing at every step but the last,
// which is added and returned without a read. Any failed step aborts.
bool ResolveChain(uintptr_t base, const uint32_t* offsets, std::size_t count, uintptr_t& out);

}  // namespace ron::core::mem

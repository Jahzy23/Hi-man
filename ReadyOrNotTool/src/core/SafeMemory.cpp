#include "SafeMemory.h"

#include <cstring>

namespace ron::core::mem {

bool ReadRaw(const void* source, void* destination, std::size_t size) noexcept {
    if (source == nullptr || destination == nullptr || size == 0) return false;
    if (!IsPlausiblePointer(source)) return false;
#if defined(_MSC_VER)
    __try {
        std::memcpy(destination, source, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    // Without SEH the range check above is the only guard. The project targets
    // MSVC; this branch exists so the file still compiles for tooling.
    std::memcpy(destination, source, size);
    return true;
#endif
}

bool ResolveChain(uintptr_t base, const uint32_t* offsets, std::size_t count, uintptr_t& out) {
    if (offsets == nullptr || count == 0) return false;
    if (!IsPlausibleObjectPointer(base)) return false;

    uintptr_t cursor = base;
    for (std::size_t i = 0; i + 1 < count; ++i) {
        uintptr_t next = 0;
        if (!ReadPointer(cursor + offsets[i], next)) return false;
        cursor = next;
    }
    const uintptr_t final = cursor + offsets[count - 1];
    if (!IsPlausiblePointer(final)) return false;
    out = final;
    return true;
}

}  // namespace ron::core::mem

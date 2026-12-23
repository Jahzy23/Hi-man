#include "ModuleScan.h"

#include <limits>
#include <vector>

#include "Log.h"
#include "SafeMemory.h"

namespace ron::core {
namespace {

// Copies the executable section out before matching. A page in the middle of
// .text can be unreadable (and in a packed image often is), and a guarded copy
// turns that into a failed scan rather than a crash in the game's thread.
bool SnapshotText(const ModuleInfo& module, std::vector<uint8_t>& out, std::string* outError) {
    if (!module.IsValid() || module.textEnd <= module.textBegin) {
        if (outError) *outError = "module has no usable executable section";
        return false;
    }
    const std::size_t size = static_cast<std::size_t>(module.textEnd - module.textBegin);
    out.assign(size, 0);

    // Page-wise so one bad page costs one page, not the whole scan.
    constexpr std::size_t kPage = 0x1000;
    std::size_t readable = 0;
    for (std::size_t offset = 0; offset < size; offset += kPage) {
        const std::size_t chunk = (size - offset < kPage) ? size - offset : kPage;
        if (mem::ReadRaw(reinterpret_cast<const void*>(module.textBegin + offset), out.data() + offset,
                         chunk)) {
            readable += chunk;
        }
    }
    if (readable == 0) {
        if (outError) *outError = "executable section is entirely unreadable";
        return false;
    }
    if (readable < size) {
        RON_LOG_WARN("ModuleScan: %zu of %zu bytes of .text were unreadable and are zero-filled",
                     size - readable, size);
    }
    return true;
}

}  // namespace

uintptr_t ScanModule(const ModuleInfo& module, const std::string& patternText, bool requireUnique,
                     std::string* outError) {
    Pattern pattern;
    std::string parseError;
    if (!ParsePattern(patternText, pattern, &parseError)) {
        if (outError) *outError = "bad pattern: " + parseError;
        return 0;
    }

    std::vector<uint8_t> text;
    if (!SnapshotText(module, text, outError)) return 0;

    if (requireUnique) {
        const std::size_t matches = CountMatches(text.data(), text.size(), pattern, 2);
        if (matches == 0) {
            if (outError) *outError = "pattern not found";
            return 0;
        }
        if (matches > 1) {
            if (outError) *outError = "pattern is not unique (at least 2 matches) -- narrow it";
            return 0;
        }
    }

    const std::size_t offset = FindPattern(text.data(), text.size(), pattern);
    if (offset == std::numeric_limits<std::size_t>::max()) {
        if (outError) *outError = "pattern not found";
        return 0;
    }
    return module.textBegin + offset;
}

uintptr_t ScanForRipRelative(const ModuleInfo& module, const std::string& patternText,
                             std::size_t displacementOffset, std::size_t instructionLength,
                             bool requireUnique, std::string* outError) {
    const uintptr_t match = ScanModule(module, patternText, requireUnique, outError);
    if (match == 0) return 0;

    if (instructionLength == 0 || displacementOffset + sizeof(int32_t) > instructionLength) {
        if (outError) *outError = "displacement does not fit inside the stated instruction length";
        return 0;
    }

    int32_t displacement = 0;
    if (!mem::Read(match + displacementOffset, displacement)) {
        if (outError) *outError = "could not read the displacement at the match";
        return 0;
    }

    const uint64_t target = ApplyRipRelative(match, instructionLength, displacement);
    if (!module.Contains(static_cast<uintptr_t>(target))) {
        if (outError) {
            *outError = "resolved address falls outside the module -- wrong instruction length "
                        "or wrong signature";
        }
        return 0;
    }
    return static_cast<uintptr_t>(target);
}

}  // namespace ron::core

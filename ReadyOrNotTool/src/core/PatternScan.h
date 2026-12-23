// AOB signature parsing and scanning.
//
// Pattern text is hex byte pairs separated by whitespace, with '?' or '??' for
// a wildcard byte:  "48 8B 05 ?? ?? ?? ?? 48 85 C0"
//
// Scanning is deliberately separated from the Windows module walk (see
// ModuleScan.h) so the matcher itself is pure and testable.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ron::core {

struct Pattern {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask;  // 1 = this byte must match, 0 = wildcard

    bool IsValid() const { return !bytes.empty() && bytes.size() == mask.size(); }
    std::size_t Size() const { return bytes.size(); }
    // A pattern that begins or ends with a wildcard wastes range and usually
    // signals a copy/paste error in the signature.
    bool HasAnchoredEnds() const {
        return IsValid() && mask.front() != 0 && mask.back() != 0;
    }
};

// Parses pattern text. On failure returns false and, when outError is given,
// fills it with a description naming the offending token.
bool ParsePattern(std::string_view text, Pattern& outPattern, std::string* outError = nullptr);

// Offset of the first match within [data, data + size), or SIZE_MAX if none.
std::size_t FindPattern(const uint8_t* data, std::size_t size, const Pattern& pattern);

// Number of matches, stopping once stopAfter have been found. Resolvers should
// require exactly one: two matches means the signature does not identify the
// site it was written for.
std::size_t CountMatches(const uint8_t* data, std::size_t size, const Pattern& pattern,
                         std::size_t stopAfter = 2);

// Resolves a RIP-relative operand.
//
// matchVa          runtime address the pattern matched at
// displacementOff  byte offset of the 4-byte displacement inside the match
// instructionLen   total length of the instruction the displacement belongs to
//
// Target = matchVa + instructionLen + (int32)displacement. Reads the
// displacement through readFn so the caller controls how memory is accessed.
// Returns 0 on a failed read.
uint64_t ResolveRipRelative(uint64_t matchVa, std::size_t displacementOff, std::size_t instructionLen,
                            bool (*readFn)(uint64_t address, void* dest, std::size_t size, void* user),
                            void* user);

// Pure form of the same arithmetic, for when the displacement is already read.
constexpr uint64_t ApplyRipRelative(uint64_t matchVa, std::size_t instructionLen, int32_t displacement) {
    return matchVa + static_cast<uint64_t>(instructionLen) + static_cast<uint64_t>(static_cast<int64_t>(displacement));
}

}  // namespace ron::core

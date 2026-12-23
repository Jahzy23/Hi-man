#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "../src/core/PatternScan.h"
#include "Check.h"

using namespace ron::core;

namespace {

constexpr std::size_t kNoMatch = std::numeric_limits<std::size_t>::max();

void ParsesWellFormedPatterns() {
    Pattern pattern;
    std::string error;

    CHECK(ParsePattern("48 8B 05 ?? ?? ?? ??", pattern, &error));
    CHECK(pattern.Size() == 7);
    CHECK(pattern.bytes[0] == 0x48 && pattern.bytes[1] == 0x8B && pattern.bytes[2] == 0x05);
    CHECK(pattern.mask[0] == 1 && pattern.mask[2] == 1);
    CHECK(pattern.mask[3] == 0 && pattern.mask[6] == 0);
    CHECK(!pattern.HasAnchoredEnds());

    // Single '?' is also a wildcard, and lower case hex is accepted.
    CHECK(ParsePattern("4c 8d ? 1f c3", pattern, &error));
    CHECK(pattern.Size() == 5);
    CHECK(pattern.bytes[0] == 0x4C && pattern.bytes[4] == 0xC3);
    CHECK(pattern.mask[2] == 0);
    CHECK(pattern.HasAnchoredEnds());

    // Irregular whitespace, including tabs and newlines.
    CHECK(ParsePattern("  48\t8B\n05  ", pattern, &error));
    CHECK(pattern.Size() == 3);

    CHECK(ParsePattern("00", pattern, &error));
    CHECK(pattern.Size() == 1 && pattern.bytes[0] == 0x00 && pattern.mask[0] == 1);
}

void RejectsMalformedPatterns() {
    Pattern pattern;
    std::string error;

    // A single hex digit is ambiguous, not a byte.
    CHECK(!ParsePattern("4", pattern, &error));
    CHECK(!error.empty());
    CHECK(!ParsePattern("48 8B 0", pattern, &error));
    // Non-hex characters.
    CHECK(!ParsePattern("4G", pattern, &error));
    CHECK(!ParsePattern("48 ZZ", pattern, &error));
    CHECK(!ParsePattern("0x48", pattern, &error));
    // Run-together bytes hide a length error.
    CHECK(!ParsePattern("488B05", pattern, &error));
    // Over-long wildcard.
    CHECK(!ParsePattern("48 ??? C3", pattern, &error));
    // Empty input.
    CHECK(!ParsePattern("", pattern, &error));
    CHECK(!ParsePattern("   \t\n ", pattern, &error));

    // A rejected parse must leave nothing half-built behind.
    CHECK(pattern.bytes.empty());
    CHECK(pattern.mask.empty());
    CHECK(!pattern.IsValid());
}

void FindsExactAndWildcardMatches() {
    const std::vector<uint8_t> buffer{0x90, 0x90, 0x48, 0x8B, 0x05, 0xDE, 0xAD, 0xBE, 0xEF,
                                      0x48, 0x85, 0xC0, 0x74, 0x10, 0xCC};
    Pattern pattern;
    std::string error;

    CHECK(ParsePattern("48 8B 05", pattern, &error));
    CHECK(FindPattern(buffer.data(), buffer.size(), pattern) == 2);

    CHECK(ParsePattern("48 8B 05 ?? ?? ?? ?? 48 85 C0", pattern, &error));
    CHECK(FindPattern(buffer.data(), buffer.size(), pattern) == 2);

    // Match at the very start and the very end of the buffer.
    CHECK(ParsePattern("90 90", pattern, &error));
    CHECK(FindPattern(buffer.data(), buffer.size(), pattern) == 0);
    CHECK(ParsePattern("74 10 CC", pattern, &error));
    CHECK(FindPattern(buffer.data(), buffer.size(), pattern) == 12);

    // A pattern that is all wildcards matches immediately.
    CHECK(ParsePattern("?? ??", pattern, &error));
    CHECK(FindPattern(buffer.data(), buffer.size(), pattern) == 0);

    // Absent sequence.
    CHECK(ParsePattern("DE AD C0 DE", pattern, &error));
    CHECK(FindPattern(buffer.data(), buffer.size(), pattern) == kNoMatch);

    // Pattern longer than the buffer must not read out of bounds.
    CHECK(ParsePattern("90 90 48 8B 05 DE AD BE EF 48 85 C0 74 10 CC 00 11 22", pattern, &error));
    CHECK(pattern.Size() > buffer.size());
    CHECK(FindPattern(buffer.data(), buffer.size(), pattern) == kNoMatch);

    // Pattern exactly the buffer length.
    CHECK(ParsePattern("90 90 48 8B 05 DE AD BE EF 48 85 C0 74 10 CC", pattern, &error));
    CHECK(pattern.Size() == buffer.size());
    CHECK(FindPattern(buffer.data(), buffer.size(), pattern) == 0);

    // Null and empty inputs.
    CHECK(FindPattern(nullptr, 100, pattern) == kNoMatch);
    CHECK(FindPattern(buffer.data(), 0, pattern) == kNoMatch);
    const Pattern invalid;
    CHECK(FindPattern(buffer.data(), buffer.size(), invalid) == kNoMatch);
}

void CountsMatchesForUniquenessChecks() {
    // Two identical call sites: a signature that matches both is not a
    // signature for either, so a resolver must be able to notice.
    const std::vector<uint8_t> buffer{0x48, 0x8B, 0x05, 0x11, 0x22, 0x33, 0x44, 0xCC,
                                      0x48, 0x8B, 0x05, 0x55, 0x66, 0x77, 0x88, 0xCC};
    Pattern pattern;
    std::string error;

    CHECK(ParsePattern("48 8B 05 ?? ?? ?? ?? CC", pattern, &error));
    CHECK(CountMatches(buffer.data(), buffer.size(), pattern, 0) == 2);
    CHECK(CountMatches(buffer.data(), buffer.size(), pattern, 2) == 2);
    // stopAfter short-circuits.
    CHECK(CountMatches(buffer.data(), buffer.size(), pattern, 1) == 1);

    // Narrowing the signature makes it unique again.
    CHECK(ParsePattern("48 8B 05 11 ?? ?? ?? CC", pattern, &error));
    CHECK(CountMatches(buffer.data(), buffer.size(), pattern, 0) == 1);

    CHECK(ParsePattern("FF FF FF", pattern, &error));
    CHECK(CountMatches(buffer.data(), buffer.size(), pattern, 0) == 0);

    // Overlapping matches are each counted.
    const std::vector<uint8_t> repeated{0xAA, 0xAA, 0xAA, 0xAA};
    CHECK(ParsePattern("AA AA", pattern, &error));
    CHECK(CountMatches(repeated.data(), repeated.size(), pattern, 0) == 3);
}

void RipRelativeArithmetic() {
    // mov rax, [rip+0x0012F3A0] at VA 0x7FF6'0000'1000, 7 bytes long:
    // target = 0x7FF600001000 + 7 + 0x0012F3A0.
    CHECK(ApplyRipRelative(0x7FF600001000ull, 7, 0x0012F3A0) == 0x7FF60013'03A7ull);

    // Negative displacement reaches backwards.
    CHECK(ApplyRipRelative(0x140001000ull, 7, -0x200) == 0x140000E07ull);

    // The extreme displacement values must sign-extend, not wrap to 4 GiB.
    CHECK(ApplyRipRelative(0x140001000ull, 7, std::numeric_limits<int32_t>::min()) ==
          0x140001007ull - 0x80000000ull);
    CHECK(ApplyRipRelative(0x140001000ull, 7, 0) == 0x140001007ull);

    // Reading through the callback form.
    static const uint8_t kInstruction[] = {0x48, 0x8B, 0x05, 0xA0, 0xF3, 0x12, 0x00};
    struct Source { const uint8_t* base; uint64_t baseVa; };
    Source source{kInstruction, 0x7FF600001000ull};
    const auto read = [](uint64_t address, void* dest, std::size_t size, void* user) -> bool {
        const Source* s = static_cast<const Source*>(user);
        const uint64_t offset = address - s->baseVa;
        if (offset + size > sizeof(kInstruction)) return false;
        std::memcpy(dest, s->base + offset, size);
        return true;
    };
    CHECK(ResolveRipRelative(0x7FF600001000ull, 3, 7, read, &source) == 0x7FF6001303A7ull);

    // A failed read reports 0 rather than a plausible-looking address.
    CHECK(ResolveRipRelative(0x7FF600001000ull, 64, 7, read, &source) == 0);
    CHECK(ResolveRipRelative(0x7FF600001000ull, 3, 7, nullptr, &source) == 0);
}

}  // namespace

int main() {
    std::printf("test_pattern\n");
    ParsesWellFormedPatterns();
    RejectsMalformedPatterns();
    FindsExactAndWildcardMatches();
    CountsMatchesForUniquenessChecks();
    RipRelativeArithmetic();
    return check::Finish("test_pattern");
}

#include "PatternScan.h"

#include <cctype>
#include <limits>

namespace ron::core {
namespace {

bool HexDigit(char c, uint8_t& out) {
    if (c >= '0' && c <= '9') { out = static_cast<uint8_t>(c - '0'); return true; }
    if (c >= 'a' && c <= 'f') { out = static_cast<uint8_t>(c - 'a' + 10); return true; }
    if (c >= 'A' && c <= 'F') { out = static_cast<uint8_t>(c - 'A' + 10); return true; }
    return false;
}

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

}  // namespace

bool ParsePattern(std::string_view text, Pattern& outPattern, std::string* outError) {
    outPattern.bytes.clear();
    outPattern.mask.clear();

    std::size_t i = 0;
    while (i < text.size()) {
        if (IsSpace(text[i])) { ++i; continue; }

        if (text[i] == '?') {
            ++i;
            if (i < text.size() && text[i] == '?') ++i;
            // A third '?' is a malformed token, not another wildcard.
            if (i < text.size() && text[i] == '?') {
                if (outError) *outError = "wildcard token longer than two question marks";
                outPattern.bytes.clear();
                outPattern.mask.clear();
                return false;
            }
            if (i < text.size() && !IsSpace(text[i])) {
                if (outError) *outError = "wildcard must be followed by whitespace";
                outPattern.bytes.clear();
                outPattern.mask.clear();
                return false;
            }
            outPattern.bytes.push_back(0);
            outPattern.mask.push_back(0);
            continue;
        }

        uint8_t hi = 0;
        uint8_t lo = 0;
        if (!HexDigit(text[i], hi)) {
            if (outError) *outError = std::string("not a hex digit: '") + text[i] + "'";
            outPattern.bytes.clear();
            outPattern.mask.clear();
            return false;
        }
        if (i + 1 >= text.size() || !HexDigit(text[i + 1], lo)) {
            if (outError) *outError = "byte must be two hex digits";
            outPattern.bytes.clear();
            outPattern.mask.clear();
            return false;
        }
        if (i + 2 < text.size() && !IsSpace(text[i + 2])) {
            if (outError) *outError = "byte token longer than two hex digits";
            outPattern.bytes.clear();
            outPattern.mask.clear();
            return false;
        }
        outPattern.bytes.push_back(static_cast<uint8_t>((hi << 4) | lo));
        outPattern.mask.push_back(1);
        i += 2;
    }

    if (outPattern.bytes.empty()) {
        if (outError) *outError = "pattern is empty";
        return false;
    }
    return true;
}

std::size_t FindPattern(const uint8_t* data, std::size_t size, const Pattern& pattern) {
    if (data == nullptr || !pattern.IsValid()) return std::numeric_limits<std::size_t>::max();
    const std::size_t patternSize = pattern.Size();
    if (patternSize > size) return std::numeric_limits<std::size_t>::max();

    const std::size_t last = size - patternSize;
    for (std::size_t start = 0; start <= last; ++start) {
        bool matched = true;
        for (std::size_t k = 0; k < patternSize; ++k) {
            if (pattern.mask[k] && data[start + k] != pattern.bytes[k]) { matched = false; break; }
        }
        if (matched) return start;
    }
    return std::numeric_limits<std::size_t>::max();
}

std::size_t CountMatches(const uint8_t* data, std::size_t size, const Pattern& pattern,
                         std::size_t stopAfter) {
    if (data == nullptr || !pattern.IsValid()) return 0;
    const std::size_t patternSize = pattern.Size();
    if (patternSize > size) return 0;

    std::size_t found = 0;
    const std::size_t last = size - patternSize;
    for (std::size_t start = 0; start <= last; ++start) {
        bool matched = true;
        for (std::size_t k = 0; k < patternSize; ++k) {
            if (pattern.mask[k] && data[start + k] != pattern.bytes[k]) { matched = false; break; }
        }
        if (matched) {
            ++found;
            if (stopAfter != 0 && found >= stopAfter) return found;
        }
    }
    return found;
}

uint64_t ResolveRipRelative(uint64_t matchVa, std::size_t displacementOff, std::size_t instructionLen,
                            bool (*readFn)(uint64_t, void*, std::size_t, void*), void* user) {
    if (readFn == nullptr) return 0;
    int32_t displacement = 0;
    if (!readFn(matchVa + displacementOff, &displacement, sizeof(displacement), user)) return 0;
    return ApplyRipRelative(matchVa, instructionLen, displacement);
}

}  // namespace ron::core

#include "NameResolver.h"

#include <cctype>
#include <vector>

#include "../core/Log.h"

namespace ron::sdk {
namespace {

// Stock UE packs the header as { uint16 bIsWide : 1; uint16 Len : 15; }.
// A name longer than this is not a name.
constexpr uint16_t kMaxNameLength = 1024;

bool LooksLikeAName(const std::string& text) {
    if (text.empty()) return false;
    for (const char c : text) {
        const unsigned char u = static_cast<unsigned char>(c);
        // UE identifiers are ASCII with the odd underscore, space or digit.
        if (u < 0x20 || u > 0x7E) return false;
    }
    return true;
}

}  // namespace

bool NameResolver::Initialise(const config::OffsetTable& offsets, uintptr_t poolAddress,
                              std::string* outError) {
    ready_ = false;

    if (!offsets.Ready(config::kFeatureNames)) {
        if (outError) *outError = "name offsets are not all set";
        return false;
    }
    if (!core::mem::IsPlausibleObjectPointer(poolAddress)) {
        if (outError) *outError = "FNamePool address is not plausible";
        return false;
    }

    pool_ = poolAddress;
    blockBits_ = static_cast<uint32_t>(offsets.Raw(config::Key::FNamePoolBlockBits));
    headerSize_ = static_cast<uint32_t>(offsets.Raw(config::Key::FNameEntryHeaderSize));
    stride_ = static_cast<uint32_t>(offsets.Raw(config::Key::FNameEntryStride));
    objectNameOffset_ = offsets.StructOffset(config::Key::UObject_Name);
    objectClassOffset_ = offsets.StructOffset(config::Key::UObject_Class);
    blocks_ = pool_ + offsets.StructOffset(config::Key::FNamePool_BlocksOffset);

    if (blockBits_ == 0 || blockBits_ > 24) {
        if (outError) *outError = "FNamePoolBlockBits is out of range";
        return false;
    }
    if (stride_ == 0 || stride_ > 64) {
        if (outError) *outError = "FNameEntryStride is out of range";
        return false;
    }
    if (headerSize_ == 0 || headerSize_ > 64) {
        if (outError) *outError = "FNameEntryHeaderSize is out of range";
        return false;
    }

    // Index 0 is "None" on every stock build. If that does not come back, one
    // of the four values above is wrong and every later name would be garbage.
    std::string probe;
    ready_ = true;
    if (!Decode(0, probe)) {
        ready_ = false;
        if (outError) *outError = "sanity probe failed: FName index 0 did not decode";
        return false;
    }
    if (probe != "None") {
        ready_ = false;
        if (outError) {
            *outError = "sanity probe decoded index 0 as '" + probe + "', expected 'None' -- "
                        "the pool address or one of the FName layout values is wrong";
        }
        return false;
    }

    RON_LOG_INFO("NameResolver: ready. pool=0x%llX blocks=0x%llX bits=%u stride=%u header=%u",
                 static_cast<unsigned long long>(pool_), static_cast<unsigned long long>(blocks_),
                 blockBits_, stride_, headerSize_);
    return true;
}

bool NameResolver::Decode(int32_t comparisonIndex, std::string& out) const {
    out.clear();
    if (!ready_ || comparisonIndex < 0) return false;

    const uint32_t index = static_cast<uint32_t>(comparisonIndex);
    const uint32_t blockIndex = index >> blockBits_;
    const uint32_t offsetInBlock = index & ((1u << blockBits_) - 1u);

    // 8192 is the stock FNameMaxBlocks; beyond it the index is not an FName.
    if (blockIndex >= 8192) return false;

    uintptr_t blockBase = 0;
    if (!core::mem::ReadPointer(blocks_ + static_cast<uintptr_t>(blockIndex) * sizeof(uintptr_t),
                                blockBase)) {
        return false;
    }

    const uintptr_t entry = blockBase + static_cast<uintptr_t>(offsetInBlock) * stride_;

    uint16_t header = 0;
    if (!core::mem::Read(entry, header)) return false;

    const bool isWide = (header & 1u) != 0;
    const uint16_t length = static_cast<uint16_t>(header >> 1);
    if (length == 0 || length > kMaxNameLength) return false;

    const uintptr_t characters = entry + headerSize_;
    if (isWide) {
        std::wstring wide;
        wide.resize(length);
        if (!core::mem::ReadRaw(reinterpret_cast<const void*>(characters), wide.data(),
                                static_cast<std::size_t>(length) * sizeof(wchar_t))) {
            return false;
        }
        out.reserve(length);
        for (const wchar_t c : wide) out.push_back(c < 128 ? static_cast<char>(c) : '?');
    } else {
        out.resize(length);
        if (!core::mem::ReadRaw(reinterpret_cast<const void*>(characters), out.data(), length)) {
            out.clear();
            return false;
        }
    }

    if (!LooksLikeAName(out)) {
        out.clear();
        return false;
    }
    return true;
}

bool NameResolver::ObjectName(uintptr_t object, std::string& out) {
    out.clear();
    if (!ready_ || !core::mem::IsPlausibleObjectPointer(object)) return false;

    FNameRaw name{};
    if (!core::mem::Read(object + objectNameOffset_, name)) return false;

    const auto cached = cache_.find(name.comparisonIndex);
    if (cached != cache_.end()) {
        out = cached->second;
        return !out.empty();
    }

    std::string decoded;
    if (!Decode(name.comparisonIndex, decoded)) return false;
    cache_.emplace(name.comparisonIndex, decoded);
    out = std::move(decoded);
    return true;
}

bool NameResolver::ClassName(uintptr_t object, std::string& out) {
    out.clear();
    if (!ready_ || !core::mem::IsPlausibleObjectPointer(object)) return false;

    uintptr_t classObject = 0;
    if (!core::mem::ReadPointer(object + objectClassOffset_, classObject)) return false;
    return ObjectName(classObject, out);
}

bool NameResolver::ClassChain(uintptr_t object, std::vector<std::string>& out, int maxDepth) {
    out.clear();
    if (!ready_ || !core::mem::IsPlausibleObjectPointer(object)) return false;

    uintptr_t classObject = 0;
    if (!core::mem::ReadPointer(object + objectClassOffset_, classObject)) return false;

    // UStruct::SuperStruct sits right after the UField header. Its offset is
    // build-specific and is NOT in the config yet, so the chain walk stops at
    // the leaf class until it is measured. The leaf name alone is enough to
    // build a class filter from the debug actor list.
    std::string leaf;
    if (!ObjectName(classObject, leaf)) return false;
    out.push_back(std::move(leaf));
    (void)maxDepth;
    return true;
}

}  // namespace ron::sdk

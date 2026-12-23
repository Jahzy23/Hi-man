// FName -> string, and UObject -> class name.
//
// Everything here is gated on the kFeatureNames offsets being present. With no
// name resolution the tool cannot tell a suspect from a door, which is why ESP
// treats missing names as "cannot classify" rather than guessing.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "../config/Offsets.h"
#include "../core/ModuleInfo.h"
#include "UeTypes.h"

namespace ron::sdk {

class NameResolver {
  public:
    // poolAddress is the resolved runtime address of FNamePool.
    bool Initialise(const config::OffsetTable& offsets, uintptr_t poolAddress, std::string* outError);

    bool IsReady() const { return ready_; }

    // Decodes one FName index. Returns false when the index is out of range or
    // the entry does not decode to a sane name.
    bool Decode(int32_t comparisonIndex, std::string& out) const;

    // Reads an object's UObject::NamePrivate and decodes it. Cached by index.
    bool ObjectName(uintptr_t object, std::string& out);

    // Reads UObject::ClassPrivate, then that class's own name.
    bool ClassName(uintptr_t object, std::string& out);

    // Walks the class's Super chain, so "is this any kind of Character" can be
    // answered without knowing the exact leaf class. Returns the chain from the
    // object's own class upward, stopping at maxDepth.
    bool ClassChain(uintptr_t object, std::vector<std::string>& out, int maxDepth = 12);

    void ClearCache() { cache_.clear(); }
    std::size_t CacheSize() const { return cache_.size(); }

  private:
    bool ready_ = false;
    uintptr_t pool_ = 0;
    uintptr_t blocks_ = 0;
    uint32_t blockBits_ = 0;
    uint32_t headerSize_ = 0;
    uint32_t stride_ = 0;
    uint32_t objectNameOffset_ = 0;
    uint32_t objectClassOffset_ = 0;

    // Index -> decoded string. Names never move once created, so this is safe
    // for the lifetime of the process.
    std::unordered_map<int32_t, std::string> cache_;
};

}  // namespace ron::sdk

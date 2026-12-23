#include "UeTypes.h"

#include <string>
#include <utility>

namespace ron::sdk {

bool ReadFString(uintptr_t address, std::wstring& out, int32_t maxLength) {
    out.clear();

    ArrayHeader header{};
    if (!ReadArrayHeader(address, header)) return false;
    if (!header.IsUsable(maxLength)) return false;

    std::wstring buffer;
    buffer.resize(static_cast<std::size_t>(header.count));
    if (!core::mem::ReadRaw(reinterpret_cast<const void*>(header.data), buffer.data(),
                            buffer.size() * sizeof(wchar_t))) {
        return false;
    }

    // UE stores the terminator inside Count; drop it and anything after it.
    const std::size_t terminator = buffer.find(L'\0');
    if (terminator != std::wstring::npos) buffer.resize(terminator);

    // A field that is not really an FString usually decodes to control
    // characters; refuse it rather than putting garbage on screen.
    for (const wchar_t c : buffer) {
        if (c < 0x20 && c != L'\t') return false;
    }

    out = std::move(buffer);
    return true;
}

bool ReadTransformTranslation(uintptr_t transformAddress, uint32_t translationOffset,
                              math::FVector& out) {
    math::FVector value{};
    if (!core::mem::Read(transformAddress + translationOffset, value)) return false;
    if (!IsPlausibleWorldPosition(value)) return false;
    out = value;
    return true;
}

}  // namespace ron::sdk

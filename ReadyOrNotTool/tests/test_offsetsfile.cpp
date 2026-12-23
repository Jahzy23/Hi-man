#include <cstdio>
#include <string>

#include "../src/config/OffsetsFile.h"
#include "Check.h"

using namespace ron::config;

namespace {

bool HasErrorContaining(const LoadResult& result, const std::string& needle) {
    for (const std::string& error : result.errors) {
        if (error.find(needle) != std::string::npos) return true;
    }
    return false;
}

void ParsesNumbers() {
    uint64_t value = 0;
    CHECK(ParseNumber("0x30", value) && value == 0x30);
    CHECK(ParseNumber("0X30", value) && value == 0x30);
    CHECK(ParseNumber("0x5F2A1C8", value) && value == 0x5F2A1C8);
    CHECK(ParseNumber("  0x10  ", value) && value == 0x10);
    CHECK(ParseNumber("4096", value) && value == 4096);
    CHECK(ParseNumber("0", value) && value == 0);
    CHECK(ParseNumber("0xFFFFFFFFFFFFFFFE", value) && value == 0xFFFFFFFFFFFFFFFEull);

    CHECK(!ParseNumber("", value));
    CHECK(!ParseNumber("   ", value));
    CHECK(!ParseNumber("0x", value));
    CHECK(!ParseNumber("-16", value));
    CHECK(!ParseNumber("+16", value));
    CHECK(!ParseNumber("12a", value));          // hex digits without the 0x
    CHECK(!ParseNumber("0x1G", value));
    CHECK(!ParseNumber("30h", value));
    CHECK(!ParseNumber("0x1.5", value));
    // Overflow must be refused, not silently truncated.
    CHECK(!ParseNumber("0x1FFFFFFFFFFFFFFFF", value));
    CHECK(!ParseNumber("99999999999999999999999", value));
}

void ParsesKinds() {
    CHECK(ParseKind("rva") == ValueKind::Rva);
    CHECK(ParseKind("RVA") == ValueKind::Rva);
    CHECK(ParseKind(" struct ") == ValueKind::StructOffset);
    CHECK(ParseKind("va") == ValueKind::RuntimeVa);
    CHECK(ParseKind("file") == ValueKind::FileOffset);
    CHECK(ParseKind("scalar") == ValueKind::Scalar);
    CHECK(ParseKind("pointer") == ValueKind::Unset);
    CHECK(ParseKind("") == ValueKind::Unset);
}

void LoadsAWellFormedFile() {
    const char* text =
        "# a comment\n"
        "; another comment\n"
        "[module]\n"
        "name  = ReadyOrNot-Win64-Shipping.exe\n"
        "size  = 0x5A3B000\n"
        "build = 1.0 build 12345\n"
        "\n"
        "[offsets]\n"
        "GWorld                 = 0x5F2A1C8 ; kind=rva    ; src=Dumper-7 on build 12345\n"
        "UWorld_PersistentLevel = 0x30      ; kind=struct ; src=Dumper-7 on build 12345\n"
        "ULevel_Actors          = 0x98      ; kind=struct ; src=Dumper-7 on build 12345\n"
        "FNamePoolBlockBits     = 16        ; kind=scalar ; src=measured in ReClass\n";

    OffsetTable table;
    LoadResult result;
    const bool ok = LoadOffsetsIni(text, table, result);
    CHECK_MSG(ok, result.errors.empty() ? "" : result.errors.front());
    CHECK(result.errors.empty());
    CHECK(result.loadedCount == 4);
    CHECK(result.moduleName == "ReadyOrNot-Win64-Shipping.exe");
    CHECK(result.expectedImageSize == 0x5A3B000);
    CHECK(result.buildTag == "1.0 build 12345");

    CHECK(table.IsSet(Key::GWorld));
    CHECK(table.Get(Key::GWorld).raw == 0x5F2A1C8);
    CHECK(table.Get(Key::GWorld).kind == ValueKind::Rva);
    CHECK(table.Get(Key::GWorld).provenance == "Dumper-7 on build 12345");
    CHECK(table.StructOffset(Key::UWorld_PersistentLevel) == 0x30);
    CHECK(table.Raw(Key::FNamePoolBlockBits) == 16);

    // Anything not in the file stays unset.
    CHECK(!table.IsSet(Key::Pawn_Health));
    CHECK(table.Get(Key::Pawn_Health).kind == ValueKind::Unset);
    // An unset struct offset read with a fallback returns the fallback, not 0
    // by accident.
    CHECK(table.StructOffset(Key::Pawn_Health, 0xDEAD) == 0xDEAD);
}

void ZeroIsARealValueNotAMissingOne() {
    // This is the central invariant: plenty of real struct offsets are 0, so
    // "0" must load, must read back as 0, and must be distinguishable from
    // "never set".
    const char* text =
        "[offsets]\n"
        "UObject_Index = 0x0 ; kind=struct ; src=Dumper-7 on build 12345\n";

    OffsetTable table;
    LoadResult result;
    CHECK(LoadOffsetsIni(text, table, result));
    CHECK(table.IsSet(Key::UObject_Index));
    CHECK(table.Get(Key::UObject_Index).raw == 0);
    CHECK(table.StructOffset(Key::UObject_Index, 0xBAD) == 0);

    OffsetTable untouched;
    CHECK(!untouched.IsSet(Key::UObject_Index));
    CHECK(untouched.Get(Key::UObject_Index).raw == kUnsetValue);
    CHECK(untouched.StructOffset(Key::UObject_Index, 0xBAD) == 0xBAD);
}

void RefusesUnprovenancedOrUntypedValues() {
    OffsetTable table;
    LoadResult result;

    LoadOffsetsIni("[offsets]\nGWorld = 0x100 ; src=somewhere\n", table, result);
    CHECK(!result.ok);
    CHECK(HasErrorContaining(result, "missing required 'kind='"));
    CHECK(!table.IsSet(Key::GWorld));

    LoadOffsetsIni("[offsets]\nGWorld = 0x100 ; kind=rva\n", table, result);
    CHECK(!result.ok);
    CHECK(HasErrorContaining(result, "missing required 'src='"));
    CHECK(!table.IsSet(Key::GWorld));

    LoadOffsetsIni("[offsets]\nGWorld = 0x100\n", table, result);
    CHECK(!result.ok);
    CHECK(!table.IsSet(Key::GWorld));
}

void RefusesWrongKindAndUnknownKeys() {
    OffsetTable table;
    LoadResult result;

    // GWorld is an RVA; loading it as a struct offset would make every later
    // read nonsense.
    LoadOffsetsIni("[offsets]\nGWorld = 0x30 ; kind=struct ; src=x\n", table, result);
    CHECK(!result.ok);
    CHECK(HasErrorContaining(result, "expected kind 'rva'"));
    CHECK(!table.IsSet(Key::GWorld));

    // And the reverse.
    LoadOffsetsIni("[offsets]\nULevel_Actors = 0x98 ; kind=rva ; src=x\n", table, result);
    CHECK(!result.ok);
    CHECK(HasErrorContaining(result, "expected kind 'struct'"));

    // A typo in a key is an error, not a silently ignored line.
    LoadOffsetsIni("[offsets]\nULevel_Actor = 0x98 ; kind=struct ; src=x\n", table, result);
    CHECK(!result.ok);
    CHECK(HasErrorContaining(result, "unknown offset key"));

    // An absurd struct offset is a typo.
    LoadOffsetsIni("[offsets]\nULevel_Actors = 0x5F2A1C8 ; kind=struct ; src=x\n", table, result);
    CHECK(!result.ok);
    CHECK(HasErrorContaining(result, "implausibly large"));

    // Malformed structure.
    LoadOffsetsIni("[offsets\nGWorld = 0x1 ; kind=rva ; src=x\n", table, result);
    CHECK(!result.ok);
    CHECK(HasErrorContaining(result, "unterminated section"));

    LoadOffsetsIni("GWorld = 0x1 ; kind=rva ; src=x\n", table, result);
    CHECK(!result.ok);
    CHECK(HasErrorContaining(result, "outside any section"));

    LoadOffsetsIni("[offsets]\nGWorld 0x1\n", table, result);
    CHECK(!result.ok);
    CHECK(HasErrorContaining(result, "expected 'key = value'"));

    // Errors name the line so a long file can be fixed quickly.
    LoadOffsetsIni("[offsets]\n\n\nGWorld = nonsense ; kind=rva ; src=x\n", table, result);
    CHECK(!result.ok);
    CHECK(HasErrorContaining(result, "line 4"));
}

void OneBadLineDoesNotDiscardTheGoodOnes() {
    const char* text =
        "[offsets]\n"
        "GWorld        = 0x5F2A1C8 ; kind=rva    ; src=dump\n"
        "ULevel_Actors = bogus     ; kind=struct ; src=dump\n"
        "UObject_Name  = 0x18      ; kind=struct ; src=dump\n";

    OffsetTable table;
    LoadResult result;
    CHECK(!LoadOffsetsIni(text, table, result));
    CHECK(result.loadedCount == 2);
    CHECK(table.IsSet(Key::GWorld));
    CHECK(table.IsSet(Key::UObject_Name));
    CHECK(!table.IsSet(Key::ULevel_Actors));
}

void FeatureGatingNamesWhatIsMissing() {
    OffsetTable table;
    CHECK(!table.Ready(kFeatureEsp));
    CHECK(!table.Ready(kFeatureAim));

    const auto missing = table.MissingFor(kFeatureEsp);
    CHECK(!missing.empty());
    bool mentionsActors = false;
    for (const Descriptor* descriptor : missing) {
        if (std::string(descriptor->name) == "ULevel_Actors") mentionsActors = true;
        // Everything reported must genuinely be used by the feature asked about.
        CHECK((descriptor->usedBy & kFeatureEsp) != 0);
    }
    CHECK(mentionsActors);

    // Fill exactly the ESP keys and the gate must open -- and only for ESP.
    LoadResult result;
    std::string text = "[offsets]\n";
    for (std::size_t i = 0; i < DescriptorCount(); ++i) {
        const Descriptor& descriptor = Descriptors()[i];
        if ((descriptor.usedBy & kFeatureEsp) == 0) continue;
        text += std::string(descriptor.name) + " = 0x10 ; kind=" + ToString(descriptor.expectedKind) +
                " ; src=test\n";
    }
    CHECK_MSG(LoadOffsetsIni(text, table, result), result.errors.empty() ? "" : result.errors.front());
    CHECK(table.Ready(kFeatureEsp));
    CHECK(!table.Ready(kFeatureHealth));
    CHECK(table.MissingFor(kFeatureEsp).empty());
    CHECK(!table.MissingFor(kFeatureHealth).empty());
}

void TemplateCoversEveryKey() {
    const std::string tmpl = GenerateTemplateIni();
    for (std::size_t i = 0; i < DescriptorCount(); ++i) {
        const Descriptor& descriptor = Descriptors()[i];
        CHECK_MSG(tmpl.find(descriptor.name) != std::string::npos,
                  std::string("template is missing ") + descriptor.name);
    }
    // The template must not accidentally be a loadable file full of zeros.
    OffsetTable table;
    LoadResult result;
    LoadOffsetsIni(tmpl, table, result);
    CHECK(result.loadedCount == 0);
}

void DescriptorTableIsConsistent() {
    CHECK(DescriptorCount() == static_cast<std::size_t>(Key::Count));
    for (std::size_t i = 0; i < DescriptorCount(); ++i) {
        const Descriptor& descriptor = Descriptors()[i];
        // Table order must match the enum, or DescriptorFor() returns the
        // wrong entry.
        CHECK(static_cast<std::size_t>(descriptor.key) == i);
        CHECK(descriptor.name != nullptr && descriptor.name[0] != '\0');
        CHECK(descriptor.purpose != nullptr && descriptor.purpose[0] != '\0');
        CHECK(descriptor.recipe != nullptr && descriptor.recipe[0] != '\0');
        CHECK(descriptor.expectedKind != ValueKind::Unset);
        CHECK(DescriptorByName(descriptor.name) == &descriptor);
    }
    CHECK(DescriptorByName("NoSuchKey") == nullptr);
}

}  // namespace

int main() {
    std::printf("test_offsetsfile\n");
    ParsesNumbers();
    ParsesKinds();
    LoadsAWellFormedFile();
    ZeroIsARealValueNotAMissingOne();
    RefusesUnprovenancedOrUntypedValues();
    RefusesWrongKindAndUnknownKeys();
    OneBadLineDoesNotDiscardTheGoodOnes();
    FeatureGatingNamesWhatIsMissing();
    TemplateCoversEveryKey();
    DescriptorTableIsConsistent();
    return check::Finish("test_offsetsfile");
}

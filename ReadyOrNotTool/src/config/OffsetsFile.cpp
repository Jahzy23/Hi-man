#include "OffsetsFile.h"

#include <cctype>
#include <cstdio>

namespace ron::config {
namespace {

std::string_view Trim(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r')) ++begin;
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r')) --end;
    return text.substr(begin, end - begin);
}

std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string LineError(std::size_t lineNumber, std::string_view message) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "line %zu: ", lineNumber);
    return std::string(buffer) + std::string(message);
}

// Splits "0x30 ; kind=struct ; src=Dumper-7" into the value and the annotations
// that follow the first ';'.
void SplitAnnotations(std::string_view rhs, std::string_view& outValue,
                      std::vector<std::string_view>& outAnnotations) {
    const std::size_t firstSemicolon = rhs.find(';');
    if (firstSemicolon == std::string_view::npos) {
        outValue = Trim(rhs);
        return;
    }
    outValue = Trim(rhs.substr(0, firstSemicolon));

    std::string_view rest = rhs.substr(firstSemicolon + 1);
    while (!rest.empty()) {
        const std::size_t next = rest.find(';');
        std::string_view piece = (next == std::string_view::npos) ? rest : rest.substr(0, next);
        piece = Trim(piece);
        if (!piece.empty()) outAnnotations.push_back(piece);
        if (next == std::string_view::npos) break;
        rest = rest.substr(next + 1);
    }
}

}  // namespace

bool ParseNumber(std::string_view text, uint64_t& outValue) {
    text = Trim(text);
    if (text.empty()) return false;

    int base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text = text.substr(2);
        if (text.empty()) return false;
    }

    uint64_t value = 0;
    for (const char c : text) {
        uint64_t digit = 0;
        if (c >= '0' && c <= '9') {
            digit = static_cast<uint64_t>(c - '0');
        } else if (base == 16 && c >= 'a' && c <= 'f') {
            digit = static_cast<uint64_t>(c - 'a' + 10);
        } else if (base == 16 && c >= 'A' && c <= 'F') {
            digit = static_cast<uint64_t>(c - 'A' + 10);
        } else {
            return false;
        }
        if (value > (0xFFFF'FFFF'FFFF'FFFFull - digit) / static_cast<uint64_t>(base)) return false;
        value = value * static_cast<uint64_t>(base) + digit;
    }
    outValue = value;
    return true;
}

ValueKind ParseKind(std::string_view text) {
    const std::string lowered = Lower(Trim(text));
    if (lowered == "rva") return ValueKind::Rva;
    if (lowered == "va") return ValueKind::RuntimeVa;
    if (lowered == "struct") return ValueKind::StructOffset;
    if (lowered == "file") return ValueKind::FileOffset;
    if (lowered == "scalar") return ValueKind::Scalar;
    return ValueKind::Unset;
}

bool LoadOffsetsIni(std::string_view text, OffsetTable& table, LoadResult& outResult) {
    outResult = LoadResult{};

    enum class Section { None, Module, Offsets } section = Section::None;

    std::size_t lineNumber = 0;
    std::size_t cursor = 0;
    while (cursor <= text.size()) {
        const std::size_t newline = text.find('\n', cursor);
        std::string_view line =
            text.substr(cursor, (newline == std::string_view::npos ? text.size() : newline) - cursor);
        cursor = (newline == std::string_view::npos) ? text.size() + 1 : newline + 1;
        ++lineNumber;

        line = Trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;

        if (line.front() == '[') {
            if (line.back() != ']') {
                outResult.errors.push_back(LineError(lineNumber, "unterminated section header"));
                continue;
            }
            const std::string name = Lower(line.substr(1, line.size() - 2));
            if (name == "module") {
                section = Section::Module;
            } else if (name == "offsets") {
                section = Section::Offsets;
            } else {
                section = Section::None;
                outResult.errors.push_back(LineError(lineNumber, "unknown section '" + name + "'"));
            }
            continue;
        }

        const std::size_t equals = line.find('=');
        if (equals == std::string_view::npos) {
            outResult.errors.push_back(LineError(lineNumber, "expected 'key = value'"));
            continue;
        }
        const std::string key(Trim(line.substr(0, equals)));
        std::string_view rhs = line.substr(equals + 1);
        if (key.empty()) {
            outResult.errors.push_back(LineError(lineNumber, "empty key"));
            continue;
        }

        if (section == Section::Module) {
            const std::string lowered = Lower(key);
            std::string_view value;
            std::vector<std::string_view> ignored;
            SplitAnnotations(rhs, value, ignored);
            if (lowered == "name") {
                outResult.moduleName = std::string(value);
            } else if (lowered == "size") {
                uint64_t parsed = 0;
                if (!ParseNumber(value, parsed)) {
                    outResult.errors.push_back(LineError(lineNumber, "size is not a number"));
                } else {
                    outResult.expectedImageSize = parsed;
                }
            } else if (lowered == "build") {
                outResult.buildTag = std::string(value);
            } else {
                outResult.warnings.push_back(LineError(lineNumber, "unknown [module] key '" + key + "'"));
            }
            continue;
        }

        if (section != Section::Offsets) {
            outResult.errors.push_back(LineError(lineNumber, "'" + key + "' is outside any section"));
            continue;
        }

        const Descriptor* descriptor = DescriptorByName(key);
        if (descriptor == nullptr) {
            outResult.errors.push_back(LineError(lineNumber, "unknown offset key '" + key + "'"));
            continue;
        }

        std::string_view valueText;
        std::vector<std::string_view> annotations;
        SplitAnnotations(rhs, valueText, annotations);

        uint64_t raw = 0;
        if (!ParseNumber(valueText, raw)) {
            outResult.errors.push_back(
                LineError(lineNumber, "'" + key + "': value is not a number (use 0x.. or decimal)"));
            continue;
        }

        ValueKind kind = ValueKind::Unset;
        std::string provenance;
        bool annotationError = false;
        for (const std::string_view annotation : annotations) {
            const std::size_t eq = annotation.find('=');
            if (eq == std::string_view::npos) {
                outResult.warnings.push_back(
                    LineError(lineNumber, "'" + key + "': ignoring comment '" + std::string(annotation) + "'"));
                continue;
            }
            const std::string name = Lower(Trim(annotation.substr(0, eq)));
            const std::string_view argument = Trim(annotation.substr(eq + 1));
            if (name == "kind") {
                kind = ParseKind(argument);
                if (kind == ValueKind::Unset) {
                    outResult.errors.push_back(LineError(
                        lineNumber, "'" + key + "': kind must be rva, va, struct, file or scalar"));
                    annotationError = true;
                }
            } else if (name == "src") {
                provenance = std::string(argument);
            } else {
                outResult.warnings.push_back(
                    LineError(lineNumber, "'" + key + "': unknown annotation '" + name + "'"));
            }
        }
        if (annotationError) continue;

        if (kind == ValueKind::Unset) {
            outResult.errors.push_back(
                LineError(lineNumber, "'" + key + "': missing required 'kind=' annotation"));
            continue;
        }
        if (provenance.empty()) {
            outResult.errors.push_back(LineError(
                lineNumber, "'" + key + "': missing required 'src=' annotation naming the build and artifact"));
            continue;
        }

        std::string setError;
        if (!table.Set(descriptor->key, raw, kind, provenance, &setError)) {
            outResult.errors.push_back(LineError(lineNumber, setError));
            continue;
        }
        ++outResult.loadedCount;
    }

    outResult.ok = outResult.errors.empty();
    return outResult.ok;
}

std::string GenerateTemplateIni() {
    std::string out;
    out += "# offsets.ini -- every value is build-specific. Fill from a dump of YOUR build.\n";
    out += "# 'kind' and 'src' are required on every line; see docs/OFFSET_RECIPES.md.\n\n";
    out += "[module]\n";
    out += "name  = ReadyOrNot-Win64-Shipping.exe   ; confirm the real name in Task Manager\n";
    out += "size  = 0x0                             ; SizeOfImage of YOUR build, 0 to skip the check\n";
    out += "build = unknown\n\n";
    out += "[offsets]\n";

    char line[1024];
    for (std::size_t i = 0; i < DescriptorCount(); ++i) {
        const Descriptor& descriptor = Descriptors()[i];
        std::snprintf(line, sizeof(line), "\n# %s\n#   find: %s\n# %s = 0x0 ; kind=%s ; src=\n",
                      descriptor.purpose, descriptor.recipe, descriptor.name,
                      ToString(descriptor.expectedKind));
        out += line;
    }
    return out;
}

}  // namespace ron::config

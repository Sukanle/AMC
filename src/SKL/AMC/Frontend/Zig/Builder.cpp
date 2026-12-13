/*
 * Copyright 2026 Sukanle(https://github.com/Sukanle)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
import skl.amc.frontend;

import skl.amc.lang;
import skl.amc.core;

#include <utility>

#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace skl::amc::lang::zig {
namespace {

constexpr uint64_t kTypeDomain = 0X54595045;   // "TYPE"

std::string trim(std::string text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

bool starts_with(const std::string &text, const char *prefix) { return text.rfind(prefix, 0) == 0; }

bool parse_unsigned(const std::string &text, uint64_t &value) {
    std::string digits;
    for (const char c : text) {
        if (c == '_') continue;
        digits += c;
    }
    if (digits.empty() || !std::isdigit(static_cast<unsigned char>(digits.front()))) return false;
    try {
        size_t consumed = 0;
        const unsigned long long parsed = std::stoull(digits, &consumed, 0);
        if (consumed != digits.size()) return false;
        value = parsed;
        return true;
    } catch (...) {
        return false;
    }
}

struct PrimitiveSpec {
    amc::PrimitiveABIKind kind = amc::PrimitiveABIKind::AMC_NONE;
    uint32_t width = 0;
    amc::FloatFormat format = amc::FloatFormat::NONE;
    bool is_signed = false;
    std::string descriptor;
};

std::optional<PrimitiveSpec> primitive_spec(const std::string &name, const ZigTargetFacts &target) {
    PrimitiveSpec spec;
    const auto integer = [&](uint32_t width, bool is_signed) {
        spec.kind = is_signed ? amc::PrimitiveABIKind::AMC_SINT : amc::PrimitiveABIKind::AMC_UINT;
        spec.width = width;
        spec.format = amc::FloatFormat::NONE;
        spec.is_signed = is_signed;
        spec.descriptor = std::string(is_signed ? "prim:i" : "prim:u") + std::to_string(width * 8);
        return spec;
    };
    const auto floating = [&](uint32_t width, amc::FloatFormat format, const char *tag) {
        spec.kind = amc::PrimitiveABIKind::AMC_FLOAT;
        spec.width = width;
        spec.format = format;
        spec.is_signed = false;
        spec.descriptor = std::string("prim:f") + tag;
        return spec;
    };

    if (name == "bool") {
        spec.kind = amc::PrimitiveABIKind::AMC_BOOL;
        spec.width = 1;
        spec.descriptor = "prim:bool";
        return spec;
    }
    if (name == "c_char") {
        spec.kind = amc::PrimitiveABIKind::AMC_CHAR_SIGNED;
        spec.width = 1;
        spec.is_signed = true;
        spec.descriptor = "prim:char_s";
        return spec;
    }
    if (name == "c_schar") {
        spec.kind = amc::PrimitiveABIKind::AMC_SCHAR;
        spec.width = 1;
        spec.is_signed = true;
        spec.descriptor = "prim:schar";
        return spec;
    }
    if (name == "c_uchar") {
        spec.kind = amc::PrimitiveABIKind::AMC_UCHAR;
        spec.width = 1;
        spec.descriptor = "prim:uchar";
        return spec;
    }
    if (name == "c_short") return integer(2, true);
    if (name == "c_ushort") return integer(2, false);
    if (name == "c_int") return integer(4, true);
    if (name == "c_uint") return integer(4, false);
    if (name == "c_long") return integer(target.c_long_bits / 8, true);
    if (name == "c_ulong") return integer(target.c_long_bits / 8, false);
    if (name == "c_longlong") return integer(8, true);
    if (name == "c_ulonglong") return integer(8, false);
    if (name == "isize") return integer(target.pointer_bits / 8, true);
    if (name == "usize") return integer(target.pointer_bits / 8, false);
    if (name == "f16") return floating(2, amc::FloatFormat::IEEE16, "ieee16");
    if (name == "f32" || name == "c_float") return floating(4, amc::FloatFormat::IEEE32, "ieee32");
    if (name == "f64" || name == "c_double") return floating(8, amc::FloatFormat::IEEE64, "ieee64");
    if (name == "f80") return floating(16, amc::FloatFormat::X87_80, "x87_80");
    if (name == "f128") return floating(16, amc::FloatFormat::IEEE128, "ieee128");

    if (name.size() >= 2 && (name[0] == 'i' || name[0] == 'u')) {
        uint64_t bits = 0;
        if (!parse_unsigned(name.substr(1), bits)) return std::nullopt;
        if (bits != 8 && bits != 16 && bits != 32 && bits != 64 && bits != 128) return std::nullopt;
        return integer(static_cast<uint32_t>(bits / 8), name[0] == 'i');
    }
    return std::nullopt;
}

class ModuleBuilder {
public:
    ModuleBuilder(const SourceModule &source, const ZigLayoutResult &layout, const ZigTargetFacts &target,
        ZigBuildResult &result, const std::vector<ZigExposedFunction> &exposed)
        : source(source)
        , layout(layout)
        , target(target)
        , result(result)
        , exposed(exposed) {
        for (const auto &declaration : source.declarations)
            if (declaration.kind != DeclarationKind::EXTERN_FN && declaration.kind != DeclarationKind::EXPORT_FN)
                declarations.emplace(declaration.name, &declaration);
    }

    void run() {
        if (target.pointer_bits != 64) {
            error({}, "AMC supports 64-bit Zig targets only");
            return;
        }
        if (target.c_long_bits != 32 && target.c_long_bits != 64) {
            error({}, "Zig target c_long width must be 32 or 64 bits");
            return;
        }
        result.module.package_name = package_name;
        result.module.package_version = package_version;
        result.module.arch = target.arch;
        result.module.os = target.os;
        result.module.target_abi = target.target_abi;
        result.module.pointer_bits = target.pointer_bits;
        result.module.endianness = target.little_endian ? 1 : 2;

        for (const auto &declaration : source.declarations) {
            switch (declaration.kind) {
                case DeclarationKind::EXTERN_STRUCT:
                case DeclarationKind::PACKED_STRUCT:
                case DeclarationKind::UNION:
                case DeclarationKind::ENUM:
                case DeclarationKind::ALIAS:
                case DeclarationKind::OPAQUE: resolve_named(declaration.name, declaration.location, true, false); break;
                case DeclarationKind::EXTERN_FN:
                case DeclarationKind::EXPORT_FN: break;
            }
        }
        for (const auto &declaration : source.declarations) {
            if (declaration.kind != DeclarationKind::EXTERN_FN && declaration.kind != DeclarationKind::EXPORT_FN)
                continue;
            add_function(declaration);
        }
        for (const auto &declaration : exposed)
            add_exposed_function(declaration);
        if (result.ok()) amc::recompute_layout_hashes(result.module);
    }

private:
    const SourceModule &source;
    const ZigLayoutResult &layout;
    const ZigTargetFacts &target;
    ZigBuildResult &result;
    const std::vector<ZigExposedFunction> &exposed;
    std::map<std::string, const Declaration *> declarations;
    std::map<std::string, int> named_index;
    std::map<std::string, int> spelling_index;
    std::map<std::string, int> primitive_index;
    std::set<std::string> resolving;
    std::string package_name = "zig";
    std::string package_version = "1.0";

    void error(const SourceLocation &location, std::string message) {
        result.errors.push_back(ParseError{std::move(message), location});
    }

    int find_type(amc::Hash128 id) const {
        for (size_t i = 0; i < result.module.types.size(); ++i)
            if (result.module.types[i].id == id) return static_cast<int>(i);
        return -1;
    }

    int add_type(amc::Type type) {
        const int existing = find_type(type.id);
        if (existing >= 0) return existing;
        const int index = static_cast<int>(result.module.types.size());
        result.module.types.push_back(std::move(type));
        return index;
    }

    int add_primitive(const PrimitiveSpec &spec, const std::string &spelling) {
        const auto seen = primitive_index.find(spec.descriptor);
        if (seen != primitive_index.end()) return seen->second;
        amc::Type type;
        type.name = spelling;
        type.kind = amc::TypeKind::PRIMITIVE;
        type.id = amc::hash_text(spec.descriptor, kTypeDomain);
        type.size = spec.width;
        type.align = spec.width >= 16 ? 16 : (spec.width == 0 ? 1 : spec.width);
        type.primitive_abi = amc::primitive_abi(spec.width, spec.kind, spec.format, spec.is_signed);
        const int index = add_type(std::move(type));
        primitive_index.emplace(spec.descriptor, index);
        return index;
    }

    int void_type() {
        PrimitiveSpec spec;
        spec.kind = amc::PrimitiveABIKind::AMC_VOID;
        spec.width = 0;
        spec.descriptor = "prim:void";
        return add_primitive(spec, "void");
    }

    int anyopaque_type() {
        const auto seen = spelling_index.find("anyopaque");
        if (seen != spelling_index.end()) return seen->second;
        amc::Type type;
        type.name = "anyopaque";
        type.kind = amc::TypeKind::RECORD;
        type.flags = amc::type_opaque;
        amc::assign_type_identity(type);
        type.size = 1;
        type.align = 1;
        const int index = add_type(std::move(type));
        spelling_index.emplace("anyopaque", index);
        return index;
    }

    const ZigTypeLayout *layout_of(const std::string &name) const {
        const auto found = layout.types.find(name);
        return found == layout.types.end() ? nullptr : &found->second;
    }

    int resolve_pointer(const std::string &name, std::string pointee, bool is_const, const SourceLocation &location) {
        pointee = trim(pointee);
        int pointee_index = -1;
        if (pointee == "void") {
            pointee_index = void_type();
        } else if (pointee == "anyopaque") {
            pointee_index = anyopaque_type();
        } else {
            pointee_index = resolve_type(pointee, location, true, true);
            if (pointee_index < 0) return -1;
        }
        const amc::Hash128 pointee_id = result.module.types[static_cast<size_t>(pointee_index)].id;
        amc::Type type;
        // Normalize Zig pointer spellings (`*T`, `?*T`, `[*c]T`, `[*]T`) to the
        // const/mut form the existing backends understand. The TypeID is the
        // pointee identity plus constness either way.
        type.name = pointee == "anyopaque" || pointee == "void" ? (is_const ? "*const anyopaque" : "*mut anyopaque")
                                                                : (is_const ? "*const " : "*mut ") + pointee;
        type.kind = amc::TypeKind::POINTER;
        type.id = amc::pointer_type_id(pointee_id, is_const);
        type.size = target.pointer_bits / 8;
        type.align = static_cast<uint32_t>(type.size);
        const int index = add_type(std::move(type));
        bool recorded = false;
        for (const auto &pointee_ref : result.module.pointees)
            if (pointee_ref.pointer == result.module.types[static_cast<size_t>(index)].id) recorded = true;
        if (!recorded)
            result.module.pointees.push_back(
                {result.module.types[static_cast<size_t>(index)].id, pointee_id, is_const ? amc::pointee_const : 0U});
        return index;
    }

    int resolve_type(const std::string &raw, const SourceLocation &location, bool allow_opaque, bool allow_incomplete) {
        std::string text = trim(raw);
        if (text.empty()) {
            error(location, "missing type");
            return -1;
        }

        if (text[0] == '?') {
            const std::string inner = trim(text.substr(1));
            if (inner.empty() || (inner[0] != '*' && !starts_with(inner, "[*c]") && !starts_with(inner, "[*]"))) {
                error(location, "only optional pointers are part of the C ABI subset");
                return -1;
            }
            return resolve_type(inner, location, allow_opaque, allow_incomplete);
        }

        if (text[0] == '*' || starts_with(text, "[*c]") || starts_with(text, "[*]")) {
            std::string pointee;
            if (text[0] == '*')
                pointee = trim(text.substr(1));
            else if (starts_with(text, "[*c]"))
                pointee = trim(text.substr(4));
            else
                pointee = trim(text.substr(3));
            bool is_const = false;
            if (starts_with(pointee, "const ")) {
                is_const = true;
                pointee = trim(pointee.substr(6));
            } else if (starts_with(pointee, "mut ")) {
                pointee = trim(pointee.substr(4));
            }
            return resolve_pointer(text, pointee, is_const, location);
        }

        if (starts_with(text, "[]")) {
            error(location, "slices are not part of the C ABI subset");
            return -1;
        }
        if (text == "fn" || starts_with(text, "fn(") || starts_with(text, "fn ")) {
            error(location, "function types are not part of the C ABI subset");
            return -1;
        }
        if (text[0] == '!') {
            error(location, "error unions are not part of the C ABI subset");
            return -1;
        }

        if (text[0] == '[') {
            const auto close = text.find(']');
            if (close == std::string::npos) {
                error(location, "unterminated array type");
                return -1;
            }
            const std::string length_text = text.substr(1, close - 1);
            if (length_text.contains(':')) {
                error(location, "sentinel array lengths are not part of the C ABI subset");
                return -1;
            }
            uint64_t count = 0;
            if (!parse_unsigned(length_text, count)) {
                error(location, "array length must be an integer literal");
                return -1;
            }
            const int element = resolve_type(text.substr(close + 1), location, false, false);
            if (element < 0) return -1;
            const auto seen = spelling_index.find(text);
            if (seen != spelling_index.end()) return seen->second;
            amc::Type type;
            type.name = text;
            type.kind = amc::TypeKind::ARRAY;
            amc::assign_type_identity(type);
            type.element_type = result.module.types[static_cast<size_t>(element)].id;
            type.array_count = static_cast<uint32_t>(count);
            type.align = result.module.types[static_cast<size_t>(element)].align;
            const uint64_t element_size = result.module.types[static_cast<size_t>(element)].size;
            if (count != 0 && element_size != 0 && count > UINT32_MAX / element_size) {
                error(location, "array size overflows the 32-bit ABI size");
                return -1;
            }
            type.size = count == 0 ? 0 : static_cast<uint32_t>(count * element_size);
            if (count == 0) type.align = 1;
            const int index = add_type(std::move(type));
            spelling_index.emplace(text, index);
            return index;
        }

        if (text == "void") return void_type();
        if (text == "anyopaque") {
            if (!allow_opaque) {
                error(location, "`anyopaque` has no C ABI value layout");
                return -1;
            }
            return anyopaque_type();
        }
        if (auto spec = primitive_spec(text, target)) return add_primitive(*spec, text);

        return resolve_named(text, location, allow_opaque, allow_incomplete);
    }

    int resolve_named(
        const std::string &name, const SourceLocation &location, bool allow_opaque, bool allow_incomplete) {
        const auto cached = named_index.find(name);
        if (cached != named_index.end()) {
            if (resolving.count(name) && !allow_incomplete) {
                error(location, "recursive by-value type `" + name + "`");
                return -1;
            }
            return cached->second;
        }
        const auto found = declarations.find(name);
        if (found == declarations.end()) {
            error(location, "unknown Zig type `" + name + "`");
            return -1;
        }
        const Declaration &declaration = *found->second;
        if (declaration.kind == DeclarationKind::OPAQUE && !allow_opaque) {
            error(location, "opaque type `" + name + "` has no size; use a pointer");
            return -1;
        }

        amc::Type shell;
        shell.name = name;
        shell.kind = amc::TypeKind::RECORD;
        switch (declaration.kind) {
            case DeclarationKind::EXTERN_STRUCT: shell.kind = amc::TypeKind::RECORD; break;
            case DeclarationKind::ENUM:          shell.kind = amc::TypeKind::ENUM; break;
            case DeclarationKind::ALIAS:         shell.kind = amc::TypeKind::ALIAS; break;
            case DeclarationKind::OPAQUE:
                shell.flags = amc::type_opaque;
                shell.size = 1;
                shell.align = 1;
                break;
            case DeclarationKind::PACKED_STRUCT: shell.kind = amc::TypeKind::RECORD; break;
            case DeclarationKind::UNION:         shell.kind = amc::TypeKind::RECORD; break;
            case DeclarationKind::EXTERN_FN:
            case DeclarationKind::EXPORT_FN:     error(location, "`" + name + "` is a function, not a type"); return -1;
        }
        amc::assign_type_identity(shell);
        const int index = add_type(std::move(shell));
        named_index.emplace(name, index);
        if (declaration.kind == DeclarationKind::OPAQUE) return index;

        resolving.insert(name);
        int result_index = index;
        switch (declaration.kind) {
            case DeclarationKind::EXTERN_STRUCT: result_index = finish_record(declaration, index); break;
            case DeclarationKind::PACKED_STRUCT: result_index = finish_packed_record(declaration, index); break;
            case DeclarationKind::UNION:         result_index = finish_union(declaration, index); break;
            case DeclarationKind::ENUM:          result_index = finish_enum(declaration, index); break;
            case DeclarationKind::ALIAS:         result_index = finish_alias(declaration, index); break;
            default:                             break;
        }
        resolving.erase(name);
        return result_index;
    }

    int finish_record(const Declaration &declaration, int index) {
        const ZigTypeLayout *record_layout = layout_of(declaration.name);
        if (record_layout == nullptr) {
            error(declaration.location, "missing layout for record `" + declaration.name + "`");
            return -1;
        }
        if (record_layout->fields.size() != declaration.record.fields.size()) {
            error(declaration.location, "layout field count does not match record `" + declaration.name + "`");
            return -1;
        }
        std::vector<amc::Field> fields;
        fields.reserve(declaration.record.fields.size());
        for (size_t i = 0; i < declaration.record.fields.size(); ++i) {
            const auto &field = declaration.record.fields[i];
            const int field_type = resolve_type(field.type.text, field.type.location, false, false);
            if (field_type < 0) return -1;
            amc::Field emitted;
            emitted.owner_type = result.module.types[static_cast<size_t>(index)].id;
            emitted.name = field.name;
            emitted.type_id = result.module.types[static_cast<size_t>(field_type)].id;
            emitted.offset = static_cast<uint32_t>(record_layout->fields[i].offset);
            emitted.flags = 0;
            fields.push_back(std::move(emitted));
        }
        auto &record = result.module.types[static_cast<size_t>(index)];
        record.field_begin = static_cast<uint32_t>(result.module.fields.size());
        record.field_count = static_cast<uint32_t>(fields.size());
        for (auto &field : fields)
            result.module.fields.push_back(std::move(field));
        record.size = static_cast<uint32_t>(record_layout->size);
        record.align = record_layout->align == 0 ? 1 : record_layout->align;
        return index;
    }

    int packed_field_type(const std::string &raw, const SourceLocation &location) {
        const std::string text = trim(raw);
        // Arbitrary-width integers have no standalone C ABI type; the field is a
        // bit-field in a blob, so keep a stable synthetic primitive carrying the
        // width and byte size for diagnostics.
        if (text.size() >= 2 && (text[0] == 'i' || text[0] == 'u')) {
            uint64_t bits = 0;
            if (parse_unsigned(text.substr(1), bits) && bits != 0 && bits <= 65'535) {
                const bool standard = bits == 8 || bits == 16 || bits == 32 || bits == 64 || bits == 128;
                if (!standard) {
                    const auto seen = spelling_index.find(text);
                    if (seen != spelling_index.end()) return seen->second;
                    PrimitiveSpec spec;
                    spec.kind = text[0] == 'i' ? amc::PrimitiveABIKind::AMC_SINT : amc::PrimitiveABIKind::AMC_UINT;
                    spec.width = static_cast<uint32_t>((bits + 7) / 8);
                    spec.format = amc::FloatFormat::NONE;
                    spec.is_signed = text[0] == 'i';
                    spec.descriptor = "prim:" + text;
                    const int index = add_primitive(spec, text);
                    // Packed fields have no independent alignment; the backing
                    // byte size may not be a power of two (u20 -> 3 bytes).
                    result.module.types[static_cast<size_t>(index)].align = 1;
                    spelling_index.emplace(text, index);
                    return index;
                }
            }
        }
        return resolve_type(text, location, false, false);
    }

    int finish_packed_record(const Declaration &declaration, int index) {
        const ZigTypeLayout *record_layout = layout_of(declaration.name);
        if (record_layout == nullptr) {
            error(declaration.location, "missing layout for packed record `" + declaration.name + "`");
            return -1;
        }
        if (record_layout->size > UINT32_MAX) {
            error(declaration.location, "packed record size overflows the ABI size");
            return -1;
        }
        // Resolve field types before touching the record storage: adding a
        // synthetic primitive may reallocate module.types.
        bool encodable = true;
        for (const auto &field : record_layout->fields)
            if (field.bit_width > 255) encodable = false;
        const amc::Hash128 owner_id = result.module.types[static_cast<size_t>(index)].id;
        std::vector<amc::Field> fields;
        if (encodable) {
            fields.reserve(record_layout->fields.size());
            for (size_t i = 0; i < record_layout->fields.size(); ++i) {
                const auto &field = declaration.record.fields[i];
                const auto &field_layout = record_layout->fields[i];
                const int field_type = packed_field_type(field.type.text, field.type.location);
                if (field_type < 0) return -1;
                amc::Field emitted;
                emitted.owner_type = owner_id;
                emitted.name = field.name;
                emitted.type_id = result.module.types[static_cast<size_t>(field_type)].id;
                emitted.offset = static_cast<uint32_t>(field_layout.bit_offset / 8);
                emitted.flags = amc::field_bitfield
                              | ((field_layout.bit_offset % 8) << amc::field_bit_offset_shift)
                              | (field_layout.bit_width << amc::field_bit_width_shift);
                fields.push_back(std::move(emitted));
            }
        }
        auto &record = result.module.types[static_cast<size_t>(index)];
        record.size = static_cast<uint32_t>(record_layout->size);
        record.align = record_layout->align == 0 ? 1 : record_layout->align;
        record.field_begin = static_cast<uint32_t>(result.module.fields.size());
        record.field_count = static_cast<uint32_t>(fields.size());
        for (auto &field : fields)
            result.module.fields.push_back(std::move(field));
        return index;
    }

    int finish_union(const Declaration &declaration, int index) {
        if (declaration.record.packed) return finish_packed_record(declaration, index);
        const ZigTypeLayout *record_layout = layout_of(declaration.name);
        if (record_layout == nullptr) {
            error(declaration.location, "missing layout for union `" + declaration.name + "`");
            return -1;
        }
        if (record_layout->size > UINT32_MAX) {
            error(declaration.location, "union size overflows the ABI size");
            return -1;
        }
        // A C union has overlapping fields at offset 0. The ABIX field model has
        // no union flag and the backends would emit an invalid overlapping
        // struct, so keep the exact size/alignment as an opaque blob.
        auto &record = result.module.types[static_cast<size_t>(index)];
        record.size = static_cast<uint32_t>(record_layout->size);
        record.align = record_layout->align == 0 ? 1 : record_layout->align;
        record.field_begin = static_cast<uint32_t>(result.module.fields.size());
        record.field_count = 0;
        return index;
    }

    int finish_enum(const Declaration &declaration, int index) {
        const ZigTypeLayout *enum_layout = layout_of(declaration.name);
        if (enum_layout == nullptr) {
            error(declaration.location, "missing layout for enum `" + declaration.name + "`");
            return -1;
        }
        auto &type = result.module.types[static_cast<size_t>(index)];
        type.size = static_cast<uint32_t>(enum_layout->size);
        type.align = enum_layout->align == 0 ? 1 : enum_layout->align;
        return index;
    }

    int finish_alias(const Declaration &declaration, int index) {
        const ZigTypeLayout *alias_layout = layout_of(declaration.name);
        if (alias_layout == nullptr) {
            error(declaration.location, "missing layout for alias `" + declaration.name + "`");
            return -1;
        }
        const int target = resolve_type(declaration.alias.target.text, declaration.alias.target.location, false, false);
        if (target < 0) return -1;
        auto &type = result.module.types[static_cast<size_t>(index)];
        type.field_begin = static_cast<uint32_t>(result.module.fields.size());
        type.field_count = 1;
        type.size = static_cast<uint32_t>(alias_layout->size);
        type.align = alias_layout->align == 0 ? 1 : alias_layout->align;
        amc::Field field;
        field.owner_type = type.id;
        field.name = "underlying";
        field.type_id = result.module.types[static_cast<size_t>(target)].id;
        field.offset = 0;
        field.flags = 0;
        result.module.fields.push_back(std::move(field));
        return index;
    }

    void add_function(const Declaration &declaration) {
        const FunctionDecl &raw = declaration.function;
        if (!raw.callconv.empty() && raw.callconv != "c") {
            error(declaration.location,
                "function `" + declaration.name + "` uses unsupported callconv `" + raw.callconv + "`");
            return;
        }
        for (const auto &existing : result.module.functions) {
            if (existing.name == declaration.name) {
                error(declaration.location, "duplicate function `" + declaration.name + "`");
                return;
            }
        }
        amc::Function function;
        function.name = declaration.name;
        function.symbol = declaration.name;
        function.calling_convention = amc::function_cc_c;
        if (raw.return_type.text == "void" || raw.return_type.text.empty()) {
            function.return_type = result.module.types[static_cast<size_t>(void_type())].id;
        } else {
            const int result_type = resolve_type(raw.return_type.text, raw.return_type.location, false, false);
            if (result_type < 0) return;
            function.return_type = result.module.types[static_cast<size_t>(result_type)].id;
        }
        for (const auto &parameter : raw.parameters) {
            const int parameter_type = resolve_type(parameter.type.text, parameter.type.location, false, false);
            if (parameter_type < 0) return;
            function.params.push_back({parameter.name, result.module.types[static_cast<size_t>(parameter_type)].id, 0});
        }
        function.signature = amc::signature_hash(function);
        result.module.functions.push_back(std::move(function));
    }

    // `[[zig.expose]]`: record an ABI function whose source declaration the
    // parser cannot see (comptime @export, imported module, ...). This is an
    // explicit contract, never a guess: every spelling must resolve against the
    // same layout/types the source parser produced.
    void add_exposed_function(const ZigExposedFunction &raw) {
        if (raw.name.empty()) {
            error({}, "[[zig.expose]] requires a function name");
            return;
        }
        for (const auto &declaration : source.declarations) {
            if (declaration.name != raw.name) continue;
            error(declaration.location,
                "[[zig.expose]] function `" + raw.name + "` is already declared in the source; list it in `symbols`");
            return;
        }
        for (const auto &existing : result.module.functions) {
            if (existing.name == raw.name) {
                error({}, "duplicate function `" + raw.name + "`");
                return;
            }
        }
        amc::Function function;
        function.name = raw.name;
        function.symbol = raw.symbol.empty() ? raw.name : raw.symbol;
        function.calling_convention = amc::function_cc_c;
        if (raw.return_type.empty() || raw.return_type == "void") {
            function.return_type = result.module.types[static_cast<size_t>(void_type())].id;
        } else {
            const int result_type = resolve_type(raw.return_type, {}, false, false);
            if (result_type < 0) return;
            function.return_type = result.module.types[static_cast<size_t>(result_type)].id;
        }
        for (size_t i = 0; i < raw.parameter_types.size(); ++i) {
            const int parameter_type = resolve_type(raw.parameter_types[i], {}, false, false);
            if (parameter_type < 0) return;
            function.params.push_back(
                {"param" + std::to_string(i), result.module.types[static_cast<size_t>(parameter_type)].id, 0});
        }
        function.signature = amc::signature_hash(function);
        result.module.functions.push_back(std::move(function));
    }
};

}   // namespace

ZigBuildResult build_module(const SourceModule &source, const ZigLayoutResult &layout, const ZigTargetFacts &target,
    const std::string &package_name, const std::string &package_version,
    const std::vector<ZigExposedFunction> &exposed) {
    ZigBuildResult result;
    ModuleBuilder builder(source, layout, target, result, exposed);
    builder.run();
    result.module.package_name = package_name;
    result.module.package_version = package_version;
    return result;
}

}   // namespace skl::amc::lang::zig

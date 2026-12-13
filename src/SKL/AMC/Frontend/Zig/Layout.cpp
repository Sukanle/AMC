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

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace skl::amc::lang::zig {
namespace {

std::string trim(std::string text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

bool starts_with(const std::string &text, const char *prefix) { return text.rfind(prefix, 0) == 0; }

uint64_t align_up(uint64_t value, uint32_t align) {
    if (align <= 1) return value;
    const uint64_t remainder = value % align;
    return remainder == 0 ? value : value + (align - remainder);
}

bool is_power_of_two(uint32_t value) { return value != 0 && (value & (value - 1)) == 0; }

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

class LayoutEngine {
public:
    LayoutEngine(const SourceModule &module, const ZigTargetFacts &target, ZigLayoutResult &result)
        : module(module)
        , target(target)
        , result(result) {
        for (const auto &declaration : module.declarations) {
            if (declaration.kind == DeclarationKind::EXTERN_FN || declaration.kind == DeclarationKind::EXPORT_FN)
                continue;
            types.emplace(declaration.name, &declaration);
        }
    }

    void run() {
        if (target.pointer_bits != 64) {
            fail({}, "AMC supports 64-bit Zig targets only");
            return;
        }
        if (target.c_long_bits != 32 && target.c_long_bits != 64) {
            fail({}, "Zig target c_long width must be 32 or 64 bits");
            return;
        }
        for (const auto &declaration : module.declarations) {
            switch (declaration.kind) {
                case DeclarationKind::EXTERN_STRUCT:
                case DeclarationKind::PACKED_STRUCT:
                case DeclarationKind::UNION:
                case DeclarationKind::ENUM:
                case DeclarationKind::ALIAS:
                    if (auto layout = layout_declaration(declaration.name, declaration.location))
                        result.types[declaration.name] = std::move(*layout);
                    break;
                case DeclarationKind::OPAQUE:
                case DeclarationKind::EXTERN_FN:
                case DeclarationKind::EXPORT_FN: break;
            }
        }
    }

private:
    const SourceModule &module;
    const ZigTargetFacts &target;
    ZigLayoutResult &result;
    std::map<std::string, const Declaration *> types;
    std::map<std::string, ZigTypeLayout> cache;
    std::set<std::string> resolving;

    void fail(const SourceLocation &location, std::string message) {
        result.errors.push_back(ParseError{std::move(message), location});
    }

    std::optional<ZigTypeLayout> primitive(const std::string &name, const SourceLocation &location) {
        ZigTypeLayout layout;
        if (name == "bool") {
            layout.size = 1;
            layout.align = 1;
        } else if (name == "c_char" || name == "c_schar" || name == "c_uchar") {
            layout.size = 1;
            layout.align = 1;
        } else if (name == "c_short" || name == "c_ushort") {
            layout.size = 2;
            layout.align = 2;
        } else if (name == "c_int" || name == "c_uint") {
            layout.size = 4;
            layout.align = 4;
        } else if (name == "c_long" || name == "c_ulong") {
            layout.size = target.c_long_bits / 8;
            layout.align = static_cast<uint32_t>(layout.size);
        } else if (name == "c_longlong" || name == "c_ulonglong") {
            layout.size = 8;
            layout.align = 8;
        } else if (name == "isize" || name == "usize") {
            layout.size = target.pointer_bits / 8;
            layout.align = static_cast<uint32_t>(layout.size);
        } else if (name == "f16") {
            layout.size = 2;
            layout.align = 2;
        } else if (name == "f32") {
            layout.size = 4;
            layout.align = 4;
        } else if (name == "f64") {
            layout.size = 8;
            layout.align = 8;
        } else if (name == "f80" || name == "f128") {
            layout.size = 16;
            layout.align = 16;
        } else if (name.size() >= 2 && (name[0] == 'i' || name[0] == 'u')) {
            uint64_t bits = 0;
            if (!parse_unsigned(name.substr(1), bits) || bits == 0) return std::nullopt;
            if (bits != 8 && bits != 16 && bits != 32 && bits != 64 && bits != 128) {
                fail(location, "non-C integer width `" + name + "` is not an extern ABI primitive");
                return std::nullopt;
            }
            layout.size = bits / 8;
            layout.align = bits == 128 ? 16 : static_cast<uint32_t>(layout.size);
        } else {
            return std::nullopt;
        }
        return layout;
    }

    bool is_reserved_unsized(const std::string &name) {
        return name == "void"
            || name == "anyopaque"
            || name == "noreturn"
            || name == "type"
            || name == "comptime_int"
            || name == "comptime_float";
    }

    // Validate a pointer pointee without requiring a sized value: pointers to
    // opaque types are legal. Slices and error unions are not part of the v0.5
    // ABI subset.
    bool validate_pointee(const std::string &text, const SourceLocation &location) {
        const std::string spelling = trim(text);
        if (spelling.empty()) {
            fail(location, "missing pointer pointee type");
            return false;
        }
        if (starts_with(spelling, "[]")) {
            fail(location, "slices are not part of the C ABI subset");
            return false;
        }
        if (starts_with(spelling, "!")) {
            fail(location, "error unions are not part of the C ABI subset");
            return false;
        }
        if (spelling[0] == '*') return validate_pointee(spelling.substr(1), location);
        if (starts_with(spelling, "[*c]")) return validate_pointee(spelling.substr(4), location);
        if (starts_with(spelling, "[*]")) return validate_pointee(spelling.substr(3), location);
        if (spelling[0] == '[') {
            const auto close = spelling.find(']');
            if (close == std::string::npos) {
                fail(location, "unterminated array type");
                return false;
            }
            return validate_pointee(spelling.substr(close + 1), location);
        }
        std::string rest = spelling;
        if (starts_with(rest, "const "))
            rest = trim(rest.substr(6));
        else if (starts_with(rest, "mut "))
            rest = trim(rest.substr(4));
        if (rest == "void" || rest == "anyopaque") return true;
        if (primitive(rest, location)) return true;
        if (!types.contains(rest)) {
            fail(location, "unknown Zig type `" + rest + "`");
            return false;
        }
        return true;
    }

    std::optional<ZigTypeLayout> layout_type(const std::string &raw, const SourceLocation &location) {
        std::string text = trim(raw);
        if (text.empty()) {
            fail(location, "missing type");
            return std::nullopt;
        }

        if (text[0] == '?') {
            const std::string inner = trim(text.substr(1));
            if (inner.empty() || (inner[0] != '*' && !starts_with(inner, "[*c]") && !starts_with(inner, "[*]"))) {
                fail(location, "only optional pointers are part of the C ABI subset");
                return std::nullopt;
            }
            return layout_type(inner, location);
        }

        if (text[0] == '*') {
            std::string pointee = trim(text.substr(1));
            if (!validate_pointee(pointee, location)) return std::nullopt;
            ZigTypeLayout layout;
            layout.size = target.pointer_bits / 8;
            layout.align = static_cast<uint32_t>(layout.size);
            return layout;
        }

        if (starts_with(text, "[*c]")) {
            std::string pointee = trim(text.substr(4));
            if (!validate_pointee(pointee, location)) return std::nullopt;
            ZigTypeLayout layout;
            layout.size = target.pointer_bits / 8;
            layout.align = static_cast<uint32_t>(layout.size);
            return layout;
        }

        if (starts_with(text, "[*]")) {
            std::string pointee = trim(text.substr(3));
            if (!validate_pointee(pointee, location)) return std::nullopt;
            ZigTypeLayout layout;
            layout.size = target.pointer_bits / 8;
            layout.align = static_cast<uint32_t>(layout.size);
            return layout;
        }

        if (starts_with(text, "[]")) {
            fail(location, "slices are not part of the C ABI subset");
            return std::nullopt;
        }

        if (text == "fn" || starts_with(text, "fn(") || starts_with(text, "fn ")) {
            fail(location, "function types are not part of the C ABI subset");
            return std::nullopt;
        }

        if (text[0] == '!') {
            fail(location, "error unions are not part of the C ABI subset");
            return std::nullopt;
        }

        if (text[0] == '[') {
            const auto close = text.find(']');
            if (close == std::string::npos) {
                fail(location, "unterminated array type");
                return std::nullopt;
            }
            const std::string length_text = text.substr(1, close - 1);
            if (length_text.contains(':')) {
                fail(location, "sentinel array lengths are not part of the C ABI subset");
                return std::nullopt;
            }
            uint64_t count = 0;
            if (!parse_unsigned(length_text, count)) {
                fail(location, "array length must be an integer literal");
                return std::nullopt;
            }
            auto element = layout_type(text.substr(close + 1), location);
            if (!element) return std::nullopt;
            ZigTypeLayout layout;
            if (count == 0) {
                layout.size = 0;
                layout.align = 1;
            } else {
                if (element->size != 0 && count > UINT64_MAX / element->size) {
                    fail(location, "array size overflows 64 bits");
                    return std::nullopt;
                }
                layout.size = count * element->size;
                layout.align = element->align;
            }
            return layout;
        }

        if (is_reserved_unsized(text)) {
            fail(location, "`" + text + "` has no C ABI value layout");
            return std::nullopt;
        }

        if (auto layout = primitive(text, location)) return layout;

        // A type spelling with a call is a generic instantiation the source
        // frontend cannot verify. Function types were handled above.
        if (text.find('(') != std::string::npos) {
            fail(location,
                "generic instantiation `" + text + "` is not part of the C ABI subset; "
                "declare a concrete type alias or use [[zig.expose]]");
            return std::nullopt;
        }

        if (!types.contains(text)) {
            const auto skipped = module.non_abi_types.find(text);
            if (skipped != module.non_abi_types.end()) {
                fail(location, skipped->second.reason);
                return std::nullopt;
            }
            fail(location, "unknown Zig type `" + text + "`");
            return std::nullopt;
        }
        return layout_declaration(text, location);
    }

    std::optional<ZigTypeLayout> layout_declaration(const std::string &name, const SourceLocation &location) {
        const auto cached = cache.find(name);
        if (cached != cache.end()) return cached->second;
        const auto found = types.find(name);
        if (found == types.end()) {
            fail(location, "unknown Zig type `" + name + "`");
            return std::nullopt;
        }
        if (!resolving.insert(name).second) {
            fail(location, "recursive by-value type `" + name + "`");
            return std::nullopt;
        }
        const Declaration &declaration = *found->second;
        std::optional<ZigTypeLayout> layout;
        switch (declaration.kind) {
            case DeclarationKind::EXTERN_STRUCT:
            case DeclarationKind::PACKED_STRUCT: layout = layout_record(declaration); break;
            case DeclarationKind::UNION:         layout = layout_union(declaration); break;
            case DeclarationKind::ENUM:          layout = layout_enum(declaration); break;
            case DeclarationKind::ALIAS:         layout = layout_alias(declaration); break;
            case DeclarationKind::OPAQUE:
                fail(location, "opaque type `" + name + "` has no size; use a pointer");
                break;
            case DeclarationKind::EXTERN_FN:
            case DeclarationKind::EXPORT_FN: fail(location, "`" + name + "` is a function, not a type"); break;
        }
        resolving.erase(name);
        if (layout) cache.emplace(name, *layout);
        return layout;
    }

    bool packed_layout(uint64_t bits, uint64_t &size, uint32_t &align) {
        if (bits == 0) {
            size = 0;
            align = 1;
            return true;
        }
        if (bits <= 128) {
            uint64_t bytes = (bits + 7) / 8;
            uint64_t rounded = 1;
            while (rounded < bytes)
                rounded <<= 1;
            size = rounded;
            align = static_cast<uint32_t>(rounded);
            return true;
        }
        const uint64_t blocks = (bits + 127) / 128;
        if (blocks > UINT32_MAX / 16) return false;
        size = blocks * 16;
        align = 16;
        return true;
    }

    std::optional<uint32_t> bit_size_of(const std::string &raw, const SourceLocation &location) {
        const std::string text = trim(raw);
        if (text.empty()) {
            fail(location, "missing packed field type");
            return std::nullopt;
        }
        if (text == "bool") return 1;
        if (text.size() >= 2 && (text[0] == 'i' || text[0] == 'u')) {
            uint64_t bits = 0;
            if (parse_unsigned(text.substr(1), bits) && bits != 0 && bits <= 65'535) return static_cast<uint32_t>(bits);
        }
        if (text == "usize" || text == "isize") return target.pointer_bits;
        if (text == "c_char" || text == "c_schar" || text == "c_uchar") return 8;
        if (text == "c_short" || text == "c_ushort") return 16;
        if (text == "c_int" || text == "c_uint") return 32;
        if (text == "c_long" || text == "c_ulong") return target.c_long_bits;
        if (text == "c_longlong" || text == "c_ulonglong") return 64;
        if (starts_with(text, "f") || text == "void" || text == "anyopaque" || text == "noreturn") {
            fail(location, "`" + text + "` has no packed bit layout");
            return std::nullopt;
        }
        if (text[0] == '*' || text[0] == '?' || text[0] == '[' || text[0] == '!') {
            fail(location, "pointers, optionals, arrays and error unions are not packed fields");
            return std::nullopt;
        }
        const auto found = types.find(text);
        if (found == types.end()) {
            const auto skipped = module.non_abi_types.find(text);
            if (skipped != module.non_abi_types.end()) {
                fail(location, skipped->second.reason);
                return std::nullopt;
            }
            fail(location, "unknown Zig type `" + text + "`");
            return std::nullopt;
        }
        const Declaration &declaration = *found->second;
        if (declaration.kind == DeclarationKind::ENUM) {
            auto layout = layout_enum(declaration);
            if (!layout) return std::nullopt;
            return static_cast<uint32_t>(layout->size * 8);
        }
        if (declaration.kind == DeclarationKind::PACKED_STRUCT || declaration.kind == DeclarationKind::UNION) {
            auto layout = layout_declaration(text, location);
            if (!layout) return std::nullopt;
            if (!layout->packed) {
                fail(location, "only packed types can be packed fields");
                return std::nullopt;
            }
            return layout->bit_size;
        }
        if (declaration.kind == DeclarationKind::ALIAS) {
            return bit_size_of(declaration.alias.target.text, declaration.alias.target.location);
        }
        fail(location, "type `" + text + "` has no packed bit layout");
        return std::nullopt;
    }

    std::optional<ZigTypeLayout> layout_packed_record(const Declaration &declaration) {
        ZigTypeLayout layout;
        layout.packed = true;
        layout.is_union = declaration.record.is_union;
        uint64_t bit_offset = 0;
        std::optional<uint32_t> union_width;
        for (const auto &field : declaration.record.fields) {
            if (field.align != 0) {
                fail(field.location, "packed fields cannot override alignment");
                return std::nullopt;
            }
            auto width = bit_size_of(field.type.text, field.type.location);
            if (!width) return std::nullopt;
            if (layout.is_union) {
                if (!union_width) union_width = *width;
                if (*union_width != *width) {
                    fail(field.location, "all packed union fields must have the same bit width");
                    return std::nullopt;
                }
            }
            ZigFieldLayout emitted;
            emitted.name = field.name;
            emitted.location = field.location;
            emitted.bit_width = *width;
            emitted.bit_offset = layout.is_union ? 0 : static_cast<uint32_t>(bit_offset);
            emitted.offset = emitted.bit_offset / 8;
            emitted.size = (*width + 7) / 8;
            emitted.align = 1;
            layout.fields.push_back(std::move(emitted));
            if (!layout.is_union) {
                bit_offset += *width;
                if (bit_offset > UINT32_MAX) {
                    fail(field.location, "packed struct bit size overflows 32 bits");
                    return std::nullopt;
                }
            }
        }
        layout.bit_size = layout.is_union ? (union_width ? *union_width : 0) : static_cast<uint32_t>(bit_offset);
        if (!packed_layout(layout.bit_size, layout.size, layout.align)) {
            fail(declaration.location, "packed layout size overflows 32 bits");
            return std::nullopt;
        }
        return layout;
    }

    std::optional<ZigTypeLayout> layout_c_union(const Declaration &declaration) {
        ZigTypeLayout layout;
        layout.is_union = true;
        uint64_t size = 0;
        uint32_t align = 1;
        for (const auto &field : declaration.record.fields) {
            auto field_layout = layout_type(field.type.text, field.type.location);
            if (!field_layout) return std::nullopt;
            ZigFieldLayout emitted;
            emitted.name = field.name;
            emitted.location = field.location;
            emitted.offset = 0;
            emitted.size = field_layout->size;
            emitted.align = field_layout->align == 0 ? 1 : field_layout->align;
            layout.fields.push_back(std::move(emitted));
            size = std::max(size, field_layout->size);
            align = std::max(align, field_layout->align == 0 ? 1 : field_layout->align);
        }
        layout.align = align;
        layout.size = align_up(size, align);
        layout.bit_size = static_cast<uint32_t>(layout.size * 8);
        return layout;
    }

    std::optional<ZigTypeLayout> layout_union(const Declaration &declaration) {
        if (declaration.record.packed) return layout_packed_record(declaration);
        if (declaration.record.is_extern) return layout_c_union(declaration);
        fail(declaration.location, "tagged unions are not part of the C ABI subset; use extern union");
        return std::nullopt;
    }

    std::optional<ZigTypeLayout> layout_record(const Declaration &declaration) {
        if (declaration.kind == DeclarationKind::PACKED_STRUCT) return layout_packed_record(declaration);
        ZigTypeLayout layout;
        if (declaration.record.fields.empty()) {
            layout.size = 0;
            layout.align = 1;
            return layout;
        }
        uint64_t offset = 0;
        uint32_t struct_align = 1;
        for (const auto &field : declaration.record.fields) {
            auto field_layout = layout_type(field.type.text, field.type.location);
            if (!field_layout) return std::nullopt;
            uint32_t field_align = field_layout->align == 0 ? 1 : field_layout->align;
            if (field.align != 0) {
                if (!is_power_of_two(field.align)) {
                    fail(field.location, "field alignment must be a power of two");
                    return std::nullopt;
                }
                if (field.align < field_align) {
                    fail(field.location, "field alignment cannot be lower than the natural alignment");
                    return std::nullopt;
                }
                field_align = field.align;
            }
            offset = align_up(offset, field_align);
            ZigFieldLayout emitted;
            emitted.name = field.name;
            emitted.offset = offset;
            emitted.size = field_layout->size;
            emitted.align = field_align;
            emitted.bit_offset = static_cast<uint32_t>(offset * 8);
            emitted.bit_width = static_cast<uint32_t>(field_layout->size * 8);
            emitted.location = field.location;
            layout.fields.push_back(std::move(emitted));
            if (field_layout->size > UINT64_MAX - offset) {
                fail(field.location, "record size overflows 64 bits");
                return std::nullopt;
            }
            offset += field_layout->size;
            struct_align = std::max(struct_align, field_align);
        }
        layout.align = struct_align;
        layout.size = align_up(offset, struct_align);
        layout.bit_size = static_cast<uint32_t>(layout.size * 8);
        return layout;
    }

    std::optional<ZigTypeLayout> layout_enum(const Declaration &declaration) {
        if (declaration.enumeration.underlying.empty()) {
            fail(declaration.location,
                "enum `" + declaration.name + "` needs an explicit integer tag type for the C ABI");
            return std::nullopt;
        }
        auto underlying = primitive(trim(declaration.enumeration.underlying), declaration.location);
        if (!underlying) {
            fail(declaration.location, "enum tag type is not an integer primitive");
            return std::nullopt;
        }
        return underlying;
    }

    std::optional<ZigTypeLayout> layout_alias(const Declaration &declaration) {
        return layout_type(declaration.alias.target.text, declaration.alias.target.location);
    }
};

}   // namespace

ZigLayoutResult compute_layout(const SourceModule &module, const ZigTargetFacts &target) {
    ZigLayoutResult result;
    LayoutEngine engine(module, target, result);
    engine.run();
    return result;
}

}   // namespace skl::amc::lang::zig

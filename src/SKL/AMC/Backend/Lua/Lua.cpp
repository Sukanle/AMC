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
#include "SKL/AMC/Backend/Lua/Lua.h"
#include "SKL/AMC/Core/Generated.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>

namespace skl::amc {
namespace {

std::string hash_literal(Hash128 value) { return fmt::format("0X{:016x}{:016x}", value.hi, value.lo); }

std::string package_namespace(const std::string &package) {
    const std::string source = package.empty() ? std::string("abix_module") : package;
    std::string name;
    name.reserve(source.size());
    for (const char c : source)
        name += (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_';
    if (name.empty()) name = "abix_module";
    if (!(std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_')) name = "p_" + name;
    return name;
}

std::string cpp_string(const std::string &value) {
    std::string result = "\"";
    for (const char c : value) {
        if (c == '\\' || c == '"') result += '\\';
        if (c == '\n')
            result += "\\n";
        else if (c == '\r')
            result += "\\r";
        else if (c == '\t')
            result += "\\t";
        else
            result += c;
    }
    return result + '"';
}

const Type *find_abi_type(const ABIModule &module, Hash128 id) {
    for (const auto &type : module.types)
        if (type.id == id) return &type;
    return nullptr;
}

const Type *find_abi_type(const ABIModule &module, const std::string &name) {
    for (const auto &type : module.types)
        if (type.name == name) return &type;
    return nullptr;
}

enum class EmittedFieldKind : uint32_t {
    INTEGER_SIGNED,
    INTEGER_UNSIGNED,
    FLOATING,
    BOOLEAN,
    POINTER,
    RECORD,
    ARRAY,
    OPAQUE,
    UNKNOWN,
};

EmittedFieldKind field_kind(const Type &type) {
    if (type.kind == TypeKind::POINTER) return EmittedFieldKind::POINTER;
    if (type.kind == TypeKind::ENUM)
        return (type.primitive_abi & primitive_signed_bit) != 0 ? EmittedFieldKind::INTEGER_SIGNED
                                                                : EmittedFieldKind::INTEGER_UNSIGNED;
    if (type.kind != TypeKind::PRIMITIVE) return EmittedFieldKind::UNKNOWN;

    switch (static_cast<PrimitiveABIKind>(type.primitive_abi & 0xffu)) {
        case PrimitiveABIKind::AMC_BOOL:           return EmittedFieldKind::BOOLEAN;
        case PrimitiveABIKind::AMC_FLOAT:          return EmittedFieldKind::FLOATING;
        case PrimitiveABIKind::AMC_SINT:
        case PrimitiveABIKind::AMC_SCHAR:
        case PrimitiveABIKind::AMC_CHAR_SIGNED:
        case PrimitiveABIKind::AMC_WCHAR_SIGNED:   return EmittedFieldKind::INTEGER_SIGNED;
        case PrimitiveABIKind::AMC_UINT:
        case PrimitiveABIKind::AMC_UCHAR:
        case PrimitiveABIKind::AMC_CHAR_UNSIGNED:
        case PrimitiveABIKind::AMC_CHAR8:
        case PrimitiveABIKind::AMC_CHAR16:
        case PrimitiveABIKind::AMC_CHAR32:
        case PrimitiveABIKind::AMC_WCHAR_UNSIGNED: return EmittedFieldKind::INTEGER_UNSIGNED;
        default:                                   break;
    }
    return EmittedFieldKind::UNKNOWN;
}

const char *field_kind_literal(EmittedFieldKind kind) {
    switch (kind) {
        case EmittedFieldKind::INTEGER_SIGNED:   return "skl::aue::FieldKind::INTEGER_SIGNED";
        case EmittedFieldKind::INTEGER_UNSIGNED: return "skl::aue::FieldKind::INTEGER_UNSIGNED";
        case EmittedFieldKind::FLOATING:         return "skl::aue::FieldKind::FLOATING";
        case EmittedFieldKind::BOOLEAN:          return "skl::aue::FieldKind::BOOLEAN";
        case EmittedFieldKind::POINTER:          return "skl::aue::FieldKind::POINTER";
        case EmittedFieldKind::RECORD:           return "skl::aue::FieldKind::RECORD";
        case EmittedFieldKind::ARRAY:            return "skl::aue::FieldKind::ARRAY";
        case EmittedFieldKind::OPAQUE:           return "skl::aue::FieldKind::OPAQUE";
        case EmittedFieldKind::UNKNOWN:          return "skl::aue::FieldKind::UNKNOWN";
    }
    return "skl::aue::FieldKind::UNKNOWN";
}

}   // namespace

std::string lua_function_symbol(std::string_view name) {
    std::string symbol;
    symbol.reserve(name.size());
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (c == ':' && i + 1 < name.size() && name[i + 1] == ':') {
            symbol += '_';
            ++i;
        } else if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
            symbol += c;
        } else {
            symbol += '_';
        }
    }
    if (symbol.empty() || std::isdigit(static_cast<unsigned char>(symbol[0]))) symbol = "_" + symbol;
    return symbol;
}

std::string lua_entry_name(std::string_view package, std::string_view name) {
    if (!package.empty()) {
        const std::string prefix = std::string(package) + "_";
        if (name.size() > prefix.size() && name.compare(0, prefix.size(), prefix) == 0)
            return std::string(name.substr(prefix.size()));
    }
    return std::string(name);
}

std::string generate_lua_contract(const ABIModule &module, std::string &error) {
    error.clear();
    const std::string package = module.package_name.empty() ? "abix_module" : module.package_name;

    std::string out;
    out += AMC_GENERATED_FILE_WARNING("//");
    out += "// Generated by `amc generate -l lua`: Aue (Lua) boundary contract.\n";
    out += "// package: ";
    out += package;
    out += "\n";
    out += "// abi_hash = ";
    out += hash_literal(abi_hash(module));
    out += "\n";
    out += "#pragma once\n";
    out += "#include \"Aue/Aue.h\"\n";
    out += "\n";
    out += "namespace skl::amc::generated {\n";
    out += "inline namespace ";
    out += package_namespace(package);
    out += " {\n";
    out += "\n";

    for (const auto &function : module.functions) {
        out += "extern \"C\" int ";
        out += lua_function_symbol(function.name);
        out += "(lua_State *);  // ";
        out += function.name;
        out += " signature=";
        out += hash_literal(function.signature);
        out += "\n";
    }
    out += "\n";

    const size_t count = module.functions.empty() ? 1 : module.functions.size();
    out += "inline const skl::aue::Entry lua_entries[";
    out += fmt::to_string(count);
    out += "] = {\n";
    for (const auto &function : module.functions) {
        out += "    {";
        out += cpp_string(lua_entry_name(package, function.name));
        out += ", ";
        out += fmt::to_string(static_cast<uint32_t>(function.params.size()));
        out += ", ";
        out += lua_function_symbol(function.name);
        out += "},\n";
    }
    if (module.functions.empty()) out += "    {nullptr, 0, nullptr},\n";
    out += "};\n\n";

    // Aue-2: expose record fields as descriptors so the runtime can read and
    // write native memory directly. Only records with fields are emitted; the
    // metatable is installed by register_contract_types().
    std::vector<size_t> record_types;
    for (size_t i = 0; i < module.types.size(); ++i) {
        const Type &type = module.types[i];
        if (type.kind != TypeKind::RECORD) continue;
        for (uint32_t j = 0; j < type.field_count; ++j) {
            const Field &field = module.fields[type.field_begin + j];
            if (field.owner_type == Hash128{} || field.owner_type == type.id) {
                record_types.push_back(i);
                break;
            }
        }
    }

    std::vector<uint32_t> record_index(module.types.size(), 0xFFFFFFFFu);
    for (size_t emitted = 0; emitted < record_types.size(); ++emitted)
        record_index[record_types[emitted]] = static_cast<uint32_t>(emitted);

    for (size_t emitted = 0; emitted < record_types.size(); ++emitted) {
        const Type &type = module.types[record_types[emitted]];
        std::vector<const Field *> fields;
        for (uint32_t i = 0; i < type.field_count; ++i) {
            const Field &field = module.fields[type.field_begin + i];
            if (!(field.owner_type == Hash128{}) && !(field.owner_type == type.id)) continue;
            fields.push_back(&field);
        }
        out += "inline const skl::aue::Field lua_type_";
        out += fmt::to_string(emitted);
        out += "_fields[] = {\n";
        for (const Field *field_ptr : fields) {
            const Field &field = *field_ptr;
            const Type *field_type = find_abi_type(module, field.type_id);

            EmittedFieldKind kind = EmittedFieldKind::UNKNOWN;
            uint32_t type_index = 0xFFFFFFFFu;
            uint32_t count = 0;
            uint32_t stride = 0;
            EmittedFieldKind element_kind = EmittedFieldKind::UNKNOWN;
            uint32_t element_size = 0;

            if (field_type != nullptr) {
                if (field_type->kind == TypeKind::RECORD && field_type->field_count > 0) {
                    kind = EmittedFieldKind::RECORD;
                    const auto found = find_abi_type(module, field_type->name);
                    if (found != nullptr) type_index = record_index[static_cast<size_t>(found - module.types.data())];
                } else if (field_type->kind == TypeKind::ARRAY) {
                    kind = EmittedFieldKind::ARRAY;
                    count = field_type->array_count;
                    stride = count != 0 ? field_type->size / count : 0;
                    const size_t bracket = field_type->name.find('[');
                    const std::string base =
                        bracket == std::string::npos ? std::string{} : field_type->name.substr(0, bracket);
                    const Type *element = base.empty() ? nullptr : find_abi_type(module, base);
                    if (element != nullptr) {
                        element_size = element->size;
                        if (element->kind == TypeKind::RECORD && element->field_count > 0) {
                            element_kind = EmittedFieldKind::RECORD;
                            const auto found = find_abi_type(module, element->name);
                            if (found != nullptr)
                                type_index = record_index[static_cast<size_t>(found - module.types.data())];
                        } else {
                            element_kind = field_kind(*element);
                        }
                    } else {
                        element_size = stride;
                    }
                } else {
                    kind = field_kind(*field_type);
                }
            }
            if (kind == EmittedFieldKind::UNKNOWN) kind = EmittedFieldKind::OPAQUE;

            out += "    {";
            out += cpp_string(field.name);
            out += ", ";
            out += fmt::to_string(field.offset);
            out += ", ";
            out += fmt::to_string(field_type == nullptr ? 0 : field_type->size);
            out += ", ";
            out += field_kind_literal(kind);
            out += ", ";
            out += fmt::to_string(type_index);
            out += "u, ";
            out += fmt::to_string(count);
            out += ", ";
            out += fmt::to_string(stride);
            out += ", ";
            out += field_kind_literal(element_kind);
            out += ", ";
            out += fmt::to_string(element_size);
            out += "},\n";
        }
        out += "};\n\n";
    }

    if (!record_types.empty()) {
        out += "inline const skl::aue::Type lua_types[] = {\n";
        for (size_t emitted = 0; emitted < record_types.size(); ++emitted) {
            const Type &type = module.types[record_types[emitted]];
            size_t owned_fields = 0;
            for (uint32_t i = 0; i < type.field_count; ++i) {
                const Field &field = module.fields[type.field_begin + i];
                if (field.owner_type == Hash128{} || field.owner_type == type.id) ++owned_fields;
            }
            out += "    {";
            out += cpp_string(type.name);
            out += ", ";
            out += fmt::to_string(type.size);
            out += ", ";
            out += fmt::to_string(type.align);
            out += ", lua_type_";
            out += fmt::to_string(emitted);
            out += "_fields, ";
            out += fmt::to_string(owned_fields);
            out += "},\n";
        }
        out += "};\n\n";
    }

    out += "inline const skl::aue::Contract lua_contract = {\n";
    out += "    ";
    out += cpp_string(package);
    out += ",\n";
    out += "    ";
    out += cpp_string(hash_literal(abi_hash(module)));
    out += ",\n";
    out += "    lua_entries,\n";
    out += "    ";
    out += fmt::to_string(module.functions.size());
    out += ",\n";
    if (record_types.empty()) {
        out += "    nullptr,\n";
        out += "    0,\n";
    } else {
        out += "    lua_types,\n";
        out += "    ";
        out += fmt::to_string(record_types.size());
        out += ",\n";
    }
    out += "};\n";
    out += "\n";
    out += "}  // inline namespace ";
    out += package_namespace(package);
    out += "\n";
    out += "}  // namespace skl::amc::generated\n";
    return out;
}

std::string generate_lua_conformance(const ABIModule &module, std::string &error) {
    error.clear();
    const std::string package = module.package_name.empty() ? "abix_module" : module.package_name;
    const std::string hash = hash_literal(abi_hash(module));

    std::string out;
    out += AMC_GENERATED_FILE_WARNING("--");
    out += "-- Generated by `amc generate -l lua`: Aue conformance script.\n";
    out += "-- package: ";
    out += package;
    out += "\n";
    out += "-- Compile-time metadata drives this test; run it under L0 and L1 and\n";
    out += "-- the observable output must be identical.\n";
    out += "-- abi_hash = ";
    out += hash;
    out += "\n";
    out += "local expected = {\n";
    for (const auto &function : module.functions) {
        out += "    ";
        out += cpp_string(lua_entry_name(package, function.name));
        out += ",\n";
    }
    out += "}\n";
    out += "local seen = 0\n";
    out += "for _, name in ipairs(expected) do\n";
    out += "    assert(type(counter[name]) == \"function\", \"missing binding: \" .. name)\n";
    out += "    seen = seen + 1\n";
    out += "end\n";
    out += "assert(counter._module == ";
    out += cpp_string(package);
    out += ", \"module mismatch\")\n";
    out += "assert(counter._abi_hash == ";
    out += cpp_string(hash);
    out += ", \"abi hash mismatch\")\n";
    out += "print(\"aue-conformance\", seen, counter._module)\n";
    return out;
}

// ---------------------------------------------------------------------------
// LuaJIT FFI binding (`amc generate -l lua --lua-ffi`)
// ---------------------------------------------------------------------------
//
// The Aue contract above describes a native module that is compiled against
// `lua_State` and registered by the provider. A consumer that loads an
// existing C ABI with `ffi.load` needs something else: a `ffi.cdef` text plus
// a loader. That projection is built from the artifact here so the LuaJIT view
// of the boundary cannot be hand-written into disagreement with the contract.
namespace {

// A Lua string literal. Control bytes are escaped so the module stays ASCII.
std::string lua_quote(const std::string &value) {
    std::string result = "\"";
    for (const unsigned char c : value) {
        switch (c) {
            case '\\': result += "\\\\"; break;
            case '"':  result += "\\\""; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default:
                if (c < 0x20 || c >= 0x7f)
                    result += fmt::format("\\{}", static_cast<unsigned>(c));
                else
                    result += static_cast<char>(c);
                break;
        }
    }
    return result + '"';
}

// A C identifier for an ABI name: `Foo::bar` becomes `Foo_bar`, and anything
// that is not an identifier character becomes `_`.
std::string c_identifier(const std::string &name) {
    std::string out;
    out.reserve(name.size() + 1);
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
            out += c;
        } else if (c == ':' && !out.empty() && out.back() == '_') {
            continue;   // collapse `::` into one underscore
        } else {
            out += '_';
        }
    }
    if (out.empty()) out = "_";
    if (std::isdigit(static_cast<unsigned char>(out[0]))) out = "_" + out;
    return out;
}

bool is_c_identifier(const std::string &name) {
    if (name.empty()) return false;
    if (!(std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_')) return false;
    for (const char c : name)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

// Reduces a type spelling to its bare name so a pointee can be matched against
// the module's value types (the same approach as the Rust/Zig backends).
std::string normalise_spelling(const std::string &spelling) {
    static const char * const qualifiers[] = {"const", "volatile", "struct", "class", "enum", "union"};
    std::string out;
    std::string token;
    const auto flush = [&]() {
        if (token.empty()) return;
        bool qualifier = false;
        for (const char *q : qualifiers)
            if (token == q) {
                qualifier = true;
                break;
            }
        if (!qualifier) out += token;
        token.clear();
    };
    for (const char c : spelling) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == '*' || c == '&') {
            flush();
            continue;
        }
        token += c;
    }
    flush();
    return out;
}

bool spelled_with(const std::string &spelling, const std::string &qualifier) {
    std::string token;
    for (size_t i = 0; i <= spelling.size(); ++i) {
        const char c = i < spelling.size() ? spelling[i] : ' ';
        if (std::isspace(static_cast<unsigned char>(c)) || c == '*' || c == '&') {
            if (token == qualifier) return true;
            token.clear();
        } else {
            token += c;
        }
    }
    return false;
}

// A spelling that can be pasted into `ffi.cdef` verbatim: the C-shaped subset
// of names (words, `*`, spaces) with C++ scope resolution flattened. Anything
// else (`template<...>`, `&&`, ...) is rejected so callers can fail closed.
std::string plain_c_spelling(const std::string &spelling) {
    std::string out;
    bool pending_space = false;
    for (size_t i = 0; i < spelling.size(); ++i) {
        const char c = spelling[i];
        if (std::isspace(static_cast<unsigned char>(c))) {
            pending_space = !out.empty();
            continue;
        }
        const bool word_char = std::isalnum(static_cast<unsigned char>(c)) || c == '_';
        if (!word_char && c != '*') {
            if (c == ':' && i + 1 < spelling.size() && spelling[i + 1] == ':') {
                ++i;
                out += '_';
                pending_space = false;
                continue;
            }
            return {};
        }
        if (pending_space && !out.empty()) out += ' ';
        pending_space = false;
        out += c;
    }
    return out;
}

// The C spelling of a primitive ABI kind. Widths come from the ABI record, not
// from the host running the generator, so the projection describes the
// artifact's target rather than the build machine.
std::string c_primitive_spelling(uint32_t primitive_abi) {
    const auto kind = static_cast<PrimitiveABIKind>(primitive_abi & 0xffu);
    const uint32_t width = (primitive_abi & primitive_width_mask) >> primitive_width_shift;
    const uint32_t format = (primitive_abi & primitive_format_mask) >> primitive_format_shift;
    const auto integer = [](uint32_t bits, bool is_signed) -> std::string {
        switch (bits) {
            case 1:  return is_signed ? "int8_t" : "uint8_t";
            case 2:  return is_signed ? "int16_t" : "uint16_t";
            case 4:  return is_signed ? "int32_t" : "uint32_t";
            case 8:  return is_signed ? "int64_t" : "uint64_t";
            default: return {};
        }
    };
    switch (kind) {
        case PrimitiveABIKind::AMC_VOID:           return "void";
        case PrimitiveABIKind::AMC_BOOL:           return "bool";
        case PrimitiveABIKind::AMC_CHAR_SIGNED:
        case PrimitiveABIKind::AMC_CHAR_UNSIGNED:  return "char";
        case PrimitiveABIKind::AMC_SCHAR:          return "int8_t";
        case PrimitiveABIKind::AMC_UCHAR:
        case PrimitiveABIKind::AMC_CHAR8:          return "uint8_t";
        case PrimitiveABIKind::AMC_CHAR16:         return "uint16_t";
        case PrimitiveABIKind::AMC_CHAR32:         return "uint32_t";
        case PrimitiveABIKind::AMC_WCHAR_SIGNED:   return integer(width == 0 ? 4 : width, true);
        case PrimitiveABIKind::AMC_WCHAR_UNSIGNED: return integer(width == 0 ? 4 : width, false);
        case PrimitiveABIKind::AMC_SINT:           return integer(width, true);
        case PrimitiveABIKind::AMC_UINT:           return integer(width, false);
        case PrimitiveABIKind::AMC_FLOAT:
            switch (static_cast<FloatFormat>(format)) {
                case FloatFormat::IEEE32:  return "float";
                case FloatFormat::IEEE64:  return "double";
                case FloatFormat::IEEE128:
                case FloatFormat::X87_80:  return "long double";
                default:                   return {};
            }
        default: return {};
    }
}

// Projects ABIX types onto C spellings that `ffi.cdef` accepts. Every lookup
// that cannot be spelled exactly returns an empty string; callers then keep the
// aggregate as an opaque byte blob instead of guessing a layout.
const Field *named_field(const ABIModule &module, const Type &type, const char *name);

class FfiProjector {
public:
    explicit FfiProjector(const ABIModule &module)
        : m(module) {
        names.reserve(m.types.size());
        std::unordered_map<std::string, uint32_t> used;
        for (const auto &type : m.types) {
            std::string candidate = c_identifier(type.name);
            const uint32_t count = used[candidate]++;
            if (count != 0) candidate += fmt::format("_{}", count);
            names.push_back(std::move(candidate));
        }
        for (size_t i = 0; i < m.types.size(); ++i)
            if (m.types[i].kind != TypeKind::POINTER)
                by_spelling.emplace(normalise_spelling(m.types[i].name), static_cast<int>(i));
    }

    int index_of(Hash128 id) const {
        for (size_t i = 0; i < m.types.size(); ++i)
            if (m.types[i].id == id) return static_cast<int>(i);
        return -1;
    }

    std::string decl_name(Hash128 id) const {
        const int index = index_of(id);
        return index < 0 ? std::string{} : names[static_cast<size_t>(index)];
    }

    // A spelling usable for a value of this type (field, return value).
    std::string value_spelling(Hash128 id, uint32_t depth = 0) const {
        if (depth > 8) return {};
        const int index = index_of(id);
        if (index < 0) return {};
        const Type &type = m.types[static_cast<size_t>(index)];
        switch (type.kind) {
            case TypeKind::PRIMITIVE: {
                std::string spelling = c_primitive_spelling(type.primitive_abi);
                if (!spelling.empty()) return spelling;
                return plain_c_spelling(type.name);
            }
            case TypeKind::ENUM:    return names[static_cast<size_t>(index)];
            case TypeKind::RECORD:  return names[static_cast<size_t>(index)];
            case TypeKind::ALIAS:   return alias_spelling(type, static_cast<size_t>(index), depth);
            case TypeKind::POINTER: return pointer_spelling(type);
            case TypeKind::ARRAY:   {
                const std::string element = element_spelling(type, depth);
                if (element.empty() || type.array_count == 0) return {};
                return fmt::format("{}[{}]", element, type.array_count);
            }
            case TypeKind::NAMESPACE:
            case TypeKind::FUNC:
            default:                  return {};
        }
    }

    // A parameter spelling: arrays decay to a pointer, exactly as in C.
    std::string parameter_spelling(Hash128 id) const {
        const int index = index_of(id);
        if (index < 0) return {};
        const Type &type = m.types[static_cast<size_t>(index)];
        if (type.kind != TypeKind::ARRAY) return value_spelling(id);
        const std::string element = element_spelling(type, 0);
        return element.empty() ? std::string{} : fmt::format("{} *", element);
    }

    // The integer type a C enum is declared with. Enumerators are not part of
    // the contract, so the projection keeps the underlying ABI width only.
    std::string enum_underlying(Hash128 id) const {
        const int index = index_of(id);
        if (index < 0) return {};
        const Type &type = m.types[static_cast<size_t>(index)];
        const bool is_signed = (type.primitive_abi & primitive_signed_bit) != 0;
        switch (type.size) {
            case 1:  return is_signed ? "int8_t" : "uint8_t";
            case 2:  return is_signed ? "int16_t" : "uint16_t";
            case 8:  return is_signed ? "int64_t" : "uint64_t";
            case 4:
            default: return is_signed ? "int32_t" : "uint32_t";
        }
    }

    // The concrete type an alias points at. Chains are followed so the emitted
    // `typedef` never depends on declaration order.
    std::string alias_target(const Type &type, uint32_t depth = 0) const {
        if (depth > 8) return {};
        const Field *underlying = named_field(m, type, "underlying");
        if (underlying == nullptr) return {};
        const int index = index_of(underlying->type_id);
        if (index >= 0 && m.types[static_cast<size_t>(index)].kind == TypeKind::ALIAS)
            return alias_target(m.types[static_cast<size_t>(index)], depth + 1);
        return value_spelling(underlying->type_id, depth + 1);
    }

    const ABIModule &m;
    std::vector<std::string> names;

private:
    std::string alias_spelling(const Type &type, size_t index, uint32_t depth) const {
        return alias_target(type, depth).empty() ? std::string{} : names[index];
    }

    std::string element_spelling(const Type &type, uint32_t depth) const {
        if (!(type.element_type == Hash128{})) {
            std::string spelling = value_spelling(type.element_type, depth + 1);
            if (!spelling.empty()) return spelling;
        }
        const size_t bracket = type.name.find('[');
        if (bracket == std::string::npos) return {};
        const std::string base = type.name.substr(0, bracket);
        const auto found = by_spelling.find(normalise_spelling(base));
        if (found != by_spelling.end()) {
            const Type &element = m.types[static_cast<size_t>(found->second)];
            return value_spelling(element.id, depth + 1);
        }
        // An element that is not modelled as a value type is only safe to
        // project when it is a pointer, whose width is target-independent here.
        return base.find('*') != std::string::npos ? std::string("void *") : std::string{};
    }

    std::string pointer_spelling(const Type &type) const {
        const std::string &name = type.name;
        bool is_const = false;
        std::string pointee;
        if (!name.empty() && name.back() == '*') {
            pointee = name.substr(0, name.size() - 1);
            is_const = spelled_with(pointee, "const");
        } else if (name.rfind("*const", 0) == 0) {
            is_const = true;
            pointee = name.substr(6);
        } else if (name.rfind("*mut", 0) == 0) {
            pointee = name.substr(4);
        } else if (!name.empty() && name[0] == '&') {
            is_const = name.rfind("&mut", 0) != 0;
            pointee = is_const ? name.substr(1) : name.substr(4);
        } else {
            return "void *";
        }
        const std::string qualifier = is_const ? "const " : "";
        if (pointee.find('*') != std::string::npos || pointee.find('&') != std::string::npos)
            return qualifier + "void *";
        const auto found = by_spelling.find(normalise_spelling(pointee));
        if (found != by_spelling.end()) {
            std::string base = value_spelling(m.types[static_cast<size_t>(found->second)].id);
            if (!base.empty() && base != "void") return qualifier + base + " *";
        }
        const std::string plain = plain_c_spelling(pointee);
        if (!plain.empty() && plain != "void") return qualifier + plain + " *";
        return qualifier + "void *";
    }

    std::unordered_map<std::string, int> by_spelling;
};

// Bit-fields, vptrs and by-value aggregates with an unmodelled field cannot be
// described exactly in `cdef`; keeping the byte extent is still useful because
// pointers and by-value passing stay ABI-correct.
bool needs_byte_blob(const ABIModule &module, const FfiProjector &project, const Type &type) {
    if ((type.flags & type_polymorphic) != 0) return true;
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const Field &field = module.fields[type.field_begin + i];
        if ((field.flags & field_bitfield) != 0) return true;
        if (project.value_spelling(field.type_id).empty()) return true;
    }
    return false;
}

const Field *named_field(const ABIModule &module, const Type &type, const char *name) {
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const Field &field = module.fields[type.field_begin + i];
        if (field.name == name) return &field;
    }
    return nullptr;
}

// `const uint8_t *` + `data` should read as `const uint8_t *data`, and
// `uint8_t[4]` + `bytes` should read as `uint8_t bytes[4]`.
std::string declarator(const std::string &spelling, const std::string &name) {
    const size_t bracket = spelling.find('[');
    if (bracket != std::string::npos) return spelling.substr(0, bracket) + " " + name + spelling.substr(bracket);
    if (!spelling.empty() && (spelling.back() == '*' || spelling.back() == '&')) return spelling + name;
    return spelling + " " + name;
}

}   // namespace

std::string generate_lua_ffi(const ABIModule &module, std::string &error) {
    error.clear();
    const std::string package = module.package_name.empty() ? "abix_module" : module.package_name;
    const FfiProjector project(module);

    std::string cdef;
    std::string forwards;
    std::string enumerations;
    std::string aliases;
    std::string bodies;
    std::string layout;
    std::string entries;
    std::string symbols;
    std::string views;
    std::vector<std::string> emitted_symbols;

    // 1. Forward declarations first so records may reference each other.
    std::vector<size_t> aggregates;
    for (size_t i = 0; i < module.types.size(); ++i)
        if (module.types[i].kind == TypeKind::RECORD) {
            aggregates.push_back(i);
            forwards += "typedef struct " + project.names[i] + " " + project.names[i] + ";\n";
        }

    // 2. Enumerations project to their ABI integer; the values are not part of
    // the contract, so no enumerator list is invented.
    for (const Type &type : module.types) {
        if (type.kind != TypeKind::ENUM) continue;
        const std::string underlying = project.enum_underlying(type.id);
        if (underlying.empty()) continue;
        enumerations +=
            fmt::format("typedef {} {};  // enum; underlying ABI integer\n", underlying, project.decl_name(type.id));
    }

    // 3. Aliases keep their ABI name and point at the concrete type, so a field
    // spelled with an alias never depends on declaration order.
    for (const Type &type : module.types) {
        if (type.kind != TypeKind::ALIAS) continue;
        const std::string spelling = project.alias_target(type);
        if (spelling.empty()) continue;
        aliases += fmt::format("typedef {};\n", declarator(spelling, project.decl_name(type.id)));
    }

    // 4. Aggregate definitions, in module order.
    for (const size_t index : aggregates) {
        const Type &type = module.types[index];
        const std::string &name = project.names[index];
        const bool incomplete = (type.flags & type_opaque) != 0 || type.size == 0;
        if (incomplete) {
            bodies += "// ";
            bodies += name;
            bodies += ": opaque handle; the producer owns the definition.\n\n";
            continue;
        }
        if (needs_byte_blob(module, project, type)) {
            bodies += "// ";
            bodies += name;
            bodies += ": bit-fields, a vptr or an unmodelled field; the byte extent is preserved.\n";
            bodies += fmt::format("struct {} {{\n    uint8_t _opaque[{}];\n}};\n\n", name, type.size);
            layout += fmt::format("    {{ name = {}, size = {}, fields = {{}} }},\n", lua_quote(name), type.size);
            continue;
        }
        bodies += fmt::format("struct {} {{\n", name);
        for (uint32_t i = 0; i < type.field_count; ++i) {
            const Field &field = module.fields[type.field_begin + i];
            const std::string spelling = project.value_spelling(field.type_id);
            std::string field_name;
            if ((field.flags & field_base) != 0) {
                field_name = fmt::format("__base{}", i);
            } else if (field.name.empty()) {
                field_name = fmt::format("__field{}", i);
            } else {
                field_name = c_identifier(field.name);
            }
            bodies += fmt::format("    {};\n", declarator(spelling, field_name));
        }
        bodies += "};\n\n";

        layout += fmt::format("    {{ name = {}, size = {}, fields = {{\n", lua_quote(name), type.size);
        for (uint32_t i = 0; i < type.field_count; ++i) {
            const Field &field = module.fields[type.field_begin + i];
            const std::string field_name =
                (field.flags & field_base) != 0
                    ? fmt::format("__base{}", i)
                    : (field.name.empty() ? fmt::format("__field{}", i) : c_identifier(field.name));
            layout += fmt::format("        {{ {}, {} }},\n", lua_quote(field_name), field.offset);
        }
        layout += "    } },\n";
    }

    const auto section = [&cdef](const std::string &text) {
        if (text.empty()) return;
        if (!cdef.empty()) {
            if (cdef.back() != '\n') cdef += '\n';
            if (cdef.size() < 2 || cdef[cdef.size() - 2] != '\n') cdef += '\n';
        }
        cdef += text;
    };
    section(forwards);
    section(enumerations);
    section(aliases);
    section(bodies);

    // 5. Free functions only: a member function has no C ABI entry point.
    std::string declarations;
    for (const Function &function : module.functions) {
        if (!(function.owner_type == Hash128{})) continue;
        if (function.calling_convention != function_cc_unspecified && function.calling_convention != function_cc_c) {
            declarations += "// ";
            declarations += function.name;
            declarations += ": skipped, non-C calling convention.\n";
            continue;
        }
        const std::string returns = project.value_spelling(function.return_type);
        std::string return_spelling = returns.empty() ? "void" : returns;
        std::string params;
        bool skip = false;
        for (size_t i = 0; i < function.params.size(); ++i) {
            const std::string spelling = project.parameter_spelling(function.params[i].type_id);
            if (spelling.empty()) {
                skip = true;
                break;
            }
            if (i != 0) params += ", ";
            const std::string name =
                function.params[i].name.empty() ? fmt::format("arg{}", i) : c_identifier(function.params[i].name);
            params += declarator(spelling, name);
        }
        if (skip) {
            declarations += "// ";
            declarations += function.name;
            declarations += ": skipped, a parameter type has no exact cdef spelling.\n";
            continue;
        }
        if ((function.flags & function_variadic) != 0) params += params.empty() ? "..." : ", ...";
        if (params.empty()) params = "void";

        std::string symbol = function.symbol.empty() ? function.name : function.symbol;
        if (!is_c_identifier(symbol)) symbol = c_identifier(symbol);
        declarations += fmt::format("{};\n", declarator(return_spelling, symbol + "(" + params + ")"));
        if (std::find(emitted_symbols.begin(), emitted_symbols.end(), symbol) == emitted_symbols.end())
            emitted_symbols.push_back(symbol);

        entries +=
            fmt::format("    [{}] = {},\n", lua_quote(lua_entry_name(package, function.name)), lua_quote(symbol));
    }
    section(declarations);
    for (const std::string &symbol : emitted_symbols)
        symbols += fmt::format("    {},\n", lua_quote(symbol));

    // 6. Borrowed-view helpers for the ABIX span records present in the module.
    for (const Type &type : module.types) {
        if (type.kind != TypeKind::RECORD) continue;
        if (type.name.rfind("abix_span_", 0) != 0) continue;
        if (named_field(module, type, "data") == nullptr || named_field(module, type, "len") == nullptr) continue;
        const std::string suffix = type.name.substr(std::string("abix_span_").size());
        if (suffix.empty()) continue;
        const std::string helper = "span_" + c_identifier(suffix);
        if (views.find("function M." + helper) != std::string::npos) continue;
        views += fmt::format("function M.{}(data, length)\n", helper);
        views += fmt::format("    return M.borrow({}, data, length)\nend\n\n", lua_quote(project.decl_name(type.id)));
    }

    std::string out;
    out += AMC_GENERATED_FILE_WARNING("--");
    out += "-- Generated by `amc generate -l lua --lua-ffi`: LuaJIT FFI binding.\n";
    out += "-- package: ";
    out += package;
    out += "\n";
    out += "-- abi_hash = ";
    out += hash_literal(abi_hash(module));
    out += "\n";
    out += "--\n";
    out += "-- The cdef and the layout guard below come from the artifact, so the\n";
    out += "-- LuaJIT view of the boundary cannot drift from the contract by hand.\n";
    out += "-- The guard runs when this file is loaded and fails before the first call.\n";
    out += "\n";
    out += "local ffi = require(\"ffi\")\n";
    out += "\n";
    out += "local M = {\n";
    out += "    package = ";
    out += lua_quote(package);
    out += ",\n    abi_hash = ";
    out += lua_quote(hash_literal(abi_hash(module)));
    out += ",\n}\n\n";

    out += "-- Lua-visible entry name -> C symbol.\n";
    out += "M.entries = {\n";
    out += entries;
    out += "}\n\n";

    out += "-- C symbols this artifact declares; load() requires every one of them.\n";
    out += "M.symbols = {\n";
    out += symbols;
    out += "}\n\n";

    out += "-- Record layout derived from the artifact (size, field offset).\n";
    out += "M.layout = {\n";
    out += layout;
    out += "}\n\n";

    out += "M.cdef = [==[\n";
    out += cdef;
    out += "]==]\n\n";

    out += "do\n";
    out += "    -- Redefining a struct is an error in LuaJIT, so define once per artifact.\n";
    out += "    local registry = debug.getregistry()\n";
    out += "    local key = \"__amc_lua_ffi_\" .. M.abi_hash\n";
    out += "    if not registry[key] then\n";
    out += "        ffi.cdef(M.cdef)\n";
    out += "        registry[key] = true\n";
    out += "    end\n";
    out += "end\n\n";

    out += "for _, record in ipairs(M.layout) do\n";
    out += "    local size = ffi.sizeof(record.name)\n";
    out += "    assert(size == record.size, string.format(\n";
    out += "        \"%s: FFI size of %s is %d, artifact says %d\",\n";
    out += "        M.package, record.name, size, record.size))\n";
    out += "    for _, field in ipairs(record.fields) do\n";
    out += "        local offset = ffi.offsetof(record.name, field[1])\n";
    out += "        assert(offset == field[2], string.format(\n";
    out += "            \"%s.%s: FFI offset is %d, artifact says %d\",\n";
    out += "            record.name, field[1], offset, field[2]))\n";
    out += "    end\n";
    out += "end\n\n";

    out += "-- A Lua string passed to a view is anchored for as long as the view is\n";
    out += "-- reachable; storing the pointer in a struct otherwise leaves it unrooted.\n";
    out += "local anchors = setmetatable({}, { __mode = \"k\" })\n\n";
    out += "function M.borrow(ctype, data, length)\n";
    out += "    if type(data) == \"string\" then\n";
    out += "        length = length or #data\n";
    out += "        local view = ffi.new(ctype, data, length)\n";
    out += "        anchors[view] = data\n";
    out += "        return view\n";
    out += "    end\n";
    out += "    assert(length ~= nil, M.package .. \": borrow needs a length for non-string data\")\n";
    out += "    return ffi.new(ctype, data, length)\n";
    out += "end\n\n";
    out += views;

    out += "-- Loads the library that implements this contract and checks that every\n";
    out += "-- declared symbol resolves. `path` defaults to the package name.\n";
    out += "function M.load(path)\n";
    out += "    local lib = ffi.load(path or M.package)\n";
    out += "    for _, symbol in ipairs(M.symbols) do\n";
    out += "        local ok, err = pcall(function() return lib[symbol] end)\n";
    out += "        assert(ok, string.format(\n";
    out += "            \"%s: %s is declared by the artifact but missing from the library (%s)\",\n";
    out += "            M.package, symbol, tostring(err)))\n";
    out += "    end\n";
    out += "    M.lib = lib\n";
    out += "    return lib\n";
    out += "end\n\n";
    out += "return M\n";
    return out;
}

}   // namespace skl::amc

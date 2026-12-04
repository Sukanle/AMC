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
#include "SKL/AMC/Backend/Codegen.h"
#include "SKL/AMC/Backend/Zig/Zig.h"
#include "SKL/AMC/IR/Artifact.h"
#include "SKL/AMC/IR/LoweringJson.h"
#include "SKL/AMC/Lang/Lang.h"

#include "SKL/AMC/Core/Generated.h"
#include "SKL/AMC/Artifact/Metadata.h"

#include <algorithm>
#include <cctype>
#include <stdint.h>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>

#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/raw_ostream.h>

namespace skl::amc::lang::zig {
namespace {

// Thin wrapper over `fmt::memory_buffer` so the emit helpers read like a file
// stream while the projection is built in memory.
struct Output {
    fmt::memory_buffer &buffer;
    template<typename... Args>
    void print(fmt::format_string<Args...> format, Args &&...args) {
        fmt::format_to(std::back_inserter(buffer), format, std::forward<Args>(args)...);
    }
};

bool is_zig_identifier(const std::string &s) {
    if (s.empty()) return false;
    if (!(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (const char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

bool is_zig_keyword(const std::string &s) {
    static const char * const keywords[] = {"addrspace", "align", "allowzero", "and", "anyframe", "anytype", "asm",
        "async", "await", "break", "callconv", "catch", "comptime", "const", "continue", "defer", "else", "enum",
        "errdefer", "error", "export", "extern", "fn", "for", "if", "inline", "linksection", "noalias", "noinline",
        "nosuspend", "opaque", "or", "orelse", "packed", "pub", "resume", "return", "struct", "suspend", "switch",
        "test", "threadlocal", "try", "union", "unreachable", "usingnamespace", "var", "volatile", "while"};
    for (const char *k : keywords)
        if (s == k) return true;
    return false;
}

// A legal Zig identifier, or a quoted `@"..."` form when the ABI name is not
// directly usable (namespaced names, keywords, ...).
std::string zig_ident(const std::string &name) {
    if (is_zig_identifier(name) && !is_zig_keyword(name)) return name;
    std::string out = "@\"";
    for (const char c : name) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    out += '"';
    return out;
}

std::string zig_string(const std::string &value) { return amc::backend::escape_string_literal(value); }

// `L3Session` / `demo::Widget` -> `L3Session` / `DemoWidget`. Used only for
// generated wrapper names; the ABI type name stays untouched.
std::string pascal_ident(const std::string &value) {
    std::string out;
    bool upper = true;
    for (const char raw : value) {
        const auto c = static_cast<unsigned char>(raw);
        if (std::isalnum(c)) {
            out += upper ? static_cast<char>(std::toupper(c)) : static_cast<char>(c);
            upper = false;
        } else {
            upper = true;
        }
    }
    if (out.empty()) out = "Value";
    if (std::isdigit(static_cast<unsigned char>(out.front()))) out.insert(out.begin(), '_');
    return out;
}

// Reduce a type spelling to its bare name so a pointer's pointee can be matched
// against the value types in the module (same approach as the Rust backend).
std::string normalise_type_spelling(const std::string &spelling) {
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

// C type spellings such as `struct Foo*`, `const char*` or
// `int (void *, int)*` are not stable Zig identifiers. They are projected
// inline at each use site instead of being exported as `@"..."` aliases.
bool is_c_pointer_spelling(const std::string &name) {
    return name.find('*') != std::string::npos || name.find('&') != std::string::npos
        || name.find('(') != std::string::npos || name.find(' ') != std::string::npos;
}

bool spelling_has_qualifier(const std::string &spelling, const std::string &qualifier) {
    std::string token;
    for (size_t i = 0; i <= spelling.size(); ++i) {
        const char c = i < spelling.size() ? spelling[i] : ' ';
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (token == qualifier) return true;
            token.clear();
        } else {
            token += c;
        }
    }
    return false;
}

class Projector {
public:
    explicit Projector(const amc::ABIModule &module, const amc::ir::LoweringResult *lowering)
        : m(module)
        , lowering(lowering) {
        names.reserve(m.types.size());
        std::unordered_map<std::string, uint32_t> used;
        for (const auto &type : m.types) {
            std::string candidate = type.name;
            const auto count = used[candidate]++;
            if (count != 0) candidate += fmt::format("_{}", count);
            names.push_back(std::move(candidate));
        }
        for (size_t i = 0; i < m.types.size(); ++i)
            if (m.types[i].kind != amc::TypeKind::POINTER)
                by_spelling.emplace(normalise_type_spelling(m.types[i].name), static_cast<int>(i));
    }

    int index_of(amc::Hash128 id) const {
        if (lowering != nullptr)
            for (const auto &type : lowering->types)
                if (type.abi == id && type.abi_index < m.types.size() && m.types[type.abi_index].id == id)
                    return static_cast<int>(type.abi_index);
        for (size_t i = 0; i < m.types.size(); ++i)
            if (m.types[i].id == id) return static_cast<int>(i);
        return -1;
    }

    const std::string &raw_name(amc::Hash128 id) const {
        const int index = index_of(id);
        return index < 0 ? empty : names[static_cast<size_t>(index)];
    }

    std::string decl_name(amc::Hash128 id) const { return zig_ident(raw_name(id)); }

    std::string field_type(amc::Hash128 id) const {
        const int index = index_of(id);
        if (index < 0) return "anyopaque";
        const auto &type = m.types[static_cast<size_t>(index)];
        if (type.kind == amc::TypeKind::PRIMITIVE) return primitive_zig_type(type.primitive_abi);
        if (type.kind == amc::TypeKind::POINTER) return pointer_zig_type(type);
        return decl_name(id);
    }

    std::string pointer_zig_type(const amc::Type &type) const {
        const std::string &n = type.name;
        bool is_const = false;
        std::string pointee;
        if (!n.empty() && n.back() == '*') {
            pointee = n.substr(0, n.size() - 1);
            is_const = spelling_has_qualifier(pointee, "const");
        } else if (n.rfind("*const", 0) == 0) {
            is_const = true;
            pointee = n.substr(6);
        } else if (n.rfind("*mut", 0) == 0) {
            pointee = n.substr(4);
        } else if (!n.empty() && n[0] == '&') {
            pointee = n.rfind("&mut", 0) == 0 ? n.substr(4) : n.substr(1);
            is_const = n.rfind("&mut", 0) != 0;
        } else {
            return "?*anyopaque";
        }
        if (pointee.find('*') != std::string::npos || pointee.find('&') != std::string::npos)
            return is_const ? "?*const anyopaque" : "?*anyopaque";
        const auto spelled = by_spelling.find(normalise_type_spelling(pointee));
        if (spelled != by_spelling.end()
            && (m.types[static_cast<size_t>(spelled->second)].flags & amc::type_opaque) != 0)
            return is_const ? "?*const anyopaque" : "?*anyopaque";
        const std::string base = resolve_spelling(pointee);
        // Zig 0.16 rejects `[*c]anyopaque`; opaque pointees use a nullable pointer.
        if (base.empty() || base == "void" || base == "anyopaque")
            return is_const ? "?*const anyopaque" : "?*anyopaque";
        return (is_const ? "[*c]const " : "[*c]") + base;
    }

    const amc::ir::LoweredExposedType *exposed_for(amc::Hash128 type_id) const {
        if (lowering == nullptr) return nullptr;
        for (const auto &record : lowering->exposed)
            if (record.abi == type_id && record.status == amc::ir::LoweringStatus::LOWERED) return &record;
        return nullptr;
    }

    const std::vector<amc::ir::LoweredExposedType> &exposed_types() const {
        static const std::vector<amc::ir::LoweredExposedType> empty;
        return lowering != nullptr ? lowering->exposed : empty;
    }

    const amc::Function *function_by_signature(amc::Hash128 signature) const {
        if (signature.lo == 0 && signature.hi == 0) return nullptr;
        if (lowering != nullptr)
            for (const auto &function : lowering->functions)
                if (function.abi == signature && function.abi_index < m.functions.size())
                    return &m.functions[function.abi_index];
        for (const auto &function : m.functions)
            if (function.signature == signature) return &function;
        return nullptr;
    }

    std::string function_projection(const amc::Function &function) const {
        const std::string base = zig_ident(function.name);
        size_t count = 0;
        for (const auto &candidate : m.functions)
            if (candidate.owner_type == function.owner_type && zig_ident(candidate.name) == base) ++count;
        if (count <= 1) return base;
        const amc::Hash128 identity = amc::function_identity(function);
        return base + fmt::format("_{:08x}", identity.lo);
    }

    const amc::ABIModule &m;

private:
    std::string resolve_spelling(const std::string &spelling) const {
        const auto found = by_spelling.find(normalise_type_spelling(spelling));
        if (found == by_spelling.end()) return {};
        return field_type(m.types[static_cast<size_t>(found->second)].id);
    }

    const amc::ir::LoweringResult *lowering = nullptr;
    std::vector<std::string> names;
    std::unordered_map<std::string, int> by_spelling;
    std::string empty;
};

std::string enum_underlying(uint32_t size) {
    switch (size) {
        case 1:  return "i8";
        case 2:  return "i16";
        case 8:  return "i64";
        case 16: return "i128";
        case 4:
        default: return "c_int";
    }
}

void emit_constants(Output &o, const Projector &p, const amc::Type &type, bool include_layout = true) {
    const std::string name = p.decl_name(type.id);
    o.print("pub const {}_ABIX_TYPE_ID_LO: u64 = 0x{:x};\n", p.raw_name(type.id), type.id.lo);
    o.print("pub const {}_ABIX_TYPE_ID_HI: u64 = 0x{:x};\n", p.raw_name(type.id), type.id.hi);
    if (include_layout) {
        o.print("pub const {}_ABIX_SIZE: usize = {};\n", p.raw_name(type.id), type.size);
        o.print("pub const {}_ABIX_ALIGN: usize = {};\n", p.raw_name(type.id), type.align);
    }
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const auto &field = p.m.fields[type.field_begin + i];
        if (field.name.empty()) continue;
        o.print("pub const {}_ABIX_{}_OFFSET: usize = {};\n", p.raw_name(type.id), field.name, field.offset);
    }
}

static bool needs_opaque_blob(const amc::ABIModule &module, const amc::Type &type) {
    // A polymorphic record stores a native vptr/vtable and possibly virtual
    // base offsets that are not in the field list. Bit-fields likewise have no
    // portable Zig representation. In both cases an exact byte blob is safer
    // than a struct whose size/offsets would be wrong.
    if ((type.flags & amc::type_polymorphic) != 0) return true;
    for (uint32_t i = 0; i < type.field_count; ++i)
        if ((module.fields[type.field_begin + i].flags & amc::field_bitfield) != 0) return true;
    return false;
}

bool is_string_view_name(const std::string &name) {
    return name.rfind("abix_text_", 0) == 0 || name.rfind("abix_str", 0) == 0;
}

uint32_t string_unit_width(const amc::Type &type) {
    if (type.string_encoding != amc::string_encoding_absent) {
        if (type.string_encoding == 1 || type.string_encoding == 2) return 2;
        if (type.string_encoding == 3 || type.string_encoding == 4) return 4;
        return 1;
    }
    if (type.name.find("16") != std::string::npos) return 2;
    if (type.name.find("32") != std::string::npos) return 4;
    return 1;
}

void emit_string_slice(Output &o, const Projector &p, const amc::Type &type) {
    if (!is_string_view_name(type.name) || (type.flags & amc::type_opaque) != 0) return;
    const amc::Field *data = nullptr;
    const amc::Field *len = nullptr;
    const amc::Field *encoding = nullptr;
    const amc::Field *flags = nullptr;
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const auto &field = p.m.fields[type.field_begin + i];
        if ((field.flags & amc::field_base) != 0) continue;
        if (field.name == "data")
            data = &field;
        else if (field.name == "len")
            len = &field;
        else if (field.name == "encoding")
            encoding = &field;
        else if (field.name == "flags" || field.name == "reserved")
            flags = &field;
    }
    if (data == nullptr || len == nullptr) return;
    const uint32_t width = string_unit_width(type);
    const char *unit = width == 2 ? "u16" : (width == 4 ? "u32" : "u8");
    const std::string name = p.decl_name(type.id);
    o.print("\n// Borrowed slice over the string view's code units. The encoding is\n");
    o.print("// carried by the ABI view; this helper does not transcode.\n");
    o.print("pub fn {}_slice(value: {}) []const {} {{\n", p.raw_name(type.id), name, unit);
    const uint32_t validation = p.m.validation;
    if (validation != 0 && encoding != nullptr && flags != nullptr) {
        const std::string expected =
            type.string_encoding != amc::string_encoding_absent ? std::to_string(type.string_encoding) : "0xffffffff";
        if (validation == 2) o.print("    if (@import(\"builtin\").mode == .Debug) {{\n");
        o.print("        if (value.{} > 12) @panic(\"unknown string encoding\");\n", zig_ident(encoding->name));
        o.print("        if (value.{} != {}) @panic(\"string encoding tag does not match the type\");\n",
            zig_ident(encoding->name), expected);
        o.print("        if ((value.{} & ~@as(c_uint, 1)) != 0) @panic(\"unknown string flags\");\n",
            zig_ident(flags->name));
        o.print("        if (value.{} == 0) {{\n", zig_ident(len->name));
        o.print("            if (value.{} != null or value.{} != 0) @panic(\"non-canonical empty string\");\n",
            zig_ident(data->name), zig_ident(flags->name));
        o.print("        }} else if (value.{} == null) @panic(\"null data with non-zero length\");\n",
            zig_ident(data->name));
        if (validation == 2) o.print("    }}\n");
    }
    o.print("    if (value.{} == 0) return &[_]{} {{}};\n", zig_ident(len->name), unit);
    o.print("    return value.{}[0..@intCast(value.{})];\n", zig_ident(data->name), zig_ident(len->name));
    o.print("}}\n");
}

void emit_record(Output &o, const Projector &p, const amc::Type &type) {
    if (type.field_count == 0) {
        o.print("pub const {} = extern struct {{\n", p.decl_name(type.id));
        o.print("    bytes: [{}]u8 align({}),\n", type.size == 0 ? 1 : type.size, type.align == 0 ? 1 : type.align);
        o.print("}};\n");
        emit_constants(o, p, type);
        return;
    }
    // Bit-fields have no portable Zig representation, and a polymorphic record
    // hides a native vptr/vtable. Keep the record as an exact byte blob instead
    // of emitting fields that do not describe the native object.
    if (needs_opaque_blob(p.m, type)) {
        o.print("// Opaque layout is preserved as a byte blob; field access is not projected.\n");
        o.print("pub const {} = extern struct {{\n", p.decl_name(type.id));
        o.print("    bytes: [{}]u8 align({}),\n", type.size == 0 ? 1 : type.size, type.align == 0 ? 1 : type.align);
        o.print("}};\n");
        emit_constants(o, p, type);
        return;
    }
    uint32_t natural = 1;
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const int index = p.index_of(p.m.fields[type.field_begin + i].type_id);
        if (index >= 0) natural = std::max(natural, p.m.types[static_cast<size_t>(index)].align);
    }
    o.print("pub const {} = extern struct {{\n", p.decl_name(type.id));
    uint32_t base_index = 0;
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const auto &field = p.m.fields[type.field_begin + i];
        if ((field.flags & amc::field_base) != 0) {
            o.print("    __base{}: {},\n", base_index++, p.field_type(field.type_id));
            continue;
        }
        if (field.name.empty()) continue;
        o.print("    {}: {},\n", zig_ident(field.name), p.field_type(field.type_id));
    }
    if (type.align > natural)
        o.print("}} align({});\n", type.align);
    else
        o.print("}};\n");
    emit_constants(o, p, type);
    if (type.string_encoding != amc::string_encoding_absent) {
        const char *encoding = amc::string_encoding_name(type.string_encoding);
        o.print("// {}: string encoding {} ({})\n", type.name, type.string_encoding,
            encoding != nullptr ? encoding : "unknown");
    }
    emit_string_slice(o, p, type);
}

void emit_enumeration(Output &o, const Projector &p, const amc::Type &type) {
    o.print("pub const {} = {};\n", p.decl_name(type.id), enum_underlying(type.size));
}

void emit_alias(Output &o, const Projector &p, const amc::Type &type) {
    std::string underlying = "anyopaque";
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const auto &field = p.m.fields[type.field_begin + i];
        if (field.name == "underlying") {
            underlying = p.field_type(field.type_id);
            break;
        }
    }
    o.print("pub const {} = {};\n", p.decl_name(type.id), underlying);
}

void emit_opaque(Output &o, const Projector &p, const amc::Type &type) {
    o.print("pub const {} = extern struct {{\n", p.decl_name(type.id));
    o.print("    bytes: [{}]u8 align({}),\n", type.size, type.align == 0 ? 1 : type.align);
    o.print("}};\n");
    emit_constants(o, p, type);
}

void emit_opaque_handle(Output &o, const Projector &p, const amc::Type &type) {
    // A forward declaration / exposed handle has no known size or alignment.
    // `opaque {}` keeps pointers usable while making construction and size
    // queries impossible.
    o.print("pub const {} = opaque {{}};\n", p.decl_name(type.id));
    emit_constants(o, p, type, false);
}

void emit_type(Output &o, const Projector &p, const amc::Type &type) {
    switch (type.kind) {
        case amc::TypeKind::RECORD:
            if ((type.flags & amc::type_opaque) != 0)
                emit_opaque_handle(o, p, type);
            else
                emit_record(o, p, type);
            break;
        case amc::TypeKind::ENUM:  emit_enumeration(o, p, type); break;
        case amc::TypeKind::ALIAS: emit_alias(o, p, type); break;
        case amc::TypeKind::POINTER:
            // Skip C spelling aliases (`void*`, `int (void *, int)*`, ...).
            // The pointer is still projected inline wherever it is used.
            if (!is_c_pointer_spelling(type.name))
                o.print("pub const {} = {};\n", p.decl_name(type.id), p.pointer_zig_type(type));
            break;
        case amc::TypeKind::ARRAY:     emit_opaque(o, p, type); break;
        case amc::TypeKind::NAMESPACE: break;
        case amc::TypeKind::PRIMITIVE: break;
        case amc::TypeKind::FUNC:      break;
    }
}

void emit_functions(Output &o, const Projector &p) {
    std::vector<const amc::Function *> free_functions;
    for (const auto &function : p.m.functions)
        if (function.owner_type.lo == 0 && function.owner_type.hi == 0) free_functions.push_back(&function);
    if (free_functions.empty()) return;
    o.print("\n// Free functions declared with the C calling convention.\n");
    for (const auto *function : free_functions) {
        std::string params;
        for (size_t i = 0; i < function->params.size(); ++i) {
            if (i != 0) params += ", ";
            const auto &parameter = function->params[i];
            std::string parameter_name = parameter.name.empty() ? fmt::format("arg{}", i) : zig_ident(parameter.name);
            params += fmt::format("{}: {}", parameter_name, p.field_type(parameter.type_id));
        }
        const int return_index = p.index_of(function->return_type);
        const bool returns_void = return_index >= 0
                               && p.m.types[static_cast<size_t>(return_index)].kind == amc::TypeKind::PRIMITIVE
                               && (p.m.types[static_cast<size_t>(return_index)].primitive_abi & 0xffu)
                                      == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
        const std::string projection = p.function_projection(*function);
        const std::string link_symbol = function->symbol.empty() ? function->name : function->symbol;
        const std::string extern_name = zig_ident(link_symbol);
        const bool separate_symbol = !link_symbol.empty() && extern_name != projection;
        const std::string declaration = separate_symbol ? extern_name : projection;
        if (returns_void)
            o.print("{}extern fn {}({}) callconv(.c) void;\n", separate_symbol ? "" : "pub ", declaration, params);
        else
            o.print("{}extern fn {}({}) callconv(.c) {};\n", separate_symbol ? "" : "pub ", declaration, params,
                p.field_type(function->return_type));
        if (separate_symbol) o.print("pub const {} = {};\n", projection, declaration);
    }
}

void emit_exposed_handles(Output &o, const Projector &p) {
    const auto &records = p.exposed_types();
    if (records.empty()) return;
    o.print("\n// Exposed-handle wrappers: create/destroy and typed method thunks.\n");
    for (const auto &record : records) {
        if (record.status != amc::ir::LoweringStatus::LOWERED) continue;
        const amc::Function *create = p.function_by_signature(record.create);
        const amc::Function *destroy = p.function_by_signature(record.destroy);
        const std::string handle = p.decl_name(record.abi) + "Handle";
        std::string self_type = "?*anyopaque";
        if (create != nullptr)
            self_type = p.field_type(create->return_type);
        else if (destroy != nullptr && !destroy->params.empty())
            self_type = p.field_type(destroy->params[0].type_id);
        else
            for (const auto &method : record.methods) {
                const amc::Function *function = p.function_by_signature(method.abi);
                if (function != nullptr && !function->params.empty()) {
                    self_type = p.field_type(function->params[0].type_id);
                    break;
                }
            }
        o.print("pub const {} = struct {{\n", handle);
        o.print("    ptr: {},\n", self_type);

        if (create != nullptr) {
            std::string params, args;
            for (size_t i = 0; i < create->params.size(); ++i) {
                const auto &parameter = create->params[i];
                const std::string name = parameter.name.empty() ? fmt::format("arg{}", i) : zig_ident(parameter.name);
                params += fmt::format("{}{}: {}", i == 0 ? "" : ", ", name, p.field_type(parameter.type_id));
                args += fmt::format("{}{}", i == 0 ? "" : ", ", name);
            }
            o.print("    pub fn create({}) ?{} {{\n", params, handle);
            o.print("        const raw = {}({});\n", p.function_projection(*create), args);
            o.print("        if (raw == null) return null;\n");
            o.print("        return .{{ .ptr = raw }};\n");
            o.print("    }}\n");
        }
        if (destroy != nullptr) {
            o.print("    pub fn deinit(self: *{}) void {{\n", handle);
            o.print("        if (self.ptr != null) {{\n");
            o.print("            {}(self.ptr);\n", p.function_projection(*destroy));
            o.print("            self.ptr = null;\n");
            o.print("        }}\n");
            o.print("    }}\n");
        }
        for (const auto &method : record.methods) {
            const amc::Function *function = p.function_by_signature(method.abi);
            if (function == nullptr || function->params.empty()) continue;
            std::string name = zig_ident(method.name);
            if (name == "create" || name == "deinit") continue;
            size_t same_name = 0;
            for (const auto &candidate : record.methods)
                if (candidate.name == method.name) ++same_name;
            if (same_name > 1) {
                const amc::Hash128 identity = amc::function_identity(*function);
                name += fmt::format("_{:08x}", identity.lo);
            }
            std::string params, args;
            for (size_t i = 1; i < function->params.size(); ++i) {
                const auto &parameter = function->params[i];
                const std::string parameter_name =
                    parameter.name.empty() ? fmt::format("arg{}", i - 1) : zig_ident(parameter.name);
                params += fmt::format(", {}: {}", parameter_name, p.field_type(parameter.type_id));
                args += fmt::format(", {}", parameter_name);
            }
            const int return_index = p.index_of(function->return_type);
            const bool returns_void = return_index >= 0
                                   && p.m.types[static_cast<size_t>(return_index)].kind == amc::TypeKind::PRIMITIVE
                                   && (p.m.types[static_cast<size_t>(return_index)].primitive_abi & 0xffu)
                                          == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
            if (returns_void)
                o.print("    pub fn {}(self: *{}{}) void {{ {}(self.ptr{}); }}\n", name, handle, params,
                    p.function_projection(*function), args);
            else
                o.print("    pub fn {}(self: *{}{}) {} {{ return {}(self.ptr{}); }}\n", name, handle, params,
                    p.field_type(function->return_type), p.function_projection(*function), args);
        }
        o.print("}};\n");
    }
}

void emit_owned_handles(Output &o, const Projector &p) {
    if (p.m.owned.empty()) return;
    o.print("\n// Owned-handle RAII: create through the declared factory and destroy\n");
    o.print("// through the declared release entry. Treat the wrapper as move-only.\n");
    for (const auto &record : p.m.owned) {
        const int index = p.index_of(record.type_id);
        if (index < 0) continue;
        const amc::Type &type = p.m.types[static_cast<size_t>(index)];
        if (type.kind != amc::TypeKind::RECORD) continue;
        const amc::Function *destroy = p.function_by_signature(record.destroy);
        if (destroy == nullptr || destroy->params.empty()) continue;
        const amc::Function *create = p.function_by_signature(record.create);
        const std::string type_name = p.decl_name(record.type_id);
        const std::string wrapper = "OwnerOf" + pascal_ident(p.raw_name(record.type_id));
        const std::string self_type = "?*" + type_name;

        o.print("pub const {} = struct {{\n", wrapper);
        o.print("    ptr: {},\n", self_type);
        o.print("    pub fn from_raw(ptr: {}) ?{} {{\n", self_type, wrapper);
        o.print("        if (ptr == null) return null;\n");
        o.print("        return .{{ .ptr = ptr }};\n");
        o.print("    }}\n");

        if (create != nullptr) {
            std::string params, args;
            for (size_t i = 0; i < create->params.size(); ++i) {
                const auto &parameter = create->params[i];
                const std::string name = parameter.name.empty() ? fmt::format("arg{}", i) : zig_ident(parameter.name);
                if (i != 0) {
                    params += ", ";
                    args += ", ";
                }
                params += fmt::format("{}: {}", name, p.field_type(parameter.type_id));
                args += name;
            }
            const std::string create_return = p.field_type(create->return_type);
            o.print("    pub fn create({}) ?{} {{\n", params, wrapper);
            o.print("        const raw = {}({});\n", p.function_projection(*create), args);
            if (create_return == self_type)
                o.print("        return from_raw(raw);\n");
            else if (!create_return.empty() && create_return.front() == '?')
                o.print("        return from_raw(if (raw) |__raw| @ptrCast(__raw) else null);\n");
            else
                o.print("        return from_raw(@ptrCast(raw));\n");
            o.print("    }}\n");
        }

        const int destroy_return = p.index_of(destroy->return_type);
        const bool destroy_void = destroy_return >= 0
                               && p.m.types[static_cast<size_t>(destroy_return)].kind == amc::TypeKind::PRIMITIVE
                               && (p.m.types[static_cast<size_t>(destroy_return)].primitive_abi & 0xffu)
                                      == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
        o.print("    pub fn destroy(self: *{}) void {{\n", wrapper);
        o.print("        if (self.ptr) |ptr| {{\n");
        if (destroy_void)
            o.print("            {}(ptr);\n", p.function_projection(*destroy));
        else
            o.print("            _ = {}(ptr);\n", p.function_projection(*destroy));
        o.print("            self.ptr = null;\n");
        o.print("        }}\n    }}\n");
        o.print("    pub fn deinit(self: *{}) void {{ self.destroy(); }}\n", wrapper);
        o.print("    pub fn as_ptr(self: *const {}) {} {{ return self.ptr; }}\n", wrapper, self_type);
        o.print("}};\n");
    }
}

void emit_capability_contracts(Output &o, const Projector &p) {
    if (p.m.interfaces.empty()) return;
    o.print("\n// Interface capability contracts: identity, version, slots and signatures.\n");
    o.print(
        "pub const CapabilityMethod = struct {{\n    name: []const u8,\n    slot: u32,\n"
        "    signature_lo: u64,\n    signature_hi: u64,\n}};\n");
    o.print(
        "pub const CapabilityContract = struct {{\n    name: []const u8,\n    id_lo: u64,\n    id_hi: u64,\n"
        "    version: u32,\n    methods: []const CapabilityMethod,\n}};\n");
    std::vector<std::string> names;
    for (const auto &record : p.m.interfaces) {
        std::vector<const amc::InterfaceMethod *> by_slot;
        for (uint32_t i = 0; i < record.method_count; ++i) {
            const auto &method = p.m.interface_methods[record.method_begin + i];
            if (method.slot >= by_slot.size()) by_slot.resize(method.slot + 1, nullptr);
            by_slot[method.slot] = &method;
        }
        const std::string constant = zig_ident(record.name) + "_CONTRACT";
        names.push_back(constant);
        o.print("pub const {} = CapabilityContract{{\n", constant);
        o.print("    .name = \"{}\",\n    .id_lo = 0x{:x},\n    .id_hi = 0x{:x},\n    .version = {},\n", record.name,
            record.id.lo, record.id.hi, record.version);
        o.print("    .methods = &[_]CapabilityMethod{{\n");
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            o.print("        .{{ .name = \"{}\", .slot = {}, .signature_lo = 0x{:x}, .signature_hi = 0x{:x} }},\n",
                method->name, method->slot, method->signature.lo, method->signature.hi);
        }
        o.print("    }},\n}};\n");
    }
    o.print("pub const CAPABILITIES = [_]CapabilityContract{{\n");
    for (const auto &name : names)
        o.print("    {},\n", name);
    o.print("}};\n");
}

void emit_interface_proxies(Output &o, const Projector &p) {
    if (p.m.interfaces.empty()) return;
    o.print("\n// Interface proxies: bind-time version/slot/signature validation.\n");
    o.print(
        "pub const InterfaceMethodEntry = extern struct {{\n    signature_lo: u64,\n    signature_hi: u64,\n"
        "    entry: usize,\n    slot: u32,\n    flags: u32,\n}};\n");
    o.print(
        "pub const InterfaceBindError = error{{\n    InterfaceNotFound,\n    VersionMismatch,\n    MethodMissing,\n"
        "    SignatureMismatch,\n    NullObject,\n}};\n");
    o.print("/// Opaque module/loader lease held by an interface proxy.\n");
    o.print(
        "pub const InterfaceLease = struct {{\n    raw: ?*anyopaque,\n"
        "    release: *const fn (?*anyopaque) callconv(.c) void,\n");
    o.print(
        "    pub fn init(raw: ?*anyopaque, release: *const fn (?*anyopaque) callconv(.c) void) InterfaceLease {{\n"
        "        return .{{ .raw = raw, .release = release }};\n    }}\n");
    o.print(
        "    pub fn deinit(self: *InterfaceLease) void {{\n"
        "        if (self.raw) |raw| self.release(raw);\n        self.raw = null;\n    }}\n}};\n");
    for (const auto &record : p.m.interfaces) {
        std::vector<const amc::InterfaceMethod *> by_slot;
        for (uint32_t i = 0; i < record.method_count; ++i) {
            const auto &method = p.m.interface_methods[record.method_begin + i];
            if (method.slot >= by_slot.size()) by_slot.resize(method.slot + 1, nullptr);
            by_slot[method.slot] = &method;
        }
        const std::string type = zig_ident(record.name) + "Proxy";
        o.print("\npub const {} = struct {{\n    object: *anyopaque,\n", type);
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            std::string params = "?*anyopaque";
            for (size_t i = method->parameters.empty() ? 0 : 1; i < method->parameters.size(); ++i)
                params += ", " + p.field_type(method->parameters[i].type_id);
            const int return_index = p.index_of(method->return_type);
            const bool returns_void = return_index >= 0
                                   && p.m.types[static_cast<size_t>(return_index)].kind == amc::TypeKind::PRIMITIVE
                                   && (p.m.types[static_cast<size_t>(return_index)].primitive_abi & 0xffu)
                                          == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
            o.print("    {}: *const fn ({}) callconv(.c) {},\n", zig_ident("fn_" + method->name), params,
                returns_void ? "void" : p.field_type(method->return_type));
        }
        o.print("    lease: ?InterfaceLease,\n");
        o.print("    pub const ID_LO: u64 = 0x{:x};\n    pub const ID_HI: u64 = 0x{:x};\n", record.id.lo, record.id.hi);
        o.print("    pub const VERSION: u32 = {};\n", record.version);
        o.print("    const SLOT_CAPACITY: usize = {};\n", by_slot.size());
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            const std::string name = zig_ident(method->name);
            o.print("    pub const {}_slot: u32 = {};\n", zig_ident(name), method->slot);
            o.print("    pub const {}_signature_lo: u64 = 0x{:x};\n", zig_ident(name), method->signature.lo);
            o.print("    pub const {}_signature_hi: u64 = 0x{:x};\n", zig_ident(name), method->signature.hi);
        }
        o.print(
            "    pub fn bind(interface_id_lo: u64, interface_id_hi: u64, version: u32, object: ?*anyopaque,\n"
            "        methods: []const InterfaceMethodEntry, lease: ?InterfaceLease) InterfaceBindError!{} {{\n",
            type);
        o.print("        var __lease = lease;\n");
        o.print("        const object_ptr = object orelse {{\n");
        o.print("            if (__lease) |*__held| __held.deinit();\n");
        o.print("            return error.NullObject;\n");
        o.print("        }};\n");
        o.print("        if (interface_id_lo != ID_LO or interface_id_hi != ID_HI) {{\n");
        o.print("            if (__lease) |*__held| __held.deinit();\n");
        o.print("            return error.InterfaceNotFound;\n");
        o.print("        }}\n");
        o.print("        if (version != VERSION) {{\n");
        o.print("            if (__lease) |*__held| __held.deinit();\n");
        o.print("            return error.VersionMismatch;\n");
        o.print("        }}\n");
        o.print("        var entries: [SLOT_CAPACITY]usize = undefined;\n");
        o.print("        var signatures_lo: [SLOT_CAPACITY]u64 = undefined;\n");
        o.print("        var signatures_hi: [SLOT_CAPACITY]u64 = undefined;\n");
        o.print("        @memset(entries[0..], 0);\n");
        o.print("        @memset(signatures_lo[0..], 0);\n");
        o.print("        @memset(signatures_hi[0..], 0);\n");
        o.print("        for (methods) |method| {{\n");
        o.print("            if (method.entry == 0 or method.slot >= SLOT_CAPACITY) continue;\n");
        o.print("            entries[method.slot] = method.entry;\n");
        o.print("            signatures_lo[method.slot] = method.signature_lo;\n");
        o.print("            signatures_hi[method.slot] = method.signature_hi;\n        }}\n");
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            const std::string name = zig_ident(method->name);
            const std::string slot = zig_ident(name + "_slot");
            const std::string sig_lo = zig_ident(name + "_signature_lo");
            const std::string sig_hi = zig_ident(name + "_signature_hi");
            o.print("        if (entries[{}] == 0) {{\n", slot);
            o.print("            if (__lease) |*__held| __held.deinit();\n");
            o.print("            return error.MethodMissing;\n");
            o.print("        }}\n");
            o.print("        if (signatures_lo[{}] != {} or signatures_hi[{}] != {}) {{\n", slot, sig_lo, slot, sig_hi);
            o.print("            if (__lease) |*__held| __held.deinit();\n");
            o.print("            return error.SignatureMismatch;\n");
            o.print("        }}\n");
        }
        o.print("        return .{{\n            .object = object_ptr,\n            .lease = __lease,\n");
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            const std::string field = zig_ident("fn_" + method->name);
            std::string params = "?*anyopaque";
            for (size_t i = method->parameters.empty() ? 0 : 1; i < method->parameters.size(); ++i)
                params += ", " + p.field_type(method->parameters[i].type_id);
            const int return_index = p.index_of(method->return_type);
            const bool returns_void = return_index >= 0
                                   && p.m.types[static_cast<size_t>(return_index)].kind == amc::TypeKind::PRIMITIVE
                                   && (p.m.types[static_cast<size_t>(return_index)].primitive_abi & 0xffu)
                                          == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
            o.print(
                "            .{} = @as(*const fn ({}) callconv(.c) {}, @ptrCast(@alignCast(@as(*anyopaque, "
                "@ptrFromInt(entries[{}]))))),\n",
                field, params, returns_void ? "void" : p.field_type(method->return_type),
                zig_ident(zig_ident(method->name) + "_slot"));
        }
        o.print("        }};\n    }}\n");
        o.print(
            "    pub fn deinit(self: *{}) void {{\n        if (self.lease) |*lease| lease.deinit();\n    }}\n", type);
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            const std::string name = zig_ident(method->name);
            std::string params, args;
            for (size_t i = method->parameters.empty() ? 0 : 1; i < method->parameters.size(); ++i) {
                if (!params.empty()) {
                    params += ", ";
                    args += ", ";
                }
                const std::string arg = "arg" + std::to_string(i - (method->parameters.empty() ? 0 : 1));
                params += arg + ": " + p.field_type(method->parameters[i].type_id);
                args += arg;
            }
            const int return_index = p.index_of(method->return_type);
            const bool returns_void = return_index >= 0
                                   && p.m.types[static_cast<size_t>(return_index)].kind == amc::TypeKind::PRIMITIVE
                                   && (p.m.types[static_cast<size_t>(return_index)].primitive_abi & 0xffu)
                                          == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
            if (returns_void)
                o.print("    pub fn {}(self: *const {}{}) void {{ self.{} (self.object{}); }}\n", name, type,
                    params.empty() ? "" : ", " + params, zig_ident("fn_" + method->name),
                    args.empty() ? "" : ", " + args);
            else
                o.print("    pub fn {}(self: *const {}{}) {} {{ return self.{} (self.object{}); }}\n", name, type,
                    params.empty() ? "" : ", " + params, p.field_type(method->return_type),
                    zig_ident("fn_" + method->name), args.empty() ? "" : ", " + args);
        }
        o.print("}};\n");
    }
}

void emit_error_sets(Output &o, const Projector &p) {
    if (p.m.error_sets.empty()) return;
    o.print("\n// Named error sets: stable numeric values, names and conditions.\n");
    for (const auto &set : p.m.error_sets) {
        const std::string name = zig_ident(set.name);
        o.print("pub const {} = struct {{\n", name);
        o.print("    pub const domain: u64 = 0x{:x};\n", static_cast<unsigned long long>(set.domain));
        for (uint32_t i = 0; i < set.code_count; ++i) {
            const auto &code = p.m.error_codes[set.code_begin + i];
            o.print("    pub const {}: c_int = {};\n", zig_ident(code.name), code.value);
        }
        o.print("    pub fn name(value: c_int) []const u8 {{\n        return switch (value) {{\n");
        for (uint32_t i = 0; i < set.code_count; ++i) {
            const auto &code = p.m.error_codes[set.code_begin + i];
            o.print("            {} => \"{}\",\n", code.value, code.name);
        }
        o.print("            else => \"unknown\",\n        }};\n    }}\n");
        o.print("    pub fn condition(value: c_int) i32 {{\n        return switch (value) {{\n");
        for (uint32_t i = 0; i < set.code_count; ++i) {
            const auto &code = p.m.error_codes[set.code_begin + i];
            o.print("            {} => {},\n", code.value, code.condition);
        }
        o.print("            else => -1,\n        }};\n    }}\n");
        o.print("    pub fn condition_name(value: c_int) []const u8 {{\n        return switch (condition(value)) {{\n");
        std::set<int32_t> conditions;
        for (uint32_t i = 0; i < set.code_count; ++i)
            conditions.insert(p.m.error_codes[set.code_begin + i].condition);
        for (const int32_t condition : conditions)
            o.print("            {} => \"{}\",\n", condition,
                amc::generic_condition_name(static_cast<amc::GenericCondition>(condition)));
        o.print("            else => \"unknown\",\n        }};\n    }}\n}};\n");
    }
}

void emit_error_wrappers(Output &o, const Projector &p) {
    if (p.m.errors.empty()) return;
    o.print("\n// Typed error boundary: a declared C status becomes a Result union.\n");
    o.print("pub fn AmcResult(comptime T: type, comptime E: type) type {{\n");
    o.print("    return union(enum) {{ ok: T, err: E }};\n");
    o.print("}}\n");
    for (const auto &record : p.m.errors) {
        if (record.function_index >= p.m.functions.size()) continue;
        const amc::Function &function = p.m.functions[record.function_index];
        const auto find_type = [&](amc::Hash128 id) -> const amc::Type * {
            for (const auto &type : p.m.types)
                if (type.id == id) return &type;
            return nullptr;
        };
        const auto pointee_of = [&](amc::Hash128 id) -> amc::Hash128 {
            for (const auto &ref : p.m.pointees)
                if (ref.pointer == id) return ref.pointee;
            return {};
        };
        const auto parameter_name = [](const amc::Parameter &parameter, size_t index) {
            return parameter.name.empty() ? fmt::format("arg{}", index) : zig_ident(parameter.name);
        };

        std::string value_type, status_type;
        std::string status_access, value_access;
        std::string params, call_args;
        if (record.status_source == amc::StatusSource::RETURN_FIELD) {
            const amc::Type *result = find_type(function.return_type);
            if (result == nullptr
                || record.status_parameter >= result->field_count
                || record.value_parameter >= result->field_count)
                continue;
            const auto &status_field = p.m.fields[result->field_begin + record.status_parameter];
            const auto &value_field = p.m.fields[result->field_begin + record.value_parameter];
            value_type = p.field_type(value_field.type_id);
            status_type = p.field_type(status_field.type_id);
            status_access = zig_ident(status_field.name);
            value_access = zig_ident(value_field.name);
            for (size_t i = 0; i < function.params.size(); ++i) {
                if (i != 0) {
                    params += ", ";
                    call_args += ", ";
                }
                const std::string name = parameter_name(function.params[i], i);
                params += fmt::format("{}: {}", name, p.field_type(function.params[i].type_id));
                call_args += name;
            }
        } else if (record.status_source == amc::StatusSource::RETURN_VALUE) {
            if (record.value_parameter == UINT32_MAX || record.value_parameter >= function.params.size()) continue;
            const amc::Hash128 value_id = pointee_of(function.params[record.value_parameter].type_id);
            if (value_id.lo == 0 && value_id.hi == 0) continue;
            value_type = p.field_type(value_id);
            status_type = p.field_type(function.return_type);
            for (size_t i = 0; i < function.params.size(); ++i) {
                if (i == record.value_parameter) {
                    call_args += (call_args.empty() ? "" : ", ") + std::string("&value");
                    continue;
                }
                if (!params.empty()) {
                    params += ", ";
                    call_args += ", ";
                }
                const std::string name = parameter_name(function.params[i], i);
                params += fmt::format("{}: {}", name, p.field_type(function.params[i].type_id));
                call_args += name;
            }
        } else {
            continue;
        }

        o.print("pub fn {}_result({}) AmcResult({}, {}) {{\n", p.function_projection(function), params, value_type,
            status_type);
        if (record.status_source == amc::StatusSource::RETURN_VALUE)
            o.print("    var value: {} = undefined;\n", value_type);
        if (record.status_source == amc::StatusSource::RETURN_FIELD)
            o.print("    const raw = {}({});\n", p.function_projection(function), call_args);
        else
            o.print("    const status = {}({});\n", p.function_projection(function), call_args);
        if (record.status_source == amc::StatusSource::RETURN_FIELD)
            o.print("    if (raw.{} == @as({}, {})) return .{{ .ok = raw.{} }};\n", status_access, status_type,
                record.success_value, value_access);
        else
            o.print("    if (status == @as({}, {})) return .{{ .ok = value }};\n", status_type, record.success_value);
        if (record.status_source == amc::StatusSource::RETURN_FIELD)
            o.print("    return .{{ .err = raw.{} }};\n", status_access);
        else
            o.print("    return .{{ .err = status }};\n");
        o.print("}}\n");
    }
}

void emit_function_checks(Output &o, const Projector &p, const std::string &prefix = {}) {
    bool any = false;
    for (const auto &function : p.m.functions) {
        if (function.owner_type.lo != 0 || function.owner_type.hi != 0) continue;
        if (!any) {
            o.print("\n// Compile-time function-signature assertions: a mismatch between\n");
            o.print("// the projection and the C contract is a compile error.\n");
            o.print("comptime {{\n");
            any = true;
        }
        const std::string projection = prefix + p.function_projection(function);
        o.print("    if (@typeInfo(@TypeOf({})).@\"fn\".param_types.len != {}) ", projection, function.params.size());
        o.print("@compileError(\"{} parameter count mismatch\");\n", function.name);
        o.print("    if (@typeInfo(@TypeOf({})).@\"fn\".return_type.? != {}) ", projection,
            p.field_type(function.return_type));
        o.print("@compileError(\"{} return type mismatch\");\n", function.name);
        for (size_t i = 0; i < function.params.size(); ++i) {
            o.print("    if (@typeInfo(@TypeOf({})).@\"fn\".param_types[{}].? != {}) ", projection, i,
                p.field_type(function.params[i].type_id));
            o.print("@compileError(\"{} parameter {} type mismatch\");\n", function.name, i);
        }
    }
    if (any) o.print("}}\n");
}

void emit_layout_checks(Output &o, const Projector &p) {
    bool any = false;
    for (const auto &type : p.m.types) {
        if (type.kind != amc::TypeKind::RECORD || type.name.empty()) continue;
        // `opaque {}` has no size or alignment; skip the whole type.
        if ((type.flags & amc::type_opaque) != 0) continue;
        if (!any) {
            o.print("\n// Compile-time ABI assertions: a layout drift is a compile error.\n");
            o.print("comptime {{\n");
            any = true;
        }
        const std::string name = p.decl_name(type.id);
        o.print("    if (@sizeOf({}) != {}) @compileError(\"{} size mismatch\");\n", name, type.size, type.name);
        o.print("    if (@alignOf({}) != {}) @compileError(\"{} align mismatch\");\n", name,
            type.align == 0 ? 1 : type.align, type.name);
        if (needs_opaque_blob(p.m, type)) continue;
        for (uint32_t i = 0; i < type.field_count; ++i) {
            const auto &field = p.m.fields[type.field_begin + i];
            if (field.name.empty() || (field.flags & amc::field_base) != 0) continue;
            if ((field.flags & amc::field_bitfield) != 0) continue;
            o.print("    if (@offsetOf({}, {}) != {}) @compileError(\"{}::{} offset mismatch\");\n", name,
                zig_string(field.name), field.offset, type.name, field.name);
        }
    }
    if (any) o.print("}}\n");
}

bool emit_metadata_region(Output &o, const amc::ABIModule &m, std::string &error) {
    amc::MetadataOptions options;
    std::vector<uint8_t> region;
    if (!amc::build_metadata_region(m, options, region, error)) return false;
    o.print("\n// ABIX Metadata Region: manifest + desc + hash + names (offset-based).\n");
    o.print("pub const AMC_METADATA_REGION: [{}]u8 = .{{\n", region.size());
    for (size_t i = 0; i < region.size(); ++i) {
        if (i % 12 == 0) o.print("    ");
        o.print("0x{:02x},", region[i]);
        if (i % 12 == 11 || i + 1 == region.size()) o.print("\n");
    }
    o.print("}};\n");
    o.print("pub const AMC_METADATA_REGION_SIZE: usize = {};\n", region.size());
    return true;
}

}   // namespace

std::string primitive_zig_type(uint32_t primitive_abi) {
    const uint32_t kind = primitive_abi & 0xffu;
    const uint32_t width = (primitive_abi & amc::primitive_width_mask) >> amc::primitive_width_shift;
    switch (static_cast<amc::PrimitiveABIKind>(kind)) {
        case amc::PrimitiveABIKind::AMC_VOID:           return "void";
        case amc::PrimitiveABIKind::AMC_BOOL:           return "bool";
        case amc::PrimitiveABIKind::AMC_CHAR_SIGNED:
        case amc::PrimitiveABIKind::AMC_CHAR_UNSIGNED:  return "c_char";
        case amc::PrimitiveABIKind::AMC_SCHAR:          return "i8";
        case amc::PrimitiveABIKind::AMC_UCHAR:          return "u8";
        case amc::PrimitiveABIKind::AMC_CHAR8:          return "u8";
        case amc::PrimitiveABIKind::AMC_CHAR16:         return "u16";
        case amc::PrimitiveABIKind::AMC_CHAR32:         return "u32";
        case amc::PrimitiveABIKind::AMC_WCHAR_SIGNED:   return width == 2 ? "i16" : "i32";
        case amc::PrimitiveABIKind::AMC_WCHAR_UNSIGNED: return width == 2 ? "u16" : "u32";
        case amc::PrimitiveABIKind::AMC_SINT:
            switch (width) {
                case 1:  return "i8";
                case 2:  return "i16";
                case 8:  return "c_longlong";
                case 16: return "i128";
                case 4:
                default: return "c_int";
            }
        case amc::PrimitiveABIKind::AMC_UINT:
            switch (width) {
                case 1:  return "u8";
                case 2:  return "u16";
                case 8:  return "c_ulonglong";
                case 16: return "u128";
                case 4:
                default: return "c_uint";
            }
        case amc::PrimitiveABIKind::AMC_FLOAT: {
            switch (static_cast<amc::FloatFormat>(
                (primitive_abi & amc::primitive_format_mask) >> amc::primitive_format_shift)) {
                case amc::FloatFormat::IEEE32:            return "f32";
                case amc::FloatFormat::IEEE64:            return "f64";
                case amc::FloatFormat::IEEE16:            return "u16";
                case amc::FloatFormat::BF16:              return "u16";
                case amc::FloatFormat::IEEE128:           return "u128";
                case amc::FloatFormat::X87_80:            return "u128";
                case amc::FloatFormat::PPC_DOUBLE_DOUBLE: return "u128";
                case amc::FloatFormat::NONE:
                default:                                  return "f64";
            }
        }
        case amc::PrimitiveABIKind::AMC_NONE:
        default:                              return "anyopaque";
    }
}

std::string generate_projection(const amc::ABIModule &module, const amc::ir::LoweringResult *lowering) {
    Projector projector(module, lowering);
    fmt::memory_buffer buffer;
    Output o{buffer};
    o.print(AMC_GENERATED_FILE_WARNING("//"));
    o.print("// EXPERIMENTAL: this is a backend-only Zig projection. There is no Zig\n");
    o.print("// frontend; build.zig integration is a snippet, and owner RAII covers\n");
    o.print("// declared [[owned]] handles. Full Zig AST/toolchain support is deferred\n");
    o.print("// beyond v0.5.0. Treat the names and shape as unstable.\n");
    o.print("// Optional: import amc_signature_check.zig when the full library is linked.\n");
    o.print("// ABI: {} {} (arch={}, os={}, abi={})\n", module.package_name, module.package_version, module.arch,
        module.os, module.target_abi);
    o.print("pub const ABIX_PACKAGE_NAME = {};\n", zig_string(module.package_name));
    o.print("pub const ABIX_PACKAGE_VERSION = {};\n", zig_string(module.package_version));
    o.print("pub const ABIX_LIBRARY_NAME = {};\n", zig_string(module.package_name));

    for (const auto &type : module.types) {
        if (amc::lang::cancellation_requested()) return {};
        // C pointer spellings are projected inline and have no public alias.
        if (type.kind == amc::TypeKind::POINTER && is_c_pointer_spelling(type.name)) continue;
        o.print("\n");
        emit_type(o, projector, type);
    }
    emit_functions(o, projector);
    emit_exposed_handles(o, projector);
    emit_owned_handles(o, projector);
    emit_capability_contracts(o, projector);
    emit_interface_proxies(o, projector);
    emit_error_sets(o, projector);
    emit_error_wrappers(o, projector);
    emit_layout_checks(o, projector);
    o.print("\n// build.zig integration snippet (AMC does not run `zig build`):\n");
    o.print("//   const abi = b.addModule(\"amc_abi\", .{{ .root_source_file = b.path(\"amc_generated.zig\") }});\n");
    o.print("//   exe.root_module.addImport(\"amc_abi\", abi);\n");
    std::string error;
    if (!emit_metadata_region(o, module, error)) fmt::print(stderr, "{}\n", error);
    return fmt::to_string(buffer);
}

static std::string generate_signature_checks(
    const amc::ABIModule &module, const amc::ir::LoweringResult *lowering) {
    Projector projector(module, lowering);
    fmt::memory_buffer buffer;
    Output o{buffer};
    o.print(AMC_GENERATED_FILE_WARNING("//"));
    o.print("// Optional comptime signature checks. Import this module when the full\n");
    o.print("// native library is linked; keeping it separate lets a consumer that\n");
    o.print("// links only a subset avoid forcing every extern symbol.\n");
    o.print("const abi = @import(\"amc_generated.zig\");\n");
    emit_function_checks(o, projector, "abi.");
    return fmt::to_string(buffer);
}

int run_backend(const char *input, const char *output) {
    if (amc::lang::cancellation_requested()) return amc::lang::kCapabilityCancelled;
    amc::ir::Module artifact;
    std::string error;
    // Backends project the ABI and lowering contract; the semantic sidecar is
    // not consumed on this path, so skip parsing it.
    amc::ir::LoadOptions load_options;
    load_options.semantic = false;
    if (!amc::ir::load_artifact(input, artifact, error, load_options)) {
        fmt::print(stderr, "{}\n", error);
        return 1;
    }
    amc::ABIModule module = std::move(artifact.abi);
    amc::ir::LoweringResult lowering = std::move(artifact.lowering);
    std::string lowering_error;
    if (!amc::ir::apply_lowering_contracts(lowering, module, lowering_error)) {
        fmt::print(stderr, "{}\n", lowering_error);
        return 1;
    }
    if (amc::lang::cancellation_requested()) return amc::lang::kCapabilityCancelled;
    try {
        const std::string projection = generate_projection(module, &lowering);
        if (amc::lang::cancellation_requested()) return amc::lang::kCapabilityCancelled;
        std::error_code ec;
        llvm::raw_fd_ostream file(output, ec, llvm::sys::fs::OF_Text);
        if (ec) {
            fmt::print(stderr, "cannot write {}: {}\n", output, ec.message());
            return 1;
        }
        file << projection;
        file.close();
        if (file.has_error()) {
            fmt::print(stderr, "cannot write {}: {}\n", output, file.error().message());
            return 1;
        }

        // A separate opt-in file keeps signature assertions from forcing every
        // extern symbol into consumers that only link a subset.
        const llvm::StringRef parent = llvm::sys::path::parent_path(output);
        const std::string checks_path = parent.empty()
                                          ? std::string("amc_signature_check.zig")
                                          : parent.str() + "/amc_signature_check.zig";
        const std::string checks = generate_signature_checks(module, &lowering);
        std::error_code check_ec;
        llvm::raw_fd_ostream check_file(checks_path, check_ec, llvm::sys::fs::OF_Text);
        if (check_ec) {
            fmt::print(stderr, "cannot write {}: {}\n", checks_path, check_ec.message());
            return 1;
        }
        check_file << checks;
        check_file.close();
        if (check_file.has_error()) {
            fmt::print(stderr, "cannot write {}: {}\n", checks_path, check_file.error().message());
            return 1;
        }
    } catch (const std::exception &e) {
        fmt::print(stderr, "cannot write {}: {}\n", output, e.what());
        return 1;
    }
    return 0;
}

}   // namespace skl::amc::lang::zig

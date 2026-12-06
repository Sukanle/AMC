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
#include "SKL/AMC/Backend/Rust/Rust.h"
#include "SKL/AMC/IR/Artifact.h"
#include "SKL/AMC/IR/LoweringJson.h"
#include "SKL/AMC/Lang/Lang.h"

#include "SKL/AMC/Backend/CodeIn.h"
#include "SKL/AMC/Backend/Codegen.h"
#include "SKL/AMC/Core/Generated.h"
#include "SKL/AMC/Artifact/Metadata.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <stdint.h>
#include <iterator>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <set>
#include <vector>

#include <fmt/format.h>

#include <llvm/Support/FileSystem.h>
#include <llvm/Support/raw_ostream.h>

// Lease API layout facts come from ABIX_LEASE_API_JSON (see
// docs/architecture/abi-metadata.md). The defaults are the ABIX 0.6.0 values
// for build systems that do not define the CMake facts.
#ifndef AMC_ABIX_LEASE_API_VERSION
#  define AMC_ABIX_LEASE_API_VERSION 100'000
#endif
#ifndef AMC_ABIX_LEASE_API_SIZE
#  define AMC_ABIX_LEASE_API_SIZE 48
#endif
#ifndef AMC_ABIX_LEASE_API_ALIGN
#  define AMC_ABIX_LEASE_API_ALIGN 8
#endif
#ifndef AMC_ABIX_LEASE_ABI_VERSION_OFFSET
#  define AMC_ABIX_LEASE_ABI_VERSION_OFFSET 0
#endif
#ifndef AMC_ABIX_LEASE_STRUCT_SIZE_OFFSET
#  define AMC_ABIX_LEASE_STRUCT_SIZE_OFFSET 4
#endif
#ifndef AMC_ABIX_LEASE_HOST_CONTEXT_OFFSET
#  define AMC_ABIX_LEASE_HOST_CONTEXT_OFFSET 8
#endif
#ifndef AMC_ABIX_LEASE_REGISTRY_CREATE_OFFSET
#  define AMC_ABIX_LEASE_REGISTRY_CREATE_OFFSET 16
#endif
#ifndef AMC_ABIX_LEASE_REGISTRY_DESTROY_OFFSET
#  define AMC_ABIX_LEASE_REGISTRY_DESTROY_OFFSET 24
#endif
#ifndef AMC_ABIX_LEASE_ACQUIRE_OFFSET
#  define AMC_ABIX_LEASE_ACQUIRE_OFFSET 32
#endif
#ifndef AMC_ABIX_LEASE_RELEASE_OFFSET
#  define AMC_ABIX_LEASE_RELEASE_OFFSET 40
#endif
#ifndef AMC_ABIX_LEASE_SUCCESS
#  define AMC_ABIX_LEASE_SUCCESS 0
#endif
#ifndef AMC_ABIX_LEASE_ERROR_INVALID
#  define AMC_ABIX_LEASE_ERROR_INVALID 1
#endif
#ifndef AMC_ABIX_LEASE_ERROR_NOT_FOUND
#  define AMC_ABIX_LEASE_ERROR_NOT_FOUND 2
#endif
#ifndef AMC_ABIX_LEASE_ERROR_STALE_HANDLE
#  define AMC_ABIX_LEASE_ERROR_STALE_HANDLE 3
#endif
#ifndef AMC_ABIX_LEASE_ERROR_BUSY
#  define AMC_ABIX_LEASE_ERROR_BUSY 4
#endif
#ifndef AMC_ABIX_LEASE_ERROR_UNLOADING
#  define AMC_ABIX_LEASE_ERROR_UNLOADING 5
#endif

namespace skl::amc::lang::rust {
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

// True when `s` can be pasted as a Rust identifier without rewriting.
bool is_rust_identifier(const std::string &s) {
    if (s.empty()) return false;
    if (!(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (const char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

bool is_rust_keyword(const std::string &s) {
    static const char * const keywords[] = {"as", "break", "const", "continue", "crate", "dyn", "else", "enum",
        "extern", "false", "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod", "move", "mut", "pub", "ref",
        "return", "self", "Self", "static", "struct", "super", "trait", "true", "type", "unsafe", "use", "where",
        "while", "async", "await", "box", "abstract", "become", "do", "final", "macro", "override", "priv", "try",
        "typeof", "unsized", "virtual", "yield"};
    for (const char *k : keywords)
        if (s == k) return true;
    return false;
}

// Map an arbitrary ABIX identifier to a legal Rust identifier. `::` becomes `_`
// and any other non-identifier character becomes `_`; a name that is empty or
// starts with a digit is prefixed.
std::string rust_ident(const std::string &name) {
    if (is_rust_identifier(name) && !is_rust_keyword(name)) return name;
    std::string out;
    out.reserve(name.size() + 1);
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_')
            out += c;
        else
            out += '_';
    }
    if (out.empty()) out = "abix";
    if (std::isdigit(static_cast<unsigned char>(out[0]))) out.insert(out.begin(), '_');
    if (is_rust_keyword(out)) out += '_';
    return out;
}

// Field identifier: keywords are escaped as raw identifiers so the ABI-visible
// spelling is preserved as closely as possible.
std::string rust_field_ident(const std::string &name) {
    const std::string ident = rust_ident(name);
    if (ident == "self" || ident == "Self" || ident == "super" || ident == "crate") return ident + "_";
    if (is_rust_keyword(ident)) return "r#" + ident;
    return ident;
}

std::string rust_const_ident(std::string name) {
    name = rust_ident(name);
    for (char &c : name)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return name;
}

// Convert an ABI name to a PascalCase Rust type identifier (for generated
// error types): non-alphanumeric characters start a new word.
std::string pascal_ident(const std::string &name) {
    std::string out;
    bool upper = true;
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            out += upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
            upper = false;
        } else {
            upper = true;
        }
    }
    if (out.empty()) out = "Abix";
    if (std::isdigit(static_cast<unsigned char>(out[0]))) out.insert(out.begin(), '_');
    return out;
}

std::string rust_string(const std::string &value) { return amc::backend::escape_string_literal(value); }

std::string hex_u64(uint64_t value) { return amc::backend::hex_u64(value); }

// Reduce a type spelling to its bare name by dropping C/C++ qualifier keywords
// and all separators, so that `const struct DemoVec2` and `DemoVec2` compare
// equal. Pointer/reference punctuation is dropped as well; callers that need
// to detect indirection do so on the original spelling.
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

// Identifies a type by TypeID so references can be resolved without a hash map.
class Projector {
public:
    explicit Projector(const amc::ABIModule &module, const amc::ir::LoweringResult *lowering)
        : m(module)
        , lowering(lowering) {
        names.reserve(m.types.size());
        std::unordered_map<std::string, uint32_t> used;
        for (const auto &type : m.types) {
            std::string candidate = rust_ident(type.name);
            const auto count = used[candidate]++;
            if (count != 0) candidate += fmt::format("_{}", count);
            names.push_back(std::move(candidate));
        }
        // Spelling -> type index for value types only. Pointers are excluded so
        // a pointee lookup cannot resolve back to a pointer.
        for (size_t i = 0; i < m.types.size(); ++i)
            if (m.types[i].kind != amc::TypeKind::POINTER)
                by_spelling.emplace(normalise_type_spelling(m.types[i].name), static_cast<int>(i));
    }

    const amc::ir::LoweringResult *lowering_result() const { return lowering; }

    int index_of(amc::Hash128 id) const {
        // Prefer the lowered contract: it already resolved the semantic entity
        // to an ABI index, so the backend does not scan or match by spelling.
        if (lowering != nullptr)
            for (const auto &type : lowering->types)
                if (type.abi == id && type.abi_index < m.types.size() && m.types[type.abi_index].id == id)
                    return static_cast<int>(type.abi_index);
        for (size_t i = 0; i < m.types.size(); ++i)
            if (m.types[i].id == id) return static_cast<int>(i);
        return -1;
    }

    const std::string &name_of(amc::Hash128 id) const {
        const int index = index_of(id);
        return index < 0 ? empty : names[static_cast<size_t>(index)];
    }

    // Rust type usable in a field/parameter position for `id`.
    std::string field_type(amc::Hash128 id) const {
        const int index = index_of(id);
        if (index < 0) return "core::ffi::c_void";
        const auto &type = m.types[static_cast<size_t>(index)];
        if (type.kind == amc::TypeKind::PRIMITIVE) return primitive_rust_type(type);
        if (type.kind == amc::TypeKind::POINTER) return pointer_rust_type(type);
        return names[static_cast<size_t>(index)];
    }

    // Rust type for a pointer, derived from its recorded spelling. ABIX keeps
    // the pointee only as part of the pointer's name (neither frontend links it
    // by TypeID yet), so the spelling is normalised and matched against the
    // value types in the module. Unresolvable pointees degrade to `c_void`.
    std::string pointer_rust_type(const amc::Type &type) const {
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
            if (n.rfind("&mut", 0) == 0) {
                pointee = n.substr(4);
            } else {
                is_const = true;
                pointee = n.substr(1);
            }
        } else {
            return "*mut core::ffi::c_void";
        }
        // A pointer-to-pointer (or any residual indirection) is not modelled.
        if (pointee.find('*') != std::string::npos || pointee.find('&') != std::string::npos)
            return is_const ? "*const core::ffi::c_void" : "*mut core::ffi::c_void";
        const std::string base = resolve_spelling(pointee);
        if (base.empty() || base == "()") return is_const ? "*const core::ffi::c_void" : "*mut core::ffi::c_void";
        return (is_const ? "*const " : "*mut ") + base;
    }

    // Rust borrow type for a source `&T` / `&mut T` parameter. Raw pointers
    // keep the unsafe contract; only references carry the borrow guarantee.
    std::string borrowed_ref_type(amc::Hash128 id) const {
        const int index = index_of(id);
        if (index < 0) return {};
        const amc::Type &type = m.types[static_cast<size_t>(index)];
        if (type.kind != amc::TypeKind::POINTER) return {};
        const std::string &name = type.name;
        bool mutable_ref = false;
        std::string pointee;
        if (name.rfind("&mut", 0) == 0) {
            mutable_ref = true;
            pointee = name.substr(4);
        } else if (!name.empty() && name[0] == '&') {
            pointee = name.substr(1);
        } else {
            return {};
        }
        if (pointee.rfind("mut ", 0) == 0) {
            mutable_ref = true;
            pointee = pointee.substr(4);
        } else if (pointee.rfind("const ", 0) == 0) {
            pointee = pointee.substr(6);
        }
        if (pointee.find('*') != std::string::npos || pointee.find('&') != std::string::npos) return {};
        const auto found = by_spelling.find(normalise_type_spelling(pointee));
        if (found == by_spelling.end()) return {};
        const amc::Type &target = m.types[static_cast<size_t>(found->second)];
        if (target.kind != amc::TypeKind::RECORD) return {};
        const std::string base = field_type(target.id);
        if (base.empty() || base == "()" || base == "core::ffi::c_void") return {};
        return (mutable_ref ? "&mut " : "&") + base;
    }

    // Rust type of the value a pointer points at (for out-parameters).
    std::string pointer_pointee_rust(const amc::Type &type) const {
        const std::string &n = type.name;
        std::string pointee;
        if (!n.empty() && n.back() == '*') {
            pointee = n.substr(0, n.size() - 1);
        } else if (n.rfind("*const", 0) == 0) {
            pointee = n.substr(6);
        } else if (n.rfind("*mut", 0) == 0) {
            pointee = n.substr(4);
        } else if (!n.empty() && n[0] == '&') {
            pointee = n.rfind("&mut", 0) == 0 ? n.substr(4) : n.substr(1);
        } else {
            return "core::ffi::c_void";
        }
        if (pointee.find('*') != std::string::npos || pointee.find('&') != std::string::npos)
            return "core::ffi::c_void";
        const std::string base = resolve_spelling(pointee);
        return base.empty() || base == "()" ? std::string("core::ffi::c_void") : base;
    }

    const amc::ABIModule &m;

    const amc::ir::LoweredExposedType *exposed_for(amc::Hash128 type_id) const {
        if (lowering == nullptr) return nullptr;
        for (const auto &record : lowering->exposed)
            if (record.abi == type_id && record.status == amc::ir::LoweringStatus::LOWERED) return &record;
        return nullptr;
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

    // A source name is not a Rust identifier: overloads share it. Append a
    // stable identity suffix only when the owner actually has several entries
    // with the same projected name.
    std::string function_projection(const amc::Function &function) const {
        const std::string base = rust_ident(function.name);
        size_t count = 0;
        for (const auto &candidate : m.functions)
            if (candidate.owner_type == function.owner_type && rust_ident(candidate.name) == base) ++count;
        if (count <= 1) return base;
        const amc::Hash128 identity = amc::function_identity(function);
        return base + fmt::format("_{:08x}", identity.lo);
    }

    // A value can cross the generated API without the caller proving a raw
    // pointer contract: primitives, enums and records composed only of those.
    bool is_safe_value(amc::Hash128 id) const {
        std::set<std::pair<uint64_t, uint64_t>> seen;
        return is_safe_value_impl(id, seen);
    }

    bool is_safe_function(const amc::Function &function) const {
        const int return_index = index_of(function.return_type);
        if (return_index < 0) return false;
        const amc::Type &result = m.types[static_cast<size_t>(return_index)];
        const bool returns_void =
            result.kind == amc::TypeKind::PRIMITIVE
            && (result.primitive_abi & 0xffu) == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
        if (!returns_void && !is_safe_value(function.return_type)) return false;
        for (const auto &parameter : function.params)
            if (!is_safe_value(parameter.type_id)) return false;
        return true;
    }

private:
    bool is_safe_value_impl(amc::Hash128 id, std::set<std::pair<uint64_t, uint64_t>> &seen) const {
        const int index = index_of(id);
        if (index < 0) return false;
        const amc::Type &type = m.types[static_cast<size_t>(index)];
        if ((type.flags & amc::type_opaque) != 0) return false;
        if (!seen.emplace(id.lo, id.hi).second) return true;
        switch (type.kind) {
            case amc::TypeKind::PRIMITIVE:
                return (type.primitive_abi & 0xffu) != static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
            case amc::TypeKind::ENUM: return true;
            case amc::TypeKind::RECORD:
                for (uint32_t i = 0; i < type.field_count; ++i)
                    if (!is_safe_value_impl(m.fields[type.field_begin + i].type_id, seen)) return false;
                return true;
            case amc::TypeKind::ALIAS:
                if (type.field_count == 0) return false;
                return is_safe_value_impl(m.fields[type.field_begin].type_id, seen);
            default: return false;
        }
    }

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

// Underlying Rust integer for a `#[repr(C)]` enumeration of a given width.
std::string enum_underlying(uint32_t size) {
    switch (size) {
        case 1:  return "i8";
        case 2:  return "i16";
        case 8:  return "i64";
        case 16: return "i128";
        case 4:
        default: return "core::ffi::c_int";
    }
}

void emit_constants(Output &o, const Projector &p, const amc::Type &type, bool include_layout = true) {
    const std::string &name = p.name_of(type.id);
    o.print("impl {} {{\n", name);
    o.print("    pub const ABIX_TYPE_ID_LO: u64 = {};\n", hex_u64(type.id.lo));
    o.print("    pub const ABIX_TYPE_ID_HI: u64 = {};\n", hex_u64(type.id.hi));
    if (include_layout) {
        o.print("    pub const ABIX_SIZE: usize = {};\n", type.size);
        o.print("    pub const ABIX_ALIGN: usize = {};\n", type.align);
    }
    o.print("    pub const ABIX_FIELD_COUNT: u32 = {};\n", type.field_count);
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const auto &field = p.m.fields[type.field_begin + i];
        if (field.name.empty()) continue;
        o.print("    pub const ABIX_{}_OFFSET: usize = {};\n", rust_ident(field.name), field.offset);
    }
    o.print("}}\n");
}

static bool needs_opaque_blob(const amc::ABIModule &module, const amc::Type &type) {
    // A polymorphic record stores a native vptr/vtable and possibly virtual
    // base offsets that are not in the field list. Bit-fields likewise have no
    // portable Rust representation. In both cases an exact byte blob is safer
    // than a struct whose size/offsets would be wrong.
    if ((type.flags & amc::type_polymorphic) != 0) return true;
    for (uint32_t i = 0; i < type.field_count; ++i)
        if ((module.fields[type.field_begin + i].flags & amc::field_bitfield) != 0) return true;
    return false;
}

void emit_record(Output &o, const Projector &p, const amc::Type &type) {
    const std::string &name = p.name_of(type.id);
    // A record with no fields is opaque (a forward declaration): emit an
    // explicitly sized, aligned byte blob instead of an empty struct.
    if (type.field_count == 0) {
        o.print("#[repr(C, align({}))]\n", type.align == 0 ? 1 : type.align);
        o.print("pub struct {}([u8; {}]);\n", name, type.size == 0 ? 1 : type.size);
        emit_constants(o, p, type);
        return;
    }
    // Bit-fields have no portable Rust representation, and a polymorphic
    // record hides a native vptr/vtable. Keep the whole record as an opaque
    // byte blob so size/alignment stay exact instead of emitting fields that
    // do not describe the native object.
    if (needs_opaque_blob(p.m, type)) {
        o.print("// Opaque layout is preserved as a byte blob; field access is not projected.\n");
        o.print("#[repr(C, align({}))]\n", type.align == 0 ? 1 : type.align);
        o.print("pub struct {}([u8; {}]);\n", name, type.size == 0 ? 1 : type.size);
        emit_constants(o, p, type);
        return;
    }
    // Natural alignment implied by the fields as projected. A larger recorded
    // alignment comes from an explicit `#[repr(C, align(N))]` and must be
    // re-emitted, otherwise the projected type would be under-aligned.
    uint32_t natural = 1;
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const auto &field = p.m.fields[type.field_begin + i];
        const int index = p.index_of(field.type_id);
        if (index >= 0) natural = std::max(natural, p.m.types[static_cast<size_t>(index)].align);
    }
    if (type.align > natural)
        o.print("#[repr(C, align({}))]\n", type.align);
    else
        o.print("#[repr(C)]\n");
    o.print("pub struct {} {{\n", name);
    uint32_t base_index = 0;
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const auto &field = p.m.fields[type.field_begin + i];
        const bool is_base = (field.flags & amc::field_base) != 0;
        if (is_base) {
            o.print("    pub __base{}: {},\n", base_index++, p.field_type(field.type_id));
            continue;
        }
        if (field.name.empty()) continue;
        o.print("    pub {}: {},\n", rust_field_ident(field.name), p.field_type(field.type_id));
    }
    o.print("}}\n");
    emit_constants(o, p, type);
}

void emit_enumeration(Output &o, const Projector &p, const amc::Type &type) {
    // ABIX does not retain enumerator values, so the enumeration projects to its
    // underlying integer type; layout compatibility is still enforced below.
    o.print("pub type {} = {};\n", p.name_of(type.id), enum_underlying(type.size));
}

void emit_alias(Output &o, const Projector &p, const amc::Type &type) {
    std::string underlying = "core::ffi::c_void";
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const auto &field = p.m.fields[type.field_begin + i];
        if (field.name == "underlying") {
            underlying = p.field_type(field.type_id);
            break;
        }
    }
    o.print("pub type {} = {};\n", p.name_of(type.id), underlying);
}

// A type a consumer should not reconstruct: STL types, template spellings and
// references require an explicit contract (StringView, Opaque, ...) rather than
// a guessed Rust struct. ABIX-STD boundary types (abix_*) are projected.
static bool is_projectable_name(const std::string &name) {
    if (name.rfind("abix_", 0) == 0) return true;
    if (name.find("std::") != std::string::npos) return false;
    if (name.find('<') != std::string::npos) return false;
    if (name.find('&') != std::string::npos) return false;
    return true;
}

void emit_opaque(Output &o, const Projector &p, const amc::Type &type) {
    // Arrays (the element type is not part of the ABI record) and other
    // unmodelled aggregates project to an explicitly sized, explicitly aligned
    // byte blob so size and alignment stay exact.
    o.print("#[repr(C, align({}))]\n", type.align == 0 ? 1 : type.align);
    o.print("pub struct {}([u8; {}]);\n", p.name_of(type.id), type.size);
    emit_constants(o, p, type);
}

void emit_opaque_handle(Output &o, const Projector &p, const amc::Type &type) {
    // A forward declaration / exposed handle is never constructed by the
    // consumer and has no known layout. An uninhabited zero-sized struct is
    // the bindgen-style opaque type: pointers to it are valid, but nothing can
    // instantiate or size it by accident.
    o.print("#[repr(C)]\n");
    o.print("pub struct {} {{ _private: [u8; 0] }}\n", p.name_of(type.id));
    emit_constants(o, p, type, false);
}

void emit_type(Output &o, const Projector &p, const amc::Type &type) {
    // An exposed type is an opaque handle for consumers: emit a zero-sized
    // opaque type so size/alignment are not claimed, even though the producer
    // keeps the real layout.
    if ((type.flags & amc::type_opaque) != 0) {
        emit_opaque_handle(o, p, type);
        return;
    }
    switch (type.kind) {
        case amc::TypeKind::RECORD: emit_record(o, p, type); break;
        case amc::TypeKind::ENUM:   emit_enumeration(o, p, type); break;
        case amc::TypeKind::ALIAS:  emit_alias(o, p, type); break;
        case amc::TypeKind::POINTER:
            o.print("pub type {} = {};\n", p.name_of(type.id), p.pointer_rust_type(type));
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
    // The library that owns these symbols. It is the package name by
    // convention; a consumer opts into link-time resolution by enabling the
    // `abix_link` cfg, otherwise the declarations stay usable through a
    // runtime loader that resolves them itself.
    const std::string &library = p.m.package_name;
    const bool linkable = !library.empty() && library.find_first_of(" \t\"\\") == std::string::npos;

    struct Signature {
        std::string projection;
        std::string params;
        std::string args;
        bool returns_void = false;
        bool safe = false;
    };
    std::vector<Signature> signatures;
    signatures.reserve(free_functions.size());

    // Raw entry points stay in one module. Consumers should use the wrappers
    // below; the module is public so an advanced consumer can reach the exact
    // C symbol, but doing so opts back into the raw unsafe contract.
    o.print("\n// Raw C entry points. Use the generated wrappers below for the\n");
    o.print("// supported safe surface, or `amc_ffi!` when a raw call is required.\n");
    if (linkable) o.print("// Enable `abix_link` to resolve them against `{}` at link time.\n", library);
    o.print("#[doc(hidden)]\npub mod raw {{\n    use super::*;\n");
    for (const auto *function : free_functions) {
        Signature signature;
        signature.projection = p.function_projection(*function);
        for (size_t i = 0; i < function->params.size(); ++i) {
            const auto &parameter = function->params[i];
            const std::string parameter_name =
                parameter.name.empty() ? fmt::format("arg{}", i) : rust_field_ident(parameter.name);
            if (i != 0) {
                signature.params += ", ";
                signature.args += ", ";
            }
            signature.params += fmt::format("{}: {}", parameter_name, p.field_type(parameter.type_id));
            signature.args += parameter_name;
        }
        const int return_index = p.index_of(function->return_type);
        signature.returns_void = return_index >= 0
                              && p.m.types[static_cast<size_t>(return_index)].kind == amc::TypeKind::PRIMITIVE
                              && (p.m.types[static_cast<size_t>(return_index)].primitive_abi & 0xffu)
                                     == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
        signature.safe = p.is_safe_function(*function);
        const std::string link_symbol = function->symbol.empty() ? function->name : function->symbol;
        if (linkable) o.print("    #[cfg_attr(abix_link, link(name = {}))]\n", rust_string(library));
        o.print("    unsafe extern \"C\" {{\n");
        if (!link_symbol.empty() && link_symbol != signature.projection)
            o.print("        #[link_name = {}]\n", rust_string(link_symbol));
        if (signature.returns_void)
            o.print("        pub fn {}({}) -> ();\n", signature.projection, signature.params);
        else
            o.print("        pub fn {}({}) -> {};\n", signature.projection, signature.params,
                p.field_type(function->return_type));
        o.print("    }}\n");
        signatures.push_back(std::move(signature));
    }
    o.print("}}\n\n");

    // Every generated wrapper funnels its raw call through this single macro,
    // so the `unsafe` block lives in one place instead of being repeated (and
    // accidentally widened) by consumers.
    o.print("/// Wrap one raw ABI call in the single generated `unsafe` block.\n");
    o.print("#[allow(unused_macros)]\nmacro_rules! amc_ffi {{\n");
    o.print("    ($function:ident($($arg:expr),* $(,)?)) => {{\n");
    o.print("        unsafe {{ raw::$function($($arg),*) }}\n");
    o.print("    }};\n}}\n\n");

    for (size_t index = 0; index < free_functions.size(); ++index) {
        const auto *function = free_functions[index];
        const Signature &signature = signatures[index];
        if (signature.safe) {
            o.print("/// Safe wrapper for the `{}` ABI entry point.\n", function->name);
            o.print("#[inline]\npub fn {}({})", signature.projection, signature.params);
        } else {
            o.print("/// Wrapper for the `{}` ABI entry point.\n", function->name);
            o.print("///\n/// The caller must uphold the raw pointer / owner contract.\n");
            o.print("#[inline]\npub unsafe fn {}({})", signature.projection, signature.params);
        }
        if (!signature.returns_void) o.print(" -> {}", p.field_type(function->return_type));
        o.print(" {{\n");
        if (signature.returns_void)
            o.print("    amc_ffi!({}({}));\n", signature.projection, signature.args);
        else
            o.print("    amc_ffi!({}({}))\n", signature.projection, signature.args);
        o.print("}}\n");
    }
}

void emit_owned(Output &o, const Projector &p) {
    if (p.m.owned.empty()) return;
    o.print(
        "\n// Ownership wrappers: RAII handles released through the declared\n"
        "// destroy entry point, so a consumer never frees foreign memory itself.\n");
    for (const auto &record : p.m.owned) {
        const int index = p.index_of(record.type_id);
        if (index < 0) continue;
        const amc::Type &type = p.m.types[static_cast<size_t>(index)];
        if (type.kind != amc::TypeKind::RECORD) continue;
        const amc::Function *destroy = p.function_by_signature(record.destroy);
        if (!destroy) continue;
        const amc::Function *create = p.function_by_signature(record.create);
        const std::string type_name = p.name_of(record.type_id);
        const std::string wrapper = "Owned" + type_name;
        o.print("pub struct {} {{\n    ptr: *mut {},\n}}\n", wrapper, type_name);
        o.print("impl {} {{\n", wrapper);
        o.print("    fn from_ptr(ptr: *mut {}) -> Option<Self> {{\n", type_name);
        o.print("        if ptr.is_null() {{ None }} else {{ Some({} {{ ptr }}) }}\n", wrapper);
        o.print("    }}\n");
        o.print("    /// Wrap a raw handle returned by the library; `None` when null.\n");
        o.print("    pub unsafe fn from_raw(ptr: *mut {}) -> Option<Self> {{ Self::from_ptr(ptr) }}\n", type_name);
        if (create) {
            std::string params, args;
            for (size_t i = 0; i < create->params.size(); ++i) {
                const auto &parameter = create->params[i];
                const std::string parameter_name =
                    parameter.name.empty() ? fmt::format("arg{}", i) : rust_field_ident(parameter.name);
                if (i != 0) {
                    params += ", ";
                    args += ", ";
                }
                params += fmt::format("{}: {}", parameter_name, p.field_type(parameter.type_id));
                args += parameter_name;
            }
            o.print("    /// Call `{}` and take ownership of the result.\n", create->name);
            o.print("    pub fn create({}) -> Option<Self> {{\n", params);
            o.print("        Self::from_ptr(amc_ffi!({}({})))\n", p.function_projection(*create), args);
            o.print("    }}\n");
        }
        o.print("    pub fn as_ptr(&self) -> *mut {} {{ self.ptr }}\n", type_name);
        o.print("    pub fn as_ref(&self) -> &{} {{ unsafe {{ &*self.ptr }} }}\n", type_name);
        o.print(
            "    pub fn into_raw(self) -> *mut {} {{ let ptr = self.ptr; core::mem::forget(self); ptr }}\n", type_name);
        // Method wrappers come from the explicit exposed-handle contract. The
        // thunk names are never parsed here: each method already points at an
        // ABI signature.
        if (const auto *exposed = p.exposed_for(record.type_id)) {
            for (const auto &method : exposed->methods) {
                const amc::Function *function = p.function_by_signature(method.abi);
                if (function == nullptr || function->params.empty()) continue;
                std::string method_name = rust_field_ident(method.name);
                if (method_name == "create"
                    || method_name == "destroy"
                    || method_name == "from_raw"
                    || method_name == "as_ptr"
                    || method_name == "as_ref"
                    || method_name == "into_raw")
                    continue;
                size_t same_name = 0;
                for (const auto &candidate : exposed->methods)
                    if (candidate.name == method.name) ++same_name;
                if (same_name > 1) {
                    const amc::Hash128 identity = amc::function_identity(*function);
                    method_name += fmt::format("_{:08x}", identity.lo);
                }
                std::string params, args;
                for (size_t i = 1; i < function->params.size(); ++i) {
                    const auto &parameter = function->params[i];
                    const std::string parameter_name =
                        parameter.name.empty() ? fmt::format("arg{}", i - 1) : rust_field_ident(parameter.name);
                    params += fmt::format(", {}: {}", parameter_name, p.field_type(parameter.type_id));
                    args += fmt::format(", {}", parameter_name);
                }
                const int return_index = p.index_of(function->return_type);
                const bool returns_void = return_index >= 0
                                       && p.m.types[static_cast<size_t>(return_index)].kind == amc::TypeKind::PRIMITIVE
                                       && (p.m.types[static_cast<size_t>(return_index)].primitive_abi & 0xffu)
                                              == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
                if (returns_void)
                    o.print("    pub fn {}(&mut self{}) {{ amc_ffi!({}(self.ptr{})); }}\n", method_name, params,
                        p.function_projection(*function), args);
                else
                    o.print("    pub fn {}(&mut self{}) -> {} {{ amc_ffi!({}(self.ptr{})) }}\n", method_name, params,
                        p.field_type(function->return_type), p.function_projection(*function), args);
            }
        }
        o.print("}}\n");
        o.print("impl Drop for {} {{\n    fn drop(&mut self) {{\n", wrapper);
        o.print("        if !self.ptr.is_null() {{ amc_ffi!({}(self.ptr)); }}\n", p.function_projection(*destroy));
        o.print("    }}\n}}\n");
    }
}

const amc::Field *find_visible_field(const amc::ABIModule &module, const amc::Type &type, const char *name) {
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const amc::Field &field = module.fields[type.field_begin + i];
        if ((field.flags & amc::field_base) == 0 && (field.flags & amc::field_bitfield) == 0 && field.name == name)
            return &field;
    }
    return nullptr;
}

const amc::Field *find_string_flags(const amc::ABIModule &module, const amc::Type &type);

std::string safe_wrapper_name(const Projector &p, amc::Hash128 id, bool borrowed = false) {
    for (const auto &lowering : p.m.lowerings) {
        if (lowering.type_id.lo != id.lo || lowering.type_id.hi != id.hi) continue;
        const auto kind = static_cast<amc::LoweringKind>(lowering.kind);
        if (kind != amc::LoweringKind::OWNER
            && kind != amc::LoweringKind::OWNED_STRING
            && kind != amc::LoweringKind::OWNED_SPAN)
            continue;
        const int index = p.index_of(id);
        if (index < 0) continue;
        const std::string raw_name = p.m.types[static_cast<size_t>(index)].name;
        std::string suffix = raw_name;
        std::string prefix;
        std::string wrapper_prefix;
        if (kind == amc::LoweringKind::OWNER) {
            prefix = "abix_owner_";
            wrapper_prefix = borrowed ? "BorrowedOwnerOf" : "OwnerOf";
        } else if (kind == amc::LoweringKind::OWNED_STRING) {
            prefix = raw_name.rfind("abix_owned_text_", 0) == 0 ? "abix_owned_text_" : "abix_owned_str";
            wrapper_prefix = "OwnedString";
        } else {
            prefix = "abix_owned_span_";
            wrapper_prefix = "OwnedSpan";
        }
        if (suffix.rfind(prefix, 0) == 0) suffix = suffix.substr(prefix.size());
        std::string pascal = pascal_ident(suffix);
        if (pascal.size() == 2 && pascal[0] == '_' && std::isdigit(static_cast<unsigned char>(pascal[1])))
            pascal.erase(0, 1);
        return wrapper_prefix + pascal;
    }
    return {};
}

// A returned owner handle is borrowed when the lowering contract says the
// interaction is BORROWED; otherwise it is an owned handle. Backends without a
// lowering sidecar keep the owned default.
bool returns_borrowed_owner(const Projector &p, const amc::Function &function) {
    if (p.lowering_result() == nullptr) return false;
    for (const auto &record : p.lowering_result()->ownership)
        if (record.abi == function.signature && record.interaction == amc::semantic::InteractionKind::RETURN)
            return record.ownership == amc::semantic::OwnershipKind::BORROWED;
    return false;
}

bool parameter_is_borrowed_owner(const Projector &p, const amc::Function &function, uint32_t index) {
    if (p.lowering_result() == nullptr) return false;
    for (const auto &record : p.lowering_result()->ownership)
        if (record.abi == function.signature
            && record.interaction == amc::semantic::InteractionKind::PARAM
            && record.index == index)
            return record.ownership == amc::semantic::OwnershipKind::BORROWED;
    return false;
}

void emit_owner_views(Output &o, const Projector &p) {
    if (p.m.lowerings.empty()) return;
    bool has_owned_string = false;
    for (const auto &lowering : p.m.lowerings)
        if (static_cast<amc::LoweringKind>(lowering.kind) == amc::LoweringKind::OWNED_STRING) {
            has_owned_string = true;
            break;
        }
    if (has_owned_string) {
        o.print(
            "\n/// Error returned by a generated owned-string view.\n"
            "#[derive(Clone, Copy, Debug, PartialEq, Eq)]\n"
            "#[non_exhaustive]\n"
            "pub enum OwnedStringViewError {{\n"
            "    /// The ABI view does not declare UTF-8 encoding.\n"
            "    Encoding,\n"
            "    /// A reserved byte or word is non-zero; the view is not valid.\n"
            "    Reserved,\n"
            "    /// The payload is not valid UTF-8.\n"
            "    Utf8(core::str::Utf8Error),\n"
            "}}\n"
            "impl core::fmt::Display for OwnedStringViewError {{\n"
            "    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {{\n"
            "        match self {{\n"
            "            Self::Encoding => f.write_str(\"owned string view is not UTF-8\"),\n"
            "            Self::Reserved => f.write_str(\"owned string view has a non-zero reserved field\"),\n"
            "            Self::Utf8(error) => core::fmt::Display::fmt(error, f),\n"
            "        }}\n"
            "    }}\n"
            "}}\n"
            "impl core::error::Error for OwnedStringViewError {{}}\n");
    }
    std::set<std::string> emitted;
    bool header = false;
    for (const auto &lowering : p.m.lowerings) {
        const auto kind = static_cast<amc::LoweringKind>(lowering.kind);
        if (kind != amc::LoweringKind::OWNER
            && kind != amc::LoweringKind::OWNED_STRING
            && kind != amc::LoweringKind::OWNED_SPAN)
            continue;
        const int index = p.index_of(lowering.type_id);
        if (index < 0) continue;
        const amc::Type &type = p.m.types[static_cast<size_t>(index)];
        const std::string raw_name = p.name_of(lowering.type_id);
        if (raw_name.empty() || !emitted.emplace(raw_name).second) continue;
        if (!header) {
            o.print(
                "\n// ABIX owner handles and owned views. BorrowedOwnerOf* proves a\n"
                "// borrowed handle and never destroys; OwnerOf* proves ownership and\n"
                "// destroys only through `destroy` or `LeaseGuard`; Owned* views own\n"
                "// their allocation and destroy on Drop.\n");
            o.print(
                "#[doc(hidden)]\n"
                "pub mod __amc_private {{\n"
                "    pub trait Sealed {{}}\n"
                "}}\n");
            header = true;
        }
        if (kind == amc::LoweringKind::OWNER) {
            const amc::Field *object = find_visible_field(p.m, type, "object");
            const amc::Field *mode = find_visible_field(p.m, type, "mode");
            const amc::Field *destroy = find_visible_field(p.m, type, "destroy");
            if (!object || !mode || !destroy) continue;
            const std::string null_destroy =
                p.field_type(destroy->type_id).rfind("Option<", 0) == 0 ? "None" : "core::ptr::null_mut()";
            std::string suffix = raw_name;
            const std::string prefix = "abix_owner_";
            if (suffix.rfind(prefix, 0) == 0) suffix = suffix.substr(prefix.size());
            const std::string wrapper = "OwnerOf" + pascal_ident(suffix);
            const std::string borrowed_wrapper = "BorrowedOwnerOf" + pascal_ident(suffix);
            const std::string payload = pascal_ident(suffix);
            const std::string object_type = p.field_type(object->type_id);
            const auto emit_common_accessors = [&](const std::string &name, bool mutable_access) {
                o.print("    pub fn as_ref(&self) -> Option<&{}> {{\n", payload);
                o.print(
                    "        if self.raw.object.is_null() {{ None }} else {{ Some(unsafe {{ &*(self.raw.object as "
                    "*const {}) }}) }}\n",
                    payload);
                o.print("    }}\n");
                if (mutable_access) {
                    o.print("    pub fn as_mut(&mut self) -> Option<&mut {}> {{\n", payload);
                    o.print(
                        "        if self.raw.object.is_null() {{ None }} else {{ Some(unsafe {{ &mut *(self.raw.object "
                        "as *mut {}) }}) }}\n",
                        payload);
                    o.print("    }}\n");
                }
                o.print("    pub fn object(&self) -> {} {{ self.raw.object }}\n", object_type);
                o.print("    pub fn module_instance(&self) -> u64 {{ self.raw.module_instance as u64 }}\n");
                o.print("    pub fn into_handle(self) -> {} {{\n", raw_name);
                o.print("        let this = core::mem::ManuallyDrop::new(self);\n");
                o.print("        unsafe {{ core::ptr::read(&this.raw) }}\n    }}\n");
                o.print("    /// Escape hatch: transfers the raw handle without validation.\n");
                o.print("    pub unsafe fn into_raw(self) -> {} {{ self.into_handle() }}\n", raw_name);
                o.print("}}\n");
                (void)name;
            };

            // Owned typestate: construction proves mode 1/2, destruction is
            // explicit or owned by LeaseGuard. Dropping the wrapper only leaks.
            o.print("#[must_use = \"owner handles must be destroyed or transferred explicitly\"]\n");
            o.print("pub struct {} {{\n    raw: {},\n}}\n", wrapper, raw_name);
            o.print("impl {} {{\n", wrapper);
            o.print("    pub fn from_handle(raw: {}) -> Option<Self> {{\n", raw_name);
            o.print(
                "        if raw.object.is_null() || (raw.mode != 1 && raw.mode != 2) || raw.destroy.is_null() {{\n");
            o.print("            None\n        }} else {{\n            Some(Self {{ raw }})\n        }}\n    }}\n");
            o.print("    /// Escape hatch: the caller must guarantee the raw handle is valid.\n");
            o.print("    pub unsafe fn from_raw(raw: {}) -> Option<Self> {{ Self::from_handle(raw) }}\n", raw_name);
            o.print("    /// Explicit destruction for an owned handle. The handle validates on\n");
            o.print("    /// construction and is nulled after this call, so repeated destruction\n");
            o.print("    /// is a no-op.\n");
            o.print("    ///\n");
            o.print("    /// # Safety\n");
            o.print("    /// The caller must hold the module lease for `module_instance` while\n");
            o.print("    /// this runs; prefer `LeaseGuard<Self>`, which proves the lease and\n");
            o.print("    /// calls this from `Drop`. The destroy entry must be\n");
            o.print("    /// `noexcept`/`nounwind`: an exception or panic must not cross the C ABI.\n");
            o.print("    pub unsafe fn destroy(&mut self) {{\n");
            o.print("        if !self.raw.object.is_null()\n");
            o.print("            && (self.raw.mode == 1 || self.raw.mode == 2)\n");
            o.print("            && !self.raw.destroy.is_null()\n        {{\n");
            o.print("            let destroy: unsafe extern \"C\" fn(*mut core::ffi::c_void) =\n");
            o.print("                unsafe {{ core::mem::transmute(self.raw.destroy) }};\n");
            o.print("            unsafe {{ destroy(self.raw.object); }}\n        }}\n");
            o.print("        self.raw.object = core::ptr::null_mut();\n");
            o.print("        self.raw.mode = 0;\n");
            o.print("        self.raw.destroy = {};\n", null_destroy);
            o.print("    }}\n");
            emit_common_accessors(wrapper, true);
            o.print("impl __amc_private::Sealed for {} {{}}\n", wrapper);
            o.print(
                "impl LeaseOwned for {} {{\n    fn destroy_handle(&mut self) {{ unsafe {{ self.destroy(); }} }}\n}}\n",
                wrapper);

            // Borrowed typestate: mode 0, no destroy rune and no Drop.
            o.print("#[must_use = \"borrowed owner handles must be transferred explicitly\"]\n");
            o.print("pub struct {} {{\n    raw: {},\n}}\n", borrowed_wrapper, raw_name);
            o.print("impl {} {{\n", borrowed_wrapper);
            o.print("    pub fn from_handle(raw: {}) -> Option<Self> {{\n", raw_name);
            o.print("        if raw.object.is_null() || raw.mode != 0 {{\n");
            o.print("            None\n        }} else {{\n            Some(Self {{ raw }})\n        }}\n    }}\n");
            o.print("    /// Escape hatch: the caller must guarantee the raw handle is valid.\n");
            o.print("    pub unsafe fn from_raw(raw: {}) -> Option<Self> {{ Self::from_handle(raw) }}\n", raw_name);
            emit_common_accessors(borrowed_wrapper, false);
        } else {
            const amc::Field *view = find_visible_field(p.m, type, "view");
            const amc::Field *owner = find_visible_field(p.m, type, "owner");
            if (!view || !owner) continue;
            std::string suffix = raw_name;
            const std::string prefix =
                kind == amc::LoweringKind::OWNED_STRING
                    ? (raw_name.rfind("abix_owned_text_", 0) == 0 ? "abix_owned_text_" : "abix_owned_str")
                    : "abix_owned_span_";
            if (suffix.rfind(prefix, 0) == 0) suffix = suffix.substr(prefix.size());
            std::string wrapper_suffix = pascal_ident(suffix);
            if (wrapper_suffix.size() == 2
                && wrapper_suffix[0] == '_'
                && std::isdigit(static_cast<unsigned char>(wrapper_suffix[1])))
                wrapper_suffix.erase(0, 1);
            const std::string wrapper =
                (kind == amc::LoweringKind::OWNED_STRING ? "OwnedString" : "OwnedSpan") + wrapper_suffix;
            const std::string view_type = p.field_type(view->type_id);
            o.print("#[must_use = \"owned views must be dropped or converted explicitly\"]\n");
            o.print("pub struct {} {{\n    raw: {},\n}}\n", wrapper, raw_name);
            o.print("impl {} {{\n", wrapper);
            o.print("    pub fn from_handle(raw: {}) -> Option<Self> {{\n", raw_name);
            o.print("        if raw.owner.object.is_null()\n");
            o.print("            || (raw.owner.mode != 1 && raw.owner.mode != 2)\n");
            o.print("            || raw.owner.destroy.is_null()\n        {{\n");
            o.print("            None\n        }} else {{\n            Some(Self {{ raw }})\n        }}\n    }}\n");
            o.print("    /// Escape hatch: the caller must guarantee the raw handle is valid.\n");
            o.print("    pub unsafe fn from_raw(raw: {}) -> Option<Self> {{ Self::from_handle(raw) }}\n", raw_name);
            o.print("    pub fn view(&self) -> &{} {{ &self.raw.view }}\n", view_type);
            o.print("    pub fn module_instance(&self) -> u64 {{ self.raw.owner.module_instance as u64 }}\n");
            const int view_index = p.index_of(view->type_id);
            const amc::Field *encoding = nullptr;
            const amc::Field *flags = nullptr;
            const amc::Field *data = nullptr;
            const amc::Field *length = nullptr;
            bool utf8_view = true;
            if (view_index >= 0) {
                const amc::Type &view_type_record = p.m.types[static_cast<size_t>(view_index)];
                encoding = find_visible_field(p.m, view_type_record, "encoding");
                flags = find_string_flags(p.m, view_type_record);
                data = find_visible_field(p.m, view_type_record, "data");
                length = find_visible_field(p.m, view_type_record, "len");
                utf8_view = view_type_record.string_encoding == 0 || view_type_record.name == "abix_str8";
            }
            if (data != nullptr && length != nullptr) {
                const int data_index = p.index_of(data->type_id);
                const std::string element = data_index >= 0
                                              ? p.pointer_pointee_rust(p.m.types[static_cast<size_t>(data_index)])
                                              : std::string("u8");
                if (kind == amc::LoweringKind::OWNED_STRING) {
                    o.print("    /// Borrowed bytes of the owned string; the length comes from the ABI view.\n");
                    o.print("    pub fn as_bytes(&self) -> &[{}] {{\n", element);
                    o.print("        let data = self.raw.{}.{}.cast::<{}>();\n", view->name, data->name, element);
                    o.print("        let len = self.raw.{}.{} as usize;\n", view->name, length->name);
                    o.print(
                        "        if data.is_null() || len == 0 {{ &[] }} else {{ unsafe {{ "
                        "core::slice::from_raw_parts(data, len) }} }}\n    }}\n");
                    if (!utf8_view) {
                        // Non-UTF-8 typed owned views expose bytes only. A
                        // &str would either fail at runtime or, worse, decode
                        // a byte-compatible payload with the wrong semantics.
                    } else if (encoding != nullptr && flags != nullptr) {
                        // ABI-SPEC requires a UTF-8 view to carry encoding 0
                        // and zero flag bits. `from_utf8` alone would accept a
                        // differently encoded payload whose bytes happen to be
                        // valid UTF-8, so refuse the view before reading it.
                        o.print("    /// Validated UTF-8 view of the owned string. Rejects a non-UTF-8\n");
                        o.print("    /// encoding tag and a non-zero flags field before checking the payload.\n");
                        o.print("    pub fn as_str(&self) -> Result<&str, OwnedStringViewError> {{\n");
                        o.print("        if self.raw.{}.{} != 0 {{ return Err(OwnedStringViewError::Encoding); }}\n",
                            view->name, encoding->name);
                        o.print("        if self.raw.{}.{} != 0 {{ return Err(OwnedStringViewError::Reserved); }}\n",
                            view->name, flags->name);
                        o.print("        core::str::from_utf8(self.as_bytes()).map_err(OwnedStringViewError::Utf8)\n");
                        o.print("    }}\n");
                    } else {
                        o.print("    /// Validated UTF-8 view of the owned string.\n");
                        o.print(
                            "    pub fn as_str(&self) -> Result<&str, core::str::Utf8Error> {{ "
                            "core::str::from_utf8(self.as_bytes()) }}\n");
                    }
                } else {
                    o.print("    /// Borrowed elements of the owned span; the length comes from the ABI view.\n");
                    o.print("    pub fn as_slice(&self) -> &[{}] {{\n", element);
                    o.print("        let data = self.raw.view.{}.cast::<{}>();\n", data->name, element);
                    o.print("        let len = self.raw.view.{} as usize;\n", length->name);
                    o.print(
                        "        if data.is_null() || len == 0 {{ &[] }} else {{ unsafe {{ "
                        "core::slice::from_raw_parts(data, len) }} }}\n    }}\n");
                    o.print("    pub fn len(&self) -> usize {{ self.raw.view.{} as usize }}\n", length->name);
                    o.print("    pub fn is_empty(&self) -> bool {{ self.len() == 0 }}\n");
                }
            }
            o.print("    pub fn into_handle(self) -> {} {{\n", raw_name);
            o.print("        let this = core::mem::ManuallyDrop::new(self);\n");
            o.print("        unsafe {{ core::ptr::read(&this.raw) }}\n    }}\n");
            o.print("    /// Escape hatch: transfers the raw handle without validation.\n");
            o.print("    pub unsafe fn into_raw(self) -> {} {{ self.into_handle() }}\n", raw_name);
            o.print("    fn release(&mut self) {{\n");
            o.print("        if !self.raw.owner.destroy.is_null()\n");
            o.print("            && (self.raw.owner.mode == 1 || self.raw.owner.mode == 2)\n        {{\n");
            o.print("            let destroy: unsafe extern \"C\" fn(*mut core::ffi::c_void) =\n");
            o.print("                unsafe {{ core::mem::transmute(self.raw.owner.destroy) }};\n");
            o.print(
                "            if !self.raw.owner.object.is_null() {{ unsafe {{ destroy(self.raw.owner.object); }} }}\n");
            o.print("        }}\n        self.raw.owner.object = core::ptr::null_mut();\n");
            o.print("        self.raw.owner.mode = 0;\n");
            o.print("        self.raw.owner.destroy = core::ptr::null_mut();\n    }}\n}}\n");
            o.print("impl Drop for {} {{\n    fn drop(&mut self) {{ self.release(); }}\n}}\n", wrapper);
            o.print("impl __amc_private::Sealed for {} {{}}\n", wrapper);
            o.print("impl LeaseOwned for {} {{\n    fn destroy_handle(&mut self) {{ self.release(); }}\n}}\n", wrapper);
        }
    }
}

bool has_owner_views(const Projector &p) {
    for (const auto &lowering : p.m.lowerings) {
        const auto kind = static_cast<amc::LoweringKind>(lowering.kind);
        if (kind != amc::LoweringKind::OWNER
            && kind != amc::LoweringKind::OWNED_STRING
            && kind != amc::LoweringKind::OWNED_SPAN)
            continue;
        if (p.index_of(lowering.type_id) >= 0) return true;
    }
    return false;
}

void emit_lease_guard(Output &o, const Projector &p) {
    if (!has_owner_views(p)) return;

    std::string source = R"rust(
// ABIX lease C ABI v1. The layout and status facts are generated from
// ABIX_LEASE_API_JSON / CABI/OwnerLease.h; the declaration itself is projected once
// into the language binding.
#[allow(non_camel_case_types)]
pub mod amc_lease {
    #[allow(non_camel_case_types)]
    pub type abix_lease_registry = core::ffi::c_void;
    #[allow(non_camel_case_types)]
    pub type abix_lease = u64;
    #[allow(non_camel_case_types)]
    pub type abix_module_instance = u64;
    #[allow(non_camel_case_types)]
    pub type abix_status = i32;

    pub const ABIX_SUCCESS: abix_status = @LEASE_SUCCESS@;
    pub const ABIX_ERROR_INVALID: abix_status = @LEASE_ERROR_INVALID@;
    pub const ABIX_ERROR_NOT_FOUND: abix_status = @LEASE_ERROR_NOT_FOUND@;
    pub const ABIX_ERROR_STALE_HANDLE: abix_status = @LEASE_ERROR_STALE_HANDLE@;
    pub const ABIX_ERROR_BUSY: abix_status = @LEASE_ERROR_BUSY@;
    pub const ABIX_ERROR_UNLOADING: abix_status = @LEASE_ERROR_UNLOADING@;
    pub const ABIX_LEASE_INVALID: abix_lease = 0;
    pub const ABIX_LEASE_API_VERSION: u32 = @LEASE_API_VERSION@;

    #[repr(C)]
    #[derive(Clone, Copy)]
    #[allow(non_camel_case_types)]
    pub struct abix_lease_api {
        pub abi_version: u32,
        pub struct_size: u32,
        pub host_context: *mut core::ffi::c_void,
        pub registry_create: Option<
            unsafe extern "C" fn(*mut core::ffi::c_void, *mut *mut abix_lease_registry) -> abix_status,
        >,
        pub registry_destroy: Option<
            unsafe extern "C" fn(*mut core::ffi::c_void, *mut abix_lease_registry) -> abix_status,
        >,
        pub acquire: Option<
            unsafe extern "C" fn(
                *mut core::ffi::c_void,
                *mut abix_lease_registry,
                abix_module_instance,
                *mut abix_lease,
            ) -> abix_status,
        >,
        pub release: Option<
            unsafe extern "C" fn(*mut core::ffi::c_void, *mut abix_lease_registry, abix_lease),
        >,
    }

    const _: () = assert!(core::mem::size_of::<abix_lease_api>() == @LEASE_SIZE@);
    const _: () = assert!(core::mem::align_of::<abix_lease_api>() == @LEASE_ALIGN@);
    const _: () = assert!(core::mem::offset_of!(abix_lease_api, abi_version) == @LEASE_ABI_VERSION_OFFSET@);
    const _: () = assert!(core::mem::offset_of!(abix_lease_api, struct_size) == @LEASE_STRUCT_SIZE_OFFSET@);
    const _: () = assert!(core::mem::offset_of!(abix_lease_api, host_context) == @LEASE_HOST_CONTEXT_OFFSET@);
    const _: () = assert!(core::mem::offset_of!(abix_lease_api, registry_create) == @LEASE_REGISTRY_CREATE_OFFSET@);
    const _: () = assert!(core::mem::offset_of!(abix_lease_api, registry_destroy) == @LEASE_REGISTRY_DESTROY_OFFSET@);
    const _: () = assert!(core::mem::offset_of!(abix_lease_api, acquire) == @LEASE_ACQUIRE_OFFSET@);
    const _: () = assert!(core::mem::offset_of!(abix_lease_api, release) == @LEASE_RELEASE_OFFSET@);
}

pub use amc_lease::{
    abix_lease, abix_lease_api, abix_lease_registry, abix_module_instance, abix_status, ABIX_ERROR_BUSY,
    ABIX_ERROR_INVALID, ABIX_ERROR_NOT_FOUND, ABIX_ERROR_STALE_HANDLE, ABIX_ERROR_UNLOADING, ABIX_LEASE_API_VERSION,
    ABIX_LEASE_INVALID, ABIX_SUCCESS,
};

/// Owner wrappers a `LeaseGuard` can hold. `destroy_handle` destroys the
/// owner before the guard releases the module lease; borrowed handles do not
/// implement it, so `LeaseGuard<BorrowedOwnerOf*>` does not type-check.
pub trait LeaseOwned: __amc_private::Sealed {
    fn destroy_handle(&mut self);
}

/// Releases a lease unless disarmed. `acquire`/`adopt` use it while calling
/// user code, so a panic cannot leak the lease token.
struct LeaseReleaseGuard {
    api: *const abix_lease_api,
    registry: *mut abix_lease_registry,
    lease: abix_lease,
}

impl LeaseReleaseGuard {
    fn disarm(&mut self) {
        self.lease = ABIX_LEASE_INVALID;
    }
}

impl Drop for LeaseReleaseGuard {
    fn drop(&mut self) {
        if self.lease == ABIX_LEASE_INVALID || self.api.is_null() || self.registry.is_null() {
            self.lease = ABIX_LEASE_INVALID;
            return;
        }
        unsafe {
            if let Some(release) = (*self.api).release {
                release((*self.api).host_context, self.registry, self.lease);
            }
        }
        self.lease = ABIX_LEASE_INVALID;
    }
}

/// Lease-aware owner guard: acquire -> create -> destroy -> release.
///
/// The consumer supplies the Host function table and registry. Dropping the
/// guard destroys the owner first, then releases the lease. It is move-only and
/// deliberately not `Clone`.
#[must_use = "LeaseGuard releases the module lease on drop"]
pub struct LeaseGuard<O: LeaseOwned> {
    owner: Option<O>,
    api: *const abix_lease_api,
    registry: *mut abix_lease_registry,
    lease: abix_lease,
}

impl<O: LeaseOwned> LeaseGuard<O> {
    pub unsafe fn acquire<F>(
        api: *const abix_lease_api,
        registry: *mut abix_lease_registry,
        module: abix_module_instance,
        create: F,
    ) -> Option<Self>
    where
        F: FnOnce() -> Option<O>,
    {
        if !Self::valid_api(api) || registry.is_null() {
            return None;
        }
        let acquire = (*api).acquire?;
        let mut lease = ABIX_LEASE_INVALID;
        if acquire((*api).host_context, registry, module, &mut lease) != ABIX_SUCCESS
            || lease == ABIX_LEASE_INVALID
        {
            return None;
        }
        let token = lease;
        let mut release = LeaseReleaseGuard {
            api,
            registry,
            lease: token,
        };
        match create() {
            Some(owner) => {
                release.disarm();
                Some(Self {
                    owner: Some(owner),
                    api,
                    registry,
                    lease: token,
                })
            }
            None => None,
        }
    }

    pub unsafe fn adopt(
        api: *const abix_lease_api,
        registry: *mut abix_lease_registry,
        lease: abix_lease,
        owner: Option<O>,
    ) -> Option<Self> {
        if !Self::valid_api(api) || registry.is_null() || lease == ABIX_LEASE_INVALID {
            Self::release_lease(api, registry, lease);
            return None;
        }
        let owner = match owner {
            Some(owner) => owner,
            None => {
                Self::release_lease(api, registry, lease);
                return None;
            }
        };
        let mut release = LeaseReleaseGuard {
            api,
            registry,
            lease,
        };
        release.disarm();
        Some(Self {
            owner: Some(owner),
            api,
            registry,
            lease,
        })
    }

    pub fn owner(&self) -> &O {
        self.owner.as_ref().expect("LeaseGuard owner")
    }

    pub fn lease(&self) -> abix_lease {
        self.lease
    }

    pub fn is_valid(&self) -> bool {
        self.owner.is_some() && self.lease != ABIX_LEASE_INVALID
    }

    fn valid_api(api: *const abix_lease_api) -> bool {
        if api.is_null() {
            return false;
        }
        let api = unsafe { &*api };
        api.abi_version == ABIX_LEASE_API_VERSION
            && api.struct_size as usize >= core::mem::size_of::<abix_lease_api>()
            && api.acquire.is_some()
            && api.release.is_some()
    }

    unsafe fn release_lease(
        api: *const abix_lease_api,
        registry: *mut abix_lease_registry,
        lease: abix_lease,
    ) {
        if !Self::valid_api(api) || registry.is_null() || lease == ABIX_LEASE_INVALID {
            return;
        }
        if let Some(release) = (*api).release {
            release((*api).host_context, registry, lease);
        }
    }
}

impl<O: LeaseOwned> Drop for LeaseGuard<O> {
    fn drop(&mut self) {
        // Release through a guard so an owner's Drop cannot skip the lease
        // release if it unwinds.
        let _release = LeaseReleaseGuard {
            api: self.api,
            registry: self.registry,
            lease: self.lease,
        };
        self.lease = ABIX_LEASE_INVALID;
        if let Some(mut owner) = self.owner.take() {
            owner.destroy_handle();
        }
        self.api = core::ptr::null();
        self.registry = core::ptr::null_mut();
    }
}

/// Error returned by the safe lease API.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum LeaseError {
    InvalidApi,
    InvalidRegistry,
    AcquireFailed(abix_status),
    CreateFailed,
}

impl core::fmt::Display for LeaseError {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        match self {
            Self::InvalidApi => f.write_str("invalid ABIX lease API"),
            Self::InvalidRegistry => f.write_str("invalid ABIX lease registry"),
            Self::AcquireFailed(status) => core::write!(f, "ABIX lease acquire failed with status {}", status),
            Self::CreateFailed => f.write_str("owner creation failed"),
        }
    }
}

impl core::error::Error for LeaseError {}

/// Validated lease Host for safe consumers.
///
/// The application supplies an already-validated C ABI table and registry;
/// `LeaseHost` never creates one. Both must stay alive for the rest of the
/// process because guards release through their addresses on drop.
pub struct LeaseHost {
    api: &'static abix_lease_api,
    registry: core::ptr::NonNull<abix_lease_registry>,
}

impl LeaseHost {
    pub fn new(
        api: &'static abix_lease_api,
        registry: core::ptr::NonNull<abix_lease_registry>,
    ) -> Result<Self, LeaseError> {
        Self::validate(api)?;
        Ok(Self { api, registry })
    }

    /// Escape hatch: `api` and `registry` must remain valid for the rest of
    /// the process; a dangling address makes the safe methods unsound.
    pub unsafe fn from_raw(
        api: *const abix_lease_api,
        registry: *mut abix_lease_registry,
    ) -> Result<Self, LeaseError> {
        if api.is_null() {
            return Err(LeaseError::InvalidApi);
        }
        let api = &*api;
        Self::validate(api)?;
        let registry = core::ptr::NonNull::new(registry).ok_or(LeaseError::InvalidRegistry)?;
        Ok(Self { api, registry })
    }

    pub fn api(&self) -> &'static abix_lease_api {
        self.api
    }

    pub fn guard<O: LeaseOwned, F>(
        &self,
        module: abix_module_instance,
        create: F,
    ) -> Result<LeaseGuard<O>, LeaseError>
    where
        F: FnOnce() -> Option<O>,
    {
        let acquire = self.api.acquire.ok_or(LeaseError::InvalidApi)?;
        let mut lease = ABIX_LEASE_INVALID;
        let status = unsafe {
            acquire(
                self.api.host_context,
                self.registry.as_ptr(),
                module,
                &mut lease,
            )
        };
        if status != ABIX_SUCCESS || lease == ABIX_LEASE_INVALID {
            return Err(LeaseError::AcquireFailed(status));
        }
        let token = lease;
        let mut release = LeaseReleaseGuard {
            api: self.api as *const abix_lease_api,
            registry: self.registry.as_ptr(),
            lease: token,
        };
        match create() {
            Some(owner) => {
                release.disarm();
                Ok(LeaseGuard {
                    owner: Some(owner),
                    api: self.api as *const abix_lease_api,
                    registry: self.registry.as_ptr(),
                    lease: token,
                })
            }
            None => Err(LeaseError::CreateFailed),
        }
    }

    fn validate(api: &abix_lease_api) -> Result<(), LeaseError> {
        if api.abi_version != ABIX_LEASE_API_VERSION
            || (api.struct_size as usize) < core::mem::size_of::<abix_lease_api>()
            || api.acquire.is_none()
            || api.release.is_none()
        {
            return Err(LeaseError::InvalidApi);
        }
        Ok(())
    }
}
)rust";

    const auto substitute = [&](const char *token, auto value) {
        const std::string text = std::to_string(value);
        size_t position = 0;
        while ((position = source.find(token, position)) != std::string::npos) {
            source.replace(position, std::string(token).size(), text);
            position += text.size();
        }
    };
    substitute("@LEASE_SUCCESS@", AMC_ABIX_LEASE_SUCCESS);
    substitute("@LEASE_ERROR_INVALID@", AMC_ABIX_LEASE_ERROR_INVALID);
    substitute("@LEASE_ERROR_NOT_FOUND@", AMC_ABIX_LEASE_ERROR_NOT_FOUND);
    substitute("@LEASE_ERROR_STALE_HANDLE@", AMC_ABIX_LEASE_ERROR_STALE_HANDLE);
    substitute("@LEASE_ERROR_BUSY@", AMC_ABIX_LEASE_ERROR_BUSY);
    substitute("@LEASE_ERROR_UNLOADING@", AMC_ABIX_LEASE_ERROR_UNLOADING);
    substitute("@LEASE_API_VERSION@", AMC_ABIX_LEASE_API_VERSION);
    substitute("@LEASE_SIZE@", AMC_ABIX_LEASE_API_SIZE);
    substitute("@LEASE_ALIGN@", AMC_ABIX_LEASE_API_ALIGN);
    substitute("@LEASE_ABI_VERSION_OFFSET@", AMC_ABIX_LEASE_ABI_VERSION_OFFSET);
    substitute("@LEASE_STRUCT_SIZE_OFFSET@", AMC_ABIX_LEASE_STRUCT_SIZE_OFFSET);
    substitute("@LEASE_HOST_CONTEXT_OFFSET@", AMC_ABIX_LEASE_HOST_CONTEXT_OFFSET);
    substitute("@LEASE_REGISTRY_CREATE_OFFSET@", AMC_ABIX_LEASE_REGISTRY_CREATE_OFFSET);
    substitute("@LEASE_REGISTRY_DESTROY_OFFSET@", AMC_ABIX_LEASE_REGISTRY_DESTROY_OFFSET);
    substitute("@LEASE_ACQUIRE_OFFSET@", AMC_ABIX_LEASE_ACQUIRE_OFFSET);
    substitute("@LEASE_RELEASE_OFFSET@", AMC_ABIX_LEASE_RELEASE_OFFSET);
    o.print("{}", source);
}

struct BorrowedView {
    enum class Kind {
        None,
        Utf8,    // &str
        Bytes,   // &[u8], a non-UTF-8 8-bit encoding
        Units,   // &[u16] / &[u32]
        Slice    // &[T] from an abix_span
    } kind = Kind::None;
    std::string raw_name;
    std::string element;
    std::string data_field;
    std::string data_type;
    std::string len_field;
    std::string len_type;
    std::string encoding_field;
    std::string flags_field;
    uint32_t encoding = 0;
    uint32_t unit_width = 1;
};

inline uint32_t encoding_unit_width(uint32_t encoding) {
    switch (encoding) {
        case 1:
        case 2:  return 2;
        case 3:
        case 4:  return 4;
        default: return 1;
    }
}

inline std::string unit_type(uint32_t width) {
    if (width == 2) return "u16";
    if (width == 4) return "u32";
    return "u8";
}

const amc::Field *find_string_flags(const amc::ABIModule &module, const amc::Type &type) {
    if (const auto *field = find_visible_field(module, type, "flags")) return field;
    return find_visible_field(module, type, "reserved");
}

// ABIX-STD borrowed boundary types can be rebuilt from safe Rust borrows:
// `&str` -> abix_str8 and `&[T]` -> abix_span_<T>. Anything else keeps the
// raw unsafe contract.
BorrowedView borrowed_view(const Projector &p, amc::Hash128 id) {
    BorrowedView view;
    const int index = p.index_of(id);
    if (index < 0) return view;
    const amc::Type &type = p.m.types[static_cast<size_t>(index)];
    if (type.kind != amc::TypeKind::RECORD) return view;
    const bool is_typed_text = type.string_encoding != amc::string_encoding_absent;
    const bool is_dynamic_utf8 = type.name == "abix_str8";
    const bool is_string = is_typed_text || is_dynamic_utf8;
    const bool is_slice = type.name.rfind("abix_span_", 0) == 0;
    if (!is_string && !is_slice) return view;
    const amc::Field *data = find_visible_field(p.m, type, "data");
    const amc::Field *len = find_visible_field(p.m, type, "len");
    if (data == nullptr || len == nullptr) return view;
    view.raw_name = type.name;
    view.data_field = data->name;
    view.data_type = p.field_type(data->type_id);
    view.len_field = len->name;
    view.len_type = p.field_type(len->type_id);
    const int data_index = p.index_of(data->type_id);
    if (data_index < 0) return view;
    view.element = p.pointer_pointee_rust(p.m.types[static_cast<size_t>(data_index)]);
    if (is_string) {
        const amc::Field *encoding = find_visible_field(p.m, type, "encoding");
        const amc::Field *flags = find_string_flags(p.m, type);
        if (encoding == nullptr || flags == nullptr) return view;
        view.encoding = is_typed_text ? type.string_encoding : 0;
        if (!amc::string_encoding_is_known(view.encoding)) return view;
        view.unit_width = encoding_unit_width(view.encoding);
        view.encoding_field = encoding->name;
        view.flags_field = flags->name;
        if (view.encoding == 0) {
            view.kind = BorrowedView::Kind::Utf8;
        } else if (view.unit_width == 1) {
            view.kind = BorrowedView::Kind::Bytes;
        } else {
            view.kind = BorrowedView::Kind::Units;
        }
    } else {
        view.kind = BorrowedView::Kind::Slice;
    }
    return view;
}

void emit_safe_facade(Output &o, const Projector &p) {
    struct SafeParam {
        std::string name;
        std::string type;
        std::string arg;
        std::string prelude;
    };
    struct SafeFunction {
        const amc::Function *function = nullptr;
        std::vector<SafeParam> params;
        std::string return_type;
        std::string wrapper_return;
        bool returns_void = false;
    };
    std::vector<SafeFunction> functions;
    std::vector<std::string> reexports;
    for (const auto &function : p.m.functions) {
        if (function.owner_type.lo != 0 || function.owner_type.hi != 0) continue;
        SafeFunction entry;
        entry.function = &function;
        entry.returns_void = false;
        bool has_wrapper = false;
        bool eligible = true;
        for (size_t i = 0; i < function.params.size(); ++i) {
            const auto &parameter = function.params[i];
            const std::string parameter_name =
                parameter.name.empty() ? fmt::format("arg{}", i) : rust_field_ident(parameter.name);
            const std::string wrapper = safe_wrapper_name(
                p, parameter.type_id, parameter_is_borrowed_owner(p, function, static_cast<uint32_t>(i)));
            if (!wrapper.empty()) {
                entry.params.push_back({parameter_name, wrapper, parameter_name + ".into_handle()", {}});
                has_wrapper = true;
                continue;
            }
            if (p.is_safe_value(parameter.type_id)) {
                entry.params.push_back({parameter_name, p.field_type(parameter.type_id), parameter_name, {}});
                continue;
            }
            const std::string borrow = p.borrowed_ref_type(parameter.type_id);
            if (!borrow.empty()) {
                entry.params.push_back({parameter_name, borrow, parameter_name, {}});
                has_wrapper = true;
                continue;
            }
            const BorrowedView view = borrowed_view(p, parameter.type_id);
            if (view.kind != BorrowedView::Kind::None) {
                std::string prelude = "let "
                                    + parameter_name
                                    + "_view = "
                                    + view.raw_name
                                    + " { "
                                    + view.data_field
                                    + ": "
                                    + parameter_name
                                    + ".as_ptr() as "
                                    + view.data_type
                                    + ", "
                                    + view.len_field
                                    + ": "
                                    + parameter_name
                                    + ".len() as "
                                    + view.len_type;
                if (view.kind == BorrowedView::Kind::Utf8
                    || view.kind == BorrowedView::Kind::Bytes
                    || view.kind == BorrowedView::Kind::Units) {
                    prelude += ", "
                             + view.encoding_field
                             + ": "
                             + fmt::to_string(view.encoding)
                             + ", "
                             + view.flags_field
                             + ": 0";
                }
                prelude += " };";
                std::string type;
                switch (view.kind) {
                    case BorrowedView::Kind::Utf8:  type = "&str"; break;
                    case BorrowedView::Kind::Bytes: type = "&[" + unit_type(view.unit_width) + "]"; break;
                    case BorrowedView::Kind::Units: type = "&[" + unit_type(view.unit_width) + "]"; break;
                    case BorrowedView::Kind::Slice: type = "&[" + view.element + "]"; break;
                    case BorrowedView::Kind::None:  break;
                }
                entry.params.push_back({parameter_name, type, parameter_name + "_view", prelude});
                has_wrapper = true;
                continue;
            }
            eligible = false;
            break;
        }
        if (!eligible) continue;
        const int return_index = p.index_of(function.return_type);
        if (return_index >= 0) {
            const amc::Type &result = p.m.types[static_cast<size_t>(return_index)];
            entry.returns_void =
                result.kind == amc::TypeKind::PRIMITIVE
                && (result.primitive_abi & 0xffu) == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
        }
        if (!entry.returns_void) {
            const std::string wrapper = safe_wrapper_name(p, function.return_type, returns_borrowed_owner(p, function));
            if (!wrapper.empty()) {
                entry.wrapper_return = wrapper;
                entry.return_type = wrapper;
                has_wrapper = true;
            } else if (p.is_safe_value(function.return_type)) {
                entry.return_type = p.field_type(function.return_type);
            } else {
                continue;
            }
        }
        if (!has_wrapper) {
            if (p.is_safe_function(function)) reexports.push_back(p.function_projection(function));
            continue;
        }
        functions.push_back(std::move(entry));
    }
    if (functions.empty() && reexports.empty()) return;

    o.print("\n// Safe facade: the public surface avoids raw handles and unsafe blocks.\n");
    o.print("pub mod safe {{\n    use super::*;\n");
    if (!reexports.empty()) {
        o.print("    pub use super::{{");
        for (size_t i = 0; i < reexports.size(); ++i) {
            if (i != 0) o.print(", ");
            o.print("{}", reexports[i]);
        }
        o.print("}};\n");
    }
    if (has_owner_views(p)) o.print("    pub use super::{{LeaseError, LeaseGuard, LeaseHost}};\n");
    if (!functions.empty())
        o.print(
            "    #[derive(Debug, Clone, Copy, PartialEq, Eq)]\n"
            "    #[non_exhaustive]\n"
            "    pub enum OwnerError {{ InvalidHandle }}\n"
            "    impl core::fmt::Display for OwnerError {{\n"
            "        fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {{\n"
            "            f.write_str(\"owner handle failed validation\")\n"
            "        }}\n"
            "    }}\n"
            "    impl core::error::Error for OwnerError {{}}\n");
    for (const auto &entry : functions) {
        const amc::Function &function = *entry.function;
        const std::string name = p.function_projection(function);
        o.print("    /// Safe wrapper for `{}`: raw pointers stay hidden and owners are validated.\n", function.name);
        o.print("    #[inline]\n    pub fn {}(", name);
        for (size_t i = 0; i < entry.params.size(); ++i) {
            if (i != 0) o.print(", ");
            o.print("{}: {}", entry.params[i].name, entry.params[i].type);
        }
        o.print(")");
        if (entry.wrapper_return.empty() && !entry.returns_void) o.print(" -> {}", entry.return_type);
        if (!entry.wrapper_return.empty()) o.print(" -> Result<{}, OwnerError>", entry.wrapper_return);
        o.print(" {{\n");
        for (const auto &param : entry.params)
            if (!param.prelude.empty()) o.print("        {}\n", param.prelude);
        o.print("        ");
        std::string args;
        for (size_t i = 0; i < entry.params.size(); ++i) {
            if (i != 0) args += ", ";
            args += entry.params[i].arg;
        }
        if (!entry.wrapper_return.empty()) {
            o.print("{}::from_handle(unsafe {{ super::{}({}) }}).ok_or(OwnerError::InvalidHandle)\n",
                entry.wrapper_return, name, args);
        } else if (entry.returns_void) {
            o.print("unsafe {{ super::{}({}) }};\n", name, args);
        } else {
            o.print("unsafe {{ super::{}({}) }}\n", name, args);
        }
        o.print("    }}\n");
    }
    o.print("}}\n");
}

void emit_capability_contracts(Output &o, const Projector &p) {
    if (p.m.interfaces.empty()) return;
    o.print("\n// Interface capability contracts: identity, version, slots and signatures.\n");
    o.print("pub mod capabilities {{\n");
    o.print("    #[derive(Clone, Copy)]\n");
    o.print(
        "    pub struct Method {{\n        pub name: &'static str,\n        pub slot: u32,\n"
        "        pub signature_lo: u64,\n        pub signature_hi: u64,\n    }}\n");
    o.print("    #[derive(Clone, Copy)]\n");
    o.print(
        "    pub struct Contract {{\n        pub name: &'static str,\n        pub id_lo: u64,\n"
        "        pub id_hi: u64,\n        pub version: u32,\n        pub methods: &'static [Method],\n    }}\n");
    std::vector<std::string> names;
    for (const auto &record : p.m.interfaces) {
        std::vector<const amc::InterfaceMethod *> by_slot;
        for (uint32_t i = 0; i < record.method_count; ++i) {
            const auto &method = p.m.interface_methods[record.method_begin + i];
            if (method.slot >= by_slot.size()) by_slot.resize(method.slot + 1, nullptr);
            by_slot[method.slot] = &method;
        }
        const std::string constant = rust_const_ident(record.name) + "_CONTRACT";
        names.push_back(constant);
        o.print("    pub const {}: Contract = Contract {{\n", constant);
        o.print("        name: {},\n", rust_string(record.name));
        o.print("        id_lo: 0x{:x},\n        id_hi: 0x{:x},\n", record.id.lo, record.id.hi);
        o.print("        version: {},\n", record.version);
        o.print("        methods: &[\n");
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            o.print("            Method {{ name: {}, slot: {}, signature_lo: 0x{:x}, signature_hi: 0x{:x} }},\n",
                rust_string(method->name), method->slot, method->signature.lo, method->signature.hi);
        }
        o.print("        ],\n    }};\n");
    }
    o.print("    pub const ALL: &[Contract] = &[\n");
    for (const auto &name : names)
        o.print("        {},\n", name);
    o.print("    ];\n}}\n");
}

void emit_interface_proxies(Output &o, const Projector &p) {
    if (p.m.interfaces.empty()) return;
    o.print("\n// Interface proxies: bind-time version/slot/signature validation.\n");
    o.print("#[repr(C)]\n#[derive(Clone, Copy)]\n");
    o.print(
        "pub struct InterfaceMethodEntry {{\n    pub signature_lo: u64,\n    pub signature_hi: u64,\n"
        "    pub entry: usize,\n    pub slot: u32,\n    pub flags: u32,\n}}\n");
    o.print("#[derive(Clone, Copy, PartialEq, Eq, Debug)]\n");
    o.print("#[non_exhaustive]\n");
    o.print(
        "pub enum BindError {{\n    InterfaceNotFound,\n    VersionMismatch,\n    MethodMissing,\n"
        "    SignatureMismatch,\n}}\n");
    o.print("impl core::fmt::Display for BindError {{\n");
    o.print("    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {{\n");
    o.print("        f.write_str(match self {{\n");
    o.print("            Self::InterfaceNotFound => \"interface not found\",\n");
    o.print("            Self::VersionMismatch => \"interface version mismatch\",\n");
    o.print("            Self::MethodMissing => \"interface method missing\",\n");
    o.print("            Self::SignatureMismatch => \"interface method signature mismatch\",\n");
    o.print("        }})\n    }}\n}}\n");
    o.print("impl core::error::Error for BindError {{}}\n");
    o.print("/// Opaque module/loader lease held by an interface proxy.\n");
    o.print("pub struct InterfaceLease {{\n    raw: *mut core::ffi::c_void,\n");
    o.print("    release: unsafe extern \"C\" fn(*mut core::ffi::c_void),\n}}\n");
    o.print("impl InterfaceLease {{\n");
    o.print("    /// The caller must pass a token whose release function keeps the\n");
    o.print("    /// module alive until the proxy is dropped.\n");
    o.print("    pub unsafe fn from_raw(raw: *mut core::ffi::c_void,\n");
    o.print("        release: unsafe extern \"C\" fn(*mut core::ffi::c_void)) -> Self {{\n");
    o.print("        Self {{ raw, release }}\n    }}\n}}\n");
    o.print("impl Drop for InterfaceLease {{\n    fn drop(&mut self) {{\n");
    o.print("        unsafe {{ (self.release)(self.raw); }}\n    }}\n}}\n");
    for (const auto &record : p.m.interfaces) {
        std::vector<const amc::InterfaceMethod *> by_slot;
        for (uint32_t i = 0; i < record.method_count; ++i) {
            const auto &method = p.m.interface_methods[record.method_begin + i];
            if (method.slot >= by_slot.size()) by_slot.resize(method.slot + 1, nullptr);
            by_slot[method.slot] = &method;
        }
        const std::string type = pascal_ident(record.name) + "Proxy";
        o.print("\npub struct {} {{\n    object: *mut core::ffi::c_void,\n", type);
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            std::string params = "*mut core::ffi::c_void";
            for (size_t i = method->parameters.empty() ? 0 : 1; i < method->parameters.size(); ++i)
                params += ", " + p.field_type(method->parameters[i].type_id);
            const int return_index = p.index_of(method->return_type);
            const bool returns_void = return_index >= 0
                                   && p.m.types[static_cast<size_t>(return_index)].kind == amc::TypeKind::PRIMITIVE
                                   && (p.m.types[static_cast<size_t>(return_index)].primitive_abi & 0xffu)
                                          == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
            o.print("    {}: unsafe extern \"C\" fn({}){},\n", rust_field_ident(method->name), params,
                returns_void ? "" : " -> " + p.field_type(method->return_type));
        }
        o.print("    lease: Option<InterfaceLease>,\n}}\n");

        o.print("impl {} {{\n", type);
        o.print("    pub const ID_LO: u64 = 0x{:x};\n    pub const ID_HI: u64 = 0x{:x};\n", record.id.lo, record.id.hi);
        o.print("    pub const VERSION: u32 = {};\n", record.version);
        o.print("    const SLOT_CAPACITY: usize = {};\n", by_slot.size());
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            o.print("    pub const {}_SLOT: u32 = {};\n", rust_const_ident(method->name), method->slot);
            o.print("    pub const {}_SIGNATURE: (u64, u64) = (0x{:x}, 0x{:x});\n", rust_const_ident(method->name),
                method->signature.lo, method->signature.hi);
        }
        o.print(
            "    pub unsafe fn bind(interface_id: (u64, u64), version: u32, object: *mut core::ffi::c_void,\n"
            "        methods: &[InterfaceMethodEntry], lease: Option<InterfaceLease>) -> Result<Self, BindError> "
            "{{\n");
        o.print(
            "        if interface_id != (Self::ID_LO, Self::ID_HI) {{ return Err(BindError::InterfaceNotFound); }}\n");
        o.print("        if version != Self::VERSION {{ return Err(BindError::VersionMismatch); }}\n");
        o.print("        let mut entries = [0usize; Self::SLOT_CAPACITY];\n");
        o.print("        let mut signatures = [(0u64, 0u64); Self::SLOT_CAPACITY];\n");
        o.print(
            "        for method in methods {{\n            if method.entry == 0 || method.slot as usize >= "
            "Self::SLOT_CAPACITY {{ continue; }}\n");
        o.print("            entries[method.slot as usize] = method.entry;\n");
        o.print(
            "            signatures[method.slot as usize] = (method.signature_lo, method.signature_hi);\n        }}\n");
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            const std::string name = rust_const_ident(method->name);
            o.print(
                "        if entries[Self::{}_SLOT as usize] == 0 {{ return Err(BindError::MethodMissing); }}\n", name);
            o.print(
                "        if signatures[Self::{}_SLOT as usize] != Self::{}_SIGNATURE {{ return "
                "Err(BindError::SignatureMismatch); }}\n",
                name, name);
        }
        o.print("        Ok(Self {{\n            object,\n            lease,\n");
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            std::string params = "*mut core::ffi::c_void";
            for (size_t i = method->parameters.empty() ? 0 : 1; i < method->parameters.size(); ++i)
                params += ", " + p.field_type(method->parameters[i].type_id);
            const int return_index = p.index_of(method->return_type);
            const bool returns_void = return_index >= 0
                                   && p.m.types[static_cast<size_t>(return_index)].kind == amc::TypeKind::PRIMITIVE
                                   && (p.m.types[static_cast<size_t>(return_index)].primitive_abi & 0xffu)
                                          == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
            o.print(
                "            {}: core::mem::transmute::<usize, unsafe extern \"C\" fn({}){}>(entries[Self::{}_SLOT as "
                "usize]),\n",
                rust_field_ident(method->name), params, returns_void ? "" : " -> " + p.field_type(method->return_type),
                rust_const_ident(method->name));
        }
        o.print("        }})\n    }}\n");
        o.print("    pub fn has_lease(&self) -> bool {{ self.lease.is_some() }}\n");
        for (const auto *method : by_slot) {
            if (method == nullptr) continue;
            std::string params, args;
            for (size_t i = method->parameters.empty() ? 0 : 1; i < method->parameters.size(); ++i) {
                if (!params.empty()) {
                    params += ", ";
                    args += ", ";
                }
                const std::string name = "arg" + std::to_string(i - (method->parameters.empty() ? 0 : 1));
                params += name + ": " + p.field_type(method->parameters[i].type_id);
                args += name;
            }
            const int return_index = p.index_of(method->return_type);
            const bool returns_void = return_index >= 0
                                   && p.m.types[static_cast<size_t>(return_index)].kind == amc::TypeKind::PRIMITIVE
                                   && (p.m.types[static_cast<size_t>(return_index)].primitive_abi & 0xffu)
                                          == static_cast<uint32_t>(amc::PrimitiveABIKind::AMC_VOID);
            if (returns_void)
                o.print("    pub fn {}(&self{}) {{ unsafe {{ (self.{})(self.object{}) }} }}\n",
                    rust_field_ident(method->name), params.empty() ? "" : ", " + params, rust_field_ident(method->name),
                    args.empty() ? "" : ", " + args);
            else
                o.print("    pub fn {}(&self{}) -> {} {{ unsafe {{ (self.{})(self.object{}) }} }}\n",
                    rust_field_ident(method->name), params.empty() ? "" : ", " + params,
                    p.field_type(method->return_type), rust_field_ident(method->name), args.empty() ? "" : ", " + args);
        }
        o.print("}}\n");
    }
}

const amc::ErrorSet *find_error_set(const amc::ABIModule &module, amc::Hash128 id) {
    if (id.lo == 0 && id.hi == 0) return nullptr;
    for (const auto &set : module.error_sets)
        if (set.id == id) return &set;
    return nullptr;
}

const amc::ErrorCode *find_error_code(const amc::ABIModule &module, const amc::ErrorSet &set, int32_t value) {
    for (uint32_t i = 0; i < set.code_count; ++i) {
        const auto &code = module.error_codes[set.code_begin + i];
        if (code.value == value) return &code;
    }
    return nullptr;
}

// Named error sets become a stable Rust value type. Unknown codes are preserved
// as their raw numeric value; only known codes get a name and condition.
void emit_error_sets(Output &o, const Projector &p) {
    if (p.m.error_sets.empty()) return;
    o.print("\n// Named error sets: stable values, conditions and names.\n");
    for (const auto &set : p.m.error_sets) {
        const std::string type = pascal_ident(set.name);
        o.print("#[derive(Clone, Copy, PartialEq, Eq, Debug)]\n");
        o.print("pub struct {}(pub i32);\n", type);
        o.print("impl {} {{\n", type);
        o.print("    pub const DOMAIN: u64 = 0x{:x};\n", static_cast<unsigned long long>(set.domain));
        for (uint32_t i = 0; i < set.code_count; ++i) {
            const auto &code = p.m.error_codes[set.code_begin + i];
            o.print("    pub const {}: Self = Self({});\n", rust_const_ident(code.name), code.value);
        }
        o.print("    pub const fn name(self) -> &'static str {{\n        match self.0 {{\n");
        for (uint32_t i = 0; i < set.code_count; ++i) {
            const auto &code = p.m.error_codes[set.code_begin + i];
            o.print("            {} => \"{}\",\n", code.value, code.name);
        }
        o.print("            _ => \"unknown\",\n        }}\n    }}\n");
        o.print("    pub const fn condition(self) -> i32 {{\n        match self.0 {{\n");
        for (uint32_t i = 0; i < set.code_count; ++i) {
            const auto &code = p.m.error_codes[set.code_begin + i];
            o.print("            {} => {},\n", code.value, code.condition);
        }
        o.print("            _ => -1,\n        }}\n    }}\n");
        o.print("    pub const fn condition_name(self) -> &'static str {{\n        match self.condition() {{\n");
        std::set<int32_t> conditions;
        for (uint32_t i = 0; i < set.code_count; ++i)
            conditions.insert(p.m.error_codes[set.code_begin + i].condition);
        for (const int32_t condition : conditions)
            o.print("            {} => \"{}\",\n", condition,
                amc::generic_condition_name(static_cast<amc::GenericCondition>(condition)));
        o.print("            _ => \"unknown\",\n        }}\n    }}\n}}\n");
        o.print("impl core::fmt::Display for {} {{\n", type);
        o.print("    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {{\n");
        o.print(
            "        core::write!(f, \"{{}} (code {{}}, condition {{}})\", self.name(), self.0, "
            "self.condition_name())\n");
        o.print("    }}\n}}\n");
        o.print("impl core::error::Error for {} {{}}\n", type);
    }
}

// Error-boundary wrappers: turn a C status code into a typed `Result`, so the
// language-native error mechanism (C++ exception / Rust panic) never has to
// cross the boundary. Only the declared contract is used -- nothing is inferred.
void emit_errors(Output &o, const Projector &p) {
    if (p.m.errors.empty()) return;
    o.print("\n// Error-boundary wrappers: a C status code becomes a typed Result.\n");
    for (const auto &record : p.m.errors) {
        if (record.function_index >= p.m.functions.size()) continue;
        const amc::Function &function = p.m.functions[record.function_index];
        const std::string function_rust = p.function_projection(function);
        const amc::ErrorSet *set = find_error_set(p.m, record.error_set);
        const std::string error_type = set != nullptr ? pascal_ident(set->name) : pascal_ident(function.name) + "Error";
        if (record.status_source == amc::StatusSource::RETURN_FIELD) {
            // A Result return: the status and value are fields of the returned
            // record, so no out-parameter is involved.
            const int result_index = p.index_of(function.return_type);
            if (result_index < 0) continue;
            const amc::Type &result = p.m.types[static_cast<size_t>(result_index)];
            if (result.kind != amc::TypeKind::RECORD) continue;
            if (record.status_parameter >= result.field_count || record.value_parameter >= result.field_count) continue;
            const amc::Field &status_field = p.m.fields[result.field_begin + record.status_parameter];
            const amc::Field &value_field = p.m.fields[result.field_begin + record.value_parameter];
            const std::string status_rust = p.field_type(status_field.type_id);
            const std::string value_rust = p.field_type(value_field.type_id);
            const std::string status_access = rust_field_ident(status_field.name);
            const std::string value_access = rust_field_ident(value_field.name);

            std::string params, call_args;
            for (size_t i = 0; i < function.params.size(); ++i) {
                const auto &parameter = function.params[i];
                const std::string parameter_name =
                    parameter.name.empty() ? fmt::format("arg{}", i) : rust_field_ident(parameter.name);
                if (i != 0) {
                    params += ", ";
                    call_args += ", ";
                }
                params += fmt::format("{}: {}", parameter_name, p.field_type(parameter.type_id));
                call_args += parameter_name;
            }
            if (set == nullptr) {
                o.print("#[derive(Clone, Copy, PartialEq, Eq, Debug)]\n");
                o.print("pub struct {}(pub {});\n", error_type, status_rust);
                o.print(
                    "impl {} {{\n    pub const SUCCESS: {} = {};\n}}\n", error_type, status_rust, record.success_value);
                o.print("impl core::fmt::Display for {} {{\n", error_type);
                o.print("    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {{\n");
                o.print("        core::write!(f, \"ABI error status {{}}\", self.0)\n");
                o.print("    }}\n}}\n");
                o.print("impl core::error::Error for {} {{}}\n", error_type);
            }
            o.print("pub fn {}({}) -> Result<{}, {}> {{\n", function_rust + "_result", params, value_rust, error_type);
            o.print("    let result = amc_ffi!({}({}));\n", function_rust, call_args);
            if (set != nullptr)
                o.print("    if result.{} == {} {{\n", status_access, record.success_value);
            else
                o.print("    if result.{} == {}::SUCCESS {{\n", status_access, error_type);
            o.print("        Ok(result.{})\n", value_access);
            o.print("    }} else {{\n        Err({}(result.{}))\n    }}\n}}\n", error_type, status_access);
            continue;
        }
        if (record.status_source != amc::StatusSource::RETURN_VALUE) continue;   // return-value status only
        if (record.value_parameter == UINT32_MAX) continue;
        if (record.value_parameter >= function.params.size()) continue;
        const int value_index = p.index_of(function.params[record.value_parameter].type_id);
        if (value_index < 0) continue;
        const amc::Type &value_type = p.m.types[static_cast<size_t>(value_index)];
        if (value_type.kind != amc::TypeKind::POINTER) continue;
        const std::string value_rust = p.pointer_pointee_rust(value_type);
        const std::string status_rust = p.field_type(function.return_type);

        std::string params, call_args;
        for (size_t i = 0; i < function.params.size(); ++i) {
            const bool is_value = (i == record.value_parameter);
            const auto &parameter = function.params[i];
            const std::string parameter_name =
                parameter.name.empty() ? fmt::format("arg{}", i) : rust_field_ident(parameter.name);
            if (!call_args.empty()) call_args += ", ";
            if (is_value) {
                call_args += "&mut value";
                continue;
            }
            if (!params.empty()) params += ", ";
            params += fmt::format("{}: {}", parameter_name, p.field_type(parameter.type_id));
            call_args += parameter_name;
        }

        if (set == nullptr) {
            o.print("#[derive(Clone, Copy, PartialEq, Eq, Debug)]\n");
            o.print("pub struct {}(pub {});\n", error_type, status_rust);
            o.print("impl {} {{\n    pub const SUCCESS: {} = {};\n}}\n", error_type, status_rust, record.success_value);
            o.print("impl core::fmt::Display for {} {{\n", error_type);
            o.print("    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {{\n");
            o.print("        core::write!(f, \"ABI error status {{}}\", self.0)\n");
            o.print("    }}\n}}\n");
            o.print("impl core::error::Error for {} {{}}\n", error_type);
        }
        o.print("pub fn {}({}) -> Result<{}, {}> {{\n", function_rust + "_result", params, value_rust, error_type);
        o.print("    let mut value: {} = core::default::Default::default();\n", value_rust);
        o.print("    let status = amc_ffi!({}({}));\n", function_rust, call_args);
        if (set != nullptr)
            o.print(
                "    if status == {} {{ Ok(value) }} else {{ Err({}(status)) }}\n", record.success_value, error_type);
        else
            o.print(
                "    if status == {}::SUCCESS {{ Ok(value) }} else {{ Err({}(status)) }}\n", error_type, error_type);
        o.print("}}\n");
    }
}

// ABIX-STD lowering adapters: when a concrete instantiated type is compatible
// with a contract but not already the boundary entity, emit a thin conversion.
// A successful instantiation is not by itself a contract match.
void emit_lowerings(Output &o, const Projector &p) {
    for (const auto &record : p.m.lowerings) {
        if (record.status != static_cast<uint32_t>(amc::LoweringStatus::NEEDS_ADAPTER)) continue;
        const int concrete = p.index_of(record.type_id);
        const int canonical = p.index_of(record.contract_type);
        if (concrete < 0 || canonical < 0) continue;
        const amc::Type &source = p.m.types[static_cast<size_t>(concrete)];
        const amc::Type &target = p.m.types[static_cast<size_t>(canonical)];
        if (target.field_count < 2
            || record.pointer_field >= source.field_count
            || record.length_field >= source.field_count)
            continue;
        const std::string source_name = p.name_of(record.type_id);
        const std::string target_name = p.name_of(record.contract_type);
        const auto &target_data = p.m.fields[target.field_begin];
        const auto &target_len = p.m.fields[target.field_begin + 1];
        const auto &source_data = p.m.fields[source.field_begin + record.pointer_field];
        const auto &source_len = p.m.fields[source.field_begin + record.length_field];
        o.print("\n// ABIX-STD lowering adapter: {} -> {} (sequence-view).\n", source_name, target_name);
        o.print("pub fn {}_to_{}(value: {}) -> {} {{\n", source_name, target_name, source_name, target_name);
        o.print("    {} {{ {}: value.{}, {}: value.{} as _ }}\n", target_name, rust_field_ident(target_data.name),
            rust_field_ident(source_data.name), rust_field_ident(target_len.name), rust_field_ident(source_len.name));
        o.print("}}\n");
    }
}

// Container adapters: lower a container to a sequence view through its accessor
// functions, without exposing the container's internal layout.
void emit_view_adapters(Output &o, const Projector &p) {
    for (const auto &adapter : p.m.view_adapters) {
        const int source = p.index_of(adapter.source_type);
        const int target = p.index_of(adapter.target_type);
        const amc::Function *data = p.function_by_signature(adapter.data_accessor);
        const amc::Function *size = p.function_by_signature(adapter.size_accessor);
        if (source < 0 || target < 0 || !data || !size) continue;
        const amc::Type &target_type = p.m.types[static_cast<size_t>(target)];
        if (target_type.field_count < 2) continue;
        const std::string source_name = p.name_of(adapter.source_type);
        const std::string target_name = p.name_of(adapter.target_type);
        const auto &target_data = p.m.fields[target_type.field_begin];
        const auto &target_len = p.m.fields[target_type.field_begin + 1];
        o.print("\n// ABIX-STD container adapter: {} -> {} via accessors.\n", source_name, target_name);
        o.print("pub unsafe fn {}_view(value: *const {}) -> {} {{\n", source_name, source_name, target_name);
        o.print("    {} {{ {}: {}(value), {}: {}(value) as _ }}\n", target_name, rust_field_ident(target_data.name),
            p.function_projection(*data), rust_field_ident(target_len.name), p.function_projection(*size));
        o.print("}}\n");
    }
}

// Range adapters: a non-contiguous container exposed as length + indexed access,
// without assuming contiguous memory.
void emit_range_adapters(Output &o, const Projector &p) {
    for (const auto &adapter : p.m.range_adapters) {
        const int source = p.index_of(adapter.source_type);
        const amc::Function *size = p.function_by_signature(adapter.size_accessor);
        const amc::Function *at = p.function_by_signature(adapter.at_accessor);
        if (source < 0 || !size || !at) continue;
        const std::string source_name = p.name_of(adapter.source_type);
        o.print("\n// ABIX-STD range adapter: {} (length + indexed access).\n", source_name);
        o.print("pub unsafe fn {}_len(value: *const {}) -> u64 {{\n", source_name, source_name);
        o.print("    {}(value) as _\n}}\n", p.function_projection(*size));
        o.print("pub unsafe fn {}_at(value: *const {}, index: u64) -> {} {{\n", source_name, source_name,
            p.field_type(at->return_type));
        o.print("    {}(value, index as _)\n}}\n", p.function_projection(*at));
    }
}

void emit_abi_checks(Output &o, const Projector &p) {
    bool any = false;
    for (const auto &type : p.m.types) {
        if (type.kind != amc::TypeKind::RECORD || type.name.empty()) continue;
        if (!is_projectable_name(type.name)) continue;
        if (!is_rust_identifier(p.name_of(type.id))) continue;
        // An opaque handle has no consumed layout: do not assert a size or
        // alignment that the artifact cannot know.
        if ((type.flags & amc::type_opaque) != 0) continue;
        if (!any) {
            o.print("\n// Compile-time ABI assertions: a layout drift is a compile error.\n");
            any = true;
        }
        const std::string &name = p.name_of(type.id);
        o.print("const _: () = assert!(core::mem::size_of::<{}>() == {});\n", name, type.size);
        o.print("const _: () = assert!(core::mem::align_of::<{}>() == {});\n", name, type.align == 0 ? 1 : type.align);
        if (needs_opaque_blob(p.m, type)) continue;
        for (uint32_t i = 0; i < type.field_count; ++i) {
            const auto &field = p.m.fields[type.field_begin + i];
            if (field.name.empty() || (field.flags & amc::field_base) != 0) continue;
            if ((field.flags & amc::field_bitfield) != 0) continue;
            o.print("const _: () = assert!(core::mem::offset_of!({}, {}) == {});\n", name, rust_field_ident(field.name),
                field.offset);
        }
    }
}

bool emit_metadata_region(Output &o, const amc::ABIModule &m, std::string &error) {
    amc::MetadataOptions options;
    std::vector<uint8_t> region;
    if (!amc::build_metadata_region(m, options, region, error)) return false;
    o.print("\n// ABIX Metadata Region: manifest + desc + hash + names (offset-based).\n");
    o.print("pub const AMC_METADATA_REGION: [u8; {}] = [\n", region.size());
    for (size_t i = 0; i < region.size(); ++i) {
        if (i % 12 == 0) o.print("    ");
        o.print("0x{:02x},", region[i]);
        if (i % 12 == 11 || i + 1 == region.size()) o.print("\n");
    }
    o.print("];\n");
    o.print("pub const AMC_METADATA_REGION_SIZE: usize = {};\n", region.size());
    return true;
}

}   // namespace

std::string primitive_rust_type(const amc::Type &type) {
    // These spellings are already the exact Rust type for the recorded ABI and
    // are more precise than collapsing them to c_longlong/c_ulonglong.
    if (type.name == "isize" || type.name == "usize") return type.name;
    if (type.name == "c_long") return "core::ffi::c_long";
    if (type.name == "c_ulong") return "core::ffi::c_ulong";
    return primitive_rust_type(type.primitive_abi);
}

std::string primitive_rust_type(uint32_t primitive_abi) {
    const uint32_t kind = primitive_abi & 0xffu;
    const uint32_t width = (primitive_abi & amc::primitive_width_mask) >> amc::primitive_width_shift;
    switch (static_cast<amc::PrimitiveABIKind>(kind)) {
        case amc::PrimitiveABIKind::AMC_VOID:           return "()";
        case amc::PrimitiveABIKind::AMC_BOOL:           return "bool";
        case amc::PrimitiveABIKind::AMC_CHAR_SIGNED:
        case amc::PrimitiveABIKind::AMC_CHAR_UNSIGNED:  return "core::ffi::c_char";
        case amc::PrimitiveABIKind::AMC_SCHAR:          return "core::ffi::c_schar";
        case amc::PrimitiveABIKind::AMC_UCHAR:          return "core::ffi::c_uchar";
        case amc::PrimitiveABIKind::AMC_CHAR8:          return "u8";
        case amc::PrimitiveABIKind::AMC_CHAR16:         return "u16";
        case amc::PrimitiveABIKind::AMC_CHAR32:         return "u32";
        case amc::PrimitiveABIKind::AMC_WCHAR_SIGNED:   return width == 2 ? "i16" : "i32";
        case amc::PrimitiveABIKind::AMC_WCHAR_UNSIGNED: return width == 2 ? "u16" : "u32";
        case amc::PrimitiveABIKind::AMC_SINT:
            switch (width) {
                case 1:  return "i8";
                case 2:  return "i16";
                case 8:  return "core::ffi::c_longlong";
                case 16: return "i128";
                case 4:
                default: return "core::ffi::c_int";
            }
        case amc::PrimitiveABIKind::AMC_UINT:
            switch (width) {
                case 1:  return "u8";
                case 2:  return "u16";
                case 8:  return "core::ffi::c_ulonglong";
                case 16: return "u128";
                case 4:
                default: return "core::ffi::c_uint";
            }
        case amc::PrimitiveABIKind::AMC_FLOAT: {
            switch (static_cast<amc::FloatFormat>(
                (primitive_abi & amc::primitive_format_mask) >> amc::primitive_format_shift)) {
                case amc::FloatFormat::IEEE32:            return "core::ffi::c_float";
                case amc::FloatFormat::IEEE64:            return "core::ffi::c_double";
                case amc::FloatFormat::IEEE16:            return "u16";
                case amc::FloatFormat::BF16:              return "u16";
                case amc::FloatFormat::IEEE128:           return "u128";
                case amc::FloatFormat::X87_80:            return "u128";
                case amc::FloatFormat::PPC_DOUBLE_DOUBLE: return "u128";
                case amc::FloatFormat::NONE:
                default:                                  return "core::ffi::c_double";
            }
        }
        case amc::PrimitiveABIKind::AMC_NONE:
        default:                              return "core::ffi::c_void";
    }
}

std::string generate_projection(const amc::ABIModule &module, const amc::ir::LoweringResult *lowering) {
    Projector projector(module, lowering);
    fmt::memory_buffer buffer;
    Output o{buffer};
    o.print(AMC_GENERATED_FILE_WARNING("//"));
    o.print("// ABI: {} {} (arch={}, os={}, abi={})\n", module.package_name, module.package_version, module.arch,
        module.os, module.target_abi);
    const char *module_mode = std::getenv("AMC_RUST_MODULE");
    const bool rust_module = module_mode != nullptr && *module_mode != '\0' && std::string(module_mode) != "0";
    if (!rust_module) {
        o.print(
            "#![allow(non_camel_case_types, non_snake_case, non_upper_case_globals, dead_code, unused_imports, "
            "unsafe_code)]\n");
        o.print("#![allow(unexpected_cfgs, unknown_lints)]\n");
    }
    o.print("use core::ffi;\n\n");
    o.print("pub const ABIX_PACKAGE_NAME: &str = {};\n", rust_string(module.package_name));
    o.print("pub const ABIX_PACKAGE_VERSION: &str = {};\n", rust_string(module.package_version));
    o.print("/// Boundary validation recorded in the artifact. Safe `&str` entry points\n");
    o.print("/// validate regardless of this policy; it applies to generated raw checks.\n");
    o.print("pub const AMC_VALIDATION: &str = \"{}\";\n",
        module.validation == 0 ? "none" : (module.validation == 2 ? "debug" : "boundary"));
    o.print("/// Library expected to own the exported symbols; used by `#[link]` under `abix_link`.\n");
    o.print("pub const ABIX_LIBRARY_NAME: &str = {};\n", rust_string(module.package_name));

    for (const auto &type : module.types) {
        if (amc::lang::cancellation_requested()) return {};
        o.print("\n");
        // A consumer must not reconstruct an STL/template/reference type; emit
        // it as an opaque blob instead of a guessed Rust struct.
        if (!is_projectable_name(type.name)) {
            emit_opaque(o, projector, type);
            continue;
        }
        emit_type(o, projector, type);
    }
    emit_functions(o, projector);
    emit_owned(o, projector);
    emit_owner_views(o, projector);
    emit_lease_guard(o, projector);
    emit_safe_facade(o, projector);
    emit_capability_contracts(o, projector);
    emit_interface_proxies(o, projector);
    emit_error_sets(o, projector);
    emit_errors(o, projector);
    emit_lowerings(o, projector);
    emit_view_adapters(o, projector);
    emit_range_adapters(o, projector);
    emit_abi_checks(o, projector);
    const char *no_metadata = std::getenv("AMC_RUST_NO_METADATA");
    const bool omit_metadata = no_metadata != nullptr && *no_metadata != '\0' && std::string(no_metadata) != "0";
    if (!omit_metadata) {
        std::string error;
        if (!emit_metadata_region(o, module, error)) fmt::print(stderr, "{}\n", error);
    }

    // A zero-allocation reader for the ABIX Metadata Region. The default
    // projection embeds the parser so a generated file is self-contained:
    // `skl-abix-metadata` is a local, unpublished crate. Consumers that have
    // the crate can opt into the small shared form with
    // `--rust-shared-metadata`; `--rust-embedded-metadata` names the default.
    // `--rust-no-metadata` omits both the region bytes and the reader for a
    // minimal binding file.
    if (omit_metadata) return fmt::to_string(buffer);
    const char *embedded_metadata = std::getenv("AMC_RUST_EMBEDDED_METADATA");
    const bool force_embedded =
        embedded_metadata != nullptr && *embedded_metadata != '\0' && std::string(embedded_metadata) != "0";
    const char *shared_metadata = std::getenv("AMC_RUST_SHARED_METADATA");
    const bool use_shared_metadata = !force_embedded
                                  && shared_metadata != nullptr
                                  && *shared_metadata != '\0'
                                  && std::string(shared_metadata) != "0";
    if (use_shared_metadata) {
        o.print("pub use skl_abix_metadata::metadata;\n");
    } else {
        o.print("{}", amc::backend::read_codein_text("Rust/MetaData.rs"));
    }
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
    } catch (const std::exception &e) {
        fmt::print(stderr, "cannot write {}: {}\n", output, e.what());
        return 1;
    }
    return 0;
}

}   // namespace skl::amc::lang::rust

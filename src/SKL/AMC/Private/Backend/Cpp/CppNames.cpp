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
import skl.amc.lang;
import skl.amc.core;

#include <string>
#include <cstdint>
#include "SKL/AMC/Private/Backend/Cpp/CppNames.h"


#include <cctype>

namespace skl::amc::lang::backend::cpp {

std::string cpp_name(std::string s) { return amc::backend::sanitize_identifier(s); }

std::string package_namespace(const std::string &package_name) {
    std::string name = cpp_name(package_name.empty() ? std::string("package") : package_name);
    if (name.empty()) name = "package";
    if (!(std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_')) name = "p_" + name;
    return name;
}

bool is_cpp_identifier(const std::string &s) {
    if (s.empty()) return false;
    if (!(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (const char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

bool is_cpp_qualified_name(const std::string &s) {
    if (s.empty() || s == "void") return false;
    size_t i = 0;
    while (i < s.size()) {
        if (!(std::isalpha(static_cast<unsigned char>(s[i])) || s[i] == '_')) return false;
        while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_'))
            ++i;
        if (i == s.size()) return true;
        if (s.compare(i, 2, "::") != 0) return false;
        i += 2;
        if (i == s.size()) return false;   // trailing `::`
    }
    return true;
}

std::string cpp_string(const std::string &value) { return amc::backend::escape_string_literal(value); }

std::string hex_u64(uint64_t value) { return amc::backend::hex_u64_ull(value); }

std::string cpp_primitive_type(const amc::Type &type) {
    const uint32_t kind = type.primitive_abi & 0XFFU;
    const uint32_t width = (type.primitive_abi & amc::primitive_width_mask) >> amc::primitive_width_shift;
    switch (static_cast<amc::PrimitiveABIKind>(kind)) {
        case amc::PrimitiveABIKind::AMC_VOID:           return "void";
        case amc::PrimitiveABIKind::AMC_BOOL:           return "bool";
        case amc::PrimitiveABIKind::AMC_CHAR_SIGNED:
        case amc::PrimitiveABIKind::AMC_CHAR_UNSIGNED:
        case amc::PrimitiveABIKind::AMC_CHAR8:          return "char";
        case amc::PrimitiveABIKind::AMC_WCHAR_SIGNED:
        case amc::PrimitiveABIKind::AMC_WCHAR_UNSIGNED: return "wchar_t";
        case amc::PrimitiveABIKind::AMC_CHAR16:         return "char16_t";
        case amc::PrimitiveABIKind::AMC_CHAR32:         return "char32_t";
        case amc::PrimitiveABIKind::AMC_SCHAR:          return "int8_t";
        case amc::PrimitiveABIKind::AMC_UCHAR:          return "uint8_t";
        case amc::PrimitiveABIKind::AMC_SINT:
            switch (width) {
                case 1:  return "int8_t";
                case 2:  return "int16_t";
                case 8:  return "int64_t";
                case 16: return "__int128";
                case 4:
                default: return "int32_t";
            }
        case amc::PrimitiveABIKind::AMC_UINT:
            switch (width) {
                case 1:  return "uint8_t";
                case 2:  return "uint16_t";
                case 8:  return "uint64_t";
                case 16: return "unsigned __int128";
                case 4:
                default: return "uint32_t";
            }
        case amc::PrimitiveABIKind::AMC_FLOAT:
            switch (static_cast<amc::FloatFormat>(
                (type.primitive_abi & amc::primitive_format_mask) >> amc::primitive_format_shift)) {
                case amc::FloatFormat::IEEE32:            return "float";
                case amc::FloatFormat::IEEE64:            return "double";
                case amc::FloatFormat::IEEE16:            return "_Float16";
                case amc::FloatFormat::BF16:              return "uint16_t";
                case amc::FloatFormat::IEEE128:           return "__float128";
                case amc::FloatFormat::X87_80:
                case amc::FloatFormat::PPC_DOUBLE_DOUBLE:
                case amc::FloatFormat::NONE:
                default:                                  return "long double";
            }
        case amc::PrimitiveABIKind::AMC_NONE:
        default:                              return type.name;
    }
}

// C and C++ frontends already name primitives with their native spelling. Keep
// that spelling: the mapping below exists for source frontends (Zig/Rust) whose
// primitive names (`i32`, `u20`, `usize`, `c_int`) are not C++ types.
bool is_cpp_primitive_spelling(const std::string &name) {
    static const char * const names[] = {"void", "bool", "char", "signed char", "unsigned char", "short",
        "unsigned short", "int", "unsigned int", "long", "unsigned long", "long long", "unsigned long long", "float",
        "double", "long double", "wchar_t", "char16_t", "char32_t", "__int128", "unsigned __int128", "_Float16",
        "__float128", "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
        "intptr_t", "uintptr_t", "size_t", "ptrdiff_t"};
    for (const char *candidate : names)
        if (name == candidate) return true;
    return false;
}

std::string cpp_type_of(const amc::ABIModule &m, amc::Hash128 id) {
    if (id.lo == 0 && id.hi == 0) return "void";
    for (const auto &type : m.types) {
        if (!(type.id == id)) continue;
        if (type.name == "_Bool") return "bool";
        if (type.kind == amc::TypeKind::PRIMITIVE && !is_cpp_primitive_spelling(type.name))
            return cpp_primitive_type(type);
        return type.name;
    }
    return "void";
}

std::string cpp_encoding_comment(const amc::ABIModule &m, amc::Hash128 id) {
    for (const auto &type : m.types) {
        if (!(type.id == id) || type.string_encoding == amc::string_encoding_absent) continue;
        const char *name = amc::string_encoding_name(type.string_encoding);
        if (name != nullptr) return std::string(" /* encoding: ") + name + " */";
        return std::string(" /* encoding: ") + std::to_string(type.string_encoding) + " */";
    }
    return {};
}

bool type_is_pointer(const amc::ABIModule &m, amc::Hash128 id) {
    for (const auto &type : m.types)
        if (type.id == id) return type.kind == amc::TypeKind::POINTER;
    return false;
}

bool interface_has_handle_methods(const amc::ABIModule &m, const amc::InterfaceRecord &record) {
    if (record.method_count == 0) return false;
    for (uint32_t i = 0; i < record.method_count; ++i) {
        const auto &method = m.interface_methods[record.method_begin + i];
        if (method.parameters.empty() || !type_is_pointer(m, method.parameters[0].type_id)) return false;
        // The generated proxy forwards the runtime's `void *` object handle to
        // the typed function pointer. A typed handle (e.g. `const DemoVec2 *`)
        // would not implicitly convert; such contracts remain metadata-only
        // until an explicit void-pointer adapter is exposed.
        const std::string first = cpp_type_of(m, method.parameters[0].type_id);
        if (first != "void*" && first != "const void*") return false;
    }
    return true;
}

}   // namespace skl::amc::lang::backend::cpp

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
import skl.amc.backend;

import skl.amc.lang;
import skl.amc.core;

#include <string>
#include <vector>
#include <cstdint>

#include "SKL/ABIX/CABI/WASM/ABI.h"

#include <algorithm>
#include <string_view>

#include <format>
#include <utility>

namespace skl::amc::lang::wasm {

static_assert(kProfileVersion == ABIX_WASM_PROFILE_VERSION, "WASM profile version drifted from ABIX");
static_assert(kContractVersion == ABIX_WASM_CONTRACT_VERSION, "WASM contract version drifted from ABIX");
static_assert(kGuestPointerBits == ABIX_WASM_GUEST_POINTER_BITS, "WASM guest pointer width drifted from ABIX");

namespace {

const Type *find_type(const ABIModule &module, Hash128 id) {
    for (const auto &type : module.types)
        if (type.id == id) return &type;
    return nullptr;
}

const Field *find_field(const ABIModule &module, const Type &type, std::string_view name) {
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const Field &field = module.fields[type.field_begin + i];
        if (field.name == name) return &field;
    }
    return nullptr;
}

bool is_scalar_kind(CanonicalKind kind) {
    switch (kind) {
        case CanonicalKind::BOOL:
        case CanonicalKind::I32:
        case CanonicalKind::I64:
        case CanonicalKind::F32:
        case CanonicalKind::F64:
        case CanonicalKind::ENUM: return true;
        default:                  return false;
    }
}

CanonicalType canonical_primitive(uint32_t abi) {
    const auto kind = static_cast<PrimitiveABIKind>(abi & 0XFFU);
    const uint32_t bytes = (abi & primitive_width_mask) >> primitive_width_shift;
    const uint32_t format = (abi & primitive_format_mask) >> primitive_format_shift;
    switch (kind) {
        case PrimitiveABIKind::AMC_VOID: return {CanonicalKind::VOID, 0, {}};
        case PrimitiveABIKind::AMC_BOOL: return {CanonicalKind::BOOL, 4, {}};
        case PrimitiveABIKind::AMC_SINT:
        case PrimitiveABIKind::AMC_UINT:
            if (bytes == 1 || bytes == 2 || bytes == 4) return {CanonicalKind::I32, 4, {}};
            if (bytes == 8) return {CanonicalKind::I64, 8, {}};
            return {};
        case PrimitiveABIKind::AMC_FLOAT:
            if (format == std::to_underlying(FloatFormat::IEEE32)) return {CanonicalKind::F32, 4, {}};
            if (format == std::to_underlying(FloatFormat::IEEE64)) return {CanonicalKind::F64, 8, {}};
            return {};
        default: return {};
    }
}

CanonicalType canonical_type_of(const ABIModule &module, const Type &type);

}   // namespace

Hash128 canonical_span_element(const ABIModule &module, const Type &type) {
    const Field *data = find_field(module, type, "data");
    if (data == nullptr) data = find_field(module, type, "ptr");
    if (data == nullptr) return {};
    for (const auto &pointee : module.pointees)
        if (pointee.pointer == data->type_id) return pointee.pointee;
    return {};
}

bool is_owned_view(const Type &type) { return type.name.rfind("abix_owned_", 0) == 0; }

bool is_string_view(const Type &type) {
    if (is_owned_view(type)) return false;
    if (type.string_encoding != string_encoding_absent) return true;
    return type.name == "abix_str8" || type.name == "abix_str16" || type.name == "abix_str32";
}

bool is_span_view(const Type &type) { return type.name.rfind("abix_span_", 0) == 0; }

bool is_stl_name(const std::string &name) { return name.contains("std::") || name.rfind("__gnu_cxx::", 0) == 0; }

uint32_t canonical_kind_size(CanonicalKind kind) {
    switch (kind) {
        case CanonicalKind::VOID:        return 0;
        case CanonicalKind::BOOL:
        case CanonicalKind::I32:
        case CanonicalKind::F32:
        case CanonicalKind::ENUM:        return 4;
        case CanonicalKind::I64:
        case CanonicalKind::F64:         return 8;
        case CanonicalKind::SPAN:
        case CanonicalKind::HANDLE:      return 8;
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL:    return 0;
        case CanonicalKind::STRING:
        case CanonicalKind::ERROR:       return 16;
        case CanonicalKind::INTERFACE:   return 24;
        case CanonicalKind::EVENT:       return 16;
        case CanonicalKind::RECORD:
        case CanonicalKind::UNSUPPORTED: return 0;
    }
    return 0;
}

bool canonical_record(const ABIModule &module, const Type &type, uint32_t &size, std::string &error) {
    error.clear();
    if ((type.flags & (type_opaque | type_polymorphic | type_template_primary)) != 0) {
        error = std::format("record '{}' is opaque, polymorphic or a template primary", type.name);
        return false;
    }
    if (type.field_count == 0) {
        error = std::format("record '{}' has no fields; a flat POD record needs explicit scalar fields", type.name);
        return false;
    }
    uint32_t offset = 0;
    std::vector<uint32_t> host_offsets;
    host_offsets.reserve(type.field_count);
    for (uint32_t i = 0; i < type.field_count; ++i) {
        const Field &field = module.fields[type.field_begin + i];
        if ((field.flags & field_base) != 0) {
            error = std::format("record '{}' has a base subobject; v1 records are flat", type.name);
            return false;
        }
        if ((field.flags & field_bitfield) != 0) {
            error = std::format("record '{}' field '{}' is a bitfield", type.name, field.name);
            return false;
        }
        if (std::ranges::contains(host_offsets, field.offset)) {
            error = std::format("record '{}' has overlapping fields; a union has no v1 canonical form", type.name);
            return false;
        }
        host_offsets.push_back(field.offset);
        const Type *field_type = find_type(module, field.type_id);
        if (field_type == nullptr) {
            error = std::format("record '{}' field '{}' references an unknown type", type.name, field.name);
            return false;
        }
        const CanonicalType canonical = canonical_type_of(module, *field_type);
        if (!is_scalar_kind(canonical.kind)
            && canonical.kind != CanonicalKind::RECORD
            && canonical.kind != CanonicalKind::ARRAY
            && canonical.kind != CanonicalKind::OPTIONAL) {
            error = std::format("record '{}' field '{}' is not a POD value", type.name, field.name);
            return false;
        }
        offset += canonical.size;
    }
    size = offset;
    return true;
}

CanonicalType canonical_type(const ABIModule &module, Hash128 type_id) {
    const Type *type = find_type(module, type_id);
    if (type == nullptr) return {};
    return canonical_type_of(module, *type);
}

bool canonical_fixed_size(const ABIModule &module, const Hash128 &return_type, const std::vector<Hash128> &parameters,
    uint32_t &fixed_size, std::string &error) {
    error.clear();
    fixed_size = 0;
    for (const Hash128 &parameter : parameters) {
        const CanonicalType canonical = canonical_type(module, parameter);
        if (canonical.kind == CanonicalKind::UNSUPPORTED || canonical.kind == CanonicalKind::VOID) {
            error = "function parameter is not a WASM-safe value";
            fixed_size = 0;
            return false;
        }
        fixed_size += canonical.size;
    }
    if (!(return_type == Hash128{})) {
        const CanonicalType canonical = canonical_type(module, return_type);
        if (canonical.kind == CanonicalKind::UNSUPPORTED) {
            error = "function return type is not a WASM-safe value";
            fixed_size = 0;
            return false;
        }
    }
    return true;
}

namespace {

CanonicalType canonical_type_of(const ABIModule &module, const Type &type) {
    if (is_stl_name(type.name)) return {};
    if (is_owned_view(type)) return {};

    if (is_string_view(type)) {
        // Only UTF-8 borrowed text is representable in profile v1.
        if (type.string_encoding != string_encoding_absent && type.string_encoding != 0) return {};
        if (type.name == "abix_str16" || type.name == "abix_str32") return {};
        return {CanonicalKind::STRING, 16, {}};
    }
    if (is_span_view(type)) return {CanonicalKind::SPAN, 8, canonical_span_element(module, type)};

    if ((type.flags & type_opaque) != 0) return {CanonicalKind::HANDLE, 8, {}};

    if (type.kind == TypeKind::RECORD
        && (type.name.rfind("abix_optional_", 0) == 0 || type.name.contains("abix_optional<"))) {
        const Field *value = find_field(module, type, "value");
        if (value == nullptr) return {};
        const Type *value_type = find_type(module, value->type_id);
        if (value_type == nullptr) return {};
        const CanonicalType element = canonical_type_of(module, *value_type);
        if (element.kind == CanonicalKind::UNSUPPORTED || element.kind == CanonicalKind::VOID) return {};
        const uint64_t size = 8U + element.size;
        if (size > UINT32_MAX) return {};
        return {CanonicalKind::OPTIONAL, static_cast<uint32_t>(size), value->type_id, 1};
    }

    switch (type.kind) {
        case TypeKind::PRIMITIVE: return canonical_primitive(type.primitive_abi);
        case TypeKind::ENUM:      return {CanonicalKind::ENUM, 4, {}};
        case TypeKind::ARRAY:     {
            if (type.array_count == 0 || type.element_type == Hash128{}) return {};
            const CanonicalType element = canonical_type(module, type.element_type);
            if (element.kind == CanonicalKind::UNSUPPORTED || element.kind == CanonicalKind::VOID) return {};
            const uint64_t size = static_cast<uint64_t>(element.size) * type.array_count;
            if (size > UINT32_MAX) return {};
            return {CanonicalKind::ARRAY, static_cast<uint32_t>(size), type.element_type, type.array_count};
        }
        case TypeKind::RECORD: {
            uint32_t size = 0;
            std::string error;
            if (!canonical_record(module, type, size, error)) return {};
            return {CanonicalKind::RECORD, size, {}};
        }
        default: return {};
    }
}

}   // namespace

}   // namespace skl::amc::lang::wasm

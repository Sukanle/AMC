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
#include "SKL/AMC/IR/CallAbi.h"

#include <algorithm>
#include <limits>

namespace skl::amc::ir {
namespace {

constexpr uint32_t kInvalidType = UINT32_MAX;

uint32_t align_up(uint32_t value, uint32_t alignment) {
    if (alignment <= 1) return value;
    return (value + alignment - 1) / alignment * alignment;
}

void append_u16(std::string &bytes, uint16_t value) {
    bytes.push_back(static_cast<char>(value >> 8));
    bytes.push_back(static_cast<char>(value));
}

void append_u32(std::string &bytes, uint32_t value) {
    bytes.push_back(static_cast<char>(value >> 24));
    bytes.push_back(static_cast<char>(value >> 16));
    bytes.push_back(static_cast<char>(value >> 8));
    bytes.push_back(static_cast<char>(value));
}

void append_value(std::string &bytes, const CallAbiValue &value) {
    append_u32(bytes, value.type);
    append_u32(bytes, value.size);
    append_u32(bytes, value.align);
    uint32_t flags = 0;
    if (value.indirect) flags |= 1u << 0;
    if (value.in_memory) flags |= 1u << 1;
    if (value.x87) flags |= 1u << 2;
    append_u32(bytes, flags);
    append_u32(bytes, value.gp_registers);
    append_u32(bytes, value.sse_registers);
    append_u32(bytes, value.gp_register_start);
    append_u32(bytes, value.sse_register_start);
    append_u32(bytes, value.stack_offset);
    append_u32(bytes, static_cast<uint32_t>(value.eightbytes.size()));
    for (const AbiClass cls : value.eightbytes)
        bytes.push_back(static_cast<char>(cls));
}

uint32_t type_index(const ABIModule &module, Hash128 id) {
    for (uint32_t i = 0; i < module.types.size(); ++i)
        if (module.types[i].id.lo == id.lo && module.types[i].id.hi == id.hi) return i;
    return kInvalidType;
}

ScalarAbiClass primitive_scalar(uint32_t abi) {
    const uint32_t kind = abi & 0xffu;
    const uint32_t format = (abi >> primitive_format_shift) & 0xffu;
    if (kind == static_cast<uint32_t>(PrimitiveABIKind::AMC_VOID)) return ScalarAbiClass::None;
    if (kind == static_cast<uint32_t>(PrimitiveABIKind::AMC_FLOAT)) {
        if (format == static_cast<uint32_t>(FloatFormat::X87_80)) return ScalarAbiClass::X87;
        return ScalarAbiClass::Sse;
    }
    if (kind == static_cast<uint32_t>(PrimitiveABIKind::AMC_VECTOR)) return ScalarAbiClass::Sse;
    return ScalarAbiClass::Integer;
}

AbiClass merge_class(AbiClass left, AbiClass right) {
    if (left == AbiClass::None) return right;
    if (right == AbiClass::None) return left;
    if (left == AbiClass::Memory || right == AbiClass::Memory) return AbiClass::Memory;
    if (left == AbiClass::X87 || right == AbiClass::X87) return left == right ? AbiClass::X87 : AbiClass::Memory;
    if (left == AbiClass::Sse && right == AbiClass::Sse) return AbiClass::Sse;
    // INTEGER wins when an eightbyte mixes integer and SSE fields.
    return AbiClass::Integer;
}

struct Classified {
    bool memory = false;
    bool x87 = false;
    bool unsupported = false;
    std::vector<AbiClass> eightbytes;
};

Classified classify_type(const CallAbiTypeTable &table, CallAbiTarget target, uint32_t index, uint32_t depth);

Classified classify_scalar(const CallAbiType &type, CallAbiTarget target) {
    Classified result;
    if (type.size == 0) return result;
    if (type.is_vector) {
        // Win64 passes vector values by reference. SysV x86-64 uses one XMM
        // register for 128-bit vectors and one YMM register for 256-bit
        // vectors. AVX-512 is deliberately not modeled (see platform-support).
        if (target == CallAbiTarget::Win64_x64 || type.size > 32) {
            result.memory = true;
            return result;
        }
        result.eightbytes.push_back(AbiClass::Vector);
        return result;
    }
    if (type.size > 16) {
        result.memory = true;
        return result;
    }
    if (type.scalar == ScalarAbiClass::X87) {
        if (target == CallAbiTarget::Win64_x64) {
            result.memory = true;
            return result;
        }
        result.x87 = true;
        result.eightbytes.push_back(AbiClass::X87);
        return result;
    }
    const uint32_t count = (type.size + 7) / 8;
    const AbiClass cls = type.scalar == ScalarAbiClass::Sse ? AbiClass::Sse : AbiClass::Integer;
    result.eightbytes.assign(count, cls);
    return result;
}

Classified classify_aggregate(
    const CallAbiTypeTable &table, CallAbiTarget target, const CallAbiType &type, uint32_t depth) {
    Classified result;
    if (type.size == 0) return result;
    if (type.is_opaque) {
        result.memory = true;
        return result;
    }
    if (target == CallAbiTarget::Win64_x64) {
        // Windows x64 passes/returns 1, 2, 4 and 8-byte aggregates in a single
        // integer register. Everything else is passed by reference.
        if (type.size == 1 || type.size == 2 || type.size == 4 || type.size == 8) {
            result.eightbytes.push_back(AbiClass::Integer);
        } else {
            result.memory = true;
        }
        return result;
    }

    // SysV x86-64: at most two eightbytes in registers.
    if (type.size > 16) {
        result.memory = true;
        return result;
    }
    const uint32_t count = (type.size + 7) / 8;
    result.eightbytes.assign(count, AbiClass::None);
    if (type.fields.empty()) {
        // A complete empty C++ record has size 1 and is passed as INTEGER.
        std::fill(result.eightbytes.begin(), result.eightbytes.end(), AbiClass::Integer);
        return result;
    }
    for (const auto &field : type.fields) {
        if (field.type >= table.types.size()) {
            result.memory = true;
            return result;
        }
        if (field.bit_width != 0) {
            // SysV classifies a bitfield by the bits it actually occupies, not
            // by the alignment or size of its declared type. Packed bitfields
            // may straddle an eightbyte boundary and must mark every touched
            // eightbyte as INTEGER.
            const uint64_t start_bit = field.bit_offset;
            const uint64_t end_bit = start_bit + field.bit_width;
            if (end_bit > static_cast<uint64_t>(type.size) * 8) {
                result.memory = true;
                return result;
            }
            const size_t first = static_cast<size_t>(start_bit / 64);
            const size_t last = static_cast<size_t>((end_bit - 1) / 64);
            if (last >= result.eightbytes.size()) {
                result.memory = true;
                return result;
            }
            for (size_t i = first; i <= last; ++i)
                result.eightbytes[i] = merge_class(result.eightbytes[i], AbiClass::Integer);
            continue;
        }
        const auto &field_type = table.types[field.type];
        if (field_type.align > 1 && field.offset % field_type.align != 0) {
            result.memory = true;
            return result;
        }
        if (field.offset >= type.size) continue;
        const Classified field_class = classify_type(table, target, field.type, depth + 1);
        if (field_class.unsupported) {
            result.unsupported = true;
            return result;
        }
        if (field_class.memory) {
            result.memory = true;
            return result;
        }
        if (field_class.x87) result.x87 = true;
        for (size_t i = 0; i < field_class.eightbytes.size(); ++i) {
            const size_t target_index = static_cast<size_t>(field.offset / 8) + i;
            if (target_index >= result.eightbytes.size()) {
                result.memory = true;
                return result;
            }
            result.eightbytes[target_index] = merge_class(result.eightbytes[target_index], field_class.eightbytes[i]);
        }
    }
    return result;
}

Classified classify_type(const CallAbiTypeTable &table, CallAbiTarget target, uint32_t index, uint32_t depth) {
    Classified result;
    if (index >= table.types.size() || depth > 32) {
        result.memory = true;
        return result;
    }
    const auto &type = table.types[index];
    if (type.size == 0) return result;
    if (type.is_opaque || type.is_polymorphic) {
        result.unsupported = true;
        return result;
    }
    if (type.scalar != ScalarAbiClass::None) return classify_scalar(type, target);
    if (type.element_type != kInvalidType) {
        if (index >= table.types.size() || type.element_type >= table.types.size()) {
            result.memory = true;
            return result;
        }
        if (type.array_count == 0) {
            // Alias: the underlying type's classification is authoritative.
            return classify_type(table, target, type.element_type, depth + 1);
        }
        const auto &element = table.types[type.element_type];
        if (element.size == 0) {
            result.memory = true;
            return result;
        }
        const uint32_t count = (type.size + 7) / 8;
        result.eightbytes.assign(count, AbiClass::None);
        for (uint32_t i = 0; i < type.array_count; ++i) {
            const uint32_t offset = i * element.size;
            if (offset >= type.size) break;
            const Classified element_class = classify_type(table, target, type.element_type, depth + 1);
            if (element_class.unsupported) {
                result.unsupported = true;
                return result;
            }
            if (element_class.memory) {
                result.memory = true;
                return result;
            }
            if (element_class.x87) result.x87 = true;
            for (size_t j = 0; j < element_class.eightbytes.size(); ++j) {
                const size_t target_index = static_cast<size_t>(offset / 8) + j;
                if (target_index >= result.eightbytes.size()) {
                    result.memory = true;
                    return result;
                }
                result.eightbytes[target_index] =
                    merge_class(result.eightbytes[target_index], element_class.eightbytes[j]);
            }
        }
        return result;
    }
    return classify_aggregate(table, target, type, depth);
}

uint32_t count_class(const Classified &value, AbiClass cls) {
    return static_cast<uint32_t>(std::count(value.eightbytes.begin(), value.eightbytes.end(), cls));
}

void assign_sysv_stack(CallAbiSignature &signature, CallAbiValue &value) {
    const uint32_t alignment = value.align >= 16 ? 16 : 8;
    signature.stack_bytes = align_up(signature.stack_bytes, alignment);
    value.stack_offset = signature.stack_bytes;
    value.in_memory = true;
    signature.stack_bytes += align_up(value.size == 0 ? 8 : value.size, 8);
}

CallAbiSignature classify_sysv(const CallAbiTypeTable &table, uint32_t return_type,
    const std::vector<uint32_t> &parameters, const CallAbiOptions &options) {
    CallAbiSignature signature;
    signature.target = CallAbiTarget::SysV_x86_64;
    signature.has_this = options.has_this;
    signature.variadic = options.variadic;

    const Classified result = classify_type(table, signature.target, return_type, 0);
    if (return_type < table.types.size()) {
        signature.result.type = return_type;
        signature.result.size = table.types[return_type].size;
        signature.result.align = table.types[return_type].align;
    }
    if (result.unsupported) {
        signature.unsupported = true;
    } else if (result.memory) {
        signature.sret = true;
        signature.result.indirect = true;
        signature.gp_registers = 1;               // hidden return pointer in RDI
        signature.result.gp_register_start = 0;   // hidden pointer in RDI
    } else if (result.x87) {
        signature.result.x87 = true;
        signature.x87_registers = 1;
    } else {
        signature.result.eightbytes = result.eightbytes;
        signature.result.gp_register_start = 0;
        signature.result.sse_register_start = 0;
    }
    if (options.has_this) ++signature.gp_registers;

    for (const uint32_t parameter : parameters) {
        CallAbiValue value;
        value.type = parameter;
        if (parameter < table.types.size()) {
            value.size = table.types[parameter].size;
            value.align = table.types[parameter].align;
        }
        const Classified classified = classify_type(table, signature.target, parameter, 0);
        if (classified.unsupported) {
            signature.unsupported = true;
            signature.arguments.push_back(std::move(value));
            continue;
        }
        if (classified.memory || classified.x87) {
            value.x87 = classified.x87;
            value.eightbytes = classified.eightbytes;
            assign_sysv_stack(signature, value);
        } else {
            const uint32_t gp = count_class(classified, AbiClass::Integer);
            const uint32_t sse = count_class(classified, AbiClass::Sse) + count_class(classified, AbiClass::Vector);
            if (signature.gp_registers + gp > 6 || signature.sse_registers + sse > 8) {
                value.eightbytes = classified.eightbytes;
                signature.register_exhausted = true;
                assign_sysv_stack(signature, value);
            } else {
                value.gp_register_start = signature.gp_registers;
                value.sse_register_start = signature.sse_registers;
                signature.gp_registers += gp;
                signature.sse_registers += sse;
                value.gp_registers = gp;
                value.sse_registers = sse;
                value.eightbytes = classified.eightbytes;
            }
        }
        signature.arguments.push_back(std::move(value));
    }
    signature.vector_register_count = options.variadic ? signature.sse_registers : 0;
    return signature;
}

CallAbiSignature classify_win64(const CallAbiTypeTable &table, uint32_t return_type,
    const std::vector<uint32_t> &parameters, const CallAbiOptions &options) {
    CallAbiSignature signature;
    signature.target = CallAbiTarget::Win64_x64;
    signature.has_this = options.has_this;
    signature.variadic = options.variadic;
    signature.shadow_space_bytes = 32;

    const Classified result = classify_type(table, signature.target, return_type, 0);
    if (return_type < table.types.size()) {
        signature.result.type = return_type;
        signature.result.size = table.types[return_type].size;
        signature.result.align = table.types[return_type].align;
    }
    // Win64 allocates four positional argument slots. A hidden sret pointer and
    // `this` consume slots too, so the first visible argument may start at RCX,
    // RDX or R8 rather than always at RCX.
    uint32_t argument_slot = 0;
    const bool vector_return =
        return_type < table.types.size() && table.types[return_type].is_vector && table.types[return_type].size <= 32;
    if (result.unsupported) {
        signature.unsupported = true;
    } else if (vector_return) {
        // __m128/__m256 values are passed by reference but returned in XMM0 or
        // YMM0. AVX2 is assumed for 256-bit vectors (see platform-support).
        signature.result.eightbytes = {AbiClass::Vector};
        signature.result.sse_registers = 1;
        signature.result.sse_register_start = 0;
    } else if (result.memory || result.x87 || result.eightbytes.size() > 1) {
        signature.sret = true;
        signature.result.indirect = true;
        signature.gp_registers = 1;   // hidden return pointer in RCX
        signature.result.gp_register_start = 0;
        argument_slot = 1;
    } else if (!result.eightbytes.empty() && result.eightbytes.front() == AbiClass::Sse) {
        // XMM0 returns a scalar; it does not consume an argument register.
        signature.result.eightbytes = result.eightbytes;
        signature.result.sse_registers = 1;
        signature.result.sse_register_start = 0;
    } else if (!result.eightbytes.empty()) {
        // RAX returns a scalar/aggregate; it does not consume an argument
        // register. Only sret above adds a hidden argument pointer.
        signature.result.eightbytes = result.eightbytes;
        signature.result.gp_registers = 1;
        signature.result.gp_register_start = 0;
    }
    if (options.has_this) {
        ++signature.gp_registers;
        ++argument_slot;
    }

    for (const uint32_t parameter : parameters) {
        CallAbiValue value;
        value.type = parameter;
        if (parameter < table.types.size()) {
            value.size = table.types[parameter].size;
            value.align = table.types[parameter].align;
        }
        const uint32_t slot = argument_slot++;
        const Classified classified = classify_type(table, signature.target, parameter, 0);
        if (classified.unsupported) {
            signature.unsupported = true;
            signature.arguments.push_back(std::move(value));
            continue;
        }
        const bool by_reference = classified.memory || classified.x87 || classified.eightbytes.size() > 1;
        const bool in_sse =
            !by_reference && !classified.eightbytes.empty() && classified.eightbytes.front() == AbiClass::Sse;
        if (slot >= 4) {
            // The fifth and later slots are stack slots. A by-reference value
            // stores its pointer there; a scalar stores its value.
            signature.register_exhausted = true;
            value.in_memory = true;
            value.indirect = by_reference;
            value.eightbytes = classified.eightbytes;
            value.stack_offset = signature.shadow_space_bytes + signature.stack_bytes;
            signature.stack_bytes += 8;
        } else if (by_reference) {
            value.indirect = true;
            value.eightbytes = classified.eightbytes;
            value.gp_register_start = slot;
            ++signature.gp_registers;
            value.gp_registers = 1;
        } else if (in_sse) {
            value.sse_register_start = slot;
            ++signature.sse_registers;
            value.sse_registers = 1;
            value.eightbytes = classified.eightbytes;
            if (options.variadic) {
                // Variadic floating-point values are duplicated in the
                // positional GP register as well as the XMM register.
                value.gp_register_start = slot;
                ++signature.gp_registers;
                value.gp_registers = 1;
            }
        } else {
            value.gp_register_start = slot;
            ++signature.gp_registers;
            value.gp_registers = 1;
            value.eightbytes = classified.eightbytes;
        }
        signature.arguments.push_back(std::move(value));
    }
    return signature;
}

}   // namespace

CallAbiTypeTable build_call_abi_types(const ABIModule &module) {
    CallAbiTypeTable table;
    table.types.resize(module.types.size());
    for (uint32_t i = 0; i < module.types.size(); ++i) {
        const auto &type = module.types[i];
        auto &entry = table.types[i];
        entry.size = type.size;
        entry.align = type.align == 0 ? 1 : type.align;
        entry.is_opaque = (type.flags & type_opaque) != 0;
        entry.is_polymorphic = (type.flags & type_polymorphic) != 0;
        switch (type.kind) {
            case TypeKind::PRIMITIVE: entry.scalar = primitive_scalar(type.primitive_abi); break;
            case TypeKind::POINTER:
            case TypeKind::ENUM:      entry.scalar = ScalarAbiClass::Integer; break;
            case TypeKind::RECORD:
                for (uint32_t field_index = 0; field_index < type.field_count; ++field_index) {
                    const auto &field = module.fields[type.field_begin + field_index];
                    CallAbiField abi_field;
                    abi_field.offset = field.offset;
                    abi_field.type = type_index(module, field.type_id);
                    if ((field.flags & field_bitfield) != 0) {
                        abi_field.bit_offset = field.offset * 8 + ((field.flags >> field_bit_offset_shift) & 0xFF);
                        abi_field.bit_width = (field.flags >> field_bit_width_shift) & 0xFF;
                    }
                    entry.fields.push_back(abi_field);
                }
                break;
            case TypeKind::ALIAS:
                if (type.field_count > 0) {
                    const auto &field = module.fields[type.field_begin];
                    entry.element_type = type_index(module, field.type_id);
                }
                break;
            case TypeKind::ARRAY:
                entry.array_count = type.array_count;
                if (type.element_type.lo != 0 || type.element_type.hi != 0)
                    entry.element_type = type_index(module, type.element_type);
                break;
            case TypeKind::FUNC:
            case TypeKind::NAMESPACE: break;
        }
    }

    // Recover array element identity from the recorded source spelling. AMC
    // keeps the element spelling in `Type::name`; this is a best-effort bridge
    // until the IR carries an explicit element TypeID.
    for (uint32_t i = 0; i < table.types.size(); ++i) {
        const auto &type = module.types[i];
        auto &entry = table.types[i];
        if (type.kind != TypeKind::ARRAY || entry.array_count == 0 || type.size == 0) continue;
        if (entry.element_type != kInvalidType) continue;
        const uint32_t element_size = type.size / entry.array_count;
        if (element_size == 0 || element_size * entry.array_count != type.size) continue;
        uint32_t best = kInvalidType;
        size_t best_name = 0;
        for (uint32_t j = 0; j < table.types.size(); ++j) {
            if (j == i) continue;
            const auto &candidate = module.types[j];
            if (candidate.size != element_size || candidate.name.empty()) continue;
            if (type.name.find(candidate.name) == std::string::npos) continue;
            if (candidate.name.size() > best_name) {
                best = j;
                best_name = candidate.name.size();
            }
        }
        if (best == kInvalidType) {
            // A primitive fallback is only safe when the name itself says which
            // primitive this is; guessing int vs float by size would be wrong.
            for (uint32_t j = 0; j < table.types.size(); ++j) {
                const auto &candidate = module.types[j];
                if (j == i || candidate.kind != TypeKind::PRIMITIVE) continue;
                if (candidate.size != element_size) continue;
                if (type.name.find(candidate.name) != std::string::npos) {
                    best = j;
                    break;
                }
            }
        }
        entry.element_type = best;
    }
    return table;
}

CallAbiSignature classify_call(const CallAbiTypeTable &table, CallAbiTarget target, uint32_t return_type,
    const std::vector<uint32_t> &parameters, const CallAbiOptions &options) {
    if (target == CallAbiTarget::Win64_x64) return classify_win64(table, return_type, parameters, options);
    return classify_sysv(table, return_type, parameters, options);
}

bool call_abi_target_for_module(const ABIModule &module, CallAbiTarget &target) {
    // AMC arch encoding: 0 = x86_64. Other architectures are out of scope for
    // these two classifiers.
    if (module.arch != 0) return false;
    if (module.calling_convention == 1) {   // ms_abi
        target = CallAbiTarget::Win64_x64;
        return true;
    }
    if (module.calling_convention == 0 && module.os == 1) {   // Windows default
        target = CallAbiTarget::Win64_x64;
        return true;
    }
    target = CallAbiTarget::SysV_x86_64;
    return true;
}

bool call_abi_target_for_function(const ABIModule &module, const Function &function, CallAbiTarget &target) {
    if (module.arch != 0) return false;
    switch (function.calling_convention) {
        case function_cc_sysv64:     target = CallAbiTarget::SysV_x86_64; return true;
        case function_cc_win64:      target = CallAbiTarget::Win64_x64; return true;
        case function_cc_vectorcall:
        case function_cc_regcall:    return false;
        default:                     return call_abi_target_for_module(module, target);
    }
}

CallAbiSignature classify_function(
    const ABIModule &module, const Function &function, CallAbiTarget target, CallAbiOptions options) {
    const CallAbiTypeTable table = build_call_abi_types(module);
    const uint32_t return_type = type_index(module, function.return_type);
    std::vector<uint32_t> parameters;
    parameters.reserve(function.params.size());
    for (const auto &parameter : function.params)
        parameters.push_back(type_index(module, parameter.type_id));
    if ((function.flags & function_has_this) != 0) options.has_this = true;
    if ((function.flags & function_variadic) != 0) options.variadic = true;
    CallAbiTarget function_target;
    if (call_abi_target_for_function(module, function, function_target)) target = function_target;
    return classify_call(table, target, return_type, parameters, options);
}

void recompute_call_abi(ABIModule &module) {
    module.call_abi.clear();
    CallAbiTarget target;
    if (!call_abi_target_for_module(module, target)) return;
    const CallAbiTypeTable table = build_call_abi_types(module);
    for (const auto &function : module.functions) {
        const uint32_t function_return = type_index(module, function.return_type);
        std::vector<uint32_t> parameters;
        parameters.reserve(function.params.size());
        for (const auto &parameter : function.params)
            parameters.push_back(type_index(module, parameter.type_id));
        CallAbiTarget function_target;
        if (!call_abi_target_for_function(module, function, function_target)) continue;
        CallAbiOptions options;
        options.has_this = (function.flags & function_has_this) != 0;
        options.variadic = (function.flags & function_variadic) != 0;
        const CallAbiSignature signature = classify_call(table, function_target, function_return, parameters, options);
        if (signature.unsupported) continue;
        module.call_abi.push_back({function.signature, static_cast<uint32_t>(function_target), call_abi_record_version,
            call_abi_hash(signature)});
    }
}

const CallAbiRecord *find_call_abi(const ABIModule &module, Hash128 function_signature) {
    for (const auto &record : module.call_abi)
        if (record.function_signature.lo == function_signature.lo
            && record.function_signature.hi == function_signature.hi)
            return &record;
    return nullptr;
}

Hash128 call_abi_hash(const CallAbiSignature &signature) {
    std::string bytes;
    constexpr char magic[] = "AMC-CALLABI";
    bytes.append(magic, sizeof(magic) - 1);
    append_u16(bytes, 1);
    append_u32(bytes, static_cast<uint32_t>(signature.target));
    uint32_t flags = 0;
    if (signature.sret) flags |= 1u << 0;
    if (signature.has_this) flags |= 1u << 1;
    if (signature.variadic) flags |= 1u << 2;
    if (signature.register_exhausted) flags |= 1u << 3;
    if (signature.unsupported) flags |= 1u << 4;
    append_u32(bytes, flags);
    append_u32(bytes, signature.gp_registers);
    append_u32(bytes, signature.sse_registers);
    append_u32(bytes, signature.x87_registers);
    append_u32(bytes, signature.vector_register_count);
    append_u32(bytes, signature.stack_bytes);
    append_u32(bytes, signature.shadow_space_bytes);
    append_value(bytes, signature.result);
    append_u32(bytes, static_cast<uint32_t>(signature.arguments.size()));
    for (const auto &argument : signature.arguments)
        append_value(bytes, argument);
    return hash_text(std::string_view(bytes), 0x43414C4C41424931ULL);   // "CALLABI1"
}

const char *call_abi_target_name(CallAbiTarget target) {
    switch (target) {
        case CallAbiTarget::SysV_x86_64: return "sysv_x86_64";
        case CallAbiTarget::Win64_x64:   return "win64_x64";
    }
    return "unknown";
}

const char *call_abi_class_name(AbiClass value) {
    switch (value) {
        case AbiClass::None:    return "none";
        case AbiClass::Integer: return "integer";
        case AbiClass::Sse:     return "sse";
        case AbiClass::X87:     return "x87";
        case AbiClass::Vector:  return "vector";
        case AbiClass::Memory:  return "memory";
    }
    return "unknown";
}

const char *scalar_abi_class_name(ScalarAbiClass value) {
    switch (value) {
        case ScalarAbiClass::None:    return "none";
        case ScalarAbiClass::Integer: return "integer";
        case ScalarAbiClass::Sse:     return "sse";
        case ScalarAbiClass::X87:     return "x87";
    }
    return "unknown";
}

}   // namespace skl::amc::ir

#include <cstdint>
#include <vector>
import skl.amc.core;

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

import mcpplibs.mtest;

using mcpplibs::mtest::expect;

using skl::amc::ABIModule;
using skl::amc::Field;
using skl::amc::Function;
using skl::amc::PrimitiveABIKind;
using skl::amc::Type;
using skl::amc::TypeKind;
using skl::amc::ir::AbiClass;
using skl::amc::ir::CallAbiOptions;
using skl::amc::ir::CallAbiSignature;
using skl::amc::ir::CallAbiTarget;
using skl::amc::ir::CallAbiType;
using skl::amc::ir::CallAbiTypeTable;
using skl::amc::ir::ScalarAbiClass;

namespace {

uint32_t add_scalar(CallAbiTypeTable &table, uint32_t size, ScalarAbiClass scalar) {
    CallAbiType type;
    type.size = size;
    type.align = size == 0 ? 1 : size;
    type.scalar = scalar;
    table.types.push_back(type);
    return static_cast<uint32_t>(table.types.size() - 1);
}

uint32_t add_vector(CallAbiTypeTable &table, uint32_t size) {
    const uint32_t index = add_scalar(table, size, ScalarAbiClass::Sse);
    table.types[index].is_vector = true;
    return index;
}

uint32_t add_aggregate(CallAbiTypeTable &table, uint32_t size, uint32_t align,
    std::initializer_list<skl::amc::ir::CallAbiField> fields = {}) {
    CallAbiType type;
    type.size = size;
    type.align = align;
    type.fields.assign(fields.begin(), fields.end());
    table.types.push_back(type);
    return static_cast<uint32_t>(table.types.size() - 1);
}

uint32_t add_array(CallAbiTypeTable &table, uint32_t size, uint32_t align, uint32_t element, uint32_t count) {
    CallAbiType type;
    type.size = size;
    type.align = align;
    type.element_type = element;
    type.array_count = count;
    table.types.push_back(type);
    return static_cast<uint32_t>(table.types.size() - 1);
}

skl::amc::Hash128 id(const char *name) {
    uint64_t lo = 14'695'981'039'346'656'037ULL;
    uint64_t hi = 1'099'511'628'211ULL + 0X54595045ULL;
    for (const char *cursor = name; cursor != nullptr && *cursor != '\0'; ++cursor) {
        lo = (lo ^ static_cast<unsigned char>(*cursor)) * 1'099'511'628'211ULL;
        hi = (hi ^ (static_cast<unsigned char>(*cursor) + 31)) * 14'029'467'366'897'019'727ULL;
    }
    return {lo, hi};
}

}   // namespace

mcpplibs::mtest::UTest sysv_x86_64_scalar_and_aggregate_eightbyte_classes{
    "SysV x86-64 scalar and aggregate eightbyte classes", [] {
        CallAbiTypeTable table;
        const uint32_t i32 = add_scalar(table, 4, ScalarAbiClass::Integer);
        const uint32_t f32 = add_scalar(table, 4, ScalarAbiClass::Sse);
        const uint32_t f64 = add_scalar(table, 8, ScalarAbiClass::Sse);
        const uint32_t pair = add_aggregate(table, 8, 4,
            {
                {0, i32},
                {4, i32}
        });
        const uint32_t mixed_eightbyte = add_aggregate(table, 8, 4,
            {
                {0, f32},
                {4, i32}
        });
        const uint32_t pair16 = add_aggregate(table, 16, 4,
            {
                {0, i32},
                {8, i32}
        });
        const uint32_t mixed = add_aggregate(table, 16, 8,
            {
                {0, f64},
                {8, i32}
        });
        const uint32_t doubles = add_aggregate(table, 16, 8,
            {
                {0, f64},
                {8, f64}
        });
        const uint32_t big = add_aggregate(table, 24, 8,
            {
                { 0, i32},
                { 8, i32},
                {16, i32}
        });
        const uint32_t long_double = add_scalar(table, 16, ScalarAbiClass::X87);
        const uint32_t over_aligned = add_aggregate(table, 24, 32);
        const uint32_t misaligned = add_aggregate(table, 8, 1,
            {
                {1, i32}
        });
        const uint32_t array = add_array(table, 16, 8, f64, 2);
        const uint32_t narrow_bits = add_aggregate(table, 4, 4,
            {
                {0, i32, 0,  4},
                {0, i32, 4, 20}
        });
        const uint32_t packed_bits = add_aggregate(table, 8, 1,
            {
                {1, i32, 8, 31}
        });
        const uint32_t spanning_bits = add_aggregate(table, 9, 1,
            {
                {0, i32,  0, 63},
                {7, i32, 63,  2}
        });
        const uint32_t bits_and_double = add_aggregate(table, 16, 8,
            {
                {0, i32, 0, 4},
                {8, f64, 0, 0}
        });

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {pair, i32});
            expect(signature.arguments.size() == 2);
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});
            expect(signature.arguments[0].gp_registers == 1);
            expect(signature.arguments[1].gp_registers == 1);
            expect(signature.gp_registers == 2);
            expect(!(signature.sret));
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {pair16});
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer, AbiClass::Integer});
            expect(signature.arguments[0].gp_registers == 2);
        }

        {
            const auto signature =
                skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {mixed_eightbyte});
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {mixed});
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Sse, AbiClass::Integer});
            expect(signature.arguments[0].sse_registers == 1);
            expect(signature.arguments[0].gp_registers == 1);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {doubles});
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Sse, AbiClass::Sse});
            expect(signature.sse_registers == 2);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {array});
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Sse, AbiClass::Sse});
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {big});
            expect(signature.arguments[0].in_memory);
            expect(signature.arguments[0].stack_offset == 0);
            expect(signature.stack_bytes == 24);
            expect(signature.shadow_space_bytes == 0);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {big, big});
            expect(signature.arguments[0].stack_offset == 0);
            expect(signature.arguments[1].stack_offset == 24);
            expect(signature.stack_bytes == 48);
            expect(signature.stack_alignment == 16);
        }

        {
            const auto signature =
                skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {long_double, over_aligned});
            expect(signature.arguments[0].stack_offset == 0);
            expect(signature.arguments[1].stack_offset == 32);
            expect(signature.stack_bytes == 56);
            expect(signature.stack_alignment == 32);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {misaligned});
            expect(signature.arguments[0].in_memory);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {narrow_bits});
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});
            expect(signature.arguments[0].gp_registers == 1);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {packed_bits});
            expect(!(signature.arguments[0].in_memory));
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {spanning_bits});
            expect(!(signature.arguments[0].in_memory));
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer, AbiClass::Integer});
            expect(signature.arguments[0].gp_registers == 2);
        }

        {
            const auto signature =
                skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {bits_and_double});
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer, AbiClass::Sse});
            expect(signature.arguments[0].gp_registers == 1);
            expect(signature.arguments[0].sse_registers == 1);
        }

        {
            const auto signature = skl::amc::ir::classify_call(
                table, CallAbiTarget::SysV_x86_64, i32, {i32, i32, i32, i32, i32, i32, i32});
            expect(signature.register_exhausted);
            expect(signature.gp_registers == 6);
            expect(signature.arguments.back().in_memory);
            expect(signature.arguments.back().stack_offset == 0);
            expect(signature.stack_bytes == 8);
        }
    }};

mcpplibs::mtest::UTest sysv_x86_64_return_sret_this_and_variadic{
    "SysV x86-64 return, sret, this and variadic", [] {
        CallAbiTypeTable table;
        const uint32_t i32 = add_scalar(table, 4, ScalarAbiClass::Integer);
        const uint32_t f32 = add_scalar(table, 4, ScalarAbiClass::Sse);
        const uint32_t f64 = add_scalar(table, 8, ScalarAbiClass::Sse);
        const uint32_t pair = add_aggregate(table, 8, 4,
            {
                {0, i32},
                {4, i32}
        });
        const uint32_t mixed_eightbyte = add_aggregate(table, 8, 4,
            {
                {0, f32},
                {4, i32}
        });
        const uint32_t big = add_aggregate(table, 24, 8,
            {
                { 0, i32},
                { 8, i32},
                {16, i32}
        });
        const uint32_t long_double = add_scalar(table, 16, ScalarAbiClass::X87);

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, pair, {});
            expect(!(signature.sret));
            expect(signature.result.eightbytes == std::vector<AbiClass>{AbiClass::Integer});
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, big, {});
            expect(signature.sret);
            expect(signature.result.indirect);
            expect(signature.gp_registers == 1);
        }

        {
            CallAbiOptions options;
            options.has_this = true;
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, big, {i32}, options);
            expect(signature.sret);
            expect(signature.has_this);
            expect(signature.gp_registers == 3);   // sret + this + i32
            expect(signature.arguments[0].gp_register_start == 2);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {long_double});
            expect(signature.arguments[0].x87);
            expect(signature.arguments[0].in_memory);
            expect(signature.arguments[0].stack_offset == 0);
            expect(signature.stack_bytes == 16);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, long_double, {});
            expect(!(signature.sret));
            expect(signature.result.x87);
            expect(signature.x87_registers == 1);
        }

        {
            const uint32_t void_type = add_scalar(table, 0, ScalarAbiClass::None);
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, void_type, {});
            expect(signature.gp_registers == 0);
            expect(signature.result.eightbytes.empty());
        }

        {
            ABIModule module;
            // ABIX wire encoding: a real artifact always names its target.
            module.arch = 1;
            Type int_type;
            int_type.name = "int";
            int_type.kind = TypeKind::PRIMITIVE;
            int_type.id = id("prim:i32");
            int_type.size = 4;
            int_type.align = 4;
            int_type.primitive_abi =
                skl::amc::primitive_abi(4, PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true);
            module.types.push_back(int_type);
            Type double_type;
            double_type.name = "double";
            double_type.kind = TypeKind::PRIMITIVE;
            double_type.id = id("prim:fieee64");
            double_type.size = 8;
            double_type.align = 8;
            double_type.primitive_abi =
                skl::amc::primitive_abi(8, PrimitiveABIKind::AMC_FLOAT, skl::amc::FloatFormat::IEEE64, false);
            module.types.push_back(double_type);
            Function function;
            function.name = "variadic_fn";
            function.return_type = int_type.id;
            function.params = {
                {"value", double_type.id, 0}
            };
            function.flags = skl::amc::function_variadic;
            const auto signature = skl::amc::ir::classify_function(module, function, CallAbiTarget::SysV_x86_64);
            expect(signature.variadic);
            expect(signature.vector_register_count == 1);
        }

        {
            CallAbiOptions options;
            options.variadic = true;
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {f64}, options);
            expect(signature.variadic);
            expect(signature.vector_register_count == 1);
        }
    }};

mcpplibs::mtest::UTest vector_values_follow_sysv_sse_and_win64_by_reference_rules{
    "vector values follow SysV SSE and Win64 by-reference rules", [] {
        CallAbiTypeTable table;
        const uint32_t i32 = add_scalar(table, 4, ScalarAbiClass::Integer);
        const uint32_t vec128 = add_vector(table, 16);
        const uint32_t vec256 = add_vector(table, 32);
        const uint32_t vec512 = add_vector(table, 64);

        const auto sysv = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {vec128});
        expect(sysv.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Vector});
        expect(sysv.sse_registers == 1);

        const auto sysv_avx2 = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {vec256});
        expect(sysv_avx2.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Vector});
        expect(sysv_avx2.sse_registers == 1);

        const auto sysv_wide = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {vec512});
        expect(sysv_wide.arguments[0].in_memory);

        const auto win = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {vec128});
        expect(win.arguments[0].indirect);
        expect(win.arguments[0].stack_offset == UINT32_MAX);
    }};

mcpplibs::mtest::UTest win64_x64_scalar_aggregate_sret_this_and_variadic{
    "Win64 x64 scalar, aggregate, sret, this and variadic", [] {
        CallAbiTypeTable table;
        const uint32_t i32 = add_scalar(table, 4, ScalarAbiClass::Integer);
        const uint32_t i64 = add_scalar(table, 8, ScalarAbiClass::Integer);
        const uint32_t f64 = add_scalar(table, 8, ScalarAbiClass::Sse);
        const uint32_t small = add_aggregate(table, 8, 8,
            {
                {0, i32},
                {4, i32}
        });
        const uint32_t big = add_aggregate(table, 16, 8,
            {
                {0, i64},
                {8, i64}
        });
        const uint32_t vec128 = add_vector(table, 16);
        const uint32_t vec256 = add_vector(table, 32);

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, f64});
            expect(signature.gp_registers == 1);   // first arg
            expect(signature.sse_registers == 1);
            expect(signature.arguments[0].gp_register_start == 0);
            expect(signature.arguments[1].sse_register_start == 1);
        }

        {
            const auto signature =
                skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, f64, i32, f64});
            expect(signature.arguments[0].gp_register_start == 0);
            expect(signature.arguments[1].sse_register_start == 1);
            expect(signature.arguments[2].gp_register_start == 2);
            expect(signature.arguments[3].sse_register_start == 3);
            expect(signature.gp_registers == 2);
            expect(signature.sse_registers == 2);
            expect(!(signature.register_exhausted));
        }

        {
            const auto signature =
                skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, i32, i32, i32, f64});
            expect(signature.register_exhausted);
            expect(signature.sse_registers == 0);
            expect(signature.arguments[4].in_memory);
            expect(signature.arguments[4].stack_offset == 32);
            expect(signature.stack_bytes == 8);
        }

        {
            const auto signature =
                skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, i32, i32, i32, big});
            expect(signature.arguments[4].in_memory);
            expect(signature.arguments[4].indirect);
            expect(signature.arguments[4].stack_offset == 32);
            expect(signature.stack_bytes == 8);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {small});
            expect(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});
            expect(signature.arguments[0].indirect == false);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {big});
            expect(signature.arguments[0].indirect);
            expect(signature.arguments[0].stack_offset == UINT32_MAX);
            expect(signature.gp_registers == 1);
            expect(signature.shadow_space_bytes == 32);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, big, {i32});
            expect(signature.sret);
            expect(signature.result.indirect);
            expect(signature.gp_registers == 2);   // sret + i32
        }

        {
            CallAbiOptions options;
            options.has_this = true;
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, big, {i32}, options);
            expect(signature.sret);
            expect(signature.has_this);
            expect(signature.gp_registers == 3);   // sret + this + i32
            expect(signature.arguments[0].gp_register_start == 2);
        }

        {
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, small, {});
            expect(!(signature.sret));
            expect(signature.result.eightbytes == std::vector<AbiClass>{AbiClass::Integer});
        }

        {
            const auto xmm = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, vec128, {});
            expect(!(xmm.sret));
            expect(xmm.result.eightbytes == std::vector<AbiClass>{AbiClass::Vector});
            expect(xmm.result.sse_registers == 1);

            const auto ymm = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, vec256, {});
            expect(!(ymm.sret));
            expect(ymm.result.eightbytes == std::vector<AbiClass>{AbiClass::Vector});
            expect(ymm.result.sse_registers == 1);
        }

        {
            const uint32_t void_type = add_scalar(table, 0, ScalarAbiClass::None);
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, void_type, {});
            expect(signature.gp_registers == 0);
            expect(signature.result.eightbytes.empty());
        }

        {
            const auto signature =
                skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, i32, i32, i32, i32});
            expect(signature.register_exhausted);
            expect(signature.arguments.back().stack_offset == 32);
            expect(signature.stack_bytes == 8);
            expect(signature.stack_alignment == 16);
        }

        {
            const auto signature =
                skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, i32, i32, i32, i32, i32});
            expect(signature.arguments[4].stack_offset == 32);
            expect(signature.arguments[5].stack_offset == 40);
            expect(signature.stack_bytes == 16);
        }

        {
            CallAbiOptions options;
            options.variadic = true;
            const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {f64}, options);
            expect(signature.arguments[0].gp_registers == 1);
            expect(signature.arguments[0].sse_registers == 1);
            expect(signature.arguments[0].gp_register_start == 0);
            expect(signature.arguments[0].sse_register_start == 0);
            expect(signature.gp_registers == 1);   // duplicated GP slot
            expect(signature.sse_registers == 1);
        }

        {
            CallAbiOptions options;
            options.variadic = true;
            const auto signature =
                skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, f64}, options);
            expect(signature.arguments[1].gp_register_start == 1);
            expect(signature.arguments[1].sse_register_start == 1);
            expect(signature.gp_registers == 2);
            expect(signature.sse_registers == 1);
        }
    }};

mcpplibs::mtest::UTest module_target_selection_is_explicit_and_conservative{
    "module target selection is explicit and conservative", [] {
        ABIModule module;
        // ABIX wire encoding: a real artifact always names its target.
        module.arch = 1;   // ABIX wire encoding: x86_64
        module.os = 0;
        module.calling_convention = 0;
        CallAbiTarget target;
        expect(skl::amc::ir::call_abi_target_for_module(module, target));
        expect(target == CallAbiTarget::SysV_x86_64);

        module.calling_convention = 1;
        expect(skl::amc::ir::call_abi_target_for_module(module, target));
        expect(target == CallAbiTarget::Win64_x64);

        module.calling_convention = 0;
        module.os = 1;
        expect(skl::amc::ir::call_abi_target_for_module(module, target));
        expect(target == CallAbiTarget::Win64_x64);

        module.arch = 2;   // aarch64: not modeled by this classifier
        expect(!(skl::amc::ir::call_abi_target_for_module(module, target)));
    }};

mcpplibs::mtest::UTest call_abi_digest_is_stable_and_shape_sensitive{
    "call-ABI digest is stable and shape-sensitive", [] {
        CallAbiTypeTable table;
        const uint32_t i32 = add_scalar(table, 4, ScalarAbiClass::Integer);
        const uint32_t f64 = add_scalar(table, 8, ScalarAbiClass::Sse);
        const auto base = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {i32, f64});
        const auto same = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {i32, f64});
        const auto win = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, f64});
        CallAbiOptions variadic;
        variadic.variadic = true;
        const auto variadic_call =
            skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {i32, f64}, variadic);

        const auto base_hash = skl::amc::ir::call_abi_hash(base);
        const auto same_hash = skl::amc::ir::call_abi_hash(same);
        expect(base_hash.lo == same_hash.lo);
        expect(base_hash.hi == same_hash.hi);
        const auto win_hash = skl::amc::ir::call_abi_hash(win);
        expect((base_hash.lo != win_hash.lo || base_hash.hi != win_hash.hi));
        const auto variadic_hash = skl::amc::ir::call_abi_hash(variadic_call);
        expect((base_hash.lo != variadic_hash.lo || base_hash.hi != variadic_hash.hi));
    }};

mcpplibs::mtest::UTest amc_module_adapter_resolves_types_and_fields{
    "AMC module adapter resolves types and fields", [] {
        ABIModule module;
        // ABIX wire encoding: a real artifact always names its target.
        module.arch = 1;
        Type int_type;
        int_type.name = "int";
        int_type.kind = TypeKind::PRIMITIVE;
        int_type.id = id("prim:i32");
        int_type.size = 4;
        int_type.align = 4;
        int_type.primitive_abi =
            skl::amc::primitive_abi(4, PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true);
        module.types.push_back(int_type);

        Type double_type;
        double_type.name = "double";
        double_type.kind = TypeKind::PRIMITIVE;
        double_type.id = id("prim:fieee64");
        double_type.size = 8;
        double_type.align = 8;
        double_type.primitive_abi =
            skl::amc::primitive_abi(8, PrimitiveABIKind::AMC_FLOAT, skl::amc::FloatFormat::IEEE64, false);
        module.types.push_back(double_type);

        Type array_type;
        array_type.name = "double[2]";
        array_type.kind = TypeKind::ARRAY;
        array_type.id = id("double[2]");
        array_type.size = 16;
        array_type.align = 8;
        array_type.array_count = 2;
        array_type.element_type = double_type.id;
        module.types.push_back(array_type);

        Type pair;
        pair.name = "Pair";
        pair.kind = TypeKind::RECORD;
        pair.id = id("Pair");
        pair.size = 8;
        pair.align = 4;
        pair.field_begin = 0;
        pair.field_count = 2;
        module.types.push_back(pair);
        module.fields.push_back({pair.id, "x", int_type.id, 0, 0});
        module.fields.push_back({pair.id, "y", int_type.id, 4, 0});

        Function function;
        function.name = "make_pair";
        function.return_type = pair.id;
        function.params = {
            {     "x",    int_type.id, 0},
            { "scale", double_type.id, 0},
            {"values",  array_type.id, 0}
        };

        const auto signature = skl::amc::ir::classify_function(module, function, CallAbiTarget::SysV_x86_64);
        expect(!(signature.sret));
        expect(signature.result.eightbytes == std::vector<AbiClass>{AbiClass::Integer});
        expect(signature.arguments.size() == 3);
        expect(signature.arguments[0].gp_registers == 1);
        expect(signature.arguments[1].sse_registers == 1);
        expect(signature.arguments[2].eightbytes == std::vector<AbiClass>{AbiClass::Sse, AbiClass::Sse});
        expect(signature.gp_registers == 1);
        expect(signature.sse_registers == 3);

        function.owner_type = pair.id;   // owner alone must not imply `this`
        const auto owned = skl::amc::ir::classify_function(module, function, CallAbiTarget::SysV_x86_64);
        expect(owned.gp_registers == 1);

        function.flags |= skl::amc::function_has_this;
        const auto with_this = skl::amc::ir::classify_function(module, function, CallAbiTarget::SysV_x86_64);
        expect(with_this.gp_registers == 2);

        function.calling_convention = skl::amc::function_cc_win64;
        const auto explicit_win64 = skl::amc::ir::classify_function(module, function, CallAbiTarget::SysV_x86_64);
        expect(explicit_win64.target == CallAbiTarget::Win64_x64);
        expect(explicit_win64.shadow_space_bytes == 32);
    }};

mcpplibs::mtest::UTest amc_module_adapter_reads_bitfield_flags_and_rejects_polymorphic_values{
    "AMC module adapter reads bitfield flags and rejects polymorphic values", [] {
        ABIModule module;
        // ABIX wire encoding: a real artifact always names its target.
        module.arch = 1;
        Type int_type;
        int_type.name = "unsigned int";
        int_type.kind = TypeKind::PRIMITIVE;
        int_type.id = id("prim:u32");
        int_type.size = 4;
        int_type.align = 4;
        int_type.primitive_abi =
            skl::amc::primitive_abi(4, PrimitiveABIKind::AMC_UINT, skl::amc::FloatFormat::NONE, false);
        module.types.push_back(int_type);

        Type bits;
        bits.name = "Bits";
        bits.kind = TypeKind::RECORD;
        bits.id = id("Bits");
        bits.size = 9;
        bits.align = 1;
        bits.field_begin = 0;
        bits.field_count = 2;
        module.types.push_back(bits);
        const uint32_t first_width = 63U << skl::amc::field_bit_width_shift;
        const uint32_t second_width = 2U << skl::amc::field_bit_width_shift;
        const uint32_t second_offset = 7U << skl::amc::field_bit_offset_shift;
        module.fields.push_back({bits.id, "a", int_type.id, 0, skl::amc::field_bitfield | first_width});
        module.fields.push_back(
            {bits.id, "b", int_type.id, 7, skl::amc::field_bitfield | second_offset | second_width});

        Function takes_bits;
        takes_bits.name = "takes_bits";
        takes_bits.return_type = int_type.id;
        takes_bits.params = {
            {"value", bits.id, 0}
        };
        const auto bits_signature = skl::amc::ir::classify_function(module, takes_bits, CallAbiTarget::SysV_x86_64);
        expect(!(bits_signature.unsupported));
        expect(bits_signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer, AbiClass::Integer});
        expect(bits_signature.arguments[0].gp_registers == 2);

        Type polymorphic;
        polymorphic.name = "Polymorphic";
        polymorphic.kind = TypeKind::RECORD;
        polymorphic.id = id("Polymorphic");
        polymorphic.size = 8;
        polymorphic.align = 8;
        polymorphic.flags = skl::amc::type_polymorphic;
        module.types.push_back(polymorphic);

        Function takes_polymorphic;
        takes_polymorphic.name = "takes_polymorphic";
        takes_polymorphic.return_type = int_type.id;
        takes_polymorphic.params = {
            {"value", polymorphic.id, 0}
        };
        const auto polymorphic_signature =
            skl::amc::ir::classify_function(module, takes_polymorphic, CallAbiTarget::SysV_x86_64);
        expect(polymorphic_signature.unsupported);

        module.functions.push_back(takes_bits);
        module.functions.push_back(takes_polymorphic);
        skl::amc::ir::recompute_call_abi(module);
        expect(module.call_abi.size() == 1);
        expect(module.call_abi[0].function_identity.lo == skl::amc::function_identity(takes_bits).lo);
    }};

mcpplibs::mtest::UTest array_call_abi_requires_an_explicit_element_identity{
    "array call ABI requires an explicit element identity", [] {
        ABIModule module;
        // ABIX wire encoding: a real artifact always names its target.
        module.arch = 1;
        Type int_type;
        int_type.name = "int";
        int_type.kind = TypeKind::PRIMITIVE;
        int_type.id = id("prim:i32");
        int_type.size = 4;
        int_type.align = 4;
        int_type.primitive_abi =
            skl::amc::primitive_abi(4, PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true);
        module.types.push_back(int_type);

        Type array_type;
        array_type.name = "int[2]";
        array_type.kind = TypeKind::ARRAY;
        array_type.id = id("int[2]");
        array_type.size = 8;
        array_type.align = 4;
        array_type.array_count = 2;
        module.types.push_back(array_type);

        Function takes_array;
        takes_array.name = "takes_array";
        takes_array.return_type = int_type.id;
        takes_array.params = {
            {"values", array_type.id, 0}
        };

        const auto unresolved_table = skl::amc::ir::build_call_abi_types(module);
        expect(unresolved_table.types[1].element_type == UINT32_MAX);
        const auto unresolved = skl::amc::ir::classify_function(module, takes_array, CallAbiTarget::SysV_x86_64);
        expect(unresolved.unsupported);

        module.types[1].element_type = int_type.id;
        const auto resolved = skl::amc::ir::classify_function(module, takes_array, CallAbiTarget::SysV_x86_64);
        expect(!(resolved.unsupported));
        expect(resolved.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});

        module.functions.push_back(takes_array);
        skl::amc::ir::recompute_call_abi(module);
        expect(module.call_abi.size() == 1);
    }};

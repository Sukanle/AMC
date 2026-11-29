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

#include <catch2/catch_test_macros.hpp>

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
    uint64_t hi = 1'099'511'628'211ULL + 0x54595045ULL;
    for (const char *cursor = name; cursor != nullptr && *cursor != '\0'; ++cursor) {
        lo = (lo ^ static_cast<unsigned char>(*cursor)) * 1'099'511'628'211ULL;
        hi = (hi ^ (static_cast<unsigned char>(*cursor) + 31)) * 14'029'467'366'897'019'727ULL;
    }
    return {lo, hi};
}

}   // namespace

TEST_CASE("SysV x86-64 scalar and aggregate eightbyte classes") {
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

    SECTION("an eight-byte integer pair uses one GP register") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {pair, i32});
        REQUIRE(signature.arguments.size() == 2);
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});
        REQUIRE(signature.arguments[0].gp_registers == 1);
        REQUIRE(signature.arguments[1].gp_registers == 1);
        REQUIRE(signature.gp_registers == 2);
        REQUIRE_FALSE(signature.sret);
    }

    SECTION("a sixteen-byte integer record uses two GP registers") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {pair16});
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer, AbiClass::Integer});
        REQUIRE(signature.arguments[0].gp_registers == 2);
    }

    SECTION("integer dominates a mixed eightbyte") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {mixed_eightbyte});
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});
    }

    SECTION("mixed record keeps SSE and INTEGER in separate eightbytes") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {mixed});
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Sse, AbiClass::Integer});
        REQUIRE(signature.arguments[0].sse_registers == 1);
        REQUIRE(signature.arguments[0].gp_registers == 1);
    }

    SECTION("two doubles use two SSE registers") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {doubles});
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Sse, AbiClass::Sse});
        REQUIRE(signature.sse_registers == 2);
    }

    SECTION("array element identity drives classification") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {array});
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Sse, AbiClass::Sse});
    }

    SECTION("more than two eightbytes is memory") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {big});
        REQUIRE(signature.arguments[0].in_memory);
        REQUIRE(signature.arguments[0].stack_offset == 0);
        REQUIRE(signature.stack_bytes == 24);
        REQUIRE(signature.shadow_space_bytes == 0);
    }

    SECTION("multiple memory arguments get sequential stack offsets") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {big, big});
        REQUIRE(signature.arguments[0].stack_offset == 0);
        REQUIRE(signature.arguments[1].stack_offset == 24);
        REQUIRE(signature.stack_bytes == 48);
        REQUIRE(signature.stack_alignment == 16);
    }

    SECTION("SysV stack slots honor over-aligned arguments") {
        const auto signature =
            skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {long_double, over_aligned});
        REQUIRE(signature.arguments[0].stack_offset == 0);
        REQUIRE(signature.arguments[1].stack_offset == 32);
        REQUIRE(signature.stack_bytes == 56);
        REQUIRE(signature.stack_alignment == 32);
    }

    SECTION("an unaligned field forces memory") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {misaligned});
        REQUIRE(signature.arguments[0].in_memory);
    }

    SECTION("bitfields are classified by the bits they occupy") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {narrow_bits});
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});
        REQUIRE(signature.arguments[0].gp_registers == 1);
    }

    SECTION("a packed bitfield does not make the record MEMORY") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {packed_bits});
        REQUIRE_FALSE(signature.arguments[0].in_memory);
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});
    }

    SECTION("a bitfield spanning an eightbyte boundary consumes two GP registers") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {spanning_bits});
        REQUIRE_FALSE(signature.arguments[0].in_memory);
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer, AbiClass::Integer});
        REQUIRE(signature.arguments[0].gp_registers == 2);
    }

    SECTION("bitfields merge as INTEGER next to SSE fields") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {bits_and_double});
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer, AbiClass::Sse});
        REQUIRE(signature.arguments[0].gp_registers == 1);
        REQUIRE(signature.arguments[0].sse_registers == 1);
    }

    SECTION("the seventh integer argument spills to the stack") {
        const auto signature =
            skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {i32, i32, i32, i32, i32, i32, i32});
        REQUIRE(signature.register_exhausted);
        REQUIRE(signature.gp_registers == 6);
        REQUIRE(signature.arguments.back().in_memory);
        REQUIRE(signature.arguments.back().stack_offset == 0);
        REQUIRE(signature.stack_bytes == 8);
    }
}

TEST_CASE("SysV x86-64 return, sret, this and variadic") {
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

    SECTION("small aggregate returns in registers") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, pair, {});
        REQUIRE_FALSE(signature.sret);
        REQUIRE(signature.result.eightbytes == std::vector<AbiClass>{AbiClass::Integer});
    }

    SECTION("large aggregate returns through a hidden pointer") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, big, {});
        REQUIRE(signature.sret);
        REQUIRE(signature.result.indirect);
        REQUIRE(signature.gp_registers == 1);
    }

    SECTION("sret and this both consume GP registers") {
        CallAbiOptions options;
        options.has_this = true;
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, big, {i32}, options);
        REQUIRE(signature.sret);
        REQUIRE(signature.has_this);
        REQUIRE(signature.gp_registers == 3);   // sret + this + i32
        REQUIRE(signature.arguments[0].gp_register_start == 2);
    }

    SECTION("long double is x87/stack rather than SSE") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {long_double});
        REQUIRE(signature.arguments[0].x87);
        REQUIRE(signature.arguments[0].in_memory);
        REQUIRE(signature.arguments[0].stack_offset == 0);
        REQUIRE(signature.stack_bytes == 16);
    }

    SECTION("long double returns in ST0") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, long_double, {});
        REQUIRE_FALSE(signature.sret);
        REQUIRE(signature.result.x87);
        REQUIRE(signature.x87_registers == 1);
    }

    SECTION("void return consumes no register") {
        const uint32_t void_type = add_scalar(table, 0, ScalarAbiClass::None);
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, void_type, {});
        REQUIRE(signature.gp_registers == 0);
        REQUIRE(signature.result.eightbytes.empty());
    }

    SECTION("the function variadic flag is consumed by the adapter") {
        ABIModule module;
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
        REQUIRE(signature.variadic);
        REQUIRE(signature.vector_register_count == 1);
    }

    SECTION("variadic calls report the SSE count for AL") {
        CallAbiOptions options;
        options.variadic = true;
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {f64}, options);
        REQUIRE(signature.variadic);
        REQUIRE(signature.vector_register_count == 1);
    }
}

TEST_CASE("vector values follow SysV SSE and Win64 by-reference rules") {
    CallAbiTypeTable table;
    const uint32_t i32 = add_scalar(table, 4, ScalarAbiClass::Integer);
    const uint32_t vec128 = add_vector(table, 16);
    const uint32_t vec256 = add_vector(table, 32);
    const uint32_t vec512 = add_vector(table, 64);

    const auto sysv = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {vec128});
    REQUIRE(sysv.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Vector});
    REQUIRE(sysv.sse_registers == 1);

    const auto sysv_avx2 = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {vec256});
    REQUIRE(sysv_avx2.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Vector});
    REQUIRE(sysv_avx2.sse_registers == 1);

    const auto sysv_wide = skl::amc::ir::classify_call(table, CallAbiTarget::SysV_x86_64, i32, {vec512});
    REQUIRE(sysv_wide.arguments[0].in_memory);

    const auto win = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {vec128});
    REQUIRE(win.arguments[0].indirect);
    REQUIRE(win.arguments[0].stack_offset == UINT32_MAX);
}

TEST_CASE("Win64 x64 scalar, aggregate, sret, this and variadic") {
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

    SECTION("scalars use GP or SSE") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, f64});
        REQUIRE(signature.gp_registers == 1);   // first arg
        REQUIRE(signature.sse_registers == 1);
        REQUIRE(signature.arguments[0].gp_register_start == 0);
        REQUIRE(signature.arguments[1].sse_register_start == 1);
    }

    SECTION("mixed GP and SSE arguments keep their positional slots") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, f64, i32, f64});
        REQUIRE(signature.arguments[0].gp_register_start == 0);
        REQUIRE(signature.arguments[1].sse_register_start == 1);
        REQUIRE(signature.arguments[2].gp_register_start == 2);
        REQUIRE(signature.arguments[3].sse_register_start == 3);
        REQUIRE(signature.gp_registers == 2);
        REQUIRE(signature.sse_registers == 2);
        REQUIRE_FALSE(signature.register_exhausted);
    }

    SECTION("a floating argument in the fifth position spills instead of using XMM0") {
        const auto signature =
            skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, i32, i32, i32, f64});
        REQUIRE(signature.register_exhausted);
        REQUIRE(signature.sse_registers == 0);
        REQUIRE(signature.arguments[4].in_memory);
        REQUIRE(signature.arguments[4].stack_offset == 32);
        REQUIRE(signature.stack_bytes == 8);
    }

    SECTION("a by-reference aggregate in the fifth slot stores its pointer on the stack") {
        const auto signature =
            skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, i32, i32, i32, big});
        REQUIRE(signature.arguments[4].in_memory);
        REQUIRE(signature.arguments[4].indirect);
        REQUIRE(signature.arguments[4].stack_offset == 32);
        REQUIRE(signature.stack_bytes == 8);
    }

    SECTION("eight-byte aggregate travels in one GP register") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {small});
        REQUIRE(signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});
        REQUIRE(signature.arguments[0].indirect == false);
    }

    SECTION("sixteen-byte aggregate is passed indirectly") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {big});
        REQUIRE(signature.arguments[0].indirect);
        REQUIRE(signature.arguments[0].stack_offset == UINT32_MAX);
        REQUIRE(signature.gp_registers == 1);
        REQUIRE(signature.shadow_space_bytes == 32);
    }

    SECTION("sixteen-byte return uses sret") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, big, {i32});
        REQUIRE(signature.sret);
        REQUIRE(signature.result.indirect);
        REQUIRE(signature.gp_registers == 2);   // sret + i32
    }

    SECTION("sret and this shift the argument registers") {
        CallAbiOptions options;
        options.has_this = true;
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, big, {i32}, options);
        REQUIRE(signature.sret);
        REQUIRE(signature.has_this);
        REQUIRE(signature.gp_registers == 3);   // sret + this + i32
        REQUIRE(signature.arguments[0].gp_register_start == 2);
    }

    SECTION("an eight-byte aggregate returns in RAX") {
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, small, {});
        REQUIRE_FALSE(signature.sret);
        REQUIRE(signature.result.eightbytes == std::vector<AbiClass>{AbiClass::Integer});
    }

    SECTION("128-bit and 256-bit vectors return in XMM0/YMM0, not through sret") {
        const auto xmm = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, vec128, {});
        REQUIRE_FALSE(xmm.sret);
        REQUIRE(xmm.result.eightbytes == std::vector<AbiClass>{AbiClass::Vector});
        REQUIRE(xmm.result.sse_registers == 1);

        const auto ymm = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, vec256, {});
        REQUIRE_FALSE(ymm.sret);
        REQUIRE(ymm.result.eightbytes == std::vector<AbiClass>{AbiClass::Vector});
        REQUIRE(ymm.result.sse_registers == 1);
    }

    SECTION("void return consumes no register") {
        const uint32_t void_type = add_scalar(table, 0, ScalarAbiClass::None);
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, void_type, {});
        REQUIRE(signature.gp_registers == 0);
        REQUIRE(signature.result.eightbytes.empty());
    }

    SECTION("the fifth integer argument spills") {
        const auto signature =
            skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, i32, i32, i32, i32});
        REQUIRE(signature.register_exhausted);
        REQUIRE(signature.arguments.back().stack_offset == 32);
        REQUIRE(signature.stack_bytes == 8);
        REQUIRE(signature.stack_alignment == 16);
    }

    SECTION("multiple spilled arguments use sequential Win64 offsets") {
        const auto signature =
            skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, i32, i32, i32, i32, i32});
        REQUIRE(signature.arguments[4].stack_offset == 32);
        REQUIRE(signature.arguments[5].stack_offset == 40);
        REQUIRE(signature.stack_bytes == 16);
    }

    SECTION("variadic floating values are duplicated in GP and SSE") {
        CallAbiOptions options;
        options.variadic = true;
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {f64}, options);
        REQUIRE(signature.arguments[0].gp_registers == 1);
        REQUIRE(signature.arguments[0].sse_registers == 1);
        REQUIRE(signature.arguments[0].gp_register_start == 0);
        REQUIRE(signature.arguments[0].sse_register_start == 0);
        REQUIRE(signature.gp_registers == 1);   // duplicated GP slot
        REQUIRE(signature.sse_registers == 1);
    }

    SECTION("a variadic float in the second slot duplicates RDX and XMM1") {
        CallAbiOptions options;
        options.variadic = true;
        const auto signature = skl::amc::ir::classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, f64}, options);
        REQUIRE(signature.arguments[1].gp_register_start == 1);
        REQUIRE(signature.arguments[1].sse_register_start == 1);
        REQUIRE(signature.gp_registers == 2);
        REQUIRE(signature.sse_registers == 1);
    }
}

TEST_CASE("module target selection is explicit and conservative") {
    ABIModule module;
    module.arch = 0;
    module.os = 0;
    module.calling_convention = 0;
    CallAbiTarget target;
    REQUIRE(skl::amc::ir::call_abi_target_for_module(module, target));
    REQUIRE(target == CallAbiTarget::SysV_x86_64);

    module.calling_convention = 1;
    REQUIRE(skl::amc::ir::call_abi_target_for_module(module, target));
    REQUIRE(target == CallAbiTarget::Win64_x64);

    module.calling_convention = 0;
    module.os = 1;
    REQUIRE(skl::amc::ir::call_abi_target_for_module(module, target));
    REQUIRE(target == CallAbiTarget::Win64_x64);

    module.arch = 1;   // aarch64: not modeled by this classifier
    REQUIRE_FALSE(skl::amc::ir::call_abi_target_for_module(module, target));
}

TEST_CASE("call-ABI digest is stable and shape-sensitive") {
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
    REQUIRE(base_hash.lo == same_hash.lo);
    REQUIRE(base_hash.hi == same_hash.hi);
    const auto win_hash = skl::amc::ir::call_abi_hash(win);
    REQUIRE((base_hash.lo != win_hash.lo || base_hash.hi != win_hash.hi));
    const auto variadic_hash = skl::amc::ir::call_abi_hash(variadic_call);
    REQUIRE((base_hash.lo != variadic_hash.lo || base_hash.hi != variadic_hash.hi));
}

TEST_CASE("AMC module adapter resolves types and fields") {
    ABIModule module;
    Type int_type;
    int_type.name = "int";
    int_type.kind = TypeKind::PRIMITIVE;
    int_type.id = id("prim:i32");
    int_type.size = 4;
    int_type.align = 4;
    int_type.primitive_abi = skl::amc::primitive_abi(4, PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true);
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
    REQUIRE_FALSE(signature.sret);
    REQUIRE(signature.result.eightbytes == std::vector<AbiClass>{AbiClass::Integer});
    REQUIRE(signature.arguments.size() == 3);
    REQUIRE(signature.arguments[0].gp_registers == 1);
    REQUIRE(signature.arguments[1].sse_registers == 1);
    REQUIRE(signature.arguments[2].eightbytes == std::vector<AbiClass>{AbiClass::Sse, AbiClass::Sse});
    REQUIRE(signature.gp_registers == 1);
    REQUIRE(signature.sse_registers == 3);

    function.owner_type = pair.id;   // owner alone must not imply `this`
    const auto owned = skl::amc::ir::classify_function(module, function, CallAbiTarget::SysV_x86_64);
    REQUIRE(owned.gp_registers == 1);

    function.flags |= skl::amc::function_has_this;
    const auto with_this = skl::amc::ir::classify_function(module, function, CallAbiTarget::SysV_x86_64);
    REQUIRE(with_this.gp_registers == 2);

    function.calling_convention = skl::amc::function_cc_win64;
    const auto explicit_win64 = skl::amc::ir::classify_function(module, function, CallAbiTarget::SysV_x86_64);
    REQUIRE(explicit_win64.target == CallAbiTarget::Win64_x64);
    REQUIRE(explicit_win64.shadow_space_bytes == 32);
}

TEST_CASE("AMC module adapter reads bitfield flags and rejects polymorphic values") {
    ABIModule module;
    Type int_type;
    int_type.name = "unsigned int";
    int_type.kind = TypeKind::PRIMITIVE;
    int_type.id = id("prim:u32");
    int_type.size = 4;
    int_type.align = 4;
    int_type.primitive_abi = skl::amc::primitive_abi(4, PrimitiveABIKind::AMC_UINT, skl::amc::FloatFormat::NONE, false);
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
    module.fields.push_back({bits.id, "b", int_type.id, 7, skl::amc::field_bitfield | second_offset | second_width});

    Function takes_bits;
    takes_bits.name = "takes_bits";
    takes_bits.return_type = int_type.id;
    takes_bits.params = {
        {"value", bits.id, 0}
    };
    const auto bits_signature = skl::amc::ir::classify_function(module, takes_bits, CallAbiTarget::SysV_x86_64);
    REQUIRE_FALSE(bits_signature.unsupported);
    REQUIRE(bits_signature.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer, AbiClass::Integer});
    REQUIRE(bits_signature.arguments[0].gp_registers == 2);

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
    REQUIRE(polymorphic_signature.unsupported);

    module.functions.push_back(takes_bits);
    module.functions.push_back(takes_polymorphic);
    skl::amc::ir::recompute_call_abi(module);
    REQUIRE(module.call_abi.size() == 1);
    REQUIRE(module.call_abi[0].function_identity.lo == skl::amc::function_identity(takes_bits).lo);
}

TEST_CASE("array call ABI requires an explicit element identity") {
    ABIModule module;
    Type int_type;
    int_type.name = "int";
    int_type.kind = TypeKind::PRIMITIVE;
    int_type.id = id("prim:i32");
    int_type.size = 4;
    int_type.align = 4;
    int_type.primitive_abi = skl::amc::primitive_abi(4, PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true);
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
    REQUIRE(unresolved_table.types[1].element_type == UINT32_MAX);
    const auto unresolved = skl::amc::ir::classify_function(module, takes_array, CallAbiTarget::SysV_x86_64);
    REQUIRE(unresolved.unsupported);

    module.types[1].element_type = int_type.id;
    const auto resolved = skl::amc::ir::classify_function(module, takes_array, CallAbiTarget::SysV_x86_64);
    REQUIRE_FALSE(resolved.unsupported);
    REQUIRE(resolved.arguments[0].eightbytes == std::vector<AbiClass>{AbiClass::Integer});

    module.functions.push_back(takes_array);
    skl::amc::ir::recompute_call_abi(module);
    REQUIRE(module.call_abi.size() == 1);
}

// Windows x64 smoke test for the IR call-ABI classifier. It is cross-compiled
// with Zig and executed under Wine by tests/cross/windows_call_abi_test.py.

#include "SKL/AMC/IR/CallAbi.h"

#include <cstdint>
#include <cstdio>
#include <vector>

// CallAbi.cpp's optional digest helper references the AMC hash engine. This
// standalone smoke test does not use the digest, so provide the one symbol it
// needs instead of pulling the full Core/ABIX object graph into the probe.
namespace skl::amc {
Hash128 hash_text(std::string_view text, uint64_t domain) {
    uint64_t lo = 14'695'981'039'346'656'037ULL ^ domain;
    uint64_t hi = 1'099'511'628'211ULL + domain;
    for (unsigned char c : text) {
        lo = (lo ^ c) * 1'099'511'628'211ULL;
        hi = (hi ^ (c + 31)) * 14'029'467'366'897'019'727ULL;
    }
    return {lo, hi};
}

// `recompute_call_abi` references the full identity helper, but this smoke test
// exercises the classifier directly and never calls it. The logical signature
// is a sufficient stand-in for linkage in this standalone probe.
Hash128 function_identity(const Function &function) { return function.signature; }
}   // namespace skl::amc

using namespace skl::amc::ir;

namespace {

uint32_t add_scalar(CallAbiTypeTable &table, uint32_t size, ScalarAbiClass scalar) {
    CallAbiType type;
    type.size = size;
    type.align = size == 0 ? 1 : size;
    type.scalar = scalar;
    table.types.push_back(type);
    return static_cast<uint32_t>(table.types.size() - 1);
}

uint32_t add_aggregate(CallAbiTypeTable &table, uint32_t size, uint32_t align) {
    CallAbiType type;
    type.size = size;
    type.align = align;
    table.types.push_back(type);
    return static_cast<uint32_t>(table.types.size() - 1);
}

}   // namespace

int main() {
    using namespace skl::amc::ir;
    CallAbiTypeTable table;
    const uint32_t i32 = add_scalar(table, 4, ScalarAbiClass::Integer);
    const uint32_t f64 = add_scalar(table, 8, ScalarAbiClass::Sse);
    const uint32_t small = add_aggregate(table, 8, 8);
    const uint32_t big = add_aggregate(table, 16, 8);
    const uint32_t vec = add_scalar(table, 16, ScalarAbiClass::Sse);
    table.types[vec].is_vector = true;

    const auto scalar = classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, f64});
    if (scalar.shadow_space_bytes != 32 || scalar.gp_registers != 1 || scalar.sse_registers != 1) return 1;
    if (scalar.arguments[0].gp_register_start != 0 || scalar.arguments[1].sse_register_start != 1) return 7;

    const auto mixed = classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, f64, i32, f64, f64});
    if (!mixed.arguments[4].in_memory || mixed.arguments[4].stack_offset != 32 || mixed.sse_registers != 2) return 8;

    const auto aggregate = classify_call(table, CallAbiTarget::Win64_x64, i32, {small});
    if (aggregate.arguments.size() != 1 || aggregate.arguments[0].indirect) return 2;

    const auto sret = classify_call(table, CallAbiTarget::Win64_x64, big, {i32});
    if (!sret.sret || !sret.result.indirect || sret.gp_registers != 2 || sret.arguments[0].gp_register_start != 1)
        return 3;

    const auto spilled = classify_call(table, CallAbiTarget::Win64_x64, i32, {i32, i32, i32, i32, i32, i32});
    if (spilled.arguments.size() != 6
        || spilled.arguments[4].stack_offset != 32
        || spilled.arguments[5].stack_offset != 40
        || spilled.stack_bytes != 16)
        return 4;

    const auto vector = classify_call(table, CallAbiTarget::Win64_x64, i32, {vec});
    if (!vector.arguments[0].indirect) return 6;

    const auto vector_return = classify_call(table, CallAbiTarget::Win64_x64, vec, {});
    if (vector_return.sret || vector_return.result.sse_registers != 1) return 9;

    CallAbiOptions variadic;
    variadic.variadic = true;
    const auto var = classify_call(table, CallAbiTarget::Win64_x64, i32, {f64}, variadic);
    if (var.arguments[0].gp_registers != 1 || var.arguments[0].sse_registers != 1) return 5;

    std::printf("windows call abi: OK\n");
    return 0;
}

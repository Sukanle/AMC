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
#ifndef AMC_IR_CALL_ABI_H
#define AMC_IR_CALL_ABI_H

#include "SKL/AMC/Core/Core.h"

#include <cstdint>
#include <string>
#include <vector>

namespace skl::amc::ir {

// Call-ABI classification is deliberately separate from `LayoutHash`. Layout
// equality says two objects have the same bytes; call-ABI equality says those
// bytes travel in the same registers/stack slots. The first classifiers cover
// x86-64 SysV and Windows x64, the two 64-bit ABIs AMC targets.
enum class CallAbiTarget : uint32_t {
    SysV_x86_64 = 0,
    Win64_x64 = 1,
};

enum class AbiClass : uint8_t {
    None = 0,
    Integer,
    Sse,
    X87,
    Memory,
};

enum class ScalarAbiClass : uint8_t {
    None = 0,
    Integer,
    Sse,
    X87,
};

struct CallAbiField {
    uint32_t offset = 0;
    uint32_t type = UINT32_MAX;
};

// A structural type shape consumed by the classifier. The table is intentionally
// independent of the artifact wire format: tests and future frontends can
// construct it directly, and `build_call_abi_types` adapts an ABIModule.
struct CallAbiType {
    uint32_t size = 0;
    uint32_t align = 1;
    ScalarAbiClass scalar = ScalarAbiClass::None;
    bool is_opaque = false;
    // Array element type, or the underlying type of an alias.
    uint32_t element_type = UINT32_MAX;
    uint32_t array_count = 0;
    std::vector<CallAbiField> fields;
};

struct CallAbiTypeTable {
    std::vector<CallAbiType> types;
};

struct CallAbiOptions {
    bool has_this = false;
    bool variadic = false;
};

struct CallAbiValue {
    uint32_t type = UINT32_MAX;
    uint32_t size = 0;
    uint32_t align = 1;
    // The value travels in a caller-owned temporary and the argument/return
    // slot is a pointer to it.
    bool indirect = false;
    // The value is passed on the stack (SysV MEMORY/X87) or spilled by Win64.
    bool in_memory = false;
    bool x87 = false;
    std::vector<AbiClass> eightbytes;
    uint32_t gp_registers = 0;
    uint32_t sse_registers = 0;
};

struct CallAbiSignature {
    CallAbiTarget target = CallAbiTarget::SysV_x86_64;
    bool sret = false;
    bool has_this = false;
    bool variadic = false;
    uint32_t gp_registers = 0;
    uint32_t sse_registers = 0;
    uint32_t x87_registers = 0;
    // SysV variadic calls pass this in AL.
    uint32_t vector_register_count = 0;
    // A non-MEMORY argument was forced to the stack because the register file
    // was exhausted.
    bool register_exhausted = false;
    uint32_t stack_bytes = 0;
    // Win64 requires 32 bytes of caller-allocated shadow space for every call;
    // SysV has no equivalent. Kept separate from argument stack bytes.
    uint32_t shadow_space_bytes = 0;
    CallAbiValue result;
    std::vector<CallAbiValue> arguments;
};

// Build a structural type table from an artifact. Record fields, aliases and
// primitive kinds are preserved; array element identity is recovered from the
// recorded type spelling when possible, otherwise it is left unknown.
CallAbiTypeTable build_call_abi_types(const ABIModule &module);

// Classify a call from type-table indices.
CallAbiSignature classify_call(const CallAbiTypeTable &table, CallAbiTarget target, uint32_t return_type,
    const std::vector<uint32_t> &parameters, const CallAbiOptions &options = {});

// Convenience adapter for an AMC function. A non-zero owner type is treated as
// an implicit `this` pointer; variadic must be supplied by the caller because
// the artifact currently does not carry that flag in `Function::flags`.
CallAbiSignature classify_function(
    const ABIModule &module, const Function &function, CallAbiTarget target, CallAbiOptions options = {});

// Stable digest of the classified call shape (not the nominal function name).
// The encoding is versioned, big-endian and intended for metadata/verify; it is
// not part of `LayoutHash` or `signature_hash` yet.
Hash128 call_abi_hash(const CallAbiSignature &signature);

const char *call_abi_target_name(CallAbiTarget target);
const char *call_abi_class_name(AbiClass value);
const char *scalar_abi_class_name(ScalarAbiClass value);

}   // namespace skl::amc::ir

#endif   // AMC_IR_CALL_ABI_H

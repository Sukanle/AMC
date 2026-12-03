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
#include "SKL/AMC/Export.h"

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
    Vector,
    Memory,
};

enum class ScalarAbiClass : uint8_t {
    None = 0,
    Integer,
    Sse,
    X87,
};

struct CallAbiField {
    // Byte offset of the field, or of the first byte touched by a bitfield.
    uint32_t offset = 0;
    uint32_t type = UINT32_MAX;
    // Absolute bit offset from the start of the record and the number of bits
    // occupied. `bit_width == 0` means an ordinary, byte-aligned field.
    uint32_t bit_offset = 0;
    uint32_t bit_width = 0;
};

// A structural type shape consumed by the classifier. The table is intentionally
// independent of the artifact wire format: tests and future frontends can
// construct it directly, and `build_call_abi_types` adapts an ABIModule.
struct CallAbiType {
    uint32_t size = 0;
    uint32_t align = 1;
    ScalarAbiClass scalar = ScalarAbiClass::None;
    bool is_vector = false;
    bool is_opaque = false;
    bool is_polymorphic = false;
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
    // First argument register index (RDI/RCX family or XMM family), or
    // UINT32_MAX when this value does not consume that register file.
    uint32_t gp_register_start = UINT32_MAX;
    uint32_t sse_register_start = UINT32_MAX;
    // Byte offset from the caller's pre-call stack pointer when the value is
    // passed on the stack; UINT32_MAX when it travels only in registers.
    // Win64 offsets start after the 32-byte shadow space.
    uint32_t stack_offset = UINT32_MAX;
};

struct CallAbiSignature {
    CallAbiTarget target = CallAbiTarget::SysV_x86_64;
    bool sret = false;
    bool has_this = false;
    bool variadic = false;
    // A value in the signature has no modeled call ABI (e.g. a polymorphic
    // by-value record). No CALL_ABI record is emitted for such functions.
    bool unsupported = false;
    uint32_t gp_registers = 0;
    uint32_t sse_registers = 0;
    uint32_t x87_registers = 0;
    // SysV variadic calls pass this in AL.
    uint32_t vector_register_count = 0;
    // A non-MEMORY argument was forced to the stack because the register file
    // was exhausted.
    bool register_exhausted = false;
    uint32_t stack_bytes = 0;
    // Required alignment of the caller's argument stack area. SysV stack slots
    // follow the argument's natural alignment (at least 16 at the call site);
    // Win64 uses 8-byte slots after the shadow space but the call site is still
    // 16-byte aligned.
    uint32_t stack_alignment = 16;
    // Win64 requires 32 bytes of caller-allocated shadow space for every call;
    // SysV has no equivalent. Kept separate from argument stack bytes.
    uint32_t shadow_space_bytes = 0;
    CallAbiValue result;
    std::vector<CallAbiValue> arguments;
};

// Build a structural type table from an artifact. Record fields, aliases and
// primitive kinds are preserved. An array must carry an explicit element TypeID
// (persisted through TYPE_ELEMENTS); a missing element identity makes the array
// unsupported instead of guessing from the source spelling.
SKL_AMC_API CallAbiTypeTable build_call_abi_types(const ABIModule &module);

// Classify a call from type-table indices.
SKL_AMC_API CallAbiSignature classify_call(const CallAbiTypeTable &table, CallAbiTarget target, uint32_t return_type,
    const std::vector<uint32_t> &parameters, const CallAbiOptions &options = {});

// Select the call-ABI target from the module's recorded platform. Only
// x86-64 SysV and Windows x64 are modeled; other targets return false.
SKL_AMC_API bool call_abi_target_for_module(const ABIModule &module, CallAbiTarget &target);

// Per-function target. Explicit sysv64/win64 attributes override the module
// default; vectorcall/regcall are rejected until their register rules exist.
SKL_AMC_API bool call_abi_target_for_function(const ABIModule &module, const Function &function, CallAbiTarget &target);

// Convenience adapter for an AMC function. A non-zero owner type is treated as
// an implicit `this` pointer; variadic must be supplied by the caller because
// the artifact currently does not carry that flag in `Function::flags`.
SKL_AMC_API CallAbiSignature classify_function(
    const ABIModule &module, const Function &function, CallAbiTarget target, CallAbiOptions options = {});

// Populate `module.call_abi` with one digest per function. Safe to call on a
// projected module; it clears stale records first. Unsupported target or value
// shapes leave no record.
constexpr uint32_t call_abi_record_version = 2;

SKL_AMC_API void recompute_call_abi(ABIModule &module);

// Find the stored digest for a full function identity, or nullptr.
SKL_AMC_API const CallAbiRecord *find_call_abi(const ABIModule &module, Hash128 function_identity);

// Stable digest of the classified call shape (not the nominal function name).
// The encoding is versioned, big-endian and intended for metadata/verify; it is
// not part of `LayoutHash` or `signature_hash` yet.
SKL_AMC_API Hash128 call_abi_hash(const CallAbiSignature &signature);

SKL_AMC_API const char *call_abi_target_name(CallAbiTarget target);
SKL_AMC_API const char *call_abi_class_name(AbiClass value);
SKL_AMC_API const char *scalar_abi_class_name(ScalarAbiClass value);

}   // namespace skl::amc::ir

#endif   // AMC_IR_CALL_ABI_H

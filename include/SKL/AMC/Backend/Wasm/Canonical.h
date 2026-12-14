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
#pragma once

#include "SKL/AMC/Core/Core.h"
#include "SKL/AMC/Export.h"

#include <cstdint>
#include <string>
#include <vector>

namespace skl::amc::lang::wasm {

// Packed ABIX WASM profile/contract versions. The values are pinned by
// `SKL/ABIX/CABI/WASM/ABI.h`; the compilation unit asserts they stay equal so
// a dependency bump cannot silently change the sidecar identity.
inline constexpr uint32_t kProfileVersion = 100'000;    // 0.1.0 packed
inline constexpr uint32_t kContractVersion = 100'000;   // 0.1.0 packed
inline constexpr uint32_t kGuestPointerBits = 32;

// The canonical value shape a WASM-safe type projects to. This is a profile
// fact; it is never the host `sizeof`/`offsetof` value.
enum class CanonicalKind : uint32_t {
    VOID,
    BOOL,
    I32,
    I64,
    F32,
    F64,
    ENUM,
    STRING,
    SPAN,
    RECORD,
    ARRAY,
    OPTIONAL,
    HANDLE,
    ERROR,
    INTERFACE,
    EVENT,
    UNSUPPORTED,
};

struct CanonicalType {
    CanonicalKind kind = CanonicalKind::UNSUPPORTED;
    uint32_t size = 0;
    Hash128 element{};    // span/array/optional element TypeID; zero otherwise
    uint32_t count = 0;   // fixed-array element count; zero otherwise
};

// ABIX-STD borrowed/owned view spellings. These are contract facts carried by
// the type name and (for typed text) `Type::string_encoding`.
SKL_AMC_API bool is_owned_view(const Type &type);
SKL_AMC_API bool is_string_view(const Type &type);
SKL_AMC_API bool is_span_view(const Type &type);
SKL_AMC_API bool is_stl_name(const std::string &name);

// Resolve one type to its canonical value shape. Returns UNSUPPORTED for any
// type the v1 profile cannot represent.
SKL_AMC_API CanonicalType canonical_type(const ABIModule &module, Hash128 type_id);

// Element TypeID of an `abix_span_*` view (its `data`/`ptr` pointee). Returns a
// zero hash when the artifact does not record the pointee.
SKL_AMC_API Hash128 canonical_span_element(const ABIModule &module, const Type &type);

// Packed canonical size of a flat scalar POD record. Returns false when the
// record contains anything other than bool/scalar/enum fields.
SKL_AMC_API bool canonical_record(const ABIModule &module, const Type &type, uint32_t &size, std::string &error);

// Fixed-part byte size of a call: the sum of the canonical parameter shapes.
// String headers are 16 bytes, spans 8, handles 8; records are packed.
SKL_AMC_API bool canonical_fixed_size(const ABIModule &module, const Hash128 &return_type,
    const std::vector<Hash128> &parameters, uint32_t &fixed_size, std::string &error);

// Profile constant sizes, including the value shapes that AMC does not model as
// ABIX types yet (error/interface/event). Used by the conformance table tests.
SKL_AMC_API uint32_t canonical_kind_size(CanonicalKind kind);

}   // namespace skl::amc::lang::wasm

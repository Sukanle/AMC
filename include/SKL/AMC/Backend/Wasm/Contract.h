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
#include <string_view>
#include <vector>

namespace skl::amc::lang::wasm {

// ABIX WASM v1 feature bits. The mask and `guest_pointer_bits` are part of
// `wasm_contract_id`; the sidecar carries the sorted feature names.
inline constexpr uint32_t kWasmFeatureCopyInOut = 1u << 0;
inline constexpr uint32_t kWasmFeatureSharedMemory = 1u << 1;
inline constexpr uint32_t kWasmFeatureAsyncEvents = 1u << 2;
inline constexpr uint32_t kWasmFeatureNestedRecords = 1u << 3;
inline constexpr uint32_t kWasmFeatureWasm64 = 1u << 4;
inline constexpr uint32_t kWasmFeaturesAll = kWasmFeatureCopyInOut
                                           | kWasmFeatureSharedMemory
                                           | kWasmFeatureAsyncEvents
                                           | kWasmFeatureNestedRecords
                                           | kWasmFeatureWasm64;

// In-memory projection of `abix.wasmcontract/1`. The JSON is a tooling view;
// `wasm_contract_id` is computed over the canonical big-endian body, so
// declaration order and JSON formatting never affect the identity.
struct WasmField {
    std::string name;
    Hash128 type_id{};
    uint32_t canonical_offset = 0;
};

enum class WasmTypeKind : uint32_t {
    RECORD = 0,
    ARRAY = 1,
    OPTIONAL = 2,
};

struct WasmType {
    Hash128 type_id{};
    WasmTypeKind kind = WasmTypeKind::RECORD;
    Hash128 element_type{};       // array/optional element TypeID
    uint32_t element_count = 0;   // fixed-array count
    uint32_t canonical_size = 0;
    std::vector<WasmField> fields;   // declaration order; synthetic for array/optional
};

struct WasmFunction {
    std::string name;
    Hash128 signature{};
    std::vector<Hash128> parameters;   // signature order
    Hash128 return_type{};
};

struct WasmMethod {
    uint32_t slot = 0;
    std::string name;
    Hash128 signature{};
};

struct WasmInterface {
    Hash128 id{};
    uint32_t version = 1;
    std::vector<WasmMethod> methods;   // sorted by slot in the body
};

struct WasmEvent {
    uint32_t event_id = 0;
    std::string name;
    Hash128 payload_type{};
    std::string entry;
};

struct WasmContract {
    uint32_t profile_version = 0;
    uint32_t contract_version = 0;
    // Sorted, unique feature names; `copy-in-out` is the base feature.
    // `wasm64` must agree with `guest_pointer_bits == 64`.
    std::vector<std::string> features{"copy-in-out"};
    uint32_t guest_pointer_bits = 32;
    Hash128 host_abi_id{};
    Hash128 host_image_id{};
    Hash128 contract_id{};
    std::vector<WasmType> types;
    std::vector<WasmFunction> functions;
    std::vector<WasmInterface> interfaces;
    std::vector<WasmEvent> events;
};

// Feature-name/mask mapping. Unknown names return 0; `normalize` rejects them.
SKL_AMC_API uint32_t wasm_feature_mask(std::string_view name);
SKL_AMC_API const char *wasm_feature_name(uint32_t bit);
SKL_AMC_API uint32_t wasm_features_mask(const std::vector<std::string> &features);
inline bool wasm_has_feature(const WasmContract &contract, uint32_t feature) {
    return (wasm_features_mask(contract.features) & feature) != 0;
}
SKL_AMC_API bool normalize_wasm_features(std::vector<std::string> &features, uint32_t &mask, std::string &error);

// Canonical body from `docs/abix/wasm-contract.md` §2: big-endian integers,
// length-prefixed UTF-8, entities stable-sorted.
SKL_AMC_API std::vector<uint8_t> canonical_contract_body(const WasmContract &contract);

// Domain-separated `wasm_contract_id` over the canonical body. The hash engine
// is ABIX's `abix_wasm_contract_id`, so AMC cannot drift from the vectors.
SKL_AMC_API Hash128 compute_wasm_contract_id(const WasmContract &contract);

// ABIX v1 load gate (`abix_wasm_check_contract`). `expected` is the host
// identity, `actual` the guest/sidecar declaration. Returns an empty string on
// success, otherwise a `<diagnostic>: <detail>` message. The gate covers the
// profile/contract versions, host feature support, the wasm64/pointer-width
// agreement and `wasm_contract_id`.
SKL_AMC_API std::string check_wasm_identity(const WasmContract &expected, const WasmContract &actual);

// `abix.wasmcontract/1` JSON. Keys are emitted in schema order and the arrays
// are stable-sorted, so two runs over the same contract are byte-identical.
SKL_AMC_API std::string render_wasm_contract_json(const WasmContract &contract);

// Schema hash128 spelling: `0x<lo 16>:0x<hi 16>` (lowercase, fixed width).
SKL_AMC_API std::string hash128_contract_string(const Hash128 &value);

// Stable-sort types/functions/interfaces/events. `build_wasm_contract` calls
// this so guest/bridge generators see the canonical order (function index ==
// import id) and the JSON/body renderers stay idempotent.
SKL_AMC_API void sort_wasm_contract(WasmContract &contract);

// Parse an `abix.wasmcontract/1` sidecar. The JSON is a tooling view; the
// parser recomputes `wasm_contract_id` over the canonical body and rejects a
// file whose id does not match. Unknown schema strings and malformed hashes
// fail closed.
SKL_AMC_API bool parse_wasm_contract_json(std::string_view text, WasmContract &contract, std::string &error);

struct WasmContractChange {
    std::string code;
    std::string message;
};

struct WasmContractDiff {
    bool identical = true;
    std::vector<WasmContractChange> changes;
};

// Compare the WASM-safe contract only. `host_abi_id` / `host_image_id` are
// provenance and are deliberately excluded, so an unrelated host ABI change
// does not invalidate a guest.
SKL_AMC_API WasmContractDiff diff_wasm_contracts(const WasmContract &source, const WasmContract &target);
SKL_AMC_API std::string wasm_contract_diff_to_text(const WasmContractDiff &diff);
SKL_AMC_API std::string wasm_contract_diff_to_json(const WasmContractDiff &diff);

}   // namespace skl::amc::lang::wasm

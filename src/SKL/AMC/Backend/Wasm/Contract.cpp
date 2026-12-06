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
#include "SKL/AMC/Backend/Wasm/Contract.h"

#include "SKL/ABIX/CABI/WASM/Contract.h"
#include "SKL/AMC/Backend/Wasm/Canonical.h"
#include "SKL/AMC/Support/Json.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <string_view>
#include <tuple>

#include <fmt/format.h>

namespace skl::amc::lang::wasm {

static_assert(kWasmFeatureCopyInOut == ABIX_WASM_FEATURE_COPY_IN_OUT, "WASM feature bits drifted from ABIX");
static_assert(kWasmFeatureSharedMemory == ABIX_WASM_FEATURE_SHARED_MEMORY, "WASM feature bits drifted from ABIX");
static_assert(kWasmFeatureAsyncEvents == ABIX_WASM_FEATURE_ASYNC_EVENTS, "WASM feature bits drifted from ABIX");
static_assert(kWasmFeatureNestedRecords == ABIX_WASM_FEATURE_NESTED_RECORDS, "WASM feature bits drifted from ABIX");
static_assert(kWasmFeatureWasm64 == ABIX_WASM_FEATURE_WASM64, "WASM feature bits drifted from ABIX");

namespace {

bool less_bytes(std::string_view lhs, std::string_view rhs) {
    const size_t common = std::min(lhs.size(), rhs.size());
    if (common != 0) {
        const int order = std::memcmp(lhs.data(), rhs.data(), common);
        if (order != 0) return order < 0;
    }
    return lhs.size() < rhs.size();
}

bool less_hash(Hash128 lhs, Hash128 rhs) { return std::tie(lhs.lo, lhs.hi) < std::tie(rhs.lo, rhs.hi); }

void sort_contract(WasmContract &contract) {
    std::sort(contract.features.begin(), contract.features.end(),
        [](const std::string &lhs, const std::string &rhs) { return wasm_feature_mask(lhs) < wasm_feature_mask(rhs); });
    std::sort(contract.types.begin(), contract.types.end(),
        [](const WasmType &lhs, const WasmType &rhs) { return less_hash(lhs.type_id, rhs.type_id); });
    std::sort(contract.functions.begin(), contract.functions.end(),
        [](const WasmFunction &lhs, const WasmFunction &rhs) { return less_bytes(lhs.name, rhs.name); });
    for (WasmInterface &interface : contract.interfaces) {
        std::sort(interface.methods.begin(), interface.methods.end(),
            [](const WasmMethod &lhs, const WasmMethod &rhs) { return lhs.slot < rhs.slot; });
    }
    std::sort(
        contract.interfaces.begin(), contract.interfaces.end(), [](const WasmInterface &lhs, const WasmInterface &rhs) {
            return std::tie(lhs.id.lo, lhs.id.hi, lhs.version) < std::tie(rhs.id.lo, rhs.id.hi, rhs.version);
        });
    std::sort(contract.events.begin(), contract.events.end(),
        [](const WasmEvent &lhs, const WasmEvent &rhs) { return lhs.event_id < rhs.event_id; });
}

void put_u32(std::vector<uint8_t> &out, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<uint8_t>((value >> shift) & 0xFFu));
}

void put_u64(std::vector<uint8_t> &out, uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8)
        out.push_back(static_cast<uint8_t>((value >> shift) & 0xFFu));
}

void put_hash(std::vector<uint8_t> &out, Hash128 value) {
    put_u64(out, value.lo);
    put_u64(out, value.hi);
}

void put_text(std::vector<uint8_t> &out, std::string_view text) {
    put_u32(out, static_cast<uint32_t>(text.size()));
    out.insert(out.end(), text.begin(), text.end());
}

amc::Json hash_json(Hash128 value) { return amc::Json(hash128_contract_string(value)); }

amc::Json uint_json(uint32_t value) { return amc::Json(static_cast<unsigned>(value)); }

}   // namespace

uint32_t wasm_feature_mask(std::string_view name) {
    if (name == "copy-in-out") return kWasmFeatureCopyInOut;
    if (name == "shared-memory") return kWasmFeatureSharedMemory;
    if (name == "async-events") return kWasmFeatureAsyncEvents;
    if (name == "nested-records") return kWasmFeatureNestedRecords;
    if (name == "wasm64") return kWasmFeatureWasm64;
    return 0;
}

const char *wasm_feature_name(uint32_t bit) {
    switch (bit) {
        case kWasmFeatureCopyInOut:     return "copy-in-out";
        case kWasmFeatureSharedMemory:  return "shared-memory";
        case kWasmFeatureAsyncEvents:   return "async-events";
        case kWasmFeatureNestedRecords: return "nested-records";
        case kWasmFeatureWasm64:        return "wasm64";
        default:                        return nullptr;
    }
}

uint32_t wasm_features_mask(const std::vector<std::string> &features) {
    uint32_t mask = 0;
    for (const std::string &feature : features)
        mask |= wasm_feature_mask(feature);
    return mask;
}

bool normalize_wasm_features(std::vector<std::string> &features, uint32_t &mask, std::string &error) {
    error.clear();
    mask = 0;
    std::set<uint32_t> seen;
    std::vector<std::string> normalized;
    normalized.reserve(features.size());
    for (const std::string &feature : features) {
        const uint32_t bit = wasm_feature_mask(feature);
        if (bit == 0) {
            error = "unknown WASM feature: " + feature;
            return false;
        }
        if (!seen.insert(bit).second) {
            error = "duplicate WASM feature: " + feature;
            return false;
        }
        mask |= bit;
        normalized.push_back(feature);
    }
    if (normalized.empty()) {
        error = "WASM features must not be empty";
        return false;
    }
    std::sort(normalized.begin(), normalized.end(),
        [](const std::string &lhs, const std::string &rhs) { return wasm_feature_mask(lhs) < wasm_feature_mask(rhs); });
    features = std::move(normalized);
    return true;
}

std::string hash128_contract_string(const Hash128 &value) {
    return fmt::format("0x{:016x}:0x{:016x}", value.lo, value.hi);
}

std::vector<uint8_t> canonical_contract_body(const WasmContract &contract) {
    WasmContract sorted = contract;
    sort_contract(sorted);

    std::vector<uint8_t> body;
    put_u32(body, static_cast<uint32_t>(sorted.types.size()));
    for (const WasmType &type : sorted.types) {
        put_hash(body, type.type_id);
        put_u32(body, type.canonical_size);
        put_u32(body, static_cast<uint32_t>(type.fields.size()));
        for (const WasmField &field : type.fields) {
            put_text(body, field.name);
            put_hash(body, field.type_id);
            put_u32(body, field.canonical_offset);
        }
    }

    put_u32(body, static_cast<uint32_t>(sorted.functions.size()));
    for (const WasmFunction &function : sorted.functions) {
        put_text(body, function.name);
        put_hash(body, function.signature);
        put_u32(body, static_cast<uint32_t>(function.parameters.size()));
        for (const Hash128 &parameter : function.parameters)
            put_hash(body, parameter);
        put_hash(body, function.return_type);
    }

    put_u32(body, static_cast<uint32_t>(sorted.interfaces.size()));
    for (const WasmInterface &interface : sorted.interfaces) {
        put_hash(body, interface.id);
        put_u32(body, interface.version);
        put_u32(body, static_cast<uint32_t>(interface.methods.size()));
        for (const WasmMethod &method : interface.methods) {
            put_u32(body, method.slot);
            put_text(body, method.name);
            put_hash(body, method.signature);
        }
    }

    put_u32(body, static_cast<uint32_t>(sorted.events.size()));
    for (const WasmEvent &event : sorted.events) {
        put_u32(body, event.event_id);
        put_text(body, event.name);
        put_hash(body, event.payload_type);
        put_text(body, event.entry);
    }
    return body;
}

Hash128 compute_wasm_contract_id(const WasmContract &contract) {
    const std::vector<uint8_t> body = canonical_contract_body(contract);
    const abix_wasm_hash128 id = abix_wasm_contract_id(contract.profile_version, contract.contract_version,
        wasm_features_mask(contract.features), contract.guest_pointer_bits, body.data(), body.size());
    return Hash128{id.lo, id.hi};
}

std::string render_wasm_contract_json(const WasmContract &contract) {
    WasmContract sorted = contract;
    sort_contract(sorted);

    amc::Json root = amc::Json::object();
    root.set("schema", "abix.wasmcontract/1");
    root.set("wasm_profile_version", uint_json(sorted.profile_version));
    root.set("wasm_contract_version", uint_json(sorted.contract_version));
    amc::Json features = amc::Json::array();
    for (const std::string &feature : sorted.features)
        features.push_back(amc::Json(feature));
    root.set("features", std::move(features));
    root.set("host_abi_id", hash_json(sorted.host_abi_id));
    root.set("host_image_id", hash_json(sorted.host_image_id));
    root.set("wasm_contract_id", hash_json(sorted.contract_id));
    root.set("guest_pointer_bits", uint_json(sorted.guest_pointer_bits));

    amc::Json types = amc::Json::array();
    for (const WasmType &type : sorted.types) {
        amc::Json item = amc::Json::object();
        item.set("type_id", hash_json(type.type_id));
        item.set("canonical_size", uint_json(type.canonical_size));
        amc::Json fields = amc::Json::array();
        for (const WasmField &field : type.fields) {
            amc::Json field_json = amc::Json::object();
            field_json.set("name", field.name);
            field_json.set("type_id", hash_json(field.type_id));
            field_json.set("canonical_offset", uint_json(field.canonical_offset));
            fields.push_back(std::move(field_json));
        }
        item.set("fields", std::move(fields));
        types.push_back(std::move(item));
    }
    root.set("types", std::move(types));

    amc::Json functions = amc::Json::array();
    for (const WasmFunction &function : sorted.functions) {
        amc::Json item = amc::Json::object();
        item.set("name", function.name);
        item.set("signature", hash_json(function.signature));
        amc::Json parameters = amc::Json::array();
        for (const Hash128 &parameter : function.parameters)
            parameters.push_back(hash_json(parameter));
        item.set("parameters", std::move(parameters));
        item.set("return_type", hash_json(function.return_type));
        functions.push_back(std::move(item));
    }
    root.set("functions", std::move(functions));

    amc::Json interfaces = amc::Json::array();
    for (const WasmInterface &interface : sorted.interfaces) {
        amc::Json item = amc::Json::object();
        item.set("id", hash_json(interface.id));
        item.set("version", uint_json(interface.version));
        amc::Json methods = amc::Json::array();
        for (const WasmMethod &method : interface.methods) {
            amc::Json method_json = amc::Json::object();
            method_json.set("slot", uint_json(method.slot));
            method_json.set("name", method.name);
            method_json.set("signature", hash_json(method.signature));
            methods.push_back(std::move(method_json));
        }
        item.set("methods", std::move(methods));
        interfaces.push_back(std::move(item));
    }
    root.set("interfaces", std::move(interfaces));

    amc::Json events = amc::Json::array();
    for (const WasmEvent &event : sorted.events) {
        amc::Json item = amc::Json::object();
        item.set("event_id", uint_json(event.event_id));
        item.set("name", event.name);
        item.set("payload_type", hash_json(event.payload_type));
        item.set("entry", event.entry);
        events.push_back(std::move(item));
    }
    root.set("events", std::move(events));

    return root.dump_pretty(2) + "\n";
}

}   // namespace skl::amc::lang::wasm

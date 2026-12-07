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
#include <cmath>
#include <cstring>
#include <map>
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

void sort_wasm_contract(WasmContract &contract) { sort_contract(contract); }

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

namespace {

abix_wasm_identity to_abix_identity(const WasmContract &contract) {
    abix_wasm_identity identity{};
    identity.profile_version = contract.profile_version;
    identity.contract_version = contract.contract_version;
    identity.features = wasm_features_mask(contract.features);
    identity.guest_pointer_bits = contract.guest_pointer_bits;
    identity.contract_id = abix_wasm_hash128{contract.contract_id.lo, contract.contract_id.hi};
    return identity;
}

const char *wasm_status_diagnostic(abix_wasm_status status) {
    switch (status) {
        case ABIX_WASM_OK:                   return "";
        case ABIX_WASM_UNSUPPORTED_PROFILE:  return "wasm.mismatch.profile_version";
        case ABIX_WASM_UNSUPPORTED_CONTRACT: return "wasm.mismatch.contract_version";
        case ABIX_WASM_CONTRACT_MISMATCH:    return "wasm.contract.mismatch";
        case ABIX_WASM_UNSUPPORTED_FEATURE:  return "wasm.unsupported.feature";
        case ABIX_WASM_INVALID_ARGUMENT:     return "wasm.invalid.identity";
        default:                             return "wasm.invalid.identity";
    }
}

}   // namespace

std::string check_wasm_identity(const WasmContract &expected, const WasmContract &actual) {
    const abix_wasm_status status = abix_wasm_check_contract(to_abix_identity(expected), to_abix_identity(actual));
    if (status == ABIX_WASM_OK) return {};

    const char *code = wasm_status_diagnostic(status);
    if (status == ABIX_WASM_CONTRACT_MISMATCH) {
        return fmt::format(
            "{}: wasm_contract_id {} does not match the canonical body {}; "
            "a legacy AMC 0.5.x sidecar used the pre-feature id and must be regenerated with the rebuilt AMC 0.5.2 "
            "(2026-12-07) or newer",
            code, hash128_contract_string(actual.contract_id), hash128_contract_string(expected.contract_id));
    }
    if (status == ABIX_WASM_UNSUPPORTED_FEATURE) {
        return fmt::format("{}: features {:#x}, guest_pointer_bits {}", code, wasm_features_mask(actual.features),
            actual.guest_pointer_bits);
    }
    if (status == ABIX_WASM_UNSUPPORTED_PROFILE) {
        return fmt::format("{}: profile {} is not supported (this build expects {})", code, actual.profile_version,
            ABIX_WASM_PROFILE_VERSION);
    }
    if (status == ABIX_WASM_UNSUPPORTED_CONTRACT) {
        return fmt::format("{}: contract {} is not supported (this build expects {})", code, actual.contract_version,
            ABIX_WASM_CONTRACT_VERSION);
    }
    return fmt::format("{}: abix_wasm_check_contract rejected the identity", code);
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

    // Optional feature descriptors. AMC has no source-level buffer/task
    // inventory yet, so the arrays are present but empty; the feature mask is
    // what enters `wasm_contract_id`.
    if (wasm_has_feature(sorted, kWasmFeatureSharedMemory)) root.set("shared_spans", amc::Json::array());
    if (wasm_has_feature(sorted, kWasmFeatureAsyncEvents)) root.set("tasks", amc::Json::array());

    return root.dump_pretty(2) + "\n";
}


namespace {

bool parse_hash_text(std::string_view text, Hash128 &value) {
    const size_t colon = text.find(':');
    if (colon == std::string_view::npos) return false;
    const auto strip = [](std::string_view part) {
        if (part.size() >= 2 && part[0] == '0' && (part[1] == 'x' || part[1] == 'X')) part.remove_prefix(2);
        return part;
    };
    const std::string_view low_text = strip(text.substr(0, colon));
    const std::string_view high_text = strip(text.substr(colon + 1));
    if (low_text.empty() || high_text.empty() || low_text.size() > 16 || high_text.size() > 16) return false;
    const auto parse_part = [](std::string_view part, uint64_t &out) {
        out = 0;
        for (const char c : part) {
            int digit = -1;
            if (c >= '0' && c <= '9')
                digit = c - '0';
            else if (c >= 'a' && c <= 'f')
                digit = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F')
                digit = c - 'A' + 10;
            if (digit < 0) return false;
            out = (out << 4) | static_cast<uint64_t>(digit);
        }
        return true;
    };
    uint64_t low = 0, high = 0;
    if (!parse_part(low_text, low) || !parse_part(high_text, high)) return false;
    value = Hash128{low, high};
    return true;
}

bool read_u32(const amc::Json &object, const char *key, uint32_t &out, std::string &error) {
    const amc::Json *field = object.find(key);
    if (field == nullptr || field->type() != amc::Json::Type::NUMBER) {
        error = fmt::format("missing or non-numeric '{}'", key);
        return false;
    }
    const double number = field->as_number();
    if (number < 0 || number > 4294967295.0 || std::floor(number) != number) {
        error = fmt::format("'{}' is not a u32", key);
        return false;
    }
    out = static_cast<uint32_t>(number);
    return true;
}

bool read_text(const amc::Json &object, const char *key, std::string &out, std::string &error) {
    const amc::Json *field = object.find(key);
    if (field == nullptr || field->type() != amc::Json::Type::STRING) {
        error = fmt::format("missing or non-string '{}'", key);
        return false;
    }
    out = field->as_string();
    return true;
}

bool read_hash(const amc::Json &object, const char *key, Hash128 &out, std::string &error) {
    std::string text;
    if (!read_text(object, key, text, error)) return false;
    if (!parse_hash_text(text, out)) {
        error = fmt::format("'{}' is not a lo:hi hash128", key);
        return false;
    }
    return true;
}

bool read_hash_array(const amc::Json &object, const char *key, std::vector<Hash128> &out, std::string &error) {
    const amc::Json *field = object.find(key);
    if (field == nullptr || !field->is_array()) {
        error = fmt::format("'{}' must be an array", key);
        return false;
    }
    for (const auto &item : field->items()) {
        if (item.type() != amc::Json::Type::STRING) {
            error = fmt::format("'{}' contains a non-string hash", key);
            return false;
        }
        Hash128 value;
        if (!parse_hash_text(item.as_string(), value)) {
            error = fmt::format("'{}' contains a malformed hash", key);
            return false;
        }
        out.push_back(value);
    }
    return true;
}

bool parse_type(const amc::Json &item, WasmType &type, std::string &error) {
    if (!read_hash(item, "type_id", type.type_id, error)
        || !read_u32(item, "canonical_size", type.canonical_size, error))
        return false;
    const amc::Json *fields = item.find("fields");
    if (fields == nullptr || !fields->is_array()) {
        error = "type.fields must be an array";
        return false;
    }
    for (const auto &field_json : fields->items()) {
        WasmField field;
        if (!read_text(field_json, "name", field.name, error)
            || !read_hash(field_json, "type_id", field.type_id, error)
            || !read_u32(field_json, "canonical_offset", field.canonical_offset, error))
            return false;
        type.fields.push_back(std::move(field));
    }
    return true;
}

struct HashKeyLess {
    bool operator()(Hash128 lhs, Hash128 rhs) const { return std::tie(lhs.lo, lhs.hi) < std::tie(rhs.lo, rhs.hi); }
};

bool types_equal(const WasmType &lhs, const WasmType &rhs) {
    if (lhs.kind != rhs.kind
        || lhs.canonical_size != rhs.canonical_size
        || lhs.element_count != rhs.element_count
        || !(lhs.element_type == rhs.element_type)
        || lhs.fields.size() != rhs.fields.size())
        return false;
    for (size_t i = 0; i < lhs.fields.size(); ++i)
        if (!(lhs.fields[i].type_id == rhs.fields[i].type_id)
            || lhs.fields[i].name != rhs.fields[i].name
            || lhs.fields[i].canonical_offset != rhs.fields[i].canonical_offset)
            return false;
    return true;
}

bool functions_equal(const WasmFunction &lhs, const WasmFunction &rhs) {
    return lhs.name == rhs.name
        && (lhs.signature == rhs.signature)
        && (lhs.return_type == rhs.return_type)
        && lhs.parameters == rhs.parameters;
}

bool methods_equal(const WasmMethod &lhs, const WasmMethod &rhs) {
    return lhs.slot == rhs.slot && lhs.name == rhs.name && (lhs.signature == rhs.signature);
}

bool interfaces_equal(const WasmInterface &lhs, const WasmInterface &rhs) {
    if (lhs.version != rhs.version || lhs.methods.size() != rhs.methods.size()) return false;
    for (size_t i = 0; i < lhs.methods.size(); ++i)
        if (!methods_equal(lhs.methods[i], rhs.methods[i])) return false;
    return true;
}

bool events_equal(const WasmEvent &lhs, const WasmEvent &rhs) {
    return lhs.event_id == rhs.event_id
        && lhs.name == rhs.name
        && (lhs.payload_type == rhs.payload_type)
        && lhs.entry == rhs.entry;
}

void add_change(WasmContractDiff &diff, std::string code, std::string message) {
    diff.identical = false;
    diff.changes.push_back({std::move(code), std::move(message)});
}

}   // namespace

bool parse_wasm_contract_json(std::string_view text, WasmContract &contract, std::string &error) {
    error.clear();
    amc::Json root;
    std::string parse_error;
    if (!amc::parse_json(text, root, parse_error)) {
        error = "invalid JSON: " + parse_error;
        return false;
    }
    if (!root.is_object()) {
        error = "the .wasmcontract root must be an object";
        return false;
    }

    std::string schema;
    if (!read_text(root, "schema", schema, error)) return false;
    if (schema != "abix.wasmcontract/1") {
        error = "unknown .wasmcontract schema: " + schema;
        return false;
    }
    if (!read_u32(root, "wasm_profile_version", contract.profile_version, error)
        || !read_u32(root, "wasm_contract_version", contract.contract_version, error))
        return false;
    const amc::Json *features = root.find("features");
    if (features == nullptr || !features->is_array() || features->items().empty()) {
        error =
            "wasm.legacy.contract: legacy .wasmcontract without 'features': sidecars generated before the "
            "2026-12-07 ABIX 0.6.0 rebuild cannot be loaded; regenerate the contract with the rebuilt AMC 0.5.2 "
            "or newer";
        return false;
    }
    std::vector<std::string> feature_names;
    for (const auto &item : features->items()) {
        if (item.type() != amc::Json::Type::STRING) {
            error = "wasm.invalid.features: 'features' must contain strings";
            return false;
        }
        feature_names.push_back(item.as_string());
    }
    uint32_t feature_mask = 0;
    const std::vector<std::string> declared_features = feature_names;
    std::string feature_error;
    if (!normalize_wasm_features(feature_names, feature_mask, feature_error)) {
        error = "wasm.unsupported.feature: " + feature_error;
        return false;
    }
    if ((feature_mask & kWasmFeatureCopyInOut) == 0) {
        error = "wasm.invalid.features: 'features' must include the base copy-in-out feature";
        return false;
    }
    if (feature_names != declared_features) {
        error = "wasm.invalid.features: 'features' must be sorted in canonical feature-bit order";
        return false;
    }
    contract.features = std::move(feature_names);

    uint32_t guest_pointer_bits = 0;
    if (!read_u32(root, "guest_pointer_bits", guest_pointer_bits, error)) return false;
    if (guest_pointer_bits != 32 && guest_pointer_bits != 64) {
        error = fmt::format("guest_pointer_bits is {}; expected 32 or 64", guest_pointer_bits);
        return false;
    }
    contract.guest_pointer_bits = guest_pointer_bits;
    const bool wants_64 = (feature_mask & kWasmFeatureWasm64) != 0;
    if (wants_64 != (guest_pointer_bits == 64)) {
        error = "the wasm64 feature must agree with guest_pointer_bits == 64";
        return false;
    }
    if (!read_hash(root, "host_abi_id", contract.host_abi_id, error)
        || !read_hash(root, "host_image_id", contract.host_image_id, error)
        || !read_hash(root, "wasm_contract_id", contract.contract_id, error))
        return false;

    const amc::Json *types = root.find("types");
    if (types == nullptr || !types->is_array()) {
        error = "'types' must be an array";
        return false;
    }
    for (const auto &item : types->items()) {
        WasmType type;
        if (!parse_type(item, type, error)) return false;
        contract.types.push_back(std::move(type));
    }

    const amc::Json *functions = root.find("functions");
    if (functions == nullptr || !functions->is_array()) {
        error = "'functions' must be an array";
        return false;
    }
    for (const auto &item : functions->items()) {
        WasmFunction function;
        if (!read_text(item, "name", function.name, error)
            || !read_hash(item, "signature", function.signature, error)
            || !read_hash_array(item, "parameters", function.parameters, error)
            || !read_hash(item, "return_type", function.return_type, error))
            return false;
        contract.functions.push_back(std::move(function));
    }

    const amc::Json *interfaces = root.find("interfaces");
    if (interfaces == nullptr || !interfaces->is_array()) {
        error = "'interfaces' must be an array";
        return false;
    }
    for (const auto &item : interfaces->items()) {
        WasmInterface interface;
        if (!read_hash(item, "id", interface.id, error) || !read_u32(item, "version", interface.version, error))
            return false;
        const amc::Json *methods = item.find("methods");
        if (methods == nullptr || !methods->is_array()) {
            error = "interface.methods must be an array";
            return false;
        }
        for (const auto &method_json : methods->items()) {
            WasmMethod method;
            if (!read_u32(method_json, "slot", method.slot, error)
                || !read_text(method_json, "name", method.name, error)
                || !read_hash(method_json, "signature", method.signature, error))
                return false;
            interface.methods.push_back(std::move(method));
        }
        contract.interfaces.push_back(std::move(interface));
    }

    const amc::Json *events = root.find("events");
    if (events == nullptr || !events->is_array()) {
        error = "'events' must be an array";
        return false;
    }
    for (const auto &item : events->items()) {
        WasmEvent event;
        if (!read_u32(item, "event_id", event.event_id, error)
            || !read_text(item, "name", event.name, error)
            || !read_hash(item, "payload_type", event.payload_type, error)
            || !read_text(item, "entry", event.entry, error))
            return false;
        contract.events.push_back(std::move(event));
    }

    for (const char *key : {"shared_spans", "tasks"}) {
        const amc::Json *optional = root.find(key);
        if (optional != nullptr && optional->is_array() && !optional->items().empty()) {
            const char *feature = std::string_view(key) == "tasks" ? "async-events" : "shared-memory";
            error = fmt::format(
                "wasm.unsupported.feature: '{}' requires the {} generator, which this AMC build does not provide", key,
                feature);
            return false;
        }
    }

    // The sidecar is self-describing: build the expected identity from its own
    // profile/features/pointer width with the id recomputed over the canonical
    // body, so the ABIX gate only accepts a consistent file. A host loading a
    // guest supplies its own identity to `check_wasm_identity` instead.
    WasmContract expected = contract;
    expected.contract_id = compute_wasm_contract_id(contract);
    const std::string identity_error = check_wasm_identity(expected, contract);
    if (!identity_error.empty()) {
        error = identity_error;
        return false;
    }
    return true;
}

WasmContractDiff diff_wasm_contracts(const WasmContract &source, const WasmContract &target) {
    WasmContract lhs = source;
    WasmContract rhs = target;
    sort_wasm_contract(lhs);
    sort_wasm_contract(rhs);

    WasmContractDiff diff;
    if (lhs.profile_version != rhs.profile_version)
        add_change(
            diff, "wasm_profile_version_changed", fmt::format("{} -> {}", lhs.profile_version, rhs.profile_version));
    if (lhs.contract_version != rhs.contract_version)
        add_change(
            diff, "wasm_contract_version_changed", fmt::format("{} -> {}", lhs.contract_version, rhs.contract_version));
    const uint32_t lhs_mask = wasm_features_mask(lhs.features);
    const uint32_t rhs_mask = wasm_features_mask(rhs.features);
    if (lhs_mask != rhs_mask)
        add_change(diff, "wasm_feature_changed", fmt::format("{:#x} -> {:#x}", lhs_mask, rhs_mask));
    if (lhs.guest_pointer_bits != rhs.guest_pointer_bits)
        add_change(diff, "wasm_guest_pointer_bits_changed",
            fmt::format("{} -> {}", lhs.guest_pointer_bits, rhs.guest_pointer_bits));
    if (!(lhs.contract_id == rhs.contract_id))
        add_change(diff, "wasm_contract_id_changed",
            fmt::format(
                "{} -> {}", hash128_contract_string(lhs.contract_id), hash128_contract_string(rhs.contract_id)));

    std::map<Hash128, const WasmType *, HashKeyLess> lhs_types, rhs_types;
    for (const auto &type : lhs.types)
        lhs_types.emplace(type.type_id, &type);
    for (const auto &type : rhs.types)
        rhs_types.emplace(type.type_id, &type);
    for (const auto &entry : lhs_types) {
        const auto found = rhs_types.find(entry.first);
        if (found == rhs_types.end())
            add_change(diff, "wasm_type_removed", hash128_contract_string(entry.first));
        else if (!types_equal(*entry.second, *found->second))
            add_change(diff, "wasm_type_changed", hash128_contract_string(entry.first));
    }
    for (const auto &entry : rhs_types)
        if (lhs_types.find(entry.first) == lhs_types.end())
            add_change(diff, "wasm_type_added", hash128_contract_string(entry.first));

    std::map<std::string, const WasmFunction *> lhs_functions, rhs_functions;
    for (const auto &function : lhs.functions)
        lhs_functions.emplace(function.name, &function);
    for (const auto &function : rhs.functions)
        rhs_functions.emplace(function.name, &function);
    for (const auto &entry : lhs_functions) {
        const auto found = rhs_functions.find(entry.first);
        if (found == rhs_functions.end())
            add_change(diff, "wasm_function_removed", entry.first);
        else if (!functions_equal(*entry.second, *found->second))
            add_change(diff, "wasm_function_changed", entry.first);
    }
    for (const auto &entry : rhs_functions)
        if (lhs_functions.find(entry.first) == lhs_functions.end())
            add_change(diff, "wasm_function_added", entry.first);

    using InterfaceKey = std::tuple<uint64_t, uint64_t, uint32_t>;
    std::map<InterfaceKey, const WasmInterface *> lhs_interfaces, rhs_interfaces;
    for (const auto &interface : lhs.interfaces)
        lhs_interfaces.emplace(std::make_tuple(interface.id.lo, interface.id.hi, interface.version), &interface);
    for (const auto &interface : rhs.interfaces)
        rhs_interfaces.emplace(std::make_tuple(interface.id.lo, interface.id.hi, interface.version), &interface);
    const auto interface_name = [](const WasmInterface &interface) {
        return fmt::format("{} v{}", hash128_contract_string(interface.id), interface.version);
    };
    for (const auto &entry : lhs_interfaces) {
        const auto found = rhs_interfaces.find(entry.first);
        if (found == rhs_interfaces.end())
            add_change(diff, "wasm_interface_removed", interface_name(*entry.second));
        else if (!interfaces_equal(*entry.second, *found->second))
            add_change(diff, "wasm_interface_changed", interface_name(*entry.second));
    }
    for (const auto &entry : rhs_interfaces)
        if (lhs_interfaces.find(entry.first) == lhs_interfaces.end())
            add_change(diff, "wasm_interface_added", interface_name(*entry.second));

    std::map<uint32_t, const WasmEvent *> lhs_events, rhs_events;
    for (const auto &event : lhs.events)
        lhs_events.emplace(event.event_id, &event);
    for (const auto &event : rhs.events)
        rhs_events.emplace(event.event_id, &event);
    for (const auto &entry : lhs_events) {
        const auto found = rhs_events.find(entry.first);
        if (found == rhs_events.end())
            add_change(diff, "wasm_event_removed", entry.second->name);
        else if (!events_equal(*entry.second, *found->second))
            add_change(diff, "wasm_event_changed", entry.second->name);
    }
    for (const auto &entry : rhs_events)
        if (lhs_events.find(entry.first) == lhs_events.end()) add_change(diff, "wasm_event_added", entry.second->name);

    if (!diff.changes.empty())
        diff.changes.insert(diff.changes.begin(), {"wasm_contract_changed", "WASM-safe contract differs"});
    return diff;
}

std::string wasm_contract_diff_to_text(const WasmContractDiff &diff) {
    std::string output = diff.identical ? "wasm_contract: identical\n" : "wasm_contract: changed\n";
    for (const auto &change : diff.changes)
        output += fmt::format("  {}: {}\n", change.code, change.message);
    return output;
}

std::string wasm_contract_diff_to_json(const WasmContractDiff &diff) {
    amc::Json root = amc::Json::object();
    root.set("schema", "abix.wasmdiff/1");
    root.set("consistent", amc::Json(diff.identical));
    amc::Json changes = amc::Json::array();
    for (const auto &change : diff.changes) {
        amc::Json item = amc::Json::object();
        item.set("code", change.code);
        item.set("message", change.message);
        changes.push_back(std::move(item));
    }
    root.set("changes", std::move(changes));
    return root.dump_pretty(2) + "\n";
}

}   // namespace skl::amc::lang::wasm

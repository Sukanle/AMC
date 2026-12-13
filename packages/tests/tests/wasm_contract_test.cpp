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
// WASM v0.5.x gate: canonical body/id against the ABIX vectors, stable
// ordering, flat-POD offsets and the fail-closed classifier.
import skl.amc.backend;

import skl.amc.lang;
import skl.amc.core;
import mcpplibs.mtest;

using mcpplibs::mtest::fail;


#include <format>
#include <print>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {


void check(bool condition, const char *message) {
    if (!condition) fail(message);
}

std::string hex(const std::vector<uint8_t> &bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string text;
    text.reserve(bytes.size() * 2);
    for (const uint8_t byte : bytes) {
        text.push_back(digits[(byte >> 4) & 0XF]);
        text.push_back(digits[byte & 0XF]);
    }
    return text;
}

struct FieldSpec {
    std::string name;
    skl::amc::Hash128 type;
    uint32_t offset = 0;
    uint32_t flags = 0;
};

struct TestModule {
    skl::amc::ABIModule module;
    skl::amc::Hash128 next{0X100, 0};

    skl::amc::Hash128 primitive(const char *name, uint32_t abi) {
        skl::amc::Type type;
        type.name = name;
        type.kind = skl::amc::TypeKind::PRIMITIVE;
        type.id = next;
        next.lo += 1;
        type.size = 4;
        type.align = 4;
        type.primitive_abi = abi;
        module.types.push_back(type);
        return type.id;
    }

    skl::amc::Hash128 record(
        const char *name, const std::vector<FieldSpec> &fields, uint32_t flags = 0, uint32_t size = 0) {
        skl::amc::Type type;
        type.name = name;
        type.kind = skl::amc::TypeKind::RECORD;
        type.id = next;
        next.lo += 1;
        type.flags = flags;
        type.align = 4;
        type.field_begin = static_cast<uint32_t>(module.fields.size());
        type.field_count = static_cast<uint32_t>(fields.size());
        uint32_t end = 0;
        for (const FieldSpec &spec : fields) {
            skl::amc::Field field;
            field.owner_type = type.id;
            field.name = spec.name;
            field.type_id = spec.type;
            field.offset = spec.offset;
            field.flags = spec.flags;
            module.fields.push_back(field);
            end = std::max(end, spec.offset + 4);
        }
        type.size = size == 0 ? end : size;
        module.types.push_back(type);
        return type.id;
    }

    skl::amc::Hash128 pointer(skl::amc::Hash128 pointee) {
        skl::amc::Type type;
        type.name = "pointer";
        type.kind = skl::amc::TypeKind::POINTER;
        type.id = next;
        next.lo += 1;
        type.size = 8;
        type.align = 8;
        module.types.push_back(type);
        module.pointees.push_back({type.id, pointee, 0});
        return type.id;
    }

    skl::amc::Hash128 string_type(const char *name, uint32_t encoding) {
        skl::amc::Type type;
        type.name = name;
        type.kind = skl::amc::TypeKind::RECORD;
        type.id = next;
        next.lo += 1;
        type.size = 16;
        type.align = 8;
        type.string_encoding = encoding;
        module.types.push_back(type);
        return type.id;
    }

    skl::amc::Hash128 span_type(const char *name, skl::amc::Hash128 element, skl::amc::Hash128 u32) {
        const skl::amc::Hash128 data = pointer(element);
        return record(name,
            {
                {"data", data, 0, 0},
                { "len",  u32, 8, 0}
        },
            0, 16);
    }

    size_t function(const char *name, const std::vector<skl::amc::Hash128> &parameters, skl::amc::Hash128 return_type,
        uint32_t flags = 0, uint32_t cc = 0) {
        skl::amc::Function function;
        function.name = name;
        function.signature = next;
        next.lo += 1;
        function.return_type = return_type;
        function.flags = flags;
        function.calling_convention = cc;
        for (const skl::amc::Hash128 &parameter : parameters)
            function.params.push_back({std::string(), parameter, 0});
        module.functions.push_back(std::move(function));
        return module.functions.size() - 1;
    }

    void export_function(size_t index) {
        module.symbols.push_back(
            {module.functions[index].name, skl::amc::SymbolKind::FUNC, static_cast<uint32_t>(index)});
    }

    void export_type(skl::amc::Hash128 id) {
        for (uint32_t i = 0; i < module.types.size(); ++i)
            if (module.types[i].id == id) {
                module.symbols.push_back({module.types[i].name, skl::amc::SymbolKind::TYPE, i});
                return;
            }
    }
};

skl::amc::Hash128 int32_id(TestModule &m) {
    return m.primitive(
        "int", skl::amc::primitive_abi(4, skl::amc::PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true));
}

const skl::amc::Type *find_type(const skl::amc::ABIModule &module, skl::amc::Hash128 id) {
    for (const auto &type : module.types)
        if (type.id == id) return &type;
    return nullptr;
}

void test_empty_contract() {
    skl::amc::lang::wasm::WasmContract contract;
    contract.profile_version = skl::amc::lang::wasm::kProfileVersion;
    contract.contract_version = skl::amc::lang::wasm::kContractVersion;

    const std::vector<uint8_t> body = skl::amc::lang::wasm::canonical_contract_body(contract);
    check(body.size() == 16, "empty contract body is four u32 zero fields");
    check(std::all_of(body.begin(), body.end(), [](uint8_t byte) { return byte == 0; }),
        "empty contract body is all zero");

    const skl::amc::Hash128 id = skl::amc::lang::wasm::compute_wasm_contract_id(contract);
    check(id.lo == 0X43E082FDEE4E3FE3ULL, "empty contract id.lo matches the ABIX feature vector");
    check(id.hi == 0XEC4CB122B68CED31ULL, "empty contract id.hi matches the ABIX feature vector");
}

void test_one_function_vector() {
    using namespace skl::amc::lang::wasm;
    WasmContract contract;
    contract.profile_version = kProfileVersion;
    contract.contract_version = kContractVersion;

    WasmFunction function;
    function.name = "add";
    function.signature = skl::amc::Hash128{0X1111111111111111ULL, 0X2222222222222222ULL};
    function.parameters = {
        skl::amc::Hash128{1, 0},
        skl::amc::Hash128{1, 0}
    };
    function.return_type = skl::amc::Hash128{1, 0};
    contract.functions.push_back(function);

    const std::string expected =
        "00000000000000010000000361646411111111111111112222222222222222"
        "0000000200000000000000010000000000000000000000000000000100000000"
        "00000000000000000000000100000000000000000000000000000000";
    check(hex(canonical_contract_body(contract)) == expected, "one-function body matches the ABIX vector");

    const skl::amc::Hash128 id = compute_wasm_contract_id(contract);
    check(id.lo == 0X028D80C004739011ULL, "one-function id.lo matches the ABIX feature vector");
    check(id.hi == 0XE257EE970E10E190ULL, "one-function id.hi matches the ABIX feature vector");
}

void test_feature_vectors() {
    using namespace skl::amc::lang::wasm;
    struct Case {
        const char *name;
        std::vector<std::string> features;
        uint32_t pointer_bits;
        uint64_t lo;
        uint64_t hi;
    };
    const Case cases[] = {
        { "copy_in_out_wasm32",                                                              {"copy-in-out"}, 32,0X43E082FDEE4E3FE3ULL, 0XEC4CB122B68CED31ULL        },
        {   "no_wasm64_wasm32",           {"copy-in-out", "shared-memory", "async-events", "nested-records"}, 32,
         0X7E7A8129DBFBF88DULL, 0X29273D46AB274E47ULL},
        {"all_features_wasm32", {"copy-in-out", "shared-memory", "async-events", "nested-records", "wasm64"}, 32,
         0X606AA7B40A130DFDULL, 0X1ACBA3D54FC53597ULL},
        {"all_features_wasm64", {"copy-in-out", "shared-memory", "async-events", "nested-records", "wasm64"}, 64,
         0X858228A66F0C3F9DULL, 0XD3A0B5299B4A2BB7ULL},
    };
    for (const Case &test : cases) {
        WasmContract contract;
        contract.profile_version = kProfileVersion;
        contract.contract_version = kContractVersion;
        contract.features = test.features;
        contract.guest_pointer_bits = test.pointer_bits;
        const auto id = compute_wasm_contract_id(contract);
        check(id.lo == test.lo && id.hi == test.hi, test.name);
    }
}

void test_feature_diff() {
    using namespace skl::amc::lang::wasm;
    WasmContract lhs;
    lhs.profile_version = kProfileVersion;
    lhs.contract_version = kContractVersion;
    lhs.features = {"copy-in-out"};
    lhs.guest_pointer_bits = 32;
    WasmContract rhs = lhs;
    rhs.features = {"copy-in-out", "shared-memory"};
    const WasmContractDiff diff = diff_wasm_contracts(lhs, rhs);
    check(!diff.identical, "feature change is a contract change");
    bool found = false;
    for (const auto &change : diff.changes)
        if (change.code == "wasm_feature_changed") found = true;
    check(found, "feature change reports wasm_feature_changed");
}

void test_load_gate() {
    using namespace skl::amc::lang::wasm;
    WasmContract host;
    host.profile_version = kProfileVersion;
    host.contract_version = kContractVersion;
    host.features = {"copy-in-out"};
    host.guest_pointer_bits = 32;
    host.contract_id = compute_wasm_contract_id(host);

    check(check_wasm_identity(host, host).empty(), "the load gate accepts an identical identity");

    WasmContract legacy = host;
    legacy.contract_id = skl::amc::Hash128{0X0CFA9FE2F83F9F20ULL, 0X7AC68E909199C140ULL};
    const std::string legacy_error = check_wasm_identity(host, legacy);
    check(legacy_error.contains("wasm.contract.mismatch"), "legacy id reports a contract mismatch");
    check(legacy_error.contains("pre-feature id"), "legacy id names the ABIX 0.6.0 change");

    WasmContract unsupported = host;
    unsupported.features = {"copy-in-out", "shared-memory"};
    unsupported.contract_id = compute_wasm_contract_id(unsupported);
    check(check_wasm_identity(host, unsupported).find("wasm.unsupported.feature") != std::string::npos,
        "an unsupported guest feature is rejected");

    WasmContract wasm64 = host;
    wasm64.features = {"copy-in-out", "wasm64"};
    wasm64.guest_pointer_bits = 32;
    wasm64.contract_id = compute_wasm_contract_id(wasm64);
    check(check_wasm_identity(host, wasm64).find("wasm.unsupported.feature") != std::string::npos,
        "wasm64 with a 32-bit guest is rejected");

    WasmContract host64 = host;
    host64.features = {"copy-in-out", "wasm64"};
    host64.guest_pointer_bits = 64;
    host64.contract_id = compute_wasm_contract_id(host64);
    check(check_wasm_identity(host64, host64).empty(), "the load gate accepts wasm64 with 64-bit pointers");

    WasmContract future = host;
    future.profile_version = 200'000;
    future.contract_id = compute_wasm_contract_id(future);
    check(check_wasm_identity(host, future).find("wasm.mismatch.profile_version") != std::string::npos,
        "an unknown profile is rejected");
}

void test_event_contract() {
    using namespace skl::amc::lang::wasm;
    WasmContract contract;
    contract.profile_version = kProfileVersion;
    contract.contract_version = kContractVersion;
    contract.events.push_back({
        7, "click", skl::amc::Hash128{0X55, 0},
          "on_event"
    });

    const std::vector<uint8_t> body = canonical_contract_body(contract);
    // 4 counts (16) + event_id(4) + name(4+5) + payload(16) + entry(4+8).
    check(body.size() == 57, "event canonical body includes the entry text");
    const skl::amc::Hash128 id = compute_wasm_contract_id(contract);
    check(id.lo != 0 || id.hi != 0, "event contract has a non-zero id");
    const std::string json = render_wasm_contract_json(contract);
    check(json.contains("\"event_id\""), "event json has event_id");
    check(json.contains("\"on_event\""), "event json has the entry");
}

void test_ordering_is_stable() {
    using namespace skl::amc::lang::wasm;
    WasmContract first;
    first.profile_version = kProfileVersion;
    first.contract_version = kContractVersion;
    WasmContract second = first;

    WasmFunction a;
    a.name = "a";
    a.signature = skl::amc::Hash128{0X30, 0};
    a.return_type = skl::amc::Hash128{1, 0};
    WasmFunction b;
    b.name = "b";
    b.signature = skl::amc::Hash128{0X20, 0};
    b.return_type = skl::amc::Hash128{1, 0};
    first.functions = {a, b};
    second.functions = {b, a};

    WasmType type_a;
    type_a.type_id = skl::amc::Hash128{0X200, 0};
    type_a.canonical_size = 4;
    WasmType type_b;
    type_b.type_id = skl::amc::Hash128{0X100, 0};
    type_b.canonical_size = 4;
    first.types = {type_a, type_b};
    second.types = {type_b, type_a};

    check(
        canonical_contract_body(first) == canonical_contract_body(second), "canonical body ignores declaration order");
    check(compute_wasm_contract_id(first) == compute_wasm_contract_id(second), "contract id ignores declaration order");
    check(render_wasm_contract_json(first) == render_wasm_contract_json(second),
        "json rendering ignores declaration order");
}

void test_canonical_sizes_and_offsets() {
    using namespace skl::amc::lang::wasm;
    TestModule m;
    m.module.pointer_bits = 64;
    const skl::amc::Hash128 i8 = m.primitive(
        "i8", skl::amc::primitive_abi(1, skl::amc::PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true));
    const skl::amc::Hash128 i64 = m.primitive(
        "i64", skl::amc::primitive_abi(8, skl::amc::PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true));
    const skl::amc::Hash128 padded = m.record("Padded",
        {
            {"a",  i8, 0, 0},
            {"b", i64, 8, 0}
    },
        0, 16);

    const skl::amc::Type *type = find_type(m.module, padded);
    check(type != nullptr, "padded record exists");
    uint32_t size = 0;
    std::string error;
    check(type != nullptr && canonical_record(m.module, *type, size, error), "padded record is flat POD");
    check(size == 12, "canonical record size packs fields without host padding");

    m.export_type(padded);
    ClassifyOptions options;
    WasmContract contract;
    skl::amc::diagnostics::DiagnosticList diagnostics;
    check(classify_wasm_contract(m.module, options, contract, diagnostics), "flat POD record classifies");
    check(contract.types.size() == 1, "one flat POD record is emitted");
    check(contract.types.size() == 1 && contract.types[0].canonical_size == 12, "record canonical size is packed");
    check(contract.types.size() == 1
              && contract.types[0].fields.size() == 2
              && contract.types[0].fields[1].canonical_offset == 4,
        "record field canonical offsets are packed");

    check(canonical_kind_size(CanonicalKind::STRING) == 16, "string canonical size is 16");
    check(canonical_kind_size(CanonicalKind::SPAN) == 8, "span canonical size is 8");
    check(canonical_kind_size(CanonicalKind::HANDLE) == 8, "handle canonical size is 8");
    check(canonical_kind_size(CanonicalKind::ERROR) == 16, "error canonical size is 16");
    check(canonical_kind_size(CanonicalKind::INTERFACE) == 24, "interface canonical size is 24");
    check(canonical_kind_size(CanonicalKind::EVENT) == 16, "event identity canonical size is 16");

    TestModule strings;
    strings.module.pointer_bits = 64;
    const skl::amc::Hash128 i32 = int32_id(strings);
    const skl::amc::Hash128 text = strings.string_type("abix_str8", skl::amc::string_encoding_absent);
    const skl::amc::Hash128 span = strings.span_type("abix_span_i32", i32,
        strings.primitive("u32", skl::amc::primitive_abi(4, skl::amc::PrimitiveABIKind::AMC_UINT)));
    uint32_t fixed = 0;
    check(canonical_fixed_size(strings.module, skl::amc::Hash128{}, {i32, text}, fixed, error),
        "i32+string fixed part is computable");
    check(fixed == 20, "i32+string fixed part is 4 + 16");
    check(canonical_type(strings.module, span).kind == CanonicalKind::SPAN, "span classifies as SPAN");
    check(canonical_type(strings.module, span).size == 8, "span canonical size is 8");
}

void test_guest_codegen() {
    using namespace skl::amc::lang::wasm;
    TestModule m;
    m.module.pointer_bits = 64;
    const skl::amc::Hash128 i32 = int32_id(m);
    const skl::amc::Hash128 text = m.string_type("abix_str8", skl::amc::string_encoding_absent);
    const skl::amc::Hash128 span = m.span_type(
        "abix_span_i32", i32, m.primitive("u32", skl::amc::primitive_abi(4, skl::amc::PrimitiveABIKind::AMC_UINT)));
    m.export_function(m.function("strlen", {text}, i32));
    m.export_function(m.function("sum", {span}, i32));

    ClassifyOptions options;
    WasmContract contract;
    skl::amc::diagnostics::DiagnosticList diagnostics;
    check(classify_wasm_contract(m.module, options, contract, diagnostics), "string/span module classifies");

    RustGuestOptions guest_options;
    RustGuestFiles files;
    std::string error;
    check(generate_rust_guest(m.module, contract, guest_options, files, error), "guest codegen succeeds");
    check(files.lib_rs.contains("put_string"), "guest emits the string encoder");
    check(files.lib_rs.contains("put_span"), "guest emits the span encoder");
    check(files.lib_rs.contains("read_span"), "guest emits the span decoder");
    check(files.lib_rs.find("pub fn strlen(arg0: &str)") != std::string::npos, "guest string parameter is &str");
    check(files.lib_rs.find("pub fn sum(arg0: &[i32])") != std::string::npos, "guest span parameter is &[i32]");
    check(files.cargo_toml.contains("amc_wasm.rs"), "cargo manifest points at amc_wasm.rs");
}

void expect_failure(TestModule &module, const char *code, const char *message) {
    skl::amc::lang::wasm::ClassifyOptions options;
    skl::amc::lang::wasm::WasmContract contract;
    skl::amc::diagnostics::DiagnosticList diagnostics;
    const bool ok = skl::amc::lang::wasm::classify_wasm_contract(module.module, options, contract, diagnostics);
    check(!ok, message);
    check(!diagnostics.empty() && diagnostics.front().code == code, message);
}

void test_classifier_safe() {
    using namespace skl::amc::lang::wasm;
    TestModule m;
    m.module.pointer_bits = 64;
    const skl::amc::Hash128 i32 = int32_id(m);
    const skl::amc::Hash128 point = m.record("Point",
        {
            {"x", i32, 0, 0},
            {"y", i32, 4, 0}
    },
        0, 8);
    const size_t add = m.function("add", {i32, i32}, i32);
    m.module.sources.push_back({point, "fixture.hpp", 4, 8});
    m.export_type(point);
    m.export_function(add);

    ClassifyOptions options;
    WasmContract contract;
    skl::amc::diagnostics::DiagnosticList diagnostics;
    check(classify_wasm_contract(m.module, options, contract, diagnostics), "safe module classifies");
    check(diagnostics.empty(), "safe module has no diagnostics");
    check(contract.types.size() == 1 && contract.types[0].type_id == point, "Point is in the contract");
    check(contract.functions.size() == 1 && contract.functions[0].name == "add", "add is in the contract");

    TestModule strings;
    strings.module.pointer_bits = 64;
    const skl::amc::Hash128 text = strings.string_type("abix_str8", skl::amc::string_encoding_absent);
    const skl::amc::Hash128 i32_value = int32_id(strings);
    const size_t borrow = strings.function("f", {text}, i32_value);
    strings.export_function(borrow);
    ClassifyOptions string_options;
    WasmContract string_contract;
    skl::amc::diagnostics::DiagnosticList string_diagnostics;
    check(classify_wasm_contract(strings.module, string_options, string_contract, string_diagnostics),
        "borrowed string parameter classifies");
    check(string_diagnostics.empty(), "borrowed string parameter has no diagnostics");

    TestModule interface_module;
    interface_module.module.pointer_bits = 64;
    const skl::amc::Hash128 interface_i32 = int32_id(interface_module);
    const skl::amc::Hash128 object = interface_module.record("Object",
        {
            {"value", interface_i32, 0, 0}
    },
        0, 4);
    const skl::amc::Hash128 receiver = interface_module.pointer(object);
    const size_t method_index = interface_module.function("do_it", {receiver, interface_i32}, interface_i32);
    interface_module.export_function(method_index);

    skl::amc::InterfaceRecord interface_record;
    interface_record.id = skl::amc::Hash128{0X900, 0};
    interface_record.name = "IObject";
    interface_record.version = 1;
    interface_record.method_begin = 0;
    interface_record.method_count = 1;
    skl::amc::InterfaceMethod interface_method;
    interface_method.interface_id = interface_record.id;
    interface_method.name = interface_module.module.functions[method_index].name;
    interface_method.signature = interface_module.module.functions[method_index].signature;
    interface_method.return_type = interface_i32;
    interface_method.parameters = interface_module.module.functions[method_index].params;
    interface_method.slot = 0;
    interface_module.module.interface_methods.push_back(interface_method);
    interface_module.module.interfaces.push_back(interface_record);

    ClassifyOptions interface_options;
    WasmContract interface_contract;
    skl::amc::diagnostics::DiagnosticList interface_diagnostics;
    check(classify_wasm_contract(interface_module.module, interface_options, interface_contract, interface_diagnostics),
        "interface receiver classifies");
    check(interface_diagnostics.empty(), "interface receiver has no diagnostics");
    check(interface_contract.interfaces.size() == 1 && interface_contract.interfaces[0].methods.size() == 1,
        "interface method is in the contract");
    check(interface_contract.functions.empty(), "receiver method is not also a standalone function");
}

void test_classifier_rejections() {
    using namespace skl::amc::lang::wasm;
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 i32 = int32_id(m);
        const skl::amc::Hash128 pointer = m.pointer(i32);
        const size_t f = m.function("f", {pointer}, i32);
        m.export_function(f);
        expect_failure(m, "wasm.unsupported.pointer", "pointer parameter is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 stl = m.record("std::string", {}, skl::amc::type_opaque, 32);
        const size_t f = m.function("f", {stl}, skl::amc::Hash128{});
        m.export_function(f);
        expect_failure(m, "wasm.unsupported.stl", "STL type is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 i32 = int32_id(m);
        const skl::amc::Hash128 bits = m.record("Bits",
            {
                {"value", i32, 0, skl::amc::field_bitfield}
        },
            0, 4);
        m.export_type(bits);
        expect_failure(m, "wasm.unsupported.bitfield", "bitfield record is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 i32 = int32_id(m);
        const skl::amc::Hash128 polymorphic = m.record("Base",
            {
                {"x", i32, 0, 0}
        },
            skl::amc::type_polymorphic, 8);
        m.export_type(polymorphic);
        expect_failure(m, "wasm.unsupported.vtable", "polymorphic record is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 i32 = int32_id(m);
        skl::amc::Type fn;
        fn.name = "callback";
        fn.kind = skl::amc::TypeKind::FUNC;
        fn.id = m.next;
        m.next.lo += 1;
        m.module.types.push_back(fn);
        const size_t f = m.function("f", {fn.id}, i32);
        m.export_function(f);
        expect_failure(m, "wasm.unsupported.function_pointer", "function pointer is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 i32 = int32_id(m);
        skl::amc::Type array;
        array.name = "i32[4]";
        array.kind = skl::amc::TypeKind::ARRAY;
        array.id = m.next;
        m.next.lo += 1;
        array.element_type = i32;
        array.array_count = 4;
        m.module.types.push_back(array);
        const size_t f = m.function("f", {array.id}, i32);
        m.export_function(f);
        expect_failure(m, "wasm.unsupported.fixed_array", "fixed array is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 i32 = int32_id(m);
        const size_t f = m.function("f", {}, i32, skl::amc::function_variadic);
        m.export_function(f);
        expect_failure(m, "wasm.unsupported.variadic", "variadic function is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 i32 = int32_id(m);
        const size_t f = m.function("f", {}, i32, 0, skl::amc::function_cc_stdcall);
        m.export_function(f);
        expect_failure(m, "wasm.unsupported.calling_convention", "non-C calling convention is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 i32 = int32_id(m);
        const size_t first = m.function("f", {}, i32);
        const size_t second = m.function("f", {}, i32);
        m.export_function(first);
        m.export_function(second);
        expect_failure(m, "wasm.unsupported.overload", "duplicate function name is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 text = m.string_type("abix_str16", skl::amc::string_encoding_absent);
        const size_t f = m.function("f", {text}, skl::amc::Hash128{});
        m.export_function(f);
        expect_failure(m, "wasm.unsupported.non_utf8_string", "non-UTF-8 string is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 owned = m.record("abix_owned_str8", {}, 0, 32);
        const size_t f = m.function("f", {owned}, skl::amc::Hash128{});
        m.export_function(f);
        expect_failure(m, "wasm.unsupported.owned_view", "owned view is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 i32 = int32_id(m);
        const skl::amc::Hash128 inner = m.record("Inner",
            {
                {"x", i32, 0, 0}
        },
            0, 4);
        const skl::amc::Hash128 outer = m.record("Outer",
            {
                {"inner", inner, 0, 0}
        },
            0, 4);
        m.export_type(outer);
        expect_failure(m, "wasm.unsupported.non_pod_record", "nested record is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 i32 = int32_id(m);
        const skl::amc::Hash128 union_like = m.record("UnionLike",
            {
                {"a", i32, 0, 0},
                {"b", i32, 0, 0}
        },
            0, 4);
        m.export_type(union_like);
        expect_failure(m, "wasm.unsupported.union", "overlapping fields are rejected as a union");
    }
    {
        TestModule m;
        m.module.pointer_bits = 64;
        const skl::amc::Hash128 text = m.string_type("abix_str8", skl::amc::string_encoding_absent);
        const size_t f = m.function("f", {}, text);
        m.export_function(f);
        expect_failure(m, "wasm.unsupported.borrowed_view", "borrowed string return is rejected");
    }
    {
        TestModule m;
        m.module.pointer_bits = 32;
        const skl::amc::Hash128 i32 = int32_id(m);
        m.export_type(i32);
        expect_failure(m, "wasm.unsupported.pointer_bits", "non-64-bit pointer target is rejected");
    }
}

}   // namespace

mcpplibs::mtest::UTest wasm_contract_test{"wasm_contract_test", [] {
                                              test_empty_contract();
                                              test_one_function_vector();
                                              test_feature_vectors();
                                              test_feature_diff();
                                              test_load_gate();
                                              test_event_contract();
                                              test_ordering_is_stable();
                                              test_canonical_sizes_and_offsets();
                                              test_guest_codegen();
                                              test_classifier_safe();
                                              test_classifier_rejections();

                                              std::print(
                                                  "amc-wasm-test: contract/canonical/classifier checks passed\n");
                                          }};

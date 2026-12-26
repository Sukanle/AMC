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
// Query baselines. Query is shared by `amc query`, the MCP tools and the LLM
// context document, so exact/substring/hex lookup, text/JSON rendering and
// context generation are measured separately.

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

import skl.amc.core;

import skl.amc.query;

import mcpplibs.mtest;
import mcpplibs.mtest.bench;

using mcpplibs::mtest::Bench;
namespace bench = mcpplibs::mtest::bench;

namespace {

constexpr std::size_t kCounts[] = {2'000, 8'000};

// `mcpp test` runs the whole workspace, so a baseline must stay cheap: three
// samples of 2 ms each is enough to catch a regression without adding minutes.
constexpr bench::options kQuick{.samples = 3, .warmup = 1, .sample_time = std::chrono::milliseconds{2}};


skl::amc::ABIModule make_module(size_t count) {
    skl::amc::ABIModule module;
    module.package_name = "query_perf";
    module.package_version = "1.0";

    skl::amc::Type int_type;
    int_type.name = "int";
    int_type.kind = skl::amc::TypeKind::PRIMITIVE;
    int_type.id = skl::amc::hash_text("int", 0X54595045ULL);
    int_type.size = 4;
    int_type.align = 4;
    int_type.primitive_abi =
        skl::amc::primitive_abi(4, skl::amc::PrimitiveABIKind::AMC_SINT, skl::amc::FloatFormat::NONE, true);
    module.types.push_back(int_type);

    module.types.reserve(count + 1);
    module.fields.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const std::string name = "perf::R" + std::to_string(i);
        skl::amc::Type type;
        type.name = name;
        type.kind = skl::amc::TypeKind::RECORD;
        type.id = skl::amc::hash_text(name, 0X54595045ULL);
        type.size = 4;
        type.align = 4;
        type.field_begin = static_cast<uint32_t>(module.fields.size());
        type.field_count = 1;

        skl::amc::Field field;
        field.owner_type = type.id;
        field.name = "value";
        field.type_id = int_type.id;
        field.offset = 0;
        module.fields.push_back(field);
        module.types.push_back(std::move(type));
    }

    module.functions.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const std::string name = "perf::fn" + std::to_string(i);
        skl::amc::Function function;
        function.name = name;
        function.signature = skl::amc::hash_text(name + ":signature", 0X5349474EULL);
        function.return_type = int_type.id;
        skl::amc::Parameter parameter;
        parameter.name = "value";
        parameter.type_id = int_type.id;
        function.params.push_back(std::move(parameter));
        module.functions.push_back(std::move(function));
    }

    skl::amc::recompute_layout_hashes(module);
    return module;
}

// One measured module plus the needles every lookup is driven with.
struct Fixture {
    skl::amc::ABIModule module;
    std::vector<size_t> all_types;
    std::vector<size_t> all_functions;
    std::string exact_type;
    std::string substring;
    std::string exact_function;
    std::string hex;
};

Fixture make_fixture(size_t count) {
    Fixture fixture;
    fixture.module = make_module(count);

    fixture.all_types.resize(count);
    for (size_t i = 0; i < count; ++i)
        fixture.all_types[i] = i + 1;   // index 0 is int

    fixture.all_functions.resize(count);
    for (size_t i = 0; i < count; ++i)
        fixture.all_functions[i] = i;

    fixture.exact_type = "perf::R" + std::to_string(count / 2);
    fixture.substring = "R" + std::to_string(count - 1);
    fixture.exact_function = "perf::fn" + std::to_string(count / 2);

    const auto &id = fixture.module.types[count / 2].id;
    char buffer[40] = {};
    std::snprintf(buffer, sizeof(buffer), "0X%016llx%016llx", static_cast<unsigned long long>(id.hi),
        static_cast<unsigned long long>(id.lo));
    fixture.hex = buffer;
    return fixture;
}

// One measurement per size, named `<case>/<count>` so `mtest analyze bench`
// keeps them apart.
// Built once per size and shared by every case: the module is the input, not
// the work being measured.
const Fixture &fixture_for(std::size_t count) {
    static std::map<std::size_t, Fixture> built;
    const auto [it, fresh] = built.try_emplace(count);
    if (fresh) it->second = make_fixture(count);
    return it->second;
}

template<class F>
void measure_each(const char *name, F &&measure_one) {
    for (const std::size_t count : kCounts) {
        const Fixture &fixture = fixture_for(count);
        bench::measure(
            std::string(name) + "/" + std::to_string(count), [&] { bench::keep(measure_one(fixture)); }, kQuick);
    }
}

}   // namespace

Bench type_exact{"query/type_exact", [] {
                     measure_each("type_exact",
                         [](const Fixture &f) { return skl::amc::query_type_indices(f.module, f.exact_type); });
                 }};

Bench type_substring{"query/type_substring", [] {
                         measure_each("type_substring",
                             [](const Fixture &f) { return skl::amc::query_type_indices(f.module, f.substring); });
                     }};

Bench type_hex{"query/type_hex",
    [] { measure_each("type_hex", [](const Fixture &f) { return skl::amc::query_type_indices(f.module, f.hex); }); }};

Bench function_exact{"query/function_exact", [] {
                         measure_each("function_exact", [](const Fixture &f) {
                             return skl::amc::query_function_indices(f.module, f.exact_function);
                         });
                     }};

Bench types_text{"query/types_text", [] {
                     measure_each("types_text",
                         [](const Fixture &f) { return skl::amc::query_types_text(f.module, f.all_types, true); });
                 }};

Bench types_json{"query/types_json", [] {
                     measure_each("types_json",
                         [](const Fixture &f) { return skl::amc::query_types_json(f.module, f.all_types, true, ""); });
                 }};

Bench functions_text{"query/functions_text", [] {
                         measure_each("functions_text", [](const Fixture &f) {
                             return skl::amc::query_functions_text(f.module, f.all_functions);
                         });
                     }};

Bench functions_json{"query/functions_json", [] {
                         measure_each("functions_json", [](const Fixture &f) {
                             return skl::amc::query_functions_json(f.module, f.all_functions, "");
                         });
                     }};

Bench context_llm{"query/context_llm",
    [] { measure_each("context_llm", [](const Fixture &f) { return skl::amc::context_to_llm(f.module, true); }); }};

Bench context_json{"query/context_json",
    [] { measure_each("context_json", [](const Fixture &f) { return skl::amc::context_to_json(f.module, true); }); }};

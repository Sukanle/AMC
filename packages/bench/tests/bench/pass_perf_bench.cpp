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
// Pass-pipeline baselines. Each count is one measurement, named
// `<case>/<count>`, so `mtest analyze bench` keeps them apart.
import skl.amc.pass;

import skl.amc.core;

#include <chrono>
#include <cstdint>
#include <utility>

#include <string>

import mcpplibs.mtest;
import mcpplibs.mtest.bench;

using mcpplibs::mtest::Bench;
namespace bench = mcpplibs::mtest::bench;

namespace {

constexpr std::size_t kCounts[] = {2'000, 8'000};

// `mcpp test` runs the whole workspace, so a baseline must stay cheap: three
// samples of 2 ms each is enough to catch a regression without adding minutes.
constexpr bench::options kQuick{.samples = 3, .warmup = 1, .sample_time = std::chrono::milliseconds{2}};

skl::amc::ir::Module make_module(size_t count) {
    skl::amc::ir::Module module;
    module.abi.types.reserve(count);
    module.semantic.types.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const std::string name = "perf::T" + std::to_string(i);
        skl::amc::Type type;
        type.name = name;
        type.kind = skl::amc::TypeKind::RECORD;
        type.id = skl::amc::hash_text(name, 0X54595045ULL);
        type.size = 8;
        type.align = 8;
        type.layout_hash = skl::amc::hash_text(name + ":layout", 0X4C41594FULL);
        module.abi.types.push_back(std::move(type));

        skl::amc::semantic::SemanticType semantic;
        semantic.id = skl::amc::semantic::SemanticTypeId{skl::amc::hash_text(name, 0X53455459ULL)};
        semantic.kind = skl::amc::semantic::SemanticTypeKind::RECORD;
        semantic.qualified = name;
        semantic.abi_type = module.abi.types.back().id;
        module.semantic.types.push_back(std::move(semantic));
    }

    module.abi.functions.reserve(count);
    module.semantic.functions.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const std::string name = "perf::fn" + std::to_string(i);
        const size_t type_index = i % count;

        skl::amc::Function function;
        function.name = name;
        function.return_type = module.abi.types[type_index].id;
        skl::amc::Parameter parameter;
        parameter.name = "value";
        parameter.type_id = module.abi.types[type_index].id;
        function.params.push_back(std::move(parameter));
        function.signature = skl::amc::signature_hash(function);
        module.abi.functions.push_back(std::move(function));

        skl::amc::semantic::SemanticFunc semantic;
        semantic.id = skl::amc::semantic::SemanticFuncId{skl::amc::hash_text(name, 0X53454E46ULL)};
        semantic.kind = skl::amc::semantic::SemanticFuncKind::FREE;
        semantic.qualified = name;
        semantic.unqualified = "fn" + std::to_string(i);
        semantic.return_type = module.semantic.types[type_index].id;
        semantic.abi_signature = module.abi.functions.back().signature;
        skl::amc::semantic::SemanticParam semantic_parameter;
        semantic_parameter.name = "value";
        semantic_parameter.type = module.semantic.types[type_index].id;
        semantic.params.push_back(std::move(semantic_parameter));
        module.semantic.functions.push_back(std::move(semantic));
    }
    return module;
}

void run_pipeline_case(const char *name, const skl::amc::pass::PipelineOptions &options) {
    for (const std::size_t count : kCounts) {
        bench::measure(
            std::string(name) + "/" + std::to_string(count),
            [&] {
                auto module = make_module(count);
                skl::amc::diagnostics::DiagnosticList diagnostics;
                const bool ok = skl::amc::pass::run_default_pipeline(module, diagnostics, options);
                bench::keep(ok);
            },
            kQuick);
    }
}

}   // namespace

Bench semantic_verify{"pass/semantic_verify", [] {
                          skl::amc::pass::PipelineOptions options;
                          options.verify_abi = false;
                          options.lowering = false;
                          options.verify_lowering = false;
                          run_pipeline_case("semantic_verify", options);
                      }};

Bench abi_verify{"pass/abi_verify", [] {
                     skl::amc::pass::PipelineOptions options;
                     options.verify_semantic = false;
                     options.lowering = false;
                     options.verify_lowering = false;
                     run_pipeline_case("abi_verify", options);
                 }};

Bench lowering{"pass/lowering", [] {
                   skl::amc::pass::PipelineOptions options;
                   options.verify_semantic = false;
                   options.verify_abi = false;
                   options.verify_lowering = false;
                   run_pipeline_case("lowering", options);
               }};

Bench lowering_verify{"pass/lowering_verify", [] {
                          skl::amc::pass::PipelineOptions options;
                          options.verify_semantic = false;
                          options.verify_abi = false;
                          run_pipeline_case("lowering_verify", options);
                      }};

Bench full_pipeline{
    "pass/full_pipeline", [] { run_pipeline_case("full_pipeline", skl::amc::pass::PipelineOptions{}); }};

Bench compatibility{"pass/compatibility", [] {
                        for (const std::size_t count : kCounts) {
                            bench::measure(
                                "compatibility/" + std::to_string(count),
                                [&] {
                                    const auto module = make_module(count);
                                    const auto other = make_module(count);
                                    skl::amc::ir::CompatibilityResult result;
                                    std::string error;
                                    const bool ok =
                                        skl::amc::ir::compare_contracts(module.abi, other.abi, result, error);
                                    bench::keep(ok);
                                },
                                kQuick);
                        }
                    }};

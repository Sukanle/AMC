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
// Artifact baselines: write/read, load with and without the side files, the
// ABIX metadata region, and materialization. The fixture goes through the same
// public path as `amc build`, `amc verify` and the MCP server.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

import skl.amc.core;

import skl.amc.artifact;

import mcpplibs.mtest;
import mcpplibs.mtest.bench;

using mcpplibs::mtest::Bench;
namespace bench = mcpplibs::mtest::bench;

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr std::size_t kCounts[] = {2'000, 5'000};

// `mcpp test` runs the whole workspace, so a baseline must stay cheap: three
// samples of 2 ms each is enough to catch a regression without adding minutes.
constexpr bench::options kQuick{.samples = 3, .warmup = 1, .sample_time = std::chrono::milliseconds{2}};


skl::amc::ABIModule make_module(size_t count) {
    skl::amc::ABIModule module;
    module.package_name = "artifact_perf";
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
        function.return_type = int_type.id;
        skl::amc::Parameter parameter;
        parameter.name = "value";
        parameter.type_id = int_type.id;
        function.params.push_back(std::move(parameter));
        function.signature = skl::amc::signature_hash(function);
        module.functions.push_back(std::move(function));
    }

    skl::amc::recompute_layout_hashes(module);
    return module;
}

skl::amc::semantic::SemanticModule make_semantic(const skl::amc::ABIModule &module) {
    skl::amc::semantic::SemanticModule semantic;
    semantic.package_name = module.package_name;
    semantic.package_version = module.package_version;
    semantic.rules_version = 1;
    semantic.types.reserve(module.types.size());
    semantic.functions.reserve(module.functions.size());

    for (const auto &type : module.types) {
        if (type.kind != skl::amc::TypeKind::RECORD) continue;
        skl::amc::semantic::SemanticType item;
        item.id = skl::amc::semantic::SemanticTypeId{type.id};
        item.kind = skl::amc::semantic::SemanticTypeKind::RECORD;
        item.qualified = type.name;
        item.abi_type = type.id;
        semantic.types.push_back(std::move(item));
    }

    for (const auto &function : module.functions) {
        skl::amc::semantic::SemanticFunc item;
        item.id = skl::amc::semantic::SemanticFuncId{skl::amc::hash_text(function.name + ":semantic", 0X53454E46ULL)};
        item.kind = skl::amc::semantic::SemanticFuncKind::FREE;
        item.qualified = function.name;
        item.unqualified = function.name;
        item.abi_signature = function.signature;
        semantic.functions.push_back(std::move(item));
    }
    return semantic;
}

skl::amc::ir::LoweringResult make_lowering(const skl::amc::ABIModule &module) {
    skl::amc::ir::LoweringResult lowering;
    lowering.rules_version = 1;
    lowering.types.reserve(module.types.size());
    lowering.functions.reserve(module.functions.size());

    for (size_t i = 0; i < module.types.size(); ++i) {
        const auto &type = module.types[i];
        if (type.kind != skl::amc::TypeKind::RECORD) continue;
        skl::amc::ir::LoweredType lowered;
        lowered.semantic = skl::amc::semantic::SemanticTypeId{type.id};
        lowered.abi = type.id;
        lowered.abi_index = static_cast<uint32_t>(i);
        lowered.name = type.name;
        lowered.status = skl::amc::ir::LoweringStatus::LOWERED;
        lowered.reason = skl::amc::ir::LoweringReason::OK;
        lowered.size = type.size;
        lowered.align = type.align;
        lowered.layout_hash = type.layout_hash;
        lowering.types.push_back(std::move(lowered));
    }

    for (const auto &function : module.functions) {
        skl::amc::ir::LoweredFunction lowered;
        lowered.semantic =
            skl::amc::semantic::SemanticFuncId{skl::amc::hash_text(function.name + ":semantic", 0X53454E46ULL)};
        lowered.abi = function.signature;
        lowered.name = function.name;
        lowered.status = skl::amc::ir::LoweringStatus::LOWERED;
        lowered.reason = skl::amc::ir::LoweringReason::OK;
        lowered.signature = function.signature;
        lowered.return_type = function.return_type;
        lowering.functions.push_back(std::move(lowered));
    }
    return lowering;
}

// The artifact, its side files and the metadata region, in a directory of
// their own, removed when the measurement is done.
struct Fixture {
    skl::amc::ABIModule module;
    fs::path directory;
    fs::path artifact;
    fs::path semantic_path;
    fs::path lowering_path;
    std::vector<uint8_t> region;

    ~Fixture() {
        std::error_code error;
        fs::remove_all(directory, error);
    }
};

Fixture make_fixture(size_t count) {
    Fixture fixture;
    fixture.module = make_module(count);

    fixture.directory = fs::temp_directory_path()
                      / ("amc-artifact-perf-"
                          + std::to_string(count)
                          + "-"
                          + std::to_string(Clock::now().time_since_epoch().count()));
    fs::remove_all(fixture.directory);
    fs::create_directories(fixture.directory);
    fixture.artifact = fixture.directory / "perf.abix";
    fixture.semantic_path = fs::path(fixture.artifact.string() + ".semantic");
    fixture.lowering_path = fs::path(fixture.artifact.string() + ".lowering");

    std::string error;
    if (!skl::amc::write_abix(fixture.module, fixture.artifact.string(), error))
        throw std::runtime_error("write_abix: " + error);
    if (!skl::amc::semantic::write_semantic_json(make_semantic(fixture.module), fixture.semantic_path.string(), error))
        throw std::runtime_error("write_semantic: " + error);
    if (!skl::amc::ir::write_lowering_json(make_lowering(fixture.module), fixture.lowering_path.string(), error))
        throw std::runtime_error("write_lowering: " + error);

    skl::amc::MetadataOptions options;
    options.build_id = skl::amc::hash_text("artifact-perf-build", 0X4255494CULL);
    if (!skl::amc::build_metadata_region(fixture.module, options, fixture.region, error))
        throw std::runtime_error("build_metadata_region: " + error);
    return fixture;
}

// Built once per size and shared by every case: the artifact is the input, not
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

Bench write_abix{"artifact/write_abix", [] {
                     measure_each("write_abix", [](const Fixture &f) {
                         std::string error;
                         return skl::amc::write_abix(f.module, f.artifact.string(), error);
                     });
                 }};

Bench read_abix{"artifact/read_abix", [] {
                    measure_each("read_abix", [](const Fixture &f) {
                        skl::amc::ABIModule decoded;
                        std::string error;
                        const bool ok = skl::amc::read_abix(f.artifact.string(), decoded, error);
                        return ok && decoded.types.size() == f.module.types.size();
                    });
                }};

Bench load_artifact{"artifact/load_artifact", [] {
                        measure_each("load_artifact", [](const Fixture &f) {
                            skl::amc::ir::Module loaded;
                            std::string error;
                            const bool ok = skl::amc::ir::load_artifact(f.artifact.string(), loaded, error);
                            return ok && loaded.abi.types.size() == f.module.types.size();
                        });
                    }};

Bench load_abi_only{"artifact/load_abi_only", [] {
                        measure_each("load_abi_only", [](const Fixture &f) {
                            skl::amc::ir::LoadOptions options;
                            options.semantic = false;
                            options.lowering = false;
                            skl::amc::ir::Module loaded;
                            std::string error;
                            return skl::amc::ir::load_artifact(f.artifact.string(), loaded, error, options);
                        });
                    }};

Bench load_with_semantic{"artifact/load_with_semantic", [] {
                             measure_each("load_with_semantic", [](const Fixture &f) {
                                 skl::amc::ir::LoadOptions options;
                                 options.lowering = false;
                                 skl::amc::ir::Module loaded;
                                 std::string error;
                                 return skl::amc::ir::load_artifact(f.artifact.string(), loaded, error, options);
                             });
                         }};

Bench load_with_lowering{"artifact/load_with_lowering", [] {
                             measure_each("load_with_lowering", [](const Fixture &f) {
                                 skl::amc::ir::LoadOptions options;
                                 options.semantic = false;
                                 skl::amc::ir::Module loaded;
                                 std::string error;
                                 return skl::amc::ir::load_artifact(f.artifact.string(), loaded, error, options);
                             });
                         }};

Bench build_metadata{"artifact/build_metadata", [] {
                         measure_each("build_metadata", [](const Fixture &f) {
                             skl::amc::MetadataOptions options;
                             options.build_id = skl::amc::hash_text("artifact-perf-build", 0X4255494CULL);
                             std::vector<uint8_t> output;
                             std::string error;
                             const bool ok = skl::amc::build_metadata_region(f.module, options, output, error);
                             return ok && !output.empty();
                         });
                     }};

Bench verify_metadata{"artifact/verify_metadata", [] {
                          measure_each("verify_metadata", [](const Fixture &f) {
                              std::string error;
                              return skl::amc::verify_metadata_region(f.region, error);
                          });
                      }};

Bench module_from_region{"artifact/module_from_region", [] {
                             measure_each("module_from_region", [](const Fixture &f) {
                                 skl::amc::ABIModule decoded;
                                 std::string error;
                                 return skl::amc::module_from_region(f.region, decoded, error);
                             });
                         }};

Bench materialize{"artifact/materialize", [] {
                      measure_each("materialize", [](const Fixture &f) {
                          skl::amc::MaterializedModule materialized;
                          std::string error;
                          return materialized.build(f.module, error);
                      });
                  }};

Bench materialize_region{"artifact/materialize_region", [] {
                             measure_each("materialize_region", [](const Fixture &f) {
                                 skl::amc::MaterializedModule materialized;
                                 std::string error;
                                 return materialized.build_from_region(f.region, error);
                             });
                         }};

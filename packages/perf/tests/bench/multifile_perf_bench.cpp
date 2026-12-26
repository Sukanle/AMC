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
// Multi-file load baselines: N independent `.abix` artifacts loaded
// sequentially and through an llvm::ThreadPool. The parallel path shares only
// immutable input paths, so each worker owns its output Module and error
// string.
// Keep textual includes before module imports: pulling <cstdio> (through
// llvm/Support/Format.h) after an import triggers a pathological Clang 23
// name-lookup slow path.
#include <llvm/Support/ThreadPool.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

import skl.amc.core;

import mcpplibs.mtest;
import mcpplibs.mtest.bench;

using mcpplibs::mtest::Bench;
namespace bench = mcpplibs::mtest::bench;

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

// `mcpp test` runs the whole workspace, so a baseline must stay cheap: three
// samples of 2 ms each is enough to catch a regression without adding minutes.
constexpr bench::options kQuick{.samples = 3, .warmup = 1, .sample_time = std::chrono::milliseconds{2}};


skl::amc::ABIModule make_module(size_t count) {
    skl::amc::ABIModule module;
    module.package_name = "multifile_perf";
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
        const std::string name = "multifile::R" + std::to_string(i);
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
        const std::string name = "multifile::fn" + std::to_string(i);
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

// `files` artifacts in a directory of their own, removed when the measurement
// is done.
struct Artifacts {
    fs::path directory;
    std::vector<std::string> paths;

    ~Artifacts() {
        std::error_code error;
        fs::remove_all(directory, error);
    }
};

Artifacts write_files(size_t files) {
    Artifacts artifacts;
    artifacts.directory = fs::temp_directory_path()
                        / ("amc-multifile-perf-"
                            + std::to_string(files)
                            + "-"
                            + std::to_string(Clock::now().time_since_epoch().count()));
    fs::remove_all(artifacts.directory);
    fs::create_directories(artifacts.directory);

    const skl::amc::ABIModule module = make_module(200);
    artifacts.paths.reserve(files);
    std::string error;
    for (size_t i = 0; i < files; ++i) {
        const fs::path path = artifacts.directory / ("file" + std::to_string(i) + ".abix");
        if (!skl::amc::write_abix(module, path.string(), error)) throw std::runtime_error("write_abix: " + error);
        artifacts.paths.push_back(path.string());
    }
    return artifacts;
}

skl::amc::ir::LoadOptions load_options() {
    skl::amc::ir::LoadOptions options;
    options.semantic = false;
    options.lowering = false;
    return options;
}

}   // namespace

Bench sequential_load{"multifile/sequential", [] {
                          for (const size_t files : {1, 2, 4, 8}) {
                              const Artifacts artifacts = write_files(files);
                              const auto options = load_options();
                              bench::measure(
                                  "sequential/" + std::to_string(files),
                                  [&] {
                                      size_t types = 0;
                                      for (const auto &path : artifacts.paths) {
                                          skl::amc::ir::Module loaded;
                                          std::string error;
                                          if (!skl::amc::ir::load_artifact(path, loaded, error, options))
                                              throw std::runtime_error("load_artifact: " + error);
                                          types += loaded.abi.types.size();
                                      }
                                      bench::keep(types);
                                  },
                                  kQuick);
                          }
                      }};

Bench parallel_load{
    "multifile/parallel", [] {
        for (const size_t files : {1, 2, 4, 8}) {
            const Artifacts artifacts = write_files(files);
            const auto options = load_options();
            auto pool = std::make_unique<llvm::DefaultThreadPool>();
            bench::measure(
                "parallel/" + std::to_string(files),
                [&] {
                    std::vector<skl::amc::ir::Module> loaded(artifacts.paths.size());
                    std::vector<std::string> errors(artifacts.paths.size());
                    for (size_t i = 0; i < artifacts.paths.size(); ++i) {
                        pool->async([&, i] {
                            if (!skl::amc::ir::load_artifact(artifacts.paths[i], loaded[i], errors[i], options))
                                errors[i] = "load_artifact: " + errors[i];
                        });
                    }
                    pool->wait();
                    size_t types = 0;
                    for (size_t i = 0; i < loaded.size(); ++i) {
                        if (!errors[i].empty()) throw std::runtime_error(errors[i]);
                        types += loaded[i].abi.types.size();
                    }
                    bench::keep(types);
                },
                kQuick);
        }
    }};

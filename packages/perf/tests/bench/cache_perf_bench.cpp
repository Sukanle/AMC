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
// Instantiation-cache baselines: cold stores, verified hits, precise
// source/dependency misses, concurrent readers and full verification.
// Keep textual includes before module imports: pulling <cstdio> (through
// llvm/Support/Format.h) after an import triggers a pathological Clang 23
// name-lookup slow path.
#include <llvm/Support/Error.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "SKL/AMC/Private/Support/File.h"

import skl.amc.core;

import skl.amc.compilation;

import mcpplibs.mtest;
import mcpplibs.mtest.bench;

using mcpplibs::mtest::Bench;
namespace bench = mcpplibs::mtest::bench;

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr std::size_t kReadCounts[] = {100, 500};
constexpr int kDependencyFiles = 8;

// `mcpp test` runs the whole workspace, so a baseline must stay cheap: three
// samples of 2 ms each is enough to catch a regression without adding minutes.
constexpr bench::options kQuick{.samples = 3, .warmup = 1, .sample_time = std::chrono::milliseconds{2}};


skl::amc::InstantiationBuildInputs make_inputs(size_t index, const char *source = "source-v1") {
    skl::amc::InstantiationRequest request;
    request.template_name = "abix_span";
    request.arguments = {"int32_t", "index_" + std::to_string(index)};
    request.arch = 1;
    request.os = 1;
    request.target_abi = 1;
    request.pointer_bits = 64;

    skl::amc::InstantiationBuildInputs inputs;
    inputs.request = std::move(request);
    inputs.source_digest = skl::amc::digest_text(source, skl::amc::digest_domain_source);
    inputs.toolchain = skl::amc::digest_text("clang-20", skl::amc::digest_domain_toolchain);
    inputs.build_options = skl::amc::digest_text("-O2", skl::amc::digest_domain_options);
    return inputs;
}

void write_text(const fs::path &path, const std::string &text) {
    if (auto error = skl::amc::support::write_text_file(path.string(), text))
        throw std::runtime_error("write " + path.string() + ": " + skl::amc::support::error_message(std::move(error)));
}

fs::path make_root(const char *name) {
    return fs::temp_directory_path()
         / (std::string(name) + "-" + std::to_string(Clock::now().time_since_epoch().count()));
}

// A cache root of its own, removed when the measurement is done.
struct CacheRoot {
    CacheRoot() = default;
    CacheRoot(CacheRoot &&) = default;
    CacheRoot &operator=(CacheRoot &&) = default;
    CacheRoot(const CacheRoot &) = delete;
    CacheRoot &operator=(const CacheRoot &) = delete;

    fs::path root;
    std::unique_ptr<skl::amc::InstantiationCache> cache;

    ~CacheRoot() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

CacheRoot make_store_cache(const char *name) {
    CacheRoot state;
    state.root = make_root(name);
    fs::remove_all(state.root);
    fs::create_directories(state.root);
    state.cache = std::make_unique<skl::amc::InstantiationCache>(state.root.string());
    return state;
}

void store_entries(skl::amc::InstantiationCache &cache, size_t count, const char *tag) {
    std::string error;
    for (size_t i = 0; i < count; ++i) {
        const std::vector<std::pair<std::string, std::string>> artifacts = {
            {    "module.abix", std::string(tag) + "-" + std::to_string(i)},
            {"module.lowering",            "lowering-" + std::to_string(i)},
        };
        if (!cache.store(make_inputs(i), artifacts, error)) throw std::runtime_error("cache store: " + error);
    }
}

template<class F>
void measure_counts(const char *name, const std::size_t *counts, std::size_t n, F &&measure_one) {
    for (std::size_t index = 0; index < n; ++index) {
        const std::size_t count = counts[index];
        bench::measure(
            std::string(name) + "/" + std::to_string(count), [&] { bench::keep(measure_one(count)); }, kQuick);
    }
}

}   // namespace

Bench store_cold{"cache/store_cold", [] {
                     measure_counts("store_cold", kReadCounts, 2, [](std::size_t count) {
                         auto state = make_store_cache("amc-cache-store");
                         state.cache->clear();
                         store_entries(*state.cache, count, "artifact");
                         return state.cache->entries();
                     });
                 }};

Bench lookup_hit{"cache/lookup_hit", [] {
                     measure_counts("lookup_hit", kReadCounts, 2, [](std::size_t count) {
                         auto state = make_store_cache("amc-cache-read");
                         store_entries(*state.cache, count, "artifact");
                         size_t hits = 0;
                         for (size_t i = 0; i < count; ++i)
                             hits += state.cache->lookup(make_inputs(i)).status == skl::amc::CacheStatus::HIT;
                         return hits;
                     });
                 }};

Bench lookup_hit_shallow{
    "cache/lookup_hit_shallow", [] {
        measure_counts("lookup_hit_shallow", kReadCounts, 2, [](std::size_t count) {
            auto state = make_store_cache("amc-cache-read");
            store_entries(*state.cache, count, "artifact");
            size_t hits = 0;
            for (size_t i = 0; i < count; ++i)
                hits += state.cache->lookup(make_inputs(i), skl::amc::LookupOptions{false, false}).status
                     == skl::amc::CacheStatus::HIT;
            return hits;
        });
    }};

Bench lookup_hit_with_deps{
    "cache/lookup_hit_with_deps", [] {
        measure_counts("lookup_hit_with_deps", kReadCounts, 2, [](std::size_t count) {
            auto state = make_store_cache("amc-cache-deps");
            fs::create_directories(state.root / "deps");
            std::vector<skl::amc::CacheDependency> dependencies;
            for (int i = 0; i < kDependencyFiles; ++i) {
                std::string body = "// dependency " + std::to_string(i) + "\n";
                body.append(32 * 1'024, 'x');
                const fs::path path = state.root / "deps" / ("dep" + std::to_string(i) + ".hpp");
                write_text(path, body);
                dependencies.push_back(
                    {path.string(), skl::amc::digest_text(body, skl::amc::digest_domain_dependency)});
            }
            std::string error;
            for (size_t i = 0; i < count; ++i) {
                const std::vector<std::pair<std::string, std::string>> artifacts = {
                    {"module.abix", "artifact-deps-" + std::to_string(i)},
                };
                if (!state.cache->store(make_inputs(i), artifacts, dependencies, error))
                    throw std::runtime_error("cache store: " + error);
            }
            size_t hits = 0;
            for (size_t i = 0; i < count; ++i)
                hits += state.cache->lookup(make_inputs(i), skl::amc::LookupOptions{false, false}).status
                     == skl::amc::CacheStatus::HIT;
            return hits;
        });
    }};

Bench lookup_hit_large{"cache/lookup_hit_large", [] {
                           const std::size_t counts[] = {4};
                           measure_counts("lookup_hit_large", counts, 1, [](std::size_t count) {
                               auto state = make_store_cache("amc-cache-large");
                               const std::string payload(1 << 20, 'x');
                               std::string error;
                               for (size_t i = 0; i < count; ++i) {
                                   const std::vector<std::pair<std::string, std::string>> artifacts = {
                                       {"module.abix", payload},
                                   };
                                   if (!state.cache->store(make_inputs(i), artifacts, error))
                                       throw std::runtime_error("cache store: " + error);
                               }
                               size_t hits = 0;
                               for (size_t i = 0; i < count; ++i)
                                   hits += state.cache->lookup(make_inputs(i)).status == skl::amc::CacheStatus::HIT;
                               return hits;
                           });
                       }};

Bench lookup_miss{"cache/lookup_miss", [] {
                      measure_counts("lookup_miss", kReadCounts, 2, [](std::size_t count) {
                          auto state = make_store_cache("amc-cache-read");
                          store_entries(*state.cache, count, "artifact");
                          size_t misses = 0;
                          for (size_t i = 0; i < count; ++i)
                              misses += state.cache->lookup(make_inputs(i, "source-v2")).status
                                     == skl::amc::CacheStatus::MISS;
                          return misses;
                      });
                  }};

Bench lookup_miss_diagnose{
    "cache/lookup_miss_diagnose", [] {
        const std::size_t counts[] = {100};
        measure_counts("lookup_miss_diagnose", counts, 1, [](std::size_t count) {
            auto state = make_store_cache("amc-cache-read");
            store_entries(*state.cache, count, "artifact");
            size_t misses = 0;
            for (size_t i = 0; i < count; ++i)
                misses += state.cache->lookup(make_inputs(i, "source-v2"), skl::amc::LookupOptions{true}).status
                       == skl::amc::CacheStatus::MISS;
            return misses;
        });
    }};

Bench dependency_changed{
    "cache/dependency_changed", [] {
        measure_counts("dependency_changed", kReadCounts, 2, [](std::size_t count) {
            auto state = make_store_cache("amc-cache-read");
            store_entries(*state.cache, count, "artifact");
            const fs::path dependency_file = state.root / "dependency.txt";
            write_text(dependency_file, "dependency-v1");
            const auto inputs = make_inputs(count + 1);
            const std::vector<skl::amc::CacheDependency> dependencies = {
                {dependency_file.string(), skl::amc::digest_text("dependency-v1", skl::amc::digest_domain_dependency)},
            };
            std::string error;
            if (!state.cache->store(inputs,
                    {
                        {"module.abix", "dependency-artifact"}
            },
                    dependencies, error))
                throw std::runtime_error("dependency store: " + error);
            // A changed file on every lookup.
            write_text(dependency_file, "dependency-v2");
            return state.cache->lookup(inputs).status;
        });
    }};

Bench lookup_concurrent{"cache/lookup_concurrent", [] {
                            constexpr size_t kThreads = 4;
                            measure_counts("lookup_concurrent", kReadCounts, 2, [](std::size_t count) {
                                auto state = make_store_cache("amc-cache-read");
                                store_entries(*state.cache, count, "artifact");
                                std::vector<std::thread> readers;
                                readers.reserve(kThreads);
                                for (size_t thread = 0; thread < kThreads; ++thread) {
                                    readers.emplace_back([&, thread] {
                                        for (size_t i = thread; i < count; i += kThreads)
                                            bench::keep(state.cache->lookup(make_inputs(i)).status);
                                    });
                                }
                                for (auto &reader : readers)
                                    reader.join();
                                return count;
                            });
                        }};

Bench verify_all{"cache/verify_all", [] {
                     measure_counts("verify_all", kReadCounts, 2, [](std::size_t count) {
                         auto state = make_store_cache("amc-cache-read");
                         store_entries(*state.cache, count, "artifact");
                         std::vector<std::string> failures;
                         return state.cache->verify_all(failures);
                     });
                 }};

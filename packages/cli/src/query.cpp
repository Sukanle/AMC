module;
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

#include <filesystem>
#include <string>

#include <format>
#include <print>

#include <stdint.h>
#include <vector>
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include <string_view>

module skl.amc.cli:query;
import skl.amc.cli;
import :private_commandline;
import skl.amc.query;
import skl.amc.artifact;
import skl.amc.core;

namespace fs = std::filesystem;
using skl::amc::util::fail;
using skl::amc::util::read_error_category;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

std::string query_input;
std::string query_type;
std::string query_function;
std::string query_compatible;
std::string query_format = "text";
bool query_layout;

std::string artifact_input;

void apply(const cmd::ParsedArgs &args) {
    query_input = positional(args, 0);
    query_type = value(args, "type");
    query_function = value(args, "function");
    query_compatible = value(args, "compatible");
    query_format = value(args, "format", "text");
    query_layout = flag(args, "layout");
    artifact_input = positional(args, 0);
}

}   // namespace

int cmd_query(const cmd::ParsedArgs &args) {
    apply(args);
    const int modes =
        (query_type.empty() ? 0 : 1) + (query_function.empty() ? 0 : 1) + (query_compatible.empty() ? 0 : 1);
    if (modes != 1) return usage_error("query requires exactly one of --type, --function or --compatible");
    if (query_format != "text" && query_format != "json") return usage_error("query --format must be text or json");
    const bool json = query_format == "json";

    amc::ABIModule module;
    std::string error;
    if (!amc::load_module_source(query_input, module, error))
        return fail(read_error_category(error), "read_abix", error, query_input);

    if (!query_type.empty()) {
        const auto indices = amc::query_type_indices(module, query_type);
        std::print("{}", json ? amc::query_types_json(module, indices, query_layout, query_type)
                              : amc::query_types_text(module, indices, query_layout));
        return indices.empty() ? 1 : 0;
    }
    if (!query_function.empty()) {
        const auto indices = amc::query_function_indices(module, query_function);
        std::print("{}", json ? amc::query_functions_json(module, indices, query_function)
                              : amc::query_functions_text(module, indices));
        return indices.empty() ? 1 : 0;
    }

    amc::ABIModule target;
    if (!amc::load_module_source(query_compatible, target, error))
        return fail(read_error_category(error), "read_abix", error, query_compatible);
    amc::ir::CompatibilityResult result;
    if (!amc::query::compare(module, target, result, error)) return fail(amc::ErrorCategory::INTERNAL, "verify", error);
    std::print("{}", json ? amc::compatibility_query_json(module, target, result)
                          : amc::compatibility_query_text(module, target, result));
    return result.consistent ? 0 : 1;
}

int cmd_inspect(const cmd::ParsedArgs &args, bool validate) {
    apply(args);
    amc::ABIModule module;
    std::string error;
    if (!amc::load_module_source(artifact_input, module, error))
        return fail(read_error_category(error), "read_abix", error, artifact_input);
    if (!validate) {
        std::print("package={} types={} fields={} functions={}\n", module.package_name, module.types.size(),
            module.fields.size(), module.functions.size());
        return 0;
    }

    // Stored call-ABI digests are derived data. Validate them against the
    // current classifier so a stale/tampered section cannot silently pass.
    amc::ir::CallAbiTarget target;
    if (amc::ir::call_abi_target_for_module(module, target)) {
        amc::ABIModule expected = module;
        amc::ir::recompute_call_abi(expected);
        for (const auto &record : module.call_abi) {
            if (record.reserved != amc::ir::call_abi_record_version)
                return fail(
                    amc::ErrorCategory::VALIDATION, "validate", "unsupported call-ABI record version", artifact_input);
            const auto *wanted = amc::ir::find_call_abi(expected, record.function_identity);
            if (wanted == nullptr
                || wanted->target != record.target
                || wanted->call_abi.lo != record.call_abi.lo
                || wanted->call_abi.hi != record.call_abi.hi)
                return fail(amc::ErrorCategory::VALIDATION, "validate", "call-ABI record does not match the artifact",
                    artifact_input);
        }
    }
    return 0;
}

cmd::App make_query_app() {
    cmd::App app("query");
    app.description("Query types, functions or compatibility")
        .arg(cmd::Arg("file").help("artifact to read").required())
        .option(cmd::Option("type").takes_value().value_name("name").help("Match a type name"))
        .option(cmd::Option("function").takes_value().value_name("name").help("Match a function name"))
        .option(
            cmd::Option("compatible").takes_value().value_name("other.abix").help("Compare against another artifact"))
        .option(cmd::Option("format").values({"text", "json"}).help("Output format"))
        .option(cmd::Option("layout").help("Include layout details"))
        .action(cmd_query);
    return app;
}
cmd::App make_inspect_app(bool validate) {
    cmd::App app(validate ? "validate" : "inspect");
    app.description(validate ? "Validate a .abix artifact" : "Summarize a .abix artifact")
        .arg(cmd::Arg("file").help("artifact to read").required())
        .action([validate](const cmd::ParsedArgs &args) { return cmd_inspect(args, validate); });
    return app;
}
}   // namespace skl::amc::cli

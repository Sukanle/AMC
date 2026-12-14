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

#include <utility>
#include "SKL/AMC/Private/Support/File.h"

#include <filesystem>
#include <string>
#include <vector>

#include <format>
#include <print>

#include <stdint.h>
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include <string_view>

module skl.amc.cli:adapter;
import skl.amc.cli;
import :private_commandline;
import skl.amc.pass;
import skl.amc.artifact;
import skl.amc.core;

namespace fs = std::filesystem;
using skl::amc::util::fail;
using skl::amc::util::g_error_format;
using skl::amc::util::read_error_category;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

std::string adapter_source;
std::string adapter_target;
std::string adapter_output;

bool adapter_typed;
bool adapter_shim;
std::string adapter_typed_namespace;

void apply(const cmd::ParsedArgs &args) {
    adapter_source = positional(args, 0);
    adapter_target = positional(args, 1);
    adapter_output = value(args, "output");
    adapter_typed = flag(args, "typed");
    adapter_shim = flag(args, "shim");
    adapter_typed_namespace = value(args, "typed-namespace");
}

}   // namespace

int cmd_adapter(const cmd::ParsedArgs &args) {
    apply(args);
    const fs::path source_path = adapter_source;
    const fs::path target_path = adapter_target;
    const fs::path output = adapter_output;
    amc::AdapterOptions options;
    options.typed = adapter_typed || !adapter_typed_namespace.empty();
    options.shim = adapter_shim;
    options.typed_namespace = adapter_typed_namespace;
    {
        amc::ABIModule source, target, report;
        std::string error;
        if (!amc::load_module_source(source_path.string(), source, error))
            return fail(read_error_category(error), "read_abix", error, source_path.string());
        if (!amc::load_module_source(target_path.string(), target, error))
            return fail(read_error_category(error), "read_abix", error, target_path.string());
        amc::pass::Context context;
        context.strict = false;
        amc::diagnostics::DiagnosticList diagnostics;
        if (!amc::pass::build_compatibility_report(source, target, report, context, diagnostics)) {
            const std::string message = diagnostics.empty() ? error : diagnostics.front().message;
            return fail(amc::ErrorCategory::COMPATIBILITY, "build_compatibility", message);
        }
        const std::string text = amc::generate_adapter(source, target, report, options, error);
        if (!error.empty()) return fail(amc::ErrorCategory::COMPATIBILITY, "adapter", error, source_path.string());
        if (output.empty()) {
            std::print("{}", text);
            return 0;
        }
        if (!output.parent_path().empty()) {
            if (auto err = amc::support::make_directories(output.parent_path().string()))
                return fail(amc::ErrorCategory::IO, "adapter", "cannot create output directory", output.string(),
                    amc::support::error_message(std::move(err)));
        }
        if (auto err = amc::support::write_text_file(output.string(), text))
            return fail(amc::ErrorCategory::IO, "adapter", "cannot write output", output.string(),
                amc::support::error_message(std::move(err)));
        return 0;
    }
}

cmd::App make_adapter_app() {
    cmd::App app("adapter");
    app.description("Generate an adapter between two artifacts")
        .arg(cmd::Arg("source").help("contract artifact").required())
        .arg(cmd::Arg("target").help("implementation artifact").required())
        .option(cmd::Option('o')
                .long_opt("output")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Write output to a file"))
        .option(cmd::Option("typed").help("Emit typed adapters"))
        .option(cmd::Option("shim").help("Emit a shim"))
        .option(cmd::Option("typed-namespace").takes_value().value_name("name").help("Typed adapter namespace"))
        .action(cmd_adapter);
    return app;
}
}   // namespace skl::amc::cli

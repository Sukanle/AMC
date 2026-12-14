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

#include <llvm/Support/FileSystem.h>
#include <llvm/Support/raw_ostream.h>

#include <filesystem>
#include <string>

#include <format>

#include <stdint.h>
#include <vector>
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include <string_view>

module skl.amc.cli:context;
import skl.amc.cli;
import :private_commandline;
import skl.amc.compilation;
import skl.amc.query;
import skl.amc.artifact;
import skl.amc.core;

namespace fs = std::filesystem;
using skl::amc::util::fail;
using skl::amc::util::read_error_category;
using skl::amc::util::usage_error;

namespace skl::amc::cli {
namespace {

int cmd_context(const std::string &input, const std::string &format, const std::string &output, bool no_names) {
    if (format != "llm" && format != "json") return usage_error("context --format must be llm or json");

    amc::ABIModule module;
    std::string error;
    if (!amc::load_module_source(input, module, error))
        return fail(read_error_category(error), "read_abix", error, input);

    const bool include_names = !no_names;
    std::string document;
    if (format == "json") {
        const std::string base = amc::context_to_json(module, include_names);
        amc::Json root;
        std::string parse_error;
        if (!amc::parse_json(base, root, parse_error))
            return fail(amc::ErrorCategory::INTERNAL, "context", "cannot parse the JSON context", input, parse_error);
        root.set("wasm", amc::compilation::wasm_context_json(module, include_names));
        document = root.dump() + "\n";
    } else {
        document = amc::context_to_llm(module, include_names);
        document += amc::compilation::wasm_context_llm(module, include_names);
    }
    if (output.empty()) {
        llvm::outs() << document;
        llvm::outs().flush();
        return 0;
    }
    std::error_code ec;
    llvm::raw_fd_ostream file(output, ec, llvm::sys::fs::OF_Text);
    if (ec) return fail(amc::ErrorCategory::IO, "context", "cannot write output", output, ec.message());
    file << document;
    file.close();
    if (file.has_error())
        return fail(amc::ErrorCategory::IO, "context", "cannot write output", output, file.error().message());
    return 0;
}

}   // namespace

cmd::App make_context_app() {
    cmd::App app("context");
    app.description("Emit LLM/JSON context for an artifact")
        .arg(cmd::Arg("file").help("artifact to read").required())
        .option(cmd::Option("format").values({"llm", "json"}).help("Output format"))
        .option(cmd::Option('o')
                .long_opt("output")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Write output to a file"))
        .option(cmd::Option("no-names").help("Omit names from the context"))
        .action([](const cmd::ParsedArgs &args) {
            return cmd_context(
                positional(args, 0), value(args, "format", "llm"), value(args, "output"), flag(args, "no-names"));
        });
    return app;
}

}   // namespace skl::amc::cli

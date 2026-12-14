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

#include "SKL/AMC/Private/Support/File.h"

#include <format>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

import skl.amc.dump;
import skl.amc.core;
import dump.skills;
import mcpplibs.cmdline;
import mcpplibs.cmdline.agent_skills;

namespace cmd = mcpplibs::cmdline;
using skl::amc::util::fail;
using skl::amc::util::read_error_category;

namespace {

// `--error-format` decides the envelope of everything this program writes to
// stderr, so it is read from the words before the parser runs.
bool scan_error_format(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view word{argv[i]};
        if (word == "--error-format" && i + 1 < argc)
            return skl::amc::parse_error_format(argv[++i], skl::amc::util::g_error_format);
        if (word.rfind("--error-format=", 0) == 0)
            return skl::amc::parse_error_format(
                word.substr(std::string_view("--error-format=").size()), skl::amc::util::g_error_format);
    }
    return true;
}

int dump_one(const std::string &path, const std::string &json_output) {
    skl::amc::ABIModule module;
    std::string error;
    if (!skl::amc::read_abix(path, module, error)) return fail(read_error_category(error), "read_abix", error, path);
    std::string text;
    if (json_output.empty()) {
        skl::amc::dump::write_text(module, text);
        std::print("{}", text);
        return 0;
    }
    skl::amc::dump::write_json(module, text);
    if (auto err = skl::amc::support::write_text_file(json_output, text))
        return fail(skl::amc::ErrorCategory::IO, "amc-dump", "cannot write JSON output", json_output,
            skl::amc::support::error_message(std::move(err)));
    return 0;
}

int dump_diff(const std::string &source_path, const std::string &target_path, const std::string &json_output) {
    skl::amc::ABIModule source, target, report;
    std::string error;
    if (!skl::amc::read_abix(source_path, source, error))
        return fail(read_error_category(error), "read_abix", error, source_path);
    if (!skl::amc::read_abix(target_path, target, error))
        return fail(read_error_category(error), "read_abix", error, target_path);
    if (!skl::amc::ir::build_type_mapping(source, target, report, error))
        return fail(skl::amc::ErrorCategory::COMPATIBILITY, "build_compatibility", error);
    std::string text;
    if (json_output.empty()) {
        skl::amc::dump::write_diff_text(source, target, report, text);
        std::print("{}", text);
        return 0;
    }
    skl::amc::dump::write_diff_json(source, target, report, text);
    if (auto err = skl::amc::support::write_text_file(json_output, text))
        return fail(skl::amc::ErrorCategory::IO, "amc-dump", "cannot write JSON output", json_output,
            skl::amc::support::error_message(std::move(err)));
    return 0;
}

}   // namespace

int main(int argc, char **argv) {
    if (!scan_error_format(argc, argv))
        return fail(skl::amc::ErrorCategory::USAGE, "options", "--error-format must be text or json");

    cmd::App app("amc-dump");
    app.version(SKL_AMC_VERSION_STRING).description("Print or compare ABIX artifacts");
    app.help_options({.layout = cmd::HelpLayout::compact});
    app.option(cmd::Option("error-format").values({"text", "json"}).global().help("Structured error envelope"));
    // Optional: `diff` is a subcommand, and a required root argument would also
    // be demanded when that subcommand matched. The root prints its help when
    // no file was named.
    app.arg(cmd::Arg("file").help("artifact to print"));
    app.option(cmd::Option("json")
            .takes_value()
            .value_hint(cmd::ValueHint::file)
            .help("Write the same information as JSON to a file"));
    app.action([&app](const cmd::ParsedArgs &args) {
        const std::string file = args.positional(0);
        if (file.empty()) {
            std::print("{}", app.help_text("amc-dump"));
            return 2;
        }
        return dump_one(file, args.value("json").value_or(""));
    });

    cmd::App diff("diff");
    diff.description("Compare two artifacts and print what changed")
        .arg(cmd::Arg("source").help("contract artifact").required())
        .arg(cmd::Arg("target").help("implementation artifact").required())
        .option(cmd::Option("json")
                .takes_value()
                .value_hint(cmd::ValueHint::file)
                .help("Write the report as JSON to a file"))
        .action([](const cmd::ParsedArgs &args) {
            return dump_diff(args.positional(0), args.positional(1), args.value("json").value_or(""));
        });
    app.subcommand(std::move(diff));

    app.completion();
    mcpplibs::cmdline::agent_skills::install_default(app, dump::skills::sheets);
    return app.run(argc, argv);
}

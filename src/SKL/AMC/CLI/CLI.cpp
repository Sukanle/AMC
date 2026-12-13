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
import skl.amc.cli;

import skl.amc.compilation;

import skl.amc.artifact;
import skl.amc.core;

import skl.mics;

#include <filesystem>
#include <cstdint>
#include "SKL/AMC/Macros.h"

#include "SKL/AMC/Private/CLI/CommandLine.h"
#include "SKL/AMC/Private/Support/CommandLine.h"

#include <llvm/Support/raw_ostream.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <format>
#include <print>


namespace skl::amc::cli {

namespace {

llvm::cl::opt<bool> list_languages(
    "list-languages", llvm::cl::desc("List the installed language providers"), llvm::cl::cat(support::cli_category()));
llvm::cl::opt<std::string> describe_language("describe-language",
    llvm::cl::desc("Describe one installed language provider"), llvm::cl::value_desc("language"),
    llvm::cl::cat(support::cli_category()));
llvm::cl::opt<std::string> error_format_option("error-format", llvm::cl::desc("Structured error envelope"),
    llvm::cl::value_desc("text|json"), llvm::cl::init("text"), llvm::cl::cat(support::cli_category()),
    llvm::cl::sub(llvm::cl::SubCommand::getAll()), support::error_format_callback());

// Agent-facing documentation lives inside the binary (see docs/skills/), so an
// agent that only has `amc` can learn the tool without a source checkout.
llvm::cl::opt<bool> agent_skill_doc("agent-skill-doc", llvm::cl::desc("Print the agent skill sheet for this command"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(llvm::cl::SubCommand::getAll()));
llvm::cl::opt<bool> list_skills("list-skills", llvm::cl::desc("List the embedded agent skill sheets"),
    llvm::cl::cat(support::cli_category()), llvm::cl::sub(llvm::cl::SubCommand::getAll()));
llvm::cl::opt<std::string> skill_sheet("skill", llvm::cl::desc("Print a named agent skill sheet"),
    llvm::cl::value_desc("name"), llvm::cl::cat(support::cli_category()),
    llvm::cl::sub(llvm::cl::SubCommand::getAll()));

// `build_command` lives in the amc-compilation static library; registering it
// here keeps the object file linked now that the dispatcher has no switch.
const bool build_command_registered = amc::support::register_command_handler(amc::support::Command::BUILD,
    [](const fs::path &executable_dir) { return amc::compilation::build_command(executable_dir / "amc-cpp"); });

std::string trim(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
        text.pop_back();
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    text.erase(0, first);
    return text;
}

}   // namespace

bool parse_command_line(int argc, char **argv, std::string &error) {
    llvm::cl::HideUnrelatedOptions(support::cli_category());
    llvm::cl::SetVersionPrinter([](llvm::raw_ostream &out) { out << "amc " SKL_AMC_VERSION_STRING "\n"; });

    llvm::raw_string_ostream stream(error);
    const bool ok = llvm::cl::ParseCommandLineOptions(argc, argv, "AMC interface compiler", &stream);
    stream.flush();
    return ok;
}

Command selected_command() {
    for (llvm::cl::SubCommand *subcommand : llvm::cl::getRegisteredSubcommands()) {
        if (!*subcommand) continue;
        const llvm::StringRef name = subcommand->getName();
        const Command command =
            amc::reflect::enum_value<Command>(std::string_view(name.data(), name.size()), Command::NONE);
        if (command != Command::NONE) return command;
    }
    return Command::NONE;
}

// `--agent-skill-doc` and `--list-skills` must answer even when the command's
// positional arguments are missing (`amc query --agent-skill-doc`), so they are
// handled before LLVM's parser enforces arity. `--help` keeps precedence.
std::optional<int> answer_skill_request(int argc, char **argv) {
    bool wants_doc = false;
    bool wants_list = false;
    bool wants_help = false;
    std::string topic;
    std::string named;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        if (arg == "--agent-skill-doc") {
            wants_doc = true;
        } else if (arg == "--list-skills") {
            wants_list = true;
        } else if (arg.rfind("--skill=", 0) == 0) {
            named.assign(arg.substr(8));
        } else if (arg == "--skill" && i + 1 < argc) {
            named.assign(argv[++i]);
        } else if (arg == "--help" || arg == "-h" || arg == "--help-hidden") {
            wants_help = true;
        } else if (topic.empty() && !arg.empty() && arg.front() != '-') {
            if (amc::reflect::enum_value<Command>(arg, Command::NONE) != Command::NONE) topic.assign(arg);
        }
    }
    if (wants_help) return std::nullopt;
    if (!named.empty()) topic = named;
    if (!wants_doc && !wants_list && named.empty()) return std::nullopt;

    if (wants_list) {
        for (const amc::skills::Doc &doc : amc::skills::kDocs)
            std::print("{}\n", doc.name);
        return 0;
    }

    const std::string_view sheet = amc::skills::find(topic);
    if (sheet.empty()) {
        std::string available;
        for (const amc::skills::Doc &doc : amc::skills::kDocs) {
            if (!available.empty()) available += ", ";
            available += doc.name;
        }
        const std::string named = topic.empty() ? std::string{"overview"} : topic;
        return usage_error("no skill sheet for `" + named + "`; available: " + available);
    }
    std::print("{}", sheet);
    if (sheet.back() != '\n') std::print("\n");
    return 0;
}

int run(int argc, char **argv, const fs::path &executable_dir) {
    if (const std::optional<int> skill = answer_skill_request(argc, argv)) return *skill;
    std::string parse_error;
    const bool parsed = parse_command_line(argc, argv, parse_error);
    if (g_error_format_invalid) return usage_error("--error-format must be text or json");
    if (!parsed) {
        const std::string message = trim(parse_error);
        // Some LLVM value errors are printed directly to stderr and leave the
        // provided stream empty; do not print an empty second envelope.
        if (message.empty()) return 2;
        return usage_error(message);
    }
    const Command command = selected_command();

    if (list_languages) {
        amc::compilation::ProviderManifest manifest;
        std::string manifest_error;
        if (!amc::compilation::load_provider_manifest(executable_dir, manifest, manifest_error))
            return fail(amc::ErrorCategory::CONFIG, "provider_manifest", manifest_error);
        for (const auto &entry : manifest.providers)
            std::print("{}\n", entry.language);
        return 0;
    }
    if (!describe_language.empty()) {
        amc::compilation::ProviderManifest manifest;
        std::string manifest_error;
        if (!amc::compilation::load_provider_manifest(executable_dir, manifest, manifest_error))
            return fail(amc::ErrorCategory::CONFIG, "provider_manifest", manifest_error);
        if (const auto *entry = amc::compilation::find_provider_manifest(manifest, describe_language)) {
            std::print("{}\n", amc::compilation::describe_provider(*entry));
            return 0;
        }
        std::string supported;
        for (const auto &entry : manifest.providers) {
            if (!supported.empty()) supported += ", ";
            supported += entry.language;
        }
        return usage_error("--describe-language expects one of: " + supported);
    }

    if (const CommandHandler handler = command_handler(command)) return handler(executable_dir);

    // No command selected: let LLVM render the subcommand/option overview.
    llvm::cl::PrintHelpMessage(false, true);
    return 2;
}

}   // namespace skl::amc::cli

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
// ABIX MCP server (AI-P2).
//
// Speaks the Model Context Protocol over stdio (newline-delimited JSON-RPC
// 2.0) and exposes ABIX Metadata queries as MCP tools. The tools are thin
// wrappers over the shared query engine, so the CLI, the MCP server and any
// future consumer answer from exactly one implementation.
//
// With more than one artifact the server becomes a small ABI knowledge base:
// `abix.list_modules` and `abix.search_type` span every indexed module, and
// `abix.find_compatible` can decide compatibility across the whole index.

#include <iostream>
#include <print>
#include <string>
#include <utility>
#include <vector>

#include "SKL/AMC/Macros.h"

import skl.amc.artifact;
import skl.amc.core;
import mcp.skills;
import mcpplibs.cmdline;
import mcpplibs.cmdline.agent_skills;

// `MCP.h` names types the imports above bring in, so it follows them.
#include "SKL/AMC/Tool/MCP.h"

namespace cmd = mcpplibs::cmdline;

namespace {

bool load_index(const std::vector<std::string> &paths, std::string &error) {
    for (const auto &path : paths) {
        skl::amc::mcp::IndexedModule entry;
        entry.path = path;
        if (!skl::amc::load_module_source(path, entry.module, error)) {
            error = "cannot read module '" + path + "': " + error;
            return false;
        }
        skl::amc::mcp::g_index.push_back(std::move(entry));
    }
    return true;
}

int run_server(const cmd::ParsedArgs &args) {
    if (args.is_flag_set("list-tools")) {
        std::print("{}\n", skl::amc::mcp::tools_catalogue().dump_pretty());
        return 0;
    }

    std::vector<std::string> paths;
    for (std::size_t index = 0; index < args.positional_count(); ++index)
        paths.push_back(args.positional(index));
    if (const auto indexed = args.option("index"))
        for (const auto &path : indexed->get().values)
            paths.push_back(path);
    const std::string explicit_default = args.value("abix").value_or("");
    if (!explicit_default.empty()) paths.push_back(explicit_default);

    std::string load_error;
    if (!load_index(paths, load_error)) {
        std::print(stderr, "amc-mcp: {}\n", load_error);
        return 1;
    }
    skl::amc::mcp::g_default_module =
        !explicit_default.empty() ? explicit_default : (paths.empty() ? std::string() : paths.front());

    std::ios::sync_with_stdio(false);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        skl::amc::Json request;
        std::string error;
        if (!skl::amc::parse_json(line, request, error)) {
            skl::amc::mcp::respond(skl::amc::mcp::make_error(skl::amc::Json(), -32'700, "parse error: " + error));
            continue;
        }
        skl::amc::mcp::handle_request(request);
    }
    return 0;
}

}   // namespace

int main(int argc, char **argv) {
    cmd::App app("amc-mcp");
    app.version(SKL_AMC_VERSION_STRING).description("Serve ABIX artifacts as an MCP knowledge base over stdio");
    app.help_options({.layout = cmd::HelpLayout::compact});
    app.arg(cmd::Arg("artifact").repeatable().help("artifact or binary to index"));
    app.option(cmd::Option("index").takes_value().multiple().help("add an artifact to the knowledge base"));
    app.option(cmd::Option('m').long_opt("abix").takes_value().help("serve this module when no name is given"));
    app.option(cmd::Option("list-tools").help("print the tool catalogue and exit"));
    app.action(run_server);

    app.completion();
    mcpplibs::cmdline::agent_skills::install_default(app, mcp::skills::sheets);
    return app.run(argc, argv);
}

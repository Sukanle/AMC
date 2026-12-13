#include <print>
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
// wrappers over the shared `AMC/src/Core/Query.cpp` engine, so the CLI, the MCP
// server and any future consumer answer from exactly one implementation.
//
// Usage:
//   amc-mcp [<file.abix|libfoo.so>...]  index one or more artifacts
//   amc-mcp --index <path>              add an artifact to the knowledge base
//   amc-mcp --abix <file.abix>          serve one module by default
//   amc-mcp --list-tools                print the tool catalogue and exit
//
// With more than one artifact the server becomes a small ABI knowledge base:
// `abix.list_modules` and `abix.search_type` span every indexed module, and
// `abix.find_compatible` can decide compatibility across the whole index.
import skl.amc.artifact;
import skl.amc.core;

#include <string>
#include <vector>
#include <utility>
#include "SKL/AMC/Tool/MCP.h"

void print_usage() {
    std::print(stderr,
        "usage: amc-mcp [<file.abix|libfoo.so>...] [--index <path>] "
        "[--abix <file.abix>] [--list-tools]\n");
}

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

int main(int argc, char **argv) {
    std::vector<std::string> paths;
    std::string explicit_default;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if ((argument == "--abix" || argument == "-m") && i + 1 < argc) {
            explicit_default = argv[++i];
            paths.push_back(explicit_default);
        } else if (argument == "--index" && i + 1 < argc) {
            paths.push_back(argv[++i]);
        } else if (argument == "--list-tools") {
            std::print("{}\n", skl::amc::mcp::tools_catalogue().dump_pretty());
            return 0;
        } else if (argument == "--help" || argument == "-h") {
            print_usage();
            return 0;
        } else if (!argument.empty() && argument[0] != '-') {
            paths.push_back(argument);
        } else {
            print_usage();
            return 2;
        }
    }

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

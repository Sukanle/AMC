// The command-line plumbing of `amc`: the command tree `run()` composes and the
// accessors a command uses to read what the parse produced.
//
// `mcpplibs.cmdline` stays inside this partition. A command implementation sees
// plain strings, booleans and indices, so nothing below the CLI layer has to
// know which parser is in use.
module;
#include <cstddef>
#include <filesystem>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

export module skl.amc.cli:private_commandline;

import mcpplibs.cmdline;

export namespace skl::amc::cli {

namespace cmd = mcpplibs::cmdline;

// One builder per command. `run()` composes them into the tree, so a command's
// options are declared next to the code that reads them.
cmd::App make_context_app();
cmd::App make_diff_app(bool compatibility);
cmd::App make_adapter_app();
cmd::App make_symbol_app(bool publish);
cmd::App make_cache_app();
cmd::App make_metadata_app();
cmd::App make_query_app();
cmd::App make_inspect_app(bool validate);
cmd::App make_coverage_app();
cmd::App make_verify_app(const std::filesystem::path &provider);
cmd::App make_target_app();
cmd::App make_generate_app(const std::filesystem::path &provider, bool backend);
cmd::App make_frontend_app(const std::filesystem::path &provider);
cmd::App make_adapter_app();
cmd::App make_symbol_app(bool publish);
cmd::App make_cache_app();
cmd::App make_metadata_app();
cmd::App make_query_app();
cmd::App make_inspect_app(bool validate);
cmd::App make_coverage_app();
cmd::App make_verify_app(const std::filesystem::path &provider);
cmd::App make_target_app();
cmd::App make_generate_app(const std::filesystem::path &provider, bool backend);
cmd::App make_frontend_app(const std::filesystem::path &provider);

// What a command reads instead of `argv`.
inline std::string value(const cmd::ParsedArgs &args, std::string_view name, std::string_view fallback = {}) {
    const auto text = args.value(name);
    return text ? *text : std::string(fallback);
}

inline bool flag(const cmd::ParsedArgs &args, std::string_view name) { return args.is_flag_set(name); }

inline std::vector<std::string> values(const cmd::ParsedArgs &args, std::string_view name) {
    const auto option = args.option(name);
    return option ? option->get().values : std::vector<std::string>{};
}

inline std::string positional(const cmd::ParsedArgs &args, std::size_t index) { return args.positional(index); }

}   // namespace skl::amc::cli

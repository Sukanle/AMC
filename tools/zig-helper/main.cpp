// amc-zig-helper — stable semantic/layout probe for Zig.
//
// The helper is intentionally small: it generates a temporary Zig probe that
// imports the requested source module, asks `@typeInfo` / `@sizeOf` /
// `@offsetOf` for the selected symbols, compiles and runs that probe with the
// host zigc, and writes an `amc.zig.semantic/1` document.
//
// It is the Zig counterpart of tools/rustc-helper: the source parser remains
// the default discovery path; this helper supplies the compiler facts when it
// is available. Production builds never need zigc unless this helper is
// explicitly invoked.

#include <llvm/ADT/SmallString.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/raw_ostream.h>

#include <fmt/format.h>

#include <cctype>
#include <cstdlib>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr const char *kSchema = "amc.zig.semantic/1";
constexpr const char *kHelperVersion = "0.1.0";
constexpr const char *kJsonPrefix = "AMC_ZIG_HELPER_JSON:";

bool is_identifier(const std::string &name) {
    if (name.empty()) return false;
    if (!(std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_')) return false;
    for (const char c : name)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

std::vector<std::string> split_csv(const std::string &text) {
    std::vector<std::string> out;
    size_t begin = 0;
    while (begin <= text.size()) {
        const size_t comma = text.find(',', begin);
        const size_t end = comma == std::string::npos ? text.size() : comma;
        std::string item = text.substr(begin, end - begin);
        while (!item.empty() && std::isspace(static_cast<unsigned char>(item.front())))
            item.erase(item.begin());
        while (!item.empty() && std::isspace(static_cast<unsigned char>(item.back())))
            item.pop_back();
        if (!item.empty()) out.push_back(std::move(item));
        if (comma == std::string::npos) break;
        begin = comma + 1;
    }
    return out;
}

std::string zig_string_escape(const std::string &value) {
    std::string out;
    for (const char c : value) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out;
}

std::string json_escape(const std::string &value) {
    std::string out;
    for (const char c : value) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:   out += c; break;
        }
    }
    return out;
}

struct Cleanup {
    std::vector<std::string> paths;
    ~Cleanup() {
        for (const auto &path : paths)
            if (!path.empty()) llvm::sys::fs::remove(path);
    }
    void add(std::string path) { paths.push_back(std::move(path)); }
};

bool write_text(const std::string &path, llvm::StringRef text, std::string &error) {
    std::error_code ec;
    llvm::raw_fd_ostream file(path, ec, llvm::sys::fs::OF_Text);
    if (ec) {
        error = fmt::format("cannot write {}: {}", path, ec.message());
        return false;
    }
    file << text;
    file.close();
    if (file.has_error()) {
        error = fmt::format("cannot write {}: {}", path, file.error().message());
        return false;
    }
    return true;
}

std::string read_text(const std::string &path, std::string &error) {
    auto buffer = llvm::MemoryBuffer::getFile(path);
    if (!buffer) {
        error = fmt::format("cannot read {}: {}", path, buffer.getError().message());
        return {};
    }
    return (*buffer)->getBuffer().str();
}

int execute(const std::string &program, const std::vector<std::string> &arguments, const std::string &stderr_path,
    std::string &error) {
    std::vector<llvm::StringRef> refs;
    refs.reserve(arguments.size());
    for (const auto &argument : arguments)
        refs.push_back(argument);

    std::optional<llvm::StringRef> redirects[3];
    redirects[1] = llvm::StringRef();
    redirects[2] = llvm::StringRef(stderr_path);
    std::string execute_error;
    const int status = llvm::sys::ExecuteAndWait(program, refs, std::nullopt, redirects, 120, false, &execute_error);
    if (status != 0) {
        const std::string diagnostics = read_text(stderr_path, error);
        if (!error.empty()) return status;
        error = diagnostics.empty() ? fmt::format("`{}` failed with status {}", program, status) : diagnostics;
    }
    return status;
}

std::string make_probe(const std::string &source_name, const std::vector<std::string> &types,
    const std::vector<std::string> &functions, const std::set<std::string> &opaque_types) {
    std::string code;
    code += "const std = @import(\"std\");\n";
    code += "const target = @import(\"" + zig_string_escape(source_name) + "\");\n\n";
    code += R"ZIG(
fn emitType(comptime name: []const u8, comptime T: type, comptime sized: bool, comptime first: bool) void {
    if (!first) std.debug.print(",", .{});
    const info = @typeInfo(T);
    const tag = std.meta.activeTag(info);
    std.debug.print("{{\"name\":\"{s}\",\"kind\":\"{s}\"", .{ name, @tagName(tag) });
    if (sized) {
        std.debug.print(",\"size\":{},\"align\":{}", .{ @sizeOf(T), @alignOf(T) });
    } else {
        std.debug.print(",\"size\":0,\"align\":1", .{});
    }
    std.debug.print(",\"fields\":[", .{});
    switch (info) {
        .@"struct" => |s| {
            var first_field = true;
            inline for (s.field_names, s.field_attrs) |fname, attrs| {
                if (attrs.@"comptime") continue;
                if (!first_field) std.debug.print(",", .{});
                first_field = false;
                std.debug.print("{{\"name\":\"{s}\",\"offset\":{}}}", .{ fname, if (sized) @offsetOf(T, fname) else 0 });
            }
        },
        .@"enum" => |e| {
            inline for (e.field_names, e.field_values, 0..) |fname, value, i| {
                if (i != 0) std.debug.print(",", .{});
                std.debug.print("{{\"name\":\"{s}\",\"value\":{}}}", .{ fname, value });
            }
        },
        .@"union" => |u| {
            var first_field = true;
            inline for (u.field_names, u.field_attrs) |fname, attrs| {
                if (attrs.@"comptime") continue;
                if (!first_field) std.debug.print(",", .{});
                first_field = false;
                std.debug.print("{{\"name\":\"{s}\",\"offset\":0}}", .{fname});
            }
        },
        else => {},
    }
    std.debug.print("]}}", .{});
}

fn emitFunction(comptime name: []const u8, comptime F: type, comptime first: bool) void {
    if (!first) std.debug.print(",", .{});
    const info = @typeInfo(F).@"fn";
    std.debug.print("{{\"name\":\"{s}\",\"param_count\":{},\"return_type\":\"{s}\",\"params\":[", .{ name, info.param_types.len, @typeName(info.return_type.?) });
    inline for (info.param_types, 0..) |PT, i| {
        if (i != 0) std.debug.print(",", .{});
        std.debug.print("{{\"type\":\"{s}\"}}", .{@typeName(PT.?)});
    }
    std.debug.print("]}}", .{});
}

pub fn main() void {
    std.debug.print("AMC_ZIG_HELPER_JSON:{{\"types\":[", .{});
)ZIG";

    for (size_t i = 0; i < types.size(); ++i) {
        const bool opaque = opaque_types.count(types[i]) != 0;
        code += fmt::format("    emitType(\"{}\", target.{}, {}, {});\n", types[i], types[i], opaque ? "false" : "true",
            i == 0 ? "true" : "false");
    }
    code += "    std.debug.print(\"],\\\"functions\\\":[\", .{});\n";
    for (size_t i = 0; i < functions.size(); ++i) {
        code += fmt::format("    emitFunction(\"{}\", @TypeOf(target.{}), {});\n", functions[i], functions[i],
            i == 0 ? "true" : "false");
    }
    code += "    std.debug.print(\"]}}\\n\", .{});\n";
    code += "}\n";
    return code;
}

void usage(llvm::raw_ostream &out) {
    out << "usage: amc-zig-helper --source <file.zig> --output <file.json>\n"
           "       [--types NameA,NameB] [--functions fn_a,fn_b]\n"
           "       [--opaque-types NameC] [--target <triple>]\n"
           "       [--zig <path>] [--library <name>] [--library-path <dir>]\n";
}

}   // namespace

int main(int argc, char **argv) {
    std::string source;
    std::string output;
    std::string types_text;
    std::string functions_text;
    std::string opaque_text;
    std::string target;
    std::string zig_name = "zig";
    std::vector<std::string> libraries;
    std::vector<std::string> library_paths;

    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        const auto value = [&](const char *name) -> std::string {
            if (i + 1 >= argc) {
                fmt::print(stderr, "amc-zig-helper: {} requires a value\n", name);
                std::exit(2);
            }
            return argv[++i];
        };
        if (argument == "--source") {
            source = value("--source");
        } else if (argument == "--output") {
            output = value("--output");
        } else if (argument == "--types") {
            types_text = value("--types");
        } else if (argument == "--functions") {
            functions_text = value("--functions");
        } else if (argument == "--opaque-types") {
            opaque_text = value("--opaque-types");
        } else if (argument == "--target") {
            target = value("--target");
        } else if (argument == "--zig") {
            zig_name = value("--zig");
        } else if (argument == "--library") {
            libraries.push_back(value("--library"));
        } else if (argument == "--library-path") {
            library_paths.push_back(value("--library-path"));
        } else if (argument == "--help" || argument == "-h") {
            usage(llvm::outs());
            return 0;
        } else {
            fmt::print(stderr, "amc-zig-helper: unknown argument `{}`\n", argument);
            return 2;
        }
    }

    if (source.empty() || output.empty()) {
        usage(llvm::errs());
        return 2;
    }
    if (!target.empty() && target != "host") {
        fmt::print(stderr,
            "amc-zig-helper: cross-target layout probe is not supported; "
            "use the source parser + target facts for `{}`\n",
            target);
        return 1;
    }

    const std::vector<std::string> types = split_csv(types_text);
    const std::vector<std::string> functions = split_csv(functions_text);
    const std::vector<std::string> opaque = split_csv(opaque_text);
    if (types.empty() && functions.empty()) {
        fmt::print(stderr, "amc-zig-helper: at least one --types or --functions entry is required\n");
        return 2;
    }
    for (const auto &name : types)
        if (!is_identifier(name)) {
            fmt::print(stderr, "amc-zig-helper: invalid type name `{}`\n", name);
            return 2;
        }
    for (const auto &name : functions)
        if (!is_identifier(name)) {
            fmt::print(stderr, "amc-zig-helper: invalid function name `{}`\n", name);
            return 2;
        }
    for (const auto &name : opaque)
        if (!is_identifier(name)) {
            fmt::print(stderr, "amc-zig-helper: invalid opaque type name `{}`\n", name);
            return 2;
        }
    const std::set<std::string> opaque_types(opaque.begin(), opaque.end());

    auto zig = llvm::sys::findProgramByName(zig_name);
    if (!zig) {
        fmt::print(stderr, "amc-zig-helper: cannot find `{}`: {}\n", zig_name, zig.getError().message());
        return 1;
    }
    const std::string zig_path = *zig;

    llvm::SmallString<256> source_path(source);
    if (llvm::sys::fs::make_absolute(source_path)) {
        fmt::print(stderr, "amc-zig-helper: cannot resolve `{}`\n", source);
        return 1;
    }
    if (!llvm::sys::fs::exists(source_path)) {
        fmt::print(stderr, "amc-zig-helper: source not found: {}\n", source_path.str().str());
        return 1;
    }
    const llvm::StringRef source_dir = llvm::sys::path::parent_path(source_path);
    const llvm::StringRef source_name = llvm::sys::path::filename(source_path);

    Cleanup cleanup;
    llvm::SmallString<256> probe_path;
    {
        llvm::SmallString<256> model(source_dir);
        llvm::sys::path::append(model, ".amc-zig-probe-%%%%%%.zig");
        // Use the path-only overload: `createUniqueFile` returns a CRT fd while
        // `closeFile` expects a platform `file_t` (HANDLE on Windows). The
        // path-only form leaves the file open for `raw_fd_ostream` to truncate.
        if (const std::error_code ec = llvm::sys::fs::createUniqueFile(model, probe_path)) {
            fmt::print(stderr, "amc-zig-helper: cannot create probe: {}\n", ec.message());
            return 1;
        }
    }
    cleanup.add(probe_path.str().str());

    llvm::SmallString<256> executable_path;
    {
        if (const std::error_code ec = llvm::sys::fs::createTemporaryFile("amc-zig-probe", "exe", executable_path)) {
            fmt::print(stderr, "amc-zig-helper: cannot create executable path: {}\n", ec.message());
            return 1;
        }
        llvm::sys::fs::remove(executable_path);
    }
    cleanup.add(executable_path.str().str());

    llvm::SmallString<256> build_stderr;
    if (const std::error_code ec = llvm::sys::fs::createTemporaryFile("amc-zig-build", "log", build_stderr)) {
        fmt::print(stderr, "amc-zig-helper: cannot create build log: {}\n", ec.message());
        return 1;
    }
    cleanup.add(build_stderr.str().str());

    const std::string probe = make_probe(source_name.str(), types, functions, opaque_types);
    std::string error;
    if (!write_text(probe_path.str().str(), probe, error)) {
        fmt::print(stderr, "{}\n", error);
        return 1;
    }

    std::vector<std::string> build_args;
    build_args.push_back(zig_path);
    build_args.push_back("build-exe");
    build_args.push_back(probe_path.str().str());
    build_args.push_back("-femit-bin=" + executable_path.str().str());
    build_args.push_back("-O");
    build_args.push_back("ReleaseSafe");
    for (const auto &path : library_paths)
        build_args.push_back("-L" + path);
    for (const auto &library : libraries)
        build_args.push_back("-l" + library);
    if (execute(zig_path, build_args, build_stderr.str().str(), error) != 0) {
        fmt::print(stderr, "amc-zig-helper: zig build-exe failed:\n{}\n", error);
        return 1;
    }

    llvm::SmallString<256> probe_stderr;
    if (const std::error_code ec = llvm::sys::fs::createTemporaryFile("amc-zig-probe", "log", probe_stderr)) {
        fmt::print(stderr, "amc-zig-helper: cannot create probe log: {}\n", ec.message());
        return 1;
    }
    cleanup.add(probe_stderr.str().str());

    std::vector<std::string> run_args;
    run_args.push_back(executable_path.str().str());
    if (execute(executable_path.str().str(), run_args, probe_stderr.str().str(), error) != 0) {
        fmt::print(stderr, "amc-zig-helper: probe failed:\n{}\n", error);
        return 1;
    }

    const std::string output_text = read_text(probe_stderr.str().str(), error);
    if (!error.empty()) {
        fmt::print(stderr, "{}\n", error);
        return 1;
    }
    const size_t prefix = output_text.find(kJsonPrefix);
    if (prefix == std::string::npos) {
        fmt::print(stderr, "amc-zig-helper: probe did not emit `{}`\n", kJsonPrefix);
        return 1;
    }
    const size_t begin = prefix + std::string(kJsonPrefix).size();
    const size_t end = output_text.find('\n', begin);
    const std::string body = output_text.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    if (body.empty() || body.front() != '{') {
        fmt::print(stderr, "amc-zig-helper: malformed probe output\n");
        return 1;
    }

    const std::string target_text = target.empty() ? "host" : target;
    std::string document = fmt::format(
        "{{\"schema\":\"{}\",\"producer\":{{\"kind\":\"zig-helper\",\"version\":\"{}\"}},"
        "\"target\":{{\"triple\":\"{}\"}},",
        kSchema, kHelperVersion, json_escape(target_text));
    document += body.substr(1);
    document += "\n";
    if (!write_text(output, document, error)) {
        fmt::print(stderr, "{}\n", error);
        return 1;
    }
    return 0;
}

// Native interface partition `util` of skl.amc.core.
// Written by tools/gen_native_core.py.
module;
#include "SKL/AMC/Macros.h"
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include "SKL/AMC/Support/OwnerLayoutMacros.h"
#include "SKL/AMC/ErrorMacros.h"
#include "SKL/EPCD/Macros.h"
#include <string>
#include <stdint.h>
#include <format>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iosfwd>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <ostream>
#include <ratio>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

export module skl.amc.core:util;

export import :base;
export import :diagnostics;
export import :model;
import skl.mics;
import skl.epcd;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;

export namespace skl::amc::util {

// Process-wide error envelope selector, set once from `--error-format`.
extern amc::ErrorFormat g_error_format;
// True when `--error-format` was seen; `--format json` must not override it.
extern bool g_error_format_explicit;
// True when `--error-format` had an unsupported value.
extern bool g_error_format_invalid;

// Prints `error` through the selected envelope and returns 1 (convenience for
// `return fail(...)` paths). Callers pass the file/detail that located the
// failure when available.
int fail(amc::ErrorCategory category, const std::string &stage, const std::string &message,
    const std::string &file = {}, const std::string &detail = {});

int usage_error(const std::string &message);

// Maps a free-form load error to the right category (I/O vs format).
amc::ErrorCategory read_error_category(const std::string &message);

}   // namespace skl::amc::util

export namespace skl::amc::util {

// Canonical lowercase hex rendering of a 128-bit identity (hi then lo), with
// the project-wide "0X" prefix used for BuildID / TypeID display.
inline std::string hash_hex(amc::Hash128 value) { return std::format("0X{:016X}{:016X}", value.hi, value.lo); }

// A fixed-width lowercase hex rendering of one 64-bit value.
inline std::string u64_hex(uint64_t value) { return std::format("{:016X}", value); }

}   // namespace skl::amc::util

export namespace skl::amc::util {

// Minimal JSON text helpers for hand-written emitters (LLVM-style output in
// `amc-dump`). The structured `amc::Json` type remains the default elsewhere.
std::string escape_json(const std::string &value);
void json_string(std::string &output, const std::string &value);
void indent(std::string &output, unsigned depth);

}   // namespace skl::amc::util

export namespace skl::amc::util {

// Human-readable renderings of the numeric target/function enums, shared by
// `amc-dump` and `amc-mcp` so both agree on the spelling.
std::string arch_name(uint32_t value);
std::string os_name(uint32_t value);
std::string compiler_name(uint32_t value);
std::string target_calling_convention_name(uint32_t value);
std::string function_calling_convention_name(uint32_t value);

// Stable names for the packed primitive ABI descriptor and map operations.
const char *primitive_kind_name(uint32_t kind);
const char *float_format_name(uint32_t format);
const char *map_opcode_name(amc::MapOpcode opcode);

}   // namespace skl::amc::util

// Native interface partition `diagnostics` of skl.amc.core.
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
#include <stdint.h>
#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>
#include <string_view>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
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
#include <system_error>
#include <thread>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <variant>

export module skl.amc.core:diagnostics;

export import :base;
export import :support;
import skl.mics;
import skl.epcd;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;

export namespace skl::amc::diagnostics {

enum class Severity : uint32_t {
    NOTE,
    WARNING,
    ERROR,
};

struct Diagnostic {
    Severity severity = Severity::ERROR;
    std::string code;    // stable machine-readable code
    std::string stage;   // frontend / pass / backend / compilation
    std::string message;
    std::string file;
    uint32_t line = 0;
    uint32_t column = 0;
};

using DiagnosticList = std::vector<Diagnostic>;

inline bool has_errors(const DiagnosticList &diagnostics) {
    return std::any_of(
        diagnostics.begin(), diagnostics.end(), [](const Diagnostic &e) { return e.severity == Severity::ERROR; });
}

inline size_t error_count(const DiagnosticList &diagnostics) {
    return static_cast<size_t>(std::count_if(
        diagnostics.begin(), diagnostics.end(), [](const Diagnostic &d) { return d.severity == Severity::ERROR; }));
}

inline void add_error(DiagnosticList &diagnostics, std::string code, std::string stage, std::string message) {
    diagnostics.push_back({Severity::ERROR, std::move(code), std::move(stage), std::move(message), {}, 0, 0});
}

inline void add_warning(DiagnosticList &diagnostics, std::string code, std::string stage, std::string message) {
    diagnostics.push_back({Severity::WARNING, std::move(code), std::move(stage), std::move(message), {}, 0, 0});
}

struct Summary {
    size_t notes = 0;
    size_t warnings = 0;
    size_t errors = 0;

    [[nodiscard]] bool ok() const noexcept { return errors == 0; }
};

const char *severity_name(Severity severity);
Summary summarize(const DiagnosticList &diagnostics);
std::string diagnostics_to_text(const DiagnosticList &diagnostics);
std::string diagnostics_to_json(const DiagnosticList &diagnostics);

}   // namespace skl::amc::diagnostics

export namespace skl::amc {

// Unified AMC error schema.
//
// Every AMC tool (amc, amc-dump, ...) reports failures through this one
// object so that machine consumers (AI agents, MCP servers, CI) can parse a
// stable envelope instead of scraping human prose.  `ErrorCategory` is the
// coarse class, `stage` names the operation that failed, and `message`
// carries the human-readable detail.
enum class ErrorCategory : uint32_t {
    USAGE,
    CONFIG,
    IO,
    PROVIDER,
    FORMAT,
    VALIDATION,
    COMPATIBILITY,
    INTERNAL,
};

const char *error_category_name(ErrorCategory category);

// Maps the coarse diagnostic category onto the stable AMC domain. `category`
// stays available for human-readable output and old consumers.
[[nodiscard]] constexpr AMCErr amc_error_from_category(ErrorCategory category) noexcept {
    switch (category) {
        case ErrorCategory::USAGE:         return AMCErr::usage;
        case ErrorCategory::CONFIG:        return AMCErr::config;
        case ErrorCategory::IO:            return AMCErr::io;
        case ErrorCategory::PROVIDER:      return AMCErr::provider;
        case ErrorCategory::FORMAT:        return AMCErr::format;
        case ErrorCategory::VALIDATION:    return AMCErr::validation;
        case ErrorCategory::COMPATIBILITY: return AMCErr::compatibility;
        case ErrorCategory::INTERNAL:      return AMCErr::internal;
    }
    return AMCErr::internal;
}

// Stable, machine-readable error code derived from the category, e.g.
// "AMC-IO" / "AMC-FORMAT".  Kept deliberately coarse; `stage` narrows it.
std::string error_code(ErrorCategory category);

struct Error {
    // Stable EPCD identity. `category` below is the coarse compatibility and
    // presentation classification, not a second identity.
    skl::epcd::Error code{};
    ErrorCategory category = ErrorCategory::INTERNAL;
    std::string stage;
    std::string message;
    std::string file;     // optional offending artifact / path
    std::string detail;   // optional extra context (free-form)
};

Error make_error(
    ErrorCategory category, std::string stage, std::string message, std::string file = {}, std::string detail = {});

// Serialized error envelope, stable across releases:
//   {"schema":"abix.error/1","error":{"code":...,"category":...,
//    "stage":...,"message":...,"file":...,"detail":...}}
std::string error_to_json(const Error &error);

// Human-readable one-liner used when structured output is not requested:
//   amc: <category>/<stage>: <message> (file: <file>) [<detail>]
std::string error_to_text(const Error &error);

enum class ErrorFormat {
    TEXT,
    JSON,
};

bool parse_error_format(std::string_view value, ErrorFormat &format);
const char *error_format_name(ErrorFormat format);

// Escapes a UTF-8 string for embedding in a JSON string literal (no quotes).
std::string json_escape(std::string_view value);

}   // namespace skl::amc

SKL_RFS_ENUM(skl::amc::ErrorCategory)
SKL_RFS_ENUM_VALUE(skl::amc::ErrorCategory::USAGE, "usage")
SKL_RFS_ENUM_VALUE(skl::amc::ErrorCategory::CONFIG, "config")
SKL_RFS_ENUM_VALUE(skl::amc::ErrorCategory::IO, "io")
SKL_RFS_ENUM_VALUE(skl::amc::ErrorCategory::PROVIDER, "provider")
SKL_RFS_ENUM_VALUE(skl::amc::ErrorCategory::FORMAT, "format")
SKL_RFS_ENUM_VALUE(skl::amc::ErrorCategory::VALIDATION, "validation")
SKL_RFS_ENUM_VALUE(skl::amc::ErrorCategory::COMPATIBILITY, "compatibility")
SKL_RFS_ENUM_VALUE(skl::amc::ErrorCategory::INTERNAL, "internal")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::diagnostics::Severity)
SKL_RFS_ENUM_VALUE(skl::amc::diagnostics::Severity::NOTE, "note")
SKL_RFS_ENUM_VALUE(skl::amc::diagnostics::Severity::WARNING, "warning")
SKL_RFS_ENUM_VALUE(skl::amc::diagnostics::Severity::ERROR, "error")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::ErrorFormat)
SKL_RFS_ENUM_VALUE(skl::amc::ErrorFormat::TEXT, "text")
SKL_RFS_ENUM_VALUE(skl::amc::ErrorFormat::JSON, "json")
SKL_RFS_ENUM()

export namespace skl::amc {

struct ABIModule;
struct VerifyResult;

}   // namespace skl::amc

export namespace skl::amc::diagnostics {

// Converts ABI compatibility drift into the shared diagnostic model. Source
// locations come from the contract's Source Origin records when available.
DiagnosticList from_verify_result(const ABIModule &contract, const VerifyResult &result);

}   // namespace skl::amc::diagnostics

#pragma once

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
// Portable file helpers. The declarations deliberately use only the C++
// standard library: `amc.core` (and the plugin C ABI) must not link libLLVM.
// This is the documented LLVM-free exception to the LLVM Support preference in
// AGENTS.md.
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "SKL/AMC/Macros.h"

namespace skl::amc::support {

struct SupportError {
    std::error_code code;

    SupportError() = default;
    explicit SupportError(std::error_code value)
        : code(value) {}

    explicit operator bool() const { return static_cast<bool>(code); }
    std::string message() const { return code ? code.message() : std::string("unknown error"); }
};

template<typename T>
class Result {
public:
    Result(T value)
        : storage_(std::move(value)) {}
    Result(SupportError error)
        : storage_(std::move(error)) {}

    explicit operator bool() const { return std::holds_alternative<T>(storage_); }
    bool has_value() const { return std::holds_alternative<T>(storage_); }

    T &operator*() & { return std::get<T>(storage_); }
    const T &operator*() const & { return std::get<T>(storage_); }
    T &&operator*() && { return std::get<T>(std::move(storage_)); }
    T *operator->() { return &std::get<T>(storage_); }
    const T *operator->() const { return &std::get<T>(storage_); }

    SupportError &getError() { return std::get<SupportError>(storage_); }
    const SupportError &getError() const { return std::get<SupportError>(storage_); }

private:
    std::variant<T, SupportError> storage_;
};

struct DirectoryEntryInfo {
    std::string path;
    uint64_t size = 0;
    int64_t modification_time = 0;   // nanoseconds since the Unix epoch
    bool directory = false;
};

Result<std::string> read_text_file(std::string_view path);
Result<std::vector<uint8_t>> read_binary_file(std::string_view path);
SupportError write_text_file(std::string_view path, std::string_view text);
SupportError write_binary_file(std::string_view path, std::span<const uint8_t> bytes);

SupportError make_directories(std::string_view path);
bool path_exists(std::string_view path);
bool is_regular_file(std::string_view path);
bool is_directory(std::string_view path);
SupportError remove_path(std::string_view path, bool recursive = false);
SupportError rename_path(std::string_view from, std::string_view to);
Result<uint64_t> file_size(std::string_view path);
Result<std::vector<DirectoryEntryInfo>> list_directory(std::string_view path);

std::string error_message(SupportError error);

}   // namespace skl::amc::support

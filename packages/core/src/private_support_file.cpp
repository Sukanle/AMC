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
// Standard-library implementation of the file helpers. See File.h for why this
// layer is LLVM-free.
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "SKL/AMC/Private/Support/File.h"

namespace skl::amc::support {

namespace {

namespace fs = std::filesystem;

std::error_code errno_code() { return std::error_code(errno, std::generic_category()); }

bool read_file(const std::string_view path, std::vector<uint8_t> &bytes, std::error_code &error) {
    const std::string name(path);
    std::FILE *file = std::fopen(name.c_str(), "rb");
    if (file == nullptr) {
        error = errno_code();
        return false;
    }
    if (std::fseek(file, 0, SEEK_END) != 0) {
        error = errno_code();
        std::fclose(file);
        return false;
    }
    const long size = std::ftell(file);
    if (size < 0) {
        error = errno_code();
        std::fclose(file);
        return false;
    }
    std::rewind(file);
    bytes.resize(static_cast<size_t>(size));
    const size_t read = bytes.empty() ? 0 : std::fread(bytes.data(), 1, bytes.size(), file);
    if (read != bytes.size()) {
        error = std::ferror(file) != 0 ? errno_code() : std::make_error_code(std::errc::io_error);
        std::fclose(file);
        return false;
    }
    std::fclose(file);
    return true;
}

bool write_file(const std::string_view path, const uint8_t *data, size_t size, std::error_code &error) {
    const std::string name(path);
    std::FILE *file = std::fopen(name.c_str(), "wb");
    if (file == nullptr) {
        error = errno_code();
        return false;
    }
    const size_t written = size == 0 ? 0 : std::fwrite(data, 1, size, file);
    if (written != size || std::fflush(file) != 0) {
        error = std::ferror(file) != 0 ? errno_code() : std::make_error_code(std::errc::io_error);
        std::fclose(file);
        return false;
    }
    if (std::fclose(file) != 0) {
        error = errno_code();
        return false;
    }
    return true;
}

fs::path to_path(const std::string_view path) { return fs::path(std::string(path)); }

}   // namespace

Result<std::string> read_text_file(std::string_view path) {
    std::vector<uint8_t> bytes;
    std::error_code error;
    if (!read_file(path, bytes, error)) return SupportError(error);
    return std::string(bytes.begin(), bytes.end());
}

Result<std::vector<uint8_t>> read_binary_file(std::string_view path) {
    std::vector<uint8_t> bytes;
    std::error_code error;
    if (!read_file(path, bytes, error)) return SupportError(error);
    return bytes;
}

SupportError write_text_file(std::string_view path, std::string_view text) {
    std::error_code error;
    if (!write_file(path, reinterpret_cast<const uint8_t *>(text.data()), text.size(), error))
        return SupportError(error);
    return {};
}

SupportError write_binary_file(std::string_view path, std::span<const uint8_t> bytes) {
    std::error_code error;
    if (!write_file(path, bytes.data(), bytes.size(), error)) return SupportError(error);
    return {};
}

SupportError make_directories(std::string_view path) {
    if (path.empty()) return {};
    std::error_code error;
    fs::create_directories(to_path(path), error);
    if (error) return SupportError(error);
    return {};
}

bool path_exists(std::string_view path) {
    std::error_code error;
    return fs::exists(to_path(path), error);
}

bool is_regular_file(std::string_view path) {
    std::error_code error;
    return fs::is_regular_file(to_path(path), error);
}

bool is_directory(std::string_view path) {
    std::error_code error;
    return fs::is_directory(to_path(path), error);
}

SupportError remove_path(std::string_view path, bool recursive) {
    std::error_code error;
    if (recursive)
        fs::remove_all(to_path(path), error);
    else
        fs::remove(to_path(path), error);
    if (error) return SupportError(error);
    return {};
}

SupportError rename_path(std::string_view from, std::string_view to) {
    std::error_code error;
    fs::rename(to_path(from), to_path(to), error);
    if (error) return SupportError(error);
    return {};
}

Result<uint64_t> file_size(std::string_view path) {
    std::error_code error;
    const uint64_t size = fs::file_size(to_path(path), error);
    if (error) return SupportError(error);
    return size;
}

Result<std::vector<DirectoryEntryInfo>> list_directory(std::string_view path) {
    std::error_code error;
    std::vector<DirectoryEntryInfo> entries;
    fs::directory_iterator iterator(to_path(path), error);
    const fs::directory_iterator end;
    for (; !error && iterator != end; iterator.increment(error)) {
        const fs::directory_entry &item = *iterator;
        std::error_code item_error;
        const bool directory = item.is_directory(item_error);
        if (item_error) return SupportError(item_error);
        DirectoryEntryInfo entry;
        entry.path = item.path().string();
        entry.size = item.is_regular_file(item_error) ? item.file_size(item_error) : 0;
        if (item_error) return SupportError(item_error);
        entry.modification_time =
            std::chrono::duration_cast<std::chrono::nanoseconds>(item.last_write_time(item_error).time_since_epoch())
                .count();
        if (item_error) return SupportError(item_error);
        entry.directory = directory;
        entries.push_back(std::move(entry));
    }
    if (error) return SupportError(error);
    return entries;
}

std::string error_message(SupportError error) { return error.message(); }

}   // namespace skl::amc::support

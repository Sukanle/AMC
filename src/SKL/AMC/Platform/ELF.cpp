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
import skl.amc.platform;

import skl.amc.core;

#include <string_view>
#include <string>
#include <vector>
#include <utility>
#include <cstdint>


namespace skl::amc {
namespace {

namespace binary = skl::abix::binary;

mics::utils::string_view to_mics(std::string_view view) noexcept {
    return mics::utils::string_view(view.data(), view.size());
}

std::string from_text(const binary::Text &text) {
    if (text.empty()) return {};
    return std::string(text.data(), text.size());
}

void assign_text(std::string &dst, const binary::Text &text) {
    dst.clear();
    if (text.size() != 0) dst.assign(text.data(), text.size());
}

bool parse_image(const uint8_t *data, size_t size, binary::BinaryImage &image, std::string &error) {
    binary::Text message;
    if (!binary::parse_binary_image(data, size, image, message)) {
        assign_text(error, message);
        return false;
    }
    return true;
}

BinaryFormat map_format(binary::Format format) {
    switch (format) {
        case binary::Format::ELF:     return BinaryFormat::ELF;
        case binary::Format::MACHO:   return BinaryFormat::MACHO;
        case binary::Format::PE:      return BinaryFormat::PE;
        case binary::Format::UNKNOWN: break;
    }
    return BinaryFormat::UNKNOWN;
}

binary::Format to_binary_format(BinaryFormat format) {
    switch (format) {
        case BinaryFormat::ELF:     return binary::Format::ELF;
        case BinaryFormat::MACHO:   return binary::Format::MACHO;
        case BinaryFormat::PE:      return binary::Format::PE;
        case BinaryFormat::UNKNOWN: break;
    }
    return binary::Format::UNKNOWN;
}

void to_binary_section(const binary::Section &src, BinarySection &dst) {
    dst.name = from_text(src.name);
    dst.segment = from_text(src.segment);
    dst.type = src.type;
    dst.flags = src.flags;
    dst.address = src.address;
    dst.offset = src.file_offset;
    dst.size = src.size;
}

void collect_sections(const binary::BinaryImage &image, std::vector<BinarySection> &sections) {
    sections.clear();
    sections.reserve(image.sections().size());
    for (const auto &section : image.sections()) {
        BinarySection mapped;
        to_binary_section(section, mapped);
        sections.push_back(std::move(mapped));
    }
}

bool find_in_sections(const mics::utils::vector<binary::Section> &sections, std::string_view name, const uint8_t *data,
    size_t size, std::vector<uint8_t> &content, std::string &error) {
    const mics::utils::string_view native_name = to_mics(name);
    for (const auto &section : sections) {
        if (!section.name.equals(native_name)) continue;
        // Zerofill sections (e.g. __bss) have no file content.
        if (section.file_size == 0 && section.size > 0) {
            error = "section '" + std::string(name) + "' has no file content";
            return false;
        }
        if (!binary::detail::in_bounds(section.file_offset, section.file_size, size)) {
            error = "section '" + std::string(name) + "' is out of bounds";
            return false;
        }
        content.assign(data + section.file_offset, data + section.file_offset + section.file_size);
        return true;
    }
    error = "section '" + std::string(name) + "' not found";
    return false;
}

}   // namespace

BinaryFormat detect_binary_format(const uint8_t *data, size_t size) noexcept {
    return map_format(binary::detect_format(data, size));
}

bool is_elf(const uint8_t *data, size_t size) noexcept { return binary::is_elf(data, size); }
bool is_macho(const uint8_t *data, size_t size) noexcept { return binary::is_macho(data, size); }
bool is_pe(const uint8_t *data, size_t size) noexcept { return binary::is_pe(data, size); }

bool is_binary(const uint8_t *data, size_t size) noexcept {
    return detect_binary_format(data, size) != BinaryFormat::UNKNOWN;
}

std::string native_section_name(BinaryFormat format, std::string_view canonical) {
    return from_text(binary::native_section_name(to_binary_format(format), to_mics(canonical)));
}

bool read_elf_sections(const uint8_t *data, size_t size, std::vector<BinarySection> &sections, std::string &error) {
    error.clear();
    if (!binary::is_elf(data, size)) {
        error = "not an ELF file";
        return false;
    }
    binary::BinaryImage image;
    if (!parse_image(data, size, image, error)) return false;
    if (image.format() != binary::Format::ELF) {
        error = "not an ELF file";
        return false;
    }
    collect_sections(image, sections);
    return true;
}

bool read_macho_sections(const uint8_t *data, size_t size, std::vector<BinarySection> &sections, std::string &error) {
    error.clear();
    if (!binary::is_macho(data, size)) {
        error = "not a Mach-O file";
        return false;
    }
    binary::BinaryImage image;
    if (!parse_image(data, size, image, error)) return false;
    if (image.format() != binary::Format::MACHO) {
        error = "not a Mach-O file";
        return false;
    }
    collect_sections(image, sections);
    return true;
}

bool read_pe_sections(const uint8_t *data, size_t size, std::vector<BinarySection> &sections, std::string &error) {
    error.clear();
    if (!binary::is_pe(data, size)) {
        error = "not a PE image";
        return false;
    }
    binary::BinaryImage image;
    if (!parse_image(data, size, image, error)) return false;
    if (image.format() != binary::Format::PE) {
        error = "not a PE image";
        return false;
    }
    collect_sections(image, sections);
    return true;
}

bool read_binary_sections(const uint8_t *data, size_t size, std::vector<BinarySection> &sections, std::string &error) {
    binary::BinaryImage image;
    if (!parse_image(data, size, image, error)) {
        sections.clear();
        return false;
    }
    collect_sections(image, sections);
    return true;
}

bool find_elf_section(
    const uint8_t *data, size_t size, std::string_view name, std::vector<uint8_t> &content, std::string &error) {
    error.clear();
    if (!binary::is_elf(data, size)) {
        error = "not an ELF file";
        return false;
    }
    binary::BinaryImage image;
    if (!parse_image(data, size, image, error)) return false;
    if (image.format() != binary::Format::ELF) {
        error = "not an ELF file";
        return false;
    }
    return find_in_sections(image.sections(), name, data, size, content, error);
}

bool find_macho_section(
    const uint8_t *data, size_t size, std::string_view name, std::vector<uint8_t> &content, std::string &error) {
    error.clear();
    if (!binary::is_macho(data, size)) {
        error = "not a Mach-O file";
        return false;
    }
    binary::BinaryImage image;
    if (!parse_image(data, size, image, error)) return false;
    if (image.format() != binary::Format::MACHO) {
        error = "not a Mach-O file";
        return false;
    }
    return find_in_sections(image.sections(), name, data, size, content, error);
}

bool find_pe_section(
    const uint8_t *data, size_t size, std::string_view name, std::vector<uint8_t> &content, std::string &error) {
    error.clear();
    if (!binary::is_pe(data, size)) {
        error = "not a PE image";
        return false;
    }
    binary::BinaryImage image;
    if (!parse_image(data, size, image, error)) return false;
    if (image.format() != binary::Format::PE) {
        error = "not a PE image";
        return false;
    }
    return find_in_sections(image.sections(), name, data, size, content, error);
}

bool find_binary_section(
    const uint8_t *data, size_t size, std::string_view name, std::vector<uint8_t> &content, std::string &error) {
    error.clear();
    content.clear();
    binary::BinaryImage image;
    if (!parse_image(data, size, image, error)) return false;

    binary::Text message;
    mics::utils::vector<uint8_t> region{mics::utils::vector_empty};
    if (!image.read_region(to_mics(name), region, message)) {
        assign_text(error, message);
        return false;
    }
    content.clear();
    if (region.size() != 0) content.assign(region.data(), region.data() + region.size());
    return true;
}

}   // namespace skl::amc

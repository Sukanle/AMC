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

// A module unit's textual includes live in the global module fragment: the
// `module` declaration has to be the first thing in the module purview, so the
// includes come before it, under `module;`.
module;

#include "SKL/AMC/Macros.h"

#include <stdint.h>

#include <format>
#include <string>
#include <vector>

module skl.amc.dump;
import skl.amc.core;

namespace skl::amc::dump {

using namespace skl::amc::util;

void write_text(const amc::ABIModule &module, std::string &output) {
    output += "artifact: format_version=";
    output += std::format("{}", static_cast<unsigned>(SKL_ABIX_FORMAT_VERSION));
    output +=
        " hash_algorithm=0 sections="
        "strings,identity,target,types,fields,functions,parameters,symbols,hash_descriptor,hash_table,"
        "compatibility,maps,map_operations,layout_encoding,type_strings,validation\n";
    output += "package: ";
    output += module.package_name;
    if (!module.package_version.empty()) {
        output += " (";
        output += module.package_version;
        output += ")";
    }
    output += "\ntarget: arch=";
    output += std::format("{}", module.arch);
    output += " os=";
    output += std::format("{}", module.os);
    output += " abi=";
    output += std::format("{}", module.target_abi);
    output += " compiler=";
    output += std::format("{}", module.compiler);
    output += " calling_convention=";
    output += std::format("{}", module.calling_convention);
    output += "\n";
    output += "hash: algorithm=0 canonical_version=1 abi=";
    output += hash_hex(amc::abi_hash(module));
    output += " records=";
    output += std::format("{}", amc::hash_table(module).size());
    output += "\n";
    output += "layout: encoding_version=";
    output += std::format("{}", module.layout_encoding_version);
    output += " validation=";
    output += module.validation == 0 ? "none" : (module.validation == 2 ? "debug" : "boundary");
    output += "\n";
    output += "runtime_descriptor: type_id_bits=128 registry=runtime::TypeRegistry types=";
    output += std::format("{}", module.types.size());
    output += " functions=";
    output += std::format("{}", module.functions.size());
    output += " symbols=";
    output += std::format("{}", module.symbols.size());
    output += "\n";
    output += "types (";
    output += std::format("{}", module.types.size());
    output += "):\n";
    for (size_t i = 0; i < module.types.size(); ++i) {
        const auto &type = module.types[i];
        output += "  [";
        output += std::format("{}", i);
        output += "] ";
        output += type.name;
        output += " kind=";
        output += amc::type_kind_name(type.kind);
        output += " id=";
        output += hash_hex(type.id);
        output += " size=";
        output += std::format("{}", type.size);
        output += " align=";
        output += std::format("{}", type.align);
        output += " layout_hash=";
        output += hash_hex(type.layout_hash);
        if (type.string_encoding != amc::string_encoding_absent) {
            output += " string_encoding=";
            output += std::format("{}", type.string_encoding);
            if (type.string_flags != 0) {
                output += " string_flags=";
                output += std::format("{}", type.string_flags);
            }
        }
        output += " flags=";
        output += std::format("{}", type.flags);
        output += " fields=";
        output += std::format("{}", type.field_begin);
        output += "+";
        output += std::format("{}", type.field_count);
        if (type.array_count) {
            output += " array_count=";
            output += std::format("{}", type.array_count);
        }
        if (type.kind == amc::TypeKind::PRIMITIVE) {
            const uint32_t width = (type.primitive_abi & amc::primitive_width_mask) >> amc::primitive_width_shift;
            output += " primitive_abi={kind=";
            output += primitive_kind_name(type.primitive_abi);
            output += " width=";
            output += std::format("{}", width);
            output += " signed=";
            output += ((type.primitive_abi & amc::primitive_signed_bit) != 0 ? "true" : "false");
            output += " float_format=";
            output += float_format_name(type.primitive_abi);
            output += "}";
        }
        output += '\n';
    }
    output += "fields (";
    output += std::format("{}", module.fields.size());
    output += "):\n";
    for (size_t i = 0; i < module.fields.size(); ++i) {
        const auto &field = module.fields[i];
        output += "  [";
        output += std::format("{}", i);
        output += "] ";
        output += field.name;
        output += " type=";
        output += hash_hex(field.type_id);
        output += " owner=";
        output += hash_hex(field.owner_type);
        output += " offset=";
        output += std::format("{}", field.offset);
        output += " flags=";
        output += std::format("{}", field.flags);
        output += '\n';
    }
    output += "functions (";
    output += std::format("{}", module.functions.size());
    output += "):\n";
    for (size_t i = 0; i < module.functions.size(); ++i) {
        const auto &function = module.functions[i];
        output += "  [";
        output += std::format("{}", i);
        output += "] ";
        output += function.name;
        output += " signature=";
        output += hash_hex(function.signature);
        output += " owner=";
        output += hash_hex(function.owner_type);
        output += " returns=";
        output += hash_hex(function.return_type);
        output += " calling_convention=";
        output += std::format("{}", function.calling_convention);
        output += " flags=";
        output += std::format("{}", function.flags);
        output += '\n';
        for (size_t p = 0; p < function.params.size(); ++p) {
            const auto &parameter = function.params[p];
            output += "    (";
            output += std::format("{}", p);
            output += ") ";
            output += parameter.name;
            output += " type=";
            output += hash_hex(parameter.type_id);
            output += " flags=";
            output += std::format("{}", parameter.flags);
            output += '\n';
        }
    }
    output += "symbols (";
    output += std::format("{}", module.symbols.size());
    output += "):\n";
    for (size_t i = 0; i < module.symbols.size(); ++i) {
        const auto &symbol = module.symbols[i];
        output += "  [";
        output += std::format("{}", i);
        output += "] ";
        output += symbol.name;
        output += " kind=";
        output += (symbol.kind == amc::SymbolKind::TYPE    ? "type"
                   : symbol.kind == amc::SymbolKind::FIELD ? "field"
                                                           : "function");
        output += " target_index=";
        output += std::format("{}", symbol.target_index);
        output += '\n';
    }
    output += "compatibility (";
    output += std::format("{}", module.compatibility.size());
    output += "):\n";
    for (const auto &record : module.compatibility) {
        output += "  ";
        output += amc::compatibility_name(record.kind);
        output += " ";
        output += hash_hex(record.source_type);
        output += " -> ";
        output += hash_hex(record.target_type);
        output += " map=";
        output += std::format("{}", record.map_index);
        output += " flags=";
        output += std::format("{}", record.flags);
        output += '\n';
    }
    output += "maps (";
    output += std::format("{}", module.maps.size());
    output += "):\n";
    for (const auto &map : module.maps) {
        output += "  ";
        output += map.source_name;
        output += " (";
        output += hash_hex(map.source_type);
        output += ") -> ";
        output += map.target_name;
        output += " (";
        output += hash_hex(map.target_type);
        output += ") begin=";
        output += std::format("{}", map.operation_begin);
        output += " operations=";
        output += std::format("{}", map.operations.size());
        output += " flags=";
        output += std::format("{}", map.flags);
        output += '\n';
        for (size_t i = 0; i < map.operations.size(); ++i) {
            const auto &operation = map.operations[i];
            output += "    (";
            output += std::format("{}", i);
            output += ") ";
            output += map_opcode_name(operation.opcode);
            output += " source_field=";
            output += std::format("{}", operation.source_field);
            output += " target_field=";
            output += std::format("{}", operation.target_field);
            output += " source_offset=";
            output += std::format("{}", operation.source_offset);
            output += " target_offset=";
            output += std::format("{}", operation.target_offset);
            output += " bytes=";
            output += std::format("{}", operation.byte_count);
            output += " auxiliary=";
            output += hash_hex(operation.auxiliary);
            output += '\n';
        }
    }
}

void write_diff_text(
    const amc::ABIModule &source, const amc::ABIModule &target, const amc::ABIModule &report, std::string &output) {
    output += "diff:\n  source: ";
    output += source.package_name;
    output += " abi=";
    output += hash_hex(amc::abi_hash(source));
    output += "\n  target: ";
    output += target.package_name;
    output += " abi=";
    output += hash_hex(amc::abi_hash(target));
    output += '\n';
    write_text(report, output);
}

void write_diff_json(
    const amc::ABIModule &source, const amc::ABIModule &target, const amc::ABIModule &report, std::string &output) {
    output += "{\n  \"source\": {\"package\": ";
    json_string(output, source.package_name);
    output += ", \"abi_hash\": ";
    json_string(output, hash_hex(amc::abi_hash(source)));
    output += "},\n  \"target\": {\"package\": ";
    json_string(output, target.package_name);
    output += ", \"abi_hash\": ";
    json_string(output, hash_hex(amc::abi_hash(target)));
    output += "},\n  \"report\": ";
    write_json(report, output);
    output += "}\n";
}

}   // namespace skl::amc::dump

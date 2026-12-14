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
#include "SKL/AMC/Backend/Wasm/AssemblyScriptGuest.h"

#include "SKL/AMC/Backend/Wasm/Canonical.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string_view>

#include <fmt/format.h>

namespace skl::amc::lang::wasm {
namespace {

const Type *find_type(const ABIModule &module, Hash128 id) {
    for (const auto &type : module.types)
        if (type.id == id) return &type;
    return nullptr;
}

bool is_as_keyword(std::string_view name) {
    static constexpr std::array<std::string_view, 39> keywords = {"as", "async", "await", "break", "case", "catch",
        "class", "const", "continue", "default", "do", "else", "enum", "export", "extends", "false", "finally", "for",
        "function", "if", "implements", "import", "in", "instanceof", "interface", "let", "new", "null", "of", "return",
        "static", "super", "switch", "this", "throw", "true", "try", "typeof", "var"};
    return std::find(keywords.begin(), keywords.end(), name) != keywords.end();
}

std::string as_ident(std::string_view name) {
    std::string result;
    result.reserve(name.size() + 1);
    for (const char c : name)
        result += (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_';
    if (result.empty()) result = "value";
    if (std::isdigit(static_cast<unsigned char>(result[0]))) result.insert(result.begin(), '_');
    if (is_as_keyword(result)) result += '_';
    return result;
}

std::string as_string(std::string_view value) {
    std::string result = "\"";
    for (const char c : value) {
        switch (c) {
            case '\\': result += "\\\\"; break;
            case '"':  result += "\\\""; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default:   result += c; break;
        }
    }
    result += '"';
    return result;
}

struct Shape {
    CanonicalKind kind = CanonicalKind::UNSUPPORTED;
    Hash128 element{};
    std::string as_type;
    std::string element_type;
};

std::string record_name(const ABIModule &module, Hash128 id) {
    const Type *type = find_type(module, id);
    return type != nullptr ? as_ident(type->name) : std::string("Record");
}

std::string scalar_as_type(CanonicalKind kind) {
    switch (kind) {
        case CanonicalKind::BOOL:   return "bool";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   return "i32";
        case CanonicalKind::I64:    return "i64";
        case CanonicalKind::F32:    return "f32";
        case CanonicalKind::F64:    return "f64";
        case CanonicalKind::HANDLE: return "u64";
        default:                    return {};
    }
}

std::string scalar_suffix(CanonicalKind kind) {
    switch (kind) {
        case CanonicalKind::BOOL:   return "bool";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   return "i32";
        case CanonicalKind::I64:    return "i64";
        case CanonicalKind::F32:    return "f32";
        case CanonicalKind::F64:    return "f64";
        case CanonicalKind::HANDLE: return "u64";
        default:                    return {};
    }
}

Shape shape_of(const ABIModule &module, Hash128 id) {
    const CanonicalType canonical = canonical_type(module, id);
    Shape shape;
    shape.kind = canonical.kind;
    shape.element = canonical.element;
    switch (canonical.kind) {
        case CanonicalKind::VOID:   shape.as_type = "void"; break;
        case CanonicalKind::BOOL:
        case CanonicalKind::I32:
        case CanonicalKind::I64:
        case CanonicalKind::F32:
        case CanonicalKind::F64:
        case CanonicalKind::ENUM:
        case CanonicalKind::HANDLE: shape.as_type = scalar_as_type(canonical.kind); break;
        case CanonicalKind::STRING: shape.as_type = "string"; break;
        case CanonicalKind::SPAN:   {
            const CanonicalType element = canonical_type(module, canonical.element);
            shape.element_type = scalar_as_type(element.kind);
            if (shape.element_type.empty() && element.kind == CanonicalKind::RECORD)
                shape.element_type = record_name(module, canonical.element);
            if (shape.element_type.empty()) break;
            shape.as_type = "Array<" + shape.element_type + ">";
            break;
        }
        case CanonicalKind::RECORD:
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL: shape.as_type = record_name(module, id); break;
        default:                      break;
    }
    return shape;
}

std::string param_type(const ABIModule &module, Hash128 id) { return shape_of(module, id).as_type; }

std::string put_method(const ABIModule &module, Hash128 id) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::BOOL:   return "bool";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   return "i32";
        case CanonicalKind::I64:    return "i64";
        case CanonicalKind::F32:    return "f32";
        case CanonicalKind::F64:    return "f64";
        case CanonicalKind::HANDLE: return "u64";
        case CanonicalKind::STRING: return "string";
        case CanonicalKind::SPAN:
            return "span_" + (shape.element_type.empty() ? std::string("value") : shape.element_type);
        case CanonicalKind::RECORD:
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL: return "record_" + record_name(module, id);
        default:                      return {};
    }
}

std::string read_method(const ABIModule &module, Hash128 id) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::BOOL:     return "bool";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:     return "i32";
        case CanonicalKind::I64:      return "i64";
        case CanonicalKind::F32:      return "f32";
        case CanonicalKind::F64:      return "f64";
        case CanonicalKind::HANDLE:   return "u64";
        case CanonicalKind::RECORD:
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL: return "record_" + record_name(module, id);
        default:                      return {};
    }
}

void emit_put(const ABIModule &module, Hash128 id, const std::string &value, std::string &code) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::SPAN:   code += fmt::format("    put_{}(w, {});\n", put_method(module, id), value); break;
        case CanonicalKind::RECORD:
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL:
            code += fmt::format("    put_{}(w, {});\n", record_name(module, id), value);
            break;
        case CanonicalKind::STRING: code += fmt::format("    w.string({});\n", value); break;
        case CanonicalKind::VOID:   break;
        default:                    code += fmt::format("    w.{}({});\n", put_method(module, id), value); break;
    }
}

void emit_read(const ABIModule &module, Hash128 id, const std::string &out, std::string &code) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::RECORD:
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL:
            code += fmt::format("    let {} = read_{}(r);\n", out, record_name(module, id));
            break;
        case CanonicalKind::STRING:
        case CanonicalKind::SPAN:   code += "    /* v1 rejects borrowed string/span returns. */\n"; break;
        default:                    code += fmt::format("    let {} = r.{}();\n", out, read_method(module, id)); break;
    }
}

void emit_record(const ABIModule &module, const WasmType &type, std::string &code) {
    const Type *abi_type = find_type(module, type.type_id);
    if (abi_type == nullptr) return;
    const std::string name = as_ident(abi_type->name);
    code += fmt::format("export class {} {{\n", name);
    for (const WasmField &field : type.fields) {
        const Shape shape = shape_of(module, field.type_id);
        if (shape.as_type.empty()) continue;
        code += fmt::format("  {}: {};\n", as_ident(field.name), shape.as_type);
    }
    code += fmt::format("\n  constructor(");
    for (size_t i = 0; i < type.fields.size(); ++i) {
        if (i != 0) code += ", ";
        const Shape field_shape = shape_of(module, type.fields[i].type_id);
        std::string default_value = "0";
        if (field_shape.kind == CanonicalKind::BOOL)
            default_value = "false";
        else if (field_shape.kind == CanonicalKind::F32 || field_shape.kind == CanonicalKind::F64)
            default_value = "0.0";
        else if (field_shape.kind == CanonicalKind::RECORD
                 || field_shape.kind == CanonicalKind::ARRAY
                 || field_shape.kind == CanonicalKind::OPTIONAL)
            default_value = "new " + field_shape.as_type + "()";
        code += fmt::format("{}: {} = {}", as_ident(type.fields[i].name), field_shape.as_type, default_value);
    }
    code += ") {\n";
    for (const WasmField &field : type.fields)
        code += fmt::format("    this.{} = {};\n", as_ident(field.name), as_ident(field.name));
    code += "  }\n}\n\n";

    code += fmt::format("function put_{}(w: Writer, value: {}): void {{\n", name, name);
    for (const WasmField &field : type.fields)
        emit_put(module, field.type_id, "value." + as_ident(field.name), code);
    code += "}\n\n";
    code += fmt::format("function read_{}(r: Reader): {} {{\n", name, name);
    code += fmt::format("  return new {}(", name);
    for (size_t i = 0; i < type.fields.size(); ++i) {
        if (i != 0) code += ", ";
        const Shape shape = shape_of(module, type.fields[i].type_id);
        switch (shape.kind) {
            case CanonicalKind::RECORD:
                code += fmt::format("read_{}(r)", record_name(module, type.fields[i].type_id));
                break;
            default: code += fmt::format("r.{}()", read_method(module, type.fields[i].type_id)); break;
        }
    }
    code += ");\n}\n\n";
}

std::string as_default_value(const std::string &type) {
    if (type == "bool") return "false";
    if (type == "i32" || type == "i64" || type == "u32" || type == "u64" || type == "f32" || type == "f64") return "0";
    return "new " + type + "()";
}

bool has_value_return(const ABIModule &module, const WasmFunction &function) {
    return !(function.return_type == Hash128{}) && shape_of(module, function.return_type).kind != CanonicalKind::VOID;
}

void emit_function(const ABIModule &module, const WasmFunction &function, uint32_t function_id, std::string &code) {
    const std::string name = as_ident(function.name);
    const bool has_return = has_value_return(module, function);
    const Shape return_shape = has_return ? shape_of(module, function.return_type) : Shape{};
    const std::string result_type = !has_return                                ? "bool"
                                  : return_shape.kind == CanonicalKind::RECORD ? return_shape.as_type
                                                                               : return_shape.as_type;
    code += fmt::format("export function {}(", name);
    for (size_t i = 0; i < function.parameters.size(); ++i) {
        if (i != 0) code += ", ";
        code += fmt::format("arg{}: {}", i, param_type(module, function.parameters[i]));
    }
    code += fmt::format("): AmcResult<{}> {{\n", result_type);
    code += "  let w = new Writer();\n";
    for (size_t i = 0; i < function.parameters.size(); ++i)
        emit_put(module, function.parameters[i], fmt::format("arg{}", i), code);
    code += "  if (w.failed) return new AmcResult<"
          + result_type
          + ">(false, "
          + as_default_value(result_type)
          + ", new AmcError(0, -1));\n";
    code += fmt::format("  let result = call({}, w.finish());\n", function_id);
    code += "  if (!result.ok) return new AmcResult<"
          + result_type
          + ">(false, "
          + as_default_value(result_type)
          + ", result.error);\n";
    if (!has_return) {
        code += "  return new AmcResult<bool>(true, true, new AmcError());\n";
    } else {
        code += "  let r = new Reader(result.data);\n";
        const std::string value = "value";
        emit_read(module, function.return_type, value, code);
        code += "  if (r.failed) return new AmcResult<"
              + result_type
              + ">(false, "
              + as_default_value(result_type)
              + ", new AmcError(0, -2));\n";
        code += "  return new AmcResult<" + result_type + ">(true, " + value + ", new AmcError());\n";
    }
    code += "}\n\n";
}

}   // namespace

bool generate_assemblyscript_guest(const ABIModule &module, const WasmContract &contract,
    const AssemblyScriptGuestOptions &options, AssemblyScriptGuestFiles &files, std::string &error) {
    error.clear();
    files.source.clear();
    files.asconfig.clear();
    files.package_json.clear();

    for (const WasmFunction &function : contract.functions) {
        for (const Hash128 parameter : function.parameters) {
            if (shape_of(module, parameter).as_type.empty()) {
                error =
                    fmt::format("AssemblyScript guest generator: parameter of '{}' is not WASM-safe", function.name);
                return false;
            }
        }
        if (!(function.return_type == Hash128{})) {
            const Shape shape = shape_of(module, function.return_type);
            if (shape.kind == CanonicalKind::VOID) continue;
            if (shape.as_type.empty()) {
                error = fmt::format("AssemblyScript guest generator: return of '{}' is not WASM-safe", function.name);
                return false;
            }
            if (shape.kind == CanonicalKind::STRING || shape.kind == CanonicalKind::SPAN) {
                error = fmt::format(
                    "AssemblyScript guest generator: '{}' returns a borrowed view, which v1 rejects", function.name);
                return false;
            }
        }
    }

    std::string &code = files.source;
    code += "// Generated by AMC. Do not edit.\n\n";
    code += fmt::format(
        "export const WASM_CONTRACT_ID: string = {};\n", as_string(hash128_contract_string(contract.contract_id)));
    code += fmt::format("export const WASM_PROFILE_VERSION: u32 = {};\n", contract.profile_version);
    code += fmt::format("export const WASM_CONTRACT_VERSION: u32 = {};\n", contract.contract_version);
    code += fmt::format("export const WASM_FEATURES_MASK: u32 = {};\n", wasm_features_mask(contract.features));
    code += fmt::format("export const WASM_GUEST_POINTER_BITS: u32 = {};\n", contract.guest_pointer_bits);
    code += "export const WASM_FEATURES: Array<string> = [";
    for (size_t i = 0; i < contract.features.size(); ++i) {
        if (i != 0) code += ", ";
        code += as_string(contract.features[i]);
    }
    code += "];\n\n";
    code += "const AMC_WASM_BUFFER_SIZE: u32 = 64 * 1024;\n\n";

    code += R"AS(@external("env", "amc_wasm_call")
declare function amc_wasm_call(func_id: u32, in_ptr: u32, in_len: u32, out_ptr: u32, out_cap: u32, out_len_ptr: u32, err_ptr: u32): i32;
@external("env", "amc_wasm_release")
declare function amc_wasm_release(handle: u64): i32;
@external("env", "amc_wasm_capability")
declare function amc_wasm_capability(name_ptr: u32, name_len: u32): i32;

export class AmcError {
  domain: u64;
  value: i32;

  constructor(domain: u64 = 0, value: i32 = 0) {
    this.domain = domain;
    this.value = value;
  }
}

export class AmcResult<T> {
  ok: bool;
  value: T;
  error: AmcError;

  constructor(ok: bool, value: T, error: AmcError = new AmcError()) {
    this.ok = ok;
    this.value = value;
    this.error = error;
  }
}

class Writer {
  data: Uint8Array;
  len: u32 = 0;
  failed: bool = false;

  constructor(capacity: u32 = AMC_WASM_BUFFER_SIZE) {
    this.data = new Uint8Array(capacity);
  }

  finish(): Uint8Array {
    return this.data.subarray(0, <i32>this.len);
  }

  bytes(value: Uint8Array): void {
    if (this.failed || this.len + <u32>value.length > <u32>this.data.length) {
      this.failed = true;
      return;
    }
    for (let i: u32 = 0; i < <u32>value.length; ++i) this.data[<i32>(this.len + i)] = value[i];
    this.len += <u32>value.length;
  }

  u32(value: u32): void {
    if (this.failed || this.len + 4 > <u32>this.data.length) {
      this.failed = true;
      return;
    }
    this.data[<i32>this.len] = <u8>(value & 0xFF);
    this.data[<i32>(this.len + 1)] = <u8>((value >> 8) & 0xFF);
    this.data[<i32>(this.len + 2)] = <u8>((value >> 16) & 0xFF);
    this.data[<i32>(this.len + 3)] = <u8>((value >> 24) & 0xFF);
    this.len += 4;
  }

  i32(value: i32): void { this.u32(<u32>value); }
  u64(value: u64): void { this.u32(<u32>(value & 0xFFFFFFFF)); this.u32(<u32>(value >> 32)); }
  i64(value: i64): void { this.u64(<u64>value); }
  f32(value: f32): void { this.u32(reinterpret<u32>(value)); }
  f64(value: f64): void { this.u64(reinterpret<u64>(value)); }
  bool(value: bool): void { this.i32(value ? 1 : 0); }

  string(value: string): void {
    let bytes = Uint8Array.wrap(String.UTF8.encode(value));
    let offset: u32 = bytes.length == 0 ? 0 : this.len;
    this.u32(offset);
    this.u32(<u32>bytes.length);
    this.u32(0);
    this.u32(0);
    this.bytes(bytes);
  }
}

class Reader {
  data: Uint8Array;
  pos: u32 = 0;
  failed: bool = false;

  constructor(data: Uint8Array) { this.data = data; }

  take(len: u32): u32 {
    if (this.failed || len > <u32>this.data.length - this.pos) {
      this.failed = true;
      return 0;
    }
    let at = this.pos;
    this.pos += len;
    return at;
  }

  u32(): u32 {
    let at = this.take(4);
    if (this.failed) return 0;
    return (<u32>this.data[<i32>at]) | (<u32>this.data[<i32>(at + 1)] << 8) |
      (<u32>this.data[<i32>(at + 2)] << 16) | (<u32>this.data[<i32>(at + 3)] << 24);
  }

  i32(): i32 { return <i32>this.u32(); }
  u64(): u64 { let lo = <u64>this.u32(); let hi = <u64>this.u32(); return lo | (hi << 32); }
  i64(): i64 { return <i64>this.u64(); }
  f32(): f32 { return reinterpret<f32>(this.u32()); }
  f64(): f64 { return reinterpret<f64>(this.u64()); }
  bool(): bool { return this.i32() != 0; }
}

class CallResult {
  ok: bool;
  data: Uint8Array;
  error: AmcError;

  constructor(ok: bool, data: Uint8Array, error: AmcError) {
    this.ok = ok;
    this.data = data;
    this.error = error;
  }
}

function call(funcId: u32, input: Uint8Array): CallResult {
  let output = new Uint8Array(AMC_WASM_BUFFER_SIZE);
  let outLen = new Uint32Array(1);
  let err = new Uint32Array(4);
  let status = amc_wasm_call(funcId, <u32>input.dataStart, <u32>input.length, <u32>output.dataStart,
    AMC_WASM_BUFFER_SIZE, <u32>outLen.dataStart, <u32>err.dataStart);
  if (status != 0) {
    let domain = (<u64>err[0]) | ((<u64>err[1]) << 32);
    return new CallResult(false, new Uint8Array(0), new AmcError(domain, <i32>err[2]));
  }
  if (outLen[0] > AMC_WASM_BUFFER_SIZE) return new CallResult(false, new Uint8Array(0), new AmcError(0, -1));
  return new CallResult(true, output.subarray(0, <i32>outLen[0]), new AmcError());
}

)AS";

    // Element-specific span writers. The canonical span header is followed by
    // the element bytes, so the writer needs the element encoder.
    std::vector<std::pair<std::string, std::string>> spans;
    for (const WasmFunction &function : contract.functions) {
        for (const Hash128 parameter : function.parameters) {
            const Shape shape = shape_of(module, parameter);
            if (shape.kind != CanonicalKind::SPAN || shape.element_type.empty()) continue;
            bool seen = false;
            for (const auto &entry : spans)
                if (entry.first == shape.element_type) seen = true;
            if (!seen) spans.emplace_back(shape.element_type, shape.element_type);
        }
    }
    for (const auto &span : spans) {
        const std::string &element = span.first;
        code += fmt::format("function put_span_{}(w: Writer, values: Array<{}>): void {{\n", element, element);
        code += "  let offset: u32 = values.length == 0 ? 0 : w.len;\n";
        code += "  w.u32(offset);\n";
        code += "  w.u32(<u32>values.length);\n";
        code += "  for (let i: i32 = 0; i < values.length; ++i) {\n";
        if (element == "bool")
            code += "    w.bool(values[i]);\n";
        else if (element == "i32")
            code += "    w.i32(values[i]);\n";
        else if (element == "i64")
            code += "    w.i64(values[i]);\n";
        else if (element == "f32")
            code += "    w.f32(values[i]);\n";
        else if (element == "f64")
            code += "    w.f64(values[i]);\n";
        else if (element == "u64")
            code += "    w.u64(values[i]);\n";
        else
            code += fmt::format("    put_{}(w, values[i]);\n", element);
        code += "  }\n}\n\n";
    }

    for (uint32_t index = 0; index < contract.functions.size(); ++index) {
        std::string upper;
        for (const char c : contract.functions[index].name)
            upper += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A')
                                            : (std::isalnum(static_cast<unsigned char>(c)) ? c : '_');
        code += fmt::format("export const FUNC_{}: u32 = {};\n", upper, index);
    }
    code += "\n";

    for (const WasmType &type : contract.types)
        emit_record(module, type, code);
    for (uint32_t index = 0; index < contract.functions.size(); ++index)
        emit_function(module, contract.functions[index], index, code);

    if (wasm_has_feature(contract, kWasmFeatureSharedMemory)) {
        code += R"AS(export const AMC_WASM_SHARED_SPAN_FLAG_SHARED: u32 = 1;

export class AmcWasmSharedSpan {
  offset: u32;
  len: u32;
  flags: u32;
  generation: u32;

  constructor(offset: u32 = 0, len: u32 = 0, flags: u32 = 0, generation: u32 = 0) {
    this.offset = offset;
    this.len = len;
    this.flags = flags;
    this.generation = generation;
  }
}

)AS";
    }

    if (wasm_has_feature(contract, kWasmFeatureAsyncEvents)) {
        code += R"AS(export class AmcWasmAsyncToken {
  id: u64;
  flags: u32;
  reserved: u32;

  constructor(id: u64 = 0, flags: u32 = 0, reserved: u32 = 0) {
    this.id = id;
    this.flags = flags;
    this.reserved = reserved;
  }
}

export class AmcWasmAsyncCompletion {
  token: AmcWasmAsyncToken;
  state: u32;
  status: u32;
  payload_offset: u32;
  payload_len: u32;

  constructor(token: AmcWasmAsyncToken = new AmcWasmAsyncToken(), state: u32 = 0, status: u32 = 0,
      payload_offset: u32 = 0, payload_len: u32 = 0) {
    this.token = token;
    this.state = state;
    this.status = status;
    this.payload_offset = payload_offset;
    this.payload_len = payload_len;
  }
}

export class AmcWasmEventEx {
  event_id: u32;
  flags: u32;
  task_id: u64;
  state: u32;
  timeout_ms: u32;
  payload_offset: u32;
  payload_len: u32;

  constructor(event_id: u32 = 0, flags: u32 = 0, task_id: u64 = 0, state: u32 = 0, timeout_ms: u32 = 0,
      payload_offset: u32 = 0, payload_len: u32 = 0) {
    this.event_id = event_id;
    this.flags = flags;
    this.task_id = task_id;
    this.state = state;
    this.timeout_ms = timeout_ms;
    this.payload_offset = payload_offset;
    this.payload_len = payload_len;
  }
}

)AS";
    }

    code += R"AS(export function release_handle(handle: u64): AmcResult<bool> {
  let status = amc_wasm_release(handle);
  if (status == 0) return new AmcResult<bool>(true, true, new AmcError());
  return new AmcResult<bool>(false, false, new AmcError(0, status));
}

export function has_capability(name: string): bool {
  let bytes = Uint8Array.wrap(String.UTF8.encode(name));
  return amc_wasm_capability(<u32>bytes.dataStart, <u32>bytes.length) == 0;
}

export function on_event(event_id: u32, payload_ptr: u32, payload_len: u32): i32 {
  return 0;
}

export function abix_wasm_on_event_ex(event_ptr: u32): i32 {
  return 0;
}

export function abix_wasm_on_async(completion_ptr: u32): i32 {
  return 0;
}

export function abix_wasm_on_cancel(task_id: u64): i32 {
  return 0;
}
)AS";

    files.asconfig = R"JSON({
  "targets": {
    "release": {
      "outFile": "build/amc_wasm.wasm",
      "textFile": "build/amc_wasm.wat",
      "optimizeLevel": 2,
      "shrinkLevel": 1
    }
  },
  "options": {
    "bindings": false,
    "exportRuntime": false
  }
}
)JSON";
    files.package_json = fmt::format(
        "{{\n  \"name\": \"{}\",\n  \"version\": \"{}\",\n  \"private\": true,\n  \"devDependencies\": {{\n    "
        "\"assemblyscript\": \"^0.27.0\"\n  }}\n}}\n",
        options.module_name, options.package_version);
    return true;
}

}   // namespace skl::amc::lang::wasm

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
#include "SKL/AMC/Backend/Wasm/TypeScriptGuest.h"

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

bool is_js_keyword(std::string_view name) {
    static constexpr std::array<std::string_view, 34> keywords = {"await", "break", "case", "catch", "class", "const",
        "continue", "debugger", "default", "delete", "do", "else", "enum", "export", "extends", "false", "finally",
        "for", "function", "if", "import", "in", "instanceof", "let", "new", "null", "return", "static", "super",
        "switch", "this", "throw", "true", "try"};
    return std::find(keywords.begin(), keywords.end(), name) != keywords.end();
}

std::string js_ident(std::string_view name) {
    std::string result;
    result.reserve(name.size() + 1);
    for (const char c : name)
        result += (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$') ? c : '_';
    if (result.empty()) result = "value";
    if (std::isdigit(static_cast<unsigned char>(result[0]))) result.insert(result.begin(), '_');
    if (is_js_keyword(result)) result += '_';
    return result;
}

std::string js_string(std::string_view value) {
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

std::string record_name(const ABIModule &module, Hash128 id) {
    const Type *type = find_type(module, id);
    return type != nullptr ? js_ident(type->name) : std::string("Record");
}

struct Shape {
    CanonicalKind kind = CanonicalKind::UNSUPPORTED;
    Hash128 element{};
    std::string ts_type;
    std::string element_type;
};

std::string scalar_ts_type(CanonicalKind kind) {
    switch (kind) {
        case CanonicalKind::BOOL:   return "boolean";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:
        case CanonicalKind::F32:
        case CanonicalKind::F64:    return "number";
        case CanonicalKind::I64:
        case CanonicalKind::HANDLE: return "bigint";
        default:                    return {};
    }
}

Shape shape_of(const ABIModule &module, Hash128 id) {
    const CanonicalType canonical = canonical_type(module, id);
    Shape shape;
    shape.kind = canonical.kind;
    shape.element = canonical.element;
    switch (canonical.kind) {
        case CanonicalKind::VOID:   shape.ts_type = "void"; break;
        case CanonicalKind::BOOL:
        case CanonicalKind::I32:
        case CanonicalKind::I64:
        case CanonicalKind::F32:
        case CanonicalKind::F64:
        case CanonicalKind::ENUM:
        case CanonicalKind::HANDLE: shape.ts_type = scalar_ts_type(canonical.kind); break;
        case CanonicalKind::STRING: shape.ts_type = "string"; break;
        case CanonicalKind::SPAN:   {
            const CanonicalType element = canonical_type(module, canonical.element);
            std::string element_type = scalar_ts_type(element.kind);
            if (element_type.empty() && element.kind == CanonicalKind::RECORD)
                element_type = record_name(module, canonical.element);
            if (element_type.empty()) break;
            shape.element_type = element_type;
            shape.ts_type = "readonly " + element_type + "[]";
            break;
        }
        case CanonicalKind::RECORD: shape.ts_type = record_name(module, id); break;
        default:                    break;
    }
    return shape;
}

void emit_put(const ABIModule &module, Hash128 id, const std::string &value, std::string &code) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::BOOL:   code += fmt::format("      w.bool({});\n", value); break;
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   code += fmt::format("      w.i32({});\n", value); break;
        case CanonicalKind::I64:    code += fmt::format("      w.i64({});\n", value); break;
        case CanonicalKind::F32:    code += fmt::format("      w.f32({});\n", value); break;
        case CanonicalKind::F64:    code += fmt::format("      w.f64({});\n", value); break;
        case CanonicalKind::HANDLE: code += fmt::format("      w.u64({});\n", value); break;
        case CanonicalKind::STRING: code += fmt::format("      w.string({});\n", value); break;
        case CanonicalKind::SPAN:
            code += fmt::format("      w.span({}, (w, value) => {{\n", value);
            switch (canonical_type(module, shape.element).kind) {
                case CanonicalKind::BOOL:   code += "        w.bool(value);\n"; break;
                case CanonicalKind::I32:
                case CanonicalKind::ENUM:   code += "        w.i32(value);\n"; break;
                case CanonicalKind::I64:    code += "        w.i64(value);\n"; break;
                case CanonicalKind::F32:    code += "        w.f32(value);\n"; break;
                case CanonicalKind::F64:    code += "        w.f64(value);\n"; break;
                case CanonicalKind::HANDLE: code += "        w.u64(value);\n"; break;
                case CanonicalKind::RECORD:
                case CanonicalKind::ARRAY:
                case CanonicalKind::OPTIONAL:
                    code += fmt::format("        write_{}(w, value);\n", record_name(module, shape.element));
                    break;
                default: break;
            }
            code += "      });\n";
            break;
        case CanonicalKind::RECORD:
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL:
            code += fmt::format("      write_{}(w, {});\n", record_name(module, id), value);
            break;
        case CanonicalKind::VOID: break;
        default:                  break;
    }
}

void emit_read(const ABIModule &module, Hash128 id, const std::string &out, std::string &code) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::BOOL:   code += fmt::format("    const {} = r.bool();\n", out); break;
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   code += fmt::format("    const {} = r.i32();\n", out); break;
        case CanonicalKind::I64:    code += fmt::format("    const {} = r.i64();\n", out); break;
        case CanonicalKind::F32:    code += fmt::format("    const {} = r.f32();\n", out); break;
        case CanonicalKind::F64:    code += fmt::format("    const {} = r.f64();\n", out); break;
        case CanonicalKind::HANDLE: code += fmt::format("    const {} = r.u64();\n", out); break;
        case CanonicalKind::RECORD:
        case CanonicalKind::ARRAY:
        case CanonicalKind::OPTIONAL:
            code += fmt::format("    const {} = read_{}(r);\n", out, record_name(module, id));
            break;
        default: break;
    }
}

std::string js_method_name(const WasmFunction &function) { return js_ident(function.name); }

bool has_value_return(const ABIModule &module, const WasmFunction &function) {
    return !(function.return_type == Hash128{}) && shape_of(module, function.return_type).kind != CanonicalKind::VOID;
}

void emit_types(
    const ABIModule &module, const WasmContract &contract, const TypeScriptGuestOptions &options, std::string &code) {
    code += "// Generated by AMC. Do not edit.\n\n";
    code += fmt::format("export const WASM_CONTRACT_ID: string;\n");
    code += "export const WASM_PROFILE_VERSION: number;\n";
    code += "export const WASM_CONTRACT_VERSION: number;\n";
    code += "export const WASM_FEATURES_MASK: number;\n";
    code += "export const WASM_GUEST_POINTER_BITS: number;\n";
    code += "export const WASM_FEATURES: readonly string[];\n\n";
    code += "export class AmcError extends Error {\n  readonly domain: bigint;\n  readonly value: number;\n";
    code += "  constructor(domain?: bigint, value?: number);\n}\n\n";
    code += "export type AmcResult<T> = { ok: true; value: T } | { ok: false; error: AmcError };\n\n";
    if (wasm_has_feature(contract, kWasmFeatureSharedMemory)) {
        code += "export const AMC_WASM_SHARED_SPAN_FLAG_SHARED: number;\n";
        code +=
            "export interface AmcWasmSharedSpan {\n  offset: number;\n  len: number;\n  flags: number;\n  generation: "
            "number;\n}\n\n";
    }
    if (wasm_has_feature(contract, kWasmFeatureAsyncEvents)) {
        code += "export interface AmcWasmAsyncToken {\n  id: bigint;\n  flags: number;\n  reserved: number;\n}\n\n";
        code +=
            "export interface AmcWasmAsyncCompletion {\n  token: AmcWasmAsyncToken;\n  state: number;\n  status: "
            "number;\n  payload_offset: number;\n  payload_len: number;\n}\n\n";
        code +=
            "export interface AmcWasmEventEx {\n  event_id: number;\n  flags: number;\n  task_id: bigint;\n  state: "
            "number;\n  timeout_ms: number;\n  payload_offset: number;\n  payload_len: number;\n}\n\n";
    }
    for (const WasmType &type : contract.types) {
        const Type *abi_type = find_type(module, type.type_id);
        if (abi_type == nullptr) continue;
        code += fmt::format("export interface {} {{\n", js_ident(abi_type->name));
        for (const WasmField &field : type.fields) {
            const Shape shape = shape_of(module, field.type_id);
            if (shape.ts_type.empty()) continue;
            code += fmt::format("  {}: {};\n", js_ident(field.name), shape.ts_type);
        }
        code += "}\n\n";
    }
    code += "export interface AmcWasmTransport {\n  call(funcId: number, input: Uint8Array): Uint8Array;\n}\n\n";
    code += "export interface AmcWasm {\n";
    for (const WasmFunction &function : contract.functions) {
        const bool has_return = has_value_return(module, function);
        const std::string result = has_return ? shape_of(module, function.return_type).ts_type : "void";
        code += fmt::format("  {}(\n", js_method_name(function));
        for (size_t i = 0; i < function.parameters.size(); ++i)
            code += fmt::format("    arg{}: {},\n", i, shape_of(module, function.parameters[i]).ts_type);
        code += fmt::format("  ): AmcResult<{}>;\n", result);
    }
    code += "}\n\n";
    code += "export function createAmcWasm(transport: AmcWasmTransport): AmcWasm;\n";
    (void)options;
}

void emit_runtime(
    const ABIModule &module, const WasmContract &contract, const TypeScriptGuestOptions &options, std::string &code) {
    code += "// Generated by AMC. Do not edit.\n\n";
    code +=
        fmt::format("export const WASM_CONTRACT_ID = {};\n", js_string(hash128_contract_string(contract.contract_id)));
    code += fmt::format("export const WASM_PROFILE_VERSION = {};\n", contract.profile_version);
    code += fmt::format("export const WASM_CONTRACT_VERSION = {};\n", contract.contract_version);
    code += fmt::format("export const WASM_FEATURES_MASK = {};\n", wasm_features_mask(contract.features));
    code += fmt::format("export const WASM_GUEST_POINTER_BITS = {};\n", contract.guest_pointer_bits);
    code += "export const WASM_FEATURES = [";
    for (size_t i = 0; i < contract.features.size(); ++i) {
        if (i != 0) code += ", ";
        code += js_string(contract.features[i]);
    }
    code += "];\n\n";
    if (wasm_has_feature(contract, kWasmFeatureSharedMemory)) {
        code += "export const AMC_WASM_SHARED_SPAN_FLAG_SHARED = 1;\n\n";
        code += "export function sharedSpan(offset, len, generation) {\n";
        code += "  return { offset, len, flags: AMC_WASM_SHARED_SPAN_FLAG_SHARED, generation };\n}\n\n";
    }
    code += R"JS(const AMC_WASM_BUFFER_SIZE = 64 * 1024;
const textEncoder = new TextEncoder();

export class AmcError extends Error {
  constructor(domain = 0n, value = 0) {
    super(`amc error domain=0x${domain.toString(16)} value=${value}`);
    this.name = "AmcError";
    this.domain = domain;
    this.value = value;
  }
}

class Writer {
  constructor(capacity = AMC_WASM_BUFFER_SIZE) {
    this.buffer = new ArrayBuffer(capacity);
    this.bytes = new Uint8Array(this.buffer);
    this.view = new DataView(this.buffer);
    this.len = 0;
  }

  ensure(count) {
    if (this.len + count > this.bytes.length) throw new AmcError(0n, -1);
  }

  raw(value) {
    this.ensure(value.length);
    this.bytes.set(value, this.len);
    this.len += value.length;
  }

  u32(value) {
    this.ensure(4);
    this.view.setUint32(this.len, value >>> 0, true);
    this.len += 4;
  }

  i32(value) {
    this.ensure(4);
    this.view.setInt32(this.len, value | 0, true);
    this.len += 4;
  }

  u64(value) {
    this.ensure(8);
    this.view.setBigUint64(this.len, BigInt.asUintN(64, BigInt(value)), true);
    this.len += 8;
  }

  i64(value) {
    this.ensure(8);
    this.view.setBigInt64(this.len, BigInt.asIntN(64, BigInt(value)), true);
    this.len += 8;
  }

  f32(value) {
    this.ensure(4);
    this.view.setFloat32(this.len, value, true);
    this.len += 4;
  }

  f64(value) {
    this.ensure(8);
    this.view.setFloat64(this.len, value, true);
    this.len += 8;
  }

  bool(value) { this.i32(value ? 1 : 0); }

  string(value) {
    const bytes = textEncoder.encode(value);
    const offset = bytes.length === 0 ? 0 : this.len;
    this.u32(offset);
    this.u32(bytes.length);
    this.u32(0);
    this.u32(0);
    this.raw(bytes);
  }

  span(values, write) {
    const offset = values.length === 0 ? 0 : this.len;
    this.u32(offset);
    this.u32(values.length);
    for (const value of values) write(this, value);
  }

  finish() { return this.bytes.slice(0, this.len); }
}

class Reader {
  constructor(bytes) {
    this.bytes = bytes;
    this.view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    this.pos = 0;
  }

  take(count) {
    if (this.pos + count > this.bytes.length) throw new AmcError(0n, -2);
    const at = this.pos;
    this.pos += count;
    return at;
  }

  u32() { return this.view.getUint32(this.take(4), true); }
  i32() { return this.view.getInt32(this.take(4), true); }
  u64() { return this.view.getBigUint64(this.take(8), true); }
  i64() { return this.view.getBigInt64(this.take(8), true); }
  f32() { return this.view.getFloat32(this.take(4), true); }
  f64() { return this.view.getFloat64(this.take(8), true); }
  bool() {
    const value = this.i32();
    if (value !== 0 && value !== 1) throw new AmcError(0n, -3);
    return value === 1;
  }
}

)JS";

    for (const WasmType &type : contract.types) {
        const Type *abi_type = find_type(module, type.type_id);
        if (abi_type == nullptr) continue;
        const std::string name = js_ident(abi_type->name);
        code += fmt::format("function write_{}(w, value) {{\n", name);
        for (const WasmField &field : type.fields)
            emit_put(module, field.type_id, "value." + js_ident(field.name), code);
        code += "}\n\n";
        code += fmt::format("function read_{}(r) {{\n", name);
        code += "  return {\n";
        for (const WasmField &field : type.fields) {
            const Shape shape = shape_of(module, field.type_id);
            switch (shape.kind) {
                case CanonicalKind::BOOL:   code += fmt::format("    {}: r.bool(),\n", js_ident(field.name)); break;
                case CanonicalKind::I32:
                case CanonicalKind::ENUM:   code += fmt::format("    {}: r.i32(),\n", js_ident(field.name)); break;
                case CanonicalKind::I64:    code += fmt::format("    {}: r.i64(),\n", js_ident(field.name)); break;
                case CanonicalKind::F32:    code += fmt::format("    {}: r.f32(),\n", js_ident(field.name)); break;
                case CanonicalKind::F64:    code += fmt::format("    {}: r.f64(),\n", js_ident(field.name)); break;
                case CanonicalKind::HANDLE: code += fmt::format("    {}: r.u64(),\n", js_ident(field.name)); break;
                case CanonicalKind::RECORD:
                case CanonicalKind::ARRAY:
                case CanonicalKind::OPTIONAL:
                    code +=
                        fmt::format("    {}: read_{}(r),\n", js_ident(field.name), record_name(module, field.type_id));
                    break;
                default: break;
            }
        }
        code += "  };\n}\n\n";
    }

    code += "export function createAmcWasm(transport) {\n";
    code += "  if (!transport || typeof transport.call !== \"function\") {\n";
    code += "    throw new TypeError(\"transport.call(funcId, input) is required\");\n";
    code += "  }\n";
    code += "  const ok = (value) => ({ ok: true, value });\n";
    code +=
        "  const fail = (error) => ({ ok: false, error: error instanceof AmcError ? error : new AmcError(0n, -1) });\n";
    code += "  const invoke = (funcId, write) => {\n";
    code += "    const w = new Writer();\n";
    code += "    write(w);\n";
    code += "    const result = transport.call(funcId, w.finish());\n";
    code += "    if (!(result instanceof Uint8Array)) throw new AmcError(0n, -3);\n";
    code += "    return new Reader(result);\n";
    code += "  };\n";
    code += "  return {\n";
    for (uint32_t index = 0; index < contract.functions.size(); ++index) {
        const WasmFunction &function = contract.functions[index];
        code += fmt::format("    {}(\n", js_method_name(function));
        for (size_t i = 0; i < function.parameters.size(); ++i)
            code += fmt::format("      arg{},\n", i);
        code += "    ) {\n";
        code += "      try {\n";
        code += fmt::format("        const r = invoke({}, (w) => {{\n", index);
        for (size_t i = 0; i < function.parameters.size(); ++i)
            emit_put(module, function.parameters[i], fmt::format("arg{}", i), code);
        code += "        });\n";
        if (!has_value_return(module, function)) {
            code += "        return ok(undefined);\n";
        } else {
            const Shape shape = shape_of(module, function.return_type);
            if (shape.kind == CanonicalKind::RECORD) {
                code += fmt::format("        return ok(read_{}(r));\n", record_name(module, function.return_type));
            } else {
                switch (shape.kind) {
                    case CanonicalKind::BOOL:   code += "        return ok(r.bool());\n"; break;
                    case CanonicalKind::I32:
                    case CanonicalKind::ENUM:   code += "        return ok(r.i32());\n"; break;
                    case CanonicalKind::I64:    code += "        return ok(r.i64());\n"; break;
                    case CanonicalKind::F32:    code += "        return ok(r.f32());\n"; break;
                    case CanonicalKind::F64:    code += "        return ok(r.f64());\n"; break;
                    case CanonicalKind::HANDLE: code += "        return ok(r.u64());\n"; break;
                    default:                    code += "        return ok(undefined);\n"; break;
                }
            }
        }
        code += "      } catch (error) {\n        return fail(error);\n      }\n    },\n";
    }
    code += "  };\n}\n";
}

}   // namespace

bool generate_typescript_guest(const ABIModule &module, const WasmContract &contract,
    const TypeScriptGuestOptions &options, TypeScriptGuestFiles &files, std::string &error) {
    error.clear();
    files.types.clear();
    files.runtime.clear();
    files.package_json.clear();

    for (const WasmFunction &function : contract.functions) {
        for (const Hash128 parameter : function.parameters) {
            if (shape_of(module, parameter).ts_type.empty()) {
                error = fmt::format("TypeScript guest generator: parameter of '{}' is not WASM-safe", function.name);
                return false;
            }
        }
        if (!(function.return_type == Hash128{})) {
            const Shape shape = shape_of(module, function.return_type);
            if (shape.ts_type.empty()) {
                error = fmt::format("TypeScript guest generator: return of '{}' is not WASM-safe", function.name);
                return false;
            }
            if (shape.kind == CanonicalKind::STRING || shape.kind == CanonicalKind::SPAN) {
                error = fmt::format(
                    "TypeScript guest generator: '{}' returns a borrowed view, which v1 rejects", function.name);
                return false;
            }
        }
    }

    emit_types(module, contract, options, files.types);
    emit_runtime(module, contract, options, files.runtime);
    files.package_json = fmt::format(
        "{{\n  \"name\": \"{}\",\n  \"version\": \"{}\",\n  \"private\": true,\n  \"type\": \"module\"\n}}\n",
        options.module_name, options.package_version);
    return true;
}

}   // namespace skl::amc::lang::wasm

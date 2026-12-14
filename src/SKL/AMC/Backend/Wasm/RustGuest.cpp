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
#include "SKL/AMC/Backend/Wasm/RustGuest.h"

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

const WasmType *find_wasm_type(const WasmContract &contract, Hash128 id) {
    for (const auto &type : contract.types)
        if (type.type_id == id) return &type;
    return nullptr;
}

bool is_rust_keyword(std::string_view name) {
    static constexpr std::array<std::string_view, 51> keywords = {"as", "break", "const", "continue", "crate", "else",
        "enum", "extern", "false", "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod", "move", "mut", "pub",
        "ref", "return", "self", "Self", "static", "struct", "super", "trait", "true", "type", "unsafe", "use", "where",
        "while", "async", "await", "dyn", "abstract", "become", "box", "do", "final", "macro", "override", "priv",
        "typeof", "unsized", "virtual", "yield", "try"};
    return std::find(keywords.begin(), keywords.end(), name) != keywords.end();
}

std::string rust_ident(std::string_view name) {
    std::string result;
    result.reserve(name.size() + 1);
    for (const char c : name)
        result += (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_';
    if (result.empty()) result = "value";
    if (std::isdigit(static_cast<unsigned char>(result[0]))) result.insert(result.begin(), '_');
    if (is_rust_keyword(result)) result += '_';
    return result;
}

std::string rust_string(std::string_view value) {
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
    std::string rust;
    Hash128 element{};
    uint32_t count = 0;
};

Shape shape_of(const ABIModule &module, Hash128 id) {
    const CanonicalType canonical = canonical_type(module, id);
    Shape shape;
    shape.kind = canonical.kind;
    shape.element = canonical.element;
    switch (canonical.kind) {
        case CanonicalKind::VOID:   shape.rust = "()"; break;
        case CanonicalKind::BOOL:   shape.rust = "bool"; break;
        case CanonicalKind::I32:    shape.rust = "i32"; break;
        case CanonicalKind::I64:    shape.rust = "i64"; break;
        case CanonicalKind::F32:    shape.rust = "f32"; break;
        case CanonicalKind::F64:    shape.rust = "f64"; break;
        case CanonicalKind::ENUM:   shape.rust = "i32"; break;
        case CanonicalKind::HANDLE: shape.rust = "u64"; break;
        case CanonicalKind::STRING: shape.rust = "String"; break;
        case CanonicalKind::SPAN:   shape.rust = "Vec"; break;
        case CanonicalKind::RECORD: {
            const Type *type = find_type(module, id);
            shape.rust = type != nullptr ? rust_ident(type->name) : "Record";
            break;
        }
        case CanonicalKind::ARRAY: {
            const Shape element = shape_of(module, canonical.element);
            if (!element.rust.empty()) shape.rust = fmt::format("[{}; {}]", element.rust, canonical.count);
            shape.element = canonical.element;
            shape.count = canonical.count;
            break;
        }
        case CanonicalKind::OPTIONAL: {
            const Shape element = shape_of(module, canonical.element);
            if (!element.rust.empty()) shape.rust = fmt::format("Option<{}>", element.rust);
            shape.element = canonical.element;
            break;
        }
        default: shape.rust.clear(); break;
    }
    return shape;
}

std::string element_type(const ABIModule &module, Hash128 element) { return shape_of(module, element).rust; }

std::string param_type(const ABIModule &module, Hash128 id) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::STRING: return "&str";
        case CanonicalKind::SPAN:   return "&[" + element_type(module, shape.element) + "]";
        default:                    return shape.rust;
    }
}

std::string return_type(const ABIModule &module, Hash128 id) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::STRING: return "String";
        case CanonicalKind::SPAN:   return "Vec<" + element_type(module, shape.element) + ">";
        default:                    return shape.rust;
    }
}

std::string put_function(const ABIModule &module, Hash128 id) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::BOOL:   return "put_bool";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   return "put_i32";
        case CanonicalKind::I64:    return "put_i64";
        case CanonicalKind::F32:    return "put_f32";
        case CanonicalKind::F64:    return "put_f64";
        case CanonicalKind::HANDLE: return "put_u64";
        case CanonicalKind::STRING: return "put_string";
        case CanonicalKind::RECORD: return "put_" + shape.rust;
        default:                    return {};
    }
}

std::string read_function(const ABIModule &module, Hash128 id) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::BOOL:   return "read_bool";
        case CanonicalKind::I32:
        case CanonicalKind::ENUM:   return "read_i32";
        case CanonicalKind::I64:    return "read_i64";
        case CanonicalKind::F32:    return "read_f32";
        case CanonicalKind::F64:    return "read_f64";
        case CanonicalKind::HANDLE: return "read_u64";
        case CanonicalKind::STRING: return "read_string";
        case CanonicalKind::RECORD: return "read_" + shape.rust;
        default:                    return {};
    }
}

void put_line(std::string &code, int indent, std::string_view text) {
    code.append(static_cast<size_t>(indent) * 4, ' ');
    code += text;
    code += '\n';
}

void emit_encode(const ABIModule &module, Hash128 id, const std::string &value, const std::string &out, int indent,
    std::string &code) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::VOID:   break;
        case CanonicalKind::STRING: put_line(code, indent, fmt::format("put_string({}, {});", out, value)); break;
        case CanonicalKind::SPAN:   {
            const std::string element = element_type(module, shape.element);
            const std::string encode = put_function(module, shape.element);
            put_line(code, indent, fmt::format("put_span({}, {}, {});", out, value, encode));
            break;
        }
        case CanonicalKind::RECORD:
            put_line(code, indent, fmt::format("put_{}({}, {});", shape.rust, out, value));
            break;
        case CanonicalKind::ARRAY: {
            const std::string encode = put_function(module, shape.element);
            put_line(code, indent, fmt::format("put_array({}, &{}, {}, {});", out, value, shape.count, encode));
            break;
        }
        case CanonicalKind::OPTIONAL: {
            const CanonicalType element = canonical_type(module, shape.element);
            const std::string encode = put_function(module, shape.element);
            put_line(code, indent, fmt::format("put_optional({}, {}, {}, {});", out, value, element.size, encode));
            break;
        }
        default: put_line(code, indent, fmt::format("{}({}, {});", put_function(module, id), out, value)); break;
    }
}

std::string decode_expression(const ABIModule &module, Hash128 id, const std::string &reader) {
    const Shape shape = shape_of(module, id);
    switch (shape.kind) {
        case CanonicalKind::VOID:   return "()";
        case CanonicalKind::STRING: return fmt::format("{}.string()?", reader);
        case CanonicalKind::SPAN:
            return fmt::format("read_span({}, {})?", reader, read_function(module, shape.element));
        case CanonicalKind::RECORD: return fmt::format("read_{}({})?", shape.rust, reader);
        case CanonicalKind::ARRAY:
            return fmt::format("read_array({}, {}, {})?.try_into().map_err(|_| bridge_error(-2))?", reader, shape.count,
                read_function(module, shape.element));
        case CanonicalKind::OPTIONAL: {
            const CanonicalType element = canonical_type(module, shape.element);
            return fmt::format(
                "read_optional({}, {}, {})?", reader, element.size, read_function(module, shape.element));
        }
        default: return fmt::format("{}({})?", read_function(module, id), reader);
    }
}

void emit_record(const ABIModule &module, const WasmContract &contract, const WasmType &type, std::string &code,
    std::string &error) {
    (void)contract;
    const Type *abi_type = find_type(module, type.type_id);
    if (abi_type == nullptr) {
        error = "guest generator: record type is not in the ABI module";
        return;
    }
    const std::string name = rust_ident(abi_type->name);

    code += "\n#[repr(C)]\n#[derive(Clone, Copy, Debug, Default, PartialEq)]\n";
    code += fmt::format("pub struct {} {{\n", name);
    for (const WasmField &field : type.fields) {
        const Shape shape = shape_of(module, field.type_id);
        if (shape.rust.empty()) {
            error = fmt::format("guest generator: record '{}' field '{}' is not WASM-safe", abi_type->name, field.name);
            return;
        }
        code += fmt::format("    pub {}: {},\n", rust_ident(field.name), shape.rust);
    }
    code += "}\n\n";

    code += fmt::format("fn put_{}(out: &mut Vec<u8>, value: {}) {{\n", name, name);
    for (const WasmField &field : type.fields)
        emit_encode(module, field.type_id, fmt::format("value.{}", rust_ident(field.name)), "out", 1, code);
    code += "}\n\n";

    code += fmt::format("fn read_{}(reader: &mut Reader) -> AmcResult<{}> {{\n", name, name);
    code += fmt::format("    Ok({} {{\n", name);
    for (const WasmField &field : type.fields) {
        const std::string value = decode_expression(module, field.type_id, "reader");
        code += fmt::format("        {}: {},\n", rust_ident(field.name), value);
    }
    code += "    })\n}\n";
}

void emit_function(const ABIModule &module, const WasmFunction &function, uint32_t function_id, std::string &code,
    std::string &error) {
    const std::string name = rust_ident(function.name);
    std::string parameters;
    for (size_t i = 0; i < function.parameters.size(); ++i) {
        if (i != 0) parameters += ", ";
        parameters += fmt::format("arg{}: {}", i, param_type(module, function.parameters[i]));
    }
    const std::string result =
        function.return_type == Hash128{} ? std::string("()") : return_type(module, function.return_type);
    code += fmt::format("\npub fn {}({}) -> AmcResult<{}> {{\n", name, parameters, result);

    if (function.parameters.empty()) {
        code += "    let input: Vec<u8> = Vec::new();\n";
    } else {
        code += "    let mut input = Vec::new();\n";
        for (size_t i = 0; i < function.parameters.size(); ++i)
            emit_encode(module, function.parameters[i], fmt::format("arg{}", i), "&mut input", 1, code);
    }

    if (function.return_type == Hash128{}) {
        code += fmt::format("    let _ = call({}, &input)?;\n", function_id);
        code += "    Ok(())\n";
    } else {
        code += fmt::format("    let output = call({}, &input)?;\n", function_id);
        code += "    let mut reader = Reader::new(&output);\n";
        const std::string value = decode_expression(module, function.return_type, "&mut reader");
        code += fmt::format("    Ok({})\n", value);
    }
    code += "}\n";
    if (!error.empty()) return;
}

std::string cargo_toml(const RustGuestOptions &options) {
    return fmt::format(R"TOML([package]
name = "{}"
version = "{}"
edition = "2021"

[lib]
path = "amc_wasm.rs"
crate-type = ["cdylib", "rlib"]
)TOML",
        options.crate_name, options.crate_version);
}

}   // namespace

bool generate_rust_guest(const ABIModule &module, const WasmContract &contract, const RustGuestOptions &options,
    RustGuestFiles &files, std::string &error) {
    error.clear();
    files.lib_rs.clear();
    files.cargo_toml = cargo_toml(options);

    std::string &code = files.lib_rs;
    code += "// Generated by AMC. Do not edit.\n";
    code +=
        "#![allow(non_camel_case_types, non_snake_case, non_upper_case_globals, dead_code, unused_imports, "
        "unsafe_code)]\n\n";
    code += "use std::string::String;\nuse std::vec::Vec;\n\n";
    code += fmt::format(
        "pub const WASM_CONTRACT_ID: &str = {};\n", rust_string(hash128_contract_string(contract.contract_id)));
    code += fmt::format("pub const WASM_PROFILE_VERSION: u32 = {};\n", contract.profile_version);
    code += fmt::format("pub const WASM_CONTRACT_VERSION: u32 = {};\n\n", contract.contract_version);
    code += fmt::format("pub const WASM_FEATURES_MASK: u32 = {};\n", wasm_features_mask(contract.features));
    code += fmt::format("pub const WASM_GUEST_POINTER_BITS: u32 = {};\n", contract.guest_pointer_bits);
    code += "pub const WASM_FEATURES: &[&str] = &[";
    for (size_t i = 0; i < contract.features.size(); ++i) {
        if (i != 0) code += ", ";
        code += rust_string(contract.features[i]);
    }
    code += "];\n\n";

    if (wasm_has_feature(contract, kWasmFeatureSharedMemory)) {
        code += R"RUST(pub const AMC_WASM_SHARED_SPAN_FLAG_SHARED: u32 = 1;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct AmcWasmSharedSpan {
    pub offset: u32,
    pub len: u32,
    pub flags: u32,
    pub generation: u32,
}

impl AmcWasmSharedSpan {
    pub fn shared(offset: u32, len: u32, generation: u32) -> Self {
        Self { offset, len, flags: AMC_WASM_SHARED_SPAN_FLAG_SHARED, generation }
    }
}

)RUST";
    }

    if (wasm_has_feature(contract, kWasmFeatureAsyncEvents)) {
        code += R"RUST(#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct AmcWasmAsyncToken {
    pub id: u64,
    pub flags: u32,
    pub reserved: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct AmcWasmAsyncCompletion {
    pub token: AmcWasmAsyncToken,
    pub state: u32,
    pub status: u32,
    pub payload_offset: u32,
    pub payload_len: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct AmcWasmEventEx {
    pub event_id: u32,
    pub flags: u32,
    pub task_id: u64,
    pub state: u32,
    pub timeout_ms: u32,
    pub payload_offset: u32,
    pub payload_len: u32,
}

)RUST";
    }

    code += R"RUST(#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct AmcError {
    pub domain: u64,
    pub value: i32,
}

impl core::fmt::Display for AmcError {
    fn fmt(&self, formatter: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        write!(formatter, "amc error domain={:#x} value={}", self.domain, self.value)
    }
}

impl std::error::Error for AmcError {}

pub type AmcResult<T> = Result<T, AmcError>;

#[repr(C)]
struct AmcWasmError {
    domain: u64,
    value: i32,
    reserved: u32,
}

#[link(wasm_import_module = "env")]
extern "C" {
    fn amc_wasm_call(func_id: u32, in_ptr: u32, in_len: u32, out_ptr: u32, out_cap: u32, out_len_ptr: u32,
        err_ptr: u32) -> i32;
    fn amc_wasm_release(handle: u64) -> i32;
    fn amc_wasm_capability(name_ptr: u32, name_len: u32) -> i32;
}

fn bridge_error(value: i32) -> AmcError { AmcError { domain: 0, value } }

fn call(func_id: u32, input: &[u8]) -> AmcResult<Vec<u8>> {
    let mut output = vec![0u8; 64 * 1024];
    let mut output_len: u32 = 0;
    let mut error = AmcWasmError { domain: 0, value: 0, reserved: 0 };
    let status = unsafe {
        amc_wasm_call(
            func_id,
            input.as_ptr() as u32,
            input.len() as u32,
            output.as_mut_ptr() as u32,
            output.len() as u32,
            &mut output_len as *mut u32 as u32,
            &mut error as *mut AmcWasmError as u32,
        )
    };
    if status != 0 {
        return Err(AmcError { domain: error.domain, value: error.value });
    }
    if output_len as usize > output.len() {
        return Err(bridge_error(-1));
    }
    output.truncate(output_len as usize);
    Ok(output)
}

pub fn release_handle(handle: u64) -> AmcResult<()> {
    let status = unsafe { amc_wasm_release(handle) };
    if status == 0 { Ok(()) } else { Err(bridge_error(status)) }
}

pub fn has_capability(name: &str) -> bool {
    unsafe { amc_wasm_capability(name.as_ptr() as u32, name.len() as u32) == 0 }
}

fn put_u32(out: &mut Vec<u8>, value: u32) { out.extend_from_slice(&value.to_le_bytes()); }
fn put_i32(out: &mut Vec<u8>, value: i32) { out.extend_from_slice(&value.to_le_bytes()); }
fn put_u64(out: &mut Vec<u8>, value: u64) { out.extend_from_slice(&value.to_le_bytes()); }
fn put_i64(out: &mut Vec<u8>, value: i64) { out.extend_from_slice(&value.to_le_bytes()); }
fn put_f32(out: &mut Vec<u8>, value: f32) { out.extend_from_slice(&value.to_le_bytes()); }
fn put_f64(out: &mut Vec<u8>, value: f64) { out.extend_from_slice(&value.to_le_bytes()); }
fn put_bool(out: &mut Vec<u8>, value: bool) { put_i32(out, if value { 1 } else { 0 }); }

fn put_string(out: &mut Vec<u8>, value: &str) {
    let offset = if value.is_empty() { 0 } else { out.len() as u32 };
    put_u32(out, offset);
    put_u32(out, value.len() as u32);
    put_u32(out, 0);
    put_u32(out, 0);
    if !value.is_empty() { out.extend_from_slice(value.as_bytes()); }
}

fn put_span<T: Copy>(out: &mut Vec<u8>, values: &[T], encode: fn(&mut Vec<u8>, T)) {
    let offset = if values.is_empty() { 0 } else { out.len() as u32 };
    put_u32(out, offset);
    put_u32(out, values.len() as u32);
    for value in values { encode(out, *value); }
}

pub struct Reader<'a> {
    data: &'a [u8],
    pos: usize,
}

impl<'a> Reader<'a> {
    pub fn new(data: &'a [u8]) -> Self { Self { data, pos: 0 } }

    fn at(data: &'a [u8], pos: usize) -> AmcResult<Self> {
        if pos > data.len() { return Err(bridge_error(-2)); }
        Ok(Self { data, pos })
    }

    fn take(&mut self, len: usize) -> AmcResult<&'a [u8]> {
        let end = self.pos.checked_add(len).ok_or_else(|| bridge_error(-2))?;
        if end > self.data.len() { return Err(bridge_error(-2)); }
        let slice = &self.data[self.pos..end];
        self.pos = end;
        Ok(slice)
    }

    fn skip(&mut self, len: usize) -> AmcResult<()> {
        let _ = self.take(len)?;
        Ok(())
    }

    fn u32(&mut self) -> AmcResult<u32> {
        let bytes = self.take(4)?;
        Ok(u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]))
    }

    fn i32(&mut self) -> AmcResult<i32> {
        let bytes = self.take(4)?;
        Ok(i32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]))
    }

    fn u64(&mut self) -> AmcResult<u64> {
        let bytes = self.take(8)?;
        Ok(u64::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7]]))
    }

    fn i64(&mut self) -> AmcResult<i64> {
        let bytes = self.take(8)?;
        Ok(i64::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7]]))
    }

    fn f32(&mut self) -> AmcResult<f32> {
        let bytes = self.take(4)?;
        Ok(f32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]))
    }

    fn f64(&mut self) -> AmcResult<f64> {
        let bytes = self.take(8)?;
        Ok(f64::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7]]))
    }

    fn bool(&mut self) -> AmcResult<bool> {
        match self.i32()? {
            0 => Ok(false),
            1 => Ok(true),
            _ => Err(bridge_error(-3)),
        }
    }

    fn string(&mut self) -> AmcResult<String> {
        let offset = self.u32()?;
        let len = self.u32()?;
        let encoding = self.u32()?;
        let flags = self.u32()?;
        if encoding != 0 || flags != 0 { return Err(bridge_error(-4)); }
        if len == 0 {
            if offset != 0 { return Err(bridge_error(-5)); }
            return Ok(String::new());
        }
        let start = offset as usize;
        let end = start.checked_add(len as usize).ok_or_else(|| bridge_error(-5))?;
        if end > self.data.len() { return Err(bridge_error(-5)); }
        String::from_utf8(self.data[start..end].to_vec()).map_err(|_| bridge_error(-6))
    }
}

fn read_bool(reader: &mut Reader) -> AmcResult<bool> { reader.bool() }
fn read_i32(reader: &mut Reader) -> AmcResult<i32> { reader.i32() }
fn read_i64(reader: &mut Reader) -> AmcResult<i64> { reader.i64() }
fn read_f32(reader: &mut Reader) -> AmcResult<f32> { reader.f32() }
fn read_f64(reader: &mut Reader) -> AmcResult<f64> { reader.f64() }
fn read_u64(reader: &mut Reader) -> AmcResult<u64> { reader.u64() }
fn read_string(reader: &mut Reader) -> AmcResult<String> { reader.string() }

fn read_span<T>(reader: &mut Reader, decode: fn(&mut Reader) -> AmcResult<T>) -> AmcResult<Vec<T>> {
    let offset = reader.u32()?;
    let len = reader.u32()?;
    if len == 0 {
        if offset != 0 { return Err(bridge_error(-5)); }
        return Ok(Vec::new());
    }
    let mut sub = Reader::at(reader.data, offset as usize)?;
    let mut values = Vec::with_capacity(len as usize);
    for _ in 0..len { values.push(decode(&mut sub)?); }
    Ok(values)
}

fn put_array<T: Copy>(out: &mut Vec<u8>, values: &[T], count: usize, encode: fn(&mut Vec<u8>, T)) {
    for value in values.iter().take(count) { encode(out, *value); }
}

fn put_optional<T: Copy>(out: &mut Vec<u8>, value: Option<T>, element_size: usize,
    encode: fn(&mut Vec<u8>, T)) {
    match value {
        Some(value) => { put_u32(out, 1); put_u32(out, 0); encode(out, value); }
        None => { put_u32(out, 0); put_u32(out, 0); out.resize(out.len() + element_size, 0); }
    }
}

fn read_array<T>(reader: &mut Reader, count: usize,
    decode: fn(&mut Reader) -> AmcResult<T>) -> AmcResult<Vec<T>> {
    let mut values = Vec::with_capacity(count);
    for _ in 0..count { values.push(decode(reader)?); }
    Ok(values)
}

fn read_optional<T>(reader: &mut Reader, element_size: usize,
    decode: fn(&mut Reader) -> AmcResult<T>) -> AmcResult<Option<T>> {
    let discriminant = reader.u32()?;
    let reserved = reader.u32()?;
    if reserved != 0 { return Err(bridge_error(-7)); }
    match discriminant {
        0 => { reader.skip(element_size)?; Ok(None) }
        1 => Ok(Some(decode(reader)?)),
        _ => Err(bridge_error(-7)),
    }
}

)RUST";

    for (uint32_t index = 0; index < contract.functions.size(); ++index) {
        const WasmFunction &function = contract.functions[index];
        code += fmt::format(
            "pub const FUNC_{}: u32 = {};\n",
            [&] {
                std::string upper;
                for (const char c : function.name)
                    upper += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A')
                                                    : (std::isalnum(static_cast<unsigned char>(c)) ? c : '_');
                return upper;
            }(),
            index);
    }

    for (const WasmType &type : contract.types) {
        emit_record(module, contract, type, code, error);
        if (!error.empty()) return false;
    }

    for (uint32_t index = 0; index < contract.functions.size(); ++index) {
        emit_function(module, contract.functions[index], index, code, error);
        if (!error.empty()) return false;
    }

    code += R"RUST(
#[no_mangle]
pub extern "C" fn on_event(event_id: u32, payload_ptr: u32, payload_len: u32) -> i32 {
    let _ = (event_id, payload_ptr, payload_len);
    0
}
)RUST";

    if (wasm_has_feature(contract, kWasmFeatureAsyncEvents)) {
        code += R"RUST(
#[no_mangle]
pub extern "C" fn abix_wasm_on_event_ex(event_ptr: u32) -> i32 {
    let _ = event_ptr;
    0
}

#[no_mangle]
pub extern "C" fn abix_wasm_on_async(completion_ptr: u32) -> i32 {
    let _ = completion_ptr;
    0
}

#[no_mangle]
pub extern "C" fn abix_wasm_on_cancel(task_id: u64) -> i32 {
    let _ = task_id;
    0
}
)RUST";
    }
    return true;
}

}   // namespace skl::amc::lang::wasm

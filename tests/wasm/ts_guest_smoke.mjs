#!/usr/bin/env node
// Host-side smoke for the generated TypeScript/JavaScript helper.
//
// The helper is transport-agnostic: this script injects a fake bridge that
// implements `wasm_add` and `wasm_make_point`, then checks the canonical
// encode/decode and EPCD result shape.

const modulePath = process.argv[2];
if (!modulePath) {
  console.error("usage: ts_guest_smoke.mjs <amc_wasm.js>");
  process.exit(2);
}

const { createAmcWasm, AmcError, WASM_CONTRACT_ID, WASM_FEATURES } = await import(modulePath);

const errorDomain = 0x1003000000000001n;
const errorValue = 7;

function encodeI32(value) {
  const bytes = new Uint8Array(4);
  new DataView(bytes.buffer).setInt32(0, value, true);
  return bytes;
}

function readI32(bytes, offset) {
  return new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength).getInt32(offset, true);
}

function transportCall(funcId, input) {
  if (funcId === 0) {
    const a = readI32(input, 0);
    const b = readI32(input, 4);
    if (a < 0) throw new AmcError(errorDomain, errorValue);
    return encodeI32(a + b);
  }
  if (funcId === 1) {
    const out = new Uint8Array(8);
    const view = new DataView(out.buffer);
    view.setInt32(0, readI32(input, 0), true);
    view.setInt32(4, readI32(input, 4), true);
    return out;
  }
  throw new AmcError(0n, 2);
}

let failures = 0;
function check(condition, message) {
  if (condition) {
    console.log(`  [PASS] ${message}`);
  } else {
    failures += 1;
    console.error(`  [FAIL] ${message}`);
  }
}

check(WASM_CONTRACT_ID.startsWith("0x"), "contract id is exported");
check(Array.isArray(WASM_FEATURES) && WASM_FEATURES.includes("copy-in-out"), "features are exported");

const api = createAmcWasm({ call: transportCall });
const sum = api.wasm_add(2, 3);
check(sum.ok && sum.value === 5, "scalar call encodes and decodes");
const point = api.wasm_make_point(4, 7);
check(point.ok && point.value.x === 4 && point.value.y === 7, "record call decodes fields");
const error = api.wasm_add(-1, 0);
check(!error.ok && error.error.domain === errorDomain && error.error.value === errorValue, "EPCD error propagates");

const empty = createAmcWasm({ call() { throw new AmcError(0n, 9); } });
check(!empty.wasm_add(1, 2).ok, "transport errors become failed results");

if (failures !== 0) {
  console.error(`ts guest smoke: ${failures} failure(s)`);
  process.exit(1);
}
console.log("ts guest smoke: ok");

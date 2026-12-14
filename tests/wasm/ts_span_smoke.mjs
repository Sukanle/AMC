#!/usr/bin/env node
// Span/void smoke for the generated TypeScript/JavaScript helper.

const modulePath = process.argv[2];
if (!modulePath) {
  console.error("usage: ts_span_smoke.mjs <amc_wasm.js>");
  process.exit(2);
}

const { createAmcWasm } = await import(modulePath);

function encodeI32(value) {
  const bytes = new Uint8Array(4);
  new DataView(bytes.buffer).setInt32(0, value, true);
  return bytes;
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

const transport = {
  call(funcId, input) {
    if (funcId === 0) return new Uint8Array(0);
    if (funcId === 1) {
      const view = new DataView(input.buffer, input.byteOffset, input.byteLength);
      const offset = view.getUint32(0, true);
      const length = view.getUint32(4, true);
      let sum = 0;
      for (let i = 0; i < length; i += 1) sum += view.getInt32(8 + offset + i * 4, true);
      return encodeI32(sum);
    }
    throw new Error(`unexpected function ${funcId}`);
  },
};

const api = createAmcWasm(transport);
const reset = api.wasm_reset();
check(reset.ok && reset.value === undefined, "void call succeeds");
const sum = api.wasm_sum([1, 2, 3]);
check(sum.ok && sum.value === 6, "span parameter encodes elements");
const empty = api.wasm_sum([]);
check(empty.ok && empty.value === 0, "empty span uses a zero offset");

if (failures !== 0) {
  console.error(`ts span smoke: ${failures} failure(s)`);
  process.exit(1);
}
console.log("ts span smoke: ok");

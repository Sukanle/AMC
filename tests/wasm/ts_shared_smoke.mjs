#!/usr/bin/env node
// Shared-span record smoke for the generated TypeScript/JavaScript helper.

const modulePath = process.argv[2];
if (!modulePath) {
  console.error("usage: ts_shared_smoke.mjs <amc_wasm.js>");
  process.exit(2);
}

const { createAmcWasm, sharedSpan, AMC_WASM_SHARED_SPAN_FLAG_SHARED } = await import(modulePath);

let failures = 0;
function check(condition, message) {
  if (condition) {
    console.log(`  [PASS] ${message}`);
  } else {
    failures += 1;
    console.error(`  [FAIL] ${message}`);
  }
}

function encodeI32(value) {
  const bytes = new Uint8Array(4);
  new DataView(bytes.buffer).setInt32(0, value, true);
  return bytes;
}

const transport = {
  call(funcId, input) {
    if (funcId !== 0) throw new Error(`unexpected function ${funcId}`);
    const view = new DataView(input.buffer, input.byteOffset, input.byteLength);
    check(view.getUint32(8, true) === AMC_WASM_SHARED_SPAN_FLAG_SHARED, "shared flag is encoded");
    return encodeI32(view.getUint32(4, true));
  },
};

const api = createAmcWasm(transport);
const span = sharedSpan(0, 42, 3);
check(span.flags === AMC_WASM_SHARED_SPAN_FLAG_SHARED && span.generation === 3, "sharedSpan factory");
const result = api.wasm_shared_sum(span);
check(result.ok && result.value === 42, "shared-span record is encoded");

if (failures !== 0) {
  console.error(`ts shared smoke: ${failures} failure(s)`);
  process.exit(1);
}
console.log("ts shared smoke: ok");

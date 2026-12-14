#!/usr/bin/env node
// Nested-record / fixed-array / optional smoke for the TS/JS helper.

const modulePath = process.argv[2];
if (!modulePath) {
  console.error("usage: ts_records_smoke.mjs <amc_wasm.js>");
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

// Outer.native layout after canonical packing:
//   Inner {a,b} (8) + int[3] (12) + optional {tag,reserved,value} (12).
const transport = {
  call(funcId, input) {
    if (funcId !== 0) throw new Error(`unexpected function ${funcId}`);
    const view = new DataView(input.buffer, input.byteOffset, input.byteLength);
    let sum = 0;
    for (const index of [0, 1, 2, 3, 4, 7]) sum += view.getInt32(index * 4, true);
    return encodeI32(sum);
  },
};

const api = createAmcWasm(transport);
const outer = {
  inner: { a: 1, b: 2 },
  values: { _0_: 3, _1_: 4, _2_: 5 },
  maybe: { discriminant: 1, reserved: 0, value: 6 },
};
const result = api.wasm_outer_sum(outer);
check(result.ok && result.value === 21, "nested record, fixed array and optional encode");

if (failures !== 0) {
  console.error(`ts records smoke: ${failures} failure(s)`);
  process.exit(1);
}
console.log("ts records smoke: ok");

#!/usr/bin/env node
// Host-side smoke for the generated wasm32 Rust guest.
//
// The guest exports `amc_smoke` (added by tests/cli/wasm_guest_test.py). The
// host implements the three bridge imports and checks the guest's canonical
// encode/decode and EPCD error mapping.

const fs = require("fs");

const path = process.argv[2];
const exportName = process.argv[3] || "amc_smoke";
if (!path) {
  console.error("usage: guest_smoke.js <guest.wasm> [export-name]");
  process.exit(2);
}

const bytes = fs.readFileSync(path);
const errorDomain = 0x1003000000000001n;
const errorValue = 7;
let instance = null;

WebAssembly.instantiate(bytes, {
  env: {
    amc_wasm_call(funcId, inPtr, inLen, outPtr, outCap, outLenPtr, errPtr) {
      const view = new DataView(instance.exports.memory.buffer);
      const a = view.getInt32(inPtr, true);
      const b = view.getInt32(inPtr + 4, true);
      if (funcId === 0) {
        if (a < 0) {
          view.setBigUint64(errPtr, errorDomain, true);
          view.setInt32(errPtr + 8, errorValue, true);
          view.setUint32(errPtr + 12, 0, true);
          return 1;
        }
        view.setInt32(outPtr, a + b, true);
        view.setUint32(outLenPtr, 4, true);
        return 0;
      }
      if (funcId === 1) {
        view.setInt32(outPtr, a, true);
        view.setInt32(outPtr + 4, b, true);
        view.setUint32(outLenPtr, 8, true);
        return 0;
      }
      return 2;
    },
    amc_wasm_release(handle) {
      return BigInt(handle) === 42n ? 0 : 1;
    },
    amc_wasm_capability(ptr, len) {
      const view = new DataView(instance.exports.memory.buffer);
      const name = Buffer.from(view.buffer, ptr, len).toString("utf8");
      return name === "world.read" ? 0 : 1;
    },
    abort(messagePtr, fileNamePtr, line, column) {
      const view = new DataView(instance.exports.memory.buffer);
      const read = (ptr) => {
        if (ptr === 0) return "<unknown>";
        const bytes = new Uint8Array(view.buffer, ptr);
        const end = bytes.indexOf(0);
        return Buffer.from(bytes.subarray(0, end < 0 ? bytes.length : end)).toString("utf8");
      };
      throw new Error(`wasm abort: ${read(messagePtr)} (${read(fileNamePtr)}:${line}:${column})`);
    },
  },
}).then(({ instance: wasmInstance }) => {
  instance = wasmInstance;
  const failures = instance.exports[exportName]();
  if (failures !== 0) {
    console.error(`${exportName} failed with bitmask ${failures}`);
    process.exit(1);
  }
  if (instance.exports.on_event(1, 0, 0) !== 0) {
    console.error("on_event returned non-zero");
    process.exit(1);
  }
  console.log("guest smoke: ok");
}).catch((error) => {
  console.error(error);
  process.exit(1);
});

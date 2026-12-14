#pragma once
#include <stdint.h>

struct WasmNode {
    int32_t value;
};

// A host pointer has no WASM canonical form; the classifier must reject it and
// point at WasmNode's declaration when the artifact recorded one.
extern "C" int32_t wasm_bad(WasmNode *node);

#pragma once
#include <stdint.h>

struct WasmPoint {
    int32_t x;
    int32_t y;
};

extern "C" int32_t wasm_add(int32_t a, int32_t b);
extern "C" WasmPoint wasm_make_point(int32_t x, int32_t y);
extern "C" int32_t wasm_extra(int32_t value);

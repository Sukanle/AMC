#pragma once
#include <stdint.h>

struct abix_span_i32 {
    const int32_t *data;
    uint32_t len;
};

extern "C" int32_t wasm_sum(abix_span_i32 values);
extern "C" void wasm_reset();

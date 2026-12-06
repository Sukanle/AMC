#pragma once
#include <stdint.h>

#include "SKL/ABIX/CABI/STD/String.h"

// Borrowed UTF-8 string parameter. The guest SDK copies it into the canonical
// region; the host bridge validates the encoding and bounds.
extern "C" int32_t wasm_strlen(abix_str8 value);

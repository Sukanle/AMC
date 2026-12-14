#pragma once

#include <stdint.h>

// ABIX publishes `abix_span` as the C++23 module `skl.abix.std`; the negative
// fixture spells the same canonical layout so only the signature differs.
namespace abix_std {

template<class T>
struct abix_span {
    const T *data;
    uint64_t len;
};

}   // namespace abix_std

#if defined(_WIN32)
#  define KILLER_API __declspec(dllexport)
#else
#  define KILLER_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

struct KillerStats {
    uint32_t input_bytes;
    uint32_t output_bytes;
    uint64_t checksum;
};

// The signature drift: crc32 now returns 64 bits.
typedef abix_std::abix_span<uint8_t> abix_span_u8;
KILLER_API uint64_t killer_crc32(abix_span_u8 data);
KILLER_API int32_t killer_verify(abix_span_u8 data);
KILLER_API int32_t killer_compress(
    const uint8_t *input, uint64_t input_length, uint8_t *output, uint64_t *output_length);
KILLER_API int32_t killer_uncompress(
    const uint8_t *input, uint64_t input_length, uint8_t *output, uint64_t *output_length);
KILLER_API struct KillerStats killer_last_stats(void);

#ifdef __cplusplus
}
#endif

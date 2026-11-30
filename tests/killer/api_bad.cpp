#include "api_bad_sig.hpp"

#include <zlib.h>

extern "C" {

KILLER_API uint64_t killer_crc32(abix_span_u8 data) {
    return static_cast<uint64_t>(crc32(0, data.data, static_cast<uInt>(data.len)));
}

KILLER_API int32_t killer_verify(abix_span_u8) { return 0; }

KILLER_API int32_t killer_compress(
    const uint8_t *input, uint64_t input_length, uint8_t *output, uint64_t *output_length) {
    if (input == nullptr || output == nullptr || output_length == nullptr) return -1;
    uLongf written = static_cast<uLongf>(*output_length);
    const int status = compress2(output, &written, input, static_cast<uLong>(input_length), Z_BEST_COMPRESSION);
    *output_length = static_cast<uint64_t>(written);
    return status == Z_OK ? 0 : 1;
}

KILLER_API int32_t killer_uncompress(
    const uint8_t *input, uint64_t input_length, uint8_t *output, uint64_t *output_length) {
    if (input == nullptr || output == nullptr || output_length == nullptr) return -1;
    uLongf written = static_cast<uLongf>(*output_length);
    const int status = uncompress(output, &written, input, static_cast<uLong>(input_length));
    *output_length = static_cast<uint64_t>(written);
    return status == Z_OK ? 0 : 1;
}

KILLER_API KillerStats killer_last_stats(void) { return KillerStats{}; }

}   // extern "C"

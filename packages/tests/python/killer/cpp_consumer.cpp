// A projection is module-aware: its descriptors are ABIX module types, so the
// translation unit imports them before including the generated header.

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

import skl.abix.model;
import skl.abix.metadata;
import skl.abix.runtime;

#include "api.hpp"

#include "amc_abi_check.hpp"

int main() {
    const uint8_t input[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    const uint64_t input_length = sizeof(input);

    const abix_span_u8 input_view{input, input_length};
    const uint32_t crc = killer_crc32(input_view);
    assert(crc != 0);
    assert(killer_verify(input_view) == 0);

    uint8_t packed[128]{};
    uint64_t packed_length = sizeof(packed);
    assert(killer_compress(input_view.data, input_view.len, packed, &packed_length) == 0);
    assert(packed_length > 0 && packed_length < sizeof(packed));

    uint8_t unpacked[128]{};
    uint64_t unpacked_length = sizeof(unpacked);
    assert(killer_uncompress(packed, packed_length, unpacked, &unpacked_length) == 0);
    assert(unpacked_length == input_length);
    assert(std::memcmp(unpacked, input, input_length) == 0);

    const KillerStats stats = killer_last_stats();
    assert(stats.input_bytes == input_length);
    assert(stats.output_bytes == packed_length);
    assert(stats.checksum == crc);

    std::printf("killer cpp: OK (crc=%u, %llu -> %llu bytes)\n", crc, static_cast<unsigned long long>(input_length),
        static_cast<unsigned long long>(packed_length));
    return 0;
}

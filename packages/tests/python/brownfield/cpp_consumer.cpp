// The C++ consumer is deliberately the only one that includes a header, and
// that header is the system's <zlib.h> -- not an AMC-generated projection.
// The generated `amc_abi_check.hpp` then asserts that the header's z_stream_s
// layout matches the contract, so a host whose zlib drifted fails the build.
// A projection is module-aware: its descriptors are ABIX module types, so the
// translation unit imports them before including the generated header.
import skl.abix.model;
import skl.abix.metadata;
import skl.abix.runtime;

#include <zlib.h>

#include "amc_abi_check.hpp"

#include <cstdio>
#include <cstring>

int main() {
    const unsigned char input[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    const uLong input_length = sizeof(input);

    unsigned char packed[128]{};
    uLongf packed_length = compressBound(input_length);
    if (compress2(packed, &packed_length, input, input_length, Z_BEST_COMPRESSION) != Z_OK) return 1;

    unsigned char unpacked[128]{};
    uLongf unpacked_length = sizeof(unpacked);
    if (uncompress(unpacked, &unpacked_length, packed, packed_length) != Z_OK) return 2;
    if (unpacked_length != input_length || std::memcmp(unpacked, input, input_length) != 0) return 3;

    const uLong crc = crc32(0, input, static_cast<uInt>(input_length));
    if (crc == 0) return 4;

    std::printf("brownfield cpp: OK (crc=%lu, %lu -> %lu bytes, zlib=%s)\n", static_cast<unsigned long>(crc),
        static_cast<unsigned long>(input_length), static_cast<unsigned long>(packed_length), zlibVersion());
    return 0;
}

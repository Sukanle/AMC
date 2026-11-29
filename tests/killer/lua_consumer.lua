-- LuaJIT FFI consumer for the same libkiller.so. The generated Lua contract is
-- checked separately; this file proves the C ABI is usable from Lua directly.
local ffi = require("ffi")

ffi.cdef[[
typedef struct {
    uint32_t input_bytes;
    uint32_t output_bytes;
    uint64_t checksum;
} KillerStats;

uint32_t killer_crc32(const uint8_t *data, uint64_t length);
int32_t killer_compress(const uint8_t *input, uint64_t input_length, uint8_t *output, uint64_t *output_length);
int32_t killer_uncompress(const uint8_t *input, uint64_t input_length, uint8_t *output, uint64_t *output_length);
KillerStats killer_last_stats(void);
]]

local lib = ffi.load(arg[1])
local input = ffi.new("uint8_t[10]", 1, 2, 3, 4, 5, 6, 7, 8, 9, 10)
local input_length = 10

local crc = lib.killer_crc32(input, input_length)
assert(crc ~= 0, "crc")

local packed = ffi.new("uint8_t[128]")
local packed_length = ffi.new("uint64_t[1]", 128)
assert(lib.killer_compress(input, input_length, packed, packed_length) == 0, "compress")
assert(packed_length[0] > 0 and packed_length[0] < 128, "compressed length")

local unpacked = ffi.new("uint8_t[128]")
local unpacked_length = ffi.new("uint64_t[1]", 128)
assert(lib.killer_uncompress(packed, packed_length[0], unpacked, unpacked_length) == 0, "uncompress")
assert(unpacked_length[0] == input_length, "uncompressed length")
for i = 0, input_length - 1 do
    assert(unpacked[i] == input[i], "round-trip")
end

local stats = lib.killer_last_stats()
assert(stats.input_bytes == input_length, "stats input")
assert(stats.output_bytes == packed_length[0], "stats output")
assert(stats.checksum == crc, "stats checksum")

print(string.format("killer lua: OK (crc=%d, %d -> %d bytes)", tonumber(crc), input_length, tonumber(packed_length[0])))

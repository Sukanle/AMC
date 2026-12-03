-- LuaJIT consumer for the same libkiller.so. Everything C-facing comes from
-- the generated FFI module: the cdef, the layout guard and the span helper are
-- produced by `amc generate -l lua --lua-ffi`, so this file declares nothing.
--
--   luajit lua_consumer.lua <amc_lua_ffi.lua> <libkiller.so>
local ffi = require("ffi")

local amc = dofile(arg[1])
local lib = amc.load(arg[2])

local input = ffi.new("uint8_t[10]", 1, 2, 3, 4, 5, 6, 7, 8, 9, 10)
local input_length = 10

-- The generated helper builds the ABIX-STD borrowed view; no field offset or
-- pointer length is written by the consumer.
local view = amc.span_u8(input, input_length)
local crc = lib.killer_crc32(view)
assert(crc ~= 0, "crc")
assert(lib.killer_verify(view) == 0, "verify")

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

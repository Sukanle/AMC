// Native C++ counterpart of the generated guest smoke.
//
// `guest_smoke.js` runs the WASM guest against a host that implements the same
// three bridge imports. This program performs the same semantic checks through
// a plain native implementation, so the two bitmasks can be compared. It is a
// conformance fixture, not a full native consumer.
#include <cstdint>
#include <string>

namespace {

struct WasmPoint {
    int32_t x;
    int32_t y;
};

struct Error {
    uint64_t domain = 0;
    int32_t value = 0;
};

Error g_error;
bool g_has_error = false;

int32_t wasm_add(int32_t lhs, int32_t rhs) {
    if (lhs < 0) {
        g_has_error = true;
        g_error = Error{0x1003000000000001ULL, 7};
        return 0;
    }
    return lhs + rhs;
}

WasmPoint wasm_make_point(int32_t x, int32_t y) { return WasmPoint{x, y}; }

bool has_capability(const std::string &name) { return name == "world.read"; }

bool release_handle(uint64_t handle) { return handle == 42; }

}   // namespace

int main() {
    int failures = 0;
    if (wasm_add(2, 3) != 5) failures |= 1;

    const WasmPoint point = wasm_make_point(4, 7);
    if (point.x != 4 || point.y != 7) failures |= 2;

    g_has_error = false;
    wasm_add(-1, 0);
    if (!g_has_error || g_error.domain != 0x1003000000000001ULL || g_error.value != 7) failures |= 4;

    if (!has_capability("world.read")) failures |= 8;
    if (!release_handle(42)) failures |= 16;
    return failures;
}

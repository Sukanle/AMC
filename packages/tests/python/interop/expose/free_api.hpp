#pragma once

#include <stdint.h>

// A plain C++ producer with free functions. Nothing here is `extern "C"`:
// `[[cpp.expose]]` lets AMC generate the C wrapper and record it as an ABI
// function, so consumers call the generated symbol through the `.abix` contract.
namespace math {
struct Point {
    int32_t x;
    int32_t y;
};

inline int64_t add(Point a, Point b) { return int64_t(a.x) + a.y + b.x + b.y; }

inline int64_t weighted(Point point, int32_t scale) { return (int64_t(point.x) + point.y) * scale; }

inline int32_t pick(int32_t value) { return value; }
inline double pick(double value) { return value; }
}   // namespace math

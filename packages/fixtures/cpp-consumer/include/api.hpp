#pragma once

#include <stdint.h>

struct Point {
    int32_t x;
    int32_t y;
};

int32_t point_sum(const Point *point);

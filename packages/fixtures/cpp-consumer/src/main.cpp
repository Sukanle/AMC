/*
 * Copyright 2026 Sukanle(https://github.com/Sukanle)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
// A consumer of `amc generate -l cpp`. The projection is a set of descriptors,
// not the type itself: the source header stays the definition of record and the
// generated header records the ABI the compiler observed. The unit states the
// ABIX imports itself because an import inside an included header is not part
// of this translation unit's import list, and it defines the symbol the
// contract names so the link closes.
#include <stddef.h>
#include <stdint.h>

#include "api.hpp"

import skl.abix.model;
import skl.abix.metadata;
import skl.abix.runtime;

#include "amc_generated.hpp"

int32_t point_sum(const Point *point) { return point->x + point->y; }

int main() {
    using namespace skl::amc::generated::cpp_consumer;

    static_assert(Point_ABIX::size == sizeof(Point), "the projection keeps the size");
    static_assert(Point_ABIX::align == alignof(Point), "the projection keeps the alignment");
    static_assert(Point_ABIX::x_offset == offsetof(Point, x), "the projection keeps the field offset");
    static_assert(Point_ABIX::y_offset == offsetof(Point, y), "the projection keeps the field offset");
    static_assert(amc_module.type_count == 3, "the module descriptor lists the observed types");
    static_assert(amc_module.function_count == 1, "the module descriptor lists the observed function");

    const Point point{1, 2};
    return point_sum(&point) == 3 ? 0 : 1;
}

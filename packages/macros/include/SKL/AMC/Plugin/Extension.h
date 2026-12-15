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
#ifndef SKL_AMC_PLUGIN_EXTENSION_H
#define SKL_AMC_PLUGIN_EXTENSION_H

#include <stdint.h>

/*
 * AMC's private extension record carried by `abix_plugin_manifest.extensions`.
 * ABIX ignores it; a host that wants AMC's tier / BuildID pin reads it through
 * this header. The version is part of the wire contract: a reader must reject
 * an unknown value instead of guessing.
 *
 * `host_build_id` and `layout_id` are fixed 16-byte fields. Each is written as
 * the low 64 bits little-endian followed by the high 64 bits little-endian, the
 * same `Hash128{lo, hi}` order AMC uses everywhere.
 */
#define AMC_PLUGIN_EXTENSION_VERSION 1U

typedef struct amc_plugin_extension {
    uint32_t version;          /* AMC_PLUGIN_EXTENSION_VERSION */
    uint32_t tier;             /* 3 | 4 */
    uint8_t host_build_id[16]; /* zero for t3 */
    uint8_t layout_id[16];     /* zero until `amc layout` lands (AMOD-11) */
    uint32_t flags;            /* must be 0 */
} amc_plugin_extension;

#endif /* SKL_AMC_PLUGIN_EXTENSION_H */

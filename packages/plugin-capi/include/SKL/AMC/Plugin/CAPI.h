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
#ifndef SKL_AMC_PLUGIN_CAPI_H
#define SKL_AMC_PLUGIN_CAPI_H

#include <stddef.h>
#include <stdint.h>

/*
 * AMC 0.7 C ABI: read an `.abix` and answer "can this module be loaded by this
 * host?". It deliberately mirrors ABIX's C ABI discipline: opaque handles,
 * `abi_version` + `struct_size` in every options struct, no STL, no exceptions
 * and no C++23 modules at the boundary.
 *
 * AMC still does not load anything. The host reads the facts here, decides, and
 * only then calls `abix_module_open` / `PluginGraph`.
 */

/* ---- versions ---- */

#define AMC_PLUGIN_API_VERSION_MAJOR 0
#define AMC_PLUGIN_API_VERSION_MINOR 1
#define AMC_PLUGIN_API_VERSION_PATCH 0
#define AMC_PLUGIN_API_VERSION_NUMBER(major, minor, patch) \
    (((uint32_t)(major) * 100U * 100U * 100U) + ((uint32_t)(minor) * 100U * 10U) + (uint32_t)(patch))
#define AMC_PLUGIN_API_VERSION     \
    AMC_PLUGIN_API_VERSION_NUMBER( \
        AMC_PLUGIN_API_VERSION_MAJOR, AMC_PLUGIN_API_VERSION_MINOR, AMC_PLUGIN_API_VERSION_PATCH)

#define AMC_PLUGIN_MAX_NAME 255U
#define AMC_PLUGIN_MAX_DEPENDENCIES 64U
#define AMC_PLUGIN_MAX_CAPABILITIES 256U
#define AMC_CHECK_MESSAGE_MAX 512U

#if defined(_WIN32)
#  if defined(AMC_PLUGIN_CAPI_BUILDING)
#    define AMC_PLUGIN_API __declspec(dllexport)
#  else
#    define AMC_PLUGIN_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define AMC_PLUGIN_API __attribute__((visibility("default")))
#else
#  define AMC_PLUGIN_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Plugin error values match ABIX `PluginError` 0..12; AMC-specific failures
 * start at 100 so the two vocabularies never collide. */
typedef enum amc_status {
    AMC_STATUS_OK = 0,
    AMC_STATUS_MANIFEST_MISSING = 1,
    AMC_STATUS_INVALID_MANIFEST = 2,
    AMC_STATUS_DEPENDENCY_MISSING = 3,
    AMC_STATUS_DEPENDENCY_CONFLICT = 4,
    AMC_STATUS_DEPENDENCY_CYCLE = 5,
    AMC_STATUS_VERSION_MISMATCH = 6,
    AMC_STATUS_ABI_MISMATCH = 7,
    AMC_STATUS_DUPLICATE_MODULE = 8,
    AMC_STATUS_CAPACITY_EXCEEDED = 9,
    AMC_STATUS_PREPARE_FAILED = 10,
    AMC_STATUS_COMMIT_FAILED = 11,
    AMC_STATUS_RETIRE_DEFERRED = 12,
    AMC_STATUS_INVALID_ARGUMENT = 100,
    AMC_STATUS_IO = 101,
    AMC_STATUS_INVALID_ARTIFACT = 102,
    AMC_STATUS_ABI_VERSION_MISMATCH = 103,
    AMC_STATUS_TIER_MISMATCH = 104,
    AMC_STATUS_UNSUPPORTED = 105,
    AMC_STATUS_INTERNAL = 106,
} amc_status;

typedef struct amc_hash128 {
    uint64_t lo;
    uint64_t hi;
} amc_hash128;

typedef struct amc_semver {
    uint32_t major;
    uint32_t minor;
    uint32_t patch;
    uint32_t reserved; /* must be 0 */
} amc_semver;

/* ABIX_DEP_REQUIRED / ABIX_DEP_OPTIONAL / ABIX_DEP_ANY_VERSION values. */
#define AMC_DEP_REQUIRED (1U << 0)
#define AMC_DEP_OPTIONAL (1U << 1)
#define AMC_DEP_ANY_VERSION (1U << 2)

typedef struct amc_plugin_dependency_view {
    const char *name; /* module-owned UTF-8, NUL-terminated */
    amc_semver min_version;
    amc_semver max_version;
    amc_hash128 abi_hash; /* all-zero means unpinned */
    uint32_t flags;       /* AMC_DEP_* */
    uint32_t reserved;    /* must be 0 */
} amc_plugin_dependency_view;

typedef struct amc_plugin_capability_view {
    amc_hash128 interface_id;
    uint32_t interface_version;
    uint32_t flags;
} amc_plugin_capability_view;

typedef enum amc_plugin_tier {
    AMC_PLUGIN_TIER_NONE = 0,
    AMC_PLUGIN_TIER_T3 = 3,
    AMC_PLUGIN_TIER_T4 = 4,
} amc_plugin_tier;

typedef enum amc_metadata_transport {
    AMC_METADATA_EMBEDDED = 0,
    AMC_METADATA_ENCRYPTED = 1,
    AMC_METADATA_SIDECAR = 2,
} amc_metadata_transport;

typedef enum amc_image_layout {
    AMC_IMAGE_STANDARD = 0,
    AMC_IMAGE_VIRTUALIZED = 1,
} amc_image_layout;

typedef struct amc_plugin_view {
    uint32_t abi_version; /* AMC_PLUGIN_API_VERSION */
    uint32_t struct_size; /* sizeof(amc_plugin_view) */
    const char *name;
    amc_semver version;
    uint32_t tier;
    const char *host;
    const char *loader;
    uint32_t metadata_transport;
    uint32_t image_layout;
    int has_host_build_id;
    amc_hash128 host_build_id;
    const amc_plugin_dependency_view *dependencies;
    uint32_t dependency_count;
    const amc_plugin_capability_view *capabilities;
    uint32_t capability_count;
} amc_plugin_view;

typedef struct amc_module amc_module;

typedef struct amc_module_options {
    uint32_t abi_version; /* AMC_PLUGIN_API_VERSION; 0 means "this header" */
    uint32_t struct_size; /* sizeof(amc_module_options); 0 means "this header" */
} amc_module_options;

typedef struct amc_check_options {
    uint32_t abi_version;
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    int has_build_id;
    amc_hash128 build_id; /* required match for t4 modules */
} amc_check_options;

typedef struct amc_check_report {
    uint32_t abi_version;
    uint32_t struct_size;
    amc_status status;
    char message[AMC_CHECK_MESSAGE_MAX]; /* NUL-terminated, always valid */
} amc_check_report;

/* Open an `.abix` (and its `.meta` sidecar when present). The handle owns
 * everything the view points at; no string outlives `amc_module_close`. */
AMC_PLUGIN_API amc_status amc_module_open(const char *abix_path, const amc_module_options *options, amc_module **out);
AMC_PLUGIN_API void amc_module_close(amc_module *module);

/* The artifact `ABIHash`, and the metadata BuildID (zero when the artifact has
 * no metadata region). Both write 16 bytes in Hash128{lo, hi} order. */
AMC_PLUGIN_API amc_status amc_module_abi_hash(amc_module *module, uint8_t out[16]);
AMC_PLUGIN_API amc_status amc_module_build_id(amc_module *module, uint8_t out[16]);

/* Fills a borrowed view; returns MANIFEST_MISSING for a leaf module. */
AMC_PLUGIN_API amc_status amc_module_plugin(amc_module *module, amc_plugin_view *out);

/* Run the build-time graph rules. Both handles must stay open for the call.
 * The report's message is copied into caller storage; `out` is always valid
 * after the call, even on failure. */
AMC_PLUGIN_API amc_status amc_plugin_check(
    amc_module *host, amc_module *module, const amc_check_options *options, amc_check_report *out);

#ifdef __cplusplus
}
#endif

#endif /* SKL_AMC_PLUGIN_CAPI_H */

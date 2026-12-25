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
#ifndef SKL_AMC_METADATA_CAPI_H
#define SKL_AMC_METADATA_CAPI_H

#include <stddef.h>
#include <stdint.h>

/*
 * AMC 0.7 C ABI: read an `.abix` artifact or a loaded binary's embedded ABIX
 * Metadata Region and resolve a C ABI export by its 128-bit signature hash.
 *
 * The hash is an index key only. A lookup verifies the full canonical identity
 * (signature and, when requested, the canonical function name) against the
 * region's function table; collisions are never returned as matches and
 * multiple full matches are reported as AMBIGUOUS. This header is valid C11
 * and C++17 and carries no STL, LLVM or C++23 module dependency.
 */

/* ---- versions ---- */

#define AMC_METADATA_API_VERSION_MAJOR 0
#define AMC_METADATA_API_VERSION_MINOR 1
#define AMC_METADATA_API_VERSION_PATCH 0
#define AMC_METADATA_API_VERSION_NUMBER(major, minor, patch) \
    (((uint32_t)(major) * 100U * 100U * 100U) + ((uint32_t)(minor) * 100U * 10U) + (uint32_t)(patch))
#define AMC_METADATA_API_VERSION     \
    AMC_METADATA_API_VERSION_NUMBER( \
        AMC_METADATA_API_VERSION_MAJOR, AMC_METADATA_API_VERSION_MINOR, AMC_METADATA_API_VERSION_PATCH)

#if defined(_WIN32)
#  if defined(AMC_METADATA_CAPI_BUILDING)
#    define AMC_METADATA_API __declspec(dllexport)
#  else
#    define AMC_METADATA_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define AMC_METADATA_API __attribute__((visibility("default")))
#else
#  define AMC_METADATA_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Operation status and lookup status share one vocabulary. `OK` means the
 * lookup found exactly one full match; `NOT_FOUND` and `AMBIGUOUS` are normal
 * lookup outcomes after the region was read successfully. Other values are
 * operation failures. Values 100+ are AMC-specific and do not collide with
 * ABIX `PluginError`. */
typedef enum amc_metadata_status {
    AMC_METADATA_OK = 0,
    AMC_METADATA_NOT_FOUND = 1,
    AMC_METADATA_AMBIGUOUS = 2,
    AMC_METADATA_INVALID_ARGUMENT = 100,
    AMC_METADATA_IO = 101,
    AMC_METADATA_INVALID_ARTIFACT = 102,
    AMC_METADATA_INVALID_REGION = 103,
    AMC_METADATA_ABI_VERSION_MISMATCH = 104,
    AMC_METADATA_INTERNAL = 105,
    AMC_METADATA_NO_NAMES = 106,
    AMC_METADATA_LAYOUT_MISMATCH = 107,
    AMC_METADATA_SYMBOL_UNAVAILABLE = 108,
} amc_metadata_status;

typedef struct amc_metadata_hash128 {
    uint64_t lo;
    uint64_t hi;
} amc_metadata_hash128;

typedef struct amc_metadata_options {
    uint32_t abi_version; /* AMC_METADATA_API_VERSION; 0 means "this header" */
    uint32_t struct_size; /* sizeof(amc_metadata_options); 0 means "this header" */
} amc_metadata_options;

typedef struct amc_metadata amc_metadata;

/* One resolved C ABI export. `name` and `symbol` are borrowed from the handle
 * (NUL-terminated when non-null) and stay valid until `amc_metadata_close` or
 * the next lookup on that handle. They are NULL when the region has no names
 * or no matching symbol. */
typedef struct amc_metadata_export {
    amc_metadata_hash128 signature;
    amc_metadata_hash128 return_type;
    const char *name;
    const char *symbol;
    uint32_t function_index;
    uint32_t symbol_index;
    uint32_t calling_convention;
    uint32_t flags;
    uint32_t hash_candidates;
    uint32_t full_matches;
} amc_metadata_export;

/* Open either a standalone `.abix` artifact or an ELF/Mach-O/PE binary that
 * embeds a `.abix.metadata` region. The handle owns the region copy; the caller
 * still owns the path string. */
AMC_METADATA_API amc_metadata_status amc_metadata_open(
    const char *source_path, const amc_metadata_options *options, amc_metadata **out);

/* Open a raw ABIX Metadata Region from caller memory. The bytes are copied
 * into the handle, so the caller may release them after this returns. */
AMC_METADATA_API amc_metadata_status amc_metadata_open_region(
    const unsigned char *data, size_t size, const amc_metadata_options *options, amc_metadata **out);

AMC_METADATA_API void amc_metadata_close(amc_metadata *metadata);

/* Resolve a C ABI export by signature hash. When `canonical_name` is non-null
 * and non-empty, the region must carry names and the full canonical name must
 * match; when it is null or empty, the hash must identify exactly one entry.
 * Returns OK only for a unique full match. */
AMC_METADATA_API amc_metadata_status amc_metadata_lookup_export(
    amc_metadata *metadata, amc_metadata_hash128 signature, const char *canonical_name, amc_metadata_export *out);

/* One decoded type layout from the region. `name` is borrowed from the handle
 * (NULL when names are stripped) and stays valid until `amc_metadata_close`. */
typedef struct amc_metadata_type {
    amc_metadata_hash128 type_id;
    amc_metadata_hash128 layout_hash;
    const char *name;
    uint32_t size;
    uint32_t align;
    uint32_t kind; /* ABIX model TypeKind value */
    uint32_t field_count;
} amc_metadata_type;

/* Look up a type by its 128-bit TypeID (works for no-names regions too). */
AMC_METADATA_API amc_metadata_status amc_metadata_lookup_type(
    amc_metadata *metadata, amc_metadata_hash128 type_id, amc_metadata_type *out);

/* Look up a type by canonical name; fails with NO_NAMES on a stripped region. */
AMC_METADATA_API amc_metadata_status amc_metadata_lookup_type_by_name(
    amc_metadata *metadata, const char *name, amc_metadata_type *out);

/* Look up and verify size/alignment against the caller's expected layout. A
 * mismatch fills `out` when non-null and returns LAYOUT_MISMATCH. */
AMC_METADATA_API amc_metadata_status amc_metadata_verify_type(amc_metadata *metadata, amc_metadata_hash128 type_id,
    uint32_t expected_size, uint32_t expected_align, amc_metadata_type *out);

/* ---- runtime loader integration (ABIX loader) ---- */

typedef struct amc_library amc_library;

/* Load a native library through ABIX's loader and read its Metadata Region
 * from the binary's embedded `.abix.metadata` section. The metadata API
 * version is checked before loading; the region is verified (structure, content
 * hash and canonical layout version) by `amc_metadata_open`. */
AMC_METADATA_API amc_metadata_status amc_library_open(
    const char *library_path, const amc_metadata_options *options, amc_library **out);

AMC_METADATA_API void amc_library_close(amc_library *library);

/* Hot reload: validate the replaced library and its metadata region, then
 * remap the native image and swap both. The new metadata is verified before the
 * live image is touched, so a corrupt/mismatched artifact keeps the previous
 * image and metadata current. A valid metadata region whose native image cannot
 * be mapped also keeps the previous metadata; the previous native image is
 * remapped when the path is still loadable, otherwise the library still
 * reports metadata lookups but symbol resolution fails closed. The replaced
 * file must have a new inode (atomic rename), the standard POSIX hot-reload
 * replacement, so the path-based loader maps the new image. */
AMC_METADATA_API amc_metadata_status amc_library_reload(amc_library *library);

/* Resolve a C ABI export by signature hash + canonical name using the loaded
 * metadata, then resolve its native symbol through ABIX's loader. When `fn` is
 * non-null it receives the callable symbol pointer; a missing symbol returns
 * SYMBOL_UNAVAILABLE. */
AMC_METADATA_API amc_metadata_status amc_library_lookup_export(amc_library *library, amc_metadata_hash128 signature,
    const char *canonical_name, amc_metadata_export *out, void **fn);

/* Resolve a raw symbol name through ABIX's loader (no metadata validation). */
AMC_METADATA_API amc_metadata_status amc_library_resolve_symbol(amc_library *library, const char *symbol, void **fn);

/* Borrowed metadata handle for type/layout queries; valid until the next
 * reload or close. Callers must not close it. */
AMC_METADATA_API amc_metadata *amc_library_metadata(amc_library *library);

#ifdef __cplusplus
}
#endif

#endif /* SKL_AMC_METADATA_CAPI_H */

# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20)

# Version system: include/SKL/AMC/Version.h owns the numeric triple (packed as
# major * 10'000'000 + minor * 100'000 + patch). CMake reads it here so
# project(AMC VERSION), the installed package version and the C++ macros cannot
# drift apart.
file(
    STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/include/SKL/AMC/Version.h" _amc_version_lines
    REGEX "^#define SKL_AMC_VERSION_(MAJOR|MINOR|PATCH) "
)
foreach(_amc_version_part MAJOR MINOR PATCH)
    string(REGEX MATCH "#define SKL_AMC_VERSION_${_amc_version_part} ([0-9]+)" _amc_version_match
           "${_amc_version_lines}")
    if(NOT _amc_version_match)
        message(FATAL_ERROR "SKL_AMC_VERSION_${_amc_version_part} is missing from include/SKL/AMC/Version.h")
    endif()
    set(AMC_VERSION_${_amc_version_part} "${CMAKE_MATCH_1}")
endforeach()
math(
    EXPR AMC_VERSION_NUMBER
    "(${AMC_VERSION_MAJOR} % 100) * 10000000 + (${AMC_VERSION_MINOR} % 100) * 100000 + (${AMC_VERSION_PATCH} % 100000)")

project(AMC VERSION ${AMC_VERSION_MAJOR}.${AMC_VERSION_MINOR}.${AMC_VERSION_PATCH} LANGUAGES C CXX)

# Standalone AMC build. This repository prefers an installed ABIX package and
# does not assume that the ABIX source tree is its parent.
#
#   cmake -S . -B build \
#     -DABIX_DIR=<prefix>/lib/cmake/ABIX \
#     -DCMAKE_PREFIX_PATH=<prefix>;/path/to/llvm;/path/to/fmt;/path/to/tomlplusplus
#
# Only ABIX is fetched automatically: when no ABIX 0.6.0 package is found, the
# build clones ABIX with its submodules into ./dependencies and configures it
# as a runtime-only subproject. LLVM/Clang, fmt and toml++ are expected to be
# installed by the user; AMC uses the versions already present on the system.
#
# ABIX provides the process-level runtime C ABI (the RCU/pool shared
# libraries) and the header-only interface layer. AMC owns the artifact
# libraries (format/abi/metadata/tools) and keeps its own exception/RTTI
# policy.

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(FetchContent)
if(POLICY CMP0097)
    # An empty GIT_SUBMODULES below means "none": ABIX's submodules are
    # initialized explicitly after the checkout so their URLs can be rewritten.
    cmake_policy(SET CMP0097 NEW)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# CodeIn templates are plain source assets (Rust metadata reader, future
# backends). The generated Config.h exposes the build-tree path; installed
# providers resolve the install-relative path at runtime.
set(AMC_CODEIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/CodeIn")
set(AMC_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${AMC_GENERATED_INCLUDE_DIR}/SKL/AMC")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/Config.h.in" "${AMC_GENERATED_INCLUDE_DIR}/SKL/AMC/Config.h" @ONLY)

option(AMC_BUILD_TESTS "Build AMC unit/e2e tests" ON)
option(AMC_BUILD_BENCHMARKS "Build Google Benchmark performance baselines" ON)
option(AMC_INSTALL "Generate AMC install rules" ON)
option(AMC_INSTALL_PRIVATE_HEADERS "Install AMC private implementation headers" OFF)
option(AMC_ENABLE_LLDB_PLUGIN "Build the optional LLDB plugin" ON)
option(AMC_BUILD_AUE "Build the optional Aue Lua conformance prototype" ON)
option(AMC_BUILD_RUST_HELPER "Build the optional amc-rustc-helper with Cargo" OFF)
option(AMC_TSAN "Instrument the lease concurrency gate with ThreadSanitizer" OFF)
# The artifact layer (`abix-format`/`abi`/`metadata`/`tools`, `amc-platform`,
# `amc-io`) defaults to static archives: provider modules, generated consumers
# and the interop fixtures link the archive by path, and a static archive keeps
# them self-contained without rpath or DLL search-path setup.
#
# Turning this on builds versioned shared libraries instead. That path is
# supported for embedders that want a single copy of the artifact layer per
# process; it compiles with hidden visibility, so the public surface carries
# `SKL_AMC_API` and follows docs/architecture/cpp-abi-policy.md.
option(AMC_ARTIFACT_SHARED "Build the AMC artifact layer as versioned shared libraries" OFF)

if(AMC_ARTIFACT_SHARED)
    set(AMC_ARTIFACT_LIB_TYPE SHARED)
    # Pre-1.0 policy: the ABI is stable across patch releases of one minor
    # version. See docs/architecture/cpp-abi-policy.md.
    set(AMC_ARTIFACT_SOVERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")
else()
    set(AMC_ARTIFACT_LIB_TYPE STATIC)
    set(AMC_ARTIFACT_SOVERSION "")
endif()
# ABIX v0.6.0 breaking boundary: CABI header paths, packed runtime/owner-lease
# ABI versions, the `abix_module_query` discovery symbol and the lease API
# version. AMC devel pins the released ABIX v0.6.0 tag; pass a different
# tag/commit only for a deliberately pinned experiment.
set(AMC_ABIX_REF "v0.6.0"
    CACHE STRING "ABIX git revision used when FetchContent downloads ABIX (tag, branch or commit)")
# Forward the ABIX runtime synchronization profile when AMC fetches ABIX.
# `c` removes std::mutex / std::condition_variable / std::unordered_map from the
# ABIX runtime headers and enables the freestanding smoke. An installed ABIX
# package is already built with a fixed profile; setting this in that mode has
# no effect.
set(AMC_ABIX_RUNTIME_PROFILE "" CACHE STRING "ABIX runtime profile used when AMC fetches ABIX (default|c)")
set_property(CACHE AMC_ABIX_RUNTIME_PROFILE PROPERTY STRINGS "" default c)
set(AMC_DEPENDENCIES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/dependencies")

# The Rust semantic helper is an isolated stable-probe process with its own
# Cargo.lock, so it stays opt-in. It uses public Rust syntax plus a generated
# size_of/align_of/offset_of! probe; it does not link rustc_driver. Tests build
# it themselves when Cargo is available; this target is for release packaging.
if(AMC_BUILD_RUST_HELPER)
    find_program(AMC_CARGO_EXECUTABLE cargo)
    if(NOT AMC_CARGO_EXECUTABLE)
        message(FATAL_ERROR "AMC_BUILD_RUST_HELPER=ON requires cargo")
    endif()
    set(AMC_RUST_HELPER_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/tools/rustc-helper/Cargo.toml")
    set(AMC_RUST_HELPER_TARGET_DIR "${CMAKE_BINARY_DIR}/rustc-helper")
    set(AMC_RUST_HELPER_BINARY "${AMC_RUST_HELPER_TARGET_DIR}/release/amc-rustc-helper${CMAKE_EXECUTABLE_SUFFIX}")
    add_custom_target(
        amc-rustc-helper
        ALL
        COMMAND
            ${AMC_CARGO_EXECUTABLE}
            build
            --release
            --locked
            --manifest-path
            "${AMC_RUST_HELPER_MANIFEST}"
            --target-dir
            "${AMC_RUST_HELPER_TARGET_DIR}"
        BYPRODUCTS "${AMC_RUST_HELPER_BINARY}"
        COMMENT "Building the optional amc-rustc-helper"
        VERBATIM)
endif()

# Prefer an installed ABIX package. If it is missing, fetch ABIX with its
# submodules into a repository-local checkout that is intentionally untracked.
find_package(ABIX 0.6.0 CONFIG QUIET COMPONENTS runtime)
set(AMC_ABIX_FETCHED OFF)
if(ABIX_FOUND AND NOT AMC_ABIX_RUNTIME_PROFILE STREQUAL "")
    message(
        STATUS
            "AMC_ABIX_RUNTIME_PROFILE=${AMC_ABIX_RUNTIME_PROFILE}; the installed ABIX package must have been built with the same profile"
    )
endif()
if(NOT ABIX_FOUND)
    set(AMC_ABIX_FETCHED ON)

    find_package(Git QUIET)
    if(NOT GIT_EXECUTABLE)
        message(FATAL_ERROR "git is required to fetch ABIX")
    endif()

    # ABIX is consumed as a runtime-only subproject: no tests, benchmarks,
    # DLL variants or install rules are generated from the fetched checkout.
    # Its bundled MICS is added by ABIX itself, so keep MICS build-tree-only.
    set(ABIX_BUILD_RUNTIME_ONLY ON)
    set(ABIX_INSTALL OFF)
    set(MICS_INSTALL OFF)
    set(MICS_BUILD_TESTS OFF)
    if(NOT AMC_ABIX_RUNTIME_PROFILE STREQUAL "")
        set(ABIX_RUNTIME_PROFILE "${AMC_ABIX_RUNTIME_PROFILE}"
            CACHE STRING "ABIX runtime synchronization profile" FORCE)
    endif()

    # A checkout already created by a previous configure is reused directly:
    # FetchContent would otherwise still run its update step and print a
    # "fetching" status on every configure. Delete dependencies/ABIX or pass a
    # new AMC_ABIX_REF/clean build directory when a real refresh is needed.
    if(EXISTS "${AMC_DEPENDENCIES_DIR}/ABIX/CMakeLists.txt")
        message(
            STATUS
                "ABIX 0.6.0 package not found; using existing checkout at ${AMC_DEPENDENCIES_DIR}/ABIX (delete it to refetch)"
        )
        set(abix_SOURCE_DIR "${AMC_DEPENDENCIES_DIR}/ABIX")
        set(abix_BINARY_DIR "${CMAKE_BINARY_DIR}/abix")
    else()
        message(STATUS "ABIX 0.6.0 package not found; fetching ABIX into ${AMC_DEPENDENCIES_DIR}")

        # Populate ABIX without its submodules and without adding it yet: its
        # .gitmodules uses SSH URLs, which fail on machines without GitHub SSH
        # credentials. The rewritten submodules are initialized below, then
        # ABIX is added as a subproject.
        fetchcontent_declare(
            ABIX
            GIT_REPOSITORY https://github.com/Sukanle/ABIX.git
            GIT_TAG ${AMC_ABIX_REF}
            GIT_SUBMODULES ""
            GIT_PROGRESS TRUE
            SOURCE_DIR ${AMC_DEPENDENCIES_DIR}/ABIX
            SOURCE_SUBDIR amc-deferred-subproject)
        fetchcontent_makeavailable(ABIX)
    endif()

    # Rewrite every SSH submodule URL in .gitmodules to HTTPS in the local
    # repository config before initializing the submodules.
    execute_process(
        COMMAND ${GIT_EXECUTABLE} config -f .gitmodules --get-regexp "^submodule\\..*\\.url$"
        WORKING_DIRECTORY "${abix_SOURCE_DIR}"
        OUTPUT_VARIABLE AMC_ABIX_SUBMODULE_URLS OUTPUT_STRIP_TRAILING_WHITESPACE)
    string(REPLACE "\n" ";" AMC_ABIX_SUBMODULE_URLS "${AMC_ABIX_SUBMODULE_URLS}")
    foreach(AMC_ABIX_SUBMODULE_URL IN LISTS AMC_ABIX_SUBMODULE_URLS)
        if(AMC_ABIX_SUBMODULE_URL MATCHES "^submodule\\.([^.]+)\\.url git@github\\.com:(.+)$")
            execute_process(
                COMMAND ${GIT_EXECUTABLE} config "submodule.${CMAKE_MATCH_1}.url" "https://github.com/${CMAKE_MATCH_2}"
                WORKING_DIRECTORY "${abix_SOURCE_DIR}")
        endif()
    endforeach()
    unset(AMC_ABIX_SUBMODULE_URLS)

    execute_process(
        COMMAND ${GIT_EXECUTABLE} submodule update --init --recursive
        WORKING_DIRECTORY "${abix_SOURCE_DIR}"
        RESULT_VARIABLE AMC_ABIX_SUBMODULE_RESULT)
    if(NOT AMC_ABIX_SUBMODULE_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to initialize the ABIX submodules")
    endif()

    add_subdirectory("${abix_SOURCE_DIR}" "${abix_BINARY_DIR}")

    if(NOT TARGET ABIX::runtime)
        message(FATAL_ERROR "Fetched ABIX does not provide the ABIX::runtime target")
    endif()
    set(ABIX_INCLUDE_DIR "${abix_SOURCE_DIR}/include")
    set(ABIX_INCLUDE_DIRS "${ABIX_INCLUDE_DIR}" "${abix_SOURCE_DIR}/MICS/include" "${abix_SOURCE_DIR}/MICS/HLMD")
endif()

# The tests launch compilers directly, so expose the include roots as a native
# path list (os.pathsep in the Python harness).
if(WIN32)
    # CTest's ENVIRONMENT property is itself a semicolon-separated list, so the
    # Windows path separators must be escaped to keep the value intact.
    string(REPLACE ";" "\\;" AMC_ABIX_INCLUDE_DIRS_ENV "${ABIX_INCLUDE_DIRS}")
else()
    string(JOIN ":" AMC_ABIX_INCLUDE_DIRS_ENV ${ABIX_INCLUDE_DIRS})
endif()

# `ModuleControl` stores a pointer to its runtime wait state, so every TU that
# constructs or manipulates the control must agree on the synchronization
# profile. ABIX's fetched subproject sets this definition in its own directory;
# AMC and the tests need it as well. An installed ABIX package must be built
# with the same profile.
if(AMC_ABIX_RUNTIME_PROFILE STREQUAL "c")
    add_compile_definitions(SKL_ABIX_PROFILE_C=1)
endif()

# The canonical owner handle is a C ABI owned by ABIX. The installed package
# exposes its 64-bit layout as ABIX_OWNER_HANDLE_JSON; read that metadata
# instead of mirroring the offsets in AMC. A fetched checkout exposes the same
# file under cmake/owner_handle.json. 32-bit targets still derive offsets from
# the pointer width because the metadata describes one pointer width only.
set(AMC_ABIX_OWNER_SIZE 32)
set(AMC_ABIX_OWNER_ALIGN 8)
set(AMC_ABIX_OWNER_OBJECT 0)
set(AMC_ABIX_OWNER_MODE 8)
set(AMC_ABIX_OWNER_FLAGS 12)
set(AMC_ABIX_OWNER_DESTROY 16)
set(AMC_ABIX_OWNER_MODULE_INSTANCE 24)
set(_amc_owner_json "")
if(DEFINED ABIX_OWNER_HANDLE_JSON AND EXISTS "${ABIX_OWNER_HANDLE_JSON}")
    set(_amc_owner_json "${ABIX_OWNER_HANDLE_JSON}")
elseif(DEFINED abix_SOURCE_DIR AND EXISTS "${abix_SOURCE_DIR}/cmake/owner_handle.json")
    set(_amc_owner_json "${abix_SOURCE_DIR}/cmake/owner_handle.json")
endif()
if(NOT "${_amc_owner_json}" STREQUAL "")
    file(READ "${_amc_owner_json}" _amc_owner_json_text)
    string(JSON _amc_owner_size GET "${_amc_owner_json_text}" size)
    string(JSON _amc_owner_align GET "${_amc_owner_json_text}" align)
    string(JSON _amc_owner_fields GET "${_amc_owner_json_text}" fields)
    string(JSON _amc_owner_field_count LENGTH "${_amc_owner_fields}")
    set(_amc_owner_object "")
    set(_amc_owner_mode "")
    set(_amc_owner_flags "")
    set(_amc_owner_destroy "")
    set(_amc_owner_module_instance "")
    if(_amc_owner_field_count GREATER 0)
        math(EXPR _amc_owner_last_field "${_amc_owner_field_count} - 1")
        foreach(_amc_owner_field_index RANGE 0 ${_amc_owner_last_field})
            string(JSON _amc_owner_field_name GET "${_amc_owner_fields}" ${_amc_owner_field_index} name)
            string(JSON _amc_owner_field_offset GET "${_amc_owner_fields}" ${_amc_owner_field_index} offset)
            if(_amc_owner_field_name STREQUAL "object")
                set(_amc_owner_object "${_amc_owner_field_offset}")
            elseif(_amc_owner_field_name STREQUAL "mode")
                set(_amc_owner_mode "${_amc_owner_field_offset}")
            elseif(_amc_owner_field_name STREQUAL "flags")
                set(_amc_owner_flags "${_amc_owner_field_offset}")
            elseif(_amc_owner_field_name STREQUAL "destroy")
                set(_amc_owner_destroy "${_amc_owner_field_offset}")
            elseif(_amc_owner_field_name STREQUAL "module_instance")
                set(_amc_owner_module_instance "${_amc_owner_field_offset}")
            endif()
        endforeach()
    endif()
    if(
        NOT
        "${_amc_owner_object}"
        STREQUAL
        ""
        AND
        NOT
        "${_amc_owner_mode}"
        STREQUAL
        ""
        AND
        NOT
        "${_amc_owner_flags}"
        STREQUAL
        ""
        AND
        NOT
        "${_amc_owner_destroy}"
        STREQUAL
        ""
        AND
        NOT
        "${_amc_owner_module_instance}"
        STREQUAL
        "")
        set(AMC_ABIX_OWNER_SIZE "${_amc_owner_size}")
        set(AMC_ABIX_OWNER_ALIGN "${_amc_owner_align}")
        set(AMC_ABIX_OWNER_OBJECT "${_amc_owner_object}")
        set(AMC_ABIX_OWNER_MODE "${_amc_owner_mode}")
        set(AMC_ABIX_OWNER_FLAGS "${_amc_owner_flags}")
        set(AMC_ABIX_OWNER_DESTROY "${_amc_owner_destroy}")
        set(AMC_ABIX_OWNER_MODULE_INSTANCE "${_amc_owner_module_instance}")
        message(STATUS "AMC: owner handle layout from ${_amc_owner_json} (size ${AMC_ABIX_OWNER_SIZE})")
    else()
        message(WARNING "AMC: incomplete ABIX owner handle metadata at ${_amc_owner_json}; using built-in layout")
    endif()
else()
    message(STATUS "AMC: ABIX owner handle metadata not found; using built-in layout")
endif()
set(AMC_ABIX_OWNER_LAYOUT_DEFS
    AMC_ABIX_OWNER_SIZE=${AMC_ABIX_OWNER_SIZE}
    AMC_ABIX_OWNER_ALIGN=${AMC_ABIX_OWNER_ALIGN}
    AMC_ABIX_OWNER_OBJECT=${AMC_ABIX_OWNER_OBJECT}
    AMC_ABIX_OWNER_MODE=${AMC_ABIX_OWNER_MODE}
    AMC_ABIX_OWNER_FLAGS=${AMC_ABIX_OWNER_FLAGS}
    AMC_ABIX_OWNER_DESTROY=${AMC_ABIX_OWNER_DESTROY}
    AMC_ABIX_OWNER_MODULE_INSTANCE=${AMC_ABIX_OWNER_MODULE_INSTANCE})

# The ABIX lease function table is a stable C ABI. Read its layout and status
# values from ABIX_LEASE_API_JSON when the package (or fetched checkout)
# provides them; the fallback is the ABIX 0.6.0 packed 0.1.0 version.
set(AMC_ABIX_LEASE_API_VERSION 100000)
set(AMC_ABIX_LEASE_API_SIZE 48)
set(AMC_ABIX_LEASE_API_ALIGN 8)
set(AMC_ABIX_LEASE_ABI_VERSION_OFFSET 0)
set(AMC_ABIX_LEASE_STRUCT_SIZE_OFFSET 4)
set(AMC_ABIX_LEASE_HOST_CONTEXT_OFFSET 8)
set(AMC_ABIX_LEASE_REGISTRY_CREATE_OFFSET 16)
set(AMC_ABIX_LEASE_REGISTRY_DESTROY_OFFSET 24)
set(AMC_ABIX_LEASE_ACQUIRE_OFFSET 32)
set(AMC_ABIX_LEASE_RELEASE_OFFSET 40)
set(AMC_ABIX_LEASE_SUCCESS 0)
set(AMC_ABIX_LEASE_ERROR_INVALID 1)
set(AMC_ABIX_LEASE_ERROR_NOT_FOUND 2)
set(AMC_ABIX_LEASE_ERROR_STALE_HANDLE 3)
set(AMC_ABIX_LEASE_ERROR_BUSY 4)
set(AMC_ABIX_LEASE_ERROR_UNLOADING 5)
set(_amc_lease_json "")
if(DEFINED ABIX_LEASE_API_JSON AND EXISTS "${ABIX_LEASE_API_JSON}")
    set(_amc_lease_json "${ABIX_LEASE_API_JSON}")
elseif(DEFINED abix_SOURCE_DIR AND EXISTS "${abix_SOURCE_DIR}/cmake/lease_api.json")
    set(_amc_lease_json "${abix_SOURCE_DIR}/cmake/lease_api.json")
endif()
if(NOT "${_amc_lease_json}" STREQUAL "")
    file(READ "${_amc_lease_json}" _amc_lease_json_text)
    string(JSON _amc_lease_version GET "${_amc_lease_json_text}" abi_version)
    string(JSON _amc_lease_size GET "${_amc_lease_json_text}" struct_size)
    string(JSON _amc_lease_align GET "${_amc_lease_json_text}" align)
    string(JSON _amc_lease_fields GET "${_amc_lease_json_text}" fields)
    string(JSON _amc_lease_field_count LENGTH "${_amc_lease_fields}")
    set(_amc_lease_abi_version_offset "")
    set(_amc_lease_struct_size_offset "")
    set(_amc_lease_host_context_offset "")
    set(_amc_lease_registry_create_offset "")
    set(_amc_lease_registry_destroy_offset "")
    set(_amc_lease_acquire_offset "")
    set(_amc_lease_release_offset "")
    if(_amc_lease_field_count GREATER 0)
        math(EXPR _amc_lease_last_field "${_amc_lease_field_count} - 1")
        foreach(_amc_lease_field_index RANGE 0 ${_amc_lease_last_field})
            string(JSON _amc_lease_field_name GET "${_amc_lease_fields}" ${_amc_lease_field_index} name)
            string(JSON _amc_lease_field_offset GET "${_amc_lease_fields}" ${_amc_lease_field_index} offset)
            if(_amc_lease_field_name STREQUAL "abi_version")
                set(_amc_lease_abi_version_offset "${_amc_lease_field_offset}")
            elseif(_amc_lease_field_name STREQUAL "struct_size")
                set(_amc_lease_struct_size_offset "${_amc_lease_field_offset}")
            elseif(_amc_lease_field_name STREQUAL "host_context")
                set(_amc_lease_host_context_offset "${_amc_lease_field_offset}")
            elseif(_amc_lease_field_name STREQUAL "registry_create")
                set(_amc_lease_registry_create_offset "${_amc_lease_field_offset}")
            elseif(_amc_lease_field_name STREQUAL "registry_destroy")
                set(_amc_lease_registry_destroy_offset "${_amc_lease_field_offset}")
            elseif(_amc_lease_field_name STREQUAL "acquire")
                set(_amc_lease_acquire_offset "${_amc_lease_field_offset}")
            elseif(_amc_lease_field_name STREQUAL "release")
                set(_amc_lease_release_offset "${_amc_lease_field_offset}")
            endif()
        endforeach()
    endif()
    string(JSON _amc_lease_status GET "${_amc_lease_json_text}" status)
    string(JSON _amc_lease_success GET "${_amc_lease_status}" ABIX_SUCCESS)
    string(JSON _amc_lease_error_invalid GET "${_amc_lease_status}" ABIX_ERROR_INVALID)
    string(JSON _amc_lease_error_not_found GET "${_amc_lease_status}" ABIX_ERROR_NOT_FOUND)
    string(JSON _amc_lease_error_stale_handle GET "${_amc_lease_status}" ABIX_ERROR_STALE_HANDLE)
    string(JSON _amc_lease_error_busy GET "${_amc_lease_status}" ABIX_ERROR_BUSY)
    string(JSON _amc_lease_error_unloading GET "${_amc_lease_status}" ABIX_ERROR_UNLOADING)
    if(
        NOT
        "${_amc_lease_abi_version_offset}"
        STREQUAL
        ""
        AND
        NOT
        "${_amc_lease_struct_size_offset}"
        STREQUAL
        ""
        AND
        NOT
        "${_amc_lease_host_context_offset}"
        STREQUAL
        ""
        AND
        NOT
        "${_amc_lease_registry_create_offset}"
        STREQUAL
        ""
        AND
        NOT
        "${_amc_lease_registry_destroy_offset}"
        STREQUAL
        ""
        AND
        NOT
        "${_amc_lease_acquire_offset}"
        STREQUAL
        ""
        AND
        NOT
        "${_amc_lease_release_offset}"
        STREQUAL
        "")
        set(AMC_ABIX_LEASE_API_VERSION "${_amc_lease_version}")
        set(AMC_ABIX_LEASE_API_SIZE "${_amc_lease_size}")
        set(AMC_ABIX_LEASE_API_ALIGN "${_amc_lease_align}")
        set(AMC_ABIX_LEASE_ABI_VERSION_OFFSET "${_amc_lease_abi_version_offset}")
        set(AMC_ABIX_LEASE_STRUCT_SIZE_OFFSET "${_amc_lease_struct_size_offset}")
        set(AMC_ABIX_LEASE_HOST_CONTEXT_OFFSET "${_amc_lease_host_context_offset}")
        set(AMC_ABIX_LEASE_REGISTRY_CREATE_OFFSET "${_amc_lease_registry_create_offset}")
        set(AMC_ABIX_LEASE_REGISTRY_DESTROY_OFFSET "${_amc_lease_registry_destroy_offset}")
        set(AMC_ABIX_LEASE_ACQUIRE_OFFSET "${_amc_lease_acquire_offset}")
        set(AMC_ABIX_LEASE_RELEASE_OFFSET "${_amc_lease_release_offset}")
        set(AMC_ABIX_LEASE_SUCCESS "${_amc_lease_success}")
        set(AMC_ABIX_LEASE_ERROR_INVALID "${_amc_lease_error_invalid}")
        set(AMC_ABIX_LEASE_ERROR_NOT_FOUND "${_amc_lease_error_not_found}")
        set(AMC_ABIX_LEASE_ERROR_STALE_HANDLE "${_amc_lease_error_stale_handle}")
        set(AMC_ABIX_LEASE_ERROR_BUSY "${_amc_lease_error_busy}")
        set(AMC_ABIX_LEASE_ERROR_UNLOADING "${_amc_lease_error_unloading}")
        message(STATUS "AMC: lease API layout from ${_amc_lease_json} (size ${AMC_ABIX_LEASE_API_SIZE})")
    else()
        message(WARNING "AMC: incomplete ABIX lease API metadata at ${_amc_lease_json}; using built-in layout")
    endif()
else()
    message(STATUS "AMC: ABIX lease API metadata not found; using built-in layout")
endif()
set(AMC_ABIX_LEASE_LAYOUT_DEFS
    AMC_ABIX_LEASE_API_VERSION=${AMC_ABIX_LEASE_API_VERSION}
    AMC_ABIX_LEASE_API_SIZE=${AMC_ABIX_LEASE_API_SIZE}
    AMC_ABIX_LEASE_API_ALIGN=${AMC_ABIX_LEASE_API_ALIGN}
    AMC_ABIX_LEASE_ABI_VERSION_OFFSET=${AMC_ABIX_LEASE_ABI_VERSION_OFFSET}
    AMC_ABIX_LEASE_STRUCT_SIZE_OFFSET=${AMC_ABIX_LEASE_STRUCT_SIZE_OFFSET}
    AMC_ABIX_LEASE_HOST_CONTEXT_OFFSET=${AMC_ABIX_LEASE_HOST_CONTEXT_OFFSET}
    AMC_ABIX_LEASE_REGISTRY_CREATE_OFFSET=${AMC_ABIX_LEASE_REGISTRY_CREATE_OFFSET}
    AMC_ABIX_LEASE_REGISTRY_DESTROY_OFFSET=${AMC_ABIX_LEASE_REGISTRY_DESTROY_OFFSET}
    AMC_ABIX_LEASE_ACQUIRE_OFFSET=${AMC_ABIX_LEASE_ACQUIRE_OFFSET}
    AMC_ABIX_LEASE_RELEASE_OFFSET=${AMC_ABIX_LEASE_RELEASE_OFFSET}
    AMC_ABIX_LEASE_SUCCESS=${AMC_ABIX_LEASE_SUCCESS}
    AMC_ABIX_LEASE_ERROR_INVALID=${AMC_ABIX_LEASE_ERROR_INVALID}
    AMC_ABIX_LEASE_ERROR_NOT_FOUND=${AMC_ABIX_LEASE_ERROR_NOT_FOUND}
    AMC_ABIX_LEASE_ERROR_STALE_HANDLE=${AMC_ABIX_LEASE_ERROR_STALE_HANDLE}
    AMC_ABIX_LEASE_ERROR_BUSY=${AMC_ABIX_LEASE_ERROR_BUSY}
    AMC_ABIX_LEASE_ERROR_UNLOADING=${AMC_ABIX_LEASE_ERROR_UNLOADING})

# EPCD owns the stable application-layer error identity. AMC requires Core
# (ErrorCode / static domains / conditions); Interface is used for registration
# when the installed or fetched EPCD provides it.
set(AMC_EPCD_REF "main" CACHE STRING "EPCD git revision used when FetchContent downloads EPCD")
# Older AMC revisions pinned a local-only tag that was never pushed to the
# public EPCD repository. Migrate that cache entry in place so an existing
# build directory does not keep failing on the missing ref.
if(AMC_EPCD_REF STREQUAL "v0.1.0-baseline")
    message(STATUS "AMC_EPCD_REF legacy tag v0.1.0-baseline -> main (EPCD has no such remote tag)")
    set(AMC_EPCD_REF "main" CACHE STRING "EPCD git revision used when FetchContent downloads EPCD" FORCE)
endif()
set(AMC_EPCD_FETCHED OFF)
find_package(EPCD 0.1 CONFIG QUIET COMPONENTS Core)
if(NOT EPCD_FOUND)
    set(AMC_EPCD_FETCHED ON)
    find_package(Git QUIET)
    if(NOT GIT_EXECUTABLE)
        message(FATAL_ERROR "git is required to fetch EPCD")
    endif()
    if(EXISTS "${AMC_DEPENDENCIES_DIR}/EPCD/CMakeLists.txt")
        message(
            STATUS
                "EPCD 0.1 package not found; using existing checkout at ${AMC_DEPENDENCIES_DIR}/EPCD (delete it to refetch)"
        )
        set(epcd_SOURCE_DIR "${AMC_DEPENDENCIES_DIR}/EPCD")
        set(epcd_BINARY_DIR "${CMAKE_BINARY_DIR}/epcd")
        add_subdirectory("${epcd_SOURCE_DIR}" "${epcd_BINARY_DIR}")
    else()
        message(STATUS "EPCD 0.1 package not found; fetching EPCD into ${AMC_DEPENDENCIES_DIR}")
        set(EPCD_BUILD_TESTS OFF CACHE BOOL "Do not build EPCD tests from the AMC checkout" FORCE)
        set(EPCD_INSTALL OFF CACHE BOOL "Do not install fetched EPCD" FORCE)
        fetchcontent_declare(
            epcd
            GIT_REPOSITORY https://github.com/Sukanle/EPCD.git
            GIT_TAG ${AMC_EPCD_REF}
            GIT_SHALLOW TRUE
            GIT_PROGRESS TRUE
            SOURCE_DIR ${AMC_DEPENDENCIES_DIR}/EPCD)
        fetchcontent_makeavailable(epcd)
    endif()
endif()
if(NOT TARGET EPCD::Core)
    message(FATAL_ERROR "EPCD::Core is unavailable; install EPCD or check the EPCD checkout")
endif()
set(AMC_EPCD_TARGETS EPCD::Core)
if(TARGET EPCD::Interface)
    list(APPEND AMC_EPCD_TARGETS EPCD::Interface)
    set(AMC_HAS_EPCD_INTERFACE ON)
else()
    set(AMC_HAS_EPCD_INTERFACE OFF)
endif()

find_package(LLVM CONFIG REQUIRED)
# Component libraries for the static fallback. `object`, `debuginfodwarf`,
# `debuginfopdb` and `demangle` are what the surface-coverage reader
# (amc coverage) needs; the shared `LLVM` library already carries them.
llvm_map_components_to_libnames(AMC_LLVM_COMPONENT_LIBS support object debuginfodwarf debuginfopdb demangle)
# LLVM's cxxflags include -D_GNU_SOURCE, but GCC/Clang on Linux already define
# it for C++, which produces a redefinition warning on every provider TU.
separate_arguments(AMC_LLVM_DEFINITIONS NATIVE_COMMAND "${LLVM_DEFINITIONS}")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(REMOVE_ITEM AMC_LLVM_DEFINITIONS "-D_GNU_SOURCE")
endif()

# Prefer the LLVM shared library so providers do not each embed a copy of
# LLVMSupport. Fall back to component static libraries when the installed LLVM
# has no dylib target (notably MSVC builds, where LLVM_BUILD_LLVM_DYLIB is
# unsupported).
option(AMC_LLVM_DYNAMIC "Link AMC providers against the shared LLVM library when available" ON)
set(AMC_LLVM_LINK_LIBRARIES ${AMC_LLVM_COMPONENT_LIBS})
if(AMC_LLVM_DYNAMIC AND TARGET LLVM AND LLVM_LINK_LLVM_DYLIB)
    set(AMC_LLVM_LINK_LIBRARIES LLVM)
    message(STATUS "LLVM providers: dynamic LLVM (${LLVM_PACKAGE_VERSION})")
else()
    message(STATUS "LLVM providers: static component libraries (${LLVM_PACKAGE_VERSION})")
endif()

# Unified LLVM/Clang interface. Any target may opt in with
# `target_link_libraries(<target> ... amc-llvm)`; the target carries include
# paths, LLVM compile definitions and the shared/static LLVM link choice.
add_library(amc-llvm INTERFACE)
add_library(AMC::llvm ALIAS amc-llvm)
# The include paths come from the LLVM package found by this build. They are
# kept in BUILD_INTERFACE so the installed package resolves LLVM from the
# consumer's own installation (see AMCConfig.cmake.in) instead of embedding
# this machine's prefix.
target_include_directories(
    amc-llvm
    SYSTEM
    INTERFACE $<BUILD_INTERFACE:${LLVM_INCLUDE_DIRS}> $<BUILD_INTERFACE:${CLANG_INCLUDE_DIRS}>)
target_compile_options(amc-llvm INTERFACE ${AMC_LLVM_DEFINITIONS})
target_link_libraries(amc-llvm INTERFACE ${AMC_LLVM_LINK_LIBRARIES})
set_target_properties(amc-llvm PROPERTIES EXPORT_NAME llvm)

# Use Clang through clang-cpp instead of find_package(Clang). Some packagers
# (notably MSYS2) export Clang target files that reference static archives they
# do not ship, so configuring fails even though clang-cpp is installed. Clang
# headers live under the same include root as LLVM's.
find_library(AMC_CLANG_CPP_LIBRARY NAMES clang-cpp HINTS ${LLVM_LIBRARY_DIRS})
if(NOT AMC_CLANG_CPP_LIBRARY)
    message(
        FATAL_ERROR
            "clang-cpp not found; install the Clang development libraries next to LLVM (LLVM_LIBRARY_DIRS=${LLVM_LIBRARY_DIRS})"
    )
endif()
if(NOT CLANG_INCLUDE_DIRS)
    set(CLANG_INCLUDE_DIRS ${LLVM_INCLUDE_DIRS})
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Dependencies.cmake)

set(AMC_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(AMC_INCLUDE_DIR ${AMC_SOURCE_DIR}/include)
set(SKL_ABIX_INC_DIR ${ABIX_INCLUDE_DIR})

find_program(AMC_CLANG_EXECUTABLE NAMES clang HINTS ${LLVM_TOOLS_BINARY_DIR})
if(AMC_CLANG_EXECUTABLE)
    execute_process(
        COMMAND ${AMC_CLANG_EXECUTABLE} -print-resource-dir OUTPUT_VARIABLE AMC_CLANG_RESOURCE_DIR
                                                                            OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()
if(NOT AMC_CLANG_RESOURCE_DIR)
    message(WARNING "Could not detect the Clang resource directory; amc-cpp may not find built-in headers")
endif()

# Shared artifact-layer targets get hidden visibility, a versioned SONAME and
# the `SKL_AMC_*` export contract. Static targets keep default visibility, so a
# bare `-Iinclude ... libabix-format.a` link (providers, generated consumers,
# interop fixtures) needs no export annotations to resolve.
function(amc_configure_artifact_target target)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(NOT AMC_ARTIFACT_SHARED)
        return()
    endif()
    set_target_properties(
        ${target}
        PROPERTIES
            C_VISIBILITY_PRESET
            hidden
            CXX_VISIBILITY_PRESET
            hidden
            VISIBILITY_INLINES_HIDDEN
            ON
            VERSION
            ${PROJECT_VERSION}
            SOVERSION
            ${AMC_ARTIFACT_SOVERSION})
    target_compile_definitions(${target} PUBLIC SKL_AMC_SHARED PRIVATE SKL_AMC_EXPORTS)
    if(APPLE)
        set_target_properties(${target} PROPERTIES INSTALL_RPATH "@loader_path")
    elseif(NOT WIN32)
        set_target_properties(${target} PROPERTIES INSTALL_RPATH "$ORIGIN")
    endif()
endfunction()

# Portable file I/O used by the artifact/compiler layers. Keeping it separate
# from AMC::util avoids a dependency cycle: libabix-format -> amc-io, while
# amc-util also consumes amc-io.
add_library(amc-io ${AMC_ARTIFACT_LIB_TYPE} ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Support/File.cpp)
target_include_directories(
    amc-io PUBLIC $<BUILD_INTERFACE:${AMC_INCLUDE_DIR}> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(amc-io PUBLIC amc-llvm)
target_compile_features(amc-io PUBLIC cxx_std_17)
set_target_properties(amc-io PROPERTIES EXPORT_NAME io OUTPUT_NAME amc-io)
amc_configure_artifact_target(amc-io)
add_library(AMC::io ALIAS amc-io)

# AMC owns the artifact-layer libraries (`format`, `abi`, `metadata`, `tools`).
# They are compiled in this project; ABIX supplies only the runtime headers and
# MICS. This keeps the AMC release independent without splitting the AMC core
# headers/namespaces across two repositories.
add_library(
    libabix-format
    ${AMC_ARTIFACT_LIB_TYPE}
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Version.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Core/Core.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/IR/ChangeKind.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Diagnostics/Error.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Diagnostics/Diagnostics.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Diagnostics/Verify.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Error.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/IR/Condition.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Semantic/Identity.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Semantic/Serialize.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Semantic/Sync.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/IR/LoweringJson.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/IR/Artifact.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/IR/TypeMapping.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Support/Json.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Support/LeaseRegistry.cpp
    ${AMC_SOURCE_DIR}/src/ljson/json.c
    ${AMC_SOURCE_DIR}/src/ljson/jnum.c
    ${AMC_SOURCE_DIR}/src/ljson/grisu2.c
    ${AMC_SOURCE_DIR}/src/ljson/dragonbox.c)
target_include_directories(
    libabix-format PUBLIC $<BUILD_INTERFACE:${AMC_INCLUDE_DIR}> $<BUILD_INTERFACE:${AMC_SOURCE_DIR}/include/ljson>
                          $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(
    libabix-format PUBLIC ABIX::runtime fmt::fmt MICS::MICS ${AMC_EPCD_TARGETS} Threads::Threads amc-io)
target_compile_features(libabix-format PUBLIC cxx_std_17)
set_target_properties(
    libabix-format
    PROPERTIES
        EXPORT_NAME
        format
        C_STANDARD
        23
        C_STANDARD_REQUIRED
        ON
        OUTPUT_NAME
        abix-format)
amc_configure_artifact_target(libabix-format)
if(AMC_HAS_EPCD_INTERFACE)
    target_compile_definitions(libabix-format PRIVATE AMC_HAS_EPCD_INTERFACE=1)
endif()
target_compile_definitions(libabix-format PRIVATE ${AMC_ABIX_OWNER_LAYOUT_DEFS} ${AMC_ABIX_LEASE_LAYOUT_DEFS})
target_compile_definitions(
    libabix-format
    PRIVATE
        JSON_PARSE_SKIP_COMMENT=1
        JSON_PARSE_LAST_COMMA=1
        JSON_PARSE_SPECIAL_CHAR=1
        JSON_PARSE_SPECIAL_QUOTES=0
        JSON_PARSE_HEX_NUM=0
        JSON_PARSE_SPECIAL_NUM=0
        JSON_PARSE_SPECIAL_DOUBLE=0
        JSON_PARSE_SINGLE_VALUE=1
        JSON_PARSE_FINISHED_CHAR=0
        JSON_ERROR_PRINT_ENABLE=0)

add_library(libabix-abi ${AMC_ARTIFACT_LIB_TYPE} ${AMC_SOURCE_DIR}/src/SKL/AMC/IR/Verify.cpp
            ${AMC_SOURCE_DIR}/src/SKL/AMC/IR/Compatibility.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/IR/CallAbi.cpp)
target_link_libraries(libabix-abi PUBLIC libabix-format)
set_target_properties(libabix-abi PROPERTIES EXPORT_NAME abi OUTPUT_NAME abix-abi)
amc_configure_artifact_target(libabix-abi)

add_library(amc-platform ${AMC_ARTIFACT_LIB_TYPE} ${AMC_SOURCE_DIR}/src/SKL/AMC/Platform/ELF.cpp
            ${AMC_SOURCE_DIR}/src/SKL/AMC/Platform/Symbol.cpp)
target_include_directories(
    amc-platform PUBLIC $<BUILD_INTERFACE:${AMC_INCLUDE_DIR}> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(amc-platform PUBLIC ABIX::runtime fmt::fmt amc-io)
target_compile_features(amc-platform PUBLIC cxx_std_17)
set_target_properties(amc-platform PROPERTIES EXPORT_NAME platform OUTPUT_NAME amc-platform)
amc_configure_artifact_target(amc-platform)

add_library(
    libabix-metadata
    ${AMC_ARTIFACT_LIB_TYPE}
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Artifact/Metadata.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Artifact/Materialize.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Query/Context.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Query/Query.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Query/Compatibility.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Query/Coverage.cpp)
# The query/context public headers expose llvm::raw_ostream, so the artifact
# library needs LLVM's include paths (and LLVM Support at link time) both for
# its own translation units and for anything that consumes AMC::metadata.
target_link_libraries(libabix-metadata PUBLIC libabix-abi libabix-format amc-platform amc-io amc-llvm)
set_target_properties(libabix-metadata PROPERTIES EXPORT_NAME metadata OUTPUT_NAME abix-metadata)
amc_configure_artifact_target(libabix-metadata)

add_library(
    libabix-tools
    ${AMC_ARTIFACT_LIB_TYPE}
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Core/Adapter.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Lua/Lua.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Wasm/Canonical.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Wasm/Classify.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Wasm/Bridge.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Wasm/Contract.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Wasm/RustGuest.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Wasm/CGuest.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Wasm/AssemblyScriptGuest.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Wasm/TypeScriptGuest.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Wasm/Wasm.cpp)
target_link_libraries(libabix-tools PUBLIC libabix-metadata libabix-format)
set_target_properties(libabix-tools PROPERTIES EXPORT_NAME tools OUTPUT_NAME abix-tools)
amc_configure_artifact_target(libabix-tools)

# M4: semantic -> ABI lowering pass. It links the semantic model to the ABI
# view without rewriting either; backends consume the resulting contract.
add_library(
    amc-pass
    STATIC
        ${AMC_SOURCE_DIR}/src/SKL/AMC/Pass/Lowering.cpp
        ${AMC_SOURCE_DIR}/src/SKL/AMC/Pass/Verify.cpp
        ${AMC_SOURCE_DIR}/src/SKL/AMC/Pass/Semantic.cpp
        ${AMC_SOURCE_DIR}/src/SKL/AMC/Pass/Artifact.cpp
        ${AMC_SOURCE_DIR}/src/SKL/AMC/Pass/Compatibility.cpp
        ${AMC_SOURCE_DIR}/src/SKL/AMC/Pass/TypeMapping.cpp
        ${AMC_SOURCE_DIR}/src/SKL/AMC/Pass/Pipeline.cpp)
target_include_directories(amc-pass PUBLIC ${AMC_INCLUDE_DIR})
target_link_libraries(amc-pass PUBLIC libabix-format libabix-abi amc-llvm)

# A4 Compilation module: configuration parsing and, later, the shared build
# pipeline. It is a build-tree library consumed by the CLI.
add_library(
    amc-compilation
    STATIC ${AMC_SOURCE_DIR}/src/SKL/AMC/Compilation/Config.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Compilation/Provider.cpp
           ${AMC_SOURCE_DIR}/src/SKL/AMC/Compilation/Meta.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Compilation/Build.cpp
           ${AMC_SOURCE_DIR}/src/SKL/AMC/Compilation/Cache.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Compilation/WasmContext.cpp
)
target_include_directories(amc-compilation PUBLIC ${AMC_INCLUDE_DIR})
target_link_libraries(
    amc-compilation
    PUBLIC
        libabix-format
        libabix-metadata
        libabix-tools
        amc-util
        amc-lang
        amc-pass
        tomlplusplus::tomlplusplus
        AMC::llvm)
target_compile_definitions(amc-compilation PRIVATE AMC_DEFAULT_PROVIDERS_FILE="${AMC_SOURCE_DIR}/providers.toml")
target_compile_definitions(amc-compilation PRIVATE ${AMC_ABIX_OWNER_LAYOUT_DEFS})

add_library(AMC::format ALIAS libabix-format)
add_library(AMC::abi ALIAS libabix-abi)
add_library(AMC::metadata ALIAS libabix-metadata)
add_library(AMC::tools ALIAS libabix-tools)
add_library(AMC::platform ALIAS amc-platform)

# AMC helpers (hex/name rendering, JSON text helpers and the structured error
# envelope).
add_library(
    amc-util STATIC ${AMC_SOURCE_DIR}/src/SKL/AMC/Util/Names.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Util/Json.cpp
                    ${AMC_SOURCE_DIR}/src/SKL/AMC/Util/Error.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Support/Process.cpp)
target_include_directories(amc-util PUBLIC ${AMC_INCLUDE_DIR})
target_link_libraries(amc-util PUBLIC libabix-format fmt::fmt amc-io)

add_library(
    amc-lang STATIC ${AMC_SOURCE_DIR}/src/SKL/AMC/Lang/Lang.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Lang/Target.cpp
                    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/CodeIn.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Codegen.cpp)
target_include_directories(amc-lang PUBLIC ${AMC_INCLUDE_DIR})
target_include_directories(amc-lang PRIVATE ${AMC_GENERATED_INCLUDE_DIR})
target_link_libraries(amc-lang PUBLIC amc-util amc-llvm fmt::fmt tomlplusplus::tomlplusplus)

add_library(amc-core INTERFACE)
target_link_libraries(
    amc-core
    INTERFACE
        libabix-format
        libabix-abi
        libabix-metadata
        libabix-tools
        amc-platform
        amc-util
        amc-llvm
        fmt::fmt)

add_executable(
    amc-cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Lang/Cpp/Cpp.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Cpp/Frontend.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Cpp/Toolchain.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Frontend/Cpp/Native.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Frontend/Cpp/Extractor.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Frontend/Cpp/Thunks.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Cpp/Backend.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Backend/Cpp/CppNames.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Backend/Cpp/Preamble.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Backend/Cpp/Projection.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Backend/Cpp/Interfaces.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Backend/Cpp/Handles.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Backend/Cpp/Errors.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Private/Backend/Cpp/StaticChecks.cpp)
target_include_directories(amc-cpp PRIVATE ${AMC_INCLUDE_DIR})
target_compile_definitions(amc-cpp PRIVATE ABIX_CLANG_RESOURCE_DIR="${AMC_CLANG_RESOURCE_DIR}")
target_link_libraries(
    amc-cpp PRIVATE amc-core amc-lang amc-llvm ${AMC_CLANG_CPP_LIBRARY} fmt::fmt tomlplusplus::tomlplusplus)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # LLVM 22's Clang headers inline LazyOffsetPtr::get() in a way GCC 15
    # diagnoses as a null `this` (a false positive) while building the C++
    # extractor and frontend.
    target_compile_options(amc-cpp PRIVATE -Wno-nonnull)
endif()
# clang-cpp may need the full LLVM dylib even when AMC_LLVM_LINK_LIBRARIES uses
# component libraries; keep the historical explicit target when available.
if(TARGET LLVM)
    target_link_libraries(amc-cpp PRIVATE LLVM)
endif()

add_executable(
    amc-rust ${AMC_SOURCE_DIR}/src/SKL/AMC/Lang/Rust/Rust.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Rust/Frontend.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Rust/Backend.cpp)
target_include_directories(amc-rust PRIVATE ${AMC_INCLUDE_DIR} ${AMC_GENERATED_INCLUDE_DIR})
target_compile_definitions(amc-rust PRIVATE ${AMC_ABIX_OWNER_LAYOUT_DEFS} ${AMC_ABIX_LEASE_LAYOUT_DEFS})
target_link_libraries(amc-rust PRIVATE amc-core amc-lang amc-llvm fmt::fmt)

add_executable(
    amc-zig
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Lang/Zig/Zig.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Backend/Zig/Backend.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Zig/Lexer.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Zig/Parser.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Zig/Layout.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Zig/Builder.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Zig/Frontend.cpp)
target_include_directories(amc-zig PRIVATE ${AMC_INCLUDE_DIR})
target_link_libraries(amc-zig PRIVATE amc-core amc-lang amc-llvm fmt::fmt)

add_executable(amc-zig-helper ${AMC_SOURCE_DIR}/tools/zig-helper/main.cpp)
target_include_directories(amc-zig-helper PRIVATE ${AMC_INCLUDE_DIR})
target_link_libraries(amc-zig-helper PRIVATE amc-llvm fmt::fmt)

add_executable(amc-cancel-test-provider ${AMC_SOURCE_DIR}/tests/providers/cancellation/cancellation_provider.cpp)
target_include_directories(amc-cancel-test-provider PRIVATE ${AMC_INCLUDE_DIR})
target_link_libraries(amc-cancel-test-provider PRIVATE amc-lang amc-llvm fmt::fmt)
set_target_properties(amc-cancel-test-provider PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

add_executable(
    amc
    ${AMC_SOURCE_DIR}/main.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/CLI.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Context.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Metadata.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Adapter.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Query.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Symbols.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Verify.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Diff.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Coverage.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Generate.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Cache.cpp
    ${AMC_SOURCE_DIR}/src/SKL/AMC/CLI/Support.cpp)
target_include_directories(amc PRIVATE ${AMC_INCLUDE_DIR})
target_compile_definitions(amc PRIVATE AMC_DEFAULT_PROVIDERS_FILE="${AMC_SOURCE_DIR}/providers.toml")
target_link_libraries(amc PRIVATE amc-core amc-compilation tomlplusplus::tomlplusplus)

add_executable(amc-dump ${AMC_SOURCE_DIR}/src/SKL/AMC/Tool/Dump/Dump.cpp
               ${AMC_SOURCE_DIR}/src/SKL/AMC/Tool/Dump/Json.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Tool/Dump/Text.cpp)
target_include_directories(amc-dump PRIVATE ${AMC_INCLUDE_DIR})
target_link_libraries(amc-dump PRIVATE amc-core)

add_executable(amc-mcp ${AMC_SOURCE_DIR}/src/SKL/AMC/Tool/MCP/MCP.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Tool/MCP/State.cpp
               ${AMC_SOURCE_DIR}/src/SKL/AMC/Tool/MCP/Tools.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Tool/MCP/Server.cpp)
target_include_directories(amc-mcp PRIVATE ${AMC_INCLUDE_DIR})
target_link_libraries(amc-mcp PRIVATE amc-core)

set_target_properties(
    amc
    amc-cpp
    amc-rust
    amc-zig
    amc-zig-helper
    amc-dump
    amc-mcp
    PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
if(AMC_ARTIFACT_SHARED OR AMC_ABIX_FETCHED)
    # Installed executables live in bin/ while the artifact layer (shared build)
    # and the fetched ABIX runtime libraries land in lib/, so the tools need an
    # explicit relative RPATH to find them.
    if(APPLE)
        set(_amc_artifact_exe_rpath "@loader_path/../lib")
    elseif(NOT WIN32)
        set(_amc_artifact_exe_rpath "$ORIGIN/../lib")
    endif()
    if(_amc_artifact_exe_rpath)
        set_target_properties(
            amc
            amc-cpp
            amc-rust
            amc-zig
            amc-zig-helper
            amc-dump
            amc-mcp
            PROPERTIES INSTALL_RPATH "${_amc_artifact_exe_rpath}")
    endif()
endif()
if(AMC_LLVM_DYNAMIC AND AMC_LLVM_LINK_LIBRARIES STREQUAL "LLVM")
    # Keep the LLVM shared-library directory in the installed RPATH so a
    # provider outside the default loader path still finds libLLVM.
    set_target_properties(amc-cpp amc-rust amc-zig amc-zig-helper PROPERTIES INSTALL_RPATH_USE_LINK_PATH ON)
endif()
configure_file(${AMC_SOURCE_DIR}/providers.toml ${CMAKE_BINARY_DIR}/bin/amc-providers.toml COPYONLY)

if(AMC_ENABLE_LLDB_PLUGIN)
    find_path(AMC_LLDB_INCLUDE_DIR NAMES lldb/API/LLDB.h)
    find_library(AMC_LLDB_LIBRARY NAMES lldb)
    if(AMC_LLDB_INCLUDE_DIR AND AMC_LLDB_LIBRARY AND EXISTS ${AMC_SOURCE_DIR}/tools/lldb_abix.cpp)
        add_library(amc-lldb MODULE ${AMC_SOURCE_DIR}/tools/lldb_abix.cpp)
        target_include_directories(amc-lldb PRIVATE ${AMC_INCLUDE_DIR})
        target_include_directories(amc-lldb SYSTEM PRIVATE ${AMC_LLDB_INCLUDE_DIR})
        target_link_libraries(amc-lldb PRIVATE amc-core ${AMC_LLDB_LIBRARY})
        set_target_properties(
            amc-lldb PROPERTIES OUTPUT_NAME abix_lldb LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    else()
        message(STATUS "LLDB not found: the AMC LLDB plugin will not be built")
    endif()
endif()

if(AMC_BUILD_TESTS)
    enable_testing()
endif()

if(AMC_BUILD_AUE AND NOT WIN32)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(LUA QUIET lua5.4)
    endif()
    if(NOT LUA_FOUND)
        find_path(LUA_INCLUDE_DIR lua.h PATH_SUFFIXES lua5.4)
        find_library(LUA_LIBRARY NAMES lua5.4 lua)
        if(LUA_INCLUDE_DIR AND LUA_LIBRARY)
            set(LUA_FOUND TRUE)
            set(LUA_INCLUDE_DIRS ${LUA_INCLUDE_DIR})
            set(LUA_LIBRARIES ${LUA_LIBRARY})
        endif()
    endif()
    if(LUA_FOUND)
        message(STATUS "Lua found: building the Aue conformance prototype")
        add_subdirectory(Aue)
    else()
        message(STATUS "Lua not found: Aue conformance prototype will not be built")
    endif()
endif()

if(AMC_BUILD_BENCHMARKS AND AMC_BENCHMARK_FOUND)
    enable_testing()
    add_subdirectory(bench)
endif()

if(AMC_BUILD_TESTS)
    add_executable(amc-semantic-test ${AMC_SOURCE_DIR}/tests/unit/semantic_model_test.cpp)
    target_include_directories(amc-semantic-test PRIVATE ${AMC_INCLUDE_DIR})
    target_link_libraries(amc-semantic-test PRIVATE amc-core fmt::fmt)
    set_target_properties(amc-semantic-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    add_test(NAME amc-semantic-test COMMAND amc-semantic-test)

    # Version gate: the packed numeric scheme, the header macros and the
    # runtime accessors must agree, in both the static and the shared build.
    add_executable(amc-version-test ${AMC_SOURCE_DIR}/tests/unit/version_test.cpp)
    target_include_directories(amc-version-test PRIVATE ${AMC_INCLUDE_DIR})
    target_link_libraries(amc-version-test PRIVATE amc-core fmt::fmt)
    set_target_properties(amc-version-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    add_test(NAME amc-version-test COMMAND amc-version-test)

    # WASM contract gate: canonical body/id against the ABIX vectors, stable
    # ordering, flat-POD offsets and the fail-closed classifier.
    add_executable(amc-wasm-test ${AMC_SOURCE_DIR}/tests/unit/wasm_contract_test.cpp)
    target_include_directories(amc-wasm-test PRIVATE ${AMC_INCLUDE_DIR})
    target_link_libraries(amc-wasm-test PRIVATE amc-core fmt::fmt)
    set_target_properties(amc-wasm-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    add_test(NAME amc-wasm-test COMMAND amc-wasm-test)

    # Host lifecycle gate: a busy unregister must also cover a running pin hook,
    # not just a non-zero lease count.
    add_executable(amc-lease-host-test ${AMC_SOURCE_DIR}/tests/unit/lease_host_test.cpp)
    target_include_directories(amc-lease-host-test PRIVATE ${AMC_INCLUDE_DIR})
    target_link_libraries(amc-lease-host-test PRIVATE amc-core fmt::fmt Threads::Threads)
    set_target_properties(amc-lease-host-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    add_test(NAME amc-lease-host-test COMMAND amc-lease-host-test)

    # Concurrency gate: state x event table plus a cooperative exhaustive
    # interleaver over the real lease/module code. The target compiles the Host
    # registry directly, so `-DAMC_TSAN=ON` instruments both the test and
    # LeaseRegistry.cpp without pulling the Clang/LLVM frontend into TSan.
    add_executable(amc-lease-interleaving-test ${AMC_SOURCE_DIR}/tests/unit/lease_interleaving_test.cpp
                   ${AMC_SOURCE_DIR}/src/SKL/AMC/Support/LeaseRegistry.cpp)
    target_include_directories(amc-lease-interleaving-test PRIVATE ${AMC_INCLUDE_DIR})
    target_compile_features(amc-lease-interleaving-test PRIVATE cxx_std_17)
    target_link_libraries(amc-lease-interleaving-test PRIVATE ABIX::runtime Threads::Threads)
    set_target_properties(amc-lease-interleaving-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    if(AMC_TSAN)
        target_compile_options(amc-lease-interleaving-test PRIVATE -fsanitize=thread -fno-omit-frame-pointer -g)
        target_link_options(amc-lease-interleaving-test PRIVATE -fsanitize=thread)
    endif()
    add_test(NAME amc-lease-interleaving-test COMMAND amc-lease-interleaving-test)

    if(AMC_TSAN)
        # The host stress test drives real threads through blocking pin/unpin
        # hooks. Compile the Host registry into this target as well so TSan sees
        # both sides of the synchronization.
        add_executable(amc-lease-host-tsan-test ${AMC_SOURCE_DIR}/tests/unit/lease_host_test.cpp
                       ${AMC_SOURCE_DIR}/src/SKL/AMC/Support/LeaseRegistry.cpp)
        target_include_directories(amc-lease-host-tsan-test PRIVATE ${AMC_INCLUDE_DIR})
        target_compile_features(amc-lease-host-tsan-test PRIVATE cxx_std_17)
        target_link_libraries(amc-lease-host-tsan-test PRIVATE ABIX::runtime fmt::fmt Threads::Threads)
        target_compile_options(amc-lease-host-tsan-test PRIVATE -fsanitize=thread -fno-omit-frame-pointer -g)
        target_link_options(amc-lease-host-tsan-test PRIVATE -fsanitize=thread)
        set_target_properties(amc-lease-host-tsan-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
        add_test(NAME amc-lease-host-tsan-test COMMAND amc-lease-host-tsan-test)
    endif()

    add_executable(amc-boundary-test ${AMC_SOURCE_DIR}/tests/unit/module_boundaries_test.cpp)
    target_include_directories(amc-boundary-test PRIVATE ${AMC_INCLUDE_DIR})
    target_link_libraries(amc-boundary-test PRIVATE amc-core fmt::fmt)
    set_target_properties(amc-boundary-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    add_test(NAME amc-boundary-test COMMAND amc-boundary-test)

    add_executable(amc-lowering-test ${AMC_SOURCE_DIR}/tests/unit/lowering_test.cpp)
    target_include_directories(amc-lowering-test PRIVATE ${AMC_INCLUDE_DIR})
    target_link_libraries(amc-lowering-test PRIVATE amc-core amc-pass fmt::fmt)
    set_target_properties(amc-lowering-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    add_test(NAME amc-lowering-test COMMAND amc-lowering-test)

    add_executable(
        amc-zig-frontend-test ${AMC_SOURCE_DIR}/tests/unit/zig_frontend_test.cpp
        ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Zig/Lexer.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Zig/Parser.cpp
        ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Zig/Layout.cpp ${AMC_SOURCE_DIR}/src/SKL/AMC/Frontend/Zig/Builder.cpp)
    target_include_directories(amc-zig-frontend-test PRIVATE ${AMC_INCLUDE_DIR})
    target_link_libraries(amc-zig-frontend-test PRIVATE amc-core amc-llvm fmt::fmt)
    set_target_properties(amc-zig-frontend-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    add_test(NAME amc-zig-frontend-test COMMAND amc-zig-frontend-test)

    add_executable(amc-call-abi-test ${AMC_SOURCE_DIR}/tests/unit/call_abi_test.cpp)
    target_include_directories(amc-call-abi-test PRIVATE ${AMC_INCLUDE_DIR})
    target_link_libraries(amc-call-abi-test PRIVATE amc-core Catch2::Catch2WithMain)
    set_target_properties(amc-call-abi-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    add_test(NAME amc-call-abi-test COMMAND amc-call-abi-test)

    add_executable(amc-pass-test ${AMC_SOURCE_DIR}/tests/unit/pass_test.cpp)
    target_include_directories(amc-pass-test PRIVATE ${AMC_INCLUDE_DIR})
    target_link_libraries(amc-pass-test PRIVATE amc-core amc-pass fmt::fmt)
    set_target_properties(amc-pass-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    add_test(NAME amc-pass-test COMMAND amc-pass-test)

    find_package(Catch2 3 QUIET)
    if(Catch2_FOUND)
        include(Catch)
        add_executable(amc-core-test ${AMC_SOURCE_DIR}/tests/unit/core_test.cpp)
        target_include_directories(amc-core-test PRIVATE ${AMC_INCLUDE_DIR})
        target_link_libraries(amc-core-test PRIVATE amc-core amc-compilation Catch2::Catch2WithMain)
        set_target_properties(amc-core-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
        add_test(NAME amc-core-test COMMAND amc-core-test)

        add_executable(amc-e2e-test ${AMC_SOURCE_DIR}/tests/e2e/e2e_test.cpp)
        target_include_directories(amc-e2e-test PRIVATE ${AMC_INCLUDE_DIR})
        target_link_libraries(amc-e2e-test PRIVATE amc-core Catch2::Catch2WithMain)
        set_target_properties(amc-e2e-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
        add_test(NAME amc-e2e-test COMMAND amc-e2e-test)
    else()
        message(STATUS "Catch2 v3 not found — AMC C++ tests will not be built")
    endif()
endif()

if(AMC_INSTALL)
    set(AMC_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/AMC")

    if(AMC_ABIX_FETCHED OR AMC_EPCD_FETCHED)
        # Fetched-dependency mode: a build-tree checkout is not part of AMC's
        # export set, so install the tools and headers without the CMake package.
        # The artifact libraries are still installed because the tools carry an
        # `$ORIGIN/../lib` RPATH in the shared configuration.
        message(STATUS "Fetched ABIX/EPCD mode: installing AMC tools/headers without the CMake package export")
        install(
            TARGETS
            amc
            amc-cpp
            amc-rust
            amc-zig
            amc-zig-helper
            amc-dump
            amc-mcp
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(
            TARGETS
            libabix-format
            libabix-abi
            libabix-metadata
            libabix-tools
            amc-platform
            amc-io
            ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        if(AMC_ABIX_FETCHED)
            # The fetched ABIX subproject produces the process-level runtime as
            # shared libraries in the build tree. Without them the installed
            # tools cannot start, in either build mode. `abix-binary` became a
            # separate NEEDED library in ABIX 0.6.0.
            install(
                DIRECTORY "${CMAKE_BINARY_DIR}/lib/"
                DESTINATION ${CMAKE_INSTALL_LIBDIR}
                FILES_MATCHING
                PATTERN "libabix-runtime-*"
                PATTERN "libabix-binary*"
                PATTERN "libabix-interface-abi*")
            if(WIN32)
                # On Windows the shared libraries live next to the tools, not in
                # lib/ (only the import libraries are there).
                install(
                    DIRECTORY "${CMAKE_BINARY_DIR}/bin/"
                    DESTINATION ${CMAKE_INSTALL_BINDIR}
                    FILES_MATCHING
                    PATTERN "libabix-*.dll")
            endif()
        endif()
    else()
        install(
            TARGETS
            amc
            amc-cpp
            amc-rust
            amc-zig
            amc-zig-helper
            amc-dump
            amc-mcp
            EXPORT AMCTargets
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(
            TARGETS
            libabix-format
            libabix-abi
            libabix-metadata
            libabix-tools
            amc-platform
            amc-llvm
            amc-io
            EXPORT AMCTargets
            ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

        install(EXPORT AMCTargets FILE AMCTargets.cmake NAMESPACE AMC:: DESTINATION ${AMC_CMAKE_INSTALL_DIR})

        configure_package_config_file(
            ${AMC_SOURCE_DIR}/cmake/AMCConfig.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/AMCConfig.cmake
            INSTALL_DESTINATION ${AMC_CMAKE_INSTALL_DIR}
            PATH_VARS CMAKE_INSTALL_INCLUDEDIR)

        write_basic_package_version_file(
            ${CMAKE_CURRENT_BINARY_DIR}/AMCConfigVersion.cmake
            VERSION ${PROJECT_VERSION}
            COMPATIBILITY SameMinorVersion)

        install(
            FILES ${CMAKE_CURRENT_BINARY_DIR}/AMCConfig.cmake ${CMAKE_CURRENT_BINARY_DIR}/AMCConfigVersion.cmake
            ${AMC_SOURCE_DIR}/cmake/AMC.cmake DESTINATION ${AMC_CMAKE_INSTALL_DIR})
    endif()

    if(AMC_BUILD_RUST_HELPER)
        install(PROGRAMS "${AMC_RUST_HELPER_BINARY}" DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()
    install(FILES ${AMC_SOURCE_DIR}/providers.toml DESTINATION ${CMAKE_INSTALL_BINDIR} RENAME amc-providers.toml)
    install(DIRECTORY ${AMC_CODEIN_DIR}/ DESTINATION ${CMAKE_INSTALL_DATADIR}/AMC/CodeIn)
    install(
        DIRECTORY ${AMC_SOURCE_DIR}/include/SKL/AMC
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/SKL
        PATTERN "Private" EXCLUDE)
    if(AMC_INSTALL_PRIVATE_HEADERS)
        # Private implementation headers are only useful to embedders that build
        # against AMC internals; they are opt-in and never part of the public
        # include surface.
        install(DIRECTORY ${AMC_SOURCE_DIR}/include/SKL/AMC/Private DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/SKL/AMC)
    endif()
    install(DIRECTORY ${AMC_SOURCE_DIR}/include/ljson DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(
        FILES ${AMC_SOURCE_DIR}/LICENSE ${AMC_SOURCE_DIR}/NOTICE ${AMC_SOURCE_DIR}/THIRD_PARTY_NOTICES.md
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/licenses/AMC)
endif()

find_program(AMC_PYTHON_EXECUTABLE NAMES python3 python)
if(AMC_BUILD_TESTS AND AMC_INSTALL AND AMC_PYTHON_EXECUTABLE AND NOT AMC_ABIX_FETCHED AND NOT AMC_EPCD_FETCHED)
    add_test(
        NAME amc-package-test
        COMMAND
            ${AMC_PYTHON_EXECUTABLE}
            ${AMC_SOURCE_DIR}/tests/cli/amc_package_test.py
            ${CMAKE_BINARY_DIR}
            ${AMC_SOURCE_DIR}
            --abix-dir=${ABIX_DIR}
            --epcd-dir=${EPCD_DIR}
            --fmt-dir=${fmt_DIR}
            --cxx=${CMAKE_CXX_COMPILER})
    set_tests_properties(amc-package-test PROPERTIES TIMEOUT 180)
    if(DEFINED ENV{KEEP_ARTIFACTS} AND "$ENV{KEEP_ARTIFACTS}" STREQUAL "1")
        set_tests_properties(amc-package-test PROPERTIES ENVIRONMENT "KEEP_ARTIFACTS=1")
    endif()
endif()

if(AMC_BUILD_TESTS AND AMC_PYTHON_EXECUTABLE)
    # A MinGW/UCRT64 build targets `*-windows-gnu`, but rustup often defaults to
    # the MSVC toolchain on Windows. The helper's stable layout probe refuses
    # cross-target layouts, and MSVC rustc cannot link MinGW archives, so run
    # the Rust-facing tests with an installed GNU toolchain when one exists.
    set(AMC_RUST_TEST_TOOLCHAIN "")
    if(WIN32 AND MINGW)
        find_program(AMC_RUSTUP_EXECUTABLE rustup)
        find_program(AMC_RUSTC_EXECUTABLE rustc)
        if(AMC_RUSTUP_EXECUTABLE AND AMC_RUSTC_EXECUTABLE)
            execute_process(
                COMMAND "${AMC_RUSTC_EXECUTABLE}" -vV OUTPUT_VARIABLE _amc_rustc_facts ERROR_QUIET
                                                                      OUTPUT_STRIP_TRAILING_WHITESPACE)
            if(_amc_rustc_facts MATCHES "host: ([^\r\n]+)")
                set(_amc_rustc_host "${CMAKE_MATCH_1}")
                if(_amc_rustc_host MATCHES "-windows-msvc$")
                    execute_process(
                        COMMAND "${AMC_RUSTUP_EXECUTABLE}" toolchain list
                        OUTPUT_VARIABLE _amc_rustup_toolchains ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
                    if(_amc_rustup_toolchains MATCHES "(^|\n)([A-Za-z0-9._-]+-windows-gnu)")
                        set(AMC_RUST_TEST_TOOLCHAIN "${CMAKE_MATCH_2}")
                        message(STATUS "Rust tests use ${AMC_RUST_TEST_TOOLCHAIN} to match the MinGW target")
                    else()
                        message(
                            WARNING "AMC targets windows-gnu but no *-windows-gnu rustup toolchain is installed; "
                                    "the Rust helper and Rust link tests will fail")
                    endif()
                endif()
            endif()
        endif()
    endif()
    set(_amc_rust_test_env "")
    if(AMC_RUST_TEST_TOOLCHAIN)
        set(_amc_rust_test_env "RUSTUP_TOOLCHAIN=${AMC_RUST_TEST_TOOLCHAIN}")
    endif()

    # Most Rust fixtures are standalone `rustc` consumers. They opt into the
    # embedded metadata parser so they do not need an `--extern` dependency;
    # the shared-metadata and Cargo fixtures clear this variable to exercise the
    # default shared projection.
    set(_amc_test_env "ABIX_INCLUDE_DIRS=${AMC_ABIX_INCLUDE_DIRS_ENV}" "CXX=${CMAKE_CXX_COMPILER}"
        "AMC_RUST_EMBEDDED_METADATA=1")
    if(AMC_RUST_TEST_TOOLCHAIN)
        list(APPEND _amc_test_env "RUSTUP_TOOLCHAIN=${AMC_RUST_TEST_TOOLCHAIN}")
    endif()

    add_test(
        NAME amc-feature-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/feature_test.py
                                      ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    # Surface coverage gate: undeclared exports and vtable/typeinfo evidence.
    add_test(
        NAME amc-surface-coverage-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/surface_coverage_test.py ${CMAKE_BINARY_DIR}/bin
                ${AMC_SOURCE_DIR})
    # Header-vs-binary layout check: declared records against DWARF.
    add_test(
        NAME amc-layout-coverage-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/layout_coverage_test.py ${CMAKE_BINARY_DIR}/bin
                ${AMC_SOURCE_DIR})
    set_tests_properties(amc-layout-coverage-test PROPERTIES ENVIRONMENT "${_amc_test_env}")
    # Windows counterpart: declared records against a PE/COFF PDB.
    add_test(
        NAME amc-pdb-coverage-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/pdb_coverage_test.py
                                           ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-pdb-coverage-test PROPERTIES ENVIRONMENT "${_amc_test_env}")
    # Fail-closed frontend: unsupported constructs stop the build unless an
    # explicit [[ignore]] acknowledges them.
    add_test(
        NAME amc-fail-closed-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/fail_closed_test.py
                                          ${CMAKE_BINARY_DIR}/bin)
    # Generated-output determinism: two different checkout paths, identical
    # bytes for the artifact, sidecars and every backend projection.
    add_test(
        NAME amc-generation-determinism-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/generation_determinism_test.py
                ${CMAKE_BINARY_DIR}/bin)
    # WASM contract sidecar: CLI output shape, determinism, host identity and
    # fail-closed classification.
    add_test(
        NAME amc-wasm-generate-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/wasm_generate_test.py
                                            ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    # WASM v0.5.2 runtime line: Rust guest SDK builds for wasm32 and calls the
    # bridge imports; the generated host bridge core enforces handles,
    # capabilities and EPCD errors.
    add_test(
        NAME amc-wasm-guest-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/wasm_guest_test.py
                                         ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-wasm-guest-test PROPERTIES ENVIRONMENT "${_amc_test_env}")
    add_test(
        NAME amc-wasm-c-guest-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/wasm_c_guest_test.py
                                           ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-wasm-c-guest-test PROPERTIES ENVIRONMENT "${_amc_test_env}")
    add_test(
        NAME amc-wasm-assemblyscript-guest-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/wasm_assemblyscript_guest_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-wasm-typescript-guest-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/wasm_typescript_guest_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-wasm-bridge-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/wasm_bridge_test.py
                                          ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-wasm-contract-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/wasm_contract_test.py
                                            ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    # Architecture matrix: a target without a call-ABI classifier must not be
    # reported as compatible by `amc verify` unless the user opts into
    # layout-only verification.
    add_test(
        NAME amc-arch-verify-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/arch_verify_test.py
                                          ${CMAKE_BINARY_DIR}/bin)
    # C++ projections from two artifacts must not collide: package namespaces
    # are inline so one artifact keeps the historical spelling and two artifacts
    # can be included in one TU via skl::amc::generated::<package>.
    add_test(
        NAME amc-cpp-namespace-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/cpp_namespace_test.py
                                            ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-cpp-namespace-test PROPERTIES ENVIRONMENT "${_amc_test_env}")
    # Hostile corpus: real public headers, published support/reject/ignore
    # matrix. Missing system headers are reported as SKIP.
    add_test(
        NAME amc-hostile-corpus-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/corpus/hostile_corpus_test.py ${CMAKE_BINARY_DIR}/bin)
    # Killer demo: one real zlib provider, C++/Rust/Zig/Lua consumers, plus the
    # layout, signature and mismatched-.so failure demonstrations.
    add_test(
        NAME amc-killer-demo-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/killer/killer_demo_test.py
                                          ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-killer-demo-test PROPERTIES ENVIRONMENT "${_amc_test_env}" TIMEOUT 300)
    # Brownfield demo: no provider source at all. A system zlib.h and the
    # system libz.so are the only inputs; stage 2 deletes the producer config
    # and consumes the artifact with C++/Rust/Zig/Lua. The coverage gate then
    # reports the difference between the declared and the exported surface.
    add_test(
        NAME amc-brownfield-demo-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/brownfield/brownfield_demo_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-brownfield-demo-test PROPERTIES ENVIRONMENT "${_amc_test_env}" TIMEOUT 300)
    if(AMC_ABIX_RUNTIME_PROFILE STREQUAL "c")
        # Generated C++ must compile and run without libstdc++ when ABIX is
        # built with the C/freestanding synchronization profile.
        add_test(
            NAME amc-freestanding-generated-test
            COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/corpus/freestanding_generated_test.py
                    ${CMAKE_BINARY_DIR} ${AMC_SOURCE_DIR})
        set_tests_properties(amc-freestanding-generated-test PROPERTIES ENVIRONMENT "${_amc_test_env}")
    endif()
    # Only the shared build has a reviewable C++ ABI; the static build reports
    # SKIP from inside the script.
    add_test(
        NAME amc-abi-export-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/abi/export_surface_test.py
                                         ${CMAKE_BINARY_DIR})
    add_test(
        NAME amc-windows-call-abi-test COMMAND ${AMC_PYTHON_EXECUTABLE}
                                               ${AMC_SOURCE_DIR}/tests/cross/windows_call_abi_test.py ${AMC_SOURCE_DIR})
    set_tests_properties(amc-windows-call-abi-test PROPERTIES TIMEOUT 240)
    add_test(
        NAME amc-rust-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/conformance_test.py
                                   ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-layout-probe-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/layout_probe_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-semantic-schema-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/semantic_schema_test.py
                ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-helper-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/helper_skeleton_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-expose-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/expose_handoff_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-container-adapt-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/container_adapt_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-box-adapt-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/box_adapt_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-shared-metadata-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/shared_metadata_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-workspace-example-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/workspace_example_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-contract-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/contract_handoff_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-clong-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/rust/c_long_default_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-rust-panic-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/interop/panic_test.py
                                         ${CMAKE_BINARY_DIR}/bin)
    add_test(
        NAME amc-zig-helper-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/zig/helper_test.py
                                         ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-zig-helper-test PROPERTIES TIMEOUT 180)
    add_test(
        NAME amc-zig-layout-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/zig/layout_test.py
                                         ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-zig-layout-test PROPERTIES TIMEOUT 180)
    add_test(
        NAME amc-zig-source-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/zig/frontend_test.py
                                         ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-zig-source-test PROPERTIES TIMEOUT 180)
    add_test(
        NAME amc-zig-source-interop-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/zig/interop_test.py ${CMAKE_BINARY_DIR}/bin
                ${AMC_SOURCE_DIR})
    set_tests_properties(amc-zig-source-interop-test PROPERTIES TIMEOUT 300)
    add_test(
        NAME amc-zig-project-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/zig/project_test.py
                                          ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-zig-project-test PROPERTIES TIMEOUT 180)
    add_test(
        NAME amc-zig-oracle-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/zig/oracle_test.py
                                         ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    set_tests_properties(amc-zig-oracle-test PROPERTIES TIMEOUT 300)
    if(_amc_rust_test_env)
        set_tests_properties(
            amc-rust-test
            amc-rust-layout-probe-test
            amc-rust-semantic-schema-test
            amc-rust-helper-test
            amc-rust-expose-test
            amc-rust-container-adapt-test
            amc-rust-box-adapt-test
            amc-rust-shared-metadata-test
            amc-rust-workspace-example-test
            amc-rust-contract-test
            amc-rust-clong-test
            amc-rust-panic-test
            PROPERTIES ENVIRONMENT "${_amc_rust_test_env}")
    endif()
    add_test(
        NAME amc-cancellation-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/providers/cancellation/cancellation_test.py
                ${CMAKE_BINARY_DIR}/bin)
    add_test(
        NAME amc-interop-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/interop/interop_test.py
                                      ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-expose-interop-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/interop/expose_test.py
                                             ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-string-encoding-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/interop/string_encoding_test.py ${CMAKE_BINARY_DIR}/bin
                ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-m7-interop-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/interop/m7/m7_test.py
                                         ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-lease-interop-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/interop/lease/lease_test.py
                                            ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-opencv-bridge-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/interop/opencv/opencv_bridge_test.py
                ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-cmake-integration-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/cmake_integration_test.py ${CMAKE_BINARY_DIR}/bin
                ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-elf-pe-metadata-test
        COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/elf_pe_metadata_test.py ${CMAKE_BINARY_DIR}/bin
                ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-bootstrap-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/bootstrap_test.py
                                        ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-provider-path-test COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tests/cli/provider_path_test.py
                                            ${CMAKE_BINARY_DIR}/bin ${AMC_SOURCE_DIR})
    add_test(
        NAME amc-boundary-contracts COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tools/check_module_boundaries.py
                                            --contracts-only)
    add_test(
        NAME amc-boundary-edges COMMAND ${AMC_PYTHON_EXECUTABLE} ${AMC_SOURCE_DIR}/tools/check_module_boundaries.py
                                        --strict)
    set_tests_properties(amc-boundary-contracts amc-boundary-edges PROPERTIES TIMEOUT 60)
    set_tests_properties(amc-opencv-bridge-test PROPERTIES TIMEOUT 180)

    set_tests_properties(
        amc-feature-test
        amc-rust-test
        amc-rust-expose-test
        amc-rust-container-adapt-test
        amc-rust-box-adapt-test
        amc-rust-shared-metadata-test
        amc-rust-workspace-example-test
        amc-rust-contract-test
        amc-rust-clong-test
        amc-rust-panic-test
        amc-cancellation-test
        amc-interop-test
        amc-expose-interop-test
        amc-m7-interop-test
        amc-lease-interop-test
        amc-opencv-bridge-test
        amc-cmake-integration-test
        amc-elf-pe-metadata-test
        amc-bootstrap-test
        amc-provider-path-test
        amc-surface-coverage-test
        PROPERTIES ENVIRONMENT "${_amc_test_env}" TIMEOUT 180)
endif()

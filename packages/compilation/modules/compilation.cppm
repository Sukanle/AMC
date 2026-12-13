// Native interface module for skl.amc.compilation.
//
// The declarations are split into interface partitions (see
// tools/gen_native_partitions.py); this unit re-exports them so
// `import skl.amc.compilation;` keeps working.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.compilation;

export import :build_api;
export import :cache_api;
export import :compilation_api;
export import :config_api;
export import :meta_api;
export import :provider_api;
export import :reflect_api;
export import :wasmcontext_api;

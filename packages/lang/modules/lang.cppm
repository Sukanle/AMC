// Native interface module for skl.amc.lang.
//
// The declarations are split into interface partitions (see
// tools/gen_native_partitions.py); this unit re-exports them so
// `import skl.amc.lang;` keeps working.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.lang;

export import :lang_api;
export import :target_api;
export import :codein_api;
export import :codegen_api;

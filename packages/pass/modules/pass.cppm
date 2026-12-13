// Native interface module for skl.amc.pass.
//
// The declarations are split into interface partitions (see
// tools/gen_native_partitions.py); this unit re-exports them so
// `import skl.amc.pass;` keeps working.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.pass;

export import :artifact_api;
export import :compatibility_api;
export import :lowering_api;
export import :pass_api;
export import :pipeline_api;
export import :semantic_api;
export import :typemapping_api;
export import :verify_api;

// Native interface module for skl.amc.query.
//
// The declarations are split into interface partitions (see
// tools/gen_native_partitions.py); this unit re-exports them so
// `import skl.amc.query;` keeps working.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.query;

export import :compatibility_api;
export import :context_api;
export import :coverage_api;
export import :query_api;

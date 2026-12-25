// Interface module for the metadata C ABI package. The exported surface is the
// C header `SKL/AMC/Metadata/CAPI.h`; this module exists so the implementation
// unit can reuse the C++ modules without leaking them to a C consumer.
module;
#include "SKL/AMC/Macros.h"

export module skl.amc.metadata_capi;

export import skl.amc.artifact;
export import skl.amc.core;
export import skl.amc.platform;

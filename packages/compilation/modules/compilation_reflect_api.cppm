// Interface partition `reflect_api` of skl.amc.compilation.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include "MICS.h"

export module skl.amc.compilation:reflect_api;

export import :cache_api;
import skl.amc.core;
import skl.amc.backend;
import skl.amc.pass;
import skl.mics;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

SKL_RFS_ENUM(skl::amc::CacheStatus)
SKL_RFS_ENUM_VALUE(skl::amc::CacheStatus::HIT, "hit")
SKL_RFS_ENUM_VALUE(skl::amc::CacheStatus::MISS, "miss")
SKL_RFS_ENUM_VALUE(skl::amc::CacheStatus::CORRUPTED, "corrupted")
SKL_RFS_ENUM_VALUE(skl::amc::CacheStatus::INVALID_MANIFEST, "invalid_manifest")
SKL_RFS_ENUM_VALUE(skl::amc::CacheStatus::SCHEMA_MISMATCH, "schema_mismatch")
SKL_RFS_ENUM()

SKL_RFS_ENUM(skl::amc::CacheAction)
SKL_RFS_ENUM_VALUE(skl::amc::CacheAction::STATS, "stats")
SKL_RFS_ENUM_VALUE(skl::amc::CacheAction::PRUNE, "prune")
SKL_RFS_ENUM()

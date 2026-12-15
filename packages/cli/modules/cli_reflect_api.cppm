// Interface partition `reflect_api` of skl.amc.cli.
// Written by tools/gen_native_partitions.py.
module;
#include "SKL/AMC/Macros.h"
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"
#include "MICS.h"

export module skl.amc.cli:reflect_api;

export import :cli_api;
import skl.amc.core;
import skl.amc.compilation;
import skl.amc.query;
import skl.amc.pass;
import skl.mics;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

// Command spellings are the single source of truth for both LLVM subcommand
// dispatch and `--help`. Keep `Command::NONE` unregistered so it is only used
// as the lookup fallback.
SKL_RFS_ENUM(skl::amc::support::Command)
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::BUILD, "build")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::BUNDLE, "bundle")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::CONTEXT, "context")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::METADATA, "metadata")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::ADAPTER, "adapter")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::QUERY, "query")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::INSPECT, "inspect")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::VALIDATE, "validate")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::PUBLISH, "publish")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::FETCH, "fetch")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::VERIFY, "verify")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::TARGET, "target")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::DIFF, "diff")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::COMPATIBILITY, "compatibility")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::COVERAGE, "coverage")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::CACHE, "cache")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::GENERATE, "generate")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::BACKEND, "backend")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::FRONTEND, "frontend")
SKL_RFS_ENUM_VALUE(skl::amc::support::Command::PLUGIN, "plugin")
SKL_RFS_ENUM()

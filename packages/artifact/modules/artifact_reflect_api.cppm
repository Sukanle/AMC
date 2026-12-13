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

module;
#include "SKL/AMC/Macros.h"
namespace skl::mics::ct {}
namespace skl::mics::rt {}
namespace skl::mics::utils {}
#include "MICS.h"

export module skl.amc.artifact:reflect_api;

export import :metadata_api;
import skl.amc.core;
import skl.amc.platform;
import skl.mics;
import skl.abix.interface;
import skl.abix.runtime;
import skl.abix.binary;
import skl.abix.metadata;
import skl.abix.model;
import skl.abix.error;
import skl.abix.utils;

SKL_RFS_ENUM(skl::amc::TargetVerificationStatus)
SKL_RFS_ENUM_VALUE(skl::amc::TargetVerificationStatus::COMPATIBLE, "compatible")
SKL_RFS_ENUM_VALUE(skl::amc::TargetVerificationStatus::INCOMPATIBLE, "incompatible")
SKL_RFS_ENUM_VALUE(skl::amc::TargetVerificationStatus::UNVERIFIABLE, "unverifiable")
SKL_RFS_ENUM()

/** @file ArdaComputePch.h
 * Precompiled header for the ArdaNativeCompute core module.
 */
#pragma once

#include "NativeCompute/ArdaNativeCompute.h"
#include "RHI/Interop/ArdaHostInteropService.h"
#include "RHI/Pipelines/ArdaRHIComputePipeline.h"
#include "RHI/Scheduling/ArdaRHIResourceCopies.h"
#include "RHI/Shaders/ArdaRHIBindingLayout.h"
#include "RHI/Shaders/ArdaRHIBindingSet.h"
#include "RHI/Shaders/ArdaRHIShader.h"

#include <EASTL/algorithm.h>
#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/unordered_map.h>
#include <EASTL/vector.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <shared_mutex>

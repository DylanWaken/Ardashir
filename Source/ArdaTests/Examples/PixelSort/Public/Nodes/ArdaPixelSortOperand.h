#pragma once

#include "ArdaPixelSortKernelParameters.h"
#include "NativeCompute/ArdaNativeCompute.h"
#include <filesystem>

namespace arda
{
	inline constexpr char ArdaPixelSortOperandId[] = "PixelSort.Radix";

	FArdaRHIStatus EnsurePixelSortOperandRegistered();
	FArdaRHIStatus LoadPixelSortPlugin(const std::filesystem::path& KernelExtensionPath);
	FArdaRHIStatus CheckPixelSortNativeSupport(const IArdaRHIDevice* Device);
	FArdaComputeInvocation MakePixelSortInvocation(FArdaRHITextureRef Input,
	    FArdaRHITextureRef Output,
	    FArdaPixelSortShaderConstants Constants);
}

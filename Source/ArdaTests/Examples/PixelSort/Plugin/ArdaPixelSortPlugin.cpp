/** Standalone external dynamic Kernel Extension for PixelSort.
 *
 * Built completely outside Ardashir's CMake graph. Packages multi-architecture CUDA cubins
 * (e.g. sm86, sm89, sm120) and owns architecture + orientation/dimension kernel selection.
 */
#include "NativeCompute/ArdaComputeKernelExtensionAbi.h"
#include "RHI/Resources/ArdaRHIFormat.h"
#include "Nodes/ArdaPixelSortKernelParameters.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
#include "ArdaPixelSortPluginBinaries.inl"

	constexpr uint32_t ArdaPixelSortFormatRGBA8UInt = static_cast<uint32_t>(arda::EArdaRHIFormat::RGBA8UInt);
	constexpr uint32_t ArdaPixelSortStateUnorderedAccess = arda::ArdaComputeExtStateUnorderedAccess;

	bool IsCompatibleArch(const arda::FArdaComputeKernelBinaryDescV1& Binary, uint32_t DeviceArch) noexcept
	{
		if (!DeviceArch || !Binary.mTargetArch)
		{
			return true;
		}
		if (Binary.mbExactArch)
		{
			return Binary.mTargetArch == DeviceArch;
		}
		return (Binary.mTargetArch / 10) == (DeviceArch / 10) && Binary.mTargetArch <= DeviceArch;
	}

	arda::EArdaComputeExtStatus ValidatePixelSortKernelInvocation(const arda::FArdaComputeKernelSelectInputV1* Input,
	    char* OutError,
	    size_t OutErrorCapacity)
	{
		if (!Input || Input->mResourceCount != 2 || !Input->mParameters ||
		    Input->mParameterSize != sizeof(arda::FArdaPixelSortKernelParameters))
		{
			if (OutError && OutErrorCapacity)
			{
				std::snprintf(OutError, OutErrorCapacity, "PixelSort kernel expects two textures and 32-byte params.");
			}
			return arda::EArdaComputeExtStatus::InvalidArgument;
		}
		arda::FArdaPixelSortKernelParameters Params{};
		std::memcpy(&Params, Input->mParameters, sizeof(Params));
		const auto& C = Params.mConstants;
		if (!C.mWidth || !C.mHeight || C.mChannel > 2 || C.mThreshold > 255)
		{
			if (OutError && OutErrorCapacity)
			{
				std::snprintf(OutError,
				    OutErrorCapacity,
				    "PixelSort kernel needs nonempty dimensions, channel 0..2, and threshold 0..255.");
			}
			return arda::EArdaComputeExtStatus::InvalidArgument;
		}
		return arda::EArdaComputeExtStatus::Ok;
	}

	arda::EArdaComputeExtStatus SelectPixelSortKernel(const arda::FArdaComputeKernelSelectInputV1* Input,
	    arda::FArdaComputeKernelSelectionV1* OutSelection)
	{
		if (!Input || !OutSelection)
		{
			return arda::EArdaComputeExtStatus::InvalidArgument;
		}
		bool bVertical = false;
		uint32_t Width = 1;
		uint32_t Height = 1;
		if (!Input->mbProbeOnly)
		{
			if (!Input->mParameters || Input->mParameterSize != sizeof(arda::FArdaPixelSortKernelParameters))
			{
				std::snprintf(OutSelection->mErrorMessage,
				    sizeof(OutSelection->mErrorMessage),
				    "PixelSort kernel parameter size mismatch.");
				return arda::EArdaComputeExtStatus::InvalidArgument;
			}
			arda::FArdaPixelSortKernelParameters Params{};
			std::memcpy(&Params, Input->mParameters, sizeof(Params));
			Width = Params.mConstants.mWidth;
			Height = Params.mConstants.mHeight;
			bVertical = Height > Width;
		}

		const uint32_t BinaryCount =
		    static_cast<uint32_t>(sizeof(gArdaPixelSortBinaries) / sizeof(gArdaPixelSortBinaries[0]));
		const uint32_t DeviceArch = Input->mDevice.mComputeArch;
		uint32_t BestIndex = BinaryCount;
		uint32_t BestArch = 0;
		for (uint32_t I = 0; I < BinaryCount; ++I)
		{
			const auto& Bin = gArdaPixelSortBinaries[I];
			const bool bIsColumnKernel = std::strcmp(Bin.mEntryPoint, "ArdaPixelSortColumns") == 0;
			if (!Input->mbProbeOnly && bIsColumnKernel != bVertical)
			{
				continue;
			}
			if (!IsCompatibleArch(Bin, DeviceArch))
			{
				continue;
			}
			if (BestIndex == BinaryCount || Bin.mTargetArch > BestArch)
			{
				BestIndex = I;
				BestArch = Bin.mTargetArch;
			}
		}
		if (BestIndex == BinaryCount)
		{
			std::snprintf(OutSelection->mErrorMessage,
			    sizeof(OutSelection->mErrorMessage),
			    "PixelSort kernel extension has no compiled binary for SM %u.",
			    DeviceArch);
			return arda::EArdaComputeExtStatus::Unsupported;
		}

		OutSelection->mBinaryIndex = BestIndex;
		if (!Input->mbProbeOnly)
		{
			const uint32_t Threads = bVertical ? arda::ArdaPixelSortColumnThreads : arda::ArdaPixelSortRowThreads;
			const uint32_t Tile = Threads * arda::ArdaPixelSortItemsPerThread;
			const uint32_t Length = bVertical ? Height : Width;
			OutSelection->mLaunch.mGridSize[0] = 1 + (Length - 1) / Tile;
			OutSelection->mLaunch.mGridSize[1] = bVertical ? Width : Height;
			OutSelection->mLaunch.mGridSize[2] = 1;
			OutSelection->mLaunch.mBlockSize[0] = Threads;
			OutSelection->mLaunch.mBlockSize[1] = 1;
			OutSelection->mLaunch.mBlockSize[2] = 1;
			OutSelection->mLaunch.mSharedMemoryBytes = 0;
		}
		return arda::EArdaComputeExtStatus::Ok;
	}

	const arda::FArdaComputeKernelSlotDescV1 gSlots[] = {{"Input",
	                                                         arda::EArdaComputeExtResourceKind::Texture,
	                                                         arda::EArdaComputeExtAccess::Read,
	                                                         {},
	                                                         ArdaPixelSortFormatRGBA8UInt,
	                                                         nullptr},
	    {"Output",
	        arda::EArdaComputeExtResourceKind::Texture,
	        arda::EArdaComputeExtAccess::Write,
	        {},
	        ArdaPixelSortFormatRGBA8UInt,
	        nullptr}};

	constexpr size_t gScalarStart = offsetof(arda::FArdaPixelSortKernelParameters, mConstants);
	const arda::FArdaComputeKernelArgLayoutV1 gArgLayouts[] = {
	    {"Input",
	        static_cast<uint32_t>(offsetof(arda::FArdaPixelSortKernelParameters, mInput)),
	        sizeof(uint64_t),
	        alignof(uint64_t),
	        arda::EArdaComputeExtArgKind::Surface,
	        {}},
	    {"Output",
	        static_cast<uint32_t>(offsetof(arda::FArdaPixelSortKernelParameters, mOutput)),
	        sizeof(uint64_t),
	        alignof(uint64_t),
	        arda::EArdaComputeExtArgKind::Surface,
	        {}},
	    {"Width",
	        static_cast<uint32_t>(gScalarStart + offsetof(arda::FArdaPixelSortShaderConstants, mWidth)),
	        sizeof(uint32_t),
	        alignof(uint32_t),
	        arda::EArdaComputeExtArgKind::Value,
	        {}},
	    {"Height",
	        static_cast<uint32_t>(gScalarStart + offsetof(arda::FArdaPixelSortShaderConstants, mHeight)),
	        sizeof(uint32_t),
	        alignof(uint32_t),
	        arda::EArdaComputeExtArgKind::Value,
	        {}},
	    {"Channel",
	        static_cast<uint32_t>(gScalarStart + offsetof(arda::FArdaPixelSortShaderConstants, mChannel)),
	        sizeof(uint32_t),
	        alignof(uint32_t),
	        arda::EArdaComputeExtArgKind::Value,
	        {}},
	    {"Threshold",
	        static_cast<uint32_t>(gScalarStart + offsetof(arda::FArdaPixelSortShaderConstants, mThreshold)),
	        sizeof(uint32_t),
	        alignof(uint32_t),
	        arda::EArdaComputeExtArgKind::Value,
	        {}}};

	const uint32_t gGraphicsStates[] = {ArdaPixelSortStateUnorderedAccess, ArdaPixelSortStateUnorderedAccess};
	const char* const gNativeCategories[] = {"cuda-surface", "cuda-surface"};
	const char* const gRuntimes[] = {"cuda-in-graphics", "cuda"};
	const char* const gFunctionalities[] = {"pixel-sort", "image-filter"};

	const arda::FArdaComputeKernelDescV1 gKernels[] = {{"PixelSort.Radix",
	    "Pixel Sort (CUDA Multi-Arch Kernel Extension)",
	    "Stable per-tile radix sort of bright pixel runs along rows or columns.",
	    "rgba8-radix-v1",
	    gFunctionalities,
	    2u,
	    static_cast<uint32_t>(sizeof(arda::FArdaPixelSortKernelParameters)),
	    static_cast<uint32_t>(alignof(arda::FArdaPixelSortKernelParameters)),
	    gSlots,
	    2u,
	    gArgLayouts,
	    6u,
	    gGraphicsStates,
	    2u,
	    gNativeCategories,
	    2u,
	    nullptr,
	    0u,
	    1u,
	    gRuntimes,
	    2u,
	    gArdaPixelSortBinaries,
	    static_cast<uint32_t>(sizeof(gArdaPixelSortBinaries) / sizeof(gArdaPixelSortBinaries[0])),
	    &SelectPixelSortKernel,
	    nullptr,
	    0u,
	    &ValidatePixelSortKernelInvocation}};

	const arda::FArdaComputeKernelExtensionDescriptorV1 gKernelExtensionDescriptor{
	    arda::ArdaComputeKernelExtensionAbiVersion,
	    sizeof(arda::FArdaComputeKernelExtensionDescriptorV1),
	    "arda.example.pixelsort-cuda",
	    "1.0.0",
	    gKernels,
	    1u,
	    nullptr};
}

ARDA_EXPORT_COMPUTE_KERNEL_EXTENSION(gKernelExtensionDescriptor)

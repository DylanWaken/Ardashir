/** Standalone external native compute plugin for PixelSort.
 *
 * Built completely outside Ardashir's CMake graph. Packages multi-architecture CUDA cubins
 * (e.g. sm86, sm89, sm120) and owns all architecture + orientation/dimension kernel selection.
 */
#include "NativeCompute/ArdaNativeComputePluginAbi.h"
#include "RHI/Resources/ArdaRHIFormat.h"
#include "Nodes/ArdaPixelSortKernelParameters.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#define ARDA_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
#define ARDA_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace
{
#include "ArdaPixelSortPluginBinaries.inl"

	constexpr uint32_t ArdaPixelSortFormatRGBA8UInt = static_cast<uint32_t>(arda::EArdaRHIFormat::RGBA8UInt);
	constexpr uint32_t ArdaPixelSortStateUnorderedAccess =
	    static_cast<uint32_t>(arda::EArdaNativePluginResourceState::UnorderedAccess);

	bool IsCompatibleArch(const arda::FArdaNativePluginBinaryDescV1& Binary, uint32_t DeviceArch) noexcept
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

	arda::EArdaNativePluginStatus ValidatePixelSortPluginInvocation(const arda::FArdaNativePluginSelectInputV1* Input,
	    char* OutError,
	    size_t OutErrorCapacity)
	{
		if (!Input || Input->mResourceCount != 2 || !Input->mParameters ||
		    Input->mParameterSize != sizeof(arda::FArdaPixelSortKernelParameters))
		{
			if (OutError && OutErrorCapacity)
			{
				std::snprintf(OutError, OutErrorCapacity, "PixelSort plugin expects two textures and 32-byte params.");
			}
			return arda::EArdaNativePluginStatus::InvalidArgument;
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
				    "PixelSort plugin needs nonempty dimensions, channel 0..2, and threshold 0..255.");
			}
			return arda::EArdaNativePluginStatus::InvalidArgument;
		}
		return arda::EArdaNativePluginStatus::Ok;
	}

	arda::EArdaNativePluginStatus SelectPixelSortKernel(const arda::FArdaNativePluginSelectInputV1* Input,
	    arda::FArdaNativePluginSelectionV1* OutSelection)
	{
		if (!Input || !OutSelection)
		{
			return arda::EArdaNativePluginStatus::InvalidArgument;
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
				    "PixelSort plugin parameter size mismatch.");
				return arda::EArdaNativePluginStatus::InvalidArgument;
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
			    "PixelSort plugin has no compiled binary for SM %u.",
			    DeviceArch);
			return arda::EArdaNativePluginStatus::Unsupported;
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
		return arda::EArdaNativePluginStatus::Ok;
	}

	const arda::FArdaNativePluginSlotDescV1 gSlots[] = {{"Input",
	                                                        arda::EArdaNativePluginResourceKind::Texture,
	                                                        arda::EArdaNativePluginAccess::Read,
	                                                        ArdaPixelSortFormatRGBA8UInt,
	                                                        nullptr},
	    {"Output",
	        arda::EArdaNativePluginResourceKind::Texture,
	        arda::EArdaNativePluginAccess::Write,
	        ArdaPixelSortFormatRGBA8UInt,
	        nullptr}};

	constexpr size_t gScalarStart = offsetof(arda::FArdaPixelSortKernelParameters, mConstants);
	const arda::FArdaNativePluginArgLayoutV1 gArgLayouts[] = {
	    {static_cast<uint32_t>(offsetof(arda::FArdaPixelSortKernelParameters, mInput)),
	        sizeof(uint64_t),
	        alignof(uint64_t),
	        arda::EArdaNativePluginArgKind::Surface},
	    {static_cast<uint32_t>(offsetof(arda::FArdaPixelSortKernelParameters, mOutput)),
	        sizeof(uint64_t),
	        alignof(uint64_t),
	        arda::EArdaNativePluginArgKind::Surface},
	    {static_cast<uint32_t>(gScalarStart + offsetof(arda::FArdaPixelSortShaderConstants, mWidth)),
	        sizeof(uint32_t),
	        alignof(uint32_t),
	        arda::EArdaNativePluginArgKind::Value},
	    {static_cast<uint32_t>(gScalarStart + offsetof(arda::FArdaPixelSortShaderConstants, mHeight)),
	        sizeof(uint32_t),
	        alignof(uint32_t),
	        arda::EArdaNativePluginArgKind::Value},
	    {static_cast<uint32_t>(gScalarStart + offsetof(arda::FArdaPixelSortShaderConstants, mChannel)),
	        sizeof(uint32_t),
	        alignof(uint32_t),
	        arda::EArdaNativePluginArgKind::Value},
	    {static_cast<uint32_t>(gScalarStart + offsetof(arda::FArdaPixelSortShaderConstants, mThreshold)),
	        sizeof(uint32_t),
	        alignof(uint32_t),
	        arda::EArdaNativePluginArgKind::Value}};

	const uint32_t gGraphicsStates[] = {ArdaPixelSortStateUnorderedAccess, ArdaPixelSortStateUnorderedAccess};
	const char* const gNativeCategories[] = {"cuda-surface", "cuda-surface"};
	const char* const gProviders[] = {"cuda-in-graphics", "cuda"};
	const char* const gFunctionalities[] = {"pixel-sort", "image-filter"};

	const arda::FArdaNativePluginOperatorDescV1 gOperators[] = {{"PixelSort.Radix",
	    "Pixel Sort (CUDA Multi-Arch Plugin)",
	    "Stable per-tile radix sort of bright pixel runs along rows or columns.",
	    "rgba8-radix-v1",
	    gFunctionalities,
	    2,
	    static_cast<uint32_t>(sizeof(arda::FArdaPixelSortKernelParameters)),
	    static_cast<uint32_t>(alignof(arda::FArdaPixelSortKernelParameters)),
	    gSlots,
	    2,
	    gArgLayouts,
	    6,
	    gGraphicsStates,
	    2,
	    gNativeCategories,
	    2,
	    nullptr,
	    0,
	    1,
	    gProviders,
	    2,
	    gArdaPixelSortBinaries,
	    static_cast<uint32_t>(sizeof(gArdaPixelSortBinaries) / sizeof(gArdaPixelSortBinaries[0])),
	    SelectPixelSortKernel,
	    nullptr,
	    0,
	    ValidatePixelSortPluginInvocation}};

	const arda::FArdaNativeComputePluginDescriptorV1 gPluginDescriptor{ARDA_NATIVE_COMPUTE_PLUGIN_ABI_VERSION,
	    sizeof(arda::FArdaNativeComputePluginDescriptorV1),
	    "arda.example.pixelsort-cuda",
	    "1.0.0",
	    gOperators,
	    1,
	    nullptr};
}

ARDA_PLUGIN_EXPORT const arda::FArdaNativeComputePluginDescriptorV1* ArdaGetNativeComputePluginV1()
{
	return &gPluginDescriptor;
}

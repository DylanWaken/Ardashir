/** External native compute plugin DLL used by ArdaNativeComputeTests.
 *
 * Exercises:
 *  - Versioned C-ABI admission across a dynamic library boundary (LoadPlugin / UnloadPlugin)
 *  - Multi-architecture binary tables (sm86 / sm89 / sm120) with plugin-owned fastest-kernel selection
 *    driven by both device compute architecture and runtime input dimensions
 *  - Functionalities/tags advertised per operand for discovery
 *  - Precompiled SPIR-V and DXIL compute shader fallbacks packaged directly inside the plugin
 */
#include "NativeCompute/ArdaNativeComputePluginAbi.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#define ARDA_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
#define ARDA_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

#if defined(ARDA_TEST_PLUGIN_HAS_SHADERS)
#include "ArdaTestPluginFallbackDxil.inl"
#include "ArdaTestPluginFallbackSpv.inl"
#endif

namespace
{
	const uint8_t gFakeBinarySm86Small[] = {'S', '8', '6', 'S'};
	const uint8_t gFakeBinarySm86Large[] = {'S', '8', '6', 'L'};
	const uint8_t gFakeBinarySm89Small[] = {'S', '8', '9', 'S'};
	const uint8_t gFakeBinarySm89Large[] = {'S', '8', '9', 'L'};
	const uint8_t gFakeBinarySm120Small[] = {'1', '2', '0', 'S'};
	const uint8_t gFakeBinarySm120Large[] = {'1', '2', '0', 'L'};

	const arda::FArdaNativePluginBinaryDescV1 gMultiArchBinaries[] = {
	    {"small.sm86",
	        "*",
	        "example-image",
	        86,
	        0,
	        "SmallKernel",
	        gFakeBinarySm86Small,
	        sizeof(gFakeBinarySm86Small),
	        nullptr,
	        0},
	    {"large.sm86",
	        "*",
	        "example-image",
	        86,
	        0,
	        "LargeKernel",
	        gFakeBinarySm86Large,
	        sizeof(gFakeBinarySm86Large),
	        nullptr,
	        0},
	    {"small.sm89",
	        "*",
	        "example-image",
	        89,
	        0,
	        "SmallKernel",
	        gFakeBinarySm89Small,
	        sizeof(gFakeBinarySm89Small),
	        nullptr,
	        0},
	    {"large.sm89",
	        "*",
	        "example-image",
	        89,
	        0,
	        "LargeKernel",
	        gFakeBinarySm89Large,
	        sizeof(gFakeBinarySm89Large),
	        nullptr,
	        0},
	    {"small.sm120",
	        "*",
	        "example-image",
	        120,
	        0,
	        "SmallKernel",
	        gFakeBinarySm120Small,
	        sizeof(gFakeBinarySm120Small),
	        nullptr,
	        0},
	    {"large.sm120",
	        "*",
	        "example-image",
	        120,
	        0,
	        "LargeKernel",
	        gFakeBinarySm120Large,
	        sizeof(gFakeBinarySm120Large),
	        nullptr,
	        0},
	};

	arda::EArdaNativePluginStatus SelectMultiArchKernel(const arda::FArdaNativePluginSelectInputV1* Input,
	    arda::FArdaNativePluginSelectionV1* OutSelection)
	{
		if (!Input || !OutSelection)
		{
			return arda::EArdaNativePluginStatus::InvalidArgument;
		}
		const uint32_t Arch = Input->mDevice.mComputeArch;
		const bool bLarge = !Input->mbProbeOnly &&
		    ((Input->mResourceCount > 0 && Input->mResources[0].mByteSize >= 1024) ||
		        Input->mDefaultLaunch.mBlockSize[0] >= 128);

		uint32_t BestIndex = 6;
		uint32_t BestArch = 0;
		for (uint32_t I = 0; I < 6; ++I)
		{
			const bool bEntryLarge = (I % 2) == 1;
			if (!Input->mbProbeOnly && bEntryLarge != bLarge)
			{
				continue;
			}
			const auto& Bin = gMultiArchBinaries[I];
			if (Arch != 0 && Bin.mTargetArch > Arch)
			{
				continue;
			}
			if (BestIndex == 6 || Bin.mTargetArch > BestArch)
			{
				BestIndex = I;
				BestArch = Bin.mTargetArch;
			}
		}
		if (BestIndex == 6)
		{
			std::snprintf(OutSelection->mErrorMessage,
			    sizeof(OutSelection->mErrorMessage),
			    "No compatible binary for compute arch %u.",
			    Arch);
			return arda::EArdaNativePluginStatus::Unsupported;
		}
		OutSelection->mBinaryIndex = BestIndex;
		OutSelection->mLaunch = Input->mDefaultLaunch;
		if (!Input->mbProbeOnly && bLarge)
		{
			OutSelection->mLaunch.mBlockSize[0] = 256;
		}
		return arda::EArdaNativePluginStatus::Ok;
	}

	// Precompiled sm_75+ PTX matching ArdaNativeFill(uint32_t* Output, uint32_t Base)
	const char gCudaFillPtx[] = R"ptx(.version 8.0
.target sm_75
.address_size 64
.visible .entry ArdaNativeFill(.param .u64 output, .param .u32 base)
{
 .reg .b32 index, value;
 .reg .b64 pointer, offset;
 mov.u32 index, %tid.x;
 ld.param.u32 value, [base];
 add.u32 value, value, index;
 mul.wide.u32 offset, index, 4;
 ld.param.u64 pointer, [output];
 add.u64 pointer, pointer, offset;
 st.global.u32 [pointer], value;
 ret;
}
)ptx";

	arda::EArdaNativePluginStatus SelectCudaFillKernel(const arda::FArdaNativePluginSelectInputV1* Input,
	    arda::FArdaNativePluginSelectionV1* OutSelection)
	{
		if (!Input || !OutSelection)
		{
			return arda::EArdaNativePluginStatus::InvalidArgument;
		}
		OutSelection->mBinaryIndex = 0;
		OutSelection->mLaunch = Input->mDefaultLaunch;
		return arda::EArdaNativePluginStatus::Ok;
	}

#if defined(ARDA_TEST_PLUGIN_HAS_SHADERS)
	arda::EArdaNativePluginStatus SelectFillFallbackDispatch(const arda::FArdaNativePluginSelectInputV1* Input,
	    arda::FArdaNativePluginShaderDispatchV1* OutDispatch)
	{
		if (!Input || !OutDispatch || Input->mResourceCount != 1 || !Input->mParameters || Input->mParameterSize < 12)
		{
			return arda::EArdaNativePluginStatus::InvalidArgument;
		}
		uint32_t Base = 0;
		std::memcpy(&Base, static_cast<const uint8_t*>(Input->mParameters) + 8, sizeof(Base));
		const uint32_t Count = static_cast<uint32_t>(Input->mResources[0].mByteSize / sizeof(uint32_t));
		if (!Count)
		{
			return arda::EArdaNativePluginStatus::InvalidArgument;
		}
		const uint32_t Constants[2] = {Base, Count};
		std::memcpy(OutDispatch->mConstants, Constants, sizeof(Constants));
		OutDispatch->mConstantSize = sizeof(Constants);
		OutDispatch->mGroupCount[0] = (Count + 15u) / 16u;
		OutDispatch->mGroupCount[1] = 1;
		OutDispatch->mGroupCount[2] = 1;
		return arda::EArdaNativePluginStatus::Ok;
	}

	const arda::EArdaNativePluginShaderBindingKind gFillShaderBindingKinds[] = {
	    arda::EArdaNativePluginShaderBindingKind::RawBufferUAV};

	const arda::FArdaNativePluginShaderFallbackV1 gCudaFillFallbacks[] = {{"fill.spirv",
	                                                                          "spirv",
	                                                                          "main",
	                                                                          gArdaTestPluginFallbackSpv,
	                                                                          sizeof(gArdaTestPluginFallbackSpv),
	                                                                          nullptr,
	                                                                          0,
	                                                                          gFillShaderBindingKinds,
	                                                                          1,
	                                                                          0,
	                                                                          0,
	                                                                          nullptr,
	                                                                          0,
	                                                                          SelectFillFallbackDispatch},
	    {"fill.dxil",
	        "dxil",
	        "main",
	        gArdaTestPluginFallbackDxil,
	        sizeof(gArdaTestPluginFallbackDxil),
	        nullptr,
	        0,
	        gFillShaderBindingKinds,
	        1,
	        0,
	        0,
	        nullptr,
	        0,
	        SelectFillFallbackDispatch}};
#endif

	const arda::FArdaNativePluginSlotDescV1 gBufferSlots[] = {
	    {"Output", arda::EArdaNativePluginResourceKind::Buffer, arda::EArdaNativePluginAccess::Write, 0, nullptr}};
	const arda::FArdaNativePluginArgLayoutV1 gCudaFillArgs[] = {{0, 8, 8, arda::EArdaNativePluginArgKind::Buffer},
	    {8, 4, 4, arda::EArdaNativePluginArgKind::Value}};
	const uint32_t gUnorderedStates[] = {static_cast<uint32_t>(arda::EArdaNativePluginResourceState::UnorderedAccess)};
	const char* const gCudaCategories[] = {"cuda-linear-buffer"};
	const char* const gMultiArchProviders[] = {"other", "example"};
	const char* const gCudaProviders[] = {"cuda-in-graphics", "cuda"};
	const char* const gMultiArchTags[] = {"multi-arch", "dimension-tuned", "example-op"};
	const char* const gCudaFillTags[] = {"buffer-fill", "plugin-cuda"};
	const uint32_t gPtxArchAttr[] = {75u << 1};

	const arda::FArdaNativePluginBinaryDescV1 gCudaFillBinaries[] = {{"fill.ptx",
	    "*",
	    "ptx",
	    75,
	    0,
	    "ArdaNativeFill",
	    reinterpret_cast<const uint8_t*>(gCudaFillPtx),
	    sizeof(gCudaFillPtx) - 1,
	    gPtxArchAttr,
	    1}};

	const arda::FArdaNativePluginOperatorDescV1 gOperators[] = {
	    {"plugin.multiarch.demo",
	        "Multi-Arch Dimension Selector Demo",
	        "Demonstrates plugin-owned SM86/SM89/SM120 and input-dimension kernel selection.",
	        "multiarch-v1",
	        gMultiArchTags,
	        3,
	        0,
	        1,
	        gBufferSlots,
	        1,
	        nullptr,
	        0,
	        nullptr,
	        0,
	        nullptr,
	        0,
	        nullptr,
	        0,
	        0,
	        gMultiArchProviders,
	        2,
	        gMultiArchBinaries,
	        6,
	        SelectMultiArchKernel,
	        nullptr,
	        0,
	        nullptr},
	    {"plugin.cuda.fill",
	        "Plugin CUDA Fill",
	        "External plugin fill operator with precompiled PTX and portable SPIR-V/DXIL shader fallbacks.",
	        "fill-v1",
	        gCudaFillTags,
	        2,
	        16,
	        8,
	        gBufferSlots,
	        1,
	        gCudaFillArgs,
	        2,
	        gUnorderedStates,
	        1,
	        gCudaCategories,
	        1,
	        nullptr,
	        0,
	        1,
	        gCudaProviders,
	        2,
	        gCudaFillBinaries,
	        1,
	        SelectCudaFillKernel,
#if defined(ARDA_TEST_PLUGIN_HAS_SHADERS)
	        gCudaFillFallbacks,
	        2,
#else
	        nullptr,
	        0,
#endif
	        nullptr}};

	const arda::FArdaNativeComputePluginDescriptorV1 gDescriptor{ARDA_NATIVE_COMPUTE_PLUGIN_ABI_VERSION,
	    sizeof(arda::FArdaNativeComputePluginDescriptorV1),
	    "arda.test.native-plugin",
	    "1.0.0",
	    gOperators,
	    2,
	    nullptr};
}

ARDA_PLUGIN_EXPORT const arda::FArdaNativeComputePluginDescriptorV1* ArdaGetNativeComputePluginV1()
{
	return &gDescriptor;
}

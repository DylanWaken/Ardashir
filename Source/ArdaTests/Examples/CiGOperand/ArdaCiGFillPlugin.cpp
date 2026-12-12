/** External native compute plugin DLL for ArdaCiGOperandExample.
 *
 * Compiled as plain C++ with zero native compute compiler discovery in Ardashir.
 * Packages precompiled PTX and exports ArdaGetNativeComputePluginV1.
 */
#include "NativeCompute/ArdaNativeComputePluginAbi.h"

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
	struct alignas(8) FArdaCiGFillPluginParameters
	{
		uint64_t mOutput;
		uint32_t mBase;
		uint32_t mPadding;
	};

	// Precompiled sm_50+ PTX equivalent to: Output[threadIdx.x] = Base + threadIdx.x;
	const char gArdaCiGFillPtx[] = R"ptx(.version 7.0
.target sm_50
.address_size 64

.visible .entry arda_example_fill(
	.param .u64 arda_example_fill_param_0,
	.param .u32 arda_example_fill_param_1
)
{
	.reg .b32 %r<4>;
	.reg .b64 %rd<4>;
	ld.param.u64 %rd1, [arda_example_fill_param_0];
	ld.param.u32 %r1, [arda_example_fill_param_1];
	mov.u32 %r2, %tid.x;
	add.s32 %r3, %r1, %r2;
	mul.wide.u32 %rd2, %r2, 4;
	add.s64 %rd3, %rd1, %rd2;
	st.global.u32 [%rd3], %r3;
	ret;
}
)ptx";

	arda::EArdaNativePluginStatus ValidateCiGFill(const arda::FArdaNativePluginSelectInputV1* Input,
	    char* OutError,
	    size_t OutErrorCapacity)
	{
		if (!Input || Input->mResourceCount != 1)
		{
			if (OutError && OutErrorCapacity)
			{
				std::snprintf(OutError, OutErrorCapacity, "CiG fill expects one buffer slot.");
			}
			return arda::EArdaNativePluginStatus::InvalidArgument;
		}
		const auto& Launch = Input->mDefaultLaunch;
		const uint64_t ExpectedBytes = uint64_t(Launch.mBlockSize[0]) * sizeof(uint32_t);
		if (Input->mResources[0].mByteSize != ExpectedBytes || Launch.mBlockSize[1] != 1 || Launch.mBlockSize[2] != 1 ||
		    Launch.mGridSize[0] != 1 || Launch.mGridSize[1] != 1 || Launch.mGridSize[2] != 1)
		{
			if (OutError && OutErrorCapacity)
			{
				std::snprintf(OutError,
				    OutErrorCapacity,
				    "Fill needs one 1D block with one thread per 32-bit word in the output buffer.");
			}
			return arda::EArdaNativePluginStatus::InvalidArgument;
		}
		return arda::EArdaNativePluginStatus::Ok;
	}

	arda::EArdaNativePluginStatus SelectCiGFillKernel(const arda::FArdaNativePluginSelectInputV1* Input,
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

	const arda::FArdaNativePluginSlotDescV1 gSlots[] = {
	    {"Output", arda::EArdaNativePluginResourceKind::Buffer, arda::EArdaNativePluginAccess::Write, 0, nullptr}};

	const arda::FArdaNativePluginArgLayoutV1 gArgLayouts[] = {
	    {static_cast<uint32_t>(offsetof(FArdaCiGFillPluginParameters, mOutput)),
	        sizeof(uint64_t),
	        alignof(uint64_t),
	        arda::EArdaNativePluginArgKind::Buffer},
	    {static_cast<uint32_t>(offsetof(FArdaCiGFillPluginParameters, mBase)),
	        sizeof(uint32_t),
	        alignof(uint32_t),
	        arda::EArdaNativePluginArgKind::Value}};

	const uint32_t gGraphicsStates[] = {static_cast<uint32_t>(arda::EArdaNativePluginResourceState::UnorderedAccess)};
	const char* const gNativeCategories[] = {"cuda-linear-buffer"};
	const char* const gProviders[] = {"cuda-in-graphics", "cuda"};
	const char* const gFunctionalities[] = {"buffer-fill", "example-cig-fill"};

	const arda::FArdaNativePluginBinaryDescV1 gBinaries[] = {{"fill.sm50.ptx",
	    "*",
	    "ptx",
	    50,
	    0,
	    "arda_example_fill",
	    reinterpret_cast<const uint8_t*>(gArdaCiGFillPtx),
	    sizeof(gArdaCiGFillPtx),
	    nullptr,
	    0}};

	const arda::FArdaNativePluginOperatorDescV1 gOperators[] = {{"Example.CiG.Fill",
	    "CiG Example Fill",
	    "Fill a uint32 buffer with Base + threadIdx.x via an external native compute plugin.",
	    "fill-u32-v1",
	    gFunctionalities,
	    2,
	    static_cast<uint32_t>(sizeof(FArdaCiGFillPluginParameters)),
	    static_cast<uint32_t>(alignof(FArdaCiGFillPluginParameters)),
	    gSlots,
	    1,
	    gArgLayouts,
	    2,
	    gGraphicsStates,
	    1,
	    gNativeCategories,
	    1,
	    nullptr,
	    0,
	    1,
	    gProviders,
	    2,
	    gBinaries,
	    1,
	    SelectCiGFillKernel,
	    nullptr,
	    0,
	    ValidateCiGFill}};

	const arda::FArdaNativeComputePluginDescriptorV1 gPluginDescriptor{ARDA_NATIVE_COMPUTE_PLUGIN_ABI_VERSION,
	    sizeof(arda::FArdaNativeComputePluginDescriptorV1),
	    "arda.example.cig-fill",
	    "1.0.0",
	    gOperators,
	    1,
	    nullptr};
}

ARDA_PLUGIN_EXPORT const arda::FArdaNativeComputePluginDescriptorV1* ArdaGetNativeComputePluginV1()
{
	return &gPluginDescriptor;
}

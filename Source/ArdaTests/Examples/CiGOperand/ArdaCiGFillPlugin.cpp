/** External dynamic Kernel Extension DLL for ArdaCiGOperandExample.
 *
 * Compiled as plain C++ with zero linkage to ArdaBackend, ArdaNativeCompute, or EASTL.
 * Packages precompiled PTX and exports ArdaGetComputeKernelExtensionV1.
 */
#include "NativeCompute/ArdaComputeKernelExtensionAbi.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
	struct alignas(8) FArdaCiGFillKernelParameters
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

	arda::EArdaComputeExtStatus ValidateCiGFill(const arda::FArdaComputeKernelSelectInputV1* Input,
	    char* OutError,
	    size_t OutErrorCapacity)
	{
		if (!Input || Input->mResourceCount != 1)
		{
			if (OutError && OutErrorCapacity)
			{
				std::snprintf(OutError, OutErrorCapacity, "CiG fill expects one buffer slot.");
			}
			return arda::EArdaComputeExtStatus::InvalidArgument;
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
			return arda::EArdaComputeExtStatus::InvalidArgument;
		}
		return arda::EArdaComputeExtStatus::Ok;
	}

	const arda::FArdaComputeKernelSlotDescV1 gSlots[] = {
	    {"Output", arda::EArdaComputeExtResourceKind::Buffer, arda::EArdaComputeExtAccess::Write, {}, 0u, nullptr}};

	const arda::FArdaComputeKernelArgLayoutV1 gArgLayouts[] = {
	    {"Output",
	        static_cast<uint32_t>(offsetof(FArdaCiGFillKernelParameters, mOutput)),
	        sizeof(uint64_t),
	        alignof(uint64_t),
	        arda::EArdaComputeExtArgKind::Buffer,
	        {}},
	    {"Base",
	        static_cast<uint32_t>(offsetof(FArdaCiGFillKernelParameters, mBase)),
	        sizeof(uint32_t),
	        alignof(uint32_t),
	        arda::EArdaComputeExtArgKind::Value,
	        {}}};

	const uint32_t gGraphicsStates[] = {arda::ArdaComputeExtStateUnorderedAccess};
	const char* const gNativeCategories[] = {"cuda-linear-buffer"};
	const char* const gRuntimes[] = {"cuda-in-graphics", "cuda"};
	const char* const gFunctionalities[] = {"buffer-fill", "example-cig-fill"};

	const arda::FArdaComputeKernelBinaryDescV1 gBinaries[] = {{"fill.sm50.ptx",
	    "*",
	    "ptx",
	    50u,
	    0u,
	    "arda_example_fill",
	    reinterpret_cast<const uint8_t*>(gArdaCiGFillPtx),
	    sizeof(gArdaCiGFillPtx),
	    nullptr,
	    0u,
	    0u}};

	const arda::FArdaComputeKernelDescV1 gKernels[] = {{"Example.CiG.Fill",
	    "CiG Example Fill",
	    "Fill a uint32 buffer with Base + threadIdx.x via a dynamically loaded Kernel Extension.",
	    "fill-u32-v1",
	    gFunctionalities,
	    2u,
	    static_cast<uint32_t>(sizeof(FArdaCiGFillKernelParameters)),
	    static_cast<uint32_t>(alignof(FArdaCiGFillKernelParameters)),
	    gSlots,
	    1u,
	    gArgLayouts,
	    2u,
	    gGraphicsStates,
	    1u,
	    gNativeCategories,
	    1u,
	    nullptr,
	    0u,
	    1u,
	    gRuntimes,
	    2u,
	    gBinaries,
	    1u,
	    nullptr,
	    nullptr,
	    0u,
	    &ValidateCiGFill}};

	const arda::FArdaComputeKernelExtensionDescriptorV1 gKernelExtensionDescriptor{
	    arda::ArdaComputeKernelExtensionAbiVersion,
	    sizeof(arda::FArdaComputeKernelExtensionDescriptorV1),
	    "arda.example.cig-fill",
	    "1.0.0",
	    gKernels,
	    1u,
	    nullptr};
}

ARDA_EXPORT_COMPUTE_KERNEL_EXTENSION(gKernelExtensionDescriptor)

/** @file ArdaTestKernelExtension.cpp
 * Dynamically loaded Kernel Extension DLL used by ArdaNativeComputeTests.
 * Exports:
 *  - "test.cuda.fill": PTX fill kernel + optional precompiled SPIR-V / DXIL fallbacks
 *  - "test.cuda.texture_add": PTX pitched-linear texture-add kernel (Texture -> cuda-linear-buffer staging)
 *  - "test.synthetic.multiarch": multi-arch test binaries with automatic default selection
 *  - "test.synthetic.custom_select": custom selector + validator callback test
 *  - "test.nvapi.lane_id" / "test.nvapi.bad_opcode": NVAPI DXIL kernels (when DXC is available)
 */
#include "NativeCompute/ArdaComputeKernelExtensionAbi.h"

#include "ArdaNativeFillPtx.inl"

#if defined(ARDA_TEST_KERNEL_HAS_SHADERS)
#include "ArdaTestKernelFallbackDxil.inl"
#include "ArdaTestKernelFallbackSpv.inl"
#endif

#if defined(ARDA_TEST_KERNEL_HAS_NVAPI_SHADER)
#include "ArdaNvapiLaneIdDxil.inl"
#endif

#include <cstdio>
#include <cstring>

namespace arda
{
	namespace
	{
		// ================================
		// test.cuda.fill
		// ================================

		const char* const gFillRuntimes[] = {"cuda-in-graphics", "cuda"};
		const char* const gFillTags[] = {"test", "buffer-fill"};
		const FArdaComputeKernelSlotDescV1 gFillSlots[] = {
		    {"Output", EArdaComputeExtResourceKind::Buffer, EArdaComputeExtAccess::Write, {}, 0u, nullptr}};
		const FArdaComputeKernelArgLayoutV1 gFillArgs[] = {
		    {"Output", 0u, 8u, 8u, EArdaComputeExtArgKind::Buffer, {}},
		    {"Base", 8u, 4u, 4u, EArdaComputeExtArgKind::Value, {}}};
		const uint32_t gFillStates[] = {ArdaComputeExtStateUnorderedAccess};
		const char* const gFillNativeCats[] = {"cuda-linear-buffer"};
		const FArdaComputeKernelBinaryDescV1 gFillBinaries[] = {{"fill.ptx",
		    "*",
		    "ptx",
		    75u,
		    0u,
		    "arda_native_fill",
		    gArdaNativeFillPtx,
		    gArdaNativeFillPtxSize,
		    nullptr,
		    0u,
		    0u}};

#if defined(ARDA_TEST_KERNEL_HAS_SHADERS)
		EArdaComputeExtStatus SelectFillShaderDispatch(const FArdaComputeKernelSelectInputV1* Input,
		    FArdaComputeKernelShaderDispatchV1* OutDispatch)
		{
			if (!Input || !OutDispatch || Input->mResourceCount < 1 || Input->mParameterSize < 12 ||
			    !Input->mParameters)
			{
				return EArdaComputeExtStatus::InvalidArgument;
			}
			uint32_t Base = 0;
			std::memcpy(&Base, static_cast<const uint8_t*>(Input->mParameters) + 8, sizeof(Base));
			const uint32_t Count = static_cast<uint32_t>(Input->mResources[0].mByteSize / sizeof(uint32_t));
			OutDispatch->mGroupCount[0] = (Count + 15u) / 16u;
			OutDispatch->mGroupCount[1] = 1u;
			OutDispatch->mGroupCount[2] = 1u;
			uint32_t Constants[2] = {Base, Count};
			std::memcpy(OutDispatch->mConstants, Constants, sizeof(Constants));
			OutDispatch->mConstantSize = sizeof(Constants);
			return EArdaComputeExtStatus::Ok;
		}

		const FArdaComputeKernelShaderFallbackDescV1 gFillFallbacks[] = {
		    {"fill.dxil",
		        "dxil",
		        "main",
		        gArdaTestKernelFallbackDxil,
		        gArdaTestKernelFallbackDxilSize,
		        nullptr,
		        0u,
		        nullptr,
		        0u,
		        0u,
		        0u,
		        nullptr,
		        0u,
		        &SelectFillShaderDispatch},
		    {"fill.spirv",
		        "spirv",
		        "main",
		        gArdaTestKernelFallbackSpv,
		        gArdaTestKernelFallbackSpvSize,
		        nullptr,
		        0u,
		        nullptr,
		        0u,
		        0u,
		        0u,
		        nullptr,
		        0u,
		        &SelectFillShaderDispatch}};
#endif

		// ================================
		// test.cuda.texture_add
		// ================================

		const char* const gTexAddRuntimes[] = {"cuda", "cuda-in-graphics"};
		const char* const gTexAddTags[] = {"test", "texture-add"};
		// EArdaRHIFormat::R32UInt == 28 (check: Unknown=0, R8(4)=1..4, RG8(4)=5..8, R16(5)=9..13,
		// RGBA8(4)+BGRA8+SRGBA8+SBGRA8+R10G10B10A2+R11G11B10(9)=14..22, RG16(5)=23..27, R32UInt=28!)
		constexpr uint32_t ArdaExtFormatR32UInt = 28u;
		const FArdaComputeKernelSlotDescV1 gTexAddSlots[] = {{"Image",
		    EArdaComputeExtResourceKind::Texture,
		    EArdaComputeExtAccess::ReadWrite,
		    {},
		    ArdaExtFormatR32UInt,
		    nullptr}};
		const FArdaComputeKernelSlotDescV1 gTexAddNativeSlots[] = {{"Image",
		    EArdaComputeExtResourceKind::Buffer,
		    EArdaComputeExtAccess::ReadWrite,
		    {},
		    0u,
		    "cuda-linear-buffer"}};
		const FArdaComputeKernelArgLayoutV1 gTexAddArgs[] = {
		    {"Data", 0u, 8u, 8u, EArdaComputeExtArgKind::Buffer, {}},
		    {"RowPitch", 8u, 4u, 4u, EArdaComputeExtArgKind::Value, {}},
		    {"Addend", 12u, 4u, 4u, EArdaComputeExtArgKind::Value, {}}};
		const uint32_t gTexAddStates[] = {ArdaComputeExtStateUnorderedAccess};
		const FArdaComputeKernelBinaryDescV1 gTexAddBinaries[] = {{"texture-add.ptx",
		    "*",
		    "ptx",
		    75u,
		    0u,
		    "arda_native_texture_add",
		    gArdaNativeFillPtx,
		    gArdaNativeFillPtxSize,
		    nullptr,
		    0u,
		    0u}};

		// ================================
		// test.synthetic.multiarch & test.synthetic.custom_select
		// ================================

		const char* const gSynthRuntimes[] = {"test-runtime-direct", "test-runtime-batched"};
		const char* const gSynthTags[] = {"test", "synthetic"};
		const FArdaComputeKernelSlotDescV1 gSynthSlots[] = {
		    {"Data", EArdaComputeExtResourceKind::Buffer, EArdaComputeExtAccess::ReadWrite, {}, 0u, nullptr}};
		const uint8_t gSynthBytesArch80[] = {'S', 'M', '8', '0'};
		const uint8_t gSynthBytesArch89[] = {'S', 'M', '8', '9'};
		const FArdaComputeKernelBinaryDescV1 gSynthBinaries[] = {
		    {"synth.sm80.bin", "*", "test-bin", 80u, 0u, "synth_sm80", gSynthBytesArch80, sizeof(gSynthBytesArch80),
		        nullptr, 0u, 0u},
		    {"synth.sm89.bin", "*", "test-bin", 89u, 0u, "synth_sm89", gSynthBytesArch89, sizeof(gSynthBytesArch89),
		        nullptr, 0u, 0u}};

		EArdaComputeExtStatus SelectCustomBinary(const FArdaComputeKernelSelectInputV1* Input,
		    FArdaComputeKernelSelectionV1* OutSelection)
		{
			if (!Input || !OutSelection)
			{
				return EArdaComputeExtStatus::InvalidArgument;
			}
			OutSelection->mBinaryIndex = Input->mDevice.mComputeArch >= 89u ? 1u : 0u;
			OutSelection->mLaunch = Input->mDefaultLaunch;
			if (!Input->mbProbeOnly && OutSelection->mLaunch.mBlockSize[0] == 1u)
			{
				OutSelection->mLaunch.mBlockSize[0] = 64u;
			}
			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus ValidateCustomInvocation(const FArdaComputeKernelSelectInputV1* Input,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!Input || Input->mParameterSize < sizeof(uint32_t) || !Input->mParameters)
			{
				std::snprintf(OutError, OutErrorCapacity, "Custom kernel requires a 4-byte nonzero parameter.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			uint32_t Value = 0;
			std::memcpy(&Value, Input->mParameters, sizeof(Value));
			if (Value == 0)
			{
				std::snprintf(OutError, OutErrorCapacity, "Custom kernel parameter must be nonzero.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			return EArdaComputeExtStatus::Ok;
		}

		const FArdaComputeKernelArgLayoutV1 gCustomArgs[] = {
		    {"Tag", 0u, 4u, 4u, EArdaComputeExtArgKind::Value, {}}};

#if defined(ARDA_TEST_KERNEL_HAS_NVAPI_SHADER)
		// ================================
		// test.nvapi.lane_id & test.nvapi.bad_opcode
		// ================================

		const char* const gNvapiRuntimes[] = {"nvapi"};
		const char* const gNvapiTags[] = {"test", "nvapi-lane-id"};
		const FArdaComputeKernelSlotDescV1 gNvapiSlots[] = {
		    {"Output", EArdaComputeExtResourceKind::Buffer, EArdaComputeExtAccess::Write, {}, 0u, nullptr}};
		const FArdaComputeKernelArgLayoutV1 gNvapiArgs[] = {
		    {"Base", 0u, 4u, 4u, EArdaComputeExtArgKind::Value, {}}};
		const uint32_t gNvapiStates[] = {ArdaComputeExtStateUnorderedAccess};
		const char* const gNvapiNativeCats[] = {"nvapi-raw-buffer"};
		const uint32_t gNvapiValidAttrs[] = {0u, 1u, 8u};
		const uint32_t gNvapiBadAttrs[] = {0u, 1u, 0xffffffffu};
		const FArdaComputeKernelBinaryDescV1 gNvapiValidBinaries[] = {{"lane-id.dxil",
		    "nvapi",
		    "nvapi-dxil",
		    0u,
		    0u,
		    "main",
		    gArdaNvapiLaneIdDxil,
		    gArdaNvapiLaneIdDxilSize,
		    gNvapiValidAttrs,
		    3u,
		    0u}};
		const FArdaComputeKernelBinaryDescV1 gNvapiBadBinaries[] = {{"lane-id.bad.dxil",
		    "nvapi",
		    "nvapi-dxil",
		    0u,
		    0u,
		    "main",
		    gArdaNvapiLaneIdDxil,
		    gArdaNvapiLaneIdDxilSize,
		    gNvapiBadAttrs,
		    3u,
		    0u}};
#endif

		FArdaComputeKernelDescV1 MakeCudaFillKernel()
		{
			FArdaComputeKernelDescV1 Desc;
			Desc.mKernelId = "test.cuda.fill";
			Desc.mDisplayName = "Test CUDA Fill";
			Desc.mSignature = "test.cuda.fill.v1";
			Desc.mFunctionalities = gFillTags;
			Desc.mFunctionalityCount = 2u;
			Desc.mParameterSize = 16u;
			Desc.mParameterAlignment = 8u;
			Desc.mSlots = gFillSlots;
			Desc.mSlotCount = 1u;
			Desc.mArgLayouts = gFillArgs;
			Desc.mArgLayoutCount = 2u;
			Desc.mGraphicsStates = gFillStates;
			Desc.mGraphicsStateCount = 1u;
			Desc.mNativeResourceCategories = gFillNativeCats;
			Desc.mNativeResourceCategoryCount = 1u;
			Desc.mbUseRuntimeDefaultConversions = 1u;
			Desc.mSupportedRuntimeIds = gFillRuntimes;
			Desc.mSupportedRuntimeIdCount = 2u;
			Desc.mBinaries = gFillBinaries;
			Desc.mBinaryCount = 1u;
#if defined(ARDA_TEST_KERNEL_HAS_SHADERS)
			Desc.mShaderFallbacks = gFillFallbacks;
			Desc.mShaderFallbackCount = 2u;
#endif
			return Desc;
		}

		FArdaComputeKernelDescV1 MakeCudaTexAddKernel()
		{
			FArdaComputeKernelDescV1 Desc;
			Desc.mKernelId = "test.cuda.texture_add";
			Desc.mDisplayName = "Test CUDA Pitched Texture Add";
			Desc.mSignature = "test.cuda.texture_add.v1";
			Desc.mFunctionalities = gTexAddTags;
			Desc.mFunctionalityCount = 2u;
			Desc.mParameterSize = 16u;
			Desc.mParameterAlignment = 8u;
			Desc.mSlots = gTexAddSlots;
			Desc.mSlotCount = 1u;
			Desc.mNativeSlots = gTexAddNativeSlots;
			Desc.mNativeSlotCount = 1u;
			Desc.mArgLayouts = gTexAddArgs;
			Desc.mArgLayoutCount = 3u;
			Desc.mGraphicsStates = gTexAddStates;
			Desc.mGraphicsStateCount = 1u;
			Desc.mbUseRuntimeDefaultConversions = 1u;
			Desc.mSupportedRuntimeIds = gTexAddRuntimes;
			Desc.mSupportedRuntimeIdCount = 2u;
			Desc.mBinaries = gTexAddBinaries;
			Desc.mBinaryCount = 1u;
			return Desc;
		}

		FArdaComputeKernelDescV1 MakeSynthMultiArchKernel()
		{
			FArdaComputeKernelDescV1 Desc;
			Desc.mKernelId = "test.synthetic.multiarch";
			Desc.mDisplayName = "Synthetic Multi-Arch Kernel";
			Desc.mSignature = "test.synthetic.v1";
			Desc.mFunctionalities = gSynthTags;
			Desc.mFunctionalityCount = 2u;
			Desc.mParameterSize = 0u;
			Desc.mParameterAlignment = 1u;
			Desc.mSlots = gSynthSlots;
			Desc.mSlotCount = 1u;
			Desc.mbUseRuntimeDefaultConversions = 1u;
			Desc.mSupportedRuntimeIds = gSynthRuntimes;
			Desc.mSupportedRuntimeIdCount = 2u;
			Desc.mBinaries = gSynthBinaries;
			Desc.mBinaryCount = 2u;
			return Desc;
		}

		FArdaComputeKernelDescV1 MakeSynthCustomKernel()
		{
			FArdaComputeKernelDescV1 Desc;
			Desc.mKernelId = "test.synthetic.custom_select";
			Desc.mDisplayName = "Synthetic Custom Selector Kernel";
			Desc.mSignature = "test.synthetic.custom.v1";
			Desc.mFunctionalities = gSynthTags;
			Desc.mFunctionalityCount = 2u;
			Desc.mParameterSize = 4u;
			Desc.mParameterAlignment = 4u;
			Desc.mSlots = gSynthSlots;
			Desc.mSlotCount = 1u;
			Desc.mArgLayouts = gCustomArgs;
			Desc.mArgLayoutCount = 1u;
			Desc.mbUseRuntimeDefaultConversions = 1u;
			Desc.mSupportedRuntimeIds = gSynthRuntimes;
			Desc.mSupportedRuntimeIdCount = 2u;
			Desc.mBinaries = gSynthBinaries;
			Desc.mBinaryCount = 2u;
			Desc.mSelectKernel = &SelectCustomBinary;
			Desc.mValidateInvocation = &ValidateCustomInvocation;
			return Desc;
		}

#if defined(ARDA_TEST_KERNEL_HAS_NVAPI_SHADER)
		FArdaComputeKernelDescV1 MakeNvapiKernel(const char* KernelId,
		    const FArdaComputeKernelBinaryDescV1* Binaries)
		{
			FArdaComputeKernelDescV1 Desc;
			Desc.mKernelId = KernelId;
			Desc.mDisplayName = KernelId;
			Desc.mSignature = "test.nvapi.lane_id.v1";
			Desc.mFunctionalities = gNvapiTags;
			Desc.mFunctionalityCount = 2u;
			Desc.mParameterSize = 4u;
			Desc.mParameterAlignment = 4u;
			Desc.mSlots = gNvapiSlots;
			Desc.mSlotCount = 1u;
			Desc.mArgLayouts = gNvapiArgs;
			Desc.mArgLayoutCount = 1u;
			Desc.mGraphicsStates = gNvapiStates;
			Desc.mGraphicsStateCount = 1u;
			Desc.mNativeResourceCategories = gNvapiNativeCats;
			Desc.mNativeResourceCategoryCount = 1u;
			Desc.mbUseRuntimeDefaultConversions = 1u;
			Desc.mSupportedRuntimeIds = gNvapiRuntimes;
			Desc.mSupportedRuntimeIdCount = 1u;
			Desc.mBinaries = Binaries;
			Desc.mBinaryCount = 1u;
			return Desc;
		}
#endif

		const FArdaComputeKernelDescV1 gTestKernels[] = {MakeCudaFillKernel(),
		    MakeCudaTexAddKernel(),
		    MakeSynthMultiArchKernel(),
		    MakeSynthCustomKernel()
#if defined(ARDA_TEST_KERNEL_HAS_NVAPI_SHADER)
		        ,
		    MakeNvapiKernel("test.nvapi.lane_id", gNvapiValidBinaries),
		    MakeNvapiKernel("test.nvapi.bad_opcode", gNvapiBadBinaries)
#endif
		};

		const FArdaComputeKernelExtensionDescriptorV1 gArdaTestKernelExtensionDesc{
		    ArdaComputeKernelExtensionAbiVersion,
		    sizeof(FArdaComputeKernelExtensionDescriptorV1),
		    "arda.test.kernels",
		    "1.0.0",
		    gTestKernels,
		    static_cast<uint32_t>(sizeof(gTestKernels) / sizeof(gTestKernels[0])),
		    nullptr};
	}
}

ARDA_EXPORT_COMPUTE_KERNEL_EXTENSION(arda::gArdaTestKernelExtensionDesc)

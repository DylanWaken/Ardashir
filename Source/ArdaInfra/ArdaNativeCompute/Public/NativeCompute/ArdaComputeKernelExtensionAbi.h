/** @file ArdaComputeKernelExtensionAbi.h
 * Versioned pure C-ABI contract for dynamically loaded Kernel / Operator Extensions.
 *
 * Kernel Extensions own ONLY the device kernels/operators, multi-architecture precompiled
 * binaries, fastest-kernel selection logic, and optional portable shader fallbacks.
 * They depend ONLY on this header and ArdaComputeRuntimeExtensionAbi.h (zero linkage to
 * ArdaBackend, ArdaNativeCompute, or EASTL) and export ArdaGetComputeKernelExtensionV1.
 */
#pragma once

#include "NativeCompute/ArdaComputeRuntimeExtensionAbi.h"

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#define ARDA_COMPUTE_KERNEL_EXT_EXPORT extern "C" __declspec(dllexport)
#else
#define ARDA_COMPUTE_KERNEL_EXT_EXPORT extern "C" __attribute__((visibility("default")))
#endif

/** Helper macro exporting a static FArdaComputeKernelExtensionDescriptorV1 from a shared library. */
#define ARDA_EXPORT_COMPUTE_KERNEL_EXTENSION(DescriptorVar)                                                            \
	ARDA_COMPUTE_KERNEL_EXT_EXPORT const ::arda::FArdaComputeKernelExtensionDescriptorV1*                              \
	ArdaGetComputeKernelExtensionV1()                                                                                  \
	{                                                                                                                  \
		return &(DescriptorVar);                                                                                       \
	}

namespace arda
{
	inline constexpr uint32_t ArdaComputeKernelExtensionAbiVersion = 1u;
	inline constexpr char ArdaComputeKernelExtensionExportName[] = "ArdaGetComputeKernelExtensionV1";

	/** Shader binding kind for a precompiled portable shader fallback packaged in a Kernel Extension. */
	enum class EArdaComputeKernelShaderBindingKind : uint8_t
	{
		RawBufferSRV = 0,
		RawBufferUAV = 1,
		TextureSRV = 2,
		TextureUAV = 3,
		StructuredBufferSRV = 4,
		StructuredBufferUAV = 5
	};

	/** Resource slot descriptor in a Kernel Extension ABI table. */
	struct FArdaComputeKernelSlotDescV1
	{
		const char* mName = nullptr;
		EArdaComputeExtResourceKind mKind = EArdaComputeExtResourceKind::Buffer;
		EArdaComputeExtAccess mAccess = EArdaComputeExtAccess::Read;
		uint8_t mReserved[2] = {};
		/** Underlying EArdaRHIFormat value, or 0 (Unknown) when unconstrained. */
		uint32_t mFormat = 0;
		/** Optional runtime-specific resource category (for example "cuda-surface"). */
		const char* mCategory = nullptr;
	};

	/** Packed parameter ABI argument descriptor in a Kernel Extension. */
	struct FArdaComputeKernelArgLayoutV1
	{
		const char* mName = nullptr;
		uint32_t mOffset = 0;
		uint32_t mSize = 0;
		uint32_t mAlignment = 1;
		EArdaComputeExtArgKind mKind = EArdaComputeExtArgKind::Value;
		uint8_t mReserved[3] = {};
	};

	/** One precompiled device binary variant shipped inside a Kernel Extension. */
	struct FArdaComputeKernelBinaryDescV1
	{
		/** Unique stable identifier within this kernel (for example "radix.sm89.cubin"). */
		const char* mBinaryId = nullptr;
		/** Target Runtime Extension ID (for example "cuda-in-graphics"), or "*" for any listed runtime. */
		const char* mRuntimeId = "*";
		/** Binary format name consumed by the Runtime Extension (for example "ptx", "cubin", "nvapi-dxil"). */
		const char* mFormat = nullptr;
		/** Target compute architecture number (e.g. 89 for SM 8.9), or 0 if arch-independent. */
		uint32_t mTargetArch = 0;
		/** Nonzero when exact architecture match is required. */
		uint32_t mbExactArch = 0;
		/** Kernel entry-point symbol name. */
		const char* mEntryPoint = nullptr;
		/** Pointer to immutable precompiled binary bytes. */
		const uint8_t* mBytes = nullptr;
		size_t mByteSize = 0;
		/** Optional runtime-specific uint32 attributes. */
		const uint32_t* mAttributes = nullptr;
		uint32_t mAttributeCount = 0;
		uint32_t mReserved = 0;
	};

	/** Device and runtime snapshot passed to a kernel's SelectKernel / ValidateInvocation callbacks. */
	struct FArdaComputeKernelDeviceInfoV1
	{
		const char* mBackendName = nullptr;
		const char* mRuntimeId = nullptr;
		const char* mShaderBinaryFormat = nullptr;
		uint32_t mComputeArch = 0;
		uint32_t mMaxThreadsPerBlock = 0;
		uint32_t mMaxSharedMemoryBytes = 0;
		uint32_t mQueueType = 0;
		uint32_t mReserved = 0;
	};

	/** Runtime dimensions of one bound resource passed to SelectKernel / ValidateInvocation. */
	struct FArdaComputeKernelResourceInfoV1
	{
		EArdaComputeExtResourceKind mKind = EArdaComputeExtResourceKind::Buffer;
		uint8_t mReserved[3] = {};
		uint64_t mByteSize = 0;
		uint32_t mWidth = 0;
		uint32_t mHeight = 0;
		uint32_t mDepth = 0;
		uint32_t mMipLevel = 0;
		uint32_t mFormat = 0;
		uint32_t mArraySize = 1;
	};

	/** Input snapshot supplied to SelectKernel, SelectShaderDispatch, and ValidateInvocation. */
	struct FArdaComputeKernelSelectInputV1
	{
		FArdaComputeKernelDeviceInfoV1 mDevice;
		const FArdaComputeKernelResourceInfoV1* mResources = nullptr;
		uint32_t mResourceCount = 0;
		uint32_t mReserved = 0;
		const void* mParameters = nullptr;
		size_t mParameterSize = 0;
		FArdaComputeExtLaunchV1 mDefaultLaunch;
		/** Nonzero during capability probing (resource dimensions and parameters may be absent). */
		uint32_t mbProbeOnly = 0;
		uint32_t mReserved2 = 0;
	};

	/** Selection output choosing which binary variant and launch geometry to execute. */
	struct FArdaComputeKernelSelectionV1
	{
		uint32_t mBinaryIndex = 0;
		FArdaComputeExtLaunchV1 mLaunch;
		char mErrorMessage[256] = {};
	};

	/** Portable shader fallback dispatch parameters produced by SelectShaderDispatch. */
	struct FArdaComputeKernelShaderDispatchV1
	{
		uint32_t mGroupCount[3] = {1, 1, 1};
		uint8_t mConstants[256] = {};
		uint32_t mConstantSize = 0;
		char mErrorMessage[256] = {};
	};

	/** Callback choosing the fastest binary variant and launch geometry for the current device and inputs. */
	using FArdaComputeKernelSelectFn = EArdaComputeExtStatus (*)(const FArdaComputeKernelSelectInputV1* Input,
	    FArdaComputeKernelSelectionV1* OutSelection);

	/** Callback computing dispatch group counts and push constants for a precompiled shader fallback. */
	using FArdaComputeKernelShaderDispatchFn = EArdaComputeExtStatus (*)(const FArdaComputeKernelSelectInputV1* Input,
	    FArdaComputeKernelShaderDispatchV1* OutDispatch);

	/** Optional callback validating invocation resource shapes and parameters. */
	using FArdaComputeKernelValidateFn = EArdaComputeExtStatus (*)(const FArdaComputeKernelSelectInputV1* Input,
	    char* OutError,
	    size_t OutErrorCapacity);

	/** Precompiled portable compute shader fallback (SPIR-V or DXIL) packaged inside a Kernel Extension. */
	struct FArdaComputeKernelShaderFallbackDescV1
	{
		const char* mFallbackId = nullptr;
		/** Shader binary format ("spirv" or "dxil"). */
		const char* mShaderFormat = nullptr;
		const char* mEntryPoint = "main";
		const uint8_t* mBytecode = nullptr;
		size_t mBytecodeSize = 0;
		/** Optional explicit binding slot numbers per operand resource (defaults to 0, 1, ...). */
		const uint32_t* mBindingSlots = nullptr;
		uint32_t mBindingSlotCount = 0;
		/** Optional explicit shader binding kinds per operand resource. */
		const EArdaComputeKernelShaderBindingKind* mBindingKinds = nullptr;
		uint32_t mBindingKindCount = 0;
		uint32_t mPushConstantSlot = 0;
		uint32_t mRegisterSpace = 0;
		const char* const* mRequiredFeatures = nullptr;
		uint32_t mRequiredFeatureCount = 0;
		FArdaComputeKernelShaderDispatchFn mSelectDispatch = nullptr;
	};

	/** C-ABI descriptor for one kernel/operator exported by a Kernel Extension shared library. */
	struct FArdaComputeKernelDescV1
	{
		/** Unique stable kernel identifier referenced by operands (for example "pixelsort.radix"). */
		const char* mKernelId = nullptr;
		/** Optional human-readable display name. */
		const char* mDisplayName = nullptr;
		/** Optional short description. */
		const char* mDescription = nullptr;
		/** ABI signature string verified against operand expectations. */
		const char* mSignature = nullptr;
		/** Discovery tags describing what this kernel does (e.g. "buffer-fill", "pixel-sort"). */
		const char* const* mFunctionalities = nullptr;
		uint32_t mFunctionalityCount = 0;
		uint32_t mParameterSize = 0;
		uint32_t mParameterAlignment = 1;
		/** Graphics-domain resource slots in binding order. */
		const FArdaComputeKernelSlotDescV1* mSlots = nullptr;
		uint32_t mSlotCount = 0;
		/** Packed kernel ABI argument layout. */
		const FArdaComputeKernelArgLayoutV1* mArgLayouts = nullptr;
		uint32_t mArgLayoutCount = 0;
		/** Optional graphics resource states (EArdaRHIResourceState uint32 values) per slot. */
		const uint32_t* mGraphicsStates = nullptr;
		uint32_t mGraphicsStateCount = 0;
		/** Optional native-domain resource category names per slot. */
		const char* const* mNativeResourceCategories = nullptr;
		uint32_t mNativeResourceCategoryCount = 0;
		/** Optional native-domain resource slots when converting types (e.g. texture -> linear buffer). */
		const FArdaComputeKernelSlotDescV1* mNativeSlots = nullptr;
		uint32_t mNativeSlotCount = 0;
		/** Nonzero (default) to let the Runtime Extension stage incompatible resources automatically. */
		uint32_t mbUseRuntimeDefaultConversions = 1;
		/** Runtime Extension IDs supported by this kernel's binaries (e.g. "cuda-in-graphics", "cuda"). */
		const char* const* mSupportedRuntimeIds = nullptr;
		uint32_t mSupportedRuntimeIdCount = 0;
		/** Multi-architecture precompiled binary table. */
		const FArdaComputeKernelBinaryDescV1* mBinaries = nullptr;
		uint32_t mBinaryCount = 0;
		/** Optional selector callback; when null with a single binary, defaults to binary 0 + default launch. */
		FArdaComputeKernelSelectFn mSelectKernel = nullptr;
		/** Optional precompiled portable shader fallbacks (SPIR-V / DXIL). */
		const FArdaComputeKernelShaderFallbackDescV1* mShaderFallbacks = nullptr;
		uint32_t mShaderFallbackCount = 0;
		/** Optional invocation validator. */
		FArdaComputeKernelValidateFn mValidateInvocation = nullptr;
	};

	/** Top-level descriptor exported by a dynamically loaded Kernel/Operator Extension shared library. */
	struct FArdaComputeKernelExtensionDescriptorV1
	{
		uint32_t mAbiVersion = ArdaComputeKernelExtensionAbiVersion;
		uint32_t mStructSize = sizeof(FArdaComputeKernelExtensionDescriptorV1);
		/** Unique stable extension identifier (for example "arda.kernels.transfers"). */
		const char* mExtensionId = nullptr;
		/** Semantic version string (for example "1.0.0"). */
		const char* mExtensionVersion = nullptr;
		/** Kernels/operators exported by this extension. */
		const FArdaComputeKernelDescV1* mKernels = nullptr;
		uint32_t mKernelCount = 0;
		/** Optional teardown hook invoked right before the extension is unloaded. */
		void (*mShutdown)() = nullptr;
	};

	/** Entry-point function signature resolved from a Kernel Extension shared library. */
	using FArdaGetComputeKernelExtensionV1Fn = const FArdaComputeKernelExtensionDescriptorV1* (*)();
}

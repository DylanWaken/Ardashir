/** @file ArdaNativeComputePluginAbi.h
 * Versioned C-ABI contract for external native compute kernel plugins (DLL/.so/.dylib).
 *
 * External plugins package precompiled multi-architecture kernel binaries (e.g. sm86, sm89,
 * sm120 cubins/PTX, ROCm HSACO, NVAPI DXIL) and own all dimension-dependent fastest-kernel
 * selection logic. Ardashir validates and admits plugins through this stable binary contract
 * without discovering or invoking native compute compilers.
 */
#pragma once

#include <cstddef>
#include <cstdint>

#define ARDA_NATIVE_COMPUTE_PLUGIN_ABI_VERSION 1u
#define ARDA_NATIVE_COMPUTE_PLUGIN_ENTRYPOINT "ArdaGetNativeComputePluginV1"

namespace arda
{
	/** Result codes returned across the C-ABI plugin boundary. */
	enum class EArdaNativePluginStatus : int32_t
	{
		/** Kernel selected or invocation validated successfully. */
		Ok = 0,
		/** No compatible binary for this provider, architecture, or input shape; try another route/fallback. */
		Unsupported = 1,
		/** Caller supplied invalid dimensions or parameters. */
		InvalidArgument = -1,
		/** Internal plugin failure. */
		BackendFailure = -2
	};

	/** Resource kind declared on a plugin operator slot. */
	enum class EArdaNativePluginResourceKind : uint8_t
	{
		Buffer = 0,
		Texture = 1,
		Opaque = 2
	};

	/** Resource access mode declared on a plugin operator slot. */
	enum class EArdaNativePluginAccess : uint8_t
	{
		Read = 0,
		Write = 1,
		ReadWrite = 2
	};

	/** Argument kind in the packed kernel parameter block. */
	enum class EArdaNativePluginArgKind : uint8_t
	{
		Value = 0,
		Buffer = 1,
		Surface = 2
	};

	/** Graphics boundary resource state bitmask values mirroring EArdaRHIResourceState. */
	enum class EArdaNativePluginResourceState : uint32_t
	{
		Unknown = 0,
		Common = 1u << 0,
		ConstantBuffer = 1u << 1,
		NonPixelShaderResource = 1u << 6,
		ShaderResource = (1u << 5) | (1u << 6),
		UnorderedAccess = 1u << 7,
		CopyDest = 1u << 11,
		CopySource = 1u << 12
	};

	/** One resource slot shared by all binaries of a plugin operator. */
	struct FArdaNativePluginSlotDescV1
	{
		const char* mName = nullptr;
		EArdaNativePluginResourceKind mKind = EArdaNativePluginResourceKind::Buffer;
		EArdaNativePluginAccess mAccess = EArdaNativePluginAccess::Read;
		/** EArdaRHIFormat numeric value; 0 means Unknown (unconstrained). */
		uint32_t mFormat = 0;
		/** Optional provider-local resource category (for example "cuda-surface"). */
		const char* mCategory = nullptr;
	};

	/** One argument entry in the packed kernel parameter buffer. */
	struct FArdaNativePluginArgLayoutV1
	{
		uint32_t mOffset = 0;
		uint32_t mSize = 0;
		uint32_t mAlignment = 1;
		EArdaNativePluginArgKind mKind = EArdaNativePluginArgKind::Value;
	};

	/** One precompiled architecture- or provider-specific binary packaged inside the plugin. */
	struct FArdaNativePluginBinaryDescV1
	{
		/** Unique binary name within the operator (for example "rows.sm89", "rows.sm120", "fill.ptx"). */
		const char* mBinaryId = nullptr;
		/** Target native compute provider ID (for example "cuda", "cuda-in-graphics", "rocm", "nvapi"). */
		const char* mProviderId = nullptr;
		/** Binary format recognized by mProviderId (for example "cubin", "ptx", "hsaco", "nvapi-dxil"). */
		const char* mFormat = nullptr;
		/** Numeric target architecture (e.g. 86, 89, 120 for SM 8.6/8.9/12.0; 0 for arch-independent). */
		uint32_t mTargetArch = 0;
		/** Nonzero when mTargetArch requires an exact architecture match rather than forward compatibility. */
		uint8_t mbExactArch = 0;
		/** Exported kernel symbol name inside the binary payload. */
		const char* mEntryPoint = nullptr;
		/** Pointer to immutable binary payload retained for the plugin's lifetime. */
		const uint8_t* mBytes = nullptr;
		/** Length of mBytes in bytes. */
		size_t mByteSize = 0;
		/** Optional provider-specific uint32 attributes (for example NVAPI UAV slot/space/opcodes). */
		const uint32_t* mAttributes = nullptr;
		uint32_t mAttributeCount = 0;
	};

	/** Runtime dimensions of one resource bound to a plugin operator slot. */
	struct FArdaNativePluginResourceDimsV1
	{
		EArdaNativePluginResourceKind mKind = EArdaNativePluginResourceKind::Buffer;
		/** Resolved byte size of the bound buffer slice. */
		uint64_t mByteSize = 0;
		/** Selected mip extents and array size for textures. */
		uint32_t mWidth = 0;
		uint32_t mHeight = 0;
		uint32_t mDepth = 0;
		uint32_t mArraySize = 0;
		uint32_t mMipLevel = 0;
		/** EArdaRHIFormat numeric value. */
		uint32_t mFormat = 0;
	};

	/** Three-dimensional launch geometry returned or supplied across the plugin ABI. */
	struct FArdaNativePluginLaunchV1
	{
		uint32_t mGridSize[3] = {1, 1, 1};
		uint32_t mBlockSize[3] = {1, 1, 1};
		uint32_t mSharedMemoryBytes = 0;
	};

	/** Provider-neutral device compute architecture and limits presented to the plugin selector. */
	struct FArdaNativePluginDeviceInfoV1
	{
		const char* mProviderId = nullptr;
		const char* mGraphicsBackend = nullptr;
		/** Device architecture (e.g. 86, 89, 120 for SM 8.6/8.9/12.0; 0 if unreported). */
		uint32_t mComputeArch = 0;
		uint32_t mMaxThreadsPerBlock = 0;
		uint32_t mMaxSharedMemoryBytes = 0;
		/** EArdaRHIQueueType numeric value. */
		uint32_t mQueueType = 0;
	};

	/** Selection query passed from Ardashir into the plugin's own kernel selector. */
	struct FArdaNativePluginSelectInputV1
	{
		FArdaNativePluginDeviceInfoV1 mDevice;
		const FArdaNativePluginResourceDimsV1* mResources = nullptr;
		uint32_t mResourceCount = 0;
		const void* mParameters = nullptr;
		size_t mParameterSize = 0;
		FArdaNativePluginLaunchV1 mDefaultLaunch;
		/** Nonzero during compile-time support probing when frame input bindings are not yet bound. */
		uint8_t mbProbeOnly = 0;
	};

	/** Selected multi-arch binary and launch geometry returned by the plugin. */
	struct FArdaNativePluginSelectionV1
	{
		/** Index into FArdaNativePluginOperatorDescV1::mBinaries. */
		uint32_t mBinaryIndex = 0;
		FArdaNativePluginLaunchV1 mLaunch;
		/** Optional null-terminated diagnostic message on failure or unsupported result. */
		char mErrorMessage[256] = {};
	};

	/** Plugin-owned fastest-kernel and architecture selector callback. */
	using FArdaNativePluginSelectFnV1 = EArdaNativePluginStatus (*)(const FArdaNativePluginSelectInputV1* Input,
	    FArdaNativePluginSelectionV1* OutSelection);

	/** Optional plugin-owned invocation validator callback. */
	using FArdaNativePluginValidateFnV1 = EArdaNativePluginStatus (*)(const FArdaNativePluginSelectInputV1* Input,
	    char* OutError,
	    size_t OutErrorCapacity);

	/** Binding kind override for one resource slot in a plugin-supplied compute shader fallback. */
	enum class EArdaNativePluginShaderBindingKind : uint8_t
	{
		/** Infer SRV/UAV binding type from the operand slot kind, access mode, and bound buffer usage. */
		Auto = 0,
		RawBufferSRV = 1,
		RawBufferUAV = 2,
		StructuredBufferSRV = 3,
		StructuredBufferUAV = 4,
		TextureSRV = 5,
		TextureUAV = 6
	};

	/** Dispatch geometry and optional packed constant bytes returned by a plugin compute shader fallback. */
	struct FArdaNativePluginShaderDispatchV1
	{
		uint32_t mGroupCount[3] = {1, 1, 1};
		/** Optional packed push-constant or constant-buffer bytes. Zero forwards invocation parameters directly. */
		uint8_t mConstants[256] = {};
		uint32_t mConstantSize = 0;
		/** Optional null-terminated diagnostic message on failure or unsupported result. */
		char mErrorMessage[256] = {};
	};

	/** Optional callback letting a plugin compute shader fallback derive dispatch groups and constants from inputs. */
	using FArdaNativePluginShaderDispatchFnV1 = EArdaNativePluginStatus (*)(const FArdaNativePluginSelectInputV1* Input,
	    FArdaNativePluginShaderDispatchV1* OutDispatch);

	/** One precompiled compute shader fallback packaged inside an external native compute plugin. */
	struct FArdaNativePluginShaderFallbackV1
	{
		/** Unique fallback identifier within the operator (for example "fallback.spirv", "fallback.dxil"). */
		const char* mFallbackId = nullptr;
		/** Target graphics shader bytecode format accepted by the graphics device ("spirv", "dxil", or "*"). */
		const char* mShaderFormat = nullptr;
		/** Entry point name inside the compute shader bytecode (for example "main" or "CSMain"). */
		const char* mEntryPoint = nullptr;
		/** Precompiled compute shader bytecode retained for the plugin's lifetime. */
		const uint8_t* mBytes = nullptr;
		/** Byte length of mBytes. */
		size_t mByteSize = 0;
		/** Optional binding slot override[mSlotCount]; null uses sequential slots 0..mSlotCount-1. */
		const uint32_t* mBindingSlots = nullptr;
		uint32_t mBindingSlotCount = 0;
		/** Optional binding kind override[mSlotCount]; null infers SRV/UAV kinds from each slot. */
		const EArdaNativePluginShaderBindingKind* mBindingKinds = nullptr;
		uint32_t mBindingKindCount = 0;
		/** Binding slot used for push constants or constant buffer parameters (default 0). */
		uint32_t mParameterBindingSlot = 0;
		/** Nonzero to bind parameters via a uniform/constant buffer instead of push constants. */
		uint8_t mbUseConstantBuffer = 0;
		/** Optional required Arda device feature names (each evaluated as >= 1). */
		const char* const* mRequiredFeatures = nullptr;
		uint32_t mRequiredFeatureCount = 0;
		/** Optional callback to compute dispatch groups and constant bytes from input dimensions. */
		FArdaNativePluginShaderDispatchFnV1 mSelectDispatch = nullptr;
	};

	/** One operator exported by an external native compute plugin. */
	struct FArdaNativePluginOperatorDescV1
	{
		/** Canonical unique operand name registered in Ardashir (for example "Example.PixelSort"). */
		const char* mOperatorId = nullptr;
		/** Optional human-readable display name; defaults to mOperatorId when null or empty. */
		const char* mDisplayName = nullptr;
		/** Optional short description of the operand's behavior. */
		const char* mDescription = nullptr;
		/** Stable ABI signature shared across native binaries and shader fallbacks. */
		const char* mSignature = nullptr;
		/** Optional functionality/capability tags used by graph nodes to discover operands (e.g. "pixel-sort"). */
		const char* const* mFunctionalities = nullptr;
		uint32_t mFunctionalityCount = 0;
		uint32_t mParameterSize = 0;
		uint32_t mParameterAlignment = 1;
		const FArdaNativePluginSlotDescV1* mSlots = nullptr;
		uint32_t mSlotCount = 0;
		const FArdaNativePluginArgLayoutV1* mArgLayouts = nullptr;
		uint32_t mArgLayoutCount = 0;
		/** Optional EArdaRHIResourceState[mSlotCount] required at the graphics boundary. */
		const uint32_t* mGraphicsStates = nullptr;
		uint32_t mGraphicsStateCount = 0;
		/** Optional provider-local native resource category[mSlotCount]. */
		const char* const* mNativeCategories = nullptr;
		uint32_t mNativeCategoryCount = 0;
		/** Optional native slot override[mSlotCount] when native execution uses a different resource kind (e.g. pitched Buffer or Opaque). */
		const FArdaNativePluginSlotDescV1* mNativeSlots = nullptr;
		uint32_t mNativeSlotCount = 0;
		/** Nonzero to let the active native compute provider stage non-interop resources automatically. */
		uint8_t mbUseProviderConversions = 0;
		/** Ordered native compute provider IDs this operator supports (e.g. {"cuda-in-graphics", "cuda"}). */
		const char* const* mSupportedProviders = nullptr;
		uint32_t mSupportedProviderCount = 0;
		/** Multi-architecture precompiled binaries packaged inside this plugin. */
		const FArdaNativePluginBinaryDescV1* mBinaries = nullptr;
		uint32_t mBinaryCount = 0;
		/** Callback selecting the fastest binary and launch geometry for device & input dims (required when mBinaryCount > 0). */
		FArdaNativePluginSelectFnV1 mSelectKernel = nullptr;
		/** Optional precompiled compute shader fallbacks handled by the graphics RHI when native providers are unavailable. */
		const FArdaNativePluginShaderFallbackV1* mShaderFallbacks = nullptr;
		uint32_t mShaderFallbackCount = 0;
		/** Optional callback: plugin validates invocation invariants shared across routes. */
		FArdaNativePluginValidateFnV1 mValidateInvocation = nullptr;
	};

	/** Root descriptor returned by the plugin library's ArdaGetNativeComputePluginV1 entry point. */
	struct FArdaNativeComputePluginDescriptorV1
	{
		uint32_t mAbiVersion = ARDA_NATIVE_COMPUTE_PLUGIN_ABI_VERSION;
		uint32_t mStructSize = sizeof(FArdaNativeComputePluginDescriptorV1);
		const char* mPluginId = nullptr;
		const char* mPluginVersion = nullptr;
		const FArdaNativePluginOperatorDescV1* mOperators = nullptr;
		uint32_t mOperatorCount = 0;
		/** Optional teardown hook invoked before unloading the plugin library. */
		void (*mOnUnload)() = nullptr;
	};

	/** Function signature of the exported ARDA_NATIVE_COMPUTE_PLUGIN_ENTRYPOINT symbol. */
	using FArdaGetNativeComputePluginV1Fn = const FArdaNativeComputePluginDescriptorV1* (*)();
}

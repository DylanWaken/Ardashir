/** @file ArdaComputeRuntimeExtensionAbi.h
 * Versioned pure C-ABI contract for dynamically loaded Runtime Extensions
 * (such as CUDA, CiG, NVAPI, ROCm, CoreML, or custom hardware accelerators).
 *
 * Runtime Extension shared libraries depend ONLY on this header (zero linkage to
 * ArdaBackend, ArdaNativeCompute, or EASTL) and export ArdaGetComputeRuntimeExtensionV1.
 */
#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#define ARDA_COMPUTE_RUNTIME_EXT_EXPORT extern "C" __declspec(dllexport)
#else
#define ARDA_COMPUTE_RUNTIME_EXT_EXPORT extern "C" __attribute__((visibility("default")))
#endif

/** Helper macro exporting a static FArdaComputeRuntimeExtensionDescriptorV1 from a shared library. */
#define ARDA_EXPORT_COMPUTE_RUNTIME_EXTENSION(DescriptorVar)                                                           \
	ARDA_COMPUTE_RUNTIME_EXT_EXPORT const ::arda::FArdaComputeRuntimeExtensionDescriptorV1*                            \
	ArdaGetComputeRuntimeExtensionV1()                                                                                 \
	{                                                                                                                  \
		return &(DescriptorVar);                                                                                       \
	}

namespace arda
{
	inline constexpr uint32_t ArdaComputeRuntimeExtensionAbiVersion = 1u;
	inline constexpr char ArdaComputeRuntimeExtensionExportName[] = "ArdaGetComputeRuntimeExtensionV1";

	/** Stable RHI resource state bit values mirrored for standalone Runtime Extension DLLs. */
	inline constexpr uint32_t ArdaComputeExtStateUnknown = 0u;
	inline constexpr uint32_t ArdaComputeExtStateCommon = 1u << 0;
	inline constexpr uint32_t ArdaComputeExtStateNonPixelShaderResource = 1u << 6;
	inline constexpr uint32_t ArdaComputeExtStateShaderResource = (1u << 5) | (1u << 6);
	inline constexpr uint32_t ArdaComputeExtStateUnorderedAccess = 1u << 7;
	inline constexpr uint32_t ArdaComputeExtStateCopyDest = 1u << 11;
	inline constexpr uint32_t ArdaComputeExtStateCopySource = 1u << 12;

	/** Stable RHI buffer usage bit values mirrored for standalone Runtime Extension DLLs. */
	inline constexpr uint32_t ArdaComputeExtBufferUsageShaderResource = 1u << 0;
	inline constexpr uint32_t ArdaComputeExtBufferUsageUnorderedAccess = 1u << 1;
	inline constexpr uint32_t ArdaComputeExtBufferUsageRaw = 1u << 6;
	inline constexpr uint32_t ArdaComputeExtBufferUsageStructured = 1u << 7;

	/** Stable RHI texture usage bit values mirrored for standalone Runtime Extension DLLs. */
	inline constexpr uint32_t ArdaComputeExtTextureUsageShaderResource = 1u << 0;
	inline constexpr uint32_t ArdaComputeExtTextureUsageUnorderedAccess = 1u << 1;

	/** Stable RHI texture dimension enum values mirrored for standalone Runtime Extension DLLs. */
	inline constexpr uint32_t ArdaComputeExtTexDimTexture1D = 1u;
	inline constexpr uint32_t ArdaComputeExtTexDimTexture1DArray = 2u;
	inline constexpr uint32_t ArdaComputeExtTexDimTexture2D = 3u;
	inline constexpr uint32_t ArdaComputeExtTexDimTexture2DArray = 4u;
	inline constexpr uint32_t ArdaComputeExtTexDimTextureCube = 5u;
	inline constexpr uint32_t ArdaComputeExtTexDimTextureCubeArray = 6u;
	inline constexpr uint32_t ArdaComputeExtTexDimTexture3D = 9u;

	/** Cross-DLL status codes returned by Runtime and Kernel Extension callbacks. */
	enum class EArdaComputeExtStatus : int32_t
	{
		Ok = 0,
		InvalidArgument = 1,
		Unsupported = 2,
		InvalidState = 3,
		BackendFailure = 4
	};

	/** C-ABI resource type discriminator. */
	enum class EArdaComputeExtResourceKind : uint8_t
	{
		Buffer = 0,
		Texture = 1,
		Opaque = 2
	};

	/** C-ABI resource access mode. */
	enum class EArdaComputeExtAccess : uint8_t
	{
		Read = 0,
		Write = 1,
		ReadWrite = 2
	};

	/** C-ABI argument kind within a packed parameter layout. */
	enum class EArdaComputeExtArgKind : uint8_t
	{
		Value = 0,
		Buffer = 1,
		Surface = 2
	};

	/** C-ABI execution mode reported by a Runtime Extension on a probed device. */
	enum class EArdaComputeExtExecutionMode : uint8_t
	{
		Direct = 0,
		ContextSwitching = 1
	};

	/** C-ABI queue type passed across the runtime extension boundary. */
	enum class EArdaComputeExtQueueType : uint8_t
	{
		Graphics = 0,
		Compute = 1,
		Copy = 2
	};

	/** C-ABI handoff verdict returned by QueryHandoff. */
	enum class EArdaComputeExtHandoff : uint8_t
	{
		Direct = 0,
		ConversionRequired = 1,
		Unsupported = 2
	};

	/** C-ABI launch dimensions shared across Runtime and Kernel Extensions. */
	struct FArdaComputeExtLaunchV1
	{
		uint32_t mGridSize[3] = {1, 1, 1};
		uint32_t mBlockSize[3] = {1, 1, 1};
		uint32_t mSharedMemoryBytes = 0;
	};

	/** C-ABI resource category entry advertised by a Runtime Extension. */
	struct FArdaComputeRuntimeCategoryV1
	{
		const char* mName = nullptr;
		EArdaComputeExtResourceKind mKind = EArdaComputeExtResourceKind::Opaque;
		uint8_t mReserved[7] = {};
	};

	/** C-ABI device limits exposed by the host to Runtime Extensions. */
	struct FArdaComputeHostDeviceLimitsV1
	{
		uint64_t mMinStorageBufferOffsetAlignment = 0;
		uint64_t mMaxStorageBufferRange = 0;
	};

	/** C-ABI resource descriptor snapshot returned by HostApi->mGetResourceDesc. */
	struct FArdaComputeHostResourceDescV1
	{
		EArdaComputeExtResourceKind mKind = EArdaComputeExtResourceKind::Opaque;
		uint8_t mbExternalComputeInterop = 0;
		uint8_t mCpuAccess = 0;
		uint8_t mReserved = 0;
		/** Buffer fields (valid when mKind == Buffer). */
		uint64_t mByteSize = 0;
		uint32_t mBufferUsage = 0;
		/** Texture fields (valid when mKind == Texture). */
		uint32_t mWidth = 0;
		uint32_t mHeight = 0;
		uint32_t mDepth = 0;
		uint32_t mMipLevels = 0;
		uint32_t mArraySize = 0;
		uint32_t mSampleCount = 0;
		uint32_t mFormat = 0;
		uint32_t mDimension = 0;
		uint32_t mTextureUsage = 0;
		uint8_t mbDepthFormat = 0;
		uint8_t mFormatPlaneCount = 1;
		uint8_t mReserved2[2] = {};
	};

	/** C-ABI resource slot metadata passed to Runtime Extension callbacks. */
	struct FArdaComputeRuntimeSlotV1
	{
		const char* mName = nullptr;
		EArdaComputeExtResourceKind mKind = EArdaComputeExtResourceKind::Buffer;
		EArdaComputeExtAccess mAccess = EArdaComputeExtAccess::Read;
		uint8_t mReserved[2] = {};
		uint32_t mFormat = 0;
		const char* mCategory = nullptr;
	};

	/** C-ABI bound resource view passed to Runtime Extension callbacks. */
	struct FArdaComputeRuntimeViewV1
	{
		/** Opaque host IArdaRHIResource* handle. */
		const void* mHostResource = nullptr;
		uint64_t mByteOffset = 0;
		uint64_t mByteSize = UINT64_MAX;
		uint32_t mMipLevel = 0;
		uint32_t mReserved = 0;
		/** Optional runtime-owned native object handle. */
		void* mNativeResource = nullptr;
	};

	/** C-ABI kernel argument layout entry passed to LoadKernel. */
	struct FArdaComputeRuntimeArgLayoutV1
	{
		size_t mOffset = 0;
		size_t mSize = 0;
		size_t mAlignment = 1;
		EArdaComputeExtArgKind mKind = EArdaComputeExtArgKind::Value;
		uint8_t mReserved[7] = {};
	};

	/** C-ABI kernel binary payload passed to LoadKernel. */
	struct FArdaComputeRuntimeBinaryV1
	{
		const char* mBinaryId = nullptr;
		const char* mFormat = nullptr;
		const char* mEntryPoint = nullptr;
		uint32_t mTargetArch = 0;
		uint32_t mbExactArch = 0;
		const uint8_t* mBytes = nullptr;
		size_t mByteSize = 0;
		const uint32_t* mAttributes = nullptr;
		uint32_t mAttributeCount = 0;
		uint32_t mReserved = 0;
	};

	/** C-ABI kernel parameter layout passed to LoadKernel. */
	struct FArdaComputeRuntimeKernelLayoutV1
	{
		size_t mParameterSize = 0;
		size_t mParameterAlignment = 1;
		const FArdaComputeRuntimeArgLayoutV1* mArguments = nullptr;
		uint32_t mArgumentCount = 0;
		uint32_t mReserved = 0;
	};

	/** C-ABI operand summary passed to CheckSupport and PrepareWork. */
	struct FArdaComputeRuntimeOperandInfoV1
	{
		const char* mOperandId = nullptr;
		size_t mParameterSize = 0;
		const FArdaComputeRuntimeSlotV1* mSlots = nullptr;
		uint32_t mSlotCount = 0;
		uint32_t mReserved = 0;
	};

	/** One feature key/value published by a Runtime Extension during ProbeDevice. */
	struct FArdaComputeRuntimeFeatureV1
	{
		const char* mName = nullptr;
		uint64_t mValue = 0;
	};

	/** Probe result filled by a Runtime Extension for one RHI device. */
	struct FArdaComputeRuntimeProbeResultV1
	{
		EArdaComputeExtExecutionMode mExecutionMode = EArdaComputeExtExecutionMode::Direct;
		uint8_t mReserved[3] = {};
		uint32_t mComputeArch = 0;
		uint32_t mMaxThreadsPerBlock = 0;
		uint32_t mMaxSharedMemoryBytes = 0;
		/** Optional features published onto the device's feature list (max 32 entries). */
		FArdaComputeRuntimeFeatureV1 mFeatures[32] = {};
		uint32_t mFeatureCount = 0;
		uint32_t mReserved2 = 0;
	};

	/** Handoff result filled by QueryHandoff. */
	struct FArdaComputeRuntimeHandoffResultV1
	{
		EArdaComputeExtHandoff mKind = EArdaComputeExtHandoff::Unsupported;
		uint8_t mReserved[3] = {};
		/** Underlying uint32 value of EArdaRHIResourceState. */
		uint32_t mRequiredRhiState = 0;
	};

	/** C-ABI compute pipeline extension handler registered dynamically by a Runtime Extension (e.g. NVAPI). */
	struct FArdaComputePipelineExtensionAbiV1
	{
		const char* mBackendName = nullptr;
		const char* mExtensionId = nullptr;
		uint32_t mRequiredVendorId = 0;
		uint32_t mReserved = 0;
		void* mUserData = nullptr;

		uint8_t (*mIsAvailable)(void* UserData) = nullptr;

		EArdaComputeExtStatus (*mCheck)(void* UserData,
		    void* NativeDevice,
		    const uint32_t* Args,
		    uint32_t ArgCount,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Optional: returns 1 if a hidden UAV binding layout should be appended to the compute pipeline. */
		uint8_t (*mGetHiddenUavSlot)(void* UserData,
		    const uint32_t* Args,
		    uint32_t ArgCount,
		    uint32_t* OutUavSlot,
		    uint32_t* OutRegisterSpace) = nullptr;

		EArdaComputeExtStatus (*mCreateNativePipeline)(void* UserData,
		    void* NativeDevice,
		    const uint32_t* Args,
		    uint32_t ArgCount,
		    const void* NativeDesc,
		    void* OutNativePipeline,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;
	};

	/**
	 * Host service table passed by ArdaNativeCompute to dynamically loaded Runtime Extensions.
	 * Eliminates any need for Runtime Extension DLLs to statically link ArdaBackend or EASTL.
	 */
	struct FArdaComputeRuntimeHostApiV1
	{
		uint32_t mAbiVersion = ArdaComputeRuntimeExtensionAbiVersion;
		uint32_t mStructSize = sizeof(FArdaComputeRuntimeHostApiV1);

		/** Returns the graphics backend name for HostDevice (for example "native-d3d12"). */
		const char* (*mGetBackendName)(const void* HostDevice) = nullptr;

		/** Returns the shader binary format for HostDevice (for example "dxil" or "spirv"). */
		const char* (*mGetShaderBinaryFormat)(const void* HostDevice) = nullptr;

		/** Reads portable device limits for HostDevice. */
		void (*mGetDeviceLimits)(const void* HostDevice, FArdaComputeHostDeviceLimitsV1* OutLimits) = nullptr;

		/** Queries a versioned pure-C host interop service table (for example "arda.interop.cuda.v1"). */
		const void* (*mQueryHostInterop)(const char* ServiceId) = nullptr;

		/** Checks whether a graphics compute pipeline extension is available on HostDevice. */
		EArdaComputeExtStatus (*mCheckComputePipelineExtensionAvailability)(const void* HostDevice,
		    const char* ExtensionId,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Validates arguments for a graphics compute pipeline extension on HostDevice. */
		EArdaComputeExtStatus (*mCheckComputePipelineExtension)(const void* HostDevice,
		    const char* ExtensionId,
		    const uint32_t* Args,
		    uint32_t ArgCount,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Registers a graphics compute pipeline extension handler owned by OwnerToken. */
		EArdaComputeExtStatus (*mRegisterComputePipelineExtension)(void* OwnerToken,
		    const FArdaComputePipelineExtensionAbiV1* Handler,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Unregisters a graphics compute pipeline extension handler previously registered under OwnerToken. */
		void (*mUnregisterComputePipelineExtension)(void* OwnerToken,
		    const char* BackendName,
		    const char* ExtensionId) = nullptr;

		/** Inspects a host RHI buffer or texture descriptor. */
		uint8_t (*mGetResourceDesc)(const void* HostResource, FArdaComputeHostResourceDescV1* OutDesc) = nullptr;

		/** Allocates a host-retained staging buffer matching a source graphics buffer range. */
		EArdaComputeExtStatus (*mCreateStagingBuffer)(void* HostDevice,
		    const void* SourceBufferResource,
		    uint64_t SourceByteOffset,
		    uint64_t SourceByteSize,
		    uint32_t BufferUsage,
		    uint8_t bExternalComputeInterop,
		    void** OutHostResourceRef,
		    uint64_t* OutResolvedByteSize,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Allocates a host-retained pitched linear staging buffer sized to hold a texture mip's copy footprint. */
		EArdaComputeExtStatus (*mCreateTextureStagingBuffer)(void* HostDevice,
		    const void* SourceTextureResource,
		    uint32_t MipLevel,
		    uint32_t BufferUsage,
		    uint8_t bExternalComputeInterop,
		    void** OutHostResourceRef,
		    uint64_t* OutResolvedByteSize,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Allocates a host-retained staging texture matching a source graphics texture mip. */
		EArdaComputeExtStatus (*mCreateStagingTexture)(void* HostDevice,
		    const void* SourceTextureResource,
		    uint32_t MipLevel,
		    uint32_t ExpectedFormat,
		    uint32_t TextureUsage,
		    uint8_t bExternalComputeInterop,
		    void** OutHostResourceRef,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/**
		 * Builds an immutable host-retained compute dispatch state (shader + binding layout + binding set + pipeline)
		 * optionally carrying a graphics compute pipeline extension (such as NVAPI).
		 */
		EArdaComputeExtStatus (*mCreateComputeDispatchState)(void* HostDevice,
		    const uint8_t* ShaderBytecode,
		    size_t ShaderBytecodeSize,
		    const char* EntryPoint,
		    const char* DebugName,
		    const FArdaComputeRuntimeSlotV1* Slots,
		    const FArdaComputeRuntimeViewV1* Views,
		    uint32_t SlotCount,
		    uint32_t PushConstantBytes,
		    const char* PipelineExtensionId,
		    const uint32_t* PipelineExtensionArgs,
		    uint32_t PipelineExtensionArgCount,
		    void** OutDispatchStateHandle,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Releases any opaque host object handle returned by mCreate* helpers. */
		void (*mReleaseHostObject)(void* HostObjectHandle) = nullptr;

		/** Queries device pointer and queue type for an opaque host IArdaRHICommandList*. */
		const void* (*mGetCommandListDevice)(const void* HostCommandList) = nullptr;
		EArdaComputeExtQueueType (*mGetCommandListQueue)(const void* HostCommandList) = nullptr;

		/** Records a host compute dispatch state + optional push constants + Dispatch(GX, GY, GZ). */
		EArdaComputeExtStatus (*mRecordComputeDispatch)(void* HostCommandList,
		    void* DispatchStateHandle,
		    const uint8_t* PushConstants,
		    size_t PushConstantSize,
		    uint32_t GroupsX,
		    uint32_t GroupsY,
		    uint32_t GroupsZ,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;
	};

	/** C-ABI descriptor for one compute Runtime backend (e.g. "cuda", "cuda-in-graphics", "nvapi", "rocm", "coreml"). */
	struct FArdaComputeRuntimeDescV1
	{
		/** Unique stable runtime identifier (e.g. "cuda", "cuda-in-graphics", "nvapi", "rocm", "coreml"). */
		const char* mRuntimeId = nullptr;
		/** Optional human-readable display name. */
		const char* mDisplayName = nullptr;
		/** Optional short description. */
		const char* mDescription = nullptr;
		/** Compatible graphics backend names (or "*" for capability-driven probing on any backend). */
		const char* const* mGraphicsApis = nullptr;
		uint32_t mGraphicsApiCount = 0;
		/** Accepted kernel binary format strings (e.g. "ptx", "cubin", "nvapi-dxil", "hsaco"). */
		const char* const* mKernelFormats = nullptr;
		uint32_t mKernelFormatCount = 0;
		/** Optional runtime-specific resource categories. */
		const FArdaComputeRuntimeCategoryV1* mResourceCategories = nullptr;
		uint32_t mResourceCategoryCount = 0;
		/** Opaque pointer forwarded to all callbacks below. */
		void* mUserData = nullptr;

		/** Probes whether HostDevice supports this runtime and optionally creates a per-device context handle. */
		EArdaComputeExtStatus (*mProbeDevice)(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    const void* HostDevice,
		    FArdaComputeRuntimeProbeResultV1* OutProbe,
		    void** OutDeviceContext,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Optional destructor for a per-device context returned by mProbeDevice. */
		void (*mDestroyDeviceContext)(void* UserData, void* DeviceContext) = nullptr;

		/** Optional: adjusts buffer creation flags for direct interop with this runtime. */
		void (*mConfigureBufferDesc)(void* UserData,
		    uint32_t* InOutBufferUsage,
		    uint8_t* InOutExternalComputeInterop) = nullptr;

		/** Optional: adjusts texture creation flags for direct interop with this runtime. */
		void (*mConfigureTextureDesc)(void* UserData,
		    uint32_t* InOutTextureUsage,
		    uint8_t* InOutExternalComputeInterop) = nullptr;

		/** Optional: returns the underlying uint32 EArdaRHIResourceState required for Slot (defaults to UAV). */
		uint32_t (*mGetRequiredState)(void* UserData, const FArdaComputeRuntimeSlotV1* Slot) = nullptr;

		/** Queries whether GraphicsView can be handed off directly to Slot or needs staging/conversion. */
		EArdaComputeExtStatus (*mQueryHandoff)(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    const void* HostDevice,
		    void* DeviceContext,
		    const FArdaComputeRuntimeSlotV1* Slot,
		    const FArdaComputeRuntimeViewV1* View,
		    FArdaComputeRuntimeHandoffResultV1* OutHandoff,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/**
		 * Optional: allocates a runtime-compatible staging resource for default ingress/egress staging.
		 * The host handles all barrier transitions, overlap detection, and copy-back automatically.
		 */
		EArdaComputeExtStatus (*mAllocateStagingResource)(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    void* HostDevice,
		    void* DeviceContext,
		    const FArdaComputeRuntimeSlotV1* NativeSlot,
		    const FArdaComputeRuntimeViewV1* GraphicsView,
		    void** OutHostResourceRef,
		    uint64_t* OutByteOffset,
		    uint64_t* OutByteSize,
		    uint32_t* OutMipLevel,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Validates and loads one precompiled kernel binary into an opaque runtime kernel handle. */
		EArdaComputeExtStatus (*mLoadKernel)(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    const FArdaComputeRuntimeBinaryV1* Binary,
		    const FArdaComputeRuntimeKernelLayoutV1* Layout,
		    void** OutKernelHandle,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Releases a kernel handle created by mLoadKernel. */
		void (*mDestroyKernel)(void* UserData, void* KernelHandle) = nullptr;

		/** Checks whether this runtime can execute Operand + KernelHandle on HostDevice / Queue. */
		EArdaComputeExtStatus (*mCheckSupport)(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    const void* HostDevice,
		    void* DeviceContext,
		    EArdaComputeExtQueueType Queue,
		    const FArdaComputeRuntimeOperandInfoV1* Operand,
		    void* KernelHandle,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Prepares an immutable work handle for one invocation. */
		EArdaComputeExtStatus (*mPrepareWork)(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    void* HostDevice,
		    void* DeviceContext,
		    EArdaComputeExtQueueType Queue,
		    const FArdaComputeRuntimeOperandInfoV1* Operand,
		    void* KernelHandle,
		    const FArdaComputeRuntimeViewV1* Views,
		    uint32_t ViewCount,
		    const uint8_t* Parameters,
		    size_t ParameterSize,
		    const FArdaComputeExtLaunchV1* Launch,
		    void** OutWorkHandle,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Records one prepared work handle into HostCommandList. */
		EArdaComputeExtStatus (*mRecordWork)(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    void* HostCommandList,
		    void* WorkHandle,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Optional: records a batch of prepared work handles together (e.g. one CUDA stream batch). */
		EArdaComputeExtStatus (*mRecordBatch)(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    void* HostCommandList,
		    void* const* WorkHandles,
		    uint32_t WorkCount,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Destroys a prepared work handle created by mPrepareWork. */
		void (*mDestroyWork)(void* UserData, void* WorkHandle) = nullptr;
	};

	/** Top-level descriptor exported by a dynamically loaded Runtime Extension shared library. */
	struct FArdaComputeRuntimeExtensionDescriptorV1
	{
		uint32_t mAbiVersion = ArdaComputeRuntimeExtensionAbiVersion;
		uint32_t mStructSize = sizeof(FArdaComputeRuntimeExtensionDescriptorV1);
		/** Unique stable extension identifier (for example "arda.runtime.cuda"). */
		const char* mExtensionId = nullptr;
		/** Semantic version string (for example "1.0.0"). */
		const char* mExtensionVersion = nullptr;
		/** Runtime backends exported by this extension. */
		const FArdaComputeRuntimeDescV1* mRuntimes = nullptr;
		uint32_t mRuntimeCount = 0;
		/** Optional initialization hook invoked when the extension is admitted into a registry. */
		EArdaComputeExtStatus (*mInitialize)(const FArdaComputeRuntimeHostApiV1* HostApi,
		    void* OwnerToken,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;
		/** Optional teardown hook invoked right before the extension is unloaded. */
		void (*mShutdown)(const FArdaComputeRuntimeHostApiV1* HostApi, void* OwnerToken) = nullptr;
	};

	/** Entry-point function signature resolved from a Runtime Extension shared library. */
	using FArdaGetComputeRuntimeExtensionV1Fn = const FArdaComputeRuntimeExtensionDescriptorV1* (*)();
}

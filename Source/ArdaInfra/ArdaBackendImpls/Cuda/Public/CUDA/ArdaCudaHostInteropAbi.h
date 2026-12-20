/** @file ArdaCudaHostInteropAbi.h
 * Pure C-ABI host interop service published by ArdaBackendCuda under "arda.interop.cuda.v1".
 * Enables dynamically loaded CUDA/CiG runtime extension libraries to query device capabilities,
 * verify/load CUDA module entries, and record CUDA batches without static linkage to ArdaBackend.
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace arda
{
	inline constexpr char ArdaCudaHostInteropServiceId[] = "arda.interop.cuda.v1";
	inline constexpr uint32_t ArdaCudaHostInteropAbiVersion = 1u;

	/** Launch mode reported by the graphics backend's CUDA interop context. */
	enum class EArdaCudaHostLaunchMode : uint8_t
	{
		None = 0,
		D3D12CiG = 1,
		VulkanCiG = 2,
		ContextSwitch = 3
	};

	/** Argument kind in a CUDA module kernel ABI descriptor. */
	enum class EArdaCudaHostArgKind : uint8_t
	{
		Value = 0,
		Buffer = 1,
		Surface = 2
	};

	/** CUDA module binary image format. */
	enum class EArdaCudaHostModuleFormat : uint8_t
	{
		Cubin = 0,
		Ptx = 1
	};

	/** Plain C-ABI snapshot of a device's CUDA interop capabilities. */
	struct FArdaCudaHostCapabilitiesV1
	{
		EArdaCudaHostLaunchMode mLaunchMode = EArdaCudaHostLaunchMode::None;
		uint32_t mComputeCapability = 0;
		uint32_t mMaxThreadsPerBlock = 0;
		uint32_t mMaxBlockSize[3] = {0, 0, 0};
		uint32_t mMaxGridSize[3] = {0, 0, 0};
		uint32_t mMaxSharedMemoryBytes = 0;
		uint8_t mbSurfaceAccess = 0;
		uint8_t mbLayeredSurfaceAccess = 0;
		uint8_t mReserved[2] = {0, 0};
		char mUnavailableReason[256] = {};
	};

	/** Plain C-ABI snapshot of a resource's CUDA sharing eligibility. */
	struct FArdaCudaHostResourceInfoV1
	{
		uint8_t mbSharingEnabled = 0;
		uint8_t mbIsSurface = 0;
		uint8_t mbIsLinearBuffer = 0;
		uint8_t mReserved = 0;
	};

	/** One target CUDA architecture entry for a compiled module image. */
	struct FArdaCudaHostArchV1
	{
		uint32_t mComputeCapability = 0;
		uint8_t mbExact = 0;
		uint8_t mReserved[3] = {0, 0, 0};
	};

	/** One ABI argument entry for a CUDA module kernel. */
	struct FArdaCudaHostArgV1
	{
		size_t mOffset = 0;
		size_t mSize = 0;
		size_t mAlignment = 1;
		EArdaCudaHostArgKind mKind = EArdaCudaHostArgKind::Value;
		uint8_t mReserved[7] = {0, 0, 0, 0, 0, 0, 0};
	};

	/** One resource-to-parameter patch entry for a CUDA launch. */
	struct FArdaCudaHostPatchV1
	{
		uint32_t mBindingIndex = 0;
		uint32_t mReserved = 0;
		size_t mOffset = 0;
		size_t mAlignment = 1;
	};

	/** One resource binding passed to a CUDA dispatch. */
	struct FArdaCudaHostBindingV1
	{
		/** Opaque host IArdaRHIResource* pointer. */
		const void* mHostResource = nullptr;
		/** 0 = Read, 1 = Write, 2 = ReadWrite. */
		uint8_t mAccess = 0;
		uint8_t mReserved[3] = {0, 0, 0};
		uint32_t mMipLevel = 0;
		uint64_t mByteOffset = 0;
		uint64_t mByteSize = UINT64_MAX;
	};

	/** One kernel dispatch in a CUDA batch. */
	struct FArdaCudaHostLaunchV1
	{
		void* mKernelHandle = nullptr;
		const FArdaCudaHostBindingV1* mBindings = nullptr;
		uint32_t mBindingCount = 0;
		uint32_t mGridSize[3] = {1, 1, 1};
		uint32_t mBlockSize[3] = {1, 1, 1};
		uint32_t mSharedMemoryBytes = 0;
		const uint8_t* mParameters = nullptr;
		size_t mParameterSize = 0;
		const FArdaCudaHostPatchV1* mPatches = nullptr;
		uint32_t mPatchCount = 0;
		uint32_t mReserved = 0;
	};

	/**
	 * Versioned C-ABI function table exposed by ArdaBackendCuda to dynamically loaded
	 * CUDA / CiG runtime extension shared libraries.
	 * Status return codes match EArdaComputeExtStatus (0=Ok, 1=InvalidArgument, 2=Unsupported, 3=InvalidState, 4=BackendFailure).
	 */
	struct FArdaCudaHostInteropApiV1
	{
		uint32_t mAbiVersion = ArdaCudaHostInteropAbiVersion;
		uint32_t mStructSize = sizeof(FArdaCudaHostInteropApiV1);

		/** Queries CUDA capabilities on an opaque host IArdaRHIDevice*. */
		void (*mGetCapabilities)(const void* HostDevice, FArdaCudaHostCapabilitiesV1* OutCaps) = nullptr;

		/** Queries CUDA sharing info on an opaque host IArdaRHIResource*. */
		void (*mGetResourceInfo)(const void* HostResource, FArdaCudaHostResourceInfoV1* OutInfo) = nullptr;

		/** Checks whether a texture format is supported as a CUDA surface (returns channel count, 0 if unsupported). */
		uint32_t (*mGetFormatChannelCount)(uint32_t RhiFormat) = nullptr;

		/** Creates an immutable host-owned CUDA module + kernel entry from precompiled PTX or cubin bytes. */
		int32_t (*mCreateModuleKernel)(EArdaCudaHostModuleFormat Format,
		    const uint8_t* ImageBytes,
		    size_t ImageSize,
		    const char* BuildIdentity,
		    const char* EntryPoint,
		    const FArdaCudaHostArchV1* Archs,
		    uint32_t ArchCount,
		    size_t ParameterSize,
		    size_t ParameterAlignment,
		    const FArdaCudaHostArgV1* Args,
		    uint32_t ArgCount,
		    void** OutKernelHandle,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Releases a kernel handle returned by mCreateModuleKernel. */
		void (*mDestroyModuleKernel)(void* KernelHandle) = nullptr;

		/** Validates one launch configuration + kernel handle against device capabilities without recording. */
		int32_t (*mValidateLaunch)(const void* HostDevice,
		    const FArdaCudaHostLaunchV1* Launch,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;

		/** Creates a retained CUDA Graph cache owned by a runtime device context. */
		void* (*mCreateGraphCache)() = nullptr;

		/** Destroys a CUDA Graph cache created by mCreateGraphCache. */
		void (*mDestroyGraphCache)(void* GraphCacheHandle) = nullptr;

		/** Records one or more CUDA launches as a single native CUDA batch on an opaque host IArdaRHICommandList*. */
		int32_t (*mDispatchBatch)(void* HostCommandList,
		    const FArdaCudaHostLaunchV1* Launches,
		    uint32_t LaunchCount,
		    void* GraphCacheHandle,
		    char* OutError,
		    size_t OutErrorCapacity) = nullptr;
	};

	/** Returns the process-lifetime C-ABI CUDA host interop table for "arda.interop.cuda.v1". */
	[[nodiscard]] const FArdaCudaHostInteropApiV1* GetArdaCudaHostInteropApi() noexcept;

	/** Ensures the process-wide "arda.interop.cuda.v1" host interop table is registered with ArdaBackend. */
	void EnsureArdaCudaHostInteropRegistered();
}

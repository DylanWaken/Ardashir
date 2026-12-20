/** @file ArdaRHIDevice.h
 * Device creation, capability queries and resource entry points.
 */
#pragma once

#include <mutex>

#include "RHI/Config/ArdaRHICapabilities.h"
#include "RHI/Device/ArdaRHIDiagnostics.h"
#include "RHI/Interop/ArdaRHINativeResourceImports.h"
#include "RHI/Memory/ArdaGpuAllocator.h"
#include "RHI/Memory/ArdaRHIHeap.h"
#include "RHI/Memory/ArdaRHITiling.h"
#include "RHI/Pipelines/ArdaRHIWorkGraphPipeline.h"
#include "RHI/Resources/ArdaRHISampler.h"
#include "RHI/Resources/ArdaRHISamplerFeedback.h"
#include "RHI/Scheduling/ArdaRHICommandList.h"
#include "RHI/Scheduling/ArdaRHIGpuFence.h"
#include "RHI/Scheduling/ArdaRHIQueries.h"
#include "RHI/Shaders/ArdaRHIDescriptorTable.h"

namespace arda
{
	// ================================
	// Device statistics
	// ================================

	/** Sizes of the bounded descriptor caches owned by a device. */
	struct FArdaRHICacheStats
	{
		/** Stores the samplers. */
		size_t mSamplers = 0;
		/** Stores the binding layouts. */
		size_t mBindingLayouts = 0;
		/** Stores the input layouts. */
		size_t mInputLayouts = 0;
		/** Stores the graphics pipelines. */
		size_t mGraphicsPipelines = 0;
		/** Stores the compute pipelines. */
		size_t mComputePipelines = 0;
		/** Stores the meshlet pipelines. */
		size_t mMeshletPipelines = 0;
		/** Stores the ray tracing pipelines. */
		size_t mRayTracingPipelines = 0;
	};

	/** Live object and transient native-allocation counts used for lifetime validation. */
	struct FArdaRHIResourceLifetimeStats
	{
		size_t mLiveResources[static_cast<size_t>(EArdaRHIResourceType::Count)]{};
		size_t mResourceDescriptors = 0;
		size_t mSamplerDescriptors = 0;
		size_t mDescriptorSets = 0;
		size_t mPendingSubmissions = 0;

		[[nodiscard]] size_t GetLiveResourceCount(EArdaRHIResourceType Type) const noexcept
		{
			const size_t Index = static_cast<size_t>(Type);
			return Index < static_cast<size_t>(EArdaRHIResourceType::Count) ? mLiveResources[Index] : 0;
		}
	};

	// ================================
	// Device feature contributors and extension hooks
	// ================================

	/**
	 * Optional extension hook that contributes dynamic runtime features onto RHI devices
	 * without coupling ArdaBackend to higher-level compute modules.
	 */
	class IArdaRHIDeviceFeatureContributor
	{
	public:
		virtual ~IArdaRHIDeviceFeatureContributor() = default;

		/** Monotonically increasing epoch bumped whenever contributed device features may change. */
		[[nodiscard]] virtual uint64_t GetEpoch() const noexcept = 0;

		/** Appends or updates extension-owned capabilities on OutFeatures for Device. */
		virtual void PopulateDeviceFeatures(const IArdaRHIDevice& Device,
		    FArdaBackendFeatureList& OutFeatures) const = 0;

		/** Optional notification invoked after a configured RHI device is created. */
		virtual void OnDeviceInitialized(const FArdaRHIDeviceRef&) const
		{
		}
	};

	/** Registers a device feature contributor (idempotent for the same instance). */
	[[nodiscard]] FArdaRHIStatus RegisterArdaRHIDeviceFeatureContributor(
	    eastl::shared_ptr<const IArdaRHIDeviceFeatureContributor> Contributor);

	/** Removes a previously registered device feature contributor. */
	void UnregisterArdaRHIDeviceFeatureContributor(const IArdaRHIDeviceFeatureContributor* Contributor);

	/** Notifies all registered feature contributors that Device finished initialization. */
	void NotifyArdaRHIDeviceInitialized(const FArdaRHIDeviceRef& Device);

	// ================================
	// RHI device interface
	// ================================

	struct FArdaRHIDeviceExtensionState;

	/** Interface for device. */
	class IArdaRHIDevice : public virtual IArdaRHIResource
	{
		mutable std::mutex mExtensionStateMutex;
		mutable eastl::shared_ptr<FArdaRHIDeviceExtensionState> mExtensionState;

	protected:
		/** Provider-side operational details used by resource and command validation. */
		[[nodiscard]] virtual const FArdaRHICapabilities& GetCapabilities() const noexcept = 0;

		/** Releases extension-owned per-device state after GPU idle while the graphics device is still alive. */
		void ReleaseDeviceAttachments();

		/** Merges dynamically registered contributor features onto the device's base feature list. */
		[[nodiscard]] FArdaBackendFeatureListRef ResolveDeviceFeatures(FArdaBackendFeatureListRef BaseFeatures) const;

	public:
		/** Retrieves an opaque per-device attachment previously stored under Key, or null if absent. */
		[[nodiscard]] eastl::shared_ptr<void> GetDeviceAttachment(const void* Key) const;

		/** Stores or replaces an opaque per-device attachment under Key. */
		void SetDeviceAttachment(const void* Key, eastl::shared_ptr<void> Value) const;

		/** Removes a per-device attachment stored under Key. */
		void RemoveDeviceAttachment(const void* Key) const;

		/** Evicts cached merged feature lists and per-device attachments so contributors re-probe on demand. */
		void InvalidateCachedFeatures() const;

		// ================================
		// Capabilities and diagnostics
		// ================================

		/** Registered graphics backend that created this device. Custom facades may return an empty name. */
		[[nodiscard]] virtual const char* GetBackendName() const noexcept
		{
			return "";
		}

		/** Shader bytecode format accepted by CreateShader (for example "spirv" or "dxil"). Empty if unreported. */
		[[nodiscard]] virtual const char* GetShaderBinaryFormat() const noexcept
		{
			return "";
		}

		/** Check a required compute pipeline extension before preparing a native operand. */
		[[nodiscard]] virtual FArdaRHIStatus CheckComputePipelineExtension(
		    const FArdaRHIComputePipelineExtension&) const
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Compute pipeline extension unavailable.");
		}

		/** Check whether this device exposes an extension, independently of shader arguments. */
		[[nodiscard]] virtual FArdaRHIStatus CheckComputePipelineExtensionAvailability(const char*) const
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Compute pipeline extension unavailable.");
		}

		/** Immutable Arda features for this device. Startup, graph and operand requirements read the same values. */
		[[nodiscard]] virtual FArdaBackendFeatureListRef GetFeatures() const
		{
			return ResolveDeviceFeatures(GetCapabilities().GetBackendFeatureList());
		}

		/** Dimensions, alignment and binding limits used to describe resources and dispatches. */
		[[nodiscard]] const FArdaRHIDeviceLimits& GetLimits() const noexcept
		{
			return GetCapabilities().mLimits;
		}

		/** Native queue family index used for resource ownership transfers. */
		[[nodiscard]] uint32_t GetQueueFamily(EArdaRHIQueueType Queue) const noexcept
		{
			return GetCapabilities().mQueues.GetFamily(Queue);
		}

		/** Checks the published queue capability for the requested scheduling class. */
		[[nodiscard]] bool IsQueueSupported(EArdaRHIQueueType Queue) const
		{
			constexpr const char* Names[] = {"queue.graphics", "queue.compute", "queue.copy"};
			const auto Index = GetArdaRHIQueueIndex(Queue);
			return Index < ArdaRHIQueueTypeCount && GetFeatures()->Supports(Names[Index]);
		}

		/** Significant bits in a timestamp written by this queue. Zero indicates an unavailable timestamp. */
		[[nodiscard]] uint32_t GetTimestampValidBits(EArdaRHIQueueType Queue) const
		{
			constexpr const char* Names[] = {"queue.graphics.timestamp-bits",
			    "queue.compute.timestamp-bits",
			    "queue.copy.timestamp-bits"};
			const auto Index = GetArdaRHIQueueIndex(Queue);
			return Index < ArdaRHIQueueTypeCount ? static_cast<uint32_t>(GetFeatures()->GetValueOr(Names[Index], 0))
			                                     : 0;
		}

		/** Returns native per-format facts without creating resources; zero facts mean unavailable/unreported. */
		[[nodiscard]] virtual FArdaRHIFormatSupport QueryFormatSupport(EArdaRHIFormat) const noexcept
		{
			return {};
		}

		/**
		 * Captures bounded native device status, queue progress, recent markers and available fault data.
		 * Does not submit or wait for GPU work; unavailable native fault facilities are explicitly reported.
		 * Snapshot strings and records are owned by the result. Serialize shutdown with this call.
		 */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIDiagnosticSnapshot> CaptureDiagnosticSnapshot() const
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Native diagnostics are unavailable.")};
		}

		/** Evaluates a future module's required abilities against this device. */
		[[nodiscard]] FArdaRHIFeatureSupportReport CheckFeatureSupport(
		    const FArdaRHIFeatureRequirements& Requirements) const
		{
			return GetFeatures()->Evaluate(Requirements);
		}

		/** Returns Unsupported with every missing ability when requirements fail. */
		[[nodiscard]] FArdaRHIStatus RequireFeatures(const FArdaRHIFeatureRequirements& Requirements) const
		{
			return CheckFeatureSupport(Requirements).ToStatus();
		}

		// ================================
		// Resource creation and imports
		// ================================

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHITextureRef> CreateTexture(const FArdaRHITextureDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIBufferRef> CreateBuffer(const FArdaRHIBufferDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHITextureRef> ImportNativeTexture(
		    const FArdaRHINativeTextureImportDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIBufferRef> ImportNativeBuffer(
		    const FArdaRHINativeBufferImportDesc& Desc) = 0;

		// ================================
		// GPU heaps and placed resources
		// ================================

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIHeapRef> CreateHeap(const FArdaRHIHeapDesc& Desc) = 0;

		/** Acquires a texture already bound at an explicit heap offset. The descriptor must be virtual.
		 * Native objects may be reused across graphs; the returned lease retains its parent heap.
		 */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHITextureRef> CreatePlacedTexture(const FArdaRHITextureDesc& Desc,
		    const FArdaRHIHeapRef& Heap,
		    uint64_t Offset)
		{
			auto Resource = CreateTexture(Desc);
			if (Resource)
			{
				Resource.mStatus = BindTextureMemory(Resource.mValue, Heap, Offset);
				if (!Resource.mStatus)
				{
					Resource.mValue.Reset();
				}
			}
			return Resource;
		}

		/** Acquires a buffer already bound at an explicit heap offset. The descriptor must be virtual.
		 * Native objects may be reused across graphs; simultaneous leases remain independent.
		 */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIBufferRef> CreatePlacedBuffer(const FArdaRHIBufferDesc& Desc,
		    const FArdaRHIHeapRef& Heap,
		    uint64_t Offset)
		{
			auto Resource = CreateBuffer(Desc);
			if (Resource)
			{
				Resource.mStatus = BindBufferMemory(Resource.mValue, Heap, Offset);
				if (!Resource.mStatus)
				{
					Resource.mValue.Reset();
				}
			}
			return Resource;
		}

		/** Reads device-wide heap and resource cache statistics without GPU work. */
		[[nodiscard]] virtual FArdaGpuAllocatorStats GetGpuAllocatorStats() const
		{
			return {};
		}

		/** Changes idle cache policy for this device; never invalidates active resources. */
		virtual FArdaRHIStatus SetGpuAllocatorOptions(const FArdaGpuAllocatorOptions&)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "GPU allocation caching is unavailable.");
		}

		/** Releases idle cached storage after polling native retirement. Active leases and unproven GPU work remain retained.
         * @return No immediate result; query allocator and lifetime statistics to observe released storage.
         * @ownership Only idle cache ownership is released; active and pending resource ownership is preserved.
         * @errors This call returns no status and does not establish GPU completion. Unproven retirement remains pending.
         * @threading Coordinate with device shutdown; allocator collection synchronizes its internal state. */
		virtual void TrimGpuAllocator()
		{
		}

		// ================================
		// Staging resources and views
		// ================================

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIStagingTextureRef> CreateStagingTexture(
		    const FArdaRHIStagingTextureDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIStagingTextureMapping> MapStagingTexture(
		    const FArdaRHIStagingTextureRef& Texture,
		    const FArdaRHITextureSlice& Slice,
		    EArdaRHICpuAccess Access) = 0;

		virtual FArdaRHIStatus UnmapStagingTexture(const FArdaRHIStagingTextureRef& Texture) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIShaderResourceViewRef> CreateShaderResourceView(
		    const TArdaRHIRef<IArdaRHIResource>& Resource,
		    const FArdaRHIViewDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIUnorderedAccessViewRef> CreateUnorderedAccessView(
		    const TArdaRHIRef<IArdaRHIResource>& Resource,
		    const FArdaRHIViewDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHISamplerRef> CreateSampler(const FArdaRHISamplerDesc& Desc) = 0;

		// ================================
		// Shaders and descriptor bindings
		// ================================

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIShaderRef> CreateShader(const FArdaRHIShaderDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIInputLayoutRef> CreateInputLayout(
		    const eastl::vector<FArdaRHIVertexAttributeDesc>& Attributes) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIBindingLayoutRef> CreateBindingLayout(
		    const FArdaRHIBindingLayoutDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIBindingLayoutRef> CreateBindlessLayout(
		    const FArdaRHIBindlessLayoutDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIBindingSetRef> CreateBindingSet(
		    const FArdaRHIBindingSetDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIDescriptorTableRef> CreateDescriptorTable(
		    const FArdaRHIBindingLayoutRef& Layout) = 0;

		/**
         * Publishes a resized table version without changing previously recorded versions.
         * @param Table Bindless descriptor table created by this device.
         * @param NewSize Nonzero logical capacity no larger than the layout's maximum.
         * @param bKeepContents Preserve in-range entries when true; otherwise clear the new version.
         * @return Success after replacement, InvalidArgument for size/descriptor errors,
         * WrongDevice for invalid ownership, or a native allocation failure. Failure preserves the previous version.
         * @ownership The new version retains its resources; recorded versions independently retain
         * their previous dependencies through submission completion, including removed entries.
         * @threading Table updates and recording snapshots are serialized by the table mutex.
         * @errors A null, foreign-device or incompatible table is rejected with WrongDevice.
         */
		virtual FArdaRHIStatus ResizeDescriptorTable(const FArdaRHIDescriptorTableRef& Table,
		    uint32_t NewSize,
		    bool bKeepContents = true) = 0;

		/**
         * Replaces one descriptor by publishing a retained table version.
         * @param Table Bindless descriptor table created by this device.
         * @param Item Same-device native resource and a declared slot/type/array element in range.
         * @return Success after replacement, WrongDevice for invalid ownership, InvalidArgument
         * for an undeclared slot/type or invalid range, or a native allocation failure.
         * Failure does not publish a partially changed table.
         * @ownership A successful write retains Item.mResource immediately. Recorded versions keep
         * their dependencies when subsequent writes replace entries; submission retains them until
         * its own queue completes. No unsafe-lifetime opt-in is required.
         * @threading Table writes and command-list snapshots are serialized by the table mutex;
         * resource data still needs ordinary GPU barriers and queue ordering.
         * @errors WrongDevice rejects null/foreign resources and incompatible tables;
         * InvalidArgument rejects undeclared slots or out-of-range array elements.
         */
		virtual FArdaRHIStatus WriteDescriptorTable(const FArdaRHIDescriptorTableRef& Table,
		    const FArdaRHIBindingItem& Item) = 0;

		// ================================
		// Framebuffers and pipeline state
		// ================================

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIFramebufferRef> CreateFramebuffer(
		    const FArdaRHIFramebufferDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIGraphicsPipelineRef> CreateGraphicsPipeline(
		    const FArdaRHIGraphicsPipelineDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIComputePipelineRef> CreateComputePipeline(
		    const FArdaRHIComputePipelineDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIMeshletPipelineRef> CreateMeshletPipeline(
		    const FArdaRHIMeshletPipelineDesc& Desc) = 0;

		// ================================
		// Ray tracing and acceleration structures
		// ================================

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIAccelStructRef> CreateAccelStruct(
		    const FArdaRHIAccelStructDesc& Desc) = 0;

		/** Returns result and scratch sizes for an acceleration-structure descriptor. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIAccelStructMemoryRequirements>
		GetAccelStructBuildMemoryRequirements(const FArdaRHIAccelStructDesc& Desc) = 0;

		/** Returns compacted size after a compaction-enabled build completes. */
		[[nodiscard]] virtual TArdaRHIResult<uint64_t> GetAccelStructCompactedSize(
		    const FArdaRHIAccelStructRef& AccelStruct) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIOpacityMicromapRef> CreateOpacityMicromap(
		    const FArdaRHIOpacityMicromapDesc& Desc) = 0;

		/** Returns compacted size after a compaction-enabled micromap build completes. */
		[[nodiscard]] virtual TArdaRHIResult<uint64_t> GetOpacityMicromapCompactedSize(
		    const FArdaRHIOpacityMicromapRef&)
		{
			return {0,
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			        "Opacity-micromap compaction is unsupported by this device.")};
		}

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIRayTracingPipelineRef> CreateRayTracingPipeline(
		    const FArdaRHIRayTracingPipelineDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIShaderTableRef> CreateShaderTable(
		    const FArdaRHIRayTracingPipelineRef& Pipeline,
		    const FArdaRHIShaderTableDesc& Desc) = 0;

		/** Writes or replaces one complete shader-table record. */
		virtual FArdaRHIStatus SetShaderTableRecord(const FArdaRHIShaderTableRef& Table,
		    const FArdaRHIShaderTableRecordDesc& Record) = 0;

		/** Makes pending shader-table writes visible to dispatch. */
		virtual FArdaRHIStatus CommitShaderTable(const FArdaRHIShaderTableRef& Table) = 0;

		// ================================
		// Sampler feedback and dispatch pipelines
		// ================================

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHISamplerFeedbackTextureRef> CreateSamplerFeedbackTexture(
		    const FArdaRHITextureRef& PairedTexture,
		    const FArdaRHISamplerFeedbackTextureDesc& Desc) = 0;

		/** Creates a work-graph executable on a backend with a reported tier. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIWorkGraphPipelineRef> CreateWorkGraphPipeline(
		    const FArdaRHIWorkGraphPipelineDesc&)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Work graphs are unsupported by this device.")};
		}

		// ================================
		// Queries and GPU fences
		// ================================

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIEventQueryRef> CreateEventQuery() = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHITimerQueryRef> CreateTimerQuery() = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIGpuFenceRef> CreateGpuFence() = 0;

		virtual FArdaRHIStatus SignalEventQuery(const FArdaRHIEventQueryRef& Query, EArdaRHIQueueType Queue) = 0;

		[[nodiscard]] virtual TArdaRHIResult<bool> PollEventQuery(const FArdaRHIEventQueryRef& Query) = 0;

		virtual FArdaRHIStatus WaitEventQuery(const FArdaRHIEventQueryRef& Query) = 0;

		virtual FArdaRHIStatus ResetEventQuery(const FArdaRHIEventQueryRef& Query) = 0;

		/** Nonblocking readiness check for the current query use; never waits for GPU completion. */
		[[nodiscard]] virtual TArdaRHIResult<bool> PollTimerQuery(const FArdaRHITimerQueryRef& Query) = 0;

		/** Returns completed elapsed seconds; returns InvalidState immediately while pending. */
		[[nodiscard]] virtual TArdaRHIResult<float> GetTimerQuerySeconds(const FArdaRHITimerQueryRef& Query) = 0;

		virtual FArdaRHIStatus ResetTimerQuery(const FArdaRHITimerQueryRef& Query) = 0;

		virtual FArdaRHIStatus SignalGpuFence(const FArdaRHIGpuFenceRef& Fence, EArdaRHIQueueType Queue) = 0;

		[[nodiscard]] virtual TArdaRHIResult<bool> PollGpuFence(const FArdaRHIGpuFenceRef& Fence) = 0;

		virtual FArdaRHIStatus WaitGpuFence(const FArdaRHIGpuFenceRef& Fence) = 0;

		virtual FArdaRHIStatus ResetGpuFence(const FArdaRHIGpuFenceRef& Fence) = 0;

		// ================================
		// Command submission and queue waits
		// ================================

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHICommandListRef> CreateCommandList(
		    EArdaRHIQueueType Queue = EArdaRHIQueueType::Graphics,
		    bool bImmediateExecution = false) = 0;

		[[nodiscard]] virtual TArdaRHIResult<uint64_t> ExecuteCommandList(
		    const FArdaRHICommandListRef& CommandList) = 0;

		[[nodiscard]] virtual TArdaRHIResult<uint64_t> ExecuteCommandLists(
		    const eastl::vector<FArdaRHICommandListRef>& CommandLists,
		    EArdaRHIQueueType Queue) = 0;

		virtual FArdaRHIStatus QueueWait(EArdaRHIQueueType WaitQueue,
		    EArdaRHIQueueType ExecutionQueue,
		    uint64_t Instance) = 0;

		// ================================
		// Resource memory requirements and binding
		// ================================

		/**
         * Queries texture allocation requirements without allocating or binding GPU memory.
         * The backend may create a temporary unbound native resource. Creation flags, including
         * virtual, sparse, and external compute interoperability flags, are taken from the descriptor.
         * @param Desc The proposed texture descriptor.
         * @return Required size, alignment, compatible memory types, and operation status.
         */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIMemoryRequirements> QueryTextureMemoryRequirements(
		    const FArdaRHITextureDesc& Desc) = 0;

		/**
         * Queries buffer allocation requirements without allocating or binding GPU memory.
         * The backend may create a temporary unbound native resource.
         * @param Desc The proposed buffer descriptor, including all intended creation flags.
         * @return Required size, alignment, compatible memory types, and operation status.
         */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIMemoryRequirements> QueryBufferMemoryRequirements(
		    const FArdaRHIBufferDesc& Desc) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIMemoryRequirements> GetTextureMemoryRequirements(
		    const FArdaRHITextureRef& Texture) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIMemoryRequirements> GetBufferMemoryRequirements(
		    const FArdaRHIBufferRef& Buffer) = 0;

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIMemoryRequirements> GetAccelStructMemoryRequirements(
		    const FArdaRHIAccelStructRef& AccelStruct) = 0;

		virtual FArdaRHIStatus BindTextureMemory(const FArdaRHITextureRef& Texture,
		    const FArdaRHIHeapRef& Heap,
		    uint64_t Offset) = 0;

		virtual FArdaRHIStatus BindBufferMemory(const FArdaRHIBufferRef& Buffer,
		    const FArdaRHIHeapRef& Heap,
		    uint64_t Offset) = 0;

		// ================================
		// Sparse resources and streaming budgets
		// ================================

		[[nodiscard]] virtual TArdaRHIResult<FArdaRHITextureTiling> GetTextureTiling(
		    const FArdaRHITextureRef& Texture) = 0;

		/**
         * Updates sparse texture mappings, retaining replaced backing until native retirement is proven.
         * Synchronize other-queue accesses before remapping. Vulkan rejects overlapping ranges within one batch and spatial tiles while an opaque prefix is active. CommitReservedResource with zero bytes fully unbinds before a mode switch; explicit opaque mip-tail ranges remain interoperable.
         * @param Texture Reserved texture whose mappings are changed.
         * @param Mappings Tile ranges, heap offsets and optional backing heaps; an absent heap unmaps the range.
         * @param Queue Queue on which mapping changes are ordered.
         * @return Admission or native mapping/wait status.
         * @ownership Live ranges retain their heaps; accepted operations retain previous and replacement backing until retirement proof.
         * @errors Pre-submit rejection preserves prior mappings. A recoverable wait/signal failure can follow native acceptance; accepted state remains owned and GC/idle retries retirement.
         * @threading Serialize mapping changes and order all other-queue accesses before remapping.
         */
		virtual FArdaRHIStatus UpdateTextureTileMappings(const FArdaRHITextureRef& Texture,
		    const eastl::vector<FArdaRHITextureTileMapping>& Mappings,
		    EArdaRHIQueueType Queue = EArdaRHIQueueType::Graphics) = 0;

		/**
         * Updates sparse buffer mappings, splitting prior range ownership on partial replacement or unmap.
         * @param Buffer Reserved buffer whose mappings are changed.
         * @param Mappings Buffer tile ranges and optional backing heaps.
         * @param Queue Queue on which mapping changes are ordered.
         * @return Admission or native mapping/wait status.
         * @ownership Live mappings and accepted pending work retain their backing heaps until retirement proof.
         * @errors Pre-submit rejection preserves prior mappings. A recoverable wait/signal failure can follow native acceptance; GC/idle retries retirement without freeing live backing.
         * @threading Serialize mapping changes and order all other-queue accesses before remapping.
         */
		virtual FArdaRHIStatus UpdateBufferTileMappings(const FArdaRHIBufferRef& Buffer,
		    const eastl::vector<FArdaRHIBufferTileMapping>& Mappings,
		    EArdaRHIQueueType Queue = EArdaRHIQueueType::Copy)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Sparse buffers are unsupported by this device.");
		}

		/**
         * Grows or shrinks a reserved resource's committed prefix while preserving still-mapped bytes.
         * Clamp to resource capacity before tile alignment, so UINT64_MAX requests full capacity. Growth fills only missing ranges; shrinking unmaps the suffix. Recommitted, previously unmapped bytes are undefined.
         * Vulkan returns Unsupported for a nonzero opaque image prefix while spatial tiles remain mapped; fully unbind with zero bytes before switching modes. Buffers and explicit opaque mip tails remain interoperable.
         * @param Resource Reserved texture or buffer to commit.
         * @param ByteCount Desired prefix byte count; zero fully unbinds and UINT64_MAX requests full capacity.
         * @param Queue Queue on which mapping changes are ordered.
         * @return Admission or native mapping/wait status.
         * @ownership Live mapped ranges retain backing; old and replacement owners survive accepted pending operations until completion or device-loss proof.
         * @errors Pre-submit failure preserves mappings. A post-acceptance wait/signal error returns failure while retaining the accepted mapping; GC/idle retries retirement. Unproven final-shutdown work is quarantined.
         * @threading Serialize mapping changes and synchronize all other-queue accesses before remapping.
         */
		virtual FArdaRHIStatus CommitReservedResource(const FArdaRHIResourceRef& Resource,
		    uint64_t ByteCount,
		    EArdaRHIQueueType Queue = EArdaRHIQueueType::Copy)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "Reserved-resource commit is unsupported by this device.");
		}

		/** Returns current native streaming budget telemetry. The Boolean selects local memory when true
         * (the default), or non-local memory when false. These observations can change immediately.
         * @return An owned budget snapshot and its query status.
         * @ownership The returned snapshot owns its values and retains no native allocations.
         * @errors Unsupported providers return Unsupported; native query failures return their status.
         * @threading Coordinate with device shutdown; this query establishes no GPU ordering. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIStreamingBudget> QueryStreamingBudget(bool = true) const
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			        "Streaming budget telemetry is unsupported by this device.")};
		}

		/** Requests a native memory-budget reservation where supported. */
		virtual FArdaRHIStatus SetStreamingBudgetReservation(uint64_t, bool = true)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "Streaming budget reservation is unsupported by this device.");
		}

		// ================================
		// Device maintenance and retirement
		// ================================

		/** Evicts all descriptor-cached objects; outstanding caller references remain valid. */
		virtual void TrimDescriptorCaches() = 0;

		[[nodiscard]] virtual FArdaRHICacheStats GetDescriptorCacheStats() const noexcept = 0;

		/** Returns live wrapper and native transient-allocation diagnostics. */
		[[nodiscard]] virtual FArdaRHIResourceLifetimeStats GetResourceLifetimeStats() const noexcept
		{
			return {};
		}

		/**
         * Waits for device idle and delivers pending host-copy callbacks.
         * @return A status describing whether the operation succeeded.
         */
		virtual FArdaRHIStatus WaitForIdle() = 0;

		/** Waits for a token returned by this device's ExecuteCommandList. Delivers pending host-copy callbacks for that token. */
		virtual FArdaRHIStatus WaitForSubmission(uint64_t Submission)
		{
			(void)Submission;
			return WaitForIdle();
		}

		/** Checks a submission without blocking and delivers its ready host-copy callbacks. */
		[[nodiscard]] virtual TArdaRHIResult<bool> PollSubmission(uint64_t Submission)
		{
			(void)Submission;
			return {false, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Submission polling is unavailable.")};
		}

		/**
         * Flushes dirty backend-native pipeline cache data and permanently
         * detaches disk persistence from this device wrapper. Idempotent.
         */
		virtual void FlushAndDisablePipelineCachePersistence() noexcept = 0;

		/** Collects retired resources and delivers ready host-copy callbacks on providers that support polling. */
		virtual void RunGarbageCollection() = 0;
	};
}

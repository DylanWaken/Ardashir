/** @file ArdaGraphicsRuntimeDevice.h
 * Unified RHI device contract implemented by Graphics Runtime Extensions
 * (Vulkan, Direct3D 12, Unreal RHI, Metal, WebGPU, etc.).
 *
 * Every RHI device operation defaults to FArdaRHIStatus::Unimplemented(...) so extensions
 * implement the subset or full RHI surface they support and automatically mark every
 * unimplemented operation as EArdaRHIResult::Unsupported without writing stub boilerplate.
 */
#pragma once

#include "RHI/Config/ArdaRHICapabilities.h"
#include "RHI/Device/ArdaRHIDiagnostics.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeCommandList.h"
#include "RHI/Interop/ArdaRHINativeResourceImports.h"
#include "RHI/Memory/ArdaRHIHeap.h"
#include "RHI/Providers/ArdaProviderPipelineTypes.h"
#include "RHI/Providers/ArdaProviderResourceTypes.h"
#include "RHI/Resources/ArdaRHISampler.h"
#include "RHI/Resources/ArdaRHISamplerFeedback.h"
#include "RHI/Shaders/ArdaRHIShaderTable.h"

#include <EASTL/functional.h>
#include <EASTL/unique_ptr.h>

namespace arda
{
	// ================================
	// Graphics runtime device interface
	// ================================

	/** Unified RHI device contract backed by a Graphics Runtime Extension. */
	class IArdaGraphicsRuntimeDevice
	{
	public:
		virtual ~IArdaGraphicsRuntimeDevice() = default;

		// ================================
		// Device capabilities and diagnostics
		// ================================

		/** Qualifies a nonempty compute pipeline extension against the selected driver and device. */
		[[nodiscard]] virtual FArdaRHIStatus CheckComputePipelineExtension(
		    const FArdaRHIComputePipelineExtension& Extension) const
		{
			(void)Extension;
			return FArdaRHIStatus::Unimplemented("CheckComputePipelineExtension");
		}

		/** Qualifies a compute pipeline extension without shader arguments. */
		[[nodiscard]] virtual FArdaRHIStatus CheckComputePipelineExtensionAvailability(const char* ExtensionId) const
		{
			(void)ExtensionId;
			return FArdaRHIStatus::Unimplemented("CheckComputePipelineExtensionAvailability");
		}

		/** Queries an optional runtime device extension interface by its stable string ID. */
		[[nodiscard]] virtual void* QueryExtension(const char* ExtensionId) noexcept
		{
			(void)ExtensionId;
			return nullptr;
		}

		/** Const overload of QueryExtension. */
		[[nodiscard]] virtual const void* QueryExtension(const char* ExtensionId) const noexcept
		{
			(void)ExtensionId;
			return nullptr;
		}

		/** Validates an external native-compute interop texture descriptor before allocation. */
		[[nodiscard]] virtual FArdaRHIStatus ValidateExternalComputeTexture(const FArdaRHITextureDesc& Desc) const
		{
			(void)Desc;
			return FArdaRHIStatus::Unimplemented("ValidateExternalComputeTexture");
		}

		/** Validates an external native-compute interop buffer descriptor before allocation. */
		[[nodiscard]] virtual FArdaRHIStatus ValidateExternalComputeBuffer(const FArdaRHIBufferDesc& Desc) const
		{
			(void)Desc;
			return FArdaRHIStatus::Unimplemented("ValidateExternalComputeBuffer");
		}

		/** Captures bounded native diagnostics without GPU submission or waits. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIDiagnosticSnapshot> CaptureDiagnosticSnapshot() const
		{
			return MakeArdaRHIUnimplemented<FArdaRHIDiagnosticSnapshot>("CaptureDiagnosticSnapshot");
		}

		/** Returns immutable RHI capabilities reported by this graphics runtime device. */
		[[nodiscard]] virtual const FArdaRHICapabilities& GetCapabilities() const noexcept
		{
			static const FArdaRHICapabilities EmptyCapabilities;
			return EmptyCapabilities;
		}

		/** Queries native format support; unsupported formats return an empty report. */
		[[nodiscard]] virtual FArdaRHIFormatSupport QueryFormatSupport(EArdaRHIFormat Format) const noexcept
		{
			(void)Format;
			return {};
		}

		/** Stable native import type name accepted by ImportTexture (e.g. "vulkan.image", "d3d12.resource"). */
		[[nodiscard]] virtual const char* GetTextureImportTypeName() const noexcept
		{
			return "";
		}

		/** Stable native import type name accepted by ImportBuffer (e.g. "vulkan.buffer", "d3d12.resource"). */
		[[nodiscard]] virtual const char* GetBufferImportTypeName() const noexcept
		{
			return "";
		}

		// ================================
		// Texture and buffer creation
		// ================================

		/** Creates a GPU texture. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateTexture(const FArdaRHITextureDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateTexture");
		}

		/** Creates a sampler-feedback texture paired with a target texture. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateSamplerFeedbackTexture(
		    const FArdaProviderObjectRef& PairedTexture,
		    const FArdaRHITextureDesc& PairedDesc,
		    const FArdaRHISamplerFeedbackTextureDesc& Desc)
		{
			(void)PairedTexture;
			(void)PairedDesc;
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateSamplerFeedbackTexture");
		}

		/** Creates a GPU buffer. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateBuffer(const FArdaRHIBufferDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateBuffer");
		}

		// ================================
		// Resource allocation and reuse
		// ================================

		/** Installs a weakly captured allocator bridge before resource creation begins.
		 * The callback must call the raw CreateBuffer factory on a cache miss, not AllocateBuffer.
		 */
		void SetBufferAllocator(
		    eastl::function<FArdaProviderObjectResult(const FArdaRHIBufferDesc&, EArdaRHIQueueType)> Allocator)
		{
			mBufferAllocator = eastl::move(Allocator);
		}

		/** Allocates internal upload, readback, and scratch buffers through the device cache.
		 * Runtime extensions use this entry point internally; CreateBuffer remains the native factory.
		 */
		[[nodiscard]] FArdaProviderObjectResult AllocateBuffer(const FArdaRHIBufferDesc& Desc,
		    EArdaRHIQueueType Queue = EArdaRHIQueueType::Graphics)
		{
			return mBufferAllocator ? mBufferAllocator(Desc, Queue) : CreateBuffer(Desc);
		}

		/** Creates an explicit GPU memory heap for placed/aliased resources. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateHeap(const FArdaRHIHeapDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateHeap");
		}

		/** Tests whether an idle cached buffer can be reused under a fresh descriptor. */
		[[nodiscard]] virtual bool CanReuseBuffer(const FArdaProviderObjectRef& Object,
		    const FArdaRHIBufferDesc& Desc) const noexcept
		{
			(void)Object;
			(void)Desc;
			return false;
		}

		/** Tests idle buffer state and ownership for internal work on the requested queue. */
		[[nodiscard]] virtual bool CanReuseBufferForQueue(const FArdaProviderObjectRef& Object,
		    const FArdaRHIBufferDesc& Desc,
		    EArdaRHIQueueType Queue) const noexcept
		{
			return Queue == EArdaRHIQueueType::Graphics && CanReuseBuffer(Object, Desc);
		}

		/** Tests whether an idle cached texture can be reused under a fresh descriptor. */
		[[nodiscard]] virtual bool CanReuseTexture(const FArdaProviderObjectRef& Object,
		    const FArdaRHITextureDesc& Desc) const noexcept
		{
			(void)Object;
			(void)Desc;
			return false;
		}

		// ================================
		// Memory requirements and binding
		// ================================

		/** Queries descriptor memory requirements without allocating or binding GPU memory. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIMemoryRequirements> QueryTextureMemoryRequirements(
		    const FArdaRHITextureDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaRHIMemoryRequirements>("QueryTextureMemoryRequirements");
		}

		/** Queries descriptor memory requirements without allocating or binding GPU memory. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIMemoryRequirements> QueryBufferMemoryRequirements(
		    const FArdaRHIBufferDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaRHIMemoryRequirements>("QueryBufferMemoryRequirements");
		}

		/** Queries memory requirements for an existing virtual/placed texture object. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIMemoryRequirements> GetTextureMemoryRequirements(
		    const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureDesc& Desc)
		{
			(void)Texture;
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaRHIMemoryRequirements>("GetTextureMemoryRequirements");
		}

		/** Queries memory requirements for an existing virtual/placed buffer object. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIMemoryRequirements> GetBufferMemoryRequirements(
		    const FArdaProviderObjectRef& Buffer,
		    const FArdaRHIBufferDesc& Desc)
		{
			(void)Buffer;
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaRHIMemoryRequirements>("GetBufferMemoryRequirements");
		}

		/** Binds a placed texture to an explicit GPU memory heap at Offset. */
		[[nodiscard]] virtual FArdaRHIStatus BindTextureMemory(const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureDesc& Desc,
		    const FArdaProviderObjectRef& Heap,
		    uint64_t Offset)
		{
			(void)Texture;
			(void)Desc;
			(void)Heap;
			(void)Offset;
			return FArdaRHIStatus::Unimplemented("BindTextureMemory");
		}

		/** Binds a placed buffer to an explicit GPU memory heap at Offset. */
		[[nodiscard]] virtual FArdaRHIStatus BindBufferMemory(const FArdaProviderObjectRef& Buffer,
		    const FArdaRHIBufferDesc& Desc,
		    const FArdaProviderObjectRef& Heap,
		    uint64_t Offset)
		{
			(void)Buffer;
			(void)Desc;
			(void)Heap;
			(void)Offset;
			return FArdaRHIStatus::Unimplemented("BindBufferMemory");
		}

		// ================================
		// Sparse resources and streaming budgets
		// ================================

		/** Queries sparse tile layout for a tiled texture. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHITextureTiling> GetTextureTiling(
		    const FArdaProviderObjectRef& Texture)
		{
			(void)Texture;
			return MakeArdaRHIUnimplemented<FArdaRHITextureTiling>("GetTextureTiling");
		}

		/** Updates sparse tile mappings for a tiled texture. */
		[[nodiscard]] virtual FArdaRHIStatus UpdateTextureTileMappings(const FArdaProviderObjectRef& Texture,
		    const eastl::vector<FArdaProviderTextureTileMapping>& Mappings,
		    EArdaRHIQueueType Queue)
		{
			(void)Texture;
			(void)Mappings;
			(void)Queue;
			return FArdaRHIStatus::Unimplemented("UpdateTextureTileMappings");
		}

		/** Updates sparse tile mappings for a tiled buffer. */
		[[nodiscard]] virtual FArdaRHIStatus UpdateBufferTileMappings(const FArdaProviderObjectRef& Buffer,
		    const eastl::vector<FArdaProviderBufferTileMapping>& Mappings,
		    EArdaRHIQueueType Queue)
		{
			(void)Buffer;
			(void)Mappings;
			(void)Queue;
			return FArdaRHIStatus::Unimplemented("UpdateBufferTileMappings");
		}

		/** Commits physical backing memory for a reserved resource prefix. */
		[[nodiscard]] virtual FArdaRHIStatus CommitReservedResource(const FArdaProviderObjectRef& Resource,
		    bool bTexture,
		    uint64_t CommitBytes,
		    EArdaRHIQueueType Queue)
		{
			(void)Resource;
			(void)bTexture;
			(void)CommitBytes;
			(void)Queue;
			return FArdaRHIStatus::Unimplemented("CommitReservedResource");
		}

		/** Queries OS/driver VRAM streaming budget. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIStreamingBudget> QueryStreamingBudget(bool bNonLocal) const
		{
			(void)bNonLocal;
			return MakeArdaRHIUnimplemented<FArdaRHIStreamingBudget>("QueryStreamingBudget");
		}

		/** Sets OS/driver VRAM streaming budget reservation. */
		[[nodiscard]] virtual FArdaRHIStatus SetStreamingBudgetReservation(uint64_t Bytes, bool bNonLocal)
		{
			(void)Bytes;
			(void)bNonLocal;
			return FArdaRHIStatus::Unimplemented("SetStreamingBudgetReservation");
		}

		// ================================
		// Staging and host mapping
		// ================================

		/** Creates a host-visible staging texture. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateStagingTexture(const FArdaRHIStagingTextureDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateStagingTexture");
		}

		/** Maps a slice of a staging texture for host read/write access. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIStagingTextureMapping> MapStagingTexture(
		    const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureSlice& Slice,
		    EArdaRHICpuAccess Access)
		{
			(void)Texture;
			(void)Slice;
			(void)Access;
			return MakeArdaRHIUnimplemented<FArdaRHIStagingTextureMapping>("MapStagingTexture");
		}

		/** Unmaps a previously mapped staging texture. */
		[[nodiscard]] virtual FArdaRHIStatus UnmapStagingTexture(const FArdaProviderObjectRef& Texture)
		{
			(void)Texture;
			return FArdaRHIStatus::Unimplemented("UnmapStagingTexture");
		}

		/** Maps a host-visible native buffer range. */
		[[nodiscard]] virtual TArdaRHIResult<void*> MapBuffer(const FArdaProviderObjectRef& Buffer,
		    uint64_t Offset,
		    size_t Size)
		{
			(void)Buffer;
			(void)Offset;
			(void)Size;
			return MakeArdaRHIUnimplemented<void*>("MapBuffer");
		}

		/** Unmaps a native buffer previously returned by MapBuffer. */
		virtual void UnmapBuffer(const FArdaProviderObjectRef& Buffer) noexcept
		{
			(void)Buffer;
		}

		// ================================
		// Native resource imports
		// ================================

		/** Wraps an externally owned native texture handle. */
		[[nodiscard]] virtual FArdaProviderObjectResult ImportTexture(const FArdaRHINativeTextureImportDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("ImportTexture");
		}

		/** Wraps an externally owned native buffer handle. */
		[[nodiscard]] virtual FArdaProviderObjectResult ImportBuffer(const FArdaRHINativeBufferImportDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("ImportBuffer");
		}

		// ================================
		// Samplers, shaders, and bindings
		// ================================

		/** Creates a sampler object. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateSampler(const FArdaRHISamplerDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateSampler");
		}

		/** Creates a compiled shader object. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateShader(const FArdaRHIShaderDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateShader");
		}

		/** Creates a descriptor/root binding layout. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateBindingLayout(const FArdaRHIBindingLayoutDesc& Desc)
		{
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateBindingLayout");
		}

		/** Creates a bindless descriptor table layout (defaults to CreateBindingLayout). */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateBindlessLayout(const FArdaRHIBindlessLayoutDesc& Desc,
		    const FArdaRHIBindingLayoutDesc& NativeDesc)
		{
			(void)Desc;
			return CreateBindingLayout(NativeDesc);
		}

		/** Creates a populated descriptor binding set. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateBindingSet(const FArdaRHIBindingSetDesc& Desc,
		    const FArdaProviderObjectRef& Layout,
		    const eastl::vector<FArdaProviderBinding>& Bindings)
		{
			(void)Desc;
			(void)Layout;
			(void)Bindings;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateBindingSet");
		}

		// ================================
		// Framebuffer and pipeline creation
		// ================================

		/** Creates a framebuffer object. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateFramebuffer(
		    const FArdaProviderFramebufferCreateInfo& Info)
		{
			(void)Info;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateFramebuffer");
		}

		/** Creates a graphics pipeline state object. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateGraphicsPipeline(
		    const FArdaProviderGraphicsPipelineCreateInfo& Info)
		{
			(void)Info;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateGraphicsPipeline");
		}

		/** Creates a compute pipeline state object. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateComputePipeline(
		    const FArdaProviderComputePipelineCreateInfo& Info)
		{
			(void)Info;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateComputePipeline");
		}

		/** Creates a mesh-shader pipeline state object. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateMeshletPipeline(
		    const FArdaProviderMeshletPipelineCreateInfo& Info)
		{
			(void)Info;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateMeshletPipeline");
		}

		/** Creates a ray-tracing pipeline state object. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateRayTracingPipeline(
		    const FArdaProviderRayTracingPipelineCreateInfo& Info)
		{
			(void)Info;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateRayTracingPipeline");
		}

		/** Creates a work-graph pipeline state object. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateWorkGraphPipeline(
		    const FArdaProviderWorkGraphPipelineCreateInfo& Info)
		{
			(void)Info;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateWorkGraphPipeline");
		}

		// ================================
		// Shader tables
		// ================================

		/** Creates a ray-tracing shader binding table. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateShaderTable(const FArdaProviderObjectRef& Pipeline,
		    const FArdaRHIShaderTableDesc& Desc)
		{
			(void)Pipeline;
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateShaderTable");
		}

		/** Writes one record into a ray-tracing shader binding table. */
		[[nodiscard]] virtual FArdaRHIStatus SetShaderTableRecord(const FArdaProviderObjectRef& Table,
		    const FArdaRHIShaderTableRecordDesc& Record,
		    const FArdaProviderObjectRef& BindingSet,
		    const FArdaProviderObjectRef& LocalRootTable)
		{
			(void)Table;
			(void)Record;
			(void)BindingSet;
			(void)LocalRootTable;
			return FArdaRHIStatus::Unimplemented("SetShaderTableRecord");
		}

		/** Commits pending shader-table edits for GPU dispatch. */
		[[nodiscard]] virtual FArdaRHIStatus CommitShaderTable(const FArdaProviderObjectRef& Table)
		{
			(void)Table;
			return FArdaRHIStatus::Unimplemented("CommitShaderTable");
		}

		// ================================
		// Acceleration structures
		// ================================

		/** Queries build and scratch memory requirements for an acceleration structure. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHIAccelStructMemoryRequirements>
		GetAccelStructBuildMemoryRequirements(const FArdaRHIAccelStructDesc& Desc,
		    const eastl::vector<FArdaProviderRayTracingGeometry>& Geometries)
		{
			(void)Desc;
			(void)Geometries;
			return MakeArdaRHIUnimplemented<FArdaRHIAccelStructMemoryRequirements>(
			    "GetAccelStructBuildMemoryRequirements");
		}

		/** Creates an acceleration structure object. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateAccelStruct(const FArdaRHIAccelStructDesc& Desc,
		    const FArdaRHIAccelStructMemoryRequirements& Requirements)
		{
			(void)Desc;
			(void)Requirements;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateAccelStruct");
		}

		/** Queries the post-build compacted byte size of an acceleration structure. */
		[[nodiscard]] virtual TArdaRHIResult<uint64_t> GetAccelStructCompactedSize(
		    const FArdaProviderObjectRef& AccelStruct)
		{
			(void)AccelStruct;
			return MakeArdaRHIUnimplemented<uint64_t>("GetAccelStructCompactedSize");
		}

		/** Returns the GPU device address of an acceleration structure, or 0 when unsupported. */
		[[nodiscard]] virtual uint64_t GetAccelStructDeviceAddress(
		    const FArdaProviderObjectRef& AccelStruct) const noexcept
		{
			(void)AccelStruct;
			return 0;
		}

		// ================================
		// Opacity micromaps
		// ================================

		/** Creates an opacity micromap object. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateOpacityMicromap(const FArdaRHIOpacityMicromapDesc& Desc,
		    const FArdaProviderObjectRef& InputBuffer,
		    const FArdaProviderObjectRef& DescBuffer)
		{
			(void)Desc;
			(void)InputBuffer;
			(void)DescBuffer;
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateOpacityMicromap");
		}

		/** Queries the compacted byte size of an opacity micromap. */
		[[nodiscard]] virtual TArdaRHIResult<uint64_t> GetOpacityMicromapCompactedSize(
		    const FArdaProviderObjectRef& Micromap)
		{
			(void)Micromap;
			return MakeArdaRHIUnimplemented<uint64_t>("GetOpacityMicromapCompactedSize");
		}

		/** Returns the GPU device address of an opacity micromap, or 0 when unsupported. */
		[[nodiscard]] virtual uint64_t GetOpacityMicromapDeviceAddress(
		    const FArdaProviderObjectRef& Micromap) const noexcept
		{
			(void)Micromap;
			return 0;
		}

		// ================================
		// Queries and GPU fences
		// ================================

		/** Creates a native queue-completion event query. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateEventQuery()
		{
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateEventQuery");
		}

		/** Creates a native timestamp query pair. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateTimerQuery()
		{
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateTimerQuery");
		}

		/** Creates a native GPU queue fence. */
		[[nodiscard]] virtual FArdaProviderObjectResult CreateGpuFence()
		{
			return MakeArdaRHIUnimplemented<FArdaProviderObjectRef>("CreateGpuFence");
		}

		/** Inserts an event marker after all prior work on Queue. */
		[[nodiscard]] virtual FArdaRHIStatus SignalEventQuery(const FArdaProviderObjectRef& Query,
		    EArdaRHIQueueType Queue)
		{
			(void)Query;
			(void)Queue;
			return FArdaRHIStatus::Unimplemented("SignalEventQuery");
		}

		/** Tests whether an event marker has completed. */
		[[nodiscard]] virtual TArdaRHIResult<bool> PollEventQuery(const FArdaProviderObjectRef& Query)
		{
			(void)Query;
			return MakeArdaRHIUnimplemented<bool>("PollEventQuery");
		}

		/** Waits for an event marker without idling unrelated queues. */
		[[nodiscard]] virtual FArdaRHIStatus WaitEventQuery(const FArdaProviderObjectRef& Query)
		{
			(void)Query;
			return FArdaRHIStatus::Unimplemented("WaitEventQuery");
		}

		/** Rearms a completed event query. */
		[[nodiscard]] virtual FArdaRHIStatus ResetEventQuery(const FArdaProviderObjectRef& Query)
		{
			(void)Query;
			return FArdaRHIStatus::Unimplemented("ResetEventQuery");
		}

		/** Tests whether both timer timestamps are available. */
		[[nodiscard]] virtual TArdaRHIResult<bool> PollTimerQuery(const FArdaProviderObjectRef& Query)
		{
			(void)Query;
			return MakeArdaRHIUnimplemented<bool>("PollTimerQuery");
		}

		/** Returns the elapsed timer interval in seconds. */
		[[nodiscard]] virtual TArdaRHIResult<float> GetTimerQuerySeconds(const FArdaProviderObjectRef& Query)
		{
			(void)Query;
			return MakeArdaRHIUnimplemented<float>("GetTimerQuerySeconds");
		}

		/** Rearms a completed timer query. */
		[[nodiscard]] virtual FArdaRHIStatus ResetTimerQuery(const FArdaProviderObjectRef& Query)
		{
			(void)Query;
			return FArdaRHIStatus::Unimplemented("ResetTimerQuery");
		}

		/** Inserts a GPU fence signal on Queue. */
		[[nodiscard]] virtual FArdaRHIStatus SignalGpuFence(const FArdaProviderObjectRef& Fence,
		    EArdaRHIQueueType Queue)
		{
			(void)Fence;
			(void)Queue;
			return FArdaRHIStatus::Unimplemented("SignalGpuFence");
		}

		/** Tests whether a GPU fence has completed. */
		[[nodiscard]] virtual TArdaRHIResult<bool> PollGpuFence(const FArdaProviderObjectRef& Fence)
		{
			(void)Fence;
			return MakeArdaRHIUnimplemented<bool>("PollGpuFence");
		}

		/** Waits for a GPU fence without idling unrelated queues. */
		[[nodiscard]] virtual FArdaRHIStatus WaitGpuFence(const FArdaProviderObjectRef& Fence)
		{
			(void)Fence;
			return FArdaRHIStatus::Unimplemented("WaitGpuFence");
		}

		/** Rearms a completed GPU fence. */
		[[nodiscard]] virtual FArdaRHIStatus ResetGpuFence(const FArdaProviderObjectRef& Fence)
		{
			(void)Fence;
			return FArdaRHIStatus::Unimplemented("ResetGpuFence");
		}

		// ================================
		// Command submission and queue synchronization
		// ================================

		/** Creates a native command list targeting Queue. */
		[[nodiscard]] virtual TArdaRHIResult<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>> CreateCommandList(
		    EArdaRHIQueueType Queue,
		    bool bImmediate)
		{
			(void)Queue;
			(void)bImmediate;
			return MakeArdaRHIUnimplemented<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>>("CreateCommandList");
		}

		/** Submits a closed command list on Queue and returns its monotonic submission token. */
		[[nodiscard]] virtual TArdaRHIResult<uint64_t> ExecuteCommandList(
		    IArdaGraphicsRuntimeCommandList& CommandList,
		    EArdaRHIQueueType Queue)
		{
			(void)CommandList;
			(void)Queue;
			return MakeArdaRHIUnimplemented<uint64_t>("ExecuteCommandList");
		}

		/** Adds a GPU-side dependency on a previously signaled submission. */
		[[nodiscard]] virtual FArdaRHIStatus QueueWait(EArdaRHIQueueType WaitQueue,
		    EArdaRHIQueueType ExecutionQueue,
		    uint64_t Submission)
		{
			(void)WaitQueue;
			(void)ExecutionQueue;
			return WaitForSubmission(Submission);
		}

		/** Waits for a specific submission token (defaults to WaitForIdle). */
		[[nodiscard]] virtual FArdaRHIStatus WaitForSubmission(uint64_t Submission)
		{
			(void)Submission;
			return WaitForIdle();
		}

		/** Blocks until all submitted work on this device has retired. */
		[[nodiscard]] virtual FArdaRHIStatus WaitForIdle()
		{
			return FArdaRHIStatus::Unimplemented("WaitForIdle");
		}

		/** Nonblocking completion check for a submission token from this device. */
		[[nodiscard]] virtual TArdaRHIResult<bool> PollSubmission(uint64_t Submission)
		{
			(void)Submission;
			return MakeArdaRHIUnimplemented<bool>("PollSubmission");
		}

		// ================================
		// Maintenance
		// ================================

		/** Reclaims completed transient native resources and deferred deletions. */
		virtual void RunGarbageCollection()
		{
		}

		/** Returns runtime lifetime counters for diagnostics and leak audits. */
		[[nodiscard]] virtual FArdaProviderLifetimeStats GetLifetimeStats() const noexcept
		{
			return {};
		}

		/** Persists any accumulated driver pipeline cache to disk. */
		virtual void FlushPipelineCache() noexcept
		{
		}

	private:
		eastl::function<FArdaProviderObjectResult(const FArdaRHIBufferDesc&, EArdaRHIQueueType)> mBufferAllocator;
	};
}

/** @file ArdaGraphicsRuntimeCommandList.h
 * Unified RHI command recording contract implemented by Graphics Runtime Extensions
 * (Vulkan, Direct3D 12, Unreal RHI, Metal, WebGPU, etc.).
 *
 * Every RHI command defaults to FArdaRHIStatus::Unimplemented(...) so extensions
 * implement the operations they support and automatically mark unimplemented operations
 * as EArdaRHIResult::Unsupported without writing stub boilerplate.
 */
#pragma once

#include "RHI/Providers/ArdaProviderCommandTypes.h"
#include "RHI/Resources/ArdaRHIColor.h"
#include "RHI/Scheduling/ArdaRHIResourceCopies.h"
#include "RHI/Scheduling/ArdaRHITransitions.h"

namespace arda
{
	// ================================
	// Graphics runtime command list interface
	// ================================

	/** Unified RHI command-list contract backed by a Graphics Runtime Extension. */
	class IArdaGraphicsRuntimeCommandList
	{
	public:
		virtual ~IArdaGraphicsRuntimeCommandList() = default;

		// ================================
		// Extensions
		// ================================

		/** Query an optional runtime command-list extension interface by its stable string ID. */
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

		// ================================
		// Recording lifecycle
		// ================================

		/** Native recording state, queried before external compute transitions are emitted. */
		[[nodiscard]] virtual bool IsOpen() const noexcept
		{
			return false;
		}

		/** Opens this command list for recording. */
		[[nodiscard]] virtual FArdaRHIStatus Open()
		{
			return FArdaRHIStatus::Unimplemented("Open");
		}

		/** Closes this command list after recording. */
		[[nodiscard]] virtual FArdaRHIStatus Close()
		{
			return FArdaRHIStatus::Unimplemented("Close");
		}

		/** Resets this command list for reuse. */
		[[nodiscard]] virtual FArdaRHIStatus Reset()
		{
			return FArdaRHIStatus::Unimplemented("Reset");
		}

		// ================================
		// Resource uploads, copies, and resolves
		// ================================

		/** Uploads host bytes directly into a GPU buffer range. */
		[[nodiscard]] virtual FArdaRHIStatus WriteBuffer(const FArdaProviderObjectRef& Buffer,
		    const FArdaRHIBufferDesc& Desc,
		    const void* Data,
		    size_t Size,
		    uint64_t Offset)
		{
			(void)Buffer;
			(void)Desc;
			(void)Data;
			(void)Size;
			(void)Offset;
			return FArdaRHIStatus::Unimplemented("WriteBuffer");
		}

		/** Copies a byte range between two GPU buffers. */
		[[nodiscard]] virtual FArdaRHIStatus CopyBuffer(const FArdaProviderObjectRef& Destination,
		    uint64_t DestinationOffset,
		    const FArdaProviderObjectRef& Source,
		    uint64_t SourceOffset,
		    uint64_t Size)
		{
			(void)Destination;
			(void)DestinationOffset;
			(void)Source;
			(void)SourceOffset;
			(void)Size;
			return FArdaRHIStatus::Unimplemented("CopyBuffer");
		}

		/** Copies a texture region between two GPU textures. */
		[[nodiscard]] virtual FArdaRHIStatus CopyTexture(const FArdaProviderObjectRef& Destination,
		    const FArdaRHITextureDesc& DestinationDesc,
		    const FArdaRHITextureSlice& DestinationSlice,
		    const FArdaProviderObjectRef& Source,
		    const FArdaRHITextureDesc& SourceDesc,
		    const FArdaRHITextureSlice& SourceSlice,
		    const FArdaRHITextureCopyExtent& Extent)
		{
			(void)Destination;
			(void)DestinationDesc;
			(void)DestinationSlice;
			(void)Source;
			(void)SourceDesc;
			(void)SourceSlice;
			(void)Extent;
			return FArdaRHIStatus::Unimplemented("CopyTexture");
		}

		/** Copies a pitched linear buffer region into a texture subresource. */
		[[nodiscard]] virtual FArdaRHIStatus CopyBufferToTexture(const FArdaProviderObjectRef& Destination,
		    const FArdaRHITextureDesc& DestinationDesc,
		    const FArdaRHITextureSlice& DestinationSlice,
		    const FArdaProviderObjectRef& Source,
		    const FArdaRHIBufferDesc& SourceDesc,
		    const FArdaRHITextureBufferLayout& SourceLayout,
		    const FArdaRHITextureCopyExtent& Extent)
		{
			(void)Destination;
			(void)DestinationDesc;
			(void)DestinationSlice;
			(void)Source;
			(void)SourceDesc;
			(void)SourceLayout;
			(void)Extent;
			return FArdaRHIStatus::Unimplemented("CopyBufferToTexture");
		}

		/** Copies a texture subresource into a pitched linear buffer region. */
		[[nodiscard]] virtual FArdaRHIStatus CopyTextureToBuffer(const FArdaProviderObjectRef& Destination,
		    const FArdaRHIBufferDesc& DestinationDesc,
		    const FArdaRHITextureBufferLayout& DestinationLayout,
		    const FArdaProviderObjectRef& Source,
		    const FArdaRHITextureDesc& SourceDesc,
		    const FArdaRHITextureSlice& SourceSlice,
		    const FArdaRHITextureCopyExtent& Extent)
		{
			(void)Destination;
			(void)DestinationDesc;
			(void)DestinationLayout;
			(void)Source;
			(void)SourceDesc;
			(void)SourceSlice;
			(void)Extent;
			return FArdaRHIStatus::Unimplemented("CopyTextureToBuffer");
		}

		/** Resolves a multisampled texture into a single-sampled destination texture. */
		[[nodiscard]] virtual FArdaRHIStatus ResolveTexture(const FArdaProviderObjectRef& Destination,
		    const FArdaRHITextureDesc& DestinationDesc,
		    const FArdaRHITextureSlice& DestinationSlice,
		    const FArdaProviderObjectRef& Source,
		    const FArdaRHITextureDesc& SourceDesc,
		    const FArdaRHITextureSlice& SourceSlice,
		    const FArdaRHITextureCopyExtent& Extent)
		{
			(void)Destination;
			(void)DestinationDesc;
			(void)DestinationSlice;
			(void)Source;
			(void)SourceDesc;
			(void)SourceSlice;
			(void)Extent;
			return FArdaRHIStatus::Unimplemented("ResolveTexture");
		}

		/** Copies a texture subresource into a host-visible staging texture. */
		[[nodiscard]] virtual FArdaRHIStatus CopyTextureToStaging(const FArdaProviderObjectRef& Destination,
		    const FArdaRHIStagingTextureDesc& DestinationDesc,
		    const FArdaRHITextureSlice& DestinationSlice,
		    const FArdaProviderObjectRef& Source,
		    const FArdaRHITextureDesc& SourceDesc,
		    const FArdaRHITextureSlice& SourceSlice,
		    const FArdaRHITextureCopyExtent& Extent)
		{
			(void)Destination;
			(void)DestinationDesc;
			(void)DestinationSlice;
			(void)Source;
			(void)SourceDesc;
			(void)SourceSlice;
			(void)Extent;
			return FArdaRHIStatus::Unimplemented("CopyTextureToStaging");
		}

		/** Copies a host-visible staging texture into a GPU texture subresource. */
		[[nodiscard]] virtual FArdaRHIStatus CopyTextureFromStaging(const FArdaProviderObjectRef& Destination,
		    const FArdaRHITextureDesc& DestinationDesc,
		    const FArdaRHITextureSlice& DestinationSlice,
		    const FArdaProviderObjectRef& Source,
		    const FArdaRHIStagingTextureDesc& SourceDesc,
		    const FArdaRHITextureSlice& SourceSlice,
		    const FArdaRHITextureCopyExtent& Extent)
		{
			(void)Destination;
			(void)DestinationDesc;
			(void)DestinationSlice;
			(void)Source;
			(void)SourceDesc;
			(void)SourceSlice;
			(void)Extent;
			return FArdaRHIStatus::Unimplemented("CopyTextureFromStaging");
		}

		// ================================
		// Resource clears
		// ================================

		/** Clears a float/normalized texture subresource range. */
		[[nodiscard]] virtual FArdaRHIStatus ClearTexture(const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureDesc& Desc,
		    const FArdaRHITextureSubresourceRange& Range,
		    const FArdaRHIColor& Color)
		{
			(void)Texture;
			(void)Desc;
			(void)Range;
			(void)Color;
			return FArdaRHIStatus::Unimplemented("ClearTexture");
		}

		/** Clears an unsigned-integer texture subresource range. */
		[[nodiscard]] virtual FArdaRHIStatus ClearTextureUInt(const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureDesc& Desc,
		    const FArdaRHITextureSubresourceRange& Range,
		    uint32_t Value)
		{
			(void)Texture;
			(void)Desc;
			(void)Range;
			(void)Value;
			return FArdaRHIStatus::Unimplemented("ClearTextureUInt");
		}

		/** Clears a buffer with a 32-bit unsigned value. */
		[[nodiscard]] virtual FArdaRHIStatus ClearBufferUInt(const FArdaProviderObjectRef& Buffer,
		    const FArdaRHIBufferDesc& Desc,
		    uint32_t Value)
		{
			(void)Buffer;
			(void)Desc;
			(void)Value;
			return FArdaRHIStatus::Unimplemented("ClearBufferUInt");
		}

		/** Clears a depth/stencil texture subresource range. */
		[[nodiscard]] virtual FArdaRHIStatus ClearDepthStencilTexture(const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureDesc& Desc,
		    const FArdaRHITextureSubresourceRange& Range,
		    bool bClearDepth,
		    float Depth,
		    bool bClearStencil,
		    uint8_t Stencil)
		{
			(void)Texture;
			(void)Desc;
			(void)Range;
			(void)bClearDepth;
			(void)Depth;
			(void)bClearStencil;
			(void)Stencil;
			return FArdaRHIStatus::Unimplemented("ClearDepthStencilTexture");
		}

		// ================================
		// Resource states and barriers
		// ================================

		/** Sets a texture subresource range's resource state. */
		[[nodiscard]] virtual FArdaRHIStatus SetTextureState(const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureDesc& Desc,
		    const FArdaRHITextureSubresourceRange& Range,
		    EArdaRHIResourceState State)
		{
			(void)Texture;
			(void)Desc;
			(void)Range;
			(void)State;
			return FArdaRHIStatus::Unimplemented("SetTextureState");
		}

		/** Sets a buffer's resource state. */
		[[nodiscard]] virtual FArdaRHIStatus SetBufferState(const FArdaProviderObjectRef& Buffer,
		    const FArdaRHIBufferDesc& Desc,
		    EArdaRHIResourceState State)
		{
			(void)Buffer;
			(void)Desc;
			(void)State;
			return FArdaRHIStatus::Unimplemented("SetBufferState");
		}

		/** Transitions a texture with explicit before/after states. */
		[[nodiscard]] virtual FArdaRHIStatus TransitionTexture(const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureDesc& Desc,
		    const FArdaRHITextureTransitionDesc& Transition)
		{
			(void)Texture;
			(void)Desc;
			(void)Transition;
			return FArdaRHIStatus::Unimplemented("TransitionTexture");
		}

		/** Transitions a buffer with explicit before/after states. */
		[[nodiscard]] virtual FArdaRHIStatus TransitionBuffer(const FArdaProviderObjectRef& Buffer,
		    const FArdaRHIBufferDesc& Desc,
		    const FArdaRHIBufferTransitionDesc& Transition)
		{
			(void)Buffer;
			(void)Desc;
			(void)Transition;
			return FArdaRHIStatus::Unimplemented("TransitionBuffer");
		}

		/** Toggles automatic barrier insertion inside the runtime command list. */
		virtual void SetAutomaticBarriers(bool bEnabled)
		{
			(void)bEnabled;
		}

		/** Seeds tracked state for a texture subresource range without emitting a barrier. */
		[[nodiscard]] virtual FArdaRHIStatus BeginTrackingTextureState(const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureDesc& Desc,
		    const FArdaRHITextureSubresourceRange& Range,
		    EArdaRHIResourceState State)
		{
			(void)Texture;
			(void)Desc;
			(void)Range;
			(void)State;
			return FArdaRHIStatus::Unimplemented("BeginTrackingTextureState");
		}

		/** Seeds tracked state for a buffer without emitting a barrier. */
		[[nodiscard]] virtual FArdaRHIStatus BeginTrackingBufferState(const FArdaProviderObjectRef& Buffer,
		    const FArdaRHIBufferDesc& Desc,
		    EArdaRHIResourceState State)
		{
			(void)Buffer;
			(void)Desc;
			(void)State;
			return FArdaRHIStatus::Unimplemented("BeginTrackingBufferState");
		}

		/** Queries the currently tracked native state of a texture subresource range. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHINativeResourceState> QueryTextureState(
		    const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureDesc& Desc,
		    const FArdaRHITextureSubresourceRange& Range) const
		{
			(void)Texture;
			(void)Desc;
			(void)Range;
			return MakeArdaRHIUnimplemented<FArdaRHINativeResourceState>("QueryTextureState");
		}

		/** Queries the currently tracked native state of a buffer. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHINativeResourceState> QueryBufferState(
		    const FArdaProviderObjectRef& Buffer,
		    const FArdaRHIBufferDesc& Desc) const
		{
			(void)Buffer;
			(void)Desc;
			return MakeArdaRHIUnimplemented<FArdaRHINativeResourceState>("QueryBufferState");
		}

		/** Enables or disables automatic UAV barriers for a texture. */
		[[nodiscard]] virtual FArdaRHIStatus SetUAVBarriersForTexture(const FArdaProviderObjectRef& Texture,
		    bool bEnabled)
		{
			(void)Texture;
			(void)bEnabled;
			return FArdaRHIStatus::Unimplemented("SetUAVBarriersForTexture");
		}

		/** Enables or disables automatic UAV barriers for a buffer. */
		[[nodiscard]] virtual FArdaRHIStatus SetUAVBarriersForBuffer(const FArdaProviderObjectRef& Buffer,
		    bool bEnabled)
		{
			(void)Buffer;
			(void)bEnabled;
			return FArdaRHIStatus::Unimplemented("SetUAVBarriersForBuffer");
		}

		/** Flushes pending queued barriers onto the native command list. */
		virtual void CommitBarriers()
		{
		}

		/** Emits a memory aliasing barrier between two aliased placed resources. */
		[[nodiscard]] virtual FArdaRHIStatus AliasingBarrier(const FArdaProviderObjectRef& ResourceBefore,
		    const FArdaProviderObjectRef& ResourceAfter)
		{
			(void)ResourceBefore;
			(void)ResourceAfter;
			return FArdaRHIStatus::Unimplemented("AliasingBarrier");
		}

		// ================================
		// Pipeline state and push constants
		// ================================

		/** Binds a graphics pipeline, framebuffer, vertex/index buffers, viewports, and descriptor sets. */
		[[nodiscard]] virtual FArdaRHIStatus SetGraphicsState(const FArdaProviderGraphicsState& State)
		{
			(void)State;
			return FArdaRHIStatus::Unimplemented("SetGraphicsState");
		}

		/** Binds a compute pipeline and descriptor sets. */
		[[nodiscard]] virtual FArdaRHIStatus SetComputeState(const FArdaProviderComputeState& State)
		{
			(void)State;
			return FArdaRHIStatus::Unimplemented("SetComputeState");
		}

		/** Binds a meshlet pipeline and descriptor sets. */
		[[nodiscard]] virtual FArdaRHIStatus SetMeshletState(const FArdaProviderMeshletState& State)
		{
			(void)State;
			return FArdaRHIStatus::Unimplemented("SetMeshletState");
		}

		/** Binds a ray-tracing pipeline, shader table, and descriptor sets. */
		[[nodiscard]] virtual FArdaRHIStatus SetRayTracingState(const FArdaProviderRayTracingState& State)
		{
			(void)State;
			return FArdaRHIStatus::Unimplemented("SetRayTracingState");
		}

		/** Updates inline push/root constants for the bound pipeline. */
		[[nodiscard]] virtual FArdaRHIStatus SetPushConstants(const void* Data, size_t Size)
		{
			(void)Data;
			(void)Size;
			return FArdaRHIStatus::Unimplemented("SetPushConstants");
		}

		// ================================
		// Draws and dispatches
		// ================================

		/** Records a non-indexed draw call. */
		[[nodiscard]] virtual FArdaRHIStatus Draw(const FArdaRHIDrawArguments& Arguments)
		{
			(void)Arguments;
			return FArdaRHIStatus::Unimplemented("Draw");
		}

		/** Records an indexed draw call. */
		[[nodiscard]] virtual FArdaRHIStatus DrawIndexed(const FArdaRHIDrawArguments& Arguments)
		{
			(void)Arguments;
			return FArdaRHIStatus::Unimplemented("DrawIndexed");
		}

		/** Records an indirect non-indexed draw call. */
		[[nodiscard]] virtual FArdaRHIStatus DrawIndirect(const FArdaProviderObjectRef& Arguments,
		    uint64_t Offset,
		    uint32_t DrawCount,
		    uint32_t Stride)
		{
			(void)Arguments;
			(void)Offset;
			(void)DrawCount;
			(void)Stride;
			return FArdaRHIStatus::Unimplemented("DrawIndirect");
		}

		/** Records an indirect indexed draw call. */
		[[nodiscard]] virtual FArdaRHIStatus DrawIndexedIndirect(const FArdaProviderObjectRef& Arguments,
		    uint64_t Offset,
		    uint32_t DrawCount,
		    uint32_t Stride)
		{
			(void)Arguments;
			(void)Offset;
			(void)DrawCount;
			(void)Stride;
			return FArdaRHIStatus::Unimplemented("DrawIndexedIndirect");
		}

		/** Records a compute dispatch. */
		[[nodiscard]] virtual FArdaRHIStatus Dispatch(uint32_t GroupsX, uint32_t GroupsY, uint32_t GroupsZ)
		{
			(void)GroupsX;
			(void)GroupsY;
			(void)GroupsZ;
			return FArdaRHIStatus::Unimplemented("Dispatch");
		}

		/** Records an indirect compute dispatch. */
		[[nodiscard]] virtual FArdaRHIStatus DispatchIndirect(const FArdaProviderObjectRef& Arguments, uint64_t Offset)
		{
			(void)Arguments;
			(void)Offset;
			return FArdaRHIStatus::Unimplemented("DispatchIndirect");
		}

		/** Records a mesh-shader dispatch. */
		[[nodiscard]] virtual FArdaRHIStatus DispatchMesh(uint32_t GroupsX, uint32_t GroupsY, uint32_t GroupsZ)
		{
			(void)GroupsX;
			(void)GroupsY;
			(void)GroupsZ;
			return FArdaRHIStatus::Unimplemented("DispatchMesh");
		}

		/** Records a ray-tracing dispatch. */
		[[nodiscard]] virtual FArdaRHIStatus DispatchRays(uint32_t Width, uint32_t Height, uint32_t Depth)
		{
			(void)Width;
			(void)Height;
			(void)Depth;
			return FArdaRHIStatus::Unimplemented("DispatchRays");
		}

		/** Records an indirect ray-tracing dispatch. */
		[[nodiscard]] virtual FArdaRHIStatus DispatchRaysIndirect(const FArdaProviderObjectRef& Arguments,
		    uint64_t Offset)
		{
			(void)Arguments;
			(void)Offset;
			return FArdaRHIStatus::Unimplemented("DispatchRaysIndirect");
		}

		/** Records a work-graph dispatch. */
		[[nodiscard]] virtual FArdaRHIStatus DispatchWorkGraph(const FArdaProviderObjectRef& Pipeline,
		    const void* InputRecords,
		    uint32_t RecordCount,
		    uint32_t RecordStride,
		    const eastl::vector<FArdaProviderObjectRef>& Bindings)
		{
			(void)Pipeline;
			(void)InputRecords;
			(void)RecordCount;
			(void)RecordStride;
			(void)Bindings;
			return FArdaRHIStatus::Unimplemented("DispatchWorkGraph");
		}

		// ================================
		// Sampler feedback
		// ================================

		/** Clears a sampler-feedback texture. */
		[[nodiscard]] virtual FArdaRHIStatus ClearSamplerFeedbackTexture(const FArdaProviderObjectRef& Feedback)
		{
			(void)Feedback;
			return FArdaRHIStatus::Unimplemented("ClearSamplerFeedbackTexture");
		}

		/** Decodes a sampler-feedback texture into a destination mip-level buffer. */
		[[nodiscard]] virtual FArdaRHIStatus DecodeSamplerFeedbackTexture(const FArdaProviderObjectRef& Destination,
		    const FArdaRHITextureDesc& DestinationDesc,
		    const FArdaProviderObjectRef& Source,
		    EArdaRHIFormat TargetFormat)
		{
			(void)Destination;
			(void)DestinationDesc;
			(void)Source;
			(void)TargetFormat;
			return FArdaRHIStatus::Unimplemented("DecodeSamplerFeedbackTexture");
		}

		/** Transitions a sampler-feedback texture's state. */
		[[nodiscard]] virtual FArdaRHIStatus SetSamplerFeedbackTextureState(const FArdaProviderObjectRef& Feedback,
		    EArdaRHIResourceState State)
		{
			(void)Feedback;
			(void)State;
			return FArdaRHIStatus::Unimplemented("SetSamplerFeedbackTextureState");
		}

		/** Queries a sampler-feedback texture's tracked state. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHINativeResourceState> QuerySamplerFeedbackTextureState(
		    const FArdaProviderObjectRef& Feedback) const
		{
			(void)Feedback;
			return MakeArdaRHIUnimplemented<FArdaRHINativeResourceState>("QuerySamplerFeedbackTextureState");
		}

		// ================================
		// Acceleration structure states and builds
		// ================================

		/** Transitions an acceleration structure's resource state. */
		[[nodiscard]] virtual FArdaRHIStatus SetAccelStructState(const FArdaProviderObjectRef& AccelStruct,
		    EArdaRHIResourceState State)
		{
			(void)AccelStruct;
			(void)State;
			return FArdaRHIStatus::Unimplemented("SetAccelStructState");
		}

		/** Queries an acceleration structure's tracked resource state. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHINativeResourceState> QueryAccelStructState(
		    const FArdaProviderObjectRef& AccelStruct) const
		{
			(void)AccelStruct;
			return MakeArdaRHIUnimplemented<FArdaRHINativeResourceState>("QueryAccelStructState");
		}

		/** Builds a bottom-level acceleration structure. */
		[[nodiscard]] virtual FArdaRHIStatus BuildBottomLevelAccelStruct(const FArdaProviderObjectRef& AccelStruct,
		    const eastl::vector<FArdaProviderRayTracingGeometry>& Geometries,
		    EArdaRHIAccelStructBuildFlags Flags)
		{
			(void)AccelStruct;
			(void)Geometries;
			(void)Flags;
			return FArdaRHIStatus::Unimplemented("BuildBottomLevelAccelStruct");
		}

		/** Builds a top-level acceleration structure from host instance descriptors. */
		[[nodiscard]] virtual FArdaRHIStatus BuildTopLevelAccelStruct(const FArdaProviderObjectRef& AccelStruct,
		    const eastl::vector<FArdaProviderRayTracingInstance>& Instances,
		    EArdaRHIAccelStructBuildFlags Flags)
		{
			(void)AccelStruct;
			(void)Instances;
			(void)Flags;
			return FArdaRHIStatus::Unimplemented("BuildTopLevelAccelStruct");
		}

		/** Builds a top-level acceleration structure from a GPU instance buffer. */
		[[nodiscard]] virtual FArdaRHIStatus BuildTopLevelAccelStructFromBuffer(
		    const FArdaProviderObjectRef& AccelStruct,
		    const FArdaProviderObjectRef& InstanceBuffer,
		    uint64_t Offset,
		    size_t InstanceCount,
		    EArdaRHIAccelStructBuildFlags Flags)
		{
			(void)AccelStruct;
			(void)InstanceBuffer;
			(void)Offset;
			(void)InstanceCount;
			(void)Flags;
			return FArdaRHIStatus::Unimplemented("BuildTopLevelAccelStructFromBuffer");
		}

		/** Clones an acceleration structure to a same-kind destination. */
		[[nodiscard]] virtual FArdaRHIStatus CopyAccelStruct(const FArdaProviderObjectRef& Destination,
		    const FArdaProviderObjectRef& Source)
		{
			(void)Destination;
			(void)Source;
			return FArdaRHIStatus::Unimplemented("CopyAccelStruct");
		}

		/** Compacts an acceleration structure into a smaller destination allocation. */
		[[nodiscard]] virtual FArdaRHIStatus CompactAccelStruct(const FArdaProviderObjectRef& Destination,
		    const FArdaProviderObjectRef& Source)
		{
			(void)Destination;
			(void)Source;
			return FArdaRHIStatus::Unimplemented("CompactAccelStruct");
		}

		// ================================
		// Opacity micromaps
		// ================================

		/** Builds an opacity micromap. */
		[[nodiscard]] virtual FArdaRHIStatus BuildOpacityMicromap(const FArdaProviderObjectRef& Micromap)
		{
			(void)Micromap;
			return FArdaRHIStatus::Unimplemented("BuildOpacityMicromap");
		}

		/** Compacts an opacity micromap. */
		[[nodiscard]] virtual FArdaRHIStatus CompactOpacityMicromap(const FArdaProviderObjectRef& Destination,
		    const FArdaProviderObjectRef& Source)
		{
			(void)Destination;
			(void)Source;
			return FArdaRHIStatus::Unimplemented("CompactOpacityMicromap");
		}

		/** Queries an opacity micromap's tracked resource state. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaRHINativeResourceState> QueryOpacityMicromapState(
		    const FArdaProviderObjectRef& Micromap) const
		{
			(void)Micromap;
			return MakeArdaRHIUnimplemented<FArdaRHINativeResourceState>("QueryOpacityMicromapState");
		}

		// ================================
		// Timer queries
		// ================================

		/** Records the start timestamp for a runtime timer query. */
		[[nodiscard]] virtual FArdaRHIStatus BeginTimerQuery(const FArdaProviderObjectRef& Query)
		{
			(void)Query;
			return FArdaRHIStatus::Unimplemented("BeginTimerQuery");
		}

		/** Records the end timestamp and result resolve for a timer query. */
		[[nodiscard]] virtual FArdaRHIStatus EndTimerQuery(const FArdaProviderObjectRef& Query)
		{
			(void)Query;
			return FArdaRHIStatus::Unimplemented("EndTimerQuery");
		}

		// ================================
		// Debug markers
		// ================================

		/** Begins a scoped GPU debug marker region. */
		virtual void BeginMarker(const char* Name)
		{
			(void)Name;
		}

		/** Ends the current scoped GPU debug marker region. */
		virtual void EndMarker()
		{
		}
	};
}

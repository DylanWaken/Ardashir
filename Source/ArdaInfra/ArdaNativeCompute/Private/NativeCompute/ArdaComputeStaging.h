/** @file ArdaComputeStaging.h
 * Host-owned generic resource staging, barrier transition, and overlap validation engine
 * shared by all Runtime Extensions (both C-ABI dynamic DLLs and in-process C++ runtimes).
 */
#pragma once

#include "NativeCompute/ArdaComputeRuntimeExtension.h"
#include "NativeCompute/ArdaComputeTypes.h"
#include "RHI/Scheduling/ArdaRHIResourceCopies.h"

#include <EASTL/functional.h>
#include <EASTL/string.h>
#include <EASTL/vector.h>

namespace arda
{
	/** Callback allocating one runtime-compatible staging resource view for a graphics slot. */
	using FArdaComputeStagingAllocatorFn = eastl::function<TArdaRHIResult<FArdaComputeResourceView>(
	    const FArdaComputeResourceSlot& NativeSlot,
	    const FArdaComputeResourceView& GraphicsView)>;

	/** Returns the effective graphics RHI state for SlotIndex (defaults to UnorderedAccess). */
	[[nodiscard]] inline EArdaRHIResourceState ResolveArdaComputeGraphicsState(
	    const eastl::vector<EArdaRHIResourceState>& GraphicsStates,
	    size_t SlotIndex) noexcept
	{
		if (SlotIndex < GraphicsStates.size() && GraphicsStates[SlotIndex] != EArdaRHIResourceState::Unknown)
		{
			return GraphicsStates[SlotIndex];
		}
		return EArdaRHIResourceState::UnorderedAccess;
	}

	/** Builds a single-mip subresource range spanning all array slices and plane 0 of Texture. */
	[[nodiscard]] inline FArdaRHITextureSubresourceRange MakeArdaComputeMipRange(uint32_t MipLevel) noexcept
	{
		FArdaRHITextureSubresourceRange Range;
		Range.mBaseMipLevel = MipLevel;
		Range.mMipLevelCount = 1;
		Range.mBaseArraySlice = 0;
		Range.mArraySliceCount = ArdaRHIAllSubresources;
		Range.mBasePlane = 0;
		Range.mPlaneCount = 1;
		return Range;
	}

	/** Records a buffer or single-mip texture state transition on Commands. */
	[[nodiscard]] inline FArdaRHIStatus TransitionArdaComputeResource(IArdaRHICommandList& Commands,
	    IArdaRHIResource* Resource,
	    uint32_t MipLevel,
	    EArdaRHIResourceState TargetState)
	{
		if (!Resource || TargetState == EArdaRHIResourceState::Unknown)
		{
			return {};
		}
		if (auto* Buffer = Resource->AsBuffer())
		{
			return Commands.SetBufferState(*Buffer, TargetState);
		}
		if (auto* Texture = Resource->AsTexture())
		{
			return Commands.SetTextureState(*Texture, MakeArdaComputeMipRange(MipLevel), TargetState);
		}
		return {};
	}

	/** Returns true if two graphics resource views overlap on the same underlying GPU allocation. */
	[[nodiscard]] inline bool DoArdaComputeViewsOverlap(const FArdaComputeResourceView& A,
	    const FArdaComputeResourceView& B) noexcept
	{
		if (!A.mResource || !B.mResource)
		{
			return false;
		}
		if (const auto* BufA = A.mResource->AsBuffer())
		{
			const auto* BufB = B.mResource->AsBuffer();
			if (!BufB)
			{
				return false;
			}
			const void* IdA = BufA->GetPhysicalIdentity();
			const void* IdB = BufB->GetPhysicalIdentity();
			if (IdA != IdB && BufA != BufB)
			{
				return false;
			}
			const FArdaRHIBufferRange RangeA = A.mBufferRange.Resolve(BufA->GetDesc());
			const FArdaRHIBufferRange RangeB = B.mBufferRange.Resolve(BufB->GetDesc());
			const uint64_t EndA = RangeA.mByteOffset + RangeA.mByteSize;
			const uint64_t EndB = RangeB.mByteOffset + RangeB.mByteSize;
			return RangeA.mByteOffset < EndB && RangeB.mByteOffset < EndA;
		}
		if (const auto* TexA = A.mResource->AsTexture())
		{
			const auto* TexB = B.mResource->AsTexture();
			if (!TexB)
			{
				return false;
			}
			const void* IdA = TexA->GetPhysicalIdentity();
			const void* IdB = TexB->GetPhysicalIdentity();
			if (IdA != IdB && TexA != TexB)
			{
				return false;
			}
			return A.mMipLevel == B.mMipLevel;
		}
		return A.mResource.Get() == B.mResource.Get();
	}

	/** Prepares direct-only ingress/egress transitions (rejects any slot requiring staging/conversion). */
	[[nodiscard]] inline FArdaRHIStatus PrepareArdaComputeDirectResources(
	    const FArdaComputeConversionContext& Context,
	    FArdaComputeConversion& Conversion)
	{
		if (!Context.mContext.mDevice)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Compute context requires a valid device.");
		}
		const size_t SlotCount = Context.mGraphicsSlots.size();
		if (Context.mNativeSlots.size() != SlotCount || Context.mGraphics.mResources.size() != SlotCount)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Resource view count does not match declared operand slots.");
		}

		struct FArdaDirectTransitionEntry
		{
			FArdaRHIResourceRef mResource;
			uint32_t mMipLevel = 0;
			EArdaRHIResourceState mNativeState = EArdaRHIResourceState::UnorderedAccess;
			EArdaRHIResourceState mGraphicsState = EArdaRHIResourceState::UnorderedAccess;
		};

		eastl::vector<FArdaDirectTransitionEntry> Entries;
		Entries.reserve(SlotCount);

		Conversion.mNative = Context.mGraphics;
		for (size_t Index = 0; Index < SlotCount; ++Index)
		{
			const auto& NativeSlot = Context.mNativeSlots[Index];
			const auto& GraphicsView = Context.mGraphics.mResources[Index];
			const auto Handoff = Context.mRuntime.QueryHandoff(Context.mContext, NativeSlot, GraphicsView);
			if (!Handoff)
			{
				return Handoff.mStatus;
			}
			if (Handoff.mValue.mKind != EArdaComputeHandoff::Direct)
			{
				eastl::string Message = "Resource slot '";
				Message += NativeSlot.mName;
				Message += "' cannot be handed off directly to runtime '";
				Message += Context.mRuntime.GetDesc().mRuntimeId;
				Message += "'.";
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Message.c_str());
			}

			if (GraphicsView.mResource)
			{
				const EArdaRHIResourceState RequiredState = Handoff.mValue.mRequiredState != EArdaRHIResourceState::Unknown
				    ? Handoff.mValue.mRequiredState
				    : EArdaRHIResourceState::UnorderedAccess;
				const EArdaRHIResourceState GraphicsState =
				    ResolveArdaComputeGraphicsState(Conversion.mGraphicsStates, Index);
				Entries.push_back({GraphicsView.mResource, GraphicsView.mMipLevel, RequiredState, GraphicsState});
			}
		}

		if (!Entries.empty())
		{
			Conversion.mBeforeNative.push_back(MakeArdaComputeWork(
			    [Entries](IArdaRHICommandList& Commands) -> FArdaRHIStatus
			    {
				    for (const auto& Entry : Entries)
				    {
					    if (const auto Status = TransitionArdaComputeResource(
					            Commands, Entry.mResource.Get(), Entry.mMipLevel, Entry.mNativeState);
					        !Status)
					    {
						    return Status;
					    }
				    }
				    Commands.CommitBarriers();
				    return {};
			    }));

			Conversion.mAfterNative.push_back(MakeArdaComputeWork(
			    [Entries](IArdaRHICommandList& Commands) -> FArdaRHIStatus
			    {
				    for (const auto& Entry : Entries)
				    {
					    if (const auto Status = TransitionArdaComputeResource(
					            Commands, Entry.mResource.Get(), Entry.mMipLevel, Entry.mGraphicsState);
					        !Status)
					    {
						    return Status;
					    }
				    }
				    Commands.CommitBarriers();
				    return {};
			    }));
		}

		return {};
	}

	/**
	 * Generic host-owned ingress staging and barrier preparation.
	 * Uses Runtime::QueryHandoff to keep compatible resources zero-copy and invokes
	 * AllocateStaging only for slots requiring conversion/staging.
	 */
	[[nodiscard]] inline FArdaRHIStatus PrepareArdaComputeStagedIngress(
	    const FArdaComputeConversionContext& Context,
	    FArdaComputeConversion& Conversion,
	    const FArdaComputeStagingAllocatorFn& AllocateStaging)
	{
		if (!Context.mContext.mDevice)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Compute context requires a valid device.");
		}
		const size_t SlotCount = Context.mGraphicsSlots.size();
		if (Context.mNativeSlots.size() != SlotCount || Context.mGraphics.mResources.size() != SlotCount)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Resource view count does not match declared operand slots.");
		}

		struct FArdaIngressEntry
		{
			FArdaRHIResourceRef mGraphicsResource;
			FArdaRHIResourceRef mNativeResource;
			FArdaRHIBufferRange mGraphicsRange;
			FArdaRHIBufferRange mNativeRange;
			uint32_t mGraphicsMip = 0;
			uint32_t mNativeMip = 0;
			EArdaComputeAccess mAccess = EArdaComputeAccess::Read;
			EArdaRHIResourceState mNativeState = EArdaRHIResourceState::UnorderedAccess;
			bool mbStaged = false;
			bool mbTextureToBuffer = false;
			FArdaRHITextureBufferFootprint mFootprint;
		};

		eastl::vector<FArdaIngressEntry> Entries;
		Entries.reserve(SlotCount);

		Conversion.mNative = Context.mGraphics;
		for (size_t Index = 0; Index < SlotCount; ++Index)
		{
			const auto& GraphicsSlot = Context.mGraphicsSlots[Index];
			const auto& NativeSlot = Context.mNativeSlots[Index];
			const auto& GraphicsView = Context.mGraphics.mResources[Index];

			const auto Handoff = Context.mRuntime.QueryHandoff(Context.mContext, NativeSlot, GraphicsView);
			if (!Handoff)
			{
				return Handoff.mStatus;
			}
			if (Handoff.mValue.mKind == EArdaComputeHandoff::Unsupported)
			{
				eastl::string Message = "Resource slot '";
				Message += NativeSlot.mName;
				Message += "' is unsupported by runtime '";
				Message += Context.mRuntime.GetDesc().mRuntimeId;
				Message += "'.";
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Message.c_str());
			}

			if (Handoff.mValue.mKind == EArdaComputeHandoff::Direct)
			{
				if (GraphicsView.mResource)
				{
					FArdaIngressEntry Entry;
					Entry.mGraphicsResource = GraphicsView.mResource;
					Entry.mNativeResource = GraphicsView.mResource;
					Entry.mGraphicsMip = GraphicsView.mMipLevel;
					Entry.mNativeMip = GraphicsView.mMipLevel;
					Entry.mAccess = GraphicsSlot.mAccess;
					Entry.mNativeState = Handoff.mValue.mRequiredState != EArdaRHIResourceState::Unknown
					    ? Handoff.mValue.mRequiredState
					    : EArdaRHIResourceState::UnorderedAccess;
					Entry.mbStaged = false;
					Entries.push_back(eastl::move(Entry));
				}
				continue;
			}

			// ConversionRequired: allocate a runtime-compatible staging resource.
			if (!AllocateStaging)
			{
				eastl::string Message = "Resource slot '";
				Message += NativeSlot.mName;
				Message += "' requires staging for runtime '";
				Message += Context.mRuntime.GetDesc().mRuntimeId;
				Message += "', but this runtime does not provide default staging allocation.";
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Message.c_str());
			}

			auto StagedResult = AllocateStaging(NativeSlot, GraphicsView);
			if (!StagedResult)
			{
				return StagedResult.mStatus;
			}

			const auto StagedHandoff = Context.mRuntime.QueryHandoff(Context.mContext, NativeSlot, StagedResult.mValue);
			if (!StagedHandoff)
			{
				return StagedHandoff.mStatus;
			}
			if (StagedHandoff.mValue.mKind != EArdaComputeHandoff::Direct)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
				    "Allocated runtime staging resource is not directly usable by its runtime.");
			}

			FArdaIngressEntry Entry;
			Entry.mGraphicsResource = GraphicsView.mResource;
			Entry.mNativeResource = StagedResult.mValue.mResource;
			Entry.mGraphicsRange = GraphicsView.mBufferRange;
			Entry.mNativeRange = StagedResult.mValue.mBufferRange;
			Entry.mGraphicsMip = GraphicsView.mMipLevel;
			Entry.mNativeMip = StagedResult.mValue.mMipLevel;
			Entry.mAccess = GraphicsSlot.mAccess;
			Entry.mNativeState = StagedHandoff.mValue.mRequiredState != EArdaRHIResourceState::Unknown
			    ? StagedHandoff.mValue.mRequiredState
			    : EArdaRHIResourceState::UnorderedAccess;
			Entry.mbStaged = true;

			if (GraphicsView.mResource && StagedResult.mValue.mResource)
			{
				const auto* SrcTex = GraphicsView.mResource->AsTexture();
				const auto* DstBuf = StagedResult.mValue.mResource->AsBuffer();
				if (SrcTex && DstBuf)
				{
					if (SrcTex->GetDesc().mArraySize > 1)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
						    "Default texture-to-linear-buffer staging supports only single-slice textures.");
					}
					FArdaRHITextureSlice Slice;
					Slice.mMipLevel = GraphicsView.mMipLevel;
					auto Footprint = GetArdaRHITextureBufferFootprint(SrcTex->GetDesc(), Slice);
					if (!Footprint)
					{
						return Footprint.mStatus;
					}
					if (DstBuf->GetDesc().mByteSize < Footprint.mValue.mByteSize)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "Allocated texture staging buffer is smaller than the texture mip footprint.");
					}
					Entry.mbTextureToBuffer = true;
					Entry.mFootprint = Footprint.mValue;
				}
			}

			Conversion.mNative.mResources[Index] = eastl::move(StagedResult.mValue);
			Entries.push_back(eastl::move(Entry));
		}

		// Reject overlapping graphics aliases when staging is involved with writes.
		for (size_t I = 0; I < SlotCount; ++I)
		{
			const bool bStagedI = Conversion.mNative.mResources[I].mResource.Get() !=
			    Context.mGraphics.mResources[I].mResource.Get();
			const bool bWritesI = Context.mGraphicsSlots[I].mAccess != EArdaComputeAccess::Read;
			for (size_t J = I + 1; J < SlotCount; ++J)
			{
				const bool bStagedJ = Conversion.mNative.mResources[J].mResource.Get() !=
				    Context.mGraphics.mResources[J].mResource.Get();
				const bool bWritesJ = Context.mGraphicsSlots[J].mAccess != EArdaComputeAccess::Read;
				if ((bStagedI || bStagedJ) && (bWritesI || bWritesJ) &&
				    DoArdaComputeViewsOverlap(Context.mGraphics.mResources[I], Context.mGraphics.mResources[J]))
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Overlapping graphics resources cannot be staged concurrently with write access.");
				}
			}
		}

		if (!Entries.empty())
		{
			Conversion.mBeforeNative.push_back(MakeArdaComputeWork(
			    [Entries](IArdaRHICommandList& Commands) -> FArdaRHIStatus
			    {
				    // Step 1: perform any staged read/read-write ingress copies.
				    bool bHasCopy = false;
				    for (const auto& Entry : Entries)
				    {
					    if (Entry.mbStaged && Entry.mAccess != EArdaComputeAccess::Write &&
					        Entry.mGraphicsResource && Entry.mNativeResource)
					    {
						    if (const auto Status = TransitionArdaComputeResource(
						            Commands, Entry.mGraphicsResource.Get(), Entry.mGraphicsMip,
						            EArdaRHIResourceState::CopySource);
						        !Status)
						    {
							    return Status;
						    }
						    if (const auto Status = TransitionArdaComputeResource(
						            Commands, Entry.mNativeResource.Get(), Entry.mNativeMip,
						            EArdaRHIResourceState::CopyDest);
						        !Status)
						    {
							    return Status;
						    }
						    bHasCopy = true;
					    }
				    }
				    if (bHasCopy)
				    {
					    Commands.CommitBarriers();
					    for (const auto& Entry : Entries)
					    {
						    if (!Entry.mbStaged || Entry.mAccess == EArdaComputeAccess::Write ||
						        !Entry.mGraphicsResource || !Entry.mNativeResource)
						    {
							    continue;
						    }
						    if (auto* SrcBuf = Entry.mGraphicsResource->AsBuffer())
						    {
							    auto* DstBuf = Entry.mNativeResource->AsBuffer();
							    if (!DstBuf)
							    {
								    return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
								        "Cannot stage buffer into non-buffer resource.");
							    }
							    const FArdaRHIBufferRange SrcRange = Entry.mGraphicsRange.Resolve(SrcBuf->GetDesc());
							    if (const auto Status = Commands.CopyBuffer(
							            *DstBuf, Entry.mNativeRange.mByteOffset, *SrcBuf, SrcRange.mByteOffset,
							            SrcRange.mByteSize);
							        !Status)
							    {
								    return Status;
							    }
						    }
						    else if (auto* SrcTex = Entry.mGraphicsResource->AsTexture())
						    {
							    if (Entry.mbTextureToBuffer)
							    {
								    auto* DstBuf = Entry.mNativeResource->AsBuffer();
								    FArdaRHITextureSlice Slice;
								    Slice.mMipLevel = Entry.mGraphicsMip;
								    if (const auto Status =
								            Commands.CopyTextureToBuffer(*DstBuf, Entry.mFootprint.mLayout, *SrcTex, Slice);
								        !Status)
								    {
									    return Status;
								    }
							    }
							    else if (auto* DstTex = Entry.mNativeResource->AsTexture())
							    {
								    const uint32_t ArraySize = SrcTex->GetDesc().mArraySize;
								    for (uint32_t Layer = 0; Layer < ArraySize; ++Layer)
								    {
									    FArdaRHITextureSlice SrcSlice;
									    SrcSlice.mMipLevel = Entry.mGraphicsMip;
									    SrcSlice.mArraySlice = Layer;
									    FArdaRHITextureSlice DstSlice;
									    DstSlice.mMipLevel = Entry.mNativeMip;
									    DstSlice.mArraySlice = Layer;
									    if (const auto Status =
									            Commands.CopyTexture(*DstTex, DstSlice, *SrcTex, SrcSlice);
									        !Status)
									    {
										    return Status;
									    }
								    }
							    }
						    }
					    }
				    }

				    // Step 2: transition all native resources to their required runtime entry states.
				    for (const auto& Entry : Entries)
				    {
					    if (const auto Status = TransitionArdaComputeResource(
					            Commands, Entry.mNativeResource.Get(), Entry.mNativeMip, Entry.mNativeState);
					        !Status)
					    {
						    return Status;
					    }
				    }
				    Commands.CommitBarriers();
				    return {};
			    }));
		}

		return {};
	}

	/**
	 * Generic host-owned egress copy-back and graphics-state restoration.
	 * Automatically copies back any staged resource with Write or ReadWrite access
	 * and restores every graphics resource to its declared graphics state.
	 */
	[[nodiscard]] inline FArdaRHIStatus PrepareArdaComputeStagedEgress(
	    const FArdaComputeConversionContext& Context,
	    FArdaComputeConversion& Conversion)
	{
		const size_t SlotCount = Context.mGraphicsSlots.size();
		if (Conversion.mNative.mResources.size() != SlotCount || Context.mGraphics.mResources.size() != SlotCount)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Native resource view count does not match graphics resource slots.");
		}

		struct FArdaEgressEntry
		{
			FArdaRHIResourceRef mGraphicsResource;
			FArdaRHIResourceRef mNativeResource;
			FArdaRHIBufferRange mGraphicsRange;
			FArdaRHIBufferRange mNativeRange;
			uint32_t mGraphicsMip = 0;
			uint32_t mNativeMip = 0;
			EArdaComputeAccess mAccess = EArdaComputeAccess::Read;
			EArdaRHIResourceState mGraphicsState = EArdaRHIResourceState::UnorderedAccess;
			bool mbStaged = false;
			bool mbBufferToTexture = false;
			FArdaRHITextureBufferFootprint mFootprint;
		};

		eastl::vector<FArdaEgressEntry> Entries;
		Entries.reserve(SlotCount);

		for (size_t Index = 0; Index < SlotCount; ++Index)
		{
			const auto& GraphicsSlot = Context.mGraphicsSlots[Index];
			const auto& GraphicsView = Context.mGraphics.mResources[Index];
			const auto& NativeView = Conversion.mNative.mResources[Index];
			if (!GraphicsView.mResource)
			{
				continue;
			}

			FArdaEgressEntry Entry;
			Entry.mGraphicsResource = GraphicsView.mResource;
			Entry.mNativeResource = NativeView.mResource;
			Entry.mGraphicsRange = GraphicsView.mBufferRange;
			Entry.mNativeRange = NativeView.mBufferRange;
			Entry.mGraphicsMip = GraphicsView.mMipLevel;
			Entry.mNativeMip = NativeView.mMipLevel;
			Entry.mAccess = GraphicsSlot.mAccess;
			Entry.mGraphicsState = ResolveArdaComputeGraphicsState(Conversion.mGraphicsStates, Index);
			Entry.mbStaged = (NativeView.mResource.Get() != GraphicsView.mResource.Get());

			if (Entry.mbStaged && Entry.mAccess != EArdaComputeAccess::Read && Entry.mNativeResource)
			{
				const auto* DstTex = GraphicsView.mResource->AsTexture();
				const auto* SrcBuf = NativeView.mResource->AsBuffer();
				if (DstTex && SrcBuf)
				{
					FArdaRHITextureSlice Slice;
					Slice.mMipLevel = GraphicsView.mMipLevel;
					auto Footprint = GetArdaRHITextureBufferFootprint(DstTex->GetDesc(), Slice);
					if (!Footprint)
					{
						return Footprint.mStatus;
					}
					Entry.mbBufferToTexture = true;
					Entry.mFootprint = Footprint.mValue;
				}
			}
			Entries.push_back(eastl::move(Entry));
		}

		if (!Entries.empty())
		{
			Conversion.mAfterNative.push_back(MakeArdaComputeWork(
			    [Entries](IArdaRHICommandList& Commands) -> FArdaRHIStatus
			    {
				    bool bHasCopyBack = false;
				    for (const auto& Entry : Entries)
				    {
					    if (Entry.mbStaged && Entry.mAccess != EArdaComputeAccess::Read && Entry.mNativeResource)
					    {
						    if (const auto Status = TransitionArdaComputeResource(
						            Commands, Entry.mNativeResource.Get(), Entry.mNativeMip,
						            EArdaRHIResourceState::CopySource);
						        !Status)
						    {
							    return Status;
						    }
						    if (const auto Status = TransitionArdaComputeResource(
						            Commands, Entry.mGraphicsResource.Get(), Entry.mGraphicsMip,
						            EArdaRHIResourceState::CopyDest);
						        !Status)
						    {
							    return Status;
						    }
						    bHasCopyBack = true;
					    }
				    }
				    if (bHasCopyBack)
				    {
					    Commands.CommitBarriers();
					    for (const auto& Entry : Entries)
					    {
						    if (!Entry.mbStaged || Entry.mAccess == EArdaComputeAccess::Read || !Entry.mNativeResource)
						    {
							    continue;
						    }
						    if (auto* DstBuf = Entry.mGraphicsResource->AsBuffer())
						    {
							    auto* SrcBuf = Entry.mNativeResource->AsBuffer();
							    if (!SrcBuf)
							    {
								    return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
								        "Cannot copy back non-buffer staging resource into buffer.");
							    }
							    const FArdaRHIBufferRange DstRange = Entry.mGraphicsRange.Resolve(DstBuf->GetDesc());
							    if (const auto Status = Commands.CopyBuffer(
							            *DstBuf, DstRange.mByteOffset, *SrcBuf, Entry.mNativeRange.mByteOffset,
							            DstRange.mByteSize);
							        !Status)
							    {
								    return Status;
							    }
						    }
						    else if (auto* DstTex = Entry.mGraphicsResource->AsTexture())
						    {
							    if (Entry.mbBufferToTexture)
							    {
								    auto* SrcBuf = Entry.mNativeResource->AsBuffer();
								    FArdaRHITextureSlice Slice;
								    Slice.mMipLevel = Entry.mGraphicsMip;
								    if (const auto Status =
								            Commands.CopyBufferToTexture(*DstTex, Slice, *SrcBuf, Entry.mFootprint.mLayout);
								        !Status)
								    {
									    return Status;
								    }
							    }
							    else if (auto* SrcTex = Entry.mNativeResource->AsTexture())
							    {
								    const uint32_t ArraySize = DstTex->GetDesc().mArraySize;
								    for (uint32_t Layer = 0; Layer < ArraySize; ++Layer)
								    {
									    FArdaRHITextureSlice SrcSlice;
									    SrcSlice.mMipLevel = Entry.mNativeMip;
									    SrcSlice.mArraySlice = Layer;
									    FArdaRHITextureSlice DstSlice;
									    DstSlice.mMipLevel = Entry.mGraphicsMip;
									    DstSlice.mArraySlice = Layer;
									    if (const auto Status =
									            Commands.CopyTexture(*DstTex, DstSlice, *SrcTex, SrcSlice);
									        !Status)
									    {
										    return Status;
									    }
								    }
							    }
						    }
					    }
				    }

				    // Restore every graphics resource to its declared graphics state.
				    for (const auto& Entry : Entries)
				    {
					    if (const auto Status = TransitionArdaComputeResource(
					            Commands, Entry.mGraphicsResource.Get(), Entry.mGraphicsMip, Entry.mGraphicsState);
					        !Status)
					    {
						    return Status;
					    }
				    }
				    Commands.CommitBarriers();
				    return {};
			    }));
		}

		return {};
	}
}

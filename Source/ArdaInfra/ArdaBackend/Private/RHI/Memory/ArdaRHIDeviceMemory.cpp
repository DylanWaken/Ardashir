#include "RHI/Device/ArdaRHIDeviceImpl.h"

namespace arda::detail
{
	TArdaRHIResult<FArdaRHIHeapRef> FArdaRHIDeviceImpl::CreateHeap(const FArdaRHIHeapDesc& Desc)
	{
		if (!Desc.mCapacity || !Desc.mMemoryTypeBits)
		{
			return Failure<FArdaRHIHeapRef>(Invalid("A heap requires non-zero capacity and compatible memory types."));
		}
		auto Native = mAllocator.CreateHeap(Desc);
		if (!Native)
		{
			return Failure<FArdaRHIHeapRef>(eastl::move(Native.mStatus));
		}
		return {FArdaRHIHeapRef(new FArdaHeap(Desc, eastl::move(Native.mValue), this, mLifetimeTracker)), {}};
	}

	FArdaRHIStatus ValidateHeapPlacement(const FArdaRHIMemoryRequirements& Requirements,
	    const FArdaRHIHeapDesc& Heap,
	    uint64_t Offset)
	{
		if (!Requirements.mAlignment || Offset % Requirements.mAlignment != 0 || Offset > Heap.mCapacity ||
		    Requirements.mSize > Heap.mCapacity - Offset || !(Requirements.mMemoryTypeBits & Heap.mMemoryTypeBits))
		{
			return Invalid("Heap placement does not satisfy size, alignment, or memory-type requirements.");
		}
		return {};
	}

	namespace
	{
		template <typename TWrapper, typename TRef, typename TDesc, typename TQueryFn, typename TCreateFn>
		TArdaRHIResult<TRef> CreatePlacedResourceImpl(FArdaRHIDeviceImpl& Device,
		    eastl::shared_ptr<FArdaLifetimeTracker>& Tracker,
		    const TDesc& Desc,
		    const FArdaRHIHeapRef& Heap,
		    uint64_t Offset,
		    const char* VirtualError,
		    TQueryFn QueryRequirements,
		    TCreateFn CreateNative)
		{
			auto* NativeHeap = Cast<FArdaHeap>(Heap.Get());
			if (!NativeHeap || !Device.Owns(NativeHeap))
			{
				return Failure<TRef>(WrongDevice());
			}
			if (!Desc.mbVirtual)
			{
				return Failure<TRef>(Invalid(VirtualError));
			}
			const auto Requirements = QueryRequirements(Desc);
			if (!Requirements)
			{
				return Failure<TRef>(Requirements.mStatus);
			}
			if (auto Status = ValidateHeapPlacement(Requirements.mValue, NativeHeap->mDesc, Offset); !Status)
			{
				return Failure<TRef>(Status);
			}
			auto Native = CreateNative(Desc, NativeHeap->mNative, Offset);
			if (!Native)
			{
				return Failure<TRef>(Native.mStatus);
			}
			auto* Obj = new TWrapper(Desc, eastl::move(Native.mValue), &Device, Tracker);
			Obj->mHeap = Heap;
			Obj->mHeapOffset = Offset;
			return {TRef(Obj), {}};
		}

		template <typename TWrapper, typename TRef, typename TReqFn, typename TBindFn>
		FArdaRHIStatus BindResourceMemoryImpl(const FArdaRHIDeviceImpl& Device,
		    const TRef& Resource,
		    const FArdaRHIHeapRef& Heap,
		    uint64_t Offset,
		    const char* VirtualError,
		    const char* AlreadyBoundError,
		    TReqFn GetRequirements,
		    TBindFn BindNative)
		{
			auto* NativeRes = Cast<TWrapper>(Resource.Get());
			auto* NativeHeap = Cast<FArdaHeap>(Heap.Get());
			if (!NativeRes || !NativeHeap || !Device.Owns(NativeRes) || !Device.Owns(NativeHeap))
			{
				return WrongDevice();
			}
			if (!NativeRes->mDesc.mbVirtual)
			{
				return Invalid(VirtualError);
			}
			if (NativeRes->mHeap)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, AlreadyBoundError);
			}
			const auto Requirements = GetRequirements(Resource);
			if (!Requirements)
			{
				return Requirements.mStatus;
			}
			if (auto Status = ValidateHeapPlacement(Requirements.mValue, NativeHeap->mDesc, Offset); !Status)
			{
				return Status;
			}
			const FArdaRHIStatus Status = BindNative(NativeRes->mNative, NativeRes->mDesc, NativeHeap->mNative, Offset);
			if (Status)
			{
				NativeRes->mHeap = Heap;
				NativeRes->mHeapOffset = Offset;
			}
			return Status;
		}
	}

	TArdaRHIResult<FArdaRHIBufferRef> FArdaRHIDeviceImpl::CreatePlacedBuffer(const FArdaRHIBufferDesc& Desc,
	    const FArdaRHIHeapRef& Heap,
	    uint64_t Offset)
	{
		return CreatePlacedResourceImpl<FArdaBuffer, FArdaRHIBufferRef>(
		    *this,
		    mLifetimeTracker,
		    Desc,
		    Heap,
		    Offset,
		    "Placed buffers require a virtual descriptor.",
		    [this](const auto& D)
		    {
			    return QueryBufferMemoryRequirements(D);
		    },
		    [this](const auto& D, const auto& H, uint64_t O)
		    {
			    return mAllocator.CreatePlacedBuffer(D, H, O);
		    });
	}

	TArdaRHIResult<FArdaRHITextureRef> FArdaRHIDeviceImpl::CreatePlacedTexture(const FArdaRHITextureDesc& Desc,
	    const FArdaRHIHeapRef& Heap,
	    uint64_t Offset)
	{
		return CreatePlacedResourceImpl<FArdaTexture, FArdaRHITextureRef>(
		    *this,
		    mLifetimeTracker,
		    Desc,
		    Heap,
		    Offset,
		    "Placed textures require a virtual descriptor.",
		    [this](const auto& D)
		    {
			    return QueryTextureMemoryRequirements(D);
		    },
		    [this](const auto& D, const auto& H, uint64_t O)
		    {
			    return mAllocator.CreatePlacedTexture(D, H, O);
		    });
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaRHIDeviceImpl::QueryTextureMemoryRequirements(
	    const FArdaRHITextureDesc& Desc)
	{
		if (auto Status = ValidateResourceCapabilities(Desc, GetCapabilities(), QueryFormatSupport(Desc.mFormat));
		    !Status)
		{
			return Failure<FArdaRHIMemoryRequirements>(eastl::move(Status));
		}
		if (auto Status = ValidateExternalComputeTextureAccess(Desc); !Status)
		{
			return Failure<FArdaRHIMemoryRequirements>(eastl::move(Status));
		}
		return mDevice->QueryTextureMemoryRequirements(Desc);
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaRHIDeviceImpl::QueryBufferMemoryRequirements(
	    const FArdaRHIBufferDesc& Desc)
	{
		if (auto Status = ValidateResourceCapabilities(Desc, GetCapabilities(), QueryFormatSupport(Desc.mFormat));
		    !Status)
		{
			return Failure<FArdaRHIMemoryRequirements>(eastl::move(Status));
		}
		if (auto Status = ValidateExternalComputeBufferAccess(Desc); !Status)
		{
			return Failure<FArdaRHIMemoryRequirements>(eastl::move(Status));
		}
		return mDevice->QueryBufferMemoryRequirements(Desc);
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaRHIDeviceImpl::GetTextureMemoryRequirements(
	    const FArdaRHITextureRef& Texture)
	{
		auto* Native = Cast<FArdaTexture>(Texture.Get());
		if (!Native || !Owns(Native))
		{
			return Failure<FArdaRHIMemoryRequirements>(WrongDevice());
		}
		return mDevice->GetTextureMemoryRequirements(Native->mNative, Native->mDesc);
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaRHIDeviceImpl::GetBufferMemoryRequirements(
	    const FArdaRHIBufferRef& Buffer)
	{
		auto* Native = Cast<FArdaBuffer>(Buffer.Get());
		if (!Native || !Owns(Native))
		{
			return Failure<FArdaRHIMemoryRequirements>(WrongDevice());
		}
		return mDevice->GetBufferMemoryRequirements(Native->mNative, Native->mDesc);
	}

	FArdaRHIStatus FArdaRHIDeviceImpl::BindTextureMemory(const FArdaRHITextureRef& Texture,
	    const FArdaRHIHeapRef& Heap,
	    uint64_t Offset)
	{
		return BindResourceMemoryImpl<FArdaTexture>(
		    *this,
		    Texture,
		    Heap,
		    Offset,
		    "Only virtual textures can be bound to an explicit heap.",
		    "Virtual texture memory is already bound.",
		    [this](const auto& R)
		    {
			    return GetTextureMemoryRequirements(R);
		    },
		    [this](auto& N, const auto& D, const auto& H, uint64_t O)
		    {
			    return mAllocator.BindTextureMemory(N, D, H, O);
		    });
	}

	FArdaRHIStatus FArdaRHIDeviceImpl::BindBufferMemory(const FArdaRHIBufferRef& Buffer,
	    const FArdaRHIHeapRef& Heap,
	    uint64_t Offset)
	{
		return BindResourceMemoryImpl<FArdaBuffer>(
		    *this,
		    Buffer,
		    Heap,
		    Offset,
		    "Only virtual buffers can be bound to an explicit heap.",
		    "Virtual buffer memory is already bound.",
		    [this](const auto& R)
		    {
			    return GetBufferMemoryRequirements(R);
		    },
		    [this](auto& N, const auto& D, const auto& H, uint64_t O)
		    {
			    return mAllocator.BindBufferMemory(N, D, H, O);
		    });
	}

	TArdaRHIResult<FArdaRHITextureTiling> FArdaRHIDeviceImpl::GetTextureTiling(const FArdaRHITextureRef& Texture)
	{
		auto* Native = Cast<FArdaTexture>(Texture.Get());
		if (!Native || !Owns(Native))
		{
			return Failure<FArdaRHITextureTiling>(WrongDevice());
		}
		if (!Native->mDesc.mbTiled)
		{
			return Failure<FArdaRHITextureTiling>(Invalid("Texture tiling is available only for tiled textures."));
		}
		return mDevice->GetTextureTiling(Native->mNative);
	}

	FArdaRHIStatus FArdaRHIDeviceImpl::UpdateTextureTileMappings(const FArdaRHITextureRef& Texture,
	    const eastl::vector<FArdaRHITextureTileMapping>& Mappings,
	    EArdaRHIQueueType Queue)
	{
		auto* Native = Cast<FArdaTexture>(Texture.Get());
		if (!Native || !Owns(Native))
		{
			return WrongDevice();
		}
		if (!Native->mDesc.mbTiled)
		{
			return Invalid("Tile mappings require a tiled texture.");
		}
		if (!GetCapabilities().IsQueueSupported(Queue))
		{
			return Unsupported("The requested sparse-binding queue is unavailable.");
		}
		eastl::vector<FArdaProviderTextureTileMapping> Resolved;
		Resolved.reserve(Mappings.size());
		for (const auto& Mapping : Mappings)
		{
			if (Mapping.mCoordinates.size() != Mapping.mRegions.size() ||
			    Mapping.mCoordinates.size() != Mapping.mByteOffsets.size())
			{
				return Invalid("Texture tile coordinates, regions, and heap offsets must have equal counts.");
			}
			FArdaProviderTextureTileMapping Entry;
			Entry.mCoordinates = Mapping.mCoordinates;
			Entry.mRegions = Mapping.mRegions;
			Entry.mByteOffsets = Mapping.mByteOffsets;
			if (Mapping.mHeap)
			{
				auto* Heap = Cast<FArdaHeap>(Mapping.mHeap.Get());
				if (!Heap || !Owns(Heap))
				{
					return WrongDevice();
				}
				Entry.mHeap = Heap->mNative;
			}
			Resolved.push_back(eastl::move(Entry));
		}
		return mDevice->UpdateTextureTileMappings(Native->mNative, Resolved, Queue);
	}

	FArdaRHIStatus FArdaRHIDeviceImpl::UpdateBufferTileMappings(const FArdaRHIBufferRef& Buffer,
	    const eastl::vector<FArdaRHIBufferTileMapping>& Mappings,
	    EArdaRHIQueueType Queue)
	{
		auto* Native = Cast<FArdaBuffer>(Buffer.Get());
		if (!Native || !Owns(Native))
		{
			return WrongDevice();
		}
		if (!Native->mDesc.mbTiled)
		{
			return Invalid("Tile mappings require a sparse buffer.");
		}
		if (!GetCapabilities().IsQueueSupported(Queue))
		{
			return Unsupported("The requested sparse-binding queue is unavailable.");
		}
		eastl::vector<FArdaProviderBufferTileMapping> Resolved;
		Resolved.reserve(Mappings.size());
		for (const auto& Mapping : Mappings)
		{
			FArdaProviderBufferTileMapping Entry;
			Entry.mBufferOffset = Mapping.mBufferOffset;
			Entry.mByteSize = Mapping.mByteSize;
			Entry.mHeapOffset = Mapping.mHeapOffset;
			Entry.mbCommit = Mapping.mbCommit;
			if (Mapping.mHeap)
			{
				auto* Heap = Cast<FArdaHeap>(Mapping.mHeap.Get());
				if (!Heap || !Owns(Heap))
				{
					return WrongDevice();
				}
				Entry.mHeap = Heap->mNative;
			}
			Resolved.push_back(eastl::move(Entry));
		}
		return mDevice->UpdateBufferTileMappings(Native->mNative, Resolved, Queue);
	}

	FArdaRHIStatus FArdaRHIDeviceImpl::CommitReservedResource(const FArdaRHIResourceRef& Resource,
	    uint64_t CommittedBytes,
	    EArdaRHIQueueType Queue)
	{
		if (!GetCapabilities().IsQueueSupported(Queue))
		{
			return Unsupported("The requested sparse-binding queue is unavailable.");
		}
		auto* Base = Cast<FArdaResource>(Resource.Get());
		if (!Base || !Owns(Base))
		{
			return WrongDevice();
		}
		if (auto* Texture = Cast<FArdaTexture>(Resource.Get()))
		{
			if (!Texture->mDesc.mbTiled)
			{
				return Invalid("Reserved commit requires a tiled texture.");
			}
			return mDevice->CommitReservedResource(Texture->mNative, true, CommittedBytes, Queue);
		}
		if (auto* Buffer = Cast<FArdaBuffer>(Resource.Get()))
		{
			if (!Buffer->mDesc.mbTiled)
			{
				return Invalid("Reserved commit requires a tiled buffer.");
			}
			return mDevice->CommitReservedResource(Buffer->mNative, false, CommittedBytes, Queue);
		}
		return Invalid("Reserved commit supports only tiled textures and buffers.");
	}

	TArdaRHIResult<FArdaRHIStreamingBudget> FArdaRHIDeviceImpl::QueryStreamingBudget(bool bLocalMemory) const
	{
		return mDevice->QueryStreamingBudget(bLocalMemory);
	}

	FArdaRHIStatus FArdaRHIDeviceImpl::SetStreamingBudgetReservation(uint64_t Bytes, bool bLocalMemory)
	{
		return mDevice->SetStreamingBudgetReservation(Bytes, bLocalMemory);
	}
}

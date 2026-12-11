#include "RHI/Scheduling/ArdaRHICommandListImpl.h"
#include "RHI/Device/ArdaRHIDeviceImpl.h"

#include <mutex>

namespace arda::detail
{
	namespace
	{
		FArdaRHIResourceStateSnapshot BuildSnapshot(EArdaRHIQueueType Queue, FArdaRHINativeResourceState Native)
		{
			FArdaRHIResourceStateSnapshot Snapshot;
			Snapshot.mFacadeState = Native.mState;
			Snapshot.mQueue = Queue;
			Snapshot.mbFacadeKnown = Native.mbKnown;
			Snapshot.mNative = eastl::move(Native);
			return Snapshot;
		}

		template <typename ResourceType, typename MapType>
		void PopulateQueueOwner(FArdaRHIResourceStateSnapshot& Snapshot,
		    ResourceType* Resource,
		    const MapType& LocalOwners)
		{
			const auto Found = LocalOwners.find(Resource);
			if (Found != LocalOwners.end())
			{
				Snapshot.mFacadeQueueOwner = Found->second;
				Snapshot.mbFacadeQueueOwnerKnown = true;
				return;
			}
			std::lock_guard<std::mutex> Lock(Resource->mQueueOwnerMutex);
			Snapshot.mFacadeQueueOwner = Resource->mFacadeQueueOwner;
			Snapshot.mbFacadeQueueOwnerKnown = Resource->mbFacadeQueueOwnerKnown;
		}

		template <typename TTransition, typename TQueryFn, typename TTransitionFn, typename TResource, typename TMap>
		FArdaRHIStatus ExecuteTransition(TResource* Native,
		    const TTransition& Transition,
		    const char* MismatchError,
		    TQueryFn QueryState,
		    TTransitionFn DoTransition,
		    TMap& QueueOwners)
		{
			if (HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::BeginOnly) &&
			    HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::EndOnly))
			{
				return Invalid("A transition cannot be both begin-only and end-only.");
			}
			if (!HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::Discard) &&
			    Transition.mStateBefore != EArdaRHIResourceState::Unknown)
			{
				const auto Current = QueryState();
				if (Current)
				{
					if (Current.mValue.mbKnown && Current.mValue.mState != Transition.mStateBefore)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, MismatchError);
					}
				}
				else if (Current.mStatus.mCode != EArdaRHIResult::Unsupported)
				{
					return Current.mStatus;
				}
			}
			const FArdaRHIStatus Status = DoTransition();
			if (Status && Transition.mbQueueOwnershipTransfer)
			{
				QueueOwners[Native] = Transition.mDestinationQueue;
			}
			return Status;
		}
	}

	FArdaRHIStatus FArdaCommandList::SetTextureState(IArdaRHITexture& Texture,
	    const FArdaRHITextureSubresourceRange& Range,
	    EArdaRHIResourceState State)
	{
		auto* Native = Cast<FArdaTexture>(&Texture);
		return (Native && RetainOwned(Native)) ? mNative->SetTextureState(Native->mNative, Native->mDesc, Range, State)
		                                       : WrongDevice();
	}

	FArdaRHIStatus FArdaCommandList::SetBufferState(IArdaRHIBuffer& Buffer, EArdaRHIResourceState State)
	{
		auto* Native = Cast<FArdaBuffer>(&Buffer);
		return (Native && RetainOwned(Native)) ? mNative->SetBufferState(Native->mNative, Native->mDesc, State)
		                                       : WrongDevice();
	}

	FArdaRHIStatus FArdaCommandList::TransitionTexture(IArdaRHITexture& Texture,
	    const FArdaRHITextureTransitionDesc& Transition)
	{
		auto* Native = Cast<FArdaTexture>(&Texture);
		if (!Native || !RetainOwned(Native))
		{
			return WrongDevice();
		}
		return ExecuteTransition(
		    Native,
		    Transition,
		    "Texture transition before-state differs from the tracked state.",
		    [&]
		    {
			    return mNative->QueryTextureState(Native->mNative, Native->mDesc, Transition.mSubresources);
		    },
		    [&]
		    {
			    return mNative->TransitionTexture(Native->mNative, Native->mDesc, Transition);
		    },
		    mFacadeTextureQueueOwners);
	}

	FArdaRHIStatus FArdaCommandList::TransitionBuffer(IArdaRHIBuffer& Buffer,
	    const FArdaRHIBufferTransitionDesc& Transition)
	{
		auto* Native = Cast<FArdaBuffer>(&Buffer);
		if (!Native || !RetainOwned(Native))
		{
			return WrongDevice();
		}
		return ExecuteTransition(
		    Native,
		    Transition,
		    "Buffer transition before-state differs from the tracked state.",
		    [&]
		    {
			    return mNative->QueryBufferState(Native->mNative, Native->mDesc);
		    },
		    [&]
		    {
			    return mNative->TransitionBuffer(Native->mNative, Native->mDesc, Transition);
		    },
		    mFacadeBufferQueueOwners);
	}

	FArdaRHIStatus FArdaCommandList::SetAccelStructState(IArdaRHIAccelStruct& Resource, EArdaRHIResourceState State)
	{
		auto* AccelStruct = Cast<FArdaAccelStruct>(&Resource);
		if (!AccelStruct || !RetainOwned(AccelStruct))
		{
			return WrongDevice();
		}
		if (!HasAnyFlags(State, EArdaRHIResourceState::AccelStructRead) &&
		    !HasAnyFlags(State, EArdaRHIResourceState::AccelStructWrite))
		{
			return Invalid("Acceleration structures require a read or write state.");
		}
		return mNative->SetAccelStructState(AccelStruct->mNative, State);
	}

	TArdaRHIResult<FArdaRHIResourceStateSnapshot> FArdaCommandList::QueryAccelStructState(
	    IArdaRHIAccelStruct& Resource) const
	{
		auto* AccelStruct = Cast<FArdaAccelStruct>(&Resource);
		if (!AccelStruct || !RetainOwned(AccelStruct))
		{
			return {{}, WrongDevice()};
		}
		auto Native = mNative->QueryAccelStructState(AccelStruct->mNative);
		if (!Native)
		{
			return {{}, eastl::move(Native.mStatus)};
		}
		return {BuildSnapshot(mQueue, eastl::move(Native.mValue)), {}};
	}

	FArdaRHIStatus FArdaCommandList::BeginTrackingTextureState(IArdaRHITexture& Texture,
	    const FArdaRHITextureSubresourceRange& Range,
	    EArdaRHIResourceState State)
	{
		auto* Native = Cast<FArdaTexture>(&Texture);
		if (!Native || !RetainOwned(Native))
		{
			return WrongDevice();
		}
		return mNative->BeginTrackingTextureState(Native->mNative, Native->mDesc, Range, State);
	}

	FArdaRHIStatus FArdaCommandList::BeginTrackingBufferState(IArdaRHIBuffer& Buffer, EArdaRHIResourceState State)
	{
		auto* Native = Cast<FArdaBuffer>(&Buffer);
		if (!Native || !RetainOwned(Native))
		{
			return WrongDevice();
		}
		return mNative->BeginTrackingBufferState(Native->mNative, Native->mDesc, State);
	}

	TArdaRHIResult<FArdaRHIResourceStateSnapshot> FArdaCommandList::QueryTextureState(IArdaRHITexture& Texture,
	    const FArdaRHITextureSubresourceRange& Range) const
	{
		auto* Native = Cast<FArdaTexture>(&Texture);
		if (!Native || !RetainOwned(Native))
		{
			return {{}, WrongDevice()};
		}
		auto Backend = mNative->QueryTextureState(Native->mNative, Native->mDesc, Range);
		if (!Backend)
		{
			return {{}, eastl::move(Backend.mStatus)};
		}
		auto Snapshot = BuildSnapshot(mQueue, eastl::move(Backend.mValue));
		PopulateQueueOwner(Snapshot, Native, mFacadeTextureQueueOwners);
		return {eastl::move(Snapshot), {}};
	}

	TArdaRHIResult<FArdaRHIResourceStateSnapshot> FArdaCommandList::QueryBufferState(IArdaRHIBuffer& Buffer) const
	{
		auto* Native = Cast<FArdaBuffer>(&Buffer);
		if (!Native || !RetainOwned(Native))
		{
			return {{}, WrongDevice()};
		}
		auto Backend = mNative->QueryBufferState(Native->mNative, Native->mDesc);
		if (!Backend)
		{
			return {{}, eastl::move(Backend.mStatus)};
		}
		auto Snapshot = BuildSnapshot(mQueue, eastl::move(Backend.mValue));
		PopulateQueueOwner(Snapshot, Native, mFacadeBufferQueueOwners);
		return {eastl::move(Snapshot), {}};
	}

	TArdaRHIResult<FArdaRHIResourceStateSnapshot> FArdaCommandList::QuerySamplerFeedbackTextureState(
	    IArdaRHISamplerFeedbackTexture& Texture) const
	{
		auto* Native = Cast<FArdaSamplerFeedbackTexture>(&Texture);
		if (!Native || !RetainOwned(Native))
		{
			return {{}, WrongDevice()};
		}
		auto Backend = mNative->QuerySamplerFeedbackTextureState(Native->mNative);
		if (!Backend)
		{
			return {{}, eastl::move(Backend.mStatus)};
		}
		return {BuildSnapshot(mQueue, eastl::move(Backend.mValue)), {}};
	}

	FArdaRHIStatus FArdaCommandList::SetUAVBarriersForTexture(IArdaRHITexture& Texture, bool bEnabled)
	{
		auto* Native = Cast<FArdaTexture>(&Texture);
		if (!Native || !RetainOwned(Native))
		{
			return WrongDevice();
		}
		return mNative->SetUAVBarriersForTexture(Native->mNative, bEnabled);
	}

	FArdaRHIStatus FArdaCommandList::SetUAVBarriersForBuffer(IArdaRHIBuffer& Buffer, bool bEnabled)
	{
		auto* Native = Cast<FArdaBuffer>(&Buffer);
		if (!Native || !RetainOwned(Native))
		{
			return WrongDevice();
		}
		return mNative->SetUAVBarriersForBuffer(Native->mNative, bEnabled);
	}

	FArdaRHIStatus FArdaCommandList::AliasingBarrier(IArdaRHIResource* ResourceBefore, IArdaRHIResource* ResourceAfter)
	{
		auto* Before = Cast<FArdaResource>(ResourceBefore);
		auto* After = Cast<FArdaResource>(ResourceAfter);
		if ((Before && !RetainOwned(Before)) || (After && !RetainOwned(After)))
		{
			return WrongDevice();
		}
		if (!Before && !After)
		{
			return Invalid("An aliasing barrier requires at least one resource.");
		}
		const auto IsAliasable = [](const FArdaResource* Resource)
		{
			return !Resource || Resource->GetResourceType() == EArdaRHIResourceType::Texture ||
			    Resource->GetResourceType() == EArdaRHIResourceType::Buffer;
		};
		if (!IsAliasable(Before) || !IsAliasable(After))
		{
			return Invalid("An aliasing barrier requires texture or buffer resources.");
		}
		return mNative->AliasingBarrier(Before ? Before->GetProviderObject() : FArdaProviderObjectRef{},
		    After ? After->GetProviderObject() : FArdaProviderObjectRef{});
	}
}

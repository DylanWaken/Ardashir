#include "RHI/Scheduling/ArdaRHICommandListImpl.h"
#include "RHI/Device/ArdaRHIDeviceImpl.h"

#include <mutex>

namespace arda::detail
{
	FArdaCommandList::FArdaCommandList(FArdaRHIDeviceImpl* Device,
	    EArdaRHIQueueType Queue,
	    eastl::unique_ptr<IArdaGraphicsRuntimeCommandList> Native,
	    eastl::shared_ptr<FArdaLifetimeTracker> LifetimeTracker)
	    : FArdaResource(EArdaRHIResourceType::CommandList, "CommandList", Device, eastl::move(LifetimeTracker)),
	      mDevice(Device),
	      mQueue(Queue),
	      mNative(eastl::move(Native))
	{
	}

	IArdaRHIDevice* FArdaCommandList::GetDevice() const noexcept
	{
		return mDevice.Get();
	}

	bool FArdaCommandList::RetainOwned(const FArdaResource* Resource) const
	{
		if (!Resource || Resource->GetOwner() != GetOwner())
		{
			return false;
		}
		mRetainedResources.try_emplace(Resource, const_cast<FArdaResource*>(Resource));
		return true;
	}

	void FArdaCommandList::ClearRecordingState()
	{
		mRetainedResources.clear();
		mEmptyBindingSets.clear();
		mMeshletState = {};
		mGraphicsState = {};
		mPipelineKind = EArdaPipelineKind::None;
		mbRecordingOpen = true;
		mPushConstantCapacity = 0;
		mRecordingStatus = {};
		mCopyCompletions.clear();
		mFacadeTextureQueueOwners.clear();
		mFacadeBufferQueueOwners.clear();
		mAccelStructBuildStates.clear();
		mOpacityMicromapBuildStates.clear();
	}

	FArdaRHIStatus FArdaCommandList::Open()
	{
		const auto Status = mNative->Open();
		if (Status)
		{
			ClearRecordingState();
		}
		return Status;
	}

	void FArdaCommandList::CommitFacadeStates()
	{
		for (const auto& Entry : mFacadeTextureQueueOwners)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mQueueOwnerMutex);
			Entry.first->mFacadeQueueOwner = Entry.second;
			Entry.first->mbFacadeQueueOwnerKnown = true;
		}
		for (const auto& Entry : mFacadeBufferQueueOwners)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mQueueOwnerMutex);
			Entry.first->mFacadeQueueOwner = Entry.second;
			Entry.first->mbFacadeQueueOwnerKnown = true;
		}
		for (const auto& Entry : mAccelStructBuildStates)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
			Entry.first->mBuildState = Entry.second;
		}
		for (const auto& Entry : mOpacityMicromapBuildStates)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
			Entry.first->mBuildState = Entry.second;
		}
	}

	FArdaRHIStatus FArdaCommandList::Reset()
	{
		const auto Status = mNative->Reset();
		if (Status)
		{
			ClearRecordingState();
		}
		return Status;
	}

	FArdaRHIStatus FArdaCommandList::BeginTimerQuery(IArdaRHITimerQuery& Query)
	{
		auto* Native = Cast<FArdaTimerQuery>(&Query);
		if (!Native || !RetainOwned(Native))
		{
			return WrongDevice();
		}
		return mNative->BeginTimerQuery(Native->mNative);
	}

	FArdaRHIStatus FArdaCommandList::EndTimerQuery(IArdaRHITimerQuery& Query)
	{
		auto* Native = Cast<FArdaTimerQuery>(&Query);
		if (!Native || !RetainOwned(Native))
		{
			return WrongDevice();
		}
		return mNative->EndTimerQuery(Native->mNative);
	}
}

#include <EASTL/algorithm.h>
#include <EASTL/unordered_map.h>
#include <atomic>
#include <mutex>
#include "RHI/Scheduling/ArdaRHICommandListImpl.h"
#include "RHI/Device/ArdaRHIDeviceImpl.h"

namespace arda::detail
{
	void FArdaRHIDeviceImpl::TrimDescriptorCaches()
	{
		std::lock_guard<std::mutex> Lock(mCacheMutex);
		mSamplerCache.Clear();
		mBindingLayoutCache.Clear();
		mInputLayoutCache.Clear();
		mTextureImportCache.Clear();
		mBufferImportCache.Clear();
	}

	FArdaRHICacheStats FArdaRHIDeviceImpl::GetDescriptorCacheStats() const noexcept
	{
		std::lock_guard<std::mutex> Lock(mCacheMutex);
		FArdaRHICacheStats Stats;
		Stats.mSamplers = mSamplerCache.Size();
		Stats.mBindingLayouts = mBindingLayoutCache.Size();
		Stats.mInputLayouts = mInputLayoutCache.Size();
		return Stats;
	}

	FArdaRHIResourceLifetimeStats FArdaRHIDeviceImpl::GetResourceLifetimeStats() const noexcept
	{
		FArdaRHIResourceLifetimeStats Stats;
		for (size_t Index = 0; Index < static_cast<size_t>(EArdaRHIResourceType::Count); ++Index)
		{
			Stats.mLiveResources[Index] = mLifetimeTracker->Get(static_cast<EArdaRHIResourceType>(Index));
		}
		const FArdaProviderLifetimeStats Native = mDevice->GetLifetimeStats();
		Stats.mResourceDescriptors = Native.mResourceDescriptors;
		Stats.mSamplerDescriptors = Native.mSamplerDescriptors;
		Stats.mDescriptorSets = Native.mDescriptorSets;
		Stats.mPendingSubmissions = Native.mPendingSubmissions;
		return Stats;
	}

	void FArdaRHIDeviceImpl::FlushAndDisablePipelineCachePersistence() noexcept
	{
		if (!mbPipelineCacheDetached && mDevice)
		{
			mDevice->FlushPipelineCache();
			mbPipelineCacheDetached = true;
		}
	}
}

namespace arda
{
	struct FArdaRHIDeviceExtensionState
	{
		eastl::unordered_map<const void*, eastl::shared_ptr<void>> mAttachments;
		uint64_t mCachedFeatureEpoch = 0;
		const FArdaBackendFeatureList* mCachedBaseFeatures = nullptr;
		FArdaBackendFeatureListRef mCachedMergedFeatures;
	};

	namespace
	{
		struct FArdaRHIDeviceFeatureContributorRegistry
		{
			std::mutex mMutex;
			eastl::vector<eastl::shared_ptr<const IArdaRHIDeviceFeatureContributor>> mContributors;
			std::atomic<uint64_t> mRegistryEpoch{1};
		};

		FArdaRHIDeviceFeatureContributorRegistry& FeatureContributorRegistry()
		{
			static FArdaRHIDeviceFeatureContributorRegistry Instance;
			return Instance;
		}

		eastl::vector<eastl::shared_ptr<const IArdaRHIDeviceFeatureContributor>> SnapshotContributors(
		    uint64_t& OutCombinedEpoch)
		{
			auto& Registry = FeatureContributorRegistry();
			eastl::vector<eastl::shared_ptr<const IArdaRHIDeviceFeatureContributor>> Copy;
			uint64_t Combined = Registry.mRegistryEpoch.load(std::memory_order_acquire);
			{
				std::lock_guard<std::mutex> Lock(Registry.mMutex);
				Copy = Registry.mContributors;
			}
			for (const auto& Contributor : Copy)
			{
				Combined ^= Contributor->GetEpoch() * 0x9e3779b97f4a7c15ull + 0x9e3779b97f4a7c15ull +
				    (Combined << 6) + (Combined >> 2);
			}
			OutCombinedEpoch = Combined ? Combined : 1;
			return Copy;
		}
	}

	FArdaRHIStatus RegisterArdaRHIDeviceFeatureContributor(
	    eastl::shared_ptr<const IArdaRHIDeviceFeatureContributor> Contributor)
	{
		if (!Contributor)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Device feature contributor must not be null.");
		}
		auto& Registry = FeatureContributorRegistry();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		if (eastl::find(Registry.mContributors.begin(), Registry.mContributors.end(), Contributor) ==
		    Registry.mContributors.end())
		{
			Registry.mContributors.push_back(eastl::move(Contributor));
			Registry.mRegistryEpoch.fetch_add(1, std::memory_order_acq_rel);
		}
		return {};
	}

	void UnregisterArdaRHIDeviceFeatureContributor(const IArdaRHIDeviceFeatureContributor* Contributor)
	{
		if (!Contributor)
		{
			return;
		}
		auto& Registry = FeatureContributorRegistry();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		const auto OldSize = Registry.mContributors.size();
		Registry.mContributors.erase(eastl::remove_if(Registry.mContributors.begin(),
		                                 Registry.mContributors.end(),
		                                 [Contributor](const auto& Entry)
		                                 {
			                                 return Entry.get() == Contributor;
		                                 }),
		    Registry.mContributors.end());
		if (Registry.mContributors.size() != OldSize)
		{
			Registry.mRegistryEpoch.fetch_add(1, std::memory_order_acq_rel);
		}
	}

	void NotifyArdaRHIDeviceInitialized(const FArdaRHIDeviceRef& Device)
	{
		if (!Device)
		{
			return;
		}
		uint64_t UnusedEpoch = 0;
		const auto Contributors = SnapshotContributors(UnusedEpoch);
		for (const auto& Contributor : Contributors)
		{
			Contributor->OnDeviceInitialized(Device);
		}
	}

	void IArdaRHIDevice::ReleaseDeviceAttachments()
	{
		eastl::shared_ptr<FArdaRHIDeviceExtensionState> Retired;
		{
			std::lock_guard<std::mutex> Lock(mExtensionStateMutex);
			Retired.swap(mExtensionState);
		}
		Retired.reset();
	}

	eastl::shared_ptr<void> IArdaRHIDevice::GetDeviceAttachment(const void* Key) const
	{
		if (!Key)
		{
			return {};
		}
		std::lock_guard<std::mutex> Lock(mExtensionStateMutex);
		if (!mExtensionState)
		{
			return {};
		}
		const auto Found = mExtensionState->mAttachments.find(Key);
		return Found == mExtensionState->mAttachments.end() ? eastl::shared_ptr<void>{} : Found->second;
	}

	void IArdaRHIDevice::SetDeviceAttachment(const void* Key, eastl::shared_ptr<void> Value) const
	{
		if (!Key)
		{
			return;
		}
		eastl::shared_ptr<void> Previous;
		{
			std::lock_guard<std::mutex> Lock(mExtensionStateMutex);
			if (!mExtensionState)
			{
				mExtensionState = eastl::make_shared<FArdaRHIDeviceExtensionState>();
			}
			auto& Slot = mExtensionState->mAttachments[Key];
			Previous.swap(Slot);
			Slot = eastl::move(Value);
		}
		Previous.reset();
	}

	void IArdaRHIDevice::RemoveDeviceAttachment(const void* Key) const
	{
		if (!Key)
		{
			return;
		}
		eastl::shared_ptr<void> Previous;
		{
			std::lock_guard<std::mutex> Lock(mExtensionStateMutex);
			if (mExtensionState)
			{
				const auto Found = mExtensionState->mAttachments.find(Key);
				if (Found != mExtensionState->mAttachments.end())
				{
					Previous = eastl::move(Found->second);
					mExtensionState->mAttachments.erase(Found);
				}
			}
		}
		Previous.reset();
	}

	void IArdaRHIDevice::InvalidateCachedFeatures() const
	{
		eastl::shared_ptr<FArdaRHIDeviceExtensionState> Retired;
		{
			std::lock_guard<std::mutex> Lock(mExtensionStateMutex);
			Retired.swap(mExtensionState);
		}
		Retired.reset();
	}

	FArdaBackendFeatureListRef IArdaRHIDevice::ResolveDeviceFeatures(FArdaBackendFeatureListRef BaseFeatures) const
	{
		uint64_t Epoch = 0;
		const auto Contributors = SnapshotContributors(Epoch);
		if (Contributors.empty())
		{
			return BaseFeatures;
		}
		{
			std::lock_guard<std::mutex> Lock(mExtensionStateMutex);
			if (mExtensionState && mExtensionState->mCachedFeatureEpoch == Epoch &&
			    mExtensionState->mCachedBaseFeatures == BaseFeatures.get() && mExtensionState->mCachedMergedFeatures)
			{
				return mExtensionState->mCachedMergedFeatures;
			}
		}
		auto Merged = BaseFeatures ? eastl::make_shared<FArdaBackendFeatureList>(*BaseFeatures)
		                           : eastl::make_shared<FArdaBackendFeatureList>();
		for (const auto& Contributor : Contributors)
		{
			Contributor->PopulateDeviceFeatures(*this, *Merged);
		}
		FArdaBackendFeatureListRef Result = eastl::move(Merged);
		{
			std::lock_guard<std::mutex> Lock(mExtensionStateMutex);
			if (!mExtensionState)
			{
				mExtensionState = eastl::make_shared<FArdaRHIDeviceExtensionState>();
			}
			mExtensionState->mCachedFeatureEpoch = Epoch;
			mExtensionState->mCachedBaseFeatures = BaseFeatures.get();
			mExtensionState->mCachedMergedFeatures = Result;
		}
		return Result;
	}

	FArdaRHIDeviceRef CreateArdaRHIDevice(eastl::shared_ptr<IArdaGraphicsRuntimeDevice> Device,
	    eastl::string BackendName,
	    eastl::string ShaderBinaryFormat,
	    eastl::shared_ptr<const void> LibraryLifetime)
	{
		return Device ? FArdaRHIDeviceRef(new detail::FArdaRHIDeviceImpl(eastl::move(Device),
		                    eastl::move(BackendName),
		                    eastl::move(ShaderBinaryFormat),
		                    eastl::move(LibraryLifetime)))
		              : FArdaRHIDeviceRef{};
	}
}

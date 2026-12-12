/** Intrusive facade resource lifetime, casts, and native-resource storage. */
#pragma once

#include "RHI/Memory/ArdaRHIHeap.h"
#include "RHI/Providers/ArdaProviderObject.h"
#include "RHI/Resources/ArdaRHIFramebuffer.h"
#include "RHI/Resources/ArdaRHIResource.h"
#include "RHI/Resources/ArdaRHISampler.h"
#include "RHI/Scheduling/ArdaRHIGpuFence.h"
#include "RHI/Scheduling/ArdaRHIQueries.h"

#include <EASTL/atomic.h>
#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/utility.h>

namespace arda::detail
{
	class FArdaLifetimeTracker
	{
	public:
		void Add(EArdaRHIResourceType Type) noexcept
		{
			mLive[static_cast<size_t>(Type)].fetch_add(1, eastl::memory_order_relaxed);
		}

		void Remove(EArdaRHIResourceType Type) noexcept
		{
			mLive[static_cast<size_t>(Type)].fetch_sub(1, eastl::memory_order_relaxed);
		}

		size_t Get(EArdaRHIResourceType Type) const noexcept
		{
			return mLive[static_cast<size_t>(Type)].load(eastl::memory_order_relaxed);
		}

	private:
		eastl::atomic<size_t> mLive[static_cast<size_t>(EArdaRHIResourceType::Count)]{};
	};

	template <typename T>
	T* Cast(IArdaRHIResource* Resource) noexcept
	{
		return dynamic_cast<T*>(Resource);
	}

	template <typename T>
	const T* Cast(const IArdaRHIResource* Resource) noexcept
	{
		return dynamic_cast<const T*>(Resource);
	}

	class FArdaResource : public virtual IArdaRHIResource
	{
	public:
		FArdaResource(EArdaRHIResourceType Type,
		    eastl::string Name,
		    const void* Owner,
		    eastl::shared_ptr<FArdaLifetimeTracker> LifetimeTracker = {})
		    : mType(Type),
		      mName(eastl::move(Name)),
		      mOwner(Owner),
		      mLifetimeTracker(eastl::move(LifetimeTracker))
		{
			if (mLifetimeTracker)
			{
				mLifetimeTracker->Add(mType);
			}
		}

		void AddRef() noexcept final
		{
			mReferences.fetch_add(1, eastl::memory_order_relaxed);
		}

		void Release() noexcept final
		{
			if (mReferences.fetch_sub(1, eastl::memory_order_acq_rel) == 1)
			{
				delete this;
			}
		}

		EArdaRHIResourceType GetResourceType() const noexcept final
		{
			return mType;
		}

		const char* GetDebugName() const noexcept final
		{
			return mName.c_str();
		}

		const void* GetOwner() const noexcept
		{
			// The retained tracker uniquely identifies a device generation even after facade-address reuse.
			return mLifetimeTracker ? mLifetimeTracker.get() : mOwner;
		}

		virtual FArdaProviderObjectRef GetProviderObject() const
		{
			return {};
		}

	protected:
		~FArdaResource() override
		{
			if (mLifetimeTracker)
			{
				mLifetimeTracker->Remove(mType);
			}
		}

	private:
		eastl::atomic<uint32_t> mReferences{0};
		EArdaRHIResourceType mType;
		eastl::string mName;
		const void* mOwner = nullptr;
		eastl::shared_ptr<FArdaLifetimeTracker> mLifetimeTracker;
	};

	inline FArdaProviderObjectRef GetNativeObject(const IArdaRHIResource* Resource)
	{
		const auto* Base = Cast<FArdaResource>(Resource);
		return Base ? Base->GetProviderObject() : FArdaProviderObjectRef{};
	}

	template <typename Interface, typename Desc, EArdaRHIResourceType Type>
	class TArdaNativeResource : public FArdaResource, public Interface
	{
	public:
		TArdaNativeResource(Desc Descriptor,
		    FArdaProviderObjectRef Native,
		    const void* Owner,
		    eastl::shared_ptr<FArdaLifetimeTracker> LifetimeTracker,
		    eastl::shared_ptr<void> LifetimeToken = {},
		    FArdaRHIMemoryAllocationInfo ImportedAllocationInfo = {})
		    : FArdaResource(Type, Descriptor.mDebugName, Owner, eastl::move(LifetimeTracker)),
		      mDesc(eastl::move(Descriptor)),
		      mNative(eastl::move(Native)),
		      mLifetimeToken(eastl::move(LifetimeToken)),
		      mImportedAllocationInfo(ImportedAllocationInfo)
		{
		}

		const Desc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		void* QueryExtension(const char* ExtensionId) noexcept override
		{
			return mNative ? mNative->QueryExtension(ExtensionId) : nullptr;
		}

		const void* QueryExtension(const char* ExtensionId) const noexcept override
		{
			return mNative ? mNative->QueryExtension(ExtensionId) : nullptr;
		}

		const void* GetPhysicalIdentity() const noexcept
		{
			return mNative ? mNative->GetIdentity() : nullptr;
		}

		FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			const auto NativeInfo = mNative ? mNative->GetMemoryAllocationInfo() : FArdaRHIMemoryAllocationInfo{};
			return NativeInfo.mbKnown ? NativeInfo : mImportedAllocationInfo;
		}

		FArdaProviderObjectRef GetProviderObject() const override
		{
			return mNative;
		}

		Desc mDesc;
		FArdaProviderObjectRef mNative;
		eastl::shared_ptr<void> mLifetimeToken;
		FArdaRHIMemoryAllocationInfo mImportedAllocationInfo;
	};

	template <typename Interface, EArdaRHIResourceType Type>
	class TArdaNativeSignal final : public FArdaResource, public Interface
	{
	public:
		TArdaNativeSignal(const char* Name,
		    FArdaProviderObjectRef Native,
		    const void* Owner,
		    eastl::shared_ptr<FArdaLifetimeTracker> LifetimeTracker)
		    : FArdaResource(Type, Name, Owner, eastl::move(LifetimeTracker)),
		      mNative(eastl::move(Native))
		{
		}

		FArdaProviderObjectRef GetProviderObject() const override
		{
			return mNative;
		}

		FArdaProviderObjectRef mNative;
	};

	using FArdaHeap = TArdaNativeResource<IArdaRHIHeap, FArdaRHIHeapDesc, EArdaRHIResourceType::Heap>;
	using FArdaFramebuffer =
	    TArdaNativeResource<IArdaRHIFramebuffer, FArdaRHIFramebufferDesc, EArdaRHIResourceType::Framebuffer>;
	using FArdaSampler = TArdaNativeResource<IArdaRHISampler, FArdaRHISamplerDesc, EArdaRHIResourceType::Sampler>;
	using FArdaEventQuery = TArdaNativeSignal<IArdaRHIEventQuery, EArdaRHIResourceType::EventQuery>;
	using FArdaTimerQuery = TArdaNativeSignal<IArdaRHITimerQuery, EArdaRHIResourceType::TimerQuery>;
	using FArdaGpuFence = TArdaNativeSignal<IArdaRHIGpuFence, EArdaRHIResourceType::GpuFence>;
}

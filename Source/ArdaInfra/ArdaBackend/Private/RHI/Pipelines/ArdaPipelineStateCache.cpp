#include "RHI/Config/ArdaRHIValidation.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Pipelines/ArdaPipelineStateCache.h"
#include "RHI/Pipelines/ArdaRHIPipelineHash.h"

#include <EASTL/unique_ptr.h>
#include <EASTL/unordered_map.h>
#include <condition_variable>
#include <mutex>

namespace arda
{
	namespace
	{
		using detail::Invalid;

		struct FArdaPipelineDescHash
		{
			template <typename Desc>
			size_t operator()(const Desc& Value) const noexcept
			{
				return arda::HashValue(Value);
			}
		};

		auto CreatePipeline(IArdaRHIDevice& Device, const FArdaRHIComputePipelineDesc& Desc)
		{
			return Device.CreateComputePipeline(Desc);
		}

		auto CreatePipeline(IArdaRHIDevice& Device, const FArdaRHIGraphicsPipelineDesc& Desc)
		{
			return Device.CreateGraphicsPipeline(Desc);
		}

		auto CreatePipeline(IArdaRHIDevice& Device, const FArdaRHIMeshletPipelineDesc& Desc)
		{
			return Device.CreateMeshletPipeline(Desc);
		}

		auto CreatePipeline(IArdaRHIDevice& Device, const FArdaRHIRayTracingPipelineDesc& Desc)
		{
			return Device.CreateRayTracingPipeline(Desc);
		}

		auto CreatePipeline(IArdaRHIDevice& Device, const FArdaRHIWorkGraphPipelineDesc& Desc)
		{
			return Device.CreateWorkGraphPipeline(Desc);
		}

		template <typename PipelineDesc>
		FArdaRHIStatus CompleteFramebufferDesc(const PipelineDesc& InitializerDesc,
		    const FArdaRHIFramebufferRef& Framebuffer,
		    PipelineDesc& Out)
		{
			Out = InitializerDesc;
			if (!Framebuffer)
			{
				if (Out.mColorFormats.empty() || Out.mSampleCount == 0)
				{
					return Invalid("An incomplete graphics initializer requires a framebuffer.");
				}
				return Validate(Out);
			}

			const auto& FramebufferDesc = Framebuffer->GetDesc();
			eastl::vector<EArdaRHIFormat> ColorFormats;
			ColorFormats.reserve(FramebufferDesc.mColorAttachments.size());
			uint32_t SampleCount = 0;
			auto ConsumeAttachment = [&SampleCount](const FArdaRHIFramebufferTarget& Target,
			                             EArdaRHIFormat& OutFormat) -> FArdaRHIStatus
			{
				if (!Target.mTexture)
				{
					return Invalid("Framebuffer attachments must have textures.");
				}
				OutFormat = Target.mAttachment.mFormat != EArdaRHIFormat::Unknown ? Target.mAttachment.mFormat
				                                                                  : Target.mTexture->GetDesc().mFormat;
				if (OutFormat == EArdaRHIFormat::Unknown)
				{
					return Invalid("Framebuffer attachment format is unknown.");
				}
				const uint32_t AttachmentSamples = Target.mTexture->GetDesc().mSampleCount;
				if (SampleCount != 0 && SampleCount != AttachmentSamples)
				{
					return Invalid("Framebuffer attachments have incompatible sample counts.");
				}
				SampleCount = AttachmentSamples;
				return {};
			};

			for (const auto& Target : FramebufferDesc.mColorAttachments)
			{
				EArdaRHIFormat Format = EArdaRHIFormat::Unknown;
				if (auto Status = ConsumeAttachment(Target, Format); !Status)
				{
					return Status;
				}
				ColorFormats.push_back(Format);
			}

			EArdaRHIFormat DepthFormat = EArdaRHIFormat::Unknown;
			if (FramebufferDesc.mDepthAttachment.mTexture)
			{
				if (auto Status = ConsumeAttachment(FramebufferDesc.mDepthAttachment, DepthFormat); !Status)
				{
					return Status;
				}
			}

			if (Out.mColorFormats.empty())
			{
				Out.mColorFormats = ColorFormats;
			}
			else if (Out.mColorFormats != ColorFormats)
			{
				return Invalid("Graphics initializer color formats do not match the framebuffer.");
			}

			if (Out.mDepthFormat == EArdaRHIFormat::Unknown)
			{
				Out.mDepthFormat = DepthFormat;
			}
			else if (Out.mDepthFormat != DepthFormat)
			{
				return Invalid("Graphics initializer depth format does not match the framebuffer.");
			}

			if (SampleCount == 0)
			{
				return Invalid("A framebuffer must contain at least one attachment.");
			}
			if (Out.mSampleCount == 0)
			{
				Out.mSampleCount = SampleCount;
			}
			else if (Out.mSampleCount != SampleCount)
			{
				return Invalid("Graphics initializer sample count does not match the framebuffer.");
			}

			return Validate(Out);
		}
	}

	struct FArdaPipelineStateCache::FArdaImpl
	{
		template <typename Pipeline>
		struct TArdaEntry
		{
			Pipeline mPipeline;
			uint64_t mLastUse = 0;
			bool mbInFlight = false;
		};

		template <typename Desc, typename Pipeline>
		using TArdaEntryMap = eastl::unordered_map<Desc, TArdaEntry<Pipeline>, FArdaPipelineDescHash>;

		explicit FArdaImpl(FArdaRHIDeviceRef InDevice, FArdaPipelineStateCacheConfiguration InConfiguration)
		    : mDevice(eastl::move(InDevice)),
		      mConfiguration(InConfiguration)
		{
		}

		template <typename Map>
		static void EvictTo(Map& Entries, size_t Capacity)
		{
			while (Entries.size() > Capacity)
			{
				auto Victim = Entries.end();
				for (auto It = Entries.begin(); It != Entries.end(); ++It)
				{
					if (It->second.mbInFlight)
					{
						continue;
					}
					if (Victim == Entries.end() || It->second.mLastUse < Victim->second.mLastUse)
					{
						Victim = It;
					}
				}
				if (Victim == Entries.end())
				{
					break;
				}
				Entries.erase(Victim);
			}
		}

		void AddDiagnostic(EArdaPipelineStateKind Kind,
		    const FArdaRHIStatus& Status,
		    size_t Hash,
		    const eastl::string& DebugName)
		{
			if (mConfiguration.mMaxDiagnostics == 0)
			{
				return;
			}
			if (mDiagnostics.size() == mConfiguration.mMaxDiagnostics)
			{
				mDiagnostics.erase(mDiagnostics.begin());
			}
			mDiagnostics.push_back({Kind, Status.mCode, Hash, DebugName, Status.mMessage});
		}

		FArdaRHIStatus CheckDevice(const IArdaRHIDevice* RequestingDevice,
		    EArdaPipelineStateKind Kind,
		    size_t Hash,
		    const eastl::string& DebugName)
		{
			if (!mDevice)
			{
				auto Status =
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Pipeline state cache has no device.");
				AddDiagnostic(Kind, Status, Hash, DebugName);
				return Status;
			}
			if (RequestingDevice != nullptr && RequestingDevice != mDevice.Get())
			{
				auto Status = FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
				    "Pipeline state cache was used with a different device.");
				AddDiagnostic(Kind, Status, Hash, DebugName);
				return Status;
			}
			return {};
		}

		template <typename Map, typename Desc, typename Pipeline>
		FArdaRHIStatus GetOrCreate(Map& Entries,
		    const Desc& CanonicalDesc,
		    const FArdaRHIStatus& PreparationStatus,
		    EArdaPipelineStateKind Kind,
		    size_t Capacity,
		    Pipeline& OutPipeline,
		    const IArdaRHIDevice* RequestingDevice)
		{
			OutPipeline.Reset();
			const size_t Hash = arda::HashValue(CanonicalDesc);
			std::unique_lock<std::mutex> Lock(mMutex);
			if (auto Status = CheckDevice(RequestingDevice, Kind, Hash, CanonicalDesc.mDebugName); !Status)
			{
				return Status;
			}
			if (!PreparationStatus)
			{
				AddDiagnostic(Kind, PreparationStatus, Hash, CanonicalDesc.mDebugName);
				return PreparationStatus;
			}

			for (;;)
			{
				auto It = Entries.find(CanonicalDesc);
				if (It == Entries.end())
				{
					break;
				}
				if (It->second.mbInFlight)
				{
					++mWaits;
					mChanged.wait(Lock,
					    [&Entries, &CanonicalDesc]
					    {
						    const auto Pending = Entries.find(CanonicalDesc);
						    return Pending == Entries.end() || !Pending->second.mbInFlight;
					    });
					continue;
				}
				++mHits;
				It->second.mLastUse = ++mUseSerial;
				OutPipeline = It->second.mPipeline;
				return {};
			}

			++mMisses;
			++mInFlight;
			Entries.emplace(CanonicalDesc, TArdaEntry<Pipeline>{{}, ++mUseSerial, true});
			Lock.unlock();
			auto CreationDesc = CanonicalDesc;
			CreationDesc.mPersistentCacheKey = PersistentPipelineKey(CreationDesc);
			auto Created = CreatePipeline(*mDevice, CreationDesc);
			Lock.lock();
			--mInFlight;
			auto Pending = Entries.find(CanonicalDesc);
			if (!Created)
			{
				++mCreateFailures;
				AddDiagnostic(Kind, Created.mStatus, Hash, CanonicalDesc.mDebugName);
				if (Pending != Entries.end() && Pending->second.mbInFlight)
				{
					Entries.erase(Pending);
				}
				mChanged.notify_all();
				return Created.mStatus;
			}
			OutPipeline = Created.mValue;
			if (Pending != Entries.end() && Pending->second.mbInFlight)
			{
				Pending->second.mPipeline = Created.mValue;
				Pending->second.mbInFlight = false;
				Pending->second.mLastUse = ++mUseSerial;
			}
			EvictTo(Entries, Capacity);
			mChanged.notify_all();
			return {};
		}

		FArdaRHIDeviceRef mDevice;
		FArdaPipelineStateCacheConfiguration mConfiguration;
		mutable std::mutex mMutex;
		std::condition_variable mChanged;
		TArdaEntryMap<FArdaRHIComputePipelineDesc, FArdaRHIComputePipelineRef> mCompute;
		TArdaEntryMap<FArdaRHIGraphicsPipelineDesc, FArdaRHIGraphicsPipelineRef> mGraphics;
		TArdaEntryMap<FArdaRHIMeshletPipelineDesc, FArdaRHIMeshletPipelineRef> mMeshlet;
		TArdaEntryMap<FArdaRHIRayTracingPipelineDesc, FArdaRHIRayTracingPipelineRef> mRayTracing;
		TArdaEntryMap<FArdaRHIWorkGraphPipelineDesc, FArdaRHIWorkGraphPipelineRef> mWorkGraph;
		eastl::vector<FArdaPipelineStateDiagnostic> mDiagnostics;
		uint64_t mUseSerial = 0;
		uint64_t mHits = 0;
		uint64_t mMisses = 0;
		uint64_t mWaits = 0;
		uint64_t mCreateFailures = 0;
		size_t mInFlight = 0;
	};

	FArdaPipelineStateCache::FArdaPipelineStateCache(FArdaRHIDeviceRef Device,
	    FArdaPipelineStateCacheConfiguration Configuration)
	    : mImpl(eastl::make_unique<FArdaImpl>(eastl::move(Device), Configuration))
	{
	}

	FArdaPipelineStateCache::~FArdaPipelineStateCache() = default;

	FArdaRHIStatus FArdaPipelineStateCache::GetOrCreateCompute(const FArdaComputePipelineStateInitializer& Initializer,
	    FArdaRHIComputePipelineRef& OutPipeline,
	    const IArdaRHIDevice* RequestingDevice)
	{
		return mImpl->GetOrCreate(mImpl->mCompute,
		    Initializer.mDesc,
		    FArdaRHIStatus::Success(),
		    EArdaPipelineStateKind::Compute,
		    mImpl->mConfiguration.mMaxComputeEntries,
		    OutPipeline,
		    RequestingDevice);
	}

	FArdaRHIStatus FArdaPipelineStateCache::GetOrCreateGraphics(
	    const FArdaGraphicsPipelineStateInitializer& Initializer,
	    const FArdaRHIFramebufferRef& Framebuffer,
	    FArdaRHIGraphicsPipelineRef& OutPipeline,
	    const IArdaRHIDevice* RequestingDevice)
	{
		FArdaRHIGraphicsPipelineDesc Completed;
		auto CompletionStatus = CompleteFramebufferDesc(Initializer.mDesc, Framebuffer, Completed);
		if (!CompletionStatus)
		{
			Completed = Initializer.mDesc;
		}
		return mImpl->GetOrCreate(mImpl->mGraphics,
		    Completed,
		    CompletionStatus,
		    EArdaPipelineStateKind::Graphics,
		    mImpl->mConfiguration.mMaxGraphicsEntries,
		    OutPipeline,
		    RequestingDevice);
	}

	FArdaRHIStatus FArdaPipelineStateCache::GetOrCreateMeshlet(const FArdaMeshletPipelineStateInitializer& Initializer,
	    const FArdaRHIFramebufferRef& Framebuffer,
	    FArdaRHIMeshletPipelineRef& OutPipeline,
	    const IArdaRHIDevice* RequestingDevice)
	{
		FArdaRHIMeshletPipelineDesc Completed;
		auto CompletionStatus = CompleteFramebufferDesc(Initializer.mDesc, Framebuffer, Completed);
		if (!CompletionStatus)
		{
			Completed = Initializer.mDesc;
		}
		return mImpl->GetOrCreate(mImpl->mMeshlet,
		    Completed,
		    CompletionStatus,
		    EArdaPipelineStateKind::Meshlet,
		    mImpl->mConfiguration.mMaxMeshletEntries,
		    OutPipeline,
		    RequestingDevice);
	}

	FArdaRHIStatus FArdaPipelineStateCache::GetOrCreateRayTracing(
	    const FArdaRayTracingPipelineStateInitializer& Initializer,
	    FArdaRHIRayTracingPipelineRef& OutPipeline,
	    const IArdaRHIDevice* RequestingDevice)
	{
		return mImpl->GetOrCreate(mImpl->mRayTracing,
		    Initializer.mDesc,
		    FArdaRHIStatus::Success(),
		    EArdaPipelineStateKind::RayTracing,
		    mImpl->mConfiguration.mMaxRayTracingEntries,
		    OutPipeline,
		    RequestingDevice);
	}

	FArdaRHIStatus FArdaPipelineStateCache::GetOrCreateWorkGraph(
	    const FArdaWorkGraphPipelineStateInitializer& Initializer,
	    FArdaRHIWorkGraphPipelineRef& OutPipeline,
	    const IArdaRHIDevice* RequestingDevice)
	{
		return mImpl->GetOrCreate(mImpl->mWorkGraph,
		    Initializer.mDesc,
		    FArdaRHIStatus::Success(),
		    EArdaPipelineStateKind::WorkGraph,
		    mImpl->mConfiguration.mMaxWorkGraphEntries,
		    OutPipeline,
		    RequestingDevice);
	}

	FArdaRHIStatus FArdaPipelineStateCache::PrecacheCompute(const FArdaComputePipelineStateInitializer& Initializer,
	    const IArdaRHIDevice* RequestingDevice)
	{
		FArdaRHIComputePipelineRef Pipeline;
		return GetOrCreateCompute(Initializer, Pipeline, RequestingDevice);
	}

	FArdaRHIStatus FArdaPipelineStateCache::PrecacheGraphics(const FArdaGraphicsPipelineStateInitializer& Initializer,
	    const FArdaRHIFramebufferRef& Framebuffer,
	    const IArdaRHIDevice* RequestingDevice)
	{
		FArdaRHIGraphicsPipelineRef Pipeline;
		return GetOrCreateGraphics(Initializer, Framebuffer, Pipeline, RequestingDevice);
	}

	FArdaRHIStatus FArdaPipelineStateCache::PrecacheMeshlet(const FArdaMeshletPipelineStateInitializer& Initializer,
	    const FArdaRHIFramebufferRef& Framebuffer,
	    const IArdaRHIDevice* RequestingDevice)
	{
		FArdaRHIMeshletPipelineRef Pipeline;
		return GetOrCreateMeshlet(Initializer, Framebuffer, Pipeline, RequestingDevice);
	}

	FArdaRHIStatus FArdaPipelineStateCache::PrecacheRayTracing(
	    const FArdaRayTracingPipelineStateInitializer& Initializer,
	    const IArdaRHIDevice* RequestingDevice)
	{
		FArdaRHIRayTracingPipelineRef Pipeline;
		return GetOrCreateRayTracing(Initializer, Pipeline, RequestingDevice);
	}

	FArdaRHIStatus FArdaPipelineStateCache::PrecacheWorkGraph(const FArdaWorkGraphPipelineStateInitializer& Initializer,
	    const IArdaRHIDevice* RequestingDevice)
	{
		FArdaRHIWorkGraphPipelineRef Pipeline;
		return GetOrCreateWorkGraph(Initializer, Pipeline, RequestingDevice);
	}

	FArdaRHIStatus FArdaPipelineStateCache::SetComputePipelineState(IArdaRHICommandList& CommandList,
	    const FArdaComputePipelineStateInitializer& Initializer,
	    FArdaRHIComputeState State)
	{
		auto Status = GetOrCreateCompute(Initializer, State.mPipeline, CommandList.GetDevice());
		return Status ? CommandList.SetComputeState(State) : Status;
	}

	FArdaRHIStatus FArdaPipelineStateCache::SetGraphicsPipelineState(IArdaRHICommandList& CommandList,
	    const FArdaGraphicsPipelineStateInitializer& Initializer,
	    FArdaRHIGraphicsState State)
	{
		auto Status = GetOrCreateGraphics(Initializer, State.mFramebuffer, State.mPipeline, CommandList.GetDevice());
		return Status ? CommandList.SetGraphicsState(State) : Status;
	}

	FArdaRHIStatus FArdaPipelineStateCache::SetMeshletPipelineState(IArdaRHICommandList& CommandList,
	    const FArdaMeshletPipelineStateInitializer& Initializer,
	    FArdaRHIMeshletState State)
	{
		auto Status = GetOrCreateMeshlet(Initializer, State.mFramebuffer, State.mPipeline, CommandList.GetDevice());
		return Status ? CommandList.SetMeshletState(State) : Status;
	}

	void FArdaPipelineStateCache::Trim(size_t MaxComputeEntries, size_t MaxGraphicsEntries)
	{
		Trim(MaxComputeEntries, MaxGraphicsEntries, SIZE_MAX, SIZE_MAX, SIZE_MAX);
	}

	void FArdaPipelineStateCache::Trim(size_t MaxComputeEntries, size_t MaxGraphicsEntries, size_t MaxMeshletEntries)
	{
		Trim(MaxComputeEntries, MaxGraphicsEntries, MaxMeshletEntries, SIZE_MAX, SIZE_MAX);
	}

	void FArdaPipelineStateCache::Trim(size_t MaxComputeEntries,
	    size_t MaxGraphicsEntries,
	    size_t MaxMeshletEntries,
	    size_t MaxRayTracingEntries,
	    size_t MaxWorkGraphEntries)
	{
		std::unique_lock<std::mutex> Lock(mImpl->mMutex);
		mImpl->mChanged.wait(Lock,
		    [this]
		    {
			    return mImpl->mInFlight == 0;
		    });
		FArdaImpl::EvictTo(mImpl->mCompute, MaxComputeEntries);
		FArdaImpl::EvictTo(mImpl->mGraphics, MaxGraphicsEntries);
		FArdaImpl::EvictTo(mImpl->mMeshlet, MaxMeshletEntries);
		FArdaImpl::EvictTo(mImpl->mRayTracing, MaxRayTracingEntries);
		FArdaImpl::EvictTo(mImpl->mWorkGraph, MaxWorkGraphEntries);
	}

	void FArdaPipelineStateCache::Clear()
	{
		Trim(0, 0, 0, 0, 0);
	}

	FArdaPipelineStateCacheStats FArdaPipelineStateCache::GetStats() const
	{
		std::lock_guard<std::mutex> Lock(mImpl->mMutex);
		return {mImpl->mHits,
		    mImpl->mMisses,
		    mImpl->mWaits,
		    mImpl->mCreateFailures,
		    mImpl->mInFlight,
		    mImpl->mCompute.size(),
		    mImpl->mGraphics.size(),
		    mImpl->mMeshlet.size(),
		    mImpl->mRayTracing.size(),
		    mImpl->mWorkGraph.size()};
	}

	eastl::vector<FArdaPipelineStateDiagnostic> FArdaPipelineStateCache::GetDiagnostics() const
	{
		std::lock_guard<std::mutex> Lock(mImpl->mMutex);
		return mImpl->mDiagnostics;
	}

	const IArdaRHIDevice* FArdaPipelineStateCache::GetDevice() const noexcept
	{
		return mImpl->mDevice.Get();
	}
}

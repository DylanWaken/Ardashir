#include "CUDA/ArdaRHICuda.h"
#include "RHI/Device/ArdaRHIDeviceImpl.h"
#include "RHI/Resources/ArdaRHITextureBufferImpl.h"
#include <mutex>

namespace arda::detail
{
	namespace
	{
		template <typename TNativeWrapper, typename TPublicRef, typename TOutNative>
		bool ResolveOwnedOptional(const FArdaRHIDeviceImpl& Device, const TPublicRef& Ref, TOutNative& Out)
		{
			if (!Ref)
			{
				return true;
			}
			auto* Obj = Cast<TNativeWrapper>(Ref.Get());
			if (!Obj || !Device.Owns(Obj))
			{
				return false;
			}
			Out = Obj->mNative;
			return true;
		}

		template <typename TViewImpl, typename TPublicRef>
		TArdaRHIResult<TPublicRef> CreateResourceViewImpl(FArdaRHIDeviceImpl& Device,
		    const TArdaRHIRef<IArdaRHIResource>& Resource,
		    const FArdaRHIViewDesc& Desc,
		    EArdaRHITextureUsage RequiredTextureUsage,
		    const char* UsageError,
		    eastl::shared_ptr<FArdaLifetimeTracker>& Tracker)
		{
			auto* Native = Cast<FArdaResource>(Resource.Get());
			if (!Native || !Device.Owns(Native) ||
			    (!Cast<FArdaTexture>(Resource.Get()) && !Cast<FArdaBuffer>(Resource.Get())))
			{
				return Failure<TPublicRef>(WrongDevice());
			}
			if (auto Status = Validate(Desc); !Status)
			{
				return Failure<TPublicRef>(eastl::move(Status));
			}
			if (const auto* Texture = Cast<FArdaTexture>(Resource.Get());
			    Texture && !HasAnyFlags(Texture->mDesc.mUsage, RequiredTextureUsage))
			{
				return Failure<TPublicRef>(Invalid(UsageError));
			}
			return {TPublicRef(new TViewImpl(Resource, Desc, &Device, Tracker)), {}};
		}
	}

	TArdaRHIResult<eastl::vector<FArdaProviderRayTracingGeometry>> ResolveRayTracingGeometries(
	    FArdaRHIDeviceImpl& Device,
	    const eastl::vector<FArdaRHIRayTracingGeometryDesc>& Geometries)
	{
		eastl::vector<FArdaProviderRayTracingGeometry> Native;
		Native.reserve(Geometries.size());
		for (const auto& Geometry : Geometries)
		{
			FArdaProviderRayTracingGeometry Resolved;
			Resolved.mDesc = Geometry;
			if (!ResolveOwnedOptional<FArdaBuffer>(Device, Geometry.mIndexBuffer, Resolved.mIndexBuffer) ||
			    !ResolveOwnedOptional<FArdaBuffer>(Device,
			        Geometry.mVertexOrAABBBuffer,
			        Resolved.mVertexOrAABBBuffer) ||
			    !ResolveOwnedOptional<FArdaBuffer>(Device,
			        Geometry.mOpacityMicromapIndexBuffer,
			        Resolved.mOpacityMicromapIndexBuffer) ||
			    !ResolveOwnedOptional<FArdaOpacityMicromap>(Device,
			        Geometry.mOpacityMicromap,
			        Resolved.mOpacityMicromap))
			{
				return Failure<eastl::vector<FArdaProviderRayTracingGeometry>>(WrongDevice());
			}

			// Strip facade references at the provider-neutral/native boundary.
			Resolved.mDesc.mIndexBuffer = {};
			Resolved.mDesc.mVertexOrAABBBuffer = {};
			Resolved.mDesc.mOpacityMicromap = {};
			Resolved.mDesc.mOpacityMicromapIndexBuffer = {};
			Native.push_back(eastl::move(Resolved));
		}
		return {eastl::move(Native), {}};
	}

	FArdaRHIStatus FArdaRHIDeviceImpl::ValidateCudaTextureAccess(const FArdaRHITextureDesc& Desc) const
	{
		if (!Desc.mbCudaInterop)
		{
			return {};
		}
		const auto Cuda = GetCudaCapabilities();
		if ((Desc.mDimension == EArdaRHITextureDimension::Texture1DArray ||
		        Desc.mDimension == EArdaRHITextureDimension::Texture2DArray) &&
		    !Cuda.mbLayeredSurfaceAccess)
		{
			return Unsupported("Layered CUDA surfaces are not qualified in this execution mode.");
		}
		if (!Cuda)
		{
			return Unsupported(Cuda.mUnavailableReason.c_str());
		}
		if (!Cuda.mbSurfaceAccess)
		{
			return Unsupported(Cuda.mSurfaceUnavailableReason.c_str());
		}
		return ValidateArdaCudaTexture(Desc);
	}

	FArdaRHIStatus FArdaRHIDeviceImpl::ValidateCudaBufferAccess(const FArdaRHIBufferDesc& Desc) const
	{
		if (!Desc.mbCudaInterop)
		{
			return {};
		}
		const auto Cuda = GetCudaCapabilities();
		return Cuda ? ValidateArdaCudaBuffer(Desc) : Unsupported(Cuda.mUnavailableReason.c_str());
	}

	TArdaRHIResult<FArdaRHITextureRef> FArdaRHIDeviceImpl::CreateTexture(const FArdaRHITextureDesc& Desc)
	{
		if (auto Status = ValidateCudaTextureAccess(Desc); !Status)
		{
			return Failure<FArdaRHITextureRef>(eastl::move(Status));
		}
		if (auto Status = ValidateResourceCapabilities(Desc, GetCapabilities(), QueryFormatSupport(Desc.mFormat));
		    !Status)
		{
			return Failure<FArdaRHITextureRef>(eastl::move(Status));
		}
		auto Native = mAllocator.CreateTexture(Desc);
		if (!Native)
		{
			return Failure<FArdaRHITextureRef>(eastl::move(Native.mStatus));
		}
		return {FArdaRHITextureRef(new FArdaTexture(Desc, eastl::move(Native.mValue), this, mLifetimeTracker)), {}};
	}

	TArdaRHIResult<FArdaRHIBufferRef> FArdaRHIDeviceImpl::CreateBuffer(const FArdaRHIBufferDesc& Desc)
	{
		if (auto Status = ValidateCudaBufferAccess(Desc); !Status)
		{
			return Failure<FArdaRHIBufferRef>(eastl::move(Status));
		}
		if (auto Status = ValidateResourceCapabilities(Desc, GetCapabilities(), QueryFormatSupport(Desc.mFormat));
		    !Status)
		{
			return Failure<FArdaRHIBufferRef>(eastl::move(Status));
		}
		auto Native = mAllocator.CreateBuffer(Desc);
		if (!Native)
		{
			return Failure<FArdaRHIBufferRef>(eastl::move(Native.mStatus));
		}
		return {FArdaRHIBufferRef(new FArdaBuffer(Desc, eastl::move(Native.mValue), this, mLifetimeTracker)), {}};
	}

	TArdaRHIResult<FArdaRHISamplerRef> FArdaRHIDeviceImpl::CreateSampler(const FArdaRHISamplerDesc& Desc)
	{
		if (auto Status = Validate(Desc); !Status)
		{
			return Failure<FArdaRHISamplerRef>(eastl::move(Status));
		}
		std::lock_guard<std::mutex> Lock(mCacheMutex);
		if (auto Existing = mSamplerCache.Find(Desc))
		{
			return {Existing, {}};
		}
		auto Native = mDevice->CreateSampler(Desc);
		if (!Native)
		{
			return Failure<FArdaRHISamplerRef>(eastl::move(Native.mStatus));
		}
		FArdaRHISamplerRef Result(new FArdaSampler(Desc, eastl::move(Native.mValue), this, mLifetimeTracker));
		mSamplerCache.Insert(Desc, Result);
		return {Result, {}};
	}

	TArdaRHIResult<FArdaRHIFramebufferRef> FArdaRHIDeviceImpl::CreateFramebuffer(const FArdaRHIFramebufferDesc& Desc)
	{
		if (auto Status = Validate(Desc); !Status)
		{
			return Failure<FArdaRHIFramebufferRef>(eastl::move(Status));
		}
		FArdaProviderFramebufferCreateInfo Info{Desc};
		Info.mColors.reserve(Desc.mColorAttachments.size());
		for (const auto& Target : Desc.mColorAttachments)
		{
			auto* Texture = Cast<FArdaTexture>(Target.mTexture.Get());
			if (!Texture || !Owns(Texture))
			{
				return Failure<FArdaRHIFramebufferRef>(WrongDevice());
			}
			Info.mColors.push_back({Target, Texture->mNative});
		}
		if (Desc.mDepthAttachment.mTexture)
		{
			auto* Texture = Cast<FArdaTexture>(Desc.mDepthAttachment.mTexture.Get());
			if (!Texture || !Owns(Texture))
			{
				return Failure<FArdaRHIFramebufferRef>(WrongDevice());
			}
			Info.mDepth = {Desc.mDepthAttachment, Texture->mNative};
		}
		const uint32_t MaxAttachments = GetCapabilities().mLimits.mMaxColorAttachments;
		if (MaxAttachments && Desc.mColorAttachments.size() > MaxAttachments)
		{
			return Failure<FArdaRHIFramebufferRef>(
			    Unsupported("Framebuffer exceeds the device color-attachment limit."));
		}
		auto Native = mDevice->CreateFramebuffer(Info);
		if (!Native)
		{
			return Failure<FArdaRHIFramebufferRef>(eastl::move(Native.mStatus));
		}
		return {FArdaRHIFramebufferRef(new FArdaFramebuffer(Desc, eastl::move(Native.mValue), this, mLifetimeTracker)),
		    {}};
	}

	TArdaRHIResult<FArdaRHIStagingTextureRef> FArdaRHIDeviceImpl::CreateStagingTexture(
	    const FArdaRHIStagingTextureDesc& Desc)
	{
		if (auto Status = Validate(Desc.mTexture); !Status)
		{
			return Failure<FArdaRHIStagingTextureRef>(eastl::move(Status));
		}
		if (Desc.mCpuAccess == EArdaRHICpuAccess::None)
		{
			return Failure<FArdaRHIStagingTextureRef>(Invalid("A staging texture requires CPU access."));
		}
		auto Native = mDevice->CreateStagingTexture(Desc);
		if (!Native)
		{
			return Failure<FArdaRHIStagingTextureRef>(eastl::move(Native.mStatus));
		}
		return {FArdaRHIStagingTextureRef(
		            new FArdaStagingTexture(Desc, eastl::move(Native.mValue), this, mLifetimeTracker)),
		    {}};
	}

	TArdaRHIResult<FArdaRHIStagingTextureMapping> FArdaRHIDeviceImpl::MapStagingTexture(
	    const FArdaRHIStagingTextureRef& Texture,
	    const FArdaRHITextureSlice& Slice,
	    EArdaRHICpuAccess Access)
	{
		auto* Native = Cast<FArdaStagingTexture>(Texture.Get());
		if (!Native || !Owns(Native))
		{
			return Failure<FArdaRHIStagingTextureMapping>(WrongDevice());
		}
		if (Access == EArdaRHICpuAccess::None || Access != Native->mDesc.mCpuAccess)
		{
			return Failure<FArdaRHIStagingTextureMapping>(
			    Invalid("Staging texture mapping access does not match its descriptor."));
		}
		return mDevice->MapStagingTexture(Native->mNative, Slice, Access);
	}

	FArdaRHIStatus FArdaRHIDeviceImpl::UnmapStagingTexture(const FArdaRHIStagingTextureRef& Texture)
	{
		auto* Native = Cast<FArdaStagingTexture>(Texture.Get());
		if (!Native || !Owns(Native))
		{
			return WrongDevice();
		}
		return mDevice->UnmapStagingTexture(Native->mNative);
	}

	TArdaRHIResult<FArdaRHIShaderResourceViewRef> FArdaRHIDeviceImpl::CreateShaderResourceView(
	    const TArdaRHIRef<IArdaRHIResource>& Resource,
	    const FArdaRHIViewDesc& Desc)
	{
		return CreateResourceViewImpl<FArdaShaderResourceView, FArdaRHIShaderResourceViewRef>(*this,
		    Resource,
		    Desc,
		    EArdaRHITextureUsage::ShaderResource,
		    "Texture SRVs require ShaderResource usage.",
		    mLifetimeTracker);
	}

	TArdaRHIResult<FArdaRHIUnorderedAccessViewRef> FArdaRHIDeviceImpl::CreateUnorderedAccessView(
	    const TArdaRHIRef<IArdaRHIResource>& Resource,
	    const FArdaRHIViewDesc& Desc)
	{
		return CreateResourceViewImpl<FArdaUnorderedAccessView, FArdaRHIUnorderedAccessViewRef>(*this,
		    Resource,
		    Desc,
		    EArdaRHITextureUsage::UnorderedAccess,
		    "Texture UAVs require UnorderedAccess usage.",
		    mLifetimeTracker);
	}

	TArdaRHIResult<FArdaRHISamplerFeedbackTextureRef> FArdaRHIDeviceImpl::CreateSamplerFeedbackTexture(
	    const FArdaRHITextureRef& PairedTextureRef,
	    const FArdaRHISamplerFeedbackTextureDesc& InputDesc)
	{
		if (GetCapabilities().mSamplerFeedbackTier == EArdaRHISamplerFeedbackTier::None)
		{
			return UnsupportedResult<FArdaRHISamplerFeedbackTextureRef>(
			    "Sampler feedback is unsupported by this device.");
		}
		auto* PairedTexture = Cast<FArdaTexture>(PairedTextureRef.Get());
		if (!PairedTexture || !Owns(PairedTexture))
		{
			return Failure<FArdaRHISamplerFeedbackTextureRef>(WrongDevice());
		}
		if (PairedTexture->mDesc.mDimension != EArdaRHITextureDimension::Texture2D ||
		    PairedTexture->mDesc.mSampleCount != 1)
		{
			return Failure<FArdaRHISamplerFeedbackTextureRef>(
			    Invalid("Sampler feedback requires a non-multisampled 2D paired texture."));
		}
		FArdaRHISamplerFeedbackTextureDesc Desc = InputDesc;
		Desc.mMipRegionX = Desc.mMipRegionX ? Desc.mMipRegionX : 4u;
		Desc.mMipRegionY = Desc.mMipRegionY ? Desc.mMipRegionY : 4u;
		Desc.mMipRegionZ = Desc.mMipRegionZ ? Desc.mMipRegionZ : 1u;
		const auto ValidRegion = [](uint32_t Size, uint32_t Extent)
		{
			return Size >= 4 && (Size & (Size - 1)) == 0 && Size <= Extent / 2;
		};
		if (!ValidRegion(Desc.mMipRegionX, PairedTexture->mDesc.mWidth) ||
		    !ValidRegion(Desc.mMipRegionY, PairedTexture->mDesc.mHeight) || Desc.mMipRegionZ != 1)
		{
			return Failure<FArdaRHISamplerFeedbackTextureRef>(Invalid(
			    "Feedback regions must be powers of two from four to half the paired extent; depth must be one."));
		}
		Desc.mInitialState = Desc.mInitialState == EArdaRHIResourceState::Unknown
		    ? EArdaRHIResourceState::UnorderedAccess
		    : Desc.mInitialState;
		auto Native = mDevice->CreateSamplerFeedbackTexture(PairedTexture->mNative, PairedTexture->mDesc, Desc);
		if (!Native)
		{
			return Failure<FArdaRHISamplerFeedbackTextureRef>(eastl::move(Native.mStatus));
		}
		return {FArdaRHISamplerFeedbackTextureRef(new FArdaSamplerFeedbackTexture(Desc,
		            PairedTextureRef,
		            eastl::move(Native.mValue),
		            this,
		            mLifetimeTracker)),
		    {}};
	}

	TArdaRHIResult<FArdaRHIAccelStructMemoryRequirements> FArdaRHIDeviceImpl::GetAccelStructBuildMemoryRequirements(
	    const FArdaRHIAccelStructDesc& Desc)
	{
		if (!mDevice->GetCapabilities().mRayTracing.mbAccelerationStructures)
		{
			return UnsupportedResult<FArdaRHIAccelStructMemoryRequirements>(
			    "Acceleration structures are unsupported by this device.");
		}
		if (Desc.mbTopLevel == !Desc.mBottomLevelGeometries.empty())
		{
			return Failure<FArdaRHIAccelStructMemoryRequirements>(
			    Invalid("An acceleration structure must be either TLAS or BLAS."));
		}
		if (Desc.mbTopLevel && !Desc.mTopLevelMaxInstances)
		{
			return Failure<FArdaRHIAccelStructMemoryRequirements>(
			    Invalid("A TLAS requires a non-zero maximum instance count."));
		}
		auto Geometries = ResolveRayTracingGeometries(*this, Desc.mBottomLevelGeometries);
		if (!Geometries)
		{
			return Failure<FArdaRHIAccelStructMemoryRequirements>(eastl::move(Geometries.mStatus));
		}
		return mDevice->GetAccelStructBuildMemoryRequirements(Desc, Geometries.mValue);
	}

	TArdaRHIResult<FArdaRHIAccelStructRef> FArdaRHIDeviceImpl::CreateAccelStruct(const FArdaRHIAccelStructDesc& Desc)
	{
		auto Requirements = GetAccelStructBuildMemoryRequirements(Desc);
		if (!Requirements)
		{
			return Failure<FArdaRHIAccelStructRef>(eastl::move(Requirements.mStatus));
		}
		auto Native = mDevice->CreateAccelStruct(Desc, Requirements.mValue);
		if (!Native)
		{
			return Failure<FArdaRHIAccelStructRef>(eastl::move(Native.mStatus));
		}
		const uint64_t Address = mDevice->GetAccelStructDeviceAddress(Native.mValue);
		if (!Address && !Desc.mbVirtual)
		{
			return Failure<FArdaRHIAccelStructRef>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			    "The native acceleration structure has no device address."));
		}
		return {FArdaRHIAccelStructRef(new FArdaAccelStruct(Desc,
		            Requirements.mValue,
		            eastl::move(Native.mValue),
		            Address,
		            this,
		            mLifetimeTracker)),
		    {}};
	}

	TArdaRHIResult<FArdaRHIOpacityMicromapRef> FArdaRHIDeviceImpl::CreateOpacityMicromap(
	    const FArdaRHIOpacityMicromapDesc& Desc)
	{
		if (!mDevice->GetCapabilities().mRayTracing.mbOpacityMicromaps)
		{
			return UnsupportedResult<FArdaRHIOpacityMicromapRef>("Opacity micromaps are unsupported by this device.");
		}
		if (Desc.mCounts.empty() || !Desc.mInputBuffer || !Desc.mPerMicromapDescBuffer)
		{
			return Failure<FArdaRHIOpacityMicromapRef>(Invalid(
			    "An opacity micromap requires usage counts, encoded data, and per-micromap triangle descriptors."));
		}
		if (!Desc.mbTrackLiveness && !Desc.mbAllowUnsafeLivenessOptOut)
		{
			return Failure<FArdaRHIOpacityMicromapRef>(
			    Invalid("Disabling opacity-micromap liveness tracking requires an explicit unsafe opt-out."));
		}
		for (const auto& Count : Desc.mCounts)
		{
			if (!Count.mCount)
			{
				return Failure<FArdaRHIOpacityMicromapRef>(Invalid("Opacity-micromap usage counts must be non-zero."));
			}
		}
		auto* Input = Cast<FArdaBuffer>(Desc.mInputBuffer.Get());
		auto* Triangles = Cast<FArdaBuffer>(Desc.mPerMicromapDescBuffer.Get());
		if (!Input || !Triangles || !Owns(Input) || !Owns(Triangles))
		{
			return Failure<FArdaRHIOpacityMicromapRef>(WrongDevice());
		}
		if (Desc.mInputBufferOffset >= Input->mDesc.mByteSize ||
		    Desc.mPerMicromapDescBufferOffset >= Triangles->mDesc.mByteSize || Desc.mInputBufferOffset % 256u ||
		    Desc.mPerMicromapDescBufferOffset % 256u)
		{
			return Failure<FArdaRHIOpacityMicromapRef>(
			    Invalid("Opacity-micromap input offsets must be in range and 256-byte aligned."));
		}
		if (!HasAnyFlags(Input->mDesc.mUsage, EArdaRHIBufferUsage::OpacityMicromapBuildInput) ||
		    !HasAnyFlags(Triangles->mDesc.mUsage, EArdaRHIBufferUsage::OpacityMicromapBuildInput))
		{
			return Failure<FArdaRHIOpacityMicromapRef>(
			    Invalid("Opacity-micromap inputs require OpacityMicromapBuildInput buffer usage."));
		}
		FArdaRHIOpacityMicromapDesc NativeDesc = Desc;
		NativeDesc.mInputBuffer = {};
		NativeDesc.mPerMicromapDescBuffer = {};
		auto Native = mDevice->CreateOpacityMicromap(NativeDesc, Input->mNative, Triangles->mNative);
		if (!Native)
		{
			return Failure<FArdaRHIOpacityMicromapRef>(eastl::move(Native.mStatus));
		}
		const uint64_t Address = mDevice->GetOpacityMicromapDeviceAddress(Native.mValue);
		if (!Address)
		{
			return Failure<FArdaRHIOpacityMicromapRef>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			    "The native opacity micromap has no storage address."));
		}
		return {FArdaRHIOpacityMicromapRef(
		            new FArdaOpacityMicromap(Desc, eastl::move(Native.mValue), Address, this, mLifetimeTracker)),
		    {}};
	}

	TArdaRHIResult<uint64_t> FArdaRHIDeviceImpl::GetAccelStructCompactedSize(const FArdaRHIAccelStructRef& Ref)
	{
		auto* AccelStruct = Cast<FArdaAccelStruct>(Ref.Get());
		if (!AccelStruct || !Owns(AccelStruct))
		{
			return Failure<uint64_t>(WrongDevice());
		}
		if (!HasAnyFlags(AccelStruct->mDesc.mBuildFlags, EArdaRHIAccelStructBuildFlags::AllowCompaction))
		{
			return Failure<uint64_t>(Invalid("Compacted size requires AllowCompaction at creation."));
		}
		if (AccelStruct->GetBuildState() == EArdaRHIAccelStructBuildState::Unbuilt)
		{
			return Failure<uint64_t>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Compacted size is unavailable before a successful build."));
		}
		return mDevice->GetAccelStructCompactedSize(AccelStruct->mNative);
	}

	TArdaRHIResult<uint64_t> FArdaRHIDeviceImpl::GetOpacityMicromapCompactedSize(const FArdaRHIOpacityMicromapRef& Ref)
	{
		auto* Micromap = Cast<FArdaOpacityMicromap>(Ref.Get());
		if (!Micromap || !Owns(Micromap))
		{
			return Failure<uint64_t>(WrongDevice());
		}
		if (!HasAnyFlags(Micromap->mDesc.mFlags, EArdaRHIOpacityMicromapBuildFlags::AllowCompaction))
		{
			return Failure<uint64_t>(Invalid("Compacted size requires AllowCompaction at creation."));
		}
		if (Micromap->GetBuildState() == EArdaRHIAccelStructBuildState::Unbuilt)
		{
			return Failure<uint64_t>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Compacted size is unavailable before a successful micromap build."));
		}
		return mDevice->GetOpacityMicromapCompactedSize(Micromap->mNative);
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaRHIDeviceImpl::GetAccelStructMemoryRequirements(
	    const FArdaRHIAccelStructRef& Ref)
	{
		auto* AccelStruct = Cast<FArdaAccelStruct>(Ref.Get());
		if (!AccelStruct || !Owns(AccelStruct))
		{
			return Failure<FArdaRHIMemoryRequirements>(WrongDevice());
		}
		FArdaRHIMemoryRequirements Result;
		Result.mSize = AccelStruct->mRequirements.mResultSize;
		Result.mAlignment = AccelStruct->mRequirements.mResultAlignment;
		return {Result, {}};
	}
}

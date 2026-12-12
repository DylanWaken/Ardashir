#include "ArdaD3D12Internal.h"

namespace arda::d3d12_detail
{
	TArdaRHIResult<D3D12_CPU_DESCRIPTOR_HANDLE> FArdaD3D12ProviderDevice::GetAttachmentView(FArdaD3D12Texture& Texture,
	    FArdaRHITextureSubresourceRange Range,
	    bool bDepth,
	    EArdaRHIFormat Format,
	    bool bReadOnly)
	{
		Range = Range.Resolve(Texture.mDesc);
		Range.mMipLevelCount = 1;
		Format = Format == EArdaRHIFormat::Unknown ? Texture.mDesc.mFormat : Format;
		if (Format != Texture.mDesc.mFormat)
		{
			return Fail<D3D12_CPU_DESCRIPTOR_HANDLE>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "D3D12 framebuffer format reinterpretation is not supported by this provider."));
		}
		std::lock_guard<std::mutex> Lock(Texture.mAttachmentMutex);
		for (const auto& View : Texture.mAttachmentViews)
		{
			if (View.mRange == Range && View.mbDepth == bDepth && View.mFormat == Format &&
			    View.mbReadOnly == bReadOnly)
			{
				return {View.mHandle, {}};
			}
		}

		const auto Native = Texture.mResource->GetDesc();
		if (bDepth && Native.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D)
		{
			return Fail<D3D12_CPU_DESCRIPTOR_HANDLE>(
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "A 3D texture cannot be a depth attachment."));
		}
		FArdaD3D12Texture::FArdaAttachmentView View;
		View.mRange = Range;
		View.mbDepth = bDepth;
		View.mbReadOnly = bReadOnly;
		View.mFormat = Format;
		D3D12_DESCRIPTOR_HEAP_DESC HeapDesc{};
		HeapDesc.Type = bDepth ? D3D12_DESCRIPTOR_HEAP_TYPE_DSV : D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		HeapDesc.NumDescriptors = 1;
		ARDA_D3D12_TRY_RET(D3D12_CPU_DESCRIPTOR_HANDLE,
		    mD3DDevice->CreateDescriptorHeap(&HeapDesc, IID_PPV_ARGS(&View.mHeap)),
		    "Failed to create a D3D12 attachment view heap.");
		View.mHandle = View.mHeap->GetCPUDescriptorHandleForHeapStart();
		const UINT Mip = Range.mBaseMipLevel;
		const UINT Slice = Range.mBaseArraySlice;
		const UINT Count = Range.mArraySliceCount;
		if (bDepth)
		{
			D3D12_DEPTH_STENCIL_VIEW_DESC Desc{};
			Desc.Format = ToDxgi(Format);
			if (bReadOnly)
			{
				Desc.Flags = D3D12_DSV_FLAG_READ_ONLY_DEPTH;
				if (GetArdaRHIFormatInfo(Format).mbStencil)
				{
					Desc.Flags |= D3D12_DSV_FLAG_READ_ONLY_STENCIL;
				}
			}
			if (Native.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D)
			{
				Desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE1DARRAY;
				Desc.Texture1DArray = {Mip, Slice, Count};
			}
			else if (Native.SampleDesc.Count > 1)
			{
				Desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY;
				Desc.Texture2DMSArray = {Slice, Count};
			}
			else
			{
				Desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
				Desc.Texture2DArray = {Mip, Slice, Count};
			}
			mD3DDevice->CreateDepthStencilView(Texture.mResource.Get(), &Desc, View.mHandle);
		}
		else
		{
			D3D12_RENDER_TARGET_VIEW_DESC Desc{};
			Desc.Format = ToDxgi(Format);
			if (Native.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D)
			{
				Desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D;
				Desc.Texture3D = {Mip, 0, eastl::max(1u, Texture.mDesc.mDepth >> Mip)};
			}
			else if (Native.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D)
			{
				Desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE1DARRAY;
				Desc.Texture1DArray = {Mip, Slice, Count};
			}
			else if (Native.SampleDesc.Count > 1)
			{
				Desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY;
				Desc.Texture2DMSArray = {Slice, Count};
			}
			else
			{
				Desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
				Desc.Texture2DArray = {Mip, Slice, Count, 0};
			}
			mD3DDevice->CreateRenderTargetView(Texture.mResource.Get(), &Desc, View.mHandle);
		}
		const auto Handle = View.mHandle;
		Texture.mAttachmentViews.push_back(eastl::move(View));
		return {Handle, {}};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::CreateTextureViews(FArdaD3D12Texture& Texture)
	{
		for (bool bDepth : {false, true})
		{
			if (!HasAnyFlags(Texture.mDesc.mUsage,
			        bDepth ? EArdaRHITextureUsage::DepthStencil : EArdaRHITextureUsage::RenderTarget))
			{
				continue;
			}
			const auto View = GetAttachmentView(Texture, {}, bDepth);
			if (!View)
			{
				return View.mStatus;
			}
			(bDepth ? Texture.mDsv : Texture.mRtv) = View.mValue;
		}
		return {};
	}

	bool FArdaD3D12ProviderDevice::CanReuseTexture(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc) const noexcept
	{
		auto* Texture = As<FArdaD3D12Texture>(Object);
		if (!Texture->mResource || Texture->mCudaMapping || Texture->mDesc.mbTiled)
		{
			return false;
		}
		// The cache invokes this only after all recording and submission leases have retired.
		// Reuse must preserve the requested initial state without inventing a native transition.
		std::lock_guard<std::mutex> Lock(Texture->mStateMutex);
		const size_t Count = TextureSubresourceCount(Desc);
		if (Texture->mAbstractStates.size() != Count || Texture->mNativeStates.size() != Count)
		{
			return false;
		}
		const D3D12_RESOURCE_STATES InitialState = ToD3D12State(Desc.mInitialState);
		for (size_t Index = 0; Index < Count; ++Index)
		{
			if (Texture->mAbstractStates[Index] != Desc.mInitialState || Texture->mNativeStates[Index] != InitialState)
			{
				return false;
			}
		}
		return true;
	}

	bool FArdaD3D12ProviderDevice::CanReuseBuffer(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc) const noexcept
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		if (!Buffer->mResource || Buffer->mCudaMapping || Buffer->mDesc.mbTiled)
		{
			return false;
		}
		// No active lease remains; both state representations must still agree with fresh creation.
		std::lock_guard<std::mutex> Lock(Buffer->mStateMutex);
		const D3D12_RESOURCE_STATES InitialState = Desc.mCpuAccess == EArdaRHICpuAccess::Write
		    ? D3D12_RESOURCE_STATE_GENERIC_READ
		    : (Desc.mCpuAccess == EArdaRHICpuAccess::Read ? D3D12_RESOURCE_STATE_COPY_DEST
		                                                  : ToD3D12State(Desc.mInitialState));
		return Buffer->mbStateKnown && Buffer->mAbstractState == Desc.mInitialState &&
		    Buffer->mNativeState == InitialState;
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateTexture(const FArdaRHITextureDesc& Desc)
	{
		auto Texture = eastl::make_shared<FArdaD3D12Texture>();
		Texture->mDesc = Desc;
		Texture->mAbstractStates.assign(TextureSubresourceCount(Desc), Desc.mInitialState);
		Texture->mNativeStates.assign(TextureSubresourceCount(Desc), ToD3D12State(Desc.mInitialState));
		D3D12_HEAP_PROPERTIES Heap{};
		Heap.Type = D3D12_HEAP_TYPE_DEFAULT;
		Heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
		Heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
		Heap.CreationNodeMask = 1;
		Heap.VisibleNodeMask = 1;
		D3D12_RESOURCE_DESC Resource = ToD3D12ResourceDesc(Desc);
		if (Desc.mbTiled)
		{
			Resource.Layout = D3D12_TEXTURE_LAYOUT_64KB_UNDEFINED_SWIZZLE;
		}
		D3D12_CLEAR_VALUE Clear{};
		D3D12_CLEAR_VALUE* ClearPtr = BuildD3D12ClearValue(Desc, Resource.Format, Clear);
		if (Desc.mbTiled)
		{
			ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
			    mD3DDevice->CreateReservedResource(&Resource,
			        ToD3D12State(Desc.mInitialState),
			        ClearPtr,
			        IID_PPV_ARGS(&Texture->mResource)),
			    "Failed to create a D3D12 reserved texture.");
			if (auto Status = CreateTextureViews(*Texture); !Status)
			{
				return Fail<FArdaProviderObjectRef>(eastl::move(Status));
			}
			return {Texture, {}};
		}
		if (Desc.mbVirtual)
		{
			return {Texture, {}};
		}
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    mD3DDevice->CreateCommittedResource(&Heap,
		        Desc.mbExternalComputeInterop ? D3D12_HEAP_FLAG_SHARED : D3D12_HEAP_FLAG_NONE,
		        &Resource,
		        ToD3D12State(Desc.mInitialState),
		        ClearPtr,
		        IID_PPV_ARGS(&Texture->mResource)),
		    "Failed to create a D3D12 texture.");
		if (auto Status = CreateTextureViews(*Texture); !Status)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Status));
		}
		if (Desc.mbExternalComputeInterop)
		{
			auto Mapping = MapCudaResource(Texture->mResource.Get(), 0, &Desc);
			if (!Mapping)
			{
				return Fail<FArdaProviderObjectRef>(Mapping.mStatus);
			}
			Texture->mCudaMapping = eastl::move(Mapping.mValue);
		}
		Texture->mMemoryAllocationInfo = {Texture->GetIdentity(),
		    mD3DDevice->GetResourceAllocationInfo(0, 1, &Resource).SizeInBytes,
		    true};
		return {Texture, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateSamplerFeedbackTexture(
	    const FArdaProviderObjectRef& PairedObject,
	    const FArdaRHITextureDesc& PairedDesc,
	    const FArdaRHISamplerFeedbackTextureDesc& Desc)
	{
		if (mCapabilities.mSamplerFeedbackTier == EArdaRHISamplerFeedbackTier::None)
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "D3D12 sampler feedback is unsupported by this device."));
		}
		auto* Paired = As<FArdaD3D12Texture>(PairedObject);
		if (!Paired->mResource)
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "The D3D12 paired sampler-feedback texture is invalid."));
		}
		ComPtr<ID3D12Device8> Device8;
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    mD3DDevice.As(&Device8),
		    "The D3D12 device does not expose sampler-feedback APIs.");

		auto Feedback = eastl::make_shared<FArdaD3D12SamplerFeedbackTexture>();
		Feedback->mFeedbackDesc = Desc;
		Feedback->mPairedTexture = PairedObject;
		Feedback->mAllocator = mDescriptorAllocator;
		Feedback->mDesc.mWidth = PairedDesc.mWidth;
		Feedback->mDesc.mHeight = PairedDesc.mHeight;
		Feedback->mDesc.mDepth = 1;
		Feedback->mDesc.mArraySize = PairedDesc.mArraySize;
		Feedback->mDesc.mMipLevels = PairedDesc.mMipLevels;
		Feedback->mDesc.mSampleCount = 1;
		Feedback->mDesc.mDimension = EArdaRHITextureDimension::Texture2D;
		Feedback->mDesc.mUsage = EArdaRHITextureUsage::UnorderedAccess;
		Feedback->mDesc.mInitialState = Desc.mInitialState;
		Feedback->mDesc.mbKeepInitialState = Desc.mbKeepInitialState;
		Feedback->mDesc.mDebugName = Desc.mDebugName;

		D3D12_RESOURCE_DESC1 Resource{};
		Resource.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		Resource.Width = Feedback->mDesc.mWidth;
		Resource.Height = Feedback->mDesc.mHeight;
		Resource.DepthOrArraySize = static_cast<UINT16>(Feedback->mDesc.mArraySize);
		Resource.MipLevels = static_cast<UINT16>(Feedback->mDesc.mMipLevels);
		Resource.Format = Desc.mFormat == EArdaRHISamplerFeedbackFormat::MinMipOpaque
		    ? DXGI_FORMAT_SAMPLER_FEEDBACK_MIN_MIP_OPAQUE
		    : DXGI_FORMAT_SAMPLER_FEEDBACK_MIP_REGION_USED_OPAQUE;
		Resource.SampleDesc.Count = 1;
		Resource.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		Resource.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		Resource.SamplerFeedbackMipRegion = {Desc.mMipRegionX, Desc.mMipRegionY, Desc.mMipRegionZ};
		D3D12_HEAP_PROPERTIES Heap{};
		Heap.Type = D3D12_HEAP_TYPE_DEFAULT;
		Heap.CreationNodeMask = 1;
		Heap.VisibleNodeMask = 1;
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    Device8->CreateCommittedResource2(&Heap,
		        D3D12_HEAP_FLAG_NONE,
		        &Resource,
		        ToD3D12State(Desc.mInitialState),
		        nullptr,
		        nullptr,
		        IID_PPV_ARGS(&Feedback->mResource)),
		    "Failed to create a D3D12 sampler-feedback resource.");

		auto Descriptor = AllocateDescriptors(false, 1);
		if (!Descriptor)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Descriptor.mStatus));
		}
		Feedback->mDescriptor = Descriptor.mValue;
		D3D12_DESCRIPTOR_HEAP_DESC CpuHeapDesc{};
		CpuHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		CpuHeapDesc.NumDescriptors = 1;
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    mD3DDevice->CreateDescriptorHeap(&CpuHeapDesc, IID_PPV_ARGS(&Feedback->mCpuDescriptorHeap)),
		    "Failed to create the D3D12 sampler-feedback CPU descriptor heap.");
		Feedback->mCpuDescriptor = Feedback->mCpuDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
		Device8->CreateSamplerFeedbackUnorderedAccessView(Paired->mResource.Get(),
		    Feedback->mResource.Get(),
		    Feedback->mCpuDescriptor);
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    mD3DDevice->GetDeviceRemovedReason(),
		    "D3D12 rejected the sampler-feedback UAV.");
		mD3DDevice->CopyDescriptorsSimple(1,
		    Feedback->mDescriptor.mCpu,
		    Feedback->mCpuDescriptor,
		    D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		Feedback->mAbstractStates.assign(Feedback->mDesc.mMipLevels * Feedback->mDesc.mArraySize, Desc.mInitialState);
		Feedback->mNativeStates.assign(Feedback->mDesc.mMipLevels * Feedback->mDesc.mArraySize,
		    ToD3D12State(Desc.mInitialState));
		return {Feedback, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateBuffer(const FArdaRHIBufferDesc& Desc)
	{
		auto Buffer = eastl::make_shared<FArdaD3D12Buffer>();
		Buffer->mDesc = Desc;
		D3D12_HEAP_PROPERTIES Heap{};
		Heap.Type = Desc.mCpuAccess == EArdaRHICpuAccess::Write
		    ? D3D12_HEAP_TYPE_UPLOAD
		    : (Desc.mCpuAccess == EArdaRHICpuAccess::Read ? D3D12_HEAP_TYPE_READBACK : D3D12_HEAP_TYPE_DEFAULT);
		Heap.CreationNodeMask = 1;
		Heap.VisibleNodeMask = 1;
		const D3D12_RESOURCE_DESC Resource = ToD3D12ResourceDesc(Desc);
		D3D12_RESOURCE_STATES State = ToD3D12State(Desc.mInitialState);
		if (Heap.Type == D3D12_HEAP_TYPE_UPLOAD)
		{
			State = D3D12_RESOURCE_STATE_GENERIC_READ;
		}
		if (Heap.Type == D3D12_HEAP_TYPE_READBACK)
		{
			State = D3D12_RESOURCE_STATE_COPY_DEST;
		}
		Buffer->mAbstractState = Desc.mInitialState;
		Buffer->mNativeState = State;
		Buffer->mbStateKnown = true;
		if (Desc.mbTiled)
		{
			ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
			    mD3DDevice->CreateReservedResource(&Resource, State, nullptr, IID_PPV_ARGS(&Buffer->mResource)),
			    "Failed to create a D3D12 reserved buffer.");
			return {Buffer, {}};
		}
		if (Desc.mbVirtual)
		{
			return {Buffer, {}};
		}
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    mD3DDevice->CreateCommittedResource(&Heap,
		        Desc.mbExternalComputeInterop ? D3D12_HEAP_FLAG_SHARED : D3D12_HEAP_FLAG_NONE,
		        &Resource,
		        State,
		        nullptr,
		        IID_PPV_ARGS(&Buffer->mResource)),
		    "Failed to create a D3D12 buffer.");
		if (Desc.mbExternalComputeInterop)
		{
			auto Mapping = MapCudaResource(Buffer->mResource.Get(), Desc.mByteSize, nullptr);
			if (!Mapping)
			{
				return Fail<FArdaProviderObjectRef>(Mapping.mStatus);
			}
			Buffer->mCudaMapping = eastl::move(Mapping.mValue);
		}
		Buffer->mMemoryAllocationInfo = {Buffer->GetIdentity(),
		    mD3DDevice->GetResourceAllocationInfo(0, 1, &Resource).SizeInBytes,
		    true};
		return {Buffer, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateHeap(const FArdaRHIHeapDesc& Desc)
	{
		auto Heap = eastl::make_shared<FArdaD3D12Heap>();
		Heap->mDesc = Desc;
		D3D12_HEAP_DESC NativeDesc{};
		NativeDesc.SizeInBytes = Desc.mCapacity;
		NativeDesc.Properties.Type = Desc.mType == EArdaRHIHeapType::Upload
		    ? D3D12_HEAP_TYPE_UPLOAD
		    : (Desc.mType == EArdaRHIHeapType::Readback ? D3D12_HEAP_TYPE_READBACK : D3D12_HEAP_TYPE_DEFAULT);
		NativeDesc.Properties.CreationNodeMask = 1;
		NativeDesc.Properties.VisibleNodeMask = 1;
		NativeDesc.Flags =
		    Desc.mType == EArdaRHIHeapType::DeviceLocal ? D3D12_HEAP_FLAG_NONE : D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    mD3DDevice->CreateHeap(&NativeDesc, IID_PPV_ARGS(&Heap->mHeap)),
		    "Failed to create a D3D12 explicit resource heap.");
		return {Heap, {}};
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaD3D12ProviderDevice::QueryTextureMemoryRequirements(
	    const FArdaRHITextureDesc& Desc)
	{
		D3D12_RESOURCE_DESC Resource = ToD3D12ResourceDesc(Desc);
		if (Desc.mbTiled)
		{
			Resource.Layout = D3D12_TEXTURE_LAYOUT_64KB_UNDEFINED_SWIZZLE;
		}
		const D3D12_RESOURCE_ALLOCATION_INFO Info = mD3DDevice->GetResourceAllocationInfo(0, 1, &Resource);
		if (!Info.SizeInBytes || Info.SizeInBytes == UINT64_MAX)
		{
			return Fail<FArdaRHIMemoryRequirements>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			    "D3D12 could not determine texture allocation requirements."));
		}
		return {{Info.SizeInBytes, Info.Alignment, 0xffffffffu}, {}};
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaD3D12ProviderDevice::QueryBufferMemoryRequirements(
	    const FArdaRHIBufferDesc& Desc)
	{
		const D3D12_RESOURCE_DESC Resource = ToD3D12ResourceDesc(Desc);
		const D3D12_RESOURCE_ALLOCATION_INFO Info = mD3DDevice->GetResourceAllocationInfo(0, 1, &Resource);
		if (!Info.SizeInBytes || Info.SizeInBytes == UINT64_MAX)
		{
			return Fail<FArdaRHIMemoryRequirements>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			    "D3D12 could not determine buffer allocation requirements."));
		}
		return {{Info.SizeInBytes, Info.Alignment, 0xffffffffu}, {}};
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaD3D12ProviderDevice::GetTextureMemoryRequirements(
	    const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc)
	{
		return QueryTextureMemoryRequirements(Desc);
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaD3D12ProviderDevice::GetBufferMemoryRequirements(
	    const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc)
	{
		return QueryBufferMemoryRequirements(Desc);
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::BindTextureMemory(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaProviderObjectRef& HeapObject,
	    uint64_t Offset)
	{
		auto* Texture = As<FArdaD3D12Texture>(Object);
		auto* Heap = As<FArdaD3D12Heap>(HeapObject);
		if (Heap->mDesc.mType != EArdaRHIHeapType::DeviceLocal)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "D3D12 textures require a device-local explicit heap.");
		}
		std::lock_guard<std::mutex> Lock(Texture->mStateMutex);
		if (Texture->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "D3D12 virtual texture memory is already bound.");
		}
		const D3D12_RESOURCE_DESC Resource = ToD3D12ResourceDesc(Desc);
		D3D12_CLEAR_VALUE Clear{};
		D3D12_CLEAR_VALUE* ClearPtr = BuildD3D12ClearValue(Desc, Resource.Format, Clear);
		ARDA_D3D12_TRY(mD3DDevice->CreatePlacedResource(Heap->mHeap.Get(),
		                   Offset,
		                   &Resource,
		                   ToD3D12State(Desc.mInitialState),
		                   ClearPtr,
		                   IID_PPV_ARGS(&Texture->mResource)),
		    "Failed to bind a D3D12 placed texture.");
		Texture->mHeap = HeapObject;
		if (auto Status = CreateTextureViews(*Texture); !Status)
		{
			Texture->mResource.Reset();
			Texture->mHeap.reset();
			return Status;
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::BindBufferMemory(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc,
	    const FArdaProviderObjectRef& HeapObject,
	    uint64_t Offset)
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		auto* Heap = As<FArdaD3D12Heap>(HeapObject);
		std::lock_guard<std::mutex> Lock(Buffer->mStateMutex);
		if (Buffer->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "D3D12 virtual buffer memory is already bound.");
		}
		const D3D12_RESOURCE_DESC Resource = ToD3D12ResourceDesc(Desc);
		const D3D12_RESOURCE_STATES InitialState = Heap->mDesc.mType == EArdaRHIHeapType::Upload
		    ? D3D12_RESOURCE_STATE_GENERIC_READ
		    : (Heap->mDesc.mType == EArdaRHIHeapType::Readback ? D3D12_RESOURCE_STATE_COPY_DEST
		                                                       : ToD3D12State(Desc.mInitialState));
		ARDA_D3D12_TRY(mD3DDevice->CreatePlacedResource(Heap->mHeap.Get(),
		                   Offset,
		                   &Resource,
		                   InitialState,
		                   nullptr,
		                   IID_PPV_ARGS(&Buffer->mResource)),
		    "Failed to bind a D3D12 placed buffer.");
		Buffer->mNativeState = InitialState;
		Buffer->mHeap = HeapObject;
		return {};
	}

	TArdaRHIResult<FArdaRHITextureTiling> FArdaD3D12ProviderDevice::GetTextureTiling(
	    const FArdaProviderObjectRef& Object)
	{
		auto* Texture = As<FArdaD3D12Texture>(Object);
		UINT TileCount = 0;
		D3D12_PACKED_MIP_INFO Packed{};
		D3D12_TILE_SHAPE Shape{};
		UINT SubresourceCount = static_cast<UINT>(
		    Texture->mDesc.mMipLevels * Texture->mDesc.mArraySize * GetArdaRHIFormatPlaneCount(Texture->mDesc.mFormat));
		eastl::vector<D3D12_SUBRESOURCE_TILING> Native(SubresourceCount);
		UINT FirstSubresource = 0;
		mD3DDevice->GetResourceTiling(Texture->mResource.Get(),
		    &TileCount,
		    &Packed,
		    &Shape,
		    &SubresourceCount,
		    FirstSubresource,
		    Native.data());
		FArdaRHITextureTiling Result;
		Result.mTileCount = TileCount;
		Result.mPackedMips = {Packed.NumStandardMips,
		    Packed.NumPackedMips,
		    Packed.NumTilesForPackedMips,
		    Packed.StartTileIndexInOverallResource};
		Result.mTileShape = {Shape.WidthInTexels, Shape.HeightInTexels, Shape.DepthInTexels};
		Result.mSubresources.reserve(SubresourceCount);
		for (UINT Index = 0; Index < SubresourceCount; ++Index)
		{
			const auto& Entry = Native[Index];
			Result.mSubresources.push_back(
			    {Entry.WidthInTiles, Entry.HeightInTiles, Entry.DepthInTiles, Entry.StartTileIndexInOverallResource});
		}
		return {eastl::move(Result), {}};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::SubmitSparseMappings(const FArdaProviderObjectRef& Object,
	    ID3D12Resource* Resource,
	    FArdaD3D12SparseMappings& Published,
	    const eastl::vector<FArdaD3D12SparseUpdate>& Updates,
	    uint64_t TotalBytes,
	    EArdaRHIQueueType QueueType)
	{
		ID3D12CommandQueue* Queue = GetQueue(QueueType);
		if (!Queue)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "The D3D12 sparse mapping queue is unavailable.");
		}
		constexpr uint64_t TileBytes = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
		auto Proposed = Published;
		for (const auto& Update : Updates)
		{
			auto* Heap = AsOrNull<FArdaD3D12Heap>(Update.mHeap);
			if (!Update.mSize || Update.mOffset > TotalBytes || Update.mSize > TotalBytes - Update.mOffset ||
			    Update.mOffset % TileBytes || Update.mSize % TileBytes || Update.mHeapOffset % TileBytes ||
			    Update.mHeapOffset / TileBytes > UINT32_MAX ||
			    (Update.mHeap &&
			        (!Heap || !Heap->mHeap || Update.mHeapOffset > Heap->mHeap->GetDesc().SizeInBytes ||
			            Update.mSize > Heap->mHeap->GetDesc().SizeInBytes - Update.mHeapOffset)) ||
			    !Proposed.Replace(0, Update.mOffset, Update.mSize, Update.mHeap, Update.mHeapOffset))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "D3D12 sparse mappings require aligned ranges within the resource and backing heap.");
			}
		}
		if (Updates.empty())
		{
			return {};
		}
		uint64_t Value = 0;
		{
			std::lock_guard<std::mutex> ExecutionLock(mExecutionMutex);
			// Order the remap after previous uses on every queue, including failed earlier signal attempts.
			for (uint32_t Index = 0; Index < ArdaRHIQueueTypeCount; ++Index)
			{
				auto* Other = GetQueue(static_cast<EArdaRHIQueueType>(Index));
				if (!Other || Other == Queue)
				{
					continue;
				}
				const uint64_t Prior = mQueueFenceValues[Index].fetch_add(1, std::memory_order_relaxed) + 1;
				HRESULT Result = Other->Signal(mQueueFences[Index].Get(), Prior);
				if (SUCCEEDED(Result))
				{
					mQueueLastSubmittedValues[Index].store(Prior, std::memory_order_relaxed);
					Result = Queue->Wait(mQueueFences[Index].Get(), Prior);
				}
				if (FAILED(Result))
				{
					return D3D12Failure("Failed to order a D3D12 sparse mapping after prior queue uses.", Result);
				}
			}
			FArdaD3D12SubmissionLifetime Lifetime;
			Lifetime.mObjects.push_back(Object);
			for (const auto& Range : Published.GetRanges())
			{
				Lifetime.mObjects.push_back(Range.mOwner);
			}
			for (const auto& Range : Proposed.GetRanges())
			{
				Lifetime.mObjects.push_back(Range.mOwner);
			}
			for (const auto& Update : Updates)
			{
				// An intermediate mapping can be superseded within this batch but still reaches the queue.
				Lifetime.mObjects.push_back(Update.mHeap);
			}
			std::lock_guard<std::mutex> SubmissionLock(mSubmissionMutex);
			mPendingSubmissions.push_back({QueueType, UINT64_MAX, eastl::move(Lifetime)});
			for (const auto& Update : Updates)
			{
				D3D12_TILE_RANGE_FLAGS Flags[3]{};
				UINT Counts[3]{};
				UINT Offsets[3]{};
				UINT Count = 0;
				const auto Append = [&](D3D12_TILE_RANGE_FLAGS Flag, uint64_t Bytes, uint64_t Offset)
				{
					if (Bytes)
					{
						Flags[Count] = Flag;
						Counts[Count] = static_cast<UINT>(Bytes / TileBytes);
						Offsets[Count++] = static_cast<UINT>(Offset / TileBytes);
					}
				};
				Append(D3D12_TILE_RANGE_FLAG_SKIP, Update.mOffset, 0);
				Append(Update.mHeap ? D3D12_TILE_RANGE_FLAG_NONE : D3D12_TILE_RANGE_FLAG_NULL,
				    Update.mSize,
				    Update.mHeapOffset);
				Append(D3D12_TILE_RANGE_FLAG_SKIP, TotalBytes - Update.mOffset - Update.mSize, 0);
				auto* Heap = static_cast<FArdaD3D12Heap*>(Update.mHeap.get());
				// A full-resource linear region plus SKIP ranges also handles packed mips and arrays.
				Queue->UpdateTileMappings(Resource,
				    1,
				    nullptr,
				    nullptr,
				    Heap ? Heap->mHeap.Get() : nullptr,
				    Count,
				    Flags,
				    Offsets,
				    Counts,
				    D3D12_TILE_MAPPING_FLAG_NONE);
			}
			// Native updates are accepted before their completion wait. Retain both generations on failure.
			Published = eastl::move(Proposed);
			const auto QueueIndex = GetArdaRHIQueueIndex(QueueType);
			Value = mQueueFenceValues[QueueIndex].fetch_add(1, std::memory_order_relaxed) + 1;
			mPendingSubmissions.back().mQueueValue = Value;
			ARDA_D3D12_TRY(Queue->Signal(mQueueFences[QueueIndex].Get(), Value),
			    "Failed to signal D3D12 sparse mapping retirement.");
			mQueueLastSubmittedValues[QueueIndex].store(Value, std::memory_order_relaxed);
		}
		return WaitForSubmission(EncodeQueueSubmission(QueueType, Value));
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::UpdateTextureTileMappings(const FArdaProviderObjectRef& Object,
	    const eastl::vector<FArdaProviderTextureTileMapping>& Mappings,
	    EArdaRHIQueueType QueueType)
	{
		auto* Texture = AsOrNull<FArdaD3D12Texture>(Object);
		auto Tiling = GetTextureTiling(Object);
		if (!Tiling)
		{
			return Tiling.mStatus;
		}
		std::lock_guard<std::mutex> Lock(Texture->mSparseMutex);
		constexpr uint64_t TileBytes = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
		const auto& Info = Tiling.mValue;
		const uint64_t TilesPerLayer = Info.mTileCount / Texture->mDesc.mArraySize;
		const bool bVolume = Texture->mDesc.mDimension == EArdaRHITextureDimension::Texture3D;
		eastl::vector<FArdaD3D12SparseUpdate> Updates;
		const auto InvalidMapping = []
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "D3D12 texture tile coordinates, counts, or dimensions exceed the native tiling.");
		};
		for (const auto& Mapping : Mappings)
		{
			for (size_t Index = 0; Index < Mapping.mCoordinates.size(); ++Index)
			{
				const auto& Coordinate = Mapping.mCoordinates[Index];
				const auto& Region = Mapping.mRegions[Index];
				if (Coordinate.mMipLevel >= Texture->mDesc.mMipLevels ||
				    Coordinate.mArrayLevel >= Texture->mDesc.mArraySize)
				{
					return InvalidMapping();
				}
				const uint32_t Subresource = Coordinate.mMipLevel + Coordinate.mArrayLevel * Texture->mDesc.mMipLevels;
				const auto& Shape = Info.mSubresources[Subresource];
				const bool bBox = Region.mWidth && Region.mHeight && Region.mDepth;
				const bool bPacked = Coordinate.mMipLevel >= Info.mPackedMips.mStandardMipCount;
				uint64_t Start = 0;
				if (bPacked)
				{
					if (bBox || Coordinate.mY || Coordinate.mZ || Coordinate.mX >= Info.mPackedMips.mPackedMipTileCount)
					{
						return InvalidMapping();
					}
					Start = TilesPerLayer * Coordinate.mArrayLevel + Info.mPackedMips.mStartTileIndex + Coordinate.mX;
				}
				else
				{
					if (Coordinate.mX >= Shape.mWidthInTiles || Coordinate.mY >= Shape.mHeightInTiles ||
					    Coordinate.mZ >= Shape.mDepthInTiles)
					{
						return InvalidMapping();
					}
					Start = Shape.mStartTileIndex + Coordinate.mX +
					    (uint64_t(Coordinate.mZ) * Shape.mHeightInTiles + Coordinate.mY) * Shape.mWidthInTiles;
				}
				if (!bBox)
				{
					const uint64_t Plane = uint64_t(eastl::max(1u, Region.mWidth)) * eastl::max(1u, Region.mHeight);
					const uint64_t Depth = eastl::max(1u, Region.mDepth);
					if (!Region.mTileCount && Plane > UINT32_MAX / Depth)
					{
						return InvalidMapping();
					}
					const uint64_t Count = Region.mTileCount ? Region.mTileCount : Plane * Depth;
					Updates.push_back(
					    {Start * TileBytes, Count * TileBytes, Mapping.mByteOffsets[Index], Mapping.mHeap});
					continue;
				}
				const uint64_t PlaneCount = uint64_t(Region.mWidth) * Region.mHeight;
				if (Region.mWidth > Shape.mWidthInTiles - Coordinate.mX ||
				    Region.mHeight > Shape.mHeightInTiles - Coordinate.mY ||
				    Region.mDepth > (bVolume ? Shape.mDepthInTiles - Coordinate.mZ
				                             : Texture->mDesc.mArraySize - Coordinate.mArrayLevel) ||
				    PlaneCount > UINT32_MAX / Region.mDepth ||
				    (Region.mTileCount && Region.mTileCount != PlaneCount * Region.mDepth))
				{
					return InvalidMapping();
				}
				uint64_t HeapOffset = Mapping.mByteOffsets[Index];
				for (uint32_t Z = 0; Z < Region.mDepth; ++Z)
				{
					const uint64_t SliceStart =
					    Start + Z * (bVolume ? uint64_t(Shape.mWidthInTiles) * Shape.mHeightInTiles : TilesPerLayer);
					for (uint32_t Y = 0; Y < Region.mHeight; ++Y)
					{
						const uint64_t Size = uint64_t(Region.mWidth) * TileBytes;
						if (HeapOffset > UINT64_MAX - Size)
						{
							return InvalidMapping();
						}
						Updates.push_back({(SliceStart + uint64_t(Y) * Shape.mWidthInTiles) * TileBytes,
						    Size,
						    HeapOffset,
						    Mapping.mHeap});
						HeapOffset += Size;
					}
				}
			}
		}
		return SubmitSparseMappings(Object,
		    Texture->mResource.Get(),
		    Texture->mSparseMappings,
		    Updates,
		    uint64_t(Info.mTileCount) * TileBytes,
		    QueueType);
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::UpdateBufferTileMappings(const FArdaProviderObjectRef& Object,
	    const eastl::vector<FArdaProviderBufferTileMapping>& Mappings,
	    EArdaRHIQueueType QueueType)
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		std::lock_guard<std::mutex> Lock(Buffer->mSparseMutex);
		eastl::vector<FArdaD3D12SparseUpdate> Updates;
		for (const auto& Mapping : Mappings)
		{
			if (Mapping.mbCommit && !Mapping.mHeap)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Committed D3D12 buffer tiles require a heap.");
			}
			Updates.push_back({Mapping.mBufferOffset,
			    Mapping.mByteSize,
			    Mapping.mHeapOffset,
			    Mapping.mbCommit ? Mapping.mHeap : FArdaProviderObjectRef{}});
		}
		UINT TotalTiles = 0;
		mD3DDevice->GetResourceTiling(Buffer->mResource.Get(), &TotalTiles, nullptr, nullptr, nullptr, 0, nullptr);
		return SubmitSparseMappings(Object,
		    Buffer->mResource.Get(),
		    Buffer->mSparseMappings,
		    Updates,
		    uint64_t(TotalTiles) * D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT,
		    QueueType);
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::CommitReservedResource(const FArdaProviderObjectRef& Object,
	    bool bTexture,
	    uint64_t RequestedBytes,
	    EArdaRHIQueueType QueueType)
	{
		auto* Texture = bTexture ? As<FArdaD3D12Texture>(Object) : nullptr;
		auto* Buffer = !bTexture ? As<FArdaD3D12Buffer>(Object) : nullptr;
		ID3D12Resource* Resource = Texture ? Texture->mResource.Get() : Buffer->mResource.Get();
		std::lock_guard<std::mutex> Lock(Texture ? Texture->mSparseMutex : Buffer->mSparseMutex);
		auto& Published = Texture ? Texture->mSparseMappings : Buffer->mSparseMappings;
		UINT TotalTiles = 0;
		D3D12_PACKED_MIP_INFO Packed{};
		mD3DDevice->GetResourceTiling(Resource, &TotalTiles, &Packed, nullptr, nullptr, 0, nullptr);
		constexpr uint64_t TileBytes = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
		const uint64_t TotalBytes = uint64_t(TotalTiles) * TileBytes;
		uint64_t Bytes = 0;
		if (!CalculateArdaSparsePrefixSize(RequestedBytes, TotalBytes, TileBytes, Bytes))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Invalid D3D12 reserved-resource size.");
		}
		if (Texture && Packed.NumPackedMips && Bytes && Bytes < TotalBytes)
		{
			// Packed mip tails must remain entirely mapped or unmapped for each array slice.
			const uint64_t LayerTiles = TotalTiles / Texture->mDesc.mArraySize;
			const uint64_t Layer = (Bytes / TileBytes) / LayerTiles;
			const uint64_t TailBegin = Layer * LayerTiles + Packed.StartTileIndexInOverallResource;
			if (Bytes / TileBytes > TailBegin)
			{
				Bytes = (TailBegin + Packed.NumTilesForPackedMips) * TileBytes;
			}
		}
		eastl::vector<FArdaD3D12SparseUpdate> Updates;
		const auto AllocateGap = [&](uint64_t Begin, uint64_t End) -> FArdaRHIStatus
		{
			if (Begin == End)
			{
				return {};
			}
			auto Heap = eastl::make_shared<FArdaD3D12Heap>();
			D3D12_HEAP_DESC Desc{};
			Desc.SizeInBytes = End - Begin;
			Heap->mDesc.mCapacity = Desc.SizeInBytes;
			Desc.Alignment = TileBytes;
			Desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
			Desc.Properties.CreationNodeMask = Desc.Properties.VisibleNodeMask = 1;
			Desc.Flags = Buffer ? D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS : D3D12_HEAP_FLAG_NONE;
			ARDA_D3D12_TRY(mD3DDevice->CreateHeap(&Desc, IID_PPV_ARGS(&Heap->mHeap)),
			    "Failed to allocate incremental D3D12 reserved-resource backing.");
			Updates.push_back({Begin, End - Begin, 0, Heap});
			return {};
		};
		uint64_t Cursor = 0;
		for (const auto& Range : Published.GetRanges())
		{
			if (Cursor >= Bytes)
			{
				break;
			}
			if (Range.mBegin > Cursor)
			{
				if (auto Status = AllocateGap(Cursor, eastl::min(Bytes, Range.mBegin)); !Status)
				{
					return Status;
				}
			}
			Cursor = eastl::min(Bytes, Range.mEnd);
		}
		if (auto Status = AllocateGap(Cursor, Bytes); !Status)
		{
			return Status;
		}
		if (Bytes < TotalBytes)
		{
			Updates.push_back({Bytes, TotalBytes - Bytes, 0, {}});
		}
		return SubmitSparseMappings(Object, Resource, Published, Updates, TotalBytes, QueueType);
	}

	TArdaRHIResult<FArdaRHIStreamingBudget> FArdaD3D12ProviderDevice::QueryStreamingBudget(bool bLocalMemory) const
	{
		if (!mDxgiAdapter)
		{
			return Fail<FArdaRHIStreamingBudget>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "DXGI memory-budget telemetry is unavailable."));
		}
		DXGI_QUERY_VIDEO_MEMORY_INFO Info{};
		ARDA_D3D12_TRY_RET(FArdaRHIStreamingBudget,
		    mDxgiAdapter->QueryVideoMemoryInfo(0,
		        bLocalMemory ? DXGI_MEMORY_SEGMENT_GROUP_LOCAL : DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL,
		        &Info),
		    "Failed to query the DXGI streaming budget.");
		FArdaRHIStreamingBudget Budget;
		Budget.mBudgetBytes = Info.Budget;
		Budget.mCurrentUsageBytes = Info.CurrentUsage;
		Budget.mAvailableForReservationBytes = Info.AvailableForReservation;
		Budget.mCurrentReservationBytes = Info.CurrentReservation;
		Budget.mbLocalMemory = bLocalMemory;
		return {Budget, {}};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::SetStreamingBudgetReservation(uint64_t Bytes, bool bLocalMemory)
	{
		if (!mDxgiAdapter)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "DXGI memory-budget reservation is unavailable.");
		}
		const HRESULT Result = mDxgiAdapter->SetVideoMemoryReservation(0,
		    bLocalMemory ? DXGI_MEMORY_SEGMENT_GROUP_LOCAL : DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL,
		    Bytes);
		return FAILED(Result) ? D3D12Failure("Failed to set the DXGI streaming reservation.", Result)
		                      : FArdaRHIStatus{};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateStagingTexture(const FArdaRHIStagingTextureDesc& Desc)
	{
		auto Texture = eastl::make_shared<FArdaD3D12StagingTexture>();
		Texture->mDesc = Desc;
		const FArdaRHITextureDesc& TextureDesc = Desc.mTexture;
		D3D12_RESOURCE_DESC Resource = ToD3D12ResourceDesc(TextureDesc);
		Resource.Flags = D3D12_RESOURCE_FLAG_NONE;
		const uint32_t SubresourceCount = TextureSubresourceCount(TextureDesc);
		Texture->mFootprints.resize(SubresourceCount);
		Texture->mRowCounts.resize(SubresourceCount);
		Texture->mRowSizes.resize(SubresourceCount);
		UINT64 TotalBytes = 0;
		mD3DDevice->GetCopyableFootprints(&Resource,
		    0,
		    SubresourceCount,
		    0,
		    Texture->mFootprints.data(),
		    Texture->mRowCounts.data(),
		    Texture->mRowSizes.data(),
		    &TotalBytes);
		if (!TotalBytes)
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "D3D12 staging texture has no copyable footprint."));
		}
		auto Buffer = CreateD3D12BufferResource(mD3DDevice.Get(),
		    TotalBytes,
		    Desc.mCpuAccess == EArdaRHICpuAccess::Read ? D3D12_HEAP_TYPE_READBACK : D3D12_HEAP_TYPE_UPLOAD,
		    Desc.mCpuAccess == EArdaRHICpuAccess::Read ? D3D12_RESOURCE_STATE_COPY_DEST
		                                               : D3D12_RESOURCE_STATE_GENERIC_READ);
		if (!Buffer)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Buffer.mStatus));
		}
		Texture->mResource = eastl::move(Buffer.mValue);
		return {Texture, {}};
	}

	TArdaRHIResult<FArdaRHIStagingTextureMapping> FArdaD3D12ProviderDevice::MapStagingTexture(
	    const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureSlice& Slice,
	    EArdaRHICpuAccess Access)
	{
		auto* Texture = As<FArdaD3D12StagingTexture>(Object);
		const FArdaRHITextureDesc& Desc = Texture->mDesc.mTexture;
		if (Slice.mMipLevel >= Desc.mMipLevels || Slice.mArraySlice >= Desc.mArraySize ||
		    Slice.mPlane >= GetArdaRHIFormatPlaneCount(Desc.mFormat) || Slice.mX || Slice.mY || Slice.mZ)
		{
			return Fail<FArdaRHIStagingTextureMapping>(
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "D3D12 staging mapping slice is invalid."));
		}
		std::lock_guard<std::mutex> Lock(Texture->mMapMutex);
		if (Texture->mbMapped)
		{
			return Fail<FArdaRHIStagingTextureMapping>(
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "D3D12 staging texture is already mapped."));
		}
		const uint32_t Subresource = ArdaD3D12CalcSubresource(Slice.mMipLevel,
		    Slice.mArraySlice,
		    Slice.mPlane,
		    Desc.mMipLevels,
		    Desc.mArraySize);
		const auto& Footprint = Texture->mFootprints[Subresource];
		const SIZE_T RowCount = static_cast<SIZE_T>(Texture->mRowCounts[Subresource]) * Footprint.Footprint.Depth;
		const SIZE_T ByteSize = RowCount ? static_cast<SIZE_T>(Footprint.Footprint.RowPitch) * (RowCount - 1) +
		        static_cast<SIZE_T>(Texture->mRowSizes[Subresource])
		                                 : 0;
		const D3D12_RANGE ReadRange = Access == EArdaRHICpuAccess::Read
		    ? D3D12_RANGE{static_cast<SIZE_T>(Footprint.Offset), static_cast<SIZE_T>(Footprint.Offset) + ByteSize}
		    : D3D12_RANGE{0, 0};
		void* Data = nullptr;
		ARDA_D3D12_TRY_RET(FArdaRHIStagingTextureMapping,
		    Texture->mResource->Map(0, &ReadRange, &Data),
		    "Failed to map a D3D12 staging texture.");
		Texture->mbMapped = true;
		FArdaRHIStagingTextureMapping Mapping;
		Mapping.mData = static_cast<uint8_t*>(Data) + Footprint.Offset;
		Mapping.mRowPitch = Footprint.Footprint.RowPitch;
		Mapping.mDepthPitch = Mapping.mRowPitch * Texture->mRowCounts[Subresource];
		return {Mapping, {}};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::UnmapStagingTexture(const FArdaProviderObjectRef& Object)
	{
		auto* Texture = As<FArdaD3D12StagingTexture>(Object);
		std::lock_guard<std::mutex> Lock(Texture->mMapMutex);
		if (!Texture->mbMapped)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "D3D12 staging texture is not mapped.");
		}
		Texture->mResource->Unmap(0, nullptr);
		Texture->mbMapped = false;
		return {};
	}

	TArdaRHIResult<void*> FArdaD3D12ProviderDevice::MapBuffer(const FArdaProviderObjectRef& Object,
	    uint64_t Offset,
	    size_t Size)
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		if (!Buffer->mResource)
		{
			return Fail<void*>(
			    FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "D3D12 buffer mapping has no backing allocation."));
		}
		if (Buffer->mDesc.mCpuAccess == EArdaRHICpuAccess::None || Offset > Buffer->mDesc.mByteSize ||
		    Size > Buffer->mDesc.mByteSize - Offset)
		{
			return Fail<void*>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "D3D12 buffer mapping range is invalid or not host visible."));
		}
		const D3D12_RANGE ReadRange = Buffer->mDesc.mCpuAccess == EArdaRHICpuAccess::Read
		    ? D3D12_RANGE{static_cast<SIZE_T>(Offset), static_cast<SIZE_T>(Offset + Size)}
		    : D3D12_RANGE{0, 0};
		void* Data = nullptr;
		ARDA_D3D12_TRY_INFO(void*,
		    mD3DDevice.Get(),
		    Buffer->mResource->Map(0, &ReadRange, &Data),
		    "Failed to map a D3D12 host-visible buffer.");
		return {static_cast<uint8_t*>(Data) + Offset, {}};
	}

	void FArdaD3D12ProviderDevice::UnmapBuffer(const FArdaProviderObjectRef& Object) noexcept
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		if (!Buffer->mResource)
		{
			return;
		}
		const D3D12_RANGE WrittenRange{0, 0};
		Buffer->mResource->Unmap(0, &WrittenRange);
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::ImportTexture(const FArdaRHINativeTextureImportDesc& Desc)
	{
		auto Texture = eastl::make_shared<FArdaD3D12Texture>();
		Texture->mResource = reinterpret_cast<ID3D12Resource*>(Desc.mNativeObject);
		Texture->mDesc = Desc.mTexture;
		Texture->mMemoryAllocationInfo = Desc.mMemoryAllocationInfo;
		Texture->mAbstractStates.assign(TextureSubresourceCount(Desc.mTexture), Desc.mTexture.mInitialState);
		Texture->mNativeStates.assign(TextureSubresourceCount(Desc.mTexture),
		    ToD3D12State(Desc.mTexture.mInitialState));
		if (!Texture->mResource)
		{
			return Fail<FArdaProviderObjectRef>(
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Native D3D12 texture is null."));
		}
		if (auto Status = CreateTextureViews(*Texture); !Status)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Status));
		}
		return {Texture, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::ImportBuffer(const FArdaRHINativeBufferImportDesc& Desc)
	{
		auto Buffer = eastl::make_shared<FArdaD3D12Buffer>();
		Buffer->mResource = reinterpret_cast<ID3D12Resource*>(Desc.mNativeObject);
		Buffer->mDesc = Desc.mBuffer;
		Buffer->mMemoryAllocationInfo = Desc.mMemoryAllocationInfo;
		Buffer->mAbstractState = Desc.mBuffer.mInitialState;
		Buffer->mNativeState = ToD3D12State(Desc.mBuffer.mInitialState);
		Buffer->mbStateKnown = true;
		if (!Buffer->mResource)
		{
			return Fail<FArdaProviderObjectRef>(
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Native D3D12 buffer is null."));
		}
		return {Buffer, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateSampler(const FArdaRHISamplerDesc& Desc)
	{
		auto Sampler = eastl::make_shared<FArdaD3D12Sampler>();
		const bool bAnisotropic = Desc.mMaxAnisotropy > 1.f;
		if (bAnisotropic)
		{
			Sampler->mDesc.Filter = Desc.mReduction == EArdaRHISamplerReduction::Comparison
			    ? D3D12_FILTER_COMPARISON_ANISOTROPIC
			    : D3D12_FILTER_ANISOTROPIC;
		}
		else
		{
			const uint32_t Min = Desc.mbMinFilter ? 1u : 0u;
			const uint32_t Mag = Desc.mbMagFilter ? 1u : 0u;
			const uint32_t Mip = Desc.mbMipFilter ? 1u : 0u;
			Sampler->mDesc.Filter = static_cast<D3D12_FILTER>((Min << D3D12_MIN_FILTER_SHIFT) |
			    (Mag << D3D12_MAG_FILTER_SHIFT) | (Mip << D3D12_MIP_FILTER_SHIFT) |
			    (Desc.mReduction == EArdaRHISamplerReduction::Comparison ? D3D12_FILTER_REDUCTION_TYPE_COMPARISON : 0));
		}
		const auto Address = [](EArdaRHISamplerAddressMode Mode)
		{
			switch (Mode)
			{
			case EArdaRHISamplerAddressMode::Wrap:
				return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
			case EArdaRHISamplerAddressMode::Border:
				return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
			case EArdaRHISamplerAddressMode::Mirror:
				return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
			case EArdaRHISamplerAddressMode::MirrorOnce:
				return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
			default:
				return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			}
		};
		Sampler->mDesc.AddressU = Address(Desc.mAddressU);
		Sampler->mDesc.AddressV = Address(Desc.mAddressV);
		Sampler->mDesc.AddressW = Address(Desc.mAddressW);
		Sampler->mDesc.MipLODBias = Desc.mMipBias;
		Sampler->mDesc.MaxAnisotropy = static_cast<UINT>(eastl::max(1.f, Desc.mMaxAnisotropy));
		Sampler->mDesc.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
		Sampler->mDesc.BorderColor[0] = Desc.mBorderColor.mR;
		Sampler->mDesc.BorderColor[1] = Desc.mBorderColor.mG;
		Sampler->mDesc.BorderColor[2] = Desc.mBorderColor.mB;
		Sampler->mDesc.BorderColor[3] = Desc.mBorderColor.mA;
		Sampler->mDesc.MinLOD = 0.f;
		Sampler->mDesc.MaxLOD = D3D12_FLOAT32_MAX;
		return {Sampler, {}};
	}

	TArdaRHIResult<eastl::shared_ptr<IArdaCudaMapping>> FArdaD3D12ProviderDevice::MapCudaResource(
	    ID3D12Resource* Resource,
	    uint64_t BufferSize,
	    const FArdaRHITextureDesc* Texture)
	{
		if (!mCudaContext)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, mCudaCapabilities.mUnavailableReason.c_str())};
		}
		HANDLE Handle = nullptr;
		ARDA_D3D12_TRY_RET(eastl::shared_ptr<IArdaCudaMapping>,
		    mD3DDevice->CreateSharedHandle(Resource, nullptr, GENERIC_ALL, nullptr, &Handle),
		    "Export D3D12 CUDA allocation");
		const auto Desc = Resource->GetDesc();

		// External-memory import describes the native allocation, which can
		// exceed the logical buffer size because of native alignment/padding.
		const auto Allocation = mD3DDevice->GetResourceAllocationInfo(0, 1, &Desc);
		auto Mapping = mCudaContext->ImportMemory(Handle, Allocation.SizeInBytes, BufferSize, Texture);
		CloseHandle(Handle); // CUDA does not consume NT handle ownership.
		return Mapping;
	}
}

#include "ArdaD3D12Internal.h"

namespace arda::d3d12_detail
{
	FArdaD3D12CommandList::FArdaD3D12CommandList(FArdaD3D12ProviderDevice& Device, D3D12_COMMAND_LIST_TYPE Type)
	    : mDevice(Device),
	      mType(Type)
	{
	}

	FArdaRHIStatus FArdaD3D12CommandList::Initialize()
	{
		ComPtr<ID3D12CommandAllocator> Allocator;
		ComPtr<ID3D12GraphicsCommandList> Commands;
		ARDA_D3D12_TRY(mDevice.GetDevice().CreateCommandAllocator(mType, IID_PPV_ARGS(&Allocator)),
		    "Failed to create a D3D12 command allocator.");
		ARDA_D3D12_TRY(
		    mDevice.GetDevice().CreateCommandList(0, mType, Allocator.Get(), nullptr, IID_PPV_ARGS(&Commands)),
		    "Failed to create a D3D12 command list.");
		ARDA_D3D12_TRY(Commands->Close(), "Failed to close a new D3D12 command list.");
		mAllocator = eastl::move(Allocator);
		mCommandList = eastl::move(Commands);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::DispatchCuda(const eastl::vector<FArdaProviderCudaBinding>& Bindings,
	    const eastl::vector<FArdaCudaKernel>& Kernels)
	{
		if (!mbOpen || mType == D3D12_COMMAND_LIST_TYPE_COPY)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "CUDA requires an open graphics or compute command list.");
		}
		if (!mDevice.mCudaContext)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "D3D12 CiG is unavailable.");
		}
		eastl::vector<uint64_t> Arguments;
		for (const auto& B : Bindings)
		{
			const auto& Mapping = B.mType == EArdaComputeBindingType::Buffer
			    ? As<FArdaD3D12Buffer>(B.mObject)->mCudaMapping
			    : As<FArdaD3D12Texture>(B.mObject)->mCudaMapping;
			if (!Mapping)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Resource has no CUDA mapping.");
			}
			Arguments.push_back(Mapping->GetArgument(B.mMipLevel, B.mBufferRange.mByteOffset));
			Retain(B.mObject);
		}
		if (mDevice.mCudaCapabilities.mLaunchMode == EArdaCudaLaunchMode::ContextSwitch)
		{
			return RecordCudaSegment(Kernels, Arguments);
		}
		if (mType != D3D12_COMMAND_LIST_TYPE_DIRECT)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "CiG requires its graphics context queue.");
		}
		if (!mCudaBatch)
		{
			mCudaBatch = mDevice.mCudaContext->CreateBatch();
			Retain(mCudaBatch);
		}
		CommitBarriers();
		EmitUavBarrier();

		// Capture stays on this graphics queue. Barriers bracket access to the
		// shared allocation; retaining the batch ties CUDA objects to fence retirement.
		const auto Status = mCudaBatch->Record(mCommandList.Get(), Kernels, Arguments);
		EmitUavBarrier();

		// CUDA can change native compute bindings; force the next RHI bind to restore them.
		mBoundComputePipeline = nullptr;
		mBoundGraphicsPipeline = nullptr;
		return Status;
	}

	FArdaRHIStatus FArdaD3D12CommandList::RecordCudaSegment(const eastl::vector<FArdaCudaKernel>& Kernels,
	    const eastl::vector<uint64_t>& Arguments)
	{
		auto Segment = eastl::make_shared<FArdaD3D12CudaSegment>();
		Segment->mCudaBatch = mDevice.mCudaContext->CreateBatch();
		ARDA_D3D12_TRY(mDevice.GetDevice().CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&Segment->mHandoff)),
		    "Create CUDA handoff fence");
		HANDLE SharedHandle = nullptr;
		ARDA_D3D12_TRY(mDevice.GetDevice()
		                   .CreateSharedHandle(Segment->mHandoff.Get(), nullptr, GENERIC_ALL, nullptr, &SharedHandle),
		    "Export CUDA handoff fence");
		auto Imported = mDevice.mCudaContext->ImportSemaphore(SharedHandle);
		CloseHandle(SharedHandle);
		if (!Imported)
		{
			return Imported.mStatus;
		}
		Segment->mCudaBatch->SetSynchronization(Imported.mValue, 1, Imported.mValue, 2);
		if (auto Status = Segment->mCudaBatch->Record(nullptr, Kernels, Arguments); !Status)
		{
			return Status;
		}
		ComPtr<ID3D12CommandAllocator> Allocator;
		ComPtr<ID3D12GraphicsCommandList> Commands;
		ARDA_D3D12_TRY(mDevice.GetDevice().CreateCommandAllocator(mType, IID_PPV_ARGS(&Allocator)),
		    "Create CUDA segment allocator");
		ARDA_D3D12_TRY(
		    mDevice.GetDevice().CreateCommandList(0, mType, Allocator.Get(), nullptr, IID_PPV_ARGS(&Commands)),
		    "Create CUDA segment command list");
		CommitBarriers();
		EmitUavBarrier();
		ARDA_D3D12_TRY(mCommandList->Close(), "Close graphics segment before CUDA");
		Segment->mAllocator = eastl::move(mAllocator);
		Segment->mCommands = eastl::move(mCommandList);
		mCudaSegments.push_back(Segment);
		Retain(Segment);
		mAllocator = eastl::move(Allocator);
		mCommandList = eastl::move(Commands);
		EmitUavBarrier();

		// A new native list has no bindings. Replay the last successful state bind.
		const bool bHasState = mBoundGraphicsPipeline || mBoundComputePipeline || mBoundShaderTable;
		mBoundGraphicsPipeline = nullptr;
		mBoundComputePipeline = nullptr;
		mBoundShaderTable = nullptr;
		if (bHasState && mRestoreState)
		{
			const auto Restore = mRestoreState;
			const auto Constants = mPushConstants;
			if (auto Status = Restore(); !Status)
			{
				return Status;
			}
			(void)SetPushConstants(Constants.data(), Constants.size());
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::Open()
	{
		if (mbOpen)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "D3D12 command list is already open.");
		}
		if (mSubmissionFence)
		{
			const uint64_t Completed = mSubmissionFence->GetCompletedValue();
			if (Completed == UINT64_MAX)
			{
				return D3D12Failure("The D3D12 device was removed before command-list reuse.",
				    mDevice.GetDevice().GetDeviceRemovedReason());
			}
			if (Completed < mSubmissionValue)
			{
				// Pending submissions retain the old allocator/list until their fence retires.
				if (auto Status = Initialize(); !Status)
				{
					return Status;
				}
			}
		}
		ARDA_D3D12_TRY(mAllocator->Reset(), "Failed to reset the D3D12 command allocator.");
		ARDA_D3D12_TRY(mCommandList->Reset(mAllocator.Get(), nullptr), "Failed to reset the D3D12 command list.");
		mSubmissionFence.Reset();
		mSubmissionValue = 0;
		CancelTimerQueries();
		mCommandSignatures.clear();
		mRetainedObjects.clear();
		mWorkGraphs.clear();
		mMarkers.clear();
		mbMarkersTruncated = false;
		mCudaBatch.reset();
		mCudaSegments.clear();
		mbContextSubmitted = false;
		mRestoreState = {};
		mPushConstants.clear();
		mPushConstantPipeline = nullptr;
		mTimerQueries.clear();
		mTextureStates.clear();
		mBufferStates.clear();
		mAccelStructStates.clear();
		mCompactedSizeStartStates.clear();
		mBoundGraphicsPipeline = nullptr;
		mBoundComputePipeline = nullptr;
		mBoundShaderTable = nullptr;
		mbAutomaticBarriers = true;
		mbOpen = true;
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::Close()
	{
		if (!mbOpen)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "D3D12 command list is not open.");
		}
		ARDA_D3D12_TRY(mCommandList->Close(), "Failed to close the D3D12 command list.");
		mbOpen = false;
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::Reset()
	{
		if (mbOpen)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "An open D3D12 command list must be closed before reset.");
		}
		return Open();
	}

	FArdaD3D12CommandList::FArdaTextureTracking& FArdaD3D12CommandList::GetTextureTracking(FArdaD3D12Texture& Texture)
	{
		auto Existing = mTextureStates.find(&Texture);
		if (Existing != mTextureStates.end())
		{
			return Existing->second;
		}
		FArdaTextureTracking Tracking;
		{
			std::lock_guard<std::mutex> Lock(Texture.mStateMutex);
			Tracking.mAbstractStates = Texture.mAbstractStates;
			Tracking.mNativeStates = Texture.mNativeStates;
		}
		Tracking.mExpectedStartStates.assign(Tracking.mAbstractStates.size(), EArdaRHIResourceState::Unknown);
		Tracking.mTouchedSubresources.assign(Tracking.mAbstractStates.size(), 0);
		return mTextureStates.emplace(&Texture, eastl::move(Tracking)).first->second;
	}

	FArdaD3D12CommandList::FArdaBufferTracking& FArdaD3D12CommandList::GetBufferTracking(FArdaD3D12Buffer& Buffer)
	{
		auto Existing = mBufferStates.find(&Buffer);
		if (Existing != mBufferStates.end())
		{
			return Existing->second;
		}
		FArdaBufferTracking Tracking;
		{
			std::lock_guard<std::mutex> Lock(Buffer.mStateMutex);
			Tracking.mAbstractState = Buffer.mAbstractState;
			Tracking.mNativeState = Buffer.mNativeState;
			Tracking.mbKnown = Buffer.mbStateKnown;
		}
		return mBufferStates.emplace(&Buffer, Tracking).first->second;
	}

	FArdaRHIStatus FArdaD3D12CommandList::ValidateTrackedStartStates() const
	{
		for (const auto& Entry : mCompactedSizeStartStates)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
			if (Entry.second != Entry.first->mbCompactedSizePending)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "D3D12 acceleration-structure query-buffer start state differs at submission.");
			}
		}
		for (const auto& Entry : mTextureStates)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
			for (size_t Index = 0; Index < Entry.second.mExpectedStartStates.size(); ++Index)
			{
				if (Entry.second.mExpectedStartStates[Index] != EArdaRHIResourceState::Unknown &&
				    Entry.second.mExpectedStartStates[Index] != Entry.first->mAbstractStates[Index])
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
					    "D3D12 texture start state differs at submission.");
				}
			}
		}
		for (const auto& Entry : mBufferStates)
		{
			if (!Entry.second.mbExpectedStartState)
			{
				continue;
			}
			std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
			if (Entry.second.mExpectedStartState != Entry.first->mAbstractState)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "D3D12 buffer start state differs at submission.");
			}
		}
		return {};
	}

	void FArdaD3D12CommandList::CommitTrackedStates()
	{
		for (const auto& Entry : mCompactedSizeStartStates)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
			Entry.first->mbCompactedSizePending = true;
		}
		for (auto& Entry : mTextureStates)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
			// Independently recorded lists can update disjoint mips, layers or planes.
			// Publishing their full captured vectors would overwrite each other's changes.
			for (size_t Index = 0; Index < Entry.second.mTouchedSubresources.size(); ++Index)
			{
				if (Entry.second.mTouchedSubresources[Index])
				{
					Entry.first->mAbstractStates[Index] = Entry.second.mAbstractStates[Index];
					Entry.first->mNativeStates[Index] = Entry.second.mNativeStates[Index];
				}
			}
		}
		for (const auto& Entry : mBufferStates)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
			Entry.first->mAbstractState = Entry.second.mAbstractState;
			Entry.first->mNativeState = Entry.second.mNativeState;
			Entry.first->mbStateKnown = Entry.second.mbKnown;
		}
		for (const auto& Entry : mAccelStructStates)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
			Entry.first->mAbstractState = Entry.second.mState;
			if (Entry.second.mbLifecycleWritten)
			{
				Entry.first->mBuildState = Entry.second.mBuildState;
			}
		}
	}

	FArdaRHIStatus FArdaD3D12CommandList::ValidateTimerQueries() const
	{
		for (const auto& Object : mTimerQueries)
		{
			auto* Query = As<FArdaD3D12TimerQuery>(Object);
			if (!Query->IsReadyForSubmission(this))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "A D3D12 timer query was not ended on this command list before submission.");
			}
		}
		return {};
	}

	void FArdaD3D12CommandList::MarkTimerQueriesSubmitted(ID3D12Fence* Fence, uint64_t Value, uint64_t Frequency)
	{
		for (const auto& Object : mTimerQueries)
		{
			As<FArdaD3D12TimerQuery>(Object)->MarkSubmitted(this, Value, Fence, Frequency);
		}
	}

	void FArdaD3D12CommandList::CancelTimerQueries()
	{
		for (const auto& Object : mTimerQueries)
		{
			As<FArdaD3D12TimerQuery>(Object)->CancelRecording(this);
		}
	}

	FArdaRHIStatus FArdaD3D12CommandList::TransitionBuffer(const FArdaProviderObjectRef& Object,
	    EArdaRHIResourceState State)
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		if (!Buffer->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "D3D12 buffer transition has the wrong implementation.");
		}
		Retain(Object);
		const D3D12_RESOURCE_STATES NewState = ToD3D12State(State);
		FArdaBufferTracking& Tracking = GetBufferTracking(*Buffer);
		if (!Tracking.mbKnown)
		{
			Tracking.mAbstractState = Buffer->mDesc.mInitialState;
			Tracking.mNativeState = ToD3D12State(Buffer->mDesc.mInitialState);
			Tracking.mbKnown = true;
		}
		if (Buffer->mDesc.mCpuAccess == EArdaRHICpuAccess::None && Tracking.mNativeState != NewState)
		{
			D3D12_RESOURCE_BARRIER Barrier{};
			Barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			Barrier.Transition.pResource = Buffer->mResource.Get();
			Barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			Barrier.Transition.StateBefore = Tracking.mNativeState;
			Barrier.Transition.StateAfter = NewState;
			mCommandList->ResourceBarrier(1, &Barrier);
			Tracking.mNativeState = NewState;
		}
		Tracking.mAbstractState = State;
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::TransitionTexture(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    EArdaRHIResourceState State)
	{
		auto* Texture = As<FArdaD3D12Texture>(Object);
		if (!Texture->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "D3D12 texture transition has the wrong implementation.");
		}
		Retain(Object);
		const auto Range = InputRange.Resolve(Desc);
		const D3D12_RESOURCE_STATES NewState = ToD3D12State(State);
		std::vector<D3D12_RESOURCE_BARRIER> Barriers;
		FArdaTextureTracking& Tracking = GetTextureTracking(*Texture);
		if (Tracking.mNativeStates.empty())
		{
			Tracking.mAbstractStates.assign(TextureSubresourceCount(Desc), Desc.mInitialState);
			Tracking.mNativeStates.assign(TextureSubresourceCount(Desc), ToD3D12State(Desc.mInitialState));
			Tracking.mTouchedSubresources.assign(TextureSubresourceCount(Desc), 0);
		}
		for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
		{
			const uint32_t Subresource =
			    ArdaD3D12CalcSubresource(MipLevel, ArraySlice, Plane, Desc.mMipLevels, Desc.mArraySize);
			if (Tracking.mNativeStates[Subresource] != NewState)
			{
				D3D12_RESOURCE_BARRIER Barrier{};
				Barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
				Barrier.Transition.pResource = Texture->mResource.Get();
				Barrier.Transition.Subresource = Subresource;
				Barrier.Transition.StateBefore = Tracking.mNativeStates[Subresource];
				Barrier.Transition.StateAfter = NewState;
				Barriers.push_back(Barrier);
				Tracking.mNativeStates[Subresource] = NewState;
			}
			Tracking.mAbstractStates[Subresource] = State;
			Tracking.mTouchedSubresources[Subresource] = 1;
		}
		if (!Barriers.empty())
		{
			mCommandList->ResourceBarrier(static_cast<UINT>(Barriers.size()), Barriers.data());
		}
		return {};
	}

	namespace
	{
		FArdaRHIStatus MapWriteD3D12Resource(ID3D12Resource& Resource,
		    const void* Data,
		    size_t Size,
		    uint64_t Offset = 0)
		{
			void* Mapped = nullptr;
			const D3D12_RANGE ReadRange{0, 0};
			ARDA_D3D12_TRY(Resource.Map(0, &ReadRange, &Mapped), "Failed to map a D3D12 upload buffer.");
			std::memcpy(static_cast<uint8_t*>(Mapped) + Offset, Data, Size);
			const D3D12_RANGE Written{static_cast<SIZE_T>(Offset), static_cast<SIZE_T>(Offset + Size)};
			Resource.Unmap(0, Offset ? &Written : nullptr);
			return {};
		}
	}

	FArdaRHIStatus FArdaD3D12CommandList::WriteBuffer(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc,
	    const void* Data,
	    size_t Size,
	    uint64_t Offset)
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		Retain(Object);
		if (Desc.mCpuAccess == EArdaRHICpuAccess::Write)
		{
			return MapWriteD3D12Resource(*Buffer->mResource.Get(), Data, Size, Offset);
		}
		FArdaRHIBufferDesc UploadDesc;
		UploadDesc.mUsage = EArdaRHIBufferUsage::None;
		UploadDesc.mByteSize = Size;
		UploadDesc.mCpuAccess = EArdaRHICpuAccess::Write;
		UploadDesc.mInitialState = EArdaRHIResourceState::CopySource;
		UploadDesc.mbKeepInitialState = true;
		UploadDesc.mDebugName = "D3D12 transient upload buffer";
		auto UploadObject = mDevice.AllocateBuffer(UploadDesc);
		if (!UploadObject)
		{
			return UploadObject.mStatus;
		}
		auto* Upload = static_cast<FArdaD3D12Buffer*>(UploadObject.mValue.get());
		if (auto Status = MapWriteD3D12Resource(*Upload->mResource.Get(), Data, Size); !Status)
		{
			return Status;
		}
		Retain(UploadObject.mValue);
		const EArdaRHIResourceState PreviousState = GetBufferTracking(*Buffer).mAbstractState;
		if (mbAutomaticBarriers)
		{
			(void)TransitionBuffer(Object, EArdaRHIResourceState::CopyDest);
		}
		mCommandList->CopyBufferRegion(Buffer->mResource.Get(), Offset, Upload->mResource.Get(), 0, Size);
		if (mbAutomaticBarriers)
		{
			(void)TransitionBuffer(Object, PreviousState);
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::CopyBuffer(const FArdaProviderObjectRef& Destination,
	    uint64_t DestinationOffset,
	    const FArdaProviderObjectRef& Source,
	    uint64_t SourceOffset,
	    uint64_t Size)
	{
		auto* Dst = As<FArdaD3D12Buffer>(Destination);
		auto* Src = As<FArdaD3D12Buffer>(Source);
		Retain(Destination);
		Retain(Source);
		mCommandList->CopyBufferRegion(Dst->mResource.Get(),
		    DestinationOffset,
		    Src->mResource.Get(),
		    SourceOffset,
		    Size);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::CopyTexture(const FArdaProviderObjectRef& Destination,
	    const FArdaRHITextureDesc& DestinationDesc,
	    const FArdaRHITextureSlice& DestinationSlice,
	    const FArdaProviderObjectRef& Source,
	    const FArdaRHITextureDesc& SourceDesc,
	    const FArdaRHITextureSlice& SourceSlice,
	    const FArdaRHITextureCopyExtent& CopyExtent)
	{
		auto* Dst = As<FArdaD3D12Texture>(Destination);
		auto* Src = As<FArdaD3D12Texture>(Source);
		if (!Dst->mResource || !Src->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "D3D12 texture copy resource has no backing allocation.");
		}
		const uint32_t Width = CopyExtent.mWidth;
		const uint32_t Height = CopyExtent.mHeight;
		const uint32_t Depth = CopyExtent.mDepth;

		const FArdaRHITextureSubresourceRange DstRange{DestinationSlice.mMipLevel,
		    1,
		    DestinationSlice.mArraySlice,
		    1,
		    DestinationSlice.mPlane,
		    1};
		const FArdaRHITextureSubresourceRange SrcRange{SourceSlice.mMipLevel,
		    1,
		    SourceSlice.mArraySlice,
		    1,
		    SourceSlice.mPlane,
		    1};
		const uint32_t DstSubresource = ArdaD3D12CalcSubresource(DestinationSlice.mMipLevel,
		    DestinationSlice.mArraySlice,
		    DestinationSlice.mPlane,
		    DestinationDesc.mMipLevels,
		    DestinationDesc.mArraySize);
		const uint32_t SrcSubresource = ArdaD3D12CalcSubresource(SourceSlice.mMipLevel,
		    SourceSlice.mArraySlice,
		    SourceSlice.mPlane,
		    SourceDesc.mMipLevels,
		    SourceDesc.mArraySize);
		const EArdaRHIResourceState PreviousDst = GetTextureTracking(*Dst).mAbstractStates[DstSubresource];
		const EArdaRHIResourceState PreviousSrc = GetTextureTracking(*Src).mAbstractStates[SrcSubresource];
		if (mbAutomaticBarriers)
		{
			if (auto Status =
			        TransitionTexture(Destination, DestinationDesc, DstRange, EArdaRHIResourceState::CopyDest);
			    !Status)
			{
				return Status;
			}
			if (auto Status = TransitionTexture(Source, SourceDesc, SrcRange, EArdaRHIResourceState::CopySource);
			    !Status)
			{
				return Status;
			}
		}
		D3D12_TEXTURE_COPY_LOCATION DstLocation{};
		DstLocation.pResource = Dst->mResource.Get();
		DstLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		DstLocation.SubresourceIndex = DstSubresource;
		D3D12_TEXTURE_COPY_LOCATION SrcLocation{};
		SrcLocation.pResource = Src->mResource.Get();
		SrcLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		SrcLocation.SubresourceIndex = SrcSubresource;
		const D3D12_BOX Box{SourceSlice.mX,
		    SourceSlice.mY,
		    SourceSlice.mZ,
		    SourceSlice.mX + Width,
		    SourceSlice.mY + Height,
		    SourceSlice.mZ + Depth};
		mCommandList->CopyTextureRegion(&DstLocation,
		    DestinationSlice.mX,
		    DestinationSlice.mY,
		    DestinationSlice.mZ,
		    &SrcLocation,
		    &Box);
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTexture(Destination, DestinationDesc, DstRange, PreviousDst); !Status)
			{
				return Status;
			}
			if (auto Status = TransitionTexture(Source, SourceDesc, SrcRange, PreviousSrc); !Status)
			{
				return Status;
			}
		}
		Retain(Destination);
		Retain(Source);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::CopyBufferToTexture(const FArdaProviderObjectRef& Destination,
	    const FArdaRHITextureDesc& DestinationDesc,
	    const FArdaRHITextureSlice& DestinationSlice,
	    const FArdaProviderObjectRef& Source,
	    const FArdaRHIBufferDesc& SourceDesc,
	    const FArdaRHITextureBufferLayout& SourceLayout,
	    const FArdaRHITextureCopyExtent& Extent)
	{
		return CopyTextureBuffer(true,
		    Destination,
		    DestinationDesc,
		    DestinationSlice,
		    Source,
		    SourceDesc,
		    SourceLayout,
		    Extent);
	}

	FArdaRHIStatus FArdaD3D12CommandList::CopyTextureToBuffer(const FArdaProviderObjectRef& Destination,
	    const FArdaRHIBufferDesc& DestinationDesc,
	    const FArdaRHITextureBufferLayout& DestinationLayout,
	    const FArdaProviderObjectRef& Source,
	    const FArdaRHITextureDesc& SourceDesc,
	    const FArdaRHITextureSlice& SourceSlice,
	    const FArdaRHITextureCopyExtent& Extent)
	{
		return CopyTextureBuffer(false,
		    Source,
		    SourceDesc,
		    SourceSlice,
		    Destination,
		    DestinationDesc,
		    DestinationLayout,
		    Extent);
	}

	FArdaRHIStatus FArdaD3D12CommandList::CopyTextureBuffer(bool bToTexture,
	    const FArdaProviderObjectRef& TextureObject,
	    const FArdaRHITextureDesc& TextureDesc,
	    const FArdaRHITextureSlice& Slice,
	    const FArdaProviderObjectRef& BufferObject,
	    const FArdaRHIBufferDesc& BufferDesc,
	    const FArdaRHITextureBufferLayout& Layout,
	    const FArdaRHITextureCopyExtent& Extent)
	{
		auto* Texture = As<FArdaD3D12Texture>(TextureObject);
		auto* Buffer = As<FArdaD3D12Buffer>(BufferObject);
		if (!Texture->mResource || !Buffer->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "D3D12 texture-buffer copy resource has no backing allocation.");
		}
		const uint32_t Subresource = ArdaD3D12CalcSubresource(Slice.mMipLevel,
		    Slice.mArraySlice,
		    Slice.mPlane,
		    TextureDesc.mMipLevels,
		    TextureDesc.mArraySize);
		const auto& TextureTracking = GetTextureTracking(*Texture);
		const auto& BufferTracking = GetBufferTracking(*Buffer);
		const auto PreviousTexture = TextureTracking.mAbstractStates[Subresource];
		const auto PreviousBuffer = BufferTracking.mAbstractState;
		const auto TextureState = bToTexture ? EArdaRHIResourceState::CopyDest : EArdaRHIResourceState::CopySource;
		const auto BufferState = bToTexture ? EArdaRHIResourceState::CopySource : EArdaRHIResourceState::CopyDest;
		const auto QueueAllowsState = [this](D3D12_RESOURCE_STATES State)
		{
			if (mType == D3D12_COMMAND_LIST_TYPE_DIRECT)
			{
				return true;
			}
			UINT Allowed = D3D12_RESOURCE_STATE_COPY_SOURCE | D3D12_RESOURCE_STATE_COPY_DEST;
			if (mType == D3D12_COMMAND_LIST_TYPE_COMPUTE)
			{
				Allowed |= D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_UNORDERED_ACCESS |
				    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
			}
			return (static_cast<UINT>(State) & ~Allowed) == 0;
		};
		if (mbAutomaticBarriers)
		{
			if (!QueueAllowsState(TextureTracking.mNativeStates[Subresource]) ||
			    (BufferDesc.mCpuAccess == EArdaRHICpuAccess::None && !QueueAllowsState(BufferTracking.mNativeState)))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "Transition texture-buffer copy resources to queue-compatible states before using this queue.");
			}
		}
		else if ((TextureTracking.mNativeStates[Subresource] & ToD3D12State(TextureState)) !=
		        ToD3D12State(TextureState) ||
		    (BufferTracking.mNativeState & ToD3D12State(BufferState)) != ToD3D12State(BufferState))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Texture-buffer copies with automatic barriers disabled require explicit copy states.");
		}
		const FArdaRHITextureSubresourceRange Range{Slice.mMipLevel, 1, Slice.mArraySlice, 1, Slice.mPlane, 1};
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTexture(TextureObject, TextureDesc, Range, TextureState); !Status)
			{
				return Status;
			}
			if (auto Status = TransitionBuffer(BufferObject, BufferState); !Status)
			{
				return Status;
			}
		}
		D3D12_TEXTURE_COPY_LOCATION TextureLocation{};
		TextureLocation.pResource = Texture->mResource.Get();
		TextureLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		TextureLocation.SubresourceIndex = Subresource;
		D3D12_TEXTURE_COPY_LOCATION BufferLocation{};
		BufferLocation.pResource = Buffer->mResource.Get();
		BufferLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		BufferLocation.PlacedFootprint.Offset = Layout.mByteOffset;
		BufferLocation.PlacedFootprint.Footprint = {ToDxgi(TextureDesc.mFormat),
		    Extent.mWidth,
		    Extent.mHeight,
		    Extent.mDepth,
		    Layout.mRowPitch};
		if (bToTexture)
		{
			const D3D12_BOX Box{0, 0, 0, Extent.mWidth, Extent.mHeight, Extent.mDepth};
			mCommandList->CopyTextureRegion(&TextureLocation, Slice.mX, Slice.mY, Slice.mZ, &BufferLocation, &Box);
		}
		else
		{
			const D3D12_BOX Box{Slice.mX,
			    Slice.mY,
			    Slice.mZ,
			    Slice.mX + Extent.mWidth,
			    Slice.mY + Extent.mHeight,
			    Slice.mZ + Extent.mDepth};
			mCommandList->CopyTextureRegion(&BufferLocation, 0, 0, 0, &TextureLocation, &Box);
		}
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTexture(TextureObject, TextureDesc, Range, PreviousTexture); !Status)
			{
				return Status;
			}
			if (auto Status = TransitionBuffer(BufferObject, PreviousBuffer); !Status)
			{
				return Status;
			}
		}
		Retain(TextureObject);
		Retain(BufferObject);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::ResolveTexture(const FArdaProviderObjectRef& Destination,
	    const FArdaRHITextureDesc& DestinationDesc,
	    const FArdaRHITextureSlice& DestinationSlice,
	    const FArdaProviderObjectRef& Source,
	    const FArdaRHITextureDesc& SourceDesc,
	    const FArdaRHITextureSlice& SourceSlice,
	    const FArdaRHITextureCopyExtent&)
	{
		auto* Dst = As<FArdaD3D12Texture>(Destination);
		auto* Src = As<FArdaD3D12Texture>(Source);
		if (!Dst->mResource || !Src->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "D3D12 texture resolve resource has no backing allocation.");
		}
		FArdaRHITextureSubresourceRange DstRange{DestinationSlice.mMipLevel, 1, DestinationSlice.mArraySlice, 1, 0, 1};
		FArdaRHITextureSubresourceRange SrcRange{SourceSlice.mMipLevel, 1, SourceSlice.mArraySlice, 1, 0, 1};
		const uint32_t DstSubresource = ArdaD3D12CalcSubresource(DestinationSlice.mMipLevel,
		    DestinationSlice.mArraySlice,
		    0,
		    DestinationDesc.mMipLevels,
		    DestinationDesc.mArraySize);
		const uint32_t SrcSubresource = ArdaD3D12CalcSubresource(SourceSlice.mMipLevel,
		    SourceSlice.mArraySlice,
		    0,
		    SourceDesc.mMipLevels,
		    SourceDesc.mArraySize);
		const EArdaRHIResourceState PreviousDst = GetTextureTracking(*Dst).mAbstractStates[DstSubresource];
		const EArdaRHIResourceState PreviousSrc = GetTextureTracking(*Src).mAbstractStates[SrcSubresource];
		if (mbAutomaticBarriers)
		{
			if (auto Status =
			        TransitionTexture(Destination, DestinationDesc, DstRange, EArdaRHIResourceState::ResolveDest);
			    !Status)
			{
				return Status;
			}
			if (auto Status = TransitionTexture(Source, SourceDesc, SrcRange, EArdaRHIResourceState::ResolveSource);
			    !Status)
			{
				return Status;
			}
		}
		mCommandList->ResolveSubresource(Dst->mResource.Get(),
		    DstSubresource,
		    Src->mResource.Get(),
		    SrcSubresource,
		    ToDxgi(DestinationDesc.mFormat));
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTexture(Destination, DestinationDesc, DstRange, PreviousDst); !Status)
			{
				return Status;
			}
			if (auto Status = TransitionTexture(Source, SourceDesc, SrcRange, PreviousSrc); !Status)
			{
				return Status;
			}
		}
		Retain(Destination);
		Retain(Source);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::CopyTextureToStaging(const FArdaProviderObjectRef& Destination,
	    const FArdaRHIStagingTextureDesc& DestinationDesc,
	    const FArdaRHITextureSlice& DestinationSlice,
	    const FArdaProviderObjectRef& Source,
	    const FArdaRHITextureDesc& SourceDesc,
	    const FArdaRHITextureSlice& SourceSlice,
	    const FArdaRHITextureCopyExtent& CopyExtent)
	{
		return CopyStagingTexture(false,
		    Source,
		    SourceDesc,
		    SourceSlice,
		    Destination,
		    DestinationDesc,
		    DestinationSlice,
		    CopyExtent);
	}

	FArdaRHIStatus FArdaD3D12CommandList::CopyTextureFromStaging(const FArdaProviderObjectRef& Destination,
	    const FArdaRHITextureDesc& DestinationDesc,
	    const FArdaRHITextureSlice& DestinationSlice,
	    const FArdaProviderObjectRef& Source,
	    const FArdaRHIStagingTextureDesc& SourceDesc,
	    const FArdaRHITextureSlice& SourceSlice,
	    const FArdaRHITextureCopyExtent& CopyExtent)
	{
		return CopyStagingTexture(true,
		    Destination,
		    DestinationDesc,
		    DestinationSlice,
		    Source,
		    SourceDesc,
		    SourceSlice,
		    CopyExtent);
	}

	FArdaRHIStatus FArdaD3D12CommandList::CopyStagingTexture(bool bToTexture,
	    const FArdaProviderObjectRef& TextureObject,
	    const FArdaRHITextureDesc& TextureDesc,
	    const FArdaRHITextureSlice& TextureSlice,
	    const FArdaProviderObjectRef& StagingObject,
	    const FArdaRHIStagingTextureDesc& StagingDesc,
	    const FArdaRHITextureSlice& StagingSlice,
	    const FArdaRHITextureCopyExtent& CopyExtent)
	{
		auto* Texture = As<FArdaD3D12Texture>(TextureObject);
		auto* Staging = As<FArdaD3D12StagingTexture>(StagingObject);
		if (!Texture->mResource || !Staging->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "D3D12 staging texture copy resource has no backing allocation.");
		}
		const auto& SourceSlice = bToTexture ? StagingSlice : TextureSlice;
		const auto& DestinationSlice = bToTexture ? TextureSlice : StagingSlice;
		const uint32_t Width = CopyExtent.mWidth;
		const uint32_t Height = CopyExtent.mHeight;
		const uint32_t Depth = CopyExtent.mDepth;
		const uint32_t Subresource = ArdaD3D12CalcSubresource(TextureSlice.mMipLevel,
		    TextureSlice.mArraySlice,
		    TextureSlice.mPlane,
		    TextureDesc.mMipLevels,
		    TextureDesc.mArraySize);
		const uint32_t StagingSubresource = ArdaD3D12CalcSubresource(StagingSlice.mMipLevel,
		    StagingSlice.mArraySlice,
		    StagingSlice.mPlane,
		    StagingDesc.mTexture.mMipLevels,
		    StagingDesc.mTexture.mArraySize);
		const EArdaRHIResourceState Previous = GetTextureTracking(*Texture).mAbstractStates[Subresource];
		FArdaRHITextureSubresourceRange Range{TextureSlice.mMipLevel,
		    1,
		    TextureSlice.mArraySlice,
		    1,
		    TextureSlice.mPlane,
		    1};
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTexture(TextureObject,
			        TextureDesc,
			        Range,
			        bToTexture ? EArdaRHIResourceState::CopyDest : EArdaRHIResourceState::CopySource);
			    !Status)
			{
				return Status;
			}
		}
		D3D12_TEXTURE_COPY_LOCATION TextureLocation{};
		TextureLocation.pResource = Texture->mResource.Get();
		TextureLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		TextureLocation.SubresourceIndex = Subresource;
		D3D12_TEXTURE_COPY_LOCATION StagingLocation{};
		StagingLocation.pResource = Staging->mResource.Get();
		StagingLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		StagingLocation.PlacedFootprint = Staging->mFootprints[StagingSubresource];
		const D3D12_BOX Box{SourceSlice.mX,
		    SourceSlice.mY,
		    SourceSlice.mZ,
		    SourceSlice.mX + Width,
		    SourceSlice.mY + Height,
		    SourceSlice.mZ + Depth};
		mCommandList->CopyTextureRegion(bToTexture ? &TextureLocation : &StagingLocation,
		    DestinationSlice.mX,
		    DestinationSlice.mY,
		    DestinationSlice.mZ,
		    bToTexture ? &StagingLocation : &TextureLocation,
		    &Box);
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTexture(TextureObject, TextureDesc, Range, Previous); !Status)
			{
				return Status;
			}
		}
		Retain(TextureObject);
		Retain(StagingObject);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::ClearUInt(ID3D12Resource* Resource,
	    const D3D12_UNORDERED_ACCESS_VIEW_DESC& View,
	    uint32_t Value)
	{
		auto Descriptors = mDevice.CreateClearView(Resource, View);
		if (!Descriptors)
		{
			return Descriptors.mStatus;
		}
		ID3D12DescriptorHeap* Heaps[] = {mDevice.GetResourceHeap(), mDevice.GetSamplerHeap()};
		mCommandList->SetDescriptorHeaps(2, Heaps);
		const UINT Values[] = {Value, Value, Value, Value};
		mCommandList->ClearUnorderedAccessViewUint(Descriptors.mValue->mAllocations.front().mGpu,
		    Descriptors.mValue->mClearCpuHeap->GetCPUDescriptorHandleForHeapStart(),
		    Resource,
		    Values,
		    0,
		    nullptr);
		Retain(Descriptors.mValue);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::ClearBufferUInt(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc,
	    uint32_t Value)
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		const auto Previous = GetBufferTracking(*Buffer).mAbstractState;
		if (auto Status = TransitionBuffer(Object, EArdaRHIResourceState::UnorderedAccess); !Status)
		{
			return Status;
		}
		D3D12_UNORDERED_ACCESS_VIEW_DESC View{};
		View.Format = DXGI_FORMAT_R32_UINT;
		View.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
		View.Buffer.NumElements = static_cast<UINT>(Desc.mByteSize / sizeof(uint32_t));
		const auto Status = ClearUInt(Buffer->mResource.Get(), View, Value);
		const auto Restore = TransitionBuffer(Object, Previous);
		return Status ? Restore : Status;
	}

	FArdaRHIStatus FArdaD3D12CommandList::ClearTextureUInt(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    uint32_t Value)
	{
		auto* Texture = As<FArdaD3D12Texture>(Object);
		const auto Range = InputRange.Resolve(Desc);
		for (uint32_t Slice = Range.mBaseArraySlice; Slice < Range.mBaseArraySlice + Range.mArraySliceCount; ++Slice)
		{
			for (uint32_t Mip = Range.mBaseMipLevel; Mip < Range.mBaseMipLevel + Range.mMipLevelCount; ++Mip)
			{
				const auto Previous = GetTextureTracking(*Texture).mAbstractStates[Mip + Slice * Desc.mMipLevels];
				const FArdaRHITextureSubresourceRange Subresource{Mip, 1, Slice, 1};
				if (auto Status = TransitionTexture(Object, Desc, Subresource, EArdaRHIResourceState::UnorderedAccess);
				    !Status)
				{
					return Status;
				}
				D3D12_UNORDERED_ACCESS_VIEW_DESC View{};
				View.Format = ToDxgi(Desc.mFormat);
				if (Desc.mDimension == EArdaRHITextureDimension::Texture3D)
				{
					View.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
					View.Texture3D.MipSlice = Mip;
					View.Texture3D.WSize = GetArdaRHITextureMipExtent(Desc.mDepth, Mip);
				}
				else if (Desc.mDimension == EArdaRHITextureDimension::Texture1D ||
				    Desc.mDimension == EArdaRHITextureDimension::Texture1DArray)
				{
					View.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE1DARRAY;
					View.Texture1DArray.MipSlice = Mip;
					View.Texture1DArray.FirstArraySlice = Slice;
					View.Texture1DArray.ArraySize = 1;
				}
				else
				{
					View.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
					View.Texture2DArray.MipSlice = Mip;
					View.Texture2DArray.FirstArraySlice = Slice;
					View.Texture2DArray.ArraySize = 1;
				}
				const auto Status = ClearUInt(Texture->mResource.Get(), View, Value);
				const auto Restore = TransitionTexture(Object, Desc, Subresource, Previous);
				if (!Status || !Restore)
				{
					return Status ? Restore : Status;
				}
			}
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::ClearTexture(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    const FArdaRHIColor& Color)
	{
		auto* Texture = As<FArdaD3D12Texture>(Object);
		if (!Texture->mRtv.ptr)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "D3D12 texture clear requires a render-target texture.");
		}
		Retain(Object);
		const float Values[] = {Color.mR, Color.mG, Color.mB, Color.mA};
		const auto Range = InputRange.Resolve(Desc);
		for (uint32_t Mip = Range.mBaseMipLevel; Mip < Range.mBaseMipLevel + Range.mMipLevelCount; ++Mip)
		{
			const auto View =
			    mDevice.GetAttachmentView(*Texture, {Mip, 1, Range.mBaseArraySlice, Range.mArraySliceCount}, false);
			if (!View)
			{
				return View.mStatus;
			}
			mCommandList->ClearRenderTargetView(View.mValue, Values, 0, nullptr);
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::ClearDepthStencilTexture(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    bool bClearDepth,
	    float Depth,
	    bool bClearStencil,
	    uint8_t Stencil)
	{
		auto* Texture = As<FArdaD3D12Texture>(Object);
		if (!Texture->mDsv.ptr)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "D3D12 depth clear requires a depth-stencil texture.");
		}
		Retain(Object);
		D3D12_CLEAR_FLAGS Flags = static_cast<D3D12_CLEAR_FLAGS>(0);
		if (bClearDepth)
		{
			Flags |= D3D12_CLEAR_FLAG_DEPTH;
		}
		if (bClearStencil)
		{
			Flags |= D3D12_CLEAR_FLAG_STENCIL;
		}
		if (!Flags)
		{
			return {};
		}
		const auto Range = InputRange.Resolve(Desc);
		for (uint32_t Mip = Range.mBaseMipLevel; Mip < Range.mBaseMipLevel + Range.mMipLevelCount; ++Mip)
		{
			const auto View =
			    mDevice.GetAttachmentView(*Texture, {Mip, 1, Range.mBaseArraySlice, Range.mArraySliceCount}, true);
			if (!View)
			{
				return View.mStatus;
			}
			mCommandList->ClearDepthStencilView(View.mValue, Flags, Depth, Stencil, 0, nullptr);
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetTextureState(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& Range,
	    EArdaRHIResourceState State)
	{
		return TransitionTexture(Object, Desc, Range, State);
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetBufferState(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc&,
	    EArdaRHIResourceState State)
	{
		return TransitionBuffer(Object, State);
	}

	FArdaRHIStatus FArdaD3D12CommandList::TransitionTexture(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureTransitionDesc& Transition)
	{
		auto* Texture = As<FArdaD3D12Texture>(Object);
		if (!Texture->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "D3D12 explicit texture transition has the wrong resource type.");
		}
		const bool bBegin = HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::BeginOnly);
		const bool bEnd = HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::EndOnly);
		if (!bBegin && !bEnd)
		{
			if (HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::Discard))
			{
				// Discard permits undefined old contents. Emit the native metadata reset
				// only on an admitted queue and in its required state; UAV-only images
				// activated on graphics need just their alias barrier and transition.
				EArdaRHIResourceState DiscardState = EArdaRHIResourceState::Unknown;
				if (mType == D3D12_COMMAND_LIST_TYPE_DIRECT)
				{
					if (HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::DepthStencil))
					{
						DiscardState = EArdaRHIResourceState::DepthWrite;
					}
					else if (HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::RenderTarget))
					{
						DiscardState = EArdaRHIResourceState::RenderTarget;
					}
				}
				else if (mType == D3D12_COMMAND_LIST_TYPE_COMPUTE &&
				    HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::UnorderedAccess))
				{
					DiscardState = EArdaRHIResourceState::UnorderedAccess;
				}
				if (DiscardState != EArdaRHIResourceState::Unknown)
				{
					if (auto Status = TransitionTexture(Object, Desc, Transition.mSubresources, DiscardState); !Status)
					{
						return Status;
					}
					for (const auto [Mip, Slice, Plane] :
					    FArdaTextureSubresources(Transition.mSubresources.Resolve(Desc)))
					{
						D3D12_DISCARD_REGION Region{};
						Region.FirstSubresource =
						    ArdaD3D12CalcSubresource(Mip, Slice, Plane, Desc.mMipLevels, Desc.mArraySize);
						Region.NumSubresources = 1;
						mCommandList->DiscardResource(Texture->mResource.Get(), &Region);
					}
				}
			}
			return TransitionTexture(Object, Desc, Transition.mSubresources, Transition.mStateAfter);
		}

		const auto Range = Transition.mSubresources.Resolve(Desc);
		FArdaTextureTracking& Tracking = GetTextureTracking(*Texture);
		const D3D12_RESOURCE_STATES StateAfter = ToD3D12State(Transition.mStateAfter);
		std::vector<D3D12_RESOURCE_BARRIER> Barriers;
		for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
		{
			const uint32_t Subresource =
			    ArdaD3D12CalcSubresource(MipLevel, ArraySlice, Plane, Desc.mMipLevels, Desc.mArraySize);
			Tracking.mTouchedSubresources[Subresource] = 1;
			if (Tracking.mNativeStates[Subresource] == StateAfter)
			{
				continue;
			}
			D3D12_RESOURCE_BARRIER Barrier{};
			Barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			Barrier.Flags = bBegin ? D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY : D3D12_RESOURCE_BARRIER_FLAG_END_ONLY;
			Barrier.Transition.pResource = Texture->mResource.Get();
			Barrier.Transition.Subresource = Subresource;
			Barrier.Transition.StateBefore = Tracking.mNativeStates[Subresource];
			Barrier.Transition.StateAfter = StateAfter;
			Barriers.push_back(Barrier);
			if (bEnd)
			{
				Tracking.mNativeStates[Subresource] = StateAfter;
				Tracking.mAbstractStates[Subresource] = Transition.mStateAfter;
			}
		}
		if (!Barriers.empty())
		{
			mCommandList->ResourceBarrier(static_cast<UINT>(Barriers.size()), Barriers.data());
		}
		Retain(Object);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::TransitionBuffer(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc,
	    const FArdaRHIBufferTransitionDesc& Transition)
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		if (!Buffer->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "D3D12 explicit buffer transition has the wrong resource type.");
		}
		const bool bBegin = HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::BeginOnly);
		const bool bEnd = HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::EndOnly);
		if (!bBegin && !bEnd)
		{
			// Buffer discards require no metadata reset. In particular copy lists
			// cannot call DiscardResource, even though contents may be undefined.
			return TransitionBuffer(Object, Transition.mStateAfter);
		}
		if (Desc.mCpuAccess != EArdaRHICpuAccess::None)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Host-visible D3D12 buffers cannot use split transitions.");
		}
		FArdaBufferTracking& Tracking = GetBufferTracking(*Buffer);
		const D3D12_RESOURCE_STATES StateAfter = ToD3D12State(Transition.mStateAfter);
		if (Tracking.mNativeState == StateAfter)
		{
			return {};
		}
		D3D12_RESOURCE_BARRIER Barrier{};
		Barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		Barrier.Flags = bBegin ? D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY : D3D12_RESOURCE_BARRIER_FLAG_END_ONLY;
		Barrier.Transition.pResource = Buffer->mResource.Get();
		Barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		Barrier.Transition.StateBefore = Tracking.mNativeState;
		Barrier.Transition.StateAfter = StateAfter;
		mCommandList->ResourceBarrier(1, &Barrier);
		if (bEnd)
		{
			Tracking.mNativeState = StateAfter;
			Tracking.mAbstractState = Transition.mStateAfter;
		}
		Retain(Object);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::BeginTrackingTextureState(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    EArdaRHIResourceState State)
	{
		auto* Texture = As<FArdaD3D12Texture>(Object);
		const auto Range = InputRange.Resolve(Desc);
		FArdaTextureTracking& Tracking = GetTextureTracking(*Texture);
		for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
		{
			const uint32_t Subresource =
			    ArdaD3D12CalcSubresource(MipLevel, ArraySlice, Plane, Desc.mMipLevels, Desc.mArraySize);
			Tracking.mExpectedStartStates[Subresource] = State;
			Tracking.mAbstractStates[Subresource] = State;
			Tracking.mNativeStates[Subresource] = ToD3D12State(State);
			Tracking.mTouchedSubresources[Subresource] = 1;
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::BeginTrackingBufferState(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc&,
	    EArdaRHIResourceState State)
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		FArdaBufferTracking& Tracking = GetBufferTracking(*Buffer);
		Tracking.mExpectedStartState = State;
		Tracking.mbExpectedStartState = true;
		Tracking.mAbstractState = State;
		if (Buffer->mDesc.mCpuAccess == EArdaRHICpuAccess::None)
		{
			Tracking.mNativeState = ToD3D12State(State);
		}
		Tracking.mbKnown = true;
		return {};
	}

	TArdaRHIResult<FArdaRHINativeResourceState> FArdaD3D12CommandList::QueryTextureState(
	    const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange) const
	{
		auto* Texture = As<FArdaD3D12Texture>(Object);
		const auto Range = InputRange.Resolve(Desc);
		std::unique_lock<std::mutex> ResourceLock;
		const eastl::vector<EArdaRHIResourceState>* AbstractStates = nullptr;
		const eastl::vector<D3D12_RESOURCE_STATES>* NativeStates = nullptr;
		const auto Local = mTextureStates.find(Texture);
		if (Local != mTextureStates.end())
		{
			AbstractStates = &Local->second.mAbstractStates;
			NativeStates = &Local->second.mNativeStates;
		}
		else
		{
			ResourceLock = std::unique_lock<std::mutex>(Texture->mStateMutex);
			AbstractStates = &Texture->mAbstractStates;
			NativeStates = &Texture->mNativeStates;
		}
		const uint32_t First = ArdaD3D12CalcSubresource(Range.mBaseMipLevel,
		    Range.mBaseArraySlice,
		    Range.mBasePlane,
		    Desc.mMipLevels,
		    Desc.mArraySize);
		FArdaRHINativeResourceState Snapshot;
		Snapshot.mState = (*AbstractStates)[First];
		Snapshot.mNativeTypeName = "d3d12.resource";
		Snapshot.mPrimaryState = static_cast<uint64_t>((*NativeStates)[First]);
		Snapshot.mbKnown = true;
		Snapshot.mbNativeCompatible = (*NativeStates)[First] == ToD3D12State(Snapshot.mState);
		for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
		{
			const uint32_t Subresource =
			    ArdaD3D12CalcSubresource(MipLevel, ArraySlice, Plane, Desc.mMipLevels, Desc.mArraySize);
			if ((*AbstractStates)[Subresource] != Snapshot.mState ||
			    (*NativeStates)[Subresource] != static_cast<D3D12_RESOURCE_STATES>(Snapshot.mPrimaryState))
			{
				return Fail<FArdaRHINativeResourceState>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "D3D12 texture range contains mixed backend states."));
			}
		}
		return {Snapshot, {}};
	}

	TArdaRHIResult<FArdaRHINativeResourceState> FArdaD3D12CommandList::QueryBufferState(
	    const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc&) const
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Object);
		std::unique_lock<std::mutex> ResourceLock;
		FArdaBufferTracking Tracking;
		const auto Local = mBufferStates.find(Buffer);
		if (Local != mBufferStates.end())
		{
			Tracking = Local->second;
		}
		else
		{
			ResourceLock = std::unique_lock<std::mutex>(Buffer->mStateMutex);
			Tracking.mAbstractState = Buffer->mAbstractState;
			Tracking.mNativeState = Buffer->mNativeState;
			Tracking.mbKnown = Buffer->mbStateKnown;
		}
		FArdaRHINativeResourceState Snapshot;
		Snapshot.mState = Tracking.mAbstractState;
		Snapshot.mNativeTypeName = "d3d12.resource";
		Snapshot.mPrimaryState = static_cast<uint64_t>(Tracking.mNativeState);
		Snapshot.mbKnown = Tracking.mbKnown;
		const D3D12_RESOURCE_STATES ExpectedNativeState = Buffer->mDesc.mCpuAccess == EArdaRHICpuAccess::Write
		    ? D3D12_RESOURCE_STATE_GENERIC_READ
		    : (Buffer->mDesc.mCpuAccess == EArdaRHICpuAccess::Read ? D3D12_RESOURCE_STATE_COPY_DEST
		                                                           : ToD3D12State(Tracking.mAbstractState));
		Snapshot.mbNativeCompatible = Tracking.mbKnown && Tracking.mNativeState == ExpectedNativeState;
		return {Snapshot, {}};
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetUAVBarriersForTexture(const FArdaProviderObjectRef& Object, bool bEnabled)
	{
		if (bEnabled)
		{
			Retain(Object);
			EmitUavBarrier(As<FArdaD3D12Texture>(Object)->mResource.Get());
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetUAVBarriersForBuffer(const FArdaProviderObjectRef& Object, bool bEnabled)
	{
		if (bEnabled)
		{
			Retain(Object);
			EmitUavBarrier(As<FArdaD3D12Buffer>(Object)->mResource.Get());
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::AliasingBarrier(const FArdaProviderObjectRef& ResourceBefore,
	    const FArdaProviderObjectRef& ResourceAfter)
	{
		auto* Before =
		    ResourceBefore ? static_cast<ID3D12Resource*>(const_cast<void*>(ResourceBefore->GetIdentity())) : nullptr;
		auto* After =
		    ResourceAfter ? static_cast<ID3D12Resource*>(const_cast<void*>(ResourceAfter->GetIdentity())) : nullptr;
		if ((!Before && ResourceBefore) || (!After && ResourceAfter) || (!Before && !After))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "D3D12 aliasing barrier has an invalid resource.");
		}
		D3D12_RESOURCE_BARRIER Barrier{};
		Barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
		Barrier.Aliasing.pResourceBefore = Before;
		Barrier.Aliasing.pResourceAfter = After;
		mCommandList->ResourceBarrier(1, &Barrier);
		Retain(ResourceBefore);
		Retain(ResourceAfter);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::BindDescriptorSets(const FArdaD3D12Pipeline& Pipeline,
	    const eastl::vector<FArdaProviderObjectRef>& Bindings,
	    bool bGraphics)
	{
		ID3D12DescriptorHeap* Heaps[] = {mDevice.GetResourceHeap(), mDevice.GetSamplerHeap()};
		mCommandList->SetDescriptorHeaps(2, Heaps);
		uint32_t RootIndex = 0;
		size_t PushIndex = 0;
		const auto SkipPushConstantRoots = [&]
		{
			while (
			    PushIndex < Pipeline.mPushConstantRoots.size() && RootIndex == Pipeline.mPushConstantRoots[PushIndex])
			{
				++RootIndex;
				++PushIndex;
			}
		};

		// Descriptor tables follow declaration order with every push block omitted from the table list.
		for (size_t LayoutIndex = 0; LayoutIndex < Pipeline.mLayoutItemCounts.size(); ++LayoutIndex)
		{
			FArdaD3D12BindingSet* Set = LayoutIndex < Bindings.size()
			    ? AsOrNull<FArdaD3D12BindingSet>(Bindings[LayoutIndex])
			    : Pipeline.mExtensionBinding.get();
			const uint32_t TableCount = Pipeline.mLayoutItemCounts[LayoutIndex];
			if (Set && Set->mTables.size() < TableCount)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "D3D12 binding set does not match the pipeline layout.");
			}
			for (uint32_t Table = 0; Table < TableCount; ++Table, ++RootIndex)
			{
				SkipPushConstantRoots();
				if (!Set)
				{
					continue;
				}
				if (bGraphics)
				{
					mCommandList->SetGraphicsRootDescriptorTable(RootIndex, Set->mTables[Table].mGpu);
				}
				else
				{
					mCommandList->SetComputeRootDescriptorTable(RootIndex, Set->mTables[Table].mGpu);
				}
			}
			SkipPushConstantRoots();
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetGraphicsState(const FArdaProviderGraphicsState& State)
	{
		auto* Pipeline = As<FArdaD3D12Pipeline>(State.mPipeline);
		auto* Framebuffer = As<FArdaD3D12Framebuffer>(State.mFramebuffer);
		Retain(State.mPipeline);
		Retain(State.mFramebuffer);
		for (const auto& Binding : State.mBindings)
		{
			Retain(Binding);
		}
		for (const auto& Binding : State.mVertexBuffers)
		{
			Retain(Binding.mBuffer);
		}
		Retain(State.mIndexBuffer);
		mBoundGraphicsPipeline = Pipeline;
		mBoundComputePipeline = nullptr;
		mBoundShaderTable = nullptr;
		mCommandList->SetGraphicsRootSignature(Pipeline->mRootSignature.Get());
		mCommandList->SetPipelineState(Pipeline->mPipeline.Get());
		if (auto Status = BindDescriptorSets(*Pipeline, State.mBindings, true); !Status)
		{
			return Status;
		}
		mCommandList->IASetPrimitiveTopology(Pipeline->mTopology);
		for (const auto& Binding : State.mVertexBuffers)
		{
			auto* Buffer = As<FArdaD3D12Buffer>(Binding.mBuffer);
			D3D12_VERTEX_BUFFER_VIEW View{};
			View.BufferLocation = Buffer->mResource->GetGPUVirtualAddress() + Binding.mOffset;
			View.SizeInBytes = static_cast<UINT>(
			    eastl::min<uint64_t>(UINT_MAX, Binding.mSize - eastl::min(Binding.mOffset, Binding.mSize)));
			View.StrideInBytes = Binding.mStride;
			mCommandList->IASetVertexBuffers(Binding.mSlot, 1, &View);
		}
		if (State.mIndexBuffer)
		{
			auto* Buffer = As<FArdaD3D12Buffer>(State.mIndexBuffer);
			D3D12_INDEX_BUFFER_VIEW View{};
			View.BufferLocation = Buffer->mResource->GetGPUVirtualAddress() + State.mIndexOffset;
			View.SizeInBytes = static_cast<UINT>(eastl::min<uint64_t>(UINT_MAX,
			    Buffer->mDesc.mByteSize - eastl::min(State.mIndexOffset, Buffer->mDesc.mByteSize)));
			View.Format = ToDxgi(State.mIndexFormat);
			mCommandList->IASetIndexBuffer(&View);
		}
		eastl::vector<D3D12_VIEWPORT> Viewports;
		for (const auto& Viewport : State.mViewports)
		{
			Viewports.push_back({Viewport.mMinX,
			    Viewport.mMinY,
			    Viewport.mMaxX - Viewport.mMinX,
			    Viewport.mMaxY - Viewport.mMinY,
			    Viewport.mMinZ,
			    Viewport.mMaxZ});
		}
		if (!Viewports.empty())
		{
			mCommandList->RSSetViewports(static_cast<UINT>(Viewports.size()), Viewports.data());
		}
		eastl::vector<D3D12_RECT> Scissors;
		for (const auto& Scissor : State.mScissors)
		{
			Scissors.push_back({Scissor.mMinX, Scissor.mMinY, Scissor.mMaxX, Scissor.mMaxY});
		}
		if (!Scissors.empty())
		{
			mCommandList->RSSetScissorRects(static_cast<UINT>(Scissors.size()), Scissors.data());
		}
		mCommandList->OMSetRenderTargets(static_cast<UINT>(Framebuffer->mRtvs.size()),
		    Framebuffer->mRtvs.data(),
		    FALSE,
		    Framebuffer->mbHasDepth ? &Framebuffer->mDsv : nullptr);
		SelectPushConstantPipeline(Pipeline);
		mRestoreState = [this, State]
		{
			return SetGraphicsState(State);
		};
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetComputeState(const FArdaProviderComputeState& State)
	{
		auto* Pipeline = As<FArdaD3D12Pipeline>(State.mPipeline);
		Retain(State.mPipeline);
		for (const auto& Binding : State.mBindings)
		{
			Retain(Binding);
		}
		mBoundComputePipeline = Pipeline;
		mBoundGraphicsPipeline = nullptr;
		mBoundShaderTable = nullptr;
		mCommandList->SetComputeRootSignature(Pipeline->mRootSignature.Get());
		mCommandList->SetPipelineState(Pipeline->mPipeline.Get());
		auto Status = BindDescriptorSets(*Pipeline, State.mBindings, false);
		if (Status)
		{
			SelectPushConstantPipeline(Pipeline);
			mRestoreState = [this, State]
			{
				return SetComputeState(State);
			};
		}
		return Status;
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetMeshletState(const FArdaProviderMeshletState& State)
	{
		FArdaProviderGraphicsState Graphics;
		Graphics.mPipeline = State.mPipeline;
		Graphics.mFramebuffer = State.mFramebuffer;
		Graphics.mBindings = State.mBindings;
		Graphics.mViewports = State.mViewports;
		Graphics.mScissors = State.mScissors;
		return SetGraphicsState(Graphics);
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetPushConstants(const void* Data, size_t Size)
	{
		if (!Data || Size == 0)
		{
			return {};
		}
		FArdaD3D12Pipeline* Pipeline = mBoundGraphicsPipeline ? mBoundGraphicsPipeline
		    : mBoundComputePipeline                           ? mBoundComputePipeline
		    : mBoundShaderTable                               ? &mBoundShaderTable->mPipeline->mGlobalBindings
		                                                      : nullptr;
		if (!Pipeline)
		{
			return {};
		}
		mPushConstants.assign(static_cast<const uint8_t*>(Data), static_cast<const uint8_t*>(Data) + Size);
		for (uint32_t Root : Pipeline->mPushConstantRoots)
		{
			// The facade validates complete DWORDs against every bound root's capacity.
			const UINT Count = static_cast<UINT>(Size / sizeof(uint32_t));
			if (mBoundGraphicsPipeline)
			{
				mCommandList->SetGraphicsRoot32BitConstants(Root, Count, Data, 0);
			}
			else
			{
				mCommandList->SetComputeRoot32BitConstants(Root, Count, Data, 0);
			}
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::Draw(const FArdaRHIDrawArguments& Arguments)
	{
		mCommandList->DrawInstanced(Arguments.mVertexCount,
		    Arguments.mInstanceCount,
		    Arguments.mStartVertex,
		    Arguments.mStartInstance);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::DrawIndexed(const FArdaRHIDrawArguments& Arguments)
	{
		mCommandList->DrawIndexedInstanced(Arguments.mVertexCount,
		    Arguments.mInstanceCount,
		    Arguments.mStartIndex,
		    static_cast<INT>(Arguments.mStartVertex),
		    Arguments.mStartInstance);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::ExecuteIndirect(const FArdaProviderObjectRef& Arguments,
	    uint64_t Offset,
	    uint32_t Count,
	    uint32_t Stride,
	    D3D12_INDIRECT_ARGUMENT_TYPE Type)
	{
		auto* Buffer = As<FArdaD3D12Buffer>(Arguments);
		if (!Buffer->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "D3D12 indirect command has the wrong buffer type.");
		}
		D3D12_INDIRECT_ARGUMENT_DESC Argument{};
		Argument.Type = Type;
		D3D12_COMMAND_SIGNATURE_DESC Desc{};
		Desc.ByteStride = Stride;
		Desc.NumArgumentDescs = 1;
		Desc.pArgumentDescs = &Argument;
		ComPtr<ID3D12CommandSignature> Signature;
		ARDA_D3D12_TRY(mDevice.GetDevice().CreateCommandSignature(&Desc, nullptr, IID_PPV_ARGS(&Signature)),
		    "Failed to create a D3D12 indirect command signature.");
		mCommandList->ExecuteIndirect(Signature.Get(), Count, Buffer->mResource.Get(), Offset, nullptr, 0);
		mCommandSignatures.push_back(eastl::move(Signature));
		Retain(Arguments);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::DrawIndirect(const FArdaProviderObjectRef& Arguments,
	    uint64_t Offset,
	    uint32_t DrawCount,
	    uint32_t Stride)
	{
		return ExecuteIndirect(Arguments, Offset, DrawCount, Stride, D3D12_INDIRECT_ARGUMENT_TYPE_DRAW);
	}

	FArdaRHIStatus FArdaD3D12CommandList::DrawIndexedIndirect(const FArdaProviderObjectRef& Arguments,
	    uint64_t Offset,
	    uint32_t DrawCount,
	    uint32_t Stride)
	{
		return ExecuteIndirect(Arguments, Offset, DrawCount, Stride, D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED);
	}

	FArdaRHIStatus FArdaD3D12CommandList::Dispatch(uint32_t X, uint32_t Y, uint32_t Z)
	{
		mCommandList->Dispatch(X, Y, Z);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::DispatchIndirect(const FArdaProviderObjectRef& Arguments, uint64_t Offset)
	{
		return ExecuteIndirect(Arguments,
		    Offset,
		    1,
		    sizeof(D3D12_DISPATCH_ARGUMENTS),
		    D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH);
	}

	FArdaRHIStatus FArdaD3D12CommandList::DispatchMesh(uint32_t X, uint32_t Y, uint32_t Z)
	{
		if (!mBoundGraphicsPipeline)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A D3D12 mesh pipeline must be bound before dispatch.");
		}
		ComPtr<ID3D12GraphicsCommandList6> MeshCommands;
		ARDA_D3D12_TRY(mCommandList.As(&MeshCommands), "The D3D12 command list does not support mesh dispatch.");
		MeshCommands->DispatchMesh(X, Y, Z);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::ClearSamplerFeedbackTexture(const FArdaProviderObjectRef& Object)
	{
		auto* Feedback = As<FArdaD3D12SamplerFeedbackTexture>(Object);
		if (!Feedback->mResource || !Feedback->mDescriptor.mCount)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "The D3D12 sampler-feedback resource is invalid.");
		}
		if (auto Status = TransitionTexture(Object, Feedback->mDesc, {}, EArdaRHIResourceState::UnorderedAccess);
		    !Status)
		{
			return Status;
		}
		ID3D12DescriptorHeap* Heaps[] = {mDevice.GetResourceHeap(), mDevice.GetSamplerHeap()};
		mCommandList->SetDescriptorHeaps(2, Heaps);
		const UINT ClearValue =
		    Feedback->mFeedbackDesc.mFormat == EArdaRHISamplerFeedbackFormat::MinMipOpaque ? 0xffffffffu : 0u;
		const UINT Values[4] = {ClearValue, ClearValue, ClearValue, ClearValue};
		mCommandList->ClearUnorderedAccessViewUint(Feedback->mDescriptor.mGpu,
		    Feedback->mCpuDescriptor,
		    Feedback->mResource.Get(),
		    Values,
		    0,
		    nullptr);
		return SetUAVBarriersForTexture(Object, true);
	}

	FArdaRHIStatus FArdaD3D12CommandList::DecodeSamplerFeedbackTexture(const FArdaProviderObjectRef& DestinationObject,
	    const FArdaRHITextureDesc& DestinationDesc,
	    const FArdaProviderObjectRef& FeedbackObject,
	    EArdaRHIFormat Format)
	{
		auto* Destination = As<FArdaD3D12Texture>(DestinationObject);
		auto* Feedback = As<FArdaD3D12SamplerFeedbackTexture>(FeedbackObject);
		if (!Destination->mResource || !Feedback->mResource || Format != EArdaRHIFormat::R8UInt)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "D3D12 sampler-feedback decode requires an R8UInt texture destination.");
		}
		if (auto Status = TransitionTexture(DestinationObject, DestinationDesc, {}, EArdaRHIResourceState::ResolveDest);
		    !Status)
		{
			return Status;
		}
		if (auto Status = TransitionTexture(FeedbackObject, Feedback->mDesc, {}, EArdaRHIResourceState::ResolveSource);
		    !Status)
		{
			return Status;
		}
		ComPtr<ID3D12GraphicsCommandList1> Commands1;
		ARDA_D3D12_TRY(mCommandList.As(&Commands1), "The D3D12 command list cannot decode sampler feedback.");
		Commands1->ResolveSubresourceRegion(Destination->mResource.Get(),
		    UINT_MAX,
		    0,
		    0,
		    Feedback->mResource.Get(),
		    UINT_MAX,
		    nullptr,
		    DXGI_FORMAT_R8_UINT,
		    D3D12_RESOLVE_MODE_DECODE_SAMPLER_FEEDBACK);
		Retain(DestinationObject);
		Retain(FeedbackObject);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetSamplerFeedbackTextureState(const FArdaProviderObjectRef& Object,
	    EArdaRHIResourceState State)
	{
		auto* Feedback = As<FArdaD3D12SamplerFeedbackTexture>(Object);
		return TransitionTexture(Object, Feedback->mDesc, {}, State);
	}

	TArdaRHIResult<FArdaRHINativeResourceState> FArdaD3D12CommandList::QuerySamplerFeedbackTextureState(
	    const FArdaProviderObjectRef& Object) const
	{
		auto* Feedback = As<FArdaD3D12SamplerFeedbackTexture>(Object);
		return QueryTextureState(Object, Feedback->mDesc, {});
	}

	FArdaRHIStatus FArdaD3D12CommandList::BeginTimerQuery(const FArdaProviderObjectRef& Object)
	{
		auto* Query = As<FArdaD3D12TimerQuery>(Object);
		if (!IsOpen())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A timer query requires an open D3D12 command list.");
		}
		const auto Queue = mType == D3D12_COMMAND_LIST_TYPE_COPY ? EArdaRHIQueueType::Copy
		    : mType == D3D12_COMMAND_LIST_TYPE_COMPUTE           ? EArdaRHIQueueType::Compute
		                                                         : EArdaRHIQueueType::Graphics;
		if (!mDevice.GetCapabilities().mQueues.SupportsTimestamps(Queue))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "The D3D12 command queue does not support timestamps.");
		}
		if (auto Status =
		        Query->Begin(this, mDevice.GetDevice(), *mCommandList.Get(), Queue == EArdaRHIQueueType::Copy);
		    !Status)
		{
			return Status;
		}
		Retain(Object);
		if (eastl::find(mTimerQueries.begin(), mTimerQueries.end(), Object) == mTimerQueries.end())
		{
			mTimerQueries.push_back(Object);
		}
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::EndTimerQuery(const FArdaProviderObjectRef& Object)
	{
		auto* Query = As<FArdaD3D12TimerQuery>(Object);
		if (!IsOpen())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A timer query requires an open D3D12 command list.");
		}
		return Query->End(this, *mCommandList.Get());
	}
}

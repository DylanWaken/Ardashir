#include "ArdaVulkanInternal.h"

namespace arda::vk_detail
{
	FArdaRHIStatus ConfigureVulkanStagingCopyRegion(vk::BufferImageCopy& Region,
	    const FArdaVulkanStagingTexture& Texture,
	    size_t SubresourceIndex,
	    const FArdaRHITextureSlice& Slice)
	{
		if (SubresourceIndex >= Texture.mOffsets.size() || SubresourceIndex >= Texture.mRowPitches.size())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Vulkan staging texture subresource is invalid.");
		}
		const FArdaRHIFormatInfo& Format = GetArdaRHIFormatInfo(Texture.mDesc.mTexture.mFormat);
		if (!Format.mBytesPerBlock || Slice.mX % Format.mBlockWidth || Slice.mY % Format.mBlockHeight)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Vulkan staging texture origin is not format-block aligned.");
		}
		const uint32_t MipWidth = GetArdaRHITextureMipExtent(Texture.mDesc.mTexture.mWidth, Slice.mMipLevel);
		const uint32_t MipHeight = GetArdaRHITextureMipExtent(Texture.mDesc.mTexture.mHeight, Slice.mMipLevel);
		const uint32_t BlocksPerRow = (MipWidth + Format.mBlockWidth - 1) / Format.mBlockWidth;
		const uint32_t BlockRows = (MipHeight + Format.mBlockHeight - 1) / Format.mBlockHeight;
		const vk::DeviceSize RowPitch = Texture.mRowPitches[SubresourceIndex];
		const vk::DeviceSize SlicePitch = RowPitch * BlockRows;
		Region.bufferOffset = Texture.mOffsets[SubresourceIndex] + static_cast<vk::DeviceSize>(Slice.mZ) * SlicePitch +
		    static_cast<vk::DeviceSize>(Slice.mY / Format.mBlockHeight) * RowPitch +
		    static_cast<vk::DeviceSize>(Slice.mX / Format.mBlockWidth) * Format.mBytesPerBlock;
		Region.bufferRowLength = BlocksPerRow * Format.mBlockWidth;
		Region.bufferImageHeight = BlockRows * Format.mBlockHeight;
		return {};
	}

	FArdaVulkanCommandList::~FArdaVulkanCommandList()
	{
		CancelTimerQueries();
	}

	FArdaRHIStatus FArdaVulkanCommandList::Initialize()
	{
		return CreateRecording();
	}

	FArdaRHIStatus FArdaVulkanCommandList::CreateRecording()
	{
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    const auto Context = mDevice.GetContext();
			    auto Recording = eastl::make_shared<FArdaVulkanCommandRecording>();
			    Recording->mContext = Context;
			    const uint32_t QueueFamily = Context->GetQueueFamily(mQueue);
			    Recording->mCommandPool = Context->mDevice.createCommandPool(
			        vk::CommandPoolCreateInfo(vk::CommandPoolCreateFlagBits::eResetCommandBuffer, QueueFamily));
			    Recording->mCommandBuffer =
			        Context->mDevice
			            .allocateCommandBuffers(
			                vk::CommandBufferAllocateInfo(Recording->mCommandPool, vk::CommandBufferLevel::ePrimary, 1))
			            .front();
			    mCommandBuffer = Recording->mCommandBuffer;
			    mRecording = eastl::move(Recording);
			    return {};
		    });
	}

	FArdaRHIStatus FArdaVulkanCommandList::Open()
	{
		if (mbOpen)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "The Vulkan command list is already open.");
		}
		if (mbNeedsReset)
		{
			return Reset();
		}
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    mCommandBuffer.begin(vk::CommandBufferBeginInfo(vk::CommandBufferUsageFlagBits::eOneTimeSubmit));
			    mbOpen = true;
			    mbNeedsReset = true;
			    return {};
		    });
	}

	FArdaRHIStatus FArdaVulkanCommandList::Close()
	{
		if (!mbOpen)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "The Vulkan command list is not open.");
		}
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    EndRendering();
			    mCommandBuffer.end();
			    mbOpen = false;
			    return mRecordingError;
		    });
	}

	FArdaRHIStatus FArdaVulkanCommandList::Reset()
	{
		if (mbOpen)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "An open Vulkan command list must be closed before reset.");
		}
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    if (!mRecording || mRecording.use_count() > 1 || !mRecording->mCudaSegments.empty())
			    {
				    if (auto Status = CreateRecording(); !Status)
				    {
					    return Status;
				    }
			    }
			    else
			    {
				    mDevice.GetContext()->mDevice.resetCommandPool(mRecording->mCommandPool);
				    mRecording->mRetainedObjects.clear();
				    mRecording->mMarkers.clear();
				    mRecording->mbMarkersTruncated = false;
			    }
			    CancelTimerQueries();
			    mTimerQueries.clear();
			    mbOpen = false;
			    mbNeedsReset = false;
			    mRecordingError = {};
			    mBoundGraphics = nullptr;
			    mBoundCompute = nullptr;
			    mBoundRayTracing = nullptr;
			    mBoundShaderTable = nullptr;
			    mTextureStates.clear();
			    mBufferStates.clear();
			    mAccelStructStates.clear();
			    mOpacityMicromapStates.clear();
			    mbAutomaticBarriers = true;
			    mbDescriptorHeapsBound = false;
			    mRestoreState = {};
			    mPushConstants.clear();
			    return Open();
		    });
	}

	FArdaRHIStatus FArdaVulkanCommandList::DispatchCuda(const eastl::vector<FArdaProviderCudaBinding>& Bindings,
	    const eastl::vector<FArdaCudaKernel>& Kernels)
	{
		const auto Context = mDevice.GetContext();
		if (!mbOpen || mQueue == EArdaRHIQueueType::Copy)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Vulkan CUDA requires an open graphics/compute command buffer.");
		}
		if (!Context->mCudaCapabilities || !Context->mCudaContext)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Vulkan CUDA kernel launch is unavailable.");
		}
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    eastl::vector<uint64_t> Values;
			    Values.reserve(Bindings.size());
			    for (const auto& B : Bindings)
			    {
				    if (B.mType == EArdaComputeBindingType::Buffer)
				    {
					    auto* Buffer = As<FArdaVulkanBuffer>(B.mObject);
					    if (!Buffer->mCudaMapping)
					    {
						    return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Buffer has no CUDA mapping.");
					    }
					    Values.push_back(Buffer->mCudaMapping->GetArgument(0, B.mBufferRange.mByteOffset));
				    }
				    else
				    {
					    auto* Texture = As<FArdaVulkanTexture>(B.mObject);
					    if (!Texture->mCudaMapping)
					    {
						    return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Texture has no CUDA mapping.");
					    }
					    Values.push_back(Texture->mCudaMapping->GetArgument(B.mMipLevel, 0));
				    }
				    Retain(B.mObject);
			    }
			    return RecordCudaSegment(Bindings, Kernels, Values);
		    });
	}

	void FArdaVulkanCommandList::CudaOwnershipBarrier(const eastl::vector<FArdaProviderCudaBinding>& Bindings,
	    bool bRelease)
	{
		eastl::vector<vk::BufferMemoryBarrier2> Buffers;
		eastl::vector<vk::ImageMemoryBarrier2> Images;
		const auto Family = mDevice.GetContext()->GetQueueFamily(mQueue);
		for (const auto& Binding : Bindings)
		{
			if (Binding.mType == EArdaComputeBindingType::Buffer)
			{
				auto* Buffer = As<FArdaVulkanBuffer>(Binding.mObject);
				if (eastl::any_of(Buffers.begin(),
				        Buffers.end(),
				        [&](const auto& B)
				        {
					        return B.buffer == Buffer->mBuffer;
				        }))
				{
					continue;
				}
				vk::BufferMemoryBarrier2 Barrier;
				Barrier.buffer = Buffer->mBuffer;
				Barrier.size = VK_WHOLE_SIZE;
				Buffers.push_back(Barrier);
			}
			else
			{
				auto* Texture = As<FArdaVulkanTexture>(Binding.mObject);
				if (eastl::any_of(Images.begin(),
				        Images.end(),
				        [&](const auto& B)
				        {
					        return B.image == Texture->mImage && B.subresourceRange.baseMipLevel == Binding.mMipLevel;
				        }))
				{
					continue;
				}
				vk::ImageMemoryBarrier2 Barrier;
				Barrier.image = Texture->mImage;
				Barrier.oldLayout = Barrier.newLayout = vk::ImageLayout::eGeneral;
				Barrier.subresourceRange = vk::ImageSubresourceRange(ImageAspect(Texture->mDesc.mFormat),
				    Binding.mMipLevel,
				    1,
				    0,
				    Texture->mDesc.mArraySize);
				Images.push_back(Barrier);
			}
		}
		const auto SetOwnership = [=](auto& Barrier)
		{
			Barrier.srcQueueFamilyIndex = bRelease ? Family : VK_QUEUE_FAMILY_EXTERNAL;
			Barrier.dstQueueFamilyIndex = bRelease ? VK_QUEUE_FAMILY_EXTERNAL : Family;
			Barrier.srcStageMask =
			    bRelease ? vk::PipelineStageFlagBits2::eAllCommands : vk::PipelineStageFlagBits2::eNone;
			Barrier.dstStageMask =
			    bRelease ? vk::PipelineStageFlagBits2::eNone : vk::PipelineStageFlagBits2::eAllCommands;
			const auto Access = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite;
			Barrier.srcAccessMask = bRelease ? Access : vk::AccessFlags2{};
			Barrier.dstAccessMask = bRelease ? vk::AccessFlags2{} : Access;
		};
		for (auto& B : Buffers)
		{
			SetOwnership(B);
		}
		for (auto& B : Images)
		{
			SetOwnership(B);
		}
		vk::DependencyInfo Dependency;
		Dependency.bufferMemoryBarrierCount = static_cast<uint32_t>(Buffers.size());
		Dependency.pBufferMemoryBarriers = Buffers.data();
		Dependency.imageMemoryBarrierCount = static_cast<uint32_t>(Images.size());
		Dependency.pImageMemoryBarriers = Images.data();
		mCommandBuffer.pipelineBarrier2(Dependency);
	}

	FArdaRHIStatus FArdaVulkanCommandList::RecordCudaSegment(const eastl::vector<FArdaProviderCudaBinding>& Bindings,
	    const eastl::vector<FArdaCudaKernel>& Kernels,
	    const eastl::vector<uint64_t>& Values)
	{
		const auto Context = mDevice.GetContext();
		auto Batch = Context->mCudaContext->CreateBatch();
		if (auto Status = Batch->Record(nullptr, Kernels, Values); !Status)
		{
			return Status;
		}
		auto Handoff = eastl::make_shared<FArdaVulkanCudaHandoff>();
		Handoff->mContext = Context;
		vk::ExportSemaphoreCreateInfo ExportInfo(VulkanCudaSemaphoreHandleType);
		vk::SemaphoreCreateInfo SemaphoreInfo;
		SemaphoreInfo.pNext = &ExportInfo;
		Handoff->mReady = Context->mDevice.createSemaphore(SemaphoreInfo);
		Handoff->mDone = Context->mDevice.createSemaphore(SemaphoreInfo);
		auto Ready = Handoff->Import(Handoff->mReady);
		if (!Ready)
		{
			return Ready.mStatus;
		}
		auto Done = Handoff->Import(Handoff->mDone);
		if (!Done)
		{
			return Done.mStatus;
		}
		Batch->SetSynchronization(Ready.mValue, 0, Done.mValue, 0);
		auto Next =
		    Context->mDevice
		        .allocateCommandBuffers(
		            vk::CommandBufferAllocateInfo(mRecording->mCommandPool, vk::CommandBufferLevel::ePrimary, 1))
		        .front();
		Next.begin(vk::CommandBufferBeginInfo(vk::CommandBufferUsageFlagBits::eOneTimeSubmit));
		EndRendering();
		CudaOwnershipBarrier(Bindings, true);
		mCommandBuffer.end();
		mRecording->mCudaSegments.push_back({mCommandBuffer, eastl::move(Handoff), eastl::move(Batch)});
		mCommandBuffer = Next;
		mRecording->mCommandBuffer = Next;
		CudaOwnershipBarrier(Bindings, false);
		mbDescriptorHeapsBound = false;
		const bool bHasState = mBoundGraphics || mBoundCompute || mBoundRayTracing;
		mBoundGraphics = mBoundCompute = nullptr;
		mBoundRayTracing = nullptr;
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

	void FArdaVulkanCommandList::EndRendering()
	{
		if (mbRendering)
		{
			mCommandBuffer.endRendering();
			mbRendering = false;
		}
	}

	FArdaProviderObjectResult FArdaVulkanCommandList::AllocateInternalBuffer(const FArdaRHIBufferDesc& Desc)
	{
		// The queue-qualified pool only returns buffers whose completed native ownership matches
		// this recording family. Newly created buffers acquire ownership on their first native use.
		auto Buffer = mDevice.AllocateBuffer(Desc, mQueue);
		if (Buffer)
		{
			Retain(Buffer.mValue);
		}
		return Buffer;
	}

	FArdaRHIStatus FArdaVulkanCommandList::RestoreInternalBufferState(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc,
	    vk::PipelineStageFlags2 Stages,
	    vk::AccessFlags2 Access)
	{
		auto* Buffer = static_cast<FArdaVulkanBuffer*>(Object.get());
		auto& Tracking = GetBufferTracking(*Buffer);
		// Publish raw-command use through the same submission tracker as public resource commands.
		Tracking.mStageMask = Stages;
		Tracking.mAccessMask = Access;
		Tracking.mQueueFamily = mDevice.GetContext()->GetQueueFamily(mQueue);
		Tracking.mbKnown = true;
		const auto Initial = ToVulkanSyncState(Desc.mInitialState);
		if (Stages == Initial.mStages && Access == Initial.mAccess)
		{
			Tracking.mAbstractState = Desc.mInitialState;
			return {};
		}
		// Restore the initial synchronization state with a real barrier, never a bookkeeping reset.
		return SetBufferState(Object, Desc, Desc.mInitialState);
	}

	FArdaRHIStatus FArdaVulkanCommandList::WriteBuffer(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc,
	    const void* Data,
	    size_t Size,
	    uint64_t Offset)
	{
		auto* Buffer = As<FArdaVulkanBuffer>(Object);
		Retain(Object);
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    if (Desc.mCpuAccess == EArdaRHICpuAccess::Write)
			    {
				    void* Destination = mDevice.GetContext()->mDevice.mapMemory(Buffer->mMemory, Offset, Size);
				    std::memcpy(Destination, Data, Size);
				    mDevice.GetContext()->mDevice.unmapMemory(Buffer->mMemory);
				    return {};
			    }

			    FArdaRHIBufferDesc UploadDesc;
			    UploadDesc.mUsage = EArdaRHIBufferUsage::None;
			    UploadDesc.mByteSize = Size;
			    UploadDesc.mCpuAccess = EArdaRHICpuAccess::Write;
			    UploadDesc.mInitialState = EArdaRHIResourceState::CopySource;
			    UploadDesc.mbKeepInitialState = true;
			    UploadDesc.mDebugName = "Vulkan transient upload buffer";
			    auto UploadResult = AllocateInternalBuffer(UploadDesc);
			    if (!UploadResult)
			    {
				    return eastl::move(UploadResult.mStatus);
			    }
			    auto* Upload = As<FArdaVulkanBuffer>(UploadResult.mValue);
			    void* Source = mDevice.GetContext()->mDevice.mapMemory(Upload->mMemory, 0, Size);
			    std::memcpy(Source, Data, Size);
			    mDevice.GetContext()->mDevice.unmapMemory(Upload->mMemory);
			    const EArdaRHIResourceState PreviousState = GetBufferTracking(*Buffer).mAbstractState;
			    if (mbAutomaticBarriers)
			    {
				    if (auto Status = SetBufferState(Object, Desc, EArdaRHIResourceState::CopyDest); !Status)
				    {
					    return Status;
				    }
			    }
			    mCommandBuffer.copyBuffer(Upload->mBuffer, Buffer->mBuffer, vk::BufferCopy(0, Offset, Size));
			    if (auto Status = RestoreInternalBufferState(UploadResult.mValue,
			            UploadDesc,
			            vk::PipelineStageFlagBits2::eAllTransfer,
			            vk::AccessFlagBits2::eTransferRead);
			        !Status)
			    {
				    return Status;
			    }
			    if (mbAutomaticBarriers)
			    {
				    if (auto Status = SetBufferState(Object, Desc, PreviousState); !Status)
				    {
					    return Status;
				    }
			    }
			    return {};
		    });
	}

	FArdaRHIStatus FArdaVulkanCommandList::CopyBuffer(const FArdaProviderObjectRef& Destination,
	    uint64_t DestinationOffset,
	    const FArdaProviderObjectRef& Source,
	    uint64_t SourceOffset,
	    uint64_t Size)
	{
		auto* Dst = As<FArdaVulkanBuffer>(Destination);
		auto* Src = As<FArdaVulkanBuffer>(Source);
		Retain(Destination);
		Retain(Source);
		EndRendering();
		mCommandBuffer.copyBuffer(Src->mBuffer, Dst->mBuffer, vk::BufferCopy(SourceOffset, DestinationOffset, Size));
		const uint32_t QueueFamily = mDevice.GetContext()->GetQueueFamily(mQueue);
		auto& SourceTracking = GetBufferTracking(*Src);
		SourceTracking.mStageMask = vk::PipelineStageFlagBits2::eAllTransfer;
		SourceTracking.mAccessMask = vk::AccessFlagBits2::eTransferRead;
		SourceTracking.mQueueFamily = QueueFamily;
		SourceTracking.mbKnown = true;
		auto& DestinationTracking = GetBufferTracking(*Dst);
		DestinationTracking.mStageMask = vk::PipelineStageFlagBits2::eAllTransfer;
		DestinationTracking.mAccessMask = vk::AccessFlagBits2::eTransferWrite;
		DestinationTracking.mQueueFamily = QueueFamily;
		DestinationTracking.mbKnown = true;
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::CopyBufferToTexture(const FArdaProviderObjectRef& Destination,
	    const FArdaRHITextureDesc& DestinationDesc,
	    const FArdaRHITextureSlice& DestinationSlice,
	    const FArdaProviderObjectRef& Source,
	    const FArdaRHIBufferDesc& SourceDesc,
	    const FArdaRHITextureBufferLayout& SourceLayout,
	    const FArdaRHITextureCopyExtent& Extent)
	{
		return CopyTextureBuffer(Destination,
		    DestinationDesc,
		    DestinationSlice,
		    Source,
		    SourceDesc,
		    SourceLayout,
		    Extent,
		    true);
	}

	FArdaRHIStatus FArdaVulkanCommandList::CopyTextureToBuffer(const FArdaProviderObjectRef& Destination,
	    const FArdaRHIBufferDesc& DestinationDesc,
	    const FArdaRHITextureBufferLayout& DestinationLayout,
	    const FArdaProviderObjectRef& Source,
	    const FArdaRHITextureDesc& SourceDesc,
	    const FArdaRHITextureSlice& SourceSlice,
	    const FArdaRHITextureCopyExtent& Extent)
	{
		return CopyTextureBuffer(Source,
		    SourceDesc,
		    SourceSlice,
		    Destination,
		    DestinationDesc,
		    DestinationLayout,
		    Extent,
		    false);
	}

	FArdaRHIStatus FArdaVulkanCommandList::CopyTextureBuffer(const FArdaProviderObjectRef& TextureObject,
	    const FArdaRHITextureDesc& TextureDesc,
	    const FArdaRHITextureSlice& TextureSlice,
	    const FArdaProviderObjectRef& BufferObject,
	    const FArdaRHIBufferDesc& BufferDesc,
	    const FArdaRHITextureBufferLayout& BufferLayout,
	    const FArdaRHITextureCopyExtent& Extent,
	    bool bBufferToTexture)
	{
		auto* Texture = As<FArdaVulkanTexture>(TextureObject);
		auto* Buffer = As<FArdaVulkanBuffer>(BufferObject);
		if (!Texture->mImage || !Buffer->mBuffer)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Vulkan texture-buffer copy resource has no backing allocation.");
		}
		const size_t TextureIndex =
		    TextureSubresourceIndex(TextureDesc, TextureSlice.mMipLevel, TextureSlice.mArraySlice, TextureSlice.mPlane);
		const EArdaRHIResourceState PreviousTexture =
		    GetTextureTracking(*Texture, TextureDesc).mAbstractStates[TextureIndex];
		const EArdaRHIResourceState PreviousBuffer = GetBufferTracking(*Buffer).mAbstractState;
		const FArdaRHITextureSubresourceRange Range{TextureSlice.mMipLevel,
		    1,
		    TextureSlice.mArraySlice,
		    1,
		    TextureSlice.mPlane,
		    1};
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTextureLayout(TextureObject,
			        TextureDesc,
			        Range,
			        bBufferToTexture ? EArdaRHIResourceState::CopyDest : EArdaRHIResourceState::CopySource);
			    !Status)
			{
				return Status;
			}
			if (auto Status = SetBufferState(BufferObject,
			        BufferDesc,
			        bBufferToTexture ? EArdaRHIResourceState::CopySource : EArdaRHIResourceState::CopyDest);
			    !Status)
			{
				return Status;
			}
		}
		EndRendering();
		vk::BufferImageCopy Region;
		Region.bufferOffset = BufferLayout.mByteOffset;
		Region.bufferRowLength = BufferLayout.mRowPitch / GetArdaRHIFormatInfo(TextureDesc.mFormat).mBytesPerBlock;
		Region.bufferImageHeight = Extent.mHeight;
		Region.imageSubresource = vk::ImageSubresourceLayers(ImageAspect(TextureDesc.mFormat, TextureSlice.mPlane),
		    TextureSlice.mMipLevel,
		    TextureSlice.mArraySlice,
		    1);
		Region.imageOffset = vk::Offset3D(TextureSlice.mX, TextureSlice.mY, TextureSlice.mZ);
		Region.imageExtent = vk::Extent3D(Extent.mWidth, Extent.mHeight, Extent.mDepth);
		if (bBufferToTexture)
		{
			mCommandBuffer.copyBufferToImage(Buffer->mBuffer,
			    Texture->mImage,
			    vk::ImageLayout::eTransferDstOptimal,
			    Region);
		}
		else
		{
			mCommandBuffer.copyImageToBuffer(Texture->mImage,
			    vk::ImageLayout::eTransferSrcOptimal,
			    Buffer->mBuffer,
			    Region);
		}
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTextureLayout(TextureObject, TextureDesc, Range, PreviousTexture); !Status)
			{
				return Status;
			}
			if (auto Status = SetBufferState(BufferObject, BufferDesc, PreviousBuffer); !Status)
			{
				return Status;
			}
		}
		Retain(TextureObject);
		Retain(BufferObject);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::CopyTexture(const FArdaProviderObjectRef& Destination,
	    const FArdaRHITextureDesc& DestinationDesc,
	    const FArdaRHITextureSlice& DestinationSlice,
	    const FArdaProviderObjectRef& Source,
	    const FArdaRHITextureDesc& SourceDesc,
	    const FArdaRHITextureSlice& SourceSlice,
	    const FArdaRHITextureCopyExtent& CopyExtent)
	{
		auto* Dst = As<FArdaVulkanTexture>(Destination);
		auto* Src = As<FArdaVulkanTexture>(Source);
		if (!Dst->mImage || !Src->mImage)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Vulkan texture copy resource has no backing allocation.");
		}
		const uint32_t Width = CopyExtent.mWidth;
		const uint32_t Height = CopyExtent.mHeight;
		const uint32_t Depth = CopyExtent.mDepth;
		const size_t DstIndex = TextureSubresourceIndex(DestinationDesc,
		    DestinationSlice.mMipLevel,
		    DestinationSlice.mArraySlice,
		    DestinationSlice.mPlane);
		const size_t SrcIndex =
		    TextureSubresourceIndex(SourceDesc, SourceSlice.mMipLevel, SourceSlice.mArraySlice, SourceSlice.mPlane);
		const EArdaRHIResourceState PreviousDst = GetTextureTracking(*Dst, DestinationDesc).mAbstractStates[DstIndex];
		const EArdaRHIResourceState PreviousSrc = GetTextureTracking(*Src, SourceDesc).mAbstractStates[SrcIndex];
		FArdaRHITextureSubresourceRange DstRange{DestinationSlice.mMipLevel,
		    1,
		    DestinationSlice.mArraySlice,
		    1,
		    DestinationSlice.mPlane,
		    1};
		FArdaRHITextureSubresourceRange SrcRange{SourceSlice.mMipLevel,
		    1,
		    SourceSlice.mArraySlice,
		    1,
		    SourceSlice.mPlane,
		    1};
		if (mbAutomaticBarriers)
		{
			if (auto Status =
			        TransitionTextureLayout(Destination, DestinationDesc, DstRange, EArdaRHIResourceState::CopyDest);
			    !Status)
			{
				return Status;
			}
			if (auto Status = TransitionTextureLayout(Source, SourceDesc, SrcRange, EArdaRHIResourceState::CopySource);
			    !Status)
			{
				return Status;
			}
		}
		EndRendering();
		vk::ImageCopy Region;
		Region.srcSubresource = vk::ImageSubresourceLayers(ImageAspect(SourceDesc.mFormat, SourceSlice.mPlane),
		    SourceSlice.mMipLevel,
		    SourceSlice.mArraySlice,
		    1);
		Region.srcOffset = vk::Offset3D(SourceSlice.mX, SourceSlice.mY, SourceSlice.mZ);
		Region.dstSubresource =
		    vk::ImageSubresourceLayers(ImageAspect(DestinationDesc.mFormat, DestinationSlice.mPlane),
		        DestinationSlice.mMipLevel,
		        DestinationSlice.mArraySlice,
		        1);
		Region.dstOffset = vk::Offset3D(DestinationSlice.mX, DestinationSlice.mY, DestinationSlice.mZ);
		Region.extent = vk::Extent3D(Width, Height, Depth);
		mCommandBuffer.copyImage(Src->mImage,
		    vk::ImageLayout::eTransferSrcOptimal,
		    Dst->mImage,
		    vk::ImageLayout::eTransferDstOptimal,
		    Region);
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTextureLayout(Destination, DestinationDesc, DstRange, PreviousDst); !Status)
			{
				return Status;
			}
			if (auto Status = TransitionTextureLayout(Source, SourceDesc, SrcRange, PreviousSrc); !Status)
			{
				return Status;
			}
		}
		Retain(Destination);
		Retain(Source);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::ResolveTexture(const FArdaProviderObjectRef& Destination,
	    const FArdaRHITextureDesc& DestinationDesc,
	    const FArdaRHITextureSlice& DestinationSlice,
	    const FArdaProviderObjectRef& Source,
	    const FArdaRHITextureDesc& SourceDesc,
	    const FArdaRHITextureSlice& SourceSlice,
	    const FArdaRHITextureCopyExtent& Extent)
	{
		auto* Dst = As<FArdaVulkanTexture>(Destination);
		auto* Src = As<FArdaVulkanTexture>(Source);
		if (!Dst->mImage || !Src->mImage)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Vulkan texture resolve resource has no backing allocation.");
		}
		FArdaRHITextureSubresourceRange DstRange{DestinationSlice.mMipLevel, 1, DestinationSlice.mArraySlice, 1, 0, 1};
		FArdaRHITextureSubresourceRange SrcRange{SourceSlice.mMipLevel, 1, SourceSlice.mArraySlice, 1, 0, 1};
		const size_t DstIndex =
		    TextureSubresourceIndex(DestinationDesc, DestinationSlice.mMipLevel, DestinationSlice.mArraySlice, 0);
		const size_t SrcIndex = TextureSubresourceIndex(SourceDesc, SourceSlice.mMipLevel, SourceSlice.mArraySlice, 0);
		const EArdaRHIResourceState PreviousDst = GetTextureTracking(*Dst, DestinationDesc).mAbstractStates[DstIndex];
		const EArdaRHIResourceState PreviousSrc = GetTextureTracking(*Src, SourceDesc).mAbstractStates[SrcIndex];
		if (mbAutomaticBarriers)
		{
			if (auto Status =
			        TransitionTextureLayout(Destination, DestinationDesc, DstRange, EArdaRHIResourceState::ResolveDest);
			    !Status)
			{
				return Status;
			}
			if (auto Status =
			        TransitionTextureLayout(Source, SourceDesc, SrcRange, EArdaRHIResourceState::ResolveSource);
			    !Status)
			{
				return Status;
			}
		}
		EndRendering();
		vk::ImageResolve Region;
		Region.srcSubresource = vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor,
		    SourceSlice.mMipLevel,
		    SourceSlice.mArraySlice,
		    1);
		Region.srcOffset = vk::Offset3D(0, 0, 0);
		Region.dstSubresource = vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor,
		    DestinationSlice.mMipLevel,
		    DestinationSlice.mArraySlice,
		    1);
		Region.dstOffset = vk::Offset3D(0, 0, 0);
		Region.extent = vk::Extent3D(Extent.mWidth, Extent.mHeight, Extent.mDepth);
		mCommandBuffer.resolveImage(Src->mImage,
		    vk::ImageLayout::eTransferSrcOptimal,
		    Dst->mImage,
		    vk::ImageLayout::eTransferDstOptimal,
		    Region);
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTextureLayout(Destination, DestinationDesc, DstRange, PreviousDst); !Status)
			{
				return Status;
			}
			if (auto Status = TransitionTextureLayout(Source, SourceDesc, SrcRange, PreviousSrc); !Status)
			{
				return Status;
			}
		}
		Retain(Destination);
		Retain(Source);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::CopyTextureToStaging(const FArdaProviderObjectRef& Destination,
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

	FArdaRHIStatus FArdaVulkanCommandList::CopyTextureFromStaging(const FArdaProviderObjectRef& Destination,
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

	FArdaRHIStatus FArdaVulkanCommandList::CopyStagingTexture(bool bToTexture,
	    const FArdaProviderObjectRef& TextureObject,
	    const FArdaRHITextureDesc& TextureDesc,
	    const FArdaRHITextureSlice& TextureSlice,
	    const FArdaProviderObjectRef& StagingObject,
	    const FArdaRHIStagingTextureDesc& StagingDesc,
	    const FArdaRHITextureSlice& StagingSlice,
	    const FArdaRHITextureCopyExtent& CopyExtent)
	{
		auto* Texture = As<FArdaVulkanTexture>(TextureObject);
		auto* Staging = As<FArdaVulkanStagingTexture>(StagingObject);
		if (!Texture->mImage || !Staging->mBuffer)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Vulkan staging texture copy resource has no backing allocation.");
		}
		const uint32_t Width = CopyExtent.mWidth;
		const uint32_t Height = CopyExtent.mHeight;
		const uint32_t Depth = CopyExtent.mDepth;
		const size_t StagingIndex = TextureSubresourceIndex(StagingDesc.mTexture,
		    StagingSlice.mMipLevel,
		    StagingSlice.mArraySlice,
		    StagingSlice.mPlane);
		const size_t TextureIndex =
		    TextureSubresourceIndex(TextureDesc, TextureSlice.mMipLevel, TextureSlice.mArraySlice, TextureSlice.mPlane);
		const EArdaRHIResourceState Previous = GetTextureTracking(*Texture, TextureDesc).mAbstractStates[TextureIndex];
		FArdaRHITextureSubresourceRange Range{TextureSlice.mMipLevel,
		    1,
		    TextureSlice.mArraySlice,
		    1,
		    TextureSlice.mPlane,
		    1};
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTextureLayout(TextureObject,
			        TextureDesc,
			        Range,
			        bToTexture ? EArdaRHIResourceState::CopyDest : EArdaRHIResourceState::CopySource);
			    !Status)
			{
				return Status;
			}
		}
		vk::BufferImageCopy Region;
		if (auto Status = ConfigureVulkanStagingCopyRegion(Region, *Staging, StagingIndex, StagingSlice); !Status)
		{
			return Status;
		}
		Region.imageSubresource = vk::ImageSubresourceLayers(ImageAspect(TextureDesc.mFormat, TextureSlice.mPlane),
		    TextureSlice.mMipLevel,
		    TextureSlice.mArraySlice,
		    1);
		Region.imageOffset = vk::Offset3D(TextureSlice.mX, TextureSlice.mY, TextureSlice.mZ);
		Region.imageExtent = vk::Extent3D(Width, Height, Depth);
		EndRendering();
		if (bToTexture)
		{
			mCommandBuffer.copyBufferToImage(Staging->mBuffer,
			    Texture->mImage,
			    vk::ImageLayout::eTransferDstOptimal,
			    Region);
		}
		else
		{
			mCommandBuffer.copyImageToBuffer(Texture->mImage,
			    vk::ImageLayout::eTransferSrcOptimal,
			    Staging->mBuffer,
			    Region);
		}
		if (mbAutomaticBarriers)
		{
			if (auto Status = TransitionTextureLayout(TextureObject, TextureDesc, Range, Previous); !Status)
			{
				return Status;
			}
		}
		Retain(TextureObject);
		Retain(StagingObject);
		return {};
	}

	FArdaVulkanCommandList::FArdaTextureTracking& FArdaVulkanCommandList::GetTextureTracking(
	    FArdaVulkanTexture& Texture,
	    const FArdaRHITextureDesc& Desc)
	{
		auto Existing = mTextureStates.find(Texture.GetIdentity());
		if (Existing != mTextureStates.end())
		{
			return Existing->second;
		}
		FArdaTextureTracking Tracking;
		Tracking.mTexture = &Texture;
		{
			std::lock_guard<std::mutex> Lock(Texture.mLayoutMutex);
			Tracking.mLayouts = Texture.mLayouts;
			Tracking.mAbstractStates = Texture.mAbstractStates;
			Tracking.mStageMasks = Texture.mStageMasks;
			Tracking.mAccessMasks = Texture.mAccessMasks;
			Tracking.mQueueFamily = Texture.mQueueFamily;
		}
		const size_t SubresourceCount = TextureSubresourceCount(Desc);
		if (Tracking.mLayouts.size() != SubresourceCount)
		{
			Tracking.mLayouts.assign(SubresourceCount, vk::ImageLayout::eUndefined);
		}
		if (Tracking.mAbstractStates.size() != SubresourceCount)
		{
			Tracking.mAbstractStates.assign(SubresourceCount, Desc.mInitialState);
		}
		if (Tracking.mStageMasks.size() != SubresourceCount)
		{
			Tracking.mStageMasks.assign(SubresourceCount, vk::PipelineStageFlagBits2::eTopOfPipe);
		}
		if (Tracking.mAccessMasks.size() != SubresourceCount)
		{
			Tracking.mAccessMasks.assign(SubresourceCount, {});
		}
		Tracking.mExpectedStartStates.assign(SubresourceCount, EArdaRHIResourceState::Unknown);
		Tracking.mTouchedSubresources.assign(SubresourceCount, 0);
		return mTextureStates.emplace(Texture.GetIdentity(), eastl::move(Tracking)).first->second;
	}

	FArdaVulkanCommandList::FArdaBufferTracking& FArdaVulkanCommandList::GetBufferTracking(FArdaVulkanBuffer& Buffer)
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
			Tracking.mStageMask = Buffer.mStageMask;
			Tracking.mAccessMask = Buffer.mAccessMask;
			Tracking.mbKnown = Buffer.mbStateKnown;
			Tracking.mQueueFamily = Buffer.mQueueFamily;
		}
		return mBufferStates.emplace(&Buffer, Tracking).first->second;
	}

	FArdaRHIStatus FArdaVulkanCommandList::ValidateTrackedStartStates() const
	{
		if (!mRecordingError)
		{
			return mRecordingError;
		}
		for (const auto& Entry : mTextureStates)
		{
			const auto& Tracking = Entry.second;
			FArdaVulkanTexture* Texture = Tracking.mTexture;
			std::lock_guard<std::mutex> Lock(Texture->mLayoutMutex);
			for (size_t Index = 0; Index < Tracking.mExpectedStartStates.size(); ++Index)
			{
				if (Tracking.mExpectedStartStates[Index] != EArdaRHIResourceState::Unknown &&
				    Tracking.mExpectedStartStates[Index] != Texture->mAbstractStates[Index])
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
					    "Vulkan texture start state differs at submission.");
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
				    "Vulkan buffer start state differs at submission.");
			}
		}
		return {};
	}

	void FArdaVulkanCommandList::CommitTrackedStates()
	{
		for (const auto& Entry : mTextureStates)
		{
			const auto& Tracking = Entry.second;
			FArdaVulkanTexture* Texture = Tracking.mTexture;
			std::lock_guard<std::mutex> Lock(Texture->mLayoutMutex);
			// Other submitted lists may already have changed untouched subresources.
			for (size_t Index = 0; Index < Tracking.mTouchedSubresources.size(); ++Index)
			{
				if (Tracking.mTouchedSubresources[Index])
				{
					Texture->mLayouts[Index] = Tracking.mLayouts[Index];
					Texture->mAbstractStates[Index] = Tracking.mAbstractStates[Index];
					Texture->mStageMasks[Index] = Tracking.mStageMasks[Index];
					Texture->mAccessMasks[Index] = Tracking.mAccessMasks[Index];
				}
			}
			if (Tracking.mbQueueFamilyWritten)
			{
				Texture->mQueueFamily = Tracking.mQueueFamily;
			}
		}
		for (const auto& Entry : mBufferStates)
		{
			std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
			Entry.first->mAbstractState = Entry.second.mAbstractState;
			Entry.first->mStageMask = Entry.second.mStageMask;
			Entry.first->mAccessMask = Entry.second.mAccessMask;
			Entry.first->mbStateKnown = Entry.second.mbKnown;
			Entry.first->mQueueFamily = Entry.second.mQueueFamily;
		}
		const auto CommitRayObjectStates = [](auto& Map)
		{
			for (const auto& Entry : Map)
			{
				std::lock_guard<std::mutex> Lock(Entry.first->mStateMutex);
				Entry.first->mAbstractState = Entry.second.mState;
				if (Entry.second.mbLifecycleWritten)
				{
					Entry.first->mBuildState = Entry.second.mBuildState;
				}
			}
		};
		CommitRayObjectStates(mAccelStructStates);
		CommitRayObjectStates(mOpacityMicromapStates);
	}

	FArdaRHIStatus FArdaVulkanCommandList::ValidateTimerQueries() const
	{
		for (const auto& Object : mTimerQueries)
		{
			auto* Query = As<FArdaVulkanTimerQuery>(Object);
			if (!Query->IsReadyForSubmission(this))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "A Vulkan timer query was not ended on this command list before submission.");
			}
		}
		return {};
	}

	void FArdaVulkanCommandList::MarkTimerQueriesSubmitted(EArdaRHIQueueType Queue, uint64_t Value)
	{
		for (const auto& Object : mTimerQueries)
		{
			As<FArdaVulkanTimerQuery>(Object)->MarkSubmitted(this, Value, Queue);
		}
	}

	void FArdaVulkanCommandList::CancelTimerQueries()
	{
		for (const auto& Object : mTimerQueries)
		{
			As<FArdaVulkanTimerQuery>(Object)->CancelRecording(this);
		}
	}

	FArdaRHIStatus FArdaVulkanCommandList::TransitionTextureLayout(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    EArdaRHIResourceState State)
	{
		auto* Texture = As<FArdaVulkanTexture>(Object);
		Retain(Object);
		EndRendering();
		const auto Range = InputRange.Resolve(Desc);
		auto& Tracking = GetTextureTracking(*Texture, Desc);
		const vk::ImageLayout NewLayout =
		    ToImageLayout(State, ImageAspect(Desc.mFormat) != vk::ImageAspectFlagBits::eColor);
		const FArdaVulkanSyncState NewSync = ToVulkanSyncState(State);
		eastl::vector<vk::ImageMemoryBarrier2> Barriers;
		Barriers.reserve(static_cast<size_t>(Range.mMipLevelCount) * Range.mArraySliceCount * Range.mPlaneCount);
		for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
		{
			const size_t Index = TextureSubresourceIndex(Desc, MipLevel, ArraySlice, Plane);
			const vk::ImageLayout OldLayout = Tracking.mLayouts[Index];
			if (OldLayout != NewLayout || Tracking.mStageMasks[Index] != NewSync.mStages ||
			    Tracking.mAccessMasks[Index] != NewSync.mAccess)
			{
				vk::ImageMemoryBarrier2 Barrier;
				Barrier.srcStageMask = Tracking.mStageMasks[Index];
				Barrier.srcAccessMask = Tracking.mAccessMasks[Index];
				Barrier.dstStageMask = NewSync.mStages;
				Barrier.dstAccessMask = NewSync.mAccess;
				Barrier.oldLayout = OldLayout;
				Barrier.newLayout = NewLayout;
				Barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				Barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				Barrier.image = Texture->mImage;
				Barrier.subresourceRange =
				    vk::ImageSubresourceRange(ImageAspect(Desc.mFormat, Plane), MipLevel, 1, ArraySlice, 1);
				Barriers.push_back(Barrier);
			}
			Tracking.mLayouts[Index] = NewLayout;
			Tracking.mAbstractStates[Index] = State;
			Tracking.mStageMasks[Index] = NewSync.mStages;
			Tracking.mAccessMasks[Index] = NewSync.mAccess;
			Tracking.mTouchedSubresources[Index] = 1;
		}
		if (!Barriers.empty())
		{
			vk::DependencyInfo Dependency;
			Dependency.imageMemoryBarrierCount = static_cast<uint32_t>(Barriers.size());
			Dependency.pImageMemoryBarriers = Barriers.data();
			mCommandBuffer.pipelineBarrier2(Dependency);
		}
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::SetTextureState(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    EArdaRHIResourceState State)
	{
		return TransitionTextureLayout(Object, Desc, InputRange, State);
	}

	FArdaRHIStatus FArdaVulkanCommandList::SetBufferState(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc,
	    EArdaRHIResourceState State)
	{
		auto* Buffer = As<FArdaVulkanBuffer>(Object);
		Retain(Object);
		EndRendering();
		const FArdaVulkanSyncState NewSync = ToVulkanSyncState(State);
		FArdaBufferTracking& Tracking = GetBufferTracking(*Buffer);
		vk::BufferMemoryBarrier2 Barrier;
		Barrier.srcStageMask = Tracking.mStageMask;
		Barrier.srcAccessMask = Tracking.mAccessMask;
		Barrier.dstStageMask = NewSync.mStages;
		Barrier.dstAccessMask = NewSync.mAccess;
		Barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		Barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		Barrier.buffer = Buffer->mBuffer;
		Barrier.offset = 0;
		Barrier.size = Desc.mByteSize;
		vk::DependencyInfo Dependency;
		Dependency.bufferMemoryBarrierCount = 1;
		Dependency.pBufferMemoryBarriers = &Barrier;
		mCommandBuffer.pipelineBarrier2(Dependency);
		Tracking.mAbstractState = State;
		Tracking.mStageMask = NewSync.mStages;
		Tracking.mAccessMask = NewSync.mAccess;
		Tracking.mbKnown = true;
		return {};
	}

	FArdaRHIStatus ValidateOwnershipBarrier(bool bBegin,
	    bool bEnd,
	    EArdaRHIQueueType SourceQueue,
	    EArdaRHIQueueType DestinationQueue,
	    EArdaRHIQueueType RecordingQueue)
	{
		if (!bBegin && !bEnd)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "A Vulkan cross-family ownership transfer requires paired begin-only and end-only barriers.");
		}
		if (RecordingQueue != (bBegin ? SourceQueue : DestinationQueue))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "The Vulkan ownership barrier was recorded on the wrong queue.");
		}
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::TransitionTexture(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureTransitionDesc& Transition)
	{
		auto* Texture = As<FArdaVulkanTexture>(Object);
		const bool bBegin = HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::BeginOnly);
		const bool bEnd = HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::EndOnly);
		if (Transition.mbQueueOwnershipTransfer)
		{
			const auto Context = mDevice.GetContext();
			const uint32_t SourceFamily = Context->GetQueueFamily(Transition.mSourceQueue);
			const uint32_t DestinationFamily = Context->GetQueueFamily(Transition.mDestinationQueue);
			if (SourceFamily != DestinationFamily)
			{
				if (auto Status = ValidateOwnershipBarrier(bBegin,
				        bEnd,
				        Transition.mSourceQueue,
				        Transition.mDestinationQueue,
				        mQueue);
				    !Status)
				{
					return Status;
				}
			}
			if (bEnd && Transition.mStateBefore != EArdaRHIResourceState::Unknown)
			{
				const auto Range = Transition.mSubresources.Resolve(Desc);
				auto& Tracking = GetTextureTracking(*Texture, Desc);
				const auto Layout = ToImageLayout(Transition.mStateBefore,
				    ImageAspect(Desc.mFormat) != vk::ImageAspectFlagBits::eColor);
				const auto Sync = ToVulkanSyncState(Transition.mStateBefore);
				for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
				{
					const size_t Index = TextureSubresourceIndex(Desc, MipLevel, ArraySlice, Plane);
					Tracking.mLayouts[Index] = Layout;
					Tracking.mStageMasks[Index] = Sync.mStages;
					Tracking.mAccessMasks[Index] = Sync.mAccess;
				}
			}
			if (SourceFamily != DestinationFamily)
			{
				Retain(Object);
				EndRendering();
				const auto Range = Transition.mSubresources.Resolve(Desc);
				auto& Tracking = GetTextureTracking(*Texture, Desc);
				eastl::vector<vk::ImageMemoryBarrier2> Barriers;
				Barriers.reserve(
				    static_cast<size_t>(Range.mMipLevelCount) * Range.mArraySliceCount * Range.mPlaneCount);
				for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
				{
					const size_t Index = TextureSubresourceIndex(Desc, MipLevel, ArraySlice, Plane);
					vk::ImageMemoryBarrier2 Barrier;
					Barrier.srcStageMask = bBegin ? Tracking.mStageMasks[Index] : vk::PipelineStageFlags2{};
					Barrier.srcAccessMask = bBegin ? Tracking.mAccessMasks[Index] : vk::AccessFlags2{};
					Barrier.dstStageMask = bEnd ? Tracking.mStageMasks[Index] : vk::PipelineStageFlags2{};
					Barrier.dstAccessMask = bEnd ? Tracking.mAccessMasks[Index] : vk::AccessFlags2{};
					Barrier.oldLayout = Tracking.mLayouts[Index];
					Barrier.newLayout = Tracking.mLayouts[Index];
					Barrier.srcQueueFamilyIndex = SourceFamily;
					Barrier.dstQueueFamilyIndex = DestinationFamily;
					Barrier.image = Texture->mImage;
					Barrier.subresourceRange =
					    vk::ImageSubresourceRange(ImageAspect(Desc.mFormat, Plane), MipLevel, 1, ArraySlice, 1);
					Barriers.push_back(Barrier);
					Tracking.mTouchedSubresources[Index] = 1;
				}
				vk::DependencyInfo Dependency;
				Dependency.imageMemoryBarrierCount = static_cast<uint32_t>(Barriers.size());
				Dependency.pImageMemoryBarriers = Barriers.data();
				mCommandBuffer.pipelineBarrier2(Dependency);
				Tracking.mQueueFamily = DestinationFamily;
				Tracking.mbQueueFamilyWritten = true;
				if (bBegin)
				{
					return {};
				}
				return TransitionTextureLayout(Object, Desc, Transition.mSubresources, Transition.mStateAfter);
			}
		}
		if (bBegin)
		{
			GlobalBarrier();
			Retain(Object);
			return {};
		}
		if (HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::Discard))
		{
			const auto Range = Transition.mSubresources.Resolve(Desc);
			auto& Tracking = GetTextureTracking(*Texture, Desc);
			for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
			{
				const size_t Index = TextureSubresourceIndex(Desc, MipLevel, ArraySlice, Plane);
				Tracking.mLayouts[Index] = vk::ImageLayout::eUndefined;
				Tracking.mStageMasks[Index] = vk::PipelineStageFlagBits2::eTopOfPipe;
				Tracking.mAccessMasks[Index] = {};
			}
		}
		return TransitionTextureLayout(Object, Desc, Transition.mSubresources, Transition.mStateAfter);
	}

	FArdaRHIStatus FArdaVulkanCommandList::TransitionBuffer(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc,
	    const FArdaRHIBufferTransitionDesc& Transition)
	{
		const bool bBegin = HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::BeginOnly);
		const bool bEnd = HasAnyFlags(Transition.mFlags, EArdaRHITransitionFlags::EndOnly);
		auto* Buffer = As<FArdaVulkanBuffer>(Object);
		if (Transition.mbQueueOwnershipTransfer)
		{
			const auto Context = mDevice.GetContext();
			const uint32_t SourceFamily = Context->GetQueueFamily(Transition.mSourceQueue);
			const uint32_t DestinationFamily = Context->GetQueueFamily(Transition.mDestinationQueue);
			if (SourceFamily != DestinationFamily)
			{
				if (auto Status = ValidateOwnershipBarrier(bBegin,
				        bEnd,
				        Transition.mSourceQueue,
				        Transition.mDestinationQueue,
				        mQueue);
				    !Status)
				{
					return Status;
				}
				Retain(Object);
				EndRendering();
				FArdaBufferTracking& Tracking = GetBufferTracking(*Buffer);
				vk::BufferMemoryBarrier2 Barrier;
				Barrier.srcStageMask = bBegin ? Tracking.mStageMask : vk::PipelineStageFlags2{};
				Barrier.srcAccessMask = bBegin ? Tracking.mAccessMask : vk::AccessFlags2{};
				Barrier.dstStageMask = bEnd ? Tracking.mStageMask : vk::PipelineStageFlags2{};
				Barrier.dstAccessMask = bEnd ? Tracking.mAccessMask : vk::AccessFlags2{};
				Barrier.srcQueueFamilyIndex = SourceFamily;
				Barrier.dstQueueFamilyIndex = DestinationFamily;
				Barrier.buffer = Buffer->mBuffer;
				Barrier.offset = 0;
				Barrier.size = Desc.mByteSize;
				vk::DependencyInfo Dependency;
				Dependency.bufferMemoryBarrierCount = 1;
				Dependency.pBufferMemoryBarriers = &Barrier;
				mCommandBuffer.pipelineBarrier2(Dependency);
				Tracking.mQueueFamily = DestinationFamily;
				if (bBegin)
				{
					return {};
				}
				return SetBufferState(Object, Desc, Transition.mStateAfter);
			}
		}
		if (bBegin)
		{
			GlobalBarrier();
			Retain(Object);
			return {};
		}
		return SetBufferState(Object, Desc, Transition.mStateAfter);
	}

	FArdaRHIStatus FArdaVulkanCommandList::BeginTrackingTextureState(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    EArdaRHIResourceState State)
	{
		auto* Texture = As<FArdaVulkanTexture>(Object);
		const auto Range = InputRange.Resolve(Desc);
		auto& Tracking = GetTextureTracking(*Texture, Desc);
		const vk::ImageLayout Layout =
		    ToImageLayout(State, ImageAspect(Desc.mFormat) != vk::ImageAspectFlagBits::eColor);
		const FArdaVulkanSyncState Sync = ToVulkanSyncState(State);
		for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
		{
			const size_t Index = TextureSubresourceIndex(Desc, MipLevel, ArraySlice, Plane);
			Tracking.mExpectedStartStates[Index] = State;
			Tracking.mAbstractStates[Index] = State;
			Tracking.mTouchedSubresources[Index] = 1;
			if (Tracking.mLayouts[Index] != vk::ImageLayout::eUndefined ||
			    (State != EArdaRHIResourceState::Unknown && State != Desc.mInitialState))
			{
				Tracking.mLayouts[Index] = Layout;
				Tracking.mStageMasks[Index] = Sync.mStages;
				Tracking.mAccessMasks[Index] = Sync.mAccess;
			}
		}
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::BeginTrackingBufferState(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc&,
	    EArdaRHIResourceState State)
	{
		auto* Buffer = As<FArdaVulkanBuffer>(Object);
		FArdaBufferTracking& Tracking = GetBufferTracking(*Buffer);
		const FArdaVulkanSyncState Sync = ToVulkanSyncState(State);
		Tracking.mExpectedStartState = State;
		Tracking.mbExpectedStartState = true;
		Tracking.mAbstractState = State;
		Tracking.mStageMask = Sync.mStages;
		Tracking.mAccessMask = Sync.mAccess;
		Tracking.mbKnown = true;
		return {};
	}

	TArdaRHIResult<FArdaRHINativeResourceState> FArdaVulkanCommandList::QueryTextureState(
	    const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange) const
	{
		auto* Texture = As<FArdaVulkanTexture>(Object);
		const auto Range = InputRange.Resolve(Desc);
		std::unique_lock<std::mutex> ResourceLock;
		const eastl::vector<vk::ImageLayout>* Layouts = nullptr;
		const eastl::vector<EArdaRHIResourceState>* AbstractStates = nullptr;
		const eastl::vector<vk::PipelineStageFlags2>* StageMasks = nullptr;
		const eastl::vector<vk::AccessFlags2>* AccessMasks = nullptr;
		uint32_t QueueFamily = 0;
		const auto Local = mTextureStates.find(Texture->GetIdentity());
		if (Local != mTextureStates.end())
		{
			Layouts = &Local->second.mLayouts;
			AbstractStates = &Local->second.mAbstractStates;
			StageMasks = &Local->second.mStageMasks;
			AccessMasks = &Local->second.mAccessMasks;
			QueueFamily = Local->second.mQueueFamily;
		}
		else
		{
			ResourceLock = std::unique_lock<std::mutex>(Texture->mLayoutMutex);
			Layouts = &Texture->mLayouts;
			AbstractStates = &Texture->mAbstractStates;
			StageMasks = &Texture->mStageMasks;
			AccessMasks = &Texture->mAccessMasks;
			QueueFamily = Texture->mQueueFamily;
		}
		const size_t First =
		    TextureSubresourceIndex(Desc, Range.mBaseMipLevel, Range.mBaseArraySlice, Range.mBasePlane);
		FArdaRHINativeResourceState Snapshot;
		Snapshot.mState = (*AbstractStates)[First];
		Snapshot.mNativeTypeName = "vulkan.image";
		Snapshot.mPrimaryState = static_cast<uint64_t>(static_cast<VkImageLayout>((*Layouts)[First]));
		Snapshot.mPipelineStageMask = VulkanStageMask((*StageMasks)[First]);
		Snapshot.mAccessMask = VulkanAccessMask((*AccessMasks)[First]);
		Snapshot.mQueueFamily = QueueFamily;
		Snapshot.mbKnown = true;
		const FArdaVulkanSyncState ExpectedSync = ToVulkanSyncState(Snapshot.mState);
		const vk::ImageLayout ExpectedLayout =
		    ToImageLayout(Snapshot.mState, ImageAspect(Desc.mFormat) != vk::ImageAspectFlagBits::eColor);
		const bool bUninitialized = (*Layouts)[First] == vk::ImageLayout::eUndefined &&
		    (*StageMasks)[First] == vk::PipelineStageFlagBits2::eTopOfPipe && !(*AccessMasks)[First];
		Snapshot.mbNativeCompatible = bUninitialized ||
		    ((*Layouts)[First] == ExpectedLayout && (*StageMasks)[First] == ExpectedSync.mStages &&
		        (*AccessMasks)[First] == ExpectedSync.mAccess);
		for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
		{
			const size_t Index = TextureSubresourceIndex(Desc, MipLevel, ArraySlice, Plane);
			if ((*AbstractStates)[Index] != Snapshot.mState || (*Layouts)[Index] != (*Layouts)[First] ||
			    (*StageMasks)[Index] != (*StageMasks)[First] || (*AccessMasks)[Index] != (*AccessMasks)[First])
			{
				return Fail<FArdaRHINativeResourceState>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "Vulkan texture range contains mixed backend states."));
			}
		}
		return {Snapshot, {}};
	}

	TArdaRHIResult<FArdaRHINativeResourceState> FArdaVulkanCommandList::QueryBufferState(
	    const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc&) const
	{
		auto* Buffer = As<FArdaVulkanBuffer>(Object);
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
			Tracking.mStageMask = Buffer->mStageMask;
			Tracking.mAccessMask = Buffer->mAccessMask;
			Tracking.mbKnown = Buffer->mbStateKnown;
			Tracking.mQueueFamily = Buffer->mQueueFamily;
		}
		FArdaRHINativeResourceState Snapshot;
		Snapshot.mState = Tracking.mAbstractState;
		Snapshot.mNativeTypeName = "vulkan.buffer";
		Snapshot.mPipelineStageMask = VulkanStageMask(Tracking.mStageMask);
		Snapshot.mAccessMask = VulkanAccessMask(Tracking.mAccessMask);
		Snapshot.mQueueFamily = Tracking.mQueueFamily;
		Snapshot.mbKnown = Tracking.mbKnown;
		const FArdaVulkanSyncState Expected = ToVulkanSyncState(Tracking.mAbstractState);
		Snapshot.mbNativeCompatible =
		    Tracking.mbKnown && Tracking.mStageMask == Expected.mStages && Tracking.mAccessMask == Expected.mAccess;
		return {Snapshot, {}};
	}

	void FArdaVulkanCommandList::GlobalBarrier()
	{
		EndRendering();
		EmitMemoryBarrier(mCommandBuffer,
		    vk::PipelineStageFlagBits2::eAllCommands,
		    vk::AccessFlagBits2::eMemoryWrite,
		    vk::PipelineStageFlagBits2::eAllCommands,
		    vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite);
	}

	FArdaRHIStatus FArdaVulkanCommandList::SetUAVBarriersForTexture(const FArdaProviderObjectRef&, bool Enabled)
	{
		if (Enabled)
		{
			GlobalBarrier();
		}
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::SetUAVBarriersForBuffer(const FArdaProviderObjectRef&, bool Enabled)
	{
		if (Enabled)
		{
			GlobalBarrier();
		}
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::AliasingBarrier(const FArdaProviderObjectRef& ResourceBefore,
	    const FArdaProviderObjectRef& ResourceAfter)
	{
		GlobalBarrier();
		Retain(ResourceBefore);
		Retain(ResourceAfter);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::ClearTexture(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    const FArdaRHIColor& Color)
	{
		return ClearColorTexture(Object,
		    Desc,
		    InputRange,
		    vk::ClearColorValue(std::array<float, 4>{Color.mR, Color.mG, Color.mB, Color.mA}));
	}

	FArdaRHIStatus FArdaVulkanCommandList::ClearTextureUInt(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& Range,
	    uint32_t Value)
	{
		return ClearColorTexture(Object,
		    Desc,
		    Range,
		    vk::ClearColorValue(std::array<uint32_t, 4>{Value, Value, Value, Value}));
	}

	FArdaRHIStatus FArdaVulkanCommandList::ClearBufferUInt(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc,
	    uint32_t Value)
	{
		auto* Buffer = As<FArdaVulkanBuffer>(Object);
		const auto Previous = GetBufferTracking(*Buffer).mAbstractState;
		if (auto Status = SetBufferState(Object, Desc, EArdaRHIResourceState::CopyDest); !Status)
		{
			return Status;
		}
		EndRendering();
		mCommandBuffer.fillBuffer(Buffer->mBuffer, 0, Desc.mByteSize, Value);
		return SetBufferState(Object, Desc, Previous);
	}

	template <typename ClearOperation>
	FArdaRHIStatus FArdaVulkanCommandList::ClearTextureWithStateRestore(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    ClearOperation&& Clear)
	{
		auto* Texture = As<FArdaVulkanTexture>(Object);
		const auto Range = InputRange.Resolve(Desc);
		auto& AbstractStates = GetTextureTracking(*Texture, Desc).mAbstractStates;
		eastl::vector<EArdaRHIResourceState> PreviousStates;
		PreviousStates.reserve(static_cast<size_t>(Range.mMipLevelCount) * Range.mArraySliceCount * Range.mPlaneCount);
		for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
		{
			PreviousStates.push_back(AbstractStates[TextureSubresourceIndex(Desc, MipLevel, ArraySlice, Plane)]);
		}
		if (auto Status = TransitionTextureLayout(Object, Desc, InputRange, EArdaRHIResourceState::CopyDest); !Status)
		{
			return Status;
		}
		Clear(*Texture, Range);
		size_t PreviousIndex = 0;
		for (const auto [MipLevel, ArraySlice, Plane] : FArdaTextureSubresources(Range))
		{
			const EArdaRHIResourceState Previous = PreviousStates[PreviousIndex++];
			if (Previous != EArdaRHIResourceState::CopyDest)
			{
				if (auto Status =
				        TransitionTextureLayout(Object, Desc, {MipLevel, 1, ArraySlice, 1, Plane, 1}, Previous);
				    !Status)
				{
					return Status;
				}
			}
		}
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::ClearColorTexture(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    const vk::ClearColorValue& Value)
	{
		return ClearTextureWithStateRestore(Object,
		    Desc,
		    InputRange,
		    [&](FArdaVulkanTexture& Texture, const FArdaRHITextureSubresourceRange& Range)
		    {
			    const vk::ImageSubresourceRange NativeRange(vk::ImageAspectFlagBits::eColor,
			        Range.mBaseMipLevel,
			        Range.mMipLevelCount,
			        Range.mBaseArraySlice,
			        Range.mArraySliceCount);
			    mCommandBuffer.clearColorImage(Texture.mImage,
			        vk::ImageLayout::eTransferDstOptimal,
			        Value,
			        NativeRange);
		    });
	}

	FArdaRHIStatus FArdaVulkanCommandList::ClearDepthStencilTexture(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc,
	    const FArdaRHITextureSubresourceRange& InputRange,
	    bool bClearDepth,
	    float Depth,
	    bool bClearStencil,
	    uint8_t Stencil)
	{
		return ClearTextureWithStateRestore(Object,
		    Desc,
		    InputRange,
		    [&](FArdaVulkanTexture& Texture, const FArdaRHITextureSubresourceRange& Range)
		    {
			    vk::ImageAspectFlags Aspect{};
			    if (bClearDepth)
			    {
				    Aspect |= vk::ImageAspectFlagBits::eDepth;
			    }
			    if (bClearStencil)
			    {
				    Aspect |= vk::ImageAspectFlagBits::eStencil;
			    }
			    const vk::ImageSubresourceRange NativeRange(Aspect,
			        Range.mBaseMipLevel,
			        Range.mMipLevelCount,
			        Range.mBaseArraySlice,
			        Range.mArraySliceCount);
			    mCommandBuffer.clearDepthStencilImage(Texture.mImage,
			        vk::ImageLayout::eTransferDstOptimal,
			        vk::ClearDepthStencilValue(Depth, Stencil),
			        NativeRange);
		    });
	}

	FArdaRHIStatus FArdaVulkanCommandList::BindSets(const FArdaVulkanPipeline& Pipeline,
	    const eastl::vector<FArdaProviderObjectRef>& Objects,
	    vk::PipelineBindPoint BindPoint)
	{
		if (Pipeline.mbDescriptorHeapPipeline)
		{
			if (!mbDescriptorHeapsBound)
			{
				const auto& Context = *mDevice.GetContext();
				mCommandBuffer.bindSamplerHeapEXT(Context.mSamplerDescriptorHeap.mBindInfo);
				mCommandBuffer.bindResourceHeapEXT(Context.mResourceDescriptorHeap.mBindInfo);
				mbDescriptorHeapsBound = true;
			}
		}
		else
		{
			mbDescriptorHeapsBound = false;
		}

		for (const auto& Object : Objects)
		{
			auto* Set = As<FArdaVulkanBindingSet>(Object);
			// Push-constant-only layouts have no descriptor-set group, but are valid
			// logical binding sets in the portable pipeline layout order.
			const bool bExpected = eastl::any_of(Pipeline.mRetainedLayouts.begin(),
			    Pipeline.mRetainedLayouts.end(),
			    [Set](const FArdaProviderObjectRef& Layout)
			    {
				    return Layout.get() == Set->mLayoutObject.get();
			    });
			if (!bExpected)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "A Vulkan binding set layout is not part of the active pipeline.");
			}
		}

		if (Pipeline.mbDescriptorBufferPipeline)
		{
			eastl::vector<vk::DescriptorBufferBindingInfoEXT> Buffers;
			for (const auto& Object : Objects)
			{
				auto* Set = static_cast<FArdaVulkanBindingSet*>(Object.get());
				if (!Set->mDescriptorBuffer)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "The pipeline requires descriptor-buffer tables.");
				}
				Buffers.emplace_back(Set->mDescriptorAddress, Set->mDescriptorUsage);
			}
			mCommandBuffer.bindDescriptorBuffersEXT(Buffers.size(), Buffers.data());
		}
		for (const FArdaVulkanPipeline::FArdaDescriptorSetGroup& Group : Pipeline.mSetGroups)
		{
			FArdaProviderObjectRef BoundObject;
			if (Group.mLogicalLayouts.size() == 1)
			{
				for (const auto& Object : Objects)
				{
					auto* Set = static_cast<FArdaVulkanBindingSet*>(Object.get());
					if (Set->mLayoutObject.get() == Group.mLogicalLayouts[0].get())
					{
						BoundObject = Object;
						break;
					}
				}
			}
			else
			{
				auto Merged = mDevice.CreateMergedBindingSet(Group.mLayout, Group.mLogicalLayouts, Objects);
				if (!Merged)
				{
					return eastl::move(Merged.mStatus);
				}
				BoundObject = eastl::move(Merged.mValue);
			}
			auto* BoundSet = As<FArdaVulkanBindingSet>(BoundObject);
			if (Group.mbDescriptorHeap)
			{
				if (!BoundSet->mbDescriptorHeap)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "A direct Vulkan layout requires a descriptor-heap table.");
				}
				const uint32_t BaseIndex = BoundSet->mDescriptorBaseIndex;
				vk::PushDataInfoEXT Push;
				Push.offset = Group.mHeapPushOffset;
				Push.data.address = &BaseIndex;
				Push.data.size = sizeof(BaseIndex);
				mCommandBuffer.pushDataEXT(Push);
				Retain(BoundObject);
				continue;
			}
			if (Pipeline.mbDescriptorBufferPipeline)
			{
				const uint32_t BufferIndex =
				    static_cast<uint32_t>(eastl::find(Objects.begin(), Objects.end(), BoundObject) - Objects.begin());
				const vk::DeviceSize Offset = 0;
				mCommandBuffer.setDescriptorBufferOffsetsEXT(BindPoint,
				    Pipeline.mLayout,
				    Group.mRegisterSpace,
				    1,
				    &BufferIndex,
				    &Offset);
				Retain(BoundObject);
				continue;
			}
			const vk::DescriptorSet DescriptorSet = BoundSet->mSet;
			mCommandBuffer
			    .bindDescriptorSets(BindPoint, Pipeline.mLayout, Group.mRegisterSpace, 1, &DescriptorSet, 0, nullptr);
			Retain(BoundObject);
		}
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::SetGraphicsState(const FArdaProviderGraphicsState& State)
	{
		auto* Pipeline = As<FArdaVulkanPipeline>(State.mPipeline);
		auto* Framebuffer = As<FArdaVulkanFramebuffer>(State.mFramebuffer);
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
		const bool bContinueRendering = mbRendering && !mbAutomaticBarriers && mRenderingFramebuffer == Framebuffer;
		if (!bContinueRendering)
		{
			EndRendering();
			if (mbAutomaticBarriers)
			{
				for (const auto& Target : Framebuffer->mColors)
				{
					auto* Texture = static_cast<FArdaVulkanTexture*>(Target.mTexture.get());
					if (auto Status = SetTextureState(Target.mTexture,
					        Texture->mDesc,
					        Target.mDesc.mSubresources,
					        EArdaRHIResourceState::RenderTarget);
					    !Status)
					{
						return Status;
					}
				}
				if (Framebuffer->mDepth.mTexture)
				{
					auto* Texture = static_cast<FArdaVulkanTexture*>(Framebuffer->mDepth.mTexture.get());
					if (auto Status = SetTextureState(Framebuffer->mDepth.mTexture,
					        Texture->mDesc,
					        Framebuffer->mDepth.mDesc.mSubresources,
					        Framebuffer->mDepth.mDesc.mbReadOnly ? EArdaRHIResourceState::DepthRead
					                                             : EArdaRHIResourceState::DepthWrite);
					    !Status)
					{
						return Status;
					}
				}
			}
			eastl::vector<vk::RenderingAttachmentInfo> Colors;
			for (const auto& Target : Framebuffer->mColors)
			{
				vk::RenderingAttachmentInfo Attachment;
				Attachment.imageView = *Target.mView;
				Attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
				Attachment.loadOp = vk::AttachmentLoadOp::eLoad;
				Attachment.storeOp = vk::AttachmentStoreOp::eStore;
				Colors.push_back(Attachment);
			}
			vk::RenderingAttachmentInfo Depth;
			vk::RenderingInfo Rendering;
			Rendering.renderArea = vk::Rect2D({0, 0}, Framebuffer->mExtent);
			Rendering.layerCount = Framebuffer->mLayerCount;
			Rendering.colorAttachmentCount = static_cast<uint32_t>(Colors.size());
			Rendering.pColorAttachments = Colors.data();
			if (Framebuffer->mDepth.mTexture)
			{
				Depth.imageView = *Framebuffer->mDepth.mView;
				Depth.imageLayout = Framebuffer->mDepth.mDesc.mbReadOnly
				    ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
				    : vk::ImageLayout::eDepthStencilAttachmentOptimal;
				Depth.loadOp = vk::AttachmentLoadOp::eLoad;
				Depth.storeOp = vk::AttachmentStoreOp::eStore;
				Rendering.pDepthAttachment = &Depth;
				if (Framebuffer->mDepth.mAspects & vk::ImageAspectFlagBits::eStencil)
				{
					Rendering.pStencilAttachment = &Depth;
				}
			}
			mCommandBuffer.beginRendering(Rendering);
			mbRendering = true;
			mRenderingFramebuffer = Framebuffer;
		}
		mCommandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, Pipeline->mPipeline);
		if (auto Status = BindSets(*Pipeline, State.mBindings, vk::PipelineBindPoint::eGraphics); !Status)
		{
			return Status;
		}
		eastl::vector<vk::Buffer> Buffers;
		eastl::vector<vk::DeviceSize> Offsets;
		for (const auto& Binding : State.mVertexBuffers)
		{
			auto* Buffer = As<FArdaVulkanBuffer>(Binding.mBuffer);
			while (Buffers.size() < Binding.mSlot)
			{
				Buffers.push_back({});
				Offsets.push_back(0);
			}
			Buffers.push_back(Buffer->mBuffer);
			Offsets.push_back(Binding.mOffset);
		}
		if (!Buffers.empty())
		{
			mCommandBuffer.bindVertexBuffers(0, static_cast<uint32_t>(Buffers.size()), Buffers.data(), Offsets.data());
		}
		if (State.mIndexBuffer)
		{
			auto* Buffer = As<FArdaVulkanBuffer>(State.mIndexBuffer);
			mCommandBuffer.bindIndexBuffer(Buffer->mBuffer,
			    State.mIndexOffset,
			    State.mIndexFormat == EArdaRHIFormat::R16UInt ? vk::IndexType::eUint16 : vk::IndexType::eUint32);
		}
		eastl::vector<vk::Viewport> Viewports;
		for (const auto& Source : State.mViewports)
		{
			Viewports.push_back(vk::Viewport(Source.mMinX,
			    Source.mMaxY,
			    Source.mMaxX - Source.mMinX,
			    -(Source.mMaxY - Source.mMinY),
			    Source.mMinZ,
			    Source.mMaxZ));
		}
		if (Viewports.empty())
		{
			Viewports.push_back(vk::Viewport(0.f,
			    static_cast<float>(Framebuffer->mExtent.height),
			    static_cast<float>(Framebuffer->mExtent.width),
			    -static_cast<float>(Framebuffer->mExtent.height),
			    0.f,
			    1.f));
		}
		mCommandBuffer.setViewport(0, static_cast<uint32_t>(Viewports.size()), Viewports.data());
		eastl::vector<vk::Rect2D> Scissors;
		for (const auto& Source : State.mScissors)
		{
			Scissors.push_back(vk::Rect2D({Source.mMinX, Source.mMinY},
			    {static_cast<uint32_t>(eastl::max(0, Source.mMaxX - Source.mMinX)),
			        static_cast<uint32_t>(eastl::max(0, Source.mMaxY - Source.mMinY))}));
		}
		if (Scissors.empty())
		{
			Scissors.push_back(vk::Rect2D({0, 0}, Framebuffer->mExtent));
		}
		mCommandBuffer.setScissor(0, static_cast<uint32_t>(Scissors.size()), Scissors.data());
		mBoundGraphics = Pipeline;
		mBoundCompute = nullptr;
		mBoundRayTracing = nullptr;
		mBoundShaderTable = nullptr;
		mRestoreState = [this, State]
		{
			return SetGraphicsState(State);
		};
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::SetComputeState(const FArdaProviderComputeState& State)
	{
		auto* Pipeline = As<FArdaVulkanPipeline>(State.mPipeline);
		Retain(State.mPipeline);
		for (const auto& Binding : State.mBindings)
		{
			Retain(Binding);
		}
		EndRendering();
		mCommandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, Pipeline->mPipeline);
		if (auto Status = BindSets(*Pipeline, State.mBindings, vk::PipelineBindPoint::eCompute); !Status)
		{
			return Status;
		}
		mBoundCompute = Pipeline;
		mBoundGraphics = nullptr;
		mBoundRayTracing = nullptr;
		mBoundShaderTable = nullptr;
		mRestoreState = [this, State]
		{
			return SetComputeState(State);
		};
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::SetMeshletState(const FArdaProviderMeshletState& State)
	{
		FArdaProviderGraphicsState Graphics;
		Graphics.mPipeline = State.mPipeline;
		Graphics.mFramebuffer = State.mFramebuffer;
		Graphics.mBindings = State.mBindings;
		Graphics.mViewports = State.mViewports;
		Graphics.mScissors = State.mScissors;
		return SetGraphicsState(Graphics);
	}

	FArdaRHIStatus FArdaVulkanCommandList::SetPushConstants(const void* Data, size_t Size)
	{
		const FArdaVulkanPipeline* Pipeline = mBoundGraphics ? mBoundGraphics
		    : mBoundCompute                                  ? mBoundCompute
		    : mBoundRayTracing                               ? &mBoundRayTracing->mBindings
		                                                     : nullptr;
		if (Pipeline && Data && Size && Pipeline->mPushSize)
		{
			mPushConstants.assign(static_cast<const uint8_t*>(Data), static_cast<const uint8_t*>(Data) + Size);
			mCommandBuffer.pushConstants(Pipeline->mLayout,
			    Pipeline->mPushStages,
			    0,
			    static_cast<uint32_t>(eastl::min<size_t>(Size, Pipeline->mPushSize)),
			    Data);
		}
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::EnsureRendering()
	{
		if (!mRecordingError)
		{
			return mRecordingError;
		}
		if (mbRendering)
		{
			return {};
		}
		if (!mbOpen || !mBoundGraphics || !mRestoreState)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Vulkan drawing requires an open list with bound graphics state.");
		}
		const auto Restore = mRestoreState;
		const auto Constants = mPushConstants;
		if (auto Status = Restore(); !Status)
		{
			mRecordingError = Status;
			return Status;
		}
		(void)SetPushConstants(Constants.data(), Constants.size());
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::Draw(const FArdaRHIDrawArguments& Arguments)
	{
		if (auto Status = EnsureRendering(); !Status)
		{
			mRecordingError = Status;
			return Status;
		}
		mCommandBuffer.draw(Arguments.mVertexCount,
		    Arguments.mInstanceCount,
		    Arguments.mStartVertex,
		    Arguments.mStartInstance);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::DrawIndexed(const FArdaRHIDrawArguments& Arguments)
	{
		if (auto Status = EnsureRendering(); !Status)
		{
			mRecordingError = Status;
			return Status;
		}
		mCommandBuffer.drawIndexed(Arguments.mVertexCount,
		    Arguments.mInstanceCount,
		    Arguments.mStartIndex,
		    static_cast<int32_t>(Arguments.mStartVertex),
		    Arguments.mStartInstance);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::DrawIndirect(const FArdaProviderObjectRef& Arguments,
	    uint64_t Offset,
	    uint32_t DrawCount,
	    uint32_t Stride)
	{
		if (auto Status = EnsureRendering(); !Status)
		{
			return Status;
		}
		const vk::Buffer Buffer = As<FArdaVulkanBuffer>(Arguments)->mBuffer;
		const uint32_t Limit = eastl::max(1u, mDevice.GetContext()->mMaxIndirectDrawCount);
		for (uint32_t First = 0; First < DrawCount;)
		{
			const uint32_t Count = eastl::min(DrawCount - First, Limit);
			mCommandBuffer.drawIndirect(Buffer, Offset + uint64_t{First} * Stride, Count, Stride);
			First += Count;
		}
		Retain(Arguments);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::DrawIndexedIndirect(const FArdaProviderObjectRef& Arguments,
	    uint64_t Offset,
	    uint32_t DrawCount,
	    uint32_t Stride)
	{
		if (auto Status = EnsureRendering(); !Status)
		{
			return Status;
		}
		const vk::Buffer Buffer = As<FArdaVulkanBuffer>(Arguments)->mBuffer;
		const uint32_t Limit = eastl::max(1u, mDevice.GetContext()->mMaxIndirectDrawCount);
		for (uint32_t First = 0; First < DrawCount;)
		{
			const uint32_t Count = eastl::min(DrawCount - First, Limit);
			mCommandBuffer.drawIndexedIndirect(Buffer, Offset + uint64_t{First} * Stride, Count, Stride);
			First += Count;
		}
		Retain(Arguments);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::Dispatch(uint32_t X, uint32_t Y, uint32_t Z)
	{
		mCommandBuffer.dispatch(X, Y, Z);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::DispatchIndirect(const FArdaProviderObjectRef& Arguments, uint64_t Offset)
	{
		mCommandBuffer.dispatchIndirect(As<FArdaVulkanBuffer>(Arguments)->mBuffer, Offset);
		Retain(Arguments);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::DispatchMesh(uint32_t X, uint32_t Y, uint32_t Z)
	{
		if (auto Status = EnsureRendering(); !Status)
		{
			return Status;
		}
		if (!mBoundGraphics)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A Vulkan mesh pipeline must be bound before dispatch.");
		}
		mCommandBuffer.drawMeshTasksEXT(X, Y, Z);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::BeginTimerQuery(const FArdaProviderObjectRef& Object)
	{
		auto* Query = As<FArdaVulkanTimerQuery>(Object);
		if (!IsOpen())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A timer query requires an open Vulkan command list.");
		}
		const uint32_t Bits = mDevice.GetCapabilities().mQueues.GetTimestampValidBits(mQueue);
		if (!Bits)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "The Vulkan command queue does not support timestamps.");
		}
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    EndRendering(); // vkCmdResetQueryPool must be outside a rendering scope.
			    if (auto Status = Query->Begin(this, mCommandBuffer, Bits); !Status)
			    {
				    return Status;
			    }
			    Retain(Object);
			    if (eastl::find(mTimerQueries.begin(), mTimerQueries.end(), Object) == mTimerQueries.end())
			    {
				    mTimerQueries.push_back(Object);
			    }
			    return {};
		    });
	}

	FArdaRHIStatus FArdaVulkanCommandList::EndTimerQuery(const FArdaProviderObjectRef& Object)
	{
		auto* Query = As<FArdaVulkanTimerQuery>(Object);
		if (!IsOpen())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A timer query requires an open Vulkan command list.");
		}
		return VulkanTry(
		    [&]()
		    {
			    return Query->End(this, mCommandBuffer);
		    });
	}
}

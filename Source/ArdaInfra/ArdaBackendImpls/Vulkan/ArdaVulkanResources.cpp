#include "ArdaVulkanInternal.h"

namespace arda::vk_detail
{
	bool AddSparseBindingRange(TArdaSparseMappingSet<bool>& Ranges, uint64_t Domain, uint64_t Begin, uint64_t Size)
	{
		if (!Size || Size > UINT64_MAX - Begin)
		{
			return false;
		}
		for (const auto& Range : Ranges.GetRanges())
		{
			if (Range.mDomain == Domain && Range.mBegin < Begin + Size && Begin < Range.mEnd)
			{
				return false;
			}
		}
		return Ranges.Replace(Domain, Begin, Size, true);
	}

	vk::ImageCreateInfo MakeVulkanTextureCreateInfo(const FArdaRHITextureDesc& Desc,
	    bool AliasedMappings,
	    const void* ExternalInfo)
	{
		vk::ImageCreateInfo Info;
		Info.imageType = Desc.mDimension == EArdaRHITextureDimension::Texture3D
		    ? vk::ImageType::e3D
		    : ((Desc.mDimension == EArdaRHITextureDimension::Texture1D ||
		           Desc.mDimension == EArdaRHITextureDimension::Texture1DArray)
		              ? vk::ImageType::e1D
		              : vk::ImageType::e2D);
		Info.format = ToVulkan(Desc.mFormat);
		Info.extent = vk::Extent3D(Desc.mWidth, Desc.mHeight, Desc.mDepth);
		Info.mipLevels = Desc.mMipLevels;
		Info.arrayLayers = Desc.mArraySize;
		Info.samples = static_cast<vk::SampleCountFlagBits>(eastl::max(1u, Desc.mSampleCount));
		Info.tiling = vk::ImageTiling::eOptimal;
		Info.usage = vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
		if (HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::ShaderResource))
		{
			Info.usage |= vk::ImageUsageFlagBits::eSampled;
		}
		if (Desc.mbExternalComputeInterop || HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::UnorderedAccess))
		{
			Info.usage |= vk::ImageUsageFlagBits::eStorage;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::RenderTarget))
		{
			Info.usage |= vk::ImageUsageFlagBits::eColorAttachment;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::DepthStencil))
		{
			Info.usage |= vk::ImageUsageFlagBits::eDepthStencilAttachment;
		}
		if (Desc.mDimension == EArdaRHITextureDimension::TextureCube ||
		    Desc.mDimension == EArdaRHITextureDimension::TextureCubeArray)
		{
			Info.flags |= vk::ImageCreateFlagBits::eCubeCompatible;
		}
		if (Desc.mbTiled)
		{
			Info.flags |= vk::ImageCreateFlagBits::eSparseBinding | vk::ImageCreateFlagBits::eSparseResidency |
			    (AliasedMappings ? vk::ImageCreateFlagBits::eSparseAliased : vk::ImageCreateFlags{});
		}
		if (Desc.mbVirtual)
		{
			Info.flags |= vk::ImageCreateFlagBits::eAlias;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::Typeless))
		{
			Info.flags |= vk::ImageCreateFlagBits::eMutableFormat;
		}
		Info.sharingMode = vk::SharingMode::eExclusive;
		Info.initialLayout = vk::ImageLayout::eUndefined;
		Info.pNext = ExternalInfo;
		return Info;
	}

	vk::BufferCreateInfo MakeVulkanBufferCreateInfo(const FArdaRHIBufferDesc& Desc,
	    bool BufferDeviceAddress,
	    bool AliasedMappings,
	    const void* ExternalInfo)
	{
		vk::BufferCreateInfo Info;
		Info.size = eastl::max<uint64_t>(1, Desc.mByteSize);
		Info.usage = vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst;
		if (HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::Vertex))
		{
			Info.usage |= vk::BufferUsageFlagBits::eVertexBuffer;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::Index))
		{
			Info.usage |= vk::BufferUsageFlagBits::eIndexBuffer;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::Constant))
		{
			Info.usage |= vk::BufferUsageFlagBits::eUniformBuffer;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::ShaderResource) ||
		    HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::UnorderedAccess) ||
		    HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::Structured) ||
		    HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::Raw))
		{
			Info.usage |= vk::BufferUsageFlagBits::eStorageBuffer;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::Indirect))
		{
			Info.usage |= vk::BufferUsageFlagBits::eIndirectBuffer;
		}
		if (BufferDeviceAddress)
		{
			Info.usage |= vk::BufferUsageFlagBits::eShaderDeviceAddress;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::AccelStructBuildInput))
		{
			Info.usage |= vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::AccelStructStorage))
		{
			Info.usage |= vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::ShaderBindingTable))
		{
			Info.usage |= vk::BufferUsageFlagBits::eShaderBindingTableKHR;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::OpacityMicromapBuildInput))
		{
			Info.usage |= vk::BufferUsageFlagBits::eMicromapBuildInputReadOnlyEXT;
		}
		if (Desc.mbTiled)
		{
			Info.flags |= vk::BufferCreateFlagBits::eSparseBinding | vk::BufferCreateFlagBits::eSparseResidency |
			    (AliasedMappings ? vk::BufferCreateFlagBits::eSparseAliased : vk::BufferCreateFlags{});
		}
		Info.sharingMode = vk::SharingMode::eExclusive;
		Info.pNext = ExternalInfo;
		return Info;
	}

	bool FArdaVulkanProviderDevice::CanReuseTexture(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc& Desc) const noexcept
	{
		auto* Texture = As<FArdaVulkanTexture>(Object);
		if (!Texture->mImage || !Texture->mbOwned || Texture->mCudaMapping || Texture->mDesc.mbTiled)
		{
			return false;
		}
		// The cache owns this resource exclusively after every recording/submission lease retires.
		// A fresh facade starts on Graphics; completion alone does not transfer Vulkan ownership.
		std::lock_guard<std::mutex> Lock(Texture->mLayoutMutex);
		const size_t Count = TextureSubresourceCount(Desc);
		if (Texture->mQueueFamily != mContext->mQueueFamily || Texture->mLayouts.size() != Count ||
		    Texture->mAbstractStates.size() != Count || Texture->mStageMasks.size() != Count ||
		    Texture->mAccessMasks.size() != Count)
		{
			return false;
		}
		const FArdaVulkanSyncState InitialSync = ToVulkanSyncState(Desc.mInitialState);
		const vk::ImageLayout InitialLayout =
		    ToImageLayout(Desc.mInitialState, ImageAspect(Desc.mFormat) != vk::ImageAspectFlagBits::eColor);
		for (size_t Index = 0; Index < Count; ++Index)
		{
			const bool bUninitialized = Texture->mLayouts[Index] == vk::ImageLayout::eUndefined &&
			    Texture->mStageMasks[Index] == vk::PipelineStageFlagBits2::eTopOfPipe && !Texture->mAccessMasks[Index];
			if (Texture->mAbstractStates[Index] != Desc.mInitialState ||
			    (!bUninitialized &&
			        (Texture->mLayouts[Index] != InitialLayout || Texture->mStageMasks[Index] != InitialSync.mStages ||
			            Texture->mAccessMasks[Index] != InitialSync.mAccess)))
			{
				return false;
			}
		}
		return true;
	}

	bool FArdaVulkanProviderDevice::CanReuseBuffer(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc) const noexcept
	{
		return CanReuseBufferForQueue(Object, Desc, EArdaRHIQueueType::Graphics);
	}

	bool FArdaVulkanProviderDevice::CanReuseBufferForQueue(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc& Desc,
	    EArdaRHIQueueType Queue) const noexcept
	{
		auto* Buffer = As<FArdaVulkanBuffer>(Object);
		if (!Buffer->mBuffer || !Buffer->mbOwned || Buffer->mCudaMapping || Buffer->mDesc.mbTiled)
		{
			return false;
		}
		// Inspect the completed native state; resetting bookkeeping cannot replace a GPU barrier.
		std::lock_guard<std::mutex> Lock(Buffer->mStateMutex);
		const FArdaVulkanSyncState InitialSync = ToVulkanSyncState(Desc.mInitialState);
		return Buffer->mbStateKnown && Buffer->mQueueFamily == mContext->GetQueueFamily(Queue) &&
		    Buffer->mAbstractState == Desc.mInitialState && Buffer->mStageMask == InitialSync.mStages &&
		    Buffer->mAccessMask == InitialSync.mAccess;
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateTexture(const FArdaRHITextureDesc& Desc)
	{
		if (Desc.mbExternalComputeInterop && !mContext->mCudaCapabilities.mbSurfaceAccess)
		{
			return Fail<FArdaProviderObjectRef>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Vulkan CUDA surface handles are unavailable."));
		}
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    if (ToVulkan(Desc.mFormat) == vk::Format::eUndefined)
			    {
				    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "The Vulkan texture format is unsupported."));
			    }
			    auto Texture = eastl::make_shared<FArdaVulkanTexture>();
			    Texture->mContext = mContext;
			    Texture->mDesc = Desc;
			    const size_t SubresourceCount = TextureSubresourceCount(Desc);
			    Texture->mLayouts.assign(SubresourceCount, vk::ImageLayout::eUndefined);
			    Texture->mAbstractStates.assign(SubresourceCount, Desc.mInitialState);
			    Texture->mStageMasks.assign(SubresourceCount, vk::PipelineStageFlagBits2::eTopOfPipe);
			    Texture->mAccessMasks.assign(SubresourceCount, vk::AccessFlags2{});
			    Texture->mQueueFamily = mContext->mQueueFamily;
			    vk::ExternalMemoryImageCreateInfo ExternalInfo(VulkanCudaMemoryHandleType);
			    const auto Info = MakeVulkanTextureCreateInfo(Desc,
			        mCapabilities.mResidency.mbAliasedMappings,
			        Desc.mbExternalComputeInterop && mContext->mCudaContext ? &ExternalInfo : nullptr);
			    Texture->mImage = mContext->mDevice.createImage(Info);
			    if (Desc.mbVirtual)
			    {
				    return {Texture, {}};
			    }
			    if (Desc.mbTiled)
			    {
				    Texture->CreateDefaultView();
				    return {Texture, {}};
			    }
			    const auto Requirements = mContext->mDevice.getImageMemoryRequirements(Texture->mImage);
			    const uint32_t MemoryType =
			        mContext->FindMemoryType(Requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
			    if (MemoryType == UINT32_MAX)
			    {
				    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
				        "No Vulkan device-local image memory type is available."));
			    }
			    vk::MemoryAllocateInfo Allocation(Requirements.size, MemoryType);
			    vk::MemoryDedicatedAllocateInfo Dedicated(Texture->mImage, {});
			    vk::ExportMemoryAllocateInfo Export(VulkanCudaMemoryHandleType);
			    if (Desc.mbExternalComputeInterop && mContext->mCudaContext)
			    {
				    Allocation.pNext = &Dedicated;
				    Dedicated.pNext = &Export;
			    }
			    Texture->mMemory = mContext->mDevice.allocateMemory(Allocation);
			    Texture->mMemoryAllocationInfo = {
			        reinterpret_cast<const void*>(static_cast<VkDeviceMemory>(Texture->mMemory)),
			        Requirements.size,
			        true};
			    mContext->mDevice.bindImageMemory(Texture->mImage, Texture->mMemory, 0);
			    Texture->CreateDefaultView();
			    if (Desc.mbExternalComputeInterop && mContext->mCudaContext)
			    {
				    auto Mapping = mContext->ImportCudaMemory(Texture->mMemory, Requirements.size, 0, &Desc);
				    if (!Mapping)
				    {
					    return Fail<FArdaProviderObjectRef>(Mapping.mStatus);
				    }
				    Texture->mCudaMapping = eastl::move(Mapping.mValue);
			    }
			    return {Texture, {}};
		    });
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateBuffer(const FArdaRHIBufferDesc& Desc)
	{
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Buffer = eastl::make_shared<FArdaVulkanBuffer>();
			    Buffer->mContext = mContext;
			    Buffer->mDesc = Desc;
			    const FArdaVulkanSyncState InitialSync = ToVulkanSyncState(Desc.mInitialState);
			    Buffer->mAbstractState = Desc.mInitialState;
			    Buffer->mStageMask = InitialSync.mStages;
			    Buffer->mAccessMask = InitialSync.mAccess;
			    Buffer->mbStateKnown = true;
			    Buffer->mQueueFamily = mContext->mQueueFamily;
			    vk::ExternalMemoryBufferCreateInfo ExternalInfo(VulkanCudaMemoryHandleType);
			    const auto Info = MakeVulkanBufferCreateInfo(Desc,
			        mContext->mbBufferDeviceAddress,
			        mCapabilities.mResidency.mbAliasedMappings,
			        Desc.mbExternalComputeInterop && mContext->mCudaContext ? &ExternalInfo : nullptr);
			    Buffer->mBuffer = mContext->mDevice.createBuffer(Info);
			    if (Desc.mbVirtual || Desc.mbTiled)
			    {
				    return {Buffer, {}};
			    }
			    const auto Requirements = mContext->mDevice.getBufferMemoryRequirements(Buffer->mBuffer);
			    const vk::MemoryPropertyFlags MemoryFlags = Desc.mCpuAccess == EArdaRHICpuAccess::None
			        ? vk::MemoryPropertyFlags(vk::MemoryPropertyFlagBits::eDeviceLocal)
			        : vk::MemoryPropertyFlags(
			              vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
			    const uint32_t MemoryType = mContext->FindMemoryType(Requirements.memoryTypeBits, MemoryFlags);
			    if (MemoryType == UINT32_MAX)
			    {
				    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
				        Desc.mCpuAccess == EArdaRHICpuAccess::None
				            ? "No Vulkan device-local buffer memory type is available."
				            : "No coherent host-visible Vulkan buffer memory type is available."));
			    }
			    vk::MemoryAllocateFlagsInfo AllocateFlags(vk::MemoryAllocateFlagBits::eDeviceAddress);
			    vk::MemoryAllocateInfo Allocate(Requirements.size, MemoryType);
			    Allocate.pNext = mContext->mbBufferDeviceAddress ? &AllocateFlags : nullptr;
			    vk::MemoryDedicatedAllocateInfo Dedicated({}, Buffer->mBuffer);
			    vk::ExportMemoryAllocateInfo Export(VulkanCudaMemoryHandleType);
			    if (Desc.mbExternalComputeInterop && mContext->mCudaContext)
			    {
				    Dedicated.pNext = Allocate.pNext;
				    Export.pNext = &Dedicated;
				    Allocate.pNext = &Export;
			    }
			    Buffer->mMemory = mContext->mDevice.allocateMemory(Allocate);
			    Buffer->mMemoryAllocationInfo = {
			        reinterpret_cast<const void*>(static_cast<VkDeviceMemory>(Buffer->mMemory)),
			        Requirements.size,
			        true};
			    mContext->mDevice.bindBufferMemory(Buffer->mBuffer, Buffer->mMemory, 0);
			    if (Desc.mbExternalComputeInterop && mContext->mCudaContext)
			    {
				    auto Mapping =
				        mContext->ImportCudaMemory(Buffer->mMemory, Requirements.size, Desc.mByteSize, nullptr);
				    if (!Mapping)
				    {
					    return Fail<FArdaProviderObjectRef>(Mapping.mStatus);
				    }
				    Buffer->mCudaMapping = eastl::move(Mapping.mValue);
			    }
			    return {Buffer, {}};
		    });
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateHeap(const FArdaRHIHeapDesc& Desc)
	{
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    const vk::MemoryPropertyFlags Flags = Desc.mType == EArdaRHIHeapType::DeviceLocal
			        ? vk::MemoryPropertyFlags(vk::MemoryPropertyFlagBits::eDeviceLocal)
			        : vk::MemoryPropertyFlags(
			              vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
			    const uint32_t MemoryType = mContext->FindMemoryType(Desc.mMemoryTypeBits, Flags);
			    if (MemoryType == UINT32_MAX)
			    {
				    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "No Vulkan memory type satisfies the explicit heap descriptor."));
			    }
			    auto Heap = eastl::make_shared<FArdaVulkanHeap>();
			    Heap->mContext = mContext;
			    Heap->mDesc = Desc;
			    Heap->mMemoryType = MemoryType;
			    vk::MemoryAllocateFlagsInfo AllocateFlags(vk::MemoryAllocateFlagBits::eDeviceAddress);
			    vk::MemoryAllocateInfo Allocate(Desc.mCapacity, MemoryType);
			    Allocate.pNext = mContext->mbBufferDeviceAddress ? &AllocateFlags : nullptr;
			    Heap->mMemory = mContext->mDevice.allocateMemory(Allocate);
			    return {Heap, {}};
		    });
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaVulkanProviderDevice::QueryTextureMemoryRequirements(
	    const FArdaRHITextureDesc& Desc)
	{
		if (ToVulkan(Desc.mFormat) == vk::Format::eUndefined)
		{
			return Fail<FArdaRHIMemoryRequirements>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "The Vulkan texture format is unsupported."));
		}
		if (Desc.mbExternalComputeInterop && !mContext->mCudaContext)
		{
			return Fail<FArdaRHIMemoryRequirements>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Vulkan CUDA external memory is unavailable."));
		}
		return VulkanTryResult<FArdaRHIMemoryRequirements>(
		    [&]() -> TArdaRHIResult<FArdaRHIMemoryRequirements>
		    {
			    vk::ExternalMemoryImageCreateInfo ExternalInfo(VulkanCudaMemoryHandleType);
			    const auto Info = MakeVulkanTextureCreateInfo(Desc,
			        mCapabilities.mResidency.mbAliasedMappings,
			        Desc.mbExternalComputeInterop ? &ExternalInfo : nullptr);
			    const auto Image = mContext->mDevice.createImageUnique(Info);
			    const auto Requirements = mContext->mDevice.getImageMemoryRequirements(*Image);
			    return {{Requirements.size, Requirements.alignment, Requirements.memoryTypeBits}, {}};
		    });
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaVulkanProviderDevice::QueryBufferMemoryRequirements(
	    const FArdaRHIBufferDesc& Desc)
	{
		if (Desc.mbExternalComputeInterop && !mContext->mCudaContext)
		{
			return Fail<FArdaRHIMemoryRequirements>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Vulkan CUDA external memory is unavailable."));
		}
		return VulkanTryResult<FArdaRHIMemoryRequirements>(
		    [&]() -> TArdaRHIResult<FArdaRHIMemoryRequirements>
		    {
			    vk::ExternalMemoryBufferCreateInfo ExternalInfo(VulkanCudaMemoryHandleType);
			    const auto Info = MakeVulkanBufferCreateInfo(Desc,
			        mContext->mbBufferDeviceAddress,
			        mCapabilities.mResidency.mbAliasedMappings,
			        Desc.mbExternalComputeInterop ? &ExternalInfo : nullptr);
			    const auto Buffer = mContext->mDevice.createBufferUnique(Info);
			    const auto Requirements = mContext->mDevice.getBufferMemoryRequirements(*Buffer);
			    return {{Requirements.size, Requirements.alignment, Requirements.memoryTypeBits}, {}};
		    });
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaVulkanProviderDevice::GetTextureMemoryRequirements(
	    const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc&)
	{
		const auto Requirements = mContext->mDevice.getImageMemoryRequirements(As<FArdaVulkanTexture>(Object)->mImage);
		return {{Requirements.size, Requirements.alignment, Requirements.memoryTypeBits}, {}};
	}

	TArdaRHIResult<FArdaRHIMemoryRequirements> FArdaVulkanProviderDevice::GetBufferMemoryRequirements(
	    const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc&)
	{
		const auto Requirements = mContext->mDevice.getBufferMemoryRequirements(As<FArdaVulkanBuffer>(Object)->mBuffer);
		return {{Requirements.size, Requirements.alignment, Requirements.memoryTypeBits}, {}};
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::BindTextureMemory(const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureDesc&,
	    const FArdaProviderObjectRef& HeapObject,
	    uint64_t Offset)
	{
		auto* Texture = As<FArdaVulkanTexture>(Object);
		auto* Heap = As<FArdaVulkanHeap>(HeapObject);
		if (Heap->mDesc.mType != EArdaRHIHeapType::DeviceLocal)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "Vulkan optimal textures require a device-local explicit heap.");
		}
		if (!(mContext->mDevice.getImageMemoryRequirements(Texture->mImage).memoryTypeBits & (1u << Heap->mMemoryType)))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "The Vulkan heap memory type is incompatible with the texture.");
		}
		std::lock_guard<std::mutex> Lock(Texture->mLayoutMutex);
		if (Texture->mMemory || Texture->mHeap)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Vulkan virtual texture memory is already bound.");
		}
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    mContext->mDevice.bindImageMemory(Texture->mImage, Heap->mMemory, Offset);
			    Texture->CreateDefaultView();
			    Texture->mHeap = HeapObject;
			    return {};
		    });
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::BindBufferMemory(const FArdaProviderObjectRef& Object,
	    const FArdaRHIBufferDesc&,
	    const FArdaProviderObjectRef& HeapObject,
	    uint64_t Offset)
	{
		auto* Buffer = As<FArdaVulkanBuffer>(Object);
		auto* Heap = As<FArdaVulkanHeap>(HeapObject);
		if (!(mContext->mDevice.getBufferMemoryRequirements(Buffer->mBuffer).memoryTypeBits &
		        (1u << Heap->mMemoryType)))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "The Vulkan heap memory type is incompatible with the buffer.");
		}
		std::lock_guard<std::mutex> Lock(Buffer->mStateMutex);
		if (Buffer->mMemory || Buffer->mHeap)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Vulkan virtual buffer memory is already bound.");
		}
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    mContext->mDevice.bindBufferMemory(Buffer->mBuffer, Heap->mMemory, Offset);
			    Buffer->mHeap = HeapObject;
			    return {};
		    });
	}

	TArdaRHIResult<FArdaRHITextureTiling> FArdaVulkanProviderDevice::GetTextureTiling(
	    const FArdaProviderObjectRef& Object)
	{
		auto* Texture = As<FArdaVulkanTexture>(Object);
		return VulkanTryResult<FArdaRHITextureTiling>(
		    [&]() -> TArdaRHIResult<FArdaRHITextureTiling>
		    {
			    const auto Sparse = mContext->mDevice.getImageSparseMemoryRequirements(Texture->mImage);
			    if (Sparse.empty())
			    {
				    return Fail<FArdaRHITextureTiling>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "The Vulkan image format has no sparse residency requirements."));
			    }
			    const auto& Requirement = Sparse.front();
			    const vk::MemoryRequirements Memory = mContext->mDevice.getImageMemoryRequirements(Texture->mImage);
			    FArdaRHITextureTiling Result;
			    Result.mTileCount = static_cast<uint32_t>((Memory.size + Memory.alignment - 1) / Memory.alignment);
			    Result.mTileShape = {Requirement.formatProperties.imageGranularity.width,
			        Requirement.formatProperties.imageGranularity.height,
			        Requirement.formatProperties.imageGranularity.depth};
			    Result.mPackedMips.mStandardMipCount = Requirement.imageMipTailFirstLod;
			    Result.mPackedMips.mPackedMipCount = Texture->mDesc.mMipLevels > Requirement.imageMipTailFirstLod
			        ? Texture->mDesc.mMipLevels - Requirement.imageMipTailFirstLod
			        : 0;
			    Result.mPackedMips.mPackedMipTileCount =
			        static_cast<uint32_t>((Requirement.imageMipTailSize + Memory.alignment - 1) / Memory.alignment);
			    Result.mPackedMips.mStartTileIndex =
			        static_cast<uint32_t>(Requirement.imageMipTailOffset / Memory.alignment);
			    uint32_t StartTile = 0;
			    for (uint32_t ArrayLayer = 0; ArrayLayer < Texture->mDesc.mArraySize; ++ArrayLayer)
			    {
				    for (uint32_t Mip = 0; Mip < Texture->mDesc.mMipLevels; ++Mip)
				    {
					    const uint32_t Width = GetArdaRHITextureMipExtent(Texture->mDesc.mWidth, Mip);
					    const uint32_t Height = GetArdaRHITextureMipExtent(Texture->mDesc.mHeight, Mip);
					    const uint32_t Depth = GetArdaRHITextureMipExtent(Texture->mDesc.mDepth, Mip);
					    FArdaRHISubresourceTiling Entry;
					    Entry.mWidthInTiles =
					        (Width + Result.mTileShape.mWidthInTexels - 1) / Result.mTileShape.mWidthInTexels;
					    Entry.mHeightInTiles =
					        (Height + Result.mTileShape.mHeightInTexels - 1) / Result.mTileShape.mHeightInTexels;
					    Entry.mDepthInTiles =
					        (Depth + Result.mTileShape.mDepthInTexels - 1) / Result.mTileShape.mDepthInTexels;
					    Entry.mStartTileIndex =
					        Mip < Requirement.imageMipTailFirstLod ? StartTile : Result.mPackedMips.mStartTileIndex;
					    if (Mip < Requirement.imageMipTailFirstLod)
					    {
						    StartTile += Entry.mWidthInTiles * Entry.mHeightInTiles * Entry.mDepthInTiles;
					    }
					    Result.mSubresources.push_back(Entry);
				    }
			    }
			    return {eastl::move(Result), {}};
		    });
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::UpdateTextureTileMappings(const FArdaProviderObjectRef& Object,
	    const eastl::vector<FArdaProviderTextureTileMapping>& Mappings,
	    EArdaRHIQueueType QueueType)
	{
		auto* Texture = AsOrNull<FArdaVulkanTexture>(Object);
		const size_t QueueIndex = GetArdaRHIQueueIndex(QueueType);
		if (!Texture || !Texture->mImage || !Texture->mDesc.mbTiled ||
		    QueueIndex >= mContext->mQueueSparseBinding.size() || !mContext->mQueueSparseBinding[QueueIndex])
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "The Vulkan resource or requested queue does not support sparse image binding.");
		}
		try
		{
			std::lock_guard<std::mutex> StateLock(Texture->mSparse.mMutex);
			auto Updated = Texture->mSparse.mMappings;
			TArdaSparseMappingSet<bool> SubmittedRanges;
			const auto Sparse = mContext->mDevice.getImageSparseMemoryRequirements(Texture->mImage);
			const auto Aspect = ImageAspect(Texture->mDesc.mFormat);
			const auto Requirement = eastl::find_if(Sparse.begin(),
			    Sparse.end(),
			    [Aspect](const auto& Entry)
			    {
				    return (Entry.formatProperties.aspectMask & Aspect) == Aspect;
			    });
			if (Requirement == Sparse.end())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "The Vulkan image has no matching sparse residency requirements.");
			}
			const auto Memory = mContext->mDevice.getImageMemoryRequirements(Texture->mImage);
			const auto Granularity = Requirement->formatProperties.imageGranularity;
			eastl::vector<vk::SparseImageMemoryBind> Binds;
			eastl::vector<vk::SparseMemoryBind> OpaqueBinds;
			for (const auto& Mapping : Mappings)
			{
				auto* Heap = AsOrNull<FArdaVulkanHeap>(Mapping.mHeap);
				if (Mapping.mHeap && (!Heap || !Heap->mMemory || !(Memory.memoryTypeBits & (1u << Heap->mMemoryType))))
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
					    "A Vulkan sparse-image heap is invalid or incompatible.");
				}
				if (Mapping.mCoordinates.size() != Mapping.mRegions.size() ||
				    Mapping.mCoordinates.size() != Mapping.mByteOffsets.size())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Sparse image arrays differ in size.");
				}
				for (size_t Index = 0; Index < Mapping.mCoordinates.size(); ++Index)
				{
					const auto& Coordinate = Mapping.mCoordinates[Index];
					const auto& Region = Mapping.mRegions[Index];
					const uint64_t Offset = Mapping.mByteOffsets[Index];
					if (Coordinate.mMipLevel >= Texture->mDesc.mMipLevels ||
					    Coordinate.mArrayLevel >= Texture->mDesc.mArraySize || Offset % Memory.alignment)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "Sparse image subresource or heap offset is invalid.");
					}
					const bool bBox = Region.mWidth && Region.mHeight && Region.mDepth;
					if (bBox && uint64_t{Region.mWidth} * Region.mHeight > UINT64_MAX / Region.mDepth)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "Sparse image region tile count overflows.");
					}
					const uint64_t Count =
					    bBox ? uint64_t{Region.mWidth} * Region.mHeight * Region.mDepth : Region.mTileCount;
					if (!Count || (bBox && Region.mTileCount && Count != Region.mTileCount) ||
					    (!bBox && (Region.mWidth || Region.mHeight || Region.mDepth)) ||
					    (Heap &&
					        (Offset > Heap->mDesc.mCapacity ||
					            Count > (Heap->mDesc.mCapacity - Offset) / Memory.alignment)))
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "Sparse image region or heap capacity is invalid.");
					}
					if (Coordinate.mMipLevel >= Requirement->imageMipTailFirstLod)
					{
						const uint64_t TailTiles = Requirement->imageMipTailSize / Memory.alignment;
						if (Coordinate.mY || Coordinate.mZ || Coordinate.mX > TailTiles ||
						    Count > TailTiles - Coordinate.mX)
						{
							return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
							    "Sparse mip-tail range is invalid.");
						}
						const bool bSingleTail =
						    bool(Requirement->formatProperties.flags & vk::SparseImageFormatFlagBits::eSingleMiptail);
						const uint64_t Begin = Requirement->imageMipTailOffset +
						    (bSingleTail ? 0 : uint64_t{Coordinate.mArrayLevel} * Requirement->imageMipTailStride) +
						    uint64_t{Coordinate.mX} * Memory.alignment;
						const uint64_t Size = Count * Memory.alignment;
						if (!AddSparseBindingRange(SubmittedRanges, 0, Begin, Size))
						{
							return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
							    "Vulkan sparse image mappings in one batch must not overlap.");
						}
						OpaqueBinds.push_back(
						    vk::SparseMemoryBind(Begin, Size, Heap ? Heap->mMemory : vk::DeviceMemory{}, Offset));
						(void)Updated.Replace(0, Begin, Size, Mapping.mHeap, Offset);
						continue;
					}
					if (Texture->mSparse.mbOpaquePrefix)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
						    "Unbind the Vulkan opaque image prefix before mapping spatial tiles.");
					}
					const uint32_t Width = GetArdaRHITextureMipExtent(Texture->mDesc.mWidth, Coordinate.mMipLevel);
					const uint32_t Height = GetArdaRHITextureMipExtent(Texture->mDesc.mHeight, Coordinate.mMipLevel);
					const uint32_t Depth = GetArdaRHITextureMipExtent(Texture->mDesc.mDepth, Coordinate.mMipLevel);
					const uint64_t WidthTiles = (uint64_t{Width} + Granularity.width - 1) / Granularity.width;
					const uint64_t HeightTiles = (uint64_t{Height} + Granularity.height - 1) / Granularity.height;
					const uint64_t DepthTiles = (uint64_t{Depth} + Granularity.depth - 1) / Granularity.depth;
					const uint64_t Begin =
					    (uint64_t{Coordinate.mZ} * HeightTiles + Coordinate.mY) * WidthTiles + Coordinate.mX;
					if (Coordinate.mX >= WidthTiles || Coordinate.mY >= HeightTiles || Coordinate.mZ >= DepthTiles ||
					    (bBox &&
					        (Region.mWidth > WidthTiles - Coordinate.mX ||
					            Region.mHeight > HeightTiles - Coordinate.mY ||
					            Region.mDepth > DepthTiles - Coordinate.mZ)) ||
					    (!bBox && Count > WidthTiles * HeightTiles * DepthTiles - Begin))
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "Sparse image tile range exceeds its subresource.");
					}
					const uint64_t Domain =
					    1 + uint64_t{Coordinate.mArrayLevel} * Texture->mDesc.mMipLevels + Coordinate.mMipLevel;
					for (uint64_t Tile = 0; Tile < Count;)
					{
						const uint64_t Linear = bBox
						    ? Begin + (Tile / Region.mWidth / Region.mHeight) * WidthTiles * HeightTiles +
						        (Tile / Region.mWidth % Region.mHeight) * WidthTiles
						    : Begin + Tile;
						const uint64_t X = Linear % WidthTiles;
						const uint64_t Y = Linear / WidthTiles % HeightTiles;
						const uint64_t Z = Linear / WidthTiles / HeightTiles;
						const uint64_t RowCount = bBox ? Region.mWidth : eastl::min(Count - Tile, WidthTiles - X);
						if (!AddSparseBindingRange(SubmittedRanges, Domain, Linear, RowCount))
						{
							return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
							    "Vulkan sparse image mappings in one batch must not overlap.");
						}
						vk::SparseImageMemoryBind Bind;
						Bind.subresource = vk::ImageSubresource(Aspect, Coordinate.mMipLevel, Coordinate.mArrayLevel);
						Bind.offset = vk::Offset3D(static_cast<int32_t>(X * Granularity.width),
						    static_cast<int32_t>(Y * Granularity.height),
						    static_cast<int32_t>(Z * Granularity.depth));
						Bind.extent =
						    vk::Extent3D(static_cast<uint32_t>(eastl::min(uint64_t{Width} - X * Granularity.width,
						                     RowCount * Granularity.width)),
						        eastl::min(Height - static_cast<uint32_t>(Y * Granularity.height), Granularity.height),
						        eastl::min(Depth - static_cast<uint32_t>(Z * Granularity.depth), Granularity.depth));
						Bind.memory = Heap ? Heap->mMemory : vk::DeviceMemory{};
						Bind.memoryOffset = Heap ? Offset + Tile * Memory.alignment : 0;
						Binds.push_back(Bind);
						(void)
						    Updated.Replace(Domain, Linear, RowCount, Mapping.mHeap, Offset / Memory.alignment + Tile);
						Tile += RowCount;
					}
				}
			}
			vk::SparseImageMemoryBindInfo ImageInfo(Texture->mImage, static_cast<uint32_t>(Binds.size()), Binds.data());
			vk::SparseImageOpaqueMemoryBindInfo OpaqueInfo(Texture->mImage,
			    static_cast<uint32_t>(OpaqueBinds.size()),
			    OpaqueBinds.data());
			vk::BindSparseInfo Info;
			Info.imageBindCount = Binds.empty() ? 0u : 1u;
			Info.pImageBinds = Binds.empty() ? nullptr : &ImageInfo;
			Info.imageOpaqueBindCount = OpaqueBinds.empty() ? 0u : 1u;
			Info.pImageOpaqueBinds = OpaqueBinds.empty() ? nullptr : &OpaqueInfo;
			return Binds.empty() && OpaqueBinds.empty() ? FArdaRHIStatus{}
			                                            : SubmitSparseBinding(Object,
			                                                  Texture->mSparse,
			                                                  eastl::move(Updated),
			                                                  Info,
			                                                  QueueType,
			                                                  Texture->mSparse.mbOpaquePrefix);
		}
		catch (const vk::SystemError& Error)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what());
		}
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::UpdateBufferTileMappings(const FArdaProviderObjectRef& Object,
	    const eastl::vector<FArdaProviderBufferTileMapping>& Mappings,
	    EArdaRHIQueueType QueueType)
	{
		auto* Buffer = AsOrNull<FArdaVulkanBuffer>(Object);
		const size_t SparseQueueIndex = GetArdaRHIQueueIndex(QueueType);
		if (!Buffer || !Buffer->mBuffer || !Buffer->mDesc.mbTiled ||
		    SparseQueueIndex >= mContext->mQueueSparseBinding.size() ||
		    !mContext->mQueueSparseBinding[SparseQueueIndex])
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "The Vulkan resource or requested queue does not support sparse buffer binding.");
		}
		try
		{
			std::lock_guard<std::mutex> StateLock(Buffer->mSparse.mMutex);
			auto UpdatedMappings = Buffer->mSparse.mMappings;
			TArdaSparseMappingSet<bool> SubmittedRanges;
			const auto Memory = mContext->mDevice.getBufferMemoryRequirements(Buffer->mBuffer);
			eastl::vector<vk::SparseMemoryBind> Binds;
			Binds.reserve(Mappings.size());
			for (const auto& Mapping : Mappings)
			{
				auto* Heap = AsOrNull<FArdaVulkanHeap>(Mapping.mHeap);
				if (Mapping.mbCommit &&
				    (!Heap || !Heap->mMemory || !(Memory.memoryTypeBits & (1u << Heap->mMemoryType))))
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
					    "A Vulkan sparse-buffer heap is invalid or incompatible.");
				}
				if (!Mapping.mByteSize || Mapping.mBufferOffset % Memory.alignment ||
				    Mapping.mByteSize % Memory.alignment || Mapping.mHeapOffset % Memory.alignment ||
				    Mapping.mBufferOffset > Memory.size || Mapping.mByteSize > Memory.size - Mapping.mBufferOffset ||
				    (Mapping.mbCommit &&
				        (Mapping.mHeapOffset > Heap->mDesc.mCapacity ||
				            Mapping.mByteSize > Heap->mDesc.mCapacity - Mapping.mHeapOffset)))
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Vulkan sparse-buffer mappings violate native alignment or bounds.");
				}
				if (!AddSparseBindingRange(SubmittedRanges, 0, Mapping.mBufferOffset, Mapping.mByteSize))
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Vulkan sparse buffer mappings in one batch must not overlap.");
				}
				vk::SparseMemoryBind Bind;
				Bind.resourceOffset = Mapping.mBufferOffset;
				Bind.size = Mapping.mByteSize;
				Bind.memory = Mapping.mbCommit ? Heap->mMemory : vk::DeviceMemory{};
				Bind.memoryOffset = Mapping.mHeapOffset;
				Binds.push_back(Bind);
				if (!UpdatedMappings.Replace(0,
				        Mapping.mBufferOffset,
				        Mapping.mByteSize,
				        Mapping.mbCommit ? Mapping.mHeap : FArdaProviderObjectRef{},
				        Mapping.mHeapOffset))
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Vulkan sparse buffer range overflows.");
				}
			}
			vk::SparseBufferMemoryBindInfo BufferInfo;
			BufferInfo.buffer = Buffer->mBuffer;
			BufferInfo.bindCount = static_cast<uint32_t>(Binds.size());
			BufferInfo.pBinds = Binds.data();
			vk::BindSparseInfo Info;
			Info.bufferBindCount = Binds.empty() ? 0u : 1u;
			Info.pBufferBinds = Binds.empty() ? nullptr : &BufferInfo;
			return Binds.empty()
			    ? FArdaRHIStatus{}
			    : SubmitSparseBinding(Object, Buffer->mSparse, eastl::move(UpdatedMappings), Info, QueueType);
		}
		catch (const vk::SystemError& Error)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what());
		}
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::SubmitSparseBinding(const FArdaProviderObjectRef& Resource,
	    FArdaVulkanSparseState& State,
	    TArdaSparseMappingSet<FArdaProviderObjectRef> Mappings,
	    const vk::BindSparseInfo& Info,
	    EArdaRHIQueueType Queue,
	    bool bOpaquePrefix)
	{
		auto Pending = eastl::make_shared<FArdaPendingSparseBinding>();
		Pending->mFence = mContext->mDevice.createFenceUnique({});
		Pending->mResource = Resource;
		Pending->mAcceptedMappings = Mappings;
		std::lock_guard<std::mutex> RetirementLock(mSparseBindingMutex);
		// Reserve retirement ownership before submission; no allocation is needed after acceptance.
		mPendingSparseBindings.push_back(Pending);
		try
		{
			std::lock_guard<std::mutex> QueueLock(mContext->mQueueMutex);
			mContext->GetQueue(Queue).bindSparse(Info, *Pending->mFence);
		}
		catch (...)
		{
			mPendingSparseBindings.pop_back();
			throw;
		}
		Pending->mPreviousMappings = eastl::move(State.mMappings);
		State.mMappings = eastl::move(Mappings);
		State.mbOpaquePrefix = bOpaquePrefix;
		const auto Fence = *Pending->mFence;
		const auto Result = mContext->mDevice.waitForFences(1, &Fence, true, UINT64_MAX);
		if (Result == vk::Result::eSuccess || Result == vk::Result::eErrorDeviceLost)
		{
			mPendingSparseBindings.pop_back();
		}
		return Result == vk::Result::eSuccess
		    ? FArdaRHIStatus{}
		    : VulkanFailure("Vulkan sparse binding completion wait failed; accepted mappings retain ownership.",
		          Result);
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::CommitReservedResource(const FArdaProviderObjectRef& Object,
	    bool bTexture,
	    uint64_t RequestedBytes,
	    EArdaRHIQueueType QueueType)
	{
		const size_t QueueIndex = GetArdaRHIQueueIndex(QueueType);
		if (QueueIndex >= mContext->mQueueSparseBinding.size() || !mContext->mQueueSparseBinding[QueueIndex])
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "The requested Vulkan queue cannot bind sparse memory.");
		}
		try
		{
			vk::MemoryRequirements Requirements;
			FArdaVulkanSparseState* State = nullptr;
			vk::Image Image;
			vk::Buffer BufferHandle;
			if (bTexture)
			{
				auto* Texture = As<FArdaVulkanTexture>(Object);
				if (!Texture->mDesc.mbTiled)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
					    "Vulkan reserved commit requires a sparse image.");
				}
				Image = Texture->mImage;
				Requirements = mContext->mDevice.getImageMemoryRequirements(Image);
				State = &Texture->mSparse;
			}
			else
			{
				auto* Buffer = As<FArdaVulkanBuffer>(Object);
				if (!Buffer->mDesc.mbTiled)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
					    "Vulkan reserved commit requires a sparse buffer.");
				}
				BufferHandle = Buffer->mBuffer;
				Requirements = mContext->mDevice.getBufferMemoryRequirements(BufferHandle);
				State = &Buffer->mSparse;
			}
			std::lock_guard<std::mutex> StateLock(State->mMutex);
			uint64_t Bytes = 0;
			if (!CalculateArdaSparsePrefixSize(RequestedBytes, Requirements.size, Requirements.alignment, Bytes))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
				    "Vulkan reported invalid sparse allocation granularity.");
			}
			if (bTexture && Bytes &&
			    eastl::any_of(State->mMappings.GetRanges().begin(),
			        State->mMappings.GetRanges().end(),
			        [](const auto& Range)
			        {
				        return Range.mDomain != 0;
			        }))
			{
				// Vulkan does not expose an opaque byte-offset-to-texel mapping to preserve these tiles.
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "Unmap Vulkan spatial image tiles before committing an opaque byte prefix.");
			}
			auto Mappings = State->mMappings;
			eastl::vector<vk::SparseMemoryBind> Binds;
			const auto AddCommit = [&](uint64_t Begin, uint64_t Size)
			{
				auto Heap = eastl::make_shared<FArdaVulkanHeap>();
				Heap->mContext = mContext;
				Heap->mDesc.mCapacity = Size;
				Heap->mMemoryType =
				    mContext->FindMemoryType(Requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
				if (Heap->mMemoryType == UINT32_MAX)
				{
					return false;
				}
				vk::MemoryAllocateFlagsInfo Flags;
				Flags.flags = mContext->mbBufferDeviceAddress ? vk::MemoryAllocateFlagBits::eDeviceAddress
				                                              : vk::MemoryAllocateFlags{};
				vk::MemoryAllocateInfo Allocate(Size, Heap->mMemoryType);
				Allocate.pNext = &Flags;
				Heap->mMemory = mContext->mDevice.allocateMemory(Allocate);
				Binds.push_back(vk::SparseMemoryBind(Begin, Size, Heap->mMemory, 0));
				return Mappings.Replace(0, Begin, Size, Heap);
			};
			uint64_t Cursor = 0;
			bool bHasTail = false;
			for (const auto& Range : State->mMappings.GetRanges())
			{
				if (Range.mDomain != 0)
				{
					bHasTail |= Bytes == 0;
					continue;
				}
				bHasTail |= Range.mEnd > Bytes;
				const uint64_t Begin = eastl::min(Bytes, Range.mBegin);
				if (Cursor < Begin && !AddCommit(Cursor, Begin - Cursor))
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
					    "No compatible Vulkan sparse allocation is available.");
				}
				Cursor = eastl::max(Cursor, eastl::min(Bytes, Range.mEnd));
			}
			if (Cursor < Bytes && !AddCommit(Cursor, Bytes - Cursor))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
				    "No compatible Vulkan sparse allocation is available.");
			}
			if (bHasTail)
			{
				Binds.push_back(vk::SparseMemoryBind(Bytes, Requirements.size - Bytes, {}, 0));
				(void)Mappings.Replace(0, Bytes, Requirements.size - Bytes, {});
				if (!Bytes)
				{
					Mappings = {};
				}
			}
			if (Binds.empty())
			{
				return {};
			}
			vk::SparseImageOpaqueMemoryBindInfo ImageInfo(Image, static_cast<uint32_t>(Binds.size()), Binds.data());
			vk::SparseBufferMemoryBindInfo BufferInfo(BufferHandle, static_cast<uint32_t>(Binds.size()), Binds.data());
			vk::BindSparseInfo Info;
			Info.imageOpaqueBindCount = bTexture ? 1u : 0u;
			Info.pImageOpaqueBinds = bTexture ? &ImageInfo : nullptr;
			Info.bufferBindCount = bTexture ? 0u : 1u;
			Info.pBufferBinds = bTexture ? nullptr : &BufferInfo;
			return SubmitSparseBinding(Object, *State, eastl::move(Mappings), Info, QueueType, bTexture && Bytes != 0);
		}
		catch (const vk::SystemError& Error)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what());
		}
	}

	TArdaRHIResult<FArdaRHIStreamingBudget> FArdaVulkanProviderDevice::QueryStreamingBudget(bool bLocalMemory) const
	{
		if (!mContext->mbMemoryBudget)
		{
			return Fail<FArdaRHIStreamingBudget>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "VK_EXT_memory_budget is unavailable."));
		}
		return VulkanTryResult<FArdaRHIStreamingBudget>(
		    [&]() -> TArdaRHIResult<FArdaRHIStreamingBudget>
		    {
			    vk::PhysicalDeviceMemoryBudgetPropertiesEXT BudgetProperties;
			    vk::PhysicalDeviceMemoryProperties2 Properties;
			    Properties.pNext = &BudgetProperties;
			    mContext->mPhysicalDevice.getMemoryProperties2(&Properties);
			    FArdaRHIStreamingBudget Result;
			    Result.mbLocalMemory = bLocalMemory;
			    for (uint32_t Index = 0; Index < Properties.memoryProperties.memoryHeapCount; ++Index)
			    {
				    const bool bDeviceLocal = static_cast<bool>(
				        Properties.memoryProperties.memoryHeaps[Index].flags & vk::MemoryHeapFlagBits::eDeviceLocal);
				    if (bDeviceLocal == bLocalMemory)
				    {
					    Result.mBudgetBytes += BudgetProperties.heapBudget[Index];
					    Result.mCurrentUsageBytes += BudgetProperties.heapUsage[Index];
				    }
			    }
			    Result.mAvailableForReservationBytes = Result.mBudgetBytes > Result.mCurrentUsageBytes
			        ? Result.mBudgetBytes - Result.mCurrentUsageBytes
			        : 0;
			    return {Result, {}};
		    });
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateStagingTexture(const FArdaRHIStagingTextureDesc& Desc)
	{
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    const FArdaRHIFormatInfo& Block = GetArdaRHIFormatInfo(Desc.mTexture.mFormat);
			    if (!Block.mBytesPerBlock || Desc.mTexture.mSampleCount != 1)
			    {
				    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "Vulkan staging textures require a supported single-sample format."));
			    }
			    auto Texture = eastl::make_shared<FArdaVulkanStagingTexture>();
			    Texture->mContext = mContext;
			    Texture->mDesc = Desc;
			    const uint32_t PlaneCount = GetArdaRHIFormatPlaneCount(Desc.mTexture.mFormat);
			    const size_t SubresourceCount =
			        static_cast<size_t>(Desc.mTexture.mMipLevels) * Desc.mTexture.mArraySize * PlaneCount;
			    Texture->mOffsets.resize(SubresourceCount);
			    Texture->mRowPitches.resize(SubresourceCount);
			    Texture->mByteSizes.resize(SubresourceCount);
			    vk::DeviceSize TotalBytes = 0;
			    for (uint32_t Plane = 0; Plane < PlaneCount; ++Plane)
			    {
				    for (uint32_t ArraySlice = 0; ArraySlice < Desc.mTexture.mArraySize; ++ArraySlice)
				    {
					    for (uint32_t MipLevel = 0; MipLevel < Desc.mTexture.mMipLevels; ++MipLevel)
					    {
						    const size_t Index = TextureSubresourceIndex(Desc.mTexture, MipLevel, ArraySlice, Plane);
						    const uint32_t Width = GetArdaRHITextureMipExtent(Desc.mTexture.mWidth, MipLevel);
						    const uint32_t Height = GetArdaRHITextureMipExtent(Desc.mTexture.mHeight, MipLevel);
						    const uint32_t Depth = GetArdaRHITextureMipExtent(Desc.mTexture.mDepth, MipLevel);
						    const size_t RowPitch =
						        static_cast<size_t>((Width + Block.mBlockWidth - 1) / Block.mBlockWidth) *
						        Block.mBytesPerBlock;
						    const vk::DeviceSize ByteSize = static_cast<vk::DeviceSize>(RowPitch) *
						        ((Height + Block.mBlockHeight - 1) / Block.mBlockHeight) * Depth;
						    TotalBytes =
						        AlignDeviceSize(TotalBytes, eastl::max<vk::DeviceSize>(4, Block.mBytesPerBlock));
						    Texture->mOffsets[Index] = TotalBytes;
						    Texture->mRowPitches[Index] = RowPitch;
						    Texture->mByteSizes[Index] = ByteSize;
						    TotalBytes += ByteSize;
					    }
				    }
			    }
			    if (auto Status = mContext->AllocateBufferMemory(TotalBytes,
			            vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst,
			            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
			            false,
			            Texture->mBuffer,
			            Texture->mMemory,
			            nullptr,
			            "No coherent host-visible Vulkan staging memory is available.");
			        !Status)
			    {
				    return Fail<FArdaProviderObjectRef>(eastl::move(Status));
			    }
			    return {Texture, {}};
		    });
	}

	TArdaRHIResult<FArdaRHIStagingTextureMapping> FArdaVulkanProviderDevice::MapStagingTexture(
	    const FArdaProviderObjectRef& Object,
	    const FArdaRHITextureSlice& Slice,
	    EArdaRHICpuAccess)
	{
		auto* Texture = As<FArdaVulkanStagingTexture>(Object);
		const FArdaRHITextureDesc& Desc = Texture->mDesc.mTexture;
		if (Slice.mMipLevel >= Desc.mMipLevels || Slice.mArraySlice >= Desc.mArraySize ||
		    Slice.mPlane >= GetArdaRHIFormatPlaneCount(Desc.mFormat) || Slice.mX || Slice.mY || Slice.mZ)
		{
			return Fail<FArdaRHIStagingTextureMapping>(
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Vulkan staging mapping slice is invalid."));
		}
		std::lock_guard<std::mutex> Lock(Texture->mMapMutex);
		if (Texture->mbMapped)
		{
			return Fail<FArdaRHIStagingTextureMapping>(
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Vulkan staging texture is already mapped."));
		}
		const size_t Index = TextureSubresourceIndex(Desc, Slice.mMipLevel, Slice.mArraySlice, Slice.mPlane);
		return VulkanTryResult<FArdaRHIStagingTextureMapping>(
		    [&]() -> TArdaRHIResult<FArdaRHIStagingTextureMapping>
		    {
			    void* Data =
			        mContext->mDevice.mapMemory(Texture->mMemory, Texture->mOffsets[Index], Texture->mByteSizes[Index]);
			    Texture->mbMapped = true;
			    const uint32_t Depth = GetArdaRHITextureMipExtent(Desc.mDepth, Slice.mMipLevel);
			    return {{Data, Texture->mRowPitches[Index], static_cast<size_t>(Texture->mByteSizes[Index] / Depth)},
			        {}};
		    });
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::UnmapStagingTexture(const FArdaProviderObjectRef& Object)
	{
		auto* Texture = As<FArdaVulkanStagingTexture>(Object);
		std::lock_guard<std::mutex> Lock(Texture->mMapMutex);
		if (!Texture->mbMapped)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Vulkan staging texture is not mapped.");
		}
		mContext->mDevice.unmapMemory(Texture->mMemory);
		Texture->mbMapped = false;
		return {};
	}

	TArdaRHIResult<void*> FArdaVulkanProviderDevice::MapBuffer(const FArdaProviderObjectRef& Object,
	    uint64_t Offset,
	    size_t Size)
	{
		auto* Buffer = As<FArdaVulkanBuffer>(Object);
		if (!Buffer->mMemory || Buffer->mDesc.mCpuAccess == EArdaRHICpuAccess::None ||
		    Offset > Buffer->mDesc.mByteSize || Size > Buffer->mDesc.mByteSize - Offset)
		{
			return Fail<void*>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Vulkan buffer mapping range is invalid or not host visible."));
		}
		return VulkanTryResult<void*>(
		    [&]() -> TArdaRHIResult<void*>
		    {
			    return {mContext->mDevice.mapMemory(Buffer->mMemory, Offset, Size), {}};
		    });
	}

	void FArdaVulkanProviderDevice::UnmapBuffer(const FArdaProviderObjectRef& Object) noexcept
	{
		auto* Buffer = As<FArdaVulkanBuffer>(Object);
		if (Buffer->mMemory)
		{
			(void)VulkanTry(
			    [&]() -> FArdaRHIStatus
			    {
				    mContext->mDevice.unmapMemory(Buffer->mMemory);
				    return {};
			    });
		}
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::ImportTexture(const FArdaRHINativeTextureImportDesc& Desc)
	{
		if (Desc.mNativeTypeName != "vulkan.image" || !Desc.mNativeObject)
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "The Vulkan texture import requires a VkImage."));
		}
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Texture = eastl::make_shared<FArdaVulkanTexture>();
			    Texture->mContext = mContext;
			    Texture->mDesc = Desc.mTexture;
			    Texture->mMemoryAllocationInfo = Desc.mMemoryAllocationInfo;
			    Texture->mImage = vk::Image(reinterpret_cast<VkImage>(Desc.mNativeObject));
			    Texture->mbOwned = Desc.mOwnership == EArdaRHINativeOwnership::Transferred;
			    const size_t SubresourceCount = TextureSubresourceCount(Desc.mTexture);
			    Texture->mLayouts.assign(SubresourceCount,
			        ToImageLayout(Desc.mInitialState,
			            ImageAspect(Desc.mTexture.mFormat) != vk::ImageAspectFlagBits::eColor));
			    const FArdaVulkanSyncState InitialSync = ToVulkanSyncState(Desc.mInitialState);
			    Texture->mAbstractStates.assign(SubresourceCount, Desc.mInitialState);
			    Texture->mStageMasks.assign(SubresourceCount, InitialSync.mStages);
			    Texture->mAccessMasks.assign(SubresourceCount, InitialSync.mAccess);
			    Texture->mQueueFamily = mContext->mQueueFamily;
			    Texture->CreateDefaultView();
			    return {Texture, {}};
		    });
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::ImportBuffer(const FArdaRHINativeBufferImportDesc& Desc)
	{
		if (Desc.mNativeTypeName != "vulkan.buffer" || !Desc.mNativeObject)
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "The Vulkan buffer import requires a VkBuffer."));
		}
		auto Buffer = eastl::make_shared<FArdaVulkanBuffer>();
		Buffer->mContext = mContext;
		Buffer->mDesc = Desc.mBuffer;
		Buffer->mMemoryAllocationInfo = Desc.mMemoryAllocationInfo;
		const FArdaVulkanSyncState InitialSync = ToVulkanSyncState(Desc.mInitialState);
		Buffer->mAbstractState = Desc.mInitialState;
		Buffer->mStageMask = InitialSync.mStages;
		Buffer->mAccessMask = InitialSync.mAccess;
		Buffer->mbStateKnown = true;
		Buffer->mQueueFamily = mContext->mQueueFamily;
		Buffer->mBuffer = vk::Buffer(reinterpret_cast<VkBuffer>(Desc.mNativeObject));
		Buffer->mbOwned = Desc.mOwnership == EArdaRHINativeOwnership::Transferred;
		return {Buffer, {}};
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateSampler(const FArdaRHISamplerDesc& Desc)
	{
		const auto Address = [](EArdaRHISamplerAddressMode Mode)
		{
			switch (Mode)
			{
			case EArdaRHISamplerAddressMode::Wrap:
				return vk::SamplerAddressMode::eRepeat;
			case EArdaRHISamplerAddressMode::Border:
				return vk::SamplerAddressMode::eClampToBorder;
			case EArdaRHISamplerAddressMode::Mirror:
				return vk::SamplerAddressMode::eMirroredRepeat;
			case EArdaRHISamplerAddressMode::MirrorOnce:
				return vk::SamplerAddressMode::eMirrorClampToEdge;
			default:
				return vk::SamplerAddressMode::eClampToEdge;
			}
		};
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Sampler = eastl::make_shared<FArdaVulkanSampler>();
			    Sampler->mContext = mContext;
			    vk::SamplerCreateInfo Info;
			    Info.magFilter = Desc.mbMagFilter ? vk::Filter::eLinear : vk::Filter::eNearest;
			    Info.minFilter = Desc.mbMinFilter ? vk::Filter::eLinear : vk::Filter::eNearest;
			    Info.mipmapMode = Desc.mbMipFilter ? vk::SamplerMipmapMode::eLinear : vk::SamplerMipmapMode::eNearest;
			    Info.addressModeU = Address(Desc.mAddressU);
			    Info.addressModeV = Address(Desc.mAddressV);
			    Info.addressModeW = Address(Desc.mAddressW);
			    Info.mipLodBias = Desc.mMipBias;
			    Info.anisotropyEnable = Desc.mMaxAnisotropy > 1.f;
			    Info.maxAnisotropy = eastl::max(1.f, Desc.mMaxAnisotropy);
			    Info.compareEnable = Desc.mReduction == EArdaRHISamplerReduction::Comparison;
			    Info.compareOp = vk::CompareOp::eLessOrEqual;
			    Info.minLod = 0.f;
			    Info.maxLod = VK_LOD_CLAMP_NONE;
			    Info.borderColor = vk::BorderColor::eFloatOpaqueWhite;
			    Sampler->mCreateInfo = Info;
			    Sampler->mSampler = mContext->mDevice.createSampler(Info);
			    return {Sampler, {}};
		    });
	}
}

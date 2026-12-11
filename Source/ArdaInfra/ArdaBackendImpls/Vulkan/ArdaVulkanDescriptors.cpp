#include "ArdaVulkanInternal.h"

namespace arda::vk_detail
{
	namespace
	{
		eastl::vector<vk::DescriptorSetLayoutBinding> BuildLayoutBindings(const FArdaRHIBindingLayoutDesc& Desc)
		{
			eastl::vector<vk::DescriptorSetLayoutBinding> Bindings;
			Bindings.reserve(Desc.mItems.size());
			for (const auto& Item : Desc.mItems)
			{
				if (Item.mType == EArdaRHIBindingType::PushConstants)
				{
					continue;
				}
				vk::DescriptorSetLayoutBinding Binding;
				Binding.binding = BindingOffset(Item.mType) + Item.mSlot;
				Binding.descriptorType = ToDescriptorType(Item.mType);
				Binding.descriptorCount = eastl::max(1u, Item.mArraySize);
				Binding.stageFlags = ToStages(Desc.mVisibility);
				Bindings.push_back(Binding);
			}
			return Bindings;
		}

		vk::ImageViewCreateInfo MakeDescriptorImageViewInfo(const FArdaVulkanTexture& Texture,
		    const FArdaRHIBindingItem& Item,
		    vk::ImageLayout& OutLayout) noexcept
		{
			const auto Range = Item.mView.mTextureRange.Resolve(Texture.mDesc);
			vk::ImageViewCreateInfo View;
			View.image = Texture.mImage;
			View.viewType =
			    ToViewType(Item.mView.mDimension == EArdaRHITextureDimension::Unknown ? Texture.mDesc.mDimension
			                                                                          : Item.mView.mDimension,
			        Range.mArraySliceCount);
			View.format =
			    ToVulkan(Item.mView.mFormat == EArdaRHIFormat::Unknown ? Texture.mDesc.mFormat : Item.mView.mFormat);
			View.subresourceRange = vk::ImageSubresourceRange(ImageAspect(Texture.mDesc.mFormat),
			    Range.mBaseMipLevel,
			    Range.mMipLevelCount,
			    Range.mBaseArraySlice,
			    Range.mArraySliceCount);
			OutLayout = Item.mType == EArdaRHIBindingType::TextureUAV ||
			        Item.mType == EArdaRHIBindingType::SamplerFeedbackTextureUAV
			    ? vk::ImageLayout::eGeneral
			    : (ImageAspect(Texture.mDesc.mFormat) == vk::ImageAspectFlagBits::eColor
			              ? vk::ImageLayout::eShaderReadOnlyOptimal
			              : vk::ImageLayout::eDepthStencilReadOnlyOptimal);
			return View;
		}
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateBindingLayout(const FArdaRHIBindingLayoutDesc& Desc)
	{
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Layout = eastl::make_shared<FArdaVulkanBindingLayout>();
			    Layout->mContext = mContext;
			    Layout->mDesc = Desc;
			    const auto Bindings = BuildLayoutBindings(Desc);
			    vk::DescriptorSetLayoutCreateInfo Info;
			    Info.bindingCount = static_cast<uint32_t>(Bindings.size());
			    Info.pBindings = Bindings.data();
			    Layout->mLayout = mContext->mDevice.createDescriptorSetLayout(Info);
			    return {Layout, {}};
		    });
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateBindlessLayout(
	    const FArdaRHIBindlessLayoutDesc& BindlessDesc,
	    const FArdaRHIBindingLayoutDesc& Desc)
	{
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Layout = eastl::make_shared<FArdaVulkanBindingLayout>();
			    Layout->mContext = mContext;
			    Layout->mDesc = Desc;
			    Layout->mBindlessDesc = BindlessDesc;
			    Layout->mbBindless = true;

			    if (BindlessDesc.mbDirectHeapIndexing)
			    {
				    if (!mContext->mbDescriptorHeap)
				    {
					    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					        "VK_EXT_descriptor_heap is unavailable."));
				    }
				    return {Layout, {}};
			    }

			    auto Bindings = BuildLayoutBindings(Desc);
			    std::sort(Bindings.begin(),
			        Bindings.end(),
			        [](const auto& Left, const auto& Right)
			        {
				        return Left.binding < Right.binding;
			        });

			    vk::DescriptorBindingFlags CommonFlags{};
			    if (mCapabilities.mDescriptors.mbPartiallyBound)
			    {
				    CommonFlags |= vk::DescriptorBindingFlagBits::ePartiallyBound;
			    }
			    if (BindlessDesc.mbUpdateAfterBind)
			    {
				    CommonFlags |= vk::DescriptorBindingFlagBits::eUpdateAfterBind;
				    if (mCapabilities.mDescriptors.mbUpdateUnusedWhilePending)
				    {
					    CommonFlags |= vk::DescriptorBindingFlagBits::eUpdateUnusedWhilePending;
				    }
			    }
			    eastl::vector<vk::DescriptorBindingFlags> BindingFlags(Bindings.size(), CommonFlags);
			    if (BindlessDesc.mbVariableDescriptorCount && !BindingFlags.empty())
			    {
				    BindingFlags.back() |= vk::DescriptorBindingFlagBits::eVariableDescriptorCount;
			    }

			    vk::DescriptorSetLayoutBindingFlagsCreateInfo FlagsInfo(static_cast<uint32_t>(BindingFlags.size()),
			        BindingFlags.data());
			    vk::DescriptorSetLayoutCreateInfo Info;
			    Info.pNext = BindlessDesc.mbDescriptorBuffer ? nullptr : &FlagsInfo;
			    if (BindlessDesc.mbDescriptorBuffer)
			    {
				    Info.flags = vk::DescriptorSetLayoutCreateFlagBits::eDescriptorBufferEXT;
			    }
			    else if (BindlessDesc.mbUpdateAfterBind)
			    {
				    Info.flags |= vk::DescriptorSetLayoutCreateFlagBits::eUpdateAfterBindPool;
			    }
			    Info.bindingCount = static_cast<uint32_t>(Bindings.size());
			    Info.pBindings = Bindings.data();
			    Layout->mLayout = mContext->mDevice.createDescriptorSetLayout(Info);
			    return {Layout, {}};
		    });
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateBindingSet(const FArdaRHIBindingSetDesc& Desc,
	    const FArdaProviderObjectRef& LayoutObject,
	    const eastl::vector<FArdaProviderBinding>& Bindings)
	{
		auto* Layout = As<FArdaVulkanBindingLayout>(LayoutObject);
		for (const auto& Binding : Bindings)
		{
			if (!IsBufferBindingType(Binding.mItem.mType))
			{
				continue;
			}
			const auto Alignment = ToDescriptorType(Binding.mItem.mType) == vk::DescriptorType::eUniformBuffer
			    ? mUniformBufferOffsetAlignment
			    : mStorageBufferOffsetAlignment;
			if (Binding.mItem.mView.mBufferRange.mByteOffset % Alignment != 0)
			{
				return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Vulkan buffer descriptor offset does not satisfy the device's buffer alignment limit."));
			}
		}
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Set = eastl::make_shared<FArdaVulkanBindingSet>();
			    Set->mContext = mContext;
			    Set->mLayoutObject = LayoutObject;
			    Set->mRetainedObjects.reserve(Bindings.size() + 1);
			    Set->mRetainedObjects.push_back(LayoutObject);
			    for (const auto& Binding : Bindings)
			    {
				    Set->mRetainedObjects.push_back(Binding.mObject);
			    }

			    if (Layout->mbBindless && Layout->mBindlessDesc.mbDirectHeapIndexing)
			    {
				    if (!mContext->mbDescriptorHeap)
				    {
					    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					        "VK_EXT_descriptor_heap is unavailable."));
				    }
				    const bool bSampler =
				        Layout->mBindlessDesc.mLayoutType == EArdaRHIBindlessLayoutType::MutableSampler;
				    const bool bHomogeneous = eastl::all_of(Layout->mDesc.mItems.begin(),
				        Layout->mDesc.mItems.end(),
				        [bSampler](const FArdaRHIBindingLayoutItem& Item)
				        {
					        return (Item.mType == EArdaRHIBindingType::Sampler) == bSampler;
				        });
				    if (!bHomogeneous)
				    {
					    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "A direct Vulkan descriptor table must be entirely sampler or entirely resource descriptors."));
				    }
				    const uint32_t DescriptorCount = Desc.mVariableDescriptorCount ? Desc.mVariableDescriptorCount
				                                                                   : Layout->mBindlessDesc.mMaxCapacity;
				    const uint32_t BindingCount = static_cast<uint32_t>(eastl::count_if(Layout->mDesc.mItems.begin(),
				        Layout->mDesc.mItems.end(),
				        [](const FArdaRHIBindingLayoutItem& Item)
				        {
					        return Item.mType != EArdaRHIBindingType::PushConstants;
				        }));
				    const uint32_t AllocationCount = DescriptorCount * BindingCount;
				    const uint32_t BaseIndex = mContext->AllocateDescriptorHeapRange(bSampler, AllocationCount);
				    if (BaseIndex == UINT32_MAX)
				    {
					    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
					        "The native Vulkan descriptor heap is full."));
				    }
				    Set->mbDescriptorHeap = true;
				    Set->mbSamplerHeap = bSampler;
				    Set->mDescriptorBaseIndex = BaseIndex;
				    Set->mDescriptorCount = AllocationCount;
				    auto& Heap = bSampler ? mContext->mSamplerDescriptorHeap : mContext->mResourceDescriptorHeap;
				    for (const auto& Binding : Bindings)
				    {
					    if (Binding.mItem.mArrayElement >= DescriptorCount)
					    {
						    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						        "A Vulkan descriptor-heap write exceeds its allocation."));
					    }
					    uint32_t BindingIndex = 0;
					    bool bFoundBinding = false;
					    for (const auto& Declared : Layout->mDesc.mItems)
					    {
						    if (Declared.mType == EArdaRHIBindingType::PushConstants)
						    {
							    continue;
						    }
						    if (Declared.mType == Binding.mItem.mType && Declared.mSlot == Binding.mItem.mSlot)
						    {
							    bFoundBinding = true;
							    break;
						    }
						    ++BindingIndex;
					    }
					    if (!bFoundBinding)
					    {
						    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						        "A Vulkan descriptor-heap write does not match its layout."));
					    }
					    const uint32_t DescriptorIndex =
					        BaseIndex + BindingIndex * DescriptorCount + Binding.mItem.mArrayElement;
					    vk::HostAddressRangeEXT Destination(static_cast<uint8_t*>(Heap.mMapped) +
					            static_cast<size_t>(DescriptorIndex) * Heap.mDescriptorSize,
					        Heap.mDescriptorSize);
					    vk::Result Result = vk::Result::eSuccess;
					    if (bSampler)
					    {
						    auto* Sampler = As<FArdaVulkanSampler>(Binding.mObject);
						    Result =
						        mContext->mDevice.writeSamplerDescriptorsEXT(1, &Sampler->mCreateInfo, &Destination);
					    }
					    else
					    {
						    vk::ResourceDescriptorInfoEXT Resource;
						    Resource.type = ToDescriptorType(Binding.mItem.mType);
						    vk::DeviceAddressRangeEXT AddressRange;
						    vk::ImageViewCreateInfo View;
						    vk::ImageDescriptorInfoEXT Image;
						    if (IsBufferBindingType(Binding.mItem.mType))
						    {
							    auto* Buffer = As<FArdaVulkanBuffer>(Binding.mObject);
							    const auto Range = Binding.mItem.mView.mBufferRange.Resolve(Buffer->mDesc);
							    AddressRange.address = mContext->GetBufferAddress(Buffer->mBuffer) + Range.mByteOffset;
							    AddressRange.size = Range.mByteSize;
							    Resource.data.pAddressRange = &AddressRange;
						    }
						    else if (IsTextureBindingType(Binding.mItem.mType))
						    {
							    auto* Texture = As<FArdaVulkanTexture>(Binding.mObject);
							    View = MakeDescriptorImageViewInfo(*Texture, Binding.mItem, Image.layout);
							    Image.pView = &View;
							    Resource.data.pImage = &Image;
						    }
						    else if (Binding.mItem.mType == EArdaRHIBindingType::RayTracingAccelStruct)
						    {
							    auto* AccelStruct = As<FArdaVulkanAccelStruct>(Binding.mObject);
							    AddressRange.address = mContext->mDevice.getAccelerationStructureAddressKHR(
							        vk::AccelerationStructureDeviceAddressInfoKHR(AccelStruct->mAccelStruct));
							    AddressRange.size = AccelStruct->mRequirements.mResultSize;
							    Resource.data.pAddressRange = &AddressRange;
						    }
						    else
						    {
							    return Fail<FArdaProviderObjectRef>(
							        FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
							            "A Vulkan resource heap write has the wrong resource type."));
						    }
						    Result = mContext->mDevice.writeResourceDescriptorsEXT(1, &Resource, &Destination);
					    }
					    if (Result != vk::Result::eSuccess)
					    {
						    return Fail<FArdaProviderObjectRef>(
						        VulkanFailure("Writing a Vulkan descriptor heap failed.", Result));
					    }
				    }
				    if (!Heap.mbHostCoherent && !Bindings.empty())
				    {
					    mContext->mDevice.flushMappedMemoryRanges(
					        vk::MappedMemoryRange(Heap.mMemory, 0, VK_WHOLE_SIZE));
				    }
				    return {Set, {}};
			    }

			    if (Layout->mBindlessDesc.mbDescriptorBuffer)
			    {
				    const auto Size = mContext->mDevice.getDescriptorSetLayoutSizeEXT(Layout->mLayout);
				    Set->mDescriptorUsage = Layout->mDesc.mItems.front().mType == EArdaRHIBindingType::Sampler
				        ? vk::BufferUsageFlagBits::eSamplerDescriptorBufferEXT
				        : vk::BufferUsageFlagBits::eResourceDescriptorBufferEXT;
				    if (auto Status = mContext->AllocateBufferMemory(Size,
				            Set->mDescriptorUsage | vk::BufferUsageFlagBits::eShaderDeviceAddress,
				            vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
				            true,
				            Set->mDescriptorBuffer,
				            Set->mDescriptorMemory);
				        !Status)
				    {
					    return Fail<FArdaProviderObjectRef>(eastl::move(Status));
				    }
				    Set->mDescriptorData = mContext->mDevice.mapMemory(Set->mDescriptorMemory, 0, Size);
				    std::memset(Set->mDescriptorData, 0, static_cast<size_t>(Size));
				    Set->mDescriptorAddress = mContext->GetBufferAddress(Set->mDescriptorBuffer);
			    }
			    else
			    {
				    vk::DescriptorSetAllocateInfo Allocate(mContext->mDescriptorPool, 1, &Layout->mLayout);
				    uint32_t VariableDescriptorCount = Desc.mVariableDescriptorCount;
				    vk::DescriptorSetVariableDescriptorCountAllocateInfo VariableCount(1, &VariableDescriptorCount);
				    if (Layout->mbBindless && Layout->mBindlessDesc.mbVariableDescriptorCount)
				    {
					    Allocate.pNext = &VariableCount;
				    }
				    std::lock_guard<std::mutex> Lock(mContext->mDescriptorMutex);
				    Set->mSet = mContext->mDevice.allocateDescriptorSets(Allocate).front();
				    mContext->mAllocatedDescriptorSets.fetch_add(1, std::memory_order_relaxed);
			    }

			    // Pre-reserve exact worst-case capacities so element addresses stay stable across pushes.
			    eastl::vector<vk::WriteDescriptorSet> Writes;
			    eastl::vector<vk::DescriptorImageInfo> Images;
			    eastl::vector<vk::DescriptorBufferInfo> Buffers;
			    eastl::vector<vk::AccelerationStructureKHR> AccelStructs;
			    eastl::vector<vk::WriteDescriptorSetAccelerationStructureKHR> AccelStructWrites;
			    Writes.reserve(Bindings.size());
			    Images.reserve(Bindings.size());
			    Buffers.reserve(Bindings.size());
			    AccelStructs.reserve(Bindings.size());
			    AccelStructWrites.reserve(Bindings.size());
			    for (const auto& Binding : Bindings)
			    {
				    vk::WriteDescriptorSet Write;
				    Write.dstSet = Set->mSet;
				    Write.dstBinding = BindingOffset(Binding.mItem.mType) + Binding.mItem.mSlot;
				    Write.dstArrayElement = Binding.mItem.mArrayElement;
				    Write.descriptorCount = 1;
				    Write.descriptorType = ToDescriptorType(Binding.mItem.mType);
				    if (Binding.mItem.mType == EArdaRHIBindingType::Sampler)
				    {
					    Images.push_back(vk::DescriptorImageInfo(As<FArdaVulkanSampler>(Binding.mObject)->mSampler));
					    Write.pImageInfo = &Images.back();
				    }
				    else if (IsTextureBindingType(Binding.mItem.mType))
				    {
					    auto* Texture = As<FArdaVulkanTexture>(Binding.mObject);
					    vk::ImageLayout ImageLayout;
					    const auto ViewInfo = MakeDescriptorImageViewInfo(*Texture, Binding.mItem, ImageLayout);
					    const vk::ImageView View = mContext->mDevice.createImageView(ViewInfo);
					    Set->mOwnedViews.push_back(View);
					    Images.push_back(vk::DescriptorImageInfo({}, View, ImageLayout));
					    Write.pImageInfo = &Images.back();
				    }
				    else if (IsBufferBindingType(Binding.mItem.mType))
				    {
					    auto* Buffer = As<FArdaVulkanBuffer>(Binding.mObject);
					    const auto Range = Binding.mItem.mView.mBufferRange.Resolve(Buffer->mDesc);
					    Buffers.push_back(
					        vk::DescriptorBufferInfo(Buffer->mBuffer, Range.mByteOffset, Range.mByteSize));
					    Write.pBufferInfo = &Buffers.back();
				    }
				    else if (Binding.mItem.mType == EArdaRHIBindingType::RayTracingAccelStruct)
				    {
					    AccelStructs.push_back(As<FArdaVulkanAccelStruct>(Binding.mObject)->mAccelStruct);
					    AccelStructWrites.emplace_back(1u, &AccelStructs.back());
					    Write.pNext = &AccelStructWrites.back();
				    }
				    else
				    {
					    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "A Vulkan binding has the wrong resource type."));
				    }
				    Writes.push_back(Write);
			    }

			    if (Set->mDescriptorBuffer)
			    {
				    const auto& Sizes = mContext->mDescriptorBufferProperties;
				    for (size_t Index = 0; Index < Writes.size(); ++Index)
				    {
					    const auto& Write = Writes[Index];
					    vk::DescriptorGetInfoEXT Info;
					    Info.type = Write.descriptorType;
					    vk::DescriptorAddressInfoEXT Address;
					    size_t Size = 0;
					    if (Write.pBufferInfo)
					    {
						    Address.address =
						        mContext->GetBufferAddress(Write.pBufferInfo->buffer) + Write.pBufferInfo->offset;
						    Address.range = Write.pBufferInfo->range;
					    }
					    switch (Info.type)
					    {
					    case vk::DescriptorType::eSampler:
						    Info.data.pSampler = &Write.pImageInfo->sampler;
						    Size = Sizes.samplerDescriptorSize;
						    break;
					    case vk::DescriptorType::eSampledImage:
						    Info.data.pSampledImage = Write.pImageInfo;
						    Size = Sizes.sampledImageDescriptorSize;
						    break;
					    case vk::DescriptorType::eStorageImage:
						    Info.data.pStorageImage = Write.pImageInfo;
						    Size = Sizes.storageImageDescriptorSize;
						    break;
					    case vk::DescriptorType::eUniformBuffer:
						    Info.data.pUniformBuffer = &Address;
						    Size = Sizes.uniformBufferDescriptorSize;
						    break;
					    case vk::DescriptorType::eStorageBuffer:
						    Info.data.pStorageBuffer = &Address;
						    Size = Sizes.storageBufferDescriptorSize;
						    break;
					    case vk::DescriptorType::eAccelerationStructureKHR:
					    {
						    auto* AS = As<FArdaVulkanAccelStruct>(Bindings[Index].mObject);
						    Info.data.accelerationStructure = mContext->mDevice.getAccelerationStructureAddressKHR(
						        vk::AccelerationStructureDeviceAddressInfoKHR(AS->mAccelStruct));
						    Size = Sizes.accelerationStructureDescriptorSize;
						    break;
					    }
					    default:
						    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
						        "Unsupported Vulkan descriptor-buffer descriptor type."));
					    }
					    const auto Offset = mContext->mDevice.getDescriptorSetLayoutBindingOffsetEXT(Layout->mLayout,
					                            Write.dstBinding) +
					        Write.dstArrayElement * Size;
					    mContext->mDevice.getDescriptorEXT(&Info,
					        Size,
					        static_cast<uint8_t*>(Set->mDescriptorData) + Offset);
				    }
			    }
			    else
			    {
				    mContext->mDevice.updateDescriptorSets(static_cast<uint32_t>(Writes.size()),
				        Writes.data(),
				        0,
				        nullptr);
			    }
			    return {Set, {}};
		    });
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateMergedBindingSet(vk::DescriptorSetLayout TargetLayout,
	    const eastl::vector<FArdaProviderObjectRef>& LogicalLayouts,
	    const eastl::vector<FArdaProviderObjectRef>& BindingSets)
	{
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Target = eastl::make_shared<FArdaVulkanBindingSet>();
			    Target->mContext = mContext;
			    vk::DescriptorSetAllocateInfo Allocate(mContext->mDescriptorPool, 1, &TargetLayout);
			    {
				    std::lock_guard<std::mutex> Lock(mContext->mDescriptorMutex);
				    Target->mSet = mContext->mDevice.allocateDescriptorSets(Allocate).front();
				    mContext->mAllocatedDescriptorSets.fetch_add(1, std::memory_order_relaxed);
			    }

			    eastl::vector<vk::CopyDescriptorSet> Copies;
			    eastl::vector<uint32_t> CopiedBindings;
			    for (const auto& LogicalObject : LogicalLayouts)
			    {
				    auto* Logical = As<FArdaVulkanBindingLayout>(LogicalObject);
				    FArdaVulkanBindingSet* Source = nullptr;
				    FArdaProviderObjectRef SourceObject;
				    for (const auto& Candidate : BindingSets)
				    {
					    auto* CandidateSet = AsOrNull<FArdaVulkanBindingSet>(Candidate);
					    if (CandidateSet && CandidateSet->mLayoutObject.get() == LogicalObject.get())
					    {
						    Source = CandidateSet;
						    SourceObject = Candidate;
						    break;
					    }
				    }
				    for (const auto& Item : Logical->mDesc.mItems)
				    {
					    if (Item.mType == EArdaRHIBindingType::PushConstants)
					    {
						    continue;
					    }
					    if (!Source)
					    {
						    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						        "The active Vulkan pipeline is missing a required binding set."));
					    }
					    const uint32_t Binding = BindingOffset(Item.mType) + Item.mSlot;
					    if (eastl::find(CopiedBindings.begin(), CopiedBindings.end(), Binding) != CopiedBindings.end())
					    {
						    continue;
					    }
					    CopiedBindings.push_back(Binding);
					    Copies.emplace_back(Source->mSet,
					        Binding,
					        0u,
					        Target->mSet,
					        Binding,
					        0u,
					        eastl::max(1u, Item.mArraySize));
				    }
				    if (SourceObject)
				    {
					    Target->mRetainedObjects.push_back(eastl::move(SourceObject));
				    }
			    }
			    mContext->mDevice.updateDescriptorSets(0, nullptr, static_cast<uint32_t>(Copies.size()), Copies.data());
			    return {Target, {}};
		    });
	}

	TArdaRHIResult<vk::PipelineLayout> FArdaVulkanProviderDevice::CreatePipelineLayout(
	    const eastl::vector<FArdaProviderObjectRef>& LayoutObjects,
	    FArdaVulkanPipeline& Pipeline)
	{
		Pipeline.mPushStages = {};
		Pipeline.mPushSize = 0;
		uint32_t MaximumSpace = 0;
		uint32_t DescriptorHeapPushOffset = 0;
		bool bHasClassicLayouts = false;
		for (const auto& Object : LayoutObjects)
		{
			auto* Layout = As<FArdaVulkanBindingLayout>(Object);
			Pipeline.mRetainedLayouts.push_back(Object);
			if (Layout->mbBindless && Layout->mBindlessDesc.mbDirectHeapIndexing)
			{
				Pipeline.mbDescriptorHeapPipeline = true;
				FArdaVulkanPipeline::FArdaDescriptorSetGroup Group;
				Group.mRegisterSpace = Layout->mDesc.mRegisterSpace;
				Group.mLogicalLayouts.push_back(Object);
				Group.mbDescriptorHeap = true;
				Group.mHeapPushOffset = DescriptorHeapPushOffset;
				Pipeline.mSetGroups.push_back(eastl::move(Group));
				uint32_t HeapBindingIndex = 0;
				const uint32_t ResourceStride = mContext->mResourceDescriptorHeap.mDescriptorSize;
				const uint32_t SamplerStride = mContext->mSamplerDescriptorHeap.mDescriptorSize;
				const uint32_t BindingCapacity = Layout->mBindlessDesc.mMaxCapacity;
				for (const auto& Item : Layout->mDesc.mItems)
				{
					if (Item.mType == EArdaRHIBindingType::PushConstants)
					{
						continue;
					}
					vk::DescriptorSetAndBindingMappingEXT Mapping;
					Mapping.descriptorSet = Layout->mDesc.mRegisterSpace;
					Mapping.firstBinding = BindingOffset(Item.mType) + Item.mSlot;
					Mapping.bindingCount = 1;
					Mapping.resourceMask = ToSpirvResourceMask(Item.mType);
					Mapping.source = vk::DescriptorMappingSourceEXT::eHeapWithPushIndex;
					auto& Push = Mapping.sourceData.pushIndex;
					Push.heapOffset = Item.mType == EArdaRHIBindingType::Sampler
					    ? 0u
					    : HeapBindingIndex * BindingCapacity * ResourceStride;
					Push.pushOffset = DescriptorHeapPushOffset;
					Push.heapIndexStride = ResourceStride;
					Push.heapArrayStride = ResourceStride;
					Push.useCombinedImageSamplerIndex = false;
					Push.samplerHeapOffset = Item.mType == EArdaRHIBindingType::Sampler
					    ? HeapBindingIndex * BindingCapacity * SamplerStride
					    : 0u;
					Push.samplerPushOffset = DescriptorHeapPushOffset;
					Push.samplerHeapIndexStride = SamplerStride;
					Push.samplerHeapArrayStride = SamplerStride;
					Pipeline.mDescriptorHeapMappings.push_back(Mapping);
					++HeapBindingIndex;
				}
				DescriptorHeapPushOffset += sizeof(uint32_t);
				if (DescriptorHeapPushOffset > mContext->mDescriptorHeapProperties.maxPushDataSize)
				{
					return Fail<vk::PipelineLayout>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Vulkan descriptor-table base indices exceed maxPushDataSize."));
				}
			}
			else
			{
				bHasClassicLayouts = true;
				MaximumSpace = eastl::max(MaximumSpace, Layout->mDesc.mRegisterSpace);
			}
			for (const auto& Item : Layout->mDesc.mItems)
			{
				if (Item.mType == EArdaRHIBindingType::PushConstants)
				{
					Pipeline.mPushSize = eastl::max(Pipeline.mPushSize, Item.mArraySize);
					Pipeline.mPushStages |= ToStages(Layout->mDesc.mVisibility);
				}
			}
		}
		if (bHasClassicLayouts &&
		    MaximumSpace >= mContext->mPhysicalDevice.getProperties().limits.maxBoundDescriptorSets)
		{
			return Fail<vk::PipelineLayout>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "A Vulkan binding layout register space exceeds maxBoundDescriptorSets."));
		}

		Pipeline.mbDescriptorBufferPipeline = eastl::any_of(LayoutObjects.begin(),
		    LayoutObjects.end(),
		    [](const auto& Object)
		    {
			    return static_cast<FArdaVulkanBindingLayout*>(Object.get())->mBindlessDesc.mbDescriptorBuffer;
		    });
		if (Pipeline.mbDescriptorBufferPipeline)
		{
			const auto& Limits = mContext->mDescriptorBufferProperties;
			uint32_t SamplerCount = 0;
			for (const auto& Object : LayoutObjects)
			{
				const auto* Layout = As<FArdaVulkanBindingLayout>(Object);
				if (!Layout->mBindlessDesc.mbDescriptorBuffer)
				{
					return Fail<vk::PipelineLayout>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Descriptor-buffer pipelines require descriptor-buffer layouts for every set."));
				}
				SamplerCount += Layout->mDesc.mItems.front().mType == EArdaRHIBindingType::Sampler;
			}
			if (LayoutObjects.size() > Limits.maxDescriptorBufferBindings ||
			    SamplerCount > Limits.maxSamplerDescriptorBufferBindings ||
			    LayoutObjects.size() - SamplerCount > Limits.maxResourceDescriptorBufferBindings)
			{
				return Fail<vk::PipelineLayout>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Descriptor-buffer layouts exceed the device's native binding limits."));
			}
		}

		eastl::vector<eastl::vector<FArdaProviderObjectRef>> Groups(bHasClassicLayouts ? MaximumSpace + 1u : 0u);
		for (const auto& Object : LayoutObjects)
		{
			auto* Layout = As<FArdaVulkanBindingLayout>(Object);
			if (!(Layout->mbBindless && Layout->mBindlessDesc.mbDirectHeapIndexing))
			{
				Groups[Layout->mDesc.mRegisterSpace].push_back(Object);
			}
		}

		return VulkanTryResult<vk::PipelineLayout>(
		    [&]() -> TArdaRHIResult<vk::PipelineLayout>
		    {
			    eastl::vector<vk::DescriptorSetLayout> SetLayouts;
			    SetLayouts.reserve(Groups.size());
			    for (uint32_t Space = 0; Space < Groups.size(); ++Space)
			    {
				    if (Pipeline.mbDescriptorBufferPipeline && Groups[Space].size() > 1)
				    {
					    return Fail<vk::PipelineLayout>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "Descriptor-buffer layouts require distinct register spaces."));
				    }
				    eastl::vector<vk::DescriptorSetLayoutBinding> MergedBindings;
				    for (const auto& Object : Groups[Space])
				    {
					    auto* Layout = As<FArdaVulkanBindingLayout>(Object);
					    for (const auto& Item : Layout->mDesc.mItems)
					    {
						    if (Item.mType == EArdaRHIBindingType::PushConstants)
						    {
							    continue;
						    }
						    const uint32_t BindingNumber = BindingOffset(Item.mType) + Item.mSlot;
						    auto Existing = eastl::find_if(MergedBindings.begin(),
						        MergedBindings.end(),
						        [BindingNumber](const auto& Value)
						        {
							        return Value.binding == BindingNumber;
						        });
						    if (Existing == MergedBindings.end())
						    {
							    MergedBindings.emplace_back(BindingNumber,
							        ToDescriptorType(Item.mType),
							        eastl::max(1u, Item.mArraySize),
							        ToStages(Layout->mDesc.mVisibility));
						    }
						    else if (Existing->descriptorType != ToDescriptorType(Item.mType) ||
						        Existing->descriptorCount != eastl::max(1u, Item.mArraySize))
						    {
							    return Fail<vk::PipelineLayout>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
							        "Vulkan layouts contain conflicting descriptors in the same register space and slot."));
						    }
						    else
						    {
							    Existing->stageFlags |= ToStages(Layout->mDesc.mVisibility);
						    }
					    }
				    }

				    vk::DescriptorSetLayout SetLayout;
				    if (Groups[Space].size() == 1)
				    {
					    SetLayout = As<FArdaVulkanBindingLayout>(Groups[Space][0])->mLayout;
				    }
				    else
				    {
					    vk::DescriptorSetLayoutCreateInfo SetInfo(Pipeline.mbDescriptorBufferPipeline
					            ? vk::DescriptorSetLayoutCreateFlagBits::eDescriptorBufferEXT
					            : vk::DescriptorSetLayoutCreateFlags{},
					        static_cast<uint32_t>(MergedBindings.size()),
					        MergedBindings.data());
					    SetLayout = mContext->mDevice.createDescriptorSetLayout(SetInfo);
					    Pipeline.mOwnedSetLayouts.push_back(SetLayout);
				    }
				    SetLayouts.push_back(SetLayout);
				    if (!Groups[Space].empty())
				    {
					    FArdaVulkanPipeline::FArdaDescriptorSetGroup Group;
					    Group.mRegisterSpace = Space;
					    Group.mLayout = SetLayout;
					    Group.mLogicalLayouts = Groups[Space];
					    Pipeline.mSetGroups.push_back(eastl::move(Group));
				    }
			    }

			    vk::PushConstantRange PushRange(Pipeline.mPushStages, 0, Pipeline.mPushSize);
			    vk::PipelineLayoutCreateInfo Info;
			    Info.setLayoutCount = static_cast<uint32_t>(SetLayouts.size());
			    Info.pSetLayouts = SetLayouts.data();
			    if (Pipeline.mPushSize)
			    {
				    Info.pushConstantRangeCount = 1;
				    Info.pPushConstantRanges = &PushRange;
			    }
			    return {mContext->mDevice.createPipelineLayout(Info), {}};
		    });
	}
}

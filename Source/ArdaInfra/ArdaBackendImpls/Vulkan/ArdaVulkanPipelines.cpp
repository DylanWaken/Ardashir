#include "ArdaVulkanInternal.h"

namespace arda::vk_detail
{
	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateShader(const FArdaRHIShaderDesc& Desc)
	{
		if ((Desc.mBytecodeSize & 3u) != 0)
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Vulkan shaders require aligned SPIR-V bytecode."));
		}
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Shader = eastl::make_shared<FArdaVulkanShader>();
			    Shader->mContext = mContext;
			    Shader->mStage = Desc.mStage;
			    Shader->mEntryPoint = Desc.mEntryPoint.empty() ? "main" : Desc.mEntryPoint;
			    vk::ShaderModuleCreateInfo Info({}, Desc.mBytecodeSize, static_cast<const uint32_t*>(Desc.mBytecode));
			    Shader->mModule = mContext->mDevice.createShaderModule(Info);
			    return {Shader, {}};
		    });
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateFramebuffer(
	    const FArdaProviderFramebufferCreateInfo& Info)
	{
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Result = eastl::make_shared<FArdaVulkanFramebuffer>();
			    const auto AddAttachment = [&](const FArdaProviderFramebufferTarget& Target,
			                                   bool bDepth,
			                                   FArdaVulkanFramebuffer::FArdaAttachment& Attachment) -> FArdaRHIStatus
			    {
				    auto* Texture = As<FArdaVulkanTexture>(Target.mTexture);
				    if (Texture->mDesc.mDimension == EArdaRHITextureDimension::Texture3D ||
				        Texture->mDesc.mDimension == EArdaRHITextureDimension::Texture1D ||
				        Texture->mDesc.mDimension == EArdaRHITextureDimension::Texture1DArray)
				    {
					    return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					        "Vulkan framebuffer attachments require two-dimensional image views.");
				    }
				    if (auto Status = ResolveArdaRHIFramebufferAttachment(Texture->mDesc,
				            Target.mTarget.mAttachment,
				            bDepth,
				            Attachment.mDesc);
				        !Status)
				    {
					    return Status;
				    }
				    const auto& Range = Attachment.mDesc.mSubresources;
				    const vk::Extent2D Extent(GetArdaRHITextureMipExtent(Texture->mDesc.mWidth, Range.mBaseMipLevel),
				        GetArdaRHITextureMipExtent(Texture->mDesc.mHeight, Range.mBaseMipLevel));
				    if (Result->mLayerCount &&
				        (Result->mExtent != Extent || Result->mLayerCount != Range.mArraySliceCount))
				    {
					    return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "Vulkan framebuffer attachment extents or layer counts differ.");
				    }
				    Result->mExtent = Extent;
				    Result->mLayerCount = Range.mArraySliceCount;
				    Attachment.mAspects = Range.mPlaneCount == 1
				        ? ImageAspect(Attachment.mDesc.mFormat, Range.mBasePlane)
				        : ImageAspect(Attachment.mDesc.mFormat);
				    vk::ImageViewCreateInfo View({},
				        Texture->mImage,
				        Range.mArraySliceCount == 1 ? vk::ImageViewType::e2D : vk::ImageViewType::e2DArray,
				        ToVulkan(Attachment.mDesc.mFormat),
				        {},
				        vk::ImageSubresourceRange(Attachment.mAspects,
				            Range.mBaseMipLevel,
				            1,
				            Range.mBaseArraySlice,
				            Range.mArraySliceCount));
				    Attachment.mTexture = Target.mTexture;
				    Attachment.mView = mContext->mDevice.createImageViewUnique(View);
				    return {};
			    };
			    Result->mColors.resize(Info.mColors.size());
			    for (size_t Index = 0; Index < Info.mColors.size(); ++Index)
			    {
				    if (auto Status = AddAttachment(Info.mColors[Index], false, Result->mColors[Index]); !Status)
				    {
					    return Fail<FArdaProviderObjectRef>(eastl::move(Status));
				    }
			    }
			    if (Info.mDepth.mTexture)
			    {
				    if (auto Status = AddAttachment(Info.mDepth, true, Result->mDepth); !Status)
				    {
					    return Fail<FArdaProviderObjectRef>(eastl::move(Status));
				    }
			    }
			    return {Result, {}};
		    });
	}

	template <typename PipelineInfo>
	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateRasterPipeline(const PipelineInfo& Info)
	{
		constexpr bool bMeshPipeline = std::is_same_v<PipelineInfo, FArdaProviderMeshletPipelineCreateInfo>;
		if constexpr (bMeshPipeline)
		{
			if (!mContext->mbMeshShader || (Info.mAmplificationShader && !mContext->mMeshShaderFeatures.taskShader))
			{
				return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "The requested Vulkan mesh or amplification stage is not enabled."));
			}
		}
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    constexpr bool bMesh = std::is_same_v<PipelineInfo, FArdaProviderMeshletPipelineCreateInfo>;
			    auto Pipeline = eastl::make_shared<FArdaVulkanPipeline>();
			    Pipeline->mContext = mContext;
			    auto Layout = CreatePipelineLayout(Info.mBindingLayouts, *Pipeline);
			    if (!Layout)
			    {
				    return Fail<FArdaProviderObjectRef>(eastl::move(Layout.mStatus));
			    }
			    Pipeline->mLayout = Layout.mValue;

			    eastl::vector<vk::PipelineShaderStageCreateInfo> Stages;
			    const auto AddStage = [&Stages](const FArdaProviderObjectRef& Object, vk::ShaderStageFlagBits Stage)
			    {
				    if (auto* Shader = AsOrNull<FArdaVulkanShader>(Object))
				    {
					    Stages.push_back(
					        vk::PipelineShaderStageCreateInfo({}, Stage, Shader->mModule, Shader->mEntryPoint.c_str()));
				    }
			    };
			    if constexpr (bMesh)
			    {
				    AddStage(Info.mAmplificationShader, vk::ShaderStageFlagBits::eTaskEXT);
				    AddStage(Info.mMeshShader, vk::ShaderStageFlagBits::eMeshEXT);
				    AddStage(Info.mPixelShader, vk::ShaderStageFlagBits::eFragment);
			    }
			    else
			    {
				    AddStage(Info.mVertexShader, vk::ShaderStageFlagBits::eVertex);
				    AddStage(Info.mHullShader, vk::ShaderStageFlagBits::eTessellationControl);
				    AddStage(Info.mDomainShader, vk::ShaderStageFlagBits::eTessellationEvaluation);
				    AddStage(Info.mGeometryShader, vk::ShaderStageFlagBits::eGeometry);
				    AddStage(Info.mPixelShader, vk::ShaderStageFlagBits::eFragment);
			    }

			    eastl::vector<vk::VertexInputBindingDescription> VertexBindings;
			    eastl::vector<vk::VertexInputAttributeDescription> VertexAttributes;
			    vk::PipelineVertexInputStateCreateInfo VertexInput;
			    vk::PipelineInputAssemblyStateCreateInfo InputAssembly;
			    vk::PipelineTessellationStateCreateInfo Tessellation;
			    if constexpr (!bMesh)
			    {
				    if (Info.mInputLayout)
				    {
					    uint32_t Location = 0;
					    for (const auto& Attribute : Info.mInputLayout->mAttributes)
					    {
						    bool bHasBinding = false;
						    for (const auto& Existing : VertexBindings)
						    {
							    if (Existing.binding == Attribute.mBufferIndex)
							    {
								    bHasBinding = true;
								    break;
							    }
						    }
						    if (!bHasBinding)
						    {
							    VertexBindings.push_back(vk::VertexInputBindingDescription(Attribute.mBufferIndex,
							        Attribute.mElementStride,
							        Attribute.mbInstanced ? vk::VertexInputRate::eInstance
							                              : vk::VertexInputRate::eVertex));
						    }
						    for (uint32_t Element = 0; Element < eastl::max(1u, Attribute.mArraySize); ++Element)
						    {
							    VertexAttributes.push_back(vk::VertexInputAttributeDescription(Location++,
							        Attribute.mBufferIndex,
							        ToVulkan(Attribute.mFormat),
							        Attribute.mOffset + Element * GetArdaRHIFormatElementSize(Attribute.mFormat)));
						    }
					    }
				    }
				    VertexInput.vertexBindingDescriptionCount = static_cast<uint32_t>(VertexBindings.size());
				    VertexInput.pVertexBindingDescriptions = VertexBindings.data();
				    VertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(VertexAttributes.size());
				    VertexInput.pVertexAttributeDescriptions = VertexAttributes.data();
				    InputAssembly.topology = ToTopology(Info.mDesc.mTopology);

				    Tessellation.patchControlPoints = eastl::max(1u, Info.mDesc.mPatchControlPoints);
			    }
			    vk::PipelineViewportStateCreateInfo Viewport;
			    Viewport.viewportCount = 1;
			    Viewport.scissorCount = 1;
			    vk::PipelineRasterizationStateCreateInfo Raster;
			    Raster.depthClampEnable = !Info.mDesc.mRasterState.mbDepthClip;
			    Raster.rasterizerDiscardEnable = false;
			    Raster.polygonMode = Info.mDesc.mRasterState.mFillMode == EArdaRHIFillMode::Wireframe
			        ? vk::PolygonMode::eLine
			        : vk::PolygonMode::eFill;
			    Raster.cullMode = Info.mDesc.mRasterState.mCullMode == EArdaRHICullMode::Back
			        ? vk::CullModeFlagBits::eBack
			        : (Info.mDesc.mRasterState.mCullMode == EArdaRHICullMode::Front ? vk::CullModeFlagBits::eFront
			                                                                        : vk::CullModeFlagBits::eNone);
			    Raster.frontFace = Info.mDesc.mRasterState.mbFrontCounterClockwise ? vk::FrontFace::eCounterClockwise
			                                                                       : vk::FrontFace::eClockwise;
			    Raster.lineWidth = 1.f;
			    vk::PipelineMultisampleStateCreateInfo Multisample;
			    Multisample.rasterizationSamples =
			        static_cast<vk::SampleCountFlagBits>(eastl::max(1u, Info.mDesc.mSampleCount));
			    Multisample.alphaToCoverageEnable = Info.mDesc.mBlendState.mbAlphaToCoverage;
			    vk::PipelineDepthStencilStateCreateInfo Depth;
			    Depth.depthTestEnable = Info.mDesc.mDepthStencilState.mbDepthTest;
			    Depth.depthWriteEnable = Info.mDesc.mDepthStencilState.mbDepthWrite;
			    Depth.depthCompareOp = ToCompare(Info.mDesc.mDepthStencilState.mDepthFunc);

			    eastl::vector<vk::PipelineColorBlendAttachmentState> BlendAttachments;
			    for (size_t Index = 0; Index < Info.mDesc.mColorFormats.size(); ++Index)
			    {
				    const auto& Source = Info.mDesc.mBlendState.mTargets[Index];
				    vk::PipelineColorBlendAttachmentState Target;
				    Target.blendEnable = Source.mbEnable;
				    Target.srcColorBlendFactor = ToBlend(Source.mSourceColor);
				    Target.dstColorBlendFactor = ToBlend(Source.mDestinationColor);
				    Target.colorBlendOp = vk::BlendOp::eAdd;
				    Target.srcAlphaBlendFactor = ToBlend(Source.mSourceAlpha);
				    Target.dstAlphaBlendFactor = ToBlend(Source.mDestinationAlpha);
				    Target.alphaBlendOp = vk::BlendOp::eAdd;
				    Target.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
				        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
				    BlendAttachments.push_back(Target);
			    }
			    vk::PipelineColorBlendStateCreateInfo Blend;
			    Blend.attachmentCount = static_cast<uint32_t>(BlendAttachments.size());
			    Blend.pAttachments = BlendAttachments.data();
			    const eastl::array<vk::DynamicState, 2> DynamicStates = {vk::DynamicState::eViewport,
			        vk::DynamicState::eScissor};
			    vk::PipelineDynamicStateCreateInfo Dynamic;
			    Dynamic.dynamicStateCount = static_cast<uint32_t>(DynamicStates.size());
			    Dynamic.pDynamicStates = DynamicStates.data();

			    eastl::vector<vk::Format> ColorFormats;
			    for (const auto Format : Info.mDesc.mColorFormats)
			    {
				    ColorFormats.push_back(ToVulkan(Format));
			    }
			    vk::PipelineRenderingCreateInfo Rendering;
			    Rendering.colorAttachmentCount = static_cast<uint32_t>(ColorFormats.size());
			    Rendering.pColorAttachmentFormats = ColorFormats.data();
			    const auto DepthFormat = ToVulkan(Info.mDesc.mDepthFormat);
			    const auto Aspect = ImageAspect(Info.mDesc.mDepthFormat);
			    Rendering.depthAttachmentFormat =
			        (Aspect & vk::ImageAspectFlagBits::eDepth) ? DepthFormat : vk::Format::eUndefined;
			    Rendering.stencilAttachmentFormat =
			        (Aspect & vk::ImageAspectFlagBits::eStencil) ? DepthFormat : vk::Format::eUndefined;

			    vk::ShaderDescriptorSetAndBindingMappingInfoEXT MappingInfo;
			    ApplyDescriptorHeapShaderMappings(*Pipeline, Stages, MappingInfo);
			    vk::GraphicsPipelineCreateInfo Native;
			    Native.pNext = &Rendering;
			    vk::PipelineCreateFlags2CreateInfo HeapFlags;
			    ApplyDescriptorStoragePipelineFlags(*Pipeline, Native.pNext, HeapFlags);
			    Native.stageCount = static_cast<uint32_t>(Stages.size());
			    Native.pStages = Stages.data();
			    if constexpr (!bMesh)
			    {
				    Native.pVertexInputState = &VertexInput;
				    Native.pInputAssemblyState = &InputAssembly;
				    Native.pTessellationState =
				        Info.mDesc.mTopology == EArdaRHIPrimitiveTopology::PatchList ? &Tessellation : nullptr;
			    }
			    Native.pViewportState = &Viewport;
			    Native.pRasterizationState = &Raster;
			    Native.pMultisampleState = &Multisample;
			    Native.pDepthStencilState = &Depth;
			    Native.pColorBlendState = &Blend;
			    Native.pDynamicState = &Dynamic;
			    Native.layout = Pipeline->mbDescriptorHeapPipeline ? vk::PipelineLayout{} : Pipeline->mLayout;

			    // VkPipelineCache access is externally synchronized. Pipeline
			    // precaching may create different PSOs concurrently.
			    std::unique_lock<std::mutex> CacheLock(mPipelineCacheMutex, std::defer_lock);
			    if (mPipelineCache)
			    {
				    CacheLock.lock();
			    }
			    Pipeline->mPipeline = mContext->mDevice.createGraphicsPipeline(mPipelineCache, Native).value;
			    if (mPipelineCache)
			    {
				    mbPipelineCacheDirty = true;
			    }
			    return {Pipeline, {}};
		    });
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateGraphicsPipeline(
	    const FArdaProviderGraphicsPipelineCreateInfo& Info)
	{
		return CreateRasterPipeline(Info);
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateMeshletPipeline(
	    const FArdaProviderMeshletPipelineCreateInfo& Info)
	{
		return CreateRasterPipeline(Info);
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateComputePipeline(
	    const FArdaProviderComputePipelineCreateInfo& Info)
	{
		auto* Shader = As<FArdaVulkanShader>(Info.mComputeShader);
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Pipeline = eastl::make_shared<FArdaVulkanPipeline>();
			    Pipeline->mContext = mContext;
			    auto Layout = CreatePipelineLayout(Info.mBindingLayouts, *Pipeline);
			    if (!Layout)
			    {
				    return Fail<FArdaProviderObjectRef>(eastl::move(Layout.mStatus));
			    }
			    Pipeline->mLayout = Layout.mValue;
			    vk::ComputePipelineCreateInfo Native;
			    Native.stage = vk::PipelineShaderStageCreateInfo({},
			        vk::ShaderStageFlagBits::eCompute,
			        Shader->mModule,
			        Shader->mEntryPoint.c_str());
			    vk::ShaderDescriptorSetAndBindingMappingInfoEXT MappingInfo;
			    if (Pipeline->mbDescriptorHeapPipeline)
			    {
				    MappingInfo.mappingCount = static_cast<uint32_t>(Pipeline->mDescriptorHeapMappings.size());
				    MappingInfo.pMappings = Pipeline->mDescriptorHeapMappings.data();
				    Native.stage.pNext = &MappingInfo;
			    }
			    vk::PipelineCreateFlags2CreateInfo HeapFlags;
			    ApplyDescriptorStoragePipelineFlags(*Pipeline, Native.pNext, HeapFlags);
			    Native.layout = Pipeline->mbDescriptorHeapPipeline ? vk::PipelineLayout{} : Pipeline->mLayout;
			    std::unique_lock<std::mutex> CacheLock(mPipelineCacheMutex, std::defer_lock);
			    if (mPipelineCache)
			    {
				    CacheLock.lock();
			    }
			    Pipeline->mPipeline = mContext->mDevice.createComputePipeline(mPipelineCache, Native).value;
			    if (mPipelineCache)
			    {
				    mbPipelineCacheDirty = true;
			    }
			    return {Pipeline, {}};
		    });
	}

	void FArdaVulkanProviderDevice::FlushPipelineCache() noexcept
	{
		std::lock_guard<std::mutex> Lock(mPipelineCacheMutex);
		if (!mPipelineCache || !mContext || !mContext->mDevice)
		{
			return;
		}
		if (mbPipelineCacheDirty)
		{
			try
			{
				std::vector<uint8_t> Payload = mContext->mDevice.getPipelineCacheData(mPipelineCache);
				if (!WriteArdaPipelineCacheBlob(MakeArdaPipelineCachePath(mPipelineCacheDirectory, "native-vulkan"),
				        "native-vulkan",
				        Payload.data(),
				        Payload.size()))
				{
					LogArdaPipelineCacheMessage(mDiagnosticCallback,
					    EArdaDiagnosticSeverity::Warning,
					    "Failed to atomically save the Vulkan pipeline cache.");
				}
			}
			catch (const vk::SystemError&)
			{
				LogArdaPipelineCacheMessage(mDiagnosticCallback,
				    EArdaDiagnosticSeverity::Warning,
				    "Failed to query Vulkan pipeline cache data.");
			}
		}
		mContext->mDevice.destroyPipelineCache(mPipelineCache);
		mPipelineCache = nullptr;
		mbPipelineCacheDirty = false;
		mPipelineCacheDirectory.clear();
		mDiagnosticCallback = nullptr;
		mCapabilities.mbPipelineCachePersistence = false;
	}
}

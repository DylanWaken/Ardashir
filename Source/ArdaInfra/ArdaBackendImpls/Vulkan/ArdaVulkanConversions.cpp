#include "ArdaVulkanInternal.h"

namespace arda::vk_detail
{
	namespace
	{
		struct FArdaVulkanFormatEntry
		{
			EArdaRHIFormat mArda;
			vk::Format mVulkan;
			const char* mFeatureName;
		};

		constexpr FArdaVulkanFormatEntry kVulkanFormats[] = {
		    {EArdaRHIFormat::R8UInt, vk::Format::eR8Uint, "r8-uint"},
		    {EArdaRHIFormat::R8SInt, vk::Format::eR8Sint, "r8-sint"},
		    {EArdaRHIFormat::R8UNorm, vk::Format::eR8Unorm, "r8-unorm"},
		    {EArdaRHIFormat::R8SNorm, vk::Format::eR8Snorm, "r8-snorm"},
		    {EArdaRHIFormat::RG8UInt, vk::Format::eR8G8Uint, "rg8-uint"},
		    {EArdaRHIFormat::RG8SInt, vk::Format::eR8G8Sint, "rg8-sint"},
		    {EArdaRHIFormat::RG8UNorm, vk::Format::eR8G8Unorm, "rg8-unorm"},
		    {EArdaRHIFormat::RG8SNorm, vk::Format::eR8G8Snorm, "rg8-snorm"},
		    {EArdaRHIFormat::R16UInt, vk::Format::eR16Uint, "r16-uint"},
		    {EArdaRHIFormat::R16SInt, vk::Format::eR16Sint, "r16-sint"},
		    {EArdaRHIFormat::R16UNorm, vk::Format::eR16Unorm, "r16-unorm"},
		    {EArdaRHIFormat::R16SNorm, vk::Format::eR16Snorm, "r16-snorm"},
		    {EArdaRHIFormat::R16Float, vk::Format::eR16Sfloat, "r16-float"},
		    {EArdaRHIFormat::RGBA8UInt, vk::Format::eR8G8B8A8Uint, "rgba8-uint"},
		    {EArdaRHIFormat::RGBA8SInt, vk::Format::eR8G8B8A8Sint, "rgba8-sint"},
		    {EArdaRHIFormat::RGBA8UNorm, vk::Format::eR8G8B8A8Unorm, "rgba8-unorm"},
		    {EArdaRHIFormat::RGBA8SNorm, vk::Format::eR8G8B8A8Snorm, "rgba8-snorm"},
		    {EArdaRHIFormat::BGRA8UNorm, vk::Format::eB8G8R8A8Unorm, "bgra8-unorm"},
		    {EArdaRHIFormat::SRGBA8UNorm, vk::Format::eR8G8B8A8Srgb, "rgba8-unorm-srgb"},
		    {EArdaRHIFormat::SBGRA8UNorm, vk::Format::eB8G8R8A8Srgb, "bgra8-unorm-srgb"},
		    {EArdaRHIFormat::R10G10B10A2UNorm, vk::Format::eA2B10G10R10UnormPack32, "r10g10b10a2-unorm"},
		    {EArdaRHIFormat::R11G11B10Float, vk::Format::eB10G11R11UfloatPack32, "r11g11b10-float"},
		    {EArdaRHIFormat::RG16UInt, vk::Format::eR16G16Uint, "rg16-uint"},
		    {EArdaRHIFormat::RG16SInt, vk::Format::eR16G16Sint, "rg16-sint"},
		    {EArdaRHIFormat::RG16UNorm, vk::Format::eR16G16Unorm, "rg16-unorm"},
		    {EArdaRHIFormat::RG16SNorm, vk::Format::eR16G16Snorm, "rg16-snorm"},
		    {EArdaRHIFormat::RG16Float, vk::Format::eR16G16Sfloat, "rg16-float"},
		    {EArdaRHIFormat::R32UInt, vk::Format::eR32Uint, "r32-uint"},
		    {EArdaRHIFormat::R32SInt, vk::Format::eR32Sint, "r32-sint"},
		    {EArdaRHIFormat::R32Float, vk::Format::eR32Sfloat, "r32-float"},
		    {EArdaRHIFormat::RGBA16UInt, vk::Format::eR16G16B16A16Uint, "rgba16-uint"},
		    {EArdaRHIFormat::RGBA16SInt, vk::Format::eR16G16B16A16Sint, "rgba16-sint"},
		    {EArdaRHIFormat::RGBA16Float, vk::Format::eR16G16B16A16Sfloat, "rgba16-float"},
		    {EArdaRHIFormat::RGBA16UNorm, vk::Format::eR16G16B16A16Unorm, "rgba16-unorm"},
		    {EArdaRHIFormat::RGBA16SNorm, vk::Format::eR16G16B16A16Snorm, "rgba16-snorm"},
		    {EArdaRHIFormat::RG32UInt, vk::Format::eR32G32Uint, "rg32-uint"},
		    {EArdaRHIFormat::RG32SInt, vk::Format::eR32G32Sint, "rg32-sint"},
		    {EArdaRHIFormat::RG32Float, vk::Format::eR32G32Sfloat, "rg32-float"},
		    {EArdaRHIFormat::RGB32UInt, vk::Format::eR32G32B32Uint, "rgb32-uint"},
		    {EArdaRHIFormat::RGB32SInt, vk::Format::eR32G32B32Sint, "rgb32-sint"},
		    {EArdaRHIFormat::RGB32Float, vk::Format::eR32G32B32Sfloat, "rgb32-float"},
		    {EArdaRHIFormat::RGBA32UInt, vk::Format::eR32G32B32A32Uint, "rgba32-uint"},
		    {EArdaRHIFormat::RGBA32SInt, vk::Format::eR32G32B32A32Sint, "rgba32-sint"},
		    {EArdaRHIFormat::RGBA32Float, vk::Format::eR32G32B32A32Sfloat, "rgba32-float"},
		    {EArdaRHIFormat::D16, vk::Format::eD16Unorm, "d16-unorm"},
		    {EArdaRHIFormat::D24S8, vk::Format::eD24UnormS8Uint, "d24-unorm-s8-uint"},
		    {EArdaRHIFormat::D32, vk::Format::eD32Sfloat, "d32-float"},
		    {EArdaRHIFormat::D32S8, vk::Format::eD32SfloatS8Uint, "d32-float-s8-uint"},
		    {EArdaRHIFormat::BC1UNorm, vk::Format::eBc1RgbaUnormBlock, "bc1-unorm"},
		    {EArdaRHIFormat::BC1UNormSRGB, vk::Format::eBc1RgbaSrgbBlock, "bc1-unorm-srgb"},
		    {EArdaRHIFormat::BC2UNorm, vk::Format::eBc2UnormBlock, "bc2-unorm"},
		    {EArdaRHIFormat::BC2UNormSRGB, vk::Format::eBc2SrgbBlock, "bc2-unorm-srgb"},
		    {EArdaRHIFormat::BC3UNorm, vk::Format::eBc3UnormBlock, "bc3-unorm"},
		    {EArdaRHIFormat::BC3UNormSRGB, vk::Format::eBc3SrgbBlock, "bc3-unorm-srgb"},
		    {EArdaRHIFormat::BC4UNorm, vk::Format::eBc4UnormBlock, "bc4-unorm"},
		    {EArdaRHIFormat::BC4SNorm, vk::Format::eBc4SnormBlock, "bc4-snorm"},
		    {EArdaRHIFormat::BC5UNorm, vk::Format::eBc5UnormBlock, "bc5-unorm"},
		    {EArdaRHIFormat::BC5SNorm, vk::Format::eBc5SnormBlock, "bc5-snorm"},
		    {EArdaRHIFormat::BC6HUFloat, vk::Format::eBc6HUfloatBlock, "bc6h-uf16"},
		    {EArdaRHIFormat::BC6HSFloat, vk::Format::eBc6HSfloatBlock, "bc6h-sf16"},
		    {EArdaRHIFormat::BC7UNorm, vk::Format::eBc7UnormBlock, "bc7-unorm"},
		    {EArdaRHIFormat::BC7UNormSRGB, vk::Format::eBc7SrgbBlock, "bc7-unorm-srgb"},
		};

		template <typename ArdaFlag, typename NativeFlag, size_t N>
		NativeFlag MapFlagBits(ArdaFlag Flags, const std::pair<ArdaFlag, NativeFlag> (&Table)[N]) noexcept
		{
			NativeFlag Result{};
			for (const auto& Entry : Table)
			{
				if (HasAnyFlags(Flags, Entry.first))
				{
					Result |= Entry.second;
				}
			}
			return Result;
		}
	}

	FArdaVulkanFormatMapping GetVulkanFormatMapping(EArdaRHIFormat Format) noexcept
	{
		for (const auto& Entry : kVulkanFormats)
		{
			if (Entry.mArda == Format)
			{
				return {Entry.mVulkan, Entry.mFeatureName};
			}
		}
		return {};
	}

	vk::Format ToVulkan(EArdaRHIFormat Format) noexcept
	{
		return GetVulkanFormatMapping(Format).mFormat;
	}

	void PublishVulkanFormatFeatures(vk::PhysicalDevice Physical, FArdaBackendFeatureList& Features)
	{
		using FArdaVulkanFormatFlag = vk::FormatFeatureFlagBits;
		for (const auto& Entry : kVulkanFormats)
		{
			const auto Properties = Physical.getFormatProperties(Entry.mVulkan);
			const auto Texture = Properties.optimalTilingFeatures;
			const auto Buffer = Properties.bufferFeatures;
			const eastl::string Prefix = eastl::string("format.") + Entry.mFeatureName;
			Features.Add(Prefix + ".sampled-image", bool(Texture & FArdaVulkanFormatFlag::eSampledImage));
			Features.Add(Prefix + ".storage-image", bool(Texture & FArdaVulkanFormatFlag::eStorageImage));
			Features.Add(Prefix + ".color-attachment", bool(Texture & FArdaVulkanFormatFlag::eColorAttachment));
			Features.Add(Prefix + ".depth-stencil-attachment",
			    bool(Texture & FArdaVulkanFormatFlag::eDepthStencilAttachment));
			Features.Add(Prefix + ".vertex-buffer", bool(Buffer & FArdaVulkanFormatFlag::eVertexBuffer));
			Features.Add(Prefix + ".buffer",
			    bool(Buffer &
			        (FArdaVulkanFormatFlag::eUniformTexelBuffer | FArdaVulkanFormatFlag::eStorageTexelBuffer)));
			Features.Add(Prefix + ".linear-filter", bool(Texture & FArdaVulkanFormatFlag::eSampledImageFilterLinear));
			if (Texture || Buffer || Properties.linearTilingFeatures)
			{
				Features.Add(Prefix + ".plane-count", GetArdaRHIFormatPlaneCount(Entry.mArda));
			}
		}
	}

	FArdaRHIFormatSupport FArdaVulkanProviderDevice::QueryFormatSupport(EArdaRHIFormat Format) const noexcept
	{
		FArdaRHIFormatSupport Result;
		const VkFormat NativeFormat = static_cast<VkFormat>(ToVulkan(Format));
		if (NativeFormat == VK_FORMAT_UNDEFINED)
		{
			return Result;
		}
		VkFormatProperties Properties{};
		const auto& Dispatch = VULKAN_HPP_DEFAULT_DISPATCHER;
		Dispatch.vkGetPhysicalDeviceFormatProperties(mContext->mPhysicalDevice, NativeFormat, &Properties);
		const auto Texture = Properties.optimalTilingFeatures;
		const auto Buffer = Properties.bufferFeatures;
		if (!(Texture | Buffer))
		{
			return Result;
		}
		Result.mNativeFormat = static_cast<uint64_t>(NativeFormat);
		Result.mbShaderResource = (Texture & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) != 0;
		Result.mbFilterable = (Texture & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
		Result.mbStorage = (Texture & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
		Result.mbStorageLoad = Result.mbStorage;
		Result.mbStorageStore = Result.mbStorage;
		Result.mbColorAttachment = (Texture & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0;
		Result.mbDepthStencilAttachment = (Texture & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
		Result.mbBlendable = (Texture & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) != 0;
		Result.mbVertexBuffer = (Buffer & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) != 0;
		Result.mbBufferShaderResource = (Buffer & VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT) != 0;
		Result.mbBufferStorage = (Buffer & VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT) != 0;
		const auto QueryShape = [&](VkImageType Type, VkImageCreateFlags Flags)
		{
			bool bSupported = false;
			constexpr VkImageUsageFlags Usages[] = {VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
			    VK_IMAGE_USAGE_TRANSFER_DST_BIT,
			    VK_IMAGE_USAGE_SAMPLED_BIT,
			    VK_IMAGE_USAGE_STORAGE_BIT,
			    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
			    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT};
			for (const auto Usage : Usages)
			{
				VkImageFormatProperties ImageProperties{};
				if (Dispatch.vkGetPhysicalDeviceImageFormatProperties(mContext->mPhysicalDevice,
				        NativeFormat,
				        Type,
				        VK_IMAGE_TILING_OPTIMAL,
				        Usage,
				        Flags,
				        &ImageProperties) == VK_SUCCESS)
				{
					bSupported = true;
					Result.mSampleCounts |= ImageProperties.sampleCounts;
				}
			}
			return bSupported;
		};
		Result.mbTexture1D = QueryShape(VK_IMAGE_TYPE_1D, 0);
		Result.mbTexture2D = QueryShape(VK_IMAGE_TYPE_2D, 0);
		Result.mbTexture3D = QueryShape(VK_IMAGE_TYPE_3D, 0);
		Result.mbTextureCube = QueryShape(VK_IMAGE_TYPE_2D, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT);
		return Result;
	}

	vk::ShaderStageFlags ToStages(EArdaRHIShaderStage Stage) noexcept
	{
		static constexpr std::pair<EArdaRHIShaderStage, vk::ShaderStageFlags> kTable[] = {
		    {EArdaRHIShaderStage::Vertex, vk::ShaderStageFlagBits::eVertex},
		    {EArdaRHIShaderStage::Hull, vk::ShaderStageFlagBits::eTessellationControl},
		    {EArdaRHIShaderStage::Domain, vk::ShaderStageFlagBits::eTessellationEvaluation},
		    {EArdaRHIShaderStage::Geometry, vk::ShaderStageFlagBits::eGeometry},
		    {EArdaRHIShaderStage::Pixel, vk::ShaderStageFlagBits::eFragment},
		    {EArdaRHIShaderStage::Compute, vk::ShaderStageFlagBits::eCompute},
		    {EArdaRHIShaderStage::Amplification, vk::ShaderStageFlagBits::eTaskEXT},
		    {EArdaRHIShaderStage::Mesh, vk::ShaderStageFlagBits::eMeshEXT},
		    {EArdaRHIShaderStage::RayGeneration, vk::ShaderStageFlagBits::eRaygenKHR},
		    {EArdaRHIShaderStage::Miss, vk::ShaderStageFlagBits::eMissKHR},
		    {EArdaRHIShaderStage::ClosestHit, vk::ShaderStageFlagBits::eClosestHitKHR},
		    {EArdaRHIShaderStage::AnyHit, vk::ShaderStageFlagBits::eAnyHitKHR},
		    {EArdaRHIShaderStage::Intersection, vk::ShaderStageFlagBits::eIntersectionKHR},
		    {EArdaRHIShaderStage::Callable, vk::ShaderStageFlagBits::eCallableKHR},
		};
		const auto Result = MapFlagBits(Stage, kTable);
		return Result ? Result : vk::ShaderStageFlagBits::eAll;
	}

	vk::ShaderStageFlagBits ToRayTracingStage(EArdaRHIShaderStage Stage) noexcept
	{
		if (HasAnyFlags(Stage, EArdaRHIShaderStage::RayGeneration))
		{
			return vk::ShaderStageFlagBits::eRaygenKHR;
		}
		if (HasAnyFlags(Stage, EArdaRHIShaderStage::Miss))
		{
			return vk::ShaderStageFlagBits::eMissKHR;
		}
		if (HasAnyFlags(Stage, EArdaRHIShaderStage::ClosestHit))
		{
			return vk::ShaderStageFlagBits::eClosestHitKHR;
		}
		if (HasAnyFlags(Stage, EArdaRHIShaderStage::AnyHit))
		{
			return vk::ShaderStageFlagBits::eAnyHitKHR;
		}
		if (HasAnyFlags(Stage, EArdaRHIShaderStage::Intersection))
		{
			return vk::ShaderStageFlagBits::eIntersectionKHR;
		}
		return vk::ShaderStageFlagBits::eCallableKHR;
	}

	vk::DescriptorType ToDescriptorType(EArdaRHIBindingType Type) noexcept
	{
		switch (Type)
		{
		case EArdaRHIBindingType::Sampler:
			return vk::DescriptorType::eSampler;
		case EArdaRHIBindingType::ConstantBuffer:
		case EArdaRHIBindingType::VolatileConstantBuffer:
			return vk::DescriptorType::eUniformBuffer;
		case EArdaRHIBindingType::TextureUAV:
		case EArdaRHIBindingType::SamplerFeedbackTextureUAV:
			return vk::DescriptorType::eStorageImage;
		case EArdaRHIBindingType::TypedBufferUAV:
		case EArdaRHIBindingType::StructuredBufferUAV:
		case EArdaRHIBindingType::RawBufferUAV:
		case EArdaRHIBindingType::TypedBufferSRV:
		case EArdaRHIBindingType::StructuredBufferSRV:
		case EArdaRHIBindingType::RawBufferSRV:
			return vk::DescriptorType::eStorageBuffer;
		case EArdaRHIBindingType::RayTracingAccelStruct:
			return vk::DescriptorType::eAccelerationStructureKHR;
		default:
			return vk::DescriptorType::eSampledImage;
		}
	}

	uint32_t BindingOffset(EArdaRHIBindingType Type) noexcept
	{
		switch (Type)
		{
		case EArdaRHIBindingType::Sampler:
			return SamplerBindingOffset;
		case EArdaRHIBindingType::ConstantBuffer:
		case EArdaRHIBindingType::VolatileConstantBuffer:
			return ConstantBindingOffset;
		case EArdaRHIBindingType::TextureUAV:
		case EArdaRHIBindingType::TypedBufferUAV:
		case EArdaRHIBindingType::StructuredBufferUAV:
		case EArdaRHIBindingType::RawBufferUAV:
		case EArdaRHIBindingType::SamplerFeedbackTextureUAV:
			return UnorderedBindingOffset;
		default:
			return TextureBindingOffset;
		}
	}

	vk::SpirvResourceTypeFlagsEXT ToSpirvResourceMask(EArdaRHIBindingType Type) noexcept
	{
		switch (Type)
		{
		case EArdaRHIBindingType::Sampler:
			return vk::SpirvResourceTypeFlagBitsEXT::eSampler;
		case EArdaRHIBindingType::TextureSRV:
			return vk::SpirvResourceTypeFlagBitsEXT::eSampledImage | vk::SpirvResourceTypeFlagBitsEXT::eReadOnlyImage;
		case EArdaRHIBindingType::TextureUAV:
		case EArdaRHIBindingType::SamplerFeedbackTextureUAV:
			return vk::SpirvResourceTypeFlagBitsEXT::eReadWriteImage;
		case EArdaRHIBindingType::ConstantBuffer:
		case EArdaRHIBindingType::VolatileConstantBuffer:
			return vk::SpirvResourceTypeFlagBitsEXT::eUniformBuffer;
		case EArdaRHIBindingType::TypedBufferSRV:
		case EArdaRHIBindingType::StructuredBufferSRV:
		case EArdaRHIBindingType::RawBufferSRV:
			// DXC can place NonWritable on the block instead of its variable (DirectXShaderCompiler#8492).
			return vk::SpirvResourceTypeFlagBitsEXT::eReadOnlyStorageBuffer |
			    vk::SpirvResourceTypeFlagBitsEXT::eReadWriteStorageBuffer;
		case EArdaRHIBindingType::TypedBufferUAV:
		case EArdaRHIBindingType::StructuredBufferUAV:
		case EArdaRHIBindingType::RawBufferUAV:
			return vk::SpirvResourceTypeFlagBitsEXT::eReadWriteStorageBuffer;
		case EArdaRHIBindingType::RayTracingAccelStruct:
			return vk::SpirvResourceTypeFlagBitsEXT::eAccelerationStructure;
		default:
			return {};
		}
	}

	vk::PrimitiveTopology ToTopology(EArdaRHIPrimitiveTopology Value) noexcept
	{
		switch (Value)
		{
		case EArdaRHIPrimitiveTopology::PointList:
			return vk::PrimitiveTopology::ePointList;
		case EArdaRHIPrimitiveTopology::LineList:
			return vk::PrimitiveTopology::eLineList;
		case EArdaRHIPrimitiveTopology::LineStrip:
			return vk::PrimitiveTopology::eLineStrip;
		case EArdaRHIPrimitiveTopology::TriangleStrip:
			return vk::PrimitiveTopology::eTriangleStrip;
		case EArdaRHIPrimitiveTopology::PatchList:
			return vk::PrimitiveTopology::ePatchList;
		default:
			return vk::PrimitiveTopology::eTriangleList;
		}
	}

	vk::BlendFactor ToBlend(EArdaRHIBlendFactor Value) noexcept
	{
		switch (Value)
		{
		case EArdaRHIBlendFactor::Zero:
			return vk::BlendFactor::eZero;
		case EArdaRHIBlendFactor::One:
			return vk::BlendFactor::eOne;
		case EArdaRHIBlendFactor::SourceColor:
			return vk::BlendFactor::eSrcColor;
		case EArdaRHIBlendFactor::InverseSourceColor:
			return vk::BlendFactor::eOneMinusSrcColor;
		case EArdaRHIBlendFactor::SourceAlpha:
			return vk::BlendFactor::eSrcAlpha;
		case EArdaRHIBlendFactor::InverseSourceAlpha:
			return vk::BlendFactor::eOneMinusSrcAlpha;
		case EArdaRHIBlendFactor::DestinationAlpha:
			return vk::BlendFactor::eDstAlpha;
		case EArdaRHIBlendFactor::InverseDestinationAlpha:
			return vk::BlendFactor::eOneMinusDstAlpha;
		case EArdaRHIBlendFactor::DestinationColor:
			return vk::BlendFactor::eDstColor;
		case EArdaRHIBlendFactor::InverseDestinationColor:
			return vk::BlendFactor::eOneMinusDstColor;
		}
		return vk::BlendFactor::eOne;
	}

	vk::ImageAspectFlags ImageAspect(EArdaRHIFormat Format) noexcept
	{
		if (Format == EArdaRHIFormat::D24S8 || Format == EArdaRHIFormat::D32S8)
		{
			return vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil;
		}
		if (Format == EArdaRHIFormat::D16 || Format == EArdaRHIFormat::D32)
		{
			return vk::ImageAspectFlagBits::eDepth;
		}
		return vk::ImageAspectFlagBits::eColor;
	}

	vk::ImageAspectFlags ImageAspect(EArdaRHIFormat Format, uint32_t Plane) noexcept
	{
		const vk::ImageAspectFlags Aspects = ImageAspect(Format);
		if (Aspects == (vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil))
		{
			return Plane == 0 ? vk::ImageAspectFlagBits::eDepth : vk::ImageAspectFlagBits::eStencil;
		}
		return Aspects;
	}

	vk::ImageViewType ToViewType(EArdaRHITextureDimension Dimension, uint32_t Layers) noexcept
	{
		switch (Dimension)
		{
		case EArdaRHITextureDimension::Texture1D:
			return Layers > 1 ? vk::ImageViewType::e1DArray : vk::ImageViewType::e1D;
		case EArdaRHITextureDimension::Texture1DArray:
			return vk::ImageViewType::e1DArray;
		case EArdaRHITextureDimension::Texture2DArray:
		case EArdaRHITextureDimension::Texture2DMSArray:
			return vk::ImageViewType::e2DArray;
		case EArdaRHITextureDimension::TextureCube:
			return vk::ImageViewType::eCube;
		case EArdaRHITextureDimension::TextureCubeArray:
			return vk::ImageViewType::eCubeArray;
		case EArdaRHITextureDimension::Texture3D:
			return vk::ImageViewType::e3D;
		default:
			return Layers > 1 ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D;
		}
	}

	vk::ImageLayout ToImageLayout(EArdaRHIResourceState State, bool bDepth) noexcept
	{
		if (State == EArdaRHIResourceState::Present)
		{
			return vk::ImageLayout::ePresentSrcKHR;
		}
		if (HasAnyFlags(State, EArdaRHIResourceState::RenderTarget))
		{
			return vk::ImageLayout::eColorAttachmentOptimal;
		}
		if (HasAnyFlags(State, EArdaRHIResourceState::DepthWrite))
		{
			return vk::ImageLayout::eDepthStencilAttachmentOptimal;
		}
		if (HasAnyFlags(State, EArdaRHIResourceState::DepthRead))
		{
			return vk::ImageLayout::eDepthStencilReadOnlyOptimal;
		}
		if (HasAnyFlags(State, EArdaRHIResourceState::CopyDest | EArdaRHIResourceState::ResolveDest))
		{
			return vk::ImageLayout::eTransferDstOptimal;
		}
		if (HasAnyFlags(State, EArdaRHIResourceState::CopySource | EArdaRHIResourceState::ResolveSource))
		{
			return vk::ImageLayout::eTransferSrcOptimal;
		}
		if (HasAnyFlags(State, EArdaRHIResourceState::Discard))
		{
			return vk::ImageLayout::eUndefined;
		}
		if (HasAnyFlags(State, EArdaRHIResourceState::ShadingRateSource))
		{
			return vk::ImageLayout::eFragmentShadingRateAttachmentOptimalKHR;
		}
		if (HasAnyFlags(State, EArdaRHIResourceState::UnorderedAccess))
		{
			return vk::ImageLayout::eGeneral;
		}
		if (HasAnyFlags(State, EArdaRHIResourceState::ShaderResource))
		{
			return bDepth ? vk::ImageLayout::eDepthStencilReadOnlyOptimal : vk::ImageLayout::eShaderReadOnlyOptimal;
		}
		return vk::ImageLayout::eGeneral;
	}

	FArdaVulkanSyncState ToVulkanSyncState(EArdaRHIResourceState State) noexcept
	{
		if (State == EArdaRHIResourceState::Unknown || State == EArdaRHIResourceState::Discard)
		{
			return {vk::PipelineStageFlagBits2::eTopOfPipe, {}};
		}
		if (State == EArdaRHIResourceState::Present)
		{
			return {vk::PipelineStageFlagBits2::eBottomOfPipe, {}};
		}
		if (State == EArdaRHIResourceState::Common)
		{
			return {vk::PipelineStageFlagBits2::eAllCommands,
			    vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite};
		}

		struct FArdaSyncEntry
		{
			EArdaRHIResourceState mMask;
			vk::PipelineStageFlags2 mStages;
			vk::AccessFlags2 mAccess;
		};

		using FArdaStage = vk::PipelineStageFlagBits2;
		using FArdaAccess = vk::AccessFlagBits2;
		static const FArdaSyncEntry kEntries[] = {
		    {EArdaRHIResourceState::ConstantBuffer, FArdaStage::eAllCommands, FArdaAccess::eUniformRead},
		    {EArdaRHIResourceState::VertexBuffer, FArdaStage::eVertexInput, FArdaAccess::eVertexAttributeRead},
		    {EArdaRHIResourceState::IndexBuffer, FArdaStage::eVertexInput, FArdaAccess::eIndexRead},
		    {EArdaRHIResourceState::IndirectArgument, FArdaStage::eDrawIndirect, FArdaAccess::eIndirectCommandRead},
		    {EArdaRHIResourceState::PixelShaderResource, FArdaStage::eFragmentShader, FArdaAccess::eShaderRead},
		    {EArdaRHIResourceState::NonPixelShaderResource, FArdaStage::eAllCommands, FArdaAccess::eShaderRead},
		    {EArdaRHIResourceState::UnorderedAccess,
		        FArdaStage::eAllCommands,
		        FArdaAccess::eShaderRead | FArdaAccess::eShaderWrite},
		    {EArdaRHIResourceState::RenderTarget,
		        FArdaStage::eColorAttachmentOutput,
		        FArdaAccess::eColorAttachmentRead | FArdaAccess::eColorAttachmentWrite},
		    {EArdaRHIResourceState::DepthWrite,
		        FArdaStage::eEarlyFragmentTests | FArdaStage::eLateFragmentTests,
		        FArdaAccess::eDepthStencilAttachmentRead | FArdaAccess::eDepthStencilAttachmentWrite},
		    {EArdaRHIResourceState::DepthRead,
		        FArdaStage::eEarlyFragmentTests | FArdaStage::eLateFragmentTests,
		        FArdaAccess::eDepthStencilAttachmentRead},
		    {EArdaRHIResourceState::CopyDest | EArdaRHIResourceState::ResolveDest,
		        FArdaStage::eAllTransfer,
		        FArdaAccess::eTransferWrite},
		    {EArdaRHIResourceState::CopySource | EArdaRHIResourceState::ResolveSource,
		        FArdaStage::eAllTransfer,
		        FArdaAccess::eTransferRead},
		    {EArdaRHIResourceState::CpuRead, FArdaStage::eHost, FArdaAccess::eHostRead},
		    {EArdaRHIResourceState::AccelStructRead,
		        FArdaStage::eRayTracingShaderKHR | FArdaStage::eAccelerationStructureBuildKHR,
		        FArdaAccess::eAccelerationStructureReadKHR},
		    {EArdaRHIResourceState::AccelStructWrite,
		        FArdaStage::eAccelerationStructureBuildKHR,
		        FArdaAccess::eAccelerationStructureWriteKHR},
		    {EArdaRHIResourceState::AccelStructBuildInput,
		        FArdaStage::eAccelerationStructureBuildKHR,
		        FArdaAccess::eAccelerationStructureReadKHR},
		    {EArdaRHIResourceState::OpacityMicromapWrite,
		        FArdaStage::eMicromapBuildEXT,
		        FArdaAccess::eMicromapWriteEXT},
		    {EArdaRHIResourceState::OpacityMicromapBuildInput,
		        FArdaStage::eAccelerationStructureBuildKHR | FArdaStage::eMicromapBuildEXT,
		        FArdaAccess::eMicromapReadEXT},
		    {EArdaRHIResourceState::ShadingRateSource,
		        FArdaStage::eFragmentShadingRateAttachmentKHR,
		        FArdaAccess::eFragmentShadingRateAttachmentReadKHR},
		};
		FArdaVulkanSyncState Result;
		for (const auto& Entry : kEntries)
		{
			if (HasAnyFlags(State, Entry.mMask))
			{
				Result.mStages |= Entry.mStages;
				Result.mAccess |= Entry.mAccess;
			}
		}
		if (!Result.mStages)
		{
			Result.mStages = FArdaStage::eAllCommands;
		}
		return Result;
	}

	vk::BuildAccelerationStructureFlagsKHR ToVulkanBuildFlags(EArdaRHIAccelStructBuildFlags Flags) noexcept
	{
		static constexpr std::pair<EArdaRHIAccelStructBuildFlags, vk::BuildAccelerationStructureFlagsKHR> kTable[] = {
		    {EArdaRHIAccelStructBuildFlags::AllowUpdate, vk::BuildAccelerationStructureFlagBitsKHR::eAllowUpdate},
		    {EArdaRHIAccelStructBuildFlags::AllowCompaction,
		        vk::BuildAccelerationStructureFlagBitsKHR::eAllowCompaction},
		    {EArdaRHIAccelStructBuildFlags::PreferFastTrace,
		        vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace},
		    {EArdaRHIAccelStructBuildFlags::PreferFastBuild,
		        vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastBuild},
		    {EArdaRHIAccelStructBuildFlags::MinimizeMemory, vk::BuildAccelerationStructureFlagBitsKHR::eLowMemory},
		};
		return MapFlagBits(Flags, kTable);
	}

	vk::BuildMicromapFlagsEXT ToVulkanMicromapBuildFlags(EArdaRHIOpacityMicromapBuildFlags Flags) noexcept
	{
		static constexpr std::pair<EArdaRHIOpacityMicromapBuildFlags, vk::BuildMicromapFlagsEXT> kTable[] = {
		    {EArdaRHIOpacityMicromapBuildFlags::FastTrace, vk::BuildMicromapFlagBitsEXT::ePreferFastTrace},
		    {EArdaRHIOpacityMicromapBuildFlags::FastBuild, vk::BuildMicromapFlagBitsEXT::ePreferFastBuild},
		    {EArdaRHIOpacityMicromapBuildFlags::AllowCompaction, vk::BuildMicromapFlagBitsEXT::eAllowCompaction},
		};
		return MapFlagBits(Flags, kTable);
	}

	eastl::vector<vk::MicromapUsageEXT> ToVulkanMicromapUsages(
	    const eastl::vector<FArdaRHIOpacityMicromapUsageCount>& Counts)
	{
		eastl::vector<vk::MicromapUsageEXT> Result;
		Result.reserve(Counts.size());
		for (const auto& Count : Counts)
		{
			vk::MicromapUsageEXT Usage;
			Usage.count = Count.mCount;
			Usage.subdivisionLevel = Count.mSubdivisionLevel;
			Usage.format = static_cast<uint32_t>(Count.mFormat);
			Result.push_back(Usage);
		}
		return Result;
	}

	vk::GeometryFlagsKHR ToVulkanGeometryFlags(EArdaRHIRayTracingGeometryFlags Flags) noexcept
	{
		static constexpr std::pair<EArdaRHIRayTracingGeometryFlags, vk::GeometryFlagsKHR> kTable[] = {
		    {EArdaRHIRayTracingGeometryFlags::Opaque, vk::GeometryFlagBitsKHR::eOpaque},
		    {EArdaRHIRayTracingGeometryFlags::NoDuplicateAnyHitInvocation,
		        vk::GeometryFlagBitsKHR::eNoDuplicateAnyHitInvocation},
		};
		return MapFlagBits(Flags, kTable);
	}
}

#include "ArdaVulkanInternal.h"

namespace arda::vk_detail
{
	// Owns every pNext target until either the size query or build command returns.
	// Both operations must use identical triangle/AABB and micromap descriptions.
	class FArdaVulkanBlasGeometryBatch final
	{
	public:
		FArdaVulkanBlasGeometryBatch() = default;
		FArdaVulkanBlasGeometryBatch(const FArdaVulkanBlasGeometryBatch&) = delete;
		FArdaVulkanBlasGeometryBatch& operator=(const FArdaVulkanBlasGeometryBatch&) = delete;

		FArdaRHIStatus Initialize(vk::Device Device, const eastl::vector<FArdaProviderRayTracingGeometry>& Geometries)
		{
			mGeometries.clear();
			mPrimitiveCounts.clear();
			mOpacityUsageCounts.clear();
			mOpacityInfos.clear();
			mGeometries.reserve(Geometries.size());
			mPrimitiveCounts.reserve(Geometries.size());
			mOpacityUsageCounts.reserve(Geometries.size());
			mOpacityInfos.reserve(Geometries.size());
			for (const auto& Source : Geometries)
			{
				auto* Vertex = As<FArdaVulkanBuffer>(Source.mVertexOrAABBBuffer);
				if (!Vertex->mBuffer)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
					    "A Vulkan BLAS geometry buffer is invalid.");
				}
				const vk::DeviceAddress VertexAddress =
				    Device.getBufferAddress(vk::BufferDeviceAddressInfo(Vertex->mBuffer)) +
				    Source.mDesc.mVertexOrAABBOffset;
				vk::AccelerationStructureGeometryKHR Geometry;
				Geometry.flags = ToVulkanGeometryFlags(Source.mDesc.mFlags);
				if (Source.mDesc.mType == EArdaRHIRayTracingGeometryType::Triangles)
				{
					vk::AccelerationStructureGeometryTrianglesDataKHR Triangles;
					Triangles.vertexFormat = ToVulkan(Source.mDesc.mVertexFormat);
					Triangles.vertexData.deviceAddress = VertexAddress;
					Triangles.vertexStride = Source.mDesc.mStride;
					Triangles.maxVertex = Source.mDesc.mVertexOrAABBCount ? Source.mDesc.mVertexOrAABBCount - 1u : 0u;
					if (Source.mIndexBuffer)
					{
						auto* Index = As<FArdaVulkanBuffer>(Source.mIndexBuffer);
						if (!Index->mBuffer)
						{
							return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
							    "A Vulkan BLAS index buffer is invalid.");
						}
						Triangles.indexData.deviceAddress =
						    Device.getBufferAddress(vk::BufferDeviceAddressInfo(Index->mBuffer)) +
						    Source.mDesc.mIndexOffset;
						Triangles.indexType = Source.mDesc.mIndexFormat == EArdaRHIFormat::R16UInt
						    ? vk::IndexType::eUint16
						    : vk::IndexType::eUint32;
					}
					else
					{
						Triangles.indexType = vk::IndexType::eNoneKHR;
					}
					if (Source.mOpacityMicromap)
					{
						auto* Micromap = As<FArdaVulkanOpacityMicromap>(Source.mOpacityMicromap);
						mOpacityUsageCounts.push_back(Source.mDesc.mOpacityMicromapUsageCounts.empty()
						        ? Micromap->mUsageCounts
						        : ToVulkanMicromapUsages(Source.mDesc.mOpacityMicromapUsageCounts));
						vk::AccelerationStructureTrianglesOpacityMicromapEXT Opacity;
						Opacity.indexType = Source.mDesc.mOpacityMicromapIndexFormat == EArdaRHIFormat::R32UInt
						    ? vk::IndexType::eUint32
						    : Source.mDesc.mOpacityMicromapIndexFormat == EArdaRHIFormat::R16UInt
						    ? vk::IndexType::eUint16
						    : vk::IndexType::eNoneKHR;
						if (Source.mOpacityMicromapIndexBuffer)
						{
							auto* Index = As<FArdaVulkanBuffer>(Source.mOpacityMicromapIndexBuffer);
							Opacity.indexBuffer.deviceAddress =
							    Device.getBufferAddress(vk::BufferDeviceAddressInfo(Index->mBuffer)) +
							    Source.mDesc.mOpacityMicromapIndexOffset;
							Opacity.indexStride = Opacity.indexType == vk::IndexType::eUint32 ? 4u : 2u;
						}
						Opacity.usageCountsCount = static_cast<uint32_t>(mOpacityUsageCounts.back().size());
						Opacity.pUsageCounts = mOpacityUsageCounts.back().data();
						Opacity.micromap = Micromap->mMicromap;
						mOpacityInfos.push_back(Opacity);
						Triangles.pNext = &mOpacityInfos.back();
					}
					Geometry.geometryType = vk::GeometryTypeKHR::eTriangles;
					Geometry.geometry.triangles = Triangles;
					mPrimitiveCounts.push_back(
					    Source.mIndexBuffer ? Source.mDesc.mIndexCount / 3u : Source.mDesc.mVertexOrAABBCount / 3u);
				}
				else
				{
					vk::AccelerationStructureGeometryAabbsDataKHR Aabbs;
					Aabbs.data.deviceAddress = VertexAddress;
					Aabbs.stride = Source.mDesc.mStride;
					Geometry.geometryType = vk::GeometryTypeKHR::eAabbs;
					Geometry.geometry.aabbs = Aabbs;
					mPrimitiveCounts.push_back(Source.mDesc.mVertexOrAABBCount);
				}
				mGeometries.push_back(Geometry);
			}
			return {};
		}

		eastl::vector<vk::AccelerationStructureGeometryKHR> mGeometries;
		eastl::vector<uint32_t> mPrimitiveCounts;

	private:
		eastl::vector<eastl::vector<vk::MicromapUsageEXT>> mOpacityUsageCounts;
		eastl::vector<vk::AccelerationStructureTrianglesOpacityMicromapEXT> mOpacityInfos;
	};

	TArdaRHIResult<FArdaRHIAccelStructMemoryRequirements> FArdaVulkanProviderDevice::
	    GetAccelStructBuildMemoryRequirements(const FArdaRHIAccelStructDesc& Desc,
	        const eastl::vector<FArdaProviderRayTracingGeometry>& Geometries)
	{
		if (!mContext->mbAccelerationStructure)
		{
			return Fail<FArdaRHIAccelStructMemoryRequirements>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "VK_KHR_acceleration_structure is unavailable."));
		}
		try
		{
			FArdaVulkanBlasGeometryBatch Batch;
			auto& Native = Batch.mGeometries;
			auto& PrimitiveCounts = Batch.mPrimitiveCounts;
			if (Desc.mbTopLevel)
			{
				vk::AccelerationStructureGeometryInstancesDataKHR Instances;
				Instances.arrayOfPointers = false;
				Instances.data.deviceAddress = 0;
				vk::AccelerationStructureGeometryKHR Geometry;
				Geometry.geometryType = vk::GeometryTypeKHR::eInstances;
				Geometry.geometry.instances = Instances;
				Native.push_back(Geometry);
				PrimitiveCounts.push_back(static_cast<uint32_t>(Desc.mTopLevelMaxInstances));
			}
			else if (auto Status = Batch.Initialize(mContext->mDevice, Geometries); !Status)
			{
				return Fail<FArdaRHIAccelStructMemoryRequirements>(eastl::move(Status));
			}
			vk::AccelerationStructureBuildGeometryInfoKHR Build;
			Build.type = Desc.mbTopLevel ? vk::AccelerationStructureTypeKHR::eTopLevel
			                             : vk::AccelerationStructureTypeKHR::eBottomLevel;
			Build.flags = ToVulkanBuildFlags(Desc.mBuildFlags);
			Build.geometryCount = static_cast<uint32_t>(Native.size());
			Build.pGeometries = Native.data();
			const auto Sizes =
			    mContext->mDevice.getAccelerationStructureBuildSizesKHR(vk::AccelerationStructureBuildTypeKHR::eDevice,
			        Build,
			        PrimitiveCounts);
			FArdaRHIAccelStructMemoryRequirements Result;
			Result.mResultSize = Desc.mResultSizeOverride ? Desc.mResultSizeOverride : Sizes.accelerationStructureSize;
			Result.mBuildScratchSize = Sizes.buildScratchSize;
			Result.mUpdateScratchSize = Sizes.updateScratchSize;
			Result.mResultAlignment = 256;
			Result.mScratchAlignment =
			    mContext->mAccelerationStructureProperties.minAccelerationStructureScratchOffsetAlignment;
			return {Result, {}};
		}
		catch (const vk::SystemError& Error)
		{
			return Fail<FArdaRHIAccelStructMemoryRequirements>(
			    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what()));
		}
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateAccelStruct(const FArdaRHIAccelStructDesc& Desc,
	    const FArdaRHIAccelStructMemoryRequirements& Requirements)
	{
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto AccelStruct = eastl::make_shared<FArdaVulkanAccelStruct>();
			    AccelStruct->mContext = mContext;
			    AccelStruct->mDesc = Desc;
			    AccelStruct->mRequirements = Requirements;
			    if (Desc.mbVirtual)
			    {
				    return {AccelStruct, {}};
			    }
			    vk::DeviceSize AllocSize = 0;
			    if (auto Status = mContext->AllocateBufferMemory(Requirements.mResultSize,
			            vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR |
			                vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eTransferSrc |
			                vk::BufferUsageFlagBits::eTransferDst,
			            vk::MemoryPropertyFlagBits::eDeviceLocal,
			            true,
			            AccelStruct->mBuffer,
			            AccelStruct->mMemory,
			            &AllocSize,
			            "No Vulkan AS storage memory type is available.");
			        !Status)
			    {
				    return Fail<FArdaProviderObjectRef>(eastl::move(Status));
			    }
			    AccelStruct->mMemoryAllocationInfo = {
			        reinterpret_cast<const void*>(static_cast<VkDeviceMemory>(AccelStruct->mMemory)),
			        AllocSize,
			        true};
			    vk::AccelerationStructureCreateInfoKHR Create;
			    Create.buffer = AccelStruct->mBuffer;
			    Create.size = Requirements.mResultSize;
			    Create.type = Desc.mbTopLevel ? vk::AccelerationStructureTypeKHR::eTopLevel
			                                  : vk::AccelerationStructureTypeKHR::eBottomLevel;
			    AccelStruct->mAccelStruct = mContext->mDevice.createAccelerationStructureKHR(Create);
			    if (HasAnyFlags(Desc.mBuildFlags, EArdaRHIAccelStructBuildFlags::AllowCompaction))
			    {
				    AccelStruct->mQueryPool = mContext->mDevice.createQueryPool(
				        vk::QueryPoolCreateInfo({}, vk::QueryType::eAccelerationStructureCompactedSizeKHR, 1));
			    }
			    return {AccelStruct, {}};
		    });
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateOpacityMicromap(const FArdaRHIOpacityMicromapDesc& Desc,
	    const FArdaProviderObjectRef& InputObject,
	    const FArdaProviderObjectRef& TriangleObject)
	{
		if (!mContext->mbOpacityMicromap)
		{
			return Fail<FArdaProviderObjectRef>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "VK_EXT_opacity_micromap is unavailable."));
		}
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    auto Micromap = eastl::make_shared<FArdaVulkanOpacityMicromap>();
			    Micromap->mContext = mContext;
			    Micromap->mDesc = Desc;
			    Micromap->mInputBuffer = InputObject;
			    Micromap->mTriangleBuffer = TriangleObject;
			    Micromap->mUsageCounts = ToVulkanMicromapUsages(Desc.mCounts);

			    vk::MicromapBuildInfoEXT Build;
			    Build.type = vk::MicromapTypeEXT::eOpacityMicromap;
			    Build.flags = ToVulkanMicromapBuildFlags(Desc.mFlags);
			    Build.mode = vk::BuildMicromapModeEXT::eBuild;
			    Build.usageCountsCount = static_cast<uint32_t>(Micromap->mUsageCounts.size());
			    Build.pUsageCounts = Micromap->mUsageCounts.data();
			    Build.triangleArrayStride = sizeof(vk::MicromapTriangleEXT);
			    const auto Sizes =
			        mContext->mDevice.getMicromapBuildSizesEXT(vk::AccelerationStructureBuildTypeKHR::eDevice, Build);
			    if (!Sizes.micromapSize || !Sizes.buildScratchSize)
			    {
				    return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
				        "Vulkan returned empty opacity-micromap build sizes."));
			    }
			    Micromap->mBuildScratchSize = Sizes.buildScratchSize;
			    Micromap->mStorageSize = Desc.mResultSizeOverride ? Desc.mResultSizeOverride : Sizes.micromapSize;

			    if (auto Status = mContext->AllocateBufferMemory(Micromap->mStorageSize,
			            vk::BufferUsageFlagBits::eMicromapStorageEXT | vk::BufferUsageFlagBits::eShaderDeviceAddress |
			                vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst,
			            vk::MemoryPropertyFlagBits::eDeviceLocal,
			            true,
			            Micromap->mBuffer,
			            Micromap->mMemory,
			            nullptr,
			            "No Vulkan opacity-micromap storage memory type is available.");
			        !Status)
			    {
				    return Fail<FArdaProviderObjectRef>(eastl::move(Status));
			    }
			    Micromap->mStorageAddress = mContext->GetBufferAddress(Micromap->mBuffer);
			    vk::MicromapCreateInfoEXT Create;
			    Create.buffer = Micromap->mBuffer;
			    Create.size = Micromap->mStorageSize;
			    Create.type = vk::MicromapTypeEXT::eOpacityMicromap;
			    Micromap->mMicromap = mContext->mDevice.createMicromapEXT(Create);
			    if (!Desc.mResultSizeOverride &&
			        HasAnyFlags(Desc.mFlags, EArdaRHIOpacityMicromapBuildFlags::AllowCompaction))
			    {
				    // Some desktop drivers reject the optional compacted-size query; mStorageSize remains legal.
				    (void)VulkanTry(
				        [&]() -> FArdaRHIStatus
				        {
					        Micromap->mQueryPool = mContext->mDevice.createQueryPool(
					            vk::QueryPoolCreateInfo({}, vk::QueryType::eMicromapCompactedSizeEXT, 1));
					        return {};
				        });
			    }
			    return {Micromap, {}};
		    });
	}

	uint64_t FArdaVulkanProviderDevice::GetAccelStructDeviceAddress(const FArdaProviderObjectRef& Object) const noexcept
	{
		auto* AccelStruct = As<FArdaVulkanAccelStruct>(Object);
		if (!AccelStruct->mAccelStruct)
		{
			return 0;
		}
		try
		{
			return mContext->mDevice.getAccelerationStructureAddressKHR(
			    vk::AccelerationStructureDeviceAddressInfoKHR(AccelStruct->mAccelStruct));
		}
		catch (const vk::SystemError&)
		{
			return 0;
		}
	}

	uint64_t FArdaVulkanProviderDevice::GetOpacityMicromapDeviceAddress(
	    const FArdaProviderObjectRef& Object) const noexcept
	{
		auto* Micromap = AsOrNull<FArdaVulkanOpacityMicromap>(Object);
		return Micromap ? Micromap->mStorageAddress : 0;
	}

	TArdaRHIResult<uint64_t> FArdaVulkanProviderDevice::GetOpacityMicromapCompactedSize(
	    const FArdaProviderObjectRef& Object)
	{
		auto* Micromap = As<FArdaVulkanOpacityMicromap>(Object);
		if (!Micromap->mQueryPool)
		{
			return {Micromap->mStorageSize, {}};
		}
		if (auto Status = WaitForIdle(); !Status)
		{
			return Fail<uint64_t>(Status);
		}
		uint64_t Size = 0;
		const vk::Result Result = mContext->mDevice.getQueryPoolResults(Micromap->mQueryPool,
		    0,
		    1,
		    sizeof(Size),
		    &Size,
		    sizeof(Size),
		    vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait);
		if (Result != vk::Result::eSuccess || !Size)
		{
			return Fail<uint64_t>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "The Vulkan micromap compacted-size query is unavailable."));
		}
		return {Size, {}};
	}

	TArdaRHIResult<uint64_t> FArdaVulkanProviderDevice::GetAccelStructCompactedSize(
	    const FArdaProviderObjectRef& Object)
	{
		auto* AccelStruct = As<FArdaVulkanAccelStruct>(Object);
		if (!AccelStruct->mQueryPool)
		{
			return Fail<uint64_t>(
			    FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "The Vulkan AS has no compacted-size query."));
		}
		if (auto Status = WaitForIdle(); !Status)
		{
			return Fail<uint64_t>(Status);
		}
		uint64_t Size = 0;
		const vk::Result Result = mContext->mDevice.getQueryPoolResults(AccelStruct->mQueryPool,
		    0,
		    1,
		    sizeof(Size),
		    &Size,
		    sizeof(Size),
		    vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait);
		if (Result != vk::Result::eSuccess || !Size)
		{
			return Fail<uint64_t>(
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "The Vulkan compacted-size query is unavailable."));
		}
		return {Size, {}};
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateRayTracingPipeline(
	    const FArdaProviderRayTracingPipelineCreateInfo& Info)
	{
		if (!mContext->mbRayTracingPipeline)
		{
			return Fail<FArdaProviderObjectRef>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "VK_KHR_ray_tracing_pipeline is unavailable."));
		}
		try
		{
			auto Pipeline = eastl::make_shared<FArdaVulkanRayTracingPipeline>();
			Pipeline->mContext = mContext;
			Pipeline->mBindings.mContext = mContext;
			auto Layout = CreatePipelineLayout(Info.mGlobalBindingLayouts, Pipeline->mBindings);
			if (!Layout)
			{
				return Fail<FArdaProviderObjectRef>(eastl::move(Layout.mStatus));
			}
			Pipeline->mBindings.mLayout = Layout.mValue;
			eastl::vector<vk::PipelineShaderStageCreateInfo> Stages;
			eastl::vector<vk::RayTracingShaderGroupCreateInfoKHR> Groups;
			eastl::vector<eastl::vector<vk::DescriptorSetAndBindingMappingEXT>> StageMappings;
			const auto AddStage = [&](const FArdaProviderRayTracingShader& Source,
			                          const FArdaProviderObjectRef& HitLayout =
			                              FArdaProviderObjectRef{}) -> TArdaRHIResult<uint32_t>
			{
				auto* Shader = As<FArdaVulkanShader>(Source.mShader);
				const uint32_t Index = static_cast<uint32_t>(Stages.size());
				Stages.emplace_back(vk::PipelineShaderStageCreateFlags{},
				    ToRayTracingStage(Shader->mStage),
				    Shader->mModule,
				    Shader->mEntryPoint.c_str());
				StageMappings.push_back(Pipeline->mBindings.mDescriptorHeapMappings);
				const auto& LocalObject = HitLayout ? HitLayout : Source.mLocalBindingLayout;
				auto* Local = AsOrNull<FArdaVulkanBindingLayout>(LocalObject);
				if (Local &&
				    eastl::any_of(Local->mDesc.mItems.begin(),
				        Local->mDesc.mItems.end(),
				        [](const auto& Item)
				        {
					        return Item.mType != EArdaRHIBindingType::PushConstants;
				        }))
				{
					if (!Local->mbBindless || !Local->mBindlessDesc.mbDirectHeapIndexing ||
					    (!Info.mGlobalBindingLayouts.empty() && !Pipeline->mBindings.mbDescriptorHeapPipeline))
					{
						return Fail<uint32_t>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
						    "Vulkan local descriptors require direct-heap local and global layouts."));
					}
					FArdaVulkanPipeline LocalPipeline;
					LocalPipeline.mContext = mContext;
					auto LocalLayout = CreatePipelineLayout({LocalObject}, LocalPipeline);
					if (!LocalLayout)
					{
						return Fail<uint32_t>(LocalLayout.mStatus);
					}
					LocalPipeline.mLayout = LocalLayout.mValue;
					for (auto Mapping : LocalPipeline.mDescriptorHeapMappings)
					{
						const auto Push = Mapping.sourceData.pushIndex;
						Mapping.source = vk::DescriptorMappingSourceEXT::eHeapWithShaderRecordIndex;
						Mapping.sourceData = {};
						auto& Record = Mapping.sourceData.shaderRecordIndex;
						Record.shaderRecordOffset = 0;
						Record.samplerShaderRecordOffset = 0;
						Record.pEmbeddedSampler = nullptr;
						Record.useCombinedImageSamplerIndex = false;
						Record.heapOffset = Push.heapOffset;
						Record.heapIndexStride = Push.heapIndexStride;
						Record.heapArrayStride = Push.heapArrayStride;
						Record.samplerHeapOffset = Push.samplerHeapOffset;
						Record.samplerHeapIndexStride = Push.samplerHeapIndexStride;
						Record.samplerHeapArrayStride = Push.samplerHeapArrayStride;
						StageMappings.back().push_back(Mapping);
					}
					Pipeline->mBindings.mbDescriptorHeapPipeline = true;
				}
				return {Index, {}};
			};
			for (const auto& Shader : Info.mShaders)
			{
				auto Stage = AddStage(Shader);
				if (!Stage)
				{
					return Fail<FArdaProviderObjectRef>(Stage.mStatus);
				}
				vk::RayTracingShaderGroupCreateInfoKHR Group;
				Group.type = vk::RayTracingShaderGroupTypeKHR::eGeneral;
				Group.generalShader = Stage.mValue;
				Group.closestHitShader = VK_SHADER_UNUSED_KHR;
				Group.anyHitShader = VK_SHADER_UNUSED_KHR;
				Group.intersectionShader = VK_SHADER_UNUSED_KHR;
				const uint32_t GroupIndex = static_cast<uint32_t>(Groups.size());
				Groups.push_back(Group);
				Pipeline->mExportGroups.push_back({Shader.mExportName, GroupIndex, Shader.mLocalBindingLayout});
			}
			for (const auto& Hit : Info.mHitGroups)
			{
				vk::RayTracingShaderGroupCreateInfoKHR Group;
				Group.type = Hit.mbProceduralPrimitive ? vk::RayTracingShaderGroupTypeKHR::eProceduralHitGroup
				                                       : vk::RayTracingShaderGroupTypeKHR::eTrianglesHitGroup;
				Group.generalShader = VK_SHADER_UNUSED_KHR;
				Group.closestHitShader = VK_SHADER_UNUSED_KHR;
				Group.anyHitShader = VK_SHADER_UNUSED_KHR;
				Group.intersectionShader = VK_SHADER_UNUSED_KHR;
				if (Hit.mClosestHit.mShader)
				{
					auto Stage = AddStage(Hit.mClosestHit, Hit.mLocalBindingLayout);
					if (!Stage)
					{
						return Fail<FArdaProviderObjectRef>(Stage.mStatus);
					}
					Group.closestHitShader = Stage.mValue;
				}
				if (Hit.mAnyHit.mShader)
				{
					auto Stage = AddStage(Hit.mAnyHit, Hit.mLocalBindingLayout);
					if (!Stage)
					{
						return Fail<FArdaProviderObjectRef>(Stage.mStatus);
					}
					Group.anyHitShader = Stage.mValue;
				}
				if (Hit.mIntersection.mShader)
				{
					auto Stage = AddStage(Hit.mIntersection, Hit.mLocalBindingLayout);
					if (!Stage)
					{
						return Fail<FArdaProviderObjectRef>(Stage.mStatus);
					}
					Group.intersectionShader = Stage.mValue;
				}
				const uint32_t GroupIndex = static_cast<uint32_t>(Groups.size());
				Groups.push_back(Group);
				Pipeline->mExportGroups.push_back({Hit.mExportName, GroupIndex, Hit.mLocalBindingLayout});
			}
			eastl::vector<vk::ShaderDescriptorSetAndBindingMappingInfoEXT> MappingInfos(Stages.size());
			if (Pipeline->mBindings.mbDescriptorHeapPipeline)
			{
				for (size_t Index = 0; Index < Stages.size(); ++Index)
				{
					MappingInfos[Index].mappingCount = static_cast<uint32_t>(StageMappings[Index].size());
					MappingInfos[Index].pMappings = StageMappings[Index].data();
					Stages[Index].pNext = &MappingInfos[Index];
				}
			}
			vk::RayTracingPipelineCreateInfoKHR Create;
			vk::PipelineCreateFlags2CreateInfo HeapFlags;
			ApplyDescriptorStoragePipelineFlags(Pipeline->mBindings, Create.pNext, HeapFlags);
			Create.stageCount = static_cast<uint32_t>(Stages.size());
			Create.pStages = Stages.data();
			Create.groupCount = static_cast<uint32_t>(Groups.size());
			Create.pGroups = Groups.data();
			Create.maxPipelineRayRecursionDepth = Info.mDesc.mMaxRecursionDepth;
			Create.layout =
			    Pipeline->mBindings.mbDescriptorHeapPipeline ? vk::PipelineLayout{} : Pipeline->mBindings.mLayout;
			Pipeline->mPipeline = mContext->mDevice.createRayTracingPipelineKHR({}, mPipelineCache, Create).value;
			if (mPipelineCache)
			{
				mbPipelineCacheDirty = true;
			}
			return {Pipeline, {}};
		}
		catch (const vk::SystemError& Error)
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what()));
		}
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateShaderTable(const FArdaProviderObjectRef& PipelineObject,
	    const FArdaRHIShaderTableDesc& Desc)
	{
		auto* Pipeline = As<FArdaVulkanRayTracingPipeline>(PipelineObject);
		auto Table = eastl::make_shared<FArdaVulkanShaderTable>();
		Table->mContext = mContext;
		Table->mPipelineObject = PipelineObject;
		Table->mPipeline = Pipeline;
		Table->mDesc = Desc;
		Table->mRecords.resize(Desc.mMaxEntries);
		return {Table, {}};
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::SetShaderTableRecord(const FArdaProviderObjectRef& TableObject,
	    const FArdaRHIShaderTableRecordDesc& Record,
	    const FArdaProviderObjectRef& LocalBindings,
	    const FArdaProviderObjectRef& Geometry)
	{
		auto* Table = As<FArdaVulkanShaderTable>(TableObject);
		if (LocalBindings)
		{
			auto* Bindings = As<FArdaVulkanBindingSet>(LocalBindings);
			const auto Export = eastl::find_if(Table->mPipeline->mExportGroups.begin(),
			    Table->mPipeline->mExportGroups.end(),
			    [&](const auto& Group)
			    {
				    return Group.mExportName == Record.mExportName;
			    });
			if (!Bindings->mbDescriptorHeap || Export == Table->mPipeline->mExportGroups.end() ||
			    Export->mLocalBindingLayout != Bindings->mLayoutObject)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Vulkan local descriptors must match the export's direct-heap layout.");
			}
		}
		auto& Native = Table->mRecords[Record.mRecordIndex];
		Native.mbWritten = true;
		Native.mType = Record.mType;
		Native.mRecordIndex = Record.mRecordIndex;
		Native.mExportName = Record.mExportName;
		Native.mLocalArguments = Record.mLocalArguments;
		Native.mUserData = Record.mUserData;
		Native.mGeometrySegment = Record.mGeometrySegment;
		Native.mGeometry = Geometry;
		Native.mBindings = LocalBindings;
		return {};
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::CommitShaderTable(const FArdaProviderObjectRef& TableObject)
	{
		auto* Table = As<FArdaVulkanShaderTable>(TableObject);
		try
		{
			eastl::vector<const FArdaVulkanShaderTable::FArdaRecord*> Ray;
			eastl::vector<const FArdaVulkanShaderTable::FArdaRecord*> Miss;
			eastl::vector<const FArdaVulkanShaderTable::FArdaRecord*> Hit;
			eastl::vector<const FArdaVulkanShaderTable::FArdaRecord*> Callable;
			for (const auto& Record : Table->mRecords)
			{
				if (!Record.mbWritten)
				{
					continue;
				}
				switch (Record.mType)
				{
				case EArdaRHIShaderTableRecordType::RayGeneration:
					Ray.push_back(&Record);
					break;
				case EArdaRHIShaderTableRecordType::Miss:
					Miss.push_back(&Record);
					break;
				case EArdaRHIShaderTableRecordType::HitGroup:
					Hit.push_back(&Record);
					break;
				case EArdaRHIShaderTableRecordType::Callable:
					Callable.push_back(&Record);
					break;
				}
			}
			if (Ray.size() != 1)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "A Vulkan shader table requires exactly one ray-generation record.");
			}
			const auto& Properties = mContext->mRayTracingPipelineProperties;
			const uint64_t HandleSize = Properties.shaderGroupHandleSize;
			const uint64_t HandleAlignment = Properties.shaderGroupHandleAlignment;
			const uint64_t BaseAlignment = Properties.shaderGroupBaseAlignment;
			uint64_t MaxPayload = 0;
			for (const auto& Record : Table->mRecords)
			{
				if (Record.mbWritten)
				{
					MaxPayload = eastl::max<uint64_t>(MaxPayload,
					    Record.mLocalArguments.size() + (Record.mBindings ? sizeof(uint32_t) : 0u) +
					        (Record.mGeometry ? sizeof(uint64_t) : 0u) +
					        ((Record.mUserData || Record.mGeometrySegment) ? sizeof(uint32_t) * 2u : 0u));
				}
			}
			const uint64_t Stride = AlignDeviceSize(HandleSize + MaxPayload, HandleAlignment);
			uint64_t Cursor = 0;
			const uint64_t RayOffset = AlignDeviceSize(Cursor, BaseAlignment);
			Cursor = RayOffset + Stride;
			const uint64_t MissOffset = Miss.empty() ? 0 : AlignDeviceSize(Cursor, BaseAlignment);
			if (!Miss.empty())
			{
				Cursor = MissOffset + Miss.size() * Stride;
			}
			const uint64_t HitOffset = Hit.empty() ? 0 : AlignDeviceSize(Cursor, BaseAlignment);
			if (!Hit.empty())
			{
				Cursor = HitOffset + Hit.size() * Stride;
			}
			const uint64_t CallableOffset = Callable.empty() ? 0 : AlignDeviceSize(Cursor, BaseAlignment);
			if (!Callable.empty())
			{
				Cursor = CallableOffset + Callable.size() * Stride;
			}

			// Publish only complete generations; recorded dispatches retain their original addresses.
			auto Storage = eastl::make_shared<FArdaVulkanShaderTableStorage>();
			Storage->mContext = mContext;
			for (const auto& Record : Table->mRecords)
			{
				if (Record.mbWritten)
				{
					Storage->mRetainedObjects.push_back(Record.mBindings);
					Storage->mRetainedObjects.push_back(Record.mGeometry);
				}
			}
			if (auto Status = mContext->AllocateBufferMemory(Cursor,
			        vk::BufferUsageFlagBits::eShaderBindingTableKHR | vk::BufferUsageFlagBits::eShaderDeviceAddress,
			        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent,
			        true,
			        Storage->mBuffer,
			        Storage->mMemory,
			        nullptr,
			        "No host-visible Vulkan shader-table memory is available.");
			    !Status)
			{
				return Status;
			}
			Storage->mMapped = mContext->mDevice.mapMemory(Storage->mMemory, 0, Cursor);
			auto* Mapped = static_cast<uint8_t*>(Storage->mMapped);
			std::memset(Mapped, 0, static_cast<size_t>(Cursor));
			const uint32_t GroupCount = static_cast<uint32_t>(Table->mPipeline->mExportGroups.size());
			const auto Handles =
			    mContext->mDevice.getRayTracingShaderGroupHandlesKHR<uint8_t>(Table->mPipeline->mPipeline,
			        0,
			        GroupCount,
			        GroupCount * HandleSize);
			const auto Write = [&](const FArdaVulkanShaderTable::FArdaRecord& Record, uint64_t Offset) -> FArdaRHIStatus
			{
				const auto Group = eastl::find_if(Table->mPipeline->mExportGroups.begin(),
				    Table->mPipeline->mExportGroups.end(),
				    [&Record](const auto& Candidate)
				    {
					    return Candidate.mExportName == Record.mExportName;
				    });
				if (Group == Table->mPipeline->mExportGroups.end())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "A Vulkan shader-table export is absent from the pipeline.");
				}
				std::memcpy(Mapped + Offset, Handles.data() + Group->mGroupIndex * HandleSize, HandleSize);
				uint8_t* Payload = Mapped + Offset + HandleSize;
				if (auto* Bindings = AsOrNull<FArdaVulkanBindingSet>(Record.mBindings))
				{
					std::memcpy(Payload, &Bindings->mDescriptorBaseIndex, sizeof(uint32_t));
					Payload += sizeof(uint32_t);
				}
				if (!Record.mLocalArguments.empty())
				{
					std::memcpy(Payload, Record.mLocalArguments.data(), Record.mLocalArguments.size());
					Payload += Record.mLocalArguments.size();
				}
				if (Record.mGeometry)
				{
					const uint64_t Address = GetAccelStructDeviceAddress(Record.mGeometry);
					std::memcpy(Payload, &Address, sizeof(Address));
					Payload += sizeof(Address);
				}
				if (Record.mUserData || Record.mGeometrySegment)
				{
					std::memcpy(Payload, &Record.mUserData, sizeof(Record.mUserData));
					Payload += sizeof(Record.mUserData);
					std::memcpy(Payload, &Record.mGeometrySegment, sizeof(Record.mGeometrySegment));
				}
				return {};
			};
			FArdaRHIStatus Status = Write(*Ray.front(), RayOffset);
			const auto WriteSection = [&Write, Stride](const auto& Records, uint64_t Offset)
			{
				FArdaRHIStatus Status;
				for (size_t Index = 0; Status && Index < Records.size(); ++Index)
				{
					Status = Write(*Records[Index], Offset + Index * Stride);
				}
				return Status;
			};
			if (Status)
			{
				Status = WriteSection(Miss, MissOffset);
			}
			if (Status)
			{
				Status = WriteSection(Hit, HitOffset);
			}
			if (Status)
			{
				Status = WriteSection(Callable, CallableOffset);
			}
			mContext->mDevice.unmapMemory(Storage->mMemory);
			Storage->mMapped = nullptr;
			if (!Status)
			{
				return Status;
			}
			const uint64_t Address = mContext->mDevice.getBufferAddress(vk::BufferDeviceAddressInfo(Storage->mBuffer));
			Storage->mRayGeneration = vk::StridedDeviceAddressRegionKHR(Address + RayOffset, Stride, Stride);
			Storage->mMiss = Miss.empty()
			    ? vk::StridedDeviceAddressRegionKHR{}
			    : vk::StridedDeviceAddressRegionKHR{Address + MissOffset, Stride, Miss.size() * Stride};
			Storage->mHit = Hit.empty()
			    ? vk::StridedDeviceAddressRegionKHR{}
			    : vk::StridedDeviceAddressRegionKHR{Address + HitOffset, Stride, Hit.size() * Stride};
			Storage->mCallable = Callable.empty()
			    ? vk::StridedDeviceAddressRegionKHR{}
			    : vk::StridedDeviceAddressRegionKHR{Address + CallableOffset, Stride, Callable.size() * Stride};
			Table->mStorage = eastl::move(Storage);
			return {};
		}
		catch (const vk::SystemError& Error)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what());
		}
	}

	FArdaRHIStatus FArdaVulkanCommandList::SetAccelStructState(const FArdaProviderObjectRef& Object,
	    EArdaRHIResourceState State)
	{
		auto* AccelStruct = As<FArdaVulkanAccelStruct>(Object);
		if (!AccelStruct->mAccelStruct)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "The Vulkan acceleration structure is invalid.");
		}
		EndRendering();
		const auto BothStages = vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
		    vk::PipelineStageFlagBits2::eRayTracingShaderKHR;
		EmitMemoryBarrier(mCommandBuffer,
		    BothStages,
		    vk::AccessFlagBits2::eAccelerationStructureWriteKHR | vk::AccessFlagBits2::eAccelerationStructureReadKHR,
		    BothStages,
		    HasAnyFlags(State, EArdaRHIResourceState::AccelStructWrite)
		        ? vk::AccessFlagBits2::eAccelerationStructureWriteKHR
		        : vk::AccessFlagBits2::eAccelerationStructureReadKHR);
		FArdaAccelStructTracking Tracking = ReadTrackedAccelStructState(mAccelStructStates, AccelStruct);
		Tracking.mState = State;
		mAccelStructStates[AccelStruct] = Tracking;
		Retain(Object);
		return {};
	}

	TArdaRHIResult<FArdaRHINativeResourceState> FArdaVulkanCommandList::QueryAccelStructState(
	    const FArdaProviderObjectRef& Object) const
	{
		auto* AccelStruct = As<FArdaVulkanAccelStruct>(Object);
		if (!AccelStruct->mAccelStruct)
		{
			return Fail<FArdaRHINativeResourceState>(FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "The Vulkan acceleration-structure query is invalid."));
		}
		const FArdaAccelStructTracking Tracking = ReadTrackedAccelStructState(mAccelStructStates, AccelStruct);
		FArdaRHINativeResourceState Snapshot;
		Snapshot.mState = Tracking.mState;
		Snapshot.mNativeType = EArdaRHINativeResourceType::VulkanAccelerationStructure;
		Snapshot.mPipelineStageMask = VulkanStageMask(vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR |
		    vk::PipelineStageFlagBits2::eRayTracingShaderKHR);
		Snapshot.mAccessMask = VulkanAccessMask(HasAnyFlags(Tracking.mState, EArdaRHIResourceState::AccelStructWrite)
		        ? vk::AccessFlagBits2::eAccelerationStructureWriteKHR
		        : vk::AccessFlagBits2::eAccelerationStructureReadKHR);
		Snapshot.mbKnown = true;
		Snapshot.mbNativeCompatible = HasAnyFlags(Tracking.mState, EArdaRHIResourceState::AccelStructRead) ||
		    HasAnyFlags(Tracking.mState, EArdaRHIResourceState::AccelStructWrite);
		return {Snapshot, {}};
	}

	TArdaRHIResult<FArdaRHINativeResourceState> FArdaVulkanCommandList::QueryOpacityMicromapState(
	    const FArdaProviderObjectRef& Object) const
	{
		auto* Micromap = As<FArdaVulkanOpacityMicromap>(Object);
		const FArdaAccelStructTracking Tracking = ReadTrackedAccelStructState(mOpacityMicromapStates, Micromap);
		const FArdaVulkanSyncState Sync = ToVulkanSyncState(Tracking.mState);
		FArdaRHINativeResourceState Snapshot;
		Snapshot.mState = Tracking.mState;
		Snapshot.mNativeType = EArdaRHINativeResourceType::VulkanOpacityMicromap;
		Snapshot.mPipelineStageMask = VulkanStageMask(Sync.mStages);
		Snapshot.mAccessMask = VulkanAccessMask(Sync.mAccess);
		Snapshot.mbKnown = true;
		Snapshot.mbNativeCompatible = HasAnyFlags(Tracking.mState, EArdaRHIResourceState::OpacityMicromapWrite) ||
		    HasAnyFlags(Tracking.mState, EArdaRHIResourceState::OpacityMicromapBuildInput);
		return {Snapshot, {}};
	}

	FArdaRHIStatus FArdaVulkanCommandList::SetRayTracingState(const FArdaProviderRayTracingState& State)
	{
		return BindRayTracingState(State, As<FArdaVulkanShaderTable>(State.mShaderTable)->mStorage);
	}

	FArdaRHIStatus FArdaVulkanCommandList::BindRayTracingState(const FArdaProviderRayTracingState& State,
	    const eastl::shared_ptr<FArdaVulkanShaderTableStorage>& Storage)
	{
		auto* Table = As<FArdaVulkanShaderTable>(State.mShaderTable);
		if (!Storage || !Storage->mRayGeneration.deviceAddress)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "The Vulkan ray-tracing shader table is incomplete.");
		}
		EndRendering();
		mCommandBuffer.bindPipeline(vk::PipelineBindPoint::eRayTracingKHR, Table->mPipeline->mPipeline);
		if (auto Status = BindSets(Table->mPipeline->mBindings, State.mBindings, vk::PipelineBindPoint::eRayTracingKHR);
		    !Status)
		{
			return Status;
		}
		Retain(State.mShaderTable);
		Retain(Storage);
		for (const auto& Binding : State.mBindings)
		{
			Retain(Binding);
		}
		mBoundRayTracing = Table->mPipeline;
		mBoundShaderTable = Storage.get();
		mBoundGraphics = nullptr;
		mBoundCompute = nullptr;
		mRestoreState = [this, State, Storage]
		{
			return BindRayTracingState(State, Storage);
		};
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::RecordAccelStructBuild(const FArdaProviderObjectRef& Object,
	    vk::AccelerationStructureBuildGeometryInfoKHR& Build,
	    const eastl::vector<vk::AccelerationStructureBuildRangeInfoKHR>& Ranges,
	    EArdaRHIAccelStructBuildFlags Flags)
	{
		auto* AccelStruct = As<FArdaVulkanAccelStruct>(Object);
		if (!AccelStruct->mAccelStruct)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "The Vulkan acceleration-structure build is invalid.");
		}
		const bool bUpdate = HasAnyFlags(Flags, EArdaRHIAccelStructBuildFlags::PerformUpdate);
		FArdaRHIBufferDesc ScratchDesc;
		ScratchDesc.mByteSize =
		    bUpdate ? AccelStruct->mRequirements.mUpdateScratchSize : AccelStruct->mRequirements.mBuildScratchSize;
		ScratchDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::AccelStructBuildInput;
		ScratchDesc.mInitialState = EArdaRHIResourceState::UnorderedAccess;
		ScratchDesc.mDebugName = "Vulkan AS scratch";
		auto ScratchObject = AllocateInternalBuffer(ScratchDesc);
		if (!ScratchObject)
		{
			return ScratchObject.mStatus;
		}
		auto* Scratch = AsOrNull<FArdaVulkanBuffer>(ScratchObject.mValue);
		Build.flags = ToVulkanBuildFlags(AccelStruct->mDesc.mBuildFlags | Flags);
		Build.mode =
		    bUpdate ? vk::BuildAccelerationStructureModeKHR::eUpdate : vk::BuildAccelerationStructureModeKHR::eBuild;
		Build.srcAccelerationStructure = bUpdate ? AccelStruct->mAccelStruct : vk::AccelerationStructureKHR{};
		Build.dstAccelerationStructure = AccelStruct->mAccelStruct;
		Build.scratchData.deviceAddress =
		    mDevice.GetContext()->mDevice.getBufferAddress(vk::BufferDeviceAddressInfo(Scratch->mBuffer));
		const vk::AccelerationStructureBuildRangeInfoKHR* RangePointer = Ranges.data();
		EndRendering();
		mCommandBuffer.buildAccelerationStructuresKHR(1, &Build, &RangePointer);
		if (auto Status = RestoreInternalBufferState(ScratchObject.mValue,
		        ScratchDesc,
		        vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
		        vk::AccessFlagBits2::eAccelerationStructureReadKHR |
		            vk::AccessFlagBits2::eAccelerationStructureWriteKHR);
		    !Status)
		{
			return Status;
		}
		EmitMemoryBarrier(mCommandBuffer,
		    vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
		    vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
		    vk::PipelineStageFlagBits2::eRayTracingShaderKHR |
		        vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
		    vk::AccessFlagBits2::eAccelerationStructureReadKHR);
		if (AccelStruct->mQueryPool)
		{
			mCommandBuffer.resetQueryPool(AccelStruct->mQueryPool, 0, 1);
			mCommandBuffer.writeAccelerationStructuresPropertiesKHR(1,
			    &AccelStruct->mAccelStruct,
			    vk::QueryType::eAccelerationStructureCompactedSizeKHR,
			    AccelStruct->mQueryPool,
			    0);
			AccelStruct->mbCompactedSizePending = true;
		}
		Retain(Object);
		Retain(ScratchObject.mValue);
		mAccelStructStates[AccelStruct] = {EArdaRHIResourceState::AccelStructRead,
		    bUpdate ? EArdaRHIAccelStructBuildState::Updated : EArdaRHIAccelStructBuildState::Built,
		    true};
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::BuildOpacityMicromap(const FArdaProviderObjectRef& Object)
	{
		auto* Micromap = As<FArdaVulkanOpacityMicromap>(Object);
		auto* Input = AsOrNull<FArdaVulkanBuffer>(Micromap->mInputBuffer);
		auto* Triangles = AsOrNull<FArdaVulkanBuffer>(Micromap->mTriangleBuffer);
		if (!Input || !Triangles || !Input->mBuffer || !Triangles->mBuffer)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "The Vulkan opacity-micromap input buffers are invalid.");
		}

		FArdaRHIBufferDesc ScratchDesc;
		ScratchDesc.mByteSize = Micromap->mBuildScratchSize;
		ScratchDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		ScratchDesc.mInitialState = EArdaRHIResourceState::UnorderedAccess;
		ScratchDesc.mDebugName = "Vulkan opacity micromap scratch";
		auto ScratchObject = AllocateInternalBuffer(ScratchDesc);
		if (!ScratchObject)
		{
			return ScratchObject.mStatus;
		}
		auto* Scratch = AsOrNull<FArdaVulkanBuffer>(ScratchObject.mValue);

		const auto BufferAddress = [this](FArdaVulkanBuffer& Buffer)
		{
			return mDevice.GetContext()->mDevice.getBufferAddress(vk::BufferDeviceAddressInfo(Buffer.mBuffer));
		};
		vk::MicromapBuildInfoEXT Build;
		Build.type = vk::MicromapTypeEXT::eOpacityMicromap;
		Build.flags = ToVulkanMicromapBuildFlags(Micromap->mDesc.mFlags);
		Build.mode = vk::BuildMicromapModeEXT::eBuild;
		Build.dstMicromap = Micromap->mMicromap;
		Build.usageCountsCount = static_cast<uint32_t>(Micromap->mUsageCounts.size());
		Build.pUsageCounts = Micromap->mUsageCounts.data();
		Build.data.deviceAddress = BufferAddress(*Input) + Micromap->mDesc.mInputBufferOffset;
		Build.scratchData.deviceAddress = BufferAddress(*Scratch);
		Build.triangleArray.deviceAddress = BufferAddress(*Triangles) + Micromap->mDesc.mPerMicromapDescBufferOffset;
		Build.triangleArrayStride = sizeof(vk::MicromapTriangleEXT);
		EndRendering();
		mCommandBuffer.buildMicromapsEXT(1, &Build);
		if (auto Status = RestoreInternalBufferState(ScratchObject.mValue,
		        ScratchDesc,
		        vk::PipelineStageFlagBits2::eMicromapBuildEXT,
		        vk::AccessFlagBits2::eMicromapReadEXT | vk::AccessFlagBits2::eMicromapWriteEXT);
		    !Status)
		{
			return Status;
		}

		EmitMemoryBarrier(mCommandBuffer,
		    vk::PipelineStageFlagBits2::eMicromapBuildEXT,
		    vk::AccessFlagBits2::eMicromapWriteEXT,
		    vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR | vk::PipelineStageFlagBits2::eMicromapBuildEXT,
		    vk::AccessFlagBits2::eMicromapReadEXT);
		if (Micromap->mQueryPool)
		{
			mCommandBuffer.resetQueryPool(Micromap->mQueryPool, 0, 1);
			mCommandBuffer.writeMicromapsPropertiesEXT(1,
			    &Micromap->mMicromap,
			    vk::QueryType::eMicromapCompactedSizeEXT,
			    Micromap->mQueryPool,
			    0);
			Micromap->mbCompactedSizePending = true;
		}
		Retain(Object);
		Retain(ScratchObject.mValue);
		Retain(Micromap->mInputBuffer);
		Retain(Micromap->mTriangleBuffer);
		mOpacityMicromapStates[Micromap] = {EArdaRHIResourceState::OpacityMicromapBuildInput,
		    EArdaRHIAccelStructBuildState::Built,
		    true};
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::CompactOpacityMicromap(const FArdaProviderObjectRef& DestinationObject,
	    const FArdaProviderObjectRef& SourceObject)
	{
		auto* Destination = As<FArdaVulkanOpacityMicromap>(DestinationObject);
		auto* Source = As<FArdaVulkanOpacityMicromap>(SourceObject);
		EndRendering();
		vk::CopyMicromapInfoEXT Copy;
		Copy.src = Source->mMicromap;
		Copy.dst = Destination->mMicromap;
		Copy.mode = vk::CopyMicromapModeEXT::eCompact;
		mCommandBuffer.copyMicromapEXT(Copy);
		EmitMemoryBarrier(mCommandBuffer,
		    vk::PipelineStageFlagBits2::eMicromapBuildEXT,
		    vk::AccessFlagBits2::eMicromapWriteEXT,
		    vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR | vk::PipelineStageFlagBits2::eMicromapBuildEXT,
		    vk::AccessFlagBits2::eMicromapReadEXT);
		Retain(DestinationObject);
		Retain(SourceObject);
		mOpacityMicromapStates[Destination] = {EArdaRHIResourceState::OpacityMicromapBuildInput,
		    EArdaRHIAccelStructBuildState::Compacted,
		    true};
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::BuildBottomLevelAccelStruct(const FArdaProviderObjectRef& Object,
	    const eastl::vector<FArdaProviderRayTracingGeometry>& Geometries,
	    EArdaRHIAccelStructBuildFlags Flags)
	{
		FArdaVulkanBlasGeometryBatch Batch;
		if (auto Status = Batch.Initialize(mDevice.GetContext()->mDevice, Geometries); !Status)
		{
			return Status;
		}
		const auto& Native = Batch.mGeometries;
		eastl::vector<vk::AccelerationStructureBuildRangeInfoKHR> Ranges;
		Ranges.reserve(Batch.mPrimitiveCounts.size());
		for (uint32_t Count : Batch.mPrimitiveCounts)
		{
			vk::AccelerationStructureBuildRangeInfoKHR Range;
			Range.primitiveCount = Count;
			Ranges.push_back(Range);
		}
		for (const auto& Source : Geometries)
		{
			Retain(Source.mVertexOrAABBBuffer);
			if (Source.mDesc.mType != EArdaRHIRayTracingGeometryType::Triangles)
			{
				continue;
			}
			if (Source.mIndexBuffer)
			{
				Retain(Source.mIndexBuffer);
			}
			if (Source.mOpacityMicromap)
			{
				// Conversion has checked native types; only execution requires built micromaps.
				auto* Micromap = As<FArdaVulkanOpacityMicromap>(Source.mOpacityMicromap);
				if (ReadTrackedAccelStructState(mOpacityMicromapStates, Micromap).mBuildState ==
				    EArdaRHIAccelStructBuildState::Unbuilt)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
					    "A Vulkan BLAS opacity micromap must be built before it is consumed.");
				}
				Retain(Source.mOpacityMicromap);
				if (Source.mOpacityMicromapIndexBuffer)
				{
					Retain(Source.mOpacityMicromapIndexBuffer);
				}
			}
		}
		vk::AccelerationStructureBuildGeometryInfoKHR Build;
		Build.type = vk::AccelerationStructureTypeKHR::eBottomLevel;
		Build.geometryCount = static_cast<uint32_t>(Native.size());
		Build.pGeometries = Native.data();
		return RecordAccelStructBuild(Object, Build, Ranges, Flags);
	}

	FArdaRHIStatus FArdaVulkanCommandList::BuildTopLevelAccelStruct(const FArdaProviderObjectRef& Object,
	    const eastl::vector<FArdaProviderRayTracingInstance>& Instances,
	    EArdaRHIAccelStructBuildFlags Flags)
	{
		FArdaRHIBufferDesc BufferDesc;
		BufferDesc.mByteSize = eastl::max<uint64_t>(1, Instances.size() * sizeof(vk::AccelerationStructureInstanceKHR));
		BufferDesc.mUsage = EArdaRHIBufferUsage::AccelStructBuildInput;
		BufferDesc.mCpuAccess = EArdaRHICpuAccess::Write;
		BufferDesc.mInitialState = EArdaRHIResourceState::Common;
		BufferDesc.mDebugName = "Vulkan TLAS instances";
		auto InstanceObject = AllocateInternalBuffer(BufferDesc);
		if (!InstanceObject)
		{
			return InstanceObject.mStatus;
		}
		auto* Buffer = AsOrNull<FArdaVulkanBuffer>(InstanceObject.mValue);
		void* Mapped = nullptr;
		if (!Instances.empty())
		{
			auto Mapping = mDevice.MapBuffer(InstanceObject.mValue, 0, static_cast<size_t>(BufferDesc.mByteSize));
			if (!Mapping)
			{
				return Mapping.mStatus;
			}
			Mapped = Mapping.mValue;
			auto* Output = static_cast<vk::AccelerationStructureInstanceKHR*>(Mapped);
			for (size_t Index = 0; Index < Instances.size(); ++Index)
			{
				const auto& Instance = Instances[Index];
				auto* BottomLevel = As<FArdaVulkanAccelStruct>(Instance.mBottomLevelAccelStruct);
				if (!BottomLevel->mAccelStruct)
				{
					mDevice.UnmapBuffer(InstanceObject.mValue);
					return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
					    "A Vulkan TLAS instance BLAS is invalid.");
				}
				vk::TransformMatrixKHR Transform;
				std::memcpy(&Transform.matrix[0][0], Instance.mTransform, sizeof(Instance.mTransform));
				Output[Index] = vk::AccelerationStructureInstanceKHR(Transform,
				    Instance.mInstanceID & 0xffffffu,
				    Instance.mInstanceMask & 0xffu,
				    Instance.mInstanceContributionToHitGroupIndex & 0xffffffu,
				    vk::GeometryInstanceFlagsKHR(Instance.mFlags),
				    mDevice.GetAccelStructDeviceAddress(Instance.mBottomLevelAccelStruct));
				Retain(Instance.mBottomLevelAccelStruct);
			}
			mDevice.UnmapBuffer(InstanceObject.mValue);
		}
		const uint64_t Address =
		    mDevice.GetContext()->mDevice.getBufferAddress(vk::BufferDeviceAddressInfo(Buffer->mBuffer));
		vk::AccelerationStructureGeometryInstancesDataKHR InstanceData;
		InstanceData.arrayOfPointers = false;
		InstanceData.data.deviceAddress = Address;
		vk::AccelerationStructureGeometryKHR Geometry;
		Geometry.geometryType = vk::GeometryTypeKHR::eInstances;
		Geometry.geometry.instances = InstanceData;
		vk::AccelerationStructureBuildRangeInfoKHR Range;
		Range.primitiveCount = static_cast<uint32_t>(Instances.size());
		vk::AccelerationStructureBuildGeometryInfoKHR Build;
		Build.type = vk::AccelerationStructureTypeKHR::eTopLevel;
		Build.geometryCount = 1;
		Build.pGeometries = &Geometry;
		const eastl::vector<vk::AccelerationStructureBuildRangeInfoKHR> Ranges{Range};
		const FArdaRHIStatus Status = RecordAccelStructBuild(Object, Build, Ranges, Flags);
		if (Status)
		{
			return RestoreInternalBufferState(InstanceObject.mValue,
			    BufferDesc,
			    vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
			    vk::AccessFlagBits2::eShaderRead);
		}
		return Status;
	}

	FArdaRHIStatus FArdaVulkanCommandList::BuildTopLevelAccelStructFromBuffer(const FArdaProviderObjectRef& Object,
	    const FArdaProviderObjectRef& InstanceObject,
	    uint64_t Offset,
	    size_t InstanceCount,
	    EArdaRHIAccelStructBuildFlags Flags)
	{
		auto* Buffer = As<FArdaVulkanBuffer>(InstanceObject);
		if (!Buffer->mBuffer)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "The Vulkan TLAS instance buffer is invalid.");
		}
		const uint64_t Address =
		    mDevice.GetContext()->mDevice.getBufferAddress(vk::BufferDeviceAddressInfo(Buffer->mBuffer)) + Offset;
		vk::AccelerationStructureGeometryInstancesDataKHR InstanceData;
		InstanceData.arrayOfPointers = false;
		InstanceData.data.deviceAddress = Address;
		vk::AccelerationStructureGeometryKHR Geometry;
		Geometry.geometryType = vk::GeometryTypeKHR::eInstances;
		Geometry.geometry.instances = InstanceData;
		vk::AccelerationStructureBuildRangeInfoKHR Range;
		Range.primitiveCount = static_cast<uint32_t>(InstanceCount);
		vk::AccelerationStructureBuildGeometryInfoKHR Build;
		Build.type = vk::AccelerationStructureTypeKHR::eTopLevel;
		Build.geometryCount = 1;
		Build.pGeometries = &Geometry;
		const eastl::vector<vk::AccelerationStructureBuildRangeInfoKHR> Ranges{Range};
		Retain(InstanceObject);
		return RecordAccelStructBuild(Object, Build, Ranges, Flags);
	}

	FArdaRHIStatus FArdaVulkanCommandList::CopyAccelStruct(const FArdaProviderObjectRef& DestinationObject,
	    const FArdaProviderObjectRef& SourceObject)
	{
		return RecordAccelStructCopy(DestinationObject, SourceObject, vk::CopyAccelerationStructureModeKHR::eClone);
	}

	FArdaRHIStatus FArdaVulkanCommandList::CompactAccelStruct(const FArdaProviderObjectRef& DestinationObject,
	    const FArdaProviderObjectRef& SourceObject)
	{
		return RecordAccelStructCopy(DestinationObject, SourceObject, vk::CopyAccelerationStructureModeKHR::eCompact);
	}

	FArdaRHIStatus FArdaVulkanCommandList::RecordAccelStructCopy(const FArdaProviderObjectRef& DestinationObject,
	    const FArdaProviderObjectRef& SourceObject,
	    vk::CopyAccelerationStructureModeKHR Mode)
	{
		auto* Destination = As<FArdaVulkanAccelStruct>(DestinationObject);
		auto* Source = As<FArdaVulkanAccelStruct>(SourceObject);
		if (!Destination->mAccelStruct || !Source->mAccelStruct)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "The Vulkan AS copy resources are invalid.");
		}
		EndRendering();
		vk::CopyAccelerationStructureInfoKHR Copy;
		Copy.src = Source->mAccelStruct;
		Copy.dst = Destination->mAccelStruct;
		Copy.mode = Mode;
		mCommandBuffer.copyAccelerationStructureKHR(Copy);
		EmitMemoryBarrier(mCommandBuffer,
		    vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR,
		    vk::AccessFlagBits2::eAccelerationStructureWriteKHR,
		    vk::PipelineStageFlagBits2::eAllCommands,
		    vk::AccessFlagBits2::eAccelerationStructureReadKHR | vk::AccessFlagBits2::eAccelerationStructureWriteKHR);
		if (Destination->mQueryPool)
		{
			mCommandBuffer.resetQueryPool(Destination->mQueryPool, 0, 1);
			mCommandBuffer.writeAccelerationStructuresPropertiesKHR(1,
			    &Destination->mAccelStruct,
			    vk::QueryType::eAccelerationStructureCompactedSizeKHR,
			    Destination->mQueryPool,
			    0);
			Destination->mbCompactedSizePending = true;
		}
		Retain(DestinationObject);
		Retain(SourceObject);
		const auto BuildState = Mode == vk::CopyAccelerationStructureModeKHR::eClone
		    ? ReadTrackedAccelStructState(mAccelStructStates, Source).mBuildState
		    : EArdaRHIAccelStructBuildState::Compacted;
		mAccelStructStates[Destination] = {EArdaRHIResourceState::AccelStructRead, BuildState, true};
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::DispatchRays(uint32_t Width, uint32_t Height, uint32_t Depth)
	{
		if (!mBoundShaderTable)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A Vulkan shader table must be bound before ray dispatch.");
		}
		const auto* Storage = mBoundShaderTable;
		mCommandBuffer.traceRaysKHR(&Storage->mRayGeneration,
		    &Storage->mMiss,
		    &Storage->mHit,
		    &Storage->mCallable,
		    Width,
		    Height,
		    Depth);
		return {};
	}

	FArdaRHIStatus FArdaVulkanCommandList::DispatchRaysIndirect(const FArdaProviderObjectRef& Arguments,
	    uint64_t Offset)
	{
		if (!mBoundShaderTable)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A Vulkan shader table must be bound before indirect ray dispatch.");
		}
		auto* Buffer = As<FArdaVulkanBuffer>(Arguments);
		if (!Buffer->mBuffer)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "The Vulkan indirect ray buffer is invalid.");
		}
		const uint64_t Address =
		    mDevice.GetContext()->mDevice.getBufferAddress(vk::BufferDeviceAddressInfo(Buffer->mBuffer)) + Offset;
		const auto* Storage = mBoundShaderTable;
		mCommandBuffer.traceRaysIndirectKHR(&Storage->mRayGeneration,
		    &Storage->mMiss,
		    &Storage->mHit,
		    &Storage->mCallable,
		    Address);
		Retain(Arguments);
		return {};
	}
}

#include "ArdaD3D12Internal.h"

namespace arda::d3d12_detail
{
	FArdaRHIStatus BuildD3D12GeometryDescriptions(const eastl::vector<FArdaProviderRayTracingGeometry>& Geometries,
	    eastl::vector<D3D12_RAYTRACING_GEOMETRY_DESC>& NativeGeometries)
	{
		NativeGeometries.reserve(Geometries.size());
		for (const auto& Geometry : Geometries)
		{
			D3D12_RAYTRACING_GEOMETRY_DESC Native{};
			Native.Flags = ToD3D12GeometryFlags(Geometry.mDesc.mFlags);
			auto* Vertex = As<FArdaD3D12Buffer>(Geometry.mVertexOrAABBBuffer);
			if (!Vertex->mResource)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "A D3D12 BLAS geometry buffer is invalid.");
			}
			if (Geometry.mDesc.mType == EArdaRHIRayTracingGeometryType::Triangles)
			{
				Native.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
				Native.Triangles.VertexBuffer.StartAddress =
				    Vertex->mResource->GetGPUVirtualAddress() + Geometry.mDesc.mVertexOrAABBOffset;
				Native.Triangles.VertexBuffer.StrideInBytes = Geometry.mDesc.mStride;
				Native.Triangles.VertexCount = Geometry.mDesc.mVertexOrAABBCount;
				Native.Triangles.VertexFormat = ToDxgi(Geometry.mDesc.mVertexFormat);
				if (Geometry.mIndexBuffer)
				{
					auto* Index = As<FArdaD3D12Buffer>(Geometry.mIndexBuffer);
					if (!Index->mResource)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
						    "A D3D12 BLAS index buffer is invalid.");
					}
					Native.Triangles.IndexBuffer =
					    Index->mResource->GetGPUVirtualAddress() + Geometry.mDesc.mIndexOffset;
					Native.Triangles.IndexCount = Geometry.mDesc.mIndexCount;
					Native.Triangles.IndexFormat = ToDxgi(Geometry.mDesc.mIndexFormat);
				}
			}
			else
			{
				Native.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_PROCEDURAL_PRIMITIVE_AABBS;
				Native.AABBs.AABBCount = Geometry.mDesc.mVertexOrAABBCount;
				Native.AABBs.AABBs.StartAddress =
				    Vertex->mResource->GetGPUVirtualAddress() + Geometry.mDesc.mVertexOrAABBOffset;
				Native.AABBs.AABBs.StrideInBytes = Geometry.mDesc.mStride;
			}
			NativeGeometries.push_back(Native);
		}
		return {};
	}

	TArdaRHIResult<FArdaRHIAccelStructMemoryRequirements> FArdaD3D12ProviderDevice::
	    GetAccelStructBuildMemoryRequirements(const FArdaRHIAccelStructDesc& Desc,
	        const eastl::vector<FArdaProviderRayTracingGeometry>& Geometries)
	{
		ComPtr<ID3D12Device5> Device5;
		if (FAILED(mD3DDevice.As(&Device5)))
		{
			return Fail<FArdaRHIAccelStructMemoryRequirements>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "The D3D12 device does not expose DXR."));
		}
		eastl::vector<D3D12_RAYTRACING_GEOMETRY_DESC> NativeGeometries;
		if (auto Status = BuildD3D12GeometryDescriptions(Geometries, NativeGeometries); !Status)
		{
			return Fail<FArdaRHIAccelStructMemoryRequirements>(eastl::move(Status));
		}
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS Inputs{};
		Inputs.Type = Desc.mbTopLevel ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL
		                              : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
		Inputs.Flags = ToD3D12BuildFlags(Desc.mBuildFlags);
		Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
		Inputs.NumDescs = Desc.mbTopLevel ? static_cast<UINT>(Desc.mTopLevelMaxInstances)
		                                  : static_cast<UINT>(NativeGeometries.size());
		Inputs.pGeometryDescs = Desc.mbTopLevel ? nullptr : NativeGeometries.data();
		D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO Info{};
		Device5->GetRaytracingAccelerationStructurePrebuildInfo(&Inputs, &Info);
		if (!Info.ResultDataMaxSizeInBytes)
		{
			return Fail<FArdaRHIAccelStructMemoryRequirements>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "D3D12 rejected the acceleration-structure build description."));
		}
		FArdaRHIAccelStructMemoryRequirements Result;
		Result.mResultSize = Desc.mResultSizeOverride ? Desc.mResultSizeOverride : Info.ResultDataMaxSizeInBytes;
		Result.mBuildScratchSize = Info.ScratchDataSizeInBytes;
		Result.mUpdateScratchSize = Info.UpdateScratchDataSizeInBytes;
		Result.mResultAlignment = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT;
		Result.mScratchAlignment = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT;
		return {Result, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateAccelStruct(const FArdaRHIAccelStructDesc& Desc,
	    const FArdaRHIAccelStructMemoryRequirements& Requirements)
	{
		auto AccelStruct = eastl::make_shared<FArdaD3D12AccelStruct>();
		AccelStruct->mDesc = Desc;
		AccelStruct->mRequirements = Requirements;
		if (Desc.mbVirtual)
		{
			return {AccelStruct, {}};
		}
		auto Resource = CreateD3D12BufferResource(mD3DDevice.Get(),
		    Requirements.mResultSize,
		    D3D12_HEAP_TYPE_DEFAULT,
		    D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
		    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
		if (!Resource)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Resource.mStatus));
		}
		AccelStruct->mResource = eastl::move(Resource.mValue);
		if (HasAnyFlags(Desc.mBuildFlags, EArdaRHIAccelStructBuildFlags::AllowCompaction))
		{
			auto Gpu = CreateD3D12BufferResource(mD3DDevice.Get(),
			    sizeof(uint64_t),
			    D3D12_HEAP_TYPE_DEFAULT,
			    D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
			    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
			if (!Gpu)
			{
				return Fail<FArdaProviderObjectRef>(Gpu.mStatus);
			}
			auto Readback = CreateD3D12BufferResource(mD3DDevice.Get(),
			    sizeof(uint64_t),
			    D3D12_HEAP_TYPE_READBACK,
			    D3D12_RESOURCE_STATE_COPY_DEST);
			if (!Readback)
			{
				return Fail<FArdaProviderObjectRef>(Readback.mStatus);
			}
			AccelStruct->mCompactedSizeGpu = eastl::move(Gpu.mValue);
			AccelStruct->mCompactedSizeReadback = eastl::move(Readback.mValue);
		}
		uint64_t RetainedBytes = 0;
		for (ID3D12Resource* Storage : {AccelStruct->mResource.Get(),
		         AccelStruct->mCompactedSizeGpu.Get(),
		         AccelStruct->mCompactedSizeReadback.Get()})
		{
			if (Storage)
			{
				const auto StorageDesc = Storage->GetDesc();
				const auto Allocation = mD3DDevice->GetResourceAllocationInfo(0, 1, &StorageDesc);
				if (Allocation.SizeInBytes == UINT64_MAX || RetainedBytes > UINT64_MAX - Allocation.SizeInBytes)
				{
					return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
					    "Invalid D3D12 AS retained allocation size."));
				}
				RetainedBytes += Allocation.SizeInBytes;
			}
		}
		AccelStruct->mMemoryAllocationInfo = {AccelStruct->GetIdentity(), RetainedBytes, true};

		return {AccelStruct, {}};
	}

	uint64_t FArdaD3D12ProviderDevice::GetAccelStructDeviceAddress(const FArdaProviderObjectRef& Object) const noexcept
	{
		auto* AccelStruct = AsOrNull<FArdaD3D12AccelStruct>(Object);
		return AccelStruct && AccelStruct->mResource ? AccelStruct->mResource->GetGPUVirtualAddress() : 0;
	}

	TArdaRHIResult<uint64_t> FArdaD3D12ProviderDevice::GetAccelStructCompactedSize(const FArdaProviderObjectRef& Object)
	{
		auto* AccelStruct = As<FArdaD3D12AccelStruct>(Object);
		if (!AccelStruct->mCompactedSizeReadback)
		{
			return Fail<uint64_t>(FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "The D3D12 acceleration structure has no compacted-size query."));
		}
		if (auto Status = WaitForIdle(); !Status)
		{
			return Fail<uint64_t>(Status);
		}
		void* Mapped = nullptr;
		D3D12_RANGE Range{0, sizeof(uint64_t)};
		ARDA_D3D12_TRY_RET(uint64_t,
		    AccelStruct->mCompactedSizeReadback->Map(0, &Range, &Mapped),
		    "Failed to map D3D12 compacted-size readback.");
		const uint64_t Size = *static_cast<const uint64_t*>(Mapped);
		D3D12_RANGE Written{0, 0};
		AccelStruct->mCompactedSizeReadback->Unmap(0, &Written);
		if (!Size)
		{
			return Fail<uint64_t>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "The D3D12 compacted-size query has not completed."));
		}
		return {Size, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateRayTracingPipeline(
	    const FArdaProviderRayTracingPipelineCreateInfo& Info)
	{
		if (!mCapabilities.mRayTracing.mbPipelineShaders)
		{
			return Fail<FArdaProviderObjectRef>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "D3D12 ray tracing is unsupported by this device."));
		}
		ComPtr<ID3D12Device5> Device5;
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    mD3DDevice.As(&Device5),
		    "The D3D12 device cannot create ray-tracing state objects.");

		auto Pipeline = eastl::make_shared<FArdaD3D12RayTracingPipeline>();
		auto Root = CreateRootSignature(Info.mGlobalBindingLayouts,
		    Pipeline->mGlobalBindings.mLayoutItemCounts,
		    Pipeline->mGlobalBindings.mPushConstantRoots);
		if (!Root)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Root.mStatus));
		}
		Pipeline->mGlobalBindings.mRootSignature = eastl::move(Root.mValue);

		struct FArdaLibrary
		{
			std::wstring mExportName;
			std::wstring mSourceName;
			D3D12_EXPORT_DESC mExport{};
			D3D12_DXIL_LIBRARY_DESC mLibrary{};
		};

		std::vector<FArdaLibrary> Libraries;
		Libraries.reserve(Info.mShaders.size() + Info.mHitGroups.size() * 3u);
		const auto AddLibrary = [&Libraries](const FArdaProviderRayTracingShader& ShaderInfo) -> FArdaRHIStatus
		{
			if (!ShaderInfo.mShader)
			{
				return {};
			}
			auto* Shader = As<FArdaD3D12Shader>(ShaderInfo.mShader);
			FArdaLibrary Library;
			Library.mExportName.assign(ShaderInfo.mExportName.begin(), ShaderInfo.mExportName.end());
			Library.mSourceName.assign(ShaderInfo.mEntryPoint.begin(), ShaderInfo.mEntryPoint.end());
			Library.mLibrary.DXILLibrary = {Shader->mBytecode.data(), Shader->mBytecode.size()};
			Libraries.push_back(eastl::move(Library));
			return {};
		};
		for (const auto& ShaderInfo : Info.mShaders)
		{
			if (auto Status = AddLibrary(ShaderInfo); !Status)
			{
				return Fail<FArdaProviderObjectRef>(Status);
			}
		}
		for (const auto& Hit : Info.mHitGroups)
		{
			if (auto Status = AddLibrary(Hit.mClosestHit); !Status)
			{
				return Fail<FArdaProviderObjectRef>(Status);
			}
			if (auto Status = AddLibrary(Hit.mAnyHit); !Status)
			{
				return Fail<FArdaProviderObjectRef>(Status);
			}
			if (auto Status = AddLibrary(Hit.mIntersection); !Status)
			{
				return Fail<FArdaProviderObjectRef>(Status);
			}
		}
		for (FArdaLibrary& Library : Libraries)
		{
			Library.mExport.Name = Library.mExportName.c_str();
			Library.mExport.ExportToRename = Library.mSourceName.empty() || Library.mSourceName == Library.mExportName
			    ? nullptr
			    : Library.mSourceName.c_str();
			Library.mLibrary.NumExports = 1;
			Library.mLibrary.pExports = &Library.mExport;
		}

		struct FArdaHitGroup
		{
			std::wstring mExport;
			std::wstring mClosestHit;
			std::wstring mAnyHit;
			std::wstring mIntersection;
			D3D12_HIT_GROUP_DESC mDesc{};
		};

		std::vector<FArdaHitGroup> HitGroups;
		HitGroups.reserve(Info.mHitGroups.size());
		for (const auto& Hit : Info.mHitGroups)
		{
			FArdaHitGroup Native;
			Native.mExport.assign(Hit.mExportName.begin(), Hit.mExportName.end());
			Native.mClosestHit.assign(Hit.mClosestHit.mExportName.begin(), Hit.mClosestHit.mExportName.end());
			Native.mAnyHit.assign(Hit.mAnyHit.mExportName.begin(), Hit.mAnyHit.mExportName.end());
			Native.mIntersection.assign(Hit.mIntersection.mExportName.begin(), Hit.mIntersection.mExportName.end());
			HitGroups.push_back(eastl::move(Native));
		}
		for (size_t Index = 0; Index < HitGroups.size(); ++Index)
		{
			auto& Native = HitGroups[Index];
			const auto& Source = Info.mHitGroups[Index];
			Native.mDesc.HitGroupExport = Native.mExport.c_str();
			Native.mDesc.ClosestHitShaderImport = Native.mClosestHit.empty() ? nullptr : Native.mClosestHit.c_str();
			Native.mDesc.AnyHitShaderImport = Native.mAnyHit.empty() ? nullptr : Native.mAnyHit.c_str();
			Native.mDesc.IntersectionShaderImport =
			    Native.mIntersection.empty() ? nullptr : Native.mIntersection.c_str();
			Native.mDesc.Type = Source.mbProceduralPrimitive ? D3D12_HIT_GROUP_TYPE_PROCEDURAL_PRIMITIVE
			                                                 : D3D12_HIT_GROUP_TYPE_TRIANGLES;
		}

		D3D12_GLOBAL_ROOT_SIGNATURE GlobalRoot{Pipeline->mGlobalBindings.mRootSignature.Get()};
		D3D12_RAYTRACING_SHADER_CONFIG ShaderConfig{Info.mDesc.mMaxPayloadSize, Info.mDesc.mMaxAttributeSize};
		D3D12_RAYTRACING_PIPELINE_CONFIG PipelineConfig{Info.mDesc.mMaxRecursionDepth};

		struct FArdaLocalAssociation
		{
			std::wstring mExport;
			const wchar_t* mExportPointer = nullptr;
			D3D12_LOCAL_ROOT_SIGNATURE mRoot{};
			D3D12_SUBOBJECT_TO_EXPORTS_ASSOCIATION mAssociation{};
			size_t mRootSubobject = 0;
		};

		std::vector<FArdaLocalAssociation> LocalAssociations;
		LocalAssociations.reserve(Info.mShaders.size() + Info.mHitGroups.size());
		const auto AddLocalRoot = [this, &Pipeline, &LocalAssociations](const eastl::string& Export,
		                              const FArdaProviderObjectRef& Layout) -> FArdaRHIStatus
		{
			if (!Layout)
			{
				return {};
			}
			eastl::vector<FArdaProviderObjectRef> Layouts{Layout};
			eastl::vector<uint32_t> ItemCounts;
			eastl::vector<uint32_t> PushRoots;
			auto Root = CreateRootSignature(Layouts, ItemCounts, PushRoots, true);
			if (!Root)
			{
				return Root.mStatus;
			}
			Pipeline->mLocalRootSignatures.push_back(eastl::move(Root.mValue));
			FArdaLocalAssociation Association;
			Association.mExport.assign(Export.begin(), Export.end());
			Association.mRoot.pLocalRootSignature = Pipeline->mLocalRootSignatures.back().Get();
			LocalAssociations.push_back(eastl::move(Association));
			return {};
		};
		for (const auto& Shader : Info.mShaders)
		{
			if (auto Status = AddLocalRoot(Shader.mExportName, Shader.mLocalBindingLayout); !Status)
			{
				return Fail<FArdaProviderObjectRef>(Status);
			}
		}
		for (const auto& Hit : Info.mHitGroups)
		{
			if (auto Status = AddLocalRoot(Hit.mExportName, Hit.mLocalBindingLayout); !Status)
			{
				return Fail<FArdaProviderObjectRef>(Status);
			}
		}

		std::vector<D3D12_STATE_SUBOBJECT> Subobjects;
		Subobjects.reserve(Libraries.size() + HitGroups.size() + 3 + LocalAssociations.size() * 2);
		for (FArdaLibrary& Library : Libraries)
		{
			Subobjects.push_back({D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &Library.mLibrary});
		}
		for (FArdaHitGroup& HitGroup : HitGroups)
		{
			Subobjects.push_back({D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &HitGroup.mDesc});
		}
		Subobjects.push_back({D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE, &GlobalRoot});
		Subobjects.push_back({D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG, &ShaderConfig});
		Subobjects.push_back({D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG, &PipelineConfig});
		for (FArdaLocalAssociation& Local : LocalAssociations)
		{
			Local.mRootSubobject = Subobjects.size();
			Subobjects.push_back({D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE, &Local.mRoot});
		}
		for (FArdaLocalAssociation& Local : LocalAssociations)
		{
			Local.mExportPointer = Local.mExport.c_str();
			Local.mAssociation.pSubobjectToAssociate = &Subobjects[Local.mRootSubobject];
			Local.mAssociation.NumExports = 1;
			Local.mAssociation.pExports = &Local.mExportPointer;
			Subobjects.push_back({D3D12_STATE_SUBOBJECT_TYPE_SUBOBJECT_TO_EXPORTS_ASSOCIATION, &Local.mAssociation});
		}
		D3D12_STATE_OBJECT_DESC Desc{};
		Desc.Type = D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE;
		Desc.NumSubobjects = static_cast<UINT>(Subobjects.size());
		Desc.pSubobjects = Subobjects.data();
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    Device5->CreateStateObject(&Desc, IID_PPV_ARGS(&Pipeline->mStateObject)),
		    "Failed to create a D3D12 ray-tracing pipeline.");
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    Pipeline->mStateObject.As(&Pipeline->mProperties),
		    "Failed to query D3D12 ray-tracing pipeline properties.");
		return {Pipeline, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateWorkGraphPipeline(
	    const FArdaProviderWorkGraphPipelineCreateInfo& Info)
	{
		if (mCapabilities.mWorkGraphTier == EArdaRHIWorkGraphTier::None)
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "D3D12 work graphs are unsupported by this device."));
		}
		ComPtr<ID3D12Device5> Device5;
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    mD3DDevice.As(&Device5),
		    "The D3D12 device cannot create executable state objects.");
		auto Pipeline = eastl::make_shared<FArdaD3D12WorkGraph>();
		auto Root = CreateRootSignature(Info.mBindingLayouts,
		    Pipeline->mGlobalBindings.mLayoutItemCounts,
		    Pipeline->mGlobalBindings.mPushConstantRoots);
		if (!Root)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Root.mStatus));
		}
		Pipeline->mGlobalBindings.mRootSignature = eastl::move(Root.mValue);

		CD3DX12_STATE_OBJECT_DESC State(D3D12_STATE_OBJECT_TYPE_EXECUTABLE);
		for (const auto& ShaderObject : Info.mShaders)
		{
			auto* Shader = As<FArdaD3D12Shader>(ShaderObject);
			auto* Library = State.CreateSubobject<CD3DX12_DXIL_LIBRARY_SUBOBJECT>();
			D3D12_SHADER_BYTECODE Bytecode{Shader->mBytecode.data(), Shader->mBytecode.size()};
			Library->SetDXILLibrary(&Bytecode);
		}
		auto* RootSubobject = State.CreateSubobject<CD3DX12_GLOBAL_ROOT_SIGNATURE_SUBOBJECT>();
		RootSubobject->SetRootSignature(Pipeline->mGlobalBindings.mRootSignature.Get());
		const std::wstring ProgramName(Info.mDesc.mProgramName.begin(), Info.mDesc.mProgramName.end());
		const std::wstring Entrypoint(Info.mDesc.mEntryPoint.begin(), Info.mDesc.mEntryPoint.end());
		auto* WorkGraph = State.CreateSubobject<CD3DX12_WORK_GRAPH_SUBOBJECT>();
		WorkGraph->SetProgramName(ProgramName.c_str());
		WorkGraph->IncludeAllAvailableNodes();
		if (!Entrypoint.empty())
		{
			WorkGraph->AddEntrypoint({Entrypoint.c_str(), 0});
		}
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    Device5->CreateStateObject(State, IID_PPV_ARGS(&Pipeline->mStateObject)),
		    "Failed to create a D3D12 work-graph state object.");
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    Pipeline->mStateObject.As(&Pipeline->mStateProperties),
		    "Failed to query D3D12 work-graph program properties.");
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    Pipeline->mStateObject.As(&Pipeline->mWorkGraphProperties),
		    "Failed to query D3D12 work-graph topology properties.");
		Pipeline->mProgramIdentifier = Pipeline->mStateProperties->GetProgramIdentifier(ProgramName.c_str());
		const UINT GraphIndex = Pipeline->mWorkGraphProperties->GetWorkGraphIndex(ProgramName.c_str());
		if (GraphIndex == UINT_MAX)
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			    "The D3D12 state object did not expose the requested work graph."));
		}
		if (!Entrypoint.empty())
		{
			Pipeline->mEntrypointIndex =
			    Pipeline->mWorkGraphProperties->GetEntrypointIndex(GraphIndex, {Entrypoint.c_str(), 0});
		}
		Pipeline->mEntrypointRecordSize =
		    Pipeline->mWorkGraphProperties->GetEntrypointRecordSizeInBytes(GraphIndex, Pipeline->mEntrypointIndex);
		Pipeline->mWorkGraphProperties->GetWorkGraphMemoryRequirements(GraphIndex, &Pipeline->mMemoryRequirements);
		if (Pipeline->mMemoryRequirements.MaxSizeInBytes)
		{
			auto Backing = CreateD3D12BufferResource(mD3DDevice.Get(),
			    Pipeline->mMemoryRequirements.MaxSizeInBytes,
			    D3D12_HEAP_TYPE_DEFAULT,
			    D3D12_RESOURCE_STATE_COMMON,
			    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
			if (!Backing)
			{
				return Fail<FArdaProviderObjectRef>(eastl::move(Backing.mStatus));
			}
			Pipeline->mBackingMemory = eastl::move(Backing.mValue);
		}
		return {Pipeline, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateShaderTable(const FArdaProviderObjectRef& PipelineObject,
	    const FArdaRHIShaderTableDesc& Desc)
	{
		auto* Pipeline = As<FArdaD3D12RayTracingPipeline>(PipelineObject);
		auto Table = eastl::make_shared<FArdaD3D12ShaderTable>();
		Table->mPipelineObject = PipelineObject;
		Table->mPipeline = Pipeline;
		Table->mMaxEntries = Desc.mMaxEntries;
		Table->mMaxLocalArgumentBytes = Desc.mMaxLocalArgumentBytes;
		Table->mRecords.resize(Desc.mMaxEntries);
		return {Table, {}};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::RebuildShaderTable(FArdaD3D12ShaderTable& Table)
	{
		eastl::vector<const FArdaD3D12ShaderTable::FArdaRecord*> RayRecords;
		eastl::vector<const FArdaD3D12ShaderTable::FArdaRecord*> MissRecords;
		eastl::vector<const FArdaD3D12ShaderTable::FArdaRecord*> HitRecords;
		eastl::vector<const FArdaD3D12ShaderTable::FArdaRecord*> CallableRecords;
		for (const auto& Record : Table.mRecords)
		{
			if (!Record.mbWritten)
			{
				continue;
			}
			switch (Record.mType)
			{
			case EArdaRHIShaderTableRecordType::RayGeneration:
				RayRecords.push_back(&Record);
				break;
			case EArdaRHIShaderTableRecordType::Miss:
				MissRecords.push_back(&Record);
				break;
			case EArdaRHIShaderTableRecordType::HitGroup:
				HitRecords.push_back(&Record);
				break;
			case EArdaRHIShaderTableRecordType::Callable:
				CallableRecords.push_back(&Record);
				break;
			}
		}
		if (RayRecords.size() > 1)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "A D3D12 shader table may contain one ray-generation record.");
		}
		const uint32_t EntryCount =
		    static_cast<uint32_t>(RayRecords.size() + MissRecords.size() + HitRecords.size() + CallableRecords.size());
		if (EntryCount > Table.mMaxEntries)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "The D3D12 shader table exceeds its entry capacity.");
		}
		FArdaD3D12ShaderTable::FArdaGeneration Generation;
		if (!EntryCount)
		{
			Table.mGeneration = eastl::move(Generation);
			return {};
		}

		constexpr uint64_t IdentifierSize = D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES;
		const auto Align = [](uint64_t Value, uint64_t Alignment)
		{
			return (Value + Alignment - 1u) & ~(Alignment - 1u);
		};
		uint64_t MaxPayload = 0;
		for (const auto& Record : Table.mRecords)
		{
			if (!Record.mbWritten)
			{
				continue;
			}
			uint64_t Size = Record.mLocalArguments.size();
			if (auto* Bindings = AsOrNull<FArdaD3D12BindingSet>(Record.mBindings))
			{
				Size += Bindings->mTables.size() * sizeof(uint64_t);
			}
			if (Record.mGeometry)
			{
				Size += sizeof(uint64_t);
			}
			if (Record.mUserData || Record.mGeometrySegment)
			{
				Size += sizeof(uint32_t) * 2u;
			}
			MaxPayload = eastl::max(MaxPayload, Size);
		}
		const uint64_t RecordStride = Align(IdentifierSize + MaxPayload, D3D12_RAYTRACING_SHADER_RECORD_BYTE_ALIGNMENT);
		uint64_t Cursor = 0;
		const auto ReserveSection = [&](uint64_t Count) -> uint64_t
		{
			if (!Count)
			{
				return 0;
			}
			const uint64_t Offset = Align(Cursor, D3D12_RAYTRACING_SHADER_TABLE_BYTE_ALIGNMENT);
			Cursor = Offset + Count * RecordStride;
			return Offset;
		};
		const uint64_t RayCount = RayRecords.size();
		const uint64_t MissCount = MissRecords.size();
		const uint64_t HitCount = HitRecords.size();
		const uint64_t CallableCount = CallableRecords.size();
		const uint64_t RayOffset = ReserveSection(RayCount);
		const uint64_t MissOffset = ReserveSection(MissCount);
		const uint64_t HitOffset = ReserveSection(HitCount);
		const uint64_t CallableOffset = ReserveSection(CallableCount);

		auto Buffer = CreateD3D12BufferResource(mD3DDevice.Get(),
		    Cursor,
		    D3D12_HEAP_TYPE_UPLOAD,
		    D3D12_RESOURCE_STATE_GENERIC_READ);
		if (!Buffer)
		{
			return Buffer.mStatus;
		}
		Generation.mBuffer = eastl::move(Buffer.mValue);
		void* Mapped = nullptr;
		D3D12_RANGE ReadRange{0, 0};
		ARDA_D3D12_TRY(Generation.mBuffer->Map(0, &ReadRange, &Mapped), "Failed to map a D3D12 shader table.");
		std::memset(Mapped, 0, static_cast<size_t>(Cursor));
		const auto WriteRecord = [&](const eastl::string& Name,
		                             uint64_t Offset,
		                             const FArdaD3D12ShaderTable::FArdaRecord* Record = nullptr) -> FArdaRHIStatus
		{
			const std::wstring Wide(Name.begin(), Name.end());
			const void* Identifier = Table.mPipeline->mProperties->GetShaderIdentifier(Wide.c_str());
			if (!Identifier)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "A shader-table export is absent from the D3D12 pipeline.");
			}
			std::memcpy(static_cast<uint8_t*>(Mapped) + Offset, Identifier, IdentifierSize);
			if (Record)
			{
				uint8_t* Payload = static_cast<uint8_t*>(Mapped) + Offset + IdentifierSize;
				if (auto* Bindings = AsOrNull<FArdaD3D12BindingSet>(Record->mBindings))
				{
					Generation.mObjects.push_back(Record->mBindings);
					for (const auto& Descriptor : Bindings->mTables)
					{
						const uint64_t Handle = Descriptor.mGpu.ptr;
						std::memcpy(Payload, &Handle, sizeof(Handle));
						Payload += sizeof(Handle);
					}
				}
				if (!Record->mLocalArguments.empty())
				{
					std::memcpy(Payload, Record->mLocalArguments.data(), Record->mLocalArguments.size());
					Payload += Record->mLocalArguments.size();
				}
				if (auto* Geometry = AsOrNull<FArdaD3D12AccelStruct>(Record->mGeometry))
				{
					Generation.mObjects.push_back(Record->mGeometry);
					const uint64_t Address = Geometry->mResource ? Geometry->mResource->GetGPUVirtualAddress() : 0;
					std::memcpy(Payload, &Address, sizeof(Address));
					Payload += sizeof(Address);
				}
				if (Record->mUserData || Record->mGeometrySegment)
				{
					std::memcpy(Payload, &Record->mUserData, sizeof(Record->mUserData));
					Payload += sizeof(Record->mUserData);
					std::memcpy(Payload, &Record->mGeometrySegment, sizeof(Record->mGeometrySegment));
				}
			}
			return {};
		};
		FArdaRHIStatus Status;
		if (!RayRecords.empty())
		{
			Status = WriteRecord(RayRecords.front()->mExportName, RayOffset, RayRecords.front());
		}
		const auto WriteStructuredSection =
		    [&WriteRecord, RecordStride](const eastl::vector<const FArdaD3D12ShaderTable::FArdaRecord*>& Records,
		        uint64_t Offset) -> FArdaRHIStatus
		{
			for (size_t Index = 0; Index < Records.size(); ++Index)
			{
				if (auto ItemStatus =
				        WriteRecord(Records[Index]->mExportName, Offset + Index * RecordStride, Records[Index]);
				    !ItemStatus)
				{
					return ItemStatus;
				}
			}
			return {};
		};
		if (Status)
		{
			Status = WriteStructuredSection(MissRecords, MissOffset);
		}
		if (Status)
		{
			Status = WriteStructuredSection(HitRecords, HitOffset);
		}
		if (Status)
		{
			Status = WriteStructuredSection(CallableRecords, CallableOffset);
		}
		Generation.mBuffer->Unmap(0, nullptr);
		if (!Status)
		{
			return Status;
		}
		const D3D12_GPU_VIRTUAL_ADDRESS Address = Generation.mBuffer->GetGPUVirtualAddress();
		if (RayCount)
		{
			Generation.mRayGenerationRange = {Address + RayOffset, RecordStride};
		}
		if (MissCount)
		{
			Generation.mMissRange = {Address + MissOffset, MissCount * RecordStride, RecordStride};
		}
		if (HitCount)
		{
			Generation.mHitGroupRange = {Address + HitOffset, HitCount * RecordStride, RecordStride};
		}
		if (CallableCount)
		{
			Generation.mCallableRange = {Address + CallableOffset, CallableCount * RecordStride, RecordStride};
		}
		// Publish only complete storage; failed commits leave the previous generation usable.
		Table.mGeneration = eastl::move(Generation);
		return {};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::SetShaderTableRecord(const FArdaProviderObjectRef& TableObject,
	    const FArdaRHIShaderTableRecordDesc& Record,
	    const FArdaProviderObjectRef& LocalBindings,
	    const FArdaProviderObjectRef& Geometry)
	{
		auto* Table = As<FArdaD3D12ShaderTable>(TableObject);
		if (Record.mRecordIndex >= Table->mRecords.size())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "The D3D12 shader-table record is invalid.");
		}
		auto& Native = Table->mRecords[Record.mRecordIndex];
		Native.mbWritten = true;
		Native.mType = Record.mType;
		Native.mExportName = Record.mExportName;
		Native.mLocalArguments = Record.mLocalArguments;
		Native.mUserData = Record.mUserData;
		Native.mGeometrySegment = Record.mGeometrySegment;
		Native.mBindings = LocalBindings;
		Native.mGeometry = Geometry;
		return {};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::CommitShaderTable(const FArdaProviderObjectRef& TableObject)
	{
		auto* Table = As<FArdaD3D12ShaderTable>(TableObject);
		return RebuildShaderTable(*Table);
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetAccelStructState(const FArdaProviderObjectRef& Object,
	    EArdaRHIResourceState State)
	{
		auto* AccelStruct = As<FArdaD3D12AccelStruct>(Object);
		if (!AccelStruct->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "D3D12 acceleration structure has the wrong implementation.");
		}
		FArdaAccelStructTracking Tracking = ReadTrackedAccelStructState(mAccelStructStates, AccelStruct);
		if (Tracking.mState != State)
		{
			EmitUavBarrier(AccelStruct->mResource.Get());
		}
		Tracking.mState = State;
		mAccelStructStates[AccelStruct] = Tracking;
		Retain(Object);
		return {};
	}

	TArdaRHIResult<FArdaRHINativeResourceState> FArdaD3D12CommandList::QueryAccelStructState(
	    const FArdaProviderObjectRef& Object) const
	{
		auto* AccelStruct = As<FArdaD3D12AccelStruct>(Object);
		if (!AccelStruct->mResource)
		{
			return Fail<FArdaRHINativeResourceState>(FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "D3D12 acceleration-structure query has the wrong implementation."));
		}
		const FArdaAccelStructTracking Tracking = ReadTrackedAccelStructState(mAccelStructStates, AccelStruct);
		FArdaRHINativeResourceState Snapshot;
		Snapshot.mState = Tracking.mState;
		Snapshot.mNativeType = EArdaRHINativeResourceType::D3D12AccelerationStructure;
		Snapshot.mPrimaryState = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
		Snapshot.mbKnown = true;
		Snapshot.mbNativeCompatible = HasAnyFlags(Tracking.mState, EArdaRHIResourceState::AccelStructRead) ||
		    HasAnyFlags(Tracking.mState, EArdaRHIResourceState::AccelStructWrite);
		return {Snapshot, {}};
	}

	FArdaRHIStatus FArdaD3D12CommandList::SetRayTracingState(const FArdaProviderRayTracingState& State)
	{
		auto* Table = As<FArdaD3D12ShaderTable>(State.mShaderTable);
		if (!Table->mGeneration.mBuffer || !Table->mGeneration.mRayGenerationRange.StartAddress)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "The D3D12 ray-tracing shader table is incomplete.");
		}
		ComPtr<ID3D12GraphicsCommandList4> RayCommands;
		ARDA_D3D12_TRY(mCommandList.As(&RayCommands), "The D3D12 command list does not support ray tracing.");
		// Recorded GPU addresses and local descriptors belong to this committed generation.
		auto Snapshot = eastl::make_shared<FArdaD3D12ShaderTable>();
		Snapshot->mPipelineObject = Table->mPipelineObject;
		Snapshot->mPipeline = Table->mPipeline;
		Snapshot->mGeneration = Table->mGeneration;
		Table = Snapshot.get();
		Retain(Snapshot);
		for (const auto& Binding : State.mBindings)
		{
			Retain(Binding);
		}
		mBoundGraphicsPipeline = nullptr;
		mBoundComputePipeline = nullptr;
		mBoundShaderTable = Table;
		RayCommands->SetPipelineState1(Table->mPipeline->mStateObject.Get());
		mCommandList->SetComputeRootSignature(Table->mPipeline->mGlobalBindings.mRootSignature.Get());
		auto Status = BindDescriptorSets(Table->mPipeline->mGlobalBindings, State.mBindings, false);
		if (Status)
		{
			SelectPushConstantPipeline(&Table->mPipeline->mGlobalBindings);
			auto BoundState = State;
			BoundState.mShaderTable = Snapshot;
			mRestoreState = [this, BoundState]
			{
				return SetRayTracingState(BoundState);
			};
		}
		return Status;
	}

	bool FArdaD3D12CommandList::BeginAccelStructCompactedSizeWrite(FArdaD3D12AccelStruct& AccelStruct)
	{
		if (mCompactedSizeStartStates.find(&AccelStruct) != mCompactedSizeStartStates.end())
		{
			return true;
		}
		std::lock_guard<std::mutex> Lock(AccelStruct.mStateMutex);
		mCompactedSizeStartStates.emplace(&AccelStruct, AccelStruct.mbCompactedSizePending);
		return AccelStruct.mbCompactedSizePending;
	}

	void FArdaD3D12CommandList::EmitCompactedSizePostbuild(ID3D12GraphicsCommandList4& RayCommands,
	    FArdaD3D12AccelStruct& AccelStruct)
	{
		if (!AccelStruct.mCompactedSizeGpu)
		{
			return;
		}
		if (BeginAccelStructCompactedSizeWrite(AccelStruct))
		{
			D3D12_RESOURCE_BARRIER ToUav{};
			ToUav.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			ToUav.Transition = {AccelStruct.mCompactedSizeGpu.Get(),
			    D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
			    D3D12_RESOURCE_STATE_COPY_SOURCE,
			    D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
			mCommandList->ResourceBarrier(1, &ToUav);
		}
		const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC Post{
		    AccelStruct.mCompactedSizeGpu->GetGPUVirtualAddress(),
		    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE};
		const D3D12_GPU_VIRTUAL_ADDRESS Address = AccelStruct.mResource->GetGPUVirtualAddress();
		RayCommands.EmitRaytracingAccelerationStructurePostbuildInfo(&Post, 1, &Address);
		D3D12_RESOURCE_BARRIER ToCopy{};
		ToCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		ToCopy.Transition = {AccelStruct.mCompactedSizeGpu.Get(),
		    D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
		    D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
		    D3D12_RESOURCE_STATE_COPY_SOURCE};
		mCommandList->ResourceBarrier(1, &ToCopy);
		mCommandList->CopyBufferRegion(AccelStruct.mCompactedSizeReadback.Get(),
		    0,
		    AccelStruct.mCompactedSizeGpu.Get(),
		    0,
		    sizeof(uint64_t));
	}

	FArdaRHIStatus FArdaD3D12CommandList::RecordAccelStructBuild(const FArdaProviderObjectRef& Object,
	    const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& Input,
	    EArdaRHIAccelStructBuildFlags Flags)
	{
		auto* AccelStruct = As<FArdaD3D12AccelStruct>(Object);
		if (!AccelStruct->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "D3D12 acceleration-structure build has the wrong implementation.");
		}
		ComPtr<ID3D12GraphicsCommandList4> RayCommands;
		ARDA_D3D12_TRY(mCommandList.As(&RayCommands), "The D3D12 command list does not support AS builds.");
		const bool bUpdate = HasAnyFlags(Flags, EArdaRHIAccelStructBuildFlags::PerformUpdate);
		const uint64_t ScratchSize =
		    bUpdate ? AccelStruct->mRequirements.mUpdateScratchSize : AccelStruct->mRequirements.mBuildScratchSize;
		FArdaRHIBufferDesc ScratchDesc;
		ScratchDesc.mByteSize = eastl::max<uint64_t>(1, ScratchSize);
		ScratchDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		ScratchDesc.mInitialState = EArdaRHIResourceState::UnorderedAccess;
		ScratchDesc.mDebugName = "D3D12 AS scratch";
		auto ScratchObject = mDevice.AllocateBuffer(ScratchDesc);
		if (!ScratchObject)
		{
			return ScratchObject.mStatus;
		}
		auto* Scratch = static_cast<FArdaD3D12Buffer*>(ScratchObject.mValue.get());
		Retain(ScratchObject.mValue);
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC Desc{};
		Desc.Inputs = Input;
		Desc.Inputs.Flags = ToD3D12BuildFlags(AccelStruct->mDesc.mBuildFlags | Flags);
		Desc.DestAccelerationStructureData = AccelStruct->mResource->GetGPUVirtualAddress();
		Desc.ScratchAccelerationStructureData = Scratch->mResource->GetGPUVirtualAddress();
		if (bUpdate)
		{
			Desc.SourceAccelerationStructureData = AccelStruct->mResource->GetGPUVirtualAddress();
		}
		RayCommands->BuildRaytracingAccelerationStructure(&Desc, 0, nullptr);
		EmitUavBarrier(AccelStruct->mResource.Get());
		EmitCompactedSizePostbuild(*RayCommands.Get(), *AccelStruct);
		Retain(Object);
		mAccelStructStates[AccelStruct] = {EArdaRHIResourceState::AccelStructRead,
		    bUpdate ? EArdaRHIAccelStructBuildState::Updated : EArdaRHIAccelStructBuildState::Built,
		    true};
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::BuildBottomLevelAccelStruct(const FArdaProviderObjectRef& Object,
	    const eastl::vector<FArdaProviderRayTracingGeometry>& Geometries,
	    EArdaRHIAccelStructBuildFlags Flags)
	{
		eastl::vector<D3D12_RAYTRACING_GEOMETRY_DESC> Native;
		if (auto Status = BuildD3D12GeometryDescriptions(Geometries, Native); !Status)
		{
			return Status;
		}
		for (const auto& Geometry : Geometries)
		{
			Retain(Geometry.mVertexOrAABBBuffer);
			if (Geometry.mDesc.mType == EArdaRHIRayTracingGeometryType::Triangles && Geometry.mIndexBuffer)
			{
				Retain(Geometry.mIndexBuffer);
			}
		}
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS Inputs{};
		Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
		Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
		Inputs.NumDescs = static_cast<UINT>(Native.size());
		Inputs.pGeometryDescs = Native.data();
		return RecordAccelStructBuild(Object, Inputs, Flags);
	}

	FArdaRHIStatus FArdaD3D12CommandList::BuildTopLevelAccelStruct(const FArdaProviderObjectRef& Object,
	    const eastl::vector<FArdaProviderRayTracingInstance>& Instances,
	    EArdaRHIAccelStructBuildFlags Flags)
	{
		const uint64_t Size = eastl::max<uint64_t>(1, Instances.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC));
		FArdaRHIBufferDesc UploadDesc;
		UploadDesc.mByteSize = Size;
		UploadDesc.mUsage = EArdaRHIBufferUsage::AccelStructBuildInput;
		UploadDesc.mCpuAccess = EArdaRHICpuAccess::Write;
		UploadDesc.mInitialState = EArdaRHIResourceState::Common;
		UploadDesc.mDebugName = "D3D12 TLAS instances";
		auto UploadObject = mDevice.AllocateBuffer(UploadDesc);
		if (!UploadObject)
		{
			return UploadObject.mStatus;
		}
		auto* Upload = static_cast<FArdaD3D12Buffer*>(UploadObject.mValue.get());
		void* Mapped = nullptr;
		D3D12_RANGE ReadRange{0, 0};
		ARDA_D3D12_TRY(Upload->mResource->Map(0, &ReadRange, &Mapped), "Failed to map D3D12 TLAS instances.");
		auto* Output = static_cast<D3D12_RAYTRACING_INSTANCE_DESC*>(Mapped);
		std::memset(Mapped, 0, static_cast<size_t>(Size));
		for (size_t Index = 0; Index < Instances.size(); ++Index)
		{
			const auto& Instance = Instances[Index];
			auto* BottomLevel = As<FArdaD3D12AccelStruct>(Instance.mBottomLevelAccelStruct);
			if (!BottomLevel->mResource)
			{
				Upload->mResource->Unmap(0, nullptr);
				return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "D3D12 TLAS instance BLAS is invalid.");
			}
			std::memcpy(Output[Index].Transform, Instance.mTransform, sizeof(Output[Index].Transform));
			Output[Index].InstanceID = Instance.mInstanceID & 0xffffffu;
			Output[Index].InstanceMask = Instance.mInstanceMask & 0xffu;
			Output[Index].InstanceContributionToHitGroupIndex =
			    Instance.mInstanceContributionToHitGroupIndex & 0xffffffu;
			Output[Index].Flags = static_cast<D3D12_RAYTRACING_INSTANCE_FLAGS>(Instance.mFlags & 0xffu);
			Output[Index].AccelerationStructure = BottomLevel->mResource->GetGPUVirtualAddress();
			Retain(Instance.mBottomLevelAccelStruct);
		}
		Upload->mResource->Unmap(0, nullptr);
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS Inputs{};
		Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
		Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
		Inputs.NumDescs = static_cast<UINT>(Instances.size());
		Inputs.InstanceDescs = Upload->mResource->GetGPUVirtualAddress();
		Retain(UploadObject.mValue);
		return RecordAccelStructBuild(Object, Inputs, Flags);
	}

	FArdaRHIStatus FArdaD3D12CommandList::BuildTopLevelAccelStructFromBuffer(const FArdaProviderObjectRef& Object,
	    const FArdaProviderObjectRef& InstanceObject,
	    uint64_t Offset,
	    size_t InstanceCount,
	    EArdaRHIAccelStructBuildFlags Flags)
	{
		auto* Instances = As<FArdaD3D12Buffer>(InstanceObject);
		if (!Instances->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "D3D12 indirect TLAS instance buffer is invalid.");
		}
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS Inputs{};
		Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
		Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
		Inputs.NumDescs = static_cast<UINT>(InstanceCount);
		Inputs.InstanceDescs = Instances->mResource->GetGPUVirtualAddress() + Offset;
		Retain(InstanceObject);
		return RecordAccelStructBuild(Object, Inputs, Flags);
	}

	FArdaRHIStatus FArdaD3D12CommandList::CopyAccelStruct(const FArdaProviderObjectRef& DestinationObject,
	    const FArdaProviderObjectRef& SourceObject)
	{
		return RecordAccelStructCopy(DestinationObject,
		    SourceObject,
		    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_CLONE);
	}

	FArdaRHIStatus FArdaD3D12CommandList::CompactAccelStruct(const FArdaProviderObjectRef& DestinationObject,
	    const FArdaProviderObjectRef& SourceObject)
	{
		return RecordAccelStructCopy(DestinationObject,
		    SourceObject,
		    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
	}

	FArdaRHIStatus FArdaD3D12CommandList::RecordAccelStructCopy(const FArdaProviderObjectRef& DestinationObject,
	    const FArdaProviderObjectRef& SourceObject,
	    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE Mode)
	{
		auto* Destination = As<FArdaD3D12AccelStruct>(DestinationObject);
		auto* Source = As<FArdaD3D12AccelStruct>(SourceObject);
		if (!Destination->mResource || !Source->mResource)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "D3D12 AS copy resources are invalid.");
		}
		ComPtr<ID3D12GraphicsCommandList4> RayCommands;
		ARDA_D3D12_TRY(mCommandList.As(&RayCommands), "The D3D12 command list does not support AS copies.");
		RayCommands->CopyRaytracingAccelerationStructure(Destination->mResource->GetGPUVirtualAddress(),
		    Source->mResource->GetGPUVirtualAddress(),
		    Mode);
		EmitUavBarrier(Destination->mResource.Get());
		EmitCompactedSizePostbuild(*RayCommands.Get(), *Destination);
		Retain(DestinationObject);
		Retain(SourceObject);
		const auto BuildState = Mode == D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_CLONE
		    ? ReadTrackedAccelStructState(mAccelStructStates, Source).mBuildState
		    : EArdaRHIAccelStructBuildState::Compacted;
		mAccelStructStates[Destination] = {EArdaRHIResourceState::AccelStructRead, BuildState, true};
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::DispatchRays(uint32_t Width, uint32_t Height, uint32_t Depth)
	{
		if (!mBoundShaderTable)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A D3D12 shader table must be bound before ray dispatch.");
		}
		ComPtr<ID3D12GraphicsCommandList4> RayCommands;
		ARDA_D3D12_TRY(mCommandList.As(&RayCommands), "The D3D12 command list does not support ray tracing.");
		D3D12_DISPATCH_RAYS_DESC Desc{};
		Desc.RayGenerationShaderRecord = mBoundShaderTable->mGeneration.mRayGenerationRange;
		Desc.MissShaderTable = mBoundShaderTable->mGeneration.mMissRange;
		Desc.HitGroupTable = mBoundShaderTable->mGeneration.mHitGroupRange;
		Desc.CallableShaderTable = mBoundShaderTable->mGeneration.mCallableRange;
		Desc.Width = Width;
		Desc.Height = Height;
		Desc.Depth = Depth;
		RayCommands->DispatchRays(&Desc);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::DispatchRaysIndirect(const FArdaProviderObjectRef& Arguments, uint64_t Offset)
	{
		if (!mBoundShaderTable)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A D3D12 shader table must be bound before indirect ray dispatch.");
		}
		auto* Buffer = As<FArdaD3D12Buffer>(Arguments);
		if (!Buffer->mResource || Offset > Buffer->mDesc.mByteSize ||
		    sizeof(uint32_t) * 3u > Buffer->mDesc.mByteSize - Offset)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "D3D12 indirect ray arguments require three portable dispatch dimensions.");
		}

		D3D12_DISPATCH_RAYS_DESC Dispatch{};
		Dispatch.RayGenerationShaderRecord = mBoundShaderTable->mGeneration.mRayGenerationRange;
		Dispatch.MissShaderTable = mBoundShaderTable->mGeneration.mMissRange;
		Dispatch.HitGroupTable = mBoundShaderTable->mGeneration.mHitGroupRange;
		Dispatch.CallableShaderTable = mBoundShaderTable->mGeneration.mCallableRange;
		FArdaRHIBufferDesc UploadDesc;
		UploadDesc.mUsage = EArdaRHIBufferUsage::None;
		UploadDesc.mByteSize = sizeof(Dispatch);
		UploadDesc.mCpuAccess = EArdaRHICpuAccess::Write;
		UploadDesc.mInitialState = EArdaRHIResourceState::CopySource;
		UploadDesc.mDebugName = "D3D12 indirect ray template";
		auto UploadObject = mDevice.AllocateBuffer(UploadDesc);
		if (!UploadObject)
		{
			return UploadObject.mStatus;
		}
		auto* Upload = static_cast<FArdaD3D12Buffer*>(UploadObject.mValue.get());
		void* Mapped = nullptr;
		D3D12_RANGE ReadRange{0, 0};
		ARDA_D3D12_TRY(Upload->mResource->Map(0, &ReadRange, &Mapped),
		    "Failed to map the D3D12 indirect ray template.");
		std::memcpy(Mapped, &Dispatch, sizeof(Dispatch));
		Upload->mResource->Unmap(0, nullptr);

		FArdaRHIBufferDesc ArgumentsDesc;
		ArgumentsDesc.mByteSize = sizeof(Dispatch);
		ArgumentsDesc.mUsage = EArdaRHIBufferUsage::Indirect;
		ArgumentsDesc.mInitialState = EArdaRHIResourceState::CopyDest;
		ArgumentsDesc.mDebugName = "D3D12 indirect ray arguments";
		auto ArgumentsObject = mDevice.AllocateBuffer(ArgumentsDesc);
		if (!ArgumentsObject)
		{
			return ArgumentsObject.mStatus;
		}
		auto* NativeArguments = static_cast<FArdaD3D12Buffer*>(ArgumentsObject.mValue.get());
		Retain(UploadObject.mValue);
		Retain(ArgumentsObject.mValue);
		mCommandList->CopyBufferRegion(NativeArguments->mResource.Get(),
		    0,
		    Upload->mResource.Get(),
		    0,
		    sizeof(Dispatch));
		if (auto Status = TransitionBuffer(Arguments, EArdaRHIResourceState::CopySource); !Status)
		{
			return Status;
		}
		mCommandList->CopyBufferRegion(NativeArguments->mResource.Get(),
		    offsetof(D3D12_DISPATCH_RAYS_DESC, Width),
		    Buffer->mResource.Get(),
		    Offset,
		    sizeof(uint32_t) * 3u);
		if (auto Status = TransitionBuffer(Arguments, EArdaRHIResourceState::IndirectArgument); !Status)
		{
			return Status;
		}
		if (auto Status = TransitionBuffer(ArgumentsObject.mValue, EArdaRHIResourceState::IndirectArgument); !Status)
		{
			return Status;
		}

		D3D12_INDIRECT_ARGUMENT_DESC Argument{};
		Argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_RAYS;
		D3D12_COMMAND_SIGNATURE_DESC SignatureDesc{};
		SignatureDesc.ByteStride = sizeof(D3D12_DISPATCH_RAYS_DESC);
		SignatureDesc.NumArgumentDescs = 1;
		SignatureDesc.pArgumentDescs = &Argument;
		ComPtr<ID3D12CommandSignature> Signature;
		ARDA_D3D12_TRY(mDevice.GetDevice().CreateCommandSignature(&SignatureDesc, nullptr, IID_PPV_ARGS(&Signature)),
		    "Failed to create a D3D12 indirect ray-dispatch signature.");
		mCommandList->ExecuteIndirect(Signature.Get(), 1, NativeArguments->mResource.Get(), 0, nullptr, 0);
		// Restore the cached temporary through a real barrier and tracked state publication.
		if (auto Status = TransitionBuffer(ArgumentsObject.mValue, EArdaRHIResourceState::CopyDest); !Status)
		{
			return Status;
		}
		mCommandSignatures.push_back(eastl::move(Signature));
		Retain(Arguments);
		return {};
	}

	FArdaRHIStatus FArdaD3D12CommandList::DispatchWorkGraph(const FArdaProviderObjectRef& PipelineObject,
	    const void* Records,
	    uint32_t RecordCount,
	    uint32_t RecordStride,
	    const eastl::vector<FArdaProviderObjectRef>& Bindings)
	{
		if (mType == D3D12_COMMAND_LIST_TYPE_COPY)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "D3D12 work graphs require a graphics or compute command list.");
		}
		auto* Pipeline = As<FArdaD3D12WorkGraph>(PipelineObject);
		if (!Records || RecordCount == 0 || RecordStride == 0 ||
		    (Pipeline->mEntrypointRecordSize != 0 && RecordStride < Pipeline->mEntrypointRecordSize))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "D3D12 work-graph input records are missing or smaller than the entrypoint record size.");
		}

		ComPtr<ID3D12GraphicsCommandList10> WorkGraphCommands;
		ARDA_D3D12_TRY(mCommandList.As(&WorkGraphCommands), "The D3D12 command list does not support work graphs.");

		mCommandList->SetComputeRootSignature(Pipeline->mGlobalBindings.mRootSignature.Get());
		if (auto Status = BindDescriptorSets(Pipeline->mGlobalBindings, Bindings, false); !Status)
		{
			return Status;
		}

		D3D12_SET_PROGRAM_DESC Program{};
		Program.Type = D3D12_PROGRAM_TYPE_WORK_GRAPH;
		Program.WorkGraph.ProgramIdentifier = Pipeline->mProgramIdentifier;
		// First-use initialization is submitted ahead of this recording, independently of recording order.
		Program.WorkGraph.Flags = D3D12_SET_WORK_GRAPH_FLAG_NONE;
		if (Pipeline->mBackingMemory)
		{
			Program.WorkGraph.BackingMemory.StartAddress = Pipeline->mBackingMemory->GetGPUVirtualAddress();
			Program.WorkGraph.BackingMemory.SizeInBytes = Pipeline->mMemoryRequirements.MaxSizeInBytes;
		}
		WorkGraphCommands->SetProgram(&Program);

		D3D12_DISPATCH_GRAPH_DESC Dispatch{};
		Dispatch.Mode = D3D12_DISPATCH_MODE_NODE_CPU_INPUT;
		Dispatch.NodeCPUInput.EntrypointIndex = Pipeline->mEntrypointIndex;
		Dispatch.NodeCPUInput.NumRecords = RecordCount;
		Dispatch.NodeCPUInput.pRecords = Records;
		Dispatch.NodeCPUInput.RecordStrideInBytes = RecordStride;
		WorkGraphCommands->DispatchGraph(&Dispatch);
		if (eastl::find(mWorkGraphs.begin(), mWorkGraphs.end(), PipelineObject) == mWorkGraphs.end())
		{
			mWorkGraphs.push_back(PipelineObject);
		}

		Retain(PipelineObject);
		for (const auto& Binding : Bindings)
		{
			Retain(Binding);
		}
		mBoundGraphicsPipeline = nullptr;
		mBoundComputePipeline = nullptr;
		mBoundShaderTable = nullptr;
		return {};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::PrepareWorkGraphs(const eastl::vector<FArdaProviderObjectRef>& WorkGraphs,
	    EArdaRHIQueueType QueueType)
	{
		// A receipt tracks the last use of each cached pipeline backing allocation.
		// Same-queue dispatches can overlap; a queue change must wait for the preceding use.
		ID3D12CommandQueue* Queue = GetQueue(QueueType);
		eastl::vector<FArdaProviderObjectRef> Uninitialized;
		for (const auto& Object : WorkGraphs)
		{
			auto* Pipeline = static_cast<FArdaD3D12WorkGraph*>(Object.get());
			if (Pipeline->mFailedBackingMemorySubmission)
			{
				const auto Retired = PollSubmission(Pipeline->mFailedBackingMemorySubmission);
				if (!Retired)
				{
					return Retired.mStatus;
				}
				if (!Retired.mValue)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
					    "A failed D3D12 work-graph submission signal requires queue retirement before backing-memory reuse.");
				}
				// A later completed signal proves the earlier backing-memory use retired, including first initialization.
				Pipeline->mBackingMemorySubmission = Pipeline->mFailedBackingMemorySubmission;
				Pipeline->mFailedBackingMemorySubmission = 0;
			}
			if (!Pipeline->mBackingMemorySubmission)
			{
				Uninitialized.push_back(Object);
				continue;
			}
			const uint32_t PreviousQueue = DecodeQueueSubmissionQueue(Pipeline->mBackingMemorySubmission);
			const uint64_t PreviousValue = DecodeQueueSubmissionValue(Pipeline->mBackingMemorySubmission);
			ID3D12Fence* Fence = mQueueFences[PreviousQueue].Get();
			if (PreviousQueue != GetArdaRHIQueueIndex(QueueType) && Fence->GetCompletedValue() < PreviousValue)
			{
				ARDA_D3D12_TRY(Queue->Wait(Fence, PreviousValue),
				    "Failed to order D3D12 work-graph backing-memory reuse across queues.");
			}
		}
		if (Uninitialized.empty())
		{
			return {};
		}

		// Record one initialization prelude for this submission's newly encountered pipelines.
		// It executes even if the author discarded or reversed earlier command-list recordings.
		FArdaD3D12SubmissionLifetime Lifetime;
		const auto Type =
		    QueueType == EArdaRHIQueueType::Compute ? D3D12_COMMAND_LIST_TYPE_COMPUTE : D3D12_COMMAND_LIST_TYPE_DIRECT;
		ARDA_D3D12_TRY(mD3DDevice->CreateCommandAllocator(Type, IID_PPV_ARGS(&Lifetime.mAllocator)),
		    "Failed to create a D3D12 work-graph initialization allocator.");
		ARDA_D3D12_TRY(mD3DDevice->CreateCommandList(0,
		                   Type,
		                   Lifetime.mAllocator.Get(),
		                   nullptr,
		                   IID_PPV_ARGS(&Lifetime.mCommandList)),
		    "Failed to create a D3D12 work-graph initialization command list.");
		ComPtr<ID3D12GraphicsCommandList10> Commands;
		ARDA_D3D12_TRY(Lifetime.mCommandList.As(&Commands),
		    "D3D12 work-graph initialization requires command list version 10.");
		for (const auto& Object : Uninitialized)
		{
			const auto* Pipeline = static_cast<FArdaD3D12WorkGraph*>(Object.get());
			Lifetime.mCommandList->SetComputeRootSignature(Pipeline->mGlobalBindings.mRootSignature.Get());
			D3D12_SET_PROGRAM_DESC Program{};
			Program.Type = D3D12_PROGRAM_TYPE_WORK_GRAPH;
			Program.WorkGraph.ProgramIdentifier = Pipeline->mProgramIdentifier;
			Program.WorkGraph.Flags = D3D12_SET_WORK_GRAPH_FLAG_INITIALIZE;
			if (Pipeline->mBackingMemory)
			{
				Program.WorkGraph.BackingMemory.StartAddress = Pipeline->mBackingMemory->GetGPUVirtualAddress();
				Program.WorkGraph.BackingMemory.SizeInBytes = Pipeline->mMemoryRequirements.MaxSizeInBytes;
			}
			Commands->SetProgram(&Program);

			// Consume the initialization state with an empty dispatch. SetProgram alone can be
			// deferred by the driver until a dispatch and does not initialize an otherwise empty list.
			D3D12_DISPATCH_GRAPH_DESC Dispatch{};
			Dispatch.Mode = D3D12_DISPATCH_MODE_NODE_CPU_INPUT;
			Dispatch.NodeCPUInput.EntrypointIndex = Pipeline->mEntrypointIndex;
			Dispatch.NodeCPUInput.RecordStrideInBytes = Pipeline->mEntrypointRecordSize;
			Commands->DispatchGraph(&Dispatch);
		}
		ARDA_D3D12_TRY(Lifetime.mCommandList->Close(), "Failed to close D3D12 work-graph initialization commands.");

		// Retain backing memory and command storage before enqueueing; no allocation or failed signal
		// may release commands already executing on the GPU. The mutex excludes collection until the
		// retirement threshold is known, and an unsignaled threshold stays quarantined until a later
		// completed fence on this queue proves retirement (or reports device removal).
		Lifetime.mObjects = Uninitialized;
		std::lock_guard<std::mutex> Lock(mSubmissionMutex);
		mPendingSubmissions.push_back({QueueType, UINT64_MAX, eastl::move(Lifetime)});
		auto& Pending = mPendingSubmissions.back();
		ID3D12CommandList* Lists[] = {Pending.mLifetime.mCommandList.Get()};
		Queue->ExecuteCommandLists(1, Lists);
		const size_t QueueIndex = GetArdaRHIQueueIndex(QueueType);
		// Reserve after enqueue so a completed higher value necessarily orders after the initializer.
		const uint64_t Value = mQueueFenceValues[QueueIndex].fetch_add(1, std::memory_order_relaxed) + 1;
		Pending.mQueueValue = Value;
		const HRESULT Result = Queue->Signal(mQueueFences[QueueIndex].Get(), Value);
		if (FAILED(Result))
		{
			for (const auto& Object : Uninitialized)
			{
				auto* Pipeline = static_cast<FArdaD3D12WorkGraph*>(Object.get());
				Pipeline->mFailedBackingMemorySubmission = EncodeQueueSubmission(QueueType, Value);
			}
			return D3D12Failure("Failed to signal D3D12 work-graph initialization completion.", Result);
		}
		mQueueLastSubmittedValues[QueueIndex].store(Value, std::memory_order_relaxed);
		for (const auto& Object : Uninitialized)
		{
			auto* Pipeline = static_cast<FArdaD3D12WorkGraph*>(Object.get());
			Pipeline->mBackingMemorySubmission = EncodeQueueSubmission(QueueType, Value);
		}
		return {};
	}
}

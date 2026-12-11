#include "ArdaCornellBoxPch.h"
#include "Nodes/ArdaCornellSceneNodes.h"
#include "ArdaCornellNodeInternal.h"

namespace arda
{
	ARDA_DEFINE_GRAPH_NODE(FArdaCornellGeometryNode, CornellGeometry);
	ARDA_DEFINE_GRAPH_NODE(FArdaCornellBuildBlasNode, CornellBuildBlas);
	ARDA_DEFINE_GRAPH_NODE(FArdaCornellCompactBlasNode, CornellCompactBlas);
	ARDA_DEFINE_GRAPH_NODE(FArdaCornellBuildTlasNode, CornellBuildTlas);
	ARDA_DEFINE_GRAPH_NODE(FArdaCornellUploadFrameNode, CornellUploadFrame);
	ARDA_DEFINE_GRAPH_NODE(FArdaCornellAccumulateNode, CornellAccumulate);
	ARDA_DEFINE_GRAPH_NODE(FArdaCornellPresentNode, CornellPresent);

	class FArdaCornellPresentVertexShader final : public FArdaGlobalShader
	{
	public:
		ARDA_DECLARE_GLOBAL_SHADER(FArdaCornellPresentVertexShader);
	};

	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaGenerateCornellGeometryShader,
	    "/ArdaTests/CornellBox/CornellGeometry.hlsl",
	    "CornellGeometryCS",
	    "GenerateCornellGeometryCS",
	    EArdaRHIShaderStage::Compute)
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaAccumulateCornellSamplesShader,
	    "/ArdaTests/CornellBox/CornellAccumulate.hlsl",
	    "CornellAccumulateCS",
	    "CornellAccumulateCS",
	    EArdaRHIShaderStage::Compute)
	ARDA_IMPLEMENT_GLOBAL_SHADER_WITHOUT_PARAMETERS(FArdaCornellPresentVertexShader,
	    "/ArdaTests/CornellBox/CornellPresent.hlsl",
	    "CornellPresentVS",
	    "CornellPresentVS",
	    EArdaRHIShaderStage::Vertex)
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaCornellPresentPixelShader,
	    "/ArdaTests/CornellBox/CornellPresent.hlsl",
	    "CornellPresentPS",
	    "CornellPresentPS",
	    EArdaRHIShaderStage::Pixel)

	struct FArdaCornellScenePipelineState
	{
		FArdaGlobalShaderMap mShaderMap;
		eastl::vector<FArdaInductorPipelineContribution> mStages;
		eastl::shared_ptr<const FArdaInductorPipelineConfiguration> mConfiguration;
	};

	namespace
	{
		TArdaRHIResult<eastl::shared_ptr<const FArdaCornellScenePipelineState>> PrepareCornellComputeState(
		    FArdaRHIDeviceRef Device,
		    const FArdaShaderType& ShaderType)
		{
			if (!Device)
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "This node requires an initialized device.")};
			}
			auto State = eastl::make_shared<FArdaCornellScenePipelineState>();
			if (!State->mShaderMap.Initialize(Device))
			{
				return {{}, CornellShaderError(State->mShaderMap)};
			}
			const auto* Shader = State->mShaderMap.Find(ShaderType);
			if (!Shader)
			{
				return {{}, CornellShaderError(State->mShaderMap)};
			}
			State->mStages.push_back(CornellShaderStage(Shader));
			return {eastl::move(State), {}};
		}

		FArdaDependencyNodeDesc DescribePipelineState(uint64_t WorkspaceBytes,
		    EArdaPipelineStateKind Kind,
		    const FArdaCornellScenePipelineState& Prepared)
		{
			FArdaDependencyNodeDesc D;
			D.mWorkspaceBytes = WorkspaceBytes;
			D.mPipelineStages = Prepared.mStages;
			D.mPipelines = {{"default", 0, Kind, {}, Prepared.mConfiguration}};
			return D;
		}

		FArdaDependencyNodeRequirements BuildAccelStructRequirements(const char* LevelFeature,
		    EArdaRHIAccelStructBuildFlags Flags)
		{
			FArdaDependencyNodeRequirements R;
			R.mFeatures.Require("ray-tracing.acceleration-structure");
			R.mFeatures.Require(LevelFeature);
			if (HasAnyFlags(Flags,
			        EArdaRHIAccelStructBuildFlags::AllowUpdate | EArdaRHIAccelStructBuildFlags::PerformUpdate))
			{
				R.mFeatures.Require("ray-tracing.acceleration-structure-update");
			}
			if (HasAnyFlags(Flags, EArdaRHIAccelStructBuildFlags::AllowCompaction))
			{
				R.mFeatures.Require("ray-tracing.acceleration-structure-compaction");
			}
			return R;
		}
	}

	FArdaDependencyNodeMetadata FArdaCornellGeometryNode::GetMetadata()
	{
		return {"cornell.geometry", 1};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaCornellScenePipelineState>> FArdaCornellGeometryNode::Prepare(
	    FArdaRHIDeviceRef Device)
	{
		return PrepareCornellComputeState(eastl::move(Device), FArdaGenerateCornellGeometryShader::GetStaticType());
	}

	FArdaDependencyNodeDesc FArdaCornellGeometryNode::Describe(const FArdaParameters& P, const FArdaState& Prepared)
	{
		return DescribePipelineState(P.mWorkspaceBytes, EArdaPipelineStateKind::Compute, Prepared);
	}

	FArdaRHIStatus FArdaCornellGeometryNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		if (auto S = C.SetComputeState(); !S)
		{
			return S;
		}
		C.GetCommands().Dispatch(P.mGroupCountX, P.mGroupCountY, 1);
		return {};
	}

	FArdaDependencyNodeRequirements FArdaCornellBuildBlasNode::GetRequirements(const FArdaParameters& P)
	{
		return BuildAccelStructRequirements("ray-tracing.bottom-level-acceleration-structure", P.mBuildFlags);
	}

	FArdaDependencyNodeMetadata FArdaCornellBuildBlasNode::GetMetadata()
	{
		return {"cornell.build_blas", 1};
	}

	FArdaDependencyNodeDesc FArdaCornellBuildBlasNode::Describe(const FArdaParameters& P, const FArdaState&)
	{
		FArdaDependencyNodeDesc D;
		D.mWorkspaceBytes = P.mWorkspaceBytes;
		return D;
	}

	FArdaRHIStatus FArdaCornellBuildBlasNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		FArdaRHIRayTracingGeometryDesc G;
		G.mType = EArdaRHIRayTracingGeometryType::Triangles;
		G.mFlags = EArdaRHIRayTracingGeometryFlags::Opaque;
		G.mVertexOrAABBBuffer = C.GetBuffer(P.mVertices);
		G.mIndexBuffer = C.GetBuffer(P.mIndices);
		G.mVertexFormat = EArdaRHIFormat::RGB32Float;
		G.mIndexFormat = EArdaRHIFormat::R32UInt;
		G.mVertexOrAABBCount = P.mVertexCount;
		G.mIndexCount = P.mIndexCount;
		G.mStride = P.mVertexStride;
		return C.GetCommands().BuildBottomLevelAccelStruct(*C.GetAccelerationStructure(P.mBlas), {G}, P.mBuildFlags);
	}

	FArdaDependencyNodeRequirements FArdaCornellCompactBlasNode::GetRequirements(const FArdaParameters&)
	{
		return BuildAccelStructRequirements("ray-tracing.bottom-level-acceleration-structure",
		    EArdaRHIAccelStructBuildFlags::AllowCompaction);
	}

	FArdaDependencyNodeMetadata FArdaCornellCompactBlasNode::GetMetadata()
	{
		return {"cornell.compact_blas", 1};
	}

	FArdaDependencyNodeDesc FArdaCornellCompactBlasNode::Describe(const FArdaParameters& P, const FArdaState&)
	{
		FArdaDependencyNodeDesc D;
		D.mWorkspaceBytes = P.mWorkspaceBytes;
		return D;
	}

	FArdaRHIStatus FArdaCornellCompactBlasNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return C.GetCommands().CompactAccelStruct(*C.GetAccelerationStructure(P.mDestination),
		    *C.GetAccelerationStructure(P.mSource));
	}

	FArdaDependencyNodeRequirements FArdaCornellBuildTlasNode::GetRequirements(const FArdaParameters& P)
	{
		return BuildAccelStructRequirements("ray-tracing.top-level-acceleration-structure", P.mBuildFlags);
	}

	FArdaDependencyNodeMetadata FArdaCornellBuildTlasNode::GetMetadata()
	{
		return {"cornell.build_tlas", 1};
	}

	FArdaDependencyNodeDesc FArdaCornellBuildTlasNode::Describe(const FArdaParameters& P, const FArdaState&)
	{
		FArdaDependencyNodeDesc D;
		D.mWorkspaceBytes = P.mWorkspaceBytes;
		D.mbSideEffect = true;
		return D;
	}

	FArdaRHIStatus FArdaCornellBuildTlasNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		FArdaRHIRayTracingInstanceDesc I;
		I.mBottomLevelAccelStruct = C.GetAccelerationStructure(P.mBlas);
		return C.GetCommands().BuildTopLevelAccelStruct(*C.GetAccelerationStructure(P.mTlas), {I}, P.mBuildFlags);
	}

	FArdaRHIStatus FArdaCornellUploadFrameNode::DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
	{
		FArdaRHIBufferDesc D;
		D.mByteSize = sizeof(FArdaCornellFrameConstants);
		D.mUsage = EArdaRHIBufferUsage::Constant;
		return C.Buffer(P.mConstants, "Constants", D);
	}

	FArdaDependencyNodeMetadata FArdaCornellUploadFrameNode::GetMetadata()
	{
		return {"cornell.upload_frame", 1};
	}

	eastl::string FArdaCornellUploadFrameNode::GetCanonicalKey(const FArdaParameters& P)
	{
		FArdaDependencyKeyBuilder Key;
		Key.Resource(P.mConstants);
		Key.Value(reinterpret_cast<uintptr_t>(P.mFrame.get()));
		Key.Value(P.mWorkspaceBytes);
		return Key.Build();
	}

	FArdaRHIStatus FArdaCornellUploadFrameNode::Validate(const FArdaParameters& P)
	{
		return P.mFrame
		    ? FArdaRHIStatus{}
		    : FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Upload requires retained frame inputs.");
	}

	FArdaDependencyNodeDesc FArdaCornellUploadFrameNode::Describe(const FArdaParameters& P, const FArdaState&)
	{
		FArdaDependencyNodeDesc D;
		D.mWorkspaceBytes = P.mWorkspaceBytes;
		return D;
	}

	FArdaRHIStatus FArdaCornellUploadFrameNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return C.GetCommands().WriteBuffer(*C.GetBuffer(P.mConstants),
		    &P.mFrame->mConstants,
		    sizeof(FArdaCornellFrameConstants));
	}

	FArdaDependencyNodeMetadata FArdaCornellAccumulateNode::GetMetadata()
	{
		return {"cornell.accumulate", 1};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaCornellScenePipelineState>> FArdaCornellAccumulateNode::Prepare(
	    FArdaRHIDeviceRef Device)
	{
		return PrepareCornellComputeState(eastl::move(Device), FArdaAccumulateCornellSamplesShader::GetStaticType());
	}

	FArdaDependencyNodeDesc FArdaCornellAccumulateNode::Describe(const FArdaParameters& P, const FArdaState& Prepared)
	{
		return DescribePipelineState(P.mWorkspaceBytes, EArdaPipelineStateKind::Compute, Prepared);
	}

	FArdaRHIStatus FArdaCornellAccumulateNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		if (auto S = C.SetComputeState(); !S)
		{
			return S;
		}
		C.GetCommands().Dispatch(P.mGroupCountX, P.mGroupCountY, 1);
		return {};
	}

	FArdaDependencyNodeMetadata FArdaCornellPresentNode::GetMetadata()
	{
		return {"cornell.present", 1};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaCornellScenePipelineState>> FArdaCornellPresentNode::Prepare(
	    FArdaRHIDeviceRef Device)
	{
		if (!Device)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "This node requires an initialized device.")};
		}
		auto State = eastl::make_shared<FArdaCornellScenePipelineState>();
		if (!State->mShaderMap.Initialize(Device))
		{
			return {{}, CornellShaderError(State->mShaderMap)};
		}
		const auto* VertexShader = State->mShaderMap.Find(FArdaCornellPresentVertexShader::GetStaticType());
		const auto* PixelShader = State->mShaderMap.Find(FArdaCornellPresentPixelShader::GetStaticType());
		if (!VertexShader || !PixelShader)
		{
			return {{}, CornellShaderError(State->mShaderMap)};
		}
		State->mStages.push_back(CornellShaderStage(VertexShader));
		State->mStages.push_back(CornellShaderStage(PixelShader));
		auto Present = eastl::make_shared<FArdaInductorPipelineConfiguration>();
		Present->mKind = EArdaPipelineStateKind::Graphics;
		Present->mGraphics.mDesc.mRasterState.mCullMode = EArdaRHICullMode::None;
		Present->mGraphics.mDesc.mDepthStencilState.mbDepthTest = false;
		Present->mGraphics.mDesc.mDepthStencilState.mbDepthWrite = false;
		Present->mGraphics.mDesc.mSampleCount = 0;
		State->mConfiguration = eastl::move(Present);
		return {eastl::move(State), {}};
	}

	FArdaDependencyNodeDesc FArdaCornellPresentNode::Describe(const FArdaParameters& P, const FArdaState& Prepared)
	{
		return DescribePipelineState(P.mWorkspaceBytes, EArdaPipelineStateKind::Graphics, Prepared);
	}

	FArdaRHIStatus FArdaCornellPresentNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		FArdaRHIGraphicsState State;
		State.mViewports = {{0.f, float(P.mWidth), 0.f, float(P.mHeight), 0.f, 1.f}};
		State.mScissors = {{0, int32_t(P.mWidth), 0, int32_t(P.mHeight)}};
		if (auto S = C.SetGraphicsState(State); !S)
		{
			return S;
		}
		C.GetCommands().Draw({3});
		return {};
	}
}

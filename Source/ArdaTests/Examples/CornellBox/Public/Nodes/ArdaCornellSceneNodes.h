#pragma once

#include "ArdaCornellNodeParameters.h"
#include "RHI/Shaders/ArdaShaderType.h"

namespace arda
{
	struct FArdaCornellScenePipelineState;

	class FArdaGenerateCornellGeometryShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_UAV(mVertices, 0, 0, EArdaRHIShaderStage::Compute)
			ARDA_SHADER_BUFFER_UAV(mIndices, 1, 0, EArdaRHIShaderStage::Compute)
			ARDA_SHADER_BUFFER_UAV(mMaterials, 2, 0, EArdaRHIShaderStage::Compute)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaGenerateCornellGeometryShader);
	};

	class FArdaAccumulateCornellSamplesShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_SRV(mSampleRadiance, 0, 0, EArdaRHIShaderStage::Compute)
			ARDA_SHADER_TEXTURE_UAV_ACCESS(mAccumulation,
			    0,
			    0,
			    EArdaRHIShaderStage::Compute,
			    EArdaShaderResourceAccess::ReadWrite)
			ARDA_SHADER_CONSTANT_BUFFER(mFrame, 0, 0, EArdaRHIShaderStage::Compute)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaAccumulateCornellSamplesShader);
	};

	class FArdaCornellPresentPixelShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_TEXTURE_SRV(mAccumulation, 0, 0, EArdaRHIShaderStage::Pixel)
			ARDA_SHADER_CONSTANT_BUFFER(mFrame, 0, 0, EArdaRHIShaderStage::Pixel)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaCornellPresentPixelShader);
	};

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCornellGeometryParameters)
		ARDA_NODE_SHADER_BUFFER(mVertices, FArdaGenerateCornellGeometryShader::FArdaParameters, mVertices)
		ARDA_NODE_SHADER_BUFFER(mIndices, FArdaGenerateCornellGeometryShader::FArdaParameters, mIndices)
		ARDA_NODE_SHADER_BUFFER(mMaterials, FArdaGenerateCornellGeometryShader::FArdaParameters, mMaterials)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mGroupCountX, 1)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mGroupCountY, 1)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mWorkspaceBytes, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCornellBuildBlasParameters)
		ARDA_NODE_BUFFER(mVertices, EArdaDependencyAccess::Read, EArdaRHIResourceState::AccelStructBuildInput)
		ARDA_NODE_BUFFER(mIndices, EArdaDependencyAccess::Read, EArdaRHIResourceState::AccelStructBuildInput)
		ARDA_NODE_ACCELERATION_STRUCTURE(mBlas, EArdaDependencyAccess::Write, EArdaRHIResourceState::AccelStructWrite)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mVertexCount, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mIndexCount, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mVertexStride, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(EArdaRHIAccelStructBuildFlags,
		    mBuildFlags,
		    EArdaRHIAccelStructBuildFlags::PreferFastTrace)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mWorkspaceBytes, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCornellCompactBlasParameters)
		ARDA_NODE_ACCELERATION_STRUCTURE(mSource, EArdaDependencyAccess::Read, EArdaRHIResourceState::AccelStructRead)
		ARDA_NODE_ACCELERATION_STRUCTURE(mDestination,
		    EArdaDependencyAccess::Write,
		    EArdaRHIResourceState::AccelStructWrite)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mWorkspaceBytes, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCornellBuildTlasParameters)
		ARDA_NODE_ACCELERATION_STRUCTURE(mBlas, EArdaDependencyAccess::Read, EArdaRHIResourceState::AccelStructRead)
		ARDA_NODE_ACCELERATION_STRUCTURE(mTlas, EArdaDependencyAccess::Write, EArdaRHIResourceState::AccelStructWrite)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(EArdaRHIAccelStructBuildFlags,
		    mBuildFlags,
		    EArdaRHIAccelStructBuildFlags::PreferFastTrace)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mWorkspaceBytes, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCornellUploadFrameParameters)
		ARDA_NODE_BUFFER(mConstants, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<FArdaCornellFrameInput>, mFrame)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mWorkspaceBytes, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCornellAccumulateParameters)
		ARDA_NODE_SHADER_BUFFER(mRadiance, FArdaAccumulateCornellSamplesShader::FArdaParameters, mSampleRadiance)
		ARDA_NODE_SHADER_TEXTURE(mAccumulation, FArdaAccumulateCornellSamplesShader::FArdaParameters, mAccumulation)
		ARDA_NODE_SHADER_BUFFER(mConstants, FArdaAccumulateCornellSamplesShader::FArdaParameters, mFrame)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mGroupCountX, 1)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mGroupCountY, 1)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mWorkspaceBytes, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCornellPresentParameters)
		ARDA_NODE_SHADER_TEXTURE(mAccumulation, FArdaCornellPresentPixelShader::FArdaParameters, mAccumulation)
		ARDA_NODE_SHADER_BUFFER(mConstants, FArdaCornellPresentPixelShader::FArdaParameters, mFrame)
		ARDA_NODE_COLOR_TARGET(mColor)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mWidth, 1)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mHeight, 1)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mWorkspaceBytes, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	class FArdaCornellGeometryNode final
	    : public TArdaNodeDefinition<FArdaCornellGeometryNode, FArdaCornellGeometryParameters, EArdaNodeType::Compute>
	{
	public:
		using FArdaState = FArdaCornellScenePipelineState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaCornellGeometryNode, CornellGeometry);

	class FArdaCornellBuildBlasNode final
	    : public TArdaNodeDefinition<FArdaCornellBuildBlasNode, FArdaCornellBuildBlasParameters, EArdaNodeType::Compute>
	{
	public:
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters& Parameters);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaCornellBuildBlasNode, CornellBuildBlas);

	class FArdaCornellCompactBlasNode final : public TArdaNodeDefinition<FArdaCornellCompactBlasNode,
	                                              FArdaCornellCompactBlasParameters,
	                                              EArdaNodeType::Compute>
	{
	public:
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters& Parameters);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaCornellCompactBlasNode, CornellCompactBlas);

	class FArdaCornellBuildTlasNode final
	    : public TArdaNodeDefinition<FArdaCornellBuildTlasNode, FArdaCornellBuildTlasParameters, EArdaNodeType::Compute>
	{
	public:
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters& Parameters);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaCornellBuildTlasNode, CornellBuildTlas);

	class FArdaCornellUploadFrameNode final : public TArdaNodeDefinition<FArdaCornellUploadFrameNode,
	                                              FArdaCornellUploadFrameParameters,
	                                              EArdaNodeType::Copy>
	{
	public:
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P);
		static eastl::string GetCanonicalKey(const FArdaParameters& Parameters);
		static FArdaRHIStatus Validate(const FArdaParameters& Parameters);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaCornellUploadFrameNode, CornellUploadFrame);

	class FArdaCornellAccumulateNode final : public TArdaNodeDefinition<FArdaCornellAccumulateNode,
	                                             FArdaCornellAccumulateParameters,
	                                             EArdaNodeType::Compute>
	{
	public:
		using FArdaState = FArdaCornellScenePipelineState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaCornellAccumulateNode, CornellAccumulate);

	class FArdaCornellPresentNode final
	    : public TArdaNodeDefinition<FArdaCornellPresentNode, FArdaCornellPresentParameters, EArdaNodeType::Graphics>
	{
	public:
		using FArdaState = FArdaCornellScenePipelineState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaCornellPresentNode, CornellPresent);
}

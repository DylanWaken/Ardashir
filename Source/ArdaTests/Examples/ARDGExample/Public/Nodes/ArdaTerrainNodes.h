#pragma once

#include "ArdaTerrainNodeParameters.h"
#include "RHI/Shaders/ArdaShaderType.h"

namespace arda
{
	struct FArdaTerrainPipelineState;

	class FArdaGenerateTerrainShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_SRV(mSettings, 0, 0, EArdaRHIShaderStage::Compute)
			ARDA_SHADER_TEXTURE_UAV(mHeightmap, 0, 0, EArdaRHIShaderStage::Compute)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaGenerateTerrainShader);
	};

	class FArdaErodeTerrainShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_TEXTURE_SRV(mSource, 0, 0, EArdaRHIShaderStage::Compute)
			ARDA_SHADER_TEXTURE_UAV(mHeightmap, 0, 0, EArdaRHIShaderStage::Compute)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaErodeTerrainShader);
	};

	class FArdaTriangulateTerrainShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_TEXTURE_SRV(mHeightmap, 0, 0, EArdaRHIShaderStage::Compute)
			ARDA_SHADER_BUFFER_UAV(mTerrainVertices, 0, 0, EArdaRHIShaderStage::Compute)
			ARDA_SHADER_BUFFER_UAV(mTerrainIndices, 1, 0, EArdaRHIShaderStage::Compute)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaTriangulateTerrainShader);
	};

	class FArdaTerrainVertexShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_CONSTANT_BUFFER(mCamera, 0, 0, EArdaRHIShaderStage::Vertex)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaTerrainVertexShader);
	};

	class FArdaTerrainPixelShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_TEXTURE_SRV(mHeightmap, 0, 0, EArdaRHIShaderStage::Pixel)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaTerrainPixelShader);
	};

	class FArdaTerrainOverlayPixelShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_TEXTURE_SRV(mSource, 0, 0, EArdaRHIShaderStage::Pixel)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaTerrainOverlayPixelShader);
	};

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTerrainUploadSettingsParameters)
		ARDA_NODE_BUFFER(mDestination, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<FArdaTerrainFrameInputs>, mInputs)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTerrainUploadCameraParameters)
		ARDA_NODE_BUFFER(mDestination, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<FArdaTerrainFrameInputs>, mInputs)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTerrainGenerateParameters)
		ARDA_NODE_SHADER_BUFFER(mSettings, FArdaGenerateTerrainShader::FArdaParameters, mSettings)
		ARDA_NODE_SHADER_TEXTURE(mHeightmap, FArdaGenerateTerrainShader::FArdaParameters, mHeightmap)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTerrainErodeParameters)
		ARDA_NODE_SHADER_TEXTURE(mSource, FArdaErodeTerrainShader::FArdaParameters, mSource)
		ARDA_NODE_SHADER_TEXTURE(mHeightmap, FArdaErodeTerrainShader::FArdaParameters, mHeightmap)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTerrainTriangulateParameters)
		ARDA_NODE_SHADER_TEXTURE(mHeightmap, FArdaTriangulateTerrainShader::FArdaParameters, mHeightmap)
		ARDA_NODE_SHADER_BUFFER(mVertices, FArdaTriangulateTerrainShader::FArdaParameters, mTerrainVertices)
		ARDA_NODE_SHADER_BUFFER(mIndices, FArdaTriangulateTerrainShader::FArdaParameters, mTerrainIndices)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTerrainDrawParameters)
		ARDA_NODE_SHADER_TEXTURE(mHeightmap, FArdaTerrainPixelShader::FArdaParameters, mHeightmap)
		ARDA_NODE_BUFFER(mVertices, EArdaDependencyAccess::Read, EArdaRHIResourceState::VertexBuffer)
		ARDA_NODE_BUFFER(mIndices, EArdaDependencyAccess::Read, EArdaRHIResourceState::IndexBuffer)
		ARDA_NODE_SHADER_BUFFER(mCamera, FArdaTerrainVertexShader::FArdaParameters, mCamera)
		ARDA_NODE_COLOR_TARGET(mColor)
		ARDA_NODE_DEPTH_TARGET(mDepth, EArdaDependencyAccess::Write)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mWidth, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mHeight, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(EArdaRHIFormat, mColorFormat, EArdaRHIFormat::RGBA8UNorm)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTerrainOverlayParameters)
		ARDA_NODE_SHADER_TEXTURE(mSource, FArdaTerrainOverlayPixelShader::FArdaParameters, mSource)
		ARDA_NODE_COLOR_TARGET(mColor)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mWidth, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mHeight, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	class FArdaTerrainUploadSettingsNode final : public TArdaNodeDefinition<FArdaTerrainUploadSettingsNode,
	                                                 FArdaTerrainUploadSettingsParameters,
	                                                 EArdaNodeType::Copy>
	{
	public:
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P);
		static eastl::string GetCanonicalKey(const FArdaParameters& Parameters);
		static FArdaRHIStatus Validate(const FArdaParameters& Parameters);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTerrainUploadSettingsNode, TerrainUploadSettings);

	class FArdaTerrainUploadCameraNode final : public TArdaNodeDefinition<FArdaTerrainUploadCameraNode,
	                                               FArdaTerrainUploadCameraParameters,
	                                               EArdaNodeType::Copy>
	{
	public:
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P);
		static eastl::string GetCanonicalKey(const FArdaParameters& Parameters);
		static FArdaRHIStatus Validate(const FArdaParameters& Parameters);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTerrainUploadCameraNode, TerrainUploadCamera);

	class FArdaTerrainGenerateNode final
	    : public TArdaNodeDefinition<FArdaTerrainGenerateNode, FArdaTerrainGenerateParameters, EArdaNodeType::Compute>
	{
	public:
		using FArdaState = FArdaTerrainPipelineState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P);
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTerrainGenerateNode, TerrainGenerate);

	class FArdaTerrainErodeNode final
	    : public TArdaNodeDefinition<FArdaTerrainErodeNode, FArdaTerrainErodeParameters, EArdaNodeType::Compute>
	{
	public:
		using FArdaState = FArdaTerrainPipelineState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P);
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTerrainErodeNode, TerrainErode);

	class FArdaTerrainTriangulateNode final : public TArdaNodeDefinition<FArdaTerrainTriangulateNode,
	                                              FArdaTerrainTriangulateParameters,
	                                              EArdaNodeType::Compute>
	{
	public:
		using FArdaState = FArdaTerrainPipelineState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P);
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTerrainTriangulateNode, TerrainTriangulate);

	class FArdaTerrainDrawNode final
	    : public TArdaNodeDefinition<FArdaTerrainDrawNode, FArdaTerrainDrawParameters, EArdaNodeType::Graphics>
	{
	public:
		using FArdaState = FArdaTerrainPipelineState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P);
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTerrainDrawNode, TerrainDraw);

	class FArdaTerrainOverlayNode final
	    : public TArdaNodeDefinition<FArdaTerrainOverlayNode, FArdaTerrainOverlayParameters, EArdaNodeType::Graphics>
	{
	public:
		using FArdaState = FArdaTerrainPipelineState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTerrainOverlayNode, TerrainOverlay);
}

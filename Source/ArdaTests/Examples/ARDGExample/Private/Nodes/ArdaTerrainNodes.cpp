#include "ArdaARDGExamplePch.h"
#include "Nodes/ArdaTerrainNodes.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"

namespace arda
{
	ARDA_DEFINE_GRAPH_NODE(FArdaTerrainUploadSettingsNode, TerrainUploadSettings);
	ARDA_DEFINE_GRAPH_NODE(FArdaTerrainUploadCameraNode, TerrainUploadCamera);
	ARDA_DEFINE_GRAPH_NODE(FArdaTerrainGenerateNode, TerrainGenerate);
	ARDA_DEFINE_GRAPH_NODE(FArdaTerrainErodeNode, TerrainErode);
	ARDA_DEFINE_GRAPH_NODE(FArdaTerrainTriangulateNode, TerrainTriangulate);
	ARDA_DEFINE_GRAPH_NODE(FArdaTerrainDrawNode, TerrainDraw);
	ARDA_DEFINE_GRAPH_NODE(FArdaTerrainOverlayNode, TerrainOverlay);

	class FArdaTerrainOverlayVertexShader final : public FArdaGlobalShader
	{
	public:
		ARDA_DECLARE_GLOBAL_SHADER(FArdaTerrainOverlayVertexShader);
	};

	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaGenerateTerrainShader,
	    "/ArdaTests/ARDGExample/ArdaTerrain.hlsl",
	    "TerrainGenerateCS",
	    "GenerateNoiseHeightmapCS",
	    EArdaRHIShaderStage::Compute)
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaErodeTerrainShader,
	    "/ArdaTests/ARDGExample/ArdaTerrain.hlsl",
	    "TerrainErodeCS",
	    "ErodeHeightmapCS",
	    EArdaRHIShaderStage::Compute)
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaTriangulateTerrainShader,
	    "/ArdaTests/ARDGExample/ArdaTerrain.hlsl",
	    "TerrainTriangulateCS",
	    "TriangulateTerrainCS",
	    EArdaRHIShaderStage::Compute)
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaTerrainVertexShader,
	    "/ArdaTests/ARDGExample/ArdaTerrain.hlsl",
	    "TerrainVS",
	    "TerrainVS",
	    EArdaRHIShaderStage::Vertex)
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaTerrainPixelShader,
	    "/ArdaTests/ARDGExample/ArdaTerrain.hlsl",
	    "TerrainPS",
	    "TerrainPS",
	    EArdaRHIShaderStage::Pixel)
	ARDA_IMPLEMENT_GLOBAL_SHADER_WITHOUT_PARAMETERS(FArdaTerrainOverlayVertexShader,
	    "/ArdaTests/ARDGExample/ArdaTerrain.hlsl",
	    "TerrainOverlayVS",
	    "TerrainOverlayVS",
	    EArdaRHIShaderStage::Vertex)
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaTerrainOverlayPixelShader,
	    "/ArdaTests/ARDGExample/ArdaTerrain.hlsl",
	    "TerrainOverlayPS",
	    "TerrainOverlayPS",
	    EArdaRHIShaderStage::Pixel)

	struct FArdaTerrainPipelineState
	{
		FArdaGlobalShaderMap mShaderMap;
		eastl::shared_ptr<const FArdaInductorPipelineConfiguration> mConfiguration;
	};

	namespace
	{
		constexpr uint32_t DivideRoundUp(uint32_t Value, uint32_t Divisor)
		{
			return (Value + Divisor - 1) / Divisor;
		}

		FArdaRHIStatus TerrainShaderError(const FArdaGlobalShaderMap& Map)
		{
			const auto Diagnostics = Map.GetDiagnostics();
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    Diagnostics.empty() ? "Terrain node shader initialization failed."
			                        : Diagnostics.back().mMessage.c_str());
		}

		FArdaRHIStatus DeclareHeightmap(FArdaDependencyResourceContext& C, FArdaGraphTexture& Target)
		{
			FArdaRHITextureDesc D;
			D.mWidth = ArdaTerrainHeightmapWidth;
			D.mHeight = ArdaTerrainHeightmapHeight;
			D.mFormat = EArdaRHIFormat::R32Float;
			D.mUsage = EArdaRHITextureUsage::ShaderResource | EArdaRHITextureUsage::UnorderedAccess;
			return C.Texture(Target, "Heightmap", D);
		}

		FArdaDependencyNodeDesc DescribePipeline(const FArdaTerrainPipelineState& State, EArdaPipelineStateKind Kind)
		{
			FArdaDependencyNodeDesc D;
			D.mPipelines = {{"default", 0, Kind, {}, State.mConfiguration}};
			D.mEstimatedCost = 8;
			return D;
		}

		TArdaRHIResult<eastl::shared_ptr<const FArdaTerrainPipelineState>> PrepareComputeState(FArdaRHIDeviceRef Device,
		    const FArdaShaderType& ShaderType,
		    const char* DebugName)
		{
			if (!Device)
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "This node requires an initialized device.")};
			}
			auto State = eastl::make_shared<FArdaTerrainPipelineState>();
			if (!State->mShaderMap.Initialize(Device))
			{
				return {{}, TerrainShaderError(State->mShaderMap)};
			}
			const auto* Shader = State->mShaderMap.Find(ShaderType);
			if (!Shader)
			{
				return {{}, TerrainShaderError(State->mShaderMap)};
			}
			auto Configuration = eastl::make_shared<FArdaInductorPipelineConfiguration>();
			Configuration->mKind = EArdaPipelineStateKind::Compute;
			Configuration->mCompute = FArdaComputePipelineStateInitializer::FromGlobalShader(*Shader, DebugName);
			State->mConfiguration = eastl::move(Configuration);
			return {eastl::move(State), {}};
		}

		eastl::string BuildUploadKey(const FArdaGraphBuffer& Destination,
		    const eastl::shared_ptr<FArdaTerrainFrameInputs>& Inputs)
		{
			FArdaDependencyKeyBuilder Key;
			Key.Resource(Destination);
			Key.Value(reinterpret_cast<uintptr_t>(Inputs.get()));
			return Key.Build();
		}

		FArdaRHIStatus ValidateInputs(const eastl::shared_ptr<FArdaTerrainFrameInputs>& Inputs)
		{
			return Inputs ? FArdaRHIStatus{}
			              : FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			                    "Terrain upload requires retained frame inputs.");
		}
	}

	FArdaRHIStatus FArdaTerrainUploadSettingsNode::DeclareResources(FArdaDependencyResourceContext& C,
	    FArdaParameters& P)
	{
		FArdaRHIBufferDesc D;
		D.mByteSize = sizeof(FArdaTerrainSettings);
		D.mStructureStride = sizeof(FArdaTerrainSettings);
		D.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::ShaderResource;
		return C.Buffer(P.mDestination, "Destination", D);
	}

	FArdaDependencyNodeMetadata FArdaTerrainUploadSettingsNode::GetMetadata()
	{
		return {"example.terrain.upload-settings", 1};
	}

	eastl::string FArdaTerrainUploadSettingsNode::GetCanonicalKey(const FArdaParameters& P)
	{
		return BuildUploadKey(P.mDestination, P.mInputs);
	}

	FArdaRHIStatus FArdaTerrainUploadSettingsNode::Validate(const FArdaParameters& P)
	{
		return ValidateInputs(P.mInputs);
	}

	FArdaRHIStatus FArdaTerrainUploadSettingsNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return C.GetCommands().WriteBuffer(*C.GetBuffer(P.mDestination),
		    &P.mInputs->mSettings,
		    sizeof(FArdaTerrainSettings));
	}

	FArdaRHIStatus FArdaTerrainUploadCameraNode::DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
	{
		FArdaRHIBufferDesc D;
		D.mByteSize = sizeof(FArdaShaderCameraMatrices);
		D.mStructureStride = 0;
		D.mUsage = EArdaRHIBufferUsage::Constant;
		return C.Buffer(P.mDestination, "Destination", D);
	}

	FArdaDependencyNodeMetadata FArdaTerrainUploadCameraNode::GetMetadata()
	{
		return {"example.terrain.upload-camera", 1};
	}

	eastl::string FArdaTerrainUploadCameraNode::GetCanonicalKey(const FArdaParameters& P)
	{
		return BuildUploadKey(P.mDestination, P.mInputs);
	}

	FArdaRHIStatus FArdaTerrainUploadCameraNode::Validate(const FArdaParameters& P)
	{
		return ValidateInputs(P.mInputs);
	}

	FArdaRHIStatus FArdaTerrainUploadCameraNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		const FArdaShaderCameraMatrices Camera = PackArdaShaderCameraMatrices(P.mInputs->mCamera);
		return C.GetCommands().WriteBuffer(*C.GetBuffer(P.mDestination), &Camera, sizeof(Camera));
	}

	FArdaRHIStatus FArdaTerrainGenerateNode::DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
	{
		return DeclareHeightmap(C, P.mHeightmap);
	}

	FArdaDependencyNodeMetadata FArdaTerrainGenerateNode::GetMetadata()
	{
		return {"example.terrain.generate", 1};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaTerrainPipelineState>> FArdaTerrainGenerateNode::Prepare(
	    FArdaRHIDeviceRef Device)
	{
		return PrepareComputeState(eastl::move(Device),
		    FArdaGenerateTerrainShader::GetStaticType(),
		    "Generate terrain");
	}

	FArdaDependencyNodeDesc FArdaTerrainGenerateNode::Describe(const FArdaParameters&, const FArdaState& Prepared)
	{
		return DescribePipeline(Prepared, EArdaPipelineStateKind::Compute);
	}

	FArdaRHIStatus FArdaTerrainGenerateNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters&,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		if (auto S = C.SetComputeState(); !S)
		{
			return S;
		}
		C.GetCommands().Dispatch(DivideRoundUp(ArdaTerrainHeightmapWidth, 8),
		    DivideRoundUp(ArdaTerrainHeightmapHeight, 8),
		    1);
		return {};
	}

	FArdaRHIStatus FArdaTerrainErodeNode::DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
	{
		return DeclareHeightmap(C, P.mHeightmap);
	}

	FArdaDependencyNodeMetadata FArdaTerrainErodeNode::GetMetadata()
	{
		return {"example.terrain.erode", 1};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaTerrainPipelineState>> FArdaTerrainErodeNode::Prepare(
	    FArdaRHIDeviceRef Device)
	{
		return PrepareComputeState(eastl::move(Device), FArdaErodeTerrainShader::GetStaticType(), "Erode terrain");
	}

	FArdaDependencyNodeDesc FArdaTerrainErodeNode::Describe(const FArdaParameters&, const FArdaState& Prepared)
	{
		return DescribePipeline(Prepared, EArdaPipelineStateKind::Compute);
	}

	FArdaRHIStatus FArdaTerrainErodeNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters&,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		if (auto S = C.SetComputeState(); !S)
		{
			return S;
		}
		C.GetCommands().Dispatch(DivideRoundUp(ArdaTerrainHeightmapWidth, 8),
		    DivideRoundUp(ArdaTerrainHeightmapHeight, 8),
		    1);
		return {};
	}

	FArdaRHIStatus FArdaTerrainTriangulateNode::DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
	{
		FArdaRHIBufferDesc D;
		D.mByteSize = uint64_t(ArdaTerrainVertexCount) * sizeof(FArdaTerrainVertex);
		D.mStructureStride = sizeof(FArdaTerrainVertex);
		D.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::Vertex;
		if (auto S = C.Buffer(P.mVertices, "Vertices", D); !S)
		{
			return S;
		}
		D.mByteSize = uint64_t(ArdaTerrainIndexCount) * sizeof(uint32_t);
		D.mStructureStride = sizeof(uint32_t);
		D.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::Index;
		return C.Buffer(P.mIndices, "Indices", D);
	}

	FArdaDependencyNodeMetadata FArdaTerrainTriangulateNode::GetMetadata()
	{
		return {"example.terrain.triangulate", 1};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaTerrainPipelineState>> FArdaTerrainTriangulateNode::Prepare(
	    FArdaRHIDeviceRef Device)
	{
		return PrepareComputeState(eastl::move(Device),
		    FArdaTriangulateTerrainShader::GetStaticType(),
		    "Triangulate terrain");
	}

	FArdaDependencyNodeDesc FArdaTerrainTriangulateNode::Describe(const FArdaParameters&, const FArdaState& Prepared)
	{
		return DescribePipeline(Prepared, EArdaPipelineStateKind::Compute);
	}

	FArdaRHIStatus FArdaTerrainTriangulateNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters&,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		if (auto S = C.SetComputeState(); !S)
		{
			return S;
		}
		C.GetCommands().Dispatch(DivideRoundUp(ArdaTerrainHeightmapWidth - 1, 8),
		    DivideRoundUp(ArdaTerrainHeightmapHeight - 1, 8),
		    1);
		return {};
	}

	FArdaRHIStatus FArdaTerrainDrawNode::DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
	{
		FArdaRHITextureDesc D;
		D.mWidth = P.mWidth;
		D.mHeight = P.mHeight;
		D.mFormat = P.mColorFormat;
		D.mUsage = EArdaRHITextureUsage::RenderTarget | EArdaRHITextureUsage::ShaderResource;
		if (auto S = C.Texture(P.mColor, "Color", D); !S)
		{
			return S;
		}
		D.mFormat = EArdaRHIFormat::D32;
		D.mUsage = EArdaRHITextureUsage::DepthStencil;
		return C.Texture(P.mDepth, "Depth", D);
	}

	FArdaDependencyNodeMetadata FArdaTerrainDrawNode::GetMetadata()
	{
		return {"example.terrain.draw", 1};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaTerrainPipelineState>> FArdaTerrainDrawNode::Prepare(
	    FArdaRHIDeviceRef Device)
	{
		if (!Device)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "This node requires an initialized device.")};
		}
		auto State = eastl::make_shared<FArdaTerrainPipelineState>();
		if (!State->mShaderMap.Initialize(Device))
		{
			return {{}, TerrainShaderError(State->mShaderMap)};
		}
		const auto* VertexShader = State->mShaderMap.Find(FArdaTerrainVertexShader::GetStaticType());
		const auto* PixelShader = State->mShaderMap.Find(FArdaTerrainPixelShader::GetStaticType());
		if (!VertexShader || !PixelShader)
		{
			return {{}, TerrainShaderError(State->mShaderMap)};
		}
		eastl::vector<FArdaRHIVertexAttributeDesc> Attributes(1);
		Attributes[0].mSemanticName = "POSITION";
		Attributes[0].mFormat = EArdaRHIFormat::RGB32Float;
		Attributes[0].mOffset = offsetof(FArdaTerrainVertex, mPosition);
		Attributes[0].mElementStride = sizeof(FArdaTerrainVertex);
		auto InputLayout = Device->CreateInputLayout(Attributes);
		if (!InputLayout)
		{
			return {{}, InputLayout.mStatus};
		}
		auto Configuration = eastl::make_shared<FArdaInductorPipelineConfiguration>();
		Configuration->mKind = EArdaPipelineStateKind::Graphics;
		FArdaRHIGraphicsPipelineDesc FixedState;
		FixedState.mRasterState.mCullMode = EArdaRHICullMode::None;
		FixedState.mDepthStencilState.mDepthFunc = EArdaRHIComparisonFunc::GreaterOrEqual;
		FixedState.mSampleCount = 0;
		FixedState.mDebugName = "Terrain pipeline";
		Configuration->mGraphics = FArdaGraphicsPipelineStateInitializer::FromGlobalShaders(*VertexShader,
		    PixelShader,
		    eastl::move(InputLayout.mValue),
		    FixedState);
		State->mConfiguration = eastl::move(Configuration);
		return {eastl::move(State), {}};
	}

	FArdaDependencyNodeDesc FArdaTerrainDrawNode::Describe(const FArdaParameters&, const FArdaState& Prepared)
	{
		return DescribePipeline(Prepared, EArdaPipelineStateKind::Graphics);
	}

	FArdaRHIStatus FArdaTerrainDrawNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		if (auto S = C.GetCommands().ClearTexture(*C.GetTexture(P.mColor), {}, {0.004f, 0.007f, 0.009f, 1.f}); !S)
		{
			return S;
		}
		if (auto S = C.GetCommands().ClearDepthStencilTexture(*C.GetTexture(P.mDepth), {}, true, 0.f, false, 0); !S)
		{
			return S;
		}
		FArdaRHIGraphicsState State;
		State.mVertexBuffers = {{C.GetBuffer(P.mVertices), 0, 0}};
		State.mIndexBuffer = C.GetBuffer(P.mIndices);
		State.mIndexFormat = EArdaRHIFormat::R32UInt;
		State.mViewports = {{0.f, float(P.mWidth), 0.f, float(P.mHeight), 0.f, 1.f}};
		State.mScissors = {{0, int32_t(P.mWidth), 0, int32_t(P.mHeight)}};
		if (auto S = C.SetGraphicsState(State); !S)
		{
			return S;
		}
		C.GetCommands().DrawIndexed({ArdaTerrainIndexCount});
		return {};
	}

	FArdaDependencyNodeMetadata FArdaTerrainOverlayNode::GetMetadata()
	{
		return {"example.terrain.overlay", 1};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaTerrainPipelineState>> FArdaTerrainOverlayNode::Prepare(
	    FArdaRHIDeviceRef Device)
	{
		if (!Device)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "This node requires an initialized device.")};
		}
		auto State = eastl::make_shared<FArdaTerrainPipelineState>();
		if (!State->mShaderMap.Initialize(Device))
		{
			return {{}, TerrainShaderError(State->mShaderMap)};
		}
		const auto* VertexShader = State->mShaderMap.Find(FArdaTerrainOverlayVertexShader::GetStaticType());
		const auto* PixelShader = State->mShaderMap.Find(FArdaTerrainOverlayPixelShader::GetStaticType());
		if (!VertexShader || !PixelShader)
		{
			return {{}, TerrainShaderError(State->mShaderMap)};
		}
		auto Configuration = eastl::make_shared<FArdaInductorPipelineConfiguration>();
		Configuration->mKind = EArdaPipelineStateKind::Graphics;
		FArdaRHIGraphicsPipelineDesc FixedState;
		FixedState.mRasterState.mCullMode = EArdaRHICullMode::None;
		FixedState.mDepthStencilState.mbDepthTest = false;
		FixedState.mDepthStencilState.mbDepthWrite = false;
		FixedState.mSampleCount = 0;
		FixedState.mDebugName = "Terrain overlay pipeline";
		Configuration->mGraphics =
		    FArdaGraphicsPipelineStateInitializer::FromGlobalShaders(*VertexShader, PixelShader, {}, FixedState);
		State->mConfiguration = eastl::move(Configuration);
		return {eastl::move(State), {}};
	}

	FArdaDependencyNodeDesc FArdaTerrainOverlayNode::Describe(const FArdaParameters&, const FArdaState& Prepared)
	{
		return DescribePipeline(Prepared, EArdaPipelineStateKind::Graphics);
	}

	FArdaRHIStatus FArdaTerrainOverlayNode::Record(FArdaDependencyExecutionContext& C,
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

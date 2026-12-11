#include "ArdaBackend.h"
#include "ArdaGraphTestHelpers.h"
#include "ArdaGraphTestNodeTypes.h"
#include "ArdaTestBackend.h"
#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "Graph/DefaultNodes/ArdaGraphicsOperations.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Graph/Node/ArdaGraphicsStageNode.h"
#include "Inductor/Rules/ArdaInductorGraphInternal.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"
#include "RHI/Shaders/ArdaShaderCompiler.h"

#include <gtest/gtest.h>
#include <cstring>

namespace arda::graphics_stage_gpu_tests
{
	struct FArdaVertex
	{
		float mPosition[4];
		float mColor[4];
	};

	// ================================
	// Global test shaders
	// ================================

	class FArdaStageVertexShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_SRV(mInput, 0, 0, EArdaRHIShaderStage::Vertex)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaStageVertexShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaStageVertexShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaGraphicsStageCapture.hlsl",
	    "StageCaptureVertex",
	    "StageVS",
	    EArdaRHIShaderStage::Vertex)

	class FArdaStagePixelShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_SRV(mInput, 0, 0, EArdaRHIShaderStage::Pixel)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaStagePixelShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaStagePixelShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaGraphicsStageCapture.hlsl",
	    "StageCapturePixel",
	    "StagePS",
	    EArdaRHIShaderStage::Pixel)

	class FArdaVertexCaptureShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_SRV(mInput, 0, 0, EArdaRHIShaderStage::Compute)
			ARDA_SHADER_BUFFER_UAV(mOutput, 0, 0, EArdaRHIShaderStage::Compute)
			ARDA_SHADER_PUSH_CONSTANTS(uint32_t, mCapacity, 0, 0, EArdaRHIShaderStage::Compute)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaVertexCaptureShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaVertexCaptureShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaGraphicsStageCapture.hlsl",
	    "StageCaptureVertices",
	    "CaptureVerticesCS",
	    EArdaRHIShaderStage::Compute)

	class FArdaFragmentCaptureShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_UAV(mOutput, 1, 0, EArdaRHIShaderStage::Pixel)
			ARDA_SHADER_PUSH_CONSTANTS(uint32_t, mCapacity, 0, 0, EArdaRHIShaderStage::Pixel)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaFragmentCaptureShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaFragmentCaptureShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaGraphicsStageCapture.hlsl",
	    "StageCaptureFragments",
	    "CaptureFragmentsPS",
	    EArdaRHIShaderStage::Pixel)

	class FArdaStageGeometryShader final : public FArdaGlobalShader
	{
	public:
		ARDA_DECLARE_GLOBAL_SHADER(FArdaStageGeometryShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER_WITHOUT_PARAMETERS(FArdaStageGeometryShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaGraphicsStageExpanded.hlsl",
	    "StageExpandedGeometry",
	    "StageGS",
	    EArdaRHIShaderStage::Geometry)

	class FArdaStageHullShader final : public FArdaGlobalShader
	{
	public:
		ARDA_DECLARE_GLOBAL_SHADER(FArdaStageHullShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER_WITHOUT_PARAMETERS(FArdaStageHullShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaGraphicsStageExpanded.hlsl",
	    "StageExpandedHull",
	    "StageHS",
	    EArdaRHIShaderStage::Hull)

	class FArdaStageDomainShader final : public FArdaGlobalShader
	{
	public:
		ARDA_DECLARE_GLOBAL_SHADER(FArdaStageDomainShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER_WITHOUT_PARAMETERS(FArdaStageDomainShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaGraphicsStageExpanded.hlsl",
	    "StageExpandedDomain",
	    "StageDS",
	    EArdaRHIShaderStage::Domain)

	class FArdaStageAmplificationShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_SRV(mInput, 0, 0, EArdaRHIShaderStage::Amplification)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaStageAmplificationShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaStageAmplificationShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaGraphicsStageExpanded.hlsl",
	    "StageExpandedAmplification",
	    "StageAS",
	    EArdaRHIShaderStage::Amplification)

	class FArdaStageMeshShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_SRV(mInput, 0, 0, EArdaRHIShaderStage::Mesh)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaStageMeshShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaStageMeshShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaGraphicsStageExpanded.hlsl",
	    "StageExpandedMesh",
	    "StageMS",
	    EArdaRHIShaderStage::Mesh)

	class FArdaStagePayloadMeshShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_SRV(mInput, 0, 0, EArdaRHIShaderStage::Mesh)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaStagePayloadMeshShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaStagePayloadMeshShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaGraphicsStageExpanded.hlsl",
	    "StageExpandedPayloadMesh",
	    "StagePayloadMS",
	    EArdaRHIShaderStage::Mesh)

	class FArdaAutomaticInstanceVertexShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaAutomaticInstanceVertexShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaAutomaticInstanceVertexShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaAutomaticInstancing.hlsl",
	    "AutomaticInstanceVertex",
	    "InstancingVS",
	    EArdaRHIShaderStage::Vertex)

	class FArdaAutomaticInstancePixelShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_PUSH_CONSTANTS(uint32_t, mTint, 0, 0, EArdaRHIShaderStage::Pixel)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaAutomaticInstancePixelShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaAutomaticInstancePixelShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaAutomaticInstancing.hlsl",
	    "AutomaticInstancePixel",
	    "InstancingPS",
	    EArdaRHIShaderStage::Pixel)

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaVertexStorageParameters)
		ARDA_SHADER_BUFFER_UAV(mOutput, 0, 0, EArdaRHIShaderStage::Vertex)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	TEST(ArdaGraphicsStageStorage, ShaderSchemasInferPixelAndVertexStorageAdmission)
	{
		FArdaDependencyGraph::FArdaImpl Graph;
		FArdaRHICapabilities Caps;

		FArdaDependencyNodeDesc Pixel;
		Pixel.mGraphicsStage = EArdaGraphicsStage::Pixel;
		Pixel.BindShader<FArdaFragmentCaptureShader::FArdaParameters>({});
		InferArdaNodeRequirements(Graph, EArdaDependencyNodeKind::Graphics, Pixel);
		EXPECT_TRUE(Pixel.mRequirements.mFeatures.Contains("shader.fragment-stores-and-atomics"));
		EXPECT_FALSE(Caps.Evaluate(Pixel.mRequirements.mFeatures).IsSupported());
		Caps.mbFragmentShaderStoresAndAtomics = true;
		EXPECT_TRUE(Caps.Evaluate(Pixel.mRequirements.mFeatures).IsSupported());

		FArdaDependencyNodeDesc Vertex;
		Vertex.mGraphicsStage = EArdaGraphicsStage::Vertex;
		Vertex.BindShader<FArdaVertexStorageParameters>({});
		InferArdaNodeRequirements(Graph, EArdaDependencyNodeKind::Graphics, Vertex);
		EXPECT_TRUE(Vertex.mRequirements.mFeatures.Contains("shader.vertex-stores-and-atomics"));
		EXPECT_FALSE(Caps.Evaluate(Vertex.mRequirements.mFeatures).IsSupported());
		Caps.mbVertexShaderStoresAndAtomics = true;
		EXPECT_TRUE(Caps.Evaluate(Vertex.mRequirements.mFeatures).IsSupported());

		FArdaDependencyNodeDesc Compute;
		Compute.BindShader<FArdaVertexCaptureShader::FArdaParameters>({});
		InferArdaNodeRequirements(Graph, EArdaDependencyNodeKind::Compute, Compute);
		EXPECT_FALSE(Compute.mRequirements.mFeatures.Contains("shader.fragment-stores-and-atomics"));
		EXPECT_FALSE(Compute.mRequirements.mFeatures.Contains("shader.vertex-stores-and-atomics"));
	}

	// ================================
	// Stage node definitions & helpers
	// ================================

	using FArdaShaderState = graph_test_helpers::FArdaPreparedTestShaderState;

	template <class Shader>
	auto PrepareShader(FArdaRHIDeviceRef Device, FArdaRHIInputLayoutRef InputLayout = {})
	{
		return graph_test_helpers::PrepareTestShader<Shader>(eastl::move(Device), eastl::move(InputLayout));
	}

	inline FArdaDependencyShaderValue MakeUintConstant(const char* Member, uint32_t Value)
	{
		return graph_test_helpers::MakeUintShaderValue(Member, Value);
	}

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaVertexCaptureParameters)
		ARDA_NODE_SHADER_BUFFER(mInput, FArdaVertexCaptureShader::FArdaParameters, mInput)
		ARDA_NODE_SHADER_BUFFER(mOutput, FArdaVertexCaptureShader::FArdaParameters, mOutput)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCount, 3)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbKeepDispatch, false)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaVertexCaptureNode final
	    : TArdaNodeDefinition<FArdaVertexCaptureNode, FArdaVertexCaptureParameters, EArdaNodeType::Compute>
	{
		using FArdaState = FArdaShaderState;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.graphics-stage.capture-vertices", 1};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
		{
			return PrepareShader<FArdaVertexCaptureShader>(eastl::move(Device));
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState& State)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.BindShader<FArdaVertexCaptureShader::FArdaParameters>({},
			    "default",
			    {MakeUintConstant("mCapacity", P.mCount)});
			Desc.mbSideEffect = P.mbKeepDispatch;
			Desc.mPipelineStages = {State.mStage};
			Desc.mPipelines = {{"default", 0, EArdaPipelineStateKind::Compute}};
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			if (auto Status = Context.SetComputeState(); !Status)
			{
				return Status;
			}
			Context.GetCommands().Dispatch((P.mCount + 63) / 64, 1, 1);
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaVertexCaptureNode, CaptureStageVertices);
	ARDA_DEFINE_GRAPH_NODE(FArdaVertexCaptureNode, CaptureStageVertices);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaVertexStageParameters)
		ARDA_NODE_SHADER_BUFFER(mVertices, FArdaStageVertexShader::FArdaParameters, mInput)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCount, 3)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaVertexStageNode final
	    : TArdaNodeDefinition<FArdaVertexStageNode, FArdaVertexStageParameters, EArdaNodeType::Vertex>
	{
		using FArdaState = FArdaShaderState;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.graphics-stage.vertex", 1};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
		{
			return PrepareShader<FArdaStageVertexShader>(eastl::move(Device));
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState& State)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mPipelineStages = {State.mStage};
			return Desc;
		}

		static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext&,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&,
		    FArdaGraphicsWork& Work)
		{
			Work.mDraw.mVertexCount = P.mCount;
			return {};
		}

		static FArdaGraphBuffer FetchBuffer(FArdaGraphEdit& Edit,
		    const FArdaParameters& P,
		    const FArdaStageBufferRequest& Request)
		{
			const uint64_t Count = Request.mElementCount ? Request.mElementCount : P.mCount;
			if (!Count || Count > P.mCount)
			{
				Edit.ReportError(
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Invalid vertex capture count."));
				return {};
			}
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = Count * sizeof(FArdaVertex);
			Desc.mStructureStride = sizeof(FArdaVertex);
			Desc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess |
			    EArdaRHIBufferUsage::ShaderResource;
			auto Output = AllocateBuffer(Edit, Desc);
			CaptureStageVertices(Edit, P.mVertices, Output, uint32_t(Count));
			return Output;
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaVertexStageNode, StageVertices);
	ARDA_DEFINE_GRAPH_NODE(FArdaVertexStageNode, StageVertices);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaGeometryStageParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphVertices, mInput)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaHullStageParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphVertices, mInput)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaDomainStageParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphControlPoints, mInput)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaAmplificationStageParameters)
		ARDA_NODE_SHADER_BUFFER(mVertices, FArdaStageAmplificationShader::FArdaParameters, mInput)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaMeshStageParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphMeshPayload, mInput)
		ARDA_NODE_SHADER_BUFFER(mVertices, FArdaStageMeshShader::FArdaParameters, mInput)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaPayloadMeshStageParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphMeshPayload, mInput)
		ARDA_NODE_SHADER_BUFFER(mVertices, FArdaStagePayloadMeshShader::FArdaParameters, mInput)
	ARDA_END_NODE_PARAMETER_STRUCT()

	template <class Shader, class Parameters, EArdaGraphicsStage Stage>
	struct TArdaAdditionalShaderNode final
	    : TArdaNodeDefinition<TArdaAdditionalShaderNode<Shader, Parameters, Stage>, Parameters, ArdaTestNodeType(Stage)>
	{
		using FArdaParameters = Parameters;
		using FArdaState = FArdaShaderState;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {eastl::string("test.graphics-stage.") + Shader::GetStaticType().GetName(), 1};
		}

		static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters&)
		{
			FArdaDependencyNodeRequirements R;
			if constexpr (Stage == EArdaGraphicsStage::Geometry)
			{
				R.mFeatures.Require("shader.geometry");
			}
			if constexpr (Stage == EArdaGraphicsStage::Hull || Stage == EArdaGraphicsStage::Domain)
			{
				R.mFeatures.Require("shader.tessellation");
			}
			if constexpr (Stage == EArdaGraphicsStage::Mesh || Stage == EArdaGraphicsStage::Amplification)
			{
				R.mFeatures.Require("shader.mesh");
			}
			if constexpr (Stage == EArdaGraphicsStage::Amplification)
			{
				R.mFeatures.Require("shader.mesh-tier", 2);
			}
			return R;
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
		{
			return PrepareShader<Shader>(eastl::move(Device));
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState& State)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mPipelineStages = {State.mStage};
			return Desc;
		}
	};

	using FArdaTestGeometryStageNode =
	    TArdaAdditionalShaderNode<FArdaStageGeometryShader, FArdaGeometryStageParameters, EArdaGraphicsStage::Geometry>;
	using TArdaHullTestStageNode =
	    TArdaAdditionalShaderNode<FArdaStageHullShader, FArdaHullStageParameters, EArdaGraphicsStage::Hull>;
	using TArdaDomainTestStageNode =
	    TArdaAdditionalShaderNode<FArdaStageDomainShader, FArdaDomainStageParameters, EArdaGraphicsStage::Domain>;
	using TArdaAmplificationTestStageNode = TArdaAdditionalShaderNode<FArdaStageAmplificationShader,
	    FArdaAmplificationStageParameters,
	    EArdaGraphicsStage::Amplification>;
	using TArdaMeshTestStageNode =
	    TArdaAdditionalShaderNode<FArdaStageMeshShader, FArdaMeshStageParameters, EArdaGraphicsStage::Mesh>;
	using TArdaPayloadMeshTestStageNode = TArdaAdditionalShaderNode<FArdaStagePayloadMeshShader,
	    FArdaPayloadMeshStageParameters,
	    EArdaGraphicsStage::Mesh>;
	ARDA_DECLARE_GRAPH_NODE(FArdaTestGeometryStageNode, StageGeometry);
	ARDA_DEFINE_GRAPH_NODE(FArdaTestGeometryStageNode, StageGeometry);
	ARDA_DECLARE_GRAPH_NODE(TArdaHullTestStageNode, StageHull);
	ARDA_DEFINE_GRAPH_NODE(TArdaHullTestStageNode, StageHull);
	ARDA_DECLARE_GRAPH_NODE(TArdaDomainTestStageNode, StageDomain);
	ARDA_DEFINE_GRAPH_NODE(TArdaDomainTestStageNode, StageDomain);
	ARDA_DECLARE_GRAPH_NODE(TArdaAmplificationTestStageNode, StageAmplify);
	ARDA_DEFINE_GRAPH_NODE(TArdaAmplificationTestStageNode, StageAmplify);
	ARDA_DECLARE_GRAPH_NODE(TArdaMeshTestStageNode, StageMesh);
	ARDA_DEFINE_GRAPH_NODE(TArdaMeshTestStageNode, StageMesh);
	ARDA_DECLARE_GRAPH_NODE(TArdaPayloadMeshTestStageNode, StagePayloadMesh);
	ARDA_DEFINE_GRAPH_NODE(TArdaPayloadMeshTestStageNode, StagePayloadMesh);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaRasterStageParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphVertices, mInput)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mWidth, 8)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mHeight, 8)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(EArdaPipelineStateKind, mFamily, EArdaPipelineStateKind::Graphics)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbTessellation, false)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaRasterStageNode final
	    : TArdaNodeDefinition<FArdaRasterStageNode, FArdaRasterStageParameters, EArdaNodeType::Raster>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.graphics-stage.raster", 1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			auto Config = eastl::make_shared<FArdaInductorPipelineConfiguration>();
			Config->mKind = P.mFamily;
			Config->mGraphics.mDesc.mRasterState.mCullMode = EArdaRHICullMode::None;
			Config->mGraphics.mDesc.mDepthStencilState.mbDepthTest = false;
			Config->mGraphics.mDesc.mDepthStencilState.mbDepthWrite = false;
			Config->mMeshlet.mDesc.mRasterState.mCullMode = EArdaRHICullMode::None;
			Config->mMeshlet.mDesc.mDepthStencilState.mbDepthTest = false;
			Config->mMeshlet.mDesc.mDepthStencilState.mbDepthWrite = false;
			if (P.mbTessellation)
			{
				Config->mGraphics.mDesc.mTopology = EArdaRHIPrimitiveTopology::PatchList;
				Config->mGraphics.mDesc.mPatchControlPoints = 3;
			}
			FArdaInductorPipelineContribution Stage;
			Stage.mConfiguration = eastl::move(Config);
			Desc.mPipelineStages = {eastl::move(Stage)};
			return Desc;
		}

		static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext&,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&,
		    FArdaGraphicsWork& Work)
		{
			Work.mState.mViewports =
			    Work.mMeshletState.mViewports = {{0.f, float(P.mWidth), 0.f, float(P.mHeight), 0.f, 1.f}};
			Work.mState.mScissors = Work.mMeshletState.mScissors = {{0, int32_t(P.mWidth), 0, int32_t(P.mHeight)}};
			return {};
		}

		static FArdaGraphBuffer FetchBuffer(FArdaGraphEdit& Edit,
		    const FArdaParameters& P,
		    const FArdaStageBufferRequest& Request);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaRasterStageNode, StageRasterize);
	ARDA_DEFINE_GRAPH_NODE(FArdaRasterStageNode, StageRasterize);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaPixelStageParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mInput)
		ARDA_NODE_COLOR_TARGET(mColor)
		ARDA_NODE_SHADER_BUFFER(mVertices, FArdaStagePixelShader::FArdaParameters, mInput)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaPixelStageNode final
	    : TArdaNodeDefinition<FArdaPixelStageNode, FArdaPixelStageParameters, EArdaNodeType::Pixel>
	{
		using FArdaState = FArdaShaderState;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.graphics-stage.pixel", 1};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
		{
			return PrepareShader<FArdaStagePixelShader>(eastl::move(Device));
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState& State)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mPipelineStages = {State.mStage};
			return Desc;
		}

		static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&,
		    FArdaGraphicsWork&)
		{
			return Context.GetCommands().ClearTexture(*Context.GetTexture(P.mColor), {}, {0.f, 0.f, 0.f, 0.f});
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaPixelStageNode, StagePixels);
	ARDA_DEFINE_GRAPH_NODE(FArdaPixelStageNode, StagePixels);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaFragmentCaptureParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mInput)
		ARDA_NODE_SHADER_BUFFER(mOutput, FArdaFragmentCaptureShader::FArdaParameters, mOutput)
		ARDA_NODE_COLOR_TARGET(mColor)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCapacity, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaFragmentCaptureNode final
	    : TArdaNodeDefinition<FArdaFragmentCaptureNode, FArdaFragmentCaptureParameters, EArdaNodeType::Pixel>
	{
		using FArdaState = FArdaShaderState;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.graphics-stage.capture-fragments", 1};
		}

		static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters&)
		{
			FArdaDependencyNodeRequirements R;
			R.mFeatures.Require("shader.fragment-stores-and-atomics");
			return R;
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
		{
			return PrepareShader<FArdaFragmentCaptureShader>(eastl::move(Device));
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState& State)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mPipelineStages = {State.mStage};
			Desc.BindShader<FArdaFragmentCaptureShader::FArdaParameters>({},
			    "default",
			    {MakeUintConstant("mCapacity", P.mCapacity)});
			return Desc;
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaFragmentCaptureNode, CaptureStageFragments);
	ARDA_DEFINE_GRAPH_NODE(FArdaFragmentCaptureNode, CaptureStageFragments);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaAutomaticInstanceVertexParameters)
		ARDA_NODE_BUFFER(mInstances, EArdaDependencyAccess::Read, EArdaRHIResourceState::VertexBuffer)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mStartInstance, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mInstanceCount, 1)
		ARDA_NODE_PARAMETER(FArdaGraphBuffer, mIndices)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaAutomaticInstanceVertexNode final : TArdaNodeDefinition<FArdaAutomaticInstanceVertexNode,
	                                                    FArdaAutomaticInstanceVertexParameters,
	                                                    EArdaNodeType::Vertex>
	{
		using FArdaState = FArdaShaderState;
		static constexpr EArdaGraphicsInstancing mGraphicsInstancing = EArdaGraphicsInstancing::ContiguousInstances;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.automatic-instancing.vertex", 1};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
		{
			FArdaRHIVertexAttributeDesc Attr;
			Attr.mSemanticName = "INSTANCE";
			Attr.mFormat = EArdaRHIFormat::RGBA32Float;
			Attr.mElementStride = 4 * sizeof(float);
			Attr.mbInstanced = true;
			auto Layout = Device->CreateInputLayout({Attr});
			if (!Layout)
			{
				return {{}, Layout.mStatus};
			}
			return PrepareShader<FArdaAutomaticInstanceVertexShader>(eastl::move(Device), eastl::move(Layout.mValue));
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState& State)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mPipelineStages = {State.mStage};
			Desc.mGraphicsInputLayout = State.mInputLayout;
			if (P.mIndices)
			{
				Desc.mAccesses.push_back(
				    {P.mIndices.GetHandle(), EArdaDependencyAccess::Read, EArdaRHIResourceState::IndexBuffer});
			}
			return Desc;
		}

		static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&,
		    FArdaGraphicsWork& Work)
		{
			Work.mDraw.mVertexCount = 3;
			Work.mDraw.mStartInstance = P.mStartInstance;
			Work.mDraw.mInstanceCount = P.mInstanceCount;
			Work.mState.mVertexBuffers = {{Context.GetBuffer(P.mInstances), 0, 0}};
			Work.mbIndexed = bool(P.mIndices);
			if (Work.mbIndexed)
			{
				Work.mState.mIndexBuffer = Context.GetBuffer(P.mIndices);
				Work.mState.mIndexFormat = EArdaRHIFormat::R32UInt;
			}
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaAutomaticInstanceVertexNode, AutomaticInstanceVerticesTest);
	ARDA_DEFINE_GRAPH_NODE(FArdaAutomaticInstanceVertexNode, AutomaticInstanceVerticesTest);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaAutomaticInstancePixelParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mInput)
		ARDA_NODE_COLOR_TARGET_ACCESS(mColor, EArdaDependencyAccess::ReadWrite)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mTint, 255)
	ARDA_END_NODE_PARAMETER_STRUCT()

	template <EArdaGraphicsInstancing Instancing>
	struct TArdaAutomaticInstancePixelNode final : TArdaNodeDefinition<TArdaAutomaticInstancePixelNode<Instancing>,
	                                                   FArdaAutomaticInstancePixelParameters,
	                                                   EArdaNodeType::Pixel>
	{
		using FArdaParameters = FArdaAutomaticInstancePixelParameters;
		using FArdaState = FArdaShaderState;
		static constexpr EArdaGraphicsInstancing mGraphicsInstancing = Instancing;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {Instancing == EArdaGraphicsInstancing::Disabled ? "test.automatic-instancing.reference-pixel"
			                                                        : "test.automatic-instancing.pixel",
			    1};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
		{
			return PrepareShader<FArdaAutomaticInstancePixelShader>(eastl::move(Device));
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState& State)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mPipelineStages = {State.mStage};
			Desc.BindShader<FArdaAutomaticInstancePixelShader::FArdaParameters>({},
			    "default",
			    {MakeUintConstant("mTint", P.mTint)});
			return Desc;
		}
	};

	using FArdaAutomaticInstancePixelNode =
	    TArdaAutomaticInstancePixelNode<EArdaGraphicsInstancing::ContiguousInstances>;
	using FArdaUnmergedInstancePixelNode = TArdaAutomaticInstancePixelNode<EArdaGraphicsInstancing::Disabled>;
	ARDA_DECLARE_GRAPH_NODE(FArdaAutomaticInstancePixelNode, AutomaticInstancePixelsTest);
	ARDA_DEFINE_GRAPH_NODE(FArdaAutomaticInstancePixelNode, AutomaticInstancePixelsTest);
	ARDA_DECLARE_GRAPH_NODE(FArdaUnmergedInstancePixelNode, UnmergedInstancePixelsTest);
	ARDA_DEFINE_GRAPH_NODE(FArdaUnmergedInstancePixelNode, UnmergedInstancePixelsTest);

	namespace
	{
		FArdaRHITextureDesc ColorDescription(uint32_t Width = 8, uint32_t Height = 8)
		{
			FArdaRHITextureDesc Desc;
			Desc.mWidth = Width;
			Desc.mHeight = Height;
			Desc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			Desc.mUsage = EArdaRHITextureUsage::RenderTarget;
			return Desc;
		}

		FArdaGraphBuffer UploadVertices(FArdaGraphEdit& Edit, bool bOverlap = false)
		{
			const FArdaVertex Vertices[] = {{{-1.f, -1.f, 0.25f, 1.f}, {1.f, 0.f, 0.f, 1.f}},
			    {{1.f, -1.f, 0.25f, 1.f}, {0.f, 1.f, 0.f, 1.f}},
			    {{0.f, 1.f, 0.25f, 1.f}, {0.f, 0.f, 1.f, 1.f}}};
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = sizeof(Vertices) * (bOverlap ? 2 : 1);
			Desc.mStructureStride = sizeof(FArdaVertex);
			Desc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::ShaderResource;
			eastl::vector<uint8_t> Bytes(size_t(Desc.mByteSize));
			std::memcpy(Bytes.data(), Vertices, sizeof(Vertices));
			if (bOverlap)
			{
				std::memcpy(Bytes.data() + sizeof(Vertices), Vertices, sizeof(Vertices));
			}
			return Upload(Edit, AllocateBuffer(Edit, Desc), eastl::move(Bytes));
		}

		FArdaGraphBuffer UploadInstanceBuffer(FArdaGraphEdit& Edit)
		{
			const float Instances[8] = {-0.5f, 0.f, 0.f, 0.f, 0.5f, 0.f, 1.f, 0.f};
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = sizeof(Instances);
			Desc.mStructureStride = 4 * sizeof(float);
			eastl::vector<uint8_t> Bytes(sizeof(Instances));
			std::memcpy(Bytes.data(), Instances, sizeof(Instances));
			return Upload(Edit, AllocateBuffer(Edit, Desc), eastl::move(Bytes));
		}

		FArdaInductorOptions MakeNoSearchOrderOptions(
		    EArdaInductorObjective Objective = EArdaInductorObjective::Efficiency)
		{
			FArdaInductorOptions Options;
			Options.mObjective = Objective;
			auto& Rules = Options.mRules.mCompileRules;
			Rules.erase(eastl::remove_if(Rules.begin(),
			                Rules.end(),
			                [](const auto& R)
			                {
				                return dynamic_cast<const FArdaSearchOrderRule*>(R.get()) != nullptr;
			                }),
			    Rules.end());
			return Options;
		}
	}

	FArdaGraphBuffer FArdaRasterStageNode::FetchBuffer(FArdaGraphEdit& Edit,
	    const FArdaParameters& P,
	    const FArdaStageBufferRequest& Request)
	{
		const uint64_t Capacity = Request.mElementCount ? Request.mElementCount : uint64_t(P.mWidth) * P.mHeight;
		if (!Capacity || Capacity > (UINT32_MAX - 16) / sizeof(FArdaVertex))
		{
			Edit.ReportError(
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Invalid fragment capture capacity."));
			return {};
		}
		FArdaRHIBufferDesc Desc;
		Desc.mByteSize = 16 + Capacity * sizeof(FArdaVertex);
		Desc.mStructureStride = sizeof(uint32_t);
		Desc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess |
		    EArdaRHIBufferUsage::ShaderResource;
		auto Output = AllocateBuffer(Edit, Desc);
		Clear(Edit, Output);
		auto Color = AllocateTexture(Edit, ColorDescription(P.mWidth, P.mHeight));
		CaptureStageFragments(Edit, StageRasterize(Edit, P), Output, Color, uint32_t(Capacity));
		return Output;
	}

	// ================================
	// GPU graphics stage fixture & tests
	// ================================

	class FArdaGraphicsStageGpu : public FArdaTestBackendFixture
	{
	protected:
		void ConfigureTestBackend(FArdaBackendConfiguration& Config) override
		{
			Config.mShaderCompilationMode = EArdaShaderCompilationMode::OnDemand;
			Config.mShaderCacheDirectory = ARDA_BACKEND_TEST_SHADER_DIR;
		}

		void SetUp() override
		{
			mPreviousCompiler = GetShaderCompilerConfiguration();
			auto Compiler = mPreviousCompiler;
			Compiler.mbCompileMissingArtifacts = Compiler.mbCompileOutdatedArtifacts = true;
			ConfigureShaderCompiler(Compiler);
			FArdaTestBackendFixture::SetUp();
		}

		void TearDown() override
		{
			FArdaTestBackendFixture::TearDown();
			ConfigureShaderCompiler(mPreviousCompiler);
		}

		FArdaShaderCompilerConfiguration mPreviousCompiler;
	};

	TEST_P(FArdaGraphicsStageGpu, VertexAndFragmentMaterializationAndMultiBranchDrawing)
	{
		// Standalone vertex materialization without raster/pixel.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const auto Captured = Readback(Edit, FetchBuffer(Edit, StageVertices(Edit, UploadVertices(Edit))));
			ASSERT_TRUE(Edit.Commit() && Graph.Compile() && Graph.Execute().mStatus);
			ASSERT_EQ(Captured->size(), 3 * sizeof(FArdaVertex));
			FArdaVertex V[3];
			std::memcpy(V, Captured->data(), sizeof(V));
			EXPECT_FLOAT_EQ(V[0].mPosition[0], -0.75f);
			EXPECT_FLOAT_EQ(V[1].mPosition[0], 0.75f);
			EXPECT_FLOAT_EQ(V[2].mPosition[1], 0.75f);
		}

		// Shared vertex fetch + two independent raster/pixel branches.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const auto Input = UploadVertices(Edit);
			const auto Vertices = StageVertices(Edit, Input);
			const auto Captured = Readback(Edit, FetchBuffer(Edit, Vertices));
			const auto First = AllocateTexture(Edit, ColorDescription());
			const auto Second = AllocateTexture(Edit, ColorDescription());
			FArdaRasterConfig Raster;
			Raster.mViewport = {0, 8, 0, 8, 0, 1};
			Raster.mRasterState.mCullMode = EArdaRHICullMode::None;
			StagePixels(Edit, Rasterize(Edit, Vertices, Raster), First, Input);
			StagePixels(Edit, Rasterize(Edit, Vertices, Raster.mViewport, Raster.mRasterState), Second, Input);
			const auto FirstBytes = Readback(Edit, First);
			const auto SecondBytes = Readback(Edit, Second);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile() && Graph.Execute().mStatus);
			FArdaVertex Actual[3];
			std::memcpy(Actual, Captured->data(), sizeof(Actual));
			for (size_t I = 0; I < 3; ++I)
			{
				EXPECT_FLOAT_EQ(Actual[I].mPosition[2], 0.25f);
				EXPECT_FLOAT_EQ(Actual[I].mColor[I], 1.f);
			}
			EXPECT_EQ(*FirstBytes, *SecondBytes);
			size_t Covered = 0;
			for (size_t I = 3; I < FirstBytes->size(); I += 4)
			{
				Covered += (*FirstBytes)[I] == 255;
			}
			EXPECT_GT(Covered, 8u);
			EXPECT_LT(Covered, 64u);
		}

		// Fragment capture with bounded overflow tracking.
		if (mDevice->GetFeatures()->Supports("shader.fragment-stores-and-atomics"))
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const auto Fragments = StageRasterize(Edit, StageVertices(Edit, UploadVertices(Edit, true), 6u));
			const auto Complete = Readback(Edit, FetchBuffer(Edit, Fragments, {128}));
			const auto Limited = Readback(Edit, FetchBuffer(Edit, Fragments, {1}));
			ASSERT_TRUE(Edit.Commit() && Graph.Compile() && Graph.Execute().mStatus);
			uint32_t Header[4], LimHeader[4];
			std::memcpy(Header, Complete->data(), sizeof(Header));
			std::memcpy(LimHeader, Limited->data(), sizeof(LimHeader));
			ASSERT_GT(Header[0], 2u);
			EXPECT_EQ(Header[1], 0u);
			EXPECT_EQ(LimHeader[0], Header[0]);
			EXPECT_EQ(LimHeader[1], Header[0] - 1);
			bool bInterpolated = false;
			eastl::vector<uint32_t> Counts(64, 0);
			for (uint32_t I = 0; I < Header[0]; ++I)
			{
				FArdaVertex Rec;
				std::memcpy(&Rec, Complete->data() + 16 + I * sizeof(Rec), sizeof(Rec));
				EXPECT_NEAR(Rec.mColor[0] + Rec.mColor[1] + Rec.mColor[2], 1.f, 0.0001f);
				++Counts[uint32_t(Rec.mPosition[1]) * 8 + uint32_t(Rec.mPosition[0])];
				bInterpolated |= Rec.mColor[0] > 0.f && Rec.mColor[0] < 1.f;
			}
			EXPECT_TRUE(bInterpolated);
			for (const auto C : Counts)
			{
				EXPECT_TRUE(C == 0 || C == 2);
			}
		}
	}

	TEST_P(FArdaGraphicsStageGpu, GeometryTessellationAndMeshAmplificationStagesDraw)
	{
		const auto Features = mDevice->GetFeatures();
		if (Features->Supports("shader.geometry"))
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const auto Input = UploadVertices(Edit);
			const auto Color = AllocateTexture(Edit, ColorDescription());
			StagePixels(Edit, StageRasterize(Edit, StageGeometry(Edit, StageVertices(Edit, Input))), Color, Input);
			const auto Bytes = Readback(Edit, Color);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile() && Graph.Execute().mStatus);
			uint32_t Covered = 0;
			for (size_t O = 0; O < Bytes->size(); O += 4)
			{
				if ((*Bytes)[O + 3] == 255)
				{
					++Covered;
					EXPECT_EQ((*Bytes)[O], 0);
					EXPECT_EQ((*Bytes)[O + 2], 255);
				}
			}
			EXPECT_GT(Covered, 8u);
		}
		if (Features->Supports("shader.tessellation"))
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const auto Input = UploadVertices(Edit);
			const auto Verts = StageDomain(Edit, StageHull(Edit, StageVertices(Edit, Input)));
			const auto Color = AllocateTexture(Edit, ColorDescription());
			StagePixels(Edit,
			    StageRasterize(Edit, Verts, 8u, 8u, EArdaPipelineStateKind::Graphics, true),
			    Color,
			    Input);
			const auto Bytes = Readback(Edit, Color);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile() && Graph.Execute().mStatus);
			uint32_t Covered = 0;
			for (size_t O = 0; O < Bytes->size(); O += 4)
			{
				if ((*Bytes)[O + 3] == 255)
				{
					++Covered;
					EXPECT_EQ((*Bytes)[O + 1], 255);
					EXPECT_EQ((*Bytes)[O + 2], 255);
				}
			}
			EXPECT_GT(Covered, 8u);
		}
		for (const bool bWithAmp : {false, true})
		{
			if (!Features->Supports("shader.mesh-tier", bWithAmp ? 2 : 1))
			{
				continue;
			}
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const auto Input = UploadVertices(Edit);
			const auto Verts = bWithAmp ? StagePayloadMesh(Edit, StageAmplify(Edit, Input), Input)
			                            : StageMesh(Edit, FArdaGraphMeshPayload{}, Input);
			const auto First = AllocateTexture(Edit, ColorDescription());
			const auto Second = AllocateTexture(Edit, ColorDescription());
			StagePixels(Edit, StageRasterize(Edit, Verts, 8u, 8u, EArdaPipelineStateKind::Meshlet), First, Input);
			StagePixels(Edit, StageRasterize(Edit, Verts, 8u, 8u, EArdaPipelineStateKind::Meshlet), Second, Input);
			const auto FirstBytes = Readback(Edit, First);
			const auto SecondBytes = Readback(Edit, Second);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile() && Graph.Execute().mStatus);
			EXPECT_EQ(*FirstBytes, *SecondBytes);
			uint32_t Covered = 0;
			for (size_t O = 0; O < FirstBytes->size(); O += 4)
			{
				if ((*FirstBytes)[O + 3] == 255)
				{
					++Covered;
					EXPECT_NEAR((*FirstBytes)[O] + (*FirstBytes)[O + 1] + (*FirstBytes)[O + 2], 255, 2);
				}
			}
			EXPECT_GT(Covered, 8u);
			EXPECT_LT(Covered, 64u);
		}
	}

	TEST_P(FArdaGraphicsStageGpu, AutomaticInstancingAndPipelineBatchingPreserveDrawAndComputeSemantics)
	{
		// Automatic instancing: indexed, non-indexed, and non-contiguous fallback.
		for (const auto [bIndexed, bReset] : {std::pair{true, false}, {false, false}, {false, true}})
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(Edit.SetOptions(MakeNoSearchOrderOptions()));
			const auto InstanceBuffer = UploadInstanceBuffer(Edit);
			FArdaGraphBuffer IndexBuffer;
			if (bIndexed)
			{
				const uint32_t Indices[3] = {0, 1, 2};
				FArdaRHIBufferDesc IdDesc;
				IdDesc.mByteSize = sizeof(Indices);
				eastl::vector<uint8_t> IdBytes(sizeof(Indices));
				std::memcpy(IdBytes.data(), Indices, sizeof(Indices));
				IndexBuffer = Upload(Edit, AllocateBuffer(Edit, IdDesc), eastl::move(IdBytes));
			}
			const auto Ref = Clear(Edit, AllocateTexture(Edit, ColorDescription(32, 16)));
			const auto Auto = Clear(Edit, AllocateTexture(Edit, ColorDescription(32, 16)));
			FArdaRasterConfig Raster;
			Raster.mViewport = {0.f, 32.f, 0.f, 16.f, 0.f, 1.f};
			Raster.mRasterState.mCullMode = EArdaRHICullMode::None;
			const uint32_t SecondStart = bReset ? 0u : 1u;
			UnmergedInstancePixelsTest(Edit,
			    Rasterize(Edit, AutomaticInstanceVerticesTest(Edit, InstanceBuffer, 0u, 1u, IndexBuffer), Raster),
			    Ref);
			UnmergedInstancePixelsTest(Edit,
			    Rasterize(Edit,
			        AutomaticInstanceVerticesTest(Edit, InstanceBuffer, SecondStart, 1u, IndexBuffer),
			        Raster),
			    Ref);
			const auto First = AutomaticInstancePixelsTest(Edit,
			    Rasterize(Edit, AutomaticInstanceVerticesTest(Edit, InstanceBuffer, 0u, 1u, IndexBuffer), Raster),
			    Auto);
			const auto Second = AutomaticInstancePixelsTest(Edit,
			    Rasterize(Edit,
			        AutomaticInstanceVerticesTest(Edit, InstanceBuffer, SecondStart, 1u, IndexBuffer),
			        Raster),
			    Auto);
			const auto RefBytes = Readback(Edit, Ref);
			const auto AutoBytes = Readback(Edit, Auto);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			ASSERT_EQ(Graph.GetCompileResult().mInstancedDraws.size(), 1u);
			EXPECT_EQ(Graph.GetCompileResult().mInstancedDraws.front(),
			    (eastl::vector<FArdaGraphNodeHandle>{First.GetProducer(), Second.GetProducer()}));
			const auto Exec = Graph.Execute();
			ASSERT_TRUE(Exec.mStatus);
			EXPECT_EQ(Exec.mRecordedGraphicsDrawCount, bReset ? 4u : 3u);
			EXPECT_EQ(Exec.mMergedGraphicsDrawCount, bReset ? 0u : 1u);
			EXPECT_EQ(*RefBytes, *AutoBytes);
			uint32_t Red = 0, Green = 0;
			for (size_t I = 0; I < AutoBytes->size(); I += 4)
			{
				Red += (*AutoBytes)[I] == 255;
				Green += (*AutoBytes)[I + 1] == 255;
			}
			EXPECT_GT(Red, 12u);
			EXPECT_TRUE(bReset ? Green == 0u : Green > 12u);
		}

		// Compute pipeline batching with distinct bindings/dispatch sizes & transient alias boundary preservation.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(Edit.SetOptions(MakeNoSearchOrderOptions()));
			const auto Input = UploadVertices(Edit);
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 3 * sizeof(FArdaVertex);
			Desc.mStructureStride = sizeof(FArdaVertex);
			const auto Out1 = AllocateBuffer(Edit, Desc);
			Desc.mByteSize = sizeof(FArdaVertex);
			const auto Out2 = AllocateBuffer(Edit, Desc);
			const auto First = CaptureStageVertices(Edit, Input, Out1, 3u);
			const auto Second = CaptureStageVertices(Edit, Input, Out2, 1u);
			const auto B1 = Readback(Edit, Out1);
			const auto B2 = Readback(Edit, Out2);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			bool bFoundBatch = false;
			for (const auto& D : Graph.GetCompileResult().mDispatches)
			{
				bFoundBatch |= D.mNodes == eastl::vector<FArdaGraphNodeHandle>{First.GetHandle(), Second.GetHandle()};
			}
			EXPECT_TRUE(bFoundBatch);
			ASSERT_TRUE(Graph.Execute().mStatus);
			EXPECT_EQ(std::memcmp(B1->data(), B2->data(), sizeof(FArdaVertex)), 0);
		}
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(Edit.SetOptions(MakeNoSearchOrderOptions(EArdaInductorObjective::Memory)));
			const auto Input = UploadVertices(Edit);
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 3 * sizeof(FArdaVertex);
			Desc.mStructureStride = sizeof(FArdaVertex);
			const auto Out1 = AllocateBuffer(Edit, Desc);
			const auto Out2 = AllocateBuffer(Edit, Desc);
			const auto First = CaptureStageVertices(Edit, Input, Out1, 3u, true);
			const auto Second = CaptureStageVertices(Edit, Input, Out2, 3u, true);
			const auto Bytes = Readback(Edit, Out2);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			bool bReused = false;
			for (const auto& Act : Graph.GetCompileResult().mMemoryPlan->mAliasActivations)
			{
				bReused |= Act.mResource == Out2.GetHandle().mIndex && Act.mConsumer == Second.GetHandle().GetIndex() &&
				    eastl::find(Act.mPreviousResources.begin(),
				        Act.mPreviousResources.end(),
				        Out1.GetHandle().mIndex) != Act.mPreviousResources.end();
			}
			ASSERT_TRUE(bReused);
			for (const auto& D : Graph.GetCompileResult().mDispatches)
			{
				EXPECT_FALSE(eastl::find(D.mNodes.begin(), D.mNodes.end(), First.GetHandle()) != D.mNodes.end() &&
				    eastl::find(D.mNodes.begin(), D.mNodes.end(), Second.GetHandle()) != D.mNodes.end());
			}
			ASSERT_TRUE(Graph.Execute().mStatus);
			FArdaVertex Value;
			std::memcpy(&Value, Bytes->data(), sizeof(Value));
			EXPECT_FLOAT_EQ(Value.mPosition[0], -0.75f);
		}

		// Distinct pixel push constants batch without merging draws.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const auto InstanceBuffer = UploadInstanceBuffer(Edit);
			const auto Target = Clear(Edit, AllocateTexture(Edit, ColorDescription(32, 16)));
			FArdaRasterConfig Raster;
			Raster.mViewport = {0.f, 32.f, 0.f, 16.f, 0.f, 1.f};
			Raster.mRasterState.mCullMode = EArdaRHICullMode::None;
			const auto First = AutomaticInstancePixelsTest(Edit,
			    Rasterize(Edit, AutomaticInstanceVerticesTest(Edit, InstanceBuffer, 0u), Raster),
			    Target,
			    255u);
			const auto Second = AutomaticInstancePixelsTest(Edit,
			    Rasterize(Edit, AutomaticInstanceVerticesTest(Edit, InstanceBuffer, 1u), Raster),
			    Target,
			    127u);
			const auto Bytes = Readback(Edit, Target);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			bool bGrouped = false;
			for (const auto& Batch : Graph.GetCompileResult().mPipelineBatches)
			{
				bGrouped |= Batch == eastl::vector<FArdaGraphNodeHandle>{First.GetProducer(), Second.GetProducer()};
			}
			EXPECT_TRUE(bGrouped);
			EXPECT_TRUE(Graph.GetCompileResult().mInstancedDraws.empty());
			const auto Exec = Graph.Execute();
			ASSERT_TRUE(Exec.mStatus);
			EXPECT_EQ(Exec.mRecordedGraphicsDrawCount, 2u);
			EXPECT_EQ(Exec.mMergedGraphicsDrawCount, 0u);
			uint32_t Red = 0, Green = 0;
			for (size_t I = 0; I < Bytes->size(); I += 4)
			{
				Red += (*Bytes)[I] == 255;
				Green += (*Bytes)[I + 1] == 127;
			}
			EXPECT_GT(Red, 12u);
			EXPECT_GT(Green, 12u);
		}
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaGraphicsStageGpu);
}

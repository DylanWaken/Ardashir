#include "ArdaDependencyGraph.h"
#include "ArdaGraphTestHelpers.h"
#include "ArdaGraphTestNodeTypes.h"
#include "ArdaTestFakes.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Graph/Node/ArdaNodeParameters.h"
#include "Graph/Node/ArdaRayTracingStageNode.h"
#include "Inductor/Compiler/ArdaGraphRuleArchive.h"
#include "Inductor/Compiler/ArdaInductor.h"
#include "Inductor/Rules/ArdaInductorGraphInternal.h"

#include <EASTL/algorithm.h>
#include <gtest/gtest.h>

namespace arda::graphics_and_shader_stage_tests
{
	using namespace arda;

	namespace
	{
		// ================================
		// Shared fake shader/layout helpers & parameter structs
		// ================================

		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaEmptyStageShaderParams)
		ARDA_END_SHADER_PARAMETER_STRUCT()

		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaStageOutputBindings)
			ARDA_SHADER_BUFFER_UAV(mOutput, 0, 0, EArdaRHIShaderStage::Pixel)
		ARDA_END_SHADER_PARAMETER_STRUCT()

		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaWrongStageVisibility)
			ARDA_SHADER_BUFFER_SRV(mBuffer, 0, 0, EArdaRHIShaderStage::Compute)
		ARDA_END_SHADER_PARAMETER_STRUCT()

		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaComputeContract)
			ARDA_SHADER_BUFFER_UAV_ACCESS(mData,
			    0,
			    0,
			    EArdaRHIShaderStage::Compute,
			    EArdaShaderResourceAccess::ReadWrite)
		ARDA_END_SHADER_PARAMETER_STRUCT()

		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaRayLocalContract)
			ARDA_SHADER_BUFFER_UAV_ACCESS(mData,
			    0,
			    0,
			    EArdaRHIShaderStage::RayGeneration,
			    EArdaShaderResourceAccess::ReadWrite)
		ARDA_END_SHADER_PARAMETER_STRUCT()

		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaNarrowComputeContract)
			ARDA_SHADER_BUFFER_UAV(mData, 0, 0, EArdaRHIShaderStage::Compute)
		ARDA_END_SHADER_PARAMETER_STRUCT()

		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaVertexContract)
			ARDA_SHADER_BUFFER_SRV(mVertices, 0, 0, EArdaRHIShaderStage::Vertex)
		ARDA_END_SHADER_PARAMETER_STRUCT()

		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaPixelContract)
			ARDA_SHADER_TEXTURE_SRV(mAlbedo, 0, 0, EArdaRHIShaderStage::Pixel)
		ARDA_END_SHADER_PARAMETER_STRUCT()

		FArdaRHIShaderRef MakeFakeStageShader(EArdaRHIShaderStage Stage,
		    const FArdaShaderParameterMetadata* Metadata = &FArdaEmptyStageShaderParams::GetStaticMetadata(),
		    uint64_t HashSalt = 42)
		{
			return FArdaRHIShaderRef(new FArdaFakeShader(Stage, Metadata, "StageFixture", uint64_t(Stage) + HashSalt));
		}

		using graph_test_helpers::FArdaFakeBindingLayout;

		FArdaRHIBindingLayoutRef MakeContractLayout(const FArdaShaderParameterMetadata& Metadata)
		{
			return graph_test_helpers::MakeContractBindingLayout(Metadata);
		}

		FArdaInductorPipelineConfiguration MakeComputeContractConfig()
		{
			FArdaInductorPipelineConfiguration C;
			C.mKind = EArdaPipelineStateKind::Compute;
			C.mCompute.mDesc.mComputeShader =
			    MakeFakeStageShader(EArdaRHIShaderStage::Compute, &FArdaComputeContract::GetStaticMetadata(), 0);
			C.mCompute.mDesc.mBindingLayouts = {MakeContractLayout(FArdaComputeContract::GetStaticMetadata())};
			return C;
		}

		// ================================
		// Graphics facade fixture nodes
		// ================================

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaFacadeVertexParameters)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mMarker, 7)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaFacadeVertexNode final
		    : TArdaNodeDefinition<FArdaFacadeVertexNode, FArdaFacadeVertexParameters, EArdaNodeType::Vertex>
		{
			inline static uint32_t mLastCaptureMarker = 0;

			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.graphics-facade.vertex", 1};
			}

			static FArdaGraphBuffer FetchBuffer(FArdaGraphEdit& Edit,
			    const FArdaParameters& P,
			    const FArdaStageBufferRequest& Request)
			{
				mLastCaptureMarker = P.mMarker;
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = (Request.mElementCount ? Request.mElementCount : 1) * sizeof(uint32_t);
				return AllocateBuffer(Edit, Desc);
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaFacadeVertexNode, FacadeVertices);
		ARDA_DEFINE_GRAPH_NODE(FArdaFacadeVertexNode, FacadeVertices);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaFacadeNoCaptureParameters)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaFacadeNoCaptureNode final
		    : TArdaNodeDefinition<FArdaFacadeNoCaptureNode, FArdaFacadeNoCaptureParameters, EArdaNodeType::Vertex>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.graphics-facade.no-capture", 1};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaFacadeNoCaptureNode, FacadeNoCapture);
		ARDA_DEFINE_GRAPH_NODE(FArdaFacadeNoCaptureNode, FacadeNoCapture);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaFacadeOutputParameters)
			ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mInput)
			ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mOutput)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbReadOnly, false)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaFacadeOutputNode final
		    : TArdaNodeDefinition<FArdaFacadeOutputNode, FArdaFacadeOutputParameters, EArdaNodeType::Pixel>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.graphics-facade.output", 1};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& P)
			{
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = 16;
				Desc.mStructureStride = 4;
				Desc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess;
				return Context.Buffer(P.mOutput, "Destination", Desc);
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
			{
				FArdaDependencyNodeDesc Desc;
				Desc.BindShader<FArdaStageOutputBindings>({{"mOutput",
				    P.mOutput,
				    0,
				    P.mbReadOnly ? EArdaDependencyAccess::Read : EArdaDependencyAccess::Write}});
				return Desc;
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaFacadeOutputNode, FacadeStageOutput);
		ARDA_DEFINE_GRAPH_NODE(FArdaFacadeOutputNode, FacadeStageOutput);

		// Compile-time type safety assertions for typed stage values and Rasterize overloads.
		static_assert(!eastl::is_convertible_v<FArdaGraphFragments, FArdaGraphVertices>);
		static_assert(!eastl::is_convertible_v<FArdaGraphVertices, FArdaDependencyResourceHandle>);
		static_assert(
		    eastl::is_same_v<decltype(FacadeVertices(eastl::declval<FArdaGraphEdit&>(), 1u)), FArdaGraphVertices>);
		static_assert(eastl::is_same_v<decltype(Rasterize(eastl::declval<FArdaGraphEdit&>(),
		                                   eastl::declval<FArdaRasterizeParameters>())),
		    FArdaGraphFragments>);
		static_assert(!eastl::is_invocable_v<const FArdaRasterizeNode&, FArdaGraphEdit&, FArdaGraphVertices, int>);
		static_assert(
		    !eastl::is_invocable_v<const FArdaRasterizeNode&, FArdaGraphEdit&, FArdaGraphFragments, FArdaRasterConfig>);

		// ================================
		// Graphics stage assembly rules & template stage nodes
		// ================================

		class FArdaRetainStageOptimizationRule final : public TArdaGraphPreprocessRule<FArdaRetainStageOptimizationRule>
		{
		public:
			static const char* GetRuleName() noexcept
			{
				return "test.graphics.retain-stage-optimization";
			}

			FArdaRHIStatus Preprocess(FArdaInductorGraph& Graph) const
			{
				for (auto Handle : Graph.GetTopology().GetNodes())
				{
					const auto& Node = Graph.GetTopology().TryGetNode(Handle)->mPayload;
					if (Node.mName == "OriginalPixel" && Node.mbGraphicsLowered)
					{
						auto& Desc = Graph.GetNodeDescription(Handle);
						Desc.mEstimatedCost = 17;
						Desc.mWorkspaceBytes = 32;
						Desc.mTransientWorkspaceBytes = 16;
						Desc.mbSideEffect = true;
					}
				}
				return {};
			}
		};

		class FArdaReorderStageDeclarationsRule final
		    : public TArdaGraphPreprocessRule<FArdaReorderStageDeclarationsRule>
		{
		public:
			static const char* GetRuleName() noexcept
			{
				return "test.graphics.reorder-declarations";
			}

			FArdaRHIStatus Preprocess(FArdaInductorGraph& Graph) const
			{
				for (auto Handle : Graph.GetTopology().GetNodes())
				{
					auto& Desc = Graph.GetNodeDescription(Handle);
					if (Desc.mGraphicsStage != EArdaGraphicsStage::Pixel)
					{
						continue;
					}
					eastl::reverse(Desc.mPipelineStages.begin(), Desc.mPipelineStages.end());
					auto Config =
					    eastl::make_shared<FArdaInductorPipelineConfiguration>(*Desc.mPipelines.front().mConfiguration);
					Config->mGraphics.mDesc.mSampleCount = 4;
					Desc.mPipelines.front().mConfiguration = eastl::move(Config);
				}
				return {};
			}
		};

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaStageTestParameters)
			ARDA_NODE_STAGE_INPUT(FArdaGraphStageValue, mInput)
			ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mBuffer)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbKeep, false)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbWrongShader, false)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mIdentity, 0)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbWrongVisibility, false)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbMeshlet, false)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbTessellation, false)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbUAVWrite, false)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mBufferOffset, 0)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mBufferSize, ArdaRHIWholeBuffer)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaStageTestInstance
		{
			uint32_t mCalls = 0;
		};

		template <EArdaGraphicsStage Stage>
		struct TArdaStageTestNode
		    : TArdaNodeDefinition<TArdaStageTestNode<Stage>, FArdaStageTestParameters, ArdaTestNodeType(Stage)>
		{
			using FArdaParameters = FArdaStageTestParameters;
			using FArdaState = FArdaEmptyDependencyNodeState;
			using FArdaInstanceState = FArdaStageTestInstance;

			static FArdaDependencyNodeMetadata GetMetadata()
			{
				switch (Stage)
				{
				case EArdaGraphicsStage::Vertex:
					return {"graphics.stages.test.vertex", 1};
				case EArdaGraphicsStage::Hull:
					return {"graphics.stages.test.hull", 1};
				case EArdaGraphicsStage::Domain:
					return {"graphics.stages.test.domain", 1};
				case EArdaGraphicsStage::Geometry:
					return {"graphics.stages.test.geometry", 1};
				case EArdaGraphicsStage::Amplification:
					return {"graphics.stages.test.amplification", 1};
				case EArdaGraphicsStage::Mesh:
					return {"graphics.stages.test.mesh", 1};
				case EArdaGraphicsStage::Raster:
					return {"graphics.stages.test.raster", 1};
				default:
					return {"graphics.stages.test.pixel", 1};
				}
			}

			static TArdaRHIResult<eastl::shared_ptr<FArdaInstanceState>> CreateInstance(FArdaRHIDeviceRef,
			    const FArdaParameters&,
			    const FArdaState&)
			{
				return {eastl::make_shared<FArdaInstanceState>(), {}};
			}

			static FArdaGraphBuffer FetchBuffer(FArdaGraphEdit& Edit,
			    const FArdaParameters& P,
			    const FArdaStageBufferRequest&)
			{
				if (P.mBuffer)
				{
					return Edit.UseBuffer(P.mBuffer);
				}
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = sizeof(uint32_t);
				return Upload(Edit, AllocateBuffer(Edit, Desc), {uint8_t(P.mIdentity), 0, 0, 0});
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
			{
				FArdaDependencyNodeDesc D;
				D.mbSideEffect = P.mbKeep;
				if constexpr (Stage != EArdaGraphicsStage::Raster)
				{
					const auto ShaderStage = P.mbWrongShader         ? EArdaRHIShaderStage::Compute
					    : Stage == EArdaGraphicsStage::Vertex        ? EArdaRHIShaderStage::Vertex
					    : Stage == EArdaGraphicsStage::Hull          ? EArdaRHIShaderStage::Hull
					    : Stage == EArdaGraphicsStage::Domain        ? EArdaRHIShaderStage::Domain
					    : Stage == EArdaGraphicsStage::Geometry      ? EArdaRHIShaderStage::Geometry
					    : Stage == EArdaGraphicsStage::Amplification ? EArdaRHIShaderStage::Amplification
					    : Stage == EArdaGraphicsStage::Mesh          ? EArdaRHIShaderStage::Mesh
					                                                 : EArdaRHIShaderStage::Pixel;
					FArdaInductorPipelineContribution C;
					C.mShader = MakeFakeStageShader(ShaderStage);
					D.mPipelineStages.push_back(C);
				}
				else
				{
					auto C = eastl::make_shared<FArdaInductorPipelineConfiguration>();
					C->mKind = P.mbMeshlet ? EArdaPipelineStateKind::Meshlet : EArdaPipelineStateKind::Graphics;
					C->mGraphics.mDesc.mDepthStencilState.mbDepthTest = false;
					C->mGraphics.mDesc.mDepthStencilState.mbDepthWrite = false;
					C->mGraphics.mDesc.mRasterState.mbFrontCounterClockwise = P.mIdentity != 0;
					C->mMeshlet.mDesc.mDepthStencilState.mbDepthTest = false;
					C->mMeshlet.mDesc.mDepthStencilState.mbDepthWrite = false;
					if (P.mbTessellation)
					{
						C->mGraphics.mDesc.mTopology = EArdaRHIPrimitiveTopology::PatchList;
						C->mGraphics.mDesc.mPatchControlPoints = 3;
					}
					FArdaInductorPipelineContribution Stage;
					Stage.mConfiguration = eastl::move(C);
					D.mPipelineStages.push_back(eastl::move(Stage));
				}
				if (P.mBuffer)
				{
					const bool bReadVertex = Stage == EArdaGraphicsStage::Vertex && !P.mbUAVWrite;
					D.mAccesses.push_back({P.mBuffer,
					    bReadVertex ? EArdaDependencyAccess::Read : EArdaDependencyAccess::Write,
					    bReadVertex ? EArdaRHIResourceState::VertexBuffer : EArdaRHIResourceState::UnorderedAccess,
					    {P.mBufferOffset, P.mBufferSize}});
				}
				if (P.mbWrongVisibility)
				{
					D.BindShader<FArdaWrongStageVisibility>({{"mBuffer", P.mBuffer}});
				}
				return D;
			}

			static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState& Instance,
			    FArdaGraphicsWork& Work)
			{
				Work.mDraw.mVertexCount = ++Instance.mCalls;
				return {};
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		using FArdaTestVertexStage = TArdaStageTestNode<EArdaGraphicsStage::Vertex>;
		using FArdaTestRasterStage = TArdaStageTestNode<EArdaGraphicsStage::Raster>;
		using FArdaTestPixelStage = TArdaStageTestNode<EArdaGraphicsStage::Pixel>;
		using FArdaTestHullStage = TArdaStageTestNode<EArdaGraphicsStage::Hull>;
		using FArdaTestDomainStage = TArdaStageTestNode<EArdaGraphicsStage::Domain>;
		using FArdaTestGeometryStage = TArdaStageTestNode<EArdaGraphicsStage::Geometry>;
		using FArdaTestAmplificationStage = TArdaStageTestNode<EArdaGraphicsStage::Amplification>;
		using FArdaTestMeshStage = TArdaStageTestNode<EArdaGraphicsStage::Mesh>;
		ARDA_DECLARE_GRAPH_NODE(FArdaTestVertexStage, StageTestVertex);
		ARDA_DEFINE_GRAPH_NODE(FArdaTestVertexStage, StageTestVertex);
		ARDA_DECLARE_GRAPH_NODE(FArdaTestRasterStage, StageTestRaster);
		ARDA_DEFINE_GRAPH_NODE(FArdaTestRasterStage, StageTestRaster);
		ARDA_DECLARE_GRAPH_NODE(FArdaTestPixelStage, StageTestPixel);
		ARDA_DEFINE_GRAPH_NODE(FArdaTestPixelStage, StageTestPixel);
		ARDA_DECLARE_GRAPH_NODE(FArdaTestHullStage, StageTestHull);
		ARDA_DEFINE_GRAPH_NODE(FArdaTestHullStage, StageTestHull);
		ARDA_DECLARE_GRAPH_NODE(FArdaTestDomainStage, StageTestDomain);
		ARDA_DEFINE_GRAPH_NODE(FArdaTestDomainStage, StageTestDomain);
		ARDA_DECLARE_GRAPH_NODE(FArdaTestGeometryStage, StageTestGeometry);
		ARDA_DEFINE_GRAPH_NODE(FArdaTestGeometryStage, StageTestGeometry);
		ARDA_DECLARE_GRAPH_NODE(FArdaTestAmplificationStage, StageTestAmplification);
		ARDA_DEFINE_GRAPH_NODE(FArdaTestAmplificationStage, StageTestAmplification);
		ARDA_DECLARE_GRAPH_NODE(FArdaTestMeshStage, StageTestMesh);
		ARDA_DEFINE_GRAPH_NODE(FArdaTestMeshStage, StageTestMesh);

		// ================================
		// Ray-tracing stage fixture nodes
		// ================================

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaRayTestParameters)
			ARDA_NODE_STAGE_INPUTS(FArdaGraphStageValue, mShaders)
			ARDA_NODE_PARAMETER(FArdaGraphBuffer, mInput)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbWrongShader, false)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbWrongVisibility, false)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mIdentity, 0)
		ARDA_END_NODE_PARAMETER_STRUCT()

		template <EArdaRHIShaderStage Stage>
		struct TArdaRayTestNode final
		    : TArdaNodeDefinition<TArdaRayTestNode<Stage>, FArdaRayTestParameters, ArdaTestNodeType(Stage)>
		{
			using FArdaParameters = FArdaRayTestParameters;
			using FArdaState = FArdaEmptyDependencyNodeState;
			using FArdaInstanceState = FArdaEmptyDependencyNodeState;

			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {Stage == EArdaRHIShaderStage::RayGeneration  ? "ray.stage.test.generation"
				        : Stage == EArdaRHIShaderStage::Miss         ? "ray.stage.test.miss"
				        : Stage == EArdaRHIShaderStage::ClosestHit   ? "ray.stage.test.closest"
				        : Stage == EArdaRHIShaderStage::AnyHit       ? "ray.stage.test.any"
				        : Stage == EArdaRHIShaderStage::Intersection ? "ray.stage.test.intersection"
				                                                     : "ray.stage.test.callable",
				    1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
			{
				FArdaDependencyNodeDesc Desc;
				Desc.mbSideEffect = Stage == EArdaRHIShaderStage::RayGeneration;
				FArdaInductorPipelineContribution Contribution;
				Contribution.mShader = MakeFakeStageShader(P.mbWrongShader ? EArdaRHIShaderStage::Compute : Stage,
				    &FArdaEmptyStageShaderParams::GetStaticMetadata(),
				    123);
				if constexpr (Stage == EArdaRHIShaderStage::ClosestHit || Stage == EArdaRHIShaderStage::AnyHit ||
				    Stage == EArdaRHIShaderStage::Intersection)
				{
					Contribution.mHitGroupName = "surface";
				}
				else
				{
					Contribution.mExportName = Stage == EArdaRHIShaderStage::RayGeneration ? "raygen"
					    : Stage == EArdaRHIShaderStage::Miss                               ? "miss"
					                                                                       : "callable";
				}
				Desc.mPipelineStages.push_back(eastl::move(Contribution));
				if (P.mInput)
				{
					Desc.mAccesses.push_back(
					    {P.mInput, EArdaDependencyAccess::Read, EArdaRHIResourceState::ShaderResource});
				}
				if (P.mbWrongVisibility)
				{
					Desc.BindShader<FArdaWrongStageVisibility>({{"mBuffer", P.mInput}});
				}
				return Desc;
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		using FArdaRayGenerationTestNode = TArdaRayTestNode<EArdaRHIShaderStage::RayGeneration>;
		using FArdaRayMissTestNode = TArdaRayTestNode<EArdaRHIShaderStage::Miss>;
		using FArdaRayClosestTestNode = TArdaRayTestNode<EArdaRHIShaderStage::ClosestHit>;
		using FArdaRayAnyTestNode = TArdaRayTestNode<EArdaRHIShaderStage::AnyHit>;
		using FArdaRayIntersectionTestNode = TArdaRayTestNode<EArdaRHIShaderStage::Intersection>;
		using FArdaRayCallableTestNode = TArdaRayTestNode<EArdaRHIShaderStage::Callable>;
		ARDA_DECLARE_GRAPH_NODE(FArdaRayGenerationTestNode, TestRayGenerate);
		ARDA_DEFINE_GRAPH_NODE(FArdaRayGenerationTestNode, TestRayGenerate);
		ARDA_DECLARE_GRAPH_NODE(FArdaRayMissTestNode, TestRayMiss);
		ARDA_DEFINE_GRAPH_NODE(FArdaRayMissTestNode, TestRayMiss);
		ARDA_DECLARE_GRAPH_NODE(FArdaRayClosestTestNode, TestRayClosest);
		ARDA_DEFINE_GRAPH_NODE(FArdaRayClosestTestNode, TestRayClosest);
		ARDA_DECLARE_GRAPH_NODE(FArdaRayAnyTestNode, TestRayAny);
		ARDA_DEFINE_GRAPH_NODE(FArdaRayAnyTestNode, TestRayAny);
		ARDA_DECLARE_GRAPH_NODE(FArdaRayIntersectionTestNode, TestRayIntersection);
		ARDA_DEFINE_GRAPH_NODE(FArdaRayIntersectionTestNode, TestRayIntersection);
		ARDA_DECLARE_GRAPH_NODE(FArdaRayCallableTestNode, TestRayCallable);
		ARDA_DEFINE_GRAPH_NODE(FArdaRayCallableTestNode, TestRayCallable);

		// ================================
		// Shader contract test nodes
		// ================================

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaMissingVertexArguments)
			ARDA_NODE_PARAMETER(uint32_t, mVertexCount)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaMissingVertexArgumentsNode final
		    : TArdaNodeDefinition<FArdaMissingVertexArgumentsNode, FArdaMissingVertexArguments, EArdaNodeType::Vertex>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.contract.missing-vertex-arguments", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
			{
				FArdaDependencyNodeDesc D;
				FArdaInductorPipelineContribution Stage;
				Stage.mShader =
				    MakeFakeStageShader(EArdaRHIShaderStage::Vertex, &FArdaVertexContract::GetStaticMetadata(), 0);
				Stage.mBindingLayouts = {MakeContractLayout(FArdaVertexContract::GetStaticMetadata())};
				D.mPipelineStages.push_back(Stage);
				return D;
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaMissingVertexArgumentsNode, MissingContractVertices);
		ARDA_DEFINE_GRAPH_NODE(FArdaMissingVertexArgumentsNode, MissingContractVertices);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaEmptyContractPixelParameters)
			ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mInput)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaEmptyContractPixelNode final
		    : TArdaNodeDefinition<FArdaEmptyContractPixelNode, FArdaEmptyContractPixelParameters, EArdaNodeType::Pixel>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.contract.empty-pixel", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
			{
				FArdaDependencyNodeDesc D;
				D.mbSideEffect = true;
				FArdaInductorPipelineContribution Stage;
				Stage.mShader = MakeFakeStageShader(EArdaRHIShaderStage::Pixel,
				    &FArdaEmptyStageShaderParams::GetStaticMetadata(),
				    0);
				D.mPipelineStages.push_back(Stage);
				return D;
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaEmptyContractPixelNode, EmptyContractPixels);
		ARDA_DEFINE_GRAPH_NODE(FArdaEmptyContractPixelNode, EmptyContractPixels);
	}

	// ================================
	// Graphics facade tests
	// ================================

	TEST(ArdaGraphicsFacade, RasterFormsValidationSnapshotsFetchGuardsAndStageOutputs)
	{
		// Structured, positional, invoked, and packaged Rasterize calls share frozen canonical keys.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Vertices = FacadeVertices(Edit);
			FArdaRasterConfig Config;
			Config.mViewport = {0, 32, 0, 16, 0, 1};
			Config.mRasterState.mCullMode = EArdaRHICullMode::None;
			Config.mRasterState.mbScissor = true;
			Config.mDepthStencilState = {true, true, EArdaRHIComparisonFunc::Less};
			Config.mScissor = {1, 31, 2, 14};
			Config.mDraw.mVertexCount = 9;
			Config.mTopology = EArdaRHIPrimitiveTopology::PatchList;
			Config.mPatchControlPoints = 3;
			const auto Structured = Rasterize(Edit, Vertices, Config);
			const auto Positional = Rasterize(Edit,
			    Vertices,
			    Config.mViewport,
			    Config.mRasterState,
			    Config.mDepthStencilState,
			    Config.mBlendState,
			    Config.mScissor,
			    Config.mDraw,
			    Config.mTopology,
			    Config.mPatchControlPoints);
			const auto Invoked = FArdaRasterizeNode::Invoke(Edit, Vertices, Config);
			const auto Packaged = Rasterize(Edit, FArdaRasterizeParameters{Vertices, Config});
			ASSERT_TRUE(Structured && Positional && Invoked && Packaged);
			const auto Key = Graph.GetTopology().TryGetNode(Structured.GetProducer())->mPayload.mCanonicalKey;
			for (const auto Value : {Positional, Invoked, Packaged})
			{
				EXPECT_EQ(Key, Graph.GetTopology().TryGetNode(Value.GetProducer())->mPayload.mCanonicalKey);
			}
			Config.mDepthStencilState.mbDepthWrite = false;
			const auto Changed = Rasterize(Edit, Vertices, Config);
			EXPECT_TRUE(Graph.GetNodeDescription(Structured.GetProducer())
			        .mPipelineStages.front()
			        .mConfiguration->mGraphics.mDesc.mDepthStencilState.mbDepthWrite);
			EXPECT_NE(Key, Graph.GetTopology().TryGetNode(Changed.GetProducer())->mPayload.mCanonicalKey);
			const auto Short = Rasterize(Edit, Vertices, Config.mViewport);
			const auto Defaults = Rasterize(Edit, Vertices, FArdaRasterConfig{Config.mViewport});
			EXPECT_EQ(Graph.GetTopology().TryGetNode(Short.GetProducer())->mPayload.mCanonicalKey,
			    Graph.GetTopology().TryGetNode(Defaults.GetProducer())->mPayload.mCanonicalKey);
		}

		// Both Rasterize forms reject invalid viewports.
		for (const bool bStructured : {false, true})
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto V = FacadeVertices(Edit);
			FArdaRasterConfig C;
			EXPECT_FALSE(bStructured ? Rasterize(Edit, V, C) : Rasterize(Edit, V, C.mViewport));
			EXPECT_NE(Edit.GetStatus().mMessage.find("viewport"), eastl::string::npos);
			EXPECT_FALSE(Edit.Commit());
		}

		// Parameter snapshots persist across edits; FetchBuffer materialization rolls back on cancel & validates errors.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphVertices Saved;
			{
				FArdaGraphEdit Edit(Graph);
				FArdaFacadeVertexParameters P{42};
				Saved = FacadeVertices(Edit, P);
				P.mMarker = 99;
				ASSERT_TRUE(FacadeVertices(Edit, 8u));
				ASSERT_TRUE(FacadeVertices(Edit,
				    [](auto& V)
				    {
					    V.mMarker = 13;
				    }));
				ASSERT_TRUE(Edit.Commit());
			}
			{
				FArdaGraphEdit Edit(Graph);
				const auto Buf = FetchBuffer(Edit, Saved, {4});
				ASSERT_TRUE(Buf);
				EXPECT_EQ(FArdaFacadeVertexNode::mLastCaptureMarker, 42u);
				EXPECT_EQ(Graph.FindResource(Buf)->mBuffer.mByteSize, 16u);
				EXPECT_TRUE(Graph.GetTopology().TryGetNode(Saved.GetProducer())->mPayload.mbStageMaterialized);
				ASSERT_TRUE(Edit.Cancel());
				EXPECT_FALSE(Graph.GetTopology().TryGetNode(Saved.GetProducer())->mPayload.mbStageMaterialized);
			}
			{
				FArdaGraphEdit Edit(Graph);
				EXPECT_FALSE(FetchBuffer(Edit, FacadeNoCapture(Edit)));
				EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::Unsupported);
			}
			{
				FArdaGraphEdit Edit(Graph);
				const auto Local = FacadeVertices(Edit);
				EXPECT_FALSE(FetchBuffer(Edit, {Local.GetProducer(), EArdaGraphStageValueKind::Fragments}));
			}
		}

		// Stage output declarations enforce shader writes before pipeline assembly.
		{
			FArdaDependencyGraph Graph;
			{
				FArdaGraphEdit Edit(Graph);
				const auto Pixels = FacadeStageOutput(Edit);
				ASSERT_TRUE(Pixels);
				EXPECT_TRUE(Edit.GetStageBuffer(Pixels));
			}
			FArdaGraphEdit Edit(Graph);
			EXPECT_FALSE(FacadeStageOutput(Edit, FArdaFacadeOutputParameters{{}, {}, true}));
			EXPECT_NE(Edit.GetStatus().mMessage.find("shader parameter requirement"), eastl::string::npos);
		}
	}

	// ================================
	// Graphics stage assembly, lifetimes, caching, archives & validation
	// ================================

	TEST(ArdaGraphicsStages, SharedVerticesLifetimesTessellationMeshAndCulling)
	{
		// Shared vertices produce independent pipelines, per-draw instance state, and inherited buffer lifetimes.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc BufDesc;
			BufDesc.mByteSize = 16;
			BufDesc.mUsage = EArdaRHIBufferUsage::Vertex;
			const auto Buffer = AllocateBuffer(Edit, BufDesc);
			const auto Vertex = StageTestVertex(Edit, {{}, Buffer.GetHandle()});
			ASSERT_TRUE(Upload(Edit, Buffer, eastl::vector<uint8_t>(16, 1)));
			const auto RasterA = StageTestRaster(Edit, {Vertex, {}, false, false, 0});
			const auto RasterB = StageTestRaster(Edit, {Vertex, {}, false, false, 1});
			const auto PixelA = StageTestPixel(Edit, {RasterA, {}, true});
			const auto PixelB = StageTestPixel(Edit, {RasterB, {}, true});
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());

			const auto& A = Graph.GetTopology().TryGetNode(PixelA.GetProducer())->mPayload;
			const auto& B = Graph.GetTopology().TryGetNode(PixelB.GetProducer())->mPayload;
			EXPECT_EQ(A.mGraphicsStages,
			    (eastl::vector<FArdaGraphNodeHandle>{Vertex.GetProducer(),
			        RasterA.GetProducer(),
			        PixelA.GetProducer()}));
			EXPECT_EQ(B.mGraphicsStages,
			    (eastl::vector<FArdaGraphNodeHandle>{Vertex.GetProducer(),
			        RasterB.GetProducer(),
			        PixelB.GetProducer()}));
			const auto& PrepA = Graph.GetCompileResult().mNodes.at(PixelA.GetProducer());
			const auto& PrepB = Graph.GetCompileResult().mNodes.at(PixelB.GetProducer());
			EXPECT_NE(PrepA.mGraphicsStageParameters.front().get(), PrepB.mGraphicsStageParameters.front().get());
			const auto& VertexDef = Graph.GetTopology().TryGetNode(Vertex.GetProducer())->mPayload.mDefinition;
			FArdaDependencyExecutionContext Ctx;
			FArdaGraphicsWork Work;
			ASSERT_TRUE(VertexDef->mConfigureGraphics(Ctx, PrepA.mGraphicsStageParameters.front().get(), Work));
			EXPECT_EQ(Work.mDraw.mVertexCount, 1u);
			ASSERT_TRUE(VertexDef->mConfigureGraphics(Ctx, PrepB.mGraphicsStageParameters.front().get(), Work));
			EXPECT_EQ(Work.mDraw.mVertexCount, 1u);
			ASSERT_TRUE(VertexDef->mConfigureGraphics(Ctx, PrepA.mGraphicsStageParameters.front().get(), Work));
			EXPECT_EQ(Work.mDraw.mVertexCount, 2u);
			EXPECT_FALSE(Graph.GetNodeDescription(A.mHandle)
			        .mPipelines.front()
			        .mConfiguration->mGraphics.mDesc.mRasterState.mbFrontCounterClockwise);
			EXPECT_TRUE(Graph.GetNodeDescription(B.mHandle)
			        .mPipelines.front()
			        .mConfiguration->mGraphics.mDesc.mRasterState.mbFrontCounterClockwise);
			EXPECT_TRUE(Graph.GetNodeDescription(Vertex.GetProducer()).mbPipelineStageOnly);
			EXPECT_TRUE(Graph.GetNodeDescription(Vertex.GetProducer()).mAccesses.empty());
			const auto& LastUses =
			    Graph.GetCompileResult().mMemoryPlan->mRequests[Buffer.GetHandle().mIndex].mLastUseNodes;
			EXPECT_NE(eastl::find(LastUses.begin(), LastUses.end(), PixelA.GetProducer().GetIndex()), LastUses.end());
			EXPECT_NE(eastl::find(LastUses.begin(), LastUses.end(), PixelB.GetProducer().GetIndex()), LastUses.end());
			EXPECT_EQ(eastl::find(LastUses.begin(), LastUses.end(), Vertex.GetProducer().GetIndex()), LastUses.end());
		}

		// Complete unused pipelines are culled; tessellation+geometry & mesh(+amplification) & builtin Rasterize infer families.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto V = StageTestVertex(Edit, {});
			ASSERT_TRUE(StageTestPixel(Edit, {StageTestRaster(Edit, {V})}));
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			EXPECT_TRUE(Graph.GetCompileResult().mExecutionOrder.empty());
		}
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto V = StageTestVertex(Edit, {});
			const auto H = StageTestHull(Edit, {V});
			const auto D = StageTestDomain(Edit, {H});
			const auto G = StageTestGeometry(Edit, {D});
			FArdaStageTestParameters RP;
			RP.mInput = G;
			RP.mbTessellation = true;
			const auto R = StageTestRaster(Edit, RP);
			const auto P = StageTestPixel(Edit, {R, {}, true});
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.GetTopology().TryGetNode(P.GetProducer())->mPayload.mGraphicsStages.size(), 6u);
			EXPECT_EQ(
			    Graph.GetNodeDescription(P.GetProducer()).mPipelines.front().mConfiguration->mGraphics.mDesc.mTopology,
			    EArdaRHIPrimitiveTopology::PatchList);
		}
		for (const bool bAmp : {false, true})
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaStageTestParameters MP;
			if (bAmp)
			{
				MP.mInput = StageTestAmplification(Edit, {});
			}
			const auto M = StageTestMesh(Edit, MP);
			const auto R = bAmp ? FArdaGraphStageValue(StageTestRaster(Edit, {M, {}, false, false, 0, false, true}))
			                    : FArdaGraphStageValue(Rasterize(Edit, M, FArdaRHIViewport{0, 16, 0, 16, 0, 1}));
			const auto P = StageTestPixel(Edit, {R, {}, true});
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.GetTopology().TryGetNode(P.GetProducer())->mPayload.mGraphicsStages.size(), bAmp ? 4u : 3u);
			EXPECT_EQ(Graph.GetNodeDescription(P.GetProducer()).mPipelines.front().mKind,
			    EArdaPipelineStateKind::Meshlet);
		}
	}

	TEST(ArdaGraphicsStages, CachingMaterializationAndPreprocessedArchiveExtension)
	{
		// Stage connections participate in persistent revision identity.
		{
			FArdaDependencyGraph Graph;
			const auto Record = [&](bool bOther)
			{
				FArdaGraphEdit Edit(Graph);
				const auto A = StageTestVertex(Edit, {{}, {}, false, false, 1});
				const auto B = StageTestVertex(Edit, {{}, {}, false, false, 2});
				EXPECT_TRUE(StageTestPixel(Edit, {StageTestRaster(Edit, {bOther ? B : A}), {}, true}));
				EXPECT_TRUE(StageTestPixel(Edit, {StageTestRaster(Edit, {bOther ? A : B})}));
				EXPECT_TRUE(Edit.Commit() && Graph.Compile());
				(void)Graph.Execute();
			};
			Record(false);
			const auto First = Graph.GetRevisionStats();
			Record(false);
			EXPECT_EQ(Graph.GetRevisionStats().mCacheHitCount, First.mCacheHitCount + 1);
			Record(true);
			EXPECT_EQ(Graph.GetRevisionStats().mCompileCount, First.mCompileCount + 1);
			Record(false);
			EXPECT_EQ(Graph.GetRevisionStats().mPersistentRevision, First.mPersistentRevision);
		}

		// Materialization completes shader & raster prefixes and participates in cache key.
		for (const bool bCaptureRaster : {false, true})
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto V = StageTestVertex(Edit, {});
			const FArdaGraphStageValue Cap =
			    bCaptureRaster ? FArdaGraphStageValue(StageTestRaster(Edit, {V})) : FArdaGraphStageValue(V);
			const auto Buf = FetchBuffer(Edit, Cap);
			ASSERT_TRUE(Buf);
			Edit.Keep(Buf);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder.size(), 1u);
			EXPECT_TRUE(Graph.GetTopology().TryGetNode(Cap.GetProducer())->mPayload.mbStageMaterialized);
		}
		{
			FArdaDependencyGraph Graph;
			const auto Record = [&](bool bCap)
			{
				FArdaGraphEdit Edit(Graph);
				FArdaRHIBufferDesc D;
				D.mByteSize = 4;
				D.mUsage = EArdaRHIBufferUsage::Vertex;
				const auto B = AllocateBuffer(Edit, D);
				EXPECT_TRUE(Upload(Edit, B, {1, 0, 0, 0}));
				const auto V = StageTestVertex(Edit, {{}, B.GetHandle()});
				if (bCap)
				{
					EXPECT_TRUE(FetchBuffer(Edit, V));
				}
				Edit.Keep(B);
				EXPECT_TRUE(Edit.Commit());
			};
			Record(true);
			ASSERT_TRUE(Graph.Compile());
			const auto Before = Graph.GetRevisionStats();
			(void)Graph.Execute();
			Record(false);
			const auto Status = Graph.Compile();
			EXPECT_FALSE(Status);
			EXPECT_EQ(Graph.GetRevisionStats().mCacheHitCount, Before.mCacheHitCount);
		}

		// Reordered stage declarations & preprocessed graph extension across archives.
		ASSERT_TRUE(RegisterArdaGraphRuleArchive<FArdaReorderStageDeclarationsRule>(
		    FArdaReorderStageDeclarationsRule::GetRuleName(),
		    1,
		    [](FArdaGraphArchiveWriter&, const FArdaReorderStageDeclarationsRule&)
		    {
			    return FArdaRHIStatus{};
		    },
		    [](FArdaGraphArchiveReader&) -> TArdaRHIResult<eastl::shared_ptr<const FArdaReorderStageDeclarationsRule>>
		    {
			    return {eastl::make_shared<FArdaReorderStageDeclarationsRule>(), {}};
		    }));
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Opts;
			Opts.mRules.mPreprocessRules.push_back(MakeArdaGraphRule<FArdaReorderStageDeclarationsRule>());
			ASSERT_TRUE(Edit.SetOptions(Opts));
			const auto Pixel = StageTestPixel(Edit, {StageTestRaster(Edit, {StageTestVertex(Edit, {})}), {}, true});
			ASSERT_TRUE(Edit.Commit());
			auto Pre = Graph.Preprocess();
			ASSERT_TRUE(Pre);
			const auto& Exp = Pre.mValue->GetNodeDescription(Pixel.GetProducer());
			const auto Name = Pre.mValue->GetTopology().TryGetNode(Pixel.GetProducer())->mPayload.mName;
			auto Loaded = FArdaDependencyGraph::Deserialize(Pre.mValue->Serialize().mValue);
			ASSERT_TRUE(Loaded);
			const auto Res = FArdaInductor::Compile(*Loaded.mValue);
			ASSERT_TRUE(Res);
			const auto& Act = Res.mValue.mNodes.at(Loaded.mValue->FindNode(Name)).mDesc;
			ASSERT_EQ(Act.mPipelineStages.size(), Exp.mPipelineStages.size());
			EXPECT_EQ(Act.mPipelines.front().mConfiguration->mGraphics.mDesc.mSampleCount, 4u);
		}
		{
			FArdaDependencyGraph Src;
			{
				FArdaGraphEdit Edit(Src);
				const auto V = StageTestVertex(Edit, {}, "OriginalVertex");
				const auto R = StageTestRaster(Edit, {V}, "OriginalRaster");
				ASSERT_TRUE(StageTestPixel(Edit, {R, {}, true}, "OriginalPixel"));
				ASSERT_TRUE(Edit.Commit());
			}
			auto Loaded = FArdaDependencyGraph::Deserialize(Src.Preprocess().mValue->Serialize().mValue);
			ASSERT_TRUE(Loaded);
			FArdaGraphEdit Ext(*Loaded.mValue);
			FArdaInductorOptions Opts;
			Opts.mRules.mPreprocessRules.insert(Opts.mRules.mPreprocessRules.begin(),
			    MakeArdaGraphRule<FArdaRetainStageOptimizationRule>());
			ASSERT_TRUE(Ext.SetOptions(Opts));
			const FArdaGraphStageValue Existing(Loaded.mValue->FindNode("OriginalRaster"),
			    EArdaGraphStageValueKind::Fragments);
			ASSERT_TRUE(StageTestPixel(Ext, {Existing, {}, true}, "SharedPixel"));
			ASSERT_TRUE(StageTestPixel(Ext,
			    {StageTestRaster(Ext, {StageTestVertex(Ext, {}, "NV")}, "NR"), {}, true},
			    "NewPixel"));
			ASSERT_TRUE(Ext.Commit());
			auto Extended = Loaded.mValue->Preprocess();
			ASSERT_TRUE(Extended);
			for (const char* Name : {"OriginalPixel", "SharedPixel", "NewPixel"})
			{
				const auto& Node = Extended.mValue->GetTopology().TryGetNode(Extended.mValue->FindNode(Name))->mPayload;
				EXPECT_TRUE(Node.mbGraphicsLowered);
				EXPECT_EQ(Node.mGraphicsStages.size(), 3u);
			}
			EXPECT_EQ(Extended.mValue->GetNodeDescription(Extended.mValue->FindNode("OriginalPixel")).mEstimatedCost,
			    17u);
			EXPECT_EQ(Extended.mValue->GetNodeDescription(Extended.mValue->FindNode("SharedPixel")).mEstimatedCost, 3u);
			EXPECT_TRUE(FArdaInductor::Compile(*Extended.mValue));
		}
	}

	TEST(ArdaGraphicsStages, RejectsInvalidTopologiesStagesVisibilityRulesAndOverlappingCrossStageWrites)
	{
		// Rasterizing fragments, wrong shader stage, wrong visibility, unconsumed vertex/raster, vertex->pixel,
		// reversed order cycle, orphan raster after materialization, missing assembly rule, bad tessellation,
		// mixed families, mesh->geometry, missing domain, foreign/canceled/stale producers.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			ASSERT_TRUE(StageTestRaster(E, {StageTestRaster(E, {StageTestVertex(E, {})})}));
			ASSERT_TRUE(E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("incompatible producer"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			ASSERT_TRUE(StageTestVertex(E, {{}, {}, false, true}));
			ASSERT_TRUE(E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("different stage"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaStageTestParameters P;
			P.mbWrongVisibility = true;
			ASSERT_TRUE(StageTestVertex(E, P));
			ASSERT_TRUE(E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("visibility"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph Foreign, G;
			FArdaGraphEdit FE(Foreign), E(G);
			ASSERT_TRUE(StageTestRaster(E, {StageTestVertex(FE, {})}));
			ASSERT_TRUE(E.Commit());
			EXPECT_FALSE(G.Compile());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphVertices Canceled;
			{
				FArdaGraphEdit E(G);
				Canceled = StageTestVertex(E, {});
				ASSERT_TRUE(E.Cancel());
			}
			{
				FArdaGraphEdit E(G);
				ASSERT_TRUE(StageTestRaster(E, {Canceled}));
				ASSERT_TRUE(E.Commit());
			}
			EXPECT_FALSE(G.Compile());
			ASSERT_TRUE(G.DiscardPendingEdits());
			FArdaGraphVertices Prev;
			{
				FArdaGraphEdit E(G);
				Prev = StageTestVertex(E, {});
				ASSERT_TRUE(StageTestPixel(E, {StageTestRaster(E, {Prev}), {}, true}));
				ASSERT_TRUE(E.Commit());
			}
			ASSERT_TRUE(G.Compile());
			(void)G.Execute();
			{
				FArdaGraphEdit E(G);
				ASSERT_TRUE(StageTestRaster(E, {Prev}));
				ASSERT_TRUE(E.Commit());
			}
			EXPECT_FALSE(G.Compile());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			ASSERT_TRUE(StageTestVertex(E, {}, "unconsumed-vertex"));
			ASSERT_TRUE(E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("Incomplete graphics pipeline"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			const auto V = StageTestVertex(E, {});
			ASSERT_TRUE(FetchBuffer(E, V));
			ASSERT_TRUE(StageTestRaster(E, {V}, "unconsumed-raster"));
			ASSERT_TRUE(E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("unconsumed-raster"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			ASSERT_TRUE(StageTestPixel(E, {StageTestVertex(E, {}), {}, true}, "pixel-without-raster"));
			ASSERT_TRUE(E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("incompatible producer"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			const auto V = E.Invoke(FArdaTestVertexStage::GetMetadata().mName, FArdaStageTestParameters{});
			const auto R =
			    E.Invoke(FArdaTestRasterStage::GetMetadata().mName, FArdaStageTestParameters{V.GetVertices()});
			const auto P = E.Invoke(FArdaTestPixelStage::GetMetadata().mName,
			    FArdaStageTestParameters{R.GetFragments(), {}, true});
			ASSERT_TRUE(E.Order(P, V) && E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("cycle"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaInductorOptions Opts;
			auto& Rules = Opts.mRules.mPreprocessRules;
			Rules.erase(eastl::remove_if(Rules.begin(),
			                Rules.end(),
			                [](const auto& R)
			                {
				                return eastl::string(R->GetName()) == "FArdaAssembleGraphicsStagesRule";
			                }),
			    Rules.end());
			ASSERT_TRUE(E.SetOptions(Opts) && StageTestVertex(E, {}) && E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("require FArdaAssembleGraphicsStagesRule"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			ASSERT_TRUE(StageTestPixel(E,
			    {StageTestRaster(E, {StageTestDomain(E, {StageTestHull(E, {StageTestVertex(E, {})})})})}));
			ASSERT_TRUE(E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("patch-list topology"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			ASSERT_TRUE(StageTestPixel(E, {StageTestRaster(E, {StageTestMesh(E, {})}), {}, true}));
			ASSERT_TRUE(E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("pipeline families"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			ASSERT_TRUE(StageTestGeometry(E, {StageTestMesh(E, {})}) && E.Commit());
			EXPECT_FALSE(G.Compile());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			const auto H = StageTestHull(E, {StageTestVertex(E, {})});
			ASSERT_TRUE(
			    StageTestRaster(E, {FArdaGraphStageValue(H.GetProducer(), EArdaGraphStageValueKind::Vertices)}) &&
			    E.Commit());
			EXPECT_FALSE(G.Compile());
		}
		for (const bool bDisjoint : {false, true})
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaRHIBufferDesc BD;
			BD.mByteSize = 32;
			BD.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			const auto Buf = AllocateBuffer(E, BD);
			FArdaStageTestParameters VP;
			VP.mBuffer = Buf.GetHandle();
			VP.mbUAVWrite = true;
			VP.mBufferSize = 16;
			FArdaStageTestParameters PP;
			PP.mInput = StageTestRaster(E, {StageTestVertex(E, VP)});
			PP.mBuffer = Buf.GetHandle();
			PP.mbKeep = true;
			PP.mBufferOffset = bDisjoint ? 16 : 0;
			PP.mBufferSize = 16;
			ASSERT_TRUE(StageTestPixel(E, PP) && E.Commit());
			const auto Status = G.Compile();
			EXPECT_EQ(bool(Status), bDisjoint);
			if (!bDisjoint)
			{
				EXPECT_NE(Status.mMessage.find("inter-stage memory barrier"), eastl::string::npos);
			}
		}
	}

	// ================================
	// Ray-tracing stage assembly & validation
	// ================================

	TEST(ArdaRayStages, AssemblesProvidersCachesIdentityAndRejectsInvalidStagesOrMissingRule)
	{
		// Shared providers assemble independent ray-generation pipelines.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc BD;
			BD.mByteSize = 16;
			BD.mStructureStride = 4;
			BD.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess |
			    EArdaRHIBufferUsage::ShaderResource;
			const auto Input = AllocateBuffer(Edit, BD);
			Clear(Edit, Input, uint32_t{0});
			const auto Miss = TestRayMiss(Edit, {{}, Input});
			const auto Closest = TestRayClosest(Edit, {});
			const auto Any = TestRayAny(Edit, {});
			const auto Intersection = TestRayIntersection(Edit, {});
			const auto Callable = TestRayCallable(Edit, {});
			const auto A = TestRayGenerate(Edit, {{Miss, Closest, Any, Intersection, Callable}});
			const auto B = TestRayGenerate(Edit, {{Miss, Callable}});
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			EXPECT_TRUE(Graph.GetTopology().TryGetNode(A.GetHandle())->mPayload.mbRayTracingLowered);
			EXPECT_EQ(Graph.GetNodeDescription(A.GetHandle()).mPipelineStages.size(), 6u);
			EXPECT_EQ(Graph.GetNodeDescription(B.GetHandle()).mPipelineStages.size(), 3u);
			EXPECT_EQ(Graph.GetNodeDescription(A.GetHandle()).mPipelines.front().mKind,
			    EArdaPipelineStateKind::RayTracing);
			EXPECT_TRUE(Graph.GetNodeDescription(Miss.GetProducer()).mbPipelineStageOnly);
			EXPECT_TRUE(Graph.GetNodeDescription(Miss.GetProducer()).mAccesses.empty());
		}

		// Provider selection participates in cache identity.
		{
			FArdaDependencyGraph Graph;
			const auto Construct = [&](bool bOther)
			{
				FArdaGraphEdit Edit(Graph);
				const auto A = TestRayMiss(Edit, {{}, {}, false, false, 1});
				const auto B = TestRayMiss(Edit, {{}, {}, false, false, 2});
				EXPECT_TRUE(TestRayGenerate(Edit, {{bOther ? B : A}}));
				EXPECT_TRUE(Edit.Commit() && Graph.Compile());
				(void)Graph.Execute();
			};
			Construct(false);
			const auto First = Graph.GetRevisionStats();
			Construct(false);
			EXPECT_EQ(Graph.GetRevisionStats().mCacheHitCount, First.mCacheHitCount + 1);
			Construct(true);
			EXPECT_EQ(Graph.GetRevisionStats().mCompileCount, First.mCompileCount + 1);
		}

		// Rejections: wrong shader stage, wrong input kind, wrong visibility, missing assembly rule.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			ASSERT_TRUE(TestRayMiss(E, {{}, {}, true}) && E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("different pipeline stage"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			const auto M = TestRayMiss(E, {});
			ASSERT_TRUE(
			    TestRayGenerate(E, {{FArdaGraphStageValue(M.GetProducer(), EArdaGraphStageValueKind::Fragments)}}) &&
			    E.Commit());
			EXPECT_FALSE(G.Compile());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			ASSERT_TRUE(TestRayMiss(E, {{}, {}, false, true}) && E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("visibility"), eastl::string::npos);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaInductorOptions Opts;
			auto& Rules = Opts.mRules.mPreprocessRules;
			Rules.erase(eastl::remove_if(Rules.begin(),
			                Rules.end(),
			                [](const auto& R)
			                {
				                return eastl::string(R->GetName()) == "FArdaAssembleRayTracingStagesRule";
			                }),
			    Rules.end());
			ASSERT_TRUE(E.SetOptions(Opts) && TestRayMiss(E, {}) && E.Commit());
			EXPECT_FALSE(G.Compile());
		}
	}

	// ================================
	// Shader parameter & layout contract validation
	// ================================

	TEST(ArdaShaderContract, ValidatesPreparedLayoutsVisibilitiesNodeSchemasAndRayLocalRecords)
	{
		// Vertex contract survives empty pixel assembly.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaRasterConfig R;
			R.mViewport = {0.f, 8.f, 0.f, 8.f, 0.f, 1.f};
			ASSERT_TRUE(EmptyContractPixels(E, Rasterize(E, MissingContractVertices(E, 3u), R)) && E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("no node argument schema"), eastl::string::npos);
		}

		// Prepared compute contract requires exact layout, rejects extra register space, null/empty/mismatched metadata.
		{
			auto C = MakeComputeContractConfig();
			EXPECT_TRUE(ValidateArdaPipelineShaderContract(C));
			const auto Orig = C.mCompute.mDesc.mBindingLayouts.front()->GetDesc();
			C.mCompute.mDesc.mBindingLayouts.clear();
			EXPECT_FALSE(ValidateArdaPipelineShaderContract(C));
			for (uint32_t Case = 0; Case < 4; ++Case)
			{
				auto Mut = Orig;
				if (Case == 0)
				{
					Mut.mItems.front().mType = EArdaRHIBindingType::StructuredBufferSRV;
				}
				if (Case == 1)
				{
					Mut.mItems.front().mArraySize = 2;
				}
				if (Case == 2)
				{
					Mut.mVisibility = EArdaRHIShaderStage::Pixel;
				}
				if (Case == 3)
				{
					Mut.mItems.front().mSlot = 1;
				}
				C.mCompute.mDesc.mBindingLayouts = {FArdaRHIBindingLayoutRef(new FArdaFakeBindingLayout(Mut))};
				EXPECT_FALSE(ValidateArdaPipelineShaderContract(C)) << Case;
			}
			C = MakeComputeContractConfig();
			auto Extra = Orig;
			Extra.mRegisterSpace = 9;
			C.mCompute.mDesc.mBindingLayouts.push_back(FArdaRHIBindingLayoutRef(new FArdaFakeBindingLayout(Extra)));
			EXPECT_FALSE(ValidateArdaPipelineShaderContract(C));

			C = MakeComputeContractConfig();
			C.mCompute.mDesc.mComputeShader = MakeFakeStageShader(EArdaRHIShaderStage::Compute, nullptr, 0);
			EXPECT_FALSE(ValidateArdaPipelineShaderContract(C));

			const FArdaShaderParameterMetadata Empty("Empty", 1, 1, {});
			C = MakeComputeContractConfig();
			C.mCompute.mDesc.mComputeShader = MakeFakeStageShader(EArdaRHIShaderStage::Compute, &Empty, 0);
			EXPECT_FALSE(ValidateArdaPipelineShaderContract(C));
			C.mCompute.mDesc.mBindingLayouts.clear();
			EXPECT_TRUE(ValidateArdaPipelineShaderContract(C));

			C = MakeComputeContractConfig();
			C.mCompute.mDesc.mComputeShader =
			    MakeFakeStageShader(EArdaRHIShaderStage::Compute, &FArdaPixelContract::GetStaticMetadata(), 0);
			C.mCompute.mDesc.mBindingLayouts = {MakeContractLayout(FArdaPixelContract::GetStaticMetadata())};
			EXPECT_FALSE(ValidateArdaPipelineShaderContract(C));
		}

		// Independent vertex & pixel contracts sharing register space.
		{
			FArdaInductorPipelineConfiguration C;
			C.mKind = EArdaPipelineStateKind::Graphics;
			C.mGraphics.mDesc.mVertexShader =
			    MakeFakeStageShader(EArdaRHIShaderStage::Vertex, &FArdaVertexContract::GetStaticMetadata(), 0);
			C.mGraphics.mDesc.mPixelShader =
			    MakeFakeStageShader(EArdaRHIShaderStage::Pixel, &FArdaPixelContract::GetStaticMetadata(), 0);
			C.mGraphics.mDesc.mBindingLayouts = {MakeContractLayout(FArdaVertexContract::GetStaticMetadata()),
			    MakeContractLayout(FArdaPixelContract::GetStaticMetadata())};
			EXPECT_TRUE(ValidateArdaPipelineShaderContract(C));
			C.mGraphics.mDesc.mBindingLayouts.pop_back();
			EXPECT_FALSE(ValidateArdaPipelineShaderContract(C));
		}

		// Declarative node binding completeness, access widening, and ray local SBT records.
		{
			const auto C = MakeComputeContractConfig();
			FArdaDependencyNodeDesc D;
			EXPECT_FALSE(ValidateArdaNodeShaderContract(D, C, "default"));
			D.BindShader<FArdaComputeContract>({{"mData", {}}});
			EXPECT_TRUE(ValidateArdaNodeShaderContract(D, C, "default"));
			D.mShaderBindings.front().mResources.clear();
			EXPECT_FALSE(ValidateArdaNodeShaderContract(D, C, "default"));

			FArdaDependencyNodeDesc Narrow;
			Narrow.BindShader<FArdaNarrowComputeContract>({{"mData", {}}});
			EXPECT_FALSE(ValidateArdaNodeShaderContract(Narrow, C, "default"));
			Narrow.mShaderBindings.front().mResources.front().mAccess = EArdaDependencyAccess::ReadWrite;
			EXPECT_TRUE(ValidateArdaNodeShaderContract(Narrow, C, "default"));

			FArdaInductorPipelineConfiguration Ray;
			Ray.mKind = EArdaPipelineStateKind::RayTracing;
			Ray.mRayTracing.mDesc.mShaders.push_back({"RayGen",
			    MakeFakeStageShader(EArdaRHIShaderStage::RayGeneration, &FArdaRayLocalContract::GetStaticMetadata(), 0),
			    MakeContractLayout(FArdaRayLocalContract::GetStaticMetadata())});
			EXPECT_TRUE(ValidateArdaPipelineShaderContract(Ray));
			FArdaDependencyNodeDesc RayDesc;
			EXPECT_FALSE(ValidateArdaNodeShaderContract(RayDesc, Ray, "default"));
			FArdaDependencyShaderTable Table;
			FArdaDependencyShaderTableRecord Record;
			Record.mExportName = "RayGen";
			Record.mLocalBindings.mMetadata = &FArdaRayLocalContract::GetStaticMetadata();
			Record.mLocalBindings.mResources.push_back({"mData", {}});
			Table.mRecords.push_back(Record);
			RayDesc.mShaderTables.push_back(Table);
			EXPECT_TRUE(ValidateArdaNodeShaderContract(RayDesc, Ray, "default"));
			RayDesc.mShaderTables.front().mRecords.front().mLocalBindings.mResources.front().mAccess =
			    EArdaDependencyAccess::Write;
			EXPECT_FALSE(ValidateArdaNodeShaderContract(RayDesc, Ray, "default"));
		}
	}
}

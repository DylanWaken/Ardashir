#include "ArdaDependencyGraph.h"
#include "ArdaGraphTestHelpers.h"
#include "ArdaTestFakes.h"
#include "Inductor/Compiler/ArdaInductorCommandProgram.h"
#include "Inductor/Compiler/ArdaInductorPipelineCompiler.h"
#include "Inductor/Runtime/ArdaInductorRuntime.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Shaders/ArdaShaderParameters.h"

#include <EASTL/algorithm.h>
#include <gtest/gtest.h>
#include <limits>

namespace arda::inductor_batching_and_pipeline_tests
{
	using namespace arda;

	namespace
	{
		// ================================
		// Shared fake shaders, layouts & shader parameter structs
		// ================================

		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaEmptyBatchShaderParams)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaPipelineTextureSpaceOneParams)
			ARDA_SHADER_TEXTURE_SRV(mTexture, 0, 1, EArdaRHIShaderStage::Vertex)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaPipelinePixelConstantParams)
			ARDA_SHADER_CONSTANT_BUFFER(mBuffer, 0, 0, EArdaRHIShaderStage::Pixel)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaPipelineVertexConstantParams)
			ARDA_SHADER_CONSTANT_BUFFER(mBuffer, 0, 0, EArdaRHIShaderStage::Vertex)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaPipelinePixelTextureParams)
			ARDA_SHADER_TEXTURE_SRV(mTexture, 0, 0, EArdaRHIShaderStage::Pixel)
		ARDA_END_SHADER_PARAMETER_STRUCT()

		FArdaRHIShaderRef MakeBatchFakeShader(EArdaRHIShaderStage Stage,
		    uint64_t Key,
		    const FArdaShaderParameterMetadata* Params = &FArdaEmptyBatchShaderParams::GetStaticMetadata())
		{
			return FArdaRHIShaderRef(new FArdaFakeShader(Stage, Params, "BatchPipeFixture", Key));
		}

		FArdaInductorPipelineContribution MakePipeStage(EArdaRHIShaderStage Type,
		    uint64_t Key,
		    const char* Group = "",
		    const FArdaShaderParameterMetadata* Params = &FArdaEmptyBatchShaderParams::GetStaticMetadata())
		{
			FArdaInductorPipelineContribution Result;
			Result.mShader = MakeBatchFakeShader(Type, Key, Params);
			Result.mGroup = Group;
			return Result;
		}

		FArdaRHIBindingLayoutRef MakePipeLayout(uint32_t Space,
		    EArdaRHIBindingType Type,
		    EArdaRHIShaderStage Visibility)
		{
			FArdaRHIBindingLayoutDesc Desc;
			Desc.mVisibility = Visibility;
			Desc.mRegisterSpace = Space;
			Desc.mbRegisterSpaceIsDescriptorSet = true;
			Desc.mItems.push_back({0, 1, Type});
			return FArdaRHIBindingLayoutRef(new graph_test_helpers::FArdaFakeBindingLayout(eastl::move(Desc)));
		}

		FArdaInductorPipelineRequest MakePipeRequest(uint64_t Terminal,
		    EArdaPipelineStateKind Kind = EArdaPipelineStateKind::Graphics)
		{
			FArdaInductorPipelineRequest Result;
			Result.mSlot = "main";
			Result.mTerminalNodeId = Terminal;
			Result.mKind = Kind;
			return Result;
		}

		// ================================
		// Pipeline batching fixture nodes & rules
		// ================================

#define ARDA_BATCH_TEST_PARAMS(Name)                                                                                   \
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(Name)                                                                             \
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mResource)                                                  \
		ARDA_NODE_PARAMETER_WITH_DEFAULT(EArdaDependencyAccess, mAccess, EArdaDependencyAccess::Read)                  \
		ARDA_NODE_PARAMETER_WITH_DEFAULT(EArdaRHIResourceState, mState, EArdaRHIResourceState::ShaderResource)         \
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mShader, 1)                                                         \
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mFixedState, 0)                                                     \
	ARDA_END_NODE_PARAMETER_STRUCT()
		ARDA_BATCH_TEST_PARAMS(FArdaBatchComputeParameters)
		ARDA_BATCH_TEST_PARAMS(FArdaBatchGraphicsParameters)
		ARDA_BATCH_TEST_PARAMS(FArdaBatchMeshletParameters)
		ARDA_BATCH_TEST_PARAMS(FArdaBatchRayParameters)
		ARDA_BATCH_TEST_PARAMS(FArdaBatchWorkParameters)
#undef ARDA_BATCH_TEST_PARAMS

		template <class Parameters, EArdaPipelineStateKind Family, EArdaNodeType Type>
		struct TArdaBatchTestNode : TArdaNodeDefinition<TArdaBatchTestNode<Parameters, Family, Type>, Parameters, Type>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {eastl::string("test.pipeline-batch.") + eastl::to_string(uint32_t(Family)), 1};
			}

			static FArdaDependencyNodeDesc Describe(const Parameters& P, const FArdaEmptyDependencyNodeState&)
			{
				FArdaDependencyNodeDesc Desc;
				Desc.mbSideEffect = true;
				if (P.mResource)
				{
					Desc.mAccesses.push_back({P.mResource, P.mAccess, P.mState});
				}
				auto Config = eastl::make_shared<FArdaInductorPipelineConfiguration>();
				Config->mKind = Family;
				const auto AddStage = [&](EArdaRHIShaderStage S)
				{
					FArdaInductorPipelineContribution C;
					C.mShader = MakeBatchFakeShader(S, uint64_t(P.mShader) * 100000 + uint64_t(S) + 700);
					if (S == EArdaRHIShaderStage::RayGeneration)
					{
						C.mExportName = "RayGen";
					}
					Desc.mPipelineStages.push_back(eastl::move(C));
				};
				if constexpr (Family == EArdaPipelineStateKind::Compute)
				{
					AddStage(EArdaRHIShaderStage::Compute);
				}
				else if constexpr (Family == EArdaPipelineStateKind::Graphics)
				{
					AddStage(EArdaRHIShaderStage::Vertex);
					AddStage(EArdaRHIShaderStage::Pixel);
					Config->mGraphics.mDesc.mRasterState.mbFrontCounterClockwise = P.mFixedState != 0;
					Config->mGraphics.mDesc.mDepthStencilState = {false, false};
				}
				else if constexpr (Family == EArdaPipelineStateKind::Meshlet)
				{
					AddStage(EArdaRHIShaderStage::Mesh);
					AddStage(EArdaRHIShaderStage::Pixel);
					Config->mMeshlet.mDesc.mDepthStencilState = {false, false};
				}
				else if constexpr (Family == EArdaPipelineStateKind::RayTracing)
				{
					AddStage(EArdaRHIShaderStage::RayGeneration);
				}
				else
				{
					AddStage(EArdaRHIShaderStage::WorkGraph);
					Config->mWorkGraph.mDesc.mProgramName = "program";
					Config->mWorkGraph.mDesc.mEntryPoint = "entry";
				}
				Desc.mPipelines.push_back({"default", 0, Family, {}, Config});
				return Desc;
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const Parameters&,
			    const FArdaEmptyDependencyNodeState&,
			    FArdaEmptyDependencyNodeState&)
			{
				return {};
			}
		};

		using FArdaBatchComputeNode =
		    TArdaBatchTestNode<FArdaBatchComputeParameters, EArdaPipelineStateKind::Compute, EArdaNodeType::Compute>;
		using FArdaBatchGraphicsNode =
		    TArdaBatchTestNode<FArdaBatchGraphicsParameters, EArdaPipelineStateKind::Graphics, EArdaNodeType::Graphics>;
		using FArdaBatchMeshletNode =
		    TArdaBatchTestNode<FArdaBatchMeshletParameters, EArdaPipelineStateKind::Meshlet, EArdaNodeType::Meshlet>;
		using FArdaBatchRayNode =
		    TArdaBatchTestNode<FArdaBatchRayParameters, EArdaPipelineStateKind::RayTracing, EArdaNodeType::RayTracing>;
		using FArdaBatchWorkNode =
		    TArdaBatchTestNode<FArdaBatchWorkParameters, EArdaPipelineStateKind::WorkGraph, EArdaNodeType::WorkGraph>;

		template <class Node>
		void VerifyResourceBatching(bool bShared, bool bWrite)
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Opts;
			auto& Rules = Opts.mRules.mCompileRules;
			Rules.erase(eastl::remove_if(Rules.begin(),
			                Rules.end(),
			                [](const auto& R)
			                {
				                return dynamic_cast<const FArdaSearchOrderRule*>(R.get()) != nullptr;
			                }),
			    Rules.end());
			ASSERT_TRUE(Edit.SetOptions(Opts));
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 16;
			const auto FirstRes = Upload(Edit, AllocateBuffer(Edit, Desc), eastl::vector<uint8_t>(16, 0));
			const auto SecondRes =
			    bShared ? FirstRes : Upload(Edit, AllocateBuffer(Edit, Desc), eastl::vector<uint8_t>(16, 1));
			typename Node::FArdaParameters P;
			P.mResource = FirstRes.GetHandle();
			P.mAccess = bWrite ? EArdaDependencyAccess::Write : EArdaDependencyAccess::Read;
			P.mState = bWrite ? EArdaRHIResourceState::UnorderedAccess : EArdaRHIResourceState::ShaderResource;
			const auto First = Edit.Invoke<Node>(P);
			P.mResource = SecondRes.GetHandle();
			const auto Second = Edit.Invoke<Node>(P);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			bool bGrouped = false;
			for (const auto& D : Graph.GetCompileResult().mDispatches)
			{
				bGrouped |= D.mNodes == eastl::vector<FArdaGraphNodeHandle>{First.GetHandle(), Second.GetHandle()};
			}
			EXPECT_EQ(bGrouped, !(bShared && bWrite));
			EXPECT_TRUE(Graph.GetCompileResult().mInstancedDraws.empty());
		}

		class FArdaCorruptPipelineBatchRule final : public FArdaGraphCompileRule
		{
		public:
			const char* GetName() const noexcept override
			{
				return "CorruptPipelineBatch";
			}

			FArdaRHIStatus Apply(const FArdaInductorGraph&, FArdaInductorCompileResult& R) const override
			{
				R.mPipelineBatches.front().push_back(R.mPipelineBatches.front().front());
				return {};
			}
		};

		class FArdaSplitPipelineBatchRule final : public FArdaGraphCompileRule
		{
		public:
			const char* GetName() const noexcept override
			{
				return "SplitPipelineBatch";
			}

			FArdaRHIStatus Apply(const FArdaInductorGraph&, FArdaInductorCompileResult& R) const override
			{
				auto Prev = eastl::move(R.mPipelineBatches);
				R.mPipelineBatches.clear();
				for (const auto& B : Prev)
				{
					for (auto H : B)
					{
						R.mPipelineBatches.push_back({H});
					}
				}
				R.mInstancedDraws.clear();
				return {};
			}
		};

		class FArdaSeparateQueueBatchRule final : public FArdaInductorQueueRule
		{
		public:
			const char* GetName() const noexcept override
			{
				return "SeparateBatchQueues";
			}

			FArdaRHIStatus Assign(const FArdaInductorQueueContext&, FArdaInductorCompileResult& R) const override
			{
				R.mQueues.assign(R.mExecutionOrder.size(), EArdaRHIQueueType::Graphics);
				if (R.mQueues.size() > 1)
				{
					R.mQueues.back() = EArdaRHIQueueType::Compute;
				}
				return {};
			}
		};

		// ================================
		// Instancing fixture nodes
		// ================================

		FArdaDependencyNodeDesc DescribeInstancingStage(EArdaRHIShaderStage Stage)
		{
			static const FArdaRHIShaderRef V = MakeBatchFakeShader(EArdaRHIShaderStage::Vertex, 25001);
			static const FArdaRHIShaderRef P = MakeBatchFakeShader(EArdaRHIShaderStage::Pixel, 25002);
			FArdaDependencyNodeDesc Desc;
			FArdaInductorPipelineContribution C;
			C.mShader = Stage == EArdaRHIShaderStage::Vertex ? V : P;
			Desc.mPipelineStages.push_back(eastl::move(C));
			Desc.mbSideEffect = Stage == EArdaRHIShaderStage::Pixel;
			return Desc;
		}

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaInstancingVertexParameters)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mStartInstance, 0)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaInstancingVertexNode
		    : TArdaNodeDefinition<FArdaInstancingVertexNode, FArdaInstancingVertexParameters, EArdaNodeType::Vertex>
		{
			static constexpr EArdaGraphicsInstancing mGraphicsInstancing = EArdaGraphicsInstancing::ContiguousInstances;

			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.instancing.vertex", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
			{
				return DescribeInstancingStage(EArdaRHIShaderStage::Vertex);
			}

			static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext&,
			    const FArdaParameters& P,
			    const FArdaState&,
			    FArdaInstanceState&,
			    FArdaGraphicsWork& Work)
			{
				Work.mDraw.mVertexCount = 3;
				Work.mDraw.mStartInstance = P.mStartInstance;
				return {};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaInstancingVertexNode, InstancingVertexTest);
		ARDA_DEFINE_GRAPH_NODE(FArdaInstancingVertexNode, InstancingVertexTest);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaInstancingPixelParameters)
			ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mInput)
			ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mResource)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbWrite, false)
		ARDA_END_NODE_PARAMETER_STRUCT()

		template <EArdaGraphicsInstancing Policy>
		struct TArdaInstancingPixelNode : TArdaNodeDefinition<TArdaInstancingPixelNode<Policy>,
		                                      FArdaInstancingPixelParameters,
		                                      EArdaNodeType::Pixel>
		{
			static constexpr EArdaGraphicsInstancing mGraphicsInstancing = Policy;

			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {Policy == EArdaGraphicsInstancing::ContiguousInstances ? "test.instancing.pixel"
				                                                               : "test.instancing.unspecified.pixel",
				    1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaInstancingPixelParameters& P,
			    const FArdaEmptyDependencyNodeState&)
			{
				auto Desc = DescribeInstancingStage(EArdaRHIShaderStage::Pixel);
				if (P.mResource)
				{
					Desc.mAccesses.push_back({P.mResource,
					    P.mbWrite ? EArdaDependencyAccess::Write : EArdaDependencyAccess::Read,
					    P.mbWrite ? EArdaRHIResourceState::UnorderedAccess : EArdaRHIResourceState::ShaderResource});
				}
				return Desc;
			}
		};

		using FArdaInstancingPixelNode = TArdaInstancingPixelNode<EArdaGraphicsInstancing::ContiguousInstances>;
		using FArdaUnspecifiedInstancingPixelNode = TArdaInstancingPixelNode<EArdaGraphicsInstancing::Disabled>;
		ARDA_DECLARE_GRAPH_NODE(FArdaInstancingPixelNode, InstancingPixelTest);
		ARDA_DEFINE_GRAPH_NODE(FArdaInstancingPixelNode, InstancingPixelTest);
		ARDA_DECLARE_GRAPH_NODE(FArdaUnspecifiedInstancingPixelNode, UnspecifiedInstancingPixelTest);
		ARDA_DEFINE_GRAPH_NODE(FArdaUnspecifiedInstancingPixelNode, UnspecifiedInstancingPixelTest);

		FArdaGraphFragments AddInstancingRaster(FArdaGraphEdit& Edit, uint32_t Instance)
		{
			FArdaRasterConfig Config;
			Config.mViewport = {0.f, 16.f, 0.f, 16.f, 0.f, 1.f};
			return Rasterize(Edit, InstancingVertexTest(Edit, Instance), Config);
		}

		FArdaGraphicsWork MakeInstancingWork(bool bIndexed = false, uint32_t Start = 0, uint32_t Count = 1)
		{
			FArdaGraphicsWork Work;
			Work.mbIndexed = bIndexed;
			Work.mDraw.mVertexCount = 3;
			Work.mDraw.mStartInstance = Start;
			Work.mDraw.mInstanceCount = Count;
			Work.mState.mViewports.push_back({0.f, 16.f, 0.f, 16.f, 0.f, 1.f});
			Work.mState.mScissors.push_back({0, 16, 0, 16});
			Work.mState.mVertexBuffers.push_back({{}, 0, 0});
			return Work;
		}

		// ================================
		// Resource alias fixture
		// ================================

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaResourceAliasParameters)
			ARDA_NODE_BUFFER(mSource, EArdaDependencyAccess::Read, EArdaRHIResourceState::CopySource)
			ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaResourceAliasNode final
		    : TArdaNodeDefinition<FArdaResourceAliasNode, FArdaResourceAliasParameters, EArdaNodeType::Subgraph>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.rules.resource-alias", 1};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Ctx, FArdaParameters& P)
			{
				FArdaRHIBufferDesc D;
				D.mByteSize = 16;
				return Ctx.Buffer(P.mOutput, "Destination", D);
			}

			static FArdaRHIStatus Build(FArdaSubgraphContext& Ctx, const FArdaParameters&)
			{
				return Ctx.DeclareOutput("Destination", Ctx.RequestBufferInput("mSource"));
			}
		};

		class FArdaPersistAliasedResourceRule final : public FArdaGraphPreprocessRule
		{
		public:
			explicit FArdaPersistAliasedResourceRule(FArdaDependencyResourceHandle R)
			    : mResource(R)
			{
			}

			const char* GetName() const noexcept override
			{
				return "PersistAliasedResource";
			}

			FArdaRHIStatus Apply(FArdaInductorGraph& G) const override
			{
				auto* Res = G.EditResource(mResource);
				if (!Res)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Missing aliased resource.");
				}
				Res->mbPersistent = true;
				return {};
			}

			FArdaDependencyResourceHandle mResource;
		};
	}

	// ================================
	// Pipeline batching & automatic instancing tests
	// ================================

	TEST(ArdaInductorBatching, FamiliesHazardsQueuesCustomSplitsAndForgedMembership)
	{
		VerifyResourceBatching<FArdaBatchComputeNode>(false, false);
		VerifyResourceBatching<FArdaBatchGraphicsNode>(false, false);
		VerifyResourceBatching<FArdaBatchMeshletNode>(false, false);
		VerifyResourceBatching<FArdaBatchRayNode>(false, false);
		VerifyResourceBatching<FArdaBatchWorkNode>(false, false);
		VerifyResourceBatching<FArdaBatchComputeNode>(true, false);
		VerifyResourceBatching<FArdaBatchComputeNode>(true, true);
		VerifyResourceBatching<FArdaBatchComputeNode>(false, true);

		for (bool bShader : {false, true})
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaBatchGraphicsParameters P;
			E.Invoke<FArdaBatchGraphicsNode>(P);
			if (bShader)
			{
				P.mShader = 2;
			}
			else
			{
				P.mFixedState = 1;
			}
			E.Invoke<FArdaBatchGraphicsNode>(P);
			ASSERT_TRUE(E.Commit() && G.Compile());
			EXPECT_EQ(G.GetCompileResult().mPipelineBatches.size(), 2u);
			EXPECT_EQ(G.GetCompileResult().mDispatches.size(), 2u);
		}

		// Storage producer->consumer keeps barrier boundary.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaRHIBufferDesc D;
			D.mByteSize = 16;
			const auto Res = AllocateBuffer(E, D);
			FArdaBatchComputeParameters P{Res.GetHandle(),
			    EArdaDependencyAccess::Write,
			    EArdaRHIResourceState::UnorderedAccess};
			const auto Prod = E.Invoke<FArdaBatchComputeNode>(P);
			P.mAccess = EArdaDependencyAccess::Read;
			const auto Cons = E.Invoke<FArdaBatchComputeNode>(P);
			ASSERT_TRUE(E.Commit() && G.Compile());
			ASSERT_EQ(G.GetCompileResult().mDispatches.size(), 2u);
			EXPECT_EQ(G.GetCompileResult().mDispatches[0].mNodes.front(), Prod.GetHandle());
			EXPECT_EQ(G.GetCompileResult().mDispatches[1].mNodes.front(), Cons.GetHandle());
		}

		// Queue changes split batches; custom split rule allowed; forged membership rejected.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaInductorOptions O;
			for (auto& R : O.mRules.mCompileRules)
			{
				if (dynamic_cast<const FArdaInductorQueueRule*>(R.get()))
				{
					R = MakeArdaGraphRule<FArdaSeparateQueueBatchRule>();
				}
			}
			ASSERT_TRUE(E.SetOptions(O));
			E.Invoke<FArdaBatchComputeNode>(FArdaBatchComputeNode::FArdaParameters{});
			E.Invoke<FArdaBatchComputeNode>(FArdaBatchComputeNode::FArdaParameters{});
			ASSERT_TRUE(E.Commit() && G.Compile());
			EXPECT_EQ(G.GetCompileResult().mPipelineBatches.size(), 2u);
			EXPECT_NE(G.GetCompileResult().mDispatches[0].mQueue, G.GetCompileResult().mDispatches[1].mQueue);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaInductorOptions O;
			for (auto It = O.mRules.mCompileRules.begin(); It != O.mRules.mCompileRules.end(); ++It)
			{
				if (dynamic_cast<const FArdaFlattenDispatchesRule*>(It->get()))
				{
					O.mRules.mCompileRules.insert(It, MakeArdaGraphRule<FArdaSplitPipelineBatchRule>());
					break;
				}
			}
			ASSERT_TRUE(E.SetOptions(O));
			E.Invoke<FArdaBatchComputeNode>(FArdaBatchComputeNode::FArdaParameters{});
			E.Invoke<FArdaBatchComputeNode>(FArdaBatchComputeNode::FArdaParameters{});
			ASSERT_TRUE(E.Commit() && G.Compile());
			EXPECT_EQ(G.GetCompileResult().mPipelineBatches.size(), 2u);
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaInductorOptions O;
			O.mRules.mCompileRules.push_back(MakeArdaGraphRule<FArdaCorruptPipelineBatchRule>());
			ASSERT_TRUE(E.SetOptions(O));
			E.Invoke<FArdaBatchComputeNode>(FArdaBatchComputeNode::FArdaParameters{});
			ASSERT_TRUE(E.Commit());
			EXPECT_NE(G.Compile().mMessage.find("batch"), eastl::string::npos);
		}
	}

	TEST(ArdaInductorInstancing, CompilerGroupingPoliciesAndNativeMergeChecks)
	{
		// Pure traditional draws merge; opt-in missing, distinct logical resources, and storage writes prevent merge.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			const auto First = InstancingPixelTest(E, AddInstancingRaster(E, 0));
			const auto Second = InstancingPixelTest(E, AddInstancingRaster(E, 1));
			ASSERT_TRUE(E.Commit() && G.Compile());
			ASSERT_EQ(G.GetCompileResult().mInstancedDraws.size(), 1u);
			EXPECT_EQ(G.GetCompileResult().mInstancedDraws.front(),
			    (eastl::vector<FArdaGraphNodeHandle>{First.GetProducer(), Second.GetProducer()}));
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			UnspecifiedInstancingPixelTest(E, AddInstancingRaster(E, 0));
			UnspecifiedInstancingPixelTest(E, AddInstancingRaster(E, 1));
			ASSERT_TRUE(E.Commit() && G.Compile());
			EXPECT_TRUE(G.GetCompileResult().mInstancedDraws.empty());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaRHIBufferDesc D;
			D.mByteSize = 16;
			const auto A = Upload(E, AllocateBuffer(E, D), eastl::vector<uint8_t>(16, 0));
			const auto B = Upload(E, AllocateBuffer(E, D), eastl::vector<uint8_t>(16, 1));
			InstancingPixelTest(E, AddInstancingRaster(E, 0), A.GetHandle());
			InstancingPixelTest(E, AddInstancingRaster(E, 1), B.GetHandle());
			ASSERT_TRUE(E.Commit() && G.Compile());
			EXPECT_TRUE(G.GetCompileResult().mInstancedDraws.empty());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			FArdaRHIBufferDesc D;
			D.mByteSize = 16;
			const auto Buf = AllocateBuffer(E, D);
			InstancingPixelTest(E, AddInstancingRaster(E, 0), Buf.GetHandle(), true);
			InstancingPixelTest(E, AddInstancingRaster(E, 1), Buf.GetHandle(), true);
			ASSERT_TRUE(E.Commit() && G.Compile());
			EXPECT_TRUE(G.GetCompileResult().mInstancedDraws.empty());
		}

		// Native draw-range merge contract.
		for (bool bIndexed : {false, true})
		{
			auto Work = MakeInstancingWork(bIndexed, 10, 2);
			EXPECT_TRUE(TryMergeArdaGraphicsInstances(Work, MakeInstancingWork(bIndexed, 12, 4)));
			EXPECT_EQ(Work.mDraw.mStartInstance, 10u);
			EXPECT_EQ(Work.mDraw.mInstanceCount, 6u);
		}
		for (uint32_t BadStart : {0u, 2u, UINT32_MAX})
		{
			auto Work = MakeInstancingWork();
			EXPECT_FALSE(TryMergeArdaGraphicsInstances(Work, MakeInstancingWork(false, BadStart)));
		}
		const auto ExpectReject = [](const FArdaGraphicsWork& Next)
		{
			auto Work = MakeInstancingWork();
			EXPECT_FALSE(TryMergeArdaGraphicsInstances(Work, Next));
		};
		{
			auto N = MakeInstancingWork(false, 1);
			N.mbIndexed = true;
			ExpectReject(N);
		}
		{
			auto N = MakeInstancingWork(false, 1);
			N.mDraw.mVertexCount = 6;
			ExpectReject(N);
		}
		{
			auto N = MakeInstancingWork(false, 1);
			N.mDraw.mStartIndex = 3;
			ExpectReject(N);
		}
		{
			auto N = MakeInstancingWork(false, 1);
			N.mDraw.mStartVertex = 3;
			ExpectReject(N);
		}
		{
			auto N = MakeInstancingWork(false, 1);
			N.mState.mVertexBuffers.front().mOffset = 16;
			ExpectReject(N);
		}
		{
			auto N = MakeInstancingWork(false, 1);
			N.mState.mVertexBuffers.front().mSlot = 1;
			ExpectReject(N);
		}
		{
			auto N = MakeInstancingWork(false, 1);
			N.mState.mIndexOffset = 4;
			ExpectReject(N);
		}
		{
			auto N = MakeInstancingWork(false, 1);
			N.mState.mIndexFormat = EArdaRHIFormat::R32UInt;
			ExpectReject(N);
		}
		{
			auto N = MakeInstancingWork(false, 1);
			N.mState.mViewports.front().mMaxX = 32.f;
			ExpectReject(N);
		}
		{
			auto N = MakeInstancingWork(false, 1);
			N.mState.mScissors.front().mMaxX = 8;
			ExpectReject(N);
		}
		{
			auto N = MakeInstancingWork(false, 1);
			N.mState.mViewports.front().mMinZ = std::numeric_limits<float>::quiet_NaN();
			ExpectReject(N);
		}
		auto Overflow = MakeInstancingWork(false, 0, UINT32_MAX);
		EXPECT_FALSE(TryMergeArdaGraphicsInstances(Overflow, MakeInstancingWork(false, UINT32_MAX, 1)));
		auto NearMax = MakeInstancingWork(false, UINT32_MAX - 1, 1);
		EXPECT_FALSE(TryMergeArdaGraphicsInstances(NearMax, MakeInstancingWork(false, UINT32_MAX, 2)));
		EXPECT_TRUE(TryMergeArdaGraphicsInstances(NearMax, MakeInstancingWork(false, UINT32_MAX, 1)));
		auto Empty = MakeInstancingWork();
		EXPECT_FALSE(TryMergeArdaGraphicsInstances(Empty, MakeInstancingWork(false, 1, 0)));
		Empty.mDraw.mVertexCount = 0;
		auto EmptyNext = MakeInstancingWork(false, 1);
		EmptyNext.mDraw.mVertexCount = 0;
		EXPECT_FALSE(TryMergeArdaGraphicsInstances(Empty, EmptyNext));
	}

	// ================================
	// Pipeline inference, caching, resource aliasing & depth/stencil planes
	// ================================

	TEST(ArdaInductorPipeline, InfersAllFamiliesLayoutsGroupsCanonicalKeysAndRejectsInvalidInputs)
	{
		// Intermediate nodes & stable key independent of node IDs/slot names.
		{
			eastl::vector<FArdaInductorPipelineNode> Nodes{{1, {}, {MakePipeStage(EArdaRHIShaderStage::Vertex, 100)}},
			    {2, {1}, {}},
			    {3, {2}, {MakePipeStage(EArdaRHIShaderStage::Pixel, 200)}},
			    {4, {3}, {}}};
			const auto First = InferArdaInductorPipeline(Nodes, MakePipeRequest(4));
			ASSERT_TRUE(First);
			EXPECT_EQ(First.mValue.mContributingNodeIds, (eastl::vector<uint64_t>{1, 3}));
			eastl::vector<FArdaInductorPipelineNode> Renum{{40, {30}, {}},
			    {30, {20}, {MakePipeStage(EArdaRHIShaderStage::Pixel, 200)}},
			    {20, {10}, {}},
			    {10, {}, {MakePipeStage(EArdaRHIShaderStage::Vertex, 100)}}};
			auto Req = MakePipeRequest(40);
			Req.mSlot = "other";
			EXPECT_EQ(InferArdaInductorPipeline(Renum, Req).mValue.mStableKey, First.mValue.mStableKey);
			Renum[1].mContributions[0] = MakePipeStage(EArdaRHIShaderStage::Pixel, 201);
			EXPECT_NE(InferArdaInductorPipeline(Renum, Req).mValue.mStableKey, First.mValue.mStableKey);
		}

		// Sequential compute consumers own independent pipelines; topology errors propagate.
		{
			eastl::vector<FArdaInductorPipelineNode> Nodes{
			    {1, {}, {MakePipeStage(EArdaRHIShaderStage::Compute, 100)}, {EArdaPipelineStateKind::Compute}},
			    {2, {1}, {}},
			    {3, {2}, {MakePipeStage(EArdaRHIShaderStage::Compute, 200)}, {EArdaPipelineStateKind::Compute}}};
			const auto First = InferArdaInductorPipeline(Nodes, MakePipeRequest(1, EArdaPipelineStateKind::Compute));
			const auto Second = InferArdaInductorPipeline(Nodes, MakePipeRequest(3, EArdaPipelineStateKind::Compute));
			ASSERT_TRUE(First && Second);
			EXPECT_EQ(Second.mValue.mContributingNodeIds, (eastl::vector<uint64_t>{3}));
			Nodes[0].mContributions[0] = MakePipeStage(EArdaRHIShaderStage::Compute, 0);
			EXPECT_TRUE(InferArdaInductorPipeline(Nodes, MakePipeRequest(3, EArdaPipelineStateKind::Compute)));
			EXPECT_FALSE(InferArdaInductorPipeline(Nodes, MakePipeRequest(1, EArdaPipelineStateKind::Compute)));
			Nodes[0].mDependencies = {99};
			EXPECT_FALSE(InferArdaInductorPipeline(Nodes, MakePipeRequest(3, EArdaPipelineStateKind::Compute)));
			Nodes[0].mDependencies = {3};
			EXPECT_FALSE(InferArdaInductorPipeline(Nodes, MakePipeRequest(3, EArdaPipelineStateKind::Compute)));
		}

		// Shared providers across families, explicit groups, and layout/config merging.
		{
			eastl::vector<FArdaInductorPipelineNode> Nodes{{1, {}, {MakePipeStage(EArdaRHIShaderStage::Vertex, 100)}},
			    {2, {1}, {MakePipeStage(EArdaRHIShaderStage::Pixel, 200)}, {EArdaPipelineStateKind::Graphics}},
			    {3, {2, 1}, {MakePipeStage(EArdaRHIShaderStage::Compute, 300)}, {EArdaPipelineStateKind::Compute}},
			    {4, {3}, {MakePipeStage(EArdaRHIShaderStage::Pixel, 400)}, {EArdaPipelineStateKind::Graphics}}};
			EXPECT_EQ(InferArdaInductorPipeline(Nodes, MakePipeRequest(4)).mValue.mContributingNodeIds,
			    (eastl::vector<uint64_t>{1, 4}));
			Nodes[2].mDependencies = {2};
			EXPECT_FALSE(InferArdaInductorPipeline(Nodes, MakePipeRequest(4)));

			eastl::vector<FArdaInductorPipelineNode> Branch{
			    {1, {}, {MakePipeStage(EArdaRHIShaderStage::Vertex, 100, "left")}},
			    {2, {}, {MakePipeStage(EArdaRHIShaderStage::Vertex, 200, "right")}},
			    {3, {1, 2}, {MakePipeStage(EArdaRHIShaderStage::Pixel, 300)}}};
			EXPECT_FALSE(InferArdaInductorPipeline(Branch, MakePipeRequest(3)));
			auto Left = MakePipeRequest(3);
			Left.mGroup = "left";
			EXPECT_EQ(InferArdaInductorPipeline(Branch, Left).mValue.mContributingNodeIds,
			    (eastl::vector<uint64_t>{1, 3}));
		}

		// Layout combination, disjoint register space sharing, and conflicting settings rejection.
		{
			auto V = MakePipeStage(EArdaRHIShaderStage::Vertex,
			    1,
			    "",
			    &FArdaPipelineTextureSpaceOneParams::GetStaticMetadata());
			auto P = MakePipeStage(EArdaRHIShaderStage::Pixel,
			    2,
			    "",
			    &FArdaPipelinePixelConstantParams::GetStaticMetadata());
			V.mBindingLayouts = {MakePipeLayout(1, EArdaRHIBindingType::TextureSRV, EArdaRHIShaderStage::Vertex)};
			P.mBindingLayouts = {MakePipeLayout(0, EArdaRHIBindingType::ConstantBuffer, EArdaRHIShaderStage::Pixel)};
			eastl::vector<FArdaInductorPipelineNode> Nodes{{1, {}, {V}}, {2, {1}, {P}}};
			const auto First = InferArdaInductorPipeline(Nodes, MakePipeRequest(2));
			ASSERT_TRUE(First);
			ASSERT_EQ(First.mValue.mConfiguration.mGraphics.mDesc.mBindingLayouts.size(), 2u);
			EXPECT_EQ(First.mValue.mConfiguration.mGraphics.mDesc.mBindingLayouts[0]->GetDesc().mRegisterSpace, 0u);
			Nodes[1].mContributions[0].mBindingLayouts = {
			    MakePipeLayout(1, EArdaRHIBindingType::ConstantBuffer, EArdaRHIShaderStage::Pixel)};
			EXPECT_FALSE(InferArdaInductorPipeline(Nodes, MakePipeRequest(2)));
			Nodes[1].mContributions[0].mBindingLayouts.clear();
			auto A = eastl::make_shared<FArdaInductorPipelineConfiguration>(),
			     B = eastl::make_shared<FArdaInductorPipelineConfiguration>();
			B->mGraphics.mDesc.mRasterState.mCullMode = EArdaRHICullMode::Front;
			Nodes[0].mContributions[0].mConfiguration = A;
			Nodes[1].mContributions[0].mConfiguration = B;
			EXPECT_FALSE(InferArdaInductorPipeline(Nodes, MakePipeRequest(2)));

			auto V0 = MakePipeStage(EArdaRHIShaderStage::Vertex,
			    301,
			    "",
			    &FArdaPipelineVertexConstantParams::GetStaticMetadata());
			auto P0 = MakePipeStage(EArdaRHIShaderStage::Pixel,
			    302,
			    "",
			    &FArdaPipelinePixelTextureParams::GetStaticMetadata());
			V0.mBindingLayouts = {MakePipeLayout(0, EArdaRHIBindingType::ConstantBuffer, EArdaRHIShaderStage::Vertex)};
			P0.mBindingLayouts = {MakePipeLayout(0, EArdaRHIBindingType::TextureSRV, EArdaRHIShaderStage::Pixel)};
			eastl::vector<FArdaInductorPipelineNode> Shared{{1, {}, {V0, P0}}};
			const auto SharedRes = InferArdaInductorPipeline(Shared, MakePipeRequest(1));
			ASSERT_TRUE(SharedRes);
			Shared[0].mContributions = {P0, V0, P0};
			EXPECT_EQ(InferArdaInductorPipeline(Shared, MakePipeRequest(1)).mValue.mStableKey,
			    SharedRes.mValue.mStableKey);
			V0.mBindingLayouts = {MakePipeLayout(0, EArdaRHIBindingType::ConstantBuffer, EArdaRHIShaderStage::All)};
			Shared[0].mContributions = {V0, P0};
			EXPECT_FALSE(InferArdaInductorPipeline(Shared, MakePipeRequest(1)));
		}

		// Meshlet, tessellation pairs, ray tracing canonical order, work graphs, cache resolution & invalid stages.
		{
			eastl::vector<FArdaInductorPipelineNode> Mesh{{1,
			    {},
			    {MakePipeStage(EArdaRHIShaderStage::Amplification, 1),
			        MakePipeStage(EArdaRHIShaderStage::Mesh, 2),
			        MakePipeStage(EArdaRHIShaderStage::Pixel, 3)}}};
			EXPECT_TRUE(InferArdaInductorPipeline(Mesh, MakePipeRequest(1, EArdaPipelineStateKind::Meshlet)));

			eastl::vector<FArdaInductorPipelineNode> Tess{
			    {1, {}, {MakePipeStage(EArdaRHIShaderStage::Vertex, 1), MakePipeStage(EArdaRHIShaderStage::Hull, 2)}}};
			EXPECT_FALSE(InferArdaInductorPipeline(Tess, MakePipeRequest(1)));
			Tess[0].mContributions.push_back(MakePipeStage(EArdaRHIShaderStage::Domain, 3));
			EXPECT_FALSE(InferArdaInductorPipeline(Tess, MakePipeRequest(1)));
			auto TessCfg = eastl::make_shared<FArdaInductorPipelineConfiguration>();
			TessCfg->mGraphics.mDesc.mTopology = EArdaRHIPrimitiveTopology::PatchList;
			TessCfg->mGraphics.mDesc.mPatchControlPoints = 3;
			auto TessReq = MakePipeRequest(1);
			TessReq.mConfiguration = TessCfg;
			EXPECT_TRUE(InferArdaInductorPipeline(Tess, TessReq));

			auto RG = MakePipeStage(EArdaRHIShaderStage::RayGeneration, 100);
			RG.mExportName = "raygen";
			auto Ms = MakePipeStage(EArdaRHIShaderStage::Miss, 200);
			Ms.mExportName = "miss";
			auto CH = MakePipeStage(EArdaRHIShaderStage::ClosestHit, 300);
			CH.mHitGroupName = "surface";
			auto AH = MakePipeStage(EArdaRHIShaderStage::AnyHit, 400);
			AH.mHitGroupName = "surface";
			eastl::vector<FArdaInductorPipelineNode> RayNodes{{1, {}, {RG, CH}}, {2, {1}, {Ms, AH}}};
			const auto Ray1 =
			    InferArdaInductorPipeline(RayNodes, MakePipeRequest(2, EArdaPipelineStateKind::RayTracing));
			ASSERT_TRUE(Ray1);
			EXPECT_EQ(Ray1.mValue.mConfiguration.mRayTracing.mDesc.mShaders[0].mExportName, "miss");
			RayNodes[0].mContributions = {AH, Ms};
			RayNodes[1].mContributions = {CH, RG};
			EXPECT_EQ(InferArdaInductorPipeline(RayNodes, MakePipeRequest(2, EArdaPipelineStateKind::RayTracing))
			              .mValue.mStableKey,
			    Ray1.mValue.mStableKey);
			RayNodes[1].mContributions[0].mHitGroupName.clear();
			EXPECT_FALSE(InferArdaInductorPipeline(RayNodes, MakePipeRequest(2, EArdaPipelineStateKind::RayTracing)));

			eastl::vector<FArdaInductorPipelineNode> Work{{1,
			    {},
			    {MakePipeStage(EArdaRHIShaderStage::WorkGraph, 2), MakePipeStage(EArdaRHIShaderStage::WorkGraph, 1)}}};
			auto WReq = MakePipeRequest(1, EArdaPipelineStateKind::WorkGraph);
			EXPECT_FALSE(InferArdaInductorPipeline(Work, WReq));
			auto WCfg = eastl::make_shared<FArdaInductorPipelineConfiguration>();
			WCfg->mKind = EArdaPipelineStateKind::WorkGraph;
			WCfg->mWorkGraph.mDesc.mProgramName = "program";
			WCfg->mWorkGraph.mDesc.mEntryPoint = "entry";
			WReq.mConfiguration = WCfg;
			const auto W1 = InferArdaInductorPipeline(Work, WReq);
			ASSERT_TRUE(W1);
			WCfg->mWorkGraph.mDesc.mMaxInputRecords = 2;
			EXPECT_NE(InferArdaInductorPipeline(Work, WReq).mValue.mStableKey, W1.mValue.mStableKey);

			// Cache resolution checks device & pattern hash integrity; empty hit groups / null work shaders fail.
			eastl::vector<FArdaInductorPipelineNode> Comp{{1, {}, {MakePipeStage(EArdaRHIShaderStage::Compute, 1)}}};
			auto Pat = InferArdaInductorPipeline(Comp, MakePipeRequest(1, EArdaPipelineStateKind::Compute));
			ASSERT_TRUE(Pat);
			FArdaPipelineStateCache Cache({});
			EXPECT_EQ(ResolveArdaInductorPipeline(Cache, Pat.mValue).mStatus.mCode, EArdaRHIResult::InvalidState);
			Pat.mValue.mConfiguration.mCompute.mDesc.mComputeShader =
			    MakePipeStage(EArdaRHIShaderStage::Compute, 2).mShader;
			EXPECT_EQ(ResolveArdaInductorPipeline(Cache, Pat.mValue).mStatus.mCode, EArdaRHIResult::InvalidArgument);

			eastl::vector<FArdaInductorPipelineNode> EmptyNode{{1, {}, {}}};
			auto RayCfg = eastl::make_shared<FArdaInductorPipelineConfiguration>();
			RayCfg->mKind = EArdaPipelineStateKind::RayTracing;
			RayCfg->mRayTracing.mDesc.mShaders.push_back(
			    {"raygen", MakePipeStage(EArdaRHIShaderStage::RayGeneration, 1).mShader, {}});
			FArdaRHIRayTracingHitGroupDesc EmptyHg;
			EmptyHg.mExportName = "empty";
			RayCfg->mRayTracing.mDesc.mHitGroups.push_back(EmptyHg);
			auto RReq = MakePipeRequest(1, EArdaPipelineStateKind::RayTracing);
			RReq.mConfiguration = RayCfg;
			EXPECT_FALSE(InferArdaInductorPipeline(EmptyNode, RReq));
			RayCfg->mRayTracing.mDesc.mHitGroups.clear();
			EXPECT_TRUE(InferArdaInductorPipeline(EmptyNode, RReq));
		}
	}

	TEST(ArdaInductorCommandProgram, AliasedResourcePreprocessingAndDepthStencilPlaneStates)
	{
		// Preprocessing an aliased output edits its resolved underlying storage.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc D;
			D.mByteSize = 16;
			const auto Source =
			    UploadBuffer(Edit, {AllocateBuffer(Edit, D), eastl::vector<uint8_t>(16, 7)}).GetBuffer();
			const auto Output = FArdaResourceAliasNode::Invoke(Edit, {Source}).GetBuffer();
			ASSERT_NE(Source.GetHandle().mIndex, Output.GetHandle().mIndex);
			FArdaInductorOptions O;
			O.mRules.mPreprocessRules.push_back(MakeArdaGraphRule<FArdaPersistAliasedResourceRule>(Output));
			ASSERT_TRUE(Edit.SetOptions(O));
			Edit.Keep(Output);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.FindResource(Source), Graph.FindResource(Output));
			EXPECT_TRUE(Graph.FindResource(Source)->mbPersistent);
		}

		// Depth & stencil planes retain independent states at identical mip & array slice.
		FArdaRHITextureDesc TexDesc;
		TexDesc.mWidth = TexDesc.mHeight = 32;
		TexDesc.mMipLevels = 3;
		TexDesc.mArraySize = 2;
		TexDesc.mDimension = EArdaRHITextureDimension::Texture2DArray;
		TexDesc.mFormat = EArdaRHIFormat::D24S8;
		TexDesc.mUsage = EArdaRHITextureUsage::DepthStencil | EArdaRHITextureUsage::ShaderResource;
		auto* FakeTex = new FArdaFakeTexture(TexDesc);
		FArdaRHITextureRef Native(FakeTex);
		{
			FArdaInductorCommandProgram Program({});
			auto* Texture = Program.BindTexture(Native, EArdaRHIResourceState::Common, "planes");
			const FArdaRHITextureSubresourceRange Depth{1, 1, 1, 1, 0, 1};
			const FArdaRHITextureSubresourceRange Stencil{1, 1, 1, 1, 1, 1};
			FArdaInductorCommandAccesses A1, A2;
			A1.mTextures = {{Texture->GetHandle(), Depth, EArdaRHIResourceState::CopyDest, true},
			    {Texture->GetHandle(), Stencil, EArdaRHIResourceState::CopySource, false}};
			A2.mTextures = {{Texture->GetHandle(), Depth, EArdaRHIResourceState::CopySource, false},
			    {Texture->GetHandle(), Stencil, EArdaRHIResourceState::CopyDest, true}};
			const auto First = Program.AppendCommand("first", EArdaRHIQueueType::Graphics, eastl::move(A1), {});
			const auto Second = Program.AppendCommand("second", EArdaRHIQueueType::Copy, eastl::move(A2), {});
			Program.AddDependency(First, Second);
			const auto& Plan = Program.Finalize();
			const auto& T1 = Program.GetCommand(First).GetState().mTextureTransitions;
			const auto& T2 = Program.GetCommand(Second).GetState().mTextureTransitions;
			const auto& Exit = Program.GetCommand(Plan.mEpilogue).GetState().mTextureTransitions;
			ASSERT_EQ(T1.size(), 2u);
			ASSERT_EQ(T2.size(), 2u);
			ASSERT_EQ(Exit.size(), 2u);
			EXPECT_EQ(T2[0].mStateBefore, EArdaRHIResourceState::CopyDest);
			EXPECT_EQ(T2[0].mStateAfter, EArdaRHIResourceState::CopySource);
			EXPECT_EQ(T2[1].mStateBefore, EArdaRHIResourceState::CopySource);
			EXPECT_EQ(T2[1].mStateAfter, EArdaRHIResourceState::CopyDest);
			EXPECT_EQ(Exit[0].mStateAfter, EArdaRHIResourceState::Common);
			EXPECT_EQ(Exit[1].mStateAfter, EArdaRHIResourceState::Common);
			EXPECT_EQ(&Program.Finalize(), &Plan);
		}
		EXPECT_EQ(FakeTex->GetRefCount(), 1u);
	}
}

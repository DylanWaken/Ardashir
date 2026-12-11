#include "ArdaGraphTestHelpers.h"
#include "Graph/DefaultNodes/ArdaGraphicsOperations.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Inductor/Compiler/ArdaInductor.h"
#include "Inductor/Preprocess/ArdaGraphPreprocessRule.h"
#include "Inductor/Preprocess/ArdaInductorSubgraphRules.h"
#include "Inductor/Preprocess/ArdaPreprocessGraph.h"
#include "Inductor/Preprocess/ArdaPreprocessor.h"
#include "Inductor/Runtime/ArdaGraphExecutor.h"

#include <EASTL/algorithm.h>
#include <gtest/gtest.h>
#include <stdexcept>

namespace arda::preprocess_subgraph_usage_tests
{
	using namespace arda;
	using namespace arda::graph_test_helpers;

	namespace
	{
		// ================================
		// Preprocessor test rules
		// ================================

		class FArdaCapturedSourceCompileTestRule final
		    : public TArdaGraphCompileRule<FArdaCapturedSourceCompileTestRule>
		{
		public:
			FArdaCapturedSourceCompileTestRule(FArdaDependencyGraph*& Source, eastl::vector<FArdaRHIStatus>& Results)
			    : mSource(Source),
			      mResults(Results)
			{
			}

			static const char* GetRuleName() noexcept
			{
				return "CapturedSourceCompileTest";
			}

			FArdaRHIStatus Compile(const FArdaInductorGraph&, FArdaInductorCompileResult&) const
			{
				FArdaGraphEdit Edit(*mSource);
				mResults.push_back(Edit.GetStatus());
				if (Edit.IsOpen())
				{
					(void)Edit.Cancel();
				}
				mResults.push_back(mSource->Preprocess().mStatus);
				mResults.push_back(FArdaInductor::Compile(*mSource).mStatus);
				return {};
			}

		private:
			FArdaDependencyGraph*& mSource;
			eastl::vector<FArdaRHIStatus>& mResults;
		};

		class FArdaInsertPreprocessTestRule final : public TArdaGraphPreprocessRule<FArdaInsertPreprocessTestRule>
		{
		public:
			explicit FArdaInsertPreprocessTestRule(FArdaGraphNodeHandle Removed = {}, bool bFail = false)
			    : mRemoved(Removed),
			      mbFail(bFail)
			{
			}

			static const char* GetRuleName() noexcept
			{
				return "InsertPreprocessTest";
			}

			FArdaRHIStatus Preprocess(FArdaPreprocessGraph& Graph) const
			{
				if (mRemoved)
				{
					if (auto Status = Graph.RemoveNode(mRemoved); !Status)
					{
						return Status;
					}
				}
				if (auto Status = Graph.Edit(
				        [](FArdaGraphEdit& Edit)
				        {
					        Edit.Keep(UploadBuffer(Edit, {{}, eastl::vector<uint8_t>(16, 7)}, "Inserted").GetBuffer());
					        return Edit.GetStatus();
				        });
				    !Status)
				{
					return Status;
				}
				if (mbFail)
				{
					throw std::runtime_error("preprocessing test failure");
				}
				return {};
			}

		private:
			FArdaGraphNodeHandle mRemoved;
			bool mbFail;
		};

		// ================================
		// Subgraph fixture nodes & rules
		// ================================

		uint32_t SubgraphBuildCount = 0;
		uint32_t SubgraphStageMaterializeCount = 0;
		bool bRejectNestedSubgraphLeaf = false;
		FArdaDependencyGraph* CapturedSubgraphGraph = nullptr;
		FArdaGraphBuffer UndeclaredSubgraphInput;
		FArdaGraphVertices CapturedSubgraphVertices;

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaSubgraphTestParameters)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mDepth, 0)
			ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaRecursiveSubgraphTestNode final
		    : TArdaNodeDefinition<FArdaRecursiveSubgraphTestNode, FArdaSubgraphTestParameters, EArdaNodeType::Subgraph>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.subgraph.recursive", 1};
			}

			static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters& P)
			{
				FArdaDependencyNodeRequirements R;
				if (bRejectNestedSubgraphLeaf && !P.mDepth)
				{
					R.mFeatures.Require("queue.graphics");
				}
				return R;
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& P)
			{
				FArdaRHIBufferDesc D;
				D.mByteSize = 16;
				return Context.Buffer(P.mOutput, "Destination", D);
			}

			static FArdaRHIStatus Build(FArdaSubgraphContext& Context, const FArdaParameters& P)
			{
				++SubgraphBuildCount;
				if (P.mDepth)
				{
					return Context.DeclareOutput("Destination",
					    Invoke(Context.GetEdit(), {P.mDepth - 1}, "Child").GetBuffer());
				}
				FArdaRHIBufferDesc D;
				D.mByteSize = 16;
				const auto Scratch = AllocateBuffer(Context.GetEdit(), D, "Scratch");
				return Context.DeclareOutput("Destination",
				    UploadBuffer(Context.GetEdit(), {Scratch, eastl::vector<uint8_t>(16, 42)}).GetBuffer());
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaRecursiveSubgraphTestNode, BuildRecursiveTest);
		ARDA_DEFINE_GRAPH_NODE(FArdaRecursiveSubgraphTestNode, BuildRecursiveTest);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaSubgraphInputTestParameters)
			ARDA_NODE_BUFFER(mSource, EArdaDependencyAccess::Read, EArdaRHIResourceState::CopySource)
			ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbPassthrough, false)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbRequireUav, false)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaTransformSubgraphTestNode final : TArdaNodeDefinition<FArdaTransformSubgraphTestNode,
		                                                  FArdaSubgraphInputTestParameters,
		                                                  EArdaNodeType::Subgraph>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.subgraph.transform", 1};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& P)
			{
				FArdaRHIBufferDesc D;
				D.mByteSize = 16;
				if (P.mbRequireUav)
				{
					D.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
				}
				return Context.Buffer(P.mOutput, "Destination", D);
			}

			static FArdaRHIStatus Build(FArdaSubgraphContext& Context, const FArdaParameters& P)
			{
				const auto Source = Context.RequestBufferInput("mSource");
				if (P.mbPassthrough)
				{
					return Context.DeclareOutput("Destination", Source);
				}
				const auto Dest = Context.GetBufferOutput();
				CopyBuffer(Context.GetEdit(), Source, Dest);
				return Context.DeclareOutput("Destination", Dest);
			}
		};

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaSubgraphEmptyParameters)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaCycleSubgraphTestNode final
		    : TArdaNodeDefinition<FArdaCycleSubgraphTestNode, FArdaSubgraphEmptyParameters, EArdaNodeType::Subgraph>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.subgraph.cycle", 1};
			}

			static FArdaRHIStatus Build(FArdaSubgraphContext& Context, const FArdaParameters&)
			{
				Invoke(Context.GetEdit(), {});
				return Context.GetStatus();
			}
		};

		struct FArdaSubgraphVertexTestNode final
		    : TArdaNodeDefinition<FArdaSubgraphVertexTestNode, FArdaSubgraphEmptyParameters, EArdaNodeType::Vertex>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.subgraph.vertex", 1};
			}

			static FArdaGraphBuffer FetchBuffer(FArdaGraphEdit& Edit,
			    const FArdaParameters&,
			    const FArdaStageBufferRequest&)
			{
				++SubgraphStageMaterializeCount;
				return UploadBuffer(Edit, {{}, eastl::vector<uint8_t>(16, 42)}).GetBuffer();
			}
		};

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaSubgraphRasterParameters)
			ARDA_NODE_STAGE_INPUT(FArdaGraphVertices, mVertices)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaSubgraphRasterTestNode final
		    : TArdaNodeDefinition<FArdaSubgraphRasterTestNode, FArdaSubgraphRasterParameters, EArdaNodeType::Raster>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.subgraph.raster", 1};
			}
		};

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaSubgraphBoundaryTestParameters)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mMode, 0)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaBoundarySubgraphTestNode final : TArdaNodeDefinition<FArdaBoundarySubgraphTestNode,
		                                                 FArdaSubgraphBoundaryTestParameters,
		                                                 EArdaNodeType::Subgraph>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.subgraph.boundary", 1};
			}

			static FArdaRHIStatus Build(FArdaSubgraphContext& Context, const FArdaParameters& P)
			{
				if (P.mMode == 1)
				{
					FArdaGraphEdit ParentEdit(*CapturedSubgraphGraph);
					return ParentEdit.GetStatus();
				}
				if (P.mMode == 2)
				{
					FArdaSubgraphRasterTestNode::Invoke(Context.GetEdit(), {CapturedSubgraphVertices});
				}
				else if (P.mMode == 3)
				{
					Context.GetEdit().Keep(UndeclaredSubgraphInput);
				}
				else if (P.mMode == 4)
				{
					FetchBuffer(Context.GetEdit(), CapturedSubgraphVertices);
				}
				else
				{
					UploadBuffer(Context.GetEdit(), {UndeclaredSubgraphInput, eastl::vector<uint8_t>(16, 42)});
				}
				return Context.GetStatus();
			}
		};

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaSubgraphMissingOutputParameters)
			ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaMissingOutputSubgraphTestNode final : TArdaNodeDefinition<FArdaMissingOutputSubgraphTestNode,
		                                                      FArdaSubgraphMissingOutputParameters,
		                                                      EArdaNodeType::Subgraph>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.subgraph.missing-output", 1};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& P)
			{
				FArdaRHIBufferDesc D;
				D.mByteSize = 16;
				return Context.Buffer(P.mOutput, "Destination", D);
			}

			static FArdaRHIStatus Build(FArdaSubgraphContext&, const FArdaParameters&)
			{
				return {};
			}
		};

		class FArdaObserveSubgraphExpansionRule final : public FArdaGraphPreprocessRule
		{
		public:
			FArdaObserveSubgraphExpansionRule(eastl::vector<size_t>& Counts, bool bReverseRoots = false)
			    : mCounts(Counts),
			      mbReverseRoots(bReverseRoots)
			{
			}

			const char* GetName() const noexcept override
			{
				return "ObserveSubgraphExpansion";
			}

			FArdaRHIStatus Apply(FArdaInductorGraph& Graph) const override
			{
				size_t Count = 0;
				FArdaGraphNodeHandle First, Second;
				for (auto H : Graph.GetTopology().GetNodes())
				{
					const auto& Node = Graph.GetTopology().TryGetNode(H)->mPayload;
					Count += bool(Node.mDefinition->mExpand);
					if (Node.mName == "First")
					{
						First = H;
					}
					if (Node.mName == "Second")
					{
						Second = H;
					}
				}
				mCounts.push_back(Count);
				if (mbReverseRoots)
				{
					(void)Graph.GetTopology().AddEdge(Second, First, {});
				}
				return {};
			}

		private:
			eastl::vector<size_t>& mCounts;
			bool mbReverseRoots;
		};

		// ================================
		// Resource usage deduction fixtures
		// ================================

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaUsageAccessParameters)
			ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mResource)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(EArdaDependencyAccess, mAccess, EArdaDependencyAccess::Write)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(EArdaRHIResourceState, mState, EArdaRHIResourceState::UnorderedAccess)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbAttachment, false)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaUsageAccessNode final
		    : TArdaNodeDefinition<FArdaUsageAccessNode, FArdaUsageAccessParameters, EArdaNodeType::Graphics>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.resource-usage.access", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
			{
				FArdaDependencyNodeDesc D;
				D.mbSideEffect = true;
				D.mAccesses = {{P.mResource, P.mAccess, P.mState}};
				if (P.mbAttachment)
				{
					if (P.mState == EArdaRHIResourceState::RenderTarget)
					{
						D.mColorTargets = {P.mResource};
					}
					else
					{
						D.mDepthTarget = P.mResource;
					}
				}
				return D;
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaUsageAccessNode, ResourceUsageAccess);
		ARDA_DEFINE_GRAPH_NODE(FArdaUsageAccessNode, ResourceUsageAccess);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaUsageOutputParameters)
			ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbReject, false)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaUsageOutputNode final
		    : TArdaNodeDefinition<FArdaUsageOutputNode, FArdaUsageOutputParameters, EArdaNodeType::Copy>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.resource-usage.output", 1};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& P)
			{
				FArdaRHIBufferDesc D;
				D.mByteSize = 256;
				D.mUsage = EArdaRHIBufferUsage::ShaderResource;
				return Context.Buffer(P.mOutput, "Output", D);
			}

			static FArdaRHIStatus Validate(const FArdaParameters& P)
			{
				return P.mbReject ? FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Rejected.")
				                  : FArdaRHIStatus{};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
			{
				FArdaDependencyNodeDesc D;
				D.mbSideEffect = true;
				return D;
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaUsageOutputNode, ResourceUsageOutput);
		ARDA_DEFINE_GRAPH_NODE(FArdaUsageOutputNode, ResourceUsageOutput);

		class FArdaRestoreAutomaticUsageRule final : public FArdaGraphPreprocessRule
		{
		public:
			explicit FArdaRestoreAutomaticUsageRule(FArdaDependencyResourceHandle Resource)
			    : mResource(Resource)
			{
			}

			const char* GetName() const noexcept override
			{
				return "TestRestoreAutomaticUsage";
			}

			FArdaRHIStatus Apply(FArdaInductorGraph& Graph) const override
			{
				Graph.EditResource(mResource)->mBuffer.mUsage = EArdaRHIBufferUsage::AutoDeduction;
				return {};
			}

		private:
			FArdaDependencyResourceHandle mResource;
		};

		FArdaRHIBufferDesc UsageBufDesc()
		{
			return MakeGraphBufferDesc(256, EArdaRHIBufferUsage::AutoDeduction);
		}

		FArdaRHITextureDesc UsageTexDesc(EArdaRHIFormat Fmt = EArdaRHIFormat::RGBA8UNorm)
		{
			return MakeGraphTextureDesc(4, 4, Fmt);
		}
	}

	// ================================
	// Preprocessor & standalone compiler boundary tests
	// ================================

	TEST(ArdaPreprocessor, CullingCustomRulesExceptionSafetyAndStandaloneCompileIsolation)
	{
		// Preprocess returns a normal graph with culling applied and no compile plan; further edits clear IsPreprocessed().
		{
			FArdaDependencyGraph Source;
			FArdaGraphEdit Edit(Source);
			FArdaMemoryUploadBufferParameters Params{{}, eastl::vector<uint8_t>(16, 42)};
			const auto Kept = UploadBuffer(Edit, Params, "Kept");
			const auto Dead = UploadBuffer(Edit, Params, "Dead");
			Edit.Keep(Kept.GetBuffer());
			ASSERT_TRUE(Edit.Commit());
			const auto Res = Source.Preprocess();
			ASSERT_TRUE(Res);
			EXPECT_FALSE(Source.IsPreprocessed());
			EXPECT_FALSE(Source.GetTopology().TryGetNode(Dead.GetHandle())->mPayload.mbCulled);
			EXPECT_TRUE(Res.mValue->IsPreprocessed());
			EXPECT_TRUE(Res.mValue->GetTopology().TryGetNode(Dead.GetHandle())->mPayload.mbCulled);
			EXPECT_TRUE(Res.mValue->GetCompileResult().mExecutionOrder.empty());

			// Standalone compile does not mutate preprocessed input, and plan outlives source graph.
			const auto Before = Res.mValue->Serialize();
			ASSERT_TRUE(Before);
			auto Compiled = FArdaInductor::Compile(*Res.mValue);
			ASSERT_TRUE(Compiled);
			EXPECT_EQ(Compiled.mValue.mExecutionOrder, (eastl::vector<FArdaGraphNodeHandle>{Kept.GetHandle()}));
			EXPECT_EQ(Compiled.mValue.mCulledNodes, (eastl::vector<FArdaGraphNodeHandle>{Dead.GetHandle()}));
			EXPECT_EQ(Res.mValue->Serialize().mValue, Before.mValue);
			FArdaGraphEdit Ext(*Res.mValue);
			ASSERT_TRUE(UploadBuffer(Ext, Params, "Later") && Ext.Commit());
			EXPECT_FALSE(Res.mValue->IsPreprocessed());

			const auto Duplicate = Compiled.mValue;
			FArdaGraphExecutor Exec(eastl::move(Compiled.mValue));
			ASSERT_TRUE(Exec.GetStatus());
			FArdaGraphExecutor Second(Duplicate);
			EXPECT_EQ(Second.GetStatus().mCode, EArdaRHIResult::InvalidState);
			EXPECT_NE(Exec.Execute().mStatus.mMessage.find("device"), eastl::string::npos);
		}

		// Custom preprocess rules insert/remove nodes on the copy, and exceptions roll back safely.
		{
			FArdaDependencyGraph Source;
			FArdaGraphEdit Edit(Source);
			const auto Removed = UploadBuffer(Edit, {{}, eastl::vector<uint8_t>(16, 42)}, "Removed");
			FArdaInductorOptions Opts;
			Opts.mRules.mPreprocessRules.insert(Opts.mRules.mPreprocessRules.begin(),
			    MakeArdaGraphRule<FArdaInsertPreprocessTestRule>(Removed.GetHandle()));
			ASSERT_TRUE(Edit.SetOptions(Opts) && Edit.Commit());
			const auto Res = FArdaPreprocessor::Preprocess(Source);
			ASSERT_TRUE(Res);
			EXPECT_TRUE(Source.GetTopology().ContainsNode(Removed.GetHandle()));
			EXPECT_FALSE(Res.mValue->GetTopology().ContainsNode(Removed.GetHandle()));
			EXPECT_TRUE(Res.mValue->FindNode("Inserted"));
		}
		{
			FArdaDependencyGraph Source;
			FArdaGraphEdit Edit(Source);
			FArdaInductorOptions Opts;
			Opts.mRules.mPreprocessRules.insert(Opts.mRules.mPreprocessRules.begin(),
			    MakeArdaGraphRule<FArdaInsertPreprocessTestRule>(FArdaGraphNodeHandle{}, true));
			ASSERT_TRUE(Edit.SetOptions(Opts) && Edit.Commit());
			const auto Res = Source.Preprocess();
			EXPECT_FALSE(Res);
			EXPECT_NE(Res.mStatus.mMessage.find("InsertPreprocessTest: preprocessing test failure"),
			    eastl::string::npos);
			FArdaGraphEdit Retry(Source);
			EXPECT_TRUE(Retry.IsOpen() && Retry.Cancel());
		}

		// Standalone compiler guards against re-entrant edit, preprocess, or compile of its source graph.
		{
			FArdaDependencyGraph* Captured = nullptr;
			eastl::vector<FArdaRHIStatus> Attempts;
			FArdaDependencyGraph Source;
			FArdaGraphEdit Edit(Source);
			Edit.Keep(UploadBuffer(Edit, {{}, eastl::vector<uint8_t>(16, 42)}).GetBuffer());
			FArdaInductorOptions Opts;
			Opts.mRules.mCompileRules.insert(Opts.mRules.mCompileRules.begin(),
			    MakeArdaGraphRule<FArdaCapturedSourceCompileTestRule>(Captured, Attempts));
			ASSERT_TRUE(Edit.SetOptions(Opts) && Edit.Commit());
			const auto Pre = Source.Preprocess();
			ASSERT_TRUE(Pre);
			Captured = Pre.mValue.get();
			ASSERT_TRUE(FArdaInductor::Compile(*Captured));
			ASSERT_EQ(Attempts.size(), 3u);
			for (const auto& A : Attempts)
			{
				EXPECT_FALSE(A);
			}
			FArdaGraphEdit Retry(*Captured);
			EXPECT_TRUE(Retry.IsOpen() && Retry.Cancel());
		}
	}

	// ================================
	// Subgraph expansion, passthrough, caching & boundary isolation
	// ================================

	TEST(ArdaSubgraph, ExpansionRuleOrderingPassthroughUsageAndRevisionCaching)
	{
		const auto Def = FArdaNodeRegistry::Get().Find(FArdaRecursiveSubgraphTestNode::GetMetadata().mName);
		ASSERT_TRUE(Def && bool(Def->mExpand) && !bool(Def->mRecord));

		// Rule positioning, custom parent edge preservation, and scoped node naming.
		{
			SubgraphBuildCount = 0;
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			Edit.Keep(BuildRecursiveTest(Edit, {1}, "First").GetBuffer());
			Edit.Keep(BuildRecursiveTest(Edit, {0}, "Second").GetBuffer());
			eastl::vector<size_t> Counts;
			FArdaInductorOptions Opts;
			Opts.mRules.mPreprocessRules.insert(Opts.mRules.mPreprocessRules.begin(),
			    MakeArdaGraphRule<FArdaObserveSubgraphExpansionRule>(Counts, true));
			Opts.mRules.mPreprocessRules.insert(Opts.mRules.mPreprocessRules.begin() + 2,
			    MakeArdaGraphRule<FArdaObserveSubgraphExpansionRule>(Counts));
			Opts.mRules.mPreprocessRules.insert(Opts.mRules.mPreprocessRules.begin() + 3,
			    MakeArdaGraphRule<FArdaExpandSubgraphsRule>());
			ASSERT_TRUE(Edit.SetOptions(Opts) && Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Counts, (eastl::vector<size_t>{2, 0}));
			EXPECT_EQ(SubgraphBuildCount, 3u);
			const auto& Order = Graph.GetCompileResult().mExecutionOrder;
			ASSERT_EQ(Order.size(), 2u);
			EXPECT_EQ(Graph.GetTopology().TryGetNode(Order[0])->mPayload.mName.find("Second/"), 0u);
			EXPECT_EQ(Graph.GetTopology().TryGetNode(Order[1])->mPayload.mName.find("First/"), 0u);
		}

		// Standalone preprocessing expands a copy idempotently; compilation unifies nested outputs.
		{
			SubgraphBuildCount = 0;
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			Edit.Keep(BuildRecursiveTest(Edit, {2}).GetBuffer());
			ASSERT_TRUE(Edit.Commit());
			EXPECT_EQ(SubgraphBuildCount, 0u);
			const auto Pre = Graph.Preprocess();
			ASSERT_TRUE(Pre);
			EXPECT_EQ(SubgraphBuildCount, 3u);
			EXPECT_TRUE(Pre.mValue->IsPreprocessed());
			EXPECT_FALSE(Graph.IsPreprocessed());
			ASSERT_TRUE(Pre.mValue->Preprocess());
			EXPECT_EQ(SubgraphBuildCount, 3u);
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder.size(), 1u);
		}

		// Named input consumers, readable passthrough rewriting, usage transfer, and forced recompilation.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Source = BuildRecursiveTest(Edit, {1}).GetBuffer();
			const auto Pass = FArdaTransformSubgraphTestNode::Invoke(Edit, {Source, {}, true, true});
			const auto Copy = FArdaTransformSubgraphTestNode::Invoke(Edit, {Pass.GetBuffer(), {}, false, false});
			Edit.Keep(Pass.GetBuffer());
			Edit.Keep(Copy.GetBuffer());
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder.size(), 2u);
			EXPECT_TRUE(HasAnyFlags(Graph.FindResource(Source)->mBuffer.mUsage, EArdaRHIBufferUsage::UnorderedAccess));
			EXPECT_FALSE(Graph.Execute().mStatus);
			ASSERT_TRUE(Graph.Compile(true));
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder.size(), 2u);
		}

		// Cached revisions reuse expanded subgraphs, recheck removed nested admissions, and rebuild on force.
		{
			SubgraphBuildCount = 0;
			FArdaDependencyGraph Graph;
			const auto Queue = [&]
			{
				FArdaGraphEdit Edit(Graph);
				Edit.Keep(BuildRecursiveTest(Edit, {2}).GetBuffer());
				return Edit.Commit();
			};
			ASSERT_TRUE(Queue() && Graph.Compile());
			EXPECT_EQ(SubgraphBuildCount, 3u);
			ASSERT_EQ(Graph.GetCompileResult().mSubgraphAdmissions.size(), 3u);
			EXPECT_FALSE(Graph.Execute().mStatus);
			ASSERT_TRUE(Queue() && Graph.Compile());
			EXPECT_EQ(SubgraphBuildCount, 3u);
			EXPECT_EQ(Graph.GetRevisionStats().mCacheHitCount, 1u);
			EXPECT_FALSE(Graph.Execute().mStatus);
			bRejectNestedSubgraphLeaf = true;
			const auto Rejected = Graph.Compile();
			bRejectNestedSubgraphLeaf = false;
			EXPECT_EQ(Rejected.mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(Rejected.mMessage.find("Subgraph '"), eastl::string::npos);
			ASSERT_TRUE(Graph.Compile(true));
			EXPECT_EQ(SubgraphBuildCount, 6u);
		}
	}

	TEST(ArdaSubgraph, EnforcesRulePresenceIsolationBoundariesCyclesAndDeclaredOutputs)
	{
		// Omitting expansion rule fails when subgraphs exist, succeeds when none exist.
		{
			SubgraphBuildCount = 0;
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			Edit.Keep(BuildRecursiveTest(Edit, {1}).GetBuffer());
			FArdaInductorOptions Opts;
			Opts.mRules.mPreprocessRules.erase(Opts.mRules.mPreprocessRules.begin());
			ASSERT_TRUE(Edit.SetOptions(Opts) && Edit.Commit());
			EXPECT_NE(Graph.Compile().mMessage.find("require FArdaExpandSubgraphsRule"), eastl::string::npos);
			EXPECT_EQ(SubgraphBuildCount, 0u);
		}
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			Edit.Keep(UploadBuffer(Edit, {{}, eastl::vector<uint8_t>(16, 42)}).GetBuffer());
			FArdaInductorOptions Opts;
			Opts.mRules.mPreprocessRules.erase(Opts.mRules.mPreprocessRules.begin());
			ASSERT_TRUE(Edit.SetOptions(Opts) && Edit.Commit());
			EXPECT_TRUE(Graph.Compile());
		}

		// Boundary violations: undeclared resource write/keep, captured parent edit, captured outer stage use/materialize.
		for (uint32_t Mode = 0; Mode < 5; ++Mode)
		{
			SubgraphStageMaterializeCount = 0;
			FArdaDependencyGraph Graph;
			CapturedSubgraphGraph = &Graph;
			FArdaGraphEdit Edit(Graph);
			UndeclaredSubgraphInput = UploadBuffer(Edit, {{}, eastl::vector<uint8_t>(16, 42)}).GetBuffer();
			CapturedSubgraphVertices = FArdaSubgraphVertexTestNode::Invoke(Edit, {});
			ASSERT_TRUE(FArdaBoundarySubgraphTestNode::Invoke(Edit, {Mode}) && Edit.Commit());
			EXPECT_FALSE(Graph.Compile()) << Mode;
			EXPECT_EQ(SubgraphStageMaterializeCount, 0u);
			CapturedSubgraphGraph = nullptr;
			UndeclaredSubgraphInput = {};
			CapturedSubgraphVertices = {};
		}

		// Recursive cycle and missing declared output fail atomically.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(FArdaCycleSubgraphTestNode::Invoke(Edit, {}) && Edit.Commit());
			EXPECT_NE(Graph.Compile().mMessage.find("recurs"), eastl::string::npos);
			EXPECT_EQ(Graph.GetTopology().GetNodes().size(), 1u);
		}
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(FArdaMissingOutputSubgraphTestNode::Invoke(Edit, {}) && Edit.Commit());
			const auto S = Graph.Compile();
			EXPECT_NE(S.mMessage.find("declare every parent output"), eastl::string::npos);
			EXPECT_EQ(Graph.GetTopology().GetNodes().size(), 1u);
		}
	}

	// ================================
	// Resource usage auto-deduction & explicit capability checks
	// ================================

	TEST(ArdaResourceUsage, DeducesBufferTextureCapabilitiesPreservesHintsAndRejectsViolations)
	{
		EXPECT_EQ(FArdaRHIBufferDesc{}.mUsage, EArdaRHIBufferUsage::AutoDeduction);
		EXPECT_EQ(FArdaRHITextureDesc{}.mUsage, EArdaRHITextureUsage::AutoDeduction);

		// Unions writer+reader, preserves hints, incorporates initial state, deduces color/depth attachments, and resolves copy-only/unused to None.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto UavSrv = AllocateBuffer(Edit, UsageBufDesc());
			ASSERT_TRUE(ResourceUsageAccess(Edit,
			    {UavSrv, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess}));
			ASSERT_TRUE(ResourceUsageAccess(Edit,
			    {UavSrv, EArdaDependencyAccess::Read, EArdaRHIResourceState::ShaderResource}));

			auto RawDesc = UsageBufDesc();
			RawDesc.mUsage |= EArdaRHIBufferUsage::Raw;
			const auto RawBuf = AllocateBuffer(Edit, RawDesc);
			ASSERT_TRUE(ResourceUsageAccess(Edit, {RawBuf}));

			auto InitDesc = UsageBufDesc();
			InitDesc.mInitialState = EArdaRHIResourceState::VertexBuffer;
			const auto InitBuf = AllocateBuffer(Edit, InitDesc);
			ASSERT_TRUE(
			    ResourceUsageAccess(Edit, {InitBuf, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest}));

			auto SupersetDesc = UsageBufDesc();
			SupersetDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource |
			    EArdaRHIBufferUsage::Indirect;
			const auto SupersetBuf = AllocateBuffer(Edit, SupersetDesc);
			ASSERT_TRUE(ResourceUsageAccess(Edit, {SupersetBuf}));

			const auto Color = AllocateTexture(Edit, UsageTexDesc());
			ASSERT_TRUE(ResourceUsageAccess(Edit,
			    {Color, EArdaDependencyAccess::Write, EArdaRHIResourceState::RenderTarget, true}));
			ASSERT_TRUE(
			    ResourceUsageAccess(Edit, {Color, EArdaDependencyAccess::Read, EArdaRHIResourceState::ShaderResource}));

			const auto Depth = AllocateTexture(Edit, UsageTexDesc(EArdaRHIFormat::D32));
			ASSERT_TRUE(ResourceUsageAccess(Edit,
			    {Depth, EArdaDependencyAccess::Write, EArdaRHIResourceState::DepthWrite, true}));
			ASSERT_TRUE(
			    ResourceUsageAccess(Edit, {Depth, EArdaDependencyAccess::Read, EArdaRHIResourceState::ShaderResource}));

			const auto CopySrc = AllocateBuffer(Edit, UsageBufDesc());
			const auto CopyDst = AllocateBuffer(Edit, UsageBufDesc());
			const auto UnusedBuf = AllocateBuffer(Edit, UsageBufDesc());
			const auto UnusedTex = AllocateTexture(Edit, UsageTexDesc());
			ASSERT_TRUE(Upload(Edit, CopySrc, eastl::vector<uint8_t>(256, 7)));
			ASSERT_TRUE(CopyTo(Edit, CopySrc, CopyDst));
			Edit.Keep(CopyDst);
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());

			EXPECT_EQ(Graph.FindResource(UavSrv)->mBuffer.mUsage,
			    EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource);
			EXPECT_EQ(Graph.FindResource(RawBuf)->mBuffer.mUsage,
			    EArdaRHIBufferUsage::Raw | EArdaRHIBufferUsage::UnorderedAccess);
			EXPECT_EQ(Graph.FindResource(InitBuf)->mBuffer.mUsage, EArdaRHIBufferUsage::Vertex);
			EXPECT_EQ(Graph.FindResource(SupersetBuf)->mBuffer.mUsage, SupersetDesc.mUsage);
			EXPECT_EQ(Graph.FindResource(Color)->mTexture.mUsage,
			    EArdaRHITextureUsage::RenderTarget | EArdaRHITextureUsage::ShaderResource);
			EXPECT_EQ(Graph.FindResource(Depth)->mTexture.mUsage,
			    EArdaRHITextureUsage::DepthStencil | EArdaRHITextureUsage::ShaderResource);
			EXPECT_EQ(Graph.FindResource(CopyDst)->mBuffer.mUsage, EArdaRHIBufferUsage::None);
			EXPECT_EQ(Graph.FindResource(UnusedBuf)->mBuffer.mUsage, EArdaRHIBufferUsage::None);
			EXPECT_EQ(Graph.FindResource(UnusedTex)->mTexture.mUsage, EArdaRHITextureUsage::None);
		}

		// Explicit capabilities cannot be silently expanded; omitting or undoing deduction rule fails compile.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			auto D = UsageBufDesc();
			D.mUsage = EArdaRHIBufferUsage::ShaderResource;
			ASSERT_TRUE(ResourceUsageAccess(E, {AllocateBuffer(E, D)}) && E.Commit());
			EXPECT_FALSE(G.Compile());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			auto D = UsageTexDesc();
			D.mUsage = EArdaRHITextureUsage::ShaderResource;
			ASSERT_TRUE(
			    ResourceUsageAccess(E,
			        {AllocateTexture(E, D), EArdaDependencyAccess::Write, EArdaRHIResourceState::RenderTarget}) &&
			    E.Commit());
			EXPECT_FALSE(G.Compile());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			ASSERT_TRUE(AllocateBuffer(E, UsageBufDesc()));
			FArdaInductorOptions Opts;
			auto& Rules = Opts.mRules.mPreprocessRules;
			Rules.erase(eastl::remove_if(Rules.begin(),
			                Rules.end(),
			                [](const auto& R)
			                {
				                return dynamic_cast<const FArdaDeduceResourceUsageRule*>(R.get()) != nullptr;
			                }),
			    Rules.end());
			ASSERT_TRUE(E.SetOptions(Opts) && E.Commit());
			EXPECT_FALSE(G.Compile());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			const auto Buf = AllocateBuffer(E, UsageBufDesc());
			FArdaInductorOptions Opts;
			Opts.mRules.mPreprocessRules.push_back(MakeArdaGraphRule<FArdaRestoreAutomaticUsageRule>(Buf));
			ASSERT_TRUE(E.SetOptions(Opts) && E.Commit());
			EXPECT_FALSE(G.Compile());
		}

		// Repeated construction caches resolved revision; failed/canceled output declarations do not pollute auto resources.
		{
			FArdaDependencyGraph Graph;
			uint64_t FirstHash = 0;
			for (uint32_t Frame = 0; Frame < 2; ++Frame)
			{
				FArdaGraphEdit Edit(Graph);
				const auto Buf = AllocateBuffer(Edit, UsageBufDesc(), "same");
				EXPECT_EQ(Graph.FindResource(Buf)->mBuffer.mUsage, EArdaRHIBufferUsage::AutoDeduction);
				ASSERT_TRUE(ResourceUsageAccess(Edit, {Buf}) && Edit.Commit() && Graph.Compile());
				EXPECT_EQ(Graph.FindResource(Buf)->mBuffer.mUsage, EArdaRHIBufferUsage::UnorderedAccess);
				if (!Frame)
				{
					FirstHash = Graph.GetRevisionStats().mConstructionHash;
				}
				else
				{
					EXPECT_EQ(Graph.GetRevisionStats().mConstructionHash, FirstHash);
					EXPECT_EQ(Graph.GetRevisionStats().mCacheHitCount, 1u);
				}
				EXPECT_FALSE(Graph.Execute().mStatus);
			}
		}
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Decl(Graph);
			const auto Buf = AllocateBuffer(Decl, UsageBufDesc());
			ASSERT_TRUE(Decl.Commit());
			{
				FArdaGraphEdit Bad(Graph);
				EXPECT_FALSE(ResourceUsageOutput(Bad, {Buf, true}));
				ASSERT_TRUE(Bad.Cancel());
			}
			{
				FArdaGraphEdit Cancelled(Graph);
				ASSERT_TRUE(ResourceUsageOutput(Cancelled, {Buf}) && Cancelled.Cancel());
			}
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.FindResource(Buf)->mBuffer.mUsage, EArdaRHIBufferUsage::None);
			FArdaDependencyGraph ValidGraph;
			FArdaGraphEdit Valid(ValidGraph);
			const auto ValidBuf = AllocateBuffer(Valid, UsageBufDesc());
			ASSERT_TRUE(ResourceUsageOutput(Valid, {ValidBuf}));
			EXPECT_EQ(ValidGraph.FindResource(ValidBuf)->mBuffer.mUsage, EArdaRHIBufferUsage::AutoDeduction);
			ASSERT_TRUE(Valid.Commit() && ValidGraph.Compile());
			EXPECT_EQ(ValidGraph.FindResource(ValidBuf)->mBuffer.mUsage, EArdaRHIBufferUsage::ShaderResource);
		}
	}
}

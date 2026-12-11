#include "ArdaGraphTestHelpers.h"
#include "ArdaGraphTestNodeTypes.h"
#include "Graph/DefaultNodes/ArdaDependencyGraphNodes.h"
#include "Inductor/Preprocess/ArdaInductorDependencyRules.h"

#include <gtest/gtest.h>
#include <string>

namespace arda::inductor_tests
{
	using namespace arda;
	using namespace arda::graph_test_helpers;

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTestNodeParameters)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mInput)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mOutput)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCost, 1)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mValue, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbSideEffect, false)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mWorkspaceBytes, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mTransientWorkspaceBytes, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	template <EArdaDependencyNodeKind Kind>
	struct TArdaInductorTestNode
	    : TArdaNodeDefinition<TArdaInductorTestNode<Kind>, FArdaTestNodeParameters, ArdaTestNodeType(Kind)>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {Kind == EArdaDependencyNodeKind::Compute    ? "inductor.test.compute"
			        : Kind == EArdaDependencyNodeKind::Graphics ? "inductor.test.graphics"
			                                                    : "inductor.test.copy",
			    1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaTestNodeParameters& P, const FArdaEmptyDependencyNodeState&)
		{
			FArdaDependencyNodeDesc D;
			D.mEstimatedCost = P.mCost;
			D.mbSideEffect = P.mbSideEffect;
			D.mWorkspaceBytes = P.mWorkspaceBytes;
			D.mTransientWorkspaceBytes = P.mTransientWorkspaceBytes;
			if (P.mInput)
			{
				D.mAccesses.push_back({P.mInput, EArdaDependencyAccess::Read, EArdaRHIResourceState::UnorderedAccess});
			}
			if (P.mOutput)
			{
				D.mAccesses.push_back(
				    {P.mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess});
			}
			return D;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaTestNodeParameters&,
		    const FArdaEmptyDependencyNodeState&,
		    FArdaEmptyDependencyNodeState&)
		{
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(TArdaInductorTestNode<EArdaDependencyNodeKind::Compute>, InductorCompute);
	ARDA_DEFINE_GRAPH_NODE(TArdaInductorTestNode<EArdaDependencyNodeKind::Compute>, InductorCompute);
	ARDA_DECLARE_GRAPH_NODE(TArdaInductorTestNode<EArdaDependencyNodeKind::Graphics>, InductorGraphics);
	ARDA_DEFINE_GRAPH_NODE(TArdaInductorTestNode<EArdaDependencyNodeKind::Graphics>, InductorGraphics);
	ARDA_DECLARE_GRAPH_NODE(TArdaInductorTestNode<EArdaDependencyNodeKind::Copy>, InductorCopy);
	ARDA_DEFINE_GRAPH_NODE(TArdaInductorTestNode<EArdaDependencyNodeKind::Copy>, InductorCopy);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaRangeNodeParameters)
		ARDA_NODE_PARAMETER(eastl::vector<FArdaDependencyAccess>, mAccesses)
		ARDA_NODE_PARAMETER(eastl::vector<FArdaDependencyResourceHandle>, mColorTargets)
		ARDA_NODE_PARAMETER(eastl::vector<FArdaInductorPipelineRequest>, mPipelines)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbPipelineStageOnly, false)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mInjectedStage, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaRangeTestNode
	    : TArdaNodeDefinition<FArdaRangeTestNode, FArdaRangeNodeParameters, EArdaNodeType::Graphics>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"inductor.test.ranges", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaRangeNodeParameters& P)
		{
			FArdaDependencyKeyBuilder Key;
			Key.Value(P.mAccesses.size());
			for (const auto& Access : P.mAccesses)
			{
				Key.Resource(Access.mResource)
				    .Value(Access.mAccess)
				    .Value(Access.mState)
				    .BufferRange(Access.mBufferRange)
				    .TextureRange(Access.mTextureRange);
			}
			Key.Value(P.mColorTargets.size());
			for (const auto Target : P.mColorTargets)
			{
				Key.Resource(Target);
			}
			Key.Value(P.mbPipelineStageOnly).Value(P.mInjectedStage).Value(P.mPipelines.size());
			for (const auto& Request : P.mPipelines)
			{
				Key.Value(Request.mKind).Value(Request.mTerminalNodeId).String(Request.mSlot).String(Request.mGroup);
			}
			return Key.Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaRangeNodeParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mAccesses = P.mAccesses;
			Desc.mColorTargets = P.mColorTargets;
			Desc.mPipelines = P.mPipelines;
			Desc.mbPipelineStageOnly = P.mbPipelineStageOnly;
			if (P.mInjectedStage == 1)
			{
				Desc.mGraphicsStage = EArdaGraphicsStage::Vertex;
			}
			if (P.mInjectedStage == 2)
			{
				Desc.mGraphicsInput = FArdaGraphStageValue({}, EArdaGraphStageValueKind::Vertices);
			}
			if (P.mInjectedStage == 3)
			{
				Desc.mRayStage = EArdaRHIShaderStage::Miss;
			}
			if (P.mInjectedStage == 4)
			{
				Desc.mRayInputs.push_back({});
			}
			Desc.mbSideEffect = true;
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaRangeNodeParameters&,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaRangeTestNode, InductorRanges);
	ARDA_DEFINE_GRAPH_NODE(FArdaRangeTestNode, InductorRanges);

	FArdaDependencyResourceHandle Buffer(FArdaGraphEdit& Edit, const char* Name, uint64_t Bytes = 256)
	{
		return AllocTestBuffer(Edit, Name, Bytes).GetHandle();
	}

	FArdaRHITextureDesc RangeTexture()
	{
		return MakeGraphTextureDesc(16,
		    16,
		    EArdaRHIFormat::R32Float,
		    EArdaRHITextureUsage::UnorderedAccess | EArdaRHITextureUsage::ShaderResource,
		    3,
		    3,
		    EArdaRHITextureDimension::Texture2DArray);
	}

	FArdaRHIBufferRef ExternalTestBuffer(uint64_t Bytes, const void* Identity = nullptr)
	{
		return MakeFakeTestBuffer(Bytes,
		    EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess,
		    Identity);
	}

	class FArdaPrefixHazardProbeRule final : public FArdaGraphPreprocessRule
	{
	public:
		FArdaPrefixHazardProbeRule(eastl::vector<FArdaGraphNodeHandle> Readers, FArdaGraphNodeHandle Writer)
		    : mReaders(eastl::move(Readers)),
		      mWriter(Writer)
		{
		}

		const char* GetName() const noexcept override
		{
			return "InspectPrefixDependencies";
		}

		FArdaRHIStatus Apply(FArdaInductorGraph& Graph) const override
		{
			const auto& Topology = Graph.GetTopology();
			EXPECT_EQ(Topology.GetNodeCount(), mReaders.size() + 1);
			EXPECT_EQ(Topology.GetEdgeCount(), mReaders.size());
			EXPECT_EQ(Topology.GetOutgoingEdges(mWriter).size(), mReaders.size());
			for (const auto Reader : mReaders)
			{
				const auto Edge = Topology.FindEdge(mWriter, Reader);
				EXPECT_TRUE(Edge);
				if (Edge)
				{
					EXPECT_TRUE(Topology.TryGetEdge(Edge)->mPayload.mbResource);
					EXPECT_FALSE(Topology.TryGetEdge(Edge)->mPayload.mbHazard);
				}
				EXPECT_EQ(Topology.GetIncomingEdges(Reader).size(), 1u);
				EXPECT_TRUE(Topology.GetOutgoingEdges(Reader).empty());
			}
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Dependency inspection complete.");
		}

	private:
		eastl::vector<FArdaGraphNodeHandle> mReaders;
		FArdaGraphNodeHandle mWriter;
	};

	TEST(ArdaInductor, OrderingCancellationCyclesAndCulling)
	{
		// Resource dependencies ignore operation construction order.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit GEdit(G);
			auto A = Buffer(GEdit, "a"), B = Buffer(GEdit, "b"), C = Buffer(GEdit, "c");
			const auto Consumer = InductorCompute(GEdit, {B, C}, "consumer").GetHandle();
			const auto Producer = InductorCompute(GEdit, {{}, A}, "producer").GetHandle();
			const auto Middle = InductorCompute(GEdit, {A, B}, "middle").GetHandle();
			GEdit.Keep(C);
			ASSERT_TRUE(GEdit.Commit());
			ASSERT_TRUE(G.Compile());
			EXPECT_EQ(G.GetCompileResult().mExecutionOrder,
			    (eastl::vector<FArdaGraphNodeHandle>{Producer, Middle, Consumer}));
			EXPECT_TRUE(G.GetTopology().IsReachable(Producer, Consumer));
			EXPECT_EQ(G.GetCompileResult().mRevision, 1u);
			EXPECT_FALSE(AllocateBuffer(GEdit, {}));
			EXPECT_FALSE(G.Execute().mStatus);
		}

		// Edit cancellation does not revive abandoned resource or node handles.
		{
			FArdaDependencyGraph Graph;
			FArdaDependencyResourceHandle Abandoned;
			FArdaGraphNodeHandle Old;
			{
				FArdaGraphEdit Edit(Graph);
				Abandoned = Buffer(Edit, "abandoned");
				Old = InductorCompute(Edit, {{}, Abandoned}, "abandoned").GetHandle();
				ASSERT_TRUE(Edit.Cancel());
			}
			FArdaGraphEdit Edit(Graph);
			const auto Replacement = Buffer(Edit, "replacement");
			const auto Current = InductorCompute(Edit, {{}, Replacement}, "replacement").GetHandle();
			EXPECT_NE(Abandoned, Replacement);
			EXPECT_NE(Old, Current);
			EXPECT_FALSE(Graph.GetTopology().ContainsNode(Old));
			EXPECT_EQ(Graph.FindResource(Abandoned), nullptr);
			EXPECT_FALSE(InductorCompute(Edit, {Abandoned, Replacement}));
			EXPECT_FALSE(Edit.Commit());
			ASSERT_TRUE(Edit.Cancel());
		}

		// Rejects unproduced reads and cycles; accepts valid dependency graph.
		{
			FArdaDependencyGraph Graph;
			for (uint32_t Variant = 0; Variant < 3; ++Variant)
			{
				FArdaGraphEdit Edit(Graph);
				const auto A = Buffer(Edit, "a"), B = Buffer(Edit, "b");
				const auto First = InductorCompute(Edit, {{}, A});
				const auto Second = InductorCompute(Edit, {Variant == 0 ? B : A, B});
				if (Variant == 1)
				{
					ASSERT_TRUE(Edit.Order(Second, First));
				}
				Edit.Keep(B);
				ASSERT_TRUE(Edit.Commit());
				EXPECT_EQ(bool(Graph.Compile()), Variant == 2);
				EXPECT_FALSE(Graph.IsEditing());
				if (Variant != 2)
				{
					ASSERT_TRUE(Graph.DiscardPendingEdits());
				}
			}
		}

		// Fresh constructions omit branches and cull unused operations.
		{
			FArdaDependencyGraph Graph;
			for (const bool IncludeBranch : {true, false})
			{
				FArdaGraphEdit Edit(Graph);
				const auto Sync = InductorCompute(Edit, {{}, {}, 1, 0, true}, "ordered-only");
				if (IncludeBranch)
				{
					const auto A = Buffer(Edit, "a"), B = Buffer(Edit, "b"), Dead = Buffer(Edit, "dead");
					const auto Producer = InductorCompute(Edit, {{}, A}, "producer");
					InductorCompute(Edit, {A, B}, "consumer");
					InductorCompute(Edit, {{}, Dead}, "dead");
					ASSERT_TRUE(Edit.Order(Producer, Sync));
					Edit.Keep(B);
				}
				ASSERT_TRUE(Edit.Commit());
				ASSERT_TRUE(Graph.Compile());
				EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder.size(), IncludeBranch ? 3u : 1u);
				EXPECT_EQ(Graph.GetCompileResult().mCulledNodes.size(), IncludeBranch ? 1u : 0u);
				for (const auto Handle : Graph.GetTopology().GetNodes())
				{
					const auto& Node = Graph.GetTopology().TryGetNode(Handle)->mPayload;
					EXPECT_EQ(Node.mbCulled, Node.mName == "dead");
				}
				EXPECT_FALSE(Graph.Execute().mStatus);
			}
		}
	}

	TEST(ArdaInductor, SearchModesBoundedLimitAndDeepChains)
	{
		// Exhaustive search evaluates all 4! orders ignoring state limit.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mSearchMode = EArdaInductorSearchMode::Exhaustive;
			Options.mMaxSearchStates = 1;
			ASSERT_TRUE(Edit.SetOptions(Options));
			InductorCompute(Edit, {{}, {}, 1, 0, true}, "a-compute");
			InductorGraphics(Edit, {{}, {}, 3, 0, true}, "b-graphics");
			InductorCompute(Edit, {{}, {}, 1, 0, true}, "c-compute");
			InductorGraphics(Edit, {{}, {}, 3, 0, true}, "d-graphics");
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			const auto& Result = Graph.GetCompileResult();
			EXPECT_TRUE(Result.mbSearchComplete);
			EXPECT_FALSE(Result.mbSearchExhausted);
			EXPECT_EQ(Result.mSchedulesExamined, 26u);
			EXPECT_EQ(Result.mSearchStatesExamined, 65u);
			EXPECT_EQ(Result.mExecutionOrder.size(), 4u);
		}

		// Bounded search retains a feasible plan when hitting state limit.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mMaxSearchStates = 1;
			ASSERT_TRUE(Edit.SetOptions(Options));
			InductorCompute(Edit, {{}, {}, 1, 0, true}, "a");
			InductorCompute(Edit, {{}, {}, 1, 0, true}, "b");
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder.size(), 2u);
			EXPECT_TRUE(Graph.GetCompileResult().mbSearchExhausted);
			EXPECT_FALSE(Graph.GetCompileResult().mbSearchComplete);
			EXPECT_EQ(Graph.GetCompileResult().mSearchStatesExamined, 1u);
		}

		// Exhaustive search handles 300-node chains iteratively without recursion overflow.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mSearchMode = EArdaInductorSearchMode::Exhaustive;
			ASSERT_TRUE(Edit.SetOptions(Options));
			FArdaGraphOperation Previous;
			for (uint32_t Index = 0; Index < 300; ++Index)
			{
				eastl::string Name = "node-";
				Name += std::to_string(Index).c_str();
				const auto Current = InductorCompute(Edit, {{}, {}, 1, 0, true}, Name.c_str());
				if (Previous)
				{
					ASSERT_TRUE(Edit.Order(Previous, Current));
				}
				Previous = Current;
			}
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_TRUE(Graph.GetCompileResult().mbSearchComplete);
			EXPECT_EQ(Graph.GetCompileResult().mSearchStatesExamined, 301u);
			EXPECT_EQ(Graph.GetCompileResult().mSchedulesExamined, 3u);
		}
	}

	TEST(ArdaInductor, ObjectivesAliasingAndWorkspaces)
	{
		// Temporary workspaces are aliased and budgeted across frame slots.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mObjective = EArdaInductorObjective::Memory;
			Options.mFramesInFlight = 3;
			ASSERT_TRUE(Edit.SetOptions(Options));
			const auto First = InductorCompute(Edit, {{}, {}, 1, 0, true, 128, 4096}, "first").GetHandle();
			const auto Second = InductorCompute(Edit, {{}, {}, 1, 0, true, 0, 4096}, "second").GetHandle();
			InductorCompute(Edit, {{}, {}, 1, 0, false, 0, 16384}, "culled");
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			const auto& Result = Graph.GetCompileResult();
			EXPECT_EQ(Result.mWorkspaceResourceIds.size(), 2u);
			EXPECT_NE(Result.mWorkspaceResourceIds.at(First.GetIndex()),
			    Result.mWorkspaceResourceIds.at(Second.GetIndex()));
			EXPECT_EQ(Result.mAllocatedBytes, 3u * 4096 + 128);
			EXPECT_EQ(Result.mAliasedBytes, 3u * 4096);
			EXPECT_FALSE(Result.mMemoryDependencies.empty());
		}

		// Memory objective aliases dead values and keeps outputs live.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit GEdit(G);
			FArdaInductorOptions O;
			O.mObjective = EArdaInductorObjective::Memory;
			ASSERT_TRUE(GEdit.SetOptions(O));
			auto A = Buffer(GEdit, "a"), B = Buffer(GEdit, "b"), C = Buffer(GEdit, "c"), D = Buffer(GEdit, "d");
			InductorCompute(GEdit, {{}, A}, "a");
			InductorCompute(GEdit, {A, B}, "b");
			InductorCompute(GEdit, {B, C}, "c");
			InductorCompute(GEdit, {C, D}, "d");
			GEdit.Keep(D);
			ASSERT_TRUE(GEdit.Commit());
			ASSERT_TRUE(G.Compile());
			EXPECT_GT(G.GetCompileResult().mAliasedBytes, 0u);
			EXPECT_LT(G.GetCompileResult().mAllocatedBytes, 1024u);
			EXPECT_GE(G.GetCompileResult().mAllocatedBytes, 512u);
		}

		// Efficiency objective does not serialize independent lifetimes for reuse.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto A = Buffer(Edit, "a"), B = Buffer(Edit, "b");
			InductorCompute(Edit, {{}, A}, "a-producer");
			InductorCompute(Edit, {A, {}, 1, 0, true}, "a-consumer");
			InductorCompute(Edit, {{}, B}, "b-producer");
			InductorCompute(Edit, {B, {}, 1, 0, true}, "b-consumer");
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_TRUE(Graph.GetCompileResult().mMemoryDependencies.empty());
			EXPECT_EQ(Graph.GetCompileResult().mAllocatedBytes, 512u);
		}
	}

	TEST(ArdaInductor, RepeatedWritesReadersReadWriteAndHazards)
	{
		// Repeated writes preserve intervening reads and select the latest producer.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto R = Buffer(Edit, "versions");
			const FArdaDependencyAccess W{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess};
			const FArdaDependencyAccess Rd{R, EArdaDependencyAccess::Read, EArdaRHIResourceState::UnorderedAccess};
			const auto A = InductorRanges(Edit, {{W}}, "w1").GetHandle();
			const auto B = InductorRanges(Edit, {{Rd}}, "r1").GetHandle();
			const auto C = InductorRanges(Edit, {{W}}, "w2").GetHandle();
			const auto D = InductorRanges(Edit, {{Rd}}, "r2").GetHandle();
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder, (eastl::vector<FArdaGraphNodeHandle>{A, B, C, D}));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(A, B));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(B, C));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(C, D));
			EXPECT_FALSE(Graph.GetTopology().FindEdge(A, D));
		}

		// Readers of the same written value remain independent.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto R = Buffer(Edit, "reader groups");
			const FArdaDependencyAccess W{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess};
			const FArdaDependencyAccess Rd{R, EArdaDependencyAccess::Read, EArdaRHIResourceState::UnorderedAccess};
			const auto W1 = InductorRanges(Edit, {{W}}, "w1").GetHandle();
			const auto R1 = InductorRanges(Edit, {{Rd}}, "r1").GetHandle();
			const auto R2 = InductorRanges(Edit, {{Rd}}, "r2").GetHandle();
			const auto W2 = InductorRanges(Edit, {{W}}, "w2").GetHandle();
			const auto R3 = InductorRanges(Edit, {{Rd}}, "r3").GetHandle();
			const auto R4 = InductorRanges(Edit, {{Rd}}, "r4").GetHandle();
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			for (const auto Reader : {R1, R2})
			{
				EXPECT_TRUE(Graph.GetTopology().FindEdge(W1, Reader));
				EXPECT_TRUE(Graph.GetTopology().FindEdge(Reader, W2));
			}
			for (const auto Reader : {R3, R4})
			{
				EXPECT_TRUE(Graph.GetTopology().FindEdge(W2, Reader));
				EXPECT_FALSE(Graph.GetTopology().IsReachable(Reader, W2));
			}
			EXPECT_FALSE(Graph.GetTopology().IsReachable(R1, R2));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(R2, R1));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(R3, R4));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(R4, R3));
		}

		// ReadWrite (single or split Read+Write) consumes prior value and produces next.
		for (const bool bSeparate : {false, true})
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto R = Buffer(Edit, "in place");
			const FArdaDependencyAccess W{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess};
			const FArdaDependencyAccess Rd{R, EArdaDependencyAccess::Read, EArdaRHIResourceState::UnorderedAccess};
			const FArdaDependencyAccess RW{R, EArdaDependencyAccess::ReadWrite, EArdaRHIResourceState::UnorderedAccess};
			const auto Producer = InductorRanges(Edit, {{W}}, "producer").GetHandle();
			const auto Reader = InductorRanges(Edit, {{Rd}}, "before").GetHandle();
			const auto Update = InductorRanges(Edit,
			    {bSeparate ? eastl::vector<FArdaDependencyAccess>{Rd, W} : eastl::vector<FArdaDependencyAccess>{RW}},
			    "update")
			                        .GetHandle();
			const auto Consumer = InductorRanges(Edit, {{Rd}}, "after").GetHandle();
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder,
			    (eastl::vector<FArdaGraphNodeHandle>{Producer, Reader, Update, Consumer}));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(Producer, Update));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(Reader, Update));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(Update, Consumer));
			EXPECT_FALSE(Graph.GetTopology().FindEdge(Update, Update));
		}

		// Repeated writes follow operation order across cancellation and revision cache reuse.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphNodeHandle Abandoned;
			{
				FArdaGraphEdit Edit(Graph);
				const auto R = Buffer(Edit, "overwritten");
				Abandoned = InductorRanges(Edit,
				    {{{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess}}},
				    "canceled")
				                .GetHandle();
				ASSERT_TRUE(Edit.Cancel());
			}
			for (const bool Reverse : {false, true, false})
			{
				FArdaGraphEdit Edit(Graph);
				const auto R = Buffer(Edit, "overwritten");
				const FArdaDependencyAccess W{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess};
				const auto First = InductorRanges(Edit, {{W}}, Reverse ? "third" : "first").GetHandle();
				InductorRanges(Edit, {{W}}, "second");
				InductorRanges(Edit, {{W}}, Reverse ? "first" : "third");
				EXPECT_NE(First, Abandoned);
				ASSERT_TRUE(Edit.Commit());
				ASSERT_TRUE(Graph.Compile());
				EXPECT_TRUE(Graph.GetTopology().IsReachable(Graph.FindNode(Reverse ? "third" : "first"),
				    Graph.FindNode("second")));
				EXPECT_TRUE(Graph.GetTopology().IsReachable(Graph.FindNode("second"),
				    Graph.FindNode(Reverse ? "first" : "third")));
				EXPECT_FALSE(Graph.GetTopology().ContainsNode(Abandoned));
				EXPECT_FALSE(Graph.Execute().mStatus);
			}
			EXPECT_EQ(Graph.GetRevisionStats().mCompileCount, 2u);
			EXPECT_EQ(Graph.GetRevisionStats().mCacheHitCount, 1u);
		}

		// Reader placement selects latest writer; conflicting explicit order fails; RW requires coverage; write hazards retained.
		{
			FArdaDependencyGraph Graph;
			for (const bool LateReader : {false, true})
			{
				FArdaGraphEdit Edit(Graph);
				const auto R = Buffer(Edit, "reader placement");
				const FArdaDependencyAccess W{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess};
				const FArdaDependencyAccess Rd{R, EArdaDependencyAccess::Read, EArdaRHIResourceState::UnorderedAccess};
				const auto W1 = InductorRanges(Edit, {{W}}, "w1").GetHandle();
				FArdaGraphNodeHandle Reader;
				if (!LateReader)
				{
					Reader = InductorRanges(Edit, {{Rd}}, "reader").GetHandle();
				}
				const auto W2 = InductorRanges(Edit, {{W}}, "w2").GetHandle();
				const auto LastReader = InductorRanges(Edit, {{Rd}}, "last").GetHandle();
				if (LateReader)
				{
					Reader = InductorRanges(Edit, {{Rd}}, "reader").GetHandle();
				}
				ASSERT_TRUE(Edit.Commit());
				ASSERT_TRUE(Graph.Compile());
				EXPECT_EQ(bool(Graph.GetTopology().FindEdge(W2, Reader)), LateReader);
				EXPECT_EQ(bool(Graph.GetTopology().FindEdge(W1, Reader)), !LateReader);
				EXPECT_FALSE(Graph.GetTopology().IsReachable(LastReader, Reader));
				EXPECT_FALSE(Graph.Execute().mStatus);
			}

			FArdaDependencyGraph ConflictGraph;
			for (const bool Conflicting : {true, false})
			{
				FArdaGraphEdit Edit(ConflictGraph);
				const auto R = Buffer(Edit, "ordered hazards");
				const FArdaDependencyAccess W{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess};
				const FArdaDependencyAccess Rd{R, EArdaDependencyAccess::Read, EArdaRHIResourceState::UnorderedAccess};
				const auto First = InductorRanges(Edit, {{W}});
				const auto Reader = InductorRanges(Edit, {{Rd}});
				const auto Second = InductorRanges(Edit, {{W}});
				if (Conflicting)
				{
					ASSERT_TRUE(Edit.Order(Second, Reader));
				}
				ASSERT_TRUE(Edit.Commit());
				EXPECT_EQ(bool(ConflictGraph.Compile()), !Conflicting);
				if (Conflicting)
				{
					ASSERT_TRUE(ConflictGraph.DiscardPendingEdits());
				}
				else
				{
					EXPECT_EQ(ConflictGraph.GetCompileResult().mExecutionOrder,
					    (eastl::vector<FArdaGraphNodeHandle>{First.GetHandle(),
					        Reader.GetHandle(),
					        Second.GetHandle()}));
				}
			}

			for (const bool ReadWrite : {false, true})
			{
				for (const bool Init : {false, true})
				{
					FArdaDependencyGraph G;
					FArdaGraphEdit Edit(G);
					const auto R = Buffer(Edit, "opt init");
					if (Init)
					{
						InductorRanges(Edit,
						    {{{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess}}});
					}
					InductorRanges(Edit,
					    {{{R,
					        ReadWrite ? EArdaDependencyAccess::ReadWrite : EArdaDependencyAccess::Write,
					        EArdaRHIResourceState::UnorderedAccess}}});
					InductorRanges(Edit, {{{R, EArdaDependencyAccess::Read, EArdaRHIResourceState::UnorderedAccess}}});
					ASSERT_TRUE(Edit.Commit());
					EXPECT_EQ(bool(G.Compile()), Init || !ReadWrite);
				}
			}

			for (const bool InterveningReader : {false, true})
			{
				for (const bool ExplicitOrder : {false, true})
				{
					FArdaDependencyGraph G;
					FArdaGraphEdit Edit(G);
					const auto R = Buffer(Edit, "retained hazards");
					const FArdaDependencyAccess W{R,
					    EArdaDependencyAccess::Write,
					    EArdaRHIResourceState::UnorderedAccess};
					const FArdaDependencyAccess Rd{R,
					    EArdaDependencyAccess::Read,
					    EArdaRHIResourceState::UnorderedAccess};
					const auto First = InductorRanges(Edit, {{W}});
					const auto Before = InterveningReader ? InductorRanges(Edit, {{Rd}}) : First;
					const auto Second = InductorRanges(Edit, {{W}});
					if (ExplicitOrder)
					{
						ASSERT_TRUE(Edit.Order(Before, Second));
					}
					ASSERT_TRUE(Edit.Commit());
					ASSERT_TRUE(G.Compile());
					const auto Edge = G.GetTopology().FindEdge(Before.GetHandle(), Second.GetHandle());
					ASSERT_TRUE(Edge);
					EXPECT_TRUE(G.GetTopology().TryGetEdge(Edge)->mPayload.mbHazard);
					EXPECT_FALSE(G.GetTopology().TryGetEdge(Edge)->mPayload.mbResource);
				}
			}
		}
	}

	TEST(ArdaInductor, LargeScalePrefixReadersAndPitchedRows)
	{
		// 32,768 nested prefix readers keep one producer edge each.
		{
			constexpr uint32_t ReaderCount = 32768;
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto R = Buffer(Edit, "nested prefixes", ReaderCount);
			eastl::vector<FArdaGraphNodeHandle> Readers;
			Readers.reserve(ReaderCount);
			for (uint32_t Index = 0; Index < ReaderCount; ++Index)
			{
				const auto Reader = InductorRanges(Edit,
				    {{{R, EArdaDependencyAccess::Read, EArdaRHIResourceState::UnorderedAccess, {0, Index + 1}}}});
				ASSERT_TRUE(Reader);
				Readers.push_back(Reader.GetHandle());
			}
			const auto Writer =
			    InductorRanges(Edit, {{{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess}}});
			ASSERT_TRUE(Writer);
			FArdaInductorOptions Options;
			Options.mRules.mPreprocessRules = {MakeArdaGraphRule<FArdaResolveDependenciesRule>(),
			    MakeArdaGraphRule<FArdaPrefixHazardProbeRule>(Readers, Writer.GetHandle())};
			ASSERT_TRUE(Edit.SetOptions(Options));
			ASSERT_TRUE(Edit.Commit());
			const auto Status = Graph.Compile();
			EXPECT_EQ(Status.mCode, EArdaRHIResult::InvalidState);
			EXPECT_EQ(Status.mMessage, "InspectPrefixDependencies: Dependency inspection complete.");
		}

		// 32,768 pitched rows with alternating even/odd writers keep independent writers and full coverage.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mSearchMode = EArdaInductorSearchMode::Greedy;
			ASSERT_TRUE(Edit.SetOptions(Options));
			constexpr uint64_t RowCount = 32768;
			const auto R = Buffer(Edit, "pitched rows", RowCount * 1024);
			FArdaRangeNodeParameters EvenRows, OddRows, Reader;
			for (uint64_t Row = RowCount; Row-- > 0;)
			{
				FArdaDependencyAccess Access{R,
				    EArdaDependencyAccess::Write,
				    EArdaRHIResourceState::UnorderedAccess,
				    {Row * 1024, 1020}};
				(Row % 2 ? OddRows : EvenRows).mAccesses.push_back(Access);
				Access.mAccess = EArdaDependencyAccess::Read;
				Reader.mAccesses.push_back(Access);
			}
			const auto Read = InductorRanges(Edit, Reader, "reader");
			const auto Even = InductorRanges(Edit, EvenRows, "even");
			const auto Odd = InductorRanges(Edit, OddRows, "odd");
			ASSERT_TRUE(Read && Even && Odd);
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_TRUE(Graph.GetTopology().IsReachable(Even.GetHandle(), Read.GetHandle()));
			EXPECT_TRUE(Graph.GetTopology().IsReachable(Odd.GetHandle(), Read.GetHandle()));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(Even.GetHandle(), Odd.GetHandle()));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(Odd.GetHandle(), Even.GetHandle()));
			EXPECT_EQ(Graph.GetNodeDescription(Read.GetHandle()).mAccesses.size(), RowCount);
		}
	}

	TEST(ArdaInductor, BufferSubresourceCoverageBoundariesAndNesting)
	{
		// Rejects unwritten gaps and accepts merged producer ranges.
		for (const bool Gap : {false, true})
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto R = Buffer(Edit, "range", 256);
			FArdaRangeNodeParameters Writer, Reader;
			for (const FArdaRHIBufferRange Range :
			    {FArdaRHIBufferRange{128, 64}, FArdaRHIBufferRange{0, 64}, FArdaRHIBufferRange{48, Gap ? 64u : 80u}})
			{
				Writer.mAccesses.push_back(
				    {R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess, Range});
			}
			Reader.mAccesses.push_back(
			    {R, EArdaDependencyAccess::Read, EArdaRHIResourceState::UnorderedAccess, {0, 192}});
			ASSERT_TRUE(InductorRanges(Edit, Reader, "reader") && InductorRanges(Edit, Writer, "writer"));
			ASSERT_TRUE(Edit.Commit());
			EXPECT_EQ(bool(Graph.Compile()), !Gap);
		}

		// Repeated byte writes do not impose attachment order on neighboring single-writer regions.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto R = Buffer(Edit, "mixed", 256);
			const auto A = [&](EArdaDependencyAccess M, FArdaRHIBufferRange Range)
			{
				return FArdaDependencyAccess{R, M, EArdaRHIResourceState::UnorderedAccess, Range};
			};
			const auto EarlyRead =
			    InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, {0, 64})}}, "early").GetHandle();
			const auto First = InductorRanges(Edit, {{A(EArdaDependencyAccess::Write, {0, 128})}}, "lower").GetHandle();
			const auto Before = InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, {64, 64})}}, "old").GetHandle();
			const auto Second = InductorRanges(Edit, {{A(EArdaDependencyAccess::Write, {64, 64})}}, "over").GetHandle();
			const auto Joined = InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, {})}}, "all").GetHandle();
			const auto Upper =
			    InductorRanges(Edit, {{A(EArdaDependencyAccess::Write, {128, 128})}}, "upper").GetHandle();
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_TRUE(Graph.GetTopology().FindEdge(First, EarlyRead));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(First, Before));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(Before, Second));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(First, Joined));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(Second, Joined));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(Upper, Joined));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(EarlyRead, Second));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(Second, EarlyRead));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(First, Upper));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(Upper, First));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(Joined, Upper));
		}

		// Future repeated writes cannot fill an earlier read coverage gap.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto R = Buffer(Edit, "gap", 128);
			const auto A = [&](EArdaDependencyAccess M, FArdaRHIBufferRange Range)
			{
				return FArdaDependencyAccess{R, M, EArdaRHIResourceState::UnorderedAccess, Range};
			};
			InductorRanges(Edit, {{A(EArdaDependencyAccess::Write, {0, 64})}}, "init");
			InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, {})}}, "read");
			InductorRanges(Edit, {{A(EArdaDependencyAccess::Write, {})}}, "all");
			InductorRanges(Edit, {{A(EArdaDependencyAccess::Write, {64, 64})}}, "suffix");
			ASSERT_TRUE(Edit.Commit());
			EXPECT_FALSE(Graph.Compile());
		}

		// Indexed buffer producers preserve unions and half-open boundaries.
		for (const bool Reverse : {false, true})
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto R = Buffer(Edit, "fragmented", 256);
			const auto A = [&](EArdaDependencyAccess M, FArdaRHIBufferRange Range)
			{
				return FArdaDependencyAccess{R, M, EArdaRHIResourceState::UnorderedAccess, Range};
			};
			FArdaRangeNodeParameters Lower, Upper;
			for (const FArdaRHIBufferRange Range : {FArdaRHIBufferRange{64, 16}, {0, 32}, {16, 64}, {24, 8}})
			{
				Lower.mAccesses.push_back(A(EArdaDependencyAccess::Write, Range));
			}
			Upper.mAccesses = {A(EArdaDependencyAccess::Write, {96, 160}), A(EArdaDependencyAccess::Write, {80, 16})};
			const auto First = InductorRanges(Edit, Reverse ? Upper : Lower, "first");
			const auto Second = InductorRanges(Edit, Reverse ? Lower : Upper, "second");
			ASSERT_TRUE(First && Second);
			const auto LowerW = Reverse ? Second.GetHandle() : First.GetHandle();
			const auto UpperW = Reverse ? First.GetHandle() : Second.GetHandle();
			const auto LowerR = InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, {0, 80})}}, "lr").GetHandle();
			const auto UpperR = InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, {80, 176})}}, "ur").GetHandle();
			const auto JoinedR = InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, {32, 128})}}, "jr").GetHandle();
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_TRUE(Graph.GetTopology().IsReachable(LowerW, LowerR));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(UpperW, LowerR));
			EXPECT_TRUE(Graph.GetTopology().IsReachable(UpperW, UpperR));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(LowerW, UpperR));
			EXPECT_TRUE(Graph.GetTopology().IsReachable(LowerW, JoinedR));
			EXPECT_TRUE(Graph.GetTopology().IsReachable(UpperW, JoinedR));
		}

		// Nested writes ordered; self-produced read rejected; overlapping producers ordered and gaps rejected.
		for (uint32_t Case = 0; Case < 3; ++Case)
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto R = Buffer(Edit, "range", 256);
			const auto A = [&](EArdaDependencyAccess M, FArdaRHIBufferRange Range)
			{
				return FArdaDependencyAccess{R, M, EArdaRHIResourceState::UnorderedAccess, Range};
			};
			FArdaRangeNodeParameters First, Second;
			if (Case == 0)
			{
				First.mAccesses = {A(EArdaDependencyAccess::Write, {}), A(EArdaDependencyAccess::Write, {16, 32})};
				Second.mAccesses = {A(EArdaDependencyAccess::Write, {24, 8})};
			}
			else
			{
				First.mAccesses = {A(EArdaDependencyAccess::Write, {0, 64}),
				    A(EArdaDependencyAccess::Read,
				        Case == 2 ? FArdaRHIBufferRange{64, 64} : FArdaRHIBufferRange{0, 128})};
				Second.mAccesses = {A(EArdaDependencyAccess::Write, {64, 64})};
			}
			const auto N1 = InductorRanges(Edit, First, "first");
			const auto N2 = InductorRanges(Edit, Second, "second");
			ASSERT_TRUE(N1 && N2);
			ASSERT_TRUE(Edit.Commit());
			const auto Status = Graph.Compile();
			EXPECT_EQ(bool(Status), Case != 1);
			if (Status && Case == 0)
			{
				EXPECT_TRUE(Graph.GetTopology().IsReachable(N1.GetHandle(), N2.GetHandle()));
			}
		}

		for (uint64_t UpperOffset : {127u, 129u})
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit Edit(G);
			const auto R = Buffer(Edit, "partitioned", 256);
			const auto Lower = InductorRanges(Edit,
			    {{{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess, {0, 128}}}},
			    "lower");
			const auto Upper = InductorRanges(Edit,
			    {{{R,
			        EArdaDependencyAccess::Write,
			        EArdaRHIResourceState::UnorderedAccess,
			        {UpperOffset, 256 - UpperOffset}}}},
			    "upper");
			InductorRanges(Edit, {{{R, EArdaDependencyAccess::Read, EArdaRHIResourceState::UnorderedAccess}}}, "all");
			ASSERT_TRUE(Edit.Commit());
			const auto Status = G.Compile();
			EXPECT_EQ(bool(Status), UpperOffset == 127u);
			if (Status)
			{
				EXPECT_TRUE(G.GetTopology().IsReachable(Lower.GetHandle(), Upper.GetHandle()));
			}
		}
	}

	TEST(ArdaInductor, TextureSubresourceCoverageHazardsDisjointProducersAndValidation)
	{
		// Repeated texture writes order only overlapping mips and array slices.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Texture = AllocateTexture(Edit, RangeTexture(), "texture regions");
			ASSERT_TRUE(Texture);
			const auto A = [&](EArdaDependencyAccess M, FArdaRHITextureSubresourceRange Range)
			{
				return FArdaDependencyAccess{Texture.GetHandle(), M, EArdaRHIResourceState::UnorderedAccess, {}, Range};
			};
			const auto EarlyRead = InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, {0, 1, 0, 1})}}).GetHandle();
			const auto First = InductorRanges(Edit, {{A(EArdaDependencyAccess::Write, {0, 2, 0, 2})}}).GetHandle();
			const auto Before = InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, {1, 1, 1, 1})}}).GetHandle();
			const auto Second = InductorRanges(Edit, {{A(EArdaDependencyAccess::Write, {1, 1, 1, 1})}}).GetHandle();
			const auto Joined = InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, {0, 3, 0, 2})}}).GetHandle();
			const auto LastMip = InductorRanges(Edit, {{A(EArdaDependencyAccess::Write, {2, 1, 0, 2})}}).GetHandle();
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_TRUE(Graph.GetTopology().FindEdge(First, EarlyRead));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(First, Before));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(Before, Second));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(First, Joined));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(Second, Joined));
			EXPECT_TRUE(Graph.GetTopology().FindEdge(LastMip, Joined));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(EarlyRead, Second));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(Second, EarlyRead));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(LastMip, First));
			EXPECT_FALSE(Graph.GetTopology().IsReachable(First, LastMip));
		}

		// Texture ReadWrite requires prior coverage of every read subresource.
		for (const bool bBoth : {false, true})
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Texture = AllocateTexture(Edit, RangeTexture(), "texture update");
			ASSERT_TRUE(Texture);
			const auto A = [&](EArdaDependencyAccess M, uint32_t Slices)
			{
				return FArdaDependencyAccess{Texture.GetHandle(),
				    M,
				    EArdaRHIResourceState::UnorderedAccess,
				    {},
				    {1, 1, 0, Slices}};
			};
			const auto First = InductorRanges(Edit, {{A(EArdaDependencyAccess::Write, bBoth ? 2u : 1u)}}).GetHandle();
			const auto Update = InductorRanges(Edit, {{A(EArdaDependencyAccess::ReadWrite, 2)}}).GetHandle();
			const auto Read = InductorRanges(Edit, {{A(EArdaDependencyAccess::Read, 2)}}).GetHandle();
			ASSERT_TRUE(Edit.Commit());
			const auto Status = Graph.Compile();
			EXPECT_EQ(bool(Status), bBoth);
			if (Status)
			{
				EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder,
				    (eastl::vector<FArdaGraphNodeHandle>{First, Update, Read}));
			}
		}

		// Invalid explicit texture ranges rejected rather than clamped; mip/array read coverage enforced.
		const FArdaRHITextureSubresourceRange InvalidRanges[] = {{1, 3, 0, 1, 0, 1},
		    {0, 1, 2, 2, 0, 1},
		    {0, 1, 0, 1, 0, 2},
		    {3, ArdaRHIAllSubresources, 0, 1, 0, 1},
		    {0, 0, 0, 1, 0, 1}};
		for (const auto Range : InvalidRanges)
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Texture = AllocateTexture(Edit, RangeTexture(), "texture");
			ASSERT_TRUE(Texture);
			ASSERT_TRUE(InductorRanges(Edit,
			    {{{Texture.GetHandle(),
			        EArdaDependencyAccess::Write,
			        EArdaRHIResourceState::UnorderedAccess,
			        {},
			        Range}}}));
			ASSERT_TRUE(Edit.Commit());
			EXPECT_FALSE(Graph.Compile());
		}

		for (uint32_t Case = 0; Case < 3; ++Case)
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Texture = AllocateTexture(Edit, RangeTexture(), "texture");
			ASSERT_TRUE(Texture);
			ASSERT_TRUE(InductorRanges(Edit,
			    {{{Texture.GetHandle(),
			        EArdaDependencyAccess::Write,
			        EArdaRHIResourceState::UnorderedAccess,
			        {},
			        {1, 2, 1, 2}}}}));
			ASSERT_TRUE(InductorRanges(Edit,
			    {{{Texture.GetHandle(),
			        EArdaDependencyAccess::Read,
			        EArdaRHIResourceState::UnorderedAccess,
			        {},
			        {Case == 1 ? 0u : 1u, 1, Case == 2 ? 0u : 1u, 1}}}}));
			ASSERT_TRUE(Edit.Commit());
			EXPECT_EQ(bool(Graph.Compile()), Case == 0);
		}

		// Disjoint buffer and texture producers have independent consumers.
		for (const bool bTexture : {false, true})
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit Edit(G);
			auto TD = RangeTexture();
			TD.mMipLevels = 1;
			TD.mArraySize = 2;
			const auto R = bTexture ? AllocateTexture(Edit, TD, "part").GetHandle() : Buffer(Edit, "part", 256);
			auto A = [&](uint32_t Half, EArdaDependencyAccess Mode, bool Whole = false)
			{
				FArdaDependencyAccess Access;
				Access.mResource = R;
				Access.mAccess = Mode;
				Access.mState = EArdaRHIResourceState::UnorderedAccess;
				if (bTexture)
				{
					Access.mTextureRange = {0, 1, Half, Whole ? 2u : 1u};
				}
				else
				{
					Access.mBufferRange = {Half * 128u, Whole ? 256u : 128u};
				}
				return Access;
			};
			const auto C0 = InductorRanges(Edit, {{A(0, EArdaDependencyAccess::Read)}}).GetHandle();
			const auto C1 = InductorRanges(Edit, {{A(1, EArdaDependencyAccess::Read)}}).GetHandle();
			const auto All = InductorRanges(Edit, {{A(0, EArdaDependencyAccess::Read, true)}}).GetHandle();
			const auto W1 = InductorRanges(Edit, {{A(1, EArdaDependencyAccess::Write)}}).GetHandle();
			const auto W0 = InductorRanges(Edit, {{A(0, EArdaDependencyAccess::Write)}}).GetHandle();
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(G.Compile());
			EXPECT_FALSE(G.GetTopology().IsReachable(W0, W1));
			EXPECT_FALSE(G.GetTopology().IsReachable(W1, W0));
			EXPECT_FALSE(G.GetTopology().IsReachable(W0, C1));
			EXPECT_FALSE(G.GetTopology().IsReachable(W1, C0));
			EXPECT_TRUE(G.GetTopology().IsReachable(W0, All));
			EXPECT_TRUE(G.GetTopology().IsReachable(W1, All));
			EXPECT_TRUE(G.GetCompileResult().mMemoryDependencies.empty());
		}
	}

	TEST(ArdaInductor, FramebufferTargetsAndIncompatibleBufferStates)
	{
		for (uint32_t Case = 0; Case < 4; ++Case)
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			auto Desc = RangeTexture();
			Desc.mUsage |= EArdaRHITextureUsage::RenderTarget;
			const auto Texture = AllocateTexture(Edit, Desc, "target");
			ASSERT_TRUE(Texture);
			FArdaRangeNodeParameters P;
			P.mColorTargets.push_back(Texture.GetHandle());
			if (Case)
			{
				P.mAccesses.push_back({Texture.GetHandle(),
				    EArdaDependencyAccess::Write,
				    Case >= 2 ? EArdaRHIResourceState::RenderTarget : EArdaRHIResourceState::UnorderedAccess});
				if (Case == 3)
				{
					P.mAccesses.back().mTextureRange = {1, 1, 2, 1};
				}
			}
			ASSERT_TRUE(InductorRanges(Edit, P, "raster"));
			ASSERT_TRUE(Edit.Commit());
			EXPECT_EQ(bool(Graph.Compile()), Case >= 2);
		}

		FArdaDependencyGraph G;
		FArdaGraphEdit Edit(G);
		const auto R = Buffer(Edit, "shared-state");
		FArdaRangeNodeParameters P;
		P.mAccesses = {{R, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess, {0, 16}},
		    {R, EArdaDependencyAccess::Read, EArdaRHIResourceState::ShaderResource, {16, 16}}};
		ASSERT_TRUE(InductorRanges(Edit, P, "incompatible-views"));
		ASSERT_TRUE(Edit.Commit());
		const auto Compiled = G.Compile();
		EXPECT_FALSE(Compiled);
		EXPECT_NE(Compiled.mMessage.find("incompatible buffer states"), eastl::string::npos);
		EXPECT_FALSE(G.IsEditing());
		ASSERT_TRUE(G.DiscardPendingEdits());
	}

	TEST(ArdaInductor, AsyncQueueOverlapAndMemorySerialization)
	{
		// Async compute chain overlaps independent graphics scheduled before it.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			eastl::vector<FArdaGraphNodeHandle> Chain;
			FArdaDependencyResourceHandle Input;
			for (uint32_t Index = 0; Index < 4; ++Index)
			{
				eastl::string Name = "compute";
				Name.push_back(char('0' + Index));
				const auto Output = Buffer(Edit, Name.c_str());
				Chain.push_back(InductorCompute(Edit, {Input, Output}, Name.c_str()).GetHandle());
				Input = Output;
			}
			const auto Graphics = InductorGraphics(Edit, {{}, {}, 100, 0, true}, "independent-graphics");
			const auto Join = InductorGraphics(Edit, {Input, {}, 1, 0, true}, "join");
			ASSERT_TRUE(Edit.Order(Graphics, Join));
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			const auto& Result = Graph.GetCompileResult();
			ASSERT_EQ(Result.mExecutionOrder.front(), Graphics.GetHandle());
			for (const auto Handle : Chain)
			{
				const auto Pos = eastl::find(Result.mExecutionOrder.begin(), Result.mExecutionOrder.end(), Handle);
				ASSERT_NE(Pos, Result.mExecutionOrder.end());
				EXPECT_EQ(Result.mQueues[size_t(Pos - Result.mExecutionOrder.begin())], EArdaRHIQueueType::Compute);
			}
		}

		// Memory serialization does not advertise false async overlap.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mObjective = EArdaInductorObjective::Memory;
			ASSERT_TRUE(Edit.SetOptions(Options));
			const auto GraphicsBuffer = Buffer(Edit, "graphics-storage");
			InductorGraphics(Edit, {{}, GraphicsBuffer, 100}, "a-graphics-producer");
			const auto GraphicsEnd = InductorGraphics(Edit, {GraphicsBuffer, {}, 100, 0, true}, "b-graphics-consumer");
			eastl::vector<FArdaGraphNodeHandle> Chain;
			FArdaDependencyResourceHandle Input;
			for (uint32_t Index = 0; Index < 4; ++Index)
			{
				eastl::string Name = "compute";
				Name.push_back(char('0' + Index));
				const auto Output = Buffer(Edit, Name.c_str());
				Chain.push_back(InductorCompute(Edit, {Input, Output}, Name.c_str()).GetHandle());
				Input = Output;
			}
			const auto Join = InductorGraphics(Edit, {Input, {}, 1, 0, true}, "join");
			ASSERT_TRUE(Edit.Order(GraphicsEnd, Join));
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			const auto& Result = Graph.GetCompileResult();
			EXPECT_FALSE(Result.mMemoryDependencies.empty());
			for (const auto Handle : Chain)
			{
				const auto Pos = eastl::find(Result.mExecutionOrder.begin(), Result.mExecutionOrder.end(), Handle);
				ASSERT_NE(Pos, Result.mExecutionOrder.end());
				EXPECT_EQ(Result.mQueues[size_t(Pos - Result.mExecutionOrder.begin())], EArdaRHIQueueType::Graphics);
			}
		}
	}

	TEST(ArdaInductor, ImportedStorageIdentityAccountingAndOverflow)
	{
		// Initial reads of repeatedly written regions require imported storage.
		for (const bool bTexture : {false, true})
		{
			for (const bool bExternal : {false, true})
			{
				for (const auto Mode : {EArdaDependencyAccess::Read, EArdaDependencyAccess::ReadWrite})
				{
					FArdaDependencyGraph Graph;
					FArdaGraphEdit Edit(Graph);
					FArdaDependencyResourceHandle Resource;
					if (bTexture)
					{
						const auto Texture = bExternal
						    ? BindTexture(Edit, FArdaRHITextureRef(new FArdaFakeTexture(RangeTexture())), "t")
						    : AllocateTexture(Edit, RangeTexture(), "t");
						ASSERT_TRUE(Texture);
						Resource = Texture.GetHandle();
					}
					else if (bExternal)
					{
						const auto Imported = BindBuffer(Edit, ExternalTestBuffer(256), "b");
						ASSERT_TRUE(Imported);
						Resource = Imported.GetHandle();
					}
					else
					{
						Resource = Buffer(Edit, "b");
					}
					const auto Reader =
					    InductorRanges(Edit, {{{Resource, Mode, EArdaRHIResourceState::UnorderedAccess}}}).GetHandle();
					const auto First = InductorRanges(Edit,
					    {{{Resource, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess}}})
					                       .GetHandle();
					const auto Second = InductorRanges(Edit,
					    {{{Resource, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess}}})
					                        .GetHandle();
					ASSERT_TRUE(Edit.Commit());
					const auto Status = Graph.Compile();
					EXPECT_EQ(bool(Status), bExternal);
					if (Status)
					{
						EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder,
						    (eastl::vector<FArdaGraphNodeHandle>{Reader, First, Second}));
						EXPECT_TRUE(Graph.GetTopology().FindEdge(Reader, First));
						EXPECT_TRUE(Graph.GetTopology().FindEdge(First, Second));
					}
				}
			}
		}

		// Duplicate physical identity rejected.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const uint32_t PhysicalIdentity = 1;
			const auto First = ExternalTestBuffer(256, &PhysicalIdentity);
			const auto Second = ExternalTestBuffer(256, &PhysicalIdentity);
			ASSERT_NE(First.Get(), Second.Get());
			ASSERT_TRUE(BindBuffer(Edit, First, "first"));
			EXPECT_FALSE(BindBuffer(Edit, Second, "second"));
		}

		// Retained imports consume memory even when all readers are culled; culled adapter workspace omitted next build.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto ImportedBuffer = BindBuffer(Edit, ExternalTestBuffer(1024), "buffer");
			ASSERT_TRUE(ImportedBuffer);
			FArdaRHITextureDesc TextureDesc;
			TextureDesc.mWidth = 16;
			TextureDesc.mHeight = 8;
			TextureDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			TextureDesc.mUsage = EArdaRHITextureUsage::ShaderResource;
			ASSERT_TRUE(BindTexture(Edit, FArdaRHITextureRef(new FArdaFakeTexture(TextureDesc)), "texture"));
			const auto Reader = InductorCompute(Edit, {ImportedBuffer.GetHandle(), {}}, "unused-reader").GetHandle();
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_TRUE(Graph.GetCompileResult().mExecutionOrder.empty());
			EXPECT_EQ(Graph.GetCompileResult().mCulledNodes, (eastl::vector<FArdaGraphNodeHandle>{Reader}));
			EXPECT_EQ(Graph.GetCompileResult().mAllocatedBytes, 1536u);
			EXPECT_EQ(Graph.GetCompileResult().mPeakLiveBytes, 1536u);

			FArdaDependencyGraph AdapterGraph;
			for (const bool IncludeAdapter : {true, false})
			{
				FArdaGraphEdit AEdit(AdapterGraph);
				if (IncludeAdapter)
				{
					InductorCompute(AEdit, {{}, {}, 1, 0, false, 8192}, "adapter");
				}
				ASSERT_TRUE(AEdit.Commit());
				ASSERT_TRUE(AdapterGraph.Compile());
				EXPECT_TRUE(AdapterGraph.GetCompileResult().mExecutionOrder.empty());
				EXPECT_EQ(AdapterGraph.GetCompileResult().mAllocatedBytes, IncludeAdapter ? 8192u : 0u);
				EXPECT_EQ(AdapterGraph.GetCompileResult().mPeakLiveBytes, IncludeAdapter ? 8192u : 0u);
				EXPECT_FALSE(AdapterGraph.Execute().mStatus);
			}
		}

		// Empty schedule cannot hide overflow in retained import accounting.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(BindBuffer(Edit, ExternalTestBuffer(UINT64_MAX), "maximum"));
			ASSERT_TRUE(BindBuffer(Edit, ExternalTestBuffer(1), "one-more"));
			ASSERT_TRUE(Edit.Commit());
			const auto Status = Graph.Compile();
			EXPECT_FALSE(Status);
			EXPECT_FALSE(Graph.IsEditing());
			EXPECT_EQ(Graph.GetCompileResult().mRevision, 0u);
			EXPECT_NE(Status.mMessage.find("overflow"), eastl::string::npos);
		}
	}

	TEST(ArdaInductor, PipelineRequestsStageGuardsAndRegistryContracts)
	{
		// Invalid and duplicate pipeline requests rejected without advancing revision.
		{
			FArdaDependencyGraph Graph;
			{
				FArdaGraphEdit Edit(Graph);
				ASSERT_TRUE(Edit.Commit());
			}
			ASSERT_TRUE(Graph.Compile());
			EXPECT_FALSE(Graph.Execute().mStatus);
			for (const bool DuplicateSlots : {false, true})
			{
				FArdaGraphEdit Edit(Graph);
				FArdaRangeNodeParameters Parameters;
				FArdaInductorPipelineRequest Request;
				Request.mKind = EArdaPipelineStateKind::Compute;
				Parameters.mPipelines.push_back(Request);
				if (DuplicateSlots)
				{
					Request.mSlot = "default";
					Parameters.mPipelines.push_back(Request);
				}
				ASSERT_TRUE(InductorRanges(Edit, Parameters));
				ASSERT_TRUE(Edit.Commit());
				const auto Status = Graph.Compile();
				EXPECT_FALSE(Status);
				EXPECT_EQ(Graph.GetCompileResult().mRevision, 1u);
				if (DuplicateSlots)
				{
					EXPECT_NE(Status.mMessage.find("duplicate"), eastl::string::npos);
				}
				ASSERT_TRUE(Graph.DiscardPendingEdits());
			}
		}

		// Stage-only nodes cannot hide physical accesses or pipeline requests; manual stage injection rejected.
		for (const bool Pipeline : {false, true})
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaRangeNodeParameters P;
			P.mbPipelineStageOnly = true;
			if (Pipeline)
			{
				P.mPipelines.push_back({});
			}
			else
			{
				P.mAccesses.push_back(
				    {Buffer(Edit, "storage"), EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess});
			}
			EXPECT_FALSE(InductorRanges(Edit, P, "stage"));
			const auto Status = Edit.Commit();
			EXPECT_FALSE(Status);
			EXPECT_NE(Status.mMessage.find("node parameter metadata"), eastl::string::npos);
		}

		for (uint32_t Injection = 1; Injection <= 4; ++Injection)
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaRangeNodeParameters P;
			P.mInjectedStage = Injection;
			EXPECT_FALSE(InductorRanges(Edit, P));
			EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
			EXPECT_NE(Edit.GetStatus().mMessage.find("node parameter metadata"), eastl::string::npos);
			EXPECT_FALSE(Edit.Commit());
			EXPECT_EQ(Graph.GetTopology().GetNodeCount(), 0u);
		}

		// Singleton registry is typed and built-in library is discoverable.
		ASSERT_TRUE(RegisterArdaBuiltinNodes());
		const auto Names = FArdaNodeRegistry::Get().GetNames();
		EXPECT_NE(eastl::find(Names.begin(), Names.end(), "arda.memory.copy-buffer"), Names.end());
		FArdaDependencyGraph Graph;
		for (const char* Definition : {"arda.memory.upload-buffer", "not-registered"})
		{
			FArdaGraphEdit Edit(Graph);
			EXPECT_FALSE(Edit.Invoke(Definition, uint32_t{4}));
			EXPECT_FALSE(Edit.Commit());
			ASSERT_TRUE(Edit.Cancel());
		}
	}
}

#include "ArdaDependencyGraph.h"
#include "ArdaGraphTestNodeTypes.h"
#include "ArdaTestFakes.h"
#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Graph/Node/ArdaGraphEdit.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Inductor/Runtime/ArdaInductorRuntime.h"
#include "NativeCompute/ArdaNativeCompute.h"

#include <EASTL/algorithm.h>
#include <EASTL/type_traits.h>
#include <gtest/gtest.h>
#include <chrono>
#include <limits>
#include <thread>

namespace arda::inductor_rules_and_transforms_tests
{
	using namespace arda;
	using namespace std::chrono_literals;

	namespace
	{
		// ================================
		// Rule & queue-policy test nodes
		// ================================

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaRuleParameters)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbSideEffect, true)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mWorkspaceBytes, 0)
		ARDA_END_NODE_PARAMETER_STRUCT()

		template <EArdaNodeType Type>
		struct TArdaRuleTestNode : TArdaNodeDefinition<TArdaRuleTestNode<Type>, FArdaRuleParameters, Type>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {Type == EArdaNodeType::Copy      ? "inductor.rules.copy"
				        : Type == EArdaNodeType::Compute ? "inductor.rules.compute"
				                                         : "inductor.rules.graphics",
				    1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaRuleParameters& P, const FArdaEmptyDependencyNodeState&)
			{
				FArdaDependencyNodeDesc Desc;
				Desc.mbSideEffect = P.mbSideEffect;
				Desc.mTransientWorkspaceBytes = P.mWorkspaceBytes;
				Desc.mEstimatedCost = 1;
				return Desc;
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaRuleParameters&,
			    const FArdaEmptyDependencyNodeState&,
			    FArdaEmptyDependencyNodeState&)
			{
				return {};
			}
		};

		using FArdaRuleCopyNode = TArdaRuleTestNode<EArdaNodeType::Copy>;
		using FArdaRuleComputeNode = TArdaRuleTestNode<EArdaNodeType::Compute>;
		using FArdaRuleGraphicsNode = TArdaRuleTestNode<EArdaNodeType::Graphics>;
		ARDA_DECLARE_GRAPH_NODE(FArdaRuleCopyNode, RuleCopyOp);
		ARDA_DEFINE_GRAPH_NODE(FArdaRuleCopyNode, RuleCopyOp);
		ARDA_DECLARE_GRAPH_NODE(FArdaRuleComputeNode, RuleComputeOp);
		ARDA_DEFINE_GRAPH_NODE(FArdaRuleComputeNode, RuleComputeOp);
		ARDA_DECLARE_GRAPH_NODE(FArdaRuleGraphicsNode, RuleGraphicsOp);
		ARDA_DEFINE_GRAPH_NODE(FArdaRuleGraphicsNode, RuleGraphicsOp);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaStorageParameters)
			ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mResource)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbWrite, false)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaStorageNode : TArdaNodeDefinition<FArdaStorageNode, FArdaStorageParameters, EArdaNodeType::Compute>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"rules.storage", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
			{
				FArdaDependencyNodeDesc D;
				D.mbSideEffect = !P.mbWrite;
				D.mAccesses.push_back({P.mResource,
				    P.mbWrite ? EArdaDependencyAccess::Write : EArdaDependencyAccess::Read,
				    EArdaRHIResourceState::UnorderedAccess});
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

		ARDA_DECLARE_GRAPH_NODE(FArdaStorageNode, StorageOperation);
		ARDA_DEFINE_GRAPH_NODE(FArdaStorageNode, StorageOperation);

		template <class Existing, class Rule>
		void ReplaceRule(FArdaInductorOptions& Options, eastl::shared_ptr<const Rule> Value)
		{
			auto& Rules = [&]() -> auto&
			{
				if constexpr (eastl::is_base_of_v<FArdaGraphPreprocessRule, Existing>)
				{
					return Options.mRules.mPreprocessRules;
				}
				else
				{
					return Options.mRules.mCompileRules;
				}
			}();
			auto It = eastl::find_if(Rules.begin(),
			    Rules.end(),
			    [](const auto& R)
			    {
				    return dynamic_cast<const Existing*>(R.get()) != nullptr;
			    });
			ASSERT_NE(It, Rules.end());
			*It = eastl::move(Value);
		}

		enum class EArdaPolicyResult
		{
			Forward,
			Reverse,
			Duplicate,
			Foreign,
			Missing,
			Failure,
			Throw
		};

		struct FArdaOrderPolicy
		{
			EArdaPolicyResult mResult = EArdaPolicyResult::Forward;

			TArdaRHIResult<eastl::vector<uint32_t>> Order(const FArdaInductorGraph&,
			    const eastl::vector<FArdaInductorOrderingNode>& Nodes) const
			{
				if (mResult == EArdaPolicyResult::Throw)
				{
					throw 7;
				}
				if (mResult == EArdaPolicyResult::Failure)
				{
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Configured rejection")};
				}
				eastl::vector<uint32_t> Ids;
				for (const auto& N : Nodes)
				{
					Ids.push_back(N.mNodeId);
				}
				if (mResult == EArdaPolicyResult::Reverse)
				{
					eastl::reverse(Ids.begin(), Ids.end());
				}
				if (mResult == EArdaPolicyResult::Duplicate && Ids.size() > 1)
				{
					Ids.back() = Ids.front();
				}
				if (mResult == EArdaPolicyResult::Foreign && !Ids.empty())
				{
					Ids.front() = UINT32_MAX;
				}
				if (mResult == EArdaPolicyResult::Missing && !Ids.empty())
				{
					Ids.pop_back();
				}
				return {eastl::move(Ids), {}};
			}
		};

		FArdaInductorOptions CustomOrderOptions(EArdaPolicyResult Result)
		{
			FArdaInductorOptions O;
			ReplaceRule<FArdaSearchOrderRule>(O,
			    MakeArdaGraphRule<TArdaInductorOrderingRule<FArdaOrderPolicy>>(FArdaOrderPolicy{Result}));
			return O;
		}

		struct FArdaRuleLog
		{
			eastl::vector<int> mValues;
			const FArdaInductorCompileResult* mResult = nullptr;
		};

		class FArdaObserveRule final : public FArdaGraphCompileRule
		{
		public:
			FArdaObserveRule(FArdaRuleLog& Log, int Value)
			    : mLog(Log),
			      mValue(Value)
			{
			}

			const char* GetName() const noexcept override
			{
				return "Observe";
			}

			FArdaRHIStatus Apply(const FArdaInductorGraph&, FArdaInductorCompileResult& R) const override
			{
				if (!mLog.mResult)
				{
					mLog.mResult = &R;
				}
				EXPECT_EQ(mLog.mResult, &R);
				mLog.mValues.push_back(mValue);
				return {};
			}

			FArdaRuleLog& mLog;
			int mValue;
		};

		class FArdaOrderPreprocessRule final : public FArdaGraphPreprocessRule
		{
		public:
			FArdaOrderPreprocessRule(FArdaGraphOperation A, FArdaGraphOperation B, bool bFail = false)
			    : mA(A.GetHandle()),
			      mB(B.GetHandle()),
			      mbFail(bFail)
			{
			}

			const char* GetName() const noexcept override
			{
				return "PreprocessOrder";
			}

			FArdaRHIStatus Apply(FArdaInductorGraph& Graph) const override
			{
				(void)Graph.GetTopology().AddEdge(mA, mB, {});
				return mbFail ? FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "After mutation")
				              : FArdaRHIStatus{};
			}

			FArdaGraphNodeHandle mA, mB;
			bool mbFail;
		};

		class FArdaFailureRule final : public FArdaGraphCompileRule
		{
		public:
			explicit FArdaFailureRule(bool bThrow)
			    : mbThrow(bThrow)
			{
			}

			const char* GetName() const noexcept override
			{
				return "Reject";
			}

			FArdaRHIStatus Apply(const FArdaInductorGraph&, FArdaInductorCompileResult&) const override
			{
				if (mbThrow)
				{
					throw 1;
				}
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Rejected");
			}

			bool mbThrow;
		};

		enum class EArdaQueuePolicyResult
		{
			Graphics,
			MissingQueue,
			InvalidQueue,
			ForeignNode,
			Throw
		};

		class FArdaTestQueueRule final : public FArdaInductorQueueRule
		{
		public:
			FArdaTestQueueRule(EArdaQueuePolicyResult Result, uint32_t* Invocations)
			    : mResult(Result),
			      mInvocations(Invocations)
			{
			}

			const char* GetName() const noexcept override
			{
				return "TestQueuePolicy";
			}

			FArdaRHIStatus Assign(const FArdaInductorQueueContext& Graph, FArdaInductorCompileResult& R) const override
			{
				if (mInvocations)
				{
					++*mInvocations;
				}
				EXPECT_EQ(Graph.mTopology.GetNodeCount(), 1u);
				if (mResult == EArdaQueuePolicyResult::Throw)
				{
					throw 1;
				}
				if (auto S = FArdaGraphicsQueueRule{}.Assign(Graph, R); !S)
				{
					return S;
				}
				if (mResult == EArdaQueuePolicyResult::MissingQueue)
				{
					R.mQueues.clear();
				}
				if (mResult == EArdaQueuePolicyResult::InvalidQueue)
				{
					R.mQueues.front() = EArdaRHIQueueType::Count;
				}
				if (mResult == EArdaQueuePolicyResult::ForeignNode)
				{
					R.mExecutionOrder.front() = {};
				}
				return {};
			}

			EArdaQueuePolicyResult mResult;
			uint32_t* mInvocations;
		};

		FArdaInductorOptions CustomQueueOptions(EArdaQueuePolicyResult Result, uint32_t* Invocations = nullptr)
		{
			FArdaInductorOptions Options;
			ReplaceRule<FArdaInductorQueueRule>(Options, MakeArdaGraphRule<FArdaTestQueueRule>(Result, Invocations));
			return Options;
		}

		class FArdaCaptureAllocationRule final : public FArdaGraphCompileRule
		{
		public:
			explicit FArdaCaptureAllocationRule(uint64_t& Bytes)
			    : mBytes(Bytes)
			{
			}

			const char* GetName() const noexcept override
			{
				return "CaptureAllocation";
			}

			FArdaRHIStatus Apply(const FArdaInductorGraph&, FArdaInductorCompileResult& R) const override
			{
				mBytes = R.mAllocatedBytes;
				return {};
			}

			uint64_t& mBytes;
		};

		class FArdaIncreaseCostRule final : public FArdaGraphPreprocessRule
		{
		public:
			explicit FArdaIncreaseCostRule(uint32_t Inc)
			    : mIncrement(Inc)
			{
			}

			const char* GetName() const noexcept override
			{
				return "IncreaseCost";
			}

			FArdaRHIStatus Apply(FArdaInductorGraph& G) const override
			{
				for (auto N : G.GetTopology().GetNodes())
				{
					G.GetNodeDescription(N).mEstimatedCost += mIncrement;
				}
				return {};
			}

			uint32_t mIncrement;
		};

		class FArdaClearFencesRule final : public FArdaGraphCompileRule
		{
		public:
			const char* GetName() const noexcept override
			{
				return "ClearFences";
			}

			FArdaRHIStatus Apply(const FArdaInductorGraph&, FArdaInductorCompileResult& R) const override
			{
				R.mFences.clear();
				return {};
			}
		};

		// Native contract helpers using shared fakes
		FArdaRHIBufferRef MakeContractBuf()
		{
			FArdaRHIBufferDesc D;
			D.mByteSize = 256;
			D.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			return FArdaRHIBufferRef(new FArdaFakeBuffer(D));
		}

		FArdaRHITextureRef MakeContractTex()
		{
			FArdaRHITextureDesc D;
			D.mWidth = D.mHeight = 16;
			D.mMipLevels = 3;
			D.mArraySize = 4;
			D.mDimension = EArdaRHITextureDimension::Texture2DArray;
			D.mFormat = EArdaRHIFormat::RGBA32UInt;
			D.mUsage = EArdaRHITextureUsage::UnorderedAccess;
			return FArdaRHITextureRef(new FArdaFakeTexture(D));
		}

		FArdaInductorNativeResourceAccess DeclareNative(FArdaRHIResourceRef Res, EArdaDependencyAccess Mode)
		{
			FArdaInductorNativeResourceAccess Out;
			Out.mResource = eastl::move(Res);
			Out.mAccess.mAccess = Mode;
			Out.mAccess.mState = EArdaRHIResourceState::UnorderedAccess;
			return Out;
		}

		FArdaRHIStatus ValidateNativeOne(const FArdaNativeResourceView& View,
		    EArdaRHIResourceType Type,
		    EArdaComputeAccess Access,
		    const eastl::vector<FArdaInductorNativeResourceAccess>& Declared,
		    EArdaInductorNativeBindingDomain Domain = EArdaInductorNativeBindingDomain::ExternalCompute)
		{
			FArdaNativeOperandDesc Op;
			Op.mResources = {{"resource", Type, Access}};
			FArdaNativeInvocation Inv;
			Inv.mResources = {View};
			return ValidateArdaInductorNativeBindings(Op, Inv, Declared, Domain);
		}
	}

	// ================================
	// Inductor rule sets, ordering & queue policies
	// ================================

	TEST(ArdaInductorRules, RuleOrderValidationPreprocessRollbackAndCustomPolicies)
	{
		// Default preprocessing starts with subgraph expansion; null rules rejected, repeated rules allowed.
		FArdaInductorRuleSet RuleSet;
		ASSERT_TRUE(ValidateArdaInductorRules(RuleSet));
		EXPECT_STREQ(RuleSet.mPreprocessRules.front()->GetName(), "FArdaExpandSubgraphsRule");
		RuleSet.mPreprocessRules.push_back(RuleSet.mPreprocessRules.back());
		RuleSet.mCompileRules.push_back(RuleSet.mCompileRules.back());
		EXPECT_TRUE(ValidateArdaInductorRules(RuleSet));
		RuleSet.mCompileRules.push_back(nullptr);
		EXPECT_FALSE(ValidateArdaInductorRules(RuleSet));
		RuleSet.mCompileRules.clear();
		RuleSet.mPreprocessRules.clear();
		EXPECT_TRUE(ValidateArdaInductorRules(RuleSet));
		RuleSet.mPreprocessRules.push_back(nullptr);
		EXPECT_FALSE(ValidateArdaInductorRules(RuleSet));

		// Configured compile rules run in list order and may repeat on the same compile result.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			RuleCopyOp(Edit, {}, "node");
			FArdaRuleLog Log;
			FArdaInductorOptions O;
			const auto One = MakeArdaGraphRule<FArdaObserveRule>(Log, 1);
			O.mRules.mCompileRules.insert(O.mRules.mCompileRules.begin(), One);
			O.mRules.mCompileRules.insert(O.mRules.mCompileRules.begin() + 3,
			    MakeArdaGraphRule<FArdaObserveRule>(Log, 2));
			O.mRules.mCompileRules.push_back(One);
			ASSERT_TRUE(Edit.SetOptions(O) && Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Log.mValues, (eastl::vector<int>{1, 2, 1}));
		}

		// Preprocess mutations change flattening order; failed preprocess rolls back cleanly.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto A = RuleCopyOp(Edit, {}, "a"), B = RuleCopyOp(Edit, {}, "b");
			FArdaInductorOptions O;
			O.mRules.mPreprocessRules.insert(O.mRules.mPreprocessRules.begin(),
			    MakeArdaGraphRule<FArdaOrderPreprocessRule>(B, A));
			ASSERT_TRUE(Edit.SetOptions(O) && Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder,
			    (eastl::vector<FArdaGraphNodeHandle>{B.GetHandle(), A.GetHandle()}));
			const auto Rev = Graph.GetCompileResult().mRevision;
			(void)Graph.Execute();
			FArdaGraphEdit Next(Graph);
			const auto NA = RuleCopyOp(Next, {}, "a"), NB = RuleCopyOp(Next, {}, "b");
			FArdaInductorOptions Bad;
			Bad.mRules.mPreprocessRules.push_back(MakeArdaGraphRule<FArdaOrderPreprocessRule>(NB, NA, true));
			ASSERT_TRUE(Next.SetOptions(Bad) && Next.Commit());
			EXPECT_FALSE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mRevision, Rev);
			ASSERT_TRUE(Graph.DiscardPendingEdits());
		}

		// Default culling, optional rule omission, stable ordering, custom order policies, and workspace budget.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto C = RuleCopyOp(Edit, {}, "c"), P = RuleCopyOp(Edit, {false}, "p"),
			           D = RuleCopyOp(Edit, {false}, "d");
			ASSERT_TRUE(Edit.Order(P, C) && Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder,
			    (eastl::vector<FArdaGraphNodeHandle>{P.GetHandle(), C.GetHandle()}));
			EXPECT_EQ(Graph.GetCompileResult().mCulledNodes, (eastl::vector<FArdaGraphNodeHandle>{D.GetHandle()}));
		}
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Z = RuleCopyOp(Edit, {}, "z"), A = RuleCopyOp(Edit, {}, "a"), M = RuleCopyOp(Edit, {false}, "m");
			ASSERT_TRUE(Edit.Order(Z, A));
			FArdaInductorOptions O;
			ReplaceRule<FArdaCullUnreachableRule>(O, MakeArdaGraphRule<FArdaKeepAllNodesRule>());
			ReplaceRule<FArdaSearchOrderRule>(O, MakeArdaGraphRule<FArdaStableOrderRule>());
			ReplaceRule<FArdaAssignQueuesRule>(O, MakeArdaGraphRule<FArdaAssignQueuesRule>(false, false));
			ASSERT_TRUE(Edit.SetOptions(O) && Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder,
			    (eastl::vector<FArdaGraphNodeHandle>{M.GetHandle(), Z.GetHandle(), A.GetHandle()}));
			EXPECT_EQ(Graph.GetCompileResult().mQueues[0], EArdaRHIQueueType::Graphics);
		}
		for (auto Policy : {EArdaPolicyResult::Forward, EArdaPolicyResult::Reverse})
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			const auto A = RuleCopyOp(E, {}, "a"), B = RuleCopyOp(E, {}, "b");
			ASSERT_TRUE(E.SetOptions(CustomOrderOptions(Policy)) && E.Commit() && G.Compile());
			EXPECT_EQ(G.GetCompileResult().mExecutionOrder,
			    Policy == EArdaPolicyResult::Forward
			        ? (eastl::vector<FArdaGraphNodeHandle>{A.GetHandle(), B.GetHandle()})
			        : (eastl::vector<FArdaGraphNodeHandle>{B.GetHandle(), A.GetHandle()}));
		}

		// Invalid custom orders, rule exceptions at any position, missing data invariants, and budget overflow never publish.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Init(Graph);
			const auto A = RuleCopyOp(Init, {true, 4096}, "a"), B = RuleCopyOp(Init, {}, "b");
			ASSERT_TRUE(Init.Order(A, B) && Init.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mAllocatedBytes, 4096u);
			const auto Before = Graph.GetCompileResult();
			(void)Graph.Execute();
			for (auto Bad : {EArdaPolicyResult::Reverse,
			         EArdaPolicyResult::Duplicate,
			         EArdaPolicyResult::Foreign,
			         EArdaPolicyResult::Missing,
			         EArdaPolicyResult::Failure,
			         EArdaPolicyResult::Throw})
			{
				FArdaGraphEdit E(Graph);
				const auto NA = RuleCopyOp(E, {}, "a"), NB = RuleCopyOp(E, {}, "b");
				ASSERT_TRUE(E.Order(NA, NB) && E.SetOptions(CustomOrderOptions(Bad)) && E.Commit());
				EXPECT_FALSE(Graph.Compile());
				EXPECT_EQ(Graph.GetCompileResult().mRevision, Before.mRevision);
				ASSERT_TRUE(Graph.DiscardPendingEdits());
			}
			for (size_t Pos = 0; Pos <= FArdaInductorOptions{}.mRules.mCompileRules.size(); ++Pos)
			{
				for (bool bThrow : {false, true})
				{
					FArdaGraphEdit E(Graph);
					RuleCopyOp(E, {}, "n");
					FArdaInductorOptions O;
					O.mRules.mCompileRules.insert(O.mRules.mCompileRules.begin() + Pos,
					    MakeArdaGraphRule<FArdaFailureRule>(bThrow));
					ASSERT_TRUE(E.SetOptions(O) && E.Commit());
					EXPECT_FALSE(Graph.Compile());
					EXPECT_EQ(Graph.GetCompileResult().mRevision, Before.mRevision);
					ASSERT_TRUE(Graph.DiscardPendingEdits());
				}
			}
			// Exceeding VRAM budget fails compile.
			{
				FArdaGraphEdit E(Graph);
				RuleCopyOp(E, {true, 4096}, "ws");
				auto O = CustomOrderOptions(EArdaPolicyResult::Forward);
				O.mMaxVramBytes = 1024;
				ASSERT_TRUE(E.SetOptions(O) && E.Commit());
				EXPECT_FALSE(Graph.Compile());
				ASSERT_TRUE(Graph.DiscardPendingEdits());
			}
		}
		for (int Mode = 0; Mode < 3; ++Mode)
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			RuleCopyOp(E, {}, "n");
			FArdaInductorOptions O;
			auto& R = O.mRules.mCompileRules;
			R.erase(eastl::remove_if(R.begin(),
			            R.end(),
			            [&](const auto& Rule)
			            {
				            return Mode == 0 ? dynamic_cast<const FArdaPlanMemoryRule*>(Rule.get()) != nullptr
				                : Mode == 1  ? dynamic_cast<const FArdaFlattenDispatchesRule*>(Rule.get()) != nullptr
				                             : dynamic_cast<const FArdaFlattenGraphRule*>(Rule.get()) != nullptr;
			            }),
			    R.end());
			ASSERT_TRUE(E.SetOptions(O) && E.Commit());
			EXPECT_FALSE(G.Compile());
		}

		// Queue rule policies apply during search and final compilation; invalid policies keep prior schedule.
		{
			FArdaDependencyGraph Graph;
			uint32_t Invocations = 0;
			{
				FArdaGraphEdit E(Graph);
				ASSERT_TRUE(E.SetOptions(CustomQueueOptions(EArdaQueuePolicyResult::Graphics, &Invocations)));
				ASSERT_TRUE(RuleCopyOp(E, {}, "copy") && E.Commit() && Graph.Compile());
			}
			EXPECT_GT(Invocations, 1u);
			EXPECT_EQ(Graph.GetCompileResult().mQueues,
			    (eastl::vector<EArdaRHIQueueType>{EArdaRHIQueueType::Graphics}));
			const auto Before = Graph.GetCompileResult();
			(void)Graph.Execute();
			for (const auto Bad : {EArdaQueuePolicyResult::MissingQueue,
			         EArdaQueuePolicyResult::InvalidQueue,
			         EArdaQueuePolicyResult::ForeignNode,
			         EArdaQueuePolicyResult::Throw})
			{
				FArdaGraphEdit E(Graph);
				ASSERT_TRUE(E.SetOptions(CustomQueueOptions(Bad)) && RuleCopyOp(E, {}, "copy") && E.Commit());
				EXPECT_FALSE(Graph.Compile());
				EXPECT_EQ(Graph.GetCompileResult().mRevision, Before.mRevision);
				ASSERT_TRUE(Graph.DiscardPendingEdits());
			}
		}
	}

	TEST(ArdaInductorTransforms, MemoryReorderingForcedRecompileCacheInvalidationAndCrossQueueFences)
	{
		// Reordering + replanning reduces live storage.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc D;
			D.mByteSize = 1024;
			D.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			const auto A = AllocateBuffer(Edit, D, "A"), B = AllocateBuffer(Edit, D, "B");
			StorageOperation(Edit, {A.GetHandle(), true}, "a.write A");
			StorageOperation(Edit, {B.GetHandle(), true}, "b.write B");
			StorageOperation(Edit, {A.GetHandle(), false}, "c.read A");
			StorageOperation(Edit, {B.GetHandle(), false}, "d.read B");
			FArdaInductorOptions O;
			uint64_t Before = 0;
			O.mRules.mCompileRules = {MakeArdaGraphRule<FArdaFlattenGraphRule>(),
			    MakeArdaGraphRule<FArdaStableOrderRule>(),
			    MakeArdaGraphRule<FArdaPlanMemoryRule>(),
			    MakeArdaGraphRule<FArdaCaptureAllocationRule>(Before),
			    MakeArdaGraphRule<FArdaMinimizeMemoryRule>(128),
			    MakeArdaGraphRule<FArdaPlanMemoryRule>(true),
			    MakeArdaGraphRule<FArdaAssignQueuesRule>(),
			    MakeArdaGraphRule<FArdaBatchPipelinesRule>(),
			    MakeArdaGraphRule<FArdaMergeDrawInstancesRule>(),
			    MakeArdaGraphRule<FArdaFlattenDispatchesRule>(),
			    MakeArdaGraphRule<FArdaResolveFencesRule>()};
			ASSERT_TRUE(Edit.SetOptions(O) && Edit.Commit() && Graph.Compile());
			EXPECT_LT(Graph.GetCompileResult().mAllocatedBytes, Before);
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder[1], Graph.FindNode("c.read A"));
		}

		// Forced recompilation restarts from unprocessed construction; changing rule instances invalidates cache.
		{
			FArdaDependencyGraph Graph;
			FArdaInductorOptions First, Second;
			First.mRules.mPreprocessRules.push_back(MakeArdaGraphRule<FArdaIncreaseCostRule>(1));
			Second.mRules.mPreprocessRules.push_back(MakeArdaGraphRule<FArdaIncreaseCostRule>(2));
			uint32_t Frame = 0;
			for (const auto* Opts : {&First, &First, &Second})
			{
				FArdaGraphEdit E(Graph);
				ASSERT_TRUE(E.SetOptions(*Opts) && RuleCopyOp(E, {}, "node") && E.Commit() && Graph.Compile());
				EXPECT_EQ(Graph.GetNodeDescription(Graph.FindNode("node")).mEstimatedCost, Frame++ < 2 ? 2u : 3u);
				(void)Graph.Execute();
			}
			EXPECT_EQ(Graph.GetRevisionStats().mCompileCount, 2u);
			EXPECT_EQ(Graph.GetRevisionStats().mCacheHitCount, 1u);
			ASSERT_TRUE(Graph.Compile(true));
			EXPECT_EQ(Graph.GetNodeDescription(Graph.FindNode("node")).mEstimatedCost, 3u);
		}

		// Cross-domain queue dispatches and fence invariant enforcement.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto A = RuleCopyOp(Edit, {}, "copy");
			const auto B = RuleComputeOp(Edit, {}, "compute");
			const auto C = RuleGraphicsOp(Edit, {}, "graphics");
			ASSERT_TRUE(Edit.Order(A, B) && Edit.Order(B, C));
			FArdaInductorOptions O;
			O.mMinimumAsyncChain = 1;
			O.mMinimumAsyncSlack = 0;
			ASSERT_TRUE(Edit.SetOptions(O) && Edit.Commit() && Graph.Compile());
			const auto& R = Graph.GetCompileResult();
			ASSERT_EQ(R.mDispatches.size(), 3u);
			EXPECT_EQ(R.mQueueDispatches[GetArdaRHIQueueIndex(EArdaRHIQueueType::Copy)], (eastl::vector<uint32_t>{0}));
			EXPECT_EQ(R.mQueueDispatches[GetArdaRHIQueueIndex(EArdaRHIQueueType::Compute)],
			    (eastl::vector<uint32_t>{1}));
			EXPECT_EQ(R.mQueueDispatches[GetArdaRHIQueueIndex(EArdaRHIQueueType::Graphics)],
			    (eastl::vector<uint32_t>{2}));
			ASSERT_EQ(R.mFences.size(), 2u);
			const auto Rev = R.mRevision;
			(void)Graph.Execute();
			FArdaGraphEdit Bad(Graph);
			const auto NA = RuleCopyOp(Bad, {}, "c"), NB = RuleComputeOp(Bad, {}, "k"),
			           NC = RuleGraphicsOp(Bad, {}, "g");
			ASSERT_TRUE(Bad.Order(NA, NB) && Bad.Order(NB, NC));
			O.mRules.mCompileRules.push_back(MakeArdaGraphRule<FArdaClearFencesRule>());
			ASSERT_TRUE(Bad.SetOptions(O) && Bad.Commit());
			EXPECT_FALSE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mRevision, Rev);
			ASSERT_TRUE(Graph.DiscardPendingEdits());
		}
	}

	// ================================
	// Readback completions & GPU timing telemetry
	// ================================

	TEST(ArdaInductorCompletions, DrainOrderCancellationFailureAndTimingTelemetry)
	{
		// Pass-order publication on Drain().
		{
			FArdaInductorReadbackCompletions C;
			auto Dst = eastl::make_shared<eastl::vector<uint8_t>>(eastl::vector<uint8_t>{0});
			auto Later = C.Register(Dst, 9);
			auto Earlier = C.Register(Dst, 2);
			Later({{9}, {}});
			Earlier({{2}, {}});
			EXPECT_EQ(*Dst, (eastl::vector<uint8_t>{0}));
			ASSERT_TRUE(C.Drain({}));
			EXPECT_EQ(*Dst, (eastl::vector<uint8_t>{9}));
		}

		// Unsubmitted destruction cancels wait; missing callback fails Drain; callback failure clears all outputs.
		{
			FArdaInductorReadbackCompletions C;
			auto Dst = eastl::make_shared<eastl::vector<uint8_t>>(eastl::vector<uint8_t>{99});
			{
				auto Dropped = C.Register(Dst, 1);
			}
			EXPECT_EQ(C.Drain(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "fail")).mCode,
			    EArdaRHIResult::BackendFailure);
			EXPECT_TRUE(Dst->empty());
			{
				auto Dropped = C.Register(Dst, 0);
			}
			EXPECT_EQ(C.Drain({}).mCode, EArdaRHIResult::InvalidState);

			auto Good = eastl::make_shared<eastl::vector<uint8_t>>();
			auto Bad = eastl::make_shared<eastl::vector<uint8_t>>();
			C.Register(Good, 1)({{3, 4}, {}});
			C.Register(Bad, 2)({{}, FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "map failed")});
			EXPECT_EQ(C.Drain({}).mCode, EArdaRHIResult::BackendFailure);
			EXPECT_TRUE(Good->empty() && Bad->empty());
		}

		// Partial submission waits for in-flight callback before returning failure.
		{
			FArdaInductorReadbackCompletions C;
			auto Sub = eastl::make_shared<eastl::vector<uint8_t>>(eastl::vector<uint8_t>{1});
			auto Unsub = eastl::make_shared<eastl::vector<uint8_t>>(eastl::vector<uint8_t>{2});
			std::promise<void> GatePromise, StartedPromise;
			std::thread Worker(
			    [Cb = C.Register(Sub, 1), Gate = GatePromise.get_future()]() mutable
			    {
				    Gate.wait();
				    Cb({{7}, {}});
			    });
			{
				auto Discarded = C.Register(Unsub, 2);
			}
			auto Started = StartedPromise.get_future();
			auto Drain = std::async(std::launch::async,
			    [&]
			    {
				    StartedPromise.set_value();
				    return C.Drain(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "later"));
			    });
			Started.wait();
			EXPECT_EQ(Drain.wait_for(20ms), std::future_status::timeout);
			GatePromise.set_value();
			Worker.join();
			ASSERT_EQ(Drain.wait_for(1s), std::future_status::ready);
			EXPECT_EQ(Drain.get().mCode, EArdaRHIResult::BackendFailure);
			EXPECT_TRUE(Sub->empty() && Unsub->empty());
		}

		// Timing identity, finite EMA filtering, epoch bounds, and option validation.
		{
			FArdaInductorTimingAccumulator P;
			const FArdaGraphNodeHandle A(1, 1, 100), B(2, 1, 100), C(3, 1, 100), NewA(1, 2, 100), ForeignA(1, 1, 200);
			P.Add("batch", 0.001, {A, B});
			P.Add("batch", 0.007, {C});
			P.Add("renamed", 0.003, {A, B});
			P.Add("batch", 0.011, {NewA, B});
			P.Add("batch", 0.013, {ForeignA, B});
			P.Add("batch", 0.017);
			P.Add("bad", -1);
			P.Add("bad", std::numeric_limits<double>::quiet_NaN());
			EXPECT_EQ(P.Snapshot().size(), 5u);
			P.Clear();
			EXPECT_TRUE(P.Snapshot().empty());

			P.Configure(0.5, 2);
			const auto Epoch = P.GetEpoch();
			P.Add("n", .001, {A}, 1, EArdaRHIQueueType::Compute, Epoch);
			P.Add("n", .005, {A}, 2, EArdaRHIQueueType::Compute, Epoch);
			P.Add("n", .007, {A}, 3, EArdaRHIQueueType::Compute, Epoch);
			EXPECT_DOUBLE_EQ(P.Snapshot()[0].mGpuSeconds, .005);
			ASSERT_EQ(P.History().size(), 2u);
			EXPECT_EQ(P.History()[0].mFrameSequence, 2u);
			P.Clear();
			P.Add("stale", .5, {A}, 4, EArdaRHIQueueType::Compute, Epoch);
			EXPECT_TRUE(P.Snapshot().empty());

			FArdaDependencyGraph G;
			const auto CheckOpts = [&](const FArdaInductorOptions& Opts)
			{
				FArdaGraphEdit E(G);
				const auto S = E.SetOptions(Opts);
				EXPECT_TRUE(E.Cancel());
				return bool(S);
			};
			FArdaInductorOptions O;
			O.mbEnableGpuTiming = true;
			EXPECT_TRUE(CheckOpts(O));
			O.mGpuTimingEmaAlpha = 0;
			EXPECT_FALSE(CheckOpts(O));
			O.mGpuTimingEmaAlpha = std::numeric_limits<double>::quiet_NaN();
			EXPECT_FALSE(CheckOpts(O));
			O.mGpuTimingEmaAlpha = 1;
			O.mGpuTimingSampleInterval = 0;
			EXPECT_FALSE(CheckOpts(O));
		}
	}

	// ================================
	// Native compute resource binding contract
	// ================================

	TEST(ArdaNativeGraphContract, ValidatesDirectionIdentityBufferRangesTextureSubresourcesAndDomains)
	{
		const auto B1 = MakeContractBuf(), B2 = MakeContractBuf();
		const auto Read = DeclareNative(B1, EArdaDependencyAccess::Read);
		const auto Write = DeclareNative(B1, EArdaDependencyAccess::Write);
		EXPECT_TRUE(ValidateNativeOne({B1}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read, {Read}));
		EXPECT_FALSE(ValidateNativeOne({B1}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::Write, {Read}));
		EXPECT_FALSE(ValidateNativeOne({B1}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::ReadWrite, {Read}));
		EXPECT_TRUE(ValidateNativeOne({B1}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::Write, {Write}));
		EXPECT_FALSE(ValidateNativeOne({B1}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read, {Write}));
		EXPECT_FALSE(ValidateNativeOne({B2},
		    EArdaRHIResourceType::Buffer,
		    EArdaComputeAccess::Write,
		    {DeclareNative(B1, EArdaDependencyAccess::ReadWrite)}));
		EXPECT_FALSE(ValidateNativeOne({}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read, {}));
		EXPECT_TRUE(ValidateArdaInductorNativeBindings({}, {}, {}, EArdaInductorNativeBindingDomain::ExternalCompute));

		// Buffer range unions and split read/write coverage.
		auto Rw = DeclareNative(B1, EArdaDependencyAccess::ReadWrite);
		Rw.mAccess.mBufferRange = {64, 64};
		EXPECT_TRUE(
		    ValidateNativeOne({B1, {80, 16}}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::ReadWrite, {Rw}));
		EXPECT_FALSE(
		    ValidateNativeOne({B1, {32, 64}}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::ReadWrite, {Rw}));
		EXPECT_FALSE(
		    ValidateNativeOne({B1, {64, 65}}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::ReadWrite, {Rw}));
		auto R1 = Read, R2 = Read;
		R1.mAccess.mBufferRange = {0, 128};
		R2.mAccess.mBufferRange = {128, 128};
		EXPECT_TRUE(ValidateNativeOne({B1}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read, {R2, R1}));
		R2.mAccess.mBufferRange = {129, 127};
		EXPECT_FALSE(ValidateNativeOne({B1}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read, {R1, R2}));
		auto WPart = Write;
		WPart.mAccess.mBufferRange = {0, 128};
		EXPECT_TRUE(
		    ValidateNativeOne({B1}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::ReadWrite, {Read, Write}));
		EXPECT_FALSE(
		    ValidateNativeOne({B1}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::ReadWrite, {Read, WPart}));
		EXPECT_TRUE(ValidateNativeOne({B1, {0, 128}},
		    EArdaRHIResourceType::Buffer,
		    EArdaComputeAccess::ReadWrite,
		    {Read, WPart}));

		// Texture mip + full array slice coverage & graphics/compute shader binding domains.
		const auto Tex = MakeContractTex();
		auto TexAcc = DeclareNative(Tex, EArdaDependencyAccess::ReadWrite);
		TexAcc.mAccess.mTextureRange = {1, 1, 0, 4};
		EXPECT_TRUE(
		    ValidateNativeOne({Tex, {}, 1}, EArdaRHIResourceType::Texture, EArdaComputeAccess::Write, {TexAcc}));
		EXPECT_FALSE(
		    ValidateNativeOne({Tex, {}, 0}, EArdaRHIResourceType::Texture, EArdaComputeAccess::Write, {TexAcc}));
		TexAcc.mAccess.mTextureRange.mArraySliceCount = 2;
		EXPECT_FALSE(
		    ValidateNativeOne({Tex, {}, 1}, EArdaRHIResourceType::Texture, EArdaComputeAccess::Write, {TexAcc}));
		auto TexRem = TexAcc;
		TexRem.mAccess.mTextureRange.mBaseArraySlice = 2;
		EXPECT_TRUE(ValidateNativeOne({Tex, {}, 1},
		    EArdaRHIResourceType::Texture,
		    EArdaComputeAccess::Write,
		    {TexRem, TexAcc}));
		TexRem.mAccess.mTextureRange.mBasePlane = 1;
		EXPECT_FALSE(ValidateNativeOne({Tex, {}, 1},
		    EArdaRHIResourceType::Texture,
		    EArdaComputeAccess::Write,
		    {TexRem, TexAcc}));

		auto Srv = DeclareNative(B1, EArdaDependencyAccess::Read);
		Srv.mAccess.mState = EArdaRHIResourceState::ShaderResource;
		Srv.mAccess.mBufferRange = {0, 128};
		EXPECT_TRUE(ValidateNativeOne({B1, {32, 64}},
		    EArdaRHIResourceType::Buffer,
		    EArdaComputeAccess::Read,
		    {Srv},
		    EArdaInductorNativeBindingDomain::ComputeShader));
		EXPECT_FALSE(ValidateNativeOne({B1, {32, 64}}, EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read, {Srv}));
		auto Rt = DeclareNative(Tex, EArdaDependencyAccess::Write);
		Rt.mAccess.mState = EArdaRHIResourceState::RenderTarget;
		Rt.mAccess.mTextureRange = {1, 1, 0, 4};
		EXPECT_TRUE(ValidateNativeOne({Tex, {}, 1},
		    EArdaRHIResourceType::Texture,
		    EArdaComputeAccess::Write,
		    {Rt},
		    EArdaInductorNativeBindingDomain::GraphicsShader));
		EXPECT_FALSE(ValidateNativeOne({Tex, {}, 1},
		    EArdaRHIResourceType::Texture,
		    EArdaComputeAccess::Write,
		    {Rt},
		    EArdaInductorNativeBindingDomain::ComputeShader));
	}
}

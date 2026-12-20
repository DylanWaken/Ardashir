#include "ArdaBackend.h"
#include "ArdaGraphTestHelpers.h"
#include "ArdaTestBackend.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Inductor/Compiler/ArdaGraphRuleArchive.h"
#include "Inductor/Compiler/ArdaInductorCompilerInternal.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"

#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace arda::revision_tests
{
	using namespace arda;
	using namespace arda::graph_test_helpers;

	namespace
	{
		class FArdaEditRendezvous
		{
		public:
			explicit FArdaEditRendezvous(uint32_t Participants)
			    : mParticipants(Participants)
			{
			}

			bool Arrive()
			{
				std::unique_lock<std::mutex> Lock(mMutex);
				++mArrived;
				mCondition.notify_all();
				return mCondition.wait_for(Lock,
				    std::chrono::seconds(15),
				    [&]
				    {
					    return mArrived == mParticipants;
				    });
			}

		private:
			std::mutex mMutex;
			std::condition_variable mCondition;
			uint32_t mParticipants;
			uint32_t mArrived = 0;
		};

		FArdaRHIBufferDesc MakeBufDesc(uint64_t ByteSize = 16)
		{
			return MakeGraphBufferDesc(ByteSize, EArdaRHIBufferUsage::UnorderedAccess);
		}

		FArdaRHIBufferRef MakeFakeImportBuffer(const void* Identity)
		{
			return MakeFakeTestBuffer(16,
			    EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess,
			    Identity);
		}

		FArdaRHIStatus QueueUpload(FArdaDependencyGraph& Graph,
		    uint8_t Value,
		    uint64_t ByteSize = 16,
		    FArdaGraphBuffer* Resource = nullptr,
		    const eastl::string& Name = {},
		    const FArdaInductorOptions* Options = nullptr)
		{
			FArdaGraphEdit Edit(Graph);
			if (Options)
			{
				Edit.SetOptions(*Options);
			}
			const auto Buf = AllocateBuffer(Edit, MakeBufDesc(ByteSize), Name);
			Upload(Edit, Buf, eastl::vector<uint8_t>(static_cast<size_t>(ByteSize), Value));
			Edit.Keep(Buf);
			if (Resource)
			{
				*Resource = Buf;
			}
			return Edit.Commit();
		}

		void UnlockWithoutDevice(FArdaDependencyGraph& Graph)
		{
			EXPECT_FALSE(Graph.Execute().mStatus);
			EXPECT_FALSE(Graph.GetRevisionStats().mbEditQueueLocked);
		}

		FArdaGraphOperation WriteRevision(FArdaGraphEdit& Edit,
		    FArdaGraphBuffer Buf,
		    uint8_t Value,
		    const eastl::string& Name)
		{
			return Edit.Invoke<FArdaMemoryUploadBufferNode>(
			    FArdaMemoryUploadBufferParameters{Buf, eastl::vector<uint8_t>(16, Value)},
			    Name);
		}

		FArdaGraphBuffer CreateRevisionVar(FArdaDependencyGraph& Graph, const eastl::string& Name)
		{
			FArdaGraphEdit Edit(Graph);
			const auto Buf = AllocateBuffer(Edit, MakeBufDesc(), Name);
			Edit.Keep(Buf);
			EXPECT_TRUE(Edit.Commit());
			return Buf;
		}

		void ExpectBefore(const FArdaDependencyGraph& Graph, const eastl::string& Before, const eastl::string& After)
		{
			const auto L = Graph.FindNode(Before);
			const auto R = Graph.FindNode(After);
			ASSERT_TRUE(L && R);
			EXPECT_LT(Graph.GetTopology().TryGetNode(L)->mPayload.mAttachmentOrder,
			    Graph.GetTopology().TryGetNode(R)->mPayload.mAttachmentOrder);
			EXPECT_TRUE(Graph.GetTopology().IsReachable(L, R));
		}
	}

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaRevisionSubgraphParams)
		ARDA_NODE_BUFFER(mDestination, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
		ARDA_NODE_PARAMETER(uint8_t, mValue)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaRevisionSubgraphNode final
	    : TArdaNodeDefinition<FArdaRevisionSubgraphNode, FArdaRevisionSubgraphParams, EArdaNodeType::Subgraph>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.revision.subgraph", 1};
		}

		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Ctx, FArdaParameters& P)
		{
			return Ctx.Buffer(P.mDestination, "Destination", MakeBufDesc());
		}

		static FArdaRHIStatus Build(FArdaSubgraphContext& Ctx, const FArdaParameters& P)
		{
			const auto Dst = Ctx.GetBufferOutput();
			WriteRevision(Ctx.GetEdit(), Dst, P.mValue, "Leaf");
			return Ctx.DeclareOutput("Destination", Dst);
		}
	};

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaPersistentRevisionProbeParams)
		ARDA_NODE_BUFFER(mBuffer, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mValue, 0)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<eastl::vector<FArdaRHIBufferRef>>, mRecordedStorage)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaPersistentRevisionProbeNode final : TArdaNodeDefinition<FArdaPersistentRevisionProbeNode,
	                                                    FArdaPersistentRevisionProbeParams,
	                                                    EArdaNodeType::Compute>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.revision-persistent-storage", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			return FArdaDependencyKeyBuilder()
			    .Resource(P.mBuffer)
			    .Value(P.mValue)
			    .Value(reinterpret_cast<uintptr_t>(P.mRecordedStorage.get()))
			    .Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
		{
			FArdaDependencyNodeDesc D;
			D.mbSideEffect = true;
			return D;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Ctx,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			const auto Buf = Ctx.GetBuffer(P.mBuffer);
			if (!Buf)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Invalid retained buffer handle.");
			}
			P.mRecordedStorage->push_back(Buf);
			return Ctx.GetCommands().ClearBufferUInt(*Buf, P.mValue);
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaPersistentRevisionProbeNode, ProbeRevisionStorage);
	ARDA_DEFINE_GRAPH_NODE(FArdaPersistentRevisionProbeNode, ProbeRevisionStorage);

	class FArdaRevisionCompletionFaultRule final : public FArdaGraphPreprocessRule
	{
	public:
		inline static FArdaDependencyGraph::FArdaImpl* mGraph = nullptr;

		const char* GetName() const noexcept override
		{
			return "RevisionCompletionFault";
		}

		FArdaRHIStatus Apply(FArdaInductorGraph& Graph) const override
		{
			mGraph = &FArdaInductorGraphAccess::State(Graph);
			return {};
		}
	};

	// ================================
	// Revision Caching, Locking, Repair & Invalidation Tests
	// ================================

	TEST(ArdaGraphRevision, QueuingLockingCachingIdentityAndEviction)
	{
		// Queuing does not compile; Compile locks edits until execution attempt
		FArdaDependencyGraph G;
		ASSERT_TRUE(QueueUpload(G, 7));
		EXPECT_EQ(G.GetRevisionStats().mPendingEditCount, 1u);
		EXPECT_EQ(G.GetRevisionStats().mCompileCount, 0u);
		EXPECT_FALSE(G.Execute().mStatus);
		ASSERT_TRUE(G.Compile());
		const auto Rev1 = G.GetCompileResult().mRevision;
		const auto Hash1 = G.GetRevisionStats().mConstructionHash;
		EXPECT_TRUE(G.GetRevisionStats().mbEditQueueLocked);
		{
			FArdaGraphEdit Rejected(G);
			EXPECT_FALSE(Rejected.IsOpen() || Rejected.Commit());
		}
		UnlockWithoutDevice(G);

		// Identical fresh construction hits cache; alternating revisions retain both
		ASSERT_TRUE(QueueUpload(G, 7));
		ASSERT_TRUE(G.Compile());
		EXPECT_EQ(G.GetCompileResult().mRevision, Rev1);
		EXPECT_EQ(G.GetRevisionStats().mConstructionHash, Hash1);
		EXPECT_EQ(G.GetRevisionStats().mCacheHitCount, 1u);
		UnlockWithoutDevice(G);

		ASSERT_TRUE(QueueUpload(G, 23));
		ASSERT_TRUE(G.Compile());
		EXPECT_NE(G.GetCompileResult().mRevision, Rev1);
		UnlockWithoutDevice(G);

		ASSERT_TRUE(QueueUpload(G, 7));
		ASSERT_TRUE(G.Compile());
		EXPECT_EQ(G.GetCompileResult().mRevision, Rev1);
		EXPECT_EQ(G.GetRevisionStats().mCachedRevisionCount, 2u);
		UnlockWithoutDevice(G);

		// Descriptors, names, options, and edit ordering change construction identity
		ASSERT_TRUE(QueueUpload(G, 7, 32, nullptr, "named"));
		ASSERT_TRUE(G.Compile());
		const auto NamedHash = G.GetRevisionStats().mConstructionHash;
		UnlockWithoutDevice(G);
		auto Opt = G.GetOptions();
		Opt.mObjective = EArdaInductorObjective::Memory;
		ASSERT_TRUE(QueueUpload(G, 7, 32, nullptr, "named", &Opt));
		ASSERT_TRUE(G.Compile());
		EXPECT_NE(G.GetRevisionStats().mConstructionHash, NamedHash);
		UnlockWithoutDevice(G);

		// Force compile, manual invalidation & bounded eviction
		const auto BeforeForce = G.GetCompileResult().mRevision;
		ASSERT_TRUE(QueueUpload(G, 7, 32, nullptr, "named", &Opt));
		ASSERT_TRUE(G.Compile(true));
		EXPECT_NE(G.GetCompileResult().mRevision, BeforeForce);
		UnlockWithoutDevice(G);
		ASSERT_TRUE(G.InvalidatePersistentCache());
		EXPECT_EQ(G.GetRevisionStats().mCachedRevisionCount, 0u);

		FArdaDependencyGraph Bounded;
		ASSERT_TRUE(Bounded.SetRevisionCacheCapacity(1));
		for (const uint8_t V : {11, 23, 11})
		{
			ASSERT_TRUE(QueueUpload(Bounded, V));
			ASSERT_TRUE(Bounded.Compile());
			EXPECT_EQ(Bounded.GetRevisionStats().mCachedRevisionCount, 1u);
			UnlockWithoutDevice(Bounded);
		}
		EXPECT_EQ(Bounded.GetRevisionStats().mCompileCount, 3u);
		EXPECT_EQ(Bounded.GetRevisionStats().mCacheHitCount, 0u);
	}

	TEST(ArdaGraphRevision, CrossEditDependenciesFailureRepairDiscardAndInferredHandles)
	{
		// Multiple edits accumulate; abandoned edit preserves earlier edits
		FArdaDependencyGraph G;
		FArdaGraphBuffer Src;
		ASSERT_TRUE(QueueUpload(G, 31, 16, &Src));
		{
			FArdaGraphEdit Abandoned(G);
			ASSERT_TRUE(Clone(Abandoned, Src));
		}
		EXPECT_EQ(G.GetRevisionStats().mPendingEditCount, 1u);
		{
			FArdaGraphEdit E(G);
			const auto Dst = Clone(E, Src);
			ASSERT_TRUE(Dst);
			E.Keep(Dst);
			ASSERT_TRUE(E.Commit());
		}
		ASSERT_TRUE(G.Compile());
		EXPECT_EQ(G.GetCompileResult().mExecutionOrder.size(), 2u);
		const auto StableRev = G.GetCompileResult().mRevision;
		UnlockWithoutDevice(G);

		// Failed compile retains queue, can be repaired or discarded to restore persistent revision
		FArdaGraphBuffer Uninit;
		{
			FArdaGraphEdit E(G);
			Uninit = AllocateBuffer(E, MakeBufDesc());
			ASSERT_TRUE(Readback(E, Uninit) && E.Commit());
		}
		EXPECT_FALSE(G.Compile());
		ASSERT_TRUE(G.DiscardPendingEdits());
		EXPECT_EQ(G.GetCompileResult().mRevision, StableRev);
		EXPECT_EQ(G.FindResource(Uninit), nullptr);
		UnlockWithoutDevice(G);
		{
			FArdaGraphEdit E(G);
			Uninit = AllocateBuffer(E, MakeBufDesc());
			ASSERT_TRUE(Readback(E, Uninit) && E.Commit());
		}
		EXPECT_FALSE(G.Compile());
		{
			FArdaGraphEdit Repair(G);
			ASSERT_TRUE(Upload(Repair, Uninit, eastl::vector<uint8_t>(16, 13)) && Repair.Commit());
		}
		ASSERT_TRUE(G.Compile());
		EXPECT_EQ(G.GetCompileResult().mExecutionOrder.size(), 2u);
		UnlockWithoutDevice(G);

		// Inferred upload/clone outputs reuse persistent revision; stale & normalized handles rejected
		FArdaDependencyGraph Inf;
		uint64_t FirstHash = 0;
		FArdaDependencyResourceHandle Prev;
		for (uint32_t Frame = 0; Frame < 2; ++Frame)
		{
			FArdaGraphEdit E(Inf);
			const auto Up = UploadBuffer(E, {{}, eastl::vector<uint8_t>(16, uint8_t{37})});
			const auto Dst = Clone(E, Up.GetBuffer("Destination"));
			ASSERT_TRUE(Up && Dst);
			E.Keep(Dst);
			Prev = Dst.GetHandle();
			ASSERT_TRUE(E.Commit() && Inf.Compile());
			if (!Frame)
			{
				FirstHash = Inf.GetRevisionStats().mConstructionHash;
			}
			else
			{
				EXPECT_EQ(Inf.GetRevisionStats().mConstructionHash, FirstHash);
				EXPECT_EQ(Inf.GetRevisionStats().mCacheHitCount, 1u);
			}
			UnlockWithoutDevice(Inf);
		}
		for (const bool Norm : {false, true})
		{
			FArdaGraphEdit E(Inf);
			auto Stale = Norm ? FArdaDependencyResourceHandle{0, Prev.mIndex, 0}
			                  : FArdaDependencyResourceHandle{Prev.mGraph, Prev.mIndex, Prev.mGeneration + 1000};
			EXPECT_FALSE(E.UseBuffer(Stale));
			EXPECT_FALSE(E.Commit());
			ASSERT_TRUE(E.Cancel());
		}
	}

	// ================================
	// Explicit Resource Revision Ordering Tests
	// ================================

	TEST(ArdaGraphResourceRevision, LogicalVersionsAliasesCacheIdentitySubgraphsAndSerialization)
	{
		// Logical versions override commit order; equal versions keep commit/call order
		FArdaDependencyGraph G;
		const auto Buf = CreateRevisionVar(G, "Shared");
		{
			FArdaGraphEdit E(G);
			ASSERT_TRUE(E.SetResourceRevision(Buf, 9));
			WriteRevision(E, Buf, 9, "High");
			ASSERT_TRUE(E.Commit());
		}
		{
			FArdaGraphEdit E(G);
			ASSERT_TRUE(E.SetResourceRevision(Buf, 2));
			WriteRevision(E, Buf, 2, "LowA");
			WriteRevision(E, Buf, 2, "LowB");
			ASSERT_TRUE(E.Commit());
		}
		ASSERT_TRUE(G.Compile());
		ExpectBefore(G, "LowA", "LowB");
		ExpectBefore(G, "LowB", "High");

		// Stale & conflicting revisions in one edit rejected atomically
		FArdaDependencyGraph ValG;
		const auto Live = CreateRevisionVar(ValG, "Live");
		{
			FArdaGraphEdit E(ValG);
			ASSERT_TRUE(E.SetResourceRevision(Live, 1));
			EXPECT_TRUE(E.SetResourceRevision(Live, 1));
			EXPECT_FALSE(E.SetResourceRevision(Live, 2));
			EXPECT_FALSE(E.Commit());
		}
		EXPECT_FALSE(ValG.FindResource(Live)->mbRevisionOrdered);

		// Earlier import read precedes later writer
		uint32_t Storage = 0;
		auto Native = MakeFakeImportBuffer(&Storage);
		FArdaDependencyGraph ImpG;
		{
			FArdaGraphEdit E(ImpG);
			WriteRevision(E, BindBuffer(E, Native, "Imp", 20), 20, "Overwrite");
			ASSERT_TRUE(E.Commit());
		}
		{
			FArdaGraphEdit E(ImpG);
			const auto Out = AllocateBuffer(E, MakeBufDesc());
			E.Invoke<FArdaMemoryCopyBufferNode>(FArdaMemoryCopyBufferParameters{BindBuffer(E, Native, "Read", 10), Out},
			    "ReadInit");
			E.Keep(Out);
			ASSERT_TRUE(E.Commit());
		}
		ASSERT_TRUE(ImpG.Compile());
		ExpectBefore(ImpG, "ReadInit", "Overwrite");

		// Concurrent native aliases coalesce and sort across threads
		constexpr uint32_t Count = 16;
		FArdaDependencyGraph AliasG;
		FArdaEditRendezvous Ready(Count);
		std::atomic<uint32_t> Turn{Count};
		std::vector<std::thread> Threads;
		std::vector<FArdaRHIStatus> Statuses(Count);
		std::vector<FArdaGraphBuffer> Aliases(Count);
		for (uint32_t R = 0; R < Count; ++R)
		{
			Threads.emplace_back(
			    [&, R]
			    {
				    FArdaGraphEdit E(AliasG);
				    Aliases[R] = BindBuffer(E, MakeFakeImportBuffer(&Storage), "Import " + eastl::to_string(R), R);
				    WriteRevision(E, Aliases[R], uint8_t(R), "Write " + eastl::to_string(R));
				    E.Keep(Aliases[R]);
				    EXPECT_TRUE(Ready.Arrive());
				    while (Turn.load(std::memory_order_acquire) != R + 1)
				    {
					    std::this_thread::yield();
				    }
				    Statuses[R] = E.Commit();
				    Turn.fetch_sub(1, std::memory_order_release);
			    });
		}
		for (auto& T : Threads)
		{
			T.join();
		}
		for (uint32_t R = 0; R < Count; ++R)
		{
			ASSERT_TRUE(Statuses[R]);
			EXPECT_EQ(AliasG.FindResource(Aliases[R]), AliasG.FindResource(Aliases[0]));
		}
		ASSERT_TRUE(AliasG.Compile());
		for (uint32_t R = 1; R < Count; ++R)
		{
			ExpectBefore(AliasG, "Write " + eastl::to_string(R - 1), "Write " + eastl::to_string(R));
		}

		// Revision changes participate in persistent cache identity
		FArdaDependencyGraph CacheG;
		for (uint32_t Frame = 0; Frame < 3; ++Frame)
		{
			const auto B = CreateRevisionVar(CacheG, "Shared");
			for (const auto [Rev, Name] : {std::pair{Frame == 1 ? 1u : 9u, "First"}, std::pair{2u, "Second"}})
			{
				FArdaGraphEdit E(CacheG);
				ASSERT_TRUE(E.SetResourceRevision(B, Rev));
				WriteRevision(E, B, uint8_t(Rev), Name);
				ASSERT_TRUE(E.Commit());
			}
			ASSERT_TRUE(CacheG.Compile());
			ExpectBefore(CacheG, Frame == 1 ? "First" : "Second", Frame == 1 ? "Second" : "First");
			EXPECT_EQ(CacheG.GetRevisionStats().mCompileCount, Frame == 0 ? 1u : 2u);
			EXPECT_EQ(CacheG.GetRevisionStats().mCacheHitCount, Frame == 2 ? 1u : 0u);
			UnlockWithoutDevice(CacheG);
		}

		// Expanded subgraphs & serialization retain revision ordering across new edits
		FArdaDependencyGraph SubG;
		const auto SubB = CreateRevisionVar(SubG, "Shared");
		for (uint8_t Rev : {uint8_t(9), uint8_t(2)})
		{
			FArdaGraphEdit E(SubG);
			ASSERT_TRUE(E.SetResourceRevision(SubB, Rev));
			E.Invoke<FArdaRevisionSubgraphNode>(FArdaRevisionSubgraphParams{SubB, Rev},
			    "Version " + eastl::to_string(Rev));
			ASSERT_TRUE(E.Commit());
		}
		auto Prep = SubG.Preprocess();
		ASSERT_TRUE(Prep && Prep.mValue->IsPreprocessed());
		ExpectBefore(*Prep.mValue, "Version 2/Leaf", "Version 9/Leaf");
		auto Archive = Prep.mValue->Serialize();
		ASSERT_TRUE(Archive);
		auto Loaded = FArdaDependencyGraph::Deserialize(Archive.mValue);
		ASSERT_TRUE(Loaded && Loaded.mValue->IsPreprocessed());
		{
			FArdaGraphEdit E(*Loaded.mValue);
			const auto Shared = E.UseBuffer(E.GetGraph().FindResource("Shared"));
			ASSERT_TRUE(Shared && E.SetResourceRevision(Shared, 5));
			WriteRevision(E, Shared, 5, "Version 5");
			ASSERT_TRUE(E.Commit());
		}
		ASSERT_TRUE(Loaded.mValue->Compile());
		ExpectBefore(*Loaded.mValue, "Version 2/Leaf", "Version 5");
		ExpectBefore(*Loaded.mValue, "Version 5", "Version 9/Leaf");
	}

	TEST(ArdaGraphResourceRevision, ContradictoryVersionsAndExplicitOrderAreFatal)
	{
		FArdaDependencyGraph G1;
		const auto A = CreateRevisionVar(G1, "A");
		const auto B = CreateRevisionVar(G1, "B");
		for (uint32_t I = 0; I < 2; ++I)
		{
			FArdaGraphEdit E(G1);
			ASSERT_TRUE(E.SetResourceRevision(A, I) && E.SetResourceRevision(B, 1 - I));
			WriteRevision(E, A, uint8_t(I), "A " + eastl::to_string(I));
			WriteRevision(E, B, uint8_t(I), "B " + eastl::to_string(I));
			ASSERT_TRUE(E.Commit());
		}
		EXPECT_DEATH((void)G1.Compile(), "Resource revision ordering is impossible");

		FArdaDependencyGraph G2;
		const auto S = CreateRevisionVar(G2, "Shared");
		FArdaGraphOperation High;
		{
			FArdaGraphEdit E(G2);
			ASSERT_TRUE(E.SetResourceRevision(S, 9));
			High = WriteRevision(E, S, 9, "High");
			ASSERT_TRUE(E.Commit());
		}
		{
			FArdaGraphEdit E(G2);
			ASSERT_TRUE(E.SetResourceRevision(S, 2));
			const auto Low = WriteRevision(E, S, 2, "Low");
			ASSERT_TRUE(E.Order(High, Low) && E.Commit());
		}
		EXPECT_DEATH((void)G2.Compile(), "Resource revision ordering is impossible");
	}

	// ================================
	// Concurrent Edit Scope Tests
	// ================================

	TEST(ArdaGraphConcurrentEdit, SimultaneousScopesIsolationDeterministicHashAndConflicts)
	{
		// 8 simultaneous edit scopes commit all operations & isolate uncommitted nodes
		constexpr uint32_t ThreadsN = 8, Ops = 16;
		FArdaDependencyGraph G;
		FArdaEditRendezvous Ready(ThreadsN);
		std::vector<std::thread> Threads;
		std::vector<FArdaRHIStatus> Status(ThreadsN);
		for (uint32_t T = 0; T < ThreadsN; ++T)
		{
			Threads.emplace_back(
			    [&, T]
			    {
				    FArdaGraphEdit E(G);
				    if (T == 0)
				    {
					    auto Opt = E.GetGraph().GetOptions();
					    Opt.mSearchMode = EArdaInductorSearchMode::Greedy;
					    E.SetOptions(Opt);
				    }
				    for (uint32_t I = 0; I < Ops; ++I)
				    {
					    const auto B = AllocateBuffer(E, MakeBufDesc());
					    Upload(E, B, eastl::vector<uint8_t>(16, uint8_t(T)));
					    E.Keep(B);
				    }
				    EXPECT_TRUE(Ready.Arrive());
				    Status[T] = E.Commit();
			    });
		}
		for (auto& T : Threads)
		{
			T.join();
		}
		for (const auto& S : Status)
		{
			ASSERT_TRUE(S);
		}
		ASSERT_TRUE(G.Compile());
		EXPECT_EQ(G.GetCompileResult().mExecutionOrder.size(), ThreadsN * Ops);

		// Concurrent failure & cancellation stay isolated
		FArdaDependencyGraph IsoG;
		FArdaEditRendezvous IsoReady(4);
		std::vector<std::thread> IsoThreads;
		std::vector<FArdaRHIStatus> IsoStatus(4);
		for (uint32_t I = 0; I < 4; ++I)
		{
			IsoThreads.emplace_back(
			    [&, I]
			    {
				    FArdaGraphEdit E(IsoG);
				    const auto B = AllocateBuffer(E, MakeBufDesc());
				    Upload(E, B, eastl::vector<uint8_t>(16, uint8_t(I)));
				    E.Keep(B);
				    if (I == 2)
				    {
					    E.ReportError(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Fail"));
				    }
				    EXPECT_TRUE(IsoReady.Arrive());
				    IsoStatus[I] = I == 3 ? E.Cancel() : E.Commit();
			    });
		}
		for (auto& T : IsoThreads)
		{
			T.join();
		}
		EXPECT_TRUE(IsoStatus[0] && IsoStatus[1] && !IsoStatus[2] && IsoStatus[3]);
		ASSERT_TRUE(IsoG.Compile());
		EXPECT_EQ(IsoG.GetCompileResult().mExecutionOrder.size(), 2u);

		// Fixed commit order produces identical hash for overlapping vs serial recording
		FArdaDependencyGraph DetG;
		uint64_t Hash = 0;
		for (uint32_t Frame = 0; Frame < 2; ++Frame)
		{
			FArdaEditRendezvous DetReady(2);
			std::atomic<uint32_t> Turn{0};
			std::vector<std::thread> DT;
			std::vector<FArdaRHIStatus> DS(2);
			for (uint32_t I = 0; I < 2; ++I)
			{
				DT.emplace_back(
				    [&, I]
				    {
					    if (Frame == 1)
					    {
						    while (Turn.load(std::memory_order_acquire) != I)
						    {
							    std::this_thread::yield();
						    }
					    }
					    FArdaGraphEdit E(DetG);
					    const auto B = AllocateBuffer(E, MakeBufDesc());
					    Upload(E, B, eastl::vector<uint8_t>(16, uint8_t(I)));
					    E.Keep(Clone(E, B));
					    if (Frame == 0)
					    {
						    EXPECT_TRUE(DetReady.Arrive());
					    }
					    while (Turn.load(std::memory_order_acquire) != I)
					    {
						    std::this_thread::yield();
					    }
					    DS[I] = E.Commit();
					    Turn.fetch_add(1, std::memory_order_release);
				    });
			}
			for (auto& T : DT)
			{
				T.join();
			}
			ASSERT_TRUE(DS[0] && DS[1] && DetG.Compile());
			if (!Frame)
			{
				Hash = DetG.GetRevisionStats().mConstructionHash;
			}
			else
			{
				EXPECT_EQ(DetG.GetRevisionStats().mConstructionHash, Hash);
				EXPECT_EQ(DetG.GetRevisionStats().mCacheHitCount, 1u);
			}
			UnlockWithoutDevice(DetG);
		}

		// Compile cannot race open edit, and conflicting names/options reject one edit atomically
		FArdaDependencyGraph RaceG;
		FArdaEditRendezvous OpenR(2), CheckedR(2);
		FArdaRHIStatus Committed;
		std::thread Worker(
		    [&]
		    {
			    FArdaGraphEdit E(RaceG);
			    const auto B = AllocateBuffer(E, MakeBufDesc());
			    Upload(E, B, eastl::vector<uint8_t>(16, 7));
			    E.Keep(B);
			    EXPECT_TRUE(OpenR.Arrive() && CheckedR.Arrive());
			    Committed = E.Commit();
		    });
		EXPECT_TRUE(OpenR.Arrive());
		EXPECT_TRUE(RaceG.IsEditing());
		EXPECT_FALSE(RaceG.Compile());
		EXPECT_FALSE(RaceG.DiscardPendingEdits());
		EXPECT_TRUE(CheckedR.Arrive());
		Worker.join();
		ASSERT_TRUE(Committed && RaceG.Compile());

		for (bool bOpt : {false, true})
		{
			FArdaDependencyGraph ConfG;
			FArdaEditRendezvous ConfReady(2);
			std::vector<std::thread> CT;
			std::vector<FArdaRHIStatus> CS(2);
			for (uint32_t I = 0; I < 2; ++I)
			{
				CT.emplace_back(
				    [&, I]
				    {
					    FArdaGraphEdit E(ConfG);
					    const auto B = AllocateBuffer(E, MakeBufDesc(), bOpt ? "" : "shared-name");
					    Upload(E, B, eastl::vector<uint8_t>(16, uint8_t(I)));
					    E.Keep(B);
					    if (bOpt)
					    {
						    auto Opt = E.GetGraph().GetOptions();
						    Opt.mFramesInFlight = I + 1;
						    E.SetOptions(Opt);
					    }
					    EXPECT_TRUE(ConfReady.Arrive());
					    CS[I] = E.Commit();
				    });
			}
			for (auto& T : CT)
			{
				T.join();
			}
			EXPECT_NE(bool(CS[0]), bool(CS[1]));
			ASSERT_TRUE(ConfG.Compile());
		}
	}

	// ================================
	// GPU Revision Replay, Persistent Storage & Recovery Tests
	// ================================

	class FArdaGraphRevisionGpu : public FArdaTestBackendFixture
	{
	protected:
		void TearDown() override
		{
			FArdaRevisionCompletionFaultRule::mGraph = nullptr;
			FArdaTestBackendFixture::TearDown();
		}

		static FArdaRHIStatus QueueReadback(FArdaDependencyGraph& G,
		    uint8_t Value,
		    const eastl::shared_ptr<eastl::vector<uint8_t>>& Dst)
		{
			FArdaGraphEdit E(G);
			const auto Src = AllocateBuffer(E, MakeBufDesc());
			Upload(E, Src, eastl::vector<uint8_t>(16, Value));
			ReadbackBuffer(E, {Clone(E, Src), Dst});
			return E.Commit();
		}
	};

	TEST_P(FArdaGraphRevisionGpu, AlternatingRevisionsDestructionTicketsAndImportedIdentity)
	{
		// Destruction retires submitted readbacks even while compile result is retained
		FArdaInductorCompileResult Retained;
		auto RetBytes = eastl::make_shared<eastl::vector<uint8_t>>();
		{
			FArdaDependencyGraph G(mDevice);
			ASSERT_TRUE(QueueReadback(G, 47, RetBytes) && G.Compile());
			Retained = G.GetCompileResult();
			ASSERT_TRUE(G.Submit());
			EXPECT_TRUE(RetBytes->empty());
		}
		EXPECT_EQ(*RetBytes, eastl::vector<uint8_t>(16, 47));
		EXPECT_FALSE(Retained.mExecutionOrder.empty());

		// Alternating revisions reuse compiled work & keep old tickets valid; changed readback dest recompiles
		FArdaDependencyGraph G(mDevice);
		auto B1 = eastl::make_shared<eastl::vector<uint8_t>>();
		auto B2 = eastl::make_shared<eastl::vector<uint8_t>>();
		ASSERT_TRUE(QueueReadback(G, 17, B1) && G.Compile());
		const auto Rev1 = G.GetCompileResult().mRevision;
		const auto S1 = G.Submit();
		ASSERT_TRUE(S1);
		ASSERT_TRUE(QueueReadback(G, 29, B2) && G.Compile());
		const auto S2 = G.Submit();
		ASSERT_TRUE(S2);
		ASSERT_TRUE(G.Wait(S1.mValue).mStatus && G.Wait(S2.mValue).mStatus);
		EXPECT_EQ(*B1, eastl::vector<uint8_t>(16, 17));
		EXPECT_EQ(*B2, eastl::vector<uint8_t>(16, 29));
		ASSERT_TRUE(QueueReadback(G, 17, B1) && G.Compile());
		EXPECT_EQ(G.GetCompileResult().mRevision, Rev1);
		B1->clear();
		ASSERT_TRUE(G.Execute().mStatus);
		EXPECT_EQ(*B1, eastl::vector<uint8_t>(16, 17));
		EXPECT_TRUE(G.IsComplete(S1.mValue).mValue && G.IsComplete(S2.mValue).mValue);
		// Direct replay without new edit
		B1->clear();
		ASSERT_TRUE(G.Execute().mStatus);
		EXPECT_EQ(*B1, eastl::vector<uint8_t>(16, 17));

		// Imported native storage is part of revision identity
		const auto N1 = mDevice->CreateBuffer(MakeBufDesc());
		const auto N2 = mDevice->CreateBuffer(MakeBufDesc());
		ASSERT_TRUE(N1 && N2);
		FArdaDependencyGraph ImpG(mDevice);
		auto ImpBytes = eastl::make_shared<eastl::vector<uint8_t>>();
		uint64_t FirstRev = 0;
		for (uint32_t Frame = 0; Frame < 3; ++Frame)
		{
			FArdaGraphEdit E(ImpG);
			const auto B = BindBuffer(E, Frame == 1 ? N2.mValue : N1.mValue, "Frame buffer");
			Upload(E, B, eastl::vector<uint8_t>(16, 41));
			ReadbackBuffer(E, {B, ImpBytes});
			ASSERT_TRUE(E.Commit() && ImpG.Compile());
			if (Frame == 0)
			{
				FirstRev = ImpG.GetCompileResult().mRevision;
			}
			else if (Frame == 1)
			{
				EXPECT_NE(ImpG.GetCompileResult().mRevision, FirstRev);
			}
			else
			{
				EXPECT_EQ(ImpG.GetCompileResult().mRevision, FirstRev);
			}
			ImpBytes->clear();
			ASSERT_TRUE(ImpG.Execute().mStatus);
			EXPECT_EQ(*ImpBytes, eastl::vector<uint8_t>(16, 41));
		}
	}

	TEST_P(FArdaGraphRevisionGpu, PersistentStorageReplayForcedRecompileFaultRecoveryAndConcurrentEdits)
	{
		// Persistent storage restored on cached replay and retained across forced recompile
		FArdaDependencyGraph G(mDevice);
		auto Storage = eastl::make_shared<eastl::vector<FArdaRHIBufferRef>>();
		for (const uint32_t Val : {11u, 29u, 11u})
		{
			FArdaGraphEdit E(G);
			const auto Buf = AllocateBuffer(E, MakeBufDesc(), "persistent", EArdaGraphResourceLifetime::Persistent);
			ASSERT_TRUE(ProbeRevisionStorage(E, {Buf, Val, Storage}, "writer") && E.Commit() && G.Compile() &&
			    G.Execute().mStatus);
		}
		ASSERT_EQ(Storage->size(), 3u);
		EXPECT_NE((*Storage)[0], (*Storage)[1]);
		EXPECT_EQ((*Storage)[2], (*Storage)[0]);
		ASSERT_TRUE(G.Compile(true) && G.Execute().mStatus);
		EXPECT_EQ((*Storage)[3], (*Storage)[0]);

		// Recompile recovers older failed slot after latest frame succeeded
		FArdaDependencyGraph FaultG(mDevice);
		{
			FArdaGraphEdit E(FaultG);
			FArdaInductorOptions Opt;
			Opt.mFramesInFlight = 2;
			Opt.mRules.mPreprocessRules.push_back(MakeArdaGraphRule<FArdaRevisionCompletionFaultRule>());
			ASSERT_TRUE(E.SetOptions(Opt));
			const auto Up = UploadBuffer(E, {{}, eastl::vector<uint8_t>(16, uint8_t{53})});
			E.Keep(Up.GetBuffer());
			ASSERT_TRUE(E.Commit());
		}
		ASSERT_TRUE(FaultG.Compile());
		const auto S1 = FaultG.Submit();
		const auto S2 = FaultG.Submit();
		ASSERT_TRUE(S1 && S2);
		auto* Rev = FArdaRevisionCompletionFaultRule::mGraph;
		ASSERT_NE(Rev, nullptr);
		auto FailCb = Rev->mCompile.mExecution->mRuntime->mFrames[0]->mActive->mReadbackCompletions.Register(
		    eastl::make_shared<eastl::vector<uint8_t>>(),
		    0);
		FailCb({{}, FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Injected readback failure.")});
		EXPECT_FALSE(FaultG.Wait(S1.mValue).mStatus);
		ASSERT_TRUE(FaultG.Wait(S2.mValue).mStatus);
		EXPECT_FALSE(FaultG.Submit());
		ASSERT_TRUE(FaultG.Compile() && FaultG.Execute().mStatus);

		// Concurrent GPU edits remap resources & reuse revision; duplicate external imports reject one edit
		constexpr uint32_t TC = 4;
		FArdaDependencyGraph ConcG(mDevice);
		std::vector<eastl::shared_ptr<eastl::vector<uint8_t>>> Readbacks(TC);
		for (auto& B : Readbacks)
		{
			B = eastl::make_shared<eastl::vector<uint8_t>>();
		}
		for (uint32_t Frame = 0; Frame < 2; ++Frame)
		{
			std::atomic<uint32_t> Ready{0}, Turn{0};
			std::vector<std::thread> Threads;
			std::vector<FArdaRHIStatus> Status(TC);
			for (uint32_t I = 0; I < TC; ++I)
			{
				Readbacks[I]->clear();
				Threads.emplace_back(
				    [&, I]
				    {
					    FArdaGraphEdit E(ConcG);
					    const auto Buf = AllocateBuffer(E, MakeBufDesc());
					    Upload(E, Buf, eastl::vector<uint8_t>(16, uint8_t(20 + I)));
					    ReadbackBuffer(E, {Clone(E, Buf), Readbacks[I]});
					    Ready.fetch_add(1, std::memory_order_release);
					    while (Ready.load(std::memory_order_acquire) != TC || Turn.load(std::memory_order_acquire) != I)
					    {
						    std::this_thread::yield();
					    }
					    Status[I] = E.Commit();
					    Turn.fetch_add(1, std::memory_order_release);
				    });
			}
			for (auto& T : Threads)
			{
				T.join();
			}
			for (const auto& S : Status)
			{
				ASSERT_TRUE(S);
			}
			ASSERT_TRUE(ConcG.Compile() && ConcG.Execute().mStatus);
			for (uint32_t I = 0; I < TC; ++I)
			{
				EXPECT_EQ(*Readbacks[I], eastl::vector<uint8_t>(16, uint8_t(20 + I)));
			}
		}
		EXPECT_EQ(ConcG.GetRevisionStats().mCompileCount, 1u);
		EXPECT_EQ(ConcG.GetRevisionStats().mCacheHitCount, 1u);

		const auto DupBuf = mDevice->CreateBuffer(MakeBufDesc());
		ASSERT_TRUE(DupBuf);
		FArdaDependencyGraph DupG(mDevice);
		std::atomic<uint32_t> DupReady{0};
		std::vector<std::thread> DupThreads;
		std::vector<FArdaRHIStatus> DupStatus(2);
		for (uint32_t I = 0; I < 2; ++I)
		{
			DupThreads.emplace_back(
			    [&, I]
			    {
				    FArdaGraphEdit E(DupG);
				    const auto Imp = BindBuffer(E, DupBuf.mValue, "External");
				    Upload(E, Imp, eastl::vector<uint8_t>(16, uint8_t(I)));
				    E.Keep(Imp);
				    DupReady.fetch_add(1, std::memory_order_release);
				    while (DupReady.load(std::memory_order_acquire) != 2)
				    {
					    std::this_thread::yield();
				    }
				    DupStatus[I] = E.Commit();
			    });
		}
		for (auto& T : DupThreads)
		{
			T.join();
		}
		EXPECT_NE(bool(DupStatus[0]), bool(DupStatus[1]));
		ASSERT_TRUE(DupG.Compile() && DupG.Execute().mStatus);
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaGraphRevisionGpu);
}

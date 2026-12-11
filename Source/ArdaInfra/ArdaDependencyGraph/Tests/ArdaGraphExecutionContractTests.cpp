#include "ArdaGraphTestHelpers.h"
#include "ArdaTestBackend.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Inductor/Compiler/ArdaInductor.h"
#include "Inductor/Preprocess/ArdaPreprocessor.h"
#include "Inductor/Rules/ArdaGraphRule.h"

#include <gtest/gtest.h>
#include <cstring>
#include <functional>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace arda::execution_contract_tests
{
	// ================================
	// Compile-time Public Facade Boundary Guards
	// ================================

#define ARDA_EXPECT_PRIVATE_GRAPH_METHOD(Trait, Expression)                                                            \
	template <class Graph, class = void>                                                                               \
	struct Trait : std::false_type                                                                                     \
	{                                                                                                                  \
	};                                                                                                                 \
	template <class Graph>                                                                                             \
	struct Trait<Graph, std::void_t<decltype(Expression)>> : std::true_type                                            \
	{                                                                                                                  \
	};                                                                                                                 \
	static_assert(!Trait<FArdaDependencyGraph>::value, "Graph edits must use the operations facade.")

	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicBeginEdit, std::declval<Graph&>().BeginGraphEdit(false));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicEndEdit, std::declval<Graph&>().EndGraphEdit());
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicCancelEdit, std::declval<Graph&>().CancelGraphEdit());
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicSetOptions,
	    std::declval<Graph&>().SetOptions(FArdaInductorOptions{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicCreateResource,
	    std::declval<Graph&>().CreateResource(FArdaDependencyResourceDesc{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicCreateBuffer,
	    std::declval<Graph&>().CreateBuffer(eastl::string{}, FArdaRHIBufferDesc{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicCreateTexture,
	    std::declval<Graph&>().CreateTexture(eastl::string{}, FArdaRHITextureDesc{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicImportBuffer,
	    std::declval<Graph&>().ImportBuffer(eastl::string{}, FArdaRHIBufferRef{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicImportTexture,
	    std::declval<Graph&>().ImportTexture(eastl::string{}, FArdaRHITextureRef{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicImportAS,
	    std::declval<Graph&>().ImportAccelerationStructure(eastl::string{}, FArdaRHIAccelStructRef{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicMarkOutput,
	    std::declval<Graph&>().MarkOutput(FArdaDependencyResourceHandle{}, true));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicAddDependency,
	    std::declval<Graph&>().AddDependency(FArdaGraphNodeHandle{}, FArdaGraphNodeHandle{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicRemoveDependency,
	    std::declval<Graph&>().RemoveDependency(FArdaGraphNodeHandle{}, FArdaGraphNodeHandle{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicRemoveNode,
	    std::declval<Graph&>().RemoveNode(FArdaGraphNodeHandle{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicTypedAttach,
	    std::declval<Graph&>().template AttachOrFind<FArdaMemoryUploadBufferNode>(eastl::string{},
	        FArdaMemoryUploadBufferParameters{}));
	ARDA_EXPECT_PRIVATE_GRAPH_METHOD(TArdaHasPublicRegAttach,
	    std::declval<Graph&>().AttachOrFind(eastl::string{}, eastl::string{}, FArdaMemoryUploadBufferParameters{}));
#undef ARDA_EXPECT_PRIVATE_GRAPH_METHOD

	template <class Node, class = void>
	struct TArdaHasPublicNodeAttach : std::false_type
	{
	};

	template <class Node>
	struct TArdaHasPublicNodeAttach<Node,
	    std::void_t<decltype(Node::
	            Attach(std::declval<FArdaDependencyGraph&>(), eastl::string{}, typename Node::FArdaParameters{}))>>
	    : std::true_type
	{
	};

	static_assert(!TArdaHasPublicNodeAttach<FArdaMemoryUploadBufferNode>::value);
	static_assert(!std::is_constructible_v<FArdaGraphEdit, FArdaDependencyGraph&, bool>);
	static_assert(
	    std::is_const_v<std::remove_reference_t<decltype(std::declval<FArdaDependencyGraph&>().GetTopology())>>);

	namespace
	{
		uint32_t ExecutionInstances = 0;

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaPrepBoundaryParams)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbRejectInstance, false)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaPrepBoundaryNode final
		    : TArdaNodeDefinition<FArdaPrepBoundaryNode, FArdaPrepBoundaryParams, EArdaNodeType::Compute>
		{
			struct FArdaInstanceState
			{
				uint32_t mIdentity = 0;
			};

			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.prepare.execution-boundary", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
			{
				FArdaDependencyNodeDesc D;
				D.mbSideEffect = true;
				return D;
			}

			static TArdaRHIResult<eastl::shared_ptr<FArdaInstanceState>> CreateInstance(FArdaRHIDeviceRef,
			    const FArdaParameters& P,
			    const FArdaState&)
			{
				if (P.mbRejectInstance)
				{
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Rejected execution instance.")};
				}
				auto Inst = eastl::make_shared<FArdaInstanceState>();
				Inst->mIdentity = ++ExecutionInstances;
				return {eastl::move(Inst), {}};
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		class FArdaPrepCostRule final : public TArdaGraphPreprocessRule<FArdaPrepCostRule>
		{
		public:
			static const char* GetRuleName() noexcept
			{
				return "test.prepare.cost-rule";
			}

			FArdaRHIStatus Preprocess(FArdaInductorGraph& Graph) const
			{
				for (const auto Node : Graph.GetTopology().GetNodes())
				{
					Graph.GetNodeDescription(Node).mEstimatedCost = 27;
				}
				return {};
			}
		};

		class FArdaDirectCompileRule final : public FArdaGraphCompileRule
		{
		public:
			explicit FArdaDirectCompileRule(std::function<FArdaRHIStatus()> Cb)
			    : mCallback(std::move(Cb))
			{
			}

			const char* GetName() const noexcept override
			{
				return "DirectExecutionTest";
			}

			FArdaRHIStatus Apply(const FArdaInductorGraph&, FArdaInductorCompileResult&) const override
			{
				return mCallback();
			}

		private:
			std::function<FArdaRHIStatus()> mCallback;
		};

		FArdaRHIBufferDesc MakeBuf16()
		{
			return graph_test_helpers::MakeGraphBufferDesc(16, EArdaRHIBufferUsage::AutoDeduction);
		}
	}

	// ================================
	// Buffer Initializers
	// ================================

	TEST(ArdaGraphBufferInitializer, PrefixValueSemanticsSerializationAndValidation)
	{
		for (const uint64_t ReadBytes : {uint64_t(8), uint64_t(16)})
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			const auto Buf = AllocateInitializedBuffer(E, MakeBuf16(), eastl::vector<uint8_t>(8, 23));
			ASSERT_TRUE(Buf && Readback(E, Buf, 0, ReadBytes));
			const auto Committed = E.Commit();
			const auto Status = Committed ? G.Compile() : Committed;
			EXPECT_EQ(bool(Status), ReadBytes == 8);
		}

		// Value semantics & immutable byte sharing
		const FArdaGraphBufferInitializer Orig(eastl::vector<uint8_t>{0, 7, 0xff, 0});
		const auto Copy = Orig;
		EXPECT_EQ(Copy.GetData(), Orig.GetData());
		EXPECT_EQ(Copy, FArdaGraphBufferInitializer(eastl::vector<uint8_t>{0, 7, 0xff, 0}));
		EXPECT_NE(Copy, FArdaGraphBufferInitializer(eastl::vector<uint8_t>{0, 7, 0xff, 1}));
		EXPECT_TRUE(FArdaGraphBufferInitializer{}.IsEmpty());

		// Serialization round-trip
		FArdaDependencyGraph G;
		FArdaGraphEdit E(G);
		const eastl::vector<uint8_t> Bytes{0, 1, 0xff, 0, 42, 9, 7, 8};
		const auto Buf = AllocateInitializedBuffer(E, MakeBuf16(), Bytes, "constants");
		ASSERT_TRUE(Buf);
		E.Keep(Buf);
		ASSERT_TRUE(E.Commit());
		const auto Encoded = G.Serialize();
		ASSERT_TRUE(Encoded);
		const auto Decoded = FArdaDependencyGraph::Deserialize(Encoded.mValue);
		ASSERT_TRUE(Decoded);
		const auto* Res = Decoded.mValue->FindResource(Decoded.mValue->FindResource("constants"));
		ASSERT_NE(Res, nullptr);
		EXPECT_TRUE(Res->mbPersistent && !Res->IsExternal());
		ASSERT_EQ(Res->mBufferInitializer.GetSize(), Bytes.size());
		EXPECT_EQ(std::memcmp(Res->mBufferInitializer.GetData(), Bytes.data(), Bytes.size()), 0);
		EXPECT_EQ(Decoded.mValue->Serialize().mValue, Encoded.mValue);

		// Invalid empty, oversize, and CPU-visible initializers rejected
		for (uint32_t Case = 0; Case < 3; ++Case)
		{
			FArdaDependencyGraph BG;
			FArdaGraphEdit BE(BG);
			auto Desc = MakeBuf16();
			eastl::vector<uint8_t> BadBytes(Case == 0 ? 0 : Case == 1 ? 17 : 16, 1);
			if (Case == 2)
			{
				Desc.mCpuAccess = EArdaRHICpuAccess::Write;
			}
			EXPECT_FALSE(AllocateInitializedBuffer(BE, Desc, eastl::move(BadBytes)));
		}
	}

	// ================================
	// Facade Edit Scopes, Ordering & Lifetimes
	// ================================

	TEST(ArdaGraphFacadeBoundary, InitializersNamesOrderingAndScopedOptions)
	{
		// Initializer path + explicit names + duplicate-name rejection
		FArdaDependencyGraph G;
		{
			FArdaGraphEdit E(G);
			uint32_t Calls = 0;
			auto Init = [&](FArdaMemoryUploadBufferParameters& P)
			{
				++Calls;
				P.mBytes.assign(16, 29);
			};
			const auto A = UploadBuffer(E, Init, "first");
			const auto B = E.Invoke<FArdaMemoryUploadBufferNode>(Init, "second");
			ASSERT_TRUE(A && B && Calls == 2u);
			EXPECT_EQ(G.FindNode("first"), A.GetHandle());
			EXPECT_EQ(G.FindNode("second"), B.GetHandle());
			EXPECT_NE(A.GetBuffer().GetHandle(), B.GetBuffer().GetHandle());
			E.Keep(A.GetBuffer());
			E.Keep(B.GetBuffer());
			ASSERT_TRUE(E.Commit() && G.Compile());
			EXPECT_EQ(G.GetCompileResult().mExecutionOrder.size(), 2u);
		}
		{
			FArdaDependencyGraph DupG;
			FArdaGraphEdit E(DupG);
			ASSERT_TRUE(UploadBuffer(E, {{}, eastl::vector<uint8_t>(16, 29)}, "dup"));
			EXPECT_FALSE(UploadBuffer(E, {{}, eastl::vector<uint8_t>(16, 29)}, "dup"));
			EXPECT_FALSE(E.Commit());
			ASSERT_TRUE(E.Cancel());
			EXPECT_TRUE(DupG.GetTopology().GetNodes().empty());
		}

		// Failed initializer poisons edit and blocks later ops/options
		{
			FArdaDependencyGraph FailG;
			FArdaGraphEdit E(FailG);
			EXPECT_FALSE(UploadBuffer(E,
			    [](FArdaMemoryUploadBufferParameters&)
			    {
				    return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Rejected.");
			    }));
			uint32_t Calls = 0;
			EXPECT_FALSE(E.Invoke<FArdaMemoryUploadBufferNode>(
			    [&](FArdaMemoryUploadBufferParameters&)
			    {
				    ++Calls;
			    }));
			EXPECT_EQ(Calls, 0u);
			auto Opt = FailG.GetOptions();
			Opt.mObjective = EArdaInductorObjective::Memory;
			EXPECT_FALSE(E.SetOptions(Opt));
			EXPECT_FALSE(E.Commit());
			ASSERT_TRUE(E.Cancel());
		}

		// Cross-scope ordering succeeds; foreign & stale-frame ordering fails
		FArdaDependencyGraph OrdG, OtherG;
		FArdaGraphOperation Earlier;
		{
			FArdaGraphEdit E(OrdG);
			Earlier = UploadBuffer(E, {{}, eastl::vector<uint8_t>(16, 17)});
			E.Keep(Earlier.GetBuffer());
			ASSERT_TRUE(E.Commit());
		}
		{
			FArdaGraphEdit E(OrdG);
			const auto Later = UploadBuffer(E, {{}, eastl::vector<uint8_t>(16, 31)});
			E.Keep(Later.GetBuffer());
			ASSERT_TRUE(E.Order(Later, Earlier) && E.Commit() && OrdG.Compile());
			ASSERT_EQ(OrdG.GetCompileResult().mExecutionOrder.size(), 2u);
			EXPECT_EQ(OrdG.GetCompileResult().mExecutionOrder[0], Later.GetHandle());
			EXPECT_EQ(OrdG.GetCompileResult().mExecutionOrder[1], Earlier.GetHandle());
		}
		EXPECT_FALSE(OrdG.Execute().mStatus);
		{
			FArdaGraphEdit OE(OtherG);
			const auto Foreign = UploadBuffer(OE, {{}, eastl::vector<uint8_t>(16, 13)});
			FArdaGraphEdit E(OrdG);
			const auto Current = UploadBuffer(E, {{}, eastl::vector<uint8_t>(16, 23)});
			EXPECT_FALSE(E.Order(Foreign, Current));
			EXPECT_FALSE(E.Commit());
			ASSERT_TRUE(E.Cancel());
			FArdaGraphEdit E2(OrdG);
			const auto Current2 = UploadBuffer(E2, {{}, eastl::vector<uint8_t>(16, 23)});
			EXPECT_FALSE(E2.Order(Earlier, Current2));
			ASSERT_TRUE(E2.Cancel());
		}

		// Scoped lifetimes and options
		FArdaDependencyGraph LifeG;
		FArdaGraphEdit LE(LifeG);
		auto Opt = LifeG.GetOptions();
		Opt.mObjective = EArdaInductorObjective::Memory;
		ASSERT_TRUE(LE.SetOptions(Opt));
		const auto Temp = AllocateBuffer(LE, MakeBuf16());
		const auto PersB = AllocateBuffer(LE, MakeBuf16(), "hist", EArdaGraphResourceLifetime::Persistent);
		FArdaRHITextureDesc TDesc;
		TDesc.mWidth = TDesc.mHeight = 4;
		TDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
		const auto PersT = AllocateTexture(LE, TDesc, "hist-tex", EArdaGraphResourceLifetime::Persistent);
		ASSERT_TRUE(Temp && PersB && PersT);
		EXPECT_FALSE(LifeG.FindResource(Temp)->mbPersistent);
		EXPECT_TRUE(LifeG.FindResource(PersB)->mbPersistent && LifeG.FindResource(PersT)->mbPersistent);
		ASSERT_TRUE(Upload(LE, PersB, eastl::vector<uint8_t>(16, 41)));
		LE.Keep(PersB);
		ASSERT_TRUE(LE.Commit() && LifeG.Compile());
	}

	// ================================
	// Preprocess vs Compile Preparation Boundary
	// ================================

	TEST(ArdaGraphNodePreparation, PreprocessOwnsNoInstancesAndEditsInvalidatePreprocessedFlag)
	{
		ExecutionInstances = 0;
		FArdaDependencyGraph Source;
		{
			FArdaGraphEdit E(Source);
			FArdaInductorOptions Opt;
			Opt.mRules.mPreprocessRules.insert(Opt.mRules.mPreprocessRules.begin(),
			    MakeArdaGraphRule<FArdaPrepCostRule>());
			ASSERT_TRUE(E.SetOptions(Opt));
			const auto Op = FArdaPrepBoundaryNode::Invoke(E, FArdaPrepBoundaryParams{}, "work");
			ASSERT_TRUE(Op && E.Commit());
			auto Prep = FArdaPreprocessor::Preprocess(Source);
			ASSERT_TRUE(Prep);
			EXPECT_EQ(ExecutionInstances, 0u);
			EXPECT_EQ(Source.GetNodeDescription(Op.GetHandle()).mEstimatedCost, 1u);
			EXPECT_EQ(Prep.mValue->GetNodeDescription(Op.GetHandle()).mEstimatedCost, 27u);
			const auto C1 = FArdaInductor::Compile(*Prep.mValue);
			const auto C2 = FArdaInductor::Compile(*Prep.mValue);
			ASSERT_TRUE(C1 && C2);
			EXPECT_EQ(ExecutionInstances, 2u);
			EXPECT_NE(C1.mValue.mNodes.at(Op.GetHandle()).mParameters, C2.mValue.mNodes.at(Op.GetHandle()).mParameters);
			EXPECT_TRUE(Prep.mValue->GetCompileResult().mNodes.empty());
		}

		// Failed instance creation does not block preprocessing
		FArdaDependencyGraph FailSrc;
		{
			FArdaGraphEdit E(FailSrc);
			ASSERT_TRUE(FArdaPrepBoundaryNode::Invoke(E, FArdaPrepBoundaryParams{true}, "work") && E.Commit());
		}
		auto FailPrep = FArdaPreprocessor::Preprocess(FailSrc);
		ASSERT_TRUE(FailPrep);
		EXPECT_NE(FArdaInductor::Compile(*FailPrep.mValue).mStatus.mMessage.find("Rejected execution instance"),
		    eastl::string::npos);

		// Editing a preprocessed clone clears IsPreprocessed and keeps both nodes
		ASSERT_TRUE(Source.Compile());
		auto Cloned = Source.Preprocess();
		ASSERT_TRUE(Cloned);
		{
			FArdaGraphEdit E(*Cloned.mValue);
			ASSERT_TRUE(FArdaPrepBoundaryNode::Invoke(E, FArdaPrepBoundaryParams{}, "appended") && E.Commit());
		}
		EXPECT_FALSE(Cloned.mValue->IsPreprocessed());
		ASSERT_TRUE(Cloned.mValue->Compile());
		EXPECT_EQ(Cloned.mValue->GetCompileResult().mExecutionOrder.size(), 2u);
		EXPECT_EQ(Source.GetTopology().GetNodes().size(), 1u);
	}

	// ================================
	// Direct Execution (CPU + GPU)
	// ================================

	TEST(ArdaGraphDirectExecution, MultithreadedAuthoringCallingThreadCompileRepairAndDiagnostics)
	{
		// Independent threads publish edits before Compile
		FArdaDependencyGraph ThreadG;
		constexpr uint32_t Lanes = 8;
		std::vector<FArdaRHIStatus> Status(Lanes);
		std::vector<std::thread> Authors;
		for (uint32_t Lane = 0; Lane < Lanes; ++Lane)
		{
			Authors.emplace_back(
			    [&, Lane]
			    {
				    FArdaGraphEdit E(ThreadG);
				    for (uint32_t I = 0; I < 12; ++I)
				    {
					    auto Buf = AllocateBuffer(E, MakeBuf16());
					    Upload(E, Buf, eastl::vector<uint8_t>(16, static_cast<uint8_t>(Lane)));
					    E.Keep(Buf);
				    }
				    Status[Lane] = E.Commit();
			    });
		}
		for (auto& A : Authors)
		{
			A.join();
		}
		for (const auto& S : Status)
		{
			ASSERT_TRUE(S) << S.mMessage.c_str();
		}
		EXPECT_EQ(ThreadG.GetRevisionStats().mPendingEditCount, Lanes);
		ASSERT_TRUE(ThreadG.Compile());
		EXPECT_EQ(ThreadG.GetCompileResult().mExecutionOrder.size(), Lanes * 12u);

		// Compile runs on calling thread, retains construction on failure, and repairs in place
		FArdaDependencyGraph RepairG;
		bool bFail = true;
		std::thread::id CompileThread;
		FArdaInductorOptions Opt;
		Opt.mRules.mCompileRules.push_back(MakeArdaGraphRule<FArdaDirectCompileRule>(
		    [&]
		    {
			    CompileThread = std::this_thread::get_id();
			    return bFail ? FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Direct compile failure.")
			                 : FArdaRHIStatus{};
		    }));
		{
			FArdaGraphEdit E(RepairG);
			ASSERT_TRUE(E.SetOptions(Opt));
			const auto Buf = AllocateBuffer(E, MakeBuf16());
			Upload(E, Buf, eastl::vector<uint8_t>(16, 11));
			E.Keep(Buf);
			ASSERT_TRUE(E.Commit());
		}
		EXPECT_EQ(RepairG.Submit().mStatus.mCode, EArdaRHIResult::InvalidState);
		EXPECT_EQ(RepairG.Execute().mStatus.mCode, EArdaRHIResult::InvalidState);
		EXPECT_EQ(RepairG.Compile().mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(CompileThread, std::this_thread::get_id());
		EXPECT_FALSE(RepairG.GetRevisionStats().mbEditQueueLocked);
		bFail = false;
		ASSERT_TRUE(RepairG.Compile(true));
		EXPECT_TRUE(RepairG.GetRevisionStats().mbEditQueueLocked);
		EXPECT_FALSE(RepairG.Execute().mStatus);
		EXPECT_FALSE(RepairG.GetRevisionStats().mbEditQueueLocked);
		EXPECT_FALSE(RepairG.Submit().mStatus);
	}

	class FArdaGraphDirectExecutionGpuTests : public FArdaTestBackendFixture
	{
	};

	TEST_P(FArdaGraphDirectExecutionGpuTests, ConcurrentAndSequencedGraphsExecuteOnCallingThreads)
	{
		constexpr size_t Count = 4;
		std::vector<std::thread> Callers;
		std::vector<FArdaRHIStatus> Status(Count);
		std::vector<eastl::shared_ptr<eastl::vector<uint8_t>>> Outputs(Count);
		for (size_t I = 0; I < Count; ++I)
		{
			Callers.emplace_back(
			    [&, I]
			    {
				    FArdaDependencyGraph G(mDevice);
				    FArdaGraphEdit E(G);
				    FArdaRHIBufferDesc D;
				    D.mByteSize = 64;
				    auto Buf = AllocateBuffer(E, D);
				    Upload(E, Buf, eastl::vector<uint8_t>(64, static_cast<uint8_t>(I + 1)));
				    Outputs[I] = Readback(E, Buf);
				    Status[I] = E.Commit();
				    if (Status[I])
				    {
					    Status[I] = G.Compile();
				    }
				    if (Status[I])
				    {
					    Status[I] = G.Execute().mStatus;
				    }
			    });
		}
		for (auto& C : Callers)
		{
			C.join();
		}
		for (size_t I = 0; I < Count; ++I)
		{
			ASSERT_TRUE(Status[I]) << Status[I].mMessage.c_str();
			ASSERT_TRUE(Outputs[I]);
			EXPECT_EQ(*Outputs[I], eastl::vector<uint8_t>(64, static_cast<uint8_t>(I + 1)));
		}

		// Sequenced graphs sharing an external buffer
		FArdaRHIBufferDesc Desc;
		Desc.mByteSize = 64;
		Desc.mUsage = EArdaRHIBufferUsage::None;
		const auto Shared = mDevice->CreateBuffer(Desc);
		ASSERT_TRUE(Shared);
		FArdaDependencyGraph Prod(mDevice), Cons(mDevice);
		{
			FArdaGraphEdit E(Prod);
			const auto B = BindBuffer(E, Shared.mValue, "Shared output", 0);
			Upload(E, B, eastl::vector<uint8_t>(64, 117));
			E.Keep(B);
			ASSERT_TRUE(E.Commit());
		}
		eastl::shared_ptr<eastl::vector<uint8_t>> Out;
		{
			FArdaGraphEdit E(Cons);
			Out = Readback(E, BindBuffer(E, Shared.mValue, "Shared input", 1));
			ASSERT_TRUE(E.Commit());
		}
		ASSERT_TRUE(Prod.Compile() && Cons.Compile() && Prod.Execute().mStatus && Cons.Execute().mStatus);
		ASSERT_TRUE(Out);
		EXPECT_EQ(*Out, eastl::vector<uint8_t>(64, 117));
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaGraphDirectExecutionGpuTests);
}

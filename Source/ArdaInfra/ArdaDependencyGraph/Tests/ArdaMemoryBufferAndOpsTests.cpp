#include "ArdaBackend.h"
#include "ArdaGraphTestHelpers.h"
#include "ArdaTestBackend.h"
#include "Graph/DefaultNodes/ArdaDependencyGraphNodeLibrary.h"
#include "Graph/DefaultNodes/ArdaDependencyGraphNodes.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/Node/ArdaNodeDefinition.h"

#include <EASTL/algorithm.h>
#include <gtest/gtest.h>
#include <cstring>
#include <limits>

namespace arda::memory_buffer_ops_tests
{
	using namespace arda;
	using namespace arda::graph_test_helpers;

	namespace
	{
		FArdaRHIBufferDesc MakeOpBufferDesc(uint64_t ByteSize = 16,
		    EArdaRHIBufferUsage Usage = EArdaRHIBufferUsage::UnorderedAccess)
		{
			return MakeGraphBufferDesc(ByteSize, Usage);
		}

		FArdaRHITextureDesc MakeOpTextureDesc()
		{
			return MakeGraphTextureDesc(4, 4, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::RenderTarget);
		}

		FArdaGraphBuffer MakeBuf(FArdaGraphEdit& Edit,
		    const char* Name,
		    uint64_t ByteSize = 64,
		    EArdaRHIBufferUsage Usage = EArdaRHIBufferUsage::None)
		{
			return AllocTestBuffer(Edit, Name, ByteSize, Usage);
		}

		// Custom typed test nodes
		struct FArdaTypedClearNode
		    : TArdaNodeDefinition<FArdaTypedClearNode, FArdaMemoryClearBufferParameters, EArdaNodeType::Compute>
		{
			inline static uint32_t mPreparations = 0;
			inline static bool mbFailPreparation = false;

			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.typed-clear", 1};
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext& C,
			    const FArdaParameters& P,
			    const FArdaState& S,
			    FArdaInstanceState& I)
			{
				return FArdaMemoryClearBufferNode::Record(C, P, S, I);
			}

			static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef)
			{
				++mPreparations;
				return mbFailPreparation
				    ? TArdaRHIResult<eastl::shared_ptr<const FArdaState>>{{},
				          FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Node setup unavailable.")}
				    : TArdaRHIResult<eastl::shared_ptr<const FArdaState>>{eastl::make_shared<const FArdaState>(), {}};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaTypedClearNode, TypedClear);
		ARDA_DEFINE_GRAPH_NODE(FArdaTypedClearNode, TypedClear);

		struct FArdaTypedCopyNode
		    : TArdaNodeDefinition<FArdaTypedCopyNode, FArdaMemoryCopyBufferParameters, EArdaNodeType::Copy>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.typed-copy", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState& S)
			{
				return FArdaMemoryCopyBufferNode::Describe(P, S);
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext& C,
			    const FArdaParameters& P,
			    const FArdaState& S,
			    FArdaInstanceState& I)
			{
				return FArdaMemoryCopyBufferNode::Record(C, P, S, I);
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaTypedCopyNode, TypedCopy);
		ARDA_DEFINE_GRAPH_NODE(FArdaTypedCopyNode, TypedCopy);

		struct FArdaTypedFormatOutputNode
		    : TArdaNodeDefinition<FArdaTypedFormatOutputNode, FArdaMemoryClearBufferParameters, EArdaNodeType::Compute>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.typed-format-output", 1};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& Parameters)
			{
				auto Desc = MakeOpBufferDesc(256, EArdaRHIBufferUsage::UnorderedAccess);
				Desc.mFormat = EArdaRHIFormat::R32UInt;
				return Context.Buffer(Parameters.mDestination, "Destination", Desc);
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext& C,
			    const FArdaParameters& P,
			    const FArdaState& S,
			    FArdaInstanceState& I)
			{
				return FArdaMemoryClearBufferNode::Record(C, P, S, I);
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaTypedFormatOutputNode, TypedFormatOutput);
		ARDA_DEFINE_GRAPH_NODE(FArdaTypedFormatOutputNode, TypedFormatOutput);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaConfigurationParameters)
			ARDA_NODE_PARAMETER(eastl::shared_ptr<FArdaInductorPipelineConfiguration>, mConfiguration)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaConfigurationTestNode
		    : TArdaNodeDefinition<FArdaConfigurationTestNode, FArdaConfigurationParameters, EArdaNodeType::Compute>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"inductor.test.frozen-configuration", 1};
			}

			static eastl::string GetCanonicalKey(const FArdaConfigurationParameters& P)
			{
				return FArdaDependencyKeyBuilder{}.Value(P.mConfiguration->mKind).Build();
			}

			static FArdaDependencyNodeDesc Describe(const FArdaConfigurationParameters& P, const FArdaState&)
			{
				FArdaDependencyNodeDesc Desc;
				FArdaInductorPipelineContribution Stage;
				Stage.mConfiguration = P.mConfiguration;
				Desc.mPipelineStages.push_back(eastl::move(Stage));
				Desc.mPipelines.push_back({"", 0, P.mConfiguration->mKind, "", P.mConfiguration});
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

		ARDA_DECLARE_GRAPH_NODE(FArdaConfigurationTestNode, ConfigureTestPipeline);
		ARDA_DEFINE_GRAPH_NODE(FArdaConfigurationTestNode, ConfigureTestPipeline);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaOperationOutputParameters)
			ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mValue, 7)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbReject, false)
		ARDA_END_NODE_PARAMETER_STRUCT()

		class FArdaOperationOutputNode final
		    : public TArdaNodeDefinition<FArdaOperationOutputNode, FArdaOperationOutputParameters, EArdaNodeType::Copy>
		{
		public:
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.operation-facade-output", 1};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& Parameters)
			{
				return Context.Buffer(Parameters.mOutput, "Result", MakeOpBufferDesc());
			}

			static FArdaRHIStatus Validate(const FArdaParameters& Parameters)
			{
				return Parameters.mbReject
				    ? FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Operation rejected after output declaration.")
				    : FArdaRHIStatus{};
			}

			static eastl::string GetCanonicalKey(const FArdaParameters& Parameters)
			{
				return FArdaDependencyKeyBuilder{}.Resource(Parameters.mOutput).Value(Parameters.mValue).Build();
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaOperationOutputNode, EmitOperationOutput);
		ARDA_DEFINE_GRAPH_NODE(FArdaOperationOutputNode, EmitOperationOutput);
	}

	// ================================
	// Builtin node registration, typed output formats, sync & snapshot behavior
	// ================================

	TEST(ArdaDependencyGraphNodes, RegistrationTypedOutputsSyncOrderingAndPipelineSnapshots)
	{
		// Idempotent registration of all memory nodes without a device.
		ASSERT_TRUE(RegisterArdaMemoryNodes());
		ASSERT_TRUE(RegisterArdaMemoryNodes());
		auto& Registry = FArdaNodeRegistry::Get();
		for (const eastl::string& Name : {FArdaMemoryUploadBufferNode::GetMetadata().mName,
		         FArdaMemoryCopyBufferNode::GetMetadata().mName,
		         FArdaMemoryReadbackBufferNode::GetMetadata().mName,
		         FArdaMemoryClearBufferNode::GetMetadata().mName,
		         FArdaMemoryUploadTextureNode::GetMetadata().mName,
		         FArdaMemoryReadbackTextureNode::GetMetadata().mName,
		         FArdaMemoryCopyTextureNode::GetMetadata().mName,
		         FArdaMemoryClearTextureNode::GetMetadata().mName,
		         FArdaMemoryCopyAccelerationStructureNode::GetMetadata().mName,
		         FArdaMemoryCompactAccelerationStructureNode::GetMetadata().mName,
		         eastl::string("arda.sync")})
		{
			EXPECT_TRUE(Registry.Find(Name)) << Name.c_str();
		}
		ASSERT_TRUE(Registry.Unregister(FArdaMemoryUploadBufferNode::GetMetadata().mName));
		ASSERT_TRUE(RegisterArdaMemoryNodes());
		EXPECT_TRUE(Registry.Find(FArdaMemoryUploadBufferNode::GetMetadata().mName));

		// Supplied typed output must match declared format; automatic output adopts it.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			auto Desc = MakeOpBufferDesc(512, EArdaRHIBufferUsage::UnorderedAccess);
			Desc.mFormat = EArdaRHIFormat::R32Float;
			const auto Mismatched = AllocateBuffer(Edit, Desc, "float");
			EXPECT_FALSE(TypedFormatOutput(Edit, {Mismatched, 7}, "supplied"));
			EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
			EXPECT_FALSE(Edit.Commit());
			ASSERT_TRUE(Edit.Cancel());

			FArdaGraphEdit ValidEdit(Graph);
			const auto Automatic = TypedFormatOutput(ValidEdit, {}, "automatic");
			ASSERT_TRUE(Automatic);
			EXPECT_EQ(Graph.FindResource(Graph.FindOutput(Automatic.GetHandle(), "Destination"))->mBuffer.mFormat,
			    EArdaRHIFormat::R32UInt);
			Desc.mFormat = EArdaRHIFormat::R32UInt;
			const auto Matching = AllocateBuffer(ValidEdit, Desc, "uint");
			const auto Supplied = TypedFormatOutput(ValidEdit, {Matching, 7}, "supplied");
			ASSERT_TRUE(Supplied);
			EXPECT_EQ(Graph.FindOutput(Supplied.GetHandle(), "Destination"), Matching.GetHandle());
			ASSERT_TRUE(ValidEdit.Cancel());
		}

		// Preparation requires open edit and propagates failure cleanly.
		{
			FArdaDependencyGraph Graph;
			FArdaTypedClearNode::mPreparations = 0;
			FArdaTypedClearNode::mbFailPreparation = true;
			FArdaGraphEdit ClosedEdit(Graph);
			ASSERT_TRUE(ClosedEdit.Cancel());
			EXPECT_FALSE(TypedClear(ClosedEdit, {}, "clear"));
			EXPECT_EQ(ClosedEdit.GetStatus().mCode, EArdaRHIResult::InvalidState);
			EXPECT_EQ(FArdaTypedClearNode::mPreparations, 0u);
			FArdaGraphEdit Edit(Graph);
			EXPECT_FALSE(TypedClear(Edit, {}, "clear"));
			EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::Unsupported);
			EXPECT_EQ(FArdaTypedClearNode::mPreparations, 1u);
			FArdaTypedClearNode::mbFailPreparation = false;
			ASSERT_TRUE(Edit.Cancel());
		}

		// Consumer-first resolution & arda.sync dependency chain retention.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Src = AllocateBuffer(Edit, MakeOpBufferDesc(256), "source");
			const auto Dst = AllocateBuffer(Edit, MakeOpBufferDesc(256), "destination");
			const auto Copy = TypedCopy(Edit, {Src.GetHandle(), Dst.GetHandle(), 256}, "copy");
			const auto Clear = TypedClear(Edit, {Src, 42}, "clear");
			const auto Producer = SyncNode(Edit, {}, "producer");
			const auto Join = SyncNode(Edit, {}, "join");
			ASSERT_TRUE(Edit.Order(Producer, Join));
			ASSERT_TRUE(Edit.Order(Join, Clear));
			Edit.Keep(Dst.GetHandle());
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder,
			    (eastl::vector<FArdaGraphNodeHandle>{Producer.GetHandle(),
			        Join.GetHandle(),
			        Clear.GetHandle(),
			        Copy.GetHandle()}));
		}

		// Invocation snapshots both pipeline configurations and retains definition after unregistration.
		{
			ASSERT_TRUE(FArdaConfigurationTestNode::Register());
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			auto Config = eastl::make_shared<FArdaInductorPipelineConfiguration>();
			Config->mKind = EArdaPipelineStateKind::Compute;
			const auto Node = ConfigureTestPipeline(Edit, {Config}, "frozen");
			ASSERT_TRUE(Node);
			Config->mKind = EArdaPipelineStateKind::Graphics;
			const auto& Frozen = Graph.GetNodeDescription(Node.GetHandle());
			EXPECT_EQ(Frozen.mPipelineStages[0].mConfiguration->mKind, EArdaPipelineStateKind::Compute);
			EXPECT_EQ(Frozen.mPipelines[0].mConfiguration->mKind, EArdaPipelineStateKind::Compute);
			EXPECT_NE(Frozen.mPipelineStages[0].mConfiguration.get(), Config.get());
			const auto Retained = Graph.GetTopology().TryGetNode(Node.GetHandle())->mPayload.mDefinition;
			EXPECT_TRUE(Registry.Unregister("inductor.test.frozen-configuration"));
			EXPECT_EQ(Graph.GetTopology().TryGetNode(Node.GetHandle())->mPayload.mDefinition, Retained);
			ASSERT_TRUE(Edit.Cancel());
		}
	}

	// ================================
	// Graph edit transaction & operation facade contracts
	// ================================

	TEST(ArdaGraphOperations, TransactionsIdentityInferredOutputsAndFacadeGuards)
	{
		// Identical invocations stay distinct and preserve intervening readbacks.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Buffer = AllocateBuffer(Edit, MakeOpBufferDesc());
			const auto First = UploadBuffer(Edit, {Buffer, eastl::vector<uint8_t>(16, 7)});
			const auto Before = Readback(Edit, Buffer);
			const auto Second = UploadBuffer(Edit, {Buffer, eastl::vector<uint8_t>(16, 7)});
			const auto After = Readback(Edit, Buffer);
			EXPECT_NE(First.GetHandle(), Second.GetHandle());
			EXPECT_NE(Before, After);
			const auto Attached = Graph.GetTopology().GetNodes();
			ASSERT_EQ(Attached.size(), 4u);
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder, Attached);
		}

		// Custom node auto-registers, infers independent outputs, and validates schema on registry Invoke.
		{
			auto& Registry = FArdaNodeRegistry::Get();
			const auto Name = FArdaOperationOutputNode::GetMetadata().mName;
			if (Registry.Find(Name))
			{
				ASSERT_TRUE(Registry.Unregister(Name));
			}
			FArdaDependencyGraph Graph;
			{
				FArdaGraphEdit Edit(Graph);
				FArdaOperationOutputParameters Params;
				const auto First = EmitOperationOutput(Edit, Params);
				const auto Second = EmitOperationOutput(Edit, Params);
				const auto FirstOut = First.GetBuffer("Result");
				const auto SecondOut = Second.GetBuffer("Result");
				ASSERT_TRUE(FirstOut && SecondOut);
				EXPECT_NE(FirstOut.GetHandle(), SecondOut.GetHandle());
				EXPECT_FALSE(Params.mOutput);
				EXPECT_EQ(Graph.GetTopology().TryGetNode(First.GetHandle())->mPayload.mCanonicalKey,
				    FArdaDependencyKeyBuilder{}.Resource(FirstOut.GetHandle()).Value(uint32_t{7}).Build());
				const auto RegFirst = Edit.Invoke(Name, FArdaOperationOutputParameters{});
				const auto RegSecond = Edit.Invoke(Name, FArdaOperationOutputParameters{});
				EXPECT_NE(RegFirst.GetHandle(), RegSecond.GetHandle());
				Edit.Keep(FirstOut);
				Edit.Keep(SecondOut);
				ASSERT_TRUE(Edit.Commit());
			}
			const auto OriginalNodes = Graph.GetTopology().GetNodes();
			for (const bool bMissing : {false, true})
			{
				FArdaGraphEdit Edit(Graph);
				EXPECT_FALSE(bMissing ? Edit.Invoke("test.operation-facade-missing", FArdaOperationOutputParameters{})
				                      : Edit.Invoke(Name, FArdaMemoryClearBufferParameters{}));
				EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
				EXPECT_EQ(Graph.GetTopology().GetNodes(), OriginalNodes);
				EXPECT_FALSE(Edit.Commit());
			}
		}

		// First failure poisons edit, empty destinations fail, invalid output selection poisons edit,
		// abandoned edit rolls back, nested edit cannot cancel owner, and closed edit cannot mutate newer edit.
		{
			FArdaDependencyGraph Graph;
			{
				FArdaGraphEdit Edit(Graph);
				FArdaOperationOutputParameters Reject;
				Reject.mbReject = true;
				EXPECT_FALSE(EmitOperationOutput(Edit, Reject));
				EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::Unsupported);
				EXPECT_FALSE(AllocateBuffer(Edit, MakeOpBufferDesc()));
				EXPECT_EQ(Edit.Commit().mCode, EArdaRHIResult::Unsupported);
				ASSERT_TRUE(Edit.Cancel());
			}
			{
				FArdaGraphEdit Edit(Graph);
				EXPECT_FALSE(Upload(Edit, FArdaGraphBuffer{}, {1, 2, 3, 4}));
				EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
			}
			{
				FArdaGraphEdit Edit(Graph);
				const auto Src = AllocateBuffer(Edit, MakeOpBufferDesc());
				EXPECT_FALSE(CopyTo(Edit, Src, FArdaGraphBuffer{}));
				EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
			}
			{
				FArdaGraphEdit Edit(Graph);
				const auto Op = EmitOperationOutput(Edit, {});
				EXPECT_FALSE(Op.GetTexture("Result"));
				EXPECT_FALSE(Edit.Commit());
			}
			{
				FArdaGraphEdit Edit(Graph);
				const auto Op = EmitOperationOutput(Edit, {});
				EXPECT_FALSE(Op.GetBuffer("Missing"));
				EXPECT_FALSE(Edit.Commit());
			}
			EXPECT_TRUE(Graph.GetTopology().GetNodes().empty());

			// Abandoned edit restores committed graph and bumps handle generation; closed edit cannot touch committed graph.
			FArdaGraphBuffer Committed;
			{
				FArdaGraphEdit Owner(Graph);
				Committed = AllocateBuffer(Owner, MakeOpBufferDesc());
				{
					FArdaGraphEdit Nested(Graph);
					EXPECT_FALSE(Nested.IsOpen());
					EXPECT_FALSE(AllocateBuffer(Nested, MakeOpBufferDesc()));
				}
				EXPECT_TRUE(Owner.IsOpen());
				Upload(Owner, Committed, eastl::vector<uint8_t>(16, 11));
				Owner.Keep(Committed);
				ASSERT_TRUE(Owner.Commit());
				ASSERT_TRUE(Graph.Compile());
				EXPECT_FALSE(Clear(Owner, Committed));
				EXPECT_EQ(Owner.GetStatus().mCode, EArdaRHIResult::InvalidState);
			}
			const auto Rev = Graph.GetCompileResult().mRevision;
			EXPECT_FALSE(Graph.Execute().mStatus);
			FArdaGraphBuffer Abandoned;
			{
				FArdaGraphEdit Edit(Graph);
				Abandoned = AllocateBuffer(Edit, MakeOpBufferDesc());
				ASSERT_TRUE(Abandoned);
			}
			EXPECT_EQ(Graph.GetCompileResult().mRevision, Rev);
			EXPECT_EQ(Graph.FindResource(Abandoned.GetHandle()), nullptr);

			FArdaGraphEdit Obsolete(Graph);
			ASSERT_TRUE(Obsolete.Cancel());
			FArdaGraphEdit Current(Graph);
			const auto Replacement = AllocateBuffer(Current, MakeOpBufferDesc());
			EXPECT_EQ(Replacement.GetHandle().mIndex, Abandoned.GetHandle().mIndex);
			EXPECT_NE(Replacement.GetHandle().mGeneration, Abandoned.GetHandle().mGeneration);
			EXPECT_FALSE(Obsolete.Cancel());
			EXPECT_TRUE(Current.IsOpen());
			EXPECT_FALSE(Current.UseBuffer(Abandoned.GetHandle()));
			ASSERT_TRUE(Current.Cancel());
		}

		// Foreign graphs and wrong resource kinds are rejected; mixed CopyTo infers portable row pitch.
		{
			FArdaDependencyGraph Graph, Other;
			FArdaGraphEdit OtherEdit(Other);
			const auto Foreign = AllocateBuffer(OtherEdit, MakeOpBufferDesc());
			{
				FArdaGraphEdit Edit(Graph);
				EXPECT_FALSE(Edit.UseBuffer(Foreign.GetHandle()));
			}
			{
				FArdaGraphEdit Edit(Graph);
				const auto Tex = AllocateTexture(Edit, MakeOpTextureDesc());
				EXPECT_FALSE(Edit.UseBuffer(Tex.GetHandle()));
			}
			{
				FArdaGraphEdit Edit(Graph);
				const auto Buf = AllocateBuffer(Edit, MakeOpBufferDesc());
				EXPECT_FALSE(Edit.UseTexture(Buf.GetHandle()));
			}

			const auto TexDesc = MakeOpTextureDesc();
			const auto Footprint = GetArdaRHITextureBufferFootprint(TexDesc, {});
			ASSERT_TRUE(Footprint);
			FArdaGraphEdit Edit(Graph);
			const auto Src =
			    AllocateBuffer(Edit, MakeOpBufferDesc(Footprint.mValue.mByteSize, EArdaRHIBufferUsage::None));
			const auto Tex = AllocateTexture(Edit, TexDesc);
			const auto Dst =
			    AllocateBuffer(Edit, MakeOpBufferDesc(Footprint.mValue.mByteSize, EArdaRHIBufferUsage::None));
			Upload(Edit, Src, eastl::vector<uint8_t>(size_t(Footprint.mValue.mByteSize), 42));
			EXPECT_EQ(CopyTo(Edit, Src, Tex).GetHandle(), Tex.GetHandle());
			EXPECT_EQ(CopyTo(Edit, Tex, Dst).GetHandle(), Dst.GetHandle());
			const auto Nodes = Graph.GetTopology().GetNodes();
			ASSERT_EQ(Nodes.size(), 3u);
			EXPECT_EQ(Graph.GetTopology().TryGetNode(Nodes[1])->mPayload.mDefinition->mName,
			    FArdaGraphBufferToTextureNode::GetMetadata().mName);
			EXPECT_EQ(Graph.GetTopology().TryGetNode(Nodes[2])->mPayload.mDefinition->mName,
			    FArdaGraphTextureToBufferNode::GetMetadata().mName);
			Edit.Keep(Dst);
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder, Nodes);
		}
	}

	// ================================
	// Memory buffer nodes validation & storage inference
	// ================================

	TEST(ArdaMemoryNodes, UploadCopyReadbackClearValidationAndCpuHeapRules)
	{
		// Upload output inference, duplicate name rollback, and overflow rejection.
		{
			FArdaDependencyGraph Graph;
			ExpectRejectedOp(Graph, UploadBuffer, FArdaMemoryUploadBufferParameters{}, "empty");
			ExpectRejectedOp(Graph,
			    UploadBuffer,
			    FArdaMemoryUploadBufferParameters{{}, {1, 2}, std::numeric_limits<uint64_t>::max()},
			    "overflow");
			FArdaGraphEdit Edit(Graph);
			FArdaMemoryUploadBufferParameters Params{{}, {1, 2, 3, 4}, 12};
			const auto Uploaded = UploadBuffer(Edit, Params, "upload");
			ASSERT_TRUE(Uploaded);
			const auto Dest = Uploaded.GetBuffer();
			EXPECT_EQ(Graph.FindResource(Dest)->mBuffer.mByteSize, 16u);
			EXPECT_EQ(Graph.FindResource(Dest)->mBuffer.mCpuAccess, EArdaRHICpuAccess::None);
			const auto Again = UploadBuffer(Edit, Params);
			EXPECT_NE(Again.GetBuffer().GetHandle(), Dest.GetHandle());
			EXPECT_FALSE(UploadBuffer(Edit, Params, "upload"));
			ASSERT_TRUE(Edit.Cancel());
			EXPECT_EQ(Graph.FindResource(Dest), nullptr);
		}

		// Copy infers ordinary non-tiled GPU storage and resolves source remainder.
		for (const bool bTiled : {false, true})
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc SrcDesc;
			SrcDesc.mByteSize = 128;
			SrcDesc.mStructureStride = 16;
			SrcDesc.mFormat = EArdaRHIFormat::R32UInt;
			SrcDesc.mUsage = EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::Structured;
			SrcDesc.mCpuAccess = bTiled ? EArdaRHICpuAccess::None : EArdaRHICpuAccess::Write;
			SrcDesc.mbTiled = bTiled;
			const auto Src = AllocateBuffer(Edit, SrcDesc, "source");
			const auto Copy = CopyBuffer(Edit, {Src.GetHandle(), {}, ArdaRHIWholeBuffer, 32, 16}, "copy");
			ASSERT_TRUE(Copy);
			const auto& OutDesc = Graph.FindResource(Graph.FindOutput(Copy.GetHandle(), "Destination"))->mBuffer;
			EXPECT_EQ(OutDesc.mByteSize, 112u);
			EXPECT_EQ(OutDesc.mStructureStride, 16u);
			EXPECT_EQ(OutDesc.mFormat, EArdaRHIFormat::R32UInt);
			EXPECT_EQ(OutDesc.mCpuAccess, EArdaRHICpuAccess::None);
			EXPECT_FALSE(OutDesc.mbTiled);
			ASSERT_TRUE(Edit.Commit());
			ExpectRejectedOp(Graph,
			    CopyBuffer,
			    FArdaMemoryCopyBufferParameters{Src.GetHandle(), {}, ArdaRHIWholeBuffer, 48, 16},
			    "copy");
		}

		// Stale, foreign, texture, and null handles are rejected across all buffer memory ops.
		{
			FArdaDependencyGraph Graph, Other;
			FArdaGraphEdit Abandoned(Graph);
			const auto Stale = MakeBuf(Abandoned, "abandoned");
			ASSERT_TRUE(Abandoned.Cancel());
			FArdaGraphEdit Edit(Graph), OtherEdit(Other);
			const auto Valid = MakeBuf(Edit, "valid", 64, EArdaRHIBufferUsage::UnorderedAccess);
			const auto Foreign = MakeBuf(OtherEdit, "foreign");
			const auto Tex = AllocateTexture(Edit, MakeOpTextureDesc(), "texture");
			auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
			ASSERT_TRUE(Edit.Commit());
			for (const auto Bad : {Stale.GetHandle(), Foreign.GetHandle(), Tex.GetHandle()})
			{
				ExpectRejectedOp(Graph, UploadBuffer, FArdaMemoryUploadBufferParameters{Bad, {1, 2, 3, 4}}, "u");
				ExpectRejectedOp(Graph, CopyBuffer, FArdaMemoryCopyBufferParameters{Bad, Valid, 4}, "cs");
				ExpectRejectedOp(Graph, CopyBuffer, FArdaMemoryCopyBufferParameters{Valid, Bad, 4}, "cd");
				ExpectRejectedOp(Graph, ReadbackBuffer, FArdaMemoryReadbackBufferParameters{Bad, Bytes}, "r");
				FArdaGraphEdit BadEdit(Graph);
				EXPECT_FALSE(ClearBuffer(BadEdit, BadEdit.UseBuffer(Bad), 0u));
				EXPECT_FALSE(BadEdit.Commit());
			}
			ExpectRejectedOp(Graph, CopyBuffer, FArdaMemoryCopyBufferParameters{{}, Valid, 4}, "null src");
			ExpectRejectedOp(Graph, ReadbackBuffer, FArdaMemoryReadbackBufferParameters{{}, Bytes}, "null src");
			ExpectRejectedOp(Graph, ClearBuffer, FArdaMemoryClearBufferParameters{}, "null dst");
			ASSERT_TRUE(OtherEdit.Cancel());
		}

		// Bounds checks for Upload, Copy (incl. self-copy & overflow), Readback, Clear, and CPU heap directions.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Src = MakeBuf(Edit, "src", 32);
			const auto Dst = MakeBuf(Edit, "dst", 16);
			const auto NoUav = MakeBuf(Edit, "no uav", 64);
			const auto Unaligned = MakeBuf(Edit, "unaligned", 7, EArdaRHIBufferUsage::UnorderedAccess);
			const auto Uav = MakeBuf(Edit, "uav", 64, EArdaRHIBufferUsage::UnorderedAccess);
			FArdaRHIBufferDesc HostDesc;
			HostDesc.mByteSize = 64;
			HostDesc.mCpuAccess = EArdaRHICpuAccess::Write;
			HostDesc.mUsage = EArdaRHIBufferUsage::Constant | EArdaRHIBufferUsage::Volatile;
			HostDesc.mMaxVersions = 3;
			HostDesc.mbKeepInitialState = true;
			HostDesc.mInitialState = EArdaRHIResourceState::CopySource;
			const auto UploadHeap = AllocateBuffer(Edit, HostDesc, "upload heap");
			HostDesc.mCpuAccess = EArdaRHICpuAccess::Read;
			HostDesc.mUsage = EArdaRHIBufferUsage::None;
			HostDesc.mMaxVersions = 0;
			HostDesc.mInitialState = EArdaRHIResourceState::CopyDest;
			const auto ReadbackHeap = AllocateBuffer(Edit, HostDesc, "readback heap");
			auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
			ASSERT_TRUE(Edit.Commit());

			// Upload ranges
			ExpectRejectedOp(Graph, UploadBuffer, FArdaMemoryUploadBufferParameters{Dst, {}}, "empty");
			ExpectRejectedOp(Graph, UploadBuffer, FArdaMemoryUploadBufferParameters{Dst, {1}, 16}, "past end");
			ExpectRejectedOp(Graph, UploadBuffer, FArdaMemoryUploadBufferParameters{Dst, {1, 2, 3, 4}, 13}, "over");
			ExpectRejectedOp(Graph,
			    UploadBuffer,
			    FArdaMemoryUploadBufferParameters{Dst, {1, 2, 3, 4}, std::numeric_limits<uint64_t>::max() - 1},
			    "ovf");

			// Copy ranges & self-copy
			ExpectRejectedOp(Graph, CopyBuffer, FArdaMemoryCopyBufferParameters{Src, Dst, 0}, "empty");
			ExpectRejectedOp(Graph, CopyBuffer, FArdaMemoryCopyBufferParameters{Src, Dst, 8, 28}, "src over");
			ExpectRejectedOp(Graph, CopyBuffer, FArdaMemoryCopyBufferParameters{Src, Dst, 8, 0, 12}, "dst over");
			ExpectRejectedOp(Graph, CopyBuffer, FArdaMemoryCopyBufferParameters{Src, Dst}, "whole over");
			ExpectRejectedOp(Graph,
			    CopyBuffer,
			    FArdaMemoryCopyBufferParameters{Src, Dst, ArdaRHIWholeBuffer, 32},
			    "rem");
			ExpectRejectedOp(Graph,
			    CopyBuffer,
			    FArdaMemoryCopyBufferParameters{Src, {}, 8, 0, std::numeric_limits<uint64_t>::max() - 3},
			    "dovf");
			ExpectRejectedOp(Graph, CopyBuffer, FArdaMemoryCopyBufferParameters{Src, Src, 8, 0, 4}, "self overlap");
			ExpectRejectedOp(Graph, CopyBuffer, FArdaMemoryCopyBufferParameters{Src, Src, 8, 0, 16}, "self disjoint");

			// Readback ranges & Clear requirements
			ExpectRejectedOp(Graph, ReadbackBuffer, FArdaMemoryReadbackBufferParameters{Src, {}}, "null sink");
			ExpectRejectedOp(Graph, ReadbackBuffer, FArdaMemoryReadbackBufferParameters{Src, Bytes, 0, 0}, "empty");
			ExpectRejectedOp(Graph, ReadbackBuffer, FArdaMemoryReadbackBufferParameters{Src, Bytes, 32}, "rem");
			ExpectRejectedOp(Graph, ReadbackBuffer, FArdaMemoryReadbackBufferParameters{Src, Bytes, 28, 8}, "over");
			ExpectRejectedOp(Graph, ClearBuffer, FArdaMemoryClearBufferParameters{NoUav, 7}, "no uav");
			ExpectRejectedOp(Graph, ClearBuffer, FArdaMemoryClearBufferParameters{Unaligned, 7}, "unaligned");

			// CPU heap directional constraints
			ExpectRejectedOp(Graph, UploadBuffer, FArdaMemoryUploadBufferParameters{UploadHeap.GetHandle(), {1}}, "hu");
			ExpectRejectedOp(Graph,
			    UploadBuffer,
			    FArdaMemoryUploadBufferParameters{ReadbackHeap.GetHandle(), {1}},
			    "hr");
			ExpectRejectedOp(Graph,
			    CopyBuffer,
			    FArdaMemoryCopyBufferParameters{ReadbackHeap.GetHandle(), NoUav, 4},
			    "rs");
			ExpectRejectedOp(Graph,
			    CopyBuffer,
			    FArdaMemoryCopyBufferParameters{NoUav, UploadHeap.GetHandle(), 4},
			    "ud");
			ExpectRejectedOp(Graph,
			    ReadbackBuffer,
			    FArdaMemoryReadbackBufferParameters{ReadbackHeap.GetHandle(), Bytes},
			    "rr");

			// Valid boundary operations & dropping volatile policy on inferred copy output
			FArdaGraphEdit Ops(Graph);
			ASSERT_TRUE(UploadBuffer(Ops, {Dst, {1, 2, 3, 4}, 12}, "exact end"));
			ASSERT_TRUE(CopyBuffer(Ops, {Src, Dst, ArdaRHIWholeBuffer, 24, 8}, "copy exact end"));
			ASSERT_TRUE(ReadbackBuffer(Ops, {Src, Bytes, 16}, "readback"));
			ASSERT_TRUE(ClearBuffer(Ops, {Uav, 7}, "clear"));
			ASSERT_TRUE(CopyBuffer(Ops, {NoUav, ReadbackHeap.GetHandle(), 4}, "to readback"));
			ASSERT_TRUE(ReadbackBuffer(Ops, {UploadHeap.GetHandle(), Bytes}, "from upload"));
			const auto Inferred = CopyBuffer(Ops, {UploadHeap.GetHandle(), {}}, "inferred gpu");
			ASSERT_TRUE(Inferred);
			const auto* Out = Graph.FindResource(Graph.FindOutput(Inferred.GetHandle(), "Destination"));
			EXPECT_EQ(Out->mBuffer.mUsage, EArdaRHIBufferUsage::Constant);
			EXPECT_EQ(Out->mBuffer.mCpuAccess, EArdaRHICpuAccess::None);
			EXPECT_EQ(Out->mBuffer.mMaxVersions, 0u);
			EXPECT_FALSE(Out->mBuffer.mbKeepInitialState);
			ASSERT_TRUE(Ops.Cancel());
		}
	}

	// ================================
	// GPU buffer operations, memory nodes & mixed transfer execution
	// ================================

	class FArdaMemoryBufferOpsGpu : public FArdaTestBackendFixture
	{
	};

	TEST_P(FArdaMemoryBufferOpsGpu, SnapshotsPartialWritesClearOddRangesAndDeferredReadbackPublish)
	{
		// Upload snapshot, remainder copy, and readback publication strictly on Wait().
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mFramesInFlight = 2;
			ASSERT_TRUE(Edit.SetOptions(Options));
			FArdaMemoryUploadBufferParameters UploadParams;
			for (uint8_t B = 0; B < 48; ++B)
			{
				UploadParams.mBytes.push_back(B);
			}
			const auto Source = Graph.FindOutput(UploadBuffer(Edit, UploadParams, "upload").GetHandle(), "Destination");
			UploadParams.mBytes.assign(48, 255);
			const auto Dest =
			    Graph.FindOutput(CopyBuffer(Edit, {Source, {}, ArdaRHIWholeBuffer, 8}, "copy rem").GetHandle(),
			        "Destination");
			auto ReadRem = eastl::make_shared<eastl::vector<uint8_t>>();
			auto ReadSlice = eastl::make_shared<eastl::vector<uint8_t>>();
			ASSERT_TRUE(ReadbackBuffer(Edit, {Dest, ReadRem, 4}, "read rem"));
			ASSERT_TRUE(ReadbackBuffer(Edit, {Source, ReadSlice, 4, 8}, "read slice"));
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			for (uint32_t Frame = 0; Frame < 3; ++Frame)
			{
				*ReadRem = {254};
				*ReadSlice = {253};
				const auto Sub = Graph.Submit();
				ASSERT_TRUE(Sub);
				ASSERT_TRUE(mDevice->WaitForIdle());
				EXPECT_EQ(*ReadRem, (eastl::vector<uint8_t>{254}));
				EXPECT_EQ(*ReadSlice, (eastl::vector<uint8_t>{253}));
				ASSERT_TRUE(Graph.Wait(Sub.mValue).mStatus);
				ASSERT_EQ(ReadRem->size(), 36u);
				for (size_t I = 0; I < ReadRem->size(); ++I)
				{
					EXPECT_EQ((*ReadRem)[I], I + 12);
				}
				EXPECT_EQ(*ReadSlice, (eastl::vector<uint8_t>{4, 5, 6, 7, 8, 9, 10, 11}));
			}
		}

		// Clone/Clear/CopyTo in-place buffer snapshots, partial uploads/copies, uint32 clear, and odd unaligned ranges.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);

			// Facade Clone + Clear + CopyTo
			const auto Var = AllocateBuffer(Edit, MakeOpBufferDesc());
			eastl::vector<uint8_t> SrcBytes{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
			const auto ExpectedSrc = SrcBytes;
			Upload(Edit, Var, SrcBytes);
			const auto Saved = Clone(Edit, Var);
			Clear(Edit, Var);
			const auto Cleared = Readback(Edit, Var);
			CopyTo(Edit, Saved, Var, 8, 4, 8);
			const auto Patched = Readback(Edit, Var);
			const auto Original = Readback(Edit, Saved);
			SrcBytes.assign(16, 255);

			// Partial uploads & copies preserving untouched bytes
			const auto Init = UploadBuffer(Edit, {{}, eastl::vector<uint8_t>(64, 17)}, "init").GetBuffer();
			ASSERT_TRUE(UploadBuffer(Edit, {Init, {21, 22, 23, 24, 25, 26, 27, 28}, 16}, "patch upload"));
			const auto CopySrc =
			    UploadBuffer(Edit, {{}, {40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55}}, "copy src")
			        .GetBuffer();
			ASSERT_TRUE(CopyBuffer(Edit, {CopySrc, Init, 8, 4, 36}, "patch copy"));
			const auto PatchedAll = Readback(Edit, Init);

			// Clear uint32 pattern
			const auto ClearTarget = MakeBuf(Edit, "clear target", 64, EArdaRHIBufferUsage::UnorderedAccess);
			constexpr uint32_t Pattern = 0x1234abcd;
			ASSERT_TRUE(ClearBuffer(Edit, {ClearTarget, Pattern}, "clear pattern"));
			const auto ClearedPattern = Readback(Edit, ClearTarget);

			// Odd unaligned copy + readback
			const auto OddSrc = UploadBuffer(Edit, {{}, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, 1}, "odd up").GetBuffer();
			const auto OddDst = CopyBuffer(Edit, {OddSrc, {}, 5, 3, 3}, "odd copy").GetBuffer();
			const auto OddOut = Readback(Edit, OddDst, 3, 5);

			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			for (uint32_t Frame = 0; Frame < 2; ++Frame)
			{
				ASSERT_TRUE(Graph.Execute().mStatus);
				EXPECT_EQ(*Cleared, eastl::vector<uint8_t>(16, 0));
				EXPECT_EQ(*Original, ExpectedSrc);
				EXPECT_EQ(*Patched, (eastl::vector<uint8_t>{0, 0, 0, 0, 0, 0, 0, 0, 4, 5, 6, 7, 8, 9, 10, 11}));
				ASSERT_EQ(PatchedAll->size(), 64u);
				for (size_t I = 0; I < 64; ++I)
				{
					const uint8_t Exp = I >= 16 && I < 24 ? uint8_t(21 + I - 16)
					    : I >= 36 && I < 44               ? uint8_t(44 + I - 36)
					                                      : uint8_t(17);
					EXPECT_EQ((*PatchedAll)[I], Exp);
				}
				ASSERT_EQ(ClearedPattern->size(), 64u);
				for (size_t B = 0; B < 64; B += 4)
				{
					uint32_t Actual = 0;
					std::memcpy(&Actual, ClearedPattern->data() + B, 4);
					EXPECT_EQ(Actual, Pattern);
				}
				EXPECT_EQ(*OddOut, (eastl::vector<uint8_t>{2, 3, 4, 5, 6}));
			}
		}
	}

	TEST_P(FArdaMemoryBufferOpsGpu, CopyToSelectsTransferNodesForEachResourcePermutation)
	{
		FArdaDependencyGraph Graph(mDevice);
		FArdaGraphEdit Edit(Graph);
		const auto Source = AllocateTexture(Edit, MakeOpTextureDesc());
		const auto Intermediate = AllocateTexture(Edit, MakeOpTextureDesc());
		const auto Destination = AllocateTexture(Edit, MakeOpTextureDesc());
		const auto Rows = AllocateBuffer(Edit, MakeOpBufferDesc(1536, EArdaRHIBufferUsage::None));
		const auto CopiedRows = AllocateBuffer(Edit, MakeOpBufferDesc(1536, EArdaRHIBufferUsage::None));
		eastl::vector<uint8_t> Expected(64);
		for (size_t I = 0; I < Expected.size(); ++I)
		{
			Expected[I] = static_cast<uint8_t>(I * 3);
		}
		Upload(Edit, Source, Expected);
		Upload(Edit, Rows, eastl::vector<uint8_t>(1536, 238));
		const FArdaRHITextureBufferLayout Layout{512, 256};
		CopyTo(Edit, Source, Rows, {}, Layout);
		CopyTo(Edit, Rows, CopiedRows);
		CopyTo(Edit, CopiedRows, Intermediate, {}, Layout);
		CopyTo(Edit, Intermediate, Destination);
		const auto Bytes = Readback(Edit, Destination);
		const auto Padded = Readback(Edit, CopiedRows);
		const auto Nodes = Graph.GetTopology().GetNodes();
		ASSERT_EQ(Nodes.size(), 8u);
		EXPECT_EQ(Graph.GetTopology().TryGetNode(Nodes[2])->mPayload.mDefinition->mName,
		    FArdaGraphTextureToBufferNode::GetMetadata().mName);
		EXPECT_EQ(Graph.GetTopology().TryGetNode(Nodes[3])->mPayload.mDefinition->mName,
		    FArdaMemoryCopyBufferNode::GetMetadata().mName);
		EXPECT_EQ(Graph.GetTopology().TryGetNode(Nodes[4])->mPayload.mDefinition->mName,
		    FArdaGraphBufferToTextureNode::GetMetadata().mName);
		EXPECT_EQ(Graph.GetTopology().TryGetNode(Nodes[5])->mPayload.mDefinition->mName,
		    FArdaMemoryCopyTextureNode::GetMetadata().mName);
		ASSERT_TRUE(Edit.Commit());
		ASSERT_TRUE(Graph.Compile());
		ASSERT_TRUE(Graph.Execute().mStatus);
		EXPECT_EQ(*Bytes, Expected);
		eastl::vector<uint8_t> ExpectedPadded(1536, 238);
		for (size_t Row = 0; Row < 4; ++Row)
		{
			eastl::copy_n(Expected.begin() + Row * 16, 16, ExpectedPadded.begin() + 512 + Row * 256);
		}
		EXPECT_EQ(*Padded, ExpectedPadded);
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaMemoryBufferOpsGpu);
}

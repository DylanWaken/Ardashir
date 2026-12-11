#include "ArdaBackend.h"
#include "ArdaDependencyGraph.h"
#include "ArdaTestBackend.h"
#include "ArdaTestFakes.h"
#include "FileOperations/ArdaFileOperations.h"
#include "Graph/Node/ArdaGraphDescriptionArchive.h"
#include "Inductor/Compiler/ArdaGraphRuleArchive.h"

#include <gtest/gtest.h>

namespace arda
{
	namespace
	{
		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaArchiveTestParameters)
			ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mBytes, 64)
			ARDA_NODE_PARAMETER(eastl::string, mLabel)
			ARDA_NODE_PARAMETER(eastl::vector<uint32_t>, mValues)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(double, mWeight, 1.5)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaArchiveTestNode
		    : TArdaNodeDefinition<FArdaArchiveTestNode, FArdaArchiveTestParameters, EArdaNodeType::Compute>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.archive-output", 3};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& Parameters)
			{
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = Parameters.mBytes;
				return Context.Buffer(Parameters.mOutput, "Destination", Desc);
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaArchiveTestNode, ArchiveTestNode);
		ARDA_DEFINE_GRAPH_NODE(FArdaArchiveTestNode, ArchiveTestNode);

		class FArdaPortableRule final : public TArdaGraphPreprocessRule<FArdaPortableRule>
		{
		public:
			static const char* GetRuleName() noexcept
			{
				return "test.archive.portable-rule";
			}

			FArdaRHIStatus Preprocess(FArdaInductorGraph&) const
			{
				return {};
			}

			eastl::string mLabel;
			eastl::vector<uint32_t> mSelection;
		};

		class FArdaUnregisteredArchiveRule final : public TArdaGraphCompileRule<FArdaUnregisteredArchiveRule>
		{
		public:
			static const char* GetRuleName() noexcept
			{
				return "test.archive.unregistered-rule";
			}

			FArdaRHIStatus Compile(const FArdaInductorGraph&, FArdaInductorCompileResult&) const
			{
				return {};
			}
		};

		using FArdaArchiveCallback = eastl::function<void(uint32_t)>;

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaExternalCallbackParameters)
			ARDA_NODE_PARAMETER(TArdaGraphExternal<FArdaArchiveCallback>, mCallback)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mValue, 41)
		ARDA_END_NODE_PARAMETER_STRUCT()

		class FArdaExternalCallbackNode final : public TArdaNodeDefinition<FArdaExternalCallbackNode,
		                                            FArdaExternalCallbackParameters,
		                                            EArdaNodeType::Copy>
		{
		public:
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.archive.external-callback", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
			{
				FArdaDependencyNodeDesc Description;
				Description.mbSideEffect = true;
				return Description;
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
			    const FArdaParameters& Parameters,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				auto Callback = Context.ResolveExternal(Parameters.mCallback);
				if (!Callback)
				{
					return Callback.mStatus;
				}
				Callback.mValue(Parameters.mValue);
				return {};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaExternalCallbackNode, ArchivedCallback);
		ARDA_DEFINE_GRAPH_NODE(FArdaExternalCallbackNode, ArchivedCallback);

		uint32_t ArchiveImmutablePreparations = 0;
		uint32_t ArchiveMutablePreparations = 0;

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaArchivePreparationParameters)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mValue, 1)
		ARDA_END_NODE_PARAMETER_STRUCT()

		class FArdaArchivePreparationNode final : public TArdaNodeDefinition<FArdaArchivePreparationNode,
		                                              FArdaArchivePreparationParameters,
		                                              EArdaNodeType::Copy>
		{
		public:
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.archive.preparation-boundary", 1};
			}

			static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
			{
				++ArchiveImmutablePreparations;
				if (!Device)
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Native preparation requires a device.")};
				}
				return {eastl::make_shared<FArdaState>(), {}};
			}

			static TArdaRHIResult<eastl::shared_ptr<FArdaInstanceState>> CreateInstance(FArdaRHIDeviceRef,
			    const FArdaParameters&,
			    const FArdaState&)
			{
				++ArchiveMutablePreparations;
				return {eastl::make_shared<FArdaInstanceState>(), {}};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
			{
				FArdaDependencyNodeDesc Description;
				Description.mbSideEffect = true;
				return Description;
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaArchivePreparationNode, ArchivedPreparation);
		ARDA_DEFINE_GRAPH_NODE(FArdaArchivePreparationNode, ArchivedPreparation);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaExternalPointerParameters)
			ARDA_NODE_PARAMETER(uint32_t*, mPointer)
		ARDA_END_NODE_PARAMETER_STRUCT()

		class FArdaExternalPointerNode final
		    : public TArdaNodeDefinition<FArdaExternalPointerNode, FArdaExternalPointerParameters, EArdaNodeType::Copy>
		{
		public:
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.archive.external-pointer", 1};
			}

			static eastl::string GetCanonicalKey(const FArdaParameters& Parameters)
			{
				return FArdaDependencyKeyBuilder().Value(reinterpret_cast<uintptr_t>(Parameters.mPointer)).Build();
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaExternalPointerNode, ArchivedPointer);
		ARDA_DEFINE_GRAPH_NODE(FArdaExternalPointerNode, ArchivedPointer);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaArchivedNestedParameters)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mDepth, 2)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint8_t, mValue, 93)
			ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
		ARDA_END_NODE_PARAMETER_STRUCT()

		class FArdaArchivedNestedNode final : public TArdaNodeDefinition<FArdaArchivedNestedNode,
		                                          FArdaArchivedNestedParameters,
		                                          EArdaNodeType::Subgraph>
		{
		public:
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.archive.nested", 1};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& Parameters)
			{
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = 64;
				return Context.Buffer(Parameters.mOutput, "Destination", Desc);
			}

			static FArdaRHIStatus Build(FArdaSubgraphContext& Context, const FArdaParameters& Parameters)
			{
				if (Parameters.mDepth)
				{
					const auto Child =
					    Invoke(Context.GetEdit(), FArdaParameters{Parameters.mDepth - 1, Parameters.mValue}, "Nested");
					return Context.DeclareOutput("Destination", Child.GetBuffer("Destination"));
				}
				FArdaMemoryUploadBufferParameters Upload;
				Upload.mBytes.resize(64, Parameters.mValue);
				return Context.DeclareOutput("Destination",
				    UploadBuffer(Context.GetEdit(), Upload, "Upload").GetBuffer());
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaArchivedNestedNode, ArchivedNested);
		ARDA_DEFINE_GRAPH_NODE(FArdaArchivedNestedNode, ArchivedNested);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaArchivedPassthroughParameters)
			ARDA_NODE_BUFFER(mSource, EArdaDependencyAccess::Read, EArdaRHIResourceState::CopySource)
			ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
		ARDA_END_NODE_PARAMETER_STRUCT()

		class FArdaArchivedPassthroughNode final : public TArdaNodeDefinition<FArdaArchivedPassthroughNode,
		                                               FArdaArchivedPassthroughParameters,
		                                               EArdaNodeType::Subgraph>
		{
		public:
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.archive.passthrough", 1};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& Parameters)
			{
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = 64;
				return Context.Buffer(Parameters.mOutput, "Destination", Desc);
			}

			static FArdaRHIStatus Build(FArdaSubgraphContext& Context, const FArdaParameters&)
			{
				return Context.DeclareOutput("Destination", Context.RequestBufferInput("mSource"));
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaArchivedPassthroughNode, ArchivedPassthrough);
		ARDA_DEFINE_GRAPH_NODE(FArdaArchivedPassthroughNode, ArchivedPassthrough);

		FArdaRHIBufferRef MakeArchiveBuffer(uint64_t Bytes = 64)
		{
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = Bytes;
			Desc.mUsage = EArdaRHIBufferUsage::None;
			return FArdaRHIBufferRef(new FArdaFakeBuffer(Desc));
		}

		FArdaRHITextureRef MakeArchiveTexture()
		{
			FArdaRHITextureDesc Desc;
			Desc.mWidth = Desc.mHeight = 8;
			Desc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			Desc.mUsage = EArdaRHITextureUsage::None;
			return FArdaRHITextureRef(new FArdaFakeTexture(Desc));
		}

		FArdaRHIStatus RecordArchiveTestGraph(FArdaDependencyGraph& Graph)
		{
			FArdaGraphEdit Edit(Graph);
			FArdaArchiveTestParameters Parameters;
			Parameters.mLabel = eastl::string("a\0b", 3);
			Parameters.mValues = {0, 7, UINT32_MAX};
			const auto First = Edit.Invoke<FArdaArchiveTestNode>(Parameters, "first");
			const auto Second = Edit.Invoke<FArdaArchiveTestNode>(Parameters, "second");
			Edit.Keep(First.GetBuffer());
			Edit.Keep(Second.GetBuffer());
			Edit.Order(First, Second);
			return Edit.Commit();
		}

		FArdaRHIStatus RecordExternalReadback(FArdaDependencyGraph& Graph,
		    const eastl::shared_ptr<eastl::vector<uint8_t>>& Destination,
		    bool bNested = false,
		    eastl::string* OutputName = nullptr)
		{
			FArdaGraphEdit Edit(Graph);
			FArdaMemoryUploadBufferParameters Upload;
			Upload.mBytes.resize(64, 93);
			const auto Uploaded = bNested
			    ? ArchivedNested(Edit, FArdaArchivedNestedParameters{}, "Nested root").GetBuffer("Destination")
			    : UploadBuffer(Edit, Upload, "Upload").GetBuffer();
			if (OutputName && Uploaded)
			{
				*OutputName = Edit.GetGraph().FindResource(Uploaded)->mName;
			}
			FArdaMemoryReadbackBufferParameters Readback;
			Readback.mSource = Uploaded;
			Readback.mDestination = Destination;
			ReadbackBuffer(Edit, Readback, "Readback");
			return Edit.Commit();
		}
	}

	// ================================
	// Core graph archive, file I/O, array lanes & corruption checks
	// ================================

	TEST(ArdaGraphSerialization, RoundTripFileIOBuiltinsAndPreprocessedCulling)
	{
		FArdaDependencyGraph Graph;
		ASSERT_TRUE(RecordArchiveTestGraph(Graph));
		const auto Encoded = Graph.Serialize();
		ASSERT_TRUE(Encoded) << Encoded.mStatus.mMessage.c_str();
		auto Decoded = FArdaDependencyGraph::Deserialize(Encoded.mValue);
		ASSERT_TRUE(Decoded) << Decoded.mStatus.mMessage.c_str();
		EXPECT_EQ(Decoded.mValue->GetTopology().GetNodeCount(), 2u);
		const auto First = Decoded.mValue->FindNode("first");
		ASSERT_TRUE(First);
		const auto& Parameters = *static_cast<const FArdaArchiveTestParameters*>(
		    Decoded.mValue->GetTopology().TryGetNode(First)->mPayload.mSourceParameters.get());
		EXPECT_EQ(Parameters.mLabel, eastl::string("a\0b", 3));
		EXPECT_EQ(Parameters.mValues, (eastl::vector<uint32_t>{0, 7, UINT32_MAX}));
		EXPECT_DOUBLE_EQ(Parameters.mWeight, 1.5);
		const auto Output = Decoded.mValue->FindOutput(First, "Destination");
		ASSERT_TRUE(Output);
		ASSERT_NE(Decoded.mValue->FindResource(Output), nullptr);
		EXPECT_TRUE(Decoded.mValue->FindResource(Output)->mbOutput);
		EXPECT_EQ(Decoded.mValue->FindResource(Output)->mBuffer.mByteSize, 64u);
		EXPECT_NE(Output.mGraph, Graph.FindOutput(Graph.FindNode("first"), "Destination").mGraph);
		const auto Reencoded = FArdaGraphSerialization::Serialize(*Decoded.mValue);
		ASSERT_TRUE(Reencoded);
		EXPECT_EQ(Reencoded.mValue, Encoded.mValue);
		ASSERT_TRUE(Decoded.mValue->Compile());

		// File save/load via backend file operations.
		const auto Path = fileops::TemporaryPath(std::filesystem::temp_directory_path() / "ArdaGraph.archive", "test");
		const fileops::FArdaTemporaryFiles Temporary{{Path}};
		ASSERT_TRUE(Graph.Save(Path));
		auto Loaded = FArdaDependencyGraph::Load(Path);
		ASSERT_TRUE(Loaded) << Loaded.mStatus.mMessage.c_str();
		EXPECT_EQ(Loaded.mValue->GetTopology().GetNodeCount(), 2u);
		EXPECT_FALSE(FArdaDependencyGraph::Load(Path / "missing"));

		// Builtin upload + clone resource connections.
		FArdaDependencyGraph BuiltinGraph;
		{
			FArdaGraphEdit Edit(BuiltinGraph);
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 64;
			const auto Uploaded = Upload(Edit, AllocateBuffer(Edit, Desc, "Input"), eastl::vector<uint8_t>(64, 39));
			Edit.Keep(Clone(Edit, Uploaded));
			ASSERT_TRUE(Edit.Commit());
		}
		const auto BuiltinBytes = BuiltinGraph.Serialize();
		ASSERT_TRUE(BuiltinBytes);
		auto BuiltinDecoded = FArdaDependencyGraph::Deserialize(BuiltinBytes.mValue);
		ASSERT_TRUE(BuiltinDecoded);
		EXPECT_EQ(BuiltinDecoded.mValue->Serialize().mValue, BuiltinBytes.mValue);
		ASSERT_TRUE(BuiltinDecoded.mValue->Compile());
		EXPECT_EQ(BuiltinDecoded.mValue->GetTopology().GetNodeCount(), 2u);

		// Preprocessed archives preserve culling, topology and rule options.
		FArdaDependencyGraph PreGraph;
		{
			FArdaGraphEdit Edit(PreGraph);
			FArdaInductorOptions Options;
			Options.mMinimumAsyncChain = 7;
			Options.mFramesInFlight = 3;
			ASSERT_TRUE(Edit.SetOptions(Options));
			const auto Used = Edit.Invoke<FArdaArchiveTestNode>(FArdaArchiveTestParameters{}, "retained");
			Edit.Invoke<FArdaArchiveTestNode>(FArdaArchiveTestParameters{}, "discarded");
			Edit.Keep(Used.GetBuffer());
			ASSERT_TRUE(Edit.Commit());
		}
		auto Preprocessed = PreGraph.Preprocess();
		ASSERT_TRUE(Preprocessed);
		const auto PreBytes = Preprocessed.mValue->Serialize();
		ASSERT_TRUE(PreBytes);
		auto PreDecoded = FArdaDependencyGraph::Deserialize(PreBytes.mValue);
		ASSERT_TRUE(PreDecoded);
		ASSERT_TRUE(PreDecoded.mValue->IsPreprocessed());
		EXPECT_EQ(PreDecoded.mValue->GetOptions().mMinimumAsyncChain, 7u);
		EXPECT_EQ(PreDecoded.mValue->GetOptions().mFramesInFlight, 3u);
		const auto Discarded = PreDecoded.mValue->FindNode("discarded");
		ASSERT_TRUE(Discarded);
		EXPECT_TRUE(PreDecoded.mValue->GetTopology().TryGetNode(Discarded)->mPayload.mbCulled);
		EXPECT_EQ(PreDecoded.mValue->Serialize().mValue, PreBytes.mValue);
		EXPECT_TRUE(PreDecoded.mValue->Compile());
		EXPECT_TRUE(PreDecoded.mValue->GetTopology().TryGetNode(Discarded)->mPayload.mbCulled);
	}

	TEST(ArdaGraphSerialization, RejectsCorruptionSchemaChangesOpenEditsAndPrimitiveErrors)
	{
		FArdaDependencyGraph Graph;
		ASSERT_TRUE(RecordArchiveTestGraph(Graph));
		const auto Encoded = FArdaGraphSerialization::Serialize(Graph);
		ASSERT_TRUE(Encoded);

		// Truncation and trailing bytes.
		for (size_t Length = 0; Length < Encoded.mValue.size(); ++Length)
		{
			EXPECT_FALSE(FArdaDependencyGraph::Deserialize(Encoded.mValue.substr(0, Length))) << Length;
		}
		EXPECT_FALSE(FArdaGraphSerialization::Deserialize(Encoded.mValue + "x"));

		// Unknown node type & mismatched schema version.
		const eastl::string Type = "test.archive-output";
		const auto TypePos = Encoded.mValue.find(Type);
		ASSERT_NE(TypePos, eastl::string::npos);
		auto Unknown = Encoded.mValue;
		Unknown[TypePos] = 'X';
		EXPECT_EQ(FArdaGraphSerialization::Deserialize(Unknown).mStatus.mCode, EArdaRHIResult::Unsupported);
		auto ChangedVersion = Encoded.mValue;
		ChangedVersion[TypePos + Type.size()] = 4;
		EXPECT_EQ(FArdaGraphSerialization::Deserialize(ChangedVersion).mStatus.mCode, EArdaRHIResult::Unsupported);

		// Invalid resource references and renamed schema member.
		const auto Member = Encoded.mValue.find("mOutput");
		ASSERT_NE(Member, eastl::string::npos);
		auto InvalidRef = Encoded.mValue;
		for (size_t I = Member + 7; I < Member + 11; ++I)
		{
			InvalidRef[I] = static_cast<char>(0xff);
		}
		EXPECT_FALSE(FArdaGraphSerialization::Deserialize(InvalidRef));
		InvalidRef[Member + 7] = static_cast<char>(0xfe);
		EXPECT_FALSE(FArdaGraphSerialization::Deserialize(InvalidRef));
		auto ChangedSchema = Encoded.mValue;
		ChangedSchema[Member] = 'X';
		EXPECT_FALSE(FArdaGraphSerialization::Deserialize(ChangedSchema));

		// Open edits and unsupported native pointer writes.
		{
			FArdaGraphEdit OpenEdit(Graph);
			EXPECT_FALSE(Graph.Serialize());
		}
		FArdaGraphArchiveWriter PtrWriter;
		const void* Pointer = &Graph;
		PtrWriter.Write(Pointer);
		EXPECT_EQ(PtrWriter.GetStatus().mCode, EArdaRHIResult::Unsupported);

		// Invalid booleans, oversized collections, and out-of-range handles.
		FArdaGraphArchiveWriter BoolWriter;
		BoolWriter.WriteInteger(2, 1);
		FArdaGraphArchiveReader BoolReader(BoolWriter.GetData());
		bool bValue = false;
		BoolReader.Read(bValue);
		EXPECT_FALSE(BoolReader.GetStatus());

		FArdaGraphArchiveWriter CountWriter;
		CountWriter.WriteInteger(UINT64_MAX, 8);
		FArdaGraphArchiveReader CountReader(CountWriter.GetData());
		eastl::vector<uint8_t> Values;
		CountReader.Read(Values);
		EXPECT_FALSE(CountReader.GetStatus());
		EXPECT_TRUE(Values.empty());

		FArdaGraphArchiveWriter HandleWriter;
		HandleWriter.WriteInteger(7, 4);
		FArdaGraphArchiveReader ResReader(HandleWriter.GetData());
		EXPECT_FALSE(ResReader.ReadResource());
		EXPECT_FALSE(ResReader.GetStatus());
		FArdaGraphArchiveReader NodeReader(HandleWriter.GetData());
		EXPECT_FALSE(NodeReader.ReadNode());
		EXPECT_FALSE(NodeReader.GetStatus());
	}

	TEST(ArdaGraphSerialization, RestoresArrayFamiliesAndRejectsDuplicateLanes)
	{
		FArdaDependencyGraph Graph;
		{
			FArdaGraphEdit Edit(Graph);
			TArdaNodeArray<FArdaArchiveTestParameters> Parameters{{}, {}};
			ASSERT_EQ(Edit.Invoke<FArdaArchiveTestNode>(Parameters).size(), 2u);
			ASSERT_TRUE(Edit.Commit());
		}
		auto Encoded = FArdaGraphSerialization::Serialize(Graph);
		ASSERT_TRUE(Encoded);
		auto Decoded = FArdaGraphSerialization::Deserialize(Encoded.mValue);
		ASSERT_TRUE(Decoded);
		const auto& Topology = Decoded.mValue->GetTopology();
		const auto& First = Topology.TryGetNode(Topology.GetNodes()[0])->mPayload;
		const auto& Second = Topology.TryGetNode(Topology.GetNodes()[1])->mPayload;
		EXPECT_EQ(First.mArrayInvocation, Second.mArrayInvocation);
		EXPECT_EQ(First.mArrayLane, 0u);
		EXPECT_EQ(Second.mArrayLane, 1u);

		FArdaGraphArchiveWriter Signature;
		Signature.Fields(eastl::string("test.archive-output"), uint32_t{3});
		const auto FirstType = Encoded.mValue.find(Signature.GetData());
		const auto LastType = Encoded.mValue.find(Signature.GetData(), FirstType + Signature.GetData().size());
		ASSERT_NE(LastType, eastl::string::npos);
		const size_t PayloadSizeOffset = LastType + Signature.GetData().size();
		uint64_t PayloadBytes = 0;
		for (size_t Byte = 0; Byte < sizeof(uint64_t); ++Byte)
		{
			PayloadBytes |= uint64_t(static_cast<uint8_t>(Encoded.mValue[PayloadSizeOffset + Byte])) << (Byte * 8);
		}
		const auto LaneOffset =
		    PayloadSizeOffset + sizeof(uint64_t) + PayloadBytes + 1 + sizeof(uint32_t) + sizeof(uint64_t);
		ASSERT_LT(LaneOffset + sizeof(uint64_t), Encoded.mValue.size());
		for (size_t I = LaneOffset; I < LaneOffset + sizeof(uint64_t); ++I)
		{
			Encoded.mValue[I] = 0;
		}
		EXPECT_FALSE(FArdaGraphSerialization::Deserialize(Encoded.mValue));
	}

	// ================================
	// Pipeline description, feature requirements & rule archives
	// ================================

	TEST(ArdaGraphSerialization, PreservesPortablePipelinesAndRejectsMalformedRequirements)
	{
		FArdaDependencyNodeDesc Description;
		Description.mRequirements.mFeatures.Require("ray-tracing.pipeline");
		Description.mRequirements.mFeatures.Require("descriptor.resource-capacity", 48);
		Description.mRequirements.mFeatures.Require("test.flag-mask", 1, 4, 9);
		for (const auto Kind : {EArdaPipelineStateKind::Compute,
		         EArdaPipelineStateKind::Graphics,
		         EArdaPipelineStateKind::Meshlet,
		         EArdaPipelineStateKind::RayTracing,
		         EArdaPipelineStateKind::WorkGraph})
		{
			auto Config = eastl::make_shared<FArdaInductorPipelineConfiguration>();
			Config->mKind = Kind;
			Config->mCompute.mDesc.mPersistentCacheKey = 19;
			Config->mCompute.mDesc.mDebugName = "Compute override";
			auto& Graphics = Config->mGraphics.mDesc;
			Graphics.mTopology = EArdaRHIPrimitiveTopology::PatchList;
			Graphics.mPatchControlPoints = 3;
			Graphics.mSampleCount = 4;
			Graphics.mColorFormats = {EArdaRHIFormat::RGBA8UNorm};
			Graphics.mDepthStencilState.mbDepthWrite = false;
			Graphics.mRasterState.mbScissor = true;
			Graphics.mBlendState.mbAlphaToCoverage = true;
			Graphics.mBlendState.mTargets[0].mbEnable = true;
			Config->mMeshlet.mDesc.mSampleCount = 2;
			Config->mMeshlet.mDesc.mRasterState.mbFrontCounterClockwise = true;
			Config->mRayTracing.mDesc.mMaxPayloadSize = 96;
			Config->mRayTracing.mDesc.mMaxAttributeSize = 16;
			Config->mRayTracing.mDesc.mMaxRecursionDepth = 7;
			Config->mRayTracing.mDesc.mbAllowOpacityMicromaps = true;
			Config->mRayTracing.mDesc.mShaders.push_back({"Trace"});
			FArdaRHIRayTracingHitGroupDesc Group;
			Group.mExportName = "Procedural";
			Group.mbProceduralPrimitive = true;
			Config->mRayTracing.mDesc.mHitGroups.push_back(Group);
			Config->mWorkGraph.mDesc.mProgramName = "Program";
			Config->mWorkGraph.mDesc.mEntryPoint = "Entry";
			Config->mWorkGraph.mDesc.mMaxInputRecords = 31;
			Description.mPipelines.push_back({"Slot", 0, Kind, "", Config});
			FArdaInductorPipelineContribution Stage;
			Stage.mGroup = "Group";
			Stage.mConfiguration = Config;
			Description.mPipelineStages.push_back(eastl::move(Stage));
		}
		FArdaGraphArchiveWriter Writer;
		WriteArdaGraphDescription(Writer, Description);
		ASSERT_TRUE(Writer.GetStatus());
		FArdaDependencyNodeDesc Restored;
		FArdaGraphArchiveReader Reader(Writer.GetData());
		ReadArdaGraphDescription(Reader, Restored);
		ASSERT_TRUE(Reader.Finish());
		const auto& Features = Restored.mRequirements.mFeatures;
		ASSERT_EQ(Features.GetEntries().size(), 3u);
		EXPECT_TRUE(Features.Contains("ray-tracing.pipeline"));
		EXPECT_EQ(Features.GetEntries()[0].mMinimumValue, 48u);
		EXPECT_EQ(Features.GetEntries()[2].mRequiredBits, 4u);
		EXPECT_EQ(Features.GetEntries()[2].mMaximumValue, 9u);
		ASSERT_EQ(Restored.mPipelines.size(), 5u);
		ASSERT_EQ(Restored.mPipelineStages.size(), 5u);
		for (size_t I = 0; I < 5; ++I)
		{
			const auto& Orig = *Description.mPipelines[I].mConfiguration;
			const auto& Load = *Restored.mPipelines[I].mConfiguration;
			EXPECT_EQ(Load.mKind, Orig.mKind);
			if (Load.mKind == EArdaPipelineStateKind::Compute)
			{
				EXPECT_EQ(Load.mCompute.mDesc.mPersistentCacheKey, 19u);
				EXPECT_EQ(Load.mCompute.mDesc.mDebugName, "Compute override");
			}
			else if (Load.mKind == EArdaPipelineStateKind::Graphics)
			{
				EXPECT_TRUE(Load.mGraphics.mDesc == Orig.mGraphics.mDesc);
			}
			else if (Load.mKind == EArdaPipelineStateKind::Meshlet)
			{
				EXPECT_TRUE(Load.mMeshlet.mDesc == Orig.mMeshlet.mDesc);
			}
			else if (Load.mKind == EArdaPipelineStateKind::RayTracing)
			{
				EXPECT_TRUE(Load.mRayTracing.mDesc == Orig.mRayTracing.mDesc);
			}
			else
			{
				EXPECT_TRUE(Load.mWorkGraph.mDesc == Orig.mWorkGraph.mDesc);
			}
		}
		FArdaGraphArchiveWriter Reencoded;
		WriteArdaGraphDescription(Reencoded, Restored);
		EXPECT_EQ(Reencoded.GetData(), Writer.GetData());

		for (const auto& Invalid : {FArdaBackendFeatureRequirement{"Shader.Mesh"},
		         FArdaBackendFeatureRequirement{"test.limit", 5, 0, 4},
		         FArdaBackendFeatureRequirement{"test.mask", 5, 2, 5}})
		{
			FArdaDependencyNodeRequirements Requirements;
			Requirements.mFeatures = {Invalid};
			FArdaGraphArchiveWriter BadWriter;
			WriteArdaGraphRequirements(BadWriter, Requirements);
			EXPECT_EQ(BadWriter.GetStatus().mCode, EArdaRHIResult::InvalidArgument);

			FArdaGraphArchiveWriter Raw;
			Raw.WriteInteger(1, 8);
			Raw.Fields(Invalid.mName, Invalid.mMinimumValue, Invalid.mRequiredBits, Invalid.mMaximumValue);
			FArdaGraphArchiveReader BadReader(Raw.GetData());
			ReadArdaGraphRequirements(BadReader, Requirements);
			EXPECT_EQ(BadReader.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
			EXPECT_NE(BadReader.GetStatus().mMessage.find("invalid name or impossible bounds"), eastl::string::npos);
		}
	}

	TEST(ArdaGraphRuleArchive, RoundTripsOptionsBuiltinRulesAndCustomCodecs)
	{
		FArdaInductorOptions Original;
		Original.mObjective = EArdaInductorObjective::Memory;
		Original.mSearchMode = EArdaInductorSearchMode::Greedy;
		Original.mMaxVramBytes = 87654321;
		Original.mMinimumAsyncChain = 7;
		Original.mMinimumAsyncSlack = 9;
		Original.mMaxSearchStates = 567;
		Original.mFramesInFlight = 3;
		Original.mCudaGraphMode = EArdaCudaGraphMode::Require;
		Original.mCudaHandoffCost = 13;
		Original.mAliasSubmissionCost = 17;
		Original.mbEnableGpuTiming = true;
		Original.mGpuTimingEmaAlpha = 0.625;
		Original.mGpuTimingSampleInterval = 19;
		Original.mGpuTimingHistoryCapacity = 23;
		Original.mbEnableCopyQueue = false;
		Original.mbEnableAsyncCompute = false;
		Original.mRules.mPreprocessRules = {MakeArdaGraphRule<FArdaKeepAllNodesRule>()};
		Original.mRules.mCompileRules = {MakeArdaGraphRule<FArdaMinimizeMemoryRule>(1234),
		    MakeArdaGraphRule<FArdaPlanMemoryRule>(true),
		    MakeArdaGraphRule<FArdaAssignQueuesRule>(false, true),
		    MakeArdaGraphRule<FArdaMinimizeMemoryRule>(5678),
		    MakeArdaGraphRule<FArdaGraphicsQueueRule>()};
		FArdaGraphArchiveWriter Writer;
		ASSERT_TRUE(WriteArdaGraphOptions(Writer, Original));
		FArdaGraphArchiveReader Reader(Writer.GetData());
		FArdaInductorOptions Loaded;
		ASSERT_TRUE(ReadArdaGraphOptions(Reader, Loaded));
		ASSERT_TRUE(Reader.Finish());
#define ARDA_EXPECT_OPT(Field) EXPECT_EQ(Loaded.Field, Original.Field)
		ARDA_EXPECT_OPT(mObjective);
		ARDA_EXPECT_OPT(mSearchMode);
		ARDA_EXPECT_OPT(mMaxVramBytes);
		ARDA_EXPECT_OPT(mMinimumAsyncChain);
		ARDA_EXPECT_OPT(mMinimumAsyncSlack);
		ARDA_EXPECT_OPT(mMaxSearchStates);
		ARDA_EXPECT_OPT(mFramesInFlight);
		ARDA_EXPECT_OPT(mCudaGraphMode);
		ARDA_EXPECT_OPT(mCudaHandoffCost);
		ARDA_EXPECT_OPT(mAliasSubmissionCost);
		ARDA_EXPECT_OPT(mbEnableGpuTiming);
		ARDA_EXPECT_OPT(mGpuTimingEmaAlpha);
		ARDA_EXPECT_OPT(mGpuTimingSampleInterval);
		ARDA_EXPECT_OPT(mGpuTimingHistoryCapacity);
		ARDA_EXPECT_OPT(mbEnableCopyQueue);
		ARDA_EXPECT_OPT(mbEnableAsyncCompute);
#undef ARDA_EXPECT_OPT
		ASSERT_EQ(Loaded.mRules.mPreprocessRules.size(), 1u);
		EXPECT_STREQ(Loaded.mRules.mPreprocessRules[0]->GetName(), FArdaKeepAllNodesRule::GetRuleName());
		ASSERT_EQ(Loaded.mRules.mCompileRules.size(), 5u);
		const auto* First = dynamic_cast<const FArdaMinimizeMemoryRule*>(Loaded.mRules.mCompileRules[0].get());
		const auto* Memory = dynamic_cast<const FArdaPlanMemoryRule*>(Loaded.mRules.mCompileRules[1].get());
		const auto* Queues = dynamic_cast<const FArdaAssignQueuesRule*>(Loaded.mRules.mCompileRules[2].get());
		const auto* Second = dynamic_cast<const FArdaMinimizeMemoryRule*>(Loaded.mRules.mCompileRules[3].get());
		ASSERT_TRUE(First && Memory && Queues && Second);
		EXPECT_EQ(First->mSearchBudget, 1234u);
		EXPECT_TRUE(Memory->mbAllowSerialization);
		EXPECT_FALSE(Queues->mbEnableCopy);
		EXPECT_TRUE(Queues->mbEnableCompute);
		EXPECT_EQ(Second->mSearchBudget, 5678u);
		EXPECT_NE(dynamic_cast<const FArdaGraphicsQueueRule*>(Loaded.mRules.mCompileRules[4].get()), nullptr);

		// Application rule codec roundtrip and version mismatch rejection.
		ASSERT_TRUE(RegisterArdaGraphRuleArchive<FArdaPortableRule>(
		    FArdaPortableRule::GetRuleName(),
		    2,
		    [](FArdaGraphArchiveWriter& Archive, const FArdaPortableRule& Rule)
		    {
			    Archive.Fields(Rule.mLabel, Rule.mSelection);
			    return Archive.GetStatus();
		    },
		    [](FArdaGraphArchiveReader& Archive) -> TArdaRHIResult<eastl::shared_ptr<const FArdaPortableRule>>
		    {
			    auto Rule = eastl::make_shared<FArdaPortableRule>();
			    Archive.Fields(Rule->mLabel, Rule->mSelection);
			    return {eastl::move(Rule), Archive.GetStatus()};
		    }));
		auto Rule = eastl::make_shared<FArdaPortableRule>();
		Rule->mLabel = "selected nodes";
		Rule->mSelection = {9, 2, 7};
		FArdaInductorOptions Custom;
		Custom.mRules.mPreprocessRules = {Rule};
		FArdaGraphArchiveWriter CustomWriter;
		ASSERT_TRUE(WriteArdaGraphOptions(CustomWriter, Custom));
		FArdaGraphArchiveReader CustomReader(CustomWriter.GetData());
		ASSERT_TRUE(ReadArdaGraphOptions(CustomReader, Loaded));
		ASSERT_TRUE(CustomReader.Finish());
		const auto* Typed = dynamic_cast<const FArdaPortableRule*>(Loaded.mRules.mPreprocessRules.front().get());
		ASSERT_NE(Typed, nullptr);
		EXPECT_EQ(Typed->mLabel, Rule->mLabel);
		EXPECT_EQ(Typed->mSelection, Rule->mSelection);

		auto BadVer = CustomWriter.GetData();
		const eastl::string Name = FArdaPortableRule::GetRuleName();
		const auto Offset = BadVer.find(Name);
		ASSERT_NE(Offset, eastl::string::npos);
		BadVer[Offset + Name.size()] = 3;
		FArdaGraphArchiveReader BadReader(BadVer);
		EXPECT_EQ(ReadArdaGraphOptions(BadReader, Loaded).mCode, EArdaRHIResult::Unsupported);

		// Unregistered rule must fail rather than falling back to defaults.
		FArdaInductorOptions Unregistered;
		Unregistered.mRules.mCompileRules.push_back(MakeArdaGraphRule<FArdaUnregisteredArchiveRule>());
		FArdaGraphArchiveWriter UnregWriter;
		EXPECT_EQ(WriteArdaGraphOptions(UnregWriter, Unregistered).mCode, EArdaRHIResult::Unsupported);
		EXPECT_FALSE(UnregWriter.GetStatus());
	}

	// ================================
	// External resource & external value slots
	// ================================

	TEST(ArdaGraphSerialization, ExternalResourceSlotsValidateNamesShapesRebindingAndCompileGating)
	{
		// Empty external import names are rejected.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			EXPECT_FALSE(BindBuffer(E, MakeArchiveBuffer(), {}));
			EXPECT_FALSE(E.Commit());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			EXPECT_FALSE(BindTexture(E, MakeArchiveTexture(), {}));
			EXPECT_FALSE(E.Commit());
		}
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit E(G);
			const FArdaRHIAccelStructRef AS(new FArdaFakeAccelStruct(FArdaRHIAccelStructDesc{}));
			EXPECT_FALSE(BindAccelerationStructure(E, AS, {}));
			EXPECT_FALSE(E.Commit());
		}

		// Bound slots roundtrip unbound and validate replacement types/sizes.
		FArdaDependencyGraph Graph;
		const auto Buffer = MakeArchiveBuffer();
		const auto Texture = MakeArchiveTexture();
		FArdaRHIAccelStructDesc AsDesc;
		AsDesc.mbTopLevel = true;
		AsDesc.mTopLevelMaxInstances = 32;
		const FArdaRHIAccelStructRef Structure(new FArdaFakeAccelStruct(AsDesc));
		{
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(BindBuffer(Edit, Buffer, "Shared buffer"));
			ASSERT_TRUE(BindTexture(Edit, Texture, "Shared texture"));
			ASSERT_TRUE(BindAccelerationStructure(Edit, Structure, "Shared scene"));
			ASSERT_TRUE(Edit.Commit());
		}
		const auto Encoded = Graph.Serialize();
		ASSERT_TRUE(Encoded);
		auto Loaded = FArdaDependencyGraph::Deserialize(Encoded.mValue);
		ASSERT_TRUE(Loaded);
		const auto Slots = Loaded.mValue->GetExternalResourceSlots(true);
		ASSERT_EQ(Slots.size(), 3u);
		EXPECT_EQ(Slots[0].mExternalKind, EArdaGraphExternalResourceKind::Buffer);
		EXPECT_EQ(Slots[0].mBuffer.mByteSize, 64u);
		EXPECT_EQ(Slots[1].mExternalKind, EArdaGraphExternalResourceKind::Texture);
		EXPECT_EQ(Slots[1].mTexture.mWidth, 8u);
		EXPECT_EQ(Slots[2].mExternalKind, EArdaGraphExternalResourceKind::AccelerationStructure);
		EXPECT_EQ(Slots[2].mAccelerationStructure.mTopLevelMaxInstances, 32u);
		for (const auto& Slot : Slots)
		{
			EXPECT_FALSE(Slot.HasExternalBinding());
		}
		EXPECT_FALSE(Loaded.mValue->BindExternalResource("Missing", Buffer));
		EXPECT_FALSE(Loaded.mValue->BindExternalResource("Shared buffer", MakeArchiveBuffer(128)));
		EXPECT_FALSE(Loaded.mValue->BindExternalResource("Shared buffer", Texture));
		EXPECT_FALSE(Loaded.mValue->BindExternalResource("Shared buffer", FArdaRHIBufferRef{}));
		ASSERT_TRUE(Loaded.mValue->BindExternalResource("Shared buffer", MakeArchiveBuffer()));
		ASSERT_TRUE(Loaded.mValue->BindExternalResource("Shared texture", Texture));
		ASSERT_TRUE(Loaded.mValue->BindExternalResource("Shared scene", Structure));
		EXPECT_TRUE(Loaded.mValue->GetExternalResourceSlots(true).empty());
		EXPECT_EQ(Loaded.mValue->Serialize().mValue, Encoded.mValue);

		// Rebinding preserves slot identity and rejects hidden native aliases.
		FArdaDependencyGraph AliasGraph;
		const auto First = MakeArchiveBuffer();
		const auto Second = MakeArchiveBuffer();
		{
			FArdaGraphEdit Edit(AliasGraph);
			ASSERT_TRUE(BindBuffer(Edit, First, "First"));
			ASSERT_TRUE(BindBuffer(Edit, Second, "Second"));
			ASSERT_TRUE(Edit.Commit());
		}
		const auto Before = AliasGraph.Serialize();
		ASSERT_TRUE(Before);
		EXPECT_FALSE(AliasGraph.BindExternalResource("Second", First));
		const auto Replacement = MakeArchiveBuffer();
		ASSERT_TRUE(AliasGraph.BindExternalResource("First", Replacement));
		ASSERT_TRUE(AliasGraph.BindExternalResource("Second", First));
		EXPECT_EQ(AliasGraph.GetExternalResourceSlots()[0].mExternalBuffer, Replacement);
		EXPECT_EQ(AliasGraph.GetExternalResourceSlots()[1].mExternalBuffer, First);
		EXPECT_EQ(AliasGraph.Serialize().mValue, Before.mValue);

		// Unbound slots allow preprocessing, report their name on compile, and compile once bound.
		FArdaDependencyGraph Gated;
		{
			FArdaGraphEdit Edit(Gated);
			Edit.Keep(Clone(Edit, BindBuffer(Edit, MakeArchiveBuffer(), "Frame source")));
			ASSERT_TRUE(Edit.Commit());
		}
		auto GatedLoaded = FArdaDependencyGraph::Deserialize(Gated.Serialize().mValue);
		ASSERT_TRUE(GatedLoaded);
		auto GatedPre = GatedLoaded.mValue->Preprocess();
		ASSERT_TRUE(GatedPre);
		const auto Missing = GatedPre.mValue->Compile();
		ASSERT_FALSE(Missing);
		EXPECT_NE(Missing.mMessage.find("Frame source"), eastl::string::npos);
		auto Restored = FArdaDependencyGraph::Deserialize(GatedPre.mValue->Serialize().mValue);
		ASSERT_TRUE(Restored);
		EXPECT_TRUE(Restored.mValue->IsPreprocessed());
		ASSERT_TRUE(Restored.mValue->BindExternalResource("Frame source", MakeArchiveBuffer()));
		EXPECT_TRUE(Restored.mValue->Compile());
	}

	TEST(ArdaGraphSerialization, OfflineExternalShapesAndTypedAccelStructSlots)
	{
		FArdaDependencyGraph Offline;
		FArdaRHIBufferDesc BufDesc;
		BufDesc.mByteSize = 64;
		BufDesc.mUsage = EArdaRHIBufferUsage::None;
		FArdaRHITextureDesc TexDesc;
		TexDesc.mWidth = TexDesc.mHeight = 8;
		TexDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
		TexDesc.mUsage = EArdaRHITextureUsage::None;
		FArdaRHIAccelStructDesc AsDesc;
		AsDesc.mbTopLevel = true;
		AsDesc.mTopLevelMaxInstances = 8;
		AsDesc.mBuildFlags = EArdaRHIAccelStructBuildFlags::AllowCompaction;
		{
			FArdaGraphEdit Edit(Offline);
			ASSERT_TRUE(DeclareExternalBuffer(Edit, BufDesc, "Offline buffer"));
			ASSERT_TRUE(DeclareExternalTexture(Edit, TexDesc, "Offline texture"));
			const auto Source = DeclareExternalAccelerationStructure(Edit, AsDesc, "Source scene");
			const auto Copy = DeclareExternalAccelerationStructure(Edit, AsDesc, "Copied scene");
			AsDesc.mResultSizeOverride = 1024;
			const auto Compact = DeclareExternalAccelerationStructure(Edit, AsDesc, "Compact scene");
			ASSERT_TRUE(CopyTo(Edit, Source, Copy));
			FArdaMemoryCompactAccelerationStructureParameters CompactParams;
			CompactParams.mSource = Source;
			CompactParams.mDestination = Compact;
			ASSERT_TRUE(CompactAccelerationStructure(Edit, CompactParams));
			ASSERT_TRUE(Edit.Commit()) << Edit.GetStatus().mMessage.c_str();
		}
		EXPECT_EQ(Offline.GetExternalResourceSlots(true).size(), 5u);
		auto Pre = Offline.Preprocess();
		ASSERT_TRUE(Pre);
		auto Restored = FArdaDependencyGraph::Deserialize(Pre.mValue->Serialize().mValue);
		ASSERT_TRUE(Restored);
		EXPECT_EQ(Restored.mValue->GetExternalResourceSlots(true).size(), 5u);
		{
			FArdaGraphEdit Edit(*Restored.mValue);
			const auto Slot = Edit.GetGraph().FindResource("Source scene");
			ASSERT_TRUE(Slot);
			EXPECT_FALSE(Edit.UseBuffer(Slot));
			EXPECT_NE(Edit.GetStatus().mMessage.find("wrong resource kind"), eastl::string::npos);
		}
		ASSERT_TRUE(Restored.mValue->BindExternalResource("Offline buffer", MakeArchiveBuffer()));
		ASSERT_TRUE(Restored.mValue->BindExternalResource("Offline texture", MakeArchiveTexture()));
		AsDesc.mResultSizeOverride = 0;
		ASSERT_TRUE(Restored.mValue->BindExternalResource("Source scene",
		    FArdaRHIAccelStructRef(new FArdaFakeAccelStruct(AsDesc))));
		ASSERT_TRUE(Restored.mValue->BindExternalResource("Copied scene",
		    FArdaRHIAccelStructRef(new FArdaFakeAccelStruct(AsDesc))));
		AsDesc.mResultSizeOverride = 1024;
		ASSERT_TRUE(Restored.mValue->BindExternalResource("Compact scene",
		    FArdaRHIAccelStructRef(new FArdaFakeAccelStruct(AsDesc))));
		EXPECT_TRUE(Restored.mValue->GetExternalResourceSlots(true).empty());
	}

	TEST(ArdaGraphSerialization, ExternalValuesCheckTypesRetainUnboundNamesAndPreserveNestedAdmissions)
	{
		// Named raw pointers and type validation.
		uint32_t Value = 7;
		FArdaDependencyGraph PtrGraph;
		{
			FArdaGraphEdit Edit(PtrGraph);
			ASSERT_TRUE(ArchivedPointer(Edit, FArdaExternalPointerParameters{&Value}));
			ASSERT_TRUE(Edit.Commit());
		}
		EXPECT_FALSE(PtrGraph.Serialize());
		ASSERT_TRUE(PtrGraph.BindExternalValue("Counter", &Value, "application.counter"));
		auto PtrLoaded = FArdaDependencyGraph::Deserialize(PtrGraph.Serialize().mValue);
		ASSERT_TRUE(PtrLoaded);
		const auto Slots = PtrLoaded.mValue->GetExternalValueSlots(true);
		ASSERT_EQ(Slots.size(), 1u);
		EXPECT_EQ(Slots[0].mName, "Counter");
		EXPECT_EQ(Slots[0].mTypeName, "application.counter");
		double Wrong = 0;
		EXPECT_FALSE(PtrLoaded.mValue->BindExternalValue("Counter", &Wrong));
		EXPECT_FALSE(PtrLoaded.mValue->BindExternalValue("Counter", &Value, "other.counter"));
		ASSERT_TRUE(PtrLoaded.mValue->BindExternalValue("Counter", &Value));
		EXPECT_TRUE(PtrLoaded.mValue->GetExternalValueSlots(true).empty());

		// Unbound preprocessed host slots retain names across re-serialization.
		const auto Original = eastl::make_shared<eastl::vector<uint8_t>>(1, 17);
		FArdaDependencyGraph ReadbackGraph;
		ASSERT_TRUE(RecordExternalReadback(ReadbackGraph, Original));
		ASSERT_TRUE(ReadbackGraph.BindExternalValue("Readback bytes", Original, "host.bytes"));
		auto Loaded = FArdaDependencyGraph::Deserialize(ReadbackGraph.Serialize().mValue);
		ASSERT_TRUE(Loaded);
		auto Preprocessed = Loaded.mValue->Preprocess();
		ASSERT_TRUE(Preprocessed);
		auto Reloaded = FArdaDependencyGraph::Deserialize(Preprocessed.mValue->Serialize().mValue);
		ASSERT_TRUE(Reloaded);
		ASSERT_EQ(Reloaded.mValue->GetExternalValueSlots(true).size(), 1u);
		EXPECT_EQ(Reloaded.mValue->GetExternalValueSlots(true)[0].mName, "Readback bytes");
		const auto Missing = Reloaded.mValue->Compile();
		EXPECT_FALSE(Missing);
		EXPECT_NE(Missing.mMessage.find("Readback bytes"), eastl::string::npos);
		const auto Replacement = eastl::make_shared<eastl::vector<uint8_t>>();
		ASSERT_TRUE(Reloaded.mValue->BindExternalValue("Readback bytes", Replacement));
		const auto Readback = Reloaded.mValue->FindNode("Readback");
		const auto& Params = *static_cast<const FArdaMemoryReadbackBufferParameters*>(
		    Reloaded.mValue->GetTopology().TryGetNode(Readback)->mPayload.mSourceParameters.get());
		EXPECT_EQ(Params.mDestination, Replacement);
		EXPECT_EQ(*Original, (eastl::vector<uint8_t>{17}));

		// Preprocessed nested archives preserve removed interface admissions.
		FArdaDependencyGraph NestedGraph;
		eastl::string OuterOutputName;
		ASSERT_TRUE(RecordExternalReadback(NestedGraph, Original, true, &OuterOutputName));
		ASSERT_TRUE(NestedGraph.BindExternalValue("Readback bytes", Original, "host.bytes"));
		auto NestedPre = NestedGraph.Preprocess();
		ASSERT_TRUE(NestedPre);
		EXPECT_FALSE(NestedPre.mValue->FindNode("Nested root"));
		const auto NestedBytes = NestedPre.mValue->Serialize();
		ASSERT_TRUE(NestedBytes);
		auto NestedRestored = FArdaDependencyGraph::Deserialize(NestedBytes.mValue);
		ASSERT_TRUE(NestedRestored);
		const auto NestedReadback = NestedRestored.mValue->FindNode("Readback");
		const auto& NestedParams = *static_cast<const FArdaMemoryReadbackBufferParameters*>(
		    NestedRestored.mValue->GetTopology().TryGetNode(NestedReadback)->mPayload.mSourceParameters.get());
		const auto OuterOutput = NestedRestored.mValue->FindResource(OuterOutputName);
		ASSERT_TRUE(OuterOutput);
		EXPECT_EQ(NestedRestored.mValue->FindResource(OuterOutput),
		    NestedRestored.mValue->FindResource(NestedParams.mSource));
		EXPECT_EQ(NestedRestored.mValue->Serialize().mValue, NestedBytes.mValue);
		ASSERT_TRUE(
		    NestedRestored.mValue->BindExternalValue("Readback bytes", eastl::make_shared<eastl::vector<uint8_t>>()));
		auto Compiled = FArdaInductor::Compile(*NestedRestored.mValue);
		ASSERT_TRUE(Compiled);
		EXPECT_EQ(Compiled.mValue.mSubgraphAdmissions.size(), 3u);
	}

	// ================================
	// GPU archive execution (external values, offline native slots, subgraphs, preparation boundary)
	// ================================

	class FArdaGraphSerializationGpu : public FArdaTestBackendFixture
	{
	};

	TEST_P(FArdaGraphSerializationGpu, ExternalReadbackRebindingAndNamedCallbackResolution)
	{
		const auto Original = eastl::make_shared<eastl::vector<uint8_t>>(1, 17);
		FArdaDependencyGraph Source;
		ASSERT_TRUE(RecordExternalReadback(Source, Original));
		ASSERT_TRUE(Source.BindExternalValue("Readback bytes", Original, "host.bytes"));
		auto Loaded = FArdaDependencyGraph::Deserialize(Source.Serialize().mValue, mDevice);
		ASSERT_TRUE(Loaded);
		auto Prepared = Loaded.mValue->Preprocess();
		ASSERT_TRUE(Prepared);
		for (uint32_t Pass = 0; Pass < 2; ++Pass)
		{
			const auto Destination = eastl::make_shared<eastl::vector<uint8_t>>();
			ASSERT_TRUE(Prepared.mValue->BindExternalValue("Readback bytes", Destination));
			ASSERT_TRUE(Prepared.mValue->Compile());
			ASSERT_TRUE(Prepared.mValue->Execute().mStatus);
			EXPECT_EQ(*Destination, eastl::vector<uint8_t>(64, 93));
			EXPECT_EQ(*Original, (eastl::vector<uint8_t>{17}));
		}

		// Named callback resolves destination context even after source/graph release.
		uint32_t SourceValue = 0;
		uint32_t DestinationValue = 0;
		FArdaDependencyGraph CallbackGraph;
		ASSERT_TRUE(CallbackGraph.BindExternalValue("On recorded",
		    FArdaArchiveCallback(
		        [&](uint32_t Value)
		        {
			        SourceValue += Value;
		        }),
		    "callback.counter"));
		{
			FArdaGraphEdit Edit(CallbackGraph);
			ASSERT_TRUE(ArchivedCallback(Edit, FArdaExternalCallbackParameters{{"On recorded"}, 41}));
			ASSERT_TRUE(Edit.Commit());
		}
		auto CbLoaded = FArdaDependencyGraph::Deserialize(CallbackGraph.Serialize().mValue, mDevice);
		ASSERT_TRUE(CbLoaded);
		ASSERT_TRUE(CbLoaded.mValue->BindExternalValue("On recorded",
		    FArdaArchiveCallback(
		        [&](uint32_t Value)
		        {
			        DestinationValue += Value;
		        })));
		auto CbPrepared = CbLoaded.mValue->Preprocess();
		ASSERT_TRUE(CbPrepared);
		auto CbCompiled = FArdaInductor::Compile(*CbPrepared.mValue);
		ASSERT_TRUE(CbCompiled);
		FArdaGraphExecutor Executor(eastl::move(CbCompiled.mValue));
		CbLoaded.mValue.reset();
		CbPrepared.mValue.reset();
		ASSERT_TRUE(Executor.Execute().mStatus);
		EXPECT_EQ(SourceValue, 0u);
		EXPECT_EQ(DestinationValue, 41u);
	}

	TEST_P(FArdaGraphSerializationGpu, PreprocessedNestedAndOfflineNativeSlotsExecute)
	{
		// Preprocessed nested archive executes after graph object is dropped.
		const auto Original = eastl::make_shared<eastl::vector<uint8_t>>(1, 17);
		FArdaDependencyGraph NestedSource;
		ASSERT_TRUE(RecordExternalReadback(NestedSource, Original, true));
		ASSERT_TRUE(NestedSource.BindExternalValue("Readback bytes", Original, "host.bytes"));
		auto NestedPre = NestedSource.Preprocess();
		ASSERT_TRUE(NestedPre);
		auto Restored = FArdaDependencyGraph::Deserialize(NestedPre.mValue->Serialize().mValue, mDevice);
		ASSERT_TRUE(Restored);
		const auto Destination = eastl::make_shared<eastl::vector<uint8_t>>();
		ASSERT_TRUE(Restored.mValue->BindExternalValue("Readback bytes", Destination));
		auto Compiled = FArdaInductor::Compile(*Restored.mValue);
		ASSERT_TRUE(Compiled);
		EXPECT_EQ(Compiled.mValue.mSubgraphAdmissions.size(), 3u);
		FArdaGraphExecutor NestedExec(eastl::move(Compiled.mValue));
		Restored.mValue.reset();
		ASSERT_TRUE(NestedExec.Execute().mStatus);
		EXPECT_EQ(*Destination, eastl::vector<uint8_t>(64, 93));
		EXPECT_EQ(*Original, (eastl::vector<uint8_t>{17}));

		// Offline external buffer slot bound to destination device storage.
		FArdaRHIBufferDesc Expected;
		Expected.mByteSize = 64;
		Expected.mUsage = EArdaRHIBufferUsage::None;
		FArdaDependencyGraph OfflineSource;
		{
			FArdaGraphEdit Edit(OfflineSource);
			const auto Buffer = DeclareExternalBuffer(Edit, Expected, "Device buffer");
			Upload(Edit, Buffer, eastl::vector<uint8_t>(64, 57));
			FArdaMemoryReadbackBufferParameters Readback;
			Readback.mSource = Buffer;
			Readback.mDestination = Original;
			ASSERT_TRUE(ReadbackBuffer(Edit, Readback));
			ASSERT_TRUE(Edit.Commit());
		}
		ASSERT_TRUE(OfflineSource.BindExternalValue("Readback bytes", Original, "host.bytes"));
		auto OfflinePre = OfflineSource.Preprocess();
		ASSERT_TRUE(OfflinePre);
		auto OfflineLoaded = FArdaDependencyGraph::Deserialize(OfflinePre.mValue->Serialize().mValue);
		ASSERT_TRUE(OfflineLoaded);
		const auto Native = mDevice->CreateBuffer(Expected);
		ASSERT_TRUE(Native);
		const auto OfflineOut = eastl::make_shared<eastl::vector<uint8_t>>();
		ASSERT_TRUE(OfflineLoaded.mValue->BindExternalResource("Device buffer", Native.mValue));
		ASSERT_TRUE(OfflineLoaded.mValue->BindExternalValue("Readback bytes", OfflineOut));
		auto OfflineCompiled = FArdaInductor::Compile(*OfflineLoaded.mValue, mDevice);
		ASSERT_TRUE(OfflineCompiled);
		FArdaGraphExecutor OfflineExec(eastl::move(OfflineCompiled.mValue));
		OfflineLoaded.mValue.reset();
		ASSERT_TRUE(OfflineExec.Execute().mStatus);
		EXPECT_EQ(*OfflineOut, eastl::vector<uint8_t>(64, 57));
	}

	TEST_P(FArdaGraphSerializationGpu, LoadingDefersPreparationAndRestoredSubgraphsExecuteIndependently)
	{
		// Deserialize and Preprocess must never invoke Prepare or CreateInstance.
		eastl::string PrepBytes;
		{
			FArdaDependencyGraph Source(mDevice);
			FArdaGraphEdit Edit(Source);
			ASSERT_TRUE(ArchivedPreparation(Edit, FArdaArchivePreparationParameters{}, "Prepared work"));
			ASSERT_TRUE(Edit.Commit());
			PrepBytes = Source.Serialize().mValue;
		}
		ArchiveImmutablePreparations = 0;
		ArchiveMutablePreparations = 0;
		auto Offline = FArdaDependencyGraph::Deserialize(PrepBytes);
		ASSERT_TRUE(Offline);
		ASSERT_TRUE(FArdaDependencyGraph::Deserialize(PrepBytes, mDevice));
		EXPECT_EQ(ArchiveImmutablePreparations, 0u);
		EXPECT_EQ(ArchiveMutablePreparations, 0u);
		auto PrepPre = Offline.mValue->Preprocess();
		ASSERT_TRUE(PrepPre);
		EXPECT_EQ(ArchiveImmutablePreparations, 0u);
		EXPECT_EQ(ArchiveMutablePreparations, 0u);
		auto PrepCompiled = FArdaInductor::Compile(*PrepPre.mValue, mDevice);
		ASSERT_TRUE(PrepCompiled);
		EXPECT_EQ(ArchiveImmutablePreparations, 1u);
		EXPECT_EQ(ArchiveMutablePreparations, 1u);
		EXPECT_TRUE(FArdaGraphExecutor(eastl::move(PrepCompiled.mValue)).Execute().mStatus);

		// Restored nested subgraphs + passthrough execute independent outputs across multiple frames.
		eastl::string SubgraphArchive;
		{
			FArdaDependencyGraph Source;
			FArdaGraphEdit Edit(Source);
			const auto Producer = ArchivedNested(Edit, FArdaArchivedNestedParameters{3, 42}, "Producer");
			const auto First =
			    ArchivedPassthrough(Edit, FArdaArchivedPassthroughParameters{Producer.GetBuffer()}, "First");
			const auto Second = ArchivedNested(Edit, FArdaArchivedNestedParameters{2, 91}, "Second");
			ASSERT_TRUE(First && Second);
			Edit.Keep(First.GetBuffer());
			Edit.Keep(Second.GetBuffer());
			ASSERT_TRUE(Edit.Commit());
			SubgraphArchive = Source.Serialize().mValue;
			ASSERT_TRUE(Source.Compile());
			const auto ProcessedBytes = Source.Serialize();
			ASSERT_TRUE(ProcessedBytes);
			auto Processed = FArdaDependencyGraph::Deserialize(ProcessedBytes.mValue);
			ASSERT_TRUE(Processed);
			EXPECT_TRUE(Processed.mValue->IsPreprocessed());
			EXPECT_EQ(Processed.mValue->GetTopology().GetNodeCount(), Source.GetTopology().GetNodeCount());
			EXPECT_EQ(Processed.mValue->Serialize().mValue, ProcessedBytes.mValue);
		}
		auto Restored = FArdaGraphSerialization::Deserialize(SubgraphArchive, mDevice);
		ASSERT_TRUE(Restored);
		auto& Graph = *Restored.mValue;
		ASSERT_EQ(Graph.GetTopology().GetNodes().size(), 3u);
		FArdaGraphEdit Edit(Graph);
		const auto FirstBytes =
		    Readback(Edit, Edit.UseBuffer(Graph.FindOutput(Graph.FindNode("First"), "Destination")));
		const auto SecondBytes =
		    Readback(Edit, Edit.UseBuffer(Graph.FindOutput(Graph.FindNode("Second"), "Destination")));
		ASSERT_TRUE(Edit.Commit());
		ASSERT_TRUE(Graph.Compile());
		for (uint32_t Frame = 0; Frame < 2; ++Frame)
		{
			ASSERT_TRUE(Graph.Execute().mStatus);
			EXPECT_EQ(*FirstBytes, eastl::vector<uint8_t>(64, 42));
			EXPECT_EQ(*SecondBytes, eastl::vector<uint8_t>(64, 91));
		}
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaGraphSerializationGpu);
}

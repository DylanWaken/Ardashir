#include "ArdaBackend.h"
#include "ArdaDependencyGraph.h"
#include "ArdaTestBackend.h"
#include "FileOperations/ArdaFileOperations.h"
#include "Graph/Resources/ArdaGraphTensor.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>

namespace arda
{
	namespace
	{
		// ================================
		// Package binding & state-dict builders
		// ================================

		TArdaRHIResult<eastl::shared_ptr<const FArdaGraphPackage>> MakePackageBindingTestPackage(
		    bool bSharedStorage = false,
		    uint8_t InputRole = 1)
		{
			FArdaGraphArchiveWriter Archive;
			Archive.WriteBytes("ARDAGPU\0", 8);
			Archive.Fields(uint32_t{4}, eastl::string("binding-validation"), uint64_t(bSharedStorage ? 1 : 2));
			Archive.Fields(eastl::string("input-storage"), uint64_t{64}, eastl::vector<uint8_t>{});
			if (!bSharedStorage)
			{
				Archive.Fields(eastl::string("output-storage"), uint64_t{64}, eastl::vector<uint8_t>{});
			}
			Archive.Write(uint64_t{2});
			for (uint32_t Index = 0; Index < 2; ++Index)
			{
				Archive.Fields(eastl::string(Index ? "output" : "input"),
				    bSharedStorage ? uint32_t{0} : Index,
				    Index ? uint8_t{2} : InputRole,
				    EArdaRHIDataType::Float32,
				    eastl::vector<uint64_t>{4},
				    eastl::vector<int64_t>{1},
				    uint64_t{0});
			}
			Archive.Fields(uint64_t{0},
			    uint64_t{1},
			    uint8_t{1},
			    uint32_t(bSharedStorage ? 0 : 1),
			    uint64_t{0},
			    uint64_t{64},
			    eastl::vector<uint8_t>{0},
			    uint64_t{0});
			return FArdaGraphPackage::Deserialize(Archive.GetData());
		}

		FArdaGraphBuffer AllocateInteropBuffer(FArdaGraphEdit& Edit, uint64_t ByteSize = 128)
		{
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = ByteSize;
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource;
			Desc.mbExternalComputeInterop = true;
			return AllocateBuffer(Edit, Desc);
		}

		FArdaGraphTensor MakeFloat4Tensor(FArdaGraphBuffer Buffer, uint64_t Offset)
		{
			return {Buffer, {EArdaRHIDataType::Float32, {4}, {1}, Offset}};
		}

		struct FArdaPackageTestState
		{
			eastl::string mName;
			EArdaRHIDataType mDataType = EArdaRHIDataType::Float32;
			eastl::vector<uint64_t> mDimensions;
			eastl::vector<uint8_t> mBytes;
		};

		eastl::vector<FArdaGraphPackageStateSlot> MakePackageTestSlots()
		{
			return {{"weight", 0, {EArdaRHIDataType::Float32, {4}, {1}, 0}, 16},
			    {"bias", 1, {EArdaRHIDataType::Float32, {}, {}, 0}, 4}};
		}

		eastl::string MakePackageTestDescriptor(bool bEmbeddedWeights = false,
		    const eastl::vector<FArdaGraphPackageStateSlot>& Slots = MakePackageTestSlots(),
		    bool bWriteState = false)
		{
			FArdaGraphArchiveWriter Archive;
			Archive.WriteBytes("ARDAGPU\0", 8);
			Archive.Fields(uint32_t{4}, eastl::string("state-test-model"), uint64_t{3});
			Archive.Fields(eastl::string("weights"),
			    uint64_t{16},
			    bEmbeddedWeights ? eastl::vector<uint8_t>(16, 11) : eastl::vector<uint8_t>{});
			Archive.Fields(eastl::string("bias"),
			    uint64_t{4},
			    bEmbeddedWeights ? eastl::vector<uint8_t>(4, 12) : eastl::vector<uint8_t>{});
			Archive.Fields(eastl::string("output"), uint64_t{16}, eastl::vector<uint8_t>{});
			Archive.Fields(uint64_t{1},
			    eastl::string("output"),
			    uint32_t{2},
			    uint8_t{2},
			    EArdaRHIDataType::Float32,
			    eastl::vector<uint64_t>{4},
			    eastl::vector<int64_t>{1},
			    uint64_t{0},
			    uint64_t{0},
			    uint64_t{2});
			Archive.Fields(uint8_t{2}, uint32_t{0}, uint64_t{0}, uint32_t{2}, uint64_t{0}, uint64_t{16});
			Archive
			    .Fields(uint8_t{2}, uint32_t{1}, uint64_t{0}, uint32_t(bWriteState ? 0 : 2), uint64_t{12}, uint64_t{4});
			const auto& ActiveSlots = bEmbeddedWeights ? eastl::vector<FArdaGraphPackageStateSlot>{} : Slots;
			Archive.Write(uint64_t(ActiveSlots.size()));
			for (const auto& Slot : ActiveSlots)
			{
				Archive.Fields(Slot.mName,
				    Slot.mBuffer,
				    Slot.mDesc.mDataType,
				    Slot.mDesc.mDimensions,
				    Slot.mDesc.mStrides,
				    Slot.mDesc.mByteOffset);
			}
			return Archive.GetData();
		}

		eastl::vector<FArdaPackageTestState> MakePackageTestState(uint8_t Value = 21)
		{
			return {{"weight", EArdaRHIDataType::Float32, {4}, eastl::vector<uint8_t>(16, Value)},
			    {"bias", EArdaRHIDataType::Float32, {}, eastl::vector<uint8_t>(4, uint8_t(Value + 1))}};
		}

		eastl::string SerializePackageTestState(const eastl::vector<FArdaPackageTestState>& State)
		{
			FArdaGraphArchiveWriter Archive;
			Archive.WriteBytes("ARDASTAT", 8);
			Archive.Fields(uint32_t{1}, uint64_t(State.size()));
			for (const auto& Entry : State)
			{
				Archive.Fields(Entry.mName, Entry.mDataType, Entry.mDimensions, Entry.mBytes);
			}
			return Archive.GetData();
		}

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaPackageStateSubgraphParameters)
			ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess)
		ARDA_END_NODE_PARAMETER_STRUCT()

		class FArdaPackageStateSubgraphNode final : public TArdaNodeDefinition<FArdaPackageStateSubgraphNode,
		                                                FArdaPackageStateSubgraphParameters,
		                                                EArdaNodeType::Subgraph>
		{
		public:
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.package.state-subgraph", 1};
			}

			static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& Context, FArdaParameters& Parameters)
			{
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = 16;
				Desc.mUsage = EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess;
				return Context.Buffer(Parameters.mOutput, "Destination", Desc);
			}

			static FArdaRHIStatus Build(FArdaSubgraphContext& Context, const FArdaParameters&)
			{
				const auto Model = FArdaGraphPackage::Deserialize(MakePackageTestDescriptor());
				if (!Model)
				{
					return Model.mStatus;
				}
				const auto Loaded =
				    Model.mValue->DeserializeStateDict(SerializePackageTestState(MakePackageTestState()));
				if (!Loaded)
				{
					return Loaded.mStatus;
				}
				const auto Invocation = Loaded.mValue->Invoke(Context.GetEdit(), {}, "model");
				if (!Invocation)
				{
					return Invocation.mStatus;
				}
				return Context.DeclareOutput("Destination", Invocation.mValue.Find("output")->mBuffer);
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaPackageStateSubgraphNode, BuildPackageStateSubgraph);
		ARDA_DEFINE_GRAPH_NODE(FArdaPackageStateSubgraphNode, BuildPackageStateSubgraph);

		// ================================
		// Graph tensor node fixtures
		// ================================

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaGraphTensorAccessParameters)
			ARDA_NODE_TENSOR(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess)
			ARDA_NODE_TENSOR_ARRAY(mInputs, 2, EArdaDependencyAccess::Read, EArdaRHIResourceState::ShaderResource)
		ARDA_END_NODE_PARAMETER_STRUCT()

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaGraphTensorWriteParameters)
			ARDA_NODE_TENSOR(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess)
		ARDA_END_NODE_PARAMETER_STRUCT()

		class FArdaGraphTensorWriteNode final
		    : public TArdaNodeDefinition<FArdaGraphTensorWriteNode, FArdaGraphTensorWriteParameters>
		{
		public:
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.tensor.write", 1};
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaGraphTensorWriteNode, WriteGraphTensor);
		ARDA_DEFINE_GRAPH_NODE(FArdaGraphTensorWriteNode, WriteGraphTensor);

		FArdaRHIBufferDesc MakeTensorStorageDesc()
		{
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 64;
			Desc.mStructureStride = 4;
			return Desc;
		}

		// ================================
		// Precision decoding & model loading helpers
		// ================================

		float DecodePrecisionValue(const uint8_t* Bytes, EArdaRHIDataType DataType)
		{
			if (DataType == EArdaRHIDataType::Int8)
			{
				return float(Bytes[0] < 128 ? int(Bytes[0]) : int(Bytes[0]) - 256);
			}
			if (DataType == EArdaRHIDataType::UInt8)
			{
				return float(Bytes[0]);
			}
			if (DataType == EArdaRHIDataType::Int32 || DataType == EArdaRHIDataType::Float32)
			{
				const uint32_t Bits =
				    uint32_t(Bytes[0]) | uint32_t(Bytes[1]) << 8 | uint32_t(Bytes[2]) << 16 | uint32_t(Bytes[3]) << 24;
				if (DataType == EArdaRHIDataType::Int32)
				{
					int32_t Value = 0;
					std::memcpy(&Value, &Bits, sizeof(Value));
					return float(Value);
				}
				float Value = 0;
				std::memcpy(&Value, &Bits, sizeof(Value));
				return Value;
			}
			if (DataType == EArdaRHIDataType::BFloat16)
			{
				const uint32_t Bits = uint32_t(Bytes[0]) << 16 | uint32_t(Bytes[1]) << 24;
				float Value = 0;
				std::memcpy(&Value, &Bits, sizeof(Value));
				return Value;
			}
			uint32_t Bits = Bytes[0];
			uint32_t FractionBits = 0;
			uint32_t ExponentBits = 0;
			int Bias = 0;
			switch (DataType)
			{
			case EArdaRHIDataType::Float16:
				Bits |= uint32_t(Bytes[1]) << 8;
				FractionBits = 10;
				ExponentBits = 5;
				Bias = 15;
				break;
			case EArdaRHIDataType::Float8E4M3FN:
				FractionBits = 3;
				ExponentBits = 4;
				Bias = 7;
				break;
			case EArdaRHIDataType::Float8E5M2:
				FractionBits = 2;
				ExponentBits = 5;
				Bias = 15;
				break;
			default:
				return std::numeric_limits<float>::quiet_NaN();
			}
			const uint32_t FractionMask = (1u << FractionBits) - 1;
			const uint32_t ExponentMask = (1u << ExponentBits) - 1;
			const uint32_t Fraction = Bits & FractionMask;
			const uint32_t Exponent = (Bits >> FractionBits) & ExponentMask;
			const float Sign = (Bits >> (FractionBits + ExponentBits)) ? -1.0f : 1.0f;
			if (Exponent == ExponentMask)
			{
				if (DataType == EArdaRHIDataType::Float8E4M3FN)
				{
					if (Fraction == FractionMask)
					{
						return std::numeric_limits<float>::quiet_NaN();
					}
				}
				else
				{
					return Fraction ? std::numeric_limits<float>::quiet_NaN()
					                : std::copysign(std::numeric_limits<float>::infinity(), Sign);
				}
			}
			const float Magnitude = Exponent
			    ? std::ldexp(float((1u << FractionBits) + Fraction), int(Exponent) - Bias - int(FractionBits))
			    : std::ldexp(float(Fraction), 1 - Bias - int(FractionBits));
			return std::copysign(Magnitude, Sign);
		}

		uint64_t GetPrecisionElementByteOffset(const FArdaRHITensorDesc& Desc, uint64_t LinearIndex)
		{
			uint64_t Offset = Desc.mByteOffset;
			const uint64_t ElementSize = GetArdaRHIDataTypeInfo(Desc.mDataType).mByteSize;
			for (size_t Axis = Desc.mDimensions.size(); Axis-- > 0;)
			{
				const uint64_t Coordinate = LinearIndex % Desc.mDimensions[Axis];
				LinearIndex /= Desc.mDimensions[Axis];
				const int64_t Stride = Desc.mStrides[Axis];
				Offset = Stride < 0 ? Offset - Coordinate * (uint64_t(-(Stride + 1)) + 1) * ElementSize
				                    : Offset + Coordinate * uint64_t(Stride) * ElementSize;
			}
			return Offset;
		}

		bool ReadPrecisionTolerance(const char* Name, double Default, double& OutValue)
		{
			OutValue = Default;
			if (const auto* Text = std::getenv(Name))
			{
				char* End = nullptr;
				OutValue = std::strtod(Text, &End);
				return End != Text && !*End && std::isfinite(OutValue) && OutValue >= 0;
			}
			return true;
		}

		TArdaRHIResult<eastl::shared_ptr<const FArdaGraphPackage>> LoadPackageWithOptionalStateDict(
		    const char* PackagePath,
		    const char* StateEnvVar)
		{
			auto Package = FArdaGraphPackage::Load(PackagePath);
			if (!Package || Package.mValue->HasStateDict())
			{
				return Package;
			}
			const auto* StatePath = std::getenv(StateEnvVar);
			const auto Checkpoint = std::filesystem::path(PackagePath).replace_extension(".ardastate");
			return Package.mValue->LoadStateDict(StatePath ? std::filesystem::path(StatePath) : Checkpoint);
		}
	}

	// ================================
	// Package tensor binding & state-dict validation
	// ================================

	TEST(ArdaGraphPackageBinding, EnforcesAlignmentCapacityDisjointSlicesAndDeclaredAliases)
	{
		const auto Package = MakePackageBindingTestPackage();
		ASSERT_TRUE(Package);
		// Misaligned origin & undersized storage are rejected without mutating graph.
		for (const auto [BufferSize, Offset] : {std::pair{uint64_t{128}, uint64_t{1}}, {uint64_t{32}, uint64_t{0}}})
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Buffer = AllocateInteropBuffer(Edit, BufferSize);
			EXPECT_FALSE(Package.mValue->Invoke(Edit, {{"input", MakeFloat4Tensor(Buffer, Offset)}}));
			EXPECT_FALSE(Edit.Commit());
			ASSERT_TRUE(Edit.Cancel());
			EXPECT_EQ(Graph.GetTopology().GetNodeCount(), 0u);
		}
		// Overlapping backing extents are rejected even when logical tensor elements do not overlap.
		for (const uint8_t InputRole : {uint8_t{1}, uint8_t{3}})
		{
			const auto RolePackage = MakePackageBindingTestPackage(false, InputRole);
			ASSERT_TRUE(RolePackage);
			for (const uint64_t OutputOffset : {uint64_t{0}, uint64_t{32}})
			{
				FArdaDependencyGraph Graph;
				FArdaGraphEdit Edit(Graph);
				const auto Buffer = AllocateInteropBuffer(Edit);
				EXPECT_FALSE(RolePackage.mValue->Invoke(Edit,
				    {{"input", MakeFloat4Tensor(Buffer, 0)}, {"output", MakeFloat4Tensor(Buffer, OutputOffset)}}));
				EXPECT_FALSE(Edit.Commit());
				ASSERT_TRUE(Edit.Cancel());
			}
		}
		// Disjoint slices of one buffer succeed and preserve offset.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Buffer = AllocateInteropBuffer(Edit);
			const auto Invocation = Package.mValue->Invoke(Edit,
			    {{"input", MakeFloat4Tensor(Buffer, 0)}, {"output", MakeFloat4Tensor(Buffer, 64)}});
			ASSERT_TRUE(Invocation);
			const auto* Output = Invocation.mValue.Find("output");
			ASSERT_NE(Output, nullptr);
			EXPECT_EQ(Output->mBuffer.GetHandle(), Buffer.GetHandle());
			EXPECT_EQ(Output->mDesc.mByteOffset, 64u);
			ASSERT_TRUE(Edit.Commit());
		}
		// Aliases declared on one shared package buffer are preserved.
		{
			const auto Shared = MakePackageBindingTestPackage(true, 3);
			ASSERT_TRUE(Shared);
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Tensor = MakeFloat4Tensor(AllocateInteropBuffer(Edit), 64);
			ASSERT_TRUE(Shared.mValue->Invoke(Edit, {{"input", Tensor}, {"output", Tensor}}));
			ASSERT_TRUE(Edit.Commit());
		}
	}

	TEST(ArdaGraphPackageState, ReflectsSlotsSupportsCheckpointsEmbeddedWeightsAndSubgraphExpansion)
	{
		const auto Model = FArdaGraphPackage::Deserialize(MakePackageTestDescriptor());
		ASSERT_TRUE(Model);
		ASSERT_EQ(Model.mValue->GetStateSlots().size(), 2u);
		EXPECT_EQ(Model.mValue->GetStateSlots()[0].mName, "weight");
		EXPECT_EQ(Model.mValue->GetStateSlots()[0].mStorageByteSize, 16u);
		EXPECT_EQ(Model.mValue->GetStateSlots()[1].mDesc.mDimensions.size(), 0u);
		EXPECT_FALSE(Model.mValue->HasStateDict());
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			EXPECT_FALSE(Model.mValue->Invoke(Edit, {}, "unbound"));
			EXPECT_FALSE(Graph.FindResource("unbound/weights"));
			EXPECT_FALSE(Edit.Commit());
			ASSERT_TRUE(Edit.Cancel());
		}

		// Loading distinct checkpoints keeps descriptors immutable and preserves previous invocations.
		const auto First = Model.mValue->DeserializeStateDict(SerializePackageTestState(MakePackageTestState(21)));
		ASSERT_TRUE(First);
		EXPECT_TRUE(First.mValue->HasStateDict());
		EXPECT_FALSE(Model.mValue->HasStateDict());
		const auto Second = First.mValue->DeserializeStateDict(SerializePackageTestState(MakePackageTestState(41)));
		ASSERT_TRUE(Second);
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(First.mValue->Invoke(Edit, {}, "first"));
			ASSERT_TRUE(Second.mValue->Invoke(Edit, {}, "second"));
			ASSERT_TRUE(First.mValue->Invoke(Edit, {}, "first-again"));
			for (const auto* Name : {"first", "second", "first-again"})
			{
				const auto* Resource = Graph.FindResource(Graph.FindResource(eastl::string(Name) + "/weights"));
				ASSERT_NE(Resource, nullptr);
				ASSERT_EQ(Resource->mBufferInitializer.GetSize(), 16u);
				const auto Expected = eastl::vector<uint8_t>(16, std::strcmp(Name, "second") == 0 ? 41 : 21);
				EXPECT_EQ(std::memcmp(Resource->mBufferInitializer.GetData(), Expected.data(), Expected.size()), 0);
			}
			ASSERT_TRUE(Edit.Commit());
		}

		// Embedded-weight packages need no external checkpoint.
		{
			const auto Embedded = FArdaGraphPackage::Deserialize(MakePackageTestDescriptor(true));
			ASSERT_TRUE(Embedded);
			EXPECT_TRUE(Embedded.mValue->GetStateSlots().empty());
			EXPECT_TRUE(Embedded.mValue->HasStateDict());
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(Embedded.mValue->Invoke(Edit, {}, "legacy"));
			const auto* Weights = Graph.FindResource(Graph.FindResource("legacy/weights"));
			ASSERT_NE(Weights, nullptr);
			EXPECT_EQ(Weights->mBufferInitializer.GetData()[0], 11u);
			ASSERT_TRUE(Edit.Commit());
		}

		// Loaded model expands inside a typed subgraph and joins the parent graph.
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Parent = BuildPackageStateSubgraph(Edit, FArdaPackageStateSubgraphParameters{});
			ASSERT_TRUE(Parent);
			Edit.Keep(Parent.GetBuffer());
			ASSERT_TRUE(Edit.Commit());
			const auto Expanded = Graph.Preprocess();
			ASSERT_TRUE(Expanded);
			EXPECT_EQ(Expanded.mValue->GetTopology().GetNodeCount(), 2u);
			for (const auto Handle : Expanded.mValue->GetTopology().GetNodes())
			{
				EXPECT_FALSE(bool(Expanded.mValue->GetTopology().TryGetNode(Handle)->mPayload.mDefinition->mExpand));
			}
		}
	}

	TEST(ArdaGraphPackageState, RejectsInvalidCheckpointsCorruptBytesAndBadSlotLayouts)
	{
		const auto Model = FArdaGraphPackage::Deserialize(MakePackageTestDescriptor());
		ASSERT_TRUE(Model);
		const auto Loaded = Model.mValue->DeserializeStateDict(SerializePackageTestState(MakePackageTestState()));
		ASSERT_TRUE(Loaded);

		// Missing, extra, duplicate, unknown, wrong dtype/shape/size checkpoints leave snapshot intact.
		for (uint32_t Case = 0; Case < 8; ++Case)
		{
			auto State = MakePackageTestState();
			switch (Case)
			{
			case 0:
				State.pop_back();
				break;
			case 1:
				State.push_back({"extra", EArdaRHIDataType::Float32, {}, {0, 0, 0, 0}});
				break;
			case 2:
				State[1] = State[0];
				break;
			case 3:
				State[0].mName = "unknown";
				break;
			case 4:
				State[0].mDataType = EArdaRHIDataType::Int32;
				break;
			case 5:
				State[0].mDimensions = {2, 2};
				break;
			case 6:
				State[0].mBytes.pop_back();
				break;
			case 7:
				State[1].mDimensions = {1};
				break;
			}
			SCOPED_TRACE(Case);
			EXPECT_FALSE(Loaded.mValue->DeserializeStateDict(SerializePackageTestState(State)));
			EXPECT_TRUE(Loaded.mValue->HasStateDict());
		}
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(Loaded.mValue->Invoke(Edit, {}, "after-failure"));
			const auto* Weights = Graph.FindResource(Graph.FindResource("after-failure/weights"));
			ASSERT_NE(Weights, nullptr);
			EXPECT_EQ(Weights->mBufferInitializer.GetData()[0], 21u);
			ASSERT_TRUE(Edit.Commit());
		}

		// Truncated, trailing, and bad-version checkpoint bytes.
		const auto Bytes = SerializePackageTestState(MakePackageTestState());
		for (size_t Size = 0; Size < Bytes.size(); ++Size)
		{
			EXPECT_FALSE(Model.mValue->DeserializeStateDict(Bytes.substr(0, Size))) << Size;
		}
		EXPECT_FALSE(Model.mValue->DeserializeStateDict(Bytes + "trailing"));
		auto BadVer = Bytes;
		BadVer[8] = 2;
		EXPECT_FALSE(Model.mValue->DeserializeStateDict(BadVer));
		EXPECT_FALSE(Model.mValue->HasStateDict());

		// Invalid slot layouts, aliases, and writes to state buffers.
		for (uint32_t Case = 0; Case < 8; ++Case)
		{
			auto Slots = MakePackageTestSlots();
			switch (Case)
			{
			case 0:
				Slots[1].mName = Slots[0].mName;
				break;
			case 1:
				Slots[1].mBuffer = Slots[0].mBuffer;
				break;
			case 2:
				Slots[0].mBuffer = 3;
				break;
			case 3:
				Slots[0].mDesc.mStrides = {2};
				break;
			case 4:
				Slots[0].mDesc.mByteOffset = 4;
				break;
			case 5:
				Slots[0].mDesc.mDimensions = {3};
				break;
			case 6:
				Slots[0].mBuffer = 2;
				break;
			case 7:
				Slots[0].mDesc.mDataType = EArdaRHIDataType::Unknown;
				break;
			}
			SCOPED_TRACE(Case);
			EXPECT_FALSE(FArdaGraphPackage::Deserialize(MakePackageTestDescriptor(false, Slots)));
		}
		EXPECT_FALSE(FArdaGraphPackage::Deserialize(MakePackageTestDescriptor(false, MakePackageTestSlots(), true)));
	}

	// ================================
	// Graph tensor metadata, keys, codec, serialization & bounds
	// ================================

	TEST(ArdaGraphTensor, MetadataHazardsCanonicalIdentityCodecAndSerialization)
	{
		FArdaDependencyGraph Graph;
		FArdaGraphEdit Edit(Graph);
		const auto Buffer = AllocateBuffer(Edit, MakeTensorStorageDesc());
		const auto Other = AllocateBuffer(Edit, MakeTensorStorageDesc());
		ASSERT_TRUE(Buffer && Other);

		// Byte hazard spans across reversed, broadcast, and zero-element tensors.
		FArdaGraphTensorAccessParameters AccessParams;
		AccessParams.mOutput = {Buffer, {EArdaRHIDataType::Float32, {4}, {-1}, 28}};
		AccessParams.mInputs[0] = {Buffer, {EArdaRHIDataType::Float32, {4, 4}, {0, 1}, 16}};
		AccessParams.mInputs[1] = {Buffer, {EArdaRHIDataType::Float32, {0}, {1}, 64}};
		FArdaDependencyNodeDesc Desc;
		const auto& AccessMeta = FArdaGraphTensorAccessParameters::GetNodeParameterMetadata();
		ASSERT_TRUE(AccessMeta.Apply(AccessParams, Desc));
		ASSERT_EQ(Desc.mAccesses.size(), 3u);
		EXPECT_EQ(Desc.mAccesses[0].mBufferRange, (FArdaRHIBufferRange{16, 16}));
		EXPECT_EQ(Desc.mAccesses[1].mBufferRange, (FArdaRHIBufferRange{16, 16}));
		EXPECT_EQ(Desc.mAccesses[2].mBufferRange, FArdaRHIBufferRange{});
		AccessParams.mOutput.mDesc.mStrides = {0};
		EXPECT_FALSE(AccessMeta.Apply(AccessParams, Desc));
		AccessParams.mOutput.mDesc.mStrides = {-1};
		AccessParams.mInputs[1].mDesc.mStrides.clear();
		EXPECT_FALSE(AccessMeta.Apply(AccessParams, Desc));
		EXPECT_EQ(Desc.mAccesses.size(), 3u);

		// Canonical key distinguishes storage, dtype, shape, strides, and offset.
		const FArdaGraphTensorWriteParameters Original{{Buffer, {EArdaRHIDataType::Float32, {2, 2}, {2, 1}, 0}}};
		const auto& WriteMeta = FArdaGraphTensorWriteParameters::GetNodeParameterMetadata();
		const auto Key = WriteMeta.GetCanonicalKey(Original);
		auto Mut = Original;
		Mut.mOutput.mBuffer = Other;
		EXPECT_NE(Key, WriteMeta.GetCanonicalKey(Mut));
		Mut = Original;
		Mut.mOutput.mDesc.mDataType = EArdaRHIDataType::Int32;
		EXPECT_NE(Key, WriteMeta.GetCanonicalKey(Mut));
		Mut = Original;
		Mut.mOutput.mDesc.mDimensions = {4};
		EXPECT_NE(Key, WriteMeta.GetCanonicalKey(Mut));
		Mut = Original;
		Mut.mOutput.mDesc.mStrides = {1, 2};
		EXPECT_NE(Key, WriteMeta.GetCanonicalKey(Mut));
		Mut = Original;
		Mut.mOutput.mDesc.mByteOffset = 4;
		EXPECT_NE(Key, WriteMeta.GetCanonicalKey(Mut));

		// Portable tensor descriptor codec rejects truncation and corruption without mutating destination.
		const FArdaRHITensorDesc OrigDesc{EArdaRHIDataType::Float16, {2, 4}, {-4, 1}, 8};
		FArdaGraphArchiveWriter Writer;
		Writer.Write(OrigDesc);
		ASSERT_TRUE(Writer.GetStatus());
		EXPECT_EQ(Writer.GetData().size(), 2u + 8u + 2u * 16u + 8u);
		FArdaRHITensorDesc Restored;
		FArdaGraphArchiveReader Reader(Writer.GetData());
		Reader.Read(Restored);
		ASSERT_TRUE(Reader.Finish());
		EXPECT_EQ(Restored, OrigDesc);
		for (size_t Len = 0; Len < Writer.GetData().size(); ++Len)
		{
			FArdaGraphArchiveReader Trunc(Writer.GetData().substr(0, Len));
			auto Unchanged = OrigDesc;
			Trunc.Read(Unchanged);
			EXPECT_FALSE(Trunc.Finish());
			EXPECT_EQ(Unchanged, OrigDesc);
		}
		auto Corrupt = Writer.GetData();
		Corrupt[0] = Corrupt[1] = char(0xff);
		FArdaGraphArchiveReader BadType(Corrupt);
		BadType.Read(Restored);
		EXPECT_FALSE(BadType.Finish());
		EXPECT_EQ(Restored, OrigDesc);
		FArdaGraphArchiveWriter InvalidWriter;
		InvalidWriter.Write(FArdaRHITensorDesc{EArdaRHIDataType::Float32, {4}, {-1}, 0});
		EXPECT_FALSE(InvalidWriter.GetStatus());

		// Serialized tensor nodes remap buffer handles and retain layout + range; out-of-bounds views fail compile.
		const FArdaGraphTensor Tensor{Buffer, {EArdaRHIDataType::Float32, {2, 3}, {4, 1}, 4}};
		ASSERT_TRUE(Edit.Invoke<FArdaGraphTensorWriteNode>(FArdaGraphTensorWriteParameters{Tensor}, "tensor-writer"));
		Edit.Keep(Buffer);
		ASSERT_TRUE(Edit.Commit());
		ASSERT_TRUE(Graph.Compile());
		const auto Encoded = Graph.Serialize();
		ASSERT_TRUE(Encoded);
		const auto Decoded = FArdaDependencyGraph::Deserialize(Encoded.mValue);
		ASSERT_TRUE(Decoded);
		const auto RestoredNode = Decoded.mValue->FindNode("tensor-writer");
		const auto& Params = *static_cast<const FArdaGraphTensorWriteParameters*>(
		    Decoded.mValue->GetTopology().TryGetNode(RestoredNode)->mPayload.mSourceParameters.get());
		EXPECT_EQ(Params.mOutput.mDesc, Tensor.mDesc);
		EXPECT_NE(Params.mOutput.mBuffer.GetHandle().mGraph, Buffer.GetHandle().mGraph);
		ASSERT_TRUE(Decoded.mValue->Compile());
		EXPECT_EQ(Decoded.mValue->GetNodeDescription(RestoredNode).mAccesses[0].mBufferRange,
		    (FArdaRHIBufferRange{4, 28}));
		EXPECT_EQ(Decoded.mValue->Serialize().mValue, Encoded.mValue);

		FArdaDependencyGraph OobGraph;
		FArdaGraphEdit OobEdit(OobGraph);
		const auto OobBuf = AllocateBuffer(OobEdit, MakeTensorStorageDesc());
		ASSERT_TRUE(OobEdit.Invoke<FArdaGraphTensorWriteNode>(
		    FArdaGraphTensorWriteParameters{{OobBuf, {EArdaRHIDataType::Float32, {8}, {1}, 48}}},
		    "out-of-bounds"));
		OobEdit.Keep(OobBuf);
		EXPECT_FALSE(OobEdit.Commit() && OobGraph.Compile());
	}

	// ================================
	// Precision decoding & GPU model parity fixtures
	// ================================

	TEST(ArdaGraphPrecisionDecode, DecodesFormatsAndLogicalViewOffsets)
	{
		const auto DecodeBits = [](uint32_t Bits, EArdaRHIDataType DataType)
		{
			const uint8_t Bytes[] = {uint8_t(Bits), uint8_t(Bits >> 8), uint8_t(Bits >> 16), uint8_t(Bits >> 24)};
			return DecodePrecisionValue(Bytes, DataType);
		};
		EXPECT_EQ(DecodeBits(0x3c00, EArdaRHIDataType::Float16), 1.0f);
		EXPECT_EQ(DecodeBits(0xc100, EArdaRHIDataType::Float16), -2.5f);
		EXPECT_EQ(DecodeBits(0x0001, EArdaRHIDataType::Float16), std::ldexp(1.0f, -24));
		EXPECT_EQ(DecodeBits(0x7bff, EArdaRHIDataType::Float16), 65504.0f);
		EXPECT_TRUE(std::isinf(DecodeBits(0x7c00, EArdaRHIDataType::Float16)));
		EXPECT_TRUE(std::isnan(DecodeBits(0x7e00, EArdaRHIDataType::Float16)));
		EXPECT_TRUE(std::signbit(DecodeBits(0x8000, EArdaRHIDataType::Float16)));
		EXPECT_EQ(DecodeBits(0x3f80, EArdaRHIDataType::BFloat16), 1.0f);
		EXPECT_EQ(DecodeBits(0xc020, EArdaRHIDataType::BFloat16), -2.5f);
		EXPECT_EQ(DecodeBits(0x0001, EArdaRHIDataType::BFloat16), std::ldexp(1.0f, -133));
		EXPECT_TRUE(std::isinf(DecodeBits(0x7f80, EArdaRHIDataType::BFloat16)));
		EXPECT_EQ(DecodeBits(0x38, EArdaRHIDataType::Float8E4M3FN), 1.0f);
		EXPECT_EQ(DecodeBits(0x01, EArdaRHIDataType::Float8E4M3FN), std::ldexp(1.0f, -9));
		EXPECT_EQ(DecodeBits(0x7e, EArdaRHIDataType::Float8E4M3FN), 448.0f);
		EXPECT_EQ(DecodeBits(0xfe, EArdaRHIDataType::Float8E4M3FN), -448.0f);
		EXPECT_TRUE(std::isnan(DecodeBits(0x7f, EArdaRHIDataType::Float8E4M3FN)));
		EXPECT_TRUE(std::signbit(DecodeBits(0x80, EArdaRHIDataType::Float8E4M3FN)));
		EXPECT_EQ(DecodeBits(0x3c, EArdaRHIDataType::Float8E5M2), 1.0f);
		EXPECT_EQ(DecodeBits(0x01, EArdaRHIDataType::Float8E5M2), std::ldexp(1.0f, -16));
		EXPECT_EQ(DecodeBits(0x7b, EArdaRHIDataType::Float8E5M2), 57344.0f);
		EXPECT_TRUE(std::isinf(DecodeBits(0x7c, EArdaRHIDataType::Float8E5M2)));
		EXPECT_TRUE(std::isnan(DecodeBits(0x7d, EArdaRHIDataType::Float8E5M2)));
		EXPECT_EQ(DecodeBits(0x80, EArdaRHIDataType::Int8), -128.0f);
		EXPECT_EQ(DecodeBits(0xff, EArdaRHIDataType::UInt8), 255.0f);
		EXPECT_EQ(DecodeBits(0xfffffffe, EArdaRHIDataType::Int32), -2.0f);
		EXPECT_EQ(DecodeBits(0xc0200000, EArdaRHIDataType::Float32), -2.5f);

		FArdaRHITensorDesc Desc{EArdaRHIDataType::Float16, {2, 3}, {3, -1}, 4};
		ASSERT_TRUE(ValidateArdaRHITensorDesc(Desc, 12));
		constexpr uint64_t Offsets[] = {4, 2, 0, 10, 8, 6};
		for (uint64_t I = 0; I < 6; ++I)
		{
			EXPECT_EQ(GetPrecisionElementByteOffset(Desc, I), Offsets[I]);
		}
		Desc.mStrides = {0, 1};
		Desc.mByteOffset = 2;
		ASSERT_TRUE(ValidateArdaRHITensorDesc(Desc, 8));
		EXPECT_EQ(GetPrecisionElementByteOffset(Desc, 0), 2u);
		EXPECT_EQ(GetPrecisionElementByteOffset(Desc, 3), 2u);
		EXPECT_EQ(GetPrecisionElementByteOffset(Desc, 5), 6u);
	}

	class FArdaGraphPrecisionGpu : public FArdaTestCudaBackendFixture
	{
	};

	TEST_P(FArdaGraphPrecisionGpu, ExportedPrecisionModelMatchesOfflineReference)
	{
		const auto* PackagePath = std::getenv("ARDA_TEST_PRECISION_PACKAGE");
		const auto* InputPath = std::getenv("ARDA_TEST_PRECISION_INPUT");
		const auto* ReferencePath = std::getenv("ARDA_TEST_PRECISION_REFERENCE");
		if (!PackagePath || !InputPath || !ReferencePath)
		{
			GTEST_SKIP()
			    << "Set ARDA_TEST_PRECISION_PACKAGE, ARDA_TEST_PRECISION_INPUT and ARDA_TEST_PRECISION_REFERENCE for typed model parity.";
		}
		double RelativeTolerance = 0;
		double AbsoluteTolerance = 0;
		ASSERT_TRUE(ReadPrecisionTolerance("ARDA_TEST_PRECISION_RTOL", 1e-4, RelativeTolerance));
		ASSERT_TRUE(ReadPrecisionTolerance("ARDA_TEST_PRECISION_ATOL", 1e-5, AbsoluteTolerance));
		auto Package = LoadPackageWithOptionalStateDict(PackagePath, "ARDA_TEST_PRECISION_STATE_DICT");
		ASSERT_TRUE(Package) << Package.mStatus.mMessage.c_str();
		eastl::vector<uint8_t> Input;
		eastl::vector<uint8_t> Reference;
		ASSERT_EQ(fileops::ReadBinaryFile(InputPath, Input), fileops::EArdaFileReadResult::Success);
		ASSERT_EQ(fileops::ReadBinaryFile(ReferencePath, Reference), fileops::EArdaFileReadResult::Success);
		const FArdaGraphPackageTensor* InputTensor = nullptr;
		const FArdaGraphPackageTensor* OutputTensor = nullptr;
		for (const auto& Tensor : Package.mValue->GetTensors())
		{
			if (Tensor.mRole & 1)
			{
				ASSERT_EQ(InputTensor, nullptr);
				InputTensor = &Tensor;
			}
			if (Tensor.mRole & 2)
			{
				ASSERT_EQ(OutputTensor, nullptr);
				OutputTensor = &Tensor;
			}
		}
		ASSERT_TRUE(InputTensor && OutputTensor);
		ASSERT_TRUE(ValidateArdaRHITensorDesc(InputTensor->mDesc, Input.size()));
		ASSERT_LE(Input.size(), InputTensor->mStorageByteSize);
		Input.resize(size_t(InputTensor->mStorageByteSize), 0);
		const auto ElementCount = GetArdaRHITensorElementCount(OutputTensor->mDesc);
		ASSERT_TRUE(ElementCount && ElementCount.mValue > 0u);
		ASSERT_EQ(ElementCount.mValue * sizeof(float), Reference.size());
		const auto DataType = OutputTensor->mDesc.mDataType;
		FArdaDependencyGraph Graph(mDevice);
		eastl::shared_ptr<eastl::vector<uint8_t>> Output;
		FArdaRHITensorDesc OutputDesc;
		FArdaRHIBufferRange OutputRange;
		{
			FArdaGraphEdit Edit(Graph);
			const auto Buffer = Upload(Edit, AllocateInteropBuffer(Edit, Input.size()), Input);
			const auto Invocation = Package.mValue->Invoke(Edit, {{InputTensor->mName, {Buffer, InputTensor->mDesc}}});
			ASSERT_TRUE(Invocation) << Invocation.mStatus.mMessage.c_str();
			const auto* Result = Invocation.mValue.Find(OutputTensor->mName);
			ASSERT_NE(Result, nullptr);
			OutputDesc = Result->mDesc;
			const auto Range = GetArdaRHITensorByteRange(OutputDesc);
			ASSERT_TRUE(Range);
			OutputRange = Range.mValue;
			Output = Readback(Edit, Result->mBuffer, OutputRange.mByteOffset, OutputRange.mByteSize);
			ASSERT_TRUE(Edit.Commit());
		}
		ASSERT_TRUE(Graph.Compile());
		double MaximumError = 0;
		for (uint32_t Frame = 0; Frame < 2; ++Frame)
		{
			ASSERT_TRUE(Graph.Execute().mStatus);
			ASSERT_EQ(Output->size(), OutputRange.mByteSize);
			for (uint64_t I = 0; I < ElementCount.mValue; ++I)
			{
				const auto Offset = GetPrecisionElementByteOffset(OutputDesc, I) - OutputRange.mByteOffset;
				const float Actual = DecodePrecisionValue(Output->data() + Offset, DataType);
				const float Expected =
				    DecodePrecisionValue(Reference.data() + I * sizeof(float), EArdaRHIDataType::Float32);
				ASSERT_TRUE(std::isfinite(Actual) && std::isfinite(Expected)) << I;
				const double Error = std::abs(double(Actual) - double(Expected));
				EXPECT_LE(Error, AbsoluteTolerance + RelativeTolerance * std::abs(double(Expected))) << I;
				MaximumError = std::max(MaximumError, Error);
			}
		}
		RecordProperty("input_dtype", GetArdaRHIDataTypeInfo(InputTensor->mDesc.mDataType).mName);
		RecordProperty("output_dtype", GetArdaRHIDataTypeInfo(DataType).mName);
		RecordProperty("maximum_absolute_error", MaximumError);
	}

	class FArdaTemporalModelGpu : public FArdaTestCudaBackendFixture
	{
	};

	TEST_P(FArdaTemporalModelGpu, MultiportPackagePreservesTemporalStateAcrossInvocations)
	{
		const auto* PackagePath = std::getenv("ARDA_TEST_TEMPORAL_MODEL_PACKAGE");
		const auto* RawPath = std::getenv("ARDA_TEST_TEMPORAL_MODEL_RAW_DIR");
		if (!PackagePath || !RawPath)
		{
			GTEST_SKIP()
			    << "Set ARDA_TEST_TEMPORAL_MODEL_PACKAGE and ARDA_TEST_TEMPORAL_MODEL_RAW_DIR to the NPPD export fixtures.";
		}
		auto Package = LoadPackageWithOptionalStateDict(PackagePath, "ARDA_TEST_TEMPORAL_MODEL_STATE_DICT");
		ASSERT_TRUE(Package) << Package.mStatus.mMessage.c_str();
		const std::filesystem::path Directory(RawPath);
		FArdaDependencyGraph Graph(mDevice);

		struct FArdaTemporalReference
		{
			eastl::string mName;
			eastl::shared_ptr<eastl::vector<uint8_t>> mActual;
			eastl::vector<uint8_t> mExpected;
		};

		eastl::vector<FArdaTemporalReference> References;
		{
			FArdaGraphEdit Edit(Graph);
			eastl::vector<FArdaGraphPackageBinding> Inputs;
			for (const auto& Tensor : Package.mValue->GetTensors())
			{
				ASSERT_EQ(Tensor.mDesc.mDataType, EArdaRHIDataType::Float32);
				if (Tensor.mRole & 1)
				{
					eastl::vector<uint8_t> Bytes;
					ASSERT_EQ(fileops::ReadBinaryFile(Directory / (Tensor.mName + ".bin").c_str(), Bytes),
					    fileops::EArdaFileReadResult::Success);
					const auto Desc = MakeArdaContiguousTensorDesc(Tensor.mDesc.mDataType, Tensor.mDesc.mDimensions);
					ASSERT_TRUE(Desc);
					ASSERT_EQ(Bytes.size(), GetArdaRHITensorByteRange(Desc.mValue).mValue.mByteSize);
					const auto Buffer = Upload(Edit, AllocateInteropBuffer(Edit, Bytes.size()), eastl::move(Bytes));
					Inputs.push_back({Tensor.mName, {Buffer, Desc.mValue}});
				}
			}
			ASSERT_EQ(Inputs.size(), 8u);
			for (uint32_t Frame = 0; Frame < 2; ++Frame)
			{
				const auto Invocation = Package.mValue->Invoke(Edit, Inputs);
				ASSERT_TRUE(Invocation) << Invocation.mStatus.mMessage.c_str();
				for (const auto& Tensor : Package.mValue->GetTensors())
				{
					if (Tensor.mRole & 2)
					{
						const auto* Output = Invocation.mValue.Find(Tensor.mName);
						ASSERT_NE(Output, nullptr);
						const auto Range = GetArdaRHITensorByteRange(Output->mDesc);
						ASSERT_TRUE(Range);
						FArdaTemporalReference Ref;
						Ref.mName = Tensor.mName + (Frame ? "_frame2" : "");
						ASSERT_EQ(fileops::ReadBinaryFile(Directory / (Ref.mName + ".bin").c_str(), Ref.mExpected),
						    fileops::EArdaFileReadResult::Success);
						Ref.mActual = Readback(Edit, Output->mBuffer, Range.mValue.mByteOffset, Range.mValue.mByteSize);
						References.push_back(eastl::move(Ref));
					}
				}
				const auto* NextState = Invocation.mValue.Find("next_temporal");
				ASSERT_NE(NextState, nullptr);
				bool bRebound = false;
				for (auto& Input : Inputs)
				{
					if (Input.mName == "temporal")
					{
						Input.mTensor = *NextState;
						bRebound = true;
					}
				}
				ASSERT_TRUE(bRebound);
			}
			ASSERT_TRUE(Edit.Commit());
		}
		ASSERT_TRUE(Graph.Compile());
		ASSERT_TRUE(Graph.Execute().mStatus);
		ASSERT_EQ(References.size(), 4u);
		for (const auto& Ref : References)
		{
			ASSERT_EQ(Ref.mActual->size(), Ref.mExpected.size());
			double MaxError = 0;
			for (size_t Offset = 0; Offset < Ref.mExpected.size(); Offset += sizeof(float))
			{
				float Actual = 0;
				float Expected = 0;
				std::memcpy(&Actual, Ref.mActual->data() + Offset, sizeof(float));
				std::memcpy(&Expected, Ref.mExpected.data() + Offset, sizeof(float));
				ASSERT_TRUE(std::isfinite(Actual));
				MaxError = std::max(MaxError, double(std::abs(Actual - Expected)));
			}
			EXPECT_LT(MaxError, 1e-4) << Ref.mName.c_str();
			RecordProperty(Ref.mName.c_str(), MaxError);
		}
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaGraphPrecisionGpu);
	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaTemporalModelGpu);
}

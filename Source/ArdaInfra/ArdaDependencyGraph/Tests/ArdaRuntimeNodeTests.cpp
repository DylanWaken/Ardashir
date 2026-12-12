#include "ArdaBackend.h"
#include "ArdaDependencyGraph.h"
#include "ArdaGraphAdmissionTestDevice.h"
#include "ArdaTestBackend.h"
#include "FileOperations/ArdaFileOperations.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace arda
{
	namespace
	{
		FArdaRuntimeNodeDesc MakeRuntimeTestDefinition(const char* Name)
		{
			FArdaRuntimeNodeDesc Desc;
			Desc.mName = Name;
			Desc.mKernel = {"test.runtime-library",
			    "test.runtime-provider",
			    "ArdaRuntimeAdd",
			    "runtime-test-signature"};
			Desc.mLayout.mParameterSize = 24;
			Desc.mLayout.mParameterAlignment = 8;
			Desc.mLayout.mArguments = {{0, 8, 8, EArdaNativeArgumentKind::Buffer},
			    {8, 8, 8, EArdaNativeArgumentKind::Buffer},
			    {16, 4, 4, EArdaNativeArgumentKind::Value}};
			Desc.mArguments = {{"Input", EArdaComputeAccess::Read},
			    {"Output", EArdaComputeAccess::Write},
			    {"Count", EArdaComputeAccess::Read}};
			return Desc;
		}

		FArdaRuntimeNodeDesc MakeRuntimeCudaDefinition(const char* Name)
		{
			auto Desc = MakeRuntimeTestDefinition(Name);
			Desc.mKernel = {"test.runtime-cuda-library", "cuda", "ArdaRuntimeAdd", "runtime-test-cuda-v1"};
			constexpr char Ptx[] = R"ptx(.version 6.0
.target sm_50
.address_size 64
.visible .entry ArdaRuntimeAdd(.param .u64 input, .param .u64 output, .param .u32 count)
{
 .reg .pred p;
 .reg .b32 i, b, n;
 .reg .b64 src, dst, offset;
 .reg .f32 value;
 mov.u32 i, %ctaid.x;
 mov.u32 b, %ntid.x;
 mul.lo.u32 i, i, b;
 mov.u32 b, %tid.x;
 add.u32 i, i, b;
 ld.param.u32 n, [count];
 setp.ge.u32 p, i, n;
 @p bra done;
 ld.param.u64 src, [input];
 ld.param.u64 dst, [output];
 mul.wide.u32 offset, i, 4;
 add.u64 src, src, offset;
 add.u64 dst, dst, offset;
 ld.global.f32 value, [src];
 add.f32 value, value, 0f3f800000;
 st.global.f32 [dst], value;
done:
 ret;
}
)ptx";
			(void)RegisterArdaNativeKernelBinary(Desc.mKernel,
			    {"ptx", "ArdaRuntimeAdd", {50u << 1}, eastl::vector<uint8_t>(Ptx, Ptx + sizeof(Ptx))});
			return Desc;
		}

		FArdaRuntimeNodeParameters MakeRuntimeTestParameters(FArdaGraphBuffer Input, FArdaGraphBuffer Output)
		{
			FArdaRuntimeNodeParameters Parameters;
			Parameters.mBlock[0] = 32;
			Parameters.mArguments = {{Input, {0, 64}, {}}, {Output, {0, 64}, {}}, {{}, {}, {16, 0, 0, 0}}};
			return Parameters;
		}

		FArdaRHIBufferDesc RuntimeTestBufferDesc(uint64_t Bytes = 64)
		{
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = Bytes;
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource;
			return Desc;
		}

		eastl::string MakeRuntimeTestPackage(const FArdaRuntimeNodeDesc& Definition)
		{
			FArdaGraphArchiveWriter Archive;
			Archive.WriteBytes("ARDAGPU\0", 8);
			Archive.Fields(uint32_t{3}, eastl::string("test-package"), uint64_t{2});
			Archive.Fields(eastl::string("input"), uint64_t{64}, eastl::vector<uint8_t>{});
			Archive.Fields(eastl::string("output"), uint64_t{64}, eastl::vector<uint8_t>{});
			Archive.Write(uint64_t{2});
			for (uint32_t I = 0; I < 2; ++I)
			{
				Archive.Fields(eastl::string(I ? "result" : "source"),
				    I,
				    uint8_t(I ? 2 : 1),
				    uint16_t(EArdaRHIDataType::Float32),
				    eastl::vector<uint64_t>{16},
				    eastl::vector<int64_t>{1},
				    uint64_t{0});
			}
			Archive.Fields(uint64_t{1},
			    FArdaRuntimeNodeDefinition::Serialize(Definition).mValue,
			    uint64_t{1},
			    uint8_t{0},
			    uint32_t{0},
			    eastl::array<uint32_t, 3>{1, 1, 1},
			    eastl::array<uint32_t, 3>{32, 1, 1},
			    uint32_t{0},
			    uint64_t{3},
			    uint32_t{0},
			    uint64_t{0},
			    uint64_t{64},
			    eastl::vector<uint8_t>{},
			    uint32_t{1},
			    uint64_t{0},
			    uint64_t{64},
			    eastl::vector<uint8_t>{},
			    UINT32_MAX,
			    uint64_t{0},
			    uint64_t{0},
			    eastl::vector<uint8_t>{16, 0, 0, 0},
			    uint64_t{0});
			return Archive.GetData();
		}

		FArdaRHIStatus RegisterTestFallback(const FArdaRuntimeNodeDesc& Definition)
		{
			FArdaNativeOperand Operand;
			Operand.mId = Definition.mName;
			Operand.mSignature = Definition.mKernel.mSignature;
			Operand.mParameterSize = Definition.mLayout.mParameterSize;
			for (size_t I = 0; I < Definition.mArguments.size(); ++I)
			{
				if (Definition.mLayout.mArguments[I].mKind == EArdaNativeArgumentKind::Buffer)
				{
					Operand.mResources.push_back({Definition.mArguments[I].mName,
					    EArdaRHIResourceType::Buffer,
					    Definition.mArguments[I].mAccess});
				}
			}
			Operand.mFallback.mPrepare = [](const auto&, const auto&)
			{
				return TArdaRHIResult<FArdaNativeWorkRef>{MakeArdaNativeWork(
				                                              [](IArdaRHICommandList&) -> FArdaRHIStatus
				                                              {
					                                              return {};
				                                              }),
				    {}};
			};
			return GetArdaNativeComputeRegistry().RegisterOperand(eastl::move(Operand));
		}

		FArdaRHIDeviceRef MakeRuntimeTestDevice()
		{
			return CreateArdaRHIDevice(eastl::make_shared<requirements_tests::FArdaAdmissionProvider>());
		}

		FArdaInductorOptions MakeKeepAllOptions(const FArdaDependencyGraph& Graph)
		{
			auto Options = Graph.GetOptions();
			Options.mRules.mPreprocessRules.push_back(MakeArdaGraphRule<FArdaKeepAllNodesRule>());
			return Options;
		}

		constexpr char BatchProviderId[] = "test.runtime-context-switch";

		struct FArdaRuntimeConversionTrace
		{
			eastl::vector<eastl::string> mEvents;
			bool mbNativeSupported = true;
			bool mbFailBeforeNative = false;
		};

		FArdaRHIBufferRef AsRuntimeTestBuffer(const FArdaNativeResourceView& View)
		{
			return FArdaRHIBufferRef(dynamic_cast<IArdaRHIBuffer*>(View.mResource.Get()));
		}

		FArdaRHIStatus RecordConversionCopy(IArdaRHICommandList& Commands,
		    const FArdaRHIBufferRef& Source,
		    const FArdaRHIBufferRef& Destination,
		    EArdaRHIResourceState SourceAfter,
		    EArdaRHIResourceState DestinationAfter)
		{
			if (auto Status = Commands.SetBufferState(*Source, EArdaRHIResourceState::CopySource); !Status)
			{
				return Status;
			}
			if (auto Status = Commands.SetBufferState(*Destination, EArdaRHIResourceState::CopyDest); !Status)
			{
				return Status;
			}
			Commands.CommitBarriers();
			if (auto Status = Commands.CopyBuffer(*Destination, 0, *Source, 0, 64); !Status)
			{
				return Status;
			}
			if (auto Status = Commands.SetBufferState(*Source, SourceAfter); !Status)
			{
				return Status;
			}
			if (auto Status = Commands.SetBufferState(*Destination, DestinationAfter); !Status)
			{
				return Status;
			}
			Commands.CommitBarriers();
			return {};
		}

		struct FArdaRuntimeBatchSource final : IArdaNativeKernelSource
		{
			const char* GetProviderId() const noexcept override
			{
				return BatchProviderId;
			}

			const char* GetFormat() const noexcept override
			{
				return "test-kernel";
			}
		};

		struct FArdaRuntimeBatchProvider final : IArdaNativeComputeProvider
		{
			const FArdaNativeProviderDesc mDesc{BatchProviderId, {"*"}, {"test-kernel"}};
			eastl::shared_ptr<FArdaRuntimeConversionTrace> mTrace;

			const FArdaNativeProviderDesc& GetDesc() const noexcept override
			{
				return mDesc;
			}

			TArdaRHIResult<FArdaNativeProviderSupport> ProbeDevice(const IArdaRHIDevice&) const override
			{
				FArdaNativeProviderSupport Support;
				Support.mMode = EArdaNativeExecutionMode::ContextSwitching;
				return {Support, {}};
			}

			TArdaRHIResult<eastl::shared_ptr<const IArdaNativeKernelSource>> LoadKernel(const FArdaNativeKernelBinary&,
			    const FArdaNativeKernelLayout&) const override
			{
				return {eastl::make_shared<FArdaRuntimeBatchSource>(), {}};
			}

			FArdaRHIStatus CheckSupport(const FArdaNativeComputeContext&,
			    const FArdaNativeOperand&,
			    const IArdaNativeKernelSource&) const override
			{
				return !mTrace || mTrace->mbNativeSupported
				    ? FArdaRHIStatus{}
				    : FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Native fixture disabled.");
			}

			TArdaRHIResult<FArdaNativeResourceHandoff> QueryHandoff(const FArdaNativeComputeContext&,
			    const FArdaNativeResourceSlot& Slot,
			    const FArdaNativeResourceView&) const override
			{
				return {{EArdaNativeHandoff::Direct,
				            Slot.mAccess == EArdaComputeAccess::Read ? EArdaRHIResourceState::CopySource
				                                                     : EArdaRHIResourceState::CopyDest},
				    {}};
			}

			TArdaRHIResult<FArdaNativeWorkRef> Prepare(const FArdaNativeComputeContext&,
			    const FArdaNativeOperand&,
			    const IArdaNativeKernelSource&,
			    const FArdaNativeInvocation& Invocation,
			    const FArdaNativeLaunch&) const override
			{
				if (Invocation.mResources.empty())
				{
					return {MakeArdaNativeWork(
					            [Trace = mTrace](IArdaRHICommandList&) -> FArdaRHIStatus
					            {
						            if (Trace)
						            {
							            Trace->mEvents.push_back("native work");
						            }
						            return {};
					            }),
					    {}};
				}
				return {MakeArdaNativeWork(
				            [Input = AsRuntimeTestBuffer(Invocation.mResources[0]),
				                Output = AsRuntimeTestBuffer(Invocation.mResources[1]),
				                Trace = mTrace](IArdaRHICommandList& Commands)
				            {
					            Trace->mEvents.push_back("native work");
					            return RecordConversionCopy(Commands,
					                Input,
					                Output,
					                EArdaRHIResourceState::CopySource,
					                EArdaRHIResourceState::CopyDest);
				            }),
				    {}};
			}

			FArdaRHIStatus RecordBatch(IArdaRHICommandList& Commands,
			    const eastl::vector<FArdaNativeWorkRef>& Work) const override
			{
				if (mTrace)
				{
					mTrace->mEvents.push_back("native batch");
				}
				for (const auto& Entry : Work)
				{
					if (auto Status = Entry->Record(Commands); !Status)
					{
						return Status;
					}
				}
				return {};
			}
		};

		TArdaRHIResult<eastl::shared_ptr<FArdaRuntimeBatchProvider>> GetRuntimeTestNativeProvider()
		{
			static const auto Provider = eastl::make_shared<FArdaRuntimeBatchProvider>();
			static const auto Status = GetArdaNativeComputeRegistry().RegisterProvider(Provider);
			return {Provider, Status};
		}

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaNativeAdmissionSubgraphParameters)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaNativeAdmissionSubgraph : TArdaNodeDefinition<FArdaNativeAdmissionSubgraph,
		                                          FArdaNativeAdmissionSubgraphParameters,
		                                          EArdaNodeType::Subgraph>
		{
			inline static uint32_t sBuilds = 0;

			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.runtime.admission-subgraph", 1};
			}

			static FArdaRHIStatus Build(FArdaSubgraphContext& Context, const FArdaParameters&)
			{
				++sBuilds;
				(void)
				    FArdaRuntimeNodeDefinition::Invoke(Context.GetEdit(), "test.runtime.nested-operand", {}, "native");
				return Context.GetEdit().GetStatus();
			}
		};

		void ExpectFloatBufferEquals(const eastl::vector<uint8_t>& Bytes, float Expected)
		{
			ASSERT_EQ(Bytes.size(), 64u);
			for (size_t I = 0; I < 16; ++I)
			{
				float Value = 0;
				std::memcpy(&Value, Bytes.data() + I * sizeof(float), sizeof(float));
				EXPECT_FLOAT_EQ(Value, Expected);
			}
		}
	}

	// ================================
	// Runtime node registration, archives, validation & admission
	// ================================

	TEST(ArdaRuntimeNode, RegistrationAtomicityArchiveAndInvalidInvocationRollback)
	{
		auto Def = MakeRuntimeTestDefinition("test.runtime.registration");
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(Def));
		const auto Original = FArdaNodeRegistry::Get().Find(Def.mName);
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(Def));
		EXPECT_EQ(Original, FArdaNodeRegistry::Get().Find(Def.mName));
		Def.mArguments[0].mAccess = EArdaComputeAccess::ReadWrite;
		const auto NewDef = MakeRuntimeTestDefinition("test.runtime.atomic-new");
		EXPECT_FALSE(FArdaRuntimeNodeDefinition::Register(eastl::vector<FArdaRuntimeNodeDesc>{NewDef, Def}));
		EXPECT_FALSE(FArdaNodeRegistry::Get().Find(NewDef.mName));
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(Def.mName));

		// Archive restores reference without prior registration; trailing bytes do not pollute registry.
		const auto ArchDef = MakeRuntimeTestDefinition("test.runtime.archive");
		ASSERT_TRUE(RegisterTestFallback(ArchDef));
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(ArchDef));
		FArdaDependencyGraph Graph(MakeRuntimeTestDevice());
		{
			FArdaGraphEdit Edit(Graph);
			const auto Input =
			    Upload(Edit, AllocateBuffer(Edit, RuntimeTestBufferDesc()), eastl::vector<uint8_t>(64, 0));
			const auto Output = AllocateBuffer(Edit, RuntimeTestBufferDesc());
			ASSERT_TRUE(
			    FArdaRuntimeNodeDefinition::Invoke(Edit, ArchDef.mName, MakeRuntimeTestParameters(Input, Output)));
			Edit.Keep(Output);
			ASSERT_TRUE(Edit.Commit());
		}
		const auto Encoded = Graph.Serialize();
		ASSERT_TRUE(Encoded);
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(ArchDef.mName));
		EXPECT_FALSE(FArdaDependencyGraph::Deserialize(Encoded.mValue + "x"));
		EXPECT_FALSE(FArdaNodeRegistry::Get().Find(ArchDef.mName));
		auto Decoded = FArdaDependencyGraph::Deserialize(Encoded.mValue);
		ASSERT_TRUE(Decoded);
		EXPECT_TRUE(FArdaNodeRegistry::Get().Find(ArchDef.mName));
		EXPECT_EQ(Encoded.mValue, Decoded.mValue->Serialize().mValue);
		EXPECT_NE(Encoded.mValue.find(ArchDef.mKernel.mSignature), eastl::string::npos);
		EXPECT_EQ(Encoded.mValue.find(".visible .entry"), eastl::string::npos);

		// Invalid invocation range poisons edit without publishing nodes.
		{
			FArdaDependencyGraph InvalidGraph;
			FArdaGraphEdit Edit(InvalidGraph);
			auto Params = MakeRuntimeTestParameters(AllocateBuffer(Edit, RuntimeTestBufferDesc()),
			    AllocateBuffer(Edit, RuntimeTestBufferDesc()));
			Params.mArguments[1].mRange.mByteSize = 65;
			EXPECT_FALSE(FArdaRuntimeNodeDefinition::Invoke(Edit, ArchDef.mName, Params));
			EXPECT_FALSE(Edit.Commit());
			ASSERT_TRUE(Edit.Cancel());
			EXPECT_EQ(InvalidGraph.GetTopology().GetNodeCount(), 0u);
		}
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(ArchDef.mName));
	}

	TEST(ArdaRuntimeNode, CompileTimeRejectionHandlesMissingOperandsCulledNodesStateMismatchAndDiscovery)
	{
		// Missing provider commits cleanly during authoring and rejects at Compile() with diagnostic context.
		const auto MissingDef = MakeRuntimeTestDefinition("test.runtime.commit-missing");
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(MissingDef));
		FArdaDependencyGraph Graph(MakeRuntimeTestDevice());
		{
			FArdaGraphEdit Edit(Graph);
			const auto Input = AllocateInitializedBuffer(Edit, RuntimeTestBufferDesc(), eastl::vector<uint8_t>(64, 0));
			const auto Output = AllocateBuffer(Edit, RuntimeTestBufferDesc());
			ASSERT_TRUE(FArdaRuntimeNodeDefinition::Invoke(Edit,
			    MissingDef.mName,
			    MakeRuntimeTestParameters(Input, Output),
			    "missing-kernel"));
			Edit.Keep(Output);
			ASSERT_TRUE(Edit.Commit());
		}
		const auto Status = Graph.Compile();
		EXPECT_EQ(Status.mCode, EArdaRHIResult::Unsupported);
		EXPECT_NE(Status.mMessage.find("missing-kernel"), eastl::string::npos);

		// Culled operand compiles cleanly even without a provider.
		{
			FArdaDependencyGraph CulledGraph(MakeRuntimeTestDevice());
			FArdaGraphEdit Edit(CulledGraph);
			const auto Input = AllocateInitializedBuffer(Edit, RuntimeTestBufferDesc(), eastl::vector<uint8_t>(64, 0));
			const auto Output = AllocateBuffer(Edit, RuntimeTestBufferDesc());
			ASSERT_TRUE(
			    FArdaRuntimeNodeDefinition::Invoke(Edit, MissingDef.mName, MakeRuntimeTestParameters(Input, Output)));
			ASSERT_TRUE(Edit.Commit());
			EXPECT_TRUE(CulledGraph.Compile());
		}
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(MissingDef.mName));

		// Incompatible shader state fails Compile(); archive preserves state & graphics binding override.
		auto StateDef = MakeRuntimeTestDefinition("test.runtime.state-mismatch");
		StateDef.mArguments[0].mState = EArdaRHIResourceState::CopySource;
		ASSERT_TRUE(RegisterTestFallback(StateDef));
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(StateDef));
		EXPECT_EQ(FArdaRuntimeNodeDefinition::Deserialize(FArdaRuntimeNodeDefinition::Serialize(StateDef).mValue)
		              .mValue.mArguments[0]
		              .mState,
		    EArdaRHIResourceState::CopySource);
		{
			FArdaDependencyGraph StateGraph(MakeRuntimeTestDevice());
			FArdaGraphEdit Edit(StateGraph);
			const auto Input = AllocateInitializedBuffer(Edit, RuntimeTestBufferDesc(), eastl::vector<uint8_t>(64, 0));
			const auto Output = AllocateBuffer(Edit, RuntimeTestBufferDesc());
			ASSERT_TRUE(
			    FArdaRuntimeNodeDefinition::Invoke(Edit, StateDef.mName, MakeRuntimeTestParameters(Input, Output)));
			Edit.Keep(Output);
			ASSERT_TRUE(Edit.Commit());
			EXPECT_EQ(StateGraph.Compile().mCode, EArdaRHIResult::Unsupported);
		}
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(StateDef.mName));
		(void)GetArdaNativeComputeRegistry().UnregisterOperand(StateDef.mName.c_str());

		auto OverrideDef = MakeRuntimeTestDefinition("test.runtime.graphics-binding-override");
		OverrideDef.mArguments[0].mResourceType = EArdaRHIResourceType::Texture;
		OverrideDef.mArguments[0].mFormat = EArdaRHIFormat::RGBA8UInt;
		auto Encoded = FArdaRuntimeNodeDefinition::Serialize(OverrideDef);
		ASSERT_TRUE(Encoded);
		const auto Decoded = FArdaRuntimeNodeDefinition::Deserialize(Encoded.mValue);
		ASSERT_TRUE(Decoded);
		EXPECT_EQ(Decoded.mValue.mArguments[0].mResourceType, EArdaRHIResourceType::Texture);
		EXPECT_EQ(Decoded.mValue.mArguments[0].mFormat, EArdaRHIFormat::RGBA8UInt);
		EXPECT_EQ(Decoded.mValue.mLayout.mArguments[0].mKind, EArdaNativeArgumentKind::Buffer);
		EXPECT_TRUE(Decoded.mValue.mbRequiresRegisteredConversions);
		Encoded.mValue[Encoded.mValue.size() - 2] = 3;
		EXPECT_FALSE(FArdaRuntimeNodeDefinition::Deserialize(Encoded.mValue));

		// Saved operand ID & functionality discovery serialize, fail Compile() when missing/unloaded,
		// succeed when plugin registers them, and invalidate cached revisions on UnloadPlugin.
		{
			FArdaRuntimeNodeDesc NamedOp;
			NamedOp.mName = "test.runtime.saved-operand";
			NamedOp.mOperandId = "plugin.saved.op";
			NamedOp.mExpectedSignature = "saved-v1";
			NamedOp.mLayout = {24,
			    8,
			    {{0, 8, 8, EArdaNativeArgumentKind::Buffer},
			        {8, 8, 8, EArdaNativeArgumentKind::Buffer},
			        {16, 4, 4, EArdaNativeArgumentKind::Value}}};
			NamedOp.mArguments = {{"Input", EArdaComputeAccess::Read},
			    {"Output", EArdaComputeAccess::Write},
			    {"Count", EArdaComputeAccess::Read}};

			const auto EncodedV5 = FArdaRuntimeNodeDefinition::Serialize(NamedOp);
			ASSERT_TRUE(EncodedV5);
			const auto DecodedV5 = FArdaRuntimeNodeDefinition::Deserialize(EncodedV5.mValue);
			ASSERT_TRUE(DecodedV5);
			EXPECT_EQ(DecodedV5.mValue.mOperandId, "plugin.saved.op");
			EXPECT_EQ(DecodedV5.mValue.mExpectedSignature, "saved-v1");
			ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(DecodedV5.mValue));

			FArdaRuntimeNodeDesc FuncOp = NamedOp;
			FuncOp.mName = "test.runtime.func-discovery";
			FuncOp.mOperandId.clear();
			FuncOp.mRequiredFunctionality = "test-unique-func-v1";
			const auto DecodedFunc =
			    FArdaRuntimeNodeDefinition::Deserialize(FArdaRuntimeNodeDefinition::Serialize(FuncOp).mValue);
			ASSERT_TRUE(DecodedFunc);
			EXPECT_EQ(DecodedFunc.mValue.mRequiredFunctionality, "test-unique-func-v1");
			ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(DecodedFunc.mValue));

			FArdaDependencyGraph DiscoveryGraph(MakeRuntimeTestDevice());
			{
				FArdaGraphEdit Edit(DiscoveryGraph);
				const auto Input =
				    AllocateInitializedBuffer(Edit, RuntimeTestBufferDesc(), eastl::vector<uint8_t>(64, 0));
				const auto Mid = AllocateBuffer(Edit, RuntimeTestBufferDesc());
				const auto Output = AllocateBuffer(Edit, RuntimeTestBufferDesc());
				ASSERT_TRUE(FArdaRuntimeNodeDefinition::Invoke(Edit,
				    NamedOp.mName,
				    MakeRuntimeTestParameters(Input, Mid),
				    "saved-op-node"));
				ASSERT_TRUE(FArdaRuntimeNodeDefinition::Invoke(Edit,
				    FuncOp.mName,
				    MakeRuntimeTestParameters(Mid, Output),
				    "func-op-node"));
				Edit.Keep(Output);
				ASSERT_TRUE(Edit.Commit());
			}
			// Missing operand fails Compile() cleanly.
			const auto MissingStatus = DiscoveryGraph.Compile();
			EXPECT_EQ(MissingStatus.mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(MissingStatus.mMessage.find("plugin.saved.op"), eastl::string::npos);

			// Admit a plugin providing "plugin.saved.op" with functionality "test-unique-func-v1" and an
			// unsupported native provider; without a shader fallback Compile() must still reject.
			ASSERT_TRUE(GetRuntimeTestNativeProvider());
			static const uint8_t FakeBytes[] = {1, 2, 3, 4};
			static const FArdaNativePluginSlotDescV1 PluginSlots[] = {
			    {"Input", EArdaNativePluginResourceKind::Buffer, EArdaNativePluginAccess::Read, 0, nullptr},
			    {"Output", EArdaNativePluginResourceKind::Buffer, EArdaNativePluginAccess::Write, 0, nullptr}};
			static const FArdaNativePluginArgLayoutV1 PluginArgs[] = {{0, 8, 8, EArdaNativePluginArgKind::Buffer},
			    {8, 8, 8, EArdaNativePluginArgKind::Buffer},
			    {16, 4, 4, EArdaNativePluginArgKind::Value}};
			static const char* const AbsentProviders[] = {"absent.native.provider"};
			static const char* const LiveProviders[] = {BatchProviderId};
			static const char* const Tags[] = {"test-unique-func-v1"};
			static const FArdaNativePluginBinaryDescV1 Bins[] = {
			    {"bin0", "*", "test-kernel", 0, 0, "fixture", FakeBytes, sizeof(FakeBytes), nullptr, 0}};
			const auto Select0 = [](const FArdaNativePluginSelectInputV1* In,
			                         FArdaNativePluginSelectionV1* Out) -> EArdaNativePluginStatus
			{
				Out->mBinaryIndex = 0;
				Out->mLaunch = In->mDefaultLaunch;
				return EArdaNativePluginStatus::Ok;
			};

			FArdaNativePluginOperatorDescV1 OpDesc;
			OpDesc.mOperatorId = "plugin.saved.op";
			OpDesc.mSignature = "saved-v1";
			OpDesc.mFunctionalities = Tags;
			OpDesc.mFunctionalityCount = 1;
			OpDesc.mParameterSize = 24;
			OpDesc.mParameterAlignment = 8;
			OpDesc.mSlots = PluginSlots;
			OpDesc.mSlotCount = 2;
			OpDesc.mArgLayouts = PluginArgs;
			OpDesc.mArgLayoutCount = 3;
			OpDesc.mSupportedProviders = AbsentProviders;
			OpDesc.mSupportedProviderCount = 1;
			OpDesc.mBinaries = Bins;
			OpDesc.mBinaryCount = 1;
			OpDesc.mSelectKernel = Select0;

			FArdaNativeComputePluginDescriptorV1 PluginDesc;
			PluginDesc.mPluginId = "test.discovery.plugin";
			PluginDesc.mPluginVersion = "1.0.0";
			PluginDesc.mOperators = &OpDesc;
			PluginDesc.mOperatorCount = 1;

			ASSERT_TRUE(GetArdaNativeComputeRegistry().RegisterPlugin(&PluginDesc));
			EXPECT_EQ(DiscoveryGraph.Compile().mCode, EArdaRHIResult::Unsupported);
			ASSERT_TRUE(GetArdaNativeComputeRegistry().UnloadPlugin("test.discovery.plugin"));

			// Re-admit with the supported provider: Compile() now succeeds and caches revision.
			OpDesc.mSupportedProviders = LiveProviders;
			ASSERT_TRUE(GetArdaNativeComputeRegistry().RegisterPlugin(&PluginDesc));
			ASSERT_TRUE(DiscoveryGraph.Compile());
			(void)DiscoveryGraph.Execute();
			ASSERT_FALSE(DiscoveryGraph.GetRevisionStats().mbEditQueueLocked);
			// Unloading the plugin immediately causes cached revision Compile() to reject.
			ASSERT_TRUE(GetArdaNativeComputeRegistry().UnloadPlugin("test.discovery.plugin"));
			EXPECT_EQ(DiscoveryGraph.Compile().mCode, EArdaRHIResult::Unsupported);

			ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(NamedOp.mName));
			ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(FuncOp.mName));
		}
	}

	TEST(ArdaRuntimeNode, NestedSubgraphCompileRejectionLateBatchingAndRequiredConversionEnforcement)
	{
		// Bound graph validates nested operands during Compile() rather than Commit().
		FArdaRuntimeNodeDesc NestedDef;
		NestedDef.mName = "test.runtime.nested-operand";
		NestedDef.mKernel = {"test.runtime-nested", "missing-test-provider", "fixture", "no-arguments"};
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(NestedDef));
		FArdaDependencyGraph NestedGraph(MakeRuntimeTestDevice());
		const auto KeepAll = MakeKeepAllOptions(NestedGraph);
		FArdaNativeAdmissionSubgraph::sBuilds = 0;
		{
			FArdaGraphEdit Edit(NestedGraph);
			ASSERT_TRUE(Edit.SetOptions(KeepAll));
			ASSERT_TRUE(FArdaNativeAdmissionSubgraph::Invoke(Edit, FArdaNativeAdmissionSubgraphParameters{}, "nested"));
			ASSERT_TRUE(Edit.Commit());
		}
		EXPECT_EQ(NestedGraph.Compile().mCode, EArdaRHIResult::Unsupported);
		ASSERT_TRUE(RegisterTestFallback(NestedDef));
		ASSERT_TRUE(NestedGraph.Compile());
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(NestedDef.mName));
		(void)GetArdaNativeComputeRegistry().UnregisterOperand(NestedDef.mName.c_str());

		// Late kernel registration batches compatible packaged operands into one dispatch.
		FArdaRuntimeNodeDesc First;
		First.mName = "test.runtime.batch-one";
		First.mKernel = {"test.runtime-batch", BatchProviderId, "fixture", "no-arguments"};
		auto Second = First;
		Second.mName = "test.runtime.batch-two";
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register({First, Second}));
		ASSERT_TRUE(GetRuntimeTestNativeProvider());
		FArdaDependencyGraph BatchGraph(MakeRuntimeTestDevice());
		{
			FArdaGraphEdit Edit(BatchGraph);
			ASSERT_TRUE(Edit.SetOptions(KeepAll));
			ASSERT_TRUE(FArdaRuntimeNodeDefinition::Invoke(Edit, First.mName, {}, "first"));
			ASSERT_TRUE(Edit.Commit());
		}
		EXPECT_EQ(BatchGraph.Compile().mCode, EArdaRHIResult::Unsupported);
		ASSERT_TRUE(RegisterArdaNativeKernelBinary(First.mKernel, {"test-kernel", "fixture", {}, {42}}));
		FArdaDependencyGraph ReadyBatchGraph(MakeRuntimeTestDevice());
		{
			FArdaGraphEdit Edit(ReadyBatchGraph);
			ASSERT_TRUE(Edit.SetOptions(KeepAll));
			const auto A = FArdaRuntimeNodeDefinition::Invoke(Edit, First.mName, {}, "first");
			const auto B = FArdaRuntimeNodeDefinition::Invoke(Edit, Second.mName, {}, "second");
			Edit.Order(A, B);
			ASSERT_TRUE(Edit.Commit());
		}
		const auto Compiled = FArdaInductor::Compile(*ReadyBatchGraph.Preprocess().mValue);
		ASSERT_TRUE(Compiled);
		ASSERT_EQ(Compiled.mValue.mDispatches.size(), 1u);
		EXPECT_EQ(Compiled.mValue.mDispatches.front().mNodes.size(), 2u);
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(First.mName));
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(Second.mName));

		// Restored custom conversion cannot silently become direct when unregistered.
		FArdaRuntimeNodeDesc ConvDef;
		ConvDef.mName = "test.runtime.requires-conversions";
		ConvDef.mKernel = {"test.runtime-requires-conversions", BatchProviderId, "fixture", "no-arguments"};
		ConvDef.mbRequiresRegisteredConversions = true;
		const auto ConvDecoded =
		    FArdaRuntimeNodeDefinition::Deserialize(FArdaRuntimeNodeDefinition::Serialize(ConvDef).mValue);
		ASSERT_TRUE(ConvDecoded);
		ASSERT_TRUE(RegisterArdaNativeKernelBinary(ConvDecoded.mValue.mKernel, {"test-kernel", "fixture", {}, {47}}));
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(ConvDecoded.mValue));
		FArdaDependencyGraph ConvGraph(MakeRuntimeTestDevice());
		{
			FArdaGraphEdit ConvEdit(ConvGraph);
			ASSERT_TRUE(ConvEdit.SetOptions(KeepAll));
			ASSERT_TRUE(FArdaRuntimeNodeDefinition::Invoke(ConvEdit, ConvDef.mName, {}, "converted"));
			ASSERT_TRUE(ConvEdit.Commit());
		}
		const auto Status = ConvGraph.Compile();
		EXPECT_EQ(Status.mCode, EArdaRHIResult::Unsupported);
		EXPECT_NE(Status.mMessage.find("conversion"), eastl::string::npos);
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(ConvDef.mName));
	}

	TEST(ArdaGraphPackage, ExpandsSidecarsReadsReferencesAndRetainsImplementationAfterReplacement)
	{
		// Expands with typed tensor bindings, rejects corrupt transport, and writes kernel sidecar on Save.
		const auto Def = MakeRuntimeCudaDefinition("test.package.retains-reference");
		ASSERT_TRUE(RegisterTestFallback(Def));
		const auto Bytes = MakeRuntimeTestPackage(Def);
		const auto Package = FArdaGraphPackage::Deserialize(Bytes);
		ASSERT_TRUE(Package);
		for (const size_t Size : {size_t{0}, size_t{8}, Bytes.size() / 2, Bytes.size() - 1})
		{
			EXPECT_FALSE(FArdaGraphPackage::Deserialize(Bytes.substr(0, Size)));
		}
		EXPECT_FALSE(FArdaGraphPackage::Deserialize(Bytes + "x"));

		const auto TensorDesc = MakeArdaContiguousTensorDesc(EArdaRHIDataType::Float32, {16});
		ASSERT_TRUE(TensorDesc);
		FArdaDependencyGraph Graph(MakeRuntimeTestDevice());
		{
			FArdaGraphEdit Edit(Graph);
			const auto Input =
			    Upload(Edit, AllocateBuffer(Edit, RuntimeTestBufferDesc()), eastl::vector<uint8_t>(64, 0));
			const auto Invocation = Package.mValue->Invoke(Edit, {{"source", {Input, TensorDesc.mValue}}});
			ASSERT_TRUE(Invocation);
			Edit.Keep(Invocation.mValue.Find("result")->mBuffer);
			ASSERT_TRUE(Edit.Commit());
		}
		EXPECT_EQ(Graph.GetTopology().GetNodeCount(), 2u);
		EXPECT_EQ(Graph.Serialize().mValue.find(".visible .entry"), eastl::string::npos);
		const auto Dir = fileops::TemporaryPath(std::filesystem::temp_directory_path() / "arda-pkg-ref", "test");
		std::filesystem::create_directories(Dir);
		const auto Path = Dir / "model.ardagraph";
		const auto Sidecar = Dir / (std::string(Def.mKernel.mLibrary.c_str()) + ".ardakernels");
		const fileops::FArdaTemporaryFiles Cleanup{{Path, Sidecar, Dir}};
		ASSERT_TRUE(Graph.Save(Path));
		EXPECT_TRUE(std::filesystem::is_regular_file(Sidecar));
		EXPECT_TRUE(FArdaDependencyGraph::Load(Path, Graph.GetDevice()));

		// Reference-only package deserializes and registers portable definition.
		const auto RefPkg =
		    FArdaGraphPackage::Deserialize(MakeRuntimeTestPackage(MakeRuntimeTestDefinition("test.package.ref")));
		ASSERT_TRUE(RefPkg);
		EXPECT_TRUE(RefPkg.mValue->HasStateDict());
		EXPECT_NE(FArdaNodeRegistry::Get().Find("test.package.ref")->mPortableDefinition.find("test.runtime-library"),
		    eastl::string::npos);
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister("test.package.ref"));

		// Loaded package keeps its original implementation even after registry replacement.
		const auto Original = FArdaNodeRegistry::Get().Find(Def.mName);
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(Def.mName));
		auto Replacement = MakeRuntimeTestDefinition(Def.mName.c_str());
		Replacement.mKernel.mSignature = "different-implementation";
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(Replacement));
		FArdaDependencyGraph ReplGraph(MakeRuntimeTestDevice());
		{
			FArdaGraphEdit Edit(ReplGraph);
			const auto Input =
			    Upload(Edit, AllocateBuffer(Edit, RuntimeTestBufferDesc()), eastl::vector<uint8_t>(64, 0));
			const auto Invocation = Package.mValue->Invoke(Edit, {{"source", {Input, TensorDesc.mValue}}});
			ASSERT_TRUE(Invocation);
			Edit.Keep(Invocation.mValue.Find("result")->mBuffer);
			ASSERT_TRUE(Edit.Commit());
		}
		const auto Archive = ReplGraph.Serialize();
		ASSERT_TRUE(Archive);
		EXPECT_NE(Archive.mValue.find(Original->mPortableDefinition), eastl::string::npos);
		EXPECT_EQ(Archive.mValue.find("different-implementation"), eastl::string::npos);
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(Def.mName));
	}

	// ================================
	// GPU runtime conversion, session batching & CUDA package execution
	// ================================

	class FArdaRuntimeConversionGpu : public FArdaTestBackendFixture
	{
	protected:
		void ConfigureTestBackend(FArdaBackendConfiguration& Config) override
		{
			Config.mNativeInteropMode = EArdaNativeInteropMode::ContextSwitch;
		}

		void TearDown() override
		{
			GetRuntimeTestNativeProvider().mValue->mTrace.reset();
			FArdaTestBackendFixture::TearDown();
		}
	};

	class FArdaRuntimeGraphGpu : public FArdaTestCudaBackendFixture
	{
	};

	TEST_P(FArdaRuntimeConversionGpu, RestoredConversionsFallbackFailureAndAdjacentSessions)
	{
		const auto Provider = GetRuntimeTestNativeProvider();
		ASSERT_TRUE(Provider);
		const auto Trace = eastl::make_shared<FArdaRuntimeConversionTrace>();
		Provider.mValue->mTrace = Trace;

		auto Def = MakeRuntimeTestDefinition((eastl::string("test.runtime.conversion.") + GetParam()).c_str());
		Def.mKernel = {"test.runtime-conversions", BatchProviderId, "fixture", "buffer-add-convert"};
		ASSERT_TRUE(RegisterArdaNativeKernelBinary(Def.mKernel, {"test-kernel", "fixture", {}, {43}}));

		static const uint8_t ConvBytes[] = {43};
		static const FArdaNativePluginSlotDescV1 ConvSlots[] = {
		    {"Input", EArdaNativePluginResourceKind::Buffer, EArdaNativePluginAccess::Read, 0, nullptr},
		    {"Output", EArdaNativePluginResourceKind::Buffer, EArdaNativePluginAccess::Write, 0, nullptr}};
		static const FArdaNativePluginArgLayoutV1 ConvArgs[] = {{0, 8, 8, EArdaNativePluginArgKind::Buffer},
		    {8, 8, 8, EArdaNativePluginArgKind::Buffer},
		    {16, 4, 4, EArdaNativePluginArgKind::Value}};
		static const uint32_t ConvStates[] = {static_cast<uint32_t>(EArdaNativePluginResourceState::UnorderedAccess),
		    static_cast<uint32_t>(EArdaNativePluginResourceState::UnorderedAccess)};
		static const char* const ConvProviders[] = {BatchProviderId};
		static const FArdaNativePluginBinaryDescV1 ConvBins[] = {
		    {"fixture", BatchProviderId, "test-kernel", 0, 0, "fixture", ConvBytes, sizeof(ConvBytes), nullptr, 0}};
		const auto SelectConv = [](const FArdaNativePluginSelectInputV1* In,
		                            FArdaNativePluginSelectionV1* Out) -> EArdaNativePluginStatus
		{
			Out->mBinaryIndex = 0;
			Out->mLaunch = In->mDefaultLaunch;
			return EArdaNativePluginStatus::Ok;
		};
		FArdaNativePluginOperatorDescV1 ConvOp;
		ConvOp.mOperatorId = Def.mName.c_str();
		ConvOp.mSignature = Def.mKernel.mSignature.c_str();
		ConvOp.mParameterSize = static_cast<uint32_t>(Def.mLayout.mParameterSize);
		ConvOp.mParameterAlignment = static_cast<uint32_t>(Def.mLayout.mParameterAlignment);
		ConvOp.mSlots = ConvSlots;
		ConvOp.mSlotCount = 2;
		ConvOp.mArgLayouts = ConvArgs;
		ConvOp.mArgLayoutCount = 3;
		ConvOp.mGraphicsStates = ConvStates;
		ConvOp.mGraphicsStateCount = 2;
		ConvOp.mSupportedProviders = ConvProviders;
		ConvOp.mSupportedProviderCount = 1;
		ConvOp.mBinaries = ConvBins;
		ConvOp.mBinaryCount = 1;
		ConvOp.mSelectKernel = SelectConv;

		const eastl::string PluginId = eastl::string("test.conv.plugin.") + GetParam();
		FArdaNativeComputePluginDescriptorV1 ConvPlugin;
		ConvPlugin.mPluginId = PluginId.c_str();
		ConvPlugin.mPluginVersion = "1.0.0";
		ConvPlugin.mOperators = &ConvOp;
		ConvPlugin.mOperatorCount = 1;
		ASSERT_TRUE(GetArdaNativeComputeRegistry().RegisterPlugin(&ConvPlugin));
		ASSERT_TRUE(GetArdaNativeComputeRegistry().AttachOperandConversions(
		    Def.mName.c_str(),
		    Def.mKernel.mSignature.c_str(),
		    [Trace](const FArdaNativeConversionContext& Context, FArdaNativeConversion& Conversion)
		    {
			    auto Desc = RuntimeTestBufferDesc();
			    Desc.mInitialState = EArdaRHIResourceState::Common;
			    auto In = Context.mContext.mDevice->CreateBuffer(Desc);
			    auto Out = Context.mContext.mDevice->CreateBuffer(Desc);
			    if (!In || !Out)
			    {
				    return !In ? In.mStatus : Out.mStatus;
			    }
			    Conversion.mNative.mResources[0] = {In.mValue, {0, 64}};
			    Conversion.mNative.mResources[1] = {Out.mValue, {0, 64}};
			    Conversion.mBeforeNative.push_back(MakeArdaNativeWork(
			        [Trace, Input = AsRuntimeTestBuffer(Context.mGraphics.mResources[0]), Staging = In.mValue](
			            IArdaRHICommandList& Commands)
			        {
				        Trace->mEvents.push_back("graphics to native");
				        if (Trace->mbFailBeforeNative)
				        {
					        return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
					            "Conversion fixture rejected.");
				        }
				        return RecordConversionCopy(Commands,
				            Input,
				            Staging,
				            EArdaRHIResourceState::UnorderedAccess,
				            EArdaRHIResourceState::CopySource);
			        }));
			    return FArdaRHIStatus{};
		    },
		    [Trace](const FArdaNativeConversionContext& Context, FArdaNativeConversion& Conversion)
		    {
			    Conversion.mAfterNative.push_back(MakeArdaNativeWork(
			        [Trace,
			            Staging = AsRuntimeTestBuffer(Conversion.mNative.mResources[1]),
			            Output = AsRuntimeTestBuffer(Context.mGraphics.mResources[1])](IArdaRHICommandList& Commands)
			        {
				        Trace->mEvents.push_back("native to graphics");
				        return RecordConversionCopy(Commands,
				            Staging,
				            Output,
				            EArdaRHIResourceState::CopySource,
				            EArdaRHIResourceState::UnorderedAccess);
			        }));
			    return FArdaRHIStatus{};
		    }));
		ASSERT_TRUE(GetArdaNativeComputeRegistry().AttachOperandFallback(Def.mName.c_str(),
		    Def.mKernel.mSignature.c_str(),
		    {EArdaNativeComputeRoute::ComputeShader,
		        [Trace](const auto&, const FArdaNativeInvocation& Invocation)
		        {
			        return TArdaRHIResult<FArdaNativeWorkRef>{
			            MakeArdaNativeWork(
			                [Trace,
			                    Input = AsRuntimeTestBuffer(Invocation.mResources[0]),
			                    Output = AsRuntimeTestBuffer(Invocation.mResources[1])](IArdaRHICommandList& Commands)
			                {
				                Trace->mEvents.push_back("shader fallback");
				                return RecordConversionCopy(Commands,
				                    Input,
				                    Output,
				                    EArdaRHIResourceState::UnorderedAccess,
				                    EArdaRHIResourceState::UnorderedAccess);
			                }),
			            {}};
		        }}));
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(Def));

		const auto Dir = fileops::TemporaryPath(std::filesystem::temp_directory_path() / "arda-native-conv", "test");
		std::filesystem::create_directories(Dir);
		const auto Path = Dir / "converted.ardagraph";
		const auto Sidecar = Dir / (std::string(Def.mKernel.mLibrary.c_str()) + ".ardakernels");
		const fileops::FArdaTemporaryFiles Cleanup{{Path, Sidecar, Dir}};
		{
			FArdaDependencyGraph Source(mDevice);
			FArdaGraphEdit Edit(Source);
			const auto Input =
			    Upload(Edit, AllocateBuffer(Edit, RuntimeTestBufferDesc()), eastl::vector<uint8_t>(64, 29));
			const auto Output = AllocateBuffer(Edit, RuntimeTestBufferDesc());
			ASSERT_TRUE(FArdaRuntimeNodeDefinition::Invoke(Edit,
			    Def.mName,
			    MakeRuntimeTestParameters(Input, Output),
			    "native"));
			Edit.Keep(Output);
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Source.Save(Path));
			EXPECT_TRUE(std::filesystem::is_regular_file(Sidecar));
		}
		EXPECT_TRUE(
		    FArdaRuntimeNodeDefinition::Deserialize(FArdaNodeRegistry::Get().Find(Def.mName)->mPortableDefinition)
		        .mValue.mbRequiresRegisteredConversions);
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(Def.mName));

		auto Restored = FArdaDependencyGraph::Load(Path, mDevice);
		ASSERT_TRUE(Restored);
		eastl::shared_ptr<eastl::vector<uint8_t>> Bytes;
		{
			FArdaGraphEdit Edit(*Restored.mValue);
			Bytes = Readback(Edit,
			    Edit.UseBuffer(Restored.mValue->FindOutput(Restored.mValue->FindNode("native"), "Output")));
			ASSERT_TRUE(Edit.Commit());
		}
		ASSERT_TRUE(Restored.mValue->Compile());
		ASSERT_TRUE(Restored.mValue->Execute().mStatus);
		EXPECT_EQ(*Bytes, eastl::vector<uint8_t>(64, 29));
		EXPECT_EQ(Trace->mEvents,
		    (eastl::vector<eastl::string>{"graphics to native", "native batch", "native work", "native to graphics"}));

		Trace->mEvents.clear();
		Trace->mbNativeSupported = false;
		ASSERT_TRUE(Restored.mValue->Execute().mStatus);
		EXPECT_EQ(*Bytes, eastl::vector<uint8_t>(64, 29));
		EXPECT_EQ(Trace->mEvents, (eastl::vector<eastl::string>{"shader fallback"}));

		Trace->mEvents.clear();
		Trace->mbNativeSupported = true;
		Trace->mbFailBeforeNative = true;
		EXPECT_EQ(Restored.mValue->Execute().mStatus.mCode, EArdaRHIResult::BackendFailure);
		EXPECT_EQ(Trace->mEvents, (eastl::vector<eastl::string>{"graphics to native"}));
		EXPECT_TRUE(Bytes->empty());
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(Def.mName));
		ASSERT_TRUE(GetArdaNativeComputeRegistry().UnloadPlugin(PluginId.c_str()));
		(void)GetArdaNativeComputeRegistry().UnregisterOperand(Def.mName.c_str());

		// Adjacent direct bindings share one native session.
		Trace->mEvents.clear();
		Trace->mbFailBeforeNative = false;
		FArdaRuntimeNodeDesc First;
		First.mName = eastl::string("test.runtime.session-first.") + GetParam();
		First.mKernel = {"test.runtime-session", BatchProviderId, "fixture", "no-arguments"};
		auto Second = First;
		Second.mName = eastl::string("test.runtime.session-second.") + GetParam();
		ASSERT_TRUE(RegisterArdaNativeKernelBinary(First.mKernel, {"test-kernel", "fixture", {}, {45}}));
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register({First, Second}));
		FArdaDependencyGraph SessionGraph(mDevice);
		{
			FArdaGraphEdit Edit(SessionGraph);
			ASSERT_TRUE(Edit.SetOptions(MakeKeepAllOptions(SessionGraph)));
			const auto A = FArdaRuntimeNodeDefinition::Invoke(Edit, First.mName, {}, "first");
			const auto B = FArdaRuntimeNodeDefinition::Invoke(Edit, Second.mName, {}, "second");
			Edit.Order(A, B);
			ASSERT_TRUE(Edit.Commit());
		}
		ASSERT_TRUE(SessionGraph.Compile());
		ASSERT_TRUE(SessionGraph.Execute().mStatus);
		EXPECT_EQ(Trace->mEvents, (eastl::vector<eastl::string>{"native batch", "native work", "native work"}));
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(First.mName));
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(Second.mName));
	}

	TEST_P(FArdaRuntimeGraphGpu, ExecutesLoadedPackageAndRestoredArchiveWithoutRegistry)
	{
		const auto Desc = MakeArdaContiguousTensorDesc(EArdaRHIDataType::Float32, {16});
		ASSERT_TRUE(Desc);
		const auto Package =
		    FArdaGraphPackage::Deserialize(MakeRuntimeTestPackage(MakeRuntimeCudaDefinition("test.package.add")));
		ASSERT_TRUE(Package);

		// Direct execution across two frames.
		{
			FArdaDependencyGraph Graph(mDevice);
			eastl::shared_ptr<eastl::vector<uint8_t>> Bytes;
			{
				FArdaGraphEdit Edit(Graph);
				const auto Input =
				    Upload(Edit, AllocateBuffer(Edit, RuntimeTestBufferDesc()), eastl::vector<uint8_t>(64, 0));
				const auto Invocation = Package.mValue->Invoke(Edit, {{"source", {Input, Desc.mValue}}});
				ASSERT_TRUE(Invocation);
				Bytes = Readback(Edit, Invocation.mValue.Find("result")->mBuffer);
				ASSERT_TRUE(Edit.Commit());
			}
			ASSERT_TRUE(Graph.Compile());
			for (uint32_t Frame = 0; Frame < 2; ++Frame)
			{
				ASSERT_TRUE(Graph.Execute().mStatus);
				ExpectFloatBufferEquals(*Bytes, 1.0f);
			}
		}

		// Serialized graph restores kernel and initial data without package or registry.
		eastl::string ArchiveBytes;
		{
			FArdaDependencyGraph Source(mDevice);
			FArdaGraphEdit Edit(Source);
			const auto Input = AllocateInitializedBuffer(Edit, RuntimeTestBufferDesc(), eastl::vector<uint8_t>(64, 0));
			const auto Invocation = Package.mValue->Invoke(Edit, {{"source", {Input, Desc.mValue}}}, "model");
			ASSERT_TRUE(Invocation);
			Edit.Keep(Invocation.mValue.Find("result")->mBuffer);
			ASSERT_TRUE(Edit.Commit());
			ArchiveBytes = Source.Serialize().mValue;
		}
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister("test.package.add"));
		const auto Restored = FArdaDependencyGraph::Deserialize(ArchiveBytes, mDevice);
		ASSERT_TRUE(Restored);
		eastl::shared_ptr<eastl::vector<uint8_t>> Output;
		{
			FArdaGraphEdit Edit(*Restored.mValue);
			Output = Readback(Edit,
			    Edit.UseBuffer(Restored.mValue->FindOutput(Restored.mValue->FindNode("model/command0"), "Output")));
			ASSERT_TRUE(Edit.Commit());
		}
		ASSERT_TRUE(Restored.mValue->Compile());
		for (uint32_t Frame = 0; Frame < 2; ++Frame)
		{
			ASSERT_TRUE(Restored.mValue->Execute().mStatus);
			ExpectFloatBufferEquals(*Output, 1.0f);
		}
	}

	TEST_P(FArdaRuntimeGraphGpu, ExportedModelMatchesOfflineReference)
	{
		const auto* PackagePath = std::getenv("ARDA_TEST_MODEL_PACKAGE");
		const auto* InputPath = std::getenv("ARDA_TEST_MODEL_INPUT");
		const auto* ReferencePath = std::getenv("ARDA_TEST_MODEL_REFERENCE");
		if (!PackagePath || !InputPath || !ReferencePath)
		{
			GTEST_SKIP()
			    << "Set ARDA_TEST_MODEL_PACKAGE, ARDA_TEST_MODEL_INPUT and ARDA_TEST_MODEL_REFERENCE for exported model parity.";
		}
		auto Package = FArdaGraphPackage::Load(PackagePath);
		ASSERT_TRUE(Package) << Package.mStatus.mMessage.c_str();
		if (!Package.mValue->HasStateDict())
		{
			const auto* StatePath = std::getenv("ARDA_TEST_MODEL_STATE_DICT");
			const auto Checkpoint = std::filesystem::path(PackagePath).replace_extension(".ardastate");
			Package = Package.mValue->LoadStateDict(StatePath ? std::filesystem::path(StatePath) : Checkpoint);
			ASSERT_TRUE(Package) << Package.mStatus.mMessage.c_str();
		}
		eastl::vector<uint8_t> Input;
		eastl::vector<uint8_t> Reference;
		ASSERT_EQ(fileops::ReadBinaryFile(InputPath, Input), fileops::EArdaFileReadResult::Success);
		ASSERT_EQ(fileops::ReadBinaryFile(ReferencePath, Reference), fileops::EArdaFileReadResult::Success);
		const FArdaGraphPackageTensor* InputTensor = nullptr;
		const FArdaGraphPackageTensor* OutputTensor = nullptr;
		for (const auto& Tensor : Package.mValue->GetTensors())
		{
			if (Tensor.mRole == 1)
			{
				ASSERT_EQ(InputTensor, nullptr);
				InputTensor = &Tensor;
			}
			if (Tensor.mRole == 2)
			{
				ASSERT_EQ(OutputTensor, nullptr);
				OutputTensor = &Tensor;
			}
		}
		ASSERT_TRUE(InputTensor && OutputTensor);
		ASSERT_EQ(InputTensor->mDesc.mDataType, EArdaRHIDataType::Float32);
		ASSERT_EQ(OutputTensor->mDesc.mDataType, EArdaRHIDataType::Float32);
		FArdaDependencyGraph Graph(mDevice);
		eastl::shared_ptr<eastl::vector<uint8_t>> Output;
		{
			FArdaGraphEdit Edit(Graph);
			const auto Buffer = Upload(Edit, AllocateBuffer(Edit, RuntimeTestBufferDesc(Input.size())), Input);
			const auto Invocation = Package.mValue->Invoke(Edit, {{InputTensor->mName, {Buffer, InputTensor->mDesc}}});
			ASSERT_TRUE(Invocation);
			const auto* Result = Invocation.mValue.Find(OutputTensor->mName);
			ASSERT_NE(Result, nullptr);
			const auto Range = GetArdaRHITensorByteRange(Result->mDesc);
			ASSERT_TRUE(Range);
			Output = Readback(Edit, Result->mBuffer, Range.mValue.mByteOffset, Range.mValue.mByteSize);
			ASSERT_TRUE(Edit.Commit());
		}
		ASSERT_TRUE(Graph.Compile());
		ASSERT_TRUE(Graph.Execute().mStatus);
		ASSERT_EQ(Output->size(), Reference.size());
		double MaxError = 0;
		for (size_t Offset = 0; Offset < Reference.size(); Offset += sizeof(float))
		{
			float Actual = 0;
			float Expected = 0;
			std::memcpy(&Actual, Output->data() + Offset, sizeof(float));
			std::memcpy(&Expected, Reference.data() + Offset, sizeof(float));
			ASSERT_TRUE(std::isfinite(Actual));
			MaxError = std::max(MaxError, double(std::abs(Actual - Expected)));
		}
		EXPECT_LT(MaxError, 1e-3);
		RecordProperty("maximum_absolute_error", MaxError);
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaRuntimeGraphGpu);
	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaRuntimeConversionGpu);
}

#include "ArdaBackend.h"
#include "ArdaDependencyGraph.h"
#include "ArdaGraphAdmissionTestDevice.h"
#include "ArdaTestBackend.h"
#include "FileOperations/ArdaFileOperations.h"
#include "NativeCompute/ArdaNativeCompute.h"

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
		constexpr char BatchRuntimeId[] = "test.runtime-context-switch";

		FArdaRuntimeNodeDesc MakeRuntimeTestDefinition(const char* Name, const char* RuntimeId = "test.runtime-absent")
		{
			FArdaRuntimeNodeDesc Desc;
			Desc.mName = Name;
			Desc.mRequiredRuntimeIds = {RuntimeId};
			Desc.mRequiredKernelId = "test.kernel.add";
			Desc.mExpectedSignature = "runtime-test-signature";
			Desc.mLayout.mParameterSize = 24;
			Desc.mLayout.mParameterAlignment = 8;
			Desc.mLayout.mArguments = {{"Input", 0, 8, 8, EArdaComputeArgumentKind::Buffer},
			    {"Output", 8, 8, 8, EArdaComputeArgumentKind::Buffer},
			    {"Count", 16, 4, 4, EArdaComputeArgumentKind::Value}};
			Desc.mArguments = {{"Input", EArdaComputeAccess::Read},
			    {"Output", EArdaComputeAccess::Write},
			    {"Count", EArdaComputeAccess::Read}};
			return Desc;
		}

		FArdaComputeKernelDesc MakeCudaAddKernel(const char* KernelId = "test.package.add")
		{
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
			FArdaComputeKernelDesc Kernel;
			Kernel.mKernelId = KernelId;
			Kernel.mDisplayName = "Arda Runtime Add";
			Kernel.mSignature = "runtime-test-cuda-v1";
			Kernel.mSupportedRuntimeIds = {ArdaComputeRuntimeCudaInGraphicsId, ArdaComputeRuntimeCudaId};
			Kernel.mLayout.mParameterSize = 24;
			Kernel.mLayout.mParameterAlignment = 8;
			Kernel.mLayout.mArguments = {{"Input", 0, 8, 8, EArdaComputeArgumentKind::Buffer},
			    {"Output", 8, 8, 8, EArdaComputeArgumentKind::Buffer},
			    {"Count", 16, 4, 4, EArdaComputeArgumentKind::Value}};
			Kernel.mResources = {{"Input", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read},
			    {"Output", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Write}};
			Kernel.mGraphicsStates = {EArdaRHIResourceState::UnorderedAccess, EArdaRHIResourceState::UnorderedAccess};
			Kernel.mBinaries.push_back({"add.ptx",
			    "*",
			    "ptx",
			    "ArdaRuntimeAdd",
			    50u,
			    false,
			    {},
			    eastl::vector<uint8_t>(Ptx, Ptx + sizeof(Ptx))});
			return Kernel;
		}

		FArdaRuntimeNodeParameters MakeRuntimeTestParameters(FArdaGraphBuffer Input, FArdaGraphBuffer Output)
		{
			return FArdaRuntimeNodeParameters::Create()
			    .AddBuffer(Input, {0, 64})
			    .AddBuffer(Output, {0, 64})
			    .AddScalar(uint32_t{16})
			    .SetBlock(32);
		}

		FArdaRHIBufferDesc RuntimeTestBufferDesc(uint64_t Bytes = 64)
		{
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = Bytes;
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource;
			return Desc;
		}

		/** Serializes a self-contained version 4 .ardagpu test package matching FArdaGraphPackage::Deserialize. */
		eastl::string MakeRuntimeTestPackageV4(const FArdaComputeKernelDesc& Kernel)
		{
			FArdaGraphArchiveWriter Archive;
			Archive.WriteBytes("ARDAGPU\0", 8);
			Archive.Fields(uint32_t{4}, eastl::string("test-package"), uint64_t{2});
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

			// 1 embedded self-contained kernel
			Archive.Write(uint64_t{1});
			Archive.Fields(Kernel.mKernelId,
			    Kernel.mSignature,
			    Kernel.mSupportedRuntimeIds,
			    uint32_t(Kernel.mLayout.mParameterSize),
			    uint32_t(Kernel.mLayout.mParameterAlignment));
			Archive.Write(uint64_t(Kernel.mLayout.mArguments.size()));
			size_t SlotIndex = 0;
			for (const auto& Abi : Kernel.mLayout.mArguments)
			{
				EArdaComputeAccess Access = EArdaComputeAccess::Read;
				if (Abi.mKind != EArdaComputeArgumentKind::Value && SlotIndex < Kernel.mResources.size())
				{
					Access = Kernel.mResources[SlotIndex++].mAccess;
				}
				Archive.Fields(Abi.mName,
				    Access,
				    Abi.mKind,
				    uint32_t(Abi.mOffset),
				    uint32_t(Abi.mSize),
				    uint32_t(Abi.mAlignment));
			}
			const auto& Bin = Kernel.mBinaries.front();
			Archive.Fields(Bin.mFormat, Bin.mEntryPoint, Bin.mTargetArch, uint8_t(Bin.mbExactArch ? 1 : 0), Bin.mBytes);

			// 1 dispatch command + 0 state slots
			Archive.Fields(uint64_t{1},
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

		FArdaRHIStatus RegisterTestFallbackOperand(const char* OperandId, const FArdaRuntimeNodeDesc& Definition)
		{
			FArdaComputeOperand Operand(OperandId);
			Operand.mPreference = EArdaComputePreference::ShaderOnly;
			Operand.mExpectedKernelSignature = Definition.mExpectedSignature;
			Operand.mParameterSize = Definition.mLayout.mParameterSize;
			Operand.mLayout = Definition.mLayout;
			for (size_t I = 0; I < Definition.mArguments.size(); ++I)
			{
				if (Definition.mLayout.mArguments[I].mKind == EArdaComputeArgumentKind::Buffer)
				{
					Operand.mResources.push_back({Definition.mArguments[I].mName,
					    EArdaRHIResourceType::Buffer,
					    Definition.mArguments[I].mAccess});
				}
			}
			Operand.mShaderFallbacks.push_back({EArdaComputeRoute::ComputeShader,
			    [](const auto&, const auto&) -> TArdaRHIResult<FArdaComputeWorkRef>
			    {
				    return {MakeArdaComputeWork(
				                [](IArdaRHICommandList&) -> FArdaRHIStatus
				                {
					                return {};
				                }),
				        {}};
			    },
			    {},
			    "test.noop.fallback"});
			return GetArdaNativeCompute().RegisterOperand(eastl::move(Operand));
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

		struct FArdaRuntimeConversionTrace
		{
			eastl::vector<eastl::string> mEvents;
			bool mbNativeSupported = true;
			bool mbFailBeforeNative = false;
		};

		FArdaRHIBufferRef AsRuntimeTestBuffer(const FArdaComputeResourceView& View)
		{
			return FArdaRHIBufferRef(View.mResource ? View.mResource->AsBuffer() : nullptr);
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

		struct FArdaRuntimeBatchKernel final : IArdaComputePreparedKernel
		{
			const char* GetRuntimeId() const noexcept override
			{
				return BatchRuntimeId;
			}

			const char* GetFormat() const noexcept override
			{
				return "test-kernel";
			}
		};

		struct FArdaRuntimeBatchExtension final : IArdaComputeRuntimeExtension
		{
			const FArdaComputeRuntimeDesc mDesc{BatchRuntimeId,
			    "Test Context-Switch Runtime",
			    "Synthetic batched runtime for dependency graph tests.",
			    {"*"},
			    {"test-kernel"},
			    {}};
			eastl::shared_ptr<FArdaRuntimeConversionTrace> mTrace;

			const FArdaComputeRuntimeDesc& GetDesc() const noexcept override
			{
				return mDesc;
			}

			TArdaRHIResult<FArdaComputeRuntimeSupport> ProbeDevice(const IArdaRHIDevice&) const override
			{
				FArdaComputeRuntimeSupport Support;
				Support.mMode = EArdaComputeExecutionMode::ContextSwitching;
				return {Support, {}};
			}

			TArdaRHIResult<eastl::shared_ptr<const IArdaComputePreparedKernel>> LoadKernel(
			    const FArdaComputeKernelBinary&,
			    const FArdaComputeKernelLayout&) const override
			{
				return {eastl::make_shared<FArdaRuntimeBatchKernel>(), {}};
			}

			FArdaRHIStatus CheckSupport(const FArdaComputeContext&,
			    const FArdaComputeOperand&,
			    const IArdaComputePreparedKernel&,
			    const eastl::shared_ptr<IArdaComputeRuntimeDeviceContext>&) const override
			{
				return !mTrace || mTrace->mbNativeSupported
				    ? FArdaRHIStatus{}
				    : FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Native fixture disabled.");
			}

			TArdaRHIResult<FArdaComputeResourceHandoff> QueryHandoff(const FArdaComputeContext&,
			    const FArdaComputeResourceSlot& Slot,
			    const FArdaComputeResourceView&) const override
			{
				return {{EArdaComputeHandoff::Direct,
				            Slot.mAccess == EArdaComputeAccess::Read ? EArdaRHIResourceState::CopySource
				                                                     : EArdaRHIResourceState::CopyDest},
				    {}};
			}

			TArdaRHIResult<FArdaComputeWorkRef> Prepare(const FArdaComputeContext&,
			    const FArdaComputeOperand&,
			    const IArdaComputePreparedKernel&,
			    const FArdaComputeInvocation& Invocation,
			    const FArdaComputeLaunch&,
			    const eastl::shared_ptr<IArdaComputeRuntimeDeviceContext>&) const override
			{
				if (Invocation.mResources.empty())
				{
					return {MakeArdaComputeWork(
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
				return {MakeArdaComputeWork(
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
			    const eastl::vector<FArdaComputeWorkRef>& Work) const override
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

		TArdaRHIResult<eastl::shared_ptr<FArdaRuntimeBatchExtension>> GetRuntimeTestBatchExtension()
		{
			static const auto Runtime = eastl::make_shared<FArdaRuntimeBatchExtension>();
			static const auto Status = GetArdaComputeRuntimeRegistry().RegisterRuntime(Runtime);
			return {Runtime, Status};
		}

		FArdaComputeKernelDesc MakeEmptyBatchKernel(const char* KernelId)
		{
			FArdaComputeKernelDesc Kernel;
			Kernel.mKernelId = KernelId;
			Kernel.mSignature = "no-arguments";
			Kernel.mSupportedRuntimeIds = {BatchRuntimeId};
			Kernel.mBinaries = {{"fixture", "*", "test-kernel", "fixture", 0u, false, {}, {42}}};
			return Kernel;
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
				(void)FArdaRuntimeNodeDefinition::Invoke(
				    Context.GetEdit(), "test.runtime.nested-operand", {}, "native");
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
		auto ArchDef = MakeRuntimeTestDefinition("test.runtime.archive");
		ArchDef.mOperandId = "test.runtime.archive.op";
		ArchDef.mRequiredKernelId.clear();
		ArchDef.mRequiredRuntimeIds.clear();
		ASSERT_TRUE(RegisterTestFallbackOperand("test.runtime.archive.op", ArchDef));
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
		EXPECT_NE(Encoded.mValue.find(ArchDef.mExpectedSignature), eastl::string::npos);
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
		(void)GetArdaNativeCompute().UnregisterOperand("test.runtime.archive.op");
	}

	TEST(ArdaRuntimeNode, CompileTimeRejectionHandlesMissingOperandsCulledNodesStateMismatchAndDiscovery)
	{
		// Missing runtime/kernel commits cleanly during authoring and rejects at Compile() with diagnostic context.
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

		// Culled operand compiles cleanly even without a runtime/kernel.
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
		StateDef.mOperandId = "test.runtime.state-mismatch.op";
		StateDef.mRequiredKernelId.clear();
		StateDef.mRequiredRuntimeIds.clear();
		StateDef.mArguments[0].mState = EArdaRHIResourceState::CopySource;
		ASSERT_TRUE(RegisterTestFallbackOperand("test.runtime.state-mismatch.op", StateDef));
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
		(void)GetArdaNativeCompute().UnregisterOperand("test.runtime.state-mismatch.op");

		auto OverrideDef = MakeRuntimeTestDefinition("test.runtime.graphics-binding-override");
		OverrideDef.mArguments[0].mResourceType = EArdaRHIResourceType::Texture;
		OverrideDef.mArguments[0].mFormat = EArdaRHIFormat::RGBA8UInt;
		OverrideDef.mbRequiresRegisteredConversions = true;
		auto Encoded = FArdaRuntimeNodeDefinition::Serialize(OverrideDef);
		ASSERT_TRUE(Encoded);
		const auto Decoded = FArdaRuntimeNodeDefinition::Deserialize(Encoded.mValue);
		ASSERT_TRUE(Decoded);
		EXPECT_EQ(Decoded.mValue.mArguments[0].mResourceType, EArdaRHIResourceType::Texture);
		EXPECT_EQ(Decoded.mValue.mArguments[0].mFormat, EArdaRHIFormat::RGBA8UInt);
		EXPECT_EQ(Decoded.mValue.mLayout.mArguments[0].mKind, EArdaComputeArgumentKind::Buffer);
		EXPECT_TRUE(Decoded.mValue.mbRequiresRegisteredConversions);

		// Saved operand ID & functionality discovery serialize, fail Compile() when missing/unloaded,
		// succeed when registered, and invalidate cached revisions when kernel/operand unregisters.
		{
			FArdaRuntimeNodeDesc NamedOp;
			NamedOp.mName = "test.runtime.saved-operand";
			NamedOp.mOperandId = "test.saved.op";
			NamedOp.mExpectedSignature = "saved-v1";
			NamedOp.mLayout = {24,
			    8,
			    {{"Input", 0, 8, 8, EArdaComputeArgumentKind::Buffer},
			        {"Output", 8, 8, 8, EArdaComputeArgumentKind::Buffer},
			        {"Count", 16, 4, 4, EArdaComputeArgumentKind::Value}}};
			NamedOp.mArguments = {{"Input", EArdaComputeAccess::Read},
			    {"Output", EArdaComputeAccess::Write},
			    {"Count", EArdaComputeAccess::Read}};

			const auto EncodedV6 = FArdaRuntimeNodeDefinition::Serialize(NamedOp);
			ASSERT_TRUE(EncodedV6);
			const auto DecodedV6 = FArdaRuntimeNodeDefinition::Deserialize(EncodedV6.mValue);
			ASSERT_TRUE(DecodedV6);
			EXPECT_EQ(DecodedV6.mValue.mOperandId, "test.saved.op");
			EXPECT_EQ(DecodedV6.mValue.mExpectedSignature, "saved-v1");
			ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(DecodedV6.mValue));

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
			EXPECT_NE(MissingStatus.mMessage.find("test.saved.op"), eastl::string::npos);

			// Register kernel + operand requiring an absent runtime -> Compile() still rejects.
			ASSERT_TRUE(GetRuntimeTestBatchExtension());
			FArdaComputeKernelDesc SavedKernel;
			SavedKernel.mKernelId = "test.saved.kernel";
			SavedKernel.mSignature = "saved-v1";
			SavedKernel.mSupportedRuntimeIds = {BatchRuntimeId};
			SavedKernel.mLayout = NamedOp.mLayout;
			SavedKernel.mResources = {{"Input", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read},
			    {"Output", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Write}};
			SavedKernel.mBinaries = {{"bin0", "*", "test-kernel", "fixture", 0u, false, {}, {1, 2, 3, 4}}};
			ASSERT_TRUE(GetArdaComputeKernelRegistry().RegisterKernel(SavedKernel));

			auto AbsentRuntimeOp = FArdaComputeOperand("test.saved.op")
			                           .RequireRuntime("absent.compute.runtime")
			                           .RequireKernel("test.saved.kernel", "saved-v1")
			                           .WithFunctionalities({"test-unique-func-v1"})
			                           .AddBufferArg("Input", EArdaComputeAccess::Read, 0)
			                           .AddBufferArg("Output", EArdaComputeAccess::Write, 8)
			                           .AddScalarArg("Count", 16, 4, 4)
			                           .SetParameterLayout(24, 8);
			ASSERT_TRUE(GetArdaNativeCompute().RegisterOperand(AbsentRuntimeOp));
			EXPECT_EQ(DiscoveryGraph.Compile().mCode, EArdaRHIResult::Unsupported);
			ASSERT_TRUE(GetArdaNativeCompute().UnregisterOperand("test.saved.op"));

			// Re-register with the live runtime: Compile() succeeds and caches revision.
			auto LiveOp = AbsentRuntimeOp;
			LiveOp.RequireRuntime(BatchRuntimeId);
			ASSERT_TRUE(GetArdaNativeCompute().RegisterOperand(eastl::move(LiveOp)));
			ASSERT_TRUE(DiscoveryGraph.Compile());
			(void)DiscoveryGraph.Execute();
			ASSERT_FALSE(DiscoveryGraph.GetRevisionStats().mbEditQueueLocked);

			// Unregistering the kernel immediately causes cached revision Compile() to reject!
			ASSERT_TRUE(GetArdaComputeKernelRegistry().UnregisterKernel("test.saved.kernel"));
			EXPECT_EQ(DiscoveryGraph.Compile().mCode, EArdaRHIResult::Unsupported);

			ASSERT_TRUE(GetArdaNativeCompute().UnregisterOperand("test.saved.op"));
			ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(NamedOp.mName));
			ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(FuncOp.mName));
		}
	}

	TEST(ArdaRuntimeNode, NestedSubgraphCompileRejectionLateBatchingAndRequiredConversionEnforcement)
	{
		// Bound graph validates nested operands during Compile() rather than Commit().
		FArdaRuntimeNodeDesc NestedDef;
		NestedDef.mName = "test.runtime.nested-operand";
		NestedDef.mOperandId = "test.runtime.nested-operand.op";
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
		ASSERT_TRUE(RegisterTestFallbackOperand("test.runtime.nested-operand.op", NestedDef));
		ASSERT_TRUE(NestedGraph.Compile());
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(NestedDef.mName));
		(void)GetArdaNativeCompute().UnregisterOperand("test.runtime.nested-operand.op");

		// Late kernel registration batches compatible direct-kernel nodes into one dispatch.
		FArdaRuntimeNodeDesc First;
		First.mName = "test.runtime.batch-one";
		First.mRequiredRuntimeIds = {BatchRuntimeId};
		First.mRequiredKernelId = "test.runtime.batch.kernel";
		First.mExpectedSignature = "no-arguments";
		auto Second = First;
		Second.mName = "test.runtime.batch-two";
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register({First, Second}));
		ASSERT_TRUE(GetRuntimeTestBatchExtension());
		FArdaDependencyGraph BatchGraph(MakeRuntimeTestDevice());
		{
			FArdaGraphEdit Edit(BatchGraph);
			ASSERT_TRUE(Edit.SetOptions(KeepAll));
			ASSERT_TRUE(FArdaRuntimeNodeDefinition::Invoke(Edit, First.mName, {}, "first"));
			ASSERT_TRUE(Edit.Commit());
		}
		EXPECT_EQ(BatchGraph.Compile().mCode, EArdaRHIResult::Unsupported);
		ASSERT_TRUE(GetArdaComputeKernelRegistry().RegisterKernel(MakeEmptyBatchKernel("test.runtime.batch.kernel")));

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
		(void)GetArdaComputeKernelRegistry().UnregisterKernel("test.runtime.batch.kernel");

		// Restored custom conversion cannot silently become direct when unregistered.
		FArdaRuntimeNodeDesc ConvDef;
		ConvDef.mName = "test.runtime.requires-conversions";
		ConvDef.mRequiredRuntimeIds = {BatchRuntimeId};
		ConvDef.mRequiredKernelId = "test.runtime.conv.kernel";
		ConvDef.mExpectedSignature = "no-arguments";
		ConvDef.mbRequiresRegisteredConversions = true;
		const auto ConvDecoded =
		    FArdaRuntimeNodeDefinition::Deserialize(FArdaRuntimeNodeDefinition::Serialize(ConvDef).mValue);
		ASSERT_TRUE(ConvDecoded);
		ASSERT_TRUE(GetArdaComputeKernelRegistry().RegisterKernel(MakeEmptyBatchKernel("test.runtime.conv.kernel")));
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
		(void)GetArdaComputeKernelRegistry().UnregisterKernel("test.runtime.conv.kernel");
	}

	TEST(ArdaGraphPackage, SelfContainedV4PackageExpandsSavesAndRetainsImplementationAfterReplacement)
	{
		// Version 4 self-contained package embeds kernel descriptors with no sidecar files.
		const auto Kernel = MakeCudaAddKernel("test.package.retains-reference");
		const auto Bytes = MakeRuntimeTestPackageV4(Kernel);
		const auto Package = FArdaGraphPackage::Deserialize(Bytes);
		ASSERT_TRUE(Package) << Package.mStatus.mMessage.c_str();
		EXPECT_TRUE(GetArdaComputeKernelRegistry().FindKernel("test.package.retains-reference") != nullptr);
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
		const auto Dir = fileops::TemporaryPath(std::filesystem::temp_directory_path() / "arda-pkg-v4", "test");
		std::filesystem::create_directories(Dir);
		const auto Path = Dir / "model.ardagraph";
		const fileops::FArdaTemporaryFiles Cleanup{{Path, Dir}};
		ASSERT_TRUE(Graph.Save(Path));
		EXPECT_TRUE(FArdaDependencyGraph::Load(Path, Graph.GetDevice()));

		// Loaded package keeps its original implementation even after registry replacement.
		const auto Original = FArdaNodeRegistry::Get().Find(Kernel.mKernelId);
		ASSERT_TRUE(Original);
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(Kernel.mKernelId));
		auto Replacement = MakeRuntimeTestDefinition(Kernel.mKernelId.c_str());
		Replacement.mExpectedSignature = "different-implementation";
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
		ASSERT_TRUE(FArdaNodeRegistry::Get().Unregister(Kernel.mKernelId));
		(void)GetArdaComputeKernelRegistry().UnregisterKernel(Kernel.mKernelId.c_str());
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
			GetRuntimeTestBatchExtension().mValue->mTrace.reset();
			FArdaTestBackendFixture::TearDown();
		}
	};

	class FArdaRuntimeGraphGpu : public FArdaTestCudaBackendFixture
	{
	};

	TEST_P(FArdaRuntimeConversionGpu, RestoredConversionsFallbackFailureAndAdjacentSessions)
	{
		const auto Runtime = GetRuntimeTestBatchExtension();
		ASSERT_TRUE(Runtime);
		const auto Trace = eastl::make_shared<FArdaRuntimeConversionTrace>();
		Runtime.mValue->mTrace = Trace;

		const eastl::string OpId = eastl::string("test.runtime.conversion.") + GetParam();
		const eastl::string KernelId = eastl::string("test.runtime.conversion.kernel.") + GetParam();

		FArdaComputeKernelDesc ConvKernel;
		ConvKernel.mKernelId = KernelId;
		ConvKernel.mSignature = "buffer-add-convert";
		ConvKernel.mSupportedRuntimeIds = {BatchRuntimeId};
		ConvKernel.mLayout = {24,
		    8,
		    {{"Input", 0, 8, 8, EArdaComputeArgumentKind::Buffer},
		        {"Output", 8, 8, 8, EArdaComputeArgumentKind::Buffer},
		        {"Count", 16, 4, 4, EArdaComputeArgumentKind::Value}}};
		ConvKernel.mResources = {{"Input", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read},
		    {"Output", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Write}};
		ConvKernel.mGraphicsStates = {EArdaRHIResourceState::UnorderedAccess, EArdaRHIResourceState::UnorderedAccess};
		ConvKernel.mBinaries = {{"fixture", "*", "test-kernel", "fixture", 0u, false, {}, {43}}};
		ASSERT_TRUE(GetArdaComputeKernelRegistry().RegisterKernel(ConvKernel));

		auto ConvOp = FArdaComputeOperand::FromKernel(ConvKernel, {BatchRuntimeId}, OpId);
		ConvOp.mGraphicsToNative = [Trace](const FArdaComputeConversionContext& Context,
		                               FArdaComputeConversion& Conversion)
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
			Conversion.mBeforeNative.push_back(MakeArdaComputeWork(
			    [Trace, Input = AsRuntimeTestBuffer(Context.mGraphics.mResources[0]), Staging = In.mValue](
			        IArdaRHICommandList& Commands)
			    {
				    Trace->mEvents.push_back("graphics to native");
				    if (Trace->mbFailBeforeNative)
				    {
					    return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Conversion fixture rejected.");
				    }
				    return RecordConversionCopy(Commands,
				        Input,
				        Staging,
				        EArdaRHIResourceState::UnorderedAccess,
				        EArdaRHIResourceState::CopySource);
			    }));
			return FArdaRHIStatus{};
		};
		ConvOp.mNativeToGraphics = [Trace](const FArdaComputeConversionContext& Context,
		                               FArdaComputeConversion& Conversion)
		{
			Conversion.mAfterNative.push_back(MakeArdaComputeWork(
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
		};
		ConvOp.mShaderFallbacks.push_back({EArdaComputeRoute::ComputeShader,
		    [Trace](const auto&, const FArdaComputeInvocation& Invocation) -> TArdaRHIResult<FArdaComputeWorkRef>
		    {
			    return {MakeArdaComputeWork(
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
		    },
		    {},
		    "conv.fallback"});
		ASSERT_TRUE(GetArdaNativeCompute().RegisterOperand(eastl::move(ConvOp)));

		FArdaRuntimeNodeDesc Def;
		Def.mName = OpId;
		Def.mOperandId = OpId;
		Def.mExpectedSignature = "buffer-add-convert";
		Def.mLayout = ConvKernel.mLayout;
		Def.mArguments = {{"Input", EArdaComputeAccess::Read},
		    {"Output", EArdaComputeAccess::Write},
		    {"Count", EArdaComputeAccess::Read}};
		Def.mbRequiresRegisteredConversions = true;
		ASSERT_TRUE(FArdaRuntimeNodeDefinition::Register(Def));

		const auto Dir = fileops::TemporaryPath(std::filesystem::temp_directory_path() / "arda-native-conv", "test");
		std::filesystem::create_directories(Dir);
		const auto Path = Dir / "converted.ardagraph";
		const fileops::FArdaTemporaryFiles Cleanup{{Path, Dir}};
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
		(void)GetArdaNativeCompute().UnregisterOperand(OpId.c_str());
		(void)GetArdaComputeKernelRegistry().UnregisterKernel(KernelId.c_str());

		// Adjacent direct bindings share one native session.
		Trace->mEvents.clear();
		Trace->mbFailBeforeNative = false;
		const eastl::string SessionKernelId = eastl::string("test.runtime.session.kernel.") + GetParam();
		ASSERT_TRUE(GetArdaComputeKernelRegistry().RegisterKernel(MakeEmptyBatchKernel(SessionKernelId.c_str())));

		FArdaRuntimeNodeDesc First;
		First.mName = eastl::string("test.runtime.session-first.") + GetParam();
		First.mRequiredRuntimeIds = {BatchRuntimeId};
		First.mRequiredKernelId = SessionKernelId;
		First.mExpectedSignature = "no-arguments";
		auto Second = First;
		Second.mName = eastl::string("test.runtime.session-second.") + GetParam();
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
		(void)GetArdaComputeKernelRegistry().UnregisterKernel(SessionKernelId.c_str());
	}

	TEST_P(FArdaRuntimeGraphGpu, ExecutesLoadedV4PackageAndRestoredArchiveWithoutRegistry)
	{
		const auto Desc = MakeArdaContiguousTensorDesc(EArdaRHIDataType::Float32, {16});
		ASSERT_TRUE(Desc);
		const auto Package = FArdaGraphPackage::Deserialize(MakeRuntimeTestPackageV4(MakeCudaAddKernel()));
		ASSERT_TRUE(Package) << Package.mStatus.mMessage.c_str();

		// Direct execution across two frames (using dynamically auto-discovered ArdaCudaRuntimeExtension).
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

		// Serialized graph restores node and initial data without re-loading package.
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

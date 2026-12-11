#include "ArdaBackend.h"
#include "ArdaDependencyGraph.h"
#include "ArdaGraphTestHelpers.h"
#include "ArdaGraphTestNodeTypes.h"
#include "ArdaTestBackend.h"
#include "Graph/DefaultNodes/ArdaDependencyGraphNodes.h"
#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "Graph/DefaultNodes/ArdaGraphicsOperations.h"
#include "Graph/Node/ArdaGraphEdit.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Inductor/Compiler/ArdaInductorCompilerInternal.h"
#include "Inductor/Compiler/ArdaMemoryPlanner.h"
#include "RHI/Providers/ArdaBackendProvider.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"
#include "RHI/Shaders/ArdaShaderCompiler.h"
#include "../../../../Docs/ArdaRDG/Examples/ArdaInductorRulePolicy.h"

#include <EASTL/algorithm.h>
#include <gtest/gtest.h>
#include <atomic>
#include <cstring>

namespace arda
{
	FArdaRHIStatus RunMeshRecipe(FArdaRHIDeviceRef Device);
	FArdaRHIStatus RunRasterRecipe(FArdaRHIDeviceRef Device);
	FArdaRHIStatus RunWorkRecipe(FArdaRHIDeviceRef Device);
	FArdaRHIStatus RunComputeRecipe(FArdaRHIDeviceRef Device);
}

namespace arda::inductor_memory_queue_recipe_gpu_tests
{
	using namespace arda;

	// ================================
	// Resource usage deduction shaders & nodes
	// ================================

	class FArdaUsageShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_SRV(mInput, 0, 0, EArdaRHIShaderStage::Compute)
			ARDA_INTERNAL_SHADER_PARAMETER_SCALAR(EArdaShaderParameterKind::BufferUAV,
			    EArdaRHIBindingType::RawBufferUAV,
			    FArdaRHIBufferRef,
			    mOutput,
			    0,
			    0,
			    EArdaRHIShaderStage::Compute)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaUsageShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaUsageShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaResourceUsageGpu.hlsl",
	    "ResourceUsageDeduction",
	    "UsageCS",
	    EArdaRHIShaderStage::Compute)

	class FArdaUsageVertexShader final : public FArdaGlobalShader
	{
	public:
		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaParameters)
			ARDA_SHADER_BUFFER_SRV(mPositions, 0, 0, EArdaRHIShaderStage::Vertex)
		ARDA_END_SHADER_PARAMETER_STRUCT()
		ARDA_DECLARE_GLOBAL_SHADER(FArdaUsageVertexShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaUsageVertexShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaResourceUsageGraphics.hlsl",
	    "ResourceUsageVertex",
	    "UsageVS",
	    EArdaRHIShaderStage::Vertex)

	class FArdaUsagePixelShader final : public FArdaGlobalShader
	{
	public:
		ARDA_DECLARE_GLOBAL_SHADER(FArdaUsagePixelShader);
	};
	ARDA_IMPLEMENT_GLOBAL_SHADER_WITHOUT_PARAMETERS(FArdaUsagePixelShader,
	    ARDA_RDG_TEST_SHADER_SOURCE_DIR "/ArdaResourceUsageGraphics.hlsl",
	    "ResourceUsagePixel",
	    "UsagePS",
	    EArdaRHIShaderStage::Pixel)

	using FArdaUsageShaderState = graph_test_helpers::FArdaPreparedTestShaderState;

	template <class TShader>
	auto PrepareUsageShader(FArdaRHIDeviceRef Device)
	{
		return graph_test_helpers::PrepareTestShader<TShader>(eastl::move(Device));
	}

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaUsageComputeParameters)
		ARDA_NODE_SHADER_BUFFER(mInput, FArdaUsageShader::FArdaParameters, mInput)
		ARDA_NODE_SHADER_BUFFER(mOutput, FArdaUsageShader::FArdaParameters, mOutput)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaUsageComputeNode
	    : TArdaNodeDefinition<FArdaUsageComputeNode, FArdaUsageComputeParameters, EArdaNodeType::Compute>
	{
		using FArdaState = FArdaUsageShaderState;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.resource-usage.compute", 1};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
		{
			return PrepareUsageShader<FArdaUsageShader>(eastl::move(Device));
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState& State)
		{
			FArdaDependencyNodeDesc D;
			D.mPipelineStages = {State.mStage};
			D.mPipelines = {{"default", 0, EArdaPipelineStateKind::Compute}};
			return D;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters&,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			if (auto Status = Context.SetComputeState(); !Status)
			{
				return Status;
			}
			Context.GetCommands().Dispatch(1, 1, 1);
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaUsageComputeNode, ComputeResourceUsage);
	ARDA_DEFINE_GRAPH_NODE(FArdaUsageComputeNode, ComputeResourceUsage);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaUsageVertexParameters)
		ARDA_NODE_SHADER_BUFFER(mPositions, FArdaUsageVertexShader::FArdaParameters, mPositions)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaUsageVertexNode
	    : TArdaNodeDefinition<FArdaUsageVertexNode, FArdaUsageVertexParameters, EArdaNodeType::Vertex>
	{
		using FArdaState = FArdaUsageShaderState;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.resource-usage.vertex", 1};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
		{
			return PrepareUsageShader<FArdaUsageVertexShader>(eastl::move(Device));
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState& State)
		{
			FArdaDependencyNodeDesc D;
			D.mPipelineStages = {State.mStage};
			return D;
		}

		static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext&,
		    const FArdaParameters&,
		    const FArdaState&,
		    FArdaInstanceState&,
		    FArdaGraphicsWork& Work)
		{
			Work.mDraw.mVertexCount = 3;
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaUsageVertexNode, ResourceUsageVertices);
	ARDA_DEFINE_GRAPH_NODE(FArdaUsageVertexNode, ResourceUsageVertices);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaUsagePixelParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mInput)
		ARDA_NODE_COLOR_TARGET(mColor)
		ARDA_NODE_DEPTH_TARGET(mDepth, EArdaDependencyAccess::Write)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaUsagePixelNode
	    : TArdaNodeDefinition<FArdaUsagePixelNode, FArdaUsagePixelParameters, EArdaNodeType::Pixel>
	{
		using FArdaState = FArdaUsageShaderState;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.resource-usage.pixel", 1};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device)
		{
			return PrepareUsageShader<FArdaUsagePixelShader>(eastl::move(Device));
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState& State)
		{
			FArdaDependencyNodeDesc D;
			D.mPipelineStages = {State.mStage};
			return D;
		}

		static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&,
		    FArdaGraphicsWork&)
		{
			if (auto Status =
			        Context.GetCommands().ClearTexture(*Context.GetTexture(P.mColor), {}, {1.f, 0.f, 0.f, 1.f});
			    !Status)
			{
				return Status;
			}
			return Context.GetCommands()
			    .ClearDepthStencilTexture(*Context.GetTexture(P.mDepth), {}, true, 0.f, false, 0);
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaUsagePixelNode, ResourceUsagePixels);
	ARDA_DEFINE_GRAPH_NODE(FArdaUsagePixelNode, ResourceUsagePixels);

	// ================================
	// Workspace, Queue, and Recipe nodes
	// ================================

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaWorkspaceTestParameters)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCost, 1)
	ARDA_END_NODE_PARAMETER_STRUCT()

	template <EArdaDependencyNodeKind Kind>
	struct TArdaWorkspaceTestNode
	    : TArdaNodeDefinition<TArdaWorkspaceTestNode<Kind>, FArdaWorkspaceTestParameters, ArdaTestNodeType(Kind)>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {Kind == EArdaDependencyNodeKind::Graphics ? "test.inductor.workspace-graphics"
			                                                  : "test.inductor.workspace-compute",
			    1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaWorkspaceTestParameters& P,
		    const FArdaEmptyDependencyNodeState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mbSideEffect = true;
			Desc.mEstimatedCost = P.mCost;
			Desc.mTransientWorkspaceBytes = 4096;
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaWorkspaceTestParameters&,
		    const FArdaEmptyDependencyNodeState&,
		    FArdaEmptyDependencyNodeState&)
		{
			return {};
		}
	};

	using FArdaGraphicsWorkspaceNode = TArdaWorkspaceTestNode<EArdaDependencyNodeKind::Graphics>;
	ARDA_DECLARE_GRAPH_NODE(FArdaGraphicsWorkspaceNode, GraphicsWorkspace);
	ARDA_DEFINE_GRAPH_NODE(FArdaGraphicsWorkspaceNode, GraphicsWorkspace);
	using FArdaComputeWorkspaceNode = TArdaWorkspaceTestNode<EArdaDependencyNodeKind::Compute>;
	ARDA_DECLARE_GRAPH_NODE(FArdaComputeWorkspaceNode, ComputeWorkspace);
	ARDA_DEFINE_GRAPH_NODE(FArdaComputeWorkspaceNode, ComputeWorkspace);

	constexpr uint32_t QueueTraceCount = 7;
	constexpr uint32_t QueueTestWordCount = 64;

	struct FArdaQueueGpuTrace
	{
		FArdaQueueGpuTrace()
		{
			for (uint32_t Index = 0; Index < QueueTraceCount; ++Index)
			{
				mQueues[Index].store(UINT32_MAX, std::memory_order_relaxed);
				mCalls[Index].store(0, std::memory_order_relaxed);
			}
		}

		std::atomic<uint32_t> mQueues[QueueTraceCount];
		std::atomic<uint32_t> mCalls[QueueTraceCount];
	};

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaQueueGpuParameters)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mSource)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mDestination)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mValue, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCost, 1)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mTraceIndex, 0)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<FArdaQueueGpuTrace>, mTrace)
	ARDA_END_NODE_PARAMETER_STRUCT()

	template <EArdaDependencyNodeKind Kind>
	struct TArdaQueueGpuNode
	    : TArdaNodeDefinition<TArdaQueueGpuNode<Kind>, FArdaQueueGpuParameters, ArdaTestNodeType(Kind)>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {Kind == EArdaDependencyNodeKind::Compute    ? "test.inductor.queue-compute"
			        : Kind == EArdaDependencyNodeKind::Graphics ? "test.inductor.queue-graphics"
			                                                    : "test.inductor.queue-copy",
			    1};
		}

		static eastl::string GetCanonicalKey(const FArdaQueueGpuParameters& P)
		{
			return FArdaDependencyKeyBuilder{}
			    .Resource(P.mSource)
			    .Resource(P.mDestination)
			    .Value(P.mValue)
			    .Value(P.mCost)
			    .Value(P.mTraceIndex)
			    .Value(reinterpret_cast<uintptr_t>(P.mTrace.get()))
			    .Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaQueueGpuParameters& P, const FArdaEmptyDependencyNodeState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mEstimatedCost = P.mCost;
			Desc.mbSideEffect = true;
			if (P.mSource)
			{
				Desc.mAccesses.push_back({P.mSource, EArdaDependencyAccess::Read, EArdaRHIResourceState::CopySource});
			}
			if (P.mDestination)
			{
				Desc.mAccesses.push_back({P.mDestination,
				    EArdaDependencyAccess::Write,
				    Kind == EArdaDependencyNodeKind::Copy ? EArdaRHIResourceState::CopyDest
				                                          : EArdaRHIResourceState::UnorderedAccess});
			}
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaQueueGpuParameters& P,
		    const FArdaEmptyDependencyNodeState&,
		    FArdaEmptyDependencyNodeState&)
		{
			if (!P.mTrace || P.mTraceIndex >= QueueTraceCount)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Queue trace is invalid.");
			}
			P.mTrace->mQueues[P.mTraceIndex].store(uint32_t(Context.GetCommands().GetQueueType()),
			    std::memory_order_relaxed);
			P.mTrace->mCalls[P.mTraceIndex].fetch_add(1, std::memory_order_relaxed);
			if (!P.mDestination)
			{
				return {};
			}
			const auto Destination = Context.GetBuffer(P.mDestination);
			if (!Destination)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Queue test destination is unavailable.");
			}
			if (Kind == EArdaDependencyNodeKind::Copy)
			{
				const auto Source = Context.GetBuffer(P.mSource);
				if (!Source)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Queue test source is unavailable.");
				}
				return Context.GetCommands().CopyBuffer(*Destination,
				    0,
				    *Source,
				    0,
				    QueueTestWordCount * sizeof(uint32_t));
			}
			return Context.GetCommands().ClearBufferUInt(*Destination, P.mValue);
		}
	};

	using FArdaQueueComputeNode = TArdaQueueGpuNode<EArdaDependencyNodeKind::Compute>;
	ARDA_DECLARE_GRAPH_NODE(FArdaQueueComputeNode, QueueCompute);
	ARDA_DEFINE_GRAPH_NODE(FArdaQueueComputeNode, QueueCompute);
	using FArdaQueueGraphicsNode = TArdaQueueGpuNode<EArdaDependencyNodeKind::Graphics>;
	ARDA_DECLARE_GRAPH_NODE(FArdaQueueGraphicsNode, QueueGraphics);
	ARDA_DEFINE_GRAPH_NODE(FArdaQueueGraphicsNode, QueueGraphics);
	using FArdaQueueCopyNode = TArdaQueueGpuNode<EArdaDependencyNodeKind::Copy>;
	ARDA_DECLARE_GRAPH_NODE(FArdaQueueCopyNode, QueueCopy);
	ARDA_DEFINE_GRAPH_NODE(FArdaQueueCopyNode, QueueCopy);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaRecipeCostParameters)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCost, 1)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaRecipeCostNode
	    : TArdaNodeDefinition<FArdaRecipeCostNode, FArdaRecipeCostParameters, EArdaNodeType::Graphics>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.recipe.cost", 1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mEstimatedCost = P.mCost;
			Desc.mbSideEffect = true;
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

	ARDA_DECLARE_GRAPH_NODE(FArdaRecipeCostNode, RecipeCost);
	ARDA_DEFINE_GRAPH_NODE(FArdaRecipeCostNode, RecipeCost);

	// ================================
	// CPU Recipe rule tests
	// ================================

	TEST(ArdaGraphRuleRecipe, PreprocessCostFloorAndReadyPolicyOrdering)
	{
		FArdaDependencyGraph Graph;
		const auto Record = [&](uint32_t Minimum)
		{
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mRules.mPreprocessRules.push_back(MakeArdaGraphRule<examples::FArdaMinimumNodeCostRule>(Minimum));
			Edit.SetOptions(Options);
			RecipeCost(Edit, FArdaRecipeCostParameters{2}, "low");
			RecipeCost(Edit, FArdaRecipeCostParameters{12}, "high");
			return Edit.Commit();
		};
		ASSERT_TRUE(Record(5));
		ASSERT_TRUE(Graph.Compile());
		EXPECT_EQ(Graph.GetNodeDescription(Graph.FindNode("low")).mEstimatedCost, 5u);
		EXPECT_EQ(Graph.GetNodeDescription(Graph.FindNode("high")).mEstimatedCost, 12u);
		EXPECT_FALSE(Graph.Execute().mStatus);
		ASSERT_TRUE(Record(0));
		EXPECT_FALSE(Graph.Compile());
		EXPECT_TRUE(Graph.DiscardPendingEdits());

		eastl::vector<FArdaInductorOrderingNode> Nodes = {{47, "producer", 2.0, {}},
		    {12, "independent", 4.0, {}},
		    {89, "consumer", 10.0, {47}}};
		auto Options = examples::MakeCostFirstOptions();
		(void)Options;
		FArdaDependencyGraph::FArdaImpl State;
		const auto View = FArdaInductorGraphAccess::View(State);
		auto Order = examples::FArdaCostFirstReadyPolicy{}.Order(View, Nodes);
		ASSERT_TRUE(Order) << Order.mStatus.mMessage.c_str();
		EXPECT_EQ(Order.mValue, (eastl::vector<uint32_t>{12, 47, 89}));
	}

	// ================================
	// Shared GPU Fixtures
	// ================================

	class FArdaOnDemandShaderGpuFixture : public FArdaTestBackendFixture
	{
	protected:
		FArdaShaderCompilerConfiguration mPreviousCompiler;

		void ConfigureTestBackend(FArdaBackendConfiguration& Configuration) override
		{
			Configuration.mShaderCompilationMode = EArdaShaderCompilationMode::OnDemand;
			Configuration.mShaderCacheDirectory = ARDA_BACKEND_TEST_SHADER_DIR;
		}

		void SetUp() override
		{
			mPreviousCompiler = GetShaderCompilerConfiguration();
			auto Compiler = mPreviousCompiler;
			Compiler.mbCompileMissingArtifacts = true;
			Compiler.mbCompileOutdatedArtifacts = true;
			ConfigureShaderCompiler(Compiler);
			FArdaTestBackendFixture::SetUp();
		}

		void TearDown() override
		{
			FArdaTestBackendFixture::TearDown();
			ConfigureShaderCompiler(mPreviousCompiler);
		}
	};

	class FArdaResourceUsageAndRecipeGpu : public FArdaOnDemandShaderGpuFixture
	{
	};

	class FArdaInductorMemoryAndQueueGpu : public FArdaTestBackendFixture
	{
	};

	// ================================
	// Resource usage & Recipe GPU tests
	// ================================

	TEST_P(FArdaResourceUsageAndRecipeGpu, ComputeClearImportedAndAssembledGraphicsUsageDeduction)
	{
		// Compute shader metadata deduces Structured SRV and Raw UAV and executes.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc InputDesc;
			InputDesc.mByteSize = 4 * sizeof(uint32_t);
			InputDesc.mStructureStride = sizeof(uint32_t);
			const auto Input = AllocateBuffer(Edit, InputDesc);
			FArdaRHIBufferDesc OutputDesc;
			OutputDesc.mByteSize = InputDesc.mByteSize;
			const auto Output = AllocateBuffer(Edit, OutputDesc);
			const uint32_t Values[] = {1, 19, 37, 91};
			eastl::vector<uint8_t> Bytes(sizeof(Values));
			std::memcpy(Bytes.data(), Values, sizeof(Values));
			ASSERT_TRUE(Upload(Edit, Input, eastl::move(Bytes)));
			ASSERT_TRUE(ComputeResourceUsage(Edit, Input, Output)) << Edit.GetStatus().mMessage.c_str();
			const auto Read = Readback(Edit, Output);
			ASSERT_TRUE(Read && Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.FindResource(Input)->mBuffer.mUsage,
			    EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::ShaderResource);
			EXPECT_EQ(Graph.FindResource(Output)->mBuffer.mUsage,
			    EArdaRHIBufferUsage::Raw | EArdaRHIBufferUsage::UnorderedAccess);
			ASSERT_TRUE(Graph.Execute().mStatus);
			ASSERT_EQ(Read->size(), sizeof(Values));
			for (uint32_t Index = 0; Index < 4; ++Index)
			{
				uint32_t Actual = 0;
				std::memcpy(&Actual, Read->data() + Index * sizeof(Actual), sizeof(Actual));
				EXPECT_EQ(Actual, Values[Index] * 3 + 7);
			}
		}

		// Automatic clear buffer and color texture round-trip.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc BufferDesc;
			BufferDesc.mByteSize = 64;
			const auto Buffer = AllocateBuffer(Edit, BufferDesc);
			ASSERT_TRUE(Clear(Edit, Buffer, 0x12345678));
			const auto BufferBytes = Readback(Edit, Buffer);
			FArdaRHITextureDesc TextureDesc;
			TextureDesc.mWidth = 5;
			TextureDesc.mHeight = 3;
			TextureDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			const auto Texture = AllocateTexture(Edit, TextureDesc);
			ASSERT_TRUE(Clear(Edit, Texture, {1.f, 0.f, 1.f, 1.f}));
			const auto TextureBytes = Readback(Edit, Texture);
			ASSERT_TRUE(BufferBytes && TextureBytes && Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.FindResource(Buffer)->mBuffer.mUsage, EArdaRHIBufferUsage::UnorderedAccess);
			EXPECT_EQ(Graph.FindResource(Texture)->mTexture.mUsage, EArdaRHITextureUsage::RenderTarget);
			ASSERT_TRUE(Graph.Execute().mStatus);
			ASSERT_EQ(BufferBytes->size(), 64u);
			for (size_t Offset = 0; Offset < BufferBytes->size(); Offset += sizeof(uint32_t))
			{
				uint32_t Value = 0;
				std::memcpy(&Value, BufferBytes->data() + Offset, sizeof(Value));
				EXPECT_EQ(Value, 0x12345678u);
			}
			ASSERT_EQ(TextureBytes->size(), 5u * 3u * 4u);
			for (size_t Offset = 0; Offset < TextureBytes->size(); Offset += 4)
			{
				EXPECT_EQ((*TextureBytes)[Offset], 255u);
				EXPECT_EQ((*TextureBytes)[Offset + 1], 0u);
				EXPECT_EQ((*TextureBytes)[Offset + 2], 255u);
				EXPECT_EQ((*TextureBytes)[Offset + 3], 255u);
			}
		}

		// Imported buffer retains its native capabilities (compile rejects missing UAV usage).
		{
			FArdaRHIBufferDesc InputDesc;
			InputDesc.mByteSize = 16;
			InputDesc.mStructureStride = 4;
			InputDesc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::ShaderResource;
			const auto NativeInput = mDevice->CreateBuffer(InputDesc);
			FArdaRHIBufferDesc OutputDesc;
			OutputDesc.mByteSize = 16;
			OutputDesc.mUsage = EArdaRHIBufferUsage::Raw | EArdaRHIBufferUsage::ShaderResource;
			const auto NativeOutput = mDevice->CreateBuffer(OutputDesc);
			ASSERT_TRUE(NativeInput && NativeOutput);
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const auto Input = BindBuffer(Edit, NativeInput.mValue, "Input");
			const auto Output = BindBuffer(Edit, NativeOutput.mValue, "Output");
			ASSERT_TRUE(ComputeResourceUsage(Edit, Input, Output));
			Edit.Keep(Output);
			ASSERT_TRUE(Edit.Commit());
			EXPECT_FALSE(Graph.Compile());
			EXPECT_EQ(NativeOutput.mValue->GetDesc().mUsage, OutputDesc.mUsage);
		}

		// Assembled graphics stages deduce vertex SRV, color RT, and depth-stencil usage.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const float Positions[3][4] = {{-1.f, -1.f, 0.5f, 1.f}, {3.f, -1.f, 0.5f, 1.f}, {-1.f, 3.f, 0.5f, 1.f}};
			FArdaRHIBufferDesc PositionDesc;
			PositionDesc.mByteSize = sizeof(Positions);
			PositionDesc.mStructureStride = sizeof(Positions[0]);
			const auto PositionBuffer = AllocateBuffer(Edit, PositionDesc);
			eastl::vector<uint8_t> Bytes(sizeof(Positions));
			std::memcpy(Bytes.data(), Positions, sizeof(Positions));
			ASSERT_TRUE(Upload(Edit, PositionBuffer, eastl::move(Bytes)));
			FArdaRHITextureDesc TargetDesc;
			TargetDesc.mWidth = TargetDesc.mHeight = 4;
			TargetDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			const auto Color = AllocateTexture(Edit, TargetDesc);
			TargetDesc.mFormat = EArdaRHIFormat::D32;
			const auto Depth = AllocateTexture(Edit, TargetDesc);
			ASSERT_TRUE(Color && Depth);
			const auto Vertices = ResourceUsageVertices(Edit, PositionBuffer);
			ASSERT_TRUE(Vertices) << Edit.GetStatus().mMessage.c_str();
			FArdaRasterConfig Config;
			Config.mViewport = {0.f, 4.f, 0.f, 4.f, 0.f, 1.f};
			Config.mRasterState.mCullMode = EArdaRHICullMode::None;
			Config.mDepthStencilState.mbDepthTest = Config.mDepthStencilState.mbDepthWrite = true;
			const auto Fragments = Rasterize(Edit, Vertices, Config);
			ASSERT_TRUE(Fragments && ResourceUsagePixels(Edit, Fragments, Color, Depth));
			const auto Read = Readback(Edit, Color);
			ASSERT_TRUE(Read && Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.FindResource(PositionBuffer)->mBuffer.mUsage,
			    EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::ShaderResource);
			EXPECT_EQ(Graph.FindResource(Color)->mTexture.mUsage, EArdaRHITextureUsage::RenderTarget);
			EXPECT_EQ(Graph.FindResource(Depth)->mTexture.mUsage, EArdaRHITextureUsage::DepthStencil);
			ASSERT_TRUE(Graph.Execute().mStatus);
			ASSERT_EQ(Read->size(), 4u * 4u * 4u);
			for (size_t Offset = 0; Offset < Read->size(); Offset += 4)
			{
				EXPECT_EQ((*Read)[Offset], 0u);
				EXPECT_EQ((*Read)[Offset + 1], 255u);
				EXPECT_EQ((*Read)[Offset + 2], 0u);
				EXPECT_EQ((*Read)[Offset + 3], 255u);
			}
		}
	}

	TEST_P(FArdaResourceUsageAndRecipeGpu, ComputeAndRasterRecipes)
	{
		const auto Compute = RunComputeRecipe(mDevice);
		ASSERT_TRUE(Compute) << Compute.mMessage.c_str();
		const auto Raster = RunRasterRecipe(mDevice);
		ASSERT_TRUE(Raster) << Raster.mMessage.c_str();
	}

	TEST_P(FArdaResourceUsageAndRecipeGpu, MeshRecipe)
	{
		if (!mDevice->GetFeatures()->Supports("shader.mesh"))
		{
			GTEST_SKIP() << "Mesh shaders unavailable";
		}
		const auto S = RunMeshRecipe(mDevice);
		ASSERT_TRUE(S) << S.mMessage.c_str();
	}

	TEST_P(FArdaResourceUsageAndRecipeGpu, WorkGraphRecipe)
	{
		if (!mDevice->GetFeatures()->Supports("work-graph.dispatch"))
		{
			GTEST_SKIP() << "Work graphs are unavailable";
		}
		const auto S = RunWorkRecipe(mDevice);
		ASSERT_TRUE(S) << S.mMessage.c_str();
	}

	// ================================
	// Inductor Memory & Queue GPU tests
	// ================================

	TEST_P(FArdaInductorMemoryAndQueueGpu, DeviceAllocatorReusesStorageAcrossGraphLifetimesAndRecompiles)
	{
		FArdaGpuAllocatorStats Warm;
		for (uint32_t GraphIndex = 0; GraphIndex < 4; ++GraphIndex)
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mFramesInFlight = 2;
			ASSERT_TRUE(Edit.SetOptions(Options));
			ASSERT_TRUE(GraphicsWorkspace(Edit, FArdaWorkspaceTestParameters{1}, "workspace"));
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			for (uint32_t Revision = 0; Revision < 3; ++Revision)
			{
				for (uint32_t Frame = 0; Frame < Options.mFramesInFlight; ++Frame)
				{
					ASSERT_TRUE(Graph.Execute().mStatus);
				}
				mDevice->RunGarbageCollection();
				const auto Stats = mDevice->GetGpuAllocatorStats();
				if (GraphIndex == 0 && Revision == 0)
				{
					Warm = Stats;
					EXPECT_GT(Warm.mHeapCreations, 0u);
					EXPECT_GT(Warm.mBufferCreations, 0u);
				}
				else
				{
					EXPECT_EQ(Stats.mHeapCreations, Warm.mHeapCreations);
					EXPECT_EQ(Stats.mBufferCreations, Warm.mBufferCreations);
					EXPECT_GT(Stats.mHeapCacheHits, Warm.mHeapCacheHits);
					EXPECT_GT(Stats.mBufferCacheHits, Warm.mBufferCacheHits);
				}
				if (Revision + 1 < 3)
				{
					ASSERT_TRUE(Graph.Compile(true));
				}
			}
		}
		mDevice->TrimGpuAllocator();
		EXPECT_EQ(mDevice->GetGpuAllocatorStats().mHeapBytes, 0u);
	}

	TEST_P(FArdaInductorMemoryAndQueueGpu, DeferredMaterializationAliasingCapacitiesAndRawImports)
	{
		// Logical resources materialize only on first submission.
		{
			FArdaDependencyGraph Graph(mDevice);
			const auto Before = mDevice->GetResourceLifetimeStats();
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 256;
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			const auto Buffer = AllocateBuffer(Edit, Desc, "deferred");
			ASSERT_TRUE(Buffer && ClearBuffer(Edit, {Buffer, 0}, "clear"));
			Edit.Keep(Buffer.GetHandle());
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			const auto AfterCompile = mDevice->GetResourceLifetimeStats();
			for (const auto Kind :
			    {EArdaRHIResourceType::Buffer, EArdaRHIResourceType::Texture, EArdaRHIResourceType::Heap})
			{
				EXPECT_EQ(AfterCompile.mLiveResources[static_cast<size_t>(Kind)],
				    Before.mLiveResources[static_cast<size_t>(Kind)]);
			}
			const auto Submitted = Graph.Submit();
			ASSERT_TRUE(Submitted) << Submitted.mStatus.mMessage.c_str();
			const auto AfterSubmit = mDevice->GetResourceLifetimeStats();
			EXPECT_GT(AfterSubmit.mLiveResources[static_cast<size_t>(EArdaRHIResourceType::Buffer)],
			    Before.mLiveResources[static_cast<size_t>(EArdaRHIResourceType::Buffer)]);
			ASSERT_TRUE(Graph.Wait(Submitted.mValue).mStatus);
			ASSERT_TRUE(Graph.Execute().mStatus);
			EXPECT_EQ(
			    mDevice->GetResourceLifetimeStats().mLiveResources[static_cast<size_t>(EArdaRHIResourceType::Buffer)],
			    AfterSubmit.mLiveResources[static_cast<size_t>(EArdaRHIResourceType::Buffer)]);
		}

		// Different buffer sizes alias across independent frame pools.
		{
			eastl::vector<FArdaMemoryRequest> Requests(3);
			for (uint32_t Index = 0; Index < Requests.size(); ++Index)
			{
				auto& Request = Requests[Index];
				Request.mIdentifier = Index;
				Request.mBufferDesc.mByteSize = Index == 1 ? 131072 : 256;
				Request.mBufferDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
				Request.mFirstUse = Request.mLastUse = Index;
				Request.mFirstUseNodes = Request.mLastUseNodes = {Index};
			}
			Requests[2].mbPersistent = true;
			ASSERT_TRUE(DescribeArdaMemory(*mDevice, Requests));
			ASSERT_TRUE(Requests[0].mbUseHeapPlacement && Requests[1].mbUseHeapPlacement);
			EXPECT_FALSE(Requests[2].mbUseHeapPlacement);
			FArdaMemoryOptions Options;
			Options.mFrameCount = 2;
			const auto Planned = PlanArdaMemory(Requests, Options);
			ASSERT_TRUE(Planned);
			const auto& Plan = Planned.mValue;
			ASSERT_EQ(Plan.mHeaps.size(), 1u);
			EXPECT_EQ(Plan.mResourceOffsets[0], Plan.mResourceOffsets[1]);
			const auto First = MaterializeArdaMemory(*mDevice, Plan);
			ASSERT_TRUE(First);
			const auto Second = MaterializeArdaMemory(*mDevice, Plan, &First.mValue);
			ASSERT_TRUE(Second);
			EXPECT_NE(First.mValue.mBuffers[0]->GetPhysicalIdentity(), First.mValue.mBuffers[1]->GetPhysicalIdentity());
			EXPECT_NE(First.mValue.mHeaps[0].Get(), Second.mValue.mHeaps[0].Get());
			EXPECT_EQ(First.mValue.mBuffers[2].Get(), Second.mValue.mBuffers[2].Get());
			EXPECT_EQ(First.mValue.mAllocatedBytes + Second.mValue.mAllocatedBytes, Plan.mOwnedBytes);
			const auto HeapInfo = First.mValue.mHeaps[0]->GetMemoryAllocationInfo();
			ASSERT_TRUE(HeapInfo.mbKnown);
			EXPECT_EQ(HeapInfo.mByteSize, Plan.mHeaps[0].mDesc.mCapacity);
			EXPECT_TRUE(First.mValue.mBuffers[0]->GetMemoryAllocationInfo() == HeapInfo);
			EXPECT_TRUE(First.mValue.mBuffers[1]->GetMemoryAllocationInfo() == HeapInfo);

			eastl::vector<FArdaMemoryRequest> Imported(2);
			for (uint32_t Index = 0; Index < Imported.size(); ++Index)
			{
				Imported[Index].mIdentifier = Index;
				Imported[Index].mExternalBuffer = First.mValue.mBuffers[Index];
			}
			ASSERT_TRUE(DescribeArdaMemory(*mDevice, Imported));
			FArdaMemoryOptions ImportOptions;
			ImportOptions.mBudgetBytes = HeapInfo.mByteSize;
			const auto ImportedPlan = PlanArdaMemory(Imported, ImportOptions);
			ASSERT_TRUE(ImportedPlan);
			EXPECT_EQ(ImportedPlan.mValue.mExternalBytes, HeapInfo.mByteSize);
			const auto ImportedPool = MaterializeArdaMemory(*mDevice, ImportedPlan.mValue);
			ASSERT_TRUE(ImportedPool);
			EXPECT_EQ(ImportedPool.mValue.mAllocatedBytes, 0u);
			EXPECT_EQ(ImportedPool.mValue.mExternalBytes, HeapInfo.mByteSize);
			--ImportOptions.mBudgetBytes;
			EXPECT_FALSE(PlanArdaMemory(Imported, ImportOptions));

			for (uint32_t Frame = 0; Frame < 4; ++Frame)
			{
				const auto& Pool = Frame % 2 ? Second.mValue : First.mValue;
				auto Commands = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
				ASSERT_TRUE(Commands && Commands.mValue->Open());
				eastl::vector<uint8_t> Readbacks[2];
				for (uint32_t Index = 0; Index < 2; ++Index)
				{
					auto& Buffer = *Pool.mBuffers[Index];
					ASSERT_TRUE(Commands.mValue->AliasingBarrier(nullptr, &Buffer));
					ASSERT_TRUE(Commands.mValue->ClearBufferUInt(Buffer, 0xABCD0000u + Frame * 16 + Index));
					ASSERT_TRUE(Commands.mValue->CopyBufferDeviceToHost(Buffer,
					    Readbacks[Index],
					    0,
					    Buffer.GetDesc().mByteSize));
				}
				ASSERT_TRUE(
				    Commands.mValue->Close() && mDevice->ExecuteCommandList(Commands.mValue) && mDevice->WaitForIdle());
				for (uint32_t Index = 0; Index < 2; ++Index)
				{
					ASSERT_EQ(Readbacks[Index].size(), Pool.mBuffers[Index]->GetDesc().mByteSize);
					for (size_t Byte = 0; Byte < Readbacks[Index].size(); Byte += sizeof(uint32_t))
					{
						uint32_t Actual = 0;
						std::memcpy(&Actual, Readbacks[Index].data() + Byte, sizeof(Actual));
						ASSERT_EQ(Actual, 0xABCD0000u + Frame * 16 + Index);
					}
				}
			}
		}

		// Buffer and texture heap capacities match native alignment and allocation metadata.
		{
			eastl::vector<FArdaMemoryRequest> Requests(2);
			Requests[0].mBufferDesc.mByteSize = 256;
			Requests[0].mBufferDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			Requests[1].mIdentifier = 1;
			Requests[1].mKind = EArdaMemoryKind::Texture;
			Requests[1].mTextureDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			Requests[1].mTextureDesc.mUsage = EArdaRHITextureUsage::ShaderResource;
			ASSERT_TRUE(DescribeArdaMemory(*mDevice, Requests));
			const auto Planned = PlanArdaMemory(Requests);
			ASSERT_TRUE(Planned);
			const auto& Plan = Planned.mValue;
			ASSERT_EQ(Plan.mHeaps.size(), 2u);
			const auto Pool = MaterializeArdaMemory(*mDevice, Plan);
			ASSERT_TRUE(Pool);
			for (uint32_t Index = 0; Index < Requests.size(); ++Index)
			{
				const uint32_t HeapIndex = Plan.mResourceHeapIndices[Index];
				ASSERT_LT(HeapIndex, Plan.mHeaps.size());
				const auto& Heap = Plan.mHeaps[HeapIndex];
				const uint64_t Alignment = eastl::max(Requests[Index].mRequirements.mAlignment,
				    mDevice->GetFeatures()->GetValueOr("memory.heap-capacity-alignment", 1));
				EXPECT_EQ(Heap.mDesc.mCapacity % Alignment, 0u);
				EXPECT_GE(Heap.mDesc.mCapacity, Requests[Index].mRequirements.mSize);
				EXPECT_LT(Heap.mDesc.mCapacity - Requests[Index].mRequirements.mSize, Alignment);
				const auto HeapInfo = Pool.mValue.mHeaps[HeapIndex]->GetMemoryAllocationInfo();
				EXPECT_TRUE(HeapInfo.mbKnown);
				EXPECT_EQ(HeapInfo.mByteSize, Heap.mDesc.mCapacity);
				const auto ResourceInfo = Index == 0 ? Pool.mValue.mBuffers[Index]->GetMemoryAllocationInfo()
				                                     : Pool.mValue.mTextures[Index]->GetMemoryAllocationInfo();
				EXPECT_TRUE(ResourceInfo == HeapInfo);
			}
		}

		// Raw buffer and texture imports require allocation hints for hard caps and retain borrowed lifetime.
		for (const bool bTexture : {false, true})
		{
			SCOPED_TRACE(bTexture ? "texture" : "buffer");
			FArdaRHIBufferRef Buffer;
			FArdaRHITextureRef Texture;
			if (bTexture)
			{
				FArdaRHITextureDesc Desc;
				Desc.mWidth = Desc.mHeight = 32;
				Desc.mFormat = EArdaRHIFormat::RGBA8UNorm;
				Desc.mInitialState = EArdaRHIResourceState::Common;
				Desc.mUsage = EArdaRHITextureUsage::ShaderResource;
				auto Created = mDevice->CreateTexture(Desc);
				ASSERT_TRUE(Created);
				Texture = eastl::move(Created.mValue);
			}
			else
			{
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = 4096;
				Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
				auto Created = mDevice->CreateBuffer(Desc);
				ASSERT_TRUE(Created);
				Buffer = eastl::move(Created.mValue);
			}
			TArdaRHIRef<IArdaRHIResource> Original(bTexture ? static_cast<IArdaRHIResource*>(Texture.Get())
			                                                : static_cast<IArdaRHIResource*>(Buffer.Get()));
			const auto Allocation = Original->GetMemoryAllocationInfo();
			ASSERT_TRUE(Allocation.mbKnown && Allocation.mIdentity != nullptr);
			const auto NativeReq = bTexture ? mDevice->GetTextureMemoryRequirements(Texture)
			                                : mDevice->GetBufferMemoryRequirements(Buffer);
			ASSERT_TRUE(NativeReq);
			EXPECT_EQ(Allocation.mByteSize, NativeReq.mValue.mSize);
			const void* NativeIdentity = bTexture ? Texture->GetPhysicalIdentity() : Buffer->GetPhysicalIdentity();
			auto Lifetime = eastl::make_shared<TArdaRHIRef<IArdaRHIResource>>(Original);
			eastl::weak_ptr<TArdaRHIRef<IArdaRHIResource>> WeakLifetime = Lifetime;
			auto Import = [&](FArdaRHIMemoryAllocationInfo Info,
			                  EArdaRHINativeOwnership Ownership,
			                  FArdaMemoryRequest& Out) -> FArdaRHIStatus
			{
				if (bTexture)
				{
					FArdaRHINativeTextureImportDesc Desc;
					Desc.mNativeObject = reinterpret_cast<uintptr_t>(NativeIdentity);
					Desc.mNativeType = std::strcmp(GetParam(), "native-d3d12") == 0
					    ? EArdaRHINativeResourceType::D3D12Resource
					    : EArdaRHINativeResourceType::VulkanImage;
					Desc.mTexture = Texture->GetDesc();
					Desc.mInitialState = EArdaRHIResourceState::Common;
					Desc.mOwnership = Ownership;
					Desc.mLifetimeToken = Lifetime;
					Desc.mMemoryAllocationInfo = Info;
					auto Imported = mDevice->ImportNativeTexture(Desc);
					if (!Imported)
					{
						return Imported.mStatus;
					}
					Out.mKind = EArdaMemoryKind::Texture;
					Out.mExternalTexture = eastl::move(Imported.mValue);
				}
				else
				{
					FArdaRHINativeBufferImportDesc Desc;
					Desc.mNativeObject = reinterpret_cast<uintptr_t>(NativeIdentity);
					Desc.mNativeType = std::strcmp(GetParam(), "native-d3d12") == 0
					    ? EArdaRHINativeResourceType::D3D12Resource
					    : EArdaRHINativeResourceType::VulkanBuffer;
					Desc.mBuffer = Buffer->GetDesc();
					Desc.mInitialState = EArdaRHIResourceState::Common;
					Desc.mOwnership = Ownership;
					Desc.mLifetimeToken = Lifetime;
					Desc.mMemoryAllocationInfo = Info;
					auto Imported = mDevice->ImportNativeBuffer(Desc);
					if (!Imported)
					{
						return Imported.mStatus;
					}
					Out.mExternalBuffer = eastl::move(Imported.mValue);
				}
				return {};
			};
			FArdaMemoryRequest Unknown, Known, Rejected;
			ASSERT_TRUE(Import({}, EArdaRHINativeOwnership::Borrowed, Unknown));
			EXPECT_FALSE((bTexture ? Unknown.mExternalTexture->GetMemoryAllocationInfo()
			                       : Unknown.mExternalBuffer->GetMemoryAllocationInfo())
			        .mbKnown);
			eastl::vector<FArdaMemoryRequest> UnknownRequests{Unknown};
			ASSERT_TRUE(DescribeArdaMemory(*mDevice, UnknownRequests));
			EXPECT_TRUE(PlanArdaMemory(UnknownRequests));
			FArdaMemoryOptions Options;
			Options.mBudgetBytes = Allocation.mByteSize;
			EXPECT_EQ(PlanArdaMemory(UnknownRequests, Options).mStatus.mCode, EArdaRHIResult::Unsupported);
			ASSERT_TRUE(Import(Allocation, EArdaRHINativeOwnership::Borrowed, Known));
			EXPECT_TRUE((bTexture ? Known.mExternalTexture->GetMemoryAllocationInfo()
			                      : Known.mExternalBuffer->GetMemoryAllocationInfo()) == Allocation);
			auto InvalidInfo = Allocation;
			InvalidInfo.mByteSize = 1;
			EXPECT_EQ(Import(InvalidInfo, EArdaRHINativeOwnership::Borrowed, Rejected).mCode,
			    EArdaRHIResult::InvalidArgument);
			InvalidInfo = Allocation;
			InvalidInfo.mIdentity = nullptr;
			EXPECT_EQ(Import(InvalidInfo, EArdaRHINativeOwnership::Borrowed, Rejected).mCode,
			    EArdaRHIResult::InvalidArgument);
			EXPECT_EQ(Import(Allocation, EArdaRHINativeOwnership::Transferred, Rejected).mCode,
			    EArdaRHIResult::Unsupported);
			Lifetime.reset();
			Original.Reset();
			Texture.Reset();
			Buffer.Reset();
			EXPECT_FALSE(WeakLifetime.expired());
			eastl::vector<FArdaMemoryRequest> KnownRequests{Known};
			ASSERT_TRUE(DescribeArdaMemory(*mDevice, KnownRequests));
			const auto KnownPlan = PlanArdaMemory(KnownRequests, Options);
			ASSERT_TRUE(KnownPlan);
			EXPECT_EQ(KnownPlan.mValue.mExternalBytes, Allocation.mByteSize);
			EXPECT_TRUE(MaterializeArdaMemory(*mDevice, KnownPlan.mValue));
		}
	}

	TEST_P(FArdaInductorMemoryAndQueueGpu, EfficiencyWithLooseBudgetKeepsIndependentWorkspaceUsersParallel)
	{
		if (!mDevice->IsQueueSupported(EArdaRHIQueueType::Compute) ||
		    !mDevice->GetFeatures()->Supports("queue.gpu-waits"))
		{
			GTEST_SKIP() << "Independent compute queues are unavailable";
		}
		FArdaDependencyGraph Graph(mDevice);
		FArdaGraphEdit Edit(Graph);
		FArdaInductorOptions Options;
		Options.mObjective = EArdaInductorObjective::Efficiency;
		Options.mMaxVramBytes = 1024 * 1024;
		Options.mFramesInFlight = 2;
		Options.mMinimumAsyncChain = 1;
		Options.mMinimumAsyncSlack = 1;
		ASSERT_TRUE(Edit.SetOptions(Options));
		FArdaRHIBufferDesc RetainedDesc;
		RetainedDesc.mByteSize = 4096;
		RetainedDesc.mUsage = EArdaRHIBufferUsage::None;
		const auto Retained = mDevice->CreateBuffer(RetainedDesc);
		ASSERT_TRUE(Retained && BindBuffer(Edit, Retained.mValue, "retained-with-no-users"));
		const auto Graphics = GraphicsWorkspace(Edit, FArdaWorkspaceTestParameters{10}, "independent-graphics");
		const auto Compute = ComputeWorkspace(Edit, FArdaWorkspaceTestParameters{10}, "independent-compute");
		ASSERT_TRUE(Graphics && Compute && Edit.Commit() && Graph.Compile());
		const auto& Result = Graph.GetCompileResult();
		EXPECT_TRUE(Result.mMemoryDependencies.empty());
		EXPECT_DOUBLE_EQ(Result.mEstimatedExecutionCost, 10.0);
		const auto Pos = eastl::find(Result.mExecutionOrder.begin(), Result.mExecutionOrder.end(), Compute.GetHandle());
		ASSERT_NE(Pos, Result.mExecutionOrder.end());
		EXPECT_EQ(Result.mQueues[size_t(Pos - Result.mExecutionOrder.begin())], EArdaRHIQueueType::Compute);
		EXPECT_EQ(Result.mWorkspaceResourceIds.size(), 2u);
		const auto First = Graph.Submit(), Second = Graph.Submit();
		ASSERT_TRUE(First && Second);
		const auto FirstDone = Graph.Wait(First.mValue), SecondDone = Graph.Wait(Second.mValue);
		ASSERT_TRUE(FirstDone.mStatus && SecondDone.mStatus);
		EXPECT_EQ(SecondDone.mQueueWaitCount, FirstDone.mQueueWaitCount);
	}

	TEST_P(FArdaInductorMemoryAndQueueGpu, SeparatelyRecordedASBarrierPreservesSubmittedBuildLifecycle)
	{
		const auto Features = mDevice->GetFeatures();
		if (!Features->Supports("ray-tracing.bottom-level-acceleration-structure") ||
		    !Features->Supports("ray-tracing.acceleration-structure-compaction"))
		{
			GTEST_SKIP() << "BLAS compaction is unavailable";
		}
		const float Vertices[9] = {-1.f, -1.f, 0.f, 0.f, 1.f, 0.f, 1.f, -1.f, 0.f};
		FArdaRHIBufferDesc VertexDesc;
		VertexDesc.mByteSize = sizeof(Vertices);
		VertexDesc.mUsage = EArdaRHIBufferUsage::Vertex | EArdaRHIBufferUsage::AccelStructBuildInput;
		VertexDesc.mCpuAccess = EArdaRHICpuAccess::Write;
		VertexDesc.mInitialState = EArdaRHIResourceState::AccelStructBuildInput;
		auto Input = mDevice->CreateBuffer(VertexDesc);
		ASSERT_TRUE(Input);
		FArdaRHIRayTracingGeometryDesc Geometry;
		Geometry.mVertexOrAABBBuffer = Input.mValue;
		Geometry.mVertexFormat = EArdaRHIFormat::RGB32Float;
		Geometry.mVertexOrAABBCount = 3;
		Geometry.mStride = sizeof(float) * 3;
		FArdaRHIAccelStructDesc Desc;
		Desc.mBottomLevelGeometries = {Geometry};
		Desc.mBuildFlags =
		    EArdaRHIAccelStructBuildFlags::AllowCompaction | EArdaRHIAccelStructBuildFlags::PreferFastTrace;
		auto AS = mDevice->CreateAccelStruct(Desc);
		ASSERT_TRUE(AS) << AS.mStatus.mMessage.c_str();
		const auto ASAlloc = AS.mValue->GetMemoryAllocationInfo();
		const auto InputAlloc = Input.mValue->GetMemoryAllocationInfo();
		ASSERT_TRUE(ASAlloc.mbKnown && InputAlloc.mbKnown);
		FArdaMemoryRequest Request;
		Request.mKind = EArdaMemoryKind::AccelerationStructure;
		Request.mExternalAccelerationStructure = AS.mValue;
		eastl::vector<FArdaMemoryRequest> Requests{Request};
		ASSERT_TRUE(DescribeArdaMemory(*mDevice, Requests));
		FArdaMemoryOptions Options;
		Options.mBudgetBytes = ASAlloc.mByteSize + InputAlloc.mByteSize;
		auto Plan = PlanArdaMemory(Requests, Options);
		ASSERT_TRUE(Plan);
		EXPECT_EQ(Plan.mValue.mExternalBytes, Options.mBudgetBytes);
		--Options.mBudgetBytes;
		EXPECT_FALSE(PlanArdaMemory(Requests, Options));

		auto Build = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
		auto Epilogue = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
		ASSERT_TRUE(Build && Epilogue);
		ASSERT_TRUE(Epilogue.mValue->Open() &&
		    Epilogue.mValue->SetAccelStructState(*AS.mValue, EArdaRHIResourceState::AccelStructRead) &&
		    Epilogue.mValue->Close());
		ASSERT_TRUE(Build.mValue->Open() && Build.mValue->WriteBuffer(*Input.mValue, Vertices, sizeof(Vertices)) &&
		    Build.mValue->BuildBottomLevelAccelStruct(*AS.mValue, {Geometry}, Desc.mBuildFlags) &&
		    Build.mValue->Close());
		ASSERT_TRUE(mDevice->ExecuteCommandList(Build.mValue) && mDevice->ExecuteCommandList(Epilogue.mValue) &&
		    mDevice->WaitForIdle());
		EXPECT_EQ(AS.mValue->GetBuildState(), EArdaRHIAccelStructBuildState::Built);
		auto Size = mDevice->GetAccelStructCompactedSize(AS.mValue);
		ASSERT_TRUE(Size) << Size.mStatus.mMessage.c_str();
		EXPECT_GT(Size.mValue, 0u);
	}

	TEST_P(FArdaInductorMemoryAndQueueGpu, AutomaticComputeAndCopyQueuesPreserveResultsAcrossFrames)
	{
		const auto Trace = eastl::make_shared<FArdaQueueGpuTrace>();
		FArdaDependencyGraph Graph(mDevice);
		FArdaGraphEdit Edit(Graph);
		FArdaInductorOptions Options;
		Options.mObjective = EArdaInductorObjective::Efficiency;
		Options.mbEnableAsyncCompute = true;
		Options.mbEnableCopyQueue = true;
		Options.mMinimumAsyncChain = 4;
		Options.mMinimumAsyncSlack = 4;
		ASSERT_TRUE(Edit.SetOptions(Options));
		FArdaRHIBufferDesc Desc;
		Desc.mByteSize = QueueTestWordCount * sizeof(uint32_t);
		Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		eastl::vector<FArdaDependencyResourceHandle> Buffers;
		for (uint32_t Index = 0; Index < 6; ++Index)
		{
			eastl::string Name = "queue-storage-";
			Name.push_back(char('0' + Index));
			const auto Buffer = AllocateBuffer(Edit, Desc, Name);
			ASSERT_TRUE(Buffer);
			Buffers.push_back(Buffer.GetHandle());
		}
		eastl::vector<FArdaGraphOperation> Nodes;
		for (uint32_t Index = 0; Index < 4; ++Index)
		{
			eastl::string Name = "compute-clear-";
			Name.push_back(char('0' + Index));
			const auto Node = QueueCompute(Edit, {{}, Buffers[Index], 0xC0100000u + Index, 1, Index, Trace}, Name);
			ASSERT_TRUE(Node);
			if (!Nodes.empty())
			{
				ASSERT_TRUE(Edit.Order(Nodes.back(), Node));
			}
			Nodes.push_back(Node);
		}
		const auto Graphics = QueueGraphics(Edit, {{}, Buffers[4], 0x6A4F1234u, 100, 4, Trace}, "independent-graphics");
		const auto Join = QueueGraphics(Edit, {{}, {}, 0, 1, 5, Trace}, "late-graphics-join");
		const auto Copy = QueueCopy(Edit, {Buffers[3], Buffers[5], 0, 1, 6, Trace}, "copy-after-join");
		ASSERT_TRUE(Graphics && Join && Copy);
		ASSERT_TRUE(Edit.Order(Nodes[3], Join) && Edit.Order(Graphics, Join) && Edit.Order(Join, Copy));
		Nodes.push_back(Graphics);
		Nodes.push_back(Join);
		Nodes.push_back(Copy);

		eastl::vector<eastl::shared_ptr<eastl::vector<uint8_t>>> Readbacks;
		eastl::vector<FArdaGraphNodeHandle> ReadbackNodes;
		for (uint32_t Index = 0; Index < Buffers.size(); ++Index)
		{
			eastl::string Name = "read-after-join-";
			Name.push_back(char('0' + Index));
			Readbacks.push_back(eastl::make_shared<eastl::vector<uint8_t>>());
			const auto Read = ReadbackBuffer(Edit,
			    FArdaMemoryReadbackBufferParameters{Edit.UseBuffer(Buffers[Index]), Readbacks.back()},
			    Name);
			ASSERT_TRUE(Read && Edit.Order(Join, Read));
			ReadbackNodes.push_back(Read.GetHandle());
		}
		ASSERT_TRUE(Edit.Commit() && Graph.Compile());
		const auto Revision = Graph.GetCompileResult().mRevision;
		const auto CompiledQueue = [&](FArdaGraphNodeHandle Node)
		{
			const auto& Result = Graph.GetCompileResult();
			const auto Pos = eastl::find(Result.mExecutionOrder.begin(), Result.mExecutionOrder.end(), Node);
			EXPECT_NE(Pos, Result.mExecutionOrder.end());
			return Pos == Result.mExecutionOrder.end() ? EArdaRHIQueueType::Graphics
			                                           : Result.mQueues[size_t(Pos - Result.mExecutionOrder.begin())];
		};
		const bool GpuWaits = mDevice->GetFeatures()->Supports("queue.gpu-waits");
		const auto ComputeQ = mDevice->IsQueueSupported(EArdaRHIQueueType::Compute) && GpuWaits
		    ? EArdaRHIQueueType::Compute
		    : EArdaRHIQueueType::Graphics;
		const auto CopyQ = mDevice->IsQueueSupported(EArdaRHIQueueType::Copy) && GpuWaits ? EArdaRHIQueueType::Copy
		                                                                                  : EArdaRHIQueueType::Graphics;
		for (uint32_t Index = 0; Index < Nodes.size(); ++Index)
		{
			EXPECT_EQ(CompiledQueue(Nodes[Index].GetHandle()),
			    Index < 4 ? ComputeQ : (Index == 6 ? CopyQ : EArdaRHIQueueType::Graphics));
			EXPECT_EQ(Trace->mCalls[Index].load(std::memory_order_relaxed), 0u);
		}
		for (const auto Read : ReadbackNodes)
		{
			EXPECT_EQ(CompiledQueue(Read), CopyQ);
		}
		for (uint32_t Frame = 0; Frame < 2; ++Frame)
		{
			for (const auto& Bytes : Readbacks)
			{
				Bytes->assign(Desc.mByteSize, 0xff);
			}
			const auto Execution = Graph.Execute();
			ASSERT_TRUE(Execution.mStatus) << Execution.mStatus.mMessage.c_str();
			ASSERT_TRUE(mDevice->WaitForIdle());
			EXPECT_EQ(Execution.mStateConformanceFailureCount, 0u);
			EXPECT_EQ(mDiagnostics.GetErrorCount(), 0u);
			EXPECT_EQ(Graph.GetCompileResult().mRevision, Revision);
			for (uint32_t Index = 0; Index < Nodes.size(); ++Index)
			{
				EXPECT_EQ(Trace->mCalls[Index].load(std::memory_order_relaxed), Frame + 1);
				EXPECT_EQ(Trace->mQueues[Index].load(std::memory_order_relaxed),
				    uint32_t(CompiledQueue(Nodes[Index].GetHandle())));
			}
			for (uint32_t Index = 0; Index < Readbacks.size(); ++Index)
			{
				ASSERT_EQ(Readbacks[Index]->size(), Desc.mByteSize);
				const uint32_t Expected = Index < 4 ? 0xC0100000u + Index : (Index == 4 ? 0x6A4F1234u : 0xC0100003u);
				for (uint32_t Word = 0; Word < QueueTestWordCount; ++Word)
				{
					uint32_t Value = 0;
					std::memcpy(&Value, Readbacks[Index]->data() + Word * sizeof(Value), sizeof(Value));
					EXPECT_EQ(Value, Expected);
				}
			}
		}
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaResourceUsageAndRecipeGpu);
	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaInductorMemoryAndQueueGpu);
}

#include "ArdaGraphAdmissionTestDevice.h"
#include "ArdaTestFakes.h"
#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Inductor/Rules/ArdaInductorGraphInternal.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Inductor/Compiler/ArdaInductor.h"
#include "Inductor/Compiler/ArdaInductorRequirementsRules.h"
#include "Inductor/Compiler/ArdaMemoryPlanner.h"

#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

namespace arda::requirements_tests
{
	using namespace arda;

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaAdmissionValueParameters)
		ARDA_NODE_PARAMETER(uint32_t, mValue)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaAdmissionParameters)
		ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbMesh, true)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbEnvironment, false)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaAdmissionNode
	    : TArdaNodeDefinition<FArdaAdmissionNode, FArdaAdmissionParameters, EArdaNodeType::Compute>
	{
		inline static uint32_t mChecks = 0, mDeclarations = 0, mPreparations = 0, mInstances = 0, mDescriptions = 0;
		inline static bool mbEnvironmentReady = true;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.requirements.typed", 1};
		}

		static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters& P)
		{
			++mChecks;
			FArdaDependencyNodeRequirements R;
			if (P.mbMesh)
			{
				R.mFeatures.Require("shader.mesh");
			}
			if (P.mbEnvironment)
			{
				R.mEnvironment.push_back({"example-library",
				    [](const IArdaRHIDevice&)
				    {
					    return mbEnvironmentReady
					        ? FArdaRHIStatus{}
					        : FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Library runtime unavailable.");
				    }});
			}
			return R;
		}

		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
		{
			++mDeclarations;
			FArdaRHIBufferDesc D;
			D.mByteSize = 64;
			D.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			return C.Buffer(P.mOutput, "Output", D);
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef)
		{
			++mPreparations;
			return {eastl::make_shared<const FArdaState>(), {}};
		}

		static TArdaRHIResult<eastl::shared_ptr<FArdaInstanceState>> CreateInstance(FArdaRHIDeviceRef,
		    const FArdaParameters&,
		    const FArdaState&)
		{
			++mInstances;
			return {eastl::make_shared<FArdaInstanceState>(), {}};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
		{
			++mDescriptions;
			FArdaDependencyNodeDesc D;
			D.mbSideEffect = true;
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

	ARDA_DECLARE_GRAPH_NODE(FArdaAdmissionNode, Admission);
	ARDA_DEFINE_GRAPH_NODE(FArdaAdmissionNode, Admission);

	struct FArdaNamedAdmissionNode
	    : TArdaNodeDefinition<FArdaNamedAdmissionNode, FArdaAdmissionValueParameters, EArdaNodeType::Compute>
	{
		inline static uint32_t mChecks = 0, mSetup = 0;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.requirements.named", 1};
		}

		static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters& P)
		{
			++mChecks;
			EXPECT_EQ(P.mValue, 41u);
			FArdaDependencyNodeRequirements R;
			R.mFeatures.Require("shader.mesh");
			R.mFeatures.Require("work-graph.dispatch");
			return R;
		}

		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext&, FArdaParameters&)
		{
			++mSetup;
			return {};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef)
		{
			++mSetup;
			return {eastl::make_shared<const FArdaState>(), {}};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
		{
			return {};
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaParameters&,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaNamedAdmissionNode, NamedAdmission);
	ARDA_DEFINE_GRAPH_NODE(FArdaNamedAdmissionNode, NamedAdmission);

	struct FArdaPreparedAdmissionNode
	    : TArdaNodeDefinition<FArdaPreparedAdmissionNode, FArdaAdmissionValueParameters, EArdaNodeType::Compute>
	{
		using FArdaState = eastl::string;
		inline static uint32_t mChecks = 0, mPrepared = 0, mDescribed = 0;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.requirements.prepared-schema", 1};
		}

		static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters& P)
		{
			++mChecks;
			EXPECT_EQ(P.mValue, 17u);
			FArdaDependencyNodeRequirements R;
			R.mFeatures.Require("shader.float16");
			return R;
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef)
		{
			++mPrepared;
			return {eastl::make_shared<const FArdaState>("prepared state"), {}};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState& State)
		{
			++mDescribed;
			EXPECT_EQ(P.mValue, 17u);
			EXPECT_EQ(State, "prepared state");
			return {};
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaParameters&,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaPreparedAdmissionNode, PreparedAdmission);
	ARDA_DEFINE_GRAPH_NODE(FArdaPreparedAdmissionNode, PreparedAdmission);

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaAdmissionWorkBindings)
		ARDA_SHADER_BUFFER_UAV(mOutput, 0, 0, EArdaRHIShaderStage::WorkGraph)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaWorkAdmissionParameters)
		ARDA_NODE_SHADER_BUFFER(mOutput, FArdaAdmissionWorkBindings, mOutput)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaWorkAdmissionNode
	    : TArdaNodeDefinition<FArdaWorkAdmissionNode, FArdaWorkAdmissionParameters, EArdaNodeType::Compute>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.requirements.inferred-work", 1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mPipelines = {{"default", 0, EArdaPipelineStateKind::WorkGraph}};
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

	ARDA_DECLARE_GRAPH_NODE(FArdaWorkAdmissionNode, WorkAdmission);
	ARDA_DEFINE_GRAPH_NODE(FArdaWorkAdmissionNode, WorkAdmission);

	struct FArdaOfflineAdmissionNode
	    : TArdaNodeDefinition<FArdaOfflineAdmissionNode, FArdaAdmissionValueParameters, EArdaNodeType::Compute>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.requirements.offline-pipeline", 1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mPipelines = {{"default", 0, EArdaPipelineStateKind::WorkGraph}};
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

	ARDA_DECLARE_GRAPH_NODE(FArdaOfflineAdmissionNode, OfflineAdmission);
	ARDA_DEFINE_GRAPH_NODE(FArdaOfflineAdmissionNode, OfflineAdmission);

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaEmptyTestShaderParameters)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaInferenceProbeParameters)
		ARDA_NODE_PARAMETER(FArdaDependencyNodeDesc, mDesc)
		ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess)
		ARDA_NODE_PARAMETER(eastl::string, mCase)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaInferenceProbeNode
	    : TArdaNodeDefinition<FArdaInferenceProbeNode, FArdaInferenceProbeParameters, EArdaNodeType::Compute>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.requirements.inference-probe", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			return FArdaDependencyKeyBuilder{}.Resource(P.mOutput).String(P.mCase).Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			auto Desc = P.mDesc;
			for (auto& Table : Desc.mBindlessTables)
			{
				for (auto& Entry : Table.mEntries)
				{
					Entry.mResource = P.mOutput;
				}
			}
			return Desc;
		}

		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
		{
			FArdaRHIBufferDesc Buffer;
			Buffer.mByteSize = 64;
			Buffer.mStructureStride = 4;
			Buffer.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess |
			    EArdaRHIBufferUsage::ShaderResource;
			return C.Buffer(P.mOutput, "Output", Buffer);
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaParameters&,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaInferenceProbeNode, InferenceProbe);
	ARDA_DEFINE_GRAPH_NODE(FArdaInferenceProbeNode, InferenceProbe);

	template <EArdaNodeType Type>
	struct TArdaIntrinsicFeatureNode
	    : TArdaNodeDefinition<TArdaIntrinsicFeatureNode<Type>, FArdaAdmissionValueParameters, Type>
	{
		inline static uint32_t mPrepared = 0;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {eastl::string("test.requirements.intrinsic.") + eastl::to_string(uint32_t(Type)), 1};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaEmptyDependencyNodeState>> Prepare(FArdaRHIDeviceRef)
		{
			++mPrepared;
			return {eastl::make_shared<const FArdaEmptyDependencyNodeState>(), {}};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaAdmissionValueParameters&,
		    const FArdaEmptyDependencyNodeState&)
		{
			return {};
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaAdmissionValueParameters&,
		    const FArdaEmptyDependencyNodeState&,
		    FArdaEmptyDependencyNodeState&)
		{
			return {};
		}
	};

	struct FArdaMutableFeatureNode : TArdaNodeDefinition<FArdaMutableFeatureNode, FArdaAdmissionValueParameters>
	{
		inline static bool mbAvailable = true;
		inline static bool mbThrowEnvironment = false;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.requirements.mutable-environment", 1};
		}

		static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters& Parameters)
		{
			if (Parameters.mValue == 99)
			{
				throw std::runtime_error("Feature declaration failed.");
			}
			FArdaDependencyNodeRequirements Requirements;
			Requirements.mEnvironment.push_back({"mutable-library",
			    [](const IArdaRHIDevice&)
			    {
				    if (mbThrowEnvironment)
				    {
					    throw std::runtime_error("Environment lookup failed.");
				    }
				    return mbAvailable ? FArdaRHIStatus{}
				                       : FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Library removed.");
			    }});
			return Requirements;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaParameters&,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			ADD_FAILURE() << "The unconsumed feature-check node must be culled before recording.";
			return {};
		}
	};

	FArdaDependencyNodeDesc MakeBindlessInferenceProbe(uint32_t Maximum,
	    uint32_t Actual,
	    bool Variable,
	    uint32_t Banks,
	    uint32_t Populated)
	{
		FArdaDependencyNodeDesc D;
		D.mPipelines = {{"default", 0, EArdaPipelineStateKind::Compute}};
		FArdaDependencyBindlessTable Table;
		Table.mName = "bank";
		Table.mCapacity = Actual;
		Table.mLayout.mVisibility = EArdaRHIShaderStage::Compute;
		Table.mLayout.mMaxCapacity = Maximum;
		Table.mLayout.mbVariableDescriptorCount = Variable;
		for (uint32_t Bank = 0; Bank < Banks; ++Bank)
		{
			Table.mLayout.mRegisterSpaces.push_back({Bank, 1, EArdaRHIBindingType::StructuredBufferUAV});
			for (uint32_t Index = 0; Index < Populated; ++Index)
			{
				FArdaDependencyBindlessEntry Entry;
				Entry.mSlot = Bank;
				Entry.mArrayElement = Index;
				Entry.mType = EArdaRHIBindingType::StructuredBufferUAV;
				Entry.mAccess = EArdaDependencyAccess::Write;
				Table.mEntries.push_back(Entry);
			}
		}
		D.mBindlessTables.push_back(eastl::move(Table));
		return D;
	}

	class FArdaDependencyRequirementsTest : public testing::Test
	{
	protected:
		eastl::shared_ptr<FArdaAdmissionProvider> mProvider;
		FArdaRHIDeviceRef mDevice;
		eastl::vector<FArdaRHIDeviceRef> mPreviousDevices;
		eastl::vector<eastl::string> mDefinitions;

		void RefreshDeviceFeatures()
		{
			mPreviousDevices.push_back(eastl::move(mDevice));
			mDevice = CreateArdaRHIDevice(mProvider);
		}

		void SetUp() override
		{
			mProvider = eastl::make_shared<FArdaAdmissionProvider>();
			mDevice = CreateArdaRHIDevice(mProvider);
			FArdaAdmissionNode::mChecks = FArdaAdmissionNode::mDeclarations = FArdaAdmissionNode::mPreparations = 0;
			FArdaAdmissionNode::mInstances = FArdaAdmissionNode::mDescriptions = 0;
			FArdaAdmissionNode::mbEnvironmentReady = true;
			mDefinitions.push_back(FArdaAdmissionNode::GetMetadata().mName);
			for (const auto& Name : mDefinitions)
			{
				(void)FArdaNodeRegistry::Get().Unregister(Name);
			}
		}

		void TearDown() override
		{
			EXPECT_EQ(mProvider->mNativeAttempts, 0u);
			EXPECT_EQ(mProvider->mWaits, 0u);
			for (const auto& Name : mDefinitions)
			{
				(void)FArdaNodeRegistry::Get().Unregister(Name);
			}
		}

		void ExpectNoSetup()
		{
			EXPECT_EQ(FArdaAdmissionNode::mDeclarations, 0u);
			EXPECT_EQ(FArdaAdmissionNode::mPreparations, 0u);
			EXPECT_EQ(FArdaAdmissionNode::mInstances, 0u);
			EXPECT_EQ(FArdaAdmissionNode::mDescriptions, 0u);
		}
	};

	template <class Operation>
	FArdaRHIStatus RejectAdmission(FArdaDependencyGraph& Graph, Operation&& Record)
	{
		FArdaGraphEdit Rejected(Graph);
		EXPECT_FALSE(Record(Rejected));
		const auto Status = Rejected.GetStatus();
		EXPECT_FALSE(Status);
		EXPECT_FALSE(Rejected.Commit());
		return Status;
	}

	TEST_F(FArdaDependencyRequirementsTest, PreflightAdmissionRetentionAndDeviceIsolation)
	{
		// Public feature check neither registers nor prepares the node.
		const auto Missing = FArdaAdmissionNode::CheckRequiredFeatures(mDevice.Get(), {});
		EXPECT_EQ(Missing.mCode, EArdaRHIResult::Unsupported);
		EXPECT_NE(Missing.mMessage.find("shader.mesh"), eastl::string::npos);
		EXPECT_FALSE(FArdaNodeRegistry::Get().Find(FArdaAdmissionNode::GetMetadata().mName));
		ExpectNoSetup();
		EXPECT_EQ(FArdaAdmissionNode::CheckRequiredFeatures(nullptr, {}).mCode, EArdaRHIResult::Unsupported);
		EXPECT_TRUE(FArdaAdmissionNode::CheckRequiredFeatures(nullptr, {{}, false, false}));

		// Typed and named preflight reject before declaration or preparation.
		FArdaDependencyGraph Graph(mDevice);
		const auto Typed = RejectAdmission(Graph,
		    [](FArdaGraphEdit& Edit)
		    {
			    return Admission(Edit, {}, "typed");
		    });
		EXPECT_EQ(Typed.mCode, EArdaRHIResult::Unsupported);
		EXPECT_NE(Typed.mMessage.find("shader.mesh"), eastl::string::npos);
		EXPECT_NE(Typed.mMessage.find("typed"), eastl::string::npos);
		const auto Named = RejectAdmission(Graph,
		    [](FArdaGraphEdit& Edit)
		    {
			    return Edit.Invoke(FArdaAdmissionNode::GetMetadata().mName, FArdaAdmissionParameters{}, "named");
		    });
		EXPECT_EQ(Named.mCode, EArdaRHIResult::Unsupported);
		ExpectNoSetup();
		EXPECT_EQ(Graph.GetTopology().GetNodeCount(), 0u);
		EXPECT_FALSE(Graph.FindNode("typed"));
		EXPECT_FALSE(Graph.FindNode("named"));
		{
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc Probe;
			Probe.mByteSize = 4;
			const auto First = AllocateBuffer(Edit, Probe, "first resource");
			ASSERT_TRUE(First);
			EXPECT_EQ(First.GetHandle().mIndex, 0u);
		}

		// Successful admission retains requirements, checks every call, and respects device identity.
		mProvider->mCapabilities.mMeshShaderTier = EArdaRHIMeshShaderTier::MeshAndAmplificationShaders;
		RefreshDeviceFeatures();
		EXPECT_TRUE(FArdaAdmissionNode::CheckRequiredFeatures(mDevice.Get(), {}));
		ExpectNoSetup();
		FArdaAdmissionNode::mChecks = 0;

		FArdaDependencyGraph SupportedGraph(mDevice);
		FArdaGraphEdit Edit(SupportedGraph);
		const FArdaAdmissionParameters Input{{}, true, true};
		const auto First = Admission(Edit, Input, "supported");
		ASSERT_TRUE(First) << Edit.GetStatus().mMessage.c_str();
		ASSERT_TRUE(First.GetBuffer("Output"));
		const auto& Payload = SupportedGraph.GetTopology().TryGetNode(First.GetHandle())->mPayload;
		EXPECT_NE(Payload.mDefinition->mParameterType, Payload.mDefinition->mPreparedParameterType);
		EXPECT_TRUE(SupportedGraph.GetNodeDescription(Payload.mHandle).mRequirements.mFeatures.Contains("shader.mesh"));
		EXPECT_EQ(SupportedGraph.GetNodeDescription(Payload.mHandle).mRequirements.mEnvironment.size(), 1u);
		const auto Again = Edit.Invoke(FArdaAdmissionNode::GetMetadata().mName, Input, "supported again");
		ASSERT_TRUE(Again);
		EXPECT_NE(First.GetHandle(), Again.GetHandle());
		EXPECT_EQ(FArdaAdmissionNode::mChecks, 2u);
		EXPECT_EQ(FArdaAdmissionNode::mPreparations, 1u);
		EXPECT_EQ(FArdaAdmissionNode::mInstances, 0u);
		ASSERT_TRUE(Edit.Commit());

		FArdaAdmissionNode::mbEnvironmentReady = false;
		const auto Failed = RejectAdmission(SupportedGraph,
		    [&](FArdaGraphEdit& Rejected)
		    {
			    return Admission(Rejected, Input, "environment changed");
		    });
		EXPECT_EQ(Failed.mCode, EArdaRHIResult::Unsupported);
		EXPECT_NE(Failed.mMessage.find("example-library"), eastl::string::npos);
		EXPECT_EQ(FArdaAdmissionNode::mChecks, 3u);
		EXPECT_EQ(FArdaAdmissionNode::mDeclarations, 2u);
		EXPECT_EQ(FArdaAdmissionNode::mPreparations, 1u);
		EXPECT_EQ(SupportedGraph.FindNode("supported"), First.GetHandle());

		// Another device without mesh shader support cannot reuse an earlier verdict.
		auto OtherProvider = eastl::make_shared<FArdaAdmissionProvider>();
		FArdaDependencyGraph Other(CreateArdaRHIDevice(OtherProvider));
		EXPECT_EQ(RejectAdmission(Other,
		              [](FArdaGraphEdit& E)
		              {
			              return Admission(E, {}, "mesh");
		              })
		              .mCode,
		    EArdaRHIResult::Unsupported);
		EXPECT_EQ(FArdaAdmissionNode::mPreparations, 1u);
		FArdaGraphEdit OtherEdit(Other);
		ASSERT_TRUE(Admission(OtherEdit, {{}, false, false}, "plain"));
		EXPECT_EQ(FArdaAdmissionNode::mPreparations, 2u);
		EXPECT_EQ(OtherProvider->mNativeAttempts, 0u);
		EXPECT_EQ(OtherProvider->mWaits, 0u);
		EXPECT_FALSE(OtherProvider->mCapabilities.mQueues.mbDedicatedComputeFamily);
		EXPECT_FALSE(OtherProvider->mCapabilities.mQueues.mbDedicatedCopyFamily);
	}

	TEST_F(FArdaDependencyRequirementsTest, NamedPreparedSchemaAndStageIntrinsicsEnforcePreflight)
	{
		// Registry-discovered node still enforces preflight and reports every missing feature.
		FArdaNamedAdmissionNode::mChecks = FArdaNamedAdmissionNode::mSetup = 0;
		mDefinitions.push_back(FArdaNamedAdmissionNode::GetMetadata().mName);
		ASSERT_TRUE(FArdaNamedAdmissionNode::Register());
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			EXPECT_FALSE(Edit.Invoke(mDefinitions.back(), FArdaAdmissionValueParameters{41}, "named"));
			EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(Edit.GetStatus().mMessage.find("shader.mesh"), eastl::string::npos);
			EXPECT_NE(Edit.GetStatus().mMessage.find("work-graph.dispatch"), eastl::string::npos);
			EXPECT_EQ(FArdaNamedAdmissionNode::mChecks, 1u);
			EXPECT_EQ(FArdaNamedAdmissionNode::mSetup, 0u);
			EXPECT_EQ(Graph.GetTopology().GetNodeCount(), 0u);
		}

		// Distinct prepared schema never reaches GetRequirements.
		FArdaPreparedAdmissionNode::mChecks = FArdaPreparedAdmissionNode::mPrepared =
		    FArdaPreparedAdmissionNode::mDescribed = 0;
		mDefinitions.push_back(FArdaPreparedAdmissionNode::GetMetadata().mName);
		ASSERT_TRUE(FArdaPreparedAdmissionNode::Register());
		{
			FArdaDependencyGraph Graph(mDevice);
			const auto Failed = RejectAdmission(Graph,
			    [&](FArdaGraphEdit& Edit)
			    {
				    return Edit.Invoke(mDefinitions.back(), FArdaAdmissionValueParameters{17}, "wrapped");
			    });
			EXPECT_EQ(Failed.mCode, EArdaRHIResult::Unsupported);
			EXPECT_EQ(FArdaPreparedAdmissionNode::mPrepared, 0u);
			mProvider->mCapabilities.mMachineLearning.mbNativeFloat16 = true;
			RefreshDeviceFeatures();
			FArdaDependencyGraph SupportedGraph(mDevice);
			FArdaGraphEdit Edit(SupportedGraph);
			const auto Node = PreparedAdmission(Edit, uint32_t(17));
			ASSERT_TRUE(Node);
			const auto Again = Edit.Invoke(mDefinitions.back(), FArdaAdmissionValueParameters{17});
			ASSERT_TRUE(Again);
			EXPECT_NE(Again.GetHandle(), Node.GetHandle());
			EXPECT_EQ(FArdaPreparedAdmissionNode::mChecks, 3u);
			EXPECT_EQ(FArdaPreparedAdmissionNode::mPrepared, 1u);
			EXPECT_EQ(FArdaPreparedAdmissionNode::mDescribed, 2u);
		}

		// Typed stage intrinsic features reject before Prepare.
		const auto RejectIntrinsic = [&](auto Node)
		{
			using FArdaNode = decltype(Node);
			FArdaNode::mPrepared = 0;
			mDefinitions.push_back(FArdaNode::GetMetadata().mName);
			EXPECT_EQ(FArdaNode::CheckRequiredFeatures(mDevice.Get(), {}).mCode, EArdaRHIResult::Unsupported);
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			EXPECT_FALSE(Node(Edit, FArdaAdmissionValueParameters{}, "unsupported intrinsic"));
			EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::Unsupported);
			EXPECT_EQ(FArdaNode::mPrepared, 0u);
			EXPECT_EQ(Graph.GetTopology().GetNodeCount(), 0u);
		};
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::Meshlet>{});
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::WorkGraph>{});
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::RayTracing>{});
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::Geometry>{});
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::Hull>{});
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::Domain>{});
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::Mesh>{});
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::Amplification>{});
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::RayGeneration>{});
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::RayMiss>{});
		mProvider->mCapabilities.mQueues.mbGraphics = false;
		RefreshDeviceFeatures();
		RejectIntrinsic(TArdaIntrinsicFeatureNode<EArdaNodeType::Graphics>{});
	}

	TEST_F(FArdaDependencyRequirementsTest, InferredPipelineQueueStageAndRayRequirements)
	{
		// Inferred WorkGraph pipeline rejects before native binding-layout creation.
		mDefinitions.push_back(FArdaWorkAdmissionNode::GetMetadata().mName);
		ASSERT_TRUE(FArdaWorkAdmissionNode::Register());
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc Buffer;
			Buffer.mByteSize = 64;
			Buffer.mStructureStride = 4;
			Buffer.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::Structured;
			const auto Resource = AllocateBuffer(Edit, Buffer, "output");
			ASSERT_TRUE(Resource);
			EXPECT_FALSE(WorkAdmission(Edit, FArdaWorkAdmissionParameters{Resource}, "inferred"));
			EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(Edit.GetStatus().mMessage.find("work-graph.dispatch"), eastl::string::npos);
			EXPECT_EQ(Graph.GetTopology().GetNodeCount(), 0u);
			EXPECT_EQ(mProvider->mNativeAttempts, 0u);
		}

		// Graphics & meshlet pipeline families require a graphics queue and roll back outputs.
		mDefinitions.push_back(FArdaInferenceProbeNode::GetMetadata().mName);
		ASSERT_TRUE(FArdaInferenceProbeNode::Register());
		mProvider->mCapabilities.mQueues.mbGraphics = false;
		mProvider->mCapabilities.mMeshShaderTier = EArdaRHIMeshShaderTier::MeshAndAmplificationShaders;
		RefreshDeviceFeatures();
		for (const auto Kind : {EArdaPipelineStateKind::Graphics, EArdaPipelineStateKind::Meshlet})
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaInferenceProbeParameters P;
			P.mDesc.mPipelines = {{"default", 0, Kind}};
			const auto Status = RejectAdmission(Graph,
			    [&](FArdaGraphEdit& Rejected)
			    {
				    return InferenceProbe(Rejected, P, "needs graphics");
			    });
			EXPECT_EQ(Status.mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(Status.mMessage.find("queue.graphics"), eastl::string::npos);
			EXPECT_EQ(Graph.GetTopology().GetNodeCount(), 0u);
			FArdaRHIBufferDesc Probe;
			Probe.mByteSize = 4;
			FArdaGraphEdit Edit(Graph);
			const auto AfterFailure = AllocateBuffer(Edit, Probe, "first");
			ASSERT_TRUE(AfterFailure);
			EXPECT_EQ(AfterFailure.GetHandle().mIndex, 0u);
		}
		mProvider->mCapabilities.mQueues.mbGraphics = true;

		// Geometry and tessellation stages inferred from contributions and seeded graphics pipelines.
		for (const auto Stage : {EArdaRHIShaderStage::Geometry, EArdaRHIShaderStage::Hull, EArdaRHIShaderStage::Domain})
		{
			for (const bool Seeded : {false, true})
			{
				SCOPED_TRACE(std::to_string(uint32_t(Stage)) + (Seeded ? " seeded" : " contribution"));
				mProvider->mCapabilities.mbGeometryShaders = mProvider->mCapabilities.mbTessellationShaders = false;
				RefreshDeviceFeatures();
				FArdaDependencyGraph Graph(mDevice);
				FArdaInferenceProbeParameters P;
				const FArdaRHIShaderRef Shader(new FArdaFakeShader(Stage,
				    &FArdaEmptyTestShaderParameters::GetStaticMetadata(),
				    "Admission shader",
				    uint64_t(Stage) + 1));
				if (Seeded)
				{
					auto Config = eastl::make_shared<FArdaInductorPipelineConfiguration>();
					Config->mKind = EArdaPipelineStateKind::Graphics;
					auto& Graphics = Config->mGraphics.mDesc;
					(Stage == EArdaRHIShaderStage::Geometry
					        ? Graphics.mGeometryShader
					        : (Stage == EArdaRHIShaderStage::Hull ? Graphics.mHullShader : Graphics.mDomainShader)) =
					    Shader;
					P.mDesc.mPipelines = {{"default", 0, EArdaPipelineStateKind::Graphics, {}, Config}};
				}
				else
				{
					P.mDesc.mPipelineStages = {{Shader}};
					P.mDesc.mPipelines = {{"default", 0, EArdaPipelineStateKind::Graphics}};
				}
				const auto Unsupported = RejectAdmission(Graph,
				    [&](FArdaGraphEdit& Rejected)
				    {
					    return InferenceProbe(Rejected, P, "stage");
				    });
				EXPECT_EQ(Unsupported.mCode, EArdaRHIResult::Unsupported);
				EXPECT_NE(Unsupported.mMessage.find(
				              Stage == EArdaRHIShaderStage::Geometry ? "shader.geometry" : "shader.tessellation"),
				    eastl::string::npos);
				EXPECT_EQ(Graph.GetTopology().GetNodeCount(), 0u);

				mProvider->mCapabilities.mbGeometryShaders = Stage == EArdaRHIShaderStage::Geometry;
				mProvider->mCapabilities.mbTessellationShaders = Stage != EArdaRHIShaderStage::Geometry;
				RefreshDeviceFeatures();
				FArdaDependencyGraph SupportedGraph(mDevice);
				FArdaGraphEdit Edit(SupportedGraph);
				const auto Supported = InferenceProbe(Edit, P, "stage");
				ASSERT_TRUE(Supported) << Edit.GetStatus().mMessage.c_str();
				const auto& R = SupportedGraph.GetNodeDescription(Supported.GetHandle()).mRequirements.mFeatures;
				EXPECT_EQ(R.Contains("shader.geometry"), Stage == EArdaRHIShaderStage::Geometry);
				EXPECT_EQ(R.Contains("shader.tessellation"), Stage != EArdaRHIShaderStage::Geometry);
				EXPECT_EQ(SupportedGraph.FindOutput(Supported.GetHandle(), "Output").mIndex, 0u);
			}
		}

		// Ray-tracing opacity micromap setting requires feature before insertion.
		auto& Ray = mProvider->mCapabilities.mRayTracing;
		Ray.mbPipelineShaders = Ray.mbPersistentShaderTables = true;
		Ray.mMaxRecursionDepth = 1;
		RefreshDeviceFeatures();
		FArdaDependencyGraph RayGraph(mDevice);
		FArdaInferenceProbeParameters RayP;
		auto RayConfig = eastl::make_shared<FArdaInductorPipelineConfiguration>();
		RayConfig->mKind = EArdaPipelineStateKind::RayTracing;
		RayConfig->mRayTracing.mDesc.mbAllowOpacityMicromaps = true;
		RayP.mDesc.mPipelines = {{"default", 0, EArdaPipelineStateKind::RayTracing, {}, RayConfig}};
		const auto RayUnsupported = RejectAdmission(RayGraph,
		    [&](FArdaGraphEdit& Rejected)
		    {
			    return InferenceProbe(Rejected, RayP, "ray");
		    });
		EXPECT_EQ(RayUnsupported.mCode, EArdaRHIResult::Unsupported);
		EXPECT_NE(RayUnsupported.mMessage.find("ray-tracing.opacity-micromap"), eastl::string::npos);
		EXPECT_EQ(RayGraph.GetTopology().GetNodeCount(), 0u);
		Ray.mbOpacityMicromaps = true;
		RefreshDeviceFeatures();
		FArdaDependencyGraph RaySupportedGraph(mDevice);
		FArdaGraphEdit RayEdit(RaySupportedGraph);
		const auto RaySupported = InferenceProbe(RayEdit, RayP, "ray");
		ASSERT_TRUE(RaySupported) << RayEdit.GetStatus().mMessage.c_str();
		EXPECT_TRUE(RaySupportedGraph.GetNodeDescription(RaySupported.GetHandle())
		        .mRequirements.mFeatures.Contains("ray-tracing.opacity-micromap"));
		EXPECT_EQ(RaySupportedGraph.FindOutput(RaySupported.GetHandle(), "Output").mIndex, 0u);
	}

	TEST_F(FArdaDependencyRequirementsTest, BindlessBankHolesVariableExtentAndUnboundedCoverage)
	{
		auto& Descriptors = mProvider->mCapabilities.mDescriptors;
		Descriptors.mbBindless = Descriptors.mbVariableDescriptorCount = true;
		Descriptors.mMaxResourceDescriptors = 4096;
		RefreshDeviceFeatures();
		mDefinitions.push_back(FArdaInferenceProbeNode::GetMetadata().mName);
		ASSERT_TRUE(FArdaInferenceProbeNode::Register());

		// Native bindless bank holes reject before layout allocation and roll back resources.
		for (const bool VariableMultipleBanks : {false, true})
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaInferenceProbeParameters P;
			P.mDesc = MakeBindlessInferenceProbe(1024, 1, VariableMultipleBanks, VariableMultipleBanks ? 2 : 1, 1);
			const auto Status = RejectAdmission(Graph,
			    [&](FArdaGraphEdit& Rejected)
			    {
				    return InferenceProbe(Rejected, P, "holes");
			    });
			EXPECT_EQ(Status.mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(Status.mMessage.find("descriptor.partially-bound"), eastl::string::npos);
			EXPECT_EQ(mProvider->mNativeAttempts, 0u);
			EXPECT_EQ(Graph.GetTopology().GetNodeCount(), 0u);
			FArdaRHIBufferDesc Probe;
			Probe.mByteSize = 4;
			FArdaGraphEdit Edit(Graph);
			const auto AfterFailure = AllocateBuffer(Edit, Probe, "first");
			ASSERT_TRUE(AfterFailure);
			EXPECT_EQ(AfterFailure.GetHandle().mIndex, 0u);
		}

		// Bindless coverage uses native bank extent and respects variable-count scope.
		FArdaDependencyGraph::FArdaImpl Impl;
		Impl.mCompile.mExecution->mDevice = mDevice;

		struct FArdaBindlessCase
		{
			uint32_t mMaximum, mActual, mBanks, mPopulated;
			bool mbVariable, mbNeedsPartials;
		};

		for (const FArdaBindlessCase Case : {FArdaBindlessCase{1024, 1, 1, 1, false, true},
		         FArdaBindlessCase{1024, 1, 1, 1, true, false},
		         FArdaBindlessCase{1024, 1, 2, 1, true, true},
		         FArdaBindlessCase{1024, 1024, 1, 1024, false, false},
		         FArdaBindlessCase{1024, 1024, 2, 1024, true, false},
		         FArdaBindlessCase{1024, 4, 1, 3, true, true}})
		{
			auto Desc =
			    MakeBindlessInferenceProbe(Case.mMaximum, Case.mActual, Case.mbVariable, Case.mBanks, Case.mPopulated);
			InferArdaNodeRequirements(Impl, EArdaDependencyNodeKind::Compute, Desc);
			EXPECT_EQ(Desc.mRequirements.mFeatures.Contains("descriptor.partially-bound"), Case.mbNeedsPartials);
			EXPECT_EQ(bool(Desc.mRequirements.Check(mDevice.Get())), !Case.mbNeedsPartials);
		}

		// Unbounded bindless coverage uses reported limits per descriptor kind.
		Descriptors.mbUnboundedArrays = Descriptors.mbRuntimeDescriptorArrays = true;
		Descriptors.mMaxResourceDescriptors = 4;
		Descriptors.mMaxSamplerDescriptors = 2;
		RefreshDeviceFeatures();
		Impl.mCompile.mExecution->mDevice = mDevice;
		for (const bool Sampler : {false, true})
		{
			for (const bool FullyPopulated : {false, true})
			{
				const uint32_t Count = FullyPopulated ? (Sampler ? 2u : 4u) : 1u;
				auto Desc = MakeBindlessInferenceProbe(0, Count, false, 1, Count);
				auto& Table = Desc.mBindlessTables.front();
				Table.mLayout.mbUnbounded = true;
				if (Sampler)
				{
					Table.mLayout.mRegisterSpaces.front().mType = EArdaRHIBindingType::Sampler;
					for (auto& Entry : Table.mEntries)
					{
						Entry.mType = EArdaRHIBindingType::Sampler;
					}
				}
				InferArdaNodeRequirements(Impl, EArdaDependencyNodeKind::Compute, Desc);
				EXPECT_EQ(Desc.mRequirements.mFeatures.Contains("descriptor.partially-bound"), !FullyPopulated);
				EXPECT_EQ(bool(Desc.mRequirements.Check(mDevice.Get())), FullyPopulated);
			}
		}
	}

	TEST_F(FArdaDependencyRequirementsTest, OfflineArchivesCudaLimitsAndValidationDiagnostics)
	{
		// Offline archives defer feature admission until destination compilation.
		{
			FArdaDependencyNodeRequirements Empty;
			EXPECT_TRUE(Empty.Check(nullptr));
			FArdaDependencyGraph Graph;
			{
				FArdaGraphEdit Edit(Graph);
				ASSERT_TRUE(Admission(Edit, {{}, true, true}, "destination requirements"))
				    << Edit.GetStatus().mMessage.c_str();
				ASSERT_TRUE(Edit.Commit());
			}
			EXPECT_EQ(FArdaAdmissionNode::mInstances, 0u);
			auto Preprocessed = Graph.Preprocess();
			ASSERT_TRUE(Preprocessed) << Preprocessed.mStatus.mMessage.c_str();
			const auto Encoded = Preprocessed.mValue->Serialize();
			ASSERT_TRUE(Encoded) << Encoded.mStatus.mMessage.c_str();
			auto Restored = FArdaDependencyGraph::Deserialize(Encoded.mValue);
			ASSERT_TRUE(Restored) << Restored.mStatus.mMessage.c_str();
			const auto PrepCount = FArdaAdmissionNode::mPreparations;
			auto Compiled = FArdaInductor::Compile(*Restored.mValue, mDevice);
			EXPECT_EQ(Compiled.mStatus.mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(Compiled.mStatus.mMessage.find("shader.mesh"), eastl::string::npos);
			EXPECT_EQ(FArdaAdmissionNode::mPreparations, PrepCount);
			EXPECT_EQ(mProvider->mBufferQueries, 0u);
			mProvider->mCapabilities.mMeshShaderTier = EArdaRHIMeshShaderTier::MeshAndAmplificationShaders;
			RefreshDeviceFeatures();
			FArdaAdmissionNode::mbEnvironmentReady = false;
			Compiled = FArdaInductor::Compile(*Restored.mValue, mDevice);
			EXPECT_EQ(Compiled.mStatus.mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(Compiled.mStatus.mMessage.find("example-library"), eastl::string::npos);
			EXPECT_EQ(FArdaAdmissionNode::mPreparations, PrepCount);
			EXPECT_EQ(mProvider->mBufferQueries, 0u);
			FArdaAdmissionNode::mbEnvironmentReady = true;
			Compiled = FArdaInductor::Compile(*Restored.mValue, mDevice);
			ASSERT_TRUE(Compiled) << Compiled.mStatus.mMessage.c_str();
			EXPECT_EQ(FArdaAdmissionNode::mInstances, 1u);
			EXPECT_GT(mProvider->mBufferQueries, 0u);

			FArdaDependencyGraph Analysis;
			FArdaGraphEdit Edit(Analysis);
			ASSERT_TRUE(Admission(Edit, {{}, false, false}, "plain analysis"));
			mDefinitions.push_back(FArdaOfflineAdmissionNode::GetMetadata().mName);
			const auto Node = OfflineAdmission(Edit, FArdaAdmissionValueParameters{uint32_t(0)}, "offline work");
			ASSERT_TRUE(Node);
			EXPECT_TRUE(
			    Analysis.GetNodeDescription(Node.GetHandle()).mRequirements.mFeatures.Contains("work-graph.dispatch"));
		}

		// Runtime-published native compute features, required compute runtimes, and named environment failures are reported together.
		{
			struct FArdaReqTestRuntime final : IArdaComputeRuntimeExtension
			{
				FArdaComputeRuntimeDesc mDesc{"test.requirements.runtime",
				    "Test Requirements Runtime",
				    "Synthetic runtime for requirements tests.",
				    {"*"},
				    {"fake-bin"},
				    {}};
				uint64_t mArch = 0;

				const FArdaComputeRuntimeDesc& GetDesc() const noexcept override
				{
					return mDesc;
				}

				TArdaRHIResult<FArdaComputeRuntimeSupport> ProbeDevice(const IArdaRHIDevice&) const override
				{
					FArdaComputeRuntimeSupport Support;
					Support.mComputeArch = static_cast<uint32_t>(mArch);
					Support.mFeatures.Add("native-compute.test", 1);
					Support.mFeatures.Add("native-compute.test.arch", mArch);
					return {eastl::move(Support), {}};
				}

				TArdaRHIResult<FArdaComputeResourceHandoff> QueryHandoff(const FArdaComputeContext&,
				    const FArdaComputeResourceSlot&,
				    const FArdaComputeResourceView&) const override
				{
					return {{EArdaComputeHandoff::Direct, EArdaRHIResourceState::UnorderedAccess}, {}};
				}

				TArdaRHIResult<eastl::shared_ptr<const IArdaComputePreparedKernel>> LoadKernel(
				    const FArdaComputeKernelBinary&,
				    const FArdaComputeKernelLayout&) const override
				{
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Unused in requirement test.")};
				}

				FArdaRHIStatus CheckSupport(const FArdaComputeContext&,
				    const FArdaComputeOperand&,
				    const IArdaComputePreparedKernel&,
				    const eastl::shared_ptr<IArdaComputeRuntimeDeviceContext>&) const override
				{
					return {};
				}

				TArdaRHIResult<FArdaComputeWorkRef> Prepare(const FArdaComputeContext&,
				    const FArdaComputeOperand&,
				    const IArdaComputePreparedKernel&,
				    const FArdaComputeInvocation&,
				    const FArdaComputeLaunch&,
				    const eastl::shared_ptr<IArdaComputeRuntimeDeviceContext>&) const override
				{
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Unused in requirement test.")};
				}
			};

			mProvider->mCapabilities.mMeshShaderTier = EArdaRHIMeshShaderTier::None;
			RefreshDeviceFeatures();
			FArdaDependencyNodeRequirements R;
			R.mFeatures.Require("shader.mesh");
			R.mFeatures.Require("native-compute.test.arch", 120);
			R.mRequiredComputeRuntimes = {"test.requirements.runtime"};
			uint32_t PredicateCalls = 0;
			bool Ready = false;
			R.mEnvironment = {{"cu-example",
			    [&](const IArdaRHIDevice& Device)
			    {
				    ++PredicateCalls;
				    EXPECT_EQ(&Device, mDevice.Get());
				    return Ready ? FArdaRHIStatus{}
				                 : FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				                       "Required library version is unavailable.");
			    }}};
			auto Status = R.Check(mDevice.Get());
			EXPECT_EQ(Status.mCode, EArdaRHIResult::Unsupported);
			for (const char* Name : {"shader.mesh",
			         "native-compute.test.arch",
			         "test.requirements.runtime",
			         "cu-example",
			         "Required library version is unavailable."})
			{
				EXPECT_NE(Status.mMessage.find(Name), eastl::string::npos) << Name;
			}
			EXPECT_EQ(PredicateCalls, 1u);
			mProvider->mCapabilities.mMeshShaderTier = EArdaRHIMeshShaderTier::MeshAndAmplificationShaders;
			RefreshDeviceFeatures();
			auto TestRuntime = eastl::make_shared<FArdaReqTestRuntime>();
			TestRuntime->mArch = 120;
			ASSERT_TRUE(GetArdaComputeRuntimeRegistry().RegisterRuntime(TestRuntime));
			Ready = true;
			EXPECT_TRUE(R.Check(mDevice.Get()));
			EXPECT_EQ(PredicateCalls, 2u);
			ASSERT_TRUE(GetArdaComputeRuntimeRegistry().UnregisterRuntime("test.requirements.runtime"));
			Status = R.Check(mDevice.Get());
			EXPECT_EQ(Status.mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(Status.mMessage.find("test.requirements.runtime"), eastl::string::npos);
			EXPECT_EQ(PredicateCalls, 3u);
			Status = R.Check(nullptr);
			EXPECT_EQ(Status.mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(Status.mMessage.find("cu-example (no device)"), eastl::string::npos);
			EXPECT_EQ(PredicateCalls, 3u);
		}

		// Malformed environment, invalid feature requirements, and zero minimum semantics.
		{
			FArdaDependencyNodeRequirements R;
			R.mEnvironment = {{"",
			    [](const IArdaRHIDevice&)
			    {
				    return FArdaRHIStatus{};
			    }}};
			EXPECT_EQ(R.Check(mDevice.Get()).mCode, EArdaRHIResult::InvalidArgument);
			R.mEnvironment = {{"missing predicate", {}}};
			EXPECT_EQ(R.Check(mDevice.Get()).mCode, EArdaRHIResult::InvalidArgument);
			R.mEnvironment.clear();
			R.mRequiredComputeRuntimes = {""};
			EXPECT_EQ(R.Check(mDevice.Get()).mCode, EArdaRHIResult::InvalidArgument);

			for (const auto& Invalid : {FArdaBackendFeatureRequirement{"Shader.Mesh"},
			         FArdaBackendFeatureRequirement{"test.limit", 5, 0, 4},
			         FArdaBackendFeatureRequirement{"test.mask", 5, 2, 5}})
			{
				FArdaDependencyNodeRequirements Bad;
				Bad.mFeatures = {Invalid};
				const auto Status = Bad.Check(mDevice.Get());
				EXPECT_EQ(Status.mCode, EArdaRHIResult::InvalidArgument);
				EXPECT_NE(Status.mMessage.find(Invalid.mName), eastl::string::npos);
			}

			FArdaDependencyNodeRequirements ZeroMin;
			ZeroMin.mFeatures.Require("shader.mesh", 0);
			EXPECT_TRUE(ZeroMin.Check(mDevice.Get()));
			EXPECT_EQ(ZeroMin.Check(nullptr).mCode, EArdaRHIResult::Unsupported);
		}
	}

	TEST_F(FArdaDependencyRequirementsTest, CompileRecheckCacheInvalidationRuleSafetyAndExceptions)
	{
		mDefinitions.push_back(FArdaMutableFeatureNode::GetMetadata().mName);

		// Compile rechecks unconsumed nodes after environment changes.
		{
			FArdaMutableFeatureNode::mbAvailable = true;
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(FArdaMutableFeatureNode{}(Edit, FArdaAdmissionValueParameters{}, "unconsumed"));
			ASSERT_TRUE(Edit.Commit());
			FArdaMutableFeatureNode::mbAvailable = false;
			const auto Compiled = Graph.Compile();
			EXPECT_EQ(Compiled.mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(Compiled.mMessage.find("mutable-library"), eastl::string::npos);
			EXPECT_NE(Compiled.mMessage.find("unconsumed"), eastl::string::npos);
			EXPECT_EQ(Graph.GetRevisionStats().mCompileCount, 0u);
			FArdaMutableFeatureNode::mbAvailable = true;
			EXPECT_TRUE(Graph.Compile());
		}

		// Cached revision cannot reuse a changed feature verdict.
		{
			FArdaMutableFeatureNode::mbAvailable = true;
			FArdaDependencyGraph Graph(mDevice);
			for (uint32_t Frame = 0; Frame < 2; ++Frame)
			{
				FArdaGraphEdit Edit(Graph);
				ASSERT_TRUE(FArdaMutableFeatureNode{}(Edit, FArdaAdmissionValueParameters{}, "cached"));
				ASSERT_TRUE(Edit.Commit());
				if (Frame)
				{
					FArdaMutableFeatureNode::mbAvailable = false;
					EXPECT_EQ(Graph.Compile().mCode, EArdaRHIResult::Unsupported);
					EXPECT_EQ(Graph.GetRevisionStats().mCacheHitCount, 0u);
					FArdaMutableFeatureNode::mbAvailable = true;
				}
				const auto Compiled = Graph.Compile();
				ASSERT_TRUE(Compiled) << Compiled.mMessage.c_str();
				EXPECT_TRUE(Graph.GetCompileResult().mExecutionOrder.empty());
				ASSERT_TRUE(Graph.Execute().mStatus);
			}
			EXPECT_EQ(Graph.GetRevisionStats().mCompileCount, 1u);
			EXPECT_EQ(Graph.GetRevisionStats().mCacheHitCount, 1u);
			FArdaMutableFeatureNode::mbAvailable = false;
			EXPECT_EQ(Graph.Compile().mCode, EArdaRHIResult::Unsupported);
		}

		// Omitting the feature rule cannot bypass compilation safety.
		{
			FArdaMutableFeatureNode::mbAvailable = true;
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			auto& Rules = Options.mRules.mCompileRules;
			const auto InitialCount = Rules.size();
			Rules.erase(eastl::remove_if(Rules.begin(),
			                Rules.end(),
			                [](const auto& Rule)
			                {
				                return dynamic_cast<const FArdaCheckRequiredFeaturesRule*>(Rule.get()) != nullptr;
			                }),
			    Rules.end());
			ASSERT_EQ(Rules.size() + 1, InitialCount);
			ASSERT_TRUE(Edit.SetOptions(Options));
			ASSERT_TRUE(FArdaMutableFeatureNode{}(Edit, FArdaAdmissionValueParameters{}, "custom rules"));
			ASSERT_TRUE(Edit.Commit());
			FArdaMutableFeatureNode::mbAvailable = false;
			EXPECT_EQ(Graph.Compile().mCode, EArdaRHIResult::Unsupported);
			EXPECT_EQ(Graph.GetRevisionStats().mCompileCount, 0u);
		}

		// Exceptions in feature/environment checks report BackendFailure without escaping.
		{
			const auto Direct = FArdaMutableFeatureNode::CheckRequiredFeatures(mDevice.Get(), {99});
			EXPECT_EQ(Direct.mCode, EArdaRHIResult::BackendFailure);
			EXPECT_NE(Direct.mMessage.find("Feature declaration failed"), eastl::string::npos);
			FArdaMutableFeatureNode::mbAvailable = true;
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(FArdaMutableFeatureNode{}(Edit, FArdaAdmissionValueParameters{}, "throwing environment"));
			ASSERT_TRUE(Edit.Commit());
			FArdaMutableFeatureNode::mbThrowEnvironment = true;
			const auto Compiled = Graph.Compile();
			FArdaMutableFeatureNode::mbThrowEnvironment = false;
			EXPECT_EQ(Compiled.mCode, EArdaRHIResult::BackendFailure);
			EXPECT_NE(Compiled.mMessage.find("Environment lookup failed"), eastl::string::npos);
			EXPECT_NE(Compiled.mMessage.find("throwing environment"), eastl::string::npos);
		}
	}

	// ================================
	// ArdaMemoryPlanner tests
	// ================================

	FArdaMemoryRequest BufferRequest(uint32_t Identifier, uint32_t First, uint32_t Last, uint64_t Bytes = 65536)
	{
		FArdaMemoryRequest Request;
		Request.mIdentifier = Identifier;
		Request.mBufferDesc.mByteSize = 256;
		Request.mBufferDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		Request.mFirstUse = First;
		Request.mLastUse = Last;
		Request.mFirstUseNodes = {First};
		Request.mLastUseNodes = {Last};
		Request.mRequirements = {Bytes, 256, 1};
		return Request;
	}

	FArdaMemoryRequest PlacedBuffer(uint32_t Id, uint32_t First, uint32_t Last, uint64_t Bytes = 65536)
	{
		auto Request = BufferRequest(Id, First, Last, Bytes);
		Request.mBufferDesc.mByteSize = Bytes;
		Request.mbUseHeapPlacement = true;
		Request.mRequirements.mAlignment = 65536;
		return Request;
	}

	TEST(ArdaMemoryPlanner, CommittedSlotReuseCompatibilityFrontiersAndOrdering)
	{
		// CUDA committed reuse preserves ordering.
		{
			auto A = BufferRequest(0, 0, 2);
			auto B = BufferRequest(1, 3, 5);
			A.mBufferDesc.mbExternalComputeInterop = B.mBufferDesc.mbExternalComputeInterop = true;
			A.mBufferDesc.mDebugName = "first";
			B.mBufferDesc.mDebugName = "second";
			B.mBufferDesc.mInitialState = EArdaRHIResourceState::CopyDest;
			B.mBufferDesc.mbKeepInitialState = true;
			const auto Result = PlanArdaMemory({A, B});
			ASSERT_TRUE(Result);
			ASSERT_EQ(Result.mValue.mSlots.size(), 1u);
			EXPECT_EQ(Result.mValue.mOwnedBytes, 65536u);
			EXPECT_EQ(Result.mValue.mResourceSlots[0], Result.mValue.mResourceSlots[1]);
			ASSERT_EQ(Result.mValue.mAliasEdges.size(), 1u);
			EXPECT_EQ(Result.mValue.mAliasEdges[0].mProducer, 2u);
			EXPECT_EQ(Result.mValue.mAliasEdges[0].mConsumer, 3u);
			EXPECT_TRUE(Result.mValue.mRequests[0].mBufferDesc.mbExternalComputeInterop);
		}

		// Inclusive overlap and persistent resources prevent reuse.
		{
			auto A = BufferRequest(0, 0, 2);
			auto B = BufferRequest(1, 2, 3);
			auto C = BufferRequest(2, 4, 5);
			C.mbPersistent = true;
			const auto Result = PlanArdaMemory({A, B, C});
			ASSERT_TRUE(Result);
			EXPECT_EQ(Result.mValue.mSlots.size(), 3u);
			EXPECT_TRUE(Result.mValue.mAliasEdges.empty());
		}

		// Native descriptor compatibility includes CUDA, stride, and usage.
		{
			auto A = BufferRequest(0, 0, 0), B = BufferRequest(1, 1, 1), C = BufferRequest(2, 2, 2),
			     D = BufferRequest(3, 3, 3);
			B.mBufferDesc.mbExternalComputeInterop = true;
			C.mBufferDesc.mStructureStride = 16;
			D.mBufferDesc.mUsage = EArdaRHIBufferUsage::ShaderResource;
			const auto Result = PlanArdaMemory({A, B, C, D});
			ASSERT_TRUE(Result);
			EXPECT_EQ(Result.mValue.mSlots.size(), 4u);
		}

		// Every queue frontier is ordered before reuse.
		{
			auto A = BufferRequest(0, 0, 2);
			auto B = BufferRequest(1, 3, 4);
			A.mLastUseNodes = {11, 12, 12};
			B.mFirstUseNodes = {21, 22};
			const auto Result = PlanArdaMemory({A, B});
			ASSERT_TRUE(Result);
			EXPECT_EQ(Result.mValue.mSlots.size(), 1u);
			ASSERT_EQ(Result.mValue.mAliasEdges.size(), 4u);
			for (const auto& Edge : Result.mValue.mAliasEdges)
			{
				EXPECT_TRUE(Edge.mProducer == 11 || Edge.mProducer == 12);
				EXPECT_TRUE(Edge.mConsumer == 21 || Edge.mConsumer == 22);
			}
		}

		// Serialization policy, happens-before, missing frontiers, stability, empty budget, and culled resources.
		{
			auto A = BufferRequest(0, 0, 0), B = BufferRequest(1, 1, 1);
			FArdaMemoryOptions Options;
			Options.mbAllowSerialization = false;
			ASSERT_EQ(PlanArdaMemory({A, B}, Options).mValue.mSlots.size(), 2u);
			Options.mHappensBefore = [](void*, uint32_t P, uint32_t C)
			{
				return P < C;
			};
			ASSERT_EQ(PlanArdaMemory({A, B}, Options).mValue.mSlots.size(), 1u);
			B.mFirstUseNodes.clear();
			ASSERT_EQ(PlanArdaMemory({A, B}).mValue.mSlots.size(), 2u);

			auto X = BufferRequest(0, 3, 3), Y = BufferRequest(1, 0, 0);
			const auto Forward = PlanArdaMemory({X, Y});
			const auto Reverse = PlanArdaMemory({Y, X});
			ASSERT_TRUE(Forward && Reverse);
			EXPECT_EQ(Forward.mValue.mResourceSlots, Reverse.mValue.mResourceSlots);
			EXPECT_EQ(Forward.mValue.mSlots[0].mResources, Reverse.mValue.mSlots[0].mResources);
			EXPECT_EQ(Reverse.mValue.mRequests[0].mIdentifier, 0u);

			FArdaMemoryOptions Zero;
			Zero.mBudgetBytes = 0;
			const auto EmptyPlan = PlanArdaMemory({}, Zero);
			ASSERT_TRUE(EmptyPlan);
			EXPECT_EQ(EmptyPlan.mValue.mTotalBytes, 0u);
			EXPECT_TRUE(EmptyPlan.mValue.mbBudgetAccepted);

			FArdaMemoryRequest Unused;
			Unused.mIdentifier = 1;
			Unused.mbUsed = false;
			const auto Culled = PlanArdaMemory({Unused, BufferRequest(0, 0, 0), BufferRequest(2, 1, 1)});
			ASSERT_TRUE(Culled);
			EXPECT_EQ(Culled.mValue.mResourceSlots.size(), 3u);
			EXPECT_EQ(Culled.mValue.mResourceSlots[1], UINT32_MAX);
			EXPECT_EQ(Culled.mValue.mResourceBytes[1], 0u);
			EXPECT_EQ(Culled.mValue.mOwnedBytes, 65536u);
		}
	}

	TEST(ArdaMemoryPlanner, BudgetsExternalIdentitiesSharedHeapsAndValidation)
	{
		// Budget counts native slot capacity and workspace.
		{
			FArdaMemoryOptions Options;
			Options.mWorkspaceBytes = 4096;
			Options.mBudgetBytes = 65536 + 4096;
			auto Result = PlanArdaMemory({BufferRequest(0, 0, 0), BufferRequest(1, 1, 1)}, Options);
			ASSERT_TRUE(Result);
			EXPECT_TRUE(Result.mValue.mbBudgetAccepted);
			EXPECT_EQ(Result.mValue.mTotalBytes, Options.mBudgetBytes);
			--Options.mBudgetBytes;
			Result = PlanArdaMemory({BufferRequest(0, 0, 0), BufferRequest(1, 1, 1)}, Options);
			ASSERT_FALSE(Result);
			EXPECT_FALSE(Result.mValue.mbBudgetAccepted);
			EXPECT_EQ(Result.mValue.mTotalBytes, 65536u + 4096u);
			EXPECT_NE(Result.mStatus.mMessage.find("another schedule"), eastl::string::npos);
		}

		// External physical identity counted once; inconsistent descriptions rejected.
		{
			auto A = BufferRequest(0, 0, 5), B = BufferRequest(1, 0, 5), C = BufferRequest(2, 6, 7);
			int Identity = 0;
			A.mExternalBuffer = FArdaRHIBufferRef(new FArdaFakeBuffer(A.mBufferDesc, &Identity));
			B.mExternalBuffer = FArdaRHIBufferRef(new FArdaFakeBuffer(B.mBufferDesc, &Identity));
			const auto Result = PlanArdaMemory({A, B, C});
			ASSERT_TRUE(Result);
			EXPECT_EQ(Result.mValue.mExternalBytes, 65536u);
			EXPECT_EQ(Result.mValue.mOwnedBytes, 65536u);
			EXPECT_EQ(Result.mValue.mTotalBytes, 131072u);
			EXPECT_EQ(Result.mValue.mSlots.size(), 2u);
			EXPECT_TRUE(Result.mValue.mAliasEdges.empty());

			B.mRequirements.mSize = 131072;
			EXPECT_FALSE(PlanArdaMemory({A, B}));
		}

		// Imported placed objects count the shared heap once; unknown imported allocation fails hard budget.
		{
			auto A = BufferRequest(0, 0, 0), B = BufferRequest(1, 1, 1, 131072);
			int FirstId = 0, SecondId = 0, HeapId = 0;
			A.mExternalBuffer = FArdaRHIBufferRef(new FArdaFakeBuffer(A.mBufferDesc, &FirstId));
			B.mExternalBuffer = FArdaRHIBufferRef(new FArdaFakeBuffer(B.mBufferDesc, &SecondId));
			A.mExternalAllocationInfo = B.mExternalAllocationInfo = {&HeapId, 1048576, true};
			FArdaMemoryOptions Options;
			Options.mFrameCount = 3;
			Options.mBudgetBytes = 1048576;
			const auto Result = PlanArdaMemory({A, B}, Options);
			ASSERT_TRUE(Result);
			EXPECT_EQ(Result.mValue.mExternalBytes, 1048576u);
			EXPECT_EQ(Result.mValue.mTotalBytes, 1048576u);
			EXPECT_EQ(Result.mValue.mSlots.size(), 2u);
			--Options.mBudgetBytes;
			EXPECT_FALSE(PlanArdaMemory({A, B}, Options));
			B.mExternalAllocationInfo.mByteSize = 2097152;
			EXPECT_FALSE(PlanArdaMemory({A, B}));

			auto Unknown = BufferRequest(0, 0, 0);
			Unknown.mExternalBuffer = FArdaRHIBufferRef(new FArdaFakeBuffer(Unknown.mBufferDesc, &FirstId));
			EXPECT_TRUE(PlanArdaMemory({Unknown}));
			FArdaMemoryOptions Hard;
			Hard.mBudgetBytes = 65536;
			EXPECT_EQ(PlanArdaMemory({Unknown}, Hard).mStatus.mCode, EArdaRHIResult::Unsupported);
			Unknown.mExternalAllocationInfo = {&FirstId, 65536, true};
			EXPECT_TRUE(PlanArdaMemory({Unknown}, Hard));
		}

		// Invalid requests, unsupported placed descriptors, and arithmetic overflow are rejected.
		{
			auto A = BufferRequest(0, 0, 0);
			EXPECT_FALSE(PlanArdaMemory({A, A}));
			A.mRequirements.mAlignment = 3;
			EXPECT_FALSE(PlanArdaMemory({A}));
			A = BufferRequest(0, 0, 0, UINT64_MAX);
			FArdaMemoryOptions Options;
			Options.mWorkspaceBytes = 1;
			EXPECT_FALSE(PlanArdaMemory({A}, Options));
			EXPECT_FALSE(PlanArdaMemory({BufferRequest(0, 2, 1)}));

			auto P = PlacedBuffer(0, 0, 0);
			P.mBufferDesc.mbExternalComputeInterop = true;
			EXPECT_FALSE(PlanArdaMemory({P}));
			P = PlacedBuffer(0, 0, 0);
			P.mbPersistent = true;
			EXPECT_FALSE(PlanArdaMemory({P}));
			EXPECT_FALSE(PlanArdaMemory({PlacedBuffer(0, 0, 0, UINT64_MAX)}));
			Options = {};
			Options.mFrameCount = 2;
			EXPECT_FALSE(PlanArdaMemory({BufferRequest(0, 0, 0, UINT64_MAX / 2 + 1)}, Options));
			Options.mFrameCount = 0;
			EXPECT_FALSE(PlanArdaMemory({}, Options));
		}
	}

	TEST(ArdaMemoryPlanner, NativeHeapPlacementAliasingConstraintsAndFrameBudget)
	{
		// Aliases different buffer sizes and usages in one heap.
		{
			auto A = PlacedBuffer(0, 0, 1), B = PlacedBuffer(1, 2, 3, 131072);
			B.mBufferDesc.mUsage = EArdaRHIBufferUsage::ShaderResource;
			const auto Result = PlanArdaMemory({A, B});
			ASSERT_TRUE(Result);
			const auto& Plan = Result.mValue;
			ASSERT_EQ(Plan.mHeaps.size(), 1u);
			EXPECT_EQ(Plan.mHeaps[0].mDesc.mCapacity, 131072u);
			EXPECT_EQ(Plan.mOwnedBytes, 131072u);
			EXPECT_EQ(Plan.mResourceOffsets[0], 0u);
			EXPECT_EQ(Plan.mResourceOffsets[1], 0u);
			EXPECT_NE(Plan.mResourceSlots[0], Plan.mResourceSlots[1]);
			ASSERT_EQ(Plan.mAliasEdges.size(), 1u);
			EXPECT_EQ(Plan.mAliasEdges[0].mProducer, 1u);
			EXPECT_EQ(Plan.mAliasEdges[0].mConsumer, 2u);
			ASSERT_EQ(Plan.mAliasActivations.size(), 2u);
			EXPECT_TRUE(Plan.mAliasActivations[0].mPreviousResources.empty());
			EXPECT_EQ(Plan.mAliasActivations[1].mPreviousResources, eastl::vector<uint32_t>({0}));
		}

		// Preserves every overlapping predecessor across frontiers.
		{
			auto A = PlacedBuffer(0, 0, 4), B = PlacedBuffer(1, 1, 2), Scratch = PlacedBuffer(2, 5, 6, 131072);
			A.mLastUseNodes = {40, 41};
			B.mLastUseNodes = {20, 21};
			Scratch.mFirstUseNodes = {50, 51};
			const auto Result = PlanArdaMemory({Scratch, B, A});
			ASSERT_TRUE(Result);
			const auto& Plan = Result.mValue;
			EXPECT_EQ(Plan.mResourceOffsets[0], 0u);
			EXPECT_EQ(Plan.mResourceOffsets[1], 65536u);
			EXPECT_EQ(Plan.mResourceOffsets[2], 0u);
			EXPECT_EQ(Plan.mOwnedBytes, 131072u);
			EXPECT_EQ(Plan.mAliasEdges.size(), 8u);
			ASSERT_EQ(Plan.mAliasActivations.size(), 4u);
			EXPECT_EQ(Plan.mAliasActivations[2].mPreviousResources, eastl::vector<uint32_t>({0, 1}));
			EXPECT_EQ(Plan.mAliasActivations[3].mPreviousResources, eastl::vector<uint32_t>({0, 1}));
		}

		// Alignment, memory-type intersection, and Vulkan capacity alignment.
		{
			auto A = PlacedBuffer(0, 0, 4), B = PlacedBuffer(1, 1, 3), C = PlacedBuffer(2, 2, 2);
			A.mRequirements.mMemoryTypeBits = 3;
			B.mRequirements.mMemoryTypeBits = 6;
			B.mRequirements.mAlignment = 131072;
			C.mRequirements.mMemoryTypeBits = 1;
			const auto Result = PlanArdaMemory({A, B, C});
			ASSERT_TRUE(Result);
			const auto& Plan = Result.mValue;
			ASSERT_EQ(Plan.mHeaps.size(), 2u);
			EXPECT_EQ(Plan.mHeaps[0].mDesc.mMemoryTypeBits, 2u);
			EXPECT_EQ(Plan.mResourceOffsets[1], 131072u);
			EXPECT_EQ(Plan.mHeaps[0].mDesc.mCapacity, 262144u);
			EXPECT_NE(Plan.mResourceHeapIndices[1], Plan.mResourceHeapIndices[2]);
			EXPECT_EQ(Plan.mOwnedBytes, 327680u);

			auto Tight = PlacedBuffer(0, 0, 0, 256);
			Tight.mRequirements.mAlignment = 256;
			Tight.mHeapAllocationAlignment = 1;
			const auto TightResult = PlanArdaMemory({Tight});
			ASSERT_TRUE(TightResult);
			EXPECT_EQ(TightResult.mValue.mOwnedBytes, 256u);
		}

		// Heap reuse honors happens-before and reuse policy.
		{
			auto A = PlacedBuffer(0, 0, 0), B = PlacedBuffer(1, 1, 1);
			FArdaMemoryOptions Options;
			Options.mbAllowSerialization = false;
			auto Result = PlanArdaMemory({A, B}, Options);
			ASSERT_TRUE(Result);
			EXPECT_EQ(Result.mValue.mOwnedBytes, 131072u);
			EXPECT_TRUE(Result.mValue.mAliasEdges.empty());
			Options.mHappensBefore = [](void*, uint32_t P, uint32_t C)
			{
				return P < C;
			};
			ASSERT_EQ(PlanArdaMemory({A, B}, Options).mValue.mOwnedBytes, 65536u);
			Options.mbAllowReuse = false;
			ASSERT_EQ(PlanArdaMemory({A, B}, Options).mValue.mOwnedBytes, 131072u);
		}

		// Texture aliasing disabled vs enabled, buffer heap separation, and multi-first-use safety.
		{
			auto A = PlacedBuffer(0, 0, 0), B = PlacedBuffer(1, 1, 1);
			for (auto* Request : {&A, &B})
			{
				Request->mKind = EArdaMemoryKind::Texture;
				Request->mTextureDesc.mWidth = Request->mTextureDesc.mHeight = 32;
			}
			A.mTextureDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			B.mTextureDesc.mFormat = EArdaRHIFormat::R32Float;
			FArdaMemoryOptions NoAlias;
			NoAlias.mbAllowTextureAliasing = false;
			const auto Separated = PlanArdaMemory({A, B, PlacedBuffer(2, 2, 2)}, NoAlias);
			ASSERT_TRUE(Separated);
			EXPECT_EQ(Separated.mValue.mHeaps.size(), 2u);
			EXPECT_EQ(Separated.mValue.mResourceHeapIndices[0], Separated.mValue.mResourceHeapIndices[1]);
			EXPECT_NE(Separated.mValue.mResourceOffsets[0], Separated.mValue.mResourceOffsets[1]);
			EXPECT_NE(Separated.mValue.mResourceHeapIndices[1], Separated.mValue.mResourceHeapIndices[2]);
			EXPECT_TRUE(Separated.mValue.mAliasEdges.empty());
			ASSERT_EQ(Separated.mValue.mAliasActivations.size(), 1u);
			EXPECT_EQ(Separated.mValue.mAliasActivations[0].mResource, 2u);

			auto Aliased = PlanArdaMemory({A, B});
			ASSERT_TRUE(Aliased);
			EXPECT_EQ(Aliased.mValue.mOwnedBytes, 65536u);
			EXPECT_EQ(Aliased.mValue.mResourceOffsets[0], Aliased.mValue.mResourceOffsets[1]);
			ASSERT_EQ(Aliased.mValue.mAliasActivations.size(), 2u);
			EXPECT_TRUE(Aliased.mValue.mAliasActivations[0].mPreviousResources.empty());
			EXPECT_EQ(Aliased.mValue.mAliasActivations[1].mPreviousResources, eastl::vector<uint32_t>({0}));
			B.mFirstUseNodes = {1, 2};
			Aliased = PlanArdaMemory({A, B});
			ASSERT_TRUE(Aliased);
			EXPECT_EQ(Aliased.mValue.mOwnedBytes, 131072u);
			EXPECT_TRUE(Aliased.mValue.mAliasActivations.empty());
		}

		// Frame budget multiplies transient pools and counts persistent/external storage once.
		{
			auto A = PlacedBuffer(0, 0, 0), Scratch = PlacedBuffer(1, 1, 1), Persistent = BufferRequest(2, 0, 1);
			Persistent.mbPersistent = true;
			auto External = BufferRequest(3, 0, 1);
			int Identity = 0;
			External.mExternalBuffer = FArdaRHIBufferRef(new FArdaFakeBuffer(External.mBufferDesc, &Identity));
			External.mExternalAllocationInfo = {&Identity, 65536, true};
			FArdaMemoryOptions Options;
			Options.mFrameCount = 3;
			Options.mWorkspaceBytes = 4096;
			Options.mBudgetBytes = 5 * 65536 + 4096;
			auto Result = PlanArdaMemory({A, Scratch, Persistent, External}, Options);
			ASSERT_TRUE(Result);
			EXPECT_EQ(Result.mValue.mTransientBytes, 65536u);
			EXPECT_EQ(Result.mValue.mPersistentBytes, 65536u);
			EXPECT_EQ(Result.mValue.mOwnedBytes, 4u * 65536u);
			EXPECT_EQ(Result.mValue.mExternalBytes, 65536u);
			EXPECT_EQ(Result.mValue.mTotalBytes, Options.mBudgetBytes);
			--Options.mBudgetBytes;
			Result = PlanArdaMemory({A, Scratch, Persistent, External}, Options);
			EXPECT_FALSE(Result);
			EXPECT_FALSE(Result.mValue.mbBudgetAccepted);
		}
	}
}

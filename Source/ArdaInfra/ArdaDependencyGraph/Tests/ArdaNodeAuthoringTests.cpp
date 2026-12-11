#include "ArdaGraphGlobalNodeTestFixture.h"
#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/Node/ArdaDependencyKey.h"
#include "Graph/Node/ArdaDependencyNode.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Inductor/Rules/ArdaInductorResourceStates.h"

#include <EASTL/unique_ptr.h>
#include <gtest/gtest.h>
#include <string>
#include <type_traits>

namespace arda::node_authoring_tests
{
	using namespace arda;
	using namespace arda::global_node_tests;

	// ================================
	// Compile-time node definition & callable contracts
	// ================================

	// clang-format off
	template <EArdaNodeType Type>
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(TArdaDefinitionParameters)
	ARDA_END_NODE_PARAMETER_STRUCT()
    // clang-format on

    template <EArdaNodeType Type>
    class TArdaDefinitionNode final
    : public TArdaNodeDefinition<TArdaDefinitionNode<Type>, TArdaDefinitionParameters<Type>, Type>
{
public:
	using FArdaParameters = TArdaDefinitionParameters<Type>;
	using FArdaState = FArdaEmptyDependencyNodeState;
	using FArdaInstanceState = FArdaEmptyDependencyNodeState;

	static FArdaDependencyNodeMetadata GetMetadata()
	{
		return {eastl::string("test.node-definition.") + eastl::to_string(uint32_t(Type)), 1};
	}

	static eastl::string GetCanonicalKey(const FArdaParameters&)
	{
		return {};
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

template <EArdaNodeType Type>
using TArdaInvocationResult = decltype(TArdaDefinitionNode<Type>{}(eastl::declval<FArdaGraphEdit&>()));
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::Compute>, FArdaGraphOperation>);
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::Vertex>, FArdaGraphVertices>);
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::Hull>, FArdaGraphControlPoints>);
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::Domain>, FArdaGraphVertices>);
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::Geometry>, FArdaGraphVertices>);
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::Raster>, FArdaGraphFragments>);
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::Pixel>, FArdaGraphPixels>);
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::Amplification>, FArdaGraphMeshPayload>);
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::Mesh>, FArdaGraphVertices>);
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::RayMiss>, FArdaGraphRayShader>);
static_assert(eastl::is_same_v<TArdaInvocationResult<EArdaNodeType::RayGeneration>, FArdaGraphOperation>);

static_assert(eastl::is_same_v<decltype(EmitTestValue), const FArdaGlobalNodeTestNode>);
static_assert(eastl::is_same_v<decltype(CopyBuffer), const FArdaMemoryCopyBufferNode>);
static_assert(eastl::is_same_v<decltype(ClearBuffer), const FArdaMemoryClearBufferNode>);
static_assert(eastl::is_invocable_v<decltype(EmitTestValue), FArdaGraphEdit&, FArdaGlobalNodeTestParameters>);
static_assert(eastl::is_invocable_v<decltype(EmitTestValue), FArdaGraphEdit&, uint32_t>);
static_assert(!eastl::is_invocable_v<decltype(EmitTestValue), FArdaGraphEdit&, const char*>);
static_assert(!eastl::is_invocable_v<decltype(EmitTestValue), FArdaGraphEdit&, double>);

// ================================
// Callable & Lifecycle Test Nodes
// ================================

ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCallableValueParameters)
	ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mValue, 7)
	ARDA_NODE_PARAMETER_WITH_DEFAULT(uint16_t, mScale, 3)
ARDA_END_NODE_PARAMETER_STRUCT()

class FArdaCallableValueNode final
    : public TArdaNodeDefinition<FArdaCallableValueNode, FArdaCallableValueParameters, EArdaNodeType::Synchronization>
{
public:
	static FArdaDependencyNodeMetadata GetMetadata()
	{
		return {"test.callable-value", 1};
	}

	static FArdaRHIStatus Validate(const FArdaParameters& P)
	{
		return P.mValue ? FArdaRHIStatus{}
		                : FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Value must be nonzero.");
	}

	static eastl::string GetCanonicalKey(const FArdaParameters& P)
	{
		return FArdaDependencyKeyBuilder{}.Value(P.mValue).Value(P.mScale).Build();
	}

	static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
	{
		FArdaDependencyNodeDesc D;
		D.mbSideEffect = true;
		return D;
	}
};

ARDA_DECLARE_GRAPH_NODE(FArdaCallableValueNode, CallableValue);
ARDA_DEFINE_GRAPH_NODE(FArdaCallableValueNode, CallableValue);

ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCallableEmptyParameters)
ARDA_END_NODE_PARAMETER_STRUCT()

class FArdaCallableEmptyNode final
    : public TArdaNodeDefinition<FArdaCallableEmptyNode, FArdaCallableEmptyParameters, EArdaNodeType::Synchronization>
{
public:
	static FArdaDependencyNodeMetadata GetMetadata()
	{
		return {"test.callable-empty", 1};
	}

	static eastl::string GetCanonicalKey(const FArdaParameters&)
	{
		return {};
	}

	static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
	{
		FArdaDependencyNodeDesc D;
		D.mbSideEffect = true;
		return D;
	}
};

ARDA_DECLARE_GRAPH_NODE(FArdaCallableEmptyNode, CallableEmpty);
ARDA_DEFINE_GRAPH_NODE(FArdaCallableEmptyNode, CallableEmpty);

struct FArdaCallableOwnedValue
{
	uint32_t mValue;
	eastl::shared_ptr<uint32_t> mDestructions;

	~FArdaCallableOwnedValue()
	{
		++*mDestructions;
	}
};

ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCallableOwnedParameters)
	ARDA_NODE_PARAMETER(eastl::shared_ptr<FArdaCallableOwnedValue>, mValue)
	ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mTag, 11)
ARDA_END_NODE_PARAMETER_STRUCT()

class FArdaCallableOwnedNode final
    : public TArdaNodeDefinition<FArdaCallableOwnedNode, FArdaCallableOwnedParameters, EArdaNodeType::Synchronization>
{
public:
	static FArdaDependencyNodeMetadata GetMetadata()
	{
		return {"test.callable-owned", 1};
	}

	static eastl::string GetCanonicalKey(const FArdaParameters& P)
	{
		return FArdaDependencyKeyBuilder{}.Value(P.mValue ? P.mValue->mValue : 0).Value(P.mTag).Build();
	}

	static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
	{
		FArdaDependencyNodeDesc D;
		D.mbSideEffect = true;
		return D;
	}
};

ARDA_DECLARE_GRAPH_NODE(FArdaCallableOwnedNode, CallableOwned);
ARDA_DEFINE_GRAPH_NODE(FArdaCallableOwnedNode, CallableOwned);

static_assert(std::is_invocable_v<const FArdaCallableValueNode&, FArdaGraphEdit&, const FArdaCallableValueParameters&>);
static_assert(std::is_invocable_v<const FArdaCallableValueNode&, FArdaGraphEdit&, uint32_t, uint16_t>);
static_assert(std::is_invocable_v<const FArdaCallableValueNode&, FArdaGraphEdit&>);
static_assert(std::is_invocable_v<const FArdaCallableEmptyNode&, FArdaGraphEdit&>);
static_assert(!std::is_invocable_v<const FArdaCallableValueNode&, FArdaGraphEdit&, const char*>);
static_assert(!std::is_invocable_v<const FArdaCallableValueNode&, FArdaGraphEdit&, double>);
static_assert(!std::is_invocable_v<const FArdaCallableValueNode&, FArdaGraphEdit&, uint32_t, uint32_t>);
static_assert(!std::is_invocable_v<const FArdaCallableEmptyNode&, FArdaGraphEdit&, uint32_t>);
static_assert(
    std::is_invocable_v<const FArdaCallableOwnedNode&, FArdaGraphEdit&, eastl::unique_ptr<FArdaCallableOwnedValue>>);
static_assert(
    !std::is_invocable_v<const FArdaCallableOwnedNode&, FArdaGraphEdit&, eastl::unique_ptr<FArdaCallableOwnedValue>&>);

ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaNodeValueParameters)
	ARDA_NODE_PARAMETER(uint32_t, mValue)
ARDA_END_NODE_PARAMETER_STRUCT()

struct FArdaLifecycleNode : TArdaNodeDefinition<FArdaLifecycleNode, FArdaNodeValueParameters, EArdaNodeType::Compute>
{
	inline static uint32_t mPreparations = 0, mInstances = 0, mLiveStates = 0, mLiveInstances = 0;
	inline static bool mbFailPrepare = false, mbNullPrepare = false, mbFailInstance = false, mbNullInstance = false;

	struct FArdaState
	{
		FArdaState()
		{
			++mLiveStates;
		}

		~FArdaState()
		{
			--mLiveStates;
		}
	};

	struct FArdaInstanceState
	{
		uint32_t mCalls = 0;

		FArdaInstanceState()
		{
			++mLiveInstances;
		}

		~FArdaInstanceState()
		{
			--mLiveInstances;
		}
	};

	static FArdaDependencyNodeMetadata GetMetadata()
	{
		return {"test.node-lifecycle", 1};
	}

	static eastl::string GetCanonicalKey(const FArdaParameters& P)
	{
		return FArdaDependencyKeyBuilder{}.Value(P.mValue).Build();
	}

	static FArdaRHIStatus Validate(const FArdaParameters& P)
	{
		return P.mValue ? FArdaRHIStatus{} : FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Zero is invalid.");
	}

	static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef)
	{
		++mPreparations;
		if (mbFailPrepare)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Preparation failed.")};
		}
		if (mbNullPrepare)
		{
			return {};
		}
		return {eastl::make_shared<const FArdaState>(), {}};
	}

	static TArdaRHIResult<eastl::shared_ptr<FArdaInstanceState>> CreateInstance(FArdaRHIDeviceRef,
	    const FArdaParameters&,
	    const FArdaState&)
	{
		++mInstances;
		if (mbFailInstance)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Instance failed.")};
		}
		if (mbNullInstance)
		{
			return {};
		}
		return {eastl::make_shared<FArdaInstanceState>(), {}};
	}

	static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
	{
		FArdaDependencyNodeDesc D;
		D.mEstimatedCost = P.mValue;
		D.mbSideEffect = true;
		return D;
	}

	static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState& I)
	{
		return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, std::to_string(P.mValue + ++I.mCalls).c_str());
	}
};

ARDA_DECLARE_GRAPH_NODE(FArdaLifecycleNode, Lifecycle);
ARDA_DEFINE_GRAPH_NODE(FArdaLifecycleNode, Lifecycle);

struct FArdaNameCollisionNode
    : TArdaNodeDefinition<FArdaNameCollisionNode, FArdaNodeValueParameters, EArdaNodeType::Compute>
{
	static FArdaDependencyNodeMetadata GetMetadata()
	{
		return {FArdaLifecycleNode::GetMetadata().mName, 1};
	}

	static eastl::string GetCanonicalKey(const FArdaParameters& P)
	{
		return FArdaLifecycleNode::GetCanonicalKey(P);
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

ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaAutoOutputParameters)
	ARDA_NODE_BUFFER(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess)
	ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mBytes, 64)
	ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbFail, false)
ARDA_END_NODE_PARAMETER_STRUCT()

struct FArdaAutoOutputNode : TArdaNodeDefinition<FArdaAutoOutputNode, FArdaAutoOutputParameters, EArdaNodeType::Compute>
{
	static FArdaDependencyNodeMetadata GetMetadata()
	{
		return {"test.node-auto-output", 1};
	}

	static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
	{
		FArdaRHIBufferDesc D;
		D.mByteSize = P.mBytes;
		D.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		const auto S = C.Buffer(P.mOutput, "Result", D);
		return !S ? S : P.mbFail ? FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Intentional failure.") : S;
	}

	static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
	{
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

ARDA_DECLARE_GRAPH_NODE(FArdaAutoOutputNode, AutoOutput);
ARDA_DEFINE_GRAPH_NODE(FArdaAutoOutputNode, AutoOutput);

// Static contract rejection probes
template <int Missing>
struct TArdaContractProbe
    : TArdaNodeDefinition<TArdaContractProbe<Missing>, FArdaNodeValueParameters, EArdaNodeType::Compute>
{
	using FArdaParameters = FArdaNodeValueParameters;
	using FArdaState = FArdaEmptyDependencyNodeState;
	using FArdaInstanceState = FArdaEmptyDependencyNodeState;
	template <int N = Missing, std::enable_if_t<N != 1, int> = 0>
	static FArdaDependencyNodeMetadata GetMetadata();
	template <int N = Missing, std::enable_if_t<N != 2, int> = 0>
	static eastl::string GetCanonicalKey(const FArdaParameters&);
	static std::conditional_t<Missing == 6, bool, FArdaRHIStatus> DeclareResources(
	    std::conditional_t<Missing == 5, uint32_t, FArdaDependencyResourceContext>&,
	    FArdaParameters&);
	template <int N = Missing, std::enable_if_t<N != 3, int> = 0>
	static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&);
	template <int N = Missing, std::enable_if_t<N != 4, int> = 0>
	static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
	    const FArdaParameters&,
	    const FArdaState&,
	    FArdaInstanceState&);
};

struct FArdaCustomStateWithoutPrepare
    : TArdaNodeDefinition<FArdaCustomStateWithoutPrepare, FArdaNodeValueParameters, EArdaNodeType::Compute>
{
	struct FArdaState
	{
	};

	static FArdaDependencyNodeMetadata GetMetadata();
	static eastl::string GetCanonicalKey(const FArdaParameters&);
	static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&);
	static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
	    const FArdaParameters&,
	    const FArdaState&,
	    FArdaInstanceState&);
};

struct FArdaCustomInstanceWithoutCreate
    : TArdaNodeDefinition<FArdaCustomInstanceWithoutCreate, FArdaNodeValueParameters, EArdaNodeType::Compute>
{
	struct FArdaInstanceState
	{
	};

	static FArdaDependencyNodeMetadata GetMetadata();
	static eastl::string GetCanonicalKey(const FArdaParameters&);
	static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&);
	static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
	    const FArdaParameters&,
	    const FArdaState&,
	    FArdaInstanceState&);
};

struct FArdaInheritedWrongSelf : FArdaLifecycleNode
{
};

struct FArdaUndeclaredParameters
{
	uint32_t mValue = 0;
};

struct FArdaUndeclaredParameterNode
    : TArdaNodeDefinition<FArdaUndeclaredParameterNode, FArdaUndeclaredParameters, EArdaNodeType::Compute>
{
	static FArdaDependencyNodeMetadata GetMetadata();
	static eastl::string GetCanonicalKey(const FArdaParameters&);
	static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&);
	static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
	    const FArdaParameters&,
	    const FArdaState&,
	    FArdaInstanceState&);
};

static_assert(TArdaDependencyNodeContract<FArdaLifecycleNode>::value);
static_assert(TArdaDependencyNodeContract<TArdaContractProbe<0>>::value);
static_assert(!TArdaDependencyNodeContract<TArdaContractProbe<1>>::value);
static_assert(!TArdaDependencyNodeContract<TArdaContractProbe<2>>::value);
static_assert(!TArdaDependencyNodeContract<TArdaContractProbe<3>>::value);
static_assert(!TArdaDependencyNodeContract<TArdaContractProbe<4>>::value);
static_assert(!TArdaDependencyNodeContract<TArdaContractProbe<5>>::value);
static_assert(!TArdaDependencyNodeContract<TArdaContractProbe<6>>::value);
static_assert(!TArdaDependencyNodeContract<FArdaCustomStateWithoutPrepare>::value);
static_assert(!TArdaDependencyNodeContract<FArdaCustomInstanceWithoutCreate>::value);
static_assert(!TArdaDependencyNodeContract<FArdaInheritedWrongSelf>::value);
static_assert(!TArdaDependencyNodeContract<FArdaUndeclaredParameterNode>::value);
static_assert(!TArdaDependencyNodeContract<uint32_t>::value);
static_assert(!std::is_default_constructible_v<FArdaDependencyNodeExecutable>);
static_assert(!std::is_copy_constructible_v<FArdaDependencyNodeExecutable>);
static_assert(!std::is_move_constructible_v<FArdaDependencyNodeExecutable>);

class FArdaDependencyNodeTest : public testing::Test
{
protected:
	void SetUp() override
	{
		EXPECT_EQ(FArdaLifecycleNode::mLiveStates, 0u);
		EXPECT_EQ(FArdaLifecycleNode::mLiveInstances, 0u);
		FArdaLifecycleNode::mPreparations = FArdaLifecycleNode::mInstances = 0;
		FArdaLifecycleNode::mbFailPrepare = FArdaLifecycleNode::mbNullPrepare = false;
		FArdaLifecycleNode::mbFailInstance = FArdaLifecycleNode::mbNullInstance = false;
		(void)FArdaNodeRegistry::Get().Unregister(FArdaLifecycleNode::GetMetadata().mName);
	}

	void TearDown() override
	{
		EXPECT_EQ(FArdaLifecycleNode::mLiveStates, 0u);
		EXPECT_EQ(FArdaLifecycleNode::mLiveInstances, 0u);
		(void)FArdaNodeRegistry::Get().Unregister(FArdaLifecycleNode::GetMetadata().mName);
	}
};

template <EArdaNodeType Type>
void RegisterDefinition()
{
	using FArdaNode = TArdaDefinitionNode<Type>;
	static_assert(TArdaDependencyNodeContract<FArdaNode>::value);
	const auto Status = FArdaNode::Register();
	ASSERT_TRUE(Status) << Status.mMessage.c_str();
	const auto Reg = FArdaNodeRegistry::Get().Find(FArdaNode::GetMetadata().mName);
	ASSERT_TRUE(Reg && bool(Reg->mRecord));
}

// ================================
// Key Builder, Bindless Key & State Classification Tests
// ================================

TEST(ArdaDependencyKey, EncodesScalarsBoundariesResourcesBindlessAndWriteStates)
{
	const auto Key = FArdaDependencyKeyBuilder{}.Value(uint16_t(0x1234)).Value(uint32_t(0x89ABCDEF)).Build();
	const unsigned char Expected[] = {0x34, 0x12, 0xEF, 0xCD, 0xAB, 0x89};
	ASSERT_EQ(Key.size(), sizeof(Expected));
	EXPECT_EQ(std::memcmp(Key.data(), Expected, sizeof(Expected)), 0);
	EXPECT_NE(FArdaDependencyKeyBuilder{}.Value(uint8_t(1)).Build(),
	    FArdaDependencyKeyBuilder{}.Value(uint64_t(1)).Build());

	// Field boundaries & embedded nulls
	EXPECT_NE(FArdaDependencyKeyBuilder{}.String("a").String("bc").Build(),
	    FArdaDependencyKeyBuilder{}.String("ab").String("c").Build());
	EXPECT_NE(FArdaDependencyKeyBuilder{}.String(eastl::string("a\0b", 3)).Build(),
	    FArdaDependencyKeyBuilder{}.String("a").Build());
	EXPECT_NE(FArdaDependencyKeyBuilder{}.Bytes(nullptr, 0).Build(), FArdaDependencyKeyBuilder{}.Build());

	// Resource handles & views
	const auto Id = FArdaDependencyKeyBuilder{}.Resource({17, 3, 9}).Build();
	EXPECT_NE(Id, FArdaDependencyKeyBuilder{}.Resource({18, 3, 9}).Build());
	EXPECT_NE(Id, FArdaDependencyKeyBuilder{}.Resource({17, 4, 9}).Build());
	EXPECT_NE(Id, FArdaDependencyKeyBuilder{}.Resource({17, 3, 10}).Build());
	EXPECT_NE(FArdaDependencyKeyBuilder{}.BufferRange({16, 32}).Build(),
	    FArdaDependencyKeyBuilder{}.BufferRange({16, 64}).Build());
	EXPECT_NE(FArdaDependencyKeyBuilder{}.BufferRange({16, 32}).Build(),
	    FArdaDependencyKeyBuilder{}.BufferRange({32, 32}).Build());
	EXPECT_NE(FArdaDependencyKeyBuilder{}.TextureRange({1, 2, 3, 4, 0, 1}).Build(),
	    FArdaDependencyKeyBuilder{}.TextureRange({1, 2, 3, 4, 1, 1}).Build());
	EXPECT_NE(FArdaDependencyKeyBuilder{}.TextureRange({1, 2, 3, 4, 0, 1}).Build(),
	    FArdaDependencyKeyBuilder{}.TextureRange({1, 2, 3, 4, 0, 2}).Build());

	// Bindless layout semantic visitor
	FArdaRHIBindlessLayoutDesc Base;
	Base.mRegisterSpaces = {{0, 4, EArdaRHIBindingType::TextureSRV}};
	auto Encode = [](const FArdaRHIBindlessLayoutDesc& D)
	{
		FArdaDependencyKeyBuilder K;
		D.VisitSemantics(
		    [&K](uint64_t V)
		    {
			    K.Value(V);
		    });
		return K.Build();
	};
	eastl::vector<FArdaRHIBindlessLayoutDesc> Variants(13, Base);
	Variants[0].mVisibility = EArdaRHIShaderStage::Compute;
	Variants[1].mFirstSlot = 1;
	Variants[2].mRegisterSpace = 1;
	Variants[3].mMaxCapacity = 8;
	Variants[4].mbUnbounded = true;
	Variants[5].mbUpdateAfterBind = true;
	Variants[6].mbVariableDescriptorCount = true;
	Variants[7].mbDirectHeapIndexing = true;
	Variants[8].mbDescriptorBuffer = true;
	Variants[9].mLayoutType = EArdaRHIBindlessLayoutType::MutableSrvUavCbv;
	Variants[10].mRegisterSpaces[0].mSlot = 1;
	Variants[11].mRegisterSpaces[0].mArraySize = 8;
	Variants[12].mRegisterSpaces[0].mType = EArdaRHIBindingType::Sampler;
	for (const auto& V : Variants)
	{
		EXPECT_FALSE(Base == V);
		EXPECT_NE(Encode(Base), Encode(V));
	}
	auto Relabeled = Base;
	Relabeled.mDebugName = "other";
	EXPECT_TRUE(Base == Relabeled);
	EXPECT_EQ(Encode(Base), Encode(Relabeled));

	// Write state classification
	EXPECT_TRUE(IsWriteState(EArdaRHIResourceState::OpacityMicromapWrite));
	EXPECT_TRUE(IsWriteState(EArdaRHIResourceState::OpacityMicromapWrite | EArdaRHIResourceState::ShaderResource));
	EXPECT_FALSE(IsWriteState(EArdaRHIResourceState::OpacityMicromapBuildInput));
	EXPECT_FALSE(IsWriteState(EArdaRHIResourceState::ShaderResource));
}

// ================================
// Registration, Global Callables & Node Invocation Tests
// ================================

TEST(ArdaNodeDefinition, RegistersAllDomainsAndCrossTuGlobalCallable)
{
	RegisterDefinition<EArdaNodeType::Compute>();
	RegisterDefinition<EArdaNodeType::Copy>();
	RegisterDefinition<EArdaNodeType::Synchronization>();
	RegisterDefinition<EArdaNodeType::Graphics>();
	RegisterDefinition<EArdaNodeType::Meshlet>();
	RegisterDefinition<EArdaNodeType::RayTracing>();
	RegisterDefinition<EArdaNodeType::WorkGraph>();
	RegisterDefinition<EArdaNodeType::Vertex>();
	RegisterDefinition<EArdaNodeType::Hull>();
	RegisterDefinition<EArdaNodeType::Domain>();
	RegisterDefinition<EArdaNodeType::Geometry>();
	RegisterDefinition<EArdaNodeType::Raster>();
	RegisterDefinition<EArdaNodeType::Pixel>();
	RegisterDefinition<EArdaNodeType::Amplification>();
	RegisterDefinition<EArdaNodeType::Mesh>();
	RegisterDefinition<EArdaNodeType::RayGeneration>();
	RegisterDefinition<EArdaNodeType::RayMiss>();
	RegisterDefinition<EArdaNodeType::RayClosestHit>();
	RegisterDefinition<EArdaNodeType::RayAnyHit>();
	RegisterDefinition<EArdaNodeType::RayIntersection>();
	RegisterDefinition<EArdaNodeType::RayCallable>();

	// Cross-TU global callable shares identity and registers once
	EXPECT_EQ(&EmitTestValue, GetArdaGlobalNodeTestDefinitionAddress());
	auto& Registry = FArdaNodeRegistry::Get();
	const auto Meta = FArdaGlobalNodeTestNode::GetMetadata();
	ASSERT_TRUE(Registry.Find(Meta.mName));
	EXPECT_EQ(GetArdaGlobalNodeTestStateCounts().mPreparedStates, 0u);

	FArdaDependencyGraph Graph;
	FArdaGraphEdit Edit(Graph);
	FArdaGlobalNodeTestParameters Params;
	Params.mValue = 23;
	const auto First = EmitTestValue(Edit, Params);
	const auto Second = EmitTestValue(Edit, uint32_t{23});
	ASSERT_TRUE(First && Second);
	EXPECT_NE(First.GetHandle(), Second.GetHandle());
	EXPECT_NE(First.GetBuffer("Result").GetHandle(), Second.GetBuffer("Result").GetHandle());
	EXPECT_FALSE(Params.mOutput);
	EXPECT_EQ(GetArdaGlobalNodeTestStateCounts().mPreparedStates, 1u);
	Edit.Keep(First.GetBuffer("Result"));
	Edit.Keep(Second.GetBuffer("Result"));
	ASSERT_TRUE(Edit.Commit() && Graph.Compile());
	EXPECT_EQ(GetArdaGlobalNodeTestStateCounts().mOperationInstances, 2u);
	EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder.size(), 2u);

	// Builtin callables support struct and positional invocations
	FArdaDependencyGraph BuiltinGraph;
	FArdaGraphEdit BuiltinEdit(BuiltinGraph);
	FArdaRHIBufferDesc Desc;
	Desc.mByteSize = 16;
	Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
	const auto Src = AllocateBuffer(BuiltinEdit, Desc);
	const auto Dst = AllocateBuffer(BuiltinEdit, Desc);
	ASSERT_TRUE(ClearBuffer(BuiltinEdit, Src, uint32_t{42}));
	const auto Copy1 = CopyBuffer(BuiltinEdit, FArdaMemoryCopyBufferParameters{Src, Dst});
	const auto Copy2 = CopyBuffer(BuiltinEdit, Src, Dst);
	ASSERT_TRUE(Copy1 && Copy2);
	EXPECT_NE(Copy1.GetHandle(), Copy2.GetHandle());
	BuiltinEdit.Keep(Dst);
	ASSERT_TRUE(BuiltinEdit.Commit() && BuiltinGraph.Compile());
	EXPECT_EQ(BuiltinGraph.GetCompileResult().mExecutionOrder.size(), 3u);
}

TEST(ArdaGraphCallable, StructuredPositionalMoveOnlyAndErrorShortCircuit)
{
	FArdaDependencyGraph Graph;
	FArdaGraphEdit Edit(Graph);
	FArdaCallableValueParameters P{17, 5};
	const auto Structured = CallableValue(Edit, P);
	const auto Positional = CallableValue(Edit, uint32_t{17}, uint16_t{5});
	const auto Inline = CallableValue(Edit, {17, 5});
	const auto DefaultTail = CallableValue(Edit, uint32_t{17});
	const auto DefaultAll = CallableValue(Edit);
	const auto Empty = CallableEmpty(Edit);
	ASSERT_TRUE(Structured && Positional && Inline && DefaultTail && DefaultAll && Empty);
	P.mValue = 99;
	const auto Expected = FArdaCallableValueNode::GetCanonicalKey({17, 5});
	EXPECT_EQ(Graph.GetTopology().TryGetNode(Structured.GetHandle())->mPayload.mCanonicalKey, Expected);
	EXPECT_EQ(Graph.GetTopology().TryGetNode(Positional.GetHandle())->mPayload.mCanonicalKey, Expected);
	EXPECT_EQ(Graph.GetTopology().TryGetNode(Inline.GetHandle())->mPayload.mCanonicalKey, Expected);
	EXPECT_EQ(Graph.GetTopology().TryGetNode(DefaultTail.GetHandle())->mPayload.mCanonicalKey,
	    FArdaCallableValueNode::GetCanonicalKey({17, 3}));
	EXPECT_EQ(Graph.GetTopology().TryGetNode(DefaultAll.GetHandle())->mPayload.mCanonicalKey,
	    FArdaCallableValueNode::GetCanonicalKey({7, 3}));
	ASSERT_TRUE(Edit.Commit() && Graph.Compile());
	EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder.size(), 6u);

	// Move-only arguments become retained shared parameter fields
	auto Destructions = eastl::make_shared<uint32_t>(0);
	{
		FArdaDependencyGraph OwnedGraph;
		FArdaGraphEdit OwnedEdit(OwnedGraph);
		eastl::unique_ptr<FArdaCallableOwnedValue> Val(new FArdaCallableOwnedValue{47, Destructions});
		const auto Op = CallableOwned(OwnedEdit, eastl::move(Val));
		ASSERT_TRUE(Op && !Val && *Destructions == 0u);
		ASSERT_TRUE(OwnedEdit.Commit() && OwnedGraph.Compile());
		EXPECT_EQ(*Destructions, 0u);
	}
	EXPECT_EQ(*Destructions, 1u);

	// Failed calls retain first error and stop recording
	FArdaDependencyGraph FailGraph;
	FArdaGraphEdit FailEdit(FailGraph);
	EXPECT_FALSE(CallableValue(FailEdit, uint32_t{0}));
	const auto Failure = FailEdit.GetStatus();
	EXPECT_EQ(Failure.mCode, EArdaRHIResult::InvalidArgument);
	EXPECT_FALSE(CallableValue(FailEdit));
	eastl::unique_ptr<FArdaCallableOwnedValue> Pending(new FArdaCallableOwnedValue{53, Destructions});
	EXPECT_FALSE(CallableOwned(FailEdit, eastl::move(Pending)));
	EXPECT_TRUE(Pending);
	EXPECT_TRUE(FailGraph.GetTopology().GetNodes().empty());
	EXPECT_EQ(FailEdit.Commit().mCode, Failure.mCode);
	ASSERT_TRUE(FailEdit.Cancel());
}

TEST(ArdaNodeResources, DeclaresOutputsTransactionallyAndIsolatesInlineParameters)
{
	FArdaDependencyGraph Graph;
	{
		FArdaGraphEdit Failed(Graph);
		EXPECT_FALSE(AutoOutput(Failed, {{}, 64, true}));
		EXPECT_TRUE(Graph.GetTopology().GetNodes().empty());
		EXPECT_FALSE(Failed.Commit());
	}
	FArdaDependencyResourceHandle Original;
	{
		FArdaGraphEdit Edit(Graph);
		FArdaAutoOutputParameters P;
		const auto A = AutoOutput(Edit, P, "prefilled");
		ASSERT_TRUE(A && !P.mOutput);
		P.mBytes = 128;
		const auto B = AutoOutput(Edit, P, "another");
		const auto D = AutoOutput(
		    Edit,
		    [](FArdaAutoOutputParameters& InlineP)
		    {
			    EXPECT_FALSE(InlineP.mOutput);
			    EXPECT_EQ(InlineP.mBytes, 64u);
			    InlineP.mBytes = 256;
		    },
		    "inline");
		ASSERT_TRUE(B && D);
		Original = A.GetBuffer("Result");
		EXPECT_NE(Original, B.GetBuffer("Result").GetHandle());
		EXPECT_EQ(Graph.FindResource(Original)->mBuffer.mByteSize, 64u);
		EXPECT_EQ(Graph.FindResource(B.GetBuffer("Result"))->mBuffer.mByteSize, 128u);
		EXPECT_EQ(Graph.FindResource(D.GetBuffer("Result"))->mBuffer.mByteSize, 256u);
		ASSERT_TRUE(Edit.Commit());
	}
	ASSERT_TRUE(Graph.Compile());
	EXPECT_FALSE(Graph.Execute().mStatus);
	FArdaGraphEdit TempEdit(Graph);
	const auto Temp = AutoOutput(TempEdit);
	ASSERT_TRUE(Temp);
	const auto Abandoned = Temp.GetBuffer("Result").GetHandle();
	ASSERT_TRUE(TempEdit.Cancel());
	EXPECT_EQ(Graph.FindResource(Abandoned), nullptr);
	EXPECT_NE(Graph.FindResource(Original), nullptr);

	// Inline initializer error propagation & closed edit guard
	uint32_t Calls = 0;
	auto FailInit = [&](FArdaAutoOutputParameters& P)
	{
		++Calls;
		P.mBytes = 128;
		return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Invalid initializer.");
	};
	FArdaGraphEdit Closed(Graph);
	ASSERT_TRUE(Closed.Cancel());
	EXPECT_FALSE(AutoOutput(Closed, FailInit));
	EXPECT_EQ(Calls, 0u);
	FArdaGraphEdit Fail(Graph);
	EXPECT_FALSE(AutoOutput(Fail, FailInit));
	EXPECT_FALSE(AutoOutput(Fail, FailInit));
	EXPECT_EQ(Calls, 1u);
	ASSERT_TRUE(Fail.Cancel());
}

// ================================
// Node Registration, Preparation & Instance Lifecycle Tests
// ================================

TEST_F(FArdaDependencyNodeTest, RegistrationCollisionsAndValidationGuardPreparation)
{
	auto& Registry = FArdaNodeRegistry::Get();
	ASSERT_TRUE(FArdaLifecycleNode::Register());
	const auto First = Registry.Find(FArdaLifecycleNode::GetMetadata().mName);
	ASSERT_TRUE(First && FArdaLifecycleNode::Register());
	EXPECT_EQ(First, Registry.Find(First->mName));
	EXPECT_EQ(First->mParameterType, &ArdaDependencyParameterType<FArdaNodeValueParameters>);
	EXPECT_NE(First->mPreparedParameterType, First->mParameterType);
	EXPECT_EQ(FArdaLifecycleNode::mPreparations, 0u);
	ASSERT_TRUE(Registry.Unregister(First->mName));

	// Collision rejected
	ASSERT_TRUE(FArdaNameCollisionNode::Register());
	EXPECT_EQ(FArdaLifecycleNode::Register().mCode, EArdaRHIResult::InvalidArgument);
	ASSERT_TRUE(Registry.Unregister(First->mName));

	// Closed edit & invalid parameter guard preparation
	FArdaDependencyGraph Graph;
	FArdaGraphEdit Closed(Graph);
	ASSERT_TRUE(Closed.Cancel());
	EXPECT_FALSE(Lifecycle(Closed, uint32_t{1}));
	EXPECT_EQ(Closed.GetStatus().mCode, EArdaRHIResult::InvalidState);
	FArdaGraphEdit Edit(Graph);
	EXPECT_FALSE(Lifecycle(Edit, uint32_t{0}));
	EXPECT_EQ(Edit.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
	EXPECT_EQ(FArdaLifecycleNode::mPreparations, 0u);
}

TEST_F(FArdaDependencyNodeTest, SharedPreparationIsolatedInstancesAndRetryableFailures)
{
	// Failure & null prepare are retryable
	FArdaDependencyGraph Graph;
	for (uint32_t Fail = 0; Fail < 2; ++Fail)
	{
		FArdaLifecycleNode::mbFailPrepare = Fail == 0;
		FArdaLifecycleNode::mbNullPrepare = Fail == 1;
		FArdaGraphEdit Edit(Graph);
		EXPECT_FALSE(Lifecycle(Edit, uint32_t{1}));
		EXPECT_EQ(Edit.GetStatus().mCode, Fail ? EArdaRHIResult::InvalidState : EArdaRHIResult::Unsupported);
		EXPECT_EQ(FArdaLifecycleNode::mLiveStates, 0u);
		ASSERT_TRUE(Edit.Cancel());
	}
	FArdaLifecycleNode::mbFailPrepare = FArdaLifecycleNode::mbNullPrepare = false;

	// Shared preparation across graphs, isolated mutable instances
	FArdaDependencyGraph First, Second;
	FArdaGraphEdit FirstEdit(First), SecondEdit(Second);
	const auto A = Lifecycle(FirstEdit, FArdaNodeValueParameters{uint32_t{10}}, "a");
	const auto B = Lifecycle(SecondEdit, FArdaNodeValueParameters{uint32_t{20}}, "b");
	const auto Named = FirstEdit.Invoke(FArdaLifecycleNode::GetMetadata().mName, FArdaNodeValueParameters{9});
	ASSERT_TRUE(A && B && Named);
	EXPECT_FALSE(FirstEdit.Invoke(FArdaLifecycleNode::GetMetadata().mName, int32_t{7}));
	EXPECT_EQ(FArdaLifecycleNode::mPreparations, 3u);
	EXPECT_EQ(FArdaLifecycleNode::mLiveStates, 1u);
	EXPECT_EQ(FArdaLifecycleNode::mLiveInstances, 0u);

	const auto& PA = First.GetTopology().TryGetNode(A.GetHandle())->mPayload;
	const auto& PB = Second.GetTopology().TryGetNode(B.GetHandle())->mPayload;
	for (uint32_t Fail = 0; Fail < 2; ++Fail)
	{
		FArdaLifecycleNode::mbFailInstance = Fail == 0;
		FArdaLifecycleNode::mbNullInstance = Fail == 1;
		EXPECT_FALSE(PA.mDefinition->mPrepare({}, PA.mSourceParameters));
		EXPECT_EQ(FArdaLifecycleNode::mLiveInstances, 0u);
	}
	FArdaLifecycleNode::mbFailInstance = FArdaLifecycleNode::mbNullInstance = false;

	FArdaDependencyExecutionContext Ctx;
	auto PrepA = PA.mDefinition->mPrepare({}, PA.mSourceParameters);
	auto PrepB = PB.mDefinition->mPrepare({}, PB.mSourceParameters);
	ASSERT_TRUE(PrepA && PrepB);
	EXPECT_EQ(FArdaLifecycleNode::mLiveInstances, 2u);
	EXPECT_EQ(PA.mDefinition->mRecord(Ctx, PrepA.mValue.get()).mMessage, "11");
	EXPECT_EQ(PA.mDefinition->mRecord(Ctx, PrepA.mValue.get()).mMessage, "12");
	EXPECT_EQ(PB.mDefinition->mRecord(Ctx, PrepB.mValue.get()).mMessage, "21");
	ASSERT_TRUE(FirstEdit.Cancel());
	PrepA.mValue.reset();
	EXPECT_EQ(FArdaLifecycleNode::mLiveStates, 1u);
	ASSERT_TRUE(SecondEdit.Cancel());
	PrepB.mValue.reset();
	EXPECT_EQ(FArdaLifecycleNode::mLiveStates, 0u);
	EXPECT_EQ(FArdaLifecycleNode::mLiveInstances, 0u);
}

TEST_F(FArdaDependencyNodeTest, OmittedNodeStateLivesUntilCachedRevisionInvalidated)
{
	FArdaDependencyGraph Graph;
	FArdaGraphNodeHandle Orig;
	{
		FArdaGraphEdit Edit(Graph);
		const auto Op = Lifecycle(Edit, FArdaNodeValueParameters{uint32_t{1}}, "original");
		ASSERT_TRUE(Op);
		Orig = Op.GetHandle();
		ASSERT_TRUE(Edit.Commit());
	}
	ASSERT_TRUE(Graph.Compile());
	EXPECT_FALSE(Graph.Execute().mStatus);
	{
		FArdaGraphEdit Canceled(Graph);
		EXPECT_TRUE(Graph.GetTopology().GetNodes().empty());
		ASSERT_TRUE(Canceled.Cancel());
		EXPECT_EQ(Graph.FindNode("original"), Orig);
	}
	{
		FArdaGraphEdit Empty(Graph);
		ASSERT_TRUE(Empty.Commit());
	}
	ASSERT_TRUE(Graph.Compile());
	EXPECT_EQ(FArdaLifecycleNode::mLiveStates, 1u);
	EXPECT_EQ(FArdaLifecycleNode::mLiveInstances, 1u);
	ASSERT_TRUE(Graph.InvalidatePersistentCache());
	EXPECT_EQ(FArdaLifecycleNode::mLiveStates, 0u);
	EXPECT_EQ(FArdaLifecycleNode::mLiveInstances, 0u);
}
}

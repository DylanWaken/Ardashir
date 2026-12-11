#include "ArdaDependencyGraph.h"
#include "Graph/DefaultNodes/ArdaGraphicsOperations.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Graph/Node/ArdaNodeParameters.h"

#include <gtest/gtest.h>
#include <type_traits>

namespace arda::node_parameter_tests
{
	// ================================
	// Declared Node & Shader Parameter Test Fixtures
	// ================================

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaDeclaredComputeParameters)
		ARDA_NODE_BUFFER(mSource, EArdaDependencyAccess::Read, EArdaRHIResourceState::ShaderResource)
		ARDA_NODE_BUFFER(mDestination, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCount, 7u)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaDeclaredComputeNode final
	    : TArdaNodeDefinition<FArdaDeclaredComputeNode, FArdaDeclaredComputeParameters>
	{
		inline static uint32_t mRecordedCount = 0;
		inline static FArdaDependencyResourceHandle mRecordedDestination;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.compute", 1};
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			mRecordedCount = P.mCount;
			mRecordedDestination = P.mDestination;
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaDeclaredComputeNode, DeclaredCompute);
	ARDA_DEFINE_GRAPH_NODE(FArdaDeclaredComputeNode, DeclaredCompute);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaDeclaredAttachments)
		ARDA_NODE_COLOR_TARGET(mRGB)
		ARDA_NODE_COLOR_TARGET(mNormal)
		ARDA_NODE_DEPTH_TARGET(mDepth, EArdaDependencyAccess::ReadWrite)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaDeclaredAttachmentNode final
	    : TArdaNodeDefinition<FArdaDeclaredAttachmentNode, FArdaDeclaredAttachments, EArdaNodeType::Graphics>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.attachments", 1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
		{
			FArdaDependencyNodeDesc D;
			D.mbSideEffect = true;
			D.mEstimatedCost = 23;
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

	ARDA_DECLARE_GRAPH_NODE(FArdaDeclaredAttachmentNode, DeclaredAttachments);
	ARDA_DEFINE_GRAPH_NODE(FArdaDeclaredAttachmentNode, DeclaredAttachments);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaReadOnlyDepthParameters)
		ARDA_NODE_DEPTH_TARGET(mDepth, EArdaDependencyAccess::Read)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaDepthInitParameters)
		ARDA_NODE_TEXTURE(mDepth, EArdaDependencyAccess::Write, EArdaRHIResourceState::DepthWrite)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaDepthInitNode final
	    : TArdaNodeDefinition<FArdaDepthInitNode, FArdaDepthInitParameters, EArdaNodeType::Graphics>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.depth-init", 1};
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaParameters&,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaDepthInitNode, DeclaredDepthInit);
	ARDA_DEFINE_GRAPH_NODE(FArdaDepthInitNode, DeclaredDepthInit);

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaContractShaderParameters)
		ARDA_SHADER_BUFFER_SRV(mInput, 0, 0, EArdaRHIShaderStage::Compute)
		ARDA_SHADER_BUFFER_UAV(mOutput, 0, 0, EArdaRHIShaderStage::Compute)
		ARDA_SHADER_BUFFER_UAV_ACCESS(mUpdates,
		    1,
		    0,
		    EArdaRHIShaderStage::Compute,
		    EArdaShaderResourceAccess::ReadWrite)
		ARDA_SHADER_TEXTURE_UAV_ACCESS(mImageUpdates,
		    2,
		    0,
		    EArdaRHIShaderStage::Compute,
		    EArdaShaderResourceAccess::ReadWrite)
		ARDA_SHADER_TEXTURE_SRV(mTexture, 1, 0, EArdaRHIShaderStage::Compute)
		ARDA_SHADER_ACCELERATION_STRUCTURE(mScene, 2, 0, EArdaRHIShaderStage::Compute)
		ARDA_SHADER_SAMPLER(mSampler, 0, 0, EArdaRHIShaderStage::Compute)
		ARDA_SHADER_CONSTANT_BUFFER(mConstants, 0, 0, EArdaRHIShaderStage::Compute)
		ARDA_SHADER_PARAMETER_VALUE(uint32_t, mCount)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaArrayShaderParameters)
		ARDA_SHADER_BUFFER_SRV_ARRAY(mBuffers, 0, 0, 2, EArdaRHIShaderStage::Compute)
		ARDA_SHADER_TEXTURE_SRV_ARRAY(mTextures, 2, 0, 2, EArdaRHIShaderStage::Compute)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaValidShaderMappingParameters)
		ARDA_NODE_SHADER_BUFFER(mInput, FArdaContractShaderParameters, mInput)
		ARDA_NODE_SHADER_BUFFER_ACCESS(mOutput,
		    FArdaContractShaderParameters,
		    mOutput,
		    EArdaDependencyAccess::ReadWrite)
		ARDA_NODE_SHADER_TEXTURE(mTexture, FArdaContractShaderParameters, mTexture)
		ARDA_NODE_SHADER_ACCELERATION_STRUCTURE(mScene, FArdaContractShaderParameters, mScene)
		ARDA_NODE_SHADER_BUFFER(mConstants, FArdaContractShaderParameters, mConstants)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaInheritedReadWriteParameters)
		ARDA_NODE_SHADER_BUFFER(mBuffer, FArdaContractShaderParameters, mUpdates)
		ARDA_NODE_SHADER_TEXTURE(mTexture, FArdaContractShaderParameters, mImageUpdates)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaArrayParameters)
		ARDA_NODE_SHADER_BUFFER_ARRAY(mSources, FArdaArrayShaderParameters, mBuffers, 2, EArdaDependencyAccess::Read)
		ARDA_NODE_SHADER_TEXTURE_ARRAY(mImages, FArdaArrayShaderParameters, mTextures, 2, EArdaDependencyAccess::Read)
	ARDA_END_NODE_PARAMETER_STRUCT()

	FArdaRHIViewDesc RestrictedBufferView()
	{
		FArdaRHIViewDesc V;
		V.mBufferRange = {16, 32};
		return V;
	}

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaSlotParameters)
		ARDA_NODE_SHADER_BUFFER_BINDING(mFirst,
		    FArdaArrayShaderParameters,
		    mBuffers,
		    "first",
		    EArdaDependencyAccess::Read,
		    1,
		    RestrictedBufferView())
		ARDA_NODE_SHADER_BUFFER_BINDING(mSecond,
		    FArdaArrayShaderParameters,
		    mBuffers,
		    "second",
		    EArdaDependencyAccess::Read,
		    0,
		    FArdaRHIViewDesc{})
	ARDA_END_NODE_PARAMETER_STRUCT()

	// Invalid shader-mapping schemas
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadKindBufTex)
		ARDA_NODE_SHADER_BUFFER(mR, FArdaContractShaderParameters, mTexture)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadKindTexBuf)
		ARDA_NODE_SHADER_TEXTURE(mR, FArdaContractShaderParameters, mInput)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadKindBufAS)
		ARDA_NODE_SHADER_BUFFER(mR, FArdaContractShaderParameters, mScene)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadKindASBuf)
		ARDA_NODE_SHADER_ACCELERATION_STRUCTURE(mR, FArdaContractShaderParameters, mInput)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadKindSampler)
		ARDA_NODE_SHADER_BUFFER(mR, FArdaContractShaderParameters, mSampler)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadKindValue)
		ARDA_NODE_SHADER_BUFFER(mR, FArdaContractShaderParameters, mCount)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadMissingMember)
		ARDA_NODE_SHADER_BUFFER(mR, FArdaContractShaderParameters, mMissing)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadSrvWrite)
		ARDA_NODE_SHADER_BUFFER_ACCESS(mR, FArdaContractShaderParameters, mInput, EArdaDependencyAccess::Write)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadTexSrvRW)
		ARDA_NODE_SHADER_TEXTURE_ACCESS(mR, FArdaContractShaderParameters, mTexture, EArdaDependencyAccess::ReadWrite)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadNarrowBuf)
		ARDA_NODE_SHADER_BUFFER_ACCESS(mR, FArdaContractShaderParameters, mUpdates, EArdaDependencyAccess::Write)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadNarrowTex)
		ARDA_NODE_SHADER_TEXTURE_ACCESS(mR, FArdaContractShaderParameters, mImageUpdates, EArdaDependencyAccess::Read)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadArrOverflow)
		ARDA_NODE_SHADER_BUFFER_ARRAY(mR, FArdaArrayShaderParameters, mBuffers, 3, EArdaDependencyAccess::Read)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadElemOverflow)
		ARDA_NODE_SHADER_BUFFER_BINDING(mR,
		    FArdaArrayShaderParameters,
		    mBuffers,
		    "default",
		    EArdaDependencyAccess::Read,
		    2,
		    FArdaRHIViewDesc{})
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadDuplicateMap)
		ARDA_NODE_SHADER_BUFFER(mA, FArdaContractShaderParameters, mInput)
		ARDA_NODE_SHADER_BUFFER(mB, FArdaContractShaderParameters, mInput)
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBadOverlapArr)
		ARDA_NODE_SHADER_BUFFER_ARRAY(mA, FArdaArrayShaderParameters, mBuffers, 2, EArdaDependencyAccess::Read)
		ARDA_NODE_SHADER_BUFFER_BINDING(mB,
		    FArdaArrayShaderParameters,
		    mBuffers,
		    "default",
		    EArdaDependencyAccess::Read,
		    1,
		    FArdaRHIViewDesc{})
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaGoodSepArr)
		ARDA_NODE_SHADER_BUFFER_BINDING(mB,
		    FArdaArrayShaderParameters,
		    mBuffers,
		    "default",
		    EArdaDependencyAccess::Read,
		    1,
		    FArdaRHIViewDesc{})
		ARDA_NODE_SHADER_BUFFER_BINDING(mA,
		    FArdaArrayShaderParameters,
		    mBuffers,
		    "default",
		    EArdaDependencyAccess::Read,
		    0,
		    FArdaRHIViewDesc{})
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaGoodDiffSlots)
		ARDA_NODE_SHADER_BUFFER_BINDING(mA,
		    FArdaContractShaderParameters,
		    mInput,
		    "first",
		    EArdaDependencyAccess::Read,
		    0,
		    FArdaRHIViewDesc{})
		ARDA_NODE_SHADER_BUFFER_BINDING(mB,
		    FArdaContractShaderParameters,
		    mInput,
		    "second",
		    EArdaDependencyAccess::Read,
		    0,
		    FArdaRHIViewDesc{})
	ARDA_END_NODE_PARAMETER_STRUCT()
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaDuplicateDepthParams)
		ARDA_NODE_DEPTH_TARGET(mA, EArdaDependencyAccess::Read)
		ARDA_NODE_DEPTH_TARGET(mB, EArdaDependencyAccess::Read)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaInvalidShaderMappingNode final : TArdaNodeDefinition<FArdaInvalidShaderMappingNode, FArdaBadKindBufTex>
	{
		inline static uint32_t mPrepareCount = 0;

		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.invalid-shader-map", 1};
		}

		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef)
		{
			++mPrepareCount;
			return {eastl::make_shared<FArdaState>(), {}};
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaParameters&,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaInvalidShaderMappingNode, InvalidShaderMapping);
	ARDA_DEFINE_GRAPH_NODE(FArdaInvalidShaderMappingNode, InvalidShaderMapping);

	// Stage & complex key parameter nodes
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaDeclaredVertexParams)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCount, 3u)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaDeclaredVertexNode final
	    : TArdaNodeDefinition<FArdaDeclaredVertexNode, FArdaDeclaredVertexParams, EArdaNodeType::Vertex>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.vertex", 1};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaDeclaredVertexNode, DeclaredVertices);
	ARDA_DEFINE_GRAPH_NODE(FArdaDeclaredVertexNode, DeclaredVertices);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaDeclaredPixelParams)
		ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mFragments)
		ARDA_NODE_COLOR_TARGET(mColor)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaDeclaredPixelNode final
	    : TArdaNodeDefinition<FArdaDeclaredPixelNode, FArdaDeclaredPixelParams, EArdaNodeType::Pixel>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.pixel", 1};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaDeclaredPixelNode, DeclaredPixels);
	ARDA_DEFINE_GRAPH_NODE(FArdaDeclaredPixelNode, DeclaredPixels);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaDupStageParams)
		ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mA)
		ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mB)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaDupStageNode final : TArdaNodeDefinition<FArdaDupStageNode, FArdaDupStageParams, EArdaNodeType::Pixel>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.invalid-stage", 1};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaDupStageNode, DeclaredInvalidStage);
	ARDA_DEFINE_GRAPH_NODE(FArdaDupStageNode, DeclaredInvalidStage);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaNonStageInputParams)
		ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mFragments)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaNonStageInputNode final : TArdaNodeDefinition<FArdaNonStageInputNode, FArdaNonStageInputParams>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.invalid-compute-stage", 1};
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaParameters&,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaNonStageInputNode, DeclaredInvalidComputeStage);
	ARDA_DEFINE_GRAPH_NODE(FArdaNonStageInputNode, DeclaredInvalidComputeStage);

	struct FArdaComplexSetting
	{
		float mScale = 1;
		uint32_t mIterations = 2;
	};

	struct FArdaResourceWithOffset
	{
		FArdaDependencyResourceHandle mResource;
		uint64_t mOffset = 0;

		operator FArdaDependencyResourceHandle() const
		{
			return mResource;
		}
	};

	struct FArdaStageWithPayload : FArdaGraphStageValue
	{
		uint32_t mPayload = 0;
	};
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaComplexParams)
		ARDA_NODE_PARAMETER(FArdaComplexSetting, mSettings)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaComplexParamNode final
	    : TArdaNodeDefinition<FArdaComplexParamNode, FArdaComplexParams, EArdaNodeType::Synchronization>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.complex", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			return FArdaDependencyKeyBuilder{}.Value(P.mSettings.mScale).Value(P.mSettings.mIterations).Build();
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaComplexParamNode, DeclaredComplex);
	ARDA_DEFINE_GRAPH_NODE(FArdaComplexParamNode, DeclaredComplex);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaDeclaredMissParams)
		ARDA_NODE_PARAMETER(uint32_t, mIdentity)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaDeclaredMissNode final
	    : TArdaNodeDefinition<FArdaDeclaredMissNode, FArdaDeclaredMissParams, EArdaNodeType::RayMiss>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.ray-miss", 1};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaDeclaredMissNode, DeclaredMiss);
	ARDA_DEFINE_GRAPH_NODE(FArdaDeclaredMissNode, DeclaredMiss);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaDeclaredRayGenParams)
		ARDA_NODE_STAGE_INPUTS(FArdaGraphRayShader, mProviders)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaDeclaredRayGenNode final
	    : TArdaNodeDefinition<FArdaDeclaredRayGenNode, FArdaDeclaredRayGenParams, EArdaNodeType::RayGeneration>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.node-parameters.ray-gen", 1};
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaParameters&,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaDeclaredRayGenNode, DeclaredRayGen);
	ARDA_DEFINE_GRAPH_NODE(FArdaDeclaredRayGenNode, DeclaredRayGen);

	// Node-array parameterized template node
	// clang-format off
	template <EArdaNodeType Type>
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(TArdaArrayParameters)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mValue, 1)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint16_t, mScale, 3)
	ARDA_END_NODE_PARAMETER_STRUCT()
    // clang-format on

    template <EArdaNodeType Type>
    struct TArdaArrayNode final : TArdaNodeDefinition<TArdaArrayNode<Type>, TArdaArrayParameters<Type>, Type>
{
	using FArdaParameters = TArdaArrayParameters<Type>;
	using FArdaState = FArdaEmptyDependencyNodeState;
	using FArdaInstanceState = FArdaEmptyDependencyNodeState;

	static FArdaDependencyNodeMetadata GetMetadata()
	{
		return {eastl::string("test.node-array.") + eastl::to_string(uint32_t(Type)), 1};
	}

	static FArdaRHIStatus Validate(const FArdaParameters& P)
	{
		return P.mValue ? FArdaRHIStatus{} : FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Value nonzero.");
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

using FArdaArrayNode = TArdaArrayNode<EArdaNodeType::Synchronization>;
using FArdaArrayNodeParams = FArdaArrayNode::FArdaParameters;

static_assert(std::is_aggregate_v<FArdaDeclaredComputeParameters>);
static_assert(FArdaDeclaredComputeParameters::SupportsNodeParameterKey());
static_assert(!FArdaComplexParams::SupportsNodeParameterKey());
static_assert(!TArdaNodeParameterKey<FArdaResourceWithOffset>::mSupported);
static_assert(!TArdaNodeParameterKey<FArdaStageWithPayload>::mSupported);
static_assert(std::is_invocable_v<FArdaArrayNode, FArdaGraphEdit&, TArdaNodeArray<uint32_t>, uint16_t>);
static_assert(std::is_invocable_v<FArdaArrayNode, FArdaGraphEdit&, uint32_t, TArdaNodeArray<uint16_t>>);
static_assert(std::is_invocable_v<FArdaArrayNode, FArdaGraphEdit&, TArdaNodeArray<FArdaArrayNodeParams>>);
static_assert(!std::is_invocable_v<FArdaArrayNode, FArdaGraphEdit&, TArdaNodeArray<double>>);
static_assert(!std::is_invocable_v<FArdaArrayNode, FArdaGraphEdit&, uint32_t, TArdaNodeArray<uint32_t>>);
static_assert(
    !std::is_invocable_v<FArdaRasterizeNode, FArdaGraphEdit&, TArdaNodeArray<FArdaGraphFragments>, FArdaRasterConfig>);
static_assert(std::is_same_v<decltype(TArdaArrayNode<EArdaNodeType::Vertex>::Invoke(std::declval<FArdaGraphEdit&>(),
                                 std::declval<TArdaNodeArray<uint32_t>>())),
    TArdaNodeArray<FArdaGraphVertices>>);
static_assert(std::is_same_v<decltype(TArdaArrayNode<EArdaNodeType::RayMiss>::Invoke(std::declval<FArdaGraphEdit&>(),
                                 std::declval<TArdaNodeArray<uint32_t>>())),
    TArdaNodeArray<FArdaGraphRayShader>>);
static_assert(std::is_same_v<
    decltype(UploadBuffer(std::declval<FArdaGraphEdit&>(), FArdaDependencyResourceHandle{}, eastl::vector<uint8_t>{})),
    FArdaGraphOperation>);

FArdaRHIBufferDesc MakeBufDesc()
{
	FArdaRHIBufferDesc D;
	D.mByteSize = 64;
	D.mStructureStride = 4;
	return D;
}

FArdaRHITextureDesc MakeTexDesc(EArdaRHIFormat Fmt = EArdaRHIFormat::RGBA8UNorm)
{
	FArdaRHITextureDesc D;
	D.mWidth = D.mHeight = 4;
	D.mFormat = Fmt;
	return D;
}

template <EArdaNodeType Type>
void CheckDomainArrays()
{
	FArdaDependencyGraph Graph;
	FArdaGraphEdit Edit(Graph);
	const auto Pos = TArdaArrayNode<Type>{}(Edit, TArdaNodeArray<uint32_t>{7, 11});
	const auto Struct =
	    TArdaArrayNode<Type>::Invoke(Edit, TArdaNodeArray<TArdaArrayParameters<Type>>{{13, 2}, {17, 3}});
	ASSERT_TRUE(Edit.GetStatus() && Pos.size() == 2u && Struct.size() == 2u);
	EXPECT_TRUE(Pos[0] && Pos[1] && Struct[0] && Struct[1]);
}

// ================================
// Node Parameter Metadata, Keys & Usage Deduction Tests
// ================================

TEST(ArdaNodeParameters, DependenciesFreezingUsageDeductionAndFrameReuse)
{
	FArdaDependencyGraph Graph;
	FArdaGraphEdit Edit(Graph);
	const auto Src = AllocateBuffer(Edit, MakeBufDesc());
	const auto Dst = AllocateBuffer(Edit, MakeBufDesc());
	ASSERT_TRUE(Upload(Edit, Src, eastl::vector<uint8_t>(64, 0)));
	const auto Structured = DeclaredCompute(Edit, FArdaDeclaredComputeParameters{Src, Dst});
	const auto Positional = DeclaredCompute(Edit, Src, Dst);
	ASSERT_TRUE(Structured && Positional);
	const auto& First = Graph.GetTopology().TryGetNode(Structured.GetHandle())->mPayload;
	const auto& Second = Graph.GetTopology().TryGetNode(Positional.GetHandle())->mPayload;
	EXPECT_EQ(First.mCanonicalKey, Second.mCanonicalKey);
	const auto& Desc = Graph.GetNodeDescription(First.mHandle);
	ASSERT_EQ(Desc.mAccesses.size(), 2u);
	EXPECT_EQ(Desc.mAccesses[0].mState, EArdaRHIResourceState::ShaderResource);
	EXPECT_EQ(Desc.mAccesses[1].mState, EArdaRHIResourceState::UnorderedAccess);
	FArdaDependencyExecutionContext Ctx;
	const auto Prepared = Second.mDefinition->mPrepare(Graph.GetDevice(), Second.mSourceParameters);
	ASSERT_TRUE(Prepared);
	ASSERT_TRUE(Second.mDefinition->mRecord(Ctx, Prepared.mValue.get()));
	EXPECT_EQ(FArdaDeclaredComputeNode::mRecordedCount, 7u);
	EXPECT_EQ(FArdaDeclaredComputeNode::mRecordedDestination, Dst.GetHandle());
	Edit.Keep(Dst);
	ASSERT_TRUE(Edit.Commit() && Graph.Compile());
	EXPECT_EQ(Graph.FindResource(Src)->mBuffer.mUsage, EArdaRHIBufferUsage::ShaderResource);
	EXPECT_EQ(Graph.FindResource(Dst)->mBuffer.mUsage, EArdaRHIBufferUsage::UnorderedAccess);

	// Insufficient explicit usage is rejected
	FArdaDependencyGraph BadGraph;
	FArdaGraphEdit BadEdit(BadGraph);
	auto BadDesc = MakeBufDesc();
	BadDesc.mUsage = EArdaRHIBufferUsage::ShaderResource;
	const auto BadSrc = AllocateBuffer(BadEdit, MakeBufDesc());
	const auto BadDst = AllocateBuffer(BadEdit, BadDesc);
	ASSERT_TRUE(Upload(BadEdit, BadSrc, eastl::vector<uint8_t>(64, 0)));
	ASSERT_TRUE(DeclaredCompute(BadEdit, BadSrc, BadDst));
	BadEdit.Keep(BadDst);
	ASSERT_TRUE(BadEdit.Commit());
	EXPECT_NE(BadGraph.Compile().mMessage.find("Explicit usage"), eastl::string::npos);

	// Fresh-frame generated keys trigger persistent cache hits until a value changes
	FArdaDependencyGraph FrameGraph;
	auto BuildFrame = [&](uint32_t Count)
	{
		FArdaGraphEdit E(FrameGraph);
		const auto S = AllocateBuffer(E, MakeBufDesc());
		const auto D = AllocateBuffer(E, MakeBufDesc());
		if (!Upload(E, S, eastl::vector<uint8_t>(64, 0)) || !DeclaredCompute(E, S, D, Count))
		{
			return E.GetStatus();
		}
		E.Keep(D);
		return E.Commit();
	};
	ASSERT_TRUE(BuildFrame(7) && FrameGraph.Compile());
	EXPECT_FALSE(FrameGraph.Execute().mStatus);
	ASSERT_TRUE(BuildFrame(7) && FrameGraph.Compile());
	EXPECT_EQ(FrameGraph.GetRevisionStats().mCompileCount, 1u);
	EXPECT_EQ(FrameGraph.GetRevisionStats().mCacheHitCount, 1u);
	EXPECT_FALSE(FrameGraph.Execute().mStatus);
	ASSERT_TRUE(BuildFrame(8) && FrameGraph.Compile());
	EXPECT_EQ(FrameGraph.GetRevisionStats().mCompileCount, 2u);
}

TEST(ArdaNodeParameters, AttachmentsStageInputsRayInputsAndComplexKeys)
{
	FArdaDependencyGraph Graph;
	FArdaGraphEdit Edit(Graph);
	const auto RGB = AllocateTexture(Edit, MakeTexDesc());
	const auto Normal = AllocateTexture(Edit, MakeTexDesc());
	const auto Depth = AllocateTexture(Edit, MakeTexDesc(EArdaRHIFormat::D32));
	ASSERT_TRUE(DeclaredDepthInit(Edit, Depth));
	const auto Att = DeclaredAttachments(Edit, RGB, Normal, Depth);
	ASSERT_TRUE(Att);
	const auto& AttDesc = Graph.GetNodeDescription(Att.GetHandle());
	EXPECT_TRUE(AttDesc.mbSideEffect && AttDesc.mEstimatedCost == 23u);
	ASSERT_EQ(AttDesc.mColorTargets.size(), 2u);
	EXPECT_EQ(AttDesc.mDepthTarget, Depth.GetHandle());
	EXPECT_EQ(AttDesc.mAccesses[2].mState, EArdaRHIResourceState::DepthWrite);

	// Read-only depth & conflicting manual depth
	const auto ManualDepth = AllocateTexture(Edit, MakeTexDesc(EArdaRHIFormat::D32));
	FArdaDependencyNodeDesc RoDesc;
	ASSERT_TRUE(FArdaReadOnlyDepthParameters::GetNodeParameterMetadata().Apply({Depth}, RoDesc));
	EXPECT_EQ(RoDesc.mAccesses[0].mState, EArdaRHIResourceState::DepthRead);
	FArdaDependencyNodeDesc ConflictDesc;
	ConflictDesc.mDepthTarget = ManualDepth;
	ConflictDesc.mEstimatedCost = 17;
	EXPECT_FALSE(FArdaReadOnlyDepthParameters::GetNodeParameterMetadata().Apply({Depth}, ConflictDesc));
	EXPECT_EQ(ConflictDesc.mDepthTarget, ManualDepth.GetHandle());
	EXPECT_EQ(ConflictDesc.mEstimatedCost, 17u);
	EXPECT_TRUE(ConflictDesc.mAccesses.empty());

	// Graphics stage & ray stage input preservation
	const auto Verts = DeclaredVertices(Edit);
	FArdaRasterConfig RConfig;
	RConfig.mViewport = {0, 4, 0, 4, 0, 1};
	const auto Frags = Rasterize(Edit, Verts, RConfig);
	const auto Pixels = DeclaredPixels(Edit, Frags, RGB);
	ASSERT_TRUE(Verts && Frags && Pixels);
	EXPECT_EQ(Graph.GetNodeDescription(Pixels.GetProducer()).mGraphicsInput.GetProducer(), Frags.GetProducer());

	const auto M1 = DeclaredMiss(Edit, 1u);
	const auto M2 = DeclaredMiss(Edit, 2u);
	const auto RG1 = DeclaredRayGen(Edit, FArdaDeclaredRayGenParams{{M1, M2}});
	const auto RG2 = DeclaredRayGen(Edit, FArdaDeclaredRayGenParams{{M2, M1}});
	ASSERT_TRUE(RG1 && RG2);
	EXPECT_NE(Graph.GetTopology().TryGetNode(RG1.GetHandle())->mPayload.mCanonicalKey,
	    Graph.GetTopology().TryGetNode(RG2.GetHandle())->mPayload.mCanonicalKey);

	// Complex custom key
	const auto C1 = DeclaredComplex(Edit, FArdaComplexSetting{2.0f, 5});
	const auto C2 = DeclaredComplex(Edit, FArdaComplexParams{{2.0f, 5}});
	const auto C3 = DeclaredComplex(Edit, FArdaComplexSetting{2.0f, 6});
	ASSERT_TRUE(C1 && C2 && C3);
	EXPECT_EQ(Graph.GetTopology().TryGetNode(C1.GetHandle())->mPayload.mCanonicalKey,
	    Graph.GetTopology().TryGetNode(C2.GetHandle())->mPayload.mCanonicalKey);
	EXPECT_NE(Graph.GetTopology().TryGetNode(C1.GetHandle())->mPayload.mCanonicalKey,
	    Graph.GetTopology().TryGetNode(C3.GetHandle())->mPayload.mCanonicalKey);

	// Ambiguous depth, duplicate stage, and compute stage inputs are rejected
	EXPECT_FALSE(FArdaDuplicateDepthParams::GetNodeParameterMetadata().GetStatus());
	FArdaDependencyGraph BadGraph;
	FArdaGraphEdit BadEdit(BadGraph);
	EXPECT_FALSE(DeclaredInvalidStage(BadEdit));
	EXPECT_EQ(BadEdit.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
	ASSERT_TRUE(BadEdit.Cancel());
	FArdaGraphEdit BadEdit2(BadGraph);
	EXPECT_FALSE(DeclaredInvalidComputeStage(BadEdit2));
	EXPECT_EQ(BadEdit2.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
}

// ================================
// Shader Parameter Mapping Contracts
// ================================

TEST(ArdaNodeParameterContracts, ValidatesKindsAccessBoundsSlotsAndErrors)
{
	ASSERT_TRUE(FArdaContractShaderParameters::GetStaticMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadKindBufTex::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadKindTexBuf::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadKindBufAS::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadKindASBuf::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadKindSampler::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadKindValue::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadMissingMember::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadSrvWrite::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadTexSrvRW::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadNarrowBuf::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadNarrowTex::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadArrOverflow::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadElemOverflow::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadDuplicateMap::GetNodeParameterMetadata().GetStatus());
	EXPECT_FALSE(FArdaBadOverlapArr::GetNodeParameterMetadata().GetStatus());
	EXPECT_TRUE(FArdaGoodSepArr::GetNodeParameterMetadata().GetStatus());
	EXPECT_TRUE(FArdaGoodDiffSlots::GetNodeParameterMetadata().GetStatus());

	// Valid default/ReadWrite shader mapping + empty-slot merge + arrays + pipeline slots
	FArdaDependencyNodeDesc ValidDesc;
	ValidDesc.BindShader<FArdaContractShaderParameters>({}, "");
	ASSERT_TRUE(FArdaValidShaderMappingParameters::GetNodeParameterMetadata().Apply({}, ValidDesc));
	ASSERT_EQ(ValidDesc.mShaderBindings.size(), 1u);
	ASSERT_EQ(ValidDesc.mShaderBindings[0].mResources.size(), 5u);
	EXPECT_EQ(ValidDesc.mShaderBindings[0].mResources[0].mAccess, EArdaDependencyAccess::Read);
	EXPECT_EQ(ValidDesc.mShaderBindings[0].mResources[1].mAccess, EArdaDependencyAccess::ReadWrite);

	FArdaDependencyNodeDesc InheritedDesc;
	ASSERT_TRUE(FArdaInheritedReadWriteParameters::GetNodeParameterMetadata().Apply({}, InheritedDesc));
	EXPECT_EQ(InheritedDesc.mShaderBindings[0].mResources[0].mAccess, EArdaDependencyAccess::ReadWrite);
	EXPECT_EQ(InheritedDesc.mShaderBindings[0].mResources[1].mAccess, EArdaDependencyAccess::ReadWrite);

	FArdaDependencyGraph Graph;
	FArdaGraphEdit Edit(Graph);
	const auto B0 = AllocateBuffer(Edit, MakeBufDesc());
	const auto B1 = AllocateBuffer(Edit, MakeBufDesc());
	const auto T0 = AllocateTexture(Edit, MakeTexDesc());
	const auto T1 = AllocateTexture(Edit, MakeTexDesc());
	FArdaArrayParameters ArrP{{B0, B1}, {T0, T1}};
	FArdaDependencyNodeDesc ArrDesc;
	ASSERT_TRUE(FArdaArrayParameters::GetNodeParameterMetadata().Apply(ArrP, ArrDesc));
	ASSERT_EQ(ArrDesc.mShaderBindings[0].mResources.size(), 4u);
	EXPECT_EQ(ArrDesc.mShaderBindings[0].mResources[1].mArrayElement, 1u);
	const auto OrigKey = FArdaArrayParameters::GetNodeParameterKey(ArrP);
	ArrP.mSources[1] = B0;
	EXPECT_NE(OrigKey, FArdaArrayParameters::GetNodeParameterKey(ArrP));

	FArdaDependencyNodeDesc SlotDesc;
	ASSERT_TRUE(FArdaSlotParameters::GetNodeParameterMetadata().Apply({B0, B0}, SlotDesc));
	ASSERT_EQ(SlotDesc.mShaderBindings.size(), 2u);
	EXPECT_EQ(SlotDesc.mShaderBindings[0].mPipelineSlot, "first");
	EXPECT_EQ(SlotDesc.mShaderBindings[0].mResources[0].mArrayElement, 1u);
	EXPECT_EQ(SlotDesc.mShaderBindings[0].mResources[0].mView.mBufferRange.mByteOffset, 16u);
	EXPECT_EQ(SlotDesc.mShaderBindings[1].mPipelineSlot, "second");

	// Rejected schema leaves custom desc untouched & rejects before Prepare
	FArdaDependencyNodeDesc KeptDesc;
	KeptDesc.mbSideEffect = true;
	KeptDesc.mEstimatedCost = 37;
	KeptDesc.BindShader<FArdaContractShaderParameters>({}, "retained");
	EXPECT_FALSE(FArdaBadKindBufTex::GetNodeParameterMetadata().Apply({}, KeptDesc));
	EXPECT_EQ(KeptDesc.mEstimatedCost, 37u);
	EXPECT_TRUE(KeptDesc.mShaderBindings[0].mResources.empty());

	FArdaDependencyNodeDesc DupCustom;
	DupCustom.BindShader<FArdaContractShaderParameters>({{"mInput", FArdaDependencyResourceHandle{}}});
	EXPECT_FALSE(FArdaValidShaderMappingParameters::GetNodeParameterMetadata().Apply({}, DupCustom));

	FArdaInvalidShaderMappingNode::mPrepareCount = 0;
	FArdaDependencyGraph RejectGraph;
	FArdaGraphEdit RejectEdit(RejectGraph);
	EXPECT_FALSE(InvalidShaderMapping(RejectEdit, FArdaGraphBuffer{}));
	EXPECT_EQ(FArdaInvalidShaderMappingNode::mPrepareCount, 0u);
}

// ================================
// Node Array Zipping, Broadcasting & Scale Tests
// ================================

TEST(ArdaNodeArray, ZipBroadcastStructuredEmptyErrorAndAllDomains)
{
	FArdaDependencyGraph Graph;
	FArdaGraphEdit Edit(Graph);
	TArdaNodeArray<uint32_t> Values{7, 11, 19};
	TArdaNodeArray<uint16_t> Scales{2, 3, 5};
	const auto Zipped = FArdaArrayNode{}(Edit, Values, Scales);
	const auto BFirst = FArdaArrayNode::Invoke(Edit, uint32_t{23}, Scales);
	const auto BLast = Edit.Invoke<FArdaArrayNode>(Values, uint16_t{7});
	const auto Defs = FArdaArrayNode{}(Edit, Values);
	ASSERT_TRUE(
	    Edit.GetStatus() && Zipped.size() == 3u && BFirst.size() == 3u && BLast.size() == 3u && Defs.size() == 3u);
	for (size_t I = 0; I < 3; ++I)
	{
		const auto& N = Edit.GetGraph().GetTopology().TryGetNode(Zipped[I].GetHandle())->mPayload;
		ASSERT_TRUE(N.mArrayInvocation && N.mArrayInvocation->mLaneCount == 3u && N.mArrayLane == I);
		EXPECT_EQ(N.mCanonicalKey, FArdaArrayNode::GetCanonicalKey({Values[I], Scales[I]}));
	}
	Values[0] = 91;
	EXPECT_EQ(Edit.GetGraph().GetTopology().TryGetNode(Zipped[0].GetHandle())->mPayload.mCanonicalKey,
	    FArdaArrayNode::GetCanonicalKey({7, 2}));

	// Structured arrays & named registration
	TArdaNodeArray<FArdaArrayNodeParams> StructP{{7, 2}, {11, 5}};
	const auto Named = FArdaArrayNode::Invoke(Edit, StructP, eastl::string("NamedArray"));
	const auto Reg = Edit.Invoke(FArdaArrayNode::GetMetadata().mName, StructP);
	ASSERT_EQ(Named.size(), 2u);
	ASSERT_EQ(Reg.size(), 2u);
	EXPECT_EQ(Edit.GetGraph().FindNode("NamedArray[0]"), Named[0].GetHandle());
	EXPECT_EQ(Edit.GetGraph().FindNode("NamedArray[1]"), Named[1].GetHandle());
	ASSERT_TRUE(Edit.Commit() && Graph.Compile());
	EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder.size(), 16u);

	// Empty no-ops, mismatched lengths, and failed lanes
	for (bool bEmpty : {false, true})
	{
		FArdaDependencyGraph EG;
		FArdaGraphEdit EE(EG);
		EXPECT_TRUE(FArdaArrayNode{}(EE, TArdaNodeArray<uint32_t>{}, uint16_t{3}).empty());
		EXPECT_TRUE(FArdaArrayNode{}(EE, TArdaNodeArray<FArdaArrayNodeParams>{}).empty());
		ASSERT_TRUE(EE.GetStatus());
		auto V = bEmpty ? TArdaNodeArray<uint32_t>{} : TArdaNodeArray<uint32_t>{1, 2};
		EXPECT_TRUE(FArdaArrayNode{}(EE, V, TArdaNodeArray<uint16_t>{3}).empty());
		EXPECT_EQ(EE.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_FALSE(EE.Commit());
	}
	FArdaDependencyGraph FG;
	FArdaGraphEdit FE(FG);
	EXPECT_TRUE(FArdaArrayNode{}(FE, TArdaNodeArray<uint32_t>{1, 0, 3}).empty());
	EXPECT_FALSE(FE.Commit());
	ASSERT_TRUE(FE.Cancel());
	EXPECT_TRUE(FG.GetTopology().GetNodes().empty());

	// All domains + vertex/raster/resource chaining + 100k lanes
	CheckDomainArrays<EArdaNodeType::Compute>();
	CheckDomainArrays<EArdaNodeType::Copy>();
	CheckDomainArrays<EArdaNodeType::Synchronization>();
	CheckDomainArrays<EArdaNodeType::Graphics>();
	CheckDomainArrays<EArdaNodeType::Meshlet>();
	CheckDomainArrays<EArdaNodeType::RayTracing>();
	CheckDomainArrays<EArdaNodeType::WorkGraph>();
	CheckDomainArrays<EArdaNodeType::Vertex>();
	CheckDomainArrays<EArdaNodeType::Hull>();
	CheckDomainArrays<EArdaNodeType::Domain>();
	CheckDomainArrays<EArdaNodeType::Geometry>();
	CheckDomainArrays<EArdaNodeType::Raster>();
	CheckDomainArrays<EArdaNodeType::Pixel>();
	CheckDomainArrays<EArdaNodeType::Amplification>();
	CheckDomainArrays<EArdaNodeType::Mesh>();
	CheckDomainArrays<EArdaNodeType::RayGeneration>();
	CheckDomainArrays<EArdaNodeType::RayMiss>();
	CheckDomainArrays<EArdaNodeType::RayClosestHit>();
	CheckDomainArrays<EArdaNodeType::RayAnyHit>();
	CheckDomainArrays<EArdaNodeType::RayIntersection>();
	CheckDomainArrays<EArdaNodeType::RayCallable>();

	{
		FArdaDependencyGraph StageG;
		FArdaGraphEdit StageE(StageG);
		const auto Verts = TArdaArrayNode<EArdaNodeType::Vertex>{}(StageE, TArdaNodeArray<uint32_t>{1, 2, 3});
		FArdaRasterConfig RC;
		RC.mViewport = {0, 64, 0, 32, 0, 1};
		const auto R1 = Rasterize(StageE, Verts, RC);
		const auto R2 = Rasterize(StageE, Verts, RC.mViewport);
		const auto RB = Rasterize(StageE, Verts[0], TArdaNodeArray<FArdaRasterConfig>{RC, RC});
		ASSERT_TRUE(StageE.GetStatus() && R1.size() == 3u && R2.size() == 3u && RB.size() == 2u);
	}
	FArdaDependencyGraph ChainG;
	FArdaGraphEdit ChainE(ChainG);
	const auto Uploaded = UploadBuffer(ChainE,
	    FArdaDependencyResourceHandle{},
	    TArdaNodeArray<eastl::vector<uint8_t>>{{1, 2, 3, 4}, {5, 6, 7, 8}})
	                          .GetBuffer();
	const auto Copied = CopyBuffer(ChainE, Uploaded, FArdaDependencyResourceHandle{}).GetBuffer();
	ASSERT_TRUE(ChainE.GetStatus() && Uploaded.size() == 2u && Copied.size() == 2u);
	ChainE.Keep(Copied[0]);
	ChainE.Keep(Copied[1]);
	ASSERT_TRUE(ChainE.Commit() && ChainG.Compile());
	EXPECT_EQ(ChainG.GetCompileResult().mExecutionOrder.size(), 4u);

	// 100k lanes scale test
	FArdaDependencyGraph BigG;
	FArdaGraphEdit BigE(BigG);
	TArdaNodeArray<uint32_t> BigVals;
	BigVals.reserve(100000);
	for (uint32_t I = 0; I < 100000; ++I)
	{
		BigVals.push_back(I + 1);
	}
	const auto BigOps = FArdaArrayNode{}(BigE, BigVals);
	ASSERT_TRUE(BigE.GetStatus() && BigOps.size() == 100000u);
	EXPECT_EQ(BigE.GetGraph().GetTopology().TryGetNode(BigOps[99999].GetHandle())->mPayload.mArrayLane, 99999u);
}
}

#pragma once

#include "BackendImpl/ArdaUnrealBackend.h"
#include "ArdaDependencyGraph.h"

namespace arda
{
	struct FArdaUnrealCudaArgs
	{
		uint64_t mSurface = 0;
		uint32_t mWidth = 0;
		uint32_t mHeight = 0;
	};

	/** Owned UE reflection bindings and immutable Arda pipeline for one graph invocation. */
	struct FArdaUnrealComputeInvocation
	{
		FArdaRHIComputePipelineRef mPipeline;
		eastl::function<FArdaRHIStatus(FRHICommandListImmediate&)> mBind;
		eastl::function<FArdaRHIStatus(FRHICommandListImmediate&)> mUnbind;
		FIntVector mGroups;
	};

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaUnrealComputeNodeParameters)
		ARDA_NODE_TEXTURE(mInput, EArdaDependencyAccess::Read, EArdaRHIResourceState::NonPixelShaderResource)
		ARDA_NODE_TEXTURE(mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<const FArdaUnrealComputeInvocation>, mInvocation)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaUnrealCudaNodeParameters)
		ARDA_NODE_TEXTURE(mSurface, EArdaDependencyAccess::ReadWrite, EArdaRHIResourceState::UnorderedAccess)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<const IArdaCudaKernelEntry>, mEntry)
		ARDA_NODE_PARAMETER(uint32_t, mWidth)
		ARDA_NODE_PARAMETER(uint32_t, mHeight)
	ARDA_END_NODE_PARAMETER_STRUCT()

	class FArdaUnrealComputeNode final
	    : public TArdaNodeDefinition<FArdaUnrealComputeNode, FArdaUnrealComputeNodeParameters, EArdaNodeType::Compute>
	{
	public:
		static FArdaDependencyNodeMetadata GetMetadata();
		static eastl::string GetCanonicalKey(const FArdaParameters& Parameters);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	class FArdaUnrealCudaNode final
	    : public TArdaNodeDefinition<FArdaUnrealCudaNode, FArdaUnrealCudaNodeParameters, EArdaNodeType::Compute>
	{
	public:
		static FArdaDependencyNodeMetadata GetMetadata();
		static eastl::string GetCanonicalKey(const FArdaParameters& Parameters);
		static FArdaDependencyNodeRequirements GetRequirements(const FArdaParameters& Parameters);
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaUnrealComputeNode, ArdaUnrealCompute);
	ARDA_DECLARE_GRAPH_NODE(FArdaUnrealCudaNode, ArdaUnrealCuda);
}

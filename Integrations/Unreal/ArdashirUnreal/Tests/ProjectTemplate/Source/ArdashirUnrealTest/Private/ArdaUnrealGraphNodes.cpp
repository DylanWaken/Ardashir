#include "ArdaUnrealGraphNodes.h"

namespace arda
{
	ARDA_DEFINE_GRAPH_NODE(FArdaUnrealComputeNode, ArdaUnrealCompute);
	ARDA_DEFINE_GRAPH_NODE(FArdaUnrealCudaNode, ArdaUnrealCuda);

	FArdaDependencyNodeMetadata FArdaUnrealComputeNode::GetMetadata()
	{
		return {"unreal-test.compute-postprocess", 1};
	}

	eastl::string FArdaUnrealComputeNode::GetCanonicalKey(const FArdaParameters& Parameters)
	{
		return FArdaDependencyKeyBuilder()
		    .Resource(Parameters.mInput)
		    .Resource(Parameters.mOutput)
		    .Value(reinterpret_cast<uintptr_t>(Parameters.mInvocation.get()))
		    .Build();
	}

	FArdaRHIStatus FArdaUnrealComputeNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		if (!Parameters.mInvocation)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Unreal compute bindings are missing.");
		}
		const FArdaUnrealComputeInvocation& Invocation = *Parameters.mInvocation;
		FArdaRHIComputeState State;
		State.mPipeline = Invocation.mPipeline;
		if (auto Status = Context.GetCommands().SetComputeState(State); !Status)
		{
			return Status;
		}
		// Unreal owns its shader's reflected loose-uniform offsets and texture binding ABI.
		if (auto Status = RecordUnrealCommands(Invocation.mBind); !Status)
		{
			return Status;
		}
		Context.GetCommands().Dispatch(Invocation.mGroups.X, Invocation.mGroups.Y, Invocation.mGroups.Z);
		return RecordUnrealCommands(Invocation.mUnbind);
	}

	FArdaDependencyNodeMetadata FArdaUnrealCudaNode::GetMetadata()
	{
		return {"unreal-test.cuda-postprocess", 1};
	}

	eastl::string FArdaUnrealCudaNode::GetCanonicalKey(const FArdaParameters& Parameters)
	{
		return FArdaDependencyKeyBuilder()
		    .Resource(Parameters.mSurface)
		    .Value(reinterpret_cast<uintptr_t>(Parameters.mEntry.get()))
		    .Value(Parameters.mWidth)
		    .Value(Parameters.mHeight)
		    .Build();
	}

	FArdaDependencyNodeRequirements FArdaUnrealCudaNode::GetRequirements(const FArdaParameters&)
	{
		FArdaDependencyNodeRequirements Requirements;
		Requirements.mFeatures.Require("native-compute.cuda");
		Requirements.mFeatures.Require("native-compute.cuda.surfaces");
		return Requirements;
	}

	FArdaRHIStatus FArdaUnrealCudaNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		auto Texture = Context.GetTexture(Parameters.mSurface);
		if (!Texture)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Unreal CUDA surface texture is missing.");
		}
		FArdaCudaDispatch Dispatch;
		FArdaCudaBinding Binding;
		Binding.mResource = eastl::move(Texture);
		Binding.mAccess = EArdaComputeAccess::ReadWrite;
		Binding.mMipLevel = 0;
		Dispatch.mBindings.push_back(eastl::move(Binding));
		FArdaCudaKernel Kernel;
		Kernel.mEntry = Parameters.mEntry;
		Kernel.mGridSize[0] = (Parameters.mWidth + 7) / 8;
		Kernel.mGridSize[1] = (Parameters.mHeight + 7) / 8;
		Kernel.mBlockSize[0] = 8;
		Kernel.mBlockSize[1] = 8;
		const FArdaUnrealCudaArgs Args{0, Parameters.mWidth, Parameters.mHeight};
		Kernel.mParameters.resize(sizeof(Args));
		FMemory::Memcpy(Kernel.mParameters.data(), &Args, sizeof(Args));
		Kernel.mPatches.push_back({0, offsetof(FArdaUnrealCudaArgs, mSurface)});
		Dispatch.mKernels.push_back(eastl::move(Kernel));
		return DispatchArdaCuda(Context.GetCommands(), Dispatch);
	}
}

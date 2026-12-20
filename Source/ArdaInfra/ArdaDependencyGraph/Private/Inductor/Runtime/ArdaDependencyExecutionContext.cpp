#include "Inductor/Compiler/ArdaInductorPch.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Inductor/Runtime/ArdaDependencyExecutionContext.h"
#include "Inductor/Compiler/ArdaInductorCommandProgram.h"
#include "Inductor/Rules/ArdaInductorResourceStates.h"
#include "NativeCompute/ArdaNativeCompute.h"

#include <EASTL/algorithm.h>
#include <EASTL/sort.h>

#include <EASTL/unordered_set.h>
#include <cstring>
#include <EASTL/numeric_limits.h>

namespace arda
{
	TArdaRHIResult<eastl::shared_ptr<const void>> FArdaDependencyExecutionContext::ResolveExternalValue(
	    const eastl::string& Name,
	    const void* Type) const
	{
		if (mGraph)
		{
			const auto Found = mGraph->mExternalValues.find(Name);
			if (Found != mGraph->mExternalValues.end() && Found->second.mType == Type && Found->second.mValue)
			{
				return {Found->second.mValue, {}};
			}
		}
		return {{},
		    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
		        (eastl::string("External value slot '") + Name + "' has no compatible binding.").c_str())};
	}

	namespace
	{
		const FArdaInductorNodeBindings& GetNodeBindings(const FArdaInductorFrame* Frame, FArdaGraphNodeHandle Node)
		{
			static const FArdaInductorNodeBindings Empty;
			if (!Frame)
			{
				return Empty;
			}
			const auto Found = Frame->mNodeBindings.find(Node.GetIndex());
			return Found == Frame->mNodeBindings.end() ? Empty : Found->second;
		}

		template <class Value>
		const Value& GetSlot(const eastl::unordered_map<eastl::string, Value>& Slots, const eastl::string& Name)
		{
			static const Value Empty;
			const auto Found = Slots.find(Name);
			return Found == Slots.end() ? Empty : Found->second;
		}

		bool DeclaresResource(const FArdaDependencyGraph::FArdaImpl& Graph,
		    FArdaGraphNodeHandle Node,
		    FArdaDependencyResourceHandle Resource)
		{
			const auto* Record = Graph.mTopology.TryGetNode(Node);
			if (!Record || !Graph.HasResource(Resource))
			{
				return false;
			}
			const auto& Desc = Graph.GetNodeDescription(Record->mPayload);
			return eastl::any_of(Desc.mAccesses.begin(),
			           Desc.mAccesses.end(),
			           [Resource](const auto& Access)
			           {
				           return Access.mResource == Resource;
			           }) ||
			    eastl::find(Desc.mColorTargets.begin(), Desc.mColorTargets.end(), Resource) !=
			    Desc.mColorTargets.end() ||
			    Desc.mDepthTarget == Resource;
		}
	}

	IArdaRHICommandList& FArdaDependencyExecutionContext::GetCommands() const
	{
		if (!mPass)
		{
			ARDA_CHECK_MSG("Dependency execution context is outside a node callback.");
		}
		return mPass->mUnsafeRawCommandList;
	}

	eastl::vector<FArdaInductorNativeResourceAccess> FArdaDependencyExecutionContext::GetNativeResourceAccesses() const
	{
		eastl::vector<FArdaInductorNativeResourceAccess> Declared;
		const auto* Node = mGraph ? mGraph->mTopology.TryGetNode(mNode) : nullptr;
		if (!Node)
		{
			return Declared;
		}
		const auto& Description = mGraph->GetNodeDescription(Node->mPayload);
		Declared.reserve(Description.mAccesses.size() + (Description.mTransientWorkspaceBytes != 0));
		for (const auto& Access : Description.mAccesses)
		{
			const auto& Resource = mGraph->mResources[Access.mResource.mIndex];
			FArdaRHIResourceRef Native = Resource.mbTexture ? FArdaRHIResourceRef(GetTexture(Access.mResource))
			                                                : FArdaRHIResourceRef(GetBuffer(Access.mResource));
			Declared.push_back({eastl::move(Native), Access});
		}
		if (Description.mTransientWorkspaceBytes)
		{
			FArdaDependencyAccess Workspace;
			Workspace.mAccess = EArdaDependencyAccess::ReadWrite;
			Workspace.mState = EArdaRHIResourceState::UnorderedAccess;
			Workspace.mBufferRange = {0, Description.mTransientWorkspaceBytes};
			Declared.push_back({GetWorkspaceBuffer(), Workspace});
		}
		return Declared;
	}

	TArdaRHIResult<FArdaComputePlan> FArdaDependencyExecutionContext::PrepareNativeCompute(
	    const FArdaNativeCompute& Compute,
	    const char* OperandId,
	    const FArdaComputeInvocation& Invocation,
	    EArdaComputePreference Preference) const
	{
		FArdaComputeContext Selection;
		Selection.mPreference = Preference;
		return PrepareNativeCompute(Compute, OperandId, Invocation, eastl::move(Selection));
	}

	TArdaRHIResult<FArdaComputePlan> FArdaDependencyExecutionContext::PrepareNativeCompute(
	    const FArdaNativeCompute& Compute,
	    const char* OperandId,
	    const FArdaComputeInvocation& Invocation,
	    FArdaComputeContext Selection) const
	{
		const auto Operand = Compute.FindOperand(OperandId);
		if (!Operand)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Native operand is not registered.")};
		}
		return PrepareNativeCompute(Compute, *Operand, Invocation, eastl::move(Selection));
	}

	TArdaRHIResult<FArdaComputePlan> FArdaDependencyExecutionContext::PrepareNativeCompute(
	    const FArdaNativeCompute& Compute,
	    const FArdaComputeOperand& Operand,
	    const FArdaComputeInvocation& Invocation,
	    FArdaComputeContext Selection) const
	{
		if (!mGraph || !mFrame || !mPass || !mGraph->mTopology.TryGetNode(mNode))
		{
			return {{}, MakeArdaInductorRuntimeError("Native compute requires an active node callback.")};
		}
		const auto Declared = GetNativeResourceAccesses();
		if (auto Status = ValidateArdaInductorNativeBindings(Operand,
		        Invocation,
		        Declared,
		        EArdaInductorNativeBindingDomain::Any);
		    !Status)
		{
			return {{}, eastl::move(Status)};
		}
		Selection.mDevice = GetDevice();
		Selection.mQueue = GetCommands().GetQueueType();
		return Compute.Prepare(Operand,
		    Selection,
		    Invocation,
		    [&](EArdaComputeRoute Route, const char*, const eastl::vector<EArdaRHIResourceState>& RequiredStates)
		    {
			    auto Status = ValidateArdaInductorNativeBindings(Operand,
			        Invocation,
			        Declared,
			        GetArdaInductorNativeBindingDomain(Route),
			        RequiredStates);
			    if (Status.mCode == EArdaRHIResult::InvalidState)
			    {
				    Status.mCode = EArdaRHIResult::Unsupported;
			    }
			    return Status;
		    });
	}

	TArdaRHIResult<FArdaComputePlan> FArdaDependencyExecutionContext::PrepareNativeCompute(const char* OperandId,
	    const FArdaComputeInvocation& Invocation,
	    EArdaComputePreference Preference) const
	{
		return PrepareNativeCompute(GetArdaNativeCompute(), OperandId, Invocation, Preference);
	}

	FArdaRHIStatus FArdaDependencyExecutionContext::RecordNativeCompute(const FArdaNativeCompute& Compute,
	    const char* OperandId,
	    const FArdaComputeInvocation& Invocation,
	    EArdaComputePreference Preference) const
	{
		const auto Plan = PrepareNativeCompute(Compute, OperandId, Invocation, Preference);
		return Plan ? Plan.mValue.Record(GetCommands()) : Plan.mStatus;
	}

	FArdaRHIStatus FArdaDependencyExecutionContext::RecordNativeCompute(const char* OperandId,
	    const FArdaComputeInvocation& Invocation,
	    EArdaComputePreference Preference) const
	{
		return RecordNativeCompute(GetArdaNativeCompute(), OperandId, Invocation, Preference);
	}

	FArdaRHIStatus FArdaDependencyExecutionContext::ReadbackBuffer(FArdaDependencyResourceHandle Resource,
	    eastl::shared_ptr<eastl::vector<uint8_t>> Destination,
	    uint64_t SourceOffset,
	    uint64_t Size) const
	{
		if (!Destination)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Readback destination is null.");
		}
		if (!mGraph || !mFrame || !mPass || !mGraph->mbExecuting)
		{
			return MakeArdaInductorRuntimeError("Graph readback requires an active node callback.");
		}
		auto Callback =
		    mFrame->mActive->mReadbackCompletions.Register(eastl::move(Destination), mPass->GetPass().GetIndex());
		const auto Buffer = GetBuffer(Resource);
		if (!Buffer)
		{
			return mPass->GetStatus();
		}
		// No callback/promise copy escapes this call except the one owned by the
		// command list or the device retaining its submission. Failed recording destroys
		// that owner and makes the registered future ready with broken_promise.
		return GetCommands().CopyBufferDeviceToHostAsync(*Buffer, eastl::move(Callback), SourceOffset, Size);
	}

	FArdaRHIStatus FArdaDependencyExecutionContext::ReadbackTexture(FArdaDependencyResourceHandle Resource,
	    eastl::shared_ptr<eastl::vector<uint8_t>> Destination,
	    const FArdaRHITextureSlice& Slice) const
	{
		if (!Destination)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Readback destination is null.");
		}
		if (!mGraph || !mFrame || !mPass || !mGraph->mbExecuting)
		{
			return MakeArdaInductorRuntimeError("Graph readback requires an active node callback.");
		}
		auto Callback =
		    mFrame->mActive->mReadbackCompletions.Register(eastl::move(Destination), mPass->GetPass().GetIndex());
		auto& Commands = GetCommands();
		// The graph prepares the workspace in UAV state; graphics supports each required transition.
		if (Commands.GetQueueType() != EArdaRHIQueueType::Graphics)
		{
			return MakeArdaInductorRuntimeError("Texture readback requires a graphics-queue node.");
		}
		const auto Texture = GetTexture(Resource);
		if (!Texture)
		{
			return mPass->GetStatus();
		}
		const auto Resolved = GetArdaRHITextureBufferFootprint(Texture->GetDesc(), Slice);
		if (!Resolved)
		{
			return Resolved.mStatus;
		}
		const auto Footprint = Resolved.mValue;
		if (Footprint.mByteSize > eastl::numeric_limits<eastl::vector<uint8_t>::size_type>::max())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Texture readback footprint exceeds the host vector size limit.");
		}
		const auto Buffer = GetWorkspaceBuffer();
		if (!Buffer || Buffer->GetDesc().mByteSize < Footprint.mByteSize)
		{
			return MakeArdaInductorRuntimeError(
			    "Texture readback requires transient workspace containing the full pitched footprint.");
		}
		if (auto Status = Commands.SetBufferState(*Buffer, EArdaRHIResourceState::CopyDest); !Status)
		{
			return Status;
		}
		Commands.CommitBarriers();
		if (auto Status = Commands.CopyTextureToBuffer(*Buffer, Footprint.mLayout, *Texture, Slice); !Status)
		{
			return Status;
		}
		if (auto Status = Commands.SetBufferState(*Buffer, EArdaRHIResourceState::CopySource); !Status)
		{
			return Status;
		}
		Commands.CommitBarriers();
		const auto ReadbackStatus = Commands.CopyBufferDeviceToHostAsync(
		    *Buffer,
		    [Callback = eastl::move(Callback), Footprint](FArdaRHIBufferReadbackResult Result)
		    {
			    if (Result)
			    {
				    if (Result.mValue.size() != Footprint.mByteSize)
				    {
					    // Report malformed native output without allocating inside a completion callback.
					    Result.mStatus.mCode = EArdaRHIResult::BackendFailure;
				    }
				    else
				    {
					    // Compact in place so completion never allocates or leaves a promise unresolved.
					    for (uint64_t Row = 1; Row < Footprint.mRowCount; ++Row)
					    {
						    std::memmove(Result.mValue.data() + Row * Footprint.mRowBytes,
						        Result.mValue.data() + Row * Footprint.mLayout.mRowPitch,
						        static_cast<size_t>(Footprint.mRowBytes));
					    }
					    Result.mValue.resize(
					        static_cast<eastl::vector<uint8_t>::size_type>(Footprint.mRowBytes * Footprint.mRowCount));
				    }
			    }
			    Callback(eastl::move(Result));
		    },
		    0,
		    Footprint.mByteSize);
		if (!ReadbackStatus)
		{
			return ReadbackStatus;
		}
		// The CPU copy is now encoded; restore the state expected by the graph before scratch aliasing.
		if (auto Status = Commands.SetBufferState(*Buffer, EArdaRHIResourceState::UnorderedAccess); !Status)
		{
			return Status;
		}
		Commands.CommitBarriers();
		return {};
	}

	FArdaRHIDeviceRef FArdaDependencyExecutionContext::GetDevice() const
	{
		return mGraph ? mGraph->mCompile.mExecution->mDevice : FArdaRHIDeviceRef{};
	}

	uint32_t FArdaDependencyExecutionContext::GetFrameIndex() const
	{
		return mFrame ? mFrame->mIndex : UINT32_MAX;
	}

	uint64_t FArdaDependencyExecutionContext::GetFrameSequence() const
	{
		return mFrame && mFrame->mActive ? mFrame->mActive->mSequence : 0;
	}

	FArdaRHIBufferRef FArdaDependencyExecutionContext::GetWorkspaceBuffer() const
	{
		if (!mGraph || !mFrame || !mPass)
		{
			return {};
		}
		const auto Found = mGraph->mCompile.mWorkspaceResourceIds.find(mNode.GetIndex());
		if (Found == mGraph->mCompile.mWorkspaceResourceIds.end())
		{
			return {};
		}
		const auto Index = Found->second;
		if (Index >= mFrame->mBuffers.size() || !mFrame->mBuffers[Index])
		{
			mPass->ReportStatus(MakeArdaInductorRuntimeError("A declared workspace has no physical allocation."));
			return {};
		}
		return FArdaRHIBufferRef(mPass->GetBuffer(mFrame->mBuffers[Index]));
	}

	FArdaRHIBufferRef FArdaDependencyExecutionContext::GetBuffer(FArdaDependencyResourceHandle Resource) const
	{
		Resource = mGraph ? mGraph->ResolveResource(Resource) : Resource;
		if (!mGraph || !mFrame || !mPass || !DeclaresResource(*mGraph, mNode, Resource) ||
		    mGraph->mResources[Resource.mIndex].mbTexture || !mFrame->mBuffers[Resource.mIndex])
		{
			if (mPass)
			{
				mPass->ReportStatus(
				    MakeArdaInductorRuntimeError("A node requested an undeclared or unavailable buffer."));
			}
			return {};
		}
		return FArdaRHIBufferRef(mPass->GetBuffer(mFrame->mBuffers[Resource.mIndex]));
	}

	FArdaRHIAccelStructRef FArdaDependencyExecutionContext::GetAccelerationStructure(
	    FArdaDependencyResourceHandle Resource) const
	{
		Resource = mGraph ? mGraph->ResolveResource(Resource) : Resource;
		if (!mGraph || !mFrame || !mPass || !DeclaresResource(*mGraph, mNode, Resource) ||
		    Resource.mIndex >= mFrame->mAccelerationStructures.size() ||
		    !mFrame->mAccelerationStructures[Resource.mIndex])
		{
			if (mPass)
			{
				mPass->ReportStatus(MakeArdaInductorRuntimeError(
				    "A node requested an undeclared or unavailable acceleration structure."));
			}
			return {};
		}
		return FArdaRHIAccelStructRef(mPass->GetAccelStruct(mFrame->mAccelerationStructures[Resource.mIndex]));
	}

	FArdaRHITextureRef FArdaDependencyExecutionContext::GetTexture(FArdaDependencyResourceHandle Resource) const
	{
		Resource = mGraph ? mGraph->ResolveResource(Resource) : Resource;
		if (!mGraph || !mFrame || !mPass || !DeclaresResource(*mGraph, mNode, Resource) ||
		    !mGraph->mResources[Resource.mIndex].mbTexture || !mFrame->mTextures[Resource.mIndex])
		{
			if (mPass)
			{
				mPass->ReportStatus(
				    MakeArdaInductorRuntimeError("A node requested an undeclared or unavailable texture."));
			}
			return {};
		}
		return FArdaRHITextureRef(mPass->GetTexture(mFrame->mTextures[Resource.mIndex]));
	}

	const FArdaInductorResolvedPipeline* FArdaDependencyExecutionContext::GetPipeline(const eastl::string& Slot) const
	{
		const auto& Pipelines = GetNodeBindings(mGraph ? mFrame : nullptr, mNode).mPipelines;
		const auto Found = Pipelines.find(Slot);
		return Found == Pipelines.end() ? nullptr : &Found->second;
	}

	FArdaRHIFramebufferRef FArdaDependencyExecutionContext::GetFramebuffer() const
	{
		return GetNodeBindings(mGraph ? mFrame : nullptr, mNode).mFramebuffer;
	}

	const eastl::vector<FArdaRHIBindingSetRef>& FArdaDependencyExecutionContext::GetBindings(
	    const eastl::string& Slot) const
	{
		return GetSlot(GetNodeBindings(mFrame, mNode).mBindings, Slot);
	}

	const FArdaRHIShaderTableRef& FArdaDependencyExecutionContext::GetShaderTable(const eastl::string& Slot) const
	{
		return GetSlot(GetNodeBindings(mFrame, mNode).mShaderTables, Slot);
	}

	const FArdaRHIDescriptorTableRef& FArdaDependencyExecutionContext::GetDescriptorTable(
	    const eastl::string& Name) const
	{
		return GetSlot(GetNodeBindings(mFrame, mNode).mDescriptorTables, Name);
	}

	FArdaRHIStatus FArdaDependencyExecutionContext::ApplyShaderParameters(const eastl::string& Slot) const
	{
		const auto* N = mGraph ? mGraph->mTopology.TryGetNode(mNode) : nullptr;
		if (!N || !GetPipeline(Slot))
		{
			return MakeArdaInductorRuntimeError("Missing compiled shader parameter slot.");
		}
		const auto& Bytes = GetSlot(GetNodeBindings(mFrame, mNode).mShaderParameters, Slot);
		if (!Bytes.empty())
		{
			GetCommands().SetPushConstants(Bytes.data(), Bytes.size());
		}
		return {};
	}

	FArdaRHIStatus FArdaDependencyExecutionContext::SetRayTracingState(const eastl::string& Slot) const
	{
		if (!GetShaderTable(Slot))
		{
			return MakeArdaInductorRuntimeError("Missing compiled ray shader table.");
		}
		FArdaRHIRayTracingState State;
		State.mShaderTable = GetShaderTable(Slot);
		State.mBindings = GetBindings(Slot);
		if (auto S = GetCommands().SetRayTracingState(State); !S)
		{
			return S;
		}
		return ApplyShaderParameters(Slot);
	}

	FArdaRHIStatus FArdaDependencyExecutionContext::DispatchWorkGraph(const void* Records,
	    uint32_t RecordCount,
	    uint32_t RecordStride,
	    const eastl::string& Slot) const
	{
		const auto* P = GetPipeline(Slot);
		if (!P || !P->mWorkGraph)
		{
			return MakeArdaInductorRuntimeError("Missing compiled work-graph pipeline slot.");
		}
		if (auto S = ApplyShaderParameters(Slot); !S)
		{
			return S;
		}
		return GetCommands().DispatchWorkGraph(*P->mWorkGraph, Records, RecordCount, RecordStride, GetBindings(Slot));
	}

	FArdaRHIStatus FArdaDependencyExecutionContext::SetComputeState(const eastl::string& Slot) const
	{
		const auto* P = GetPipeline(Slot);
		if (!P || !P->mCompute)
		{
			return MakeArdaInductorRuntimeError("Missing compiled compute pipeline slot.");
		}
		FArdaRHIComputeState State;
		State.mPipeline = P->mCompute;
		State.mBindings = GetBindings(Slot);
		if (auto S = GetCommands().SetComputeState(State); !S)
		{
			return S;
		}
		return ApplyShaderParameters(Slot);
	}

	FArdaRHIStatus FArdaDependencyExecutionContext::SetGraphicsState(FArdaRHIGraphicsState State,
	    const eastl::string& Slot) const
	{
		const auto* P = GetPipeline(Slot);
		if (!P || !P->mGraphics)
		{
			return MakeArdaInductorRuntimeError("Missing compiled graphics pipeline slot.");
		}
		State.mPipeline = P->mGraphics;
		State.mFramebuffer = GetFramebuffer();
		State.mBindings = GetBindings(Slot);
		if (auto S = GetCommands().SetGraphicsState(State); !S)
		{
			return S;
		}
		return ApplyShaderParameters(Slot);
	}

	FArdaRHIStatus FArdaDependencyExecutionContext::SetMeshletState(FArdaRHIMeshletState State,
	    const eastl::string& Slot) const
	{
		const auto* P = GetPipeline(Slot);
		if (!P || !P->mMeshlet)
		{
			return MakeArdaInductorRuntimeError("Missing compiled meshlet pipeline slot.");
		}
		State.mPipeline = P->mMeshlet;
		State.mFramebuffer = GetFramebuffer();
		State.mBindings = GetBindings(Slot);
		if (auto S = GetCommands().SetMeshletState(State); !S)
		{
			return S;
		}
		return ApplyShaderParameters(Slot);
	}

	FArdaGraphNodeHandle FArdaDependencyExecutionContext::GetNode() const
	{
		return mNode;
	}

	namespace
	{
		bool AllowsNativeAccess(EArdaDependencyAccess Access, bool bWrite)
		{
			return Access == EArdaDependencyAccess::ReadWrite ||
			    Access == (bWrite ? EArdaDependencyAccess::Write : EArdaDependencyAccess::Read);
		}

		bool AllowsNativeState(EArdaRHIResourceState State,
		    EArdaRHIResourceState Required,
		    EArdaInductorNativeBindingDomain Domain,
		    bool bWrite)
		{
			if (Required != EArdaRHIResourceState::Unknown)
			{
				if (bWrite || IsWriteState(State) || IsWriteState(Required) ||
				    Required == EArdaRHIResourceState::Common)
				{
					return State == Required;
				}
				return (State & Required) == Required;
			}
			if (State == EArdaRHIResourceState::UnorderedAccess)
			{
				return true;
			}
			switch (Domain)
			{
			case EArdaInductorNativeBindingDomain::Any:
				return true;
			case EArdaInductorNativeBindingDomain::ExternalCompute:
				return false;
			case EArdaInductorNativeBindingDomain::ComputeShader:
				return !bWrite &&
				    HasAnyFlags(State,
				        EArdaRHIResourceState::NonPixelShaderResource | EArdaRHIResourceState::ConstantBuffer);
			case EArdaInductorNativeBindingDomain::GraphicsShader:
				return State == EArdaRHIResourceState::RenderTarget || State == EArdaRHIResourceState::DepthWrite ||
				    (!bWrite &&
				        HasAnyFlags(State,
				            EArdaRHIResourceState::ShaderResource | EArdaRHIResourceState::ConstantBuffer |
				                EArdaRHIResourceState::DepthRead));
			}
			return false;
		}

		template <class GetRange>
		bool CoversNativeRange(const FArdaComputeResourceView& Binding,
		    const eastl::vector<FArdaInductorNativeResourceAccess>& Declared,
		    EArdaInductorNativeBindingDomain Domain,
		    EArdaRHIResourceState Required,
		    uint64_t Begin,
		    uint64_t End,
		    bool bWrite,
		    GetRange&& Range)
		{
			while (Begin < End)
			{
				uint64_t CoveredEnd = Begin;
				for (const auto& Access : Declared)
				{
					if (Access.mResource != Binding.mResource ||
					    !AllowsNativeState(Access.mAccess.mState, Required, Domain, bWrite) ||
					    !AllowsNativeAccess(Access.mAccess.mAccess, bWrite))
					{
						continue;
					}
					uint64_t RangeBegin = 0, RangeEnd = 0;
					if (Range(Access.mAccess, RangeBegin, RangeEnd) && RangeBegin <= Begin)
					{
						CoveredEnd = eastl::max(CoveredEnd, RangeEnd);
					}
				}
				if (CoveredEnd == Begin)
				{
					return false;
				}
				Begin = CoveredEnd;
			}
			return true;
		}

		FArdaRHIStatus NativeContractError(const FArdaComputeResourceView& Binding,
		    EArdaInductorNativeBindingDomain Domain,
		    const char* Reason)
		{
			eastl::string Message = Domain == EArdaInductorNativeBindingDomain::ExternalCompute
			    ? "External native compute"
			    : "Native compute";
			Message += " operand resource '";
			const char* Name = Binding.mResource ? Binding.mResource->GetDebugName() : nullptr;
			Message += Name ? Name : "<unnamed>";
			Message += "' ";
			Message += Reason;
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, Message.c_str());
		}

		FArdaRHIStatus ValidateNativeBinding(const FArdaComputeResourceView& Binding,
		    EArdaComputeAccess Mode,
		    const eastl::vector<FArdaInductorNativeResourceAccess>& Declared,
		    EArdaInductorNativeBindingDomain Domain,
		    EArdaRHIResourceState Required = EArdaRHIResourceState::Unknown)
		{
			if (!Binding.mResource ||
			    (Mode != EArdaComputeAccess::Read && Mode != EArdaComputeAccess::Write &&
			        Mode != EArdaComputeAccess::ReadWrite))
			{
				return NativeContractError(Binding, Domain, "has an invalid resource or access requirement.");
			}
			for (const bool bWrite : {false, true})
			{
				if ((bWrite && Mode == EArdaComputeAccess::Read) || (!bWrite && Mode == EArdaComputeAccess::Write))
				{
					continue;
				}
				bool bCovered = false;
				if (const auto* Buffer = Binding.mResource ? Binding.mResource->AsBuffer() : nullptr)
				{
					const auto& Desc = Buffer->GetDesc();
					const auto& Requested = Binding.mBufferRange;
					if (Requested.mByteOffset >= Desc.mByteSize || !Requested.mByteSize ||
					    (Requested.mByteSize != ArdaRHIWholeBuffer &&
					        Requested.mByteSize > Desc.mByteSize - Requested.mByteOffset))
					{
						return NativeContractError(Binding, Domain, "has a byte range outside its allocation.");
					}
					const auto Range = Requested.Resolve(Desc);
					bCovered = CoversNativeRange(Binding,
					    Declared,
					    Domain,
					    Required,
					    Range.mByteOffset,
					    Range.mByteOffset + Range.mByteSize,
					    bWrite,
					    [&](const FArdaDependencyAccess& Access, uint64_t& Begin, uint64_t& End)
					    {
						    const auto Allowed = Access.mBufferRange.Resolve(Desc);
						    Begin = Allowed.mByteOffset;
						    if (Begin > Desc.mByteSize || Allowed.mByteSize > Desc.mByteSize - Begin)
						    {
							    return false;
						    }
						    End = Begin + Allowed.mByteSize;
						    return true;
					    });
				}
				else if (const auto* Texture = Binding.mResource ? Binding.mResource->AsTexture() : nullptr)
				{
					const auto& Desc = Texture->GetDesc();
					if (Binding.mMipLevel >= Desc.mMipLevels)
					{
						return NativeContractError(Binding, Domain, "has a mip outside its allocation.");
					}
					bCovered = CoversNativeRange(Binding,
					    Declared,
					    Domain,
					    Required,
					    0,
					    Desc.mArraySize,
					    bWrite,
					    [&](const FArdaDependencyAccess& Access, uint64_t& Begin, uint64_t& End)
					    {
						    const auto Allowed = Access.mTextureRange.Resolve(Desc);
						    Begin = Allowed.mBaseArraySlice;
						    End = Begin + Allowed.mArraySliceCount;
						    return Allowed.mBaseMipLevel <= Binding.mMipLevel && Allowed.mMipLevelCount &&
						        Binding.mMipLevel - Allowed.mBaseMipLevel < Allowed.mMipLevelCount &&
						        Allowed.mBasePlane == 0 && Allowed.mPlaneCount && End <= Desc.mArraySize;
					    });
				}
				if (!bCovered)
				{
					return NativeContractError(Binding,
					    Domain,
					    bWrite ? "writes outside the current node's compatible declared accesses."
					           : "reads outside the current node's compatible declared accesses.");
				}
			}
			return {};
		}
	}

	EArdaInductorNativeBindingDomain GetArdaInductorNativeBindingDomain(EArdaComputeRoute Route)
	{
		switch (Route)
		{
		case EArdaComputeRoute::ComputeShader:
			return EArdaInductorNativeBindingDomain::ComputeShader;
		case EArdaComputeRoute::GraphicsShader:
			return EArdaInductorNativeBindingDomain::GraphicsShader;
		case EArdaComputeRoute::Native:
		default:
			return EArdaInductorNativeBindingDomain::Any;
		}
	}

	bool AllowsArdaInductorNativeResourceState(EArdaComputeRoute Route,
	    EArdaComputeAccess Access,
	    EArdaRHIResourceState Declared,
	    EArdaRHIResourceState Required)
	{
		const auto Domain = GetArdaInductorNativeBindingDomain(Route);
		return (Access == EArdaComputeAccess::Write || AllowsNativeState(Declared, Required, Domain, false)) &&
		    (Access == EArdaComputeAccess::Read || AllowsNativeState(Declared, Required, Domain, true));
	}

	FArdaRHIStatus ValidateArdaInductorNativeBindings(const FArdaComputeOperand& Operand,
	    const FArdaComputeInvocation& Invocation,
	    const eastl::vector<FArdaInductorNativeResourceAccess>& Declared,
	    EArdaInductorNativeBindingDomain Domain,
	    const eastl::vector<EArdaRHIResourceState>& RequiredStates)
	{
		if (Operand.mResources.size() != Invocation.mResources.size() ||
		    (!RequiredStates.empty() && RequiredStates.size() != Invocation.mResources.size()))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Native operand argument count does not match its graph resource contract.");
		}
		for (size_t Index = 0; Index < Invocation.mResources.size(); ++Index)
		{
			const auto& View = Invocation.mResources[Index];
			const auto& Slot = Operand.mResources[Index];
			const auto Required = RequiredStates.empty() ? EArdaRHIResourceState::Unknown : RequiredStates[Index];
			if (auto Status = ValidateNativeBinding(View, Slot.mAccess, Declared, Domain, Required); !Status)
			{
				return Status;
			}
		}
		return {};
	}
}

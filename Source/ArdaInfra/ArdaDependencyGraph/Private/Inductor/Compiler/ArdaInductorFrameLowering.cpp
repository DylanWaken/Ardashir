#include "Inductor/Compiler/ArdaInductorPch.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Inductor/Runtime/ArdaDependencyExecutionContext.h"
#include "Inductor/Compiler/ArdaInductorCommandProgram.h"
#include "Inductor/Rules/ArdaInductorResourceStates.h"

#include <EASTL/algorithm.h>
#include <EASTL/sort.h>

#include <EASTL/unordered_set.h>
#include <cstring>
#include <EASTL/string.h>

namespace arda
{
	FArdaRHIStatus FArdaInductorRuntime::LowerFrame(FArdaDependencyGraph::FArdaImpl& Graph,
	    FArdaInductorRuntime& Runtime,
	    const FArdaMemoryPlan& Plan,
	    FArdaInductorFrame* Frame,
	    const eastl::unordered_set<uint32_t>& SkippedNodes)
	{
		for (uint32_t Group = 0; Group < Graph.mCompile.mInstancedDraws.size(); ++Group)
		{
			for (auto Handle : Graph.mCompile.mInstancedDraws[Group])
			{
				Frame->mInstancingGroups.emplace(Handle.GetIndex(), Group);
			}
		}
		eastl::unordered_map<uint32_t, FArdaInductorCommandHandle> Passes;
		eastl::unordered_map<uint32_t, FArdaInductorCommandHandle> ImageActivations, ImageRetirements;
		eastl::unordered_set<uint32_t> AliasedImages;
		for (const auto& Activation : Plan.mAliasActivations)
		{
			if (Plan.mRequests[Activation.mResource].mKind == EArdaMemoryKind::Texture)
			{
				AliasedImages.insert(Activation.mResource);
			}
		}
		eastl::vector<uint32_t> OrderedAliasedImages(AliasedImages.begin(), AliasedImages.end());
		eastl::sort(OrderedAliasedImages.begin(), OrderedAliasedImages.end());
		eastl::unordered_map<size_t, eastl::vector<uint32_t>> ActivationsAt, RetirementsAt;
		for (uint32_t Index = 0; Index < Plan.mAliasActivations.size(); ++Index)
		{
			const auto Resource = Plan.mAliasActivations[Index].mResource;
			if (AliasedImages.count(Resource))
			{
				ActivationsAt[Plan.mRequests[Resource].mFirstUse].push_back(Index);
			}
		}
		for (auto Resource : OrderedAliasedImages)
		{
			RetirementsAt[Plan.mRequests[Resource].mLastUse].push_back(Resource);
		}
		const eastl::vector<uint32_t> NoBoundaries;
		const auto AddImageBoundary = [&](uint32_t Resource, bool Activate) -> FArdaInductorCommandHandle
		{
			FArdaInductorCommandAccesses Accesses;
			Accesses.mTextures.push_back(
			    {Frame->mTextures[Resource]->GetHandle(), {}, EArdaRHIResourceState::Common, false});
			const eastl::string Name =
			    eastl::string(Activate ? "Activate image " : "Retire image ") + eastl::to_string(Resource);
			const auto Pass =
			    Frame->mLowered->AppendCommand(Name, EArdaRHIQueueType::Graphics, eastl::move(Accesses), {});

			if (Activate)
			{
				Frame->mLowered->mImpl->mReusableAliasActivations.push_back(
				    {Pass, EArdaGraphResourceType::Texture, Frame->mTextures[Resource]->GetHandle().GetIndex()});
			}
			return Pass;
		};

		eastl::unordered_map<uint32_t, const FArdaInductorDispatch*> Dispatches;
		for (const auto& Dispatch : Graph.mCompile.mDispatches)
		{
			Dispatches.emplace(Dispatch.mNodes.front().GetIndex(), &Dispatch);
		}
		for (size_t Position = 0; Position < Graph.mCompile.mExecutionOrder.size(); ++Position)
		{
			const auto Head = Graph.mCompile.mExecutionOrder[Position];
			const auto Active = ActivationsAt.find(Position);
			for (auto Index : Active == ActivationsAt.end() ? NoBoundaries : Active->second)
			{
				const auto& Activation = Plan.mAliasActivations[Index];
				const auto Resource = Activation.mResource;
				const auto Pass = AddImageBoundary(Resource, true);
				ImageActivations.emplace(Resource, Pass);
				for (const auto Previous : Activation.mPreviousResources)
				{
					const auto Retired = ImageRetirements.find(Previous);
					if (Retired == ImageRetirements.end())
					{
						return MakeArdaInductorRuntimeError(
						    "An aliased image becomes active before its predecessor retires.");
					}
					Frame->mLowered->AddDependency(Retired->second, Pass);
				}
			}
			if (!Passes.count(Head.GetIndex()) && !SkippedNodes.count(Head.GetIndex()))
			{
				const auto Selected = Dispatches.find(Head.GetIndex());
				if (Selected == Dispatches.end())
				{
					return MakeArdaInductorRuntimeError("Executable node is missing a compiled dispatch.");
				}
				auto Nodes = Selected->second->mNodes;
				const auto& HeadNode = Graph.mTopology.TryGetNode(Head)->mPayload;
				const bool bNative = HeadNode.mDefinition->mKind == EArdaDependencyNodeKind::Native;
				const auto Queue = Graph.mCompile.mQueues[Position];
				FArdaInductorCommandAccesses Accesses;
				for (auto Handle : Nodes)
				{
					const auto* Record = Graph.mTopology.TryGetNode(Handle);
					if (!Record)
					{
						return MakeArdaInductorRuntimeError("A compiled node handle is stale.");
					}
					const auto& Node = Record->mPayload;
					if (bNative &&
					    (!Node.mDefinition->mPrepareNative ||
					        Node.mDefinition->mKind != EArdaDependencyNodeKind::Native))
					{
						return MakeArdaInductorRuntimeError("A native batch contains an incompatible node definition.");
					}
					for (const auto& Access : Graph.GetNodeDescription(Node).mAccesses)
					{
						if (!Graph.HasResource(Access.mResource))
						{
							return MakeArdaInductorRuntimeError("A compiled resource handle is stale.");
						}
						const auto Index = Access.mResource.mIndex;
						const bool Write = Access.mAccess != EArdaDependencyAccess::Read;
						if (Graph.mResources[Index].mExternalAccelerationStructure)
						{
							if (!Frame->mAccelerationStructures[Index])
							{
								return MakeArdaInductorRuntimeError("A live acceleration structure has no allocation.");
							}
							Accesses.mAccelerationStructures.push_back(
							    {Frame->mAccelerationStructures[Index]->GetHandle(), Access.mState, Write});
						}
						else if (Graph.mResources[Index].mbTexture)
						{
							if (!Frame->mTextures[Index])
							{
								return MakeArdaInductorRuntimeError("A live texture has no allocation.");
							}
							Accesses.mTextures.push_back(
							    {Frame->mTextures[Index]->GetHandle(), Access.mTextureRange, Access.mState, Write});
						}
						else
						{
							if (!Frame->mBuffers[Index])
							{
								return MakeArdaInductorRuntimeError("A live buffer has no allocation.");
							}
							Accesses.mBuffers.push_back(
							    {Frame->mBuffers[Index]->GetHandle(), Access.mBufferRange, Access.mState, Write});
						}
					}
					if (const auto Workspace = Graph.mCompile.mWorkspaceResourceIds.find(Handle.GetIndex());
					    Workspace != Graph.mCompile.mWorkspaceResourceIds.end())
					{
						const auto Index = Workspace->second;
						if (Index >= Frame->mBuffers.size() || !Frame->mBuffers[Index])
						{
							return MakeArdaInductorRuntimeError("A compiled workspace has no allocation.");
						}
						Accesses.mBuffers.push_back(
						    {Frame->mBuffers[Index]->GetHandle(), {}, EArdaRHIResourceState::UnorderedAccess, true});
					}
				}
				FArdaRHITimerQueryRef Timer;
				if (Graph.mOptions.mbEnableGpuTiming &&
				    Graph.mCompile.mExecution->mDevice->GetTimestampValidBits(Queue))
				{
					auto Created = Graph.mCompile.mExecution->mDevice->CreateTimerQuery();
					if (Created)
					{
						Timer = eastl::move(Created.mValue);
						Frame->mTimers.push_back({HeadNode.mName, Timer, Nodes, Queue});
					}
				}
				// AS lifecycle state comes from accepted build/copy submissions, not a generic write declaration.
				// Record after ordered producers submit so native and facade source validation observe that state.
				const bool RecordAtSubmit = bNative || !Accesses.mAccelerationStructures.empty();
				const auto Pass = Frame->mLowered->AppendCommand(HeadNode.mName,
				    Queue,
				    eastl::move(Accesses),
				    MakeNodeRecorder(Nodes, Timer, Runtime.mBinding, Frame),
				    RecordAtSubmit);
				for (auto Handle : Nodes)
				{
					Passes.emplace(Handle.GetIndex(), Pass);
					for (const auto& Access : Graph.mCompile.mNodes.at(Handle).mDesc.mAccesses)
					{
						const auto Active = ImageActivations.find(Access.mResource.mIndex);
						if (Active != ImageActivations.end())
						{
							Frame->mLowered->AddDependency(Active->second, Pass);
						}
					}
				}
			}
			const auto Retiring = RetirementsAt.find(Position);
			for (const auto Resource : Retiring == RetirementsAt.end() ? NoBoundaries : Retiring->second)
			{
				const auto Retire = AddImageBoundary(Resource, false);
				ImageRetirements.emplace(Resource, Retire);
				// Includes every real user, not merely the last node in linear order.
				for (const auto User : Plan.mRequests[Resource].mLastUseNodes)
				{
					const auto Found = Passes.find(User);
					if (Found == Passes.end())
					{
						return MakeArdaInductorRuntimeError("An image retirement precedes an actual user.");
					}
					Frame->mLowered->AddDependency(Found->second, Retire);
				}
			}
		}
		const auto AddDependency = [&](FArdaGraphNodeHandle Producer, FArdaGraphNodeHandle Consumer) -> FArdaRHIStatus
		{
			const auto P = Passes.find(Producer.GetIndex()), C = Passes.find(Consumer.GetIndex());
			if (P == Passes.end() || C == Passes.end() || P->second == C->second)
			{
				return {};
			}
			if (C->second < P->second)
			{
				return MakeArdaInductorRuntimeError("Lowering encountered a dependency against schedule order.");
			}
			Frame->mLowered->AddDependency(P->second, C->second);
			return {};
		};

		for (const auto& Edge : Graph.mCompile.mDispatchDependencies)
		{
			const auto Producer = Graph.mCompile.mDispatches[Edge.first].mNodes.front();
			const auto Consumer = Graph.mCompile.mDispatches[Edge.second].mNodes.front();
			if (auto Status = AddDependency(Producer, Consumer); !Status)
			{
				return Status;
			}
		}
		for (const auto& Activation : Plan.mAliasActivations)
		{
			if (AliasedImages.count(Activation.mResource))
			{
				continue;
			}
			const auto Consumer = Passes.find(Activation.mConsumer);
			if (Consumer == Passes.end())
			{
				continue;
			}
			const auto Index = Activation.mResource;
			if (Index >= Frame->mBuffers.size() || !Frame->mBuffers[Index])
			{
				return MakeArdaInductorRuntimeError("A placed buffer activation has no physical resource.");
			}
			Frame->mLowered->mImpl->mReusableAliasActivations.push_back(
			    {Consumer->second, EArdaGraphResourceType::Buffer, Frame->mBuffers[Index]->GetHandle().GetIndex()});
		}
		(void)Frame->mLowered->Finalize();
		// Complete the reusable boundary once, before publishing the immutable plan.
		// Equal-state transitions still matter when the last use owned a different
		// queue/family. Physical lowering derives the actual before-state and adds
		// the release/acquire and queue wait; an ordinary state equality is insufficient.
		auto& Lowered = *Frame->mLowered->mImpl;
		auto& Epilogue = Lowered.mPasses.Get(Lowered.mPlan.mEpilogue).GetState();
		eastl::unordered_set<uint32_t> RetiredTextureHandles;
		for (const auto Resource : OrderedAliasedImages)
		{
			if (!ImageRetirements.count(Resource))
			{
				return MakeArdaInductorRuntimeError("An aliased image has no retirement boundary.");
			}
			RetiredTextureHandles.insert(Frame->mTextures[Resource]->GetHandle().GetIndex());
		}
		Epilogue.mTextureTransitions.erase(eastl::remove_if(Epilogue.mTextureTransitions.begin(),
		                                       Epilogue.mTextureTransitions.end(),
		                                       [&](const auto& Transition)
		                                       {
			                                       return RetiredTextureHandles.count(Transition.mTexture.GetIndex()) !=
			                                           0;
		                                       }),
		    Epilogue.mTextureTransitions.end());
		for (const auto& Buffer : Lowered.mBuffers.GetEntries())
		{
			if (Buffer->GetFirstUse().IsValid() && Buffer->GetFirstUse() != Lowered.mPlan.mEpilogue &&
			    eastl::none_of(Epilogue.mBufferTransitions.begin(),
			        Epilogue.mBufferTransitions.end(),
			        [&Buffer](const auto& Transition)
			        {
				        return Transition.mBuffer == Buffer->GetHandle();
			        }))
			{
				Epilogue.mBufferTransitions.push_back(
				    {Buffer->GetHandle(), Buffer->GetFinalState(), Buffer->GetFinalState()});
			}
		}
		for (const auto& Texture : Lowered.mTextures.GetEntries())
		{
			if (RetiredTextureHandles.count(Texture->GetHandle().GetIndex()) || !Texture->GetFirstUse().IsValid() ||
			    Texture->GetFirstUse() == Lowered.mPlan.mEpilogue)
			{
				continue;
			}
			VisitInductorTextureCells(Texture->GetDesc(),
			    {},
			    [&](const auto& Cell, size_t)
			    {
				    const bool Present = eastl::any_of(Epilogue.mTextureTransitions.begin(),
				        Epilogue.mTextureTransitions.end(),
				        [&Texture, &Cell](const auto& Transition)
				        {
					        return Transition.mTexture == Texture->GetHandle() && Transition.mSubresources == Cell;
				        });
				    if (!Present)
				    {
					    Epilogue.mTextureTransitions.push_back(
					        {Texture->GetHandle(), Cell, Texture->GetFinalState(), Texture->GetFinalState()});
				    }
			    });
		}
		return {};
	}
}

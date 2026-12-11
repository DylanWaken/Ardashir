#include "Inductor/Compiler/ArdaInductorPch.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Inductor/Runtime/ArdaDependencyExecutionContext.h"
#include "Inductor/Compiler/ArdaInductorCommandProgram.h"
#include "Inductor/Rules/ArdaInductorResourceStates.h"

#include <EASTL/algorithm.h>
#include <EASTL/sort.h>
#include <EASTL/unordered_set.h>
#include <cstring>

namespace arda
{
	namespace
	{
		bool SameAttachment(const FArdaRHIFramebufferTarget& A, const FArdaRHIFramebufferTarget& B)
		{
			return A.mTexture == B.mTexture && A.mAttachment.mSubresources == B.mAttachment.mSubresources &&
			    A.mAttachment.mFormat == B.mAttachment.mFormat && A.mAttachment.mbReadOnly == B.mAttachment.mbReadOnly;
		}

		bool SameFramebuffer(const FArdaRHIFramebufferRef& A, const FArdaRHIFramebufferRef& B)
		{
			if (A == B)
			{
				return true;
			}
			if (!A || !B)
			{
				return false;
			}
			const auto& Left = A->GetDesc();
			const auto& Right = B->GetDesc();
			if (Left.mColorAttachments.size() != Right.mColorAttachments.size() ||
			    !SameAttachment(Left.mDepthAttachment, Right.mDepthAttachment))
			{
				return false;
			}
			for (size_t Index = 0; Index < Left.mColorAttachments.size(); ++Index)
			{
				if (!SameAttachment(Left.mColorAttachments[Index], Right.mColorAttachments[Index]))
				{
					return false;
				}
			}
			return true;
		}

		bool SameBindingSet(const FArdaRHIBindingSetRef& A, const FArdaRHIBindingSetRef& B)
		{
			if (A == B)
			{
				return true;
			}
			if (!A || !B)
			{
				return false;
			}
			const auto& Left = A->GetDesc();
			const auto& Right = B->GetDesc();
			if (Left.mVariableDescriptorCount != Right.mVariableDescriptorCount ||
			    Left.mItems.size() != Right.mItems.size() ||
			    (Left.mLayout != Right.mLayout &&
			        (!Left.mLayout || !Right.mLayout || !(Left.mLayout->GetDesc() == Right.mLayout->GetDesc()))))
			{
				return false;
			}
			for (size_t Index = 0; Index < Left.mItems.size(); ++Index)
			{
				const auto& L = Left.mItems[Index];
				const auto& R = Right.mItems[Index];
				if (L.mSlot != R.mSlot || L.mArrayElement != R.mArrayElement || L.mType != R.mType ||
				    L.mResource != R.mResource || !(L.mView == R.mView))
				{
					return false;
				}
			}
			return true;
		}

		bool SameState(const FArdaRHIGraphicsState& A, const FArdaRHIGraphicsState& B)
		{
			if ((A.mPipeline != B.mPipeline &&
			        (!A.mPipeline || !B.mPipeline || !(A.mPipeline->GetDesc() == B.mPipeline->GetDesc()))) ||
			    !SameFramebuffer(A.mFramebuffer, B.mFramebuffer) || A.mBindings.size() != B.mBindings.size() ||
			    A.mIndexBuffer != B.mIndexBuffer || A.mIndexFormat != B.mIndexFormat ||
			    A.mIndexOffset != B.mIndexOffset || A.mVertexBuffers.size() != B.mVertexBuffers.size() ||
			    A.mViewports.size() != B.mViewports.size() || A.mScissors.size() != B.mScissors.size())
			{
				return false;
			}
			for (size_t Index = 0; Index < A.mBindings.size(); ++Index)
			{
				if (!SameBindingSet(A.mBindings[Index], B.mBindings[Index]))
				{
					return false;
				}
			}
			for (size_t Index = 0; Index < A.mVertexBuffers.size(); ++Index)
			{
				const auto& Left = A.mVertexBuffers[Index];
				const auto& Right = B.mVertexBuffers[Index];
				if (Left.mBuffer != Right.mBuffer || Left.mSlot != Right.mSlot || Left.mOffset != Right.mOffset)
				{
					return false;
				}
			}
			for (size_t Index = 0; Index < A.mViewports.size(); ++Index)
			{
				const auto& Left = A.mViewports[Index];
				const auto& Right = B.mViewports[Index];
				if (Left.mMinX != Right.mMinX || Left.mMaxX != Right.mMaxX || Left.mMinY != Right.mMinY ||
				    Left.mMaxY != Right.mMaxY || Left.mMinZ != Right.mMinZ || Left.mMaxZ != Right.mMaxZ)
				{
					return false;
				}
			}
			for (size_t Index = 0; Index < A.mScissors.size(); ++Index)
			{
				const auto& Left = A.mScissors[Index];
				const auto& Right = B.mScissors[Index];
				if (Left.mMinX != Right.mMinX || Left.mMaxX != Right.mMaxX || Left.mMinY != Right.mMinY ||
				    Left.mMaxY != Right.mMaxY)
				{
					return false;
				}
			}
			return true;
		}

		template <class Record, class Handle, class Access>
		auto ResolveResourceForPass(FArdaInductorCommandProgram::FArdaImpl& Graph,
		    FArdaInductorCommandHandle Pass,
		    Record* Resource,
		    const TArdaInductorRecordStore<Record, Handle>& Records,
		    eastl::vector<Access> FArdaInductorCommandState::* Accesses,
		    Handle Access::* ResourceHandle)
		{
			std::lock_guard<std::mutex> Lock(Graph.mPassAccessMutex);
			const auto* Command = Graph.mPasses.TryGet(Pass);
			if (!Resource || !Command || !Graph.mActivePassAccess.count(Pass.GetIndex()) ||
			    Records.TryGet(Resource->GetHandle()) != Resource || !Resource->GetResource())
			{
				ARDA_CHECK_MSG("A pass requested an unavailable Inductor resource.");
			}
			const auto& Declared = Command->GetState().*Accesses;
			if (eastl::none_of(Declared.begin(),
			        Declared.end(),
			        [&](const auto& State)
			        {
				        return State.*ResourceHandle == Resource->GetHandle();
			        }))
			{
				ARDA_CHECK_MSG("A pass requested a resource absent from its declared accesses.");
			}
			return Resource->GetResource().Get();
		}
	}

	bool TryMergeArdaGraphicsInstances(FArdaGraphicsWork& Accumulated, const FArdaGraphicsWork& Next) noexcept
	{
		const auto& Left = Accumulated.mDraw;
		const auto& Right = Next.mDraw;
		const uint64_t LeftEnd = uint64_t(Left.mStartInstance) + Left.mInstanceCount;
		const uint64_t RightEnd = uint64_t(Right.mStartInstance) + Right.mInstanceCount;
		const uint64_t CombinedCount = uint64_t(Left.mInstanceCount) + Right.mInstanceCount;
		if (Accumulated.mbIndexed != Next.mbIndexed || Left.mVertexCount == 0 ||
		    Left.mVertexCount != Right.mVertexCount || Left.mStartIndex != Right.mStartIndex ||
		    Left.mStartVertex != Right.mStartVertex || Left.mInstanceCount == 0 || Right.mInstanceCount == 0 ||
		    LeftEnd != Right.mStartInstance || RightEnd > uint64_t(UINT32_MAX) + 1 || CombinedCount > UINT32_MAX ||
		    !SameState(Accumulated.mState, Next.mState))
		{
			return false;
		}
		Accumulated.mDraw.mInstanceCount = static_cast<uint32_t>(CombinedCount);
		return true;
	}

	void FArdaInductorCommandProgram::BeginPassAccess(FArdaInductorCommandHandle Pass)
	{
		std::lock_guard<std::mutex> Lock(mImpl->mPassAccessMutex);
		const FArdaInductorCommand* PassRecord = mImpl->mPasses.TryGet(Pass);
		if (!mImpl->mbExecutionStarted || mImpl->mbExecuted || mImpl->mbFailed || PassRecord == nullptr ||
		    PassRecord->GetState().mbSentinel || !mImpl->mActivePassAccess.insert(Pass.GetIndex()).second)
		{
			ARDA_CHECK_MSG("A Inductor command physical-access gate cannot be opened.");
		}
	}

	void FArdaInductorCommandProgram::EndPassAccess(FArdaInductorCommandHandle Pass) noexcept
	{
		std::lock_guard<std::mutex> Lock(mImpl->mPassAccessMutex);
		mImpl->mActivePassAccess.erase(Pass.GetIndex());
	}

	IArdaRHITexture* FArdaInductorCommandProgram::ResolveTextureForPass(FArdaInductorCommandHandle Pass,
	    FArdaInductorTexture* Texture) const
	{
		return ResolveResourceForPass(*mImpl,
		    Pass,
		    Texture,
		    mImpl->mTextures,
		    &FArdaInductorCommandState::mTextureStates,
		    &FArdaInductorTextureAccess::mTexture);
	}

	IArdaRHIBuffer* FArdaInductorCommandProgram::ResolveBufferForPass(FArdaInductorCommandHandle Pass,
	    FArdaInductorBuffer* Buffer) const
	{
		return ResolveResourceForPass(*mImpl,
		    Pass,
		    Buffer,
		    mImpl->mBuffers,
		    &FArdaInductorCommandState::mBufferStates,
		    &FArdaInductorBufferAccess::mBuffer);
	}

	IArdaRHIAccelStruct* FArdaInductorCommandProgram::ResolveAccelStructForPass(FArdaInductorCommandHandle Pass,
	    FArdaInductorAccelerationStructure* AccelStruct) const
	{
		return ResolveResourceForPass(*mImpl,
		    Pass,
		    AccelStruct,
		    mImpl->mAccelStructs,
		    &FArdaInductorCommandState::mAccelStructStates,
		    &FArdaInductorAccelerationStructureAccess::mAccelStruct);
	}

	FArdaInductorPassContext::FArdaInductorPassContext(FArdaInductorCommandProgram& Program,
	    FArdaInductorCommandHandle Command,
	    IArdaRHICommandList& Commands,
	    EArdaRHIQueueType Queue)
	    : mUnsafeRawCommandList(Commands),
	      mQueue(Queue),
	      mGraph(Program),
	      mPass(Command)
	{
		mGraph.BeginPassAccess(mPass);
	}

	FArdaInductorPassContext::~FArdaInductorPassContext() noexcept
	{
		mGraph.EndPassAccess(mPass);
	}

	IArdaRHITexture* FArdaInductorPassContext::GetTexture(FArdaInductorTexture* Resource) const
	{
		return mGraph.ResolveTextureForPass(mPass, Resource);
	}

	IArdaRHIBuffer* FArdaInductorPassContext::GetBuffer(FArdaInductorBuffer* Resource) const
	{
		return mGraph.ResolveBufferForPass(mPass, Resource);
	}

	IArdaRHIAccelStruct* FArdaInductorPassContext::GetAccelStruct(FArdaInductorAccelerationStructure* Resource) const
	{
		return mGraph.ResolveAccelStructForPass(mPass, Resource);
	}

	FArdaInductorRecordFunction FArdaInductorRuntime::MakeNodeRecorder(const eastl::vector<FArdaGraphNodeHandle>& Nodes,
	    FArdaRHITimerQueryRef Timer,
	    eastl::shared_ptr<FArdaInductorGraphBinding> Binding,
	    FArdaInductorFrame* FramePtr)
	{
		return [Nodes, Timer, Binding, FramePtr](FArdaInductorPassContext& PassContext)
		{
			auto* GraphPtr = Binding->mGraph;
			const bool SampleTiming = FramePtr->mActive && FramePtr->mActive->mbSampleTiming;
			const bool RecordTimer =
			    Timer && SampleTiming && bool(PassContext.mUnsafeRawCommandList.BeginTimerQuery(*Timer));
			const auto DropTimer = [&]
			{
				auto& State = *FramePtr->mActive;
				std::lock_guard<std::mutex> Lock(State.mMutex);
				State.mTimers.erase(eastl::remove_if(State.mTimers.begin(),
				                        State.mTimers.end(),
				                        [&](const auto& Pending)
				                        {
					                        return Pending.mQuery == Timer;
				                        }),
				    State.mTimers.end());
			};
			if (Timer && SampleTiming && !RecordTimer)
			{
				// An unrecorded query stays idle and can never become available.
				DropTimer();
			}
			FArdaDependencyExecutionContext Context;
			Context.mGraph = GraphPtr;
			Context.mFrame = FramePtr;
			Context.mPass = &PassContext;
			if (GraphPtr->mTopology.TryGetNode(Nodes.front())->mPayload.mDefinition->mKind ==
			    EArdaDependencyNodeKind::Native)
			{
				FArdaNativeComputeSession Session;
				auto& Commands = PassContext.mUnsafeRawCommandList;
				for (auto Handle : Nodes)
				{
					Context.mNode = Handle;
					const auto& Node = GraphPtr->mTopology.TryGetNode(Handle)->mPayload;
					auto Prepared = Node.mDefinition->mPrepareNative(Context,
					    GraphPtr->mCompile.mNodes.at(Handle).mParameters.get());
					PassContext.ReportStatus(Prepared ? Session.Append(eastl::move(Prepared.mValue), Commands)
					                                  : eastl::move(Prepared.mStatus));
					if (!PassContext.GetStatus())
					{
						return;
					}
				}
				PassContext.ReportStatus(Session.Flush(Commands));
			}
			else
			{
				FArdaGraphicsWork Pending;
				FArdaGraphNodeHandle PendingNode;
				uint32_t PendingGroup = UINT32_MAX;
				const auto Flush = [&]()
				{
					if (!PendingNode)
					{
						return;
					}
					Context.mNode = PendingNode;
					PassContext.ReportStatus(Context.SetGraphicsState(eastl::move(Pending.mState)));
					if (PassContext.GetStatus())
					{
						if (Pending.mbIndexed)
						{
							Context.GetCommands().DrawIndexed(Pending.mDraw);
						}
						else
						{
							Context.GetCommands().Draw(Pending.mDraw);
						}
						FramePtr->mRecordedGraphicsDrawCount.fetch_add(1, std::memory_order_relaxed);
					}
					PendingNode = {};
				};
				for (auto Handle : Nodes)
				{
					const auto Candidate = FramePtr->mInstancingGroups.find(Handle.GetIndex());
					const auto Group = Candidate == FramePtr->mInstancingGroups.end() ? UINT32_MAX : Candidate->second;
					if (Group == UINT32_MAX || Group != PendingGroup)
					{
						Flush();
					}
					if (!PassContext.GetStatus())
					{
						return;
					}
					Context.mNode = Handle;
					const auto& Node = GraphPtr->mTopology.TryGetNode(Handle)->mPayload;
					if (!Node.mGraphicsStages.empty())
					{
						FArdaGraphicsWork Work;
						for (size_t StageIndex = 0; StageIndex < Node.mGraphicsStages.size(); ++StageIndex)
						{
							const auto& Stage =
							    GraphPtr->mTopology.TryGetNode(Node.mGraphicsStages[StageIndex])->mPayload;
							PassContext.ReportStatus(Stage.mDefinition->mConfigureGraphics(Context,
							    GraphPtr->mCompile.mNodes.at(Handle).mGraphicsStageParameters[StageIndex].get(),
							    Work));
							if (!PassContext.GetStatus())
							{
								return;
							}
						}
						const bool Meshlet = GraphPtr->GetNodeDescription(Node).mPipelines.front().mKind ==
						    EArdaPipelineStateKind::Meshlet;
						if (Meshlet)
						{
							PassContext.ReportStatus(Context.SetMeshletState(eastl::move(Work.mMeshletState)));
							if (PassContext.GetStatus())
							{
								PassContext.ReportStatus(Context.GetCommands().DispatchMesh(Work.mMeshGroupCountX,
								    Work.mMeshGroupCountY,
								    Work.mMeshGroupCountZ));
							}
						}
						else
						{
							const auto* Pipeline = Context.GetPipeline();
							if (!Pipeline || !Pipeline->mGraphics)
							{
								PassContext.ReportStatus(
								    MakeArdaInductorRuntimeError("Missing compiled graphics pipeline slot."));
								return;
							}
							// Compare the actual compiler-owned state used by SetGraphicsState.
							Work.mState.mPipeline = Pipeline->mGraphics;
							Work.mState.mFramebuffer = Context.GetFramebuffer();
							Work.mState.mBindings = Context.GetBindings();
							if (PendingNode && TryMergeArdaGraphicsInstances(Pending, Work))
							{
								FramePtr->mMergedGraphicsDrawCount.fetch_add(1, std::memory_order_relaxed);
							}
							else
							{
								Flush();
								if (!PassContext.GetStatus())
								{
									return;
								}
								Pending = eastl::move(Work);
								PendingNode = Handle;
								PendingGroup = Group;
							}
						}
					}
					else if (Node.mDefinition->mRecord)
					{
						PassContext.ReportStatus(
						    Node.mDefinition->mRecord(Context, GraphPtr->mCompile.mNodes.at(Handle).mParameters.get()));
					}
					if (!PassContext.GetStatus())
					{
						return;
					}
				}
				Flush();
				if (!PassContext.GetStatus())
				{
					return;
				}
			}

			if (RecordTimer)
			{
				if (auto Status = PassContext.mUnsafeRawCommandList.EndTimerQuery(*Timer); !Status)
				{
					DropTimer();
					// A provider may retain an unfinished native query. Do not submit that recording.
					PassContext.ReportStatus(eastl::move(Status));
				}
			}
		};
	}
}

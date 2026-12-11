#include "Inductor/Compiler/ArdaInductorPch.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Inductor/Compiler/ArdaInductorCommandProgram.h"
#include "Inductor/Compiler/ArdaInductorPipelineCompiler.h"
#include "Inductor/Rules/ArdaInductorPipelineInternal.h"
#include "Inductor/Rules/ArdaInductorResourceStates.h"
#include "Inductor/Runtime/ArdaDependencyExecutionContext.h"

#include <EASTL/algorithm.h>
#include <EASTL/sort.h>
#include <EASTL/unordered_set.h>
#include <cstring>
#include <exception>

namespace arda
{
	TArdaRHIResult<FArdaInductorResolvedPipeline> ResolveArdaInductorPipeline(FArdaPipelineStateCache& Cache,
	    const FArdaInductorPipelinePattern& Pattern,
	    const FArdaRHIFramebufferRef& Framebuffer)
	{
		using namespace pipeline_detail;
		const auto Key = ConfigurationKey(Pattern.mConfiguration);
		if (!Key.mbValid || !Pattern.mStableKey || Pattern.mStableKey != Key.Finish())
		{
			return {{}, Invalid("Pipeline pattern was modified after inference or has no stable identity.")};
		}
		FArdaInductorResolvedPipeline Result;
		Result.mKind = Pattern.mConfiguration.mKind;
		Result.mStableKey = Pattern.mStableKey;
		FArdaRHIStatus Status;
		const auto& C = Pattern.mConfiguration;
		switch (Result.mKind)
		{
		case EArdaPipelineStateKind::Compute:
			Status = Cache.GetOrCreateCompute(C.mCompute, Result.mCompute);
			break;
		case EArdaPipelineStateKind::Graphics:
			Status = Cache.GetOrCreateGraphics(C.mGraphics, Framebuffer, Result.mGraphics);
			break;
		case EArdaPipelineStateKind::Meshlet:
			Status = Cache.GetOrCreateMeshlet(C.mMeshlet, Framebuffer, Result.mMeshlet);
			break;
		case EArdaPipelineStateKind::RayTracing:
			Status = Cache.GetOrCreateRayTracing(C.mRayTracing, Result.mRayTracing);
			break;
		case EArdaPipelineStateKind::WorkGraph:
			Status = Cache.GetOrCreateWorkGraph(C.mWorkGraph, Result.mWorkGraph);
			break;
		default:
			return {{}, Invalid("Unknown pipeline kind.")};
		}
		if (!Status)
		{
			return {{}, Status};
		}
		auto Concrete = C;
		switch (Result.mKind)
		{
		case EArdaPipelineStateKind::Compute:
			Concrete.mCompute.mDesc = Result.mCompute->GetDesc();
			break;
		case EArdaPipelineStateKind::Graphics:
			Concrete.mGraphics.mDesc = Result.mGraphics->GetDesc();
			break;
		case EArdaPipelineStateKind::Meshlet:
			Concrete.mMeshlet.mDesc = Result.mMeshlet->GetDesc();
			break;
		case EArdaPipelineStateKind::RayTracing:
			Concrete.mRayTracing.mDesc = Result.mRayTracing->GetDesc();
			break;
		case EArdaPipelineStateKind::WorkGraph:
			Concrete.mWorkGraph.mDesc = Result.mWorkGraph->GetDesc();
			break;
		}
		Result.mStableKey = ConfigurationKey(Concrete).Finish();
		return {eastl::move(Result), {}};
	}

	namespace
	{
		FArdaRHIStatus MaterializeFrame(FArdaDependencyGraph::FArdaImpl& Graph,
		    FArdaInductorRuntime& Runtime,
		    const FArdaMemoryPlan& Plan,
		    uint32_t FrameIndex,
		    FArdaRHICommandListRef& ImportStateQuery,
		    eastl::unique_ptr<FArdaInductorFrame>& Frame)
		{
			auto Storage = MaterializeArdaMemory(*Graph.mCompile.mExecution->mDevice,
			    Plan,
			    FrameIndex ? &Runtime.mFrames.front()->mMemory : nullptr);
			if (!Storage)
			{
				return Storage.mStatus;
			}
			Frame = eastl::make_unique<FArdaInductorFrame>();
			Frame->mIndex = FrameIndex;
			Frame->mMemory = eastl::move(Storage.mValue);
			Frame->mLowered = eastl::make_unique<FArdaInductorCommandProgram>(Graph.mCompile.mExecution->mDevice);
			Frame->mBuffers.resize(Plan.mRequests.size());
			Frame->mTextures.resize(Plan.mRequests.size());
			Frame->mAccelerationStructures.resize(Plan.mRequests.size());
			for (size_t Index = 0; Index < Plan.mRequests.size(); ++Index)
			{
				if (Plan.mRequests[Index].mFirstUseNodes.empty())
				{
					continue;
				}
				const auto Name = Index < Graph.mResources.size()
				    ? Graph.mResources[Index].mName
				    : eastl::string("Inductor workspace ") + eastl::to_string(Index);
				if (Frame->mMemory.mBuffers[Index])
				{
					Frame->mBuffers[Index] = Frame->mLowered->BindBuffer(Frame->mMemory.mBuffers[Index],
					    NormalizeInitialState(Frame->mMemory.mBuffers[Index]->GetDesc().mInitialState),
					    Name);
				}
				if (Frame->mMemory.mAccelerationStructures[Index])
				{
					Frame->mAccelerationStructures[Index] =
					    Frame->mLowered->BindAccelerationStructure(Frame->mMemory.mAccelerationStructures[Index],
					        EArdaRHIResourceState::AccelStructRead,
					        Name);
				}
				if (Frame->mMemory.mTextures[Index])
				{
					auto State = NormalizeInitialState(Frame->mMemory.mTextures[Index]->GetDesc().mInitialState);
					if (Plan.mRequests[Index].mExternalTexture)
					{
						if (!ImportStateQuery)
						{
							auto Created =
							    Graph.mCompile.mExecution->mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
							if (!Created)
							{
								return Created.mStatus;
							}
							ImportStateQuery = eastl::move(Created.mValue);
						}
						const auto Snapshot = ImportStateQuery->QueryTextureState(*Frame->mMemory.mTextures[Index], {});
						if (!Snapshot)
						{
							return Snapshot.mStatus;
						}
						State = Snapshot.mValue.mFacadeState;
						if (!Snapshot.mValue.IsConsistent() || State == EArdaRHIResourceState::Unknown ||
						    State == EArdaRHIResourceState::Discard)
						{
							return MakeArdaInductorRuntimeError(
							    "Imported textures require an initialized, uniform entry state. Initialize the image or acquire its swap-chain image before submitting the graph.");
						}
						if (Snapshot.mValue.mbFacadeQueueOwnerKnown &&
						    Snapshot.mValue.mFacadeQueueOwner != EArdaRHIQueueType::Graphics)
						{
							return MakeArdaInductorRuntimeError(
							    "Imported textures must be handed to the graph on the graphics queue.");
						}
					}
					Frame->mTextures[Index] =
					    Frame->mLowered->BindTexture(Frame->mMemory.mTextures[Index], State, Name);
				}
			}
			return {};
		}

		FArdaRHIStatus PrepareFramePipelines(FArdaDependencyGraph::FArdaImpl& Graph,
		    FArdaInductorFrame* Frame,
		    const eastl::unordered_set<uint32_t>& SkippedNodes)
		{
			if (!Graph.mCompile.mExecution->mPipelineCache)
			{
				Graph.mCompile.mExecution->mPipelineCache =
				    eastl::make_shared<FArdaPipelineStateCache>(Graph.mCompile.mExecution->mDevice);
			}
			for (auto Handle : Graph.mCompile.mExecutionOrder)
			{
				if (SkippedNodes.count(Handle.GetIndex()))
				{
					continue;
				}
				const auto& Node = Graph.mTopology.TryGetNode(Handle)->mPayload;
				const auto& NodeDesc = Graph.GetNodeDescription(Node);
				FArdaInductorPipelineNode Projection;
				Projection.mNodeId = Handle.GetIndex();
				Projection.mContributions = NodeDesc.mPipelineStages;
				for (const auto& Request : NodeDesc.mPipelines)
				{
					Projection.mPipelineBoundaries.push_back(Request.mKind);
				}
				const eastl::vector<FArdaInductorPipelineNode> PipelineNodes{eastl::move(Projection)};
				FArdaRHIFramebufferRef Framebuffer;
				if (!NodeDesc.mColorTargets.empty() || NodeDesc.mDepthTarget)
				{
					FArdaRHIFramebufferDesc Desc;
					Desc.mDebugName = Node.mName;
					const auto Attachment = [&NodeDesc](FArdaDependencyResourceHandle Target, bool bDepth)
					{
						FArdaRHIFramebufferAttachment Result;
						for (const auto& Access : NodeDesc.mAccesses)
						{
							if (Access.mResource != Target)
							{
								continue;
							}
							if ((!bDepth && Access.mState == EArdaRHIResourceState::RenderTarget) ||
							    (bDepth &&
							        (Access.mState == EArdaRHIResourceState::DepthRead ||
							            Access.mState == EArdaRHIResourceState::DepthWrite)))
							{
								Result.mSubresources = Access.mTextureRange;
								Result.mbReadOnly = bDepth && Access.mState == EArdaRHIResourceState::DepthRead;
								break;
							}
						}
						return Result;
					};
					for (auto Target : NodeDesc.mColorTargets)
					{
						if (!Graph.HasResource(Target) || !Frame->mMemory.mTextures[Target.mIndex])
						{
							return MakeArdaInductorRuntimeError("A framebuffer target has no materialized texture.");
						}
						Desc.mColorAttachments.push_back(
						    {Frame->mMemory.mTextures[Target.mIndex], Attachment(Target, false)});
					}
					if (NodeDesc.mDepthTarget)
					{
						const auto Target = NodeDesc.mDepthTarget;
						if (!Graph.HasResource(Target) || !Frame->mMemory.mTextures[Target.mIndex])
						{
							return MakeArdaInductorRuntimeError("A depth target has no materialized texture.");
						}
						Desc.mDepthAttachment.mTexture = Frame->mMemory.mTextures[Target.mIndex];
						Desc.mDepthAttachment.mAttachment = Attachment(Target, true);
					}
					auto Created = Graph.mCompile.mExecution->mDevice->CreateFramebuffer(Desc);
					if (!Created)
					{
						return Created.mStatus;
					}
					Framebuffer = Created.mValue;
					Frame->mNodeBindings[Handle.GetIndex()].mFramebuffer = Framebuffer;
				}
				for (auto Request : NodeDesc.mPipelines)
				{
					Request.mTerminalNodeId = Handle.GetIndex();
					if (Request.mSlot.empty())
					{
						Request.mSlot = "default";
					}
					auto& Slots = Frame->mNodeBindings[Handle.GetIndex()].mPipelines;
					if (Slots.count(Request.mSlot))
					{
						return MakeArdaInductorRuntimeError("A node requests duplicate pipeline slots.");
					}
					auto Pattern = InferArdaInductorPipeline(PipelineNodes, Request);
					if (!Pattern)
					{
						return Pattern.mStatus;
					}
					auto Resolved = ResolveArdaInductorPipeline(*Graph.mCompile.mExecution->mPipelineCache,
					    Pattern.mValue,
					    Framebuffer);
					if (!Resolved)
					{
						return Resolved.mStatus;
					}
					Slots.emplace(Request.mSlot, eastl::move(Resolved.mValue));
				}
			}
			return PrepareArdaShaderBindings(Graph, *Frame);
		}

		FArdaRHIStatus InitializeNewPersistentBuffers(FArdaDependencyGraph::FArdaImpl& Graph,
		    const FArdaMemoryPlan& Plan,
		    const FArdaInductorRuntime& Runtime)
		{
			FArdaRHICommandListRef Commands;
			auto& Device = *Graph.mCompile.mExecution->mDevice;
			for (size_t Index = 0; Index < Graph.mResources.size(); ++Index)
			{
				const auto& Initializer = Graph.mResources[Index].mBufferInitializer;
				const auto& Buffer = Runtime.mFrames.front()->mMemory.mBuffers[Index];
				if (Initializer.IsEmpty() || !Buffer || Plan.mRequests[Index].mExternalBuffer)
				{
					continue;
				}
				if (!Commands)
				{
					auto Created = Device.CreateCommandList(EArdaRHIQueueType::Graphics);
					if (!Created)
					{
						return Created.mStatus;
					}
					Commands = eastl::move(Created.mValue);
					if (auto Status = Commands->Open(); !Status)
					{
						return Status;
					}
				}
				if (auto Status = Commands->WriteBuffer(*Buffer, Initializer.GetData(), Initializer.GetSize()); !Status)
				{
					return Status;
				}
				if (auto Status = Commands->SetBufferState(*Buffer, EArdaRHIResourceState::Common); !Status)
				{
					return Status;
				}
			}
			if (!Commands)
			{
				return {};
			}
			if (auto Status = Commands->Close(); !Status)
			{
				return Status;
			}
			const auto Submitted = Device.ExecuteCommandList(Commands);
			if (!Submitted)
			{
				return Submitted.mStatus;
			}
			// Initialization is a cold allocation operation. Publish no pool until its contents
			// are complete; failed preparation discards these allocations and can safely retry.
			return Device.WaitForSubmission(Submitted.mValue);
		}
	}

	FArdaRHIStatus FArdaInductorRuntime::MaterializePlan(FArdaDependencyGraph::FArdaImpl& Graph)
	{
		if (Graph.mCompile.mExecution->mRuntime || !Graph.mCompile.mExecution->mDevice || !Graph.mCompile.mMemoryPlan)
		{
			return MakeArdaInductorRuntimeError(
			    "Materialization requires a compiled plan, a device and no previous physical pool.");
		}

		struct FArdaPreparationGuard
		{
			bool& mExecuting;

			explicit FArdaPreparationGuard(bool& Executing)
			    : mExecuting(Executing)
			{
				mExecuting = true;
			}

			~FArdaPreparationGuard()
			{
				mExecuting = false;
			}
		} Guard(Graph.mbExecuting);

		try
		{
			// Stage host storage before publishing the physical runtime. A failed preparation
			// retains the compiled plan and cannot expose partially committed pools.
			auto PersistentBuffers = Graph.mCompile.mExecution->mPersistentBuffers;
			auto PersistentTextures = Graph.mCompile.mExecution->mPersistentTextures;
			PersistentBuffers.resize(Graph.mResources.size());
			PersistentTextures.resize(Graph.mResources.size());
			// Compilation released the retired pool. Flush deferred native destruction before
			// allocating its replacement, preserving the graph's peak-allocation boundary.
			Graph.mCompile.mExecution->mDevice->RunGarbageCollection();
			if (auto Status = Prepare(Graph, *Graph.mCompile.mMemoryPlan); !Status)
			{
				return Status;
			}
			for (size_t Index = 0; Index < Graph.mResources.size(); ++Index)
			{
				if (Graph.mResources[Index].mbPersistent)
				{
					PersistentBuffers[Index] =
					    Graph.mCompile.mExecution->mRuntime->mFrames.front()->mMemory.mBuffers[Index];
					PersistentTextures[Index] =
					    Graph.mCompile.mExecution->mRuntime->mFrames.front()->mMemory.mTextures[Index];
				}
			}
			Graph.mCompile.mExecution->mPersistentBuffers = eastl::move(PersistentBuffers);
			Graph.mCompile.mExecution->mPersistentTextures = eastl::move(PersistentTextures);
			return {};
		}
		catch (const std::exception& Error)
		{
			Graph.mCompile.mExecution->mRuntime.reset();
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what());
		}
		catch (...)
		{
			Graph.mCompile.mExecution->mRuntime.reset();
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			    "Graph resource preparation threw an exception.");
		}
	}

	FArdaRHIStatus FArdaInductorRuntime::Prepare(FArdaDependencyGraph::FArdaImpl& Graph, const FArdaMemoryPlan& Plan)
	{
		if (!Graph.mCompile.mExecution->mDevice)
		{
			return MakeArdaInductorRuntimeError("Device-bound graph preparation requires a device.");
		}
		if (Graph.mCompile.mExecution->mRuntime)
		{
			return MakeArdaInductorRuntimeError(
			    "Release the previous graph pool before materializing its replacement.");
		}
		if (Plan.mRequests.size() < Graph.mResources.size() || !Graph.mOptions.mFramesInFlight)
		{
			return MakeArdaInductorRuntimeError("The memory plan does not cover the graph resource identifier domain.");
		}
		if (Graph.mCompile.mQueues.size() != Graph.mCompile.mExecutionOrder.size())
		{
			return MakeArdaInductorRuntimeError("Compiled graph queue assignment does not cover its schedule.");
		}
		eastl::unordered_set<uint32_t> SkippedNodes;
		for (auto Handle : Graph.mCompile.mExecutionOrder)
		{
			const auto* Record = Graph.mTopology.TryGetNode(Handle);
			if (!Record)
			{
				return MakeArdaInductorRuntimeError("A compiled node handle is stale.");
			}
			const auto& Node = Record->mPayload;
			if (Graph.GetNodeDescription(Node).mbPipelineStageOnly)
			{
				if (!Graph.GetNodeDescription(Node).mAccesses.empty() ||
				    !Graph.GetNodeDescription(Node).mColorTargets.empty() ||
				    Graph.GetNodeDescription(Node).mDepthTarget)
				{
					return MakeArdaInductorRuntimeError("A pipeline-stage-only node cannot access physical resources.");
				}
				SkippedNodes.insert(Handle.GetIndex());
			}
			else if (Node.mDefinition->mKind == EArdaDependencyNodeKind::Synchronization &&
			    !Node.mDefinition->mRecord && Graph.GetNodeDescription(Node).mAccesses.empty())
			{
				// Pure synchronization is represented by contracted dependency edges.
				SkippedNodes.insert(Handle.GetIndex());
			}
		}
		auto Runtime = eastl::make_unique<FArdaInductorRuntime>();
		Runtime->mBinding = eastl::make_shared<FArdaInductorGraphBinding>();
		Runtime->mBinding->mGraph = &Graph;
		FArdaRHICommandListRef ImportStateQuery;
		Runtime->mbHasSharedResources = eastl::any_of(Plan.mRequests.begin(),
		    Plan.mRequests.end(),
		    [](const auto& Request)
		    {
			    return !Request.mFirstUseNodes.empty() &&
			        (Request.mbPersistent || Request.mExternalBuffer || Request.mExternalTexture ||
			            Request.mExternalAccelerationStructure);
		    });
		for (uint32_t FrameIndex = 0; FrameIndex < Graph.mOptions.mFramesInFlight; ++FrameIndex)
		{
			eastl::unique_ptr<FArdaInductorFrame> Frame;
			if (auto Status = MaterializeFrame(Graph, *Runtime, Plan, FrameIndex, ImportStateQuery, Frame); !Status)
			{
				return Status;
			}
			if (auto Status = PrepareFramePipelines(Graph, Frame.get(), SkippedNodes); !Status)
			{
				return Status;
			}
			if (auto Status = LowerFrame(Graph, *Runtime, Plan, Frame.get(), SkippedNodes); !Status)
			{
				return Status;
			}
			Runtime->mFrames.push_back(eastl::move(Frame));
		}
		if (auto Status = InitializeNewPersistentBuffers(Graph, Plan, *Runtime); !Status)
		{
			return Status;
		}
		Graph.mCompile.mExecution->mRuntime = eastl::move(Runtime);
		return {};
	}
}

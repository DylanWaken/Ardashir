#include "Inductor/Compiler/ArdaInductorCompilerInternal.h"
#include "Inductor/Compiler/ArdaInductorInstancingRules.h"
#include "Inductor/Rules/ArdaInductorPipelineInternal.h"

namespace arda
{
	namespace
	{
		struct FArdaBatchAccess
		{
			EArdaRHIResourceState mState{};
			uint64_t mBegin = 0, mEnd = 0;
			bool mbWrite = false;
		};

		TArdaRHIResult<eastl::vector<uint8_t>> PipelineKey(const FArdaDependencyGraph::FArdaImpl& Graph,
		    FArdaGraphNodeHandle Handle)
		{
			const auto& Desc = Graph.mCompile.mNodes.at(Handle).mDesc;
			if (Desc.mPipelines.empty())
			{
				return {};
			}
			FArdaInductorPipelineNode Projection;
			Projection.mNodeId = Handle.GetIndex();
			Projection.mContributions = Desc.mPipelineStages;
			for (const auto& Request : Desc.mPipelines)
			{
				Projection.mPipelineBoundaries.push_back(Request.mKind);
			}
			pipeline_detail::FArdaPipelineKeyWriter Key;
			Key.Add(Desc.mPipelines.size());
			for (auto Request : Desc.mPipelines)
			{
				Request.mTerminalNodeId = Handle.GetIndex();
				Request.mSlot = Request.mSlot.empty() ? "default" : Request.mSlot;
				const auto Pattern = InferArdaInductorPipeline({Projection}, Request);
				if (!Pattern)
				{
					return {{}, Pattern.mStatus};
				}
				const auto Configuration = pipeline_detail::ConfigurationKey(Pattern.mValue.mConfiguration);
				Key.String(Request.mSlot);
				Key.Add(Configuration.mBytes.size());
				Key.mBytes.insert(Key.mBytes.end(), Configuration.mBytes.begin(), Configuration.mBytes.end());
			}
			// Inferred raster formats can be unspecified until physical framebuffer resolution.
			Key.Add(Desc.mColorTargets.size());
			for (auto Target : Desc.mColorTargets)
			{
				Key.Add(Graph.mResources[Target.mIndex].mTexture.mFormat);
				Key.Add(Graph.mResources[Target.mIndex].mTexture.mSampleCount);
			}
			Key.Add(bool(Desc.mDepthTarget));
			if (Desc.mDepthTarget)
			{
				Key.Add(Graph.mResources[Desc.mDepthTarget.mIndex].mTexture.mFormat);
				Key.Add(Graph.mResources[Desc.mDepthTarget.mIndex].mTexture.mSampleCount);
			}
			return {eastl::move(Key.mBytes), {}};
		}
	}

	FArdaRHIStatus FArdaBatchPipelinesRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		const auto& State = FArdaInductorGraphAccess::State(Graph);
		if (auto Status = inductor_detail::ValidateNodeOrder(State, Result); !Status)
		{
			return Status;
		}
		if (Result.mQueues.size() != Result.mExecutionOrder.size())
		{
			return inductor_detail::Error("Assign queues before batching pipelines.");
		}
		Result.mPipelineBatches.clear();
		eastl::unordered_set<uint32_t> Boundaries;
		for (const auto& Dependency : Result.mMemoryDependencies)
		{
			Boundaries.insert(Dependency.second.GetIndex());
		}
		if (Result.mMemoryPlan)
		{
			for (const auto& Activation : Result.mMemoryPlan->mAliasActivations)
			{
				// First occupants of buffer slots can all activate at the batch head. Reused slots
				// must retain their predecessor boundary; textures have explicit image lifetime passes.
				if (!Activation.mPreviousResources.empty() ||
				    Result.mMemoryPlan->mRequests[Activation.mResource].mKind == EArdaMemoryKind::Texture)
				{
					Boundaries.insert(Activation.mConsumer);
				}
			}
		}
		eastl::unordered_map<uint32_t, FArdaBatchAccess> Accesses;
		eastl::vector<uint8_t> PreviousKey;
		eastl::string PreviousProvider;
		EArdaRHIQueueType PreviousQueue{};
		for (size_t Position = 0; Position < Result.mExecutionOrder.size(); ++Position)
		{
			const auto Handle = Result.mExecutionOrder[Position];
			const auto& Node = State.mTopology.TryGetNode(Handle)->mPayload;
			if (inductor_detail::IsDeclaration(State, Node))
			{
				continue;
			}
			auto Key = PipelineKey(State, Handle);
			if (!Key)
			{
				return Key.mStatus;
			}
			const auto Queue = Result.mQueues[Position];
			eastl::string Provider;
			const bool bNative = Node.mDefinition->mKind == EArdaDependencyNodeKind::Native;
			if (bNative)
			{
				Key.mValue.clear();
				const auto& Route = State.mCompile.mNodes.at(Handle).mNativeRoutes[GetArdaRHIQueueIndex(Queue)];
				if (Route.mSelection && Route.mSelection.mValue == EArdaNativeExecutionMode::ContextSwitching)
				{
					Provider = Route.mProviderId;
				}
			}
			const bool Compatible = bNative
			    ? !Provider.empty() && Provider == PreviousProvider
			    : PreviousProvider.empty() && !Key.mValue.empty() && Key.mValue == PreviousKey;
			bool bJoin = Compatible && Queue == PreviousQueue && !Boundaries.count(Handle.GetIndex());
			for (const auto& Access : State.GetNodeDescription(Node).mAccesses)
			{
				const auto& Resource = State.mResources[Access.mResource.mIndex];
				// Acceleration-structure build state is published at submission boundaries.
				if (Resource.mExternalAccelerationStructure && Access.mAccess != EArdaDependencyAccess::Read)
				{
					bJoin = false;
					Key.mValue.clear();
					Provider.clear();
				}
				const auto Existing = Accesses.find(Access.mResource.mIndex);
				if (!bJoin || Existing == Accesses.end())
				{
					continue;
				}
				const auto& Prior = Existing->second;
				if (Prior.mState != Access.mState)
				{
					bJoin = false;
					continue;
				}
				if (!Prior.mbWrite && Access.mAccess == EArdaDependencyAccess::Read)
				{
					continue;
				}
				// Ordered framebuffer writes need no intervening transition/UAV barrier.
				if (Resource.mbTexture &&
				    (Access.mState == EArdaRHIResourceState::RenderTarget ||
				        Access.mState == EArdaRHIResourceState::DepthWrite))
				{
					continue;
				}
				if (Resource.mbTexture)
				{
					bJoin = false;
					continue;
				}
				const auto Range = Access.mBufferRange.Resolve(Resource.mBuffer);
				if (Range.mByteOffset < Prior.mEnd && Prior.mBegin < Range.mByteOffset + Range.mByteSize)
				{
					bJoin = false;
				}
			}
			if (!bJoin)
			{
				Result.mPipelineBatches.push_back({});
				Accesses.clear();
			}
			Result.mPipelineBatches.back().push_back(Handle);
			for (const auto& Access : State.GetNodeDescription(Node).mAccesses)
			{
				const auto& Resource = State.mResources[Access.mResource.mIndex];
				const auto Range = Resource.mExternalAccelerationStructure ? FArdaRHIBufferRange{0, 1}
				    : Resource.mbTexture                                   ? FArdaRHIBufferRange{0, UINT64_MAX}
				                         : Access.mBufferRange.Resolve(Resource.mBuffer);
				const auto Added = Accesses.emplace(Access.mResource.mIndex,
				    FArdaBatchAccess{Access.mState,
				        Range.mByteOffset,
				        Range.mByteOffset + Range.mByteSize,
				        Access.mAccess != EArdaDependencyAccess::Read});
				if (!Added.second)
				{
					auto& Value = Added.first->second;
					Value.mBegin = eastl::min(Value.mBegin, Range.mByteOffset);
					Value.mEnd = eastl::max(Value.mEnd, Range.mByteOffset + Range.mByteSize);
					Value.mbWrite |= Access.mAccess != EArdaDependencyAccess::Read;
				}
			}
			PreviousKey = eastl::move(Key.mValue);
			PreviousProvider = eastl::move(Provider);
			PreviousQueue = Queue;
		}
		return {};
	}

	namespace
	{
		bool SameBindings(const FArdaDependencyNodeDesc& A, const FArdaDependencyNodeDesc& B)
		{
			if (A.mShaderBindings.size() != B.mShaderBindings.size() || A.mAccesses.size() != B.mAccesses.size() ||
			    A.mColorTargets != B.mColorTargets || A.mDepthTarget != B.mDepthTarget)
			{
				return false;
			}
			for (size_t Index = 0; Index < A.mAccesses.size(); ++Index)
			{
				const auto& Left = A.mAccesses[Index];
				const auto& Right = B.mAccesses[Index];
				if (Left.mResource != Right.mResource || Left.mAccess != Right.mAccess || Left.mState != Right.mState ||
				    !(Left.mBufferRange == Right.mBufferRange) || !(Left.mTextureRange == Right.mTextureRange))
				{
					return false;
				}
			}
			for (size_t Index = 0; Index < A.mShaderBindings.size(); ++Index)
			{
				const auto& Left = A.mShaderBindings[Index];
				const auto& Right = B.mShaderBindings[Index];
				if (Left.mMetadata != Right.mMetadata || Left.mPipelineSlot != Right.mPipelineSlot ||
				    Left.mResources.size() != Right.mResources.size() || Left.mValues.size() != Right.mValues.size())
				{
					return false;
				}
				for (size_t Resource = 0; Resource < Left.mResources.size(); ++Resource)
				{
					const auto& L = Left.mResources[Resource];
					const auto& R = Right.mResources[Resource];
					if (L.mMember != R.mMember || L.mResource != R.mResource || L.mArrayElement != R.mArrayElement ||
					    L.mAccess != R.mAccess || !(L.mView == R.mView) || L.mSampler != R.mSampler)
					{
						return false;
					}
				}
				for (size_t Value = 0; Value < Left.mValues.size(); ++Value)
				{
					if (Left.mValues[Value].mMember != Right.mValues[Value].mMember ||
					    Left.mValues[Value].mBytes != Right.mValues[Value].mBytes)
					{
						return false;
					}
				}
			}
			return true;
		}

		bool CanInstance(const FArdaDependencyGraph::FArdaImpl& Graph, const FArdaDependencyNode& Node)
		{
			const auto& Desc = Graph.GetNodeDescription(Node);
			if (Node.mGraphicsStages.empty() || Desc.mPipelines.size() != 1 ||
			    Desc.mPipelines.front().mKind != EArdaPipelineStateKind::Graphics || !Desc.mBindlessTables.empty() ||
			    !Desc.mShaderTables.empty() || Desc.mWorkspaceBytes || Desc.mTransientWorkspaceBytes)
			{
				return false;
			}
			for (auto StageHandle : Node.mGraphicsStages)
			{
				const auto* Stage = Graph.mTopology.TryGetNode(StageHandle);
				if (!Stage || !Stage->mPayload.mDefinition ||
				    Stage->mPayload.mDefinition->mGraphicsInstancing != EArdaGraphicsInstancing::ContiguousInstances)
				{
					return false;
				}
			}
			for (const auto& Access : Desc.mAccesses)
			{
				if (Access.mAccess == EArdaDependencyAccess::Read)
				{
					continue;
				}
				const bool bColor = Access.mState == EArdaRHIResourceState::RenderTarget &&
				    eastl::find(Desc.mColorTargets.begin(), Desc.mColorTargets.end(), Access.mResource) !=
				        Desc.mColorTargets.end();
				const bool bDepth =
				    Access.mState == EArdaRHIResourceState::DepthWrite && Desc.mDepthTarget == Access.mResource;
				if ((!bColor && !bDepth) || Access.mAccess == EArdaDependencyAccess::AutoDeduction)
				{
					return false;
				}
			}
			for (const auto& Bindings : Desc.mShaderBindings)
			{
				for (const auto& Value : Bindings.mValues)
				{
					// Descriptor indices are patched per node. Equal declarations do not establish equal bytes.
					if (!Value.mDescriptorIndices.empty())
					{
						return false;
					}
				}
			}
			return true;
		}
	}

	FArdaRHIStatus FArdaMergeDrawInstancesRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		const auto& State = FArdaInductorGraphAccess::State(Graph);
		if (auto Status = inductor_detail::ValidateNodeOrder(State, Result); !Status)
		{
			return Status;
		}
		Result.mInstancedDraws.clear();
		eastl::unordered_set<uint32_t> Batched;
		for (const auto& Batch : Result.mPipelineBatches)
		{
			eastl::vector<FArdaGraphNodeHandle> Candidates;
			const auto Flush = [&]
			{
				if (Candidates.size() > 1)
				{
					Result.mInstancedDraws.push_back(eastl::move(Candidates));
				}
				Candidates.clear();
			};
			for (auto Handle : Batch)
			{
				const auto* Record = State.mTopology.TryGetNode(Handle);
				if (!Record || !Batched.insert(Handle.GetIndex()).second)
				{
					return inductor_detail::Error(
					    "Instancing requires pipeline batches without stale or duplicate nodes.");
				}
				const auto& Node = Record->mPayload;
				if (!CanInstance(State, Node))
				{
					Flush();
					continue;
				}
				if (!Candidates.empty() &&
				    !SameBindings(State.mCompile.mNodes.at(Candidates.back()).mDesc, State.GetNodeDescription(Node)))
				{
					Flush();
				}
				Candidates.push_back(Handle);
			}
			Flush();
		}
		for (auto Handle : Result.mExecutionOrder)
		{
			if (!inductor_detail::IsDeclaration(State, State.mTopology.TryGetNode(Handle)->mPayload) &&
			    !Batched.count(Handle.GetIndex()))
			{
				return inductor_detail::Error("Batch pipelines before merging draw instances.");
			}
		}
		return {};
	}

	FArdaRHIStatus FArdaFlattenGraphRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		const auto Sorted = Graph.GetTopology().TopologicalSort();
		if (!Sorted.IsAcyclic())
		{
			return inductor_detail::Error("Cannot flatten a cyclic graph.");
		}
		Result.mExecutionOrder.clear();
		Result.mCulledNodes.clear();
		for (auto Handle : Sorted.mOrder)
		{
			if (Graph.GetTopology().TryGetNode(Handle)->mPayload.mbCulled)
			{
				Result.mCulledNodes.push_back(Handle);
			}
			else
			{
				Result.mExecutionOrder.push_back(Handle);
			}
		}
		return {};
	}

	FArdaRHIStatus FArdaFlattenDispatchesRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		using namespace inductor_detail;
		const auto& G = FArdaInductorGraphAccess::State(Graph);
		if (auto S = ValidateNodeOrder(G, Result); !S)
		{
			return S;
		}
		const FArdaInductorQueueContext Input{G.mTopology,
		    G.mResources,
		    G.mOptions,
		    G.mCompile.mExecution->mDevice,
		    {},
		    G.mCompile};
		if (auto S = ValidateQueueAssignment(Input, Result); !S)
		{
			return S;
		}
		Result.mDispatches.clear();
		for (auto& Queue : Result.mQueueDispatches)
		{
			Queue.clear();
		}
		Result.mDispatchDependencies.clear();
		Result.mFences.clear();
		eastl::vector<FArdaGraphNodeHandle> Executable;
		eastl::unordered_map<uint32_t, EArdaRHIQueueType> Queues;
		for (size_t Index = 0; Index < Result.mExecutionOrder.size(); ++Index)
		{
			const auto Handle = Result.mExecutionOrder[Index];
			if (!IsDeclaration(G, G.mTopology.TryGetNode(Handle)->mPayload))
			{
				Executable.push_back(Handle);
			}
			Queues.emplace(Handle.GetIndex(), Result.mQueues[Index]);
		}
		size_t Cursor = 0;
		for (const auto& Batch : Result.mPipelineBatches)
		{
			if (Batch.empty())
			{
				return Error("Pipeline batches must not be empty.");
			}
			FArdaInductorDispatch Dispatch;
			Dispatch.mNodes = Batch;
			for (auto Handle : Batch)
			{
				if (Cursor >= Executable.size() || Executable[Cursor++] != Handle)
				{
					return Error("Pipeline batches must partition executable nodes in schedule order.");
				}
			}
			Dispatch.mQueue = Queues.at(Batch.front().GetIndex());
			const auto Id = static_cast<uint32_t>(Result.mDispatches.size());
			Result.mQueueDispatches[GetArdaRHIQueueIndex(Dispatch.mQueue)].push_back(Id);
			Result.mDispatches.push_back(eastl::move(Dispatch));
		}
		if (Cursor != Executable.size())
		{
			return Error("Batch pipelines before flattening dispatches.");
		}
		return {};
	}

	FArdaRHIStatus FArdaResolveFencesRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		using namespace inductor_detail;
		const auto& G = FArdaInductorGraphAccess::State(Graph);
		if (auto S = ValidateNodeOrder(G, Result); !S)
		{
			return S;
		}
		eastl::unordered_map<uint32_t, uint32_t> Dispatches;
		for (uint32_t I = 0; I < Result.mDispatches.size(); ++I)
		{
			for (auto N : Result.mDispatches[I].mNodes)
			{
				if (!G.mTopology.ContainsNode(N) || !Dispatches.emplace(N.GetIndex(), I).second)
				{
					return Error("Dispatches contain a stale or duplicate node.");
				}
			}
		}
		eastl::unordered_map<uint32_t, eastl::vector<FArdaGraphNodeHandle>> Predecessors;
		for (auto E : G.mTopology.GetEdges())
		{
			const auto& Edge = *G.mTopology.TryGetEdge(E);
			Predecessors[Edge.mTo.GetIndex()].push_back(Edge.mFrom);
		}
		for (const auto& E : Result.mMemoryDependencies)
		{
			Predecessors[E.second.GetIndex()].push_back(E.first);
		}
		Result.mDispatchDependencies.clear();
		Result.mFences.clear();
		eastl::unordered_set<uint64_t> DependencyKeys;
		const auto Add = [&](uint32_t P, uint32_t C) -> FArdaRHIStatus
		{
			if (P == C)
			{
				return {};
			}
			if (P >= C || C >= Result.mDispatches.size())
			{
				return Error("Dispatch dependency opposes flattened order.");
			}
			if (DependencyKeys.insert((uint64_t(P) << 32) | C).second)
			{
				Result.mDispatchDependencies.push_back({P, C});
			}
			return {};
		};
		for (auto C : Result.mExecutionOrder)
		{
			const auto Consumer = Dispatches.find(C.GetIndex());
			if (Consumer == Dispatches.end())
			{
				if (!IsDeclaration(G, G.mTopology.TryGetNode(C)->mPayload))
				{
					return Error("An executable node has no dispatch.");
				}
				continue;
			}
			auto Pending = Predecessors[C.GetIndex()];
			eastl::unordered_set<uint32_t> Seen;
			while (!Pending.empty())
			{
				const auto P = Pending.back();
				Pending.pop_back();
				if (!Seen.insert(P.GetIndex()).second)
				{
					continue;
				}
				const auto Producer = Dispatches.find(P.GetIndex());
				if (Producer != Dispatches.end())
				{
					if (auto S = Add(Producer->second, Consumer->second); !S)
					{
						return S;
					}
				}
				else
				{
					const auto& Earlier = Predecessors[P.GetIndex()];
					Pending.insert(Pending.end(), Earlier.begin(), Earlier.end());
				}
			}
		}
		for (const auto& List : Result.mQueueDispatches)
		{
			for (size_t I = 1; I < List.size(); ++I)
			{
				if (auto S = Add(List[I - 1], List[I]); !S)
				{
					return S;
				}
			}
		}
		for (const auto& E : Result.mDispatchDependencies)
		{
			if (Result.mDispatches[E.first].mQueue != Result.mDispatches[E.second].mQueue)
			{
				Result.mFences.push_back({E.first, E.second});
			}
		}
		return {};
	}
}

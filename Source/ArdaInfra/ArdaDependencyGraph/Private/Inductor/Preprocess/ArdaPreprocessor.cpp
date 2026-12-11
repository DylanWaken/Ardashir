#include "Inductor/Preprocess/ArdaPreprocessor.h"
#include "Inductor/Preprocess/ArdaInductorCullingRules.h"
#include "Inductor/Preprocess/ArdaInductorDependencyRules.h"
#include "Graph/Node/ArdaGraphRevisionState.h"
#include "Graph/Node/ArdaGraphRecordingScope.h"
#include "Inductor/Rules/ArdaInductorGraphInternal.h"
#include "Inductor/Rules/ArdaInductorResourceStates.h"

#include <exception>

namespace arda::inductor_detail
{
	FArdaRHIStatus ValidateResourceAccesses(const FArdaDependencyGraph::FArdaImpl& G, bool AllowAutomaticUsage)
	{
		if (!AllowAutomaticUsage)
		{
			if (auto Status = ValidateResourceUsage(G); !Status)
			{
				return Status;
			}
		}
		for (auto H : G.mTopology.GetNodes())
		{
			const auto& Node = G.mTopology.TryGetNode(H)->mPayload;
			if (!Node.mDefinition)
			{
				return Error("A graph node has no executable definition.");
			}
			const auto& Desc = G.GetNodeDescription(Node);
			if (Desc.mbPipelineStageOnly && Desc.mGraphicsStage == EArdaGraphicsStage::None &&
			    Desc.mRayStage == EArdaRHIShaderStage::None &&
			    (!Desc.mAccesses.empty() || !Desc.mColorTargets.empty() || Desc.mDepthTarget ||
			        !Desc.mPipelines.empty()))
			{
				return Error(
				    "Stage-only nodes may contribute shaders but cannot access physical resources or request pipelines.");
			}
			eastl::unordered_map<uint32_t, EArdaRHIResourceState> BufferStates;
			for (const auto& A : Desc.mAccesses)
			{
				if (!G.HasResource(A.mResource))
				{
					return Error("Node references a foreign or missing resource version.");
				}
				const auto& D = G.mResources[A.mResource.mIndex];
				if (A.mAccess != EArdaDependencyAccess::Read && A.mAccess != EArdaDependencyAccess::Write &&
				    A.mAccess != EArdaDependencyAccess::ReadWrite)
				{
					return Error("Node resource access has an invalid direction.");
				}
				if (A.mState == EArdaRHIResourceState::Unknown)
				{
					return Error("Node resource access requires an explicit RHI state.");
				}
				if (D.mExternalKind == EArdaGraphExternalResourceKind::AccelerationStructure)
				{
					if ((A.mState != EArdaRHIResourceState::AccelStructRead &&
					        A.mState != EArdaRHIResourceState::AccelStructWrite) ||
					    ((A.mAccess != EArdaDependencyAccess::Read) !=
					        (A.mState == EArdaRHIResourceState::AccelStructWrite)) ||
					    A.mBufferRange.mByteOffset || A.mBufferRange.mByteSize != ArdaRHIWholeBuffer ||
					    Node.mDefinition->mKind == EArdaDependencyNodeKind::Copy)
					{
						return Error(
						    "Acceleration structure access requires a whole-object AS read or write on a graphics/compute node.");
					}
				}
				else if (!D.mbTexture)
				{
					if (!IsValidBufferRange(A.mBufferRange, D.mBuffer))
					{
						return Error("Node buffer range exceeds its logical resource.");
					}
					auto [State, Inserted] = BufferStates.emplace(A.mResource.mIndex, A.mState);
					if (!Inserted && State->second != A.mState)
					{
						if (IsWriteState(State->second) || IsWriteState(A.mState))
						{
							return Error(
							    "One node requests incompatible buffer states. Disjoint ranges still share native buffer state.");
						}
						State->second = State->second | A.mState;
					}
				}
				else if (!IsValidTextureRange(A.mTextureRange, D.mTexture))
				{
					return Error("Node texture range is empty or exceeds its logical resource.");
				}
			}
			const auto HasFramebufferAccess = [&](FArdaDependencyResourceHandle Resource, bool Depth)
			{
				if (!G.HasResource(Resource) || !G.mResources[Resource.mIndex].mbTexture)
				{
					return false;
				}
				const auto& Tex = G.mResources[Resource.mIndex].mTexture;
				if (!(AllowAutomaticUsage && HasAnyFlags(Tex.mUsage, EArdaRHITextureUsage::AutoDeduction)) &&
				    (Depth ? !HasAnyFlags(Tex.mUsage, EArdaRHITextureUsage::DepthStencil)
				           : !HasAnyFlags(Tex.mUsage, EArdaRHITextureUsage::RenderTarget)))
				{
					return false;
				}
				return eastl::any_of(Desc.mAccesses.begin(),
				    Desc.mAccesses.end(),
				    [&](const auto& Access)
				    {
					    const bool State = Depth ? ((Access.mAccess != EArdaDependencyAccess::Read &&
					                                    Access.mState == EArdaRHIResourceState::DepthWrite) ||
					                                   (Access.mAccess == EArdaDependencyAccess::Read &&
					                                       Access.mState == EArdaRHIResourceState::DepthRead))
					                             : (Access.mAccess != EArdaDependencyAccess::Read &&
					                                   Access.mState == EArdaRHIResourceState::RenderTarget);
					    return Access.mResource == Resource && State;
				    });
			};
			for (auto R : Desc.mColorTargets)
			{
				if (!HasFramebufferAccess(R, false))
				{
					return Error(
					    "Pipeline color targets require a declared RenderTarget write selecting the attachment subresources.");
				}
			}
			if (Desc.mDepthTarget && !HasFramebufferAccess(Desc.mDepthTarget, true))
			{
				return Error(
				    "Pipeline depth targets require a declared depth access selecting the attachment subresources.");
			}
		}

		return {};
	}
}

namespace arda
{
	TArdaRHIResult<eastl::unique_ptr<FArdaDependencyGraph>> FArdaDependencyGraph::Preprocess() const
	{
		return FArdaPreprocessor::Preprocess(*this);
	}

	bool FArdaDependencyGraph::IsPreprocessed() const
	{
		return mImpl->mbPreprocessed;
	}

	TArdaRHIResult<eastl::unique_ptr<FArdaDependencyGraph>> FArdaPreprocessor::Preprocess(
	    const FArdaDependencyGraph& Source)
	{
		if (auto Status = CheckArdaGraphRecordingReentry(Source.mRevisions.get()); !Status)
		{
			return {{}, Status};
		}
		std::lock_guard<std::recursive_mutex> Lock(Source.mRevisions->mMutex);

		if (Source.mRevisions->mActiveEdits || Source.mImpl->mbPreprocessing || Source.mImpl->mbCompiling ||
		    Source.mImpl->mbExecuting)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			        "Preprocessing requires closed edits and cannot recurse.")};
		}

		struct FArdaSourceGuard
		{
			bool& mLocked;
			bool& mPreprocessing;
			bool mbPrevious;

			explicit FArdaSourceGuard(bool& Locked, bool& Preprocessing)
			    : mLocked(Locked),
			      mPreprocessing(Preprocessing),
			      mbPrevious(Locked)
			{
				mLocked = true;
				mPreprocessing = true;
			}

			~FArdaSourceGuard()
			{
				mLocked = mbPrevious;
				mPreprocessing = false;
			}
		} Guard(Source.mRevisions->mbLocked, Source.mImpl->mbPreprocessing);

		auto Graph = eastl::make_unique<FArdaDependencyGraph>();
		const auto& Admission = Source.mImpl->mAdmissionPreprocessed;
		Graph->mImpl =
		    Admission ? CloneArdaGraphConstruction(*Admission, true) : CloneArdaGraphConstruction(*Source.mImpl);
		Graph->mRevisions->mbBuilding = true;
		if (!Graph->mImpl->mResourceGenerationSource)
		{
			Graph->mImpl->mResourceGenerationSource = Source.mRevisions->mResourceGenerations;
		}
		Graph->mRevisions->mResourceGenerations = Graph->mImpl->mResourceGenerationSource;
		auto Status = PreprocessPending(*Graph);
		if (!Status)
		{
			return {{}, eastl::move(Status)};
		}
		return {eastl::move(Graph), {}};
	}

	FArdaRHIStatus FArdaPreprocessor::PreprocessPending(FArdaDependencyGraph& Graph)
	{
		using namespace inductor_detail;
		auto& G = *Graph.mImpl;
		if (G.mbPreprocessing || G.mbCompiling)
		{
			return Error("Preprocessing cannot run recursively or during compilation.");
		}
		if (G.mbPreprocessed)
		{
			return {};
		}
		OrderArdaGraphEdits(G);

		struct FArdaPreprocessGuard
		{
			FArdaDependencyGraph::FArdaImpl& mGraph;
			bool mbWasEditing;

			explicit FArdaPreprocessGuard(FArdaDependencyGraph::FArdaImpl& State)
			    : mGraph(State),
			      mbWasEditing(State.mbEditing)
			{
				State.mbEditing = true;
				State.mbPreprocessing = true;
			}

			~FArdaPreprocessGuard()
			{
				mGraph.mbPreprocessing = false;
				mGraph.mbEditing = mbWasEditing;
			}
		} Guard(G);

		const char* Applying = "Preprocessor validation";
		try
		{
			auto Input = FArdaInductorGraphAccess::View(G, &Graph);
			for (const auto& Rule : G.mOptions.mRules.mPreprocessRules)
			{
				if (!Rule || !Rule->GetName() || !*Rule->GetName())
				{
					return Error("Preprocessing requires non-null named rules.");
				}
				Applying = Rule->GetName();
				if (auto Status = Rule->Apply(Input); !Status)
				{
					Status.mMessage = eastl::string(Applying) + ": " + Status.mMessage;
					return Status;
				}
			}
			Applying = "Preprocessor validation";
			G.mNames.clear();
			for (auto Handle : G.mTopology.GetNodes())
			{
				const auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
				if (Node.mHandle != Handle || !Node.mDefinition || !Node.mSourceParameters)
				{
					return Error(
					    "Preprocessing inserted an invalid node; use the graph editing API to invoke a registered definition.");
				}
				if (Node.mDefinition->mExpand)
				{
					return Error("Subgraph nodes require FArdaExpandSubgraphsRule before compilation.");
				}
				if (Node.mDesc.mGraphicsStage != EArdaGraphicsStage::None && !Node.mbGraphicsLowered)
				{
					return Error("Graphics stages require FArdaAssembleGraphicsStagesRule before compilation.");
				}
				if (Node.mDesc.mRayStage != EArdaRHIShaderStage::None && !Node.mbRayTracingLowered)
				{
					return Error("Ray stages require FArdaAssembleRayTracingStagesRule before compilation.");
				}
				if (Node.mDesc.mGraphicsStage == EArdaGraphicsStage::Pixel)
				{
					if (Node.mGraphicsStages.size() < 3 || Node.mGraphicsStages.back() != Handle)
					{
						return Error("Preprocessing invalidated an assembled graphics chain.");
					}
					for (auto Stage : Node.mGraphicsStages)
					{
						if (!G.mTopology.ContainsNode(Stage) ||
						    (Stage != Handle && !G.mTopology.IsReachable(Stage, Handle)))
						{
							return Error("Preprocessing removed a required graphics stage dependency.");
						}
					}
				}
				if (!G.mNames.emplace(Node.mName, Handle).second)
				{
					return Error("Preprocessing produced duplicate node names.");
				}
			}
			if (!HasDefaultPreprocessRules(G.mOptions.mRules))
			{
				if (auto Status = ValidateResourceAccesses(G); !Status)
				{
					return Status;
				}
				if (!G.mTopology.TopologicalSort().IsAcyclic())
				{
					return Error("Preprocessing left a dependency cycle.");
				}
				auto Required = G.mTopology.CloneSnapshot();
				if (auto Status = ResolveArdaDependencyResourceEdges(G, Required); !Status)
				{
					return Status;
				}
				for (auto Handle : Required.GetEdges())
				{
					const auto& Edge = *Required.TryGetEdge(Handle);
					if ((Edge.mPayload.mbResource || Edge.mPayload.mbHazard) &&
					    !G.mTopology.IsReachable(Edge.mFrom, Edge.mTo))
					{
						return Error("Preprocessing omitted a required resource dependency.");
					}
				}
			}
			G.mbPreprocessed = true;
			return {};
		}
		catch (const std::exception& Error)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			    (eastl::string(Applying) + ": " + Error.what()).c_str());
		}
		catch (...)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			    (eastl::string(Applying) + ": preprocessing rule threw.").c_str());
		}
	}

	FArdaRHIStatus FArdaValidateResourceAccessesRule::Preprocess(FArdaInductorGraph& Graph) const
	{
		return inductor_detail::ValidateResourceAccesses(FArdaInductorGraphAccess::State(Graph));
	}

	FArdaRHIStatus FArdaResolveDependenciesRule::Preprocess(FArdaInductorGraph& Graph) const
	{
		auto& G = FArdaInductorGraphAccess::State(Graph);
		if (auto S = inductor_detail::ValidateResourceAccesses(G); !S)
		{
			return S;
		}
		const auto Edges = G.mTopology.GetEdges();
		for (auto E : Edges)
		{
			const auto& Payload = G.mTopology.TryGetEdge(E)->mPayload;
			if (Payload.mbResource || Payload.mbHazard)
			{
				G.mTopology.RemoveEdge(E);
			}
		}
		for (auto E : G.mManualEdges)
		{
			if (G.mTopology.ContainsNode(E.first) && G.mTopology.ContainsNode(E.second))
			{
				(void)G.mTopology.AddEdge(E.first, E.second, {});
			}
		}
		return ResolveArdaDependencyResourceEdges(G, G.mTopology);
	}

	FArdaRHIStatus FArdaValidateAcyclicRule::Preprocess(FArdaInductorGraph& Graph) const
	{
		return Graph.GetTopology().TopologicalSort().IsAcyclic()
		    ? FArdaRHIStatus{}
		    : inductor_detail::Error("Dependency cycle in preprocessed graph.");
	}

	FArdaRHIStatus FArdaCullUnreachableRule::Preprocess(FArdaInductorGraph& Graph) const
	{
		auto& G = FArdaInductorGraphAccess::State(Graph);
		eastl::unordered_set<FArdaGraphNodeHandle, FArdaGraphNodeHandleHash> Live;
		eastl::vector<FArdaGraphNodeHandle> Stack;
		for (auto Handle : G.mTopology.GetNodes())
		{
			const auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
			bool bRoot = Node.mDesc.mbSideEffect;
			for (const auto& Access : Node.mDesc.mAccesses)
			{
				const auto Resource = G.ResolveResource(Access.mResource);
				if (!G.HasResource(Resource))
				{
					return inductor_detail::Error("Culling requires valid resource accesses.");
				}
				const auto& Description = G.mResources[Resource.mIndex];
				bRoot |= Access.mAccess != EArdaDependencyAccess::Read &&
				    (Description.mbOutput || Description.mbPersistent || Description.IsExternal());
			}
			if (bRoot)
			{
				Stack.push_back(Handle);
			}
		}
		while (!Stack.empty())
		{
			const auto Handle = Stack.back();
			Stack.pop_back();
			if (!Live.insert(Handle).second)
			{
				continue;
			}
			for (auto Edge : G.mTopology.GetIncomingEdges(Handle))
			{
				Stack.push_back(G.mTopology.TryGetEdge(Edge)->mFrom);
			}
		}
		for (auto Handle : G.mTopology.GetNodes())
		{
			G.mTopology.TryGetNode(Handle)->mPayload.mbCulled = !Live.count(Handle);
		}
		return {};
	}

	FArdaRHIStatus FArdaKeepAllNodesRule::Preprocess(FArdaInductorGraph& Graph) const
	{
		for (auto Handle : Graph.GetTopology().GetNodes())
		{
			Graph.GetTopology().TryGetNode(Handle)->mPayload.mbCulled = false;
		}
		return {};
	}
}

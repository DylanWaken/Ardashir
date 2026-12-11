#include "Inductor/Compiler/ArdaInductorCompilerInternal.h"
#include "Inductor/Compiler/ArdaInductor.h"
#include "Inductor/Compiler/ArdaInductorRequirementsRules.h"
#include "Graph/Node/ArdaGraphDescriptionArchive.h"
#include "Graph/Node/ArdaGraphRevisionState.h"
#include "Graph/Node/ArdaGraphRecordingScope.h"
#include <exception>

namespace arda::inductor_detail
{
	namespace
	{
		bool IsBatchRefinement(const eastl::vector<eastl::vector<FArdaGraphNodeHandle>>& Safe,
		    const eastl::vector<eastl::vector<FArdaGraphNodeHandle>>& Proposed,
		    size_t MinimumSize)
		{
			eastl::unordered_map<uint32_t, eastl::pair<size_t, size_t>> Positions;
			for (size_t Batch = 0; Batch < Safe.size(); ++Batch)
			{
				for (size_t Lane = 0; Lane < Safe[Batch].size(); ++Lane)
				{
					Positions.emplace(Safe[Batch][Lane].GetIndex(), eastl::make_pair(Batch, Lane));
				}
			}
			eastl::unordered_set<FArdaGraphNodeHandle, FArdaGraphNodeHandleHash> Seen;
			for (const auto& Batch : Proposed)
			{
				if (Batch.size() < MinimumSize)
				{
					return false;
				}
				const auto First = Positions.find(Batch.front().GetIndex());
				if (First == Positions.end())
				{
					return false;
				}
				const auto& Original = Safe[First->second.first];
				const auto Offset = First->second.second;
				if (Batch.size() > Original.size() - Offset)
				{
					return false;
				}
				for (size_t Lane = 0; Lane < Batch.size(); ++Lane)
				{
					if (Batch[Lane] != Original[Offset + Lane] || !Seen.insert(Batch[Lane]).second)
					{
						return false;
					}
				}
			}
			return true;
		}

		FArdaRHIStatus ValidatePipelines(const FArdaDependencyGraph::FArdaImpl& Graph,
		    const eastl::vector<FArdaHandle>& Live)
		{
			for (const auto Handle : Live)
			{
				const auto& Desc = Graph.mCompile.mNodes.at(Handle).mDesc;
				FArdaInductorPipelineNode Projection;
				Projection.mNodeId = Handle.GetIndex();
				Projection.mContributions = Desc.mPipelineStages;
				for (const auto& Request : Desc.mPipelines)
				{
					Projection.mPipelineBoundaries.push_back(Request.mKind);
				}
				const eastl::vector<FArdaInductorPipelineNode> Nodes{eastl::move(Projection)};
				eastl::unordered_set<eastl::string> Slots;
				for (const auto& Request : Desc.mPipelines)
				{
					if (!Slots.insert(Request.mSlot.empty() ? eastl::string("default") : Request.mSlot).second)
					{
						return Error("A node requests duplicate pipeline slots.");
					}
				}
				for (auto Request : Desc.mPipelines)
				{
					if (Request.mSlot.empty())
					{
						Request.mSlot = "default";
					}
					Request.mTerminalNodeId = Handle.GetIndex();
					const auto Pattern = InferArdaInductorPipeline(Nodes, Request);
					if (!Pattern)
					{
						return Pattern.mStatus;
					}
					if (auto Status =
					        ValidateArdaNodeShaderContract(Desc, Pattern.mValue.mConfiguration, Request.mSlot);
					    !Status)
					{
						return Status;
					}
				}
			}
			return {};
		}

		FArdaRHIStatus ValidateCompiledResult(const FArdaDependencyGraph::FArdaImpl& G,
		    const FArdaInductorCompileResult& R)
		{
			if (!R.mStatus)
			{
				return R.mStatus;
			}
			if (HasDefaultCompileRules(G.mOptions.mRules))
			{
				if (!R.mMemoryPlan || !R.mMemoryPlan->mbBudgetAccepted || R.mAllocationOrder != R.mExecutionOrder)
				{
					return Error(
					    "The result requires an accepted allocation plan for its current node order and budget.");
				}
				return {};
			}
			if (auto S = ValidateNodeOrder(G, R); !S)
			{
				return S;
			}
			if (auto S = ValidatePipelines(G, R.mExecutionOrder); !S)
			{
				return S;
			}
			if (!R.mMemoryPlan || !R.mMemoryPlan->mbBudgetAccepted || R.mAllocationOrder != R.mExecutionOrder ||
			    R.mMemoryPlan->mFrameCount != G.mOptions.mFramesInFlight ||
			    R.mAllocatedBytes != R.mMemoryPlan->mTotalBytes ||
			    (G.mOptions.mMaxVramBytes && R.mAllocatedBytes > G.mOptions.mMaxVramBytes))
			{
				return Error("The result requires an accepted allocation plan for its current node order and budget.");
			}
			if (R.mMemoryPlan->mRequests.size() < G.mResources.size())
			{
				return Error("The allocation plan omits graph resource descriptions.");
			}
			for (const auto& Request : R.mMemoryPlan->mRequests)
			{
				if (HasAnyFlags(Request.mBufferDesc.mUsage, EArdaRHIBufferUsage::AutoDeduction) ||
				    HasAnyFlags(Request.mTextureDesc.mUsage, EArdaRHITextureUsage::AutoDeduction))
				{
					return Error("Allocation plans must contain concrete resource usages, never AutoDeduction.");
				}
				if (Request.mIdentifier < G.mResources.size())
				{
					const auto& Resource = G.mResources[Request.mIdentifier];
					if (Resource.mExternalAccelerationStructure)
					{
						continue;
					}
					const bool Matches = Resource.mbTexture ? Request.mKind == EArdaMemoryKind::Texture &&
					        (Request.mTextureDesc.mUsage & Resource.mTexture.mUsage) == Resource.mTexture.mUsage
					                                        : Request.mKind == EArdaMemoryKind::Buffer &&
					        (Request.mBufferDesc.mUsage & Resource.mBuffer.mUsage) == Resource.mBuffer.mUsage;
					if (!Matches)
					{
						return Error("Allocation resource usages no longer satisfy the compiled graph requirements.");
					}
				}
			}
			eastl::vector<eastl::pair<FArdaGraphNodeHandle, FArdaGraphNodeHandle>> MemoryEdges;
			eastl::unordered_map<uint32_t, FArdaGraphNodeHandle> LiveNodes;
			for (auto Handle : R.mExecutionOrder)
			{
				LiveNodes.emplace(Handle.GetIndex(), Handle);
			}
			for (const auto& E : R.mMemoryPlan->mAliasEdges)
			{
				const auto P = LiveNodes.find(E.mProducer), C = LiveNodes.find(E.mConsumer);
				if (P == LiveNodes.end() || C == LiveNodes.end())
				{
					return Error("Allocation references an absent node.");
				}
				MemoryEdges.push_back({P->second, C->second});
			}
			if (MemoryEdges != R.mMemoryDependencies)
			{
				return Error("Allocation dependencies were changed without rebuilding the plan.");
			}
			const FArdaInductorQueueContext Input{G.mTopology,
			    G.mResources,
			    G.mOptions,
			    G.mCompile.mExecution->mDevice,
			    {},
			    G.mCompile};
			if (auto S = ValidateQueueAssignment(Input, R); !S)
			{
				return S;
			}
			auto Expected = R;
			auto View = FArdaInductorGraphAccess::View(const_cast<FArdaDependencyGraph::FArdaImpl&>(G));
			if (auto S = FArdaBatchPipelinesRule{}.Apply(View, Expected); !S)
			{
				return S;
			}
			if (!IsBatchRefinement(Expected.mPipelineBatches, R.mPipelineBatches, 1))
			{
				return Error("Pipeline batches cross compatible pipeline, hazard or alias boundaries.");
			}
			Expected.mPipelineBatches = R.mPipelineBatches;
			if (auto S = FArdaMergeDrawInstancesRule{}.Apply(View, Expected); !S)
			{
				return S;
			}
			if (!IsBatchRefinement(Expected.mInstancedDraws, R.mInstancedDraws, 2))
			{
				return Error("Instanced draws disagree with compatible bindings and stage contracts.");
			}
			Expected.mInstancedDraws = R.mInstancedDraws;
			if (auto S = FArdaFlattenDispatchesRule{}.Apply(View, Expected); !S)
			{
				return S;
			}
			if (Expected.mDispatches.size() != R.mDispatches.size() || Expected.mQueueDispatches != R.mQueueDispatches)
			{
				return Error("Queue dispatch ordering is missing or stale.");
			}
			for (size_t I = 0; I < R.mDispatches.size(); ++I)
			{
				if (Expected.mDispatches[I].mNodes != R.mDispatches[I].mNodes ||
				    Expected.mDispatches[I].mQueue != R.mDispatches[I].mQueue)
				{
					return Error("Dispatch contents disagree with node ordering or queues.");
				}
			}
			if (auto S = FArdaResolveFencesRule{}.Apply(View, Expected); !S)
			{
				return S;
			}
			const auto EdgeKey = [](uint32_t From, uint32_t To)
			{
				return (uint64_t(From) << 32) | To;
			};
			eastl::unordered_set<uint64_t> DependencyKeys, FenceKeys;
			for (const auto& E : R.mDispatchDependencies)
			{
				DependencyKeys.insert(EdgeKey(E.first, E.second));
			}
			for (const auto& F : R.mFences)
			{
				FenceKeys.insert(EdgeKey(F.mProducer, F.mConsumer));
			}
			for (const auto& E : Expected.mDispatchDependencies)
			{
				if (!DependencyKeys.count(EdgeKey(E.first, E.second)))
				{
					return Error("A required dispatch dependency is missing.");
				}
			}
			for (const auto& E : R.mDispatchDependencies)
			{
				if (E.first >= E.second || E.second >= R.mDispatches.size())
				{
					return Error("A dispatch dependency is invalid or cyclic.");
				}
				if (R.mDispatches[E.first].mQueue != R.mDispatches[E.second].mQueue &&
				    !FenceKeys.count(EdgeKey(E.first, E.second)))
				{
					return Error("A cross-domain dispatch dependency has no fence.");
				}
			}
			for (const auto& F : R.mFences)
			{
				if (F.mProducer >= F.mConsumer || F.mConsumer >= R.mDispatches.size() ||
				    !DependencyKeys.count(EdgeKey(F.mProducer, F.mConsumer)))
				{
					return Error("A fence references a missing or invalid dispatch dependency.");
				}
			}
			return {};
		}
	}

	FArdaRHIStatus ValidateNodeOrder(const FArdaDependencyGraph::FArdaImpl& G, const FArdaInductorCompileResult& R)
	{
		if (!R.mStatus)
		{
			return R.mStatus;
		}
		eastl::unordered_map<uint32_t, size_t> Position;
		eastl::unordered_set<FArdaGraphNodeHandle, FArdaGraphNodeHandleHash> Partition;
		for (const auto* List : {&R.mExecutionOrder, &R.mCulledNodes})
		{
			for (auto N : *List)
			{
				if (!G.mTopology.ContainsNode(N) || !Partition.insert(N).second)
				{
					return Error("Compilation contains foreign, stale or repeated nodes.");
				}
			}
		}
		if (Partition.size() != G.mTopology.GetNodeCount())
		{
			return Error("Flattened and culled nodes must account for the working graph.");
		}
		for (size_t I = 0; I < R.mExecutionOrder.size(); ++I)
		{
			Position.emplace(R.mExecutionOrder[I].GetIndex(), I);
		}
		for (auto C : R.mExecutionOrder)
		{
			for (auto E : G.mTopology.GetIncomingEdges(C))
			{
				const auto P = G.mTopology.TryGetEdge(E)->mFrom;
				const auto Found = Position.find(P.GetIndex());
				if (Found == Position.end() || Found->second >= Position.at(C.GetIndex()))
				{
					return Error("A live consumer precedes or omits its dependency.");
				}
			}
		}
		return {};
	}
}

namespace arda
{
	TArdaRHIResult<FArdaInductorCompileResult> FArdaInductor::Compile(const FArdaDependencyGraph& Graph)
	{
		return CompileWithContext(Graph, nullptr);
	}

	TArdaRHIResult<FArdaInductorCompileResult> FArdaInductor::Compile(const FArdaDependencyGraph& Graph,
	    FArdaRHIDeviceRef Device)
	{
		return CompileWithContext(Graph, nullptr, eastl::move(Device));
	}

	TArdaRHIResult<FArdaInductorCompileResult> FArdaInductor::CompileWithContext(const FArdaDependencyGraph& Graph,
	    const FArdaInductorExecutionState* Context,
	    FArdaRHIDeviceRef Device)
	{
		using namespace inductor_detail;
		if (auto Status = CheckArdaGraphRecordingReentry(Graph.mRevisions.get()); !Status)
		{
			return {{}, Status};
		}
		std::lock_guard<std::recursive_mutex> Lock(Graph.mRevisions->mMutex);

		const auto& Source = Graph.GetReadImpl();
		if (Graph.IsEditing() || Source.mbCompiling || Source.mbPreprocessing || !Source.mbPreprocessed)
		{
			return {{}, Error("Compilation requires a closed preprocessed graph; call Preprocess first.")};
		}
		if (auto Status = ValidateArdaInductorRules(Source.mOptions.mRules); !Status)
		{
			return {{}, Status};
		}
		for (const auto& Resource : Source.mResources)
		{
			if (Resource.IsExternal() && !Resource.HasExternalBinding())
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				        (eastl::string("External resource slot '") + Resource.mName +
				            "' requires a binding before compilation.")
				            .c_str())};
			}
		}
		auto Snapshot = CloneArdaGraphConstruction(Source);
		auto& G = *Snapshot;
		if (Device)
		{
			G.mCompile.mExecution->mDevice = eastl::move(Device);
		}
		if (Context)
		{
			auto& Execution = *G.mCompile.mExecution;
			Execution.mPipelineCache = Context->mPipelineCache;
			Execution.mAutomaticLayouts = Context->mAutomaticLayouts;
			Execution.mPersistentBuffers = Context->mPersistentBuffers;
			Execution.mPersistentTextures = Context->mPersistentTextures;
		}
		for (const auto& Entry : G.mExternalValues)
		{
			if (!Entry.second.mValue)
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				        (eastl::string("External value slot '") + Entry.first +
				            "' requires a binding before compilation.")
				            .c_str())};
			}
		}

		struct FArdaCompileGuard
		{
			bool& mCompiling;

			explicit FArdaCompileGuard(bool& Value)
			    : mCompiling(Value)
			{
				mCompiling = true;
			}

			~FArdaCompileGuard()
			{
				mCompiling = false;
			}
		} Guard(Graph.mImpl->mbCompiling);

		G.mbCompiling = true;
		const char* Applying = "Compiler preparation";
		try
		{
			if (auto Status = RebindArdaGraphExternalParameters(G); !Status)
			{
				return {{}, Status};
			}
			if (auto Status = CheckArdaGraphRequiredFeatures(G); !Status)
			{
				return {{}, Status};
			}
			{
				FArdaDependencyGraph DeclarationContext;
				DeclarationContext.mImpl = Snapshot;
				if (auto Status = DeclarationContext.RevalidateCompilationParameters(); !Status)
				{
					return {{}, Status};
				}
			}
			if (auto Status = InitializeArdaInductorNodes(G); !Status)
			{
				return {{}, Status};
			}
			G.mbUsingCompiledDescriptions = true;
			auto Input = FArdaInductorGraphAccess::View(G);
			FArdaInductorCompileResult Result;
			Result.mNodes = G.mCompile.mNodes;
			Result.mSubgraphAdmissions = G.mSubgraphAdmissions;
			for (const auto& Rule : G.mOptions.mRules.mCompileRules)
			{
				Applying = Rule->GetName();
				if (auto Status = Rule->Apply(Input, Result); !Status)
				{
					Status.mMessage = eastl::string(Applying) + ": " + Status.mMessage;
					return {{}, Status};
				}
				if (!Result.mStatus)
				{
					return {{}, Result.mStatus};
				}
			}
			Applying = "Compiler validation";
			if (auto Status = ValidateCompiledResult(G, Result); !Status)
			{
				return {{}, Status};
			}
			Result.mRevision = Source.mCompile.mRevision + 1;
			Result.mExecution = G.mCompile.mExecution;
			Result.mExecution->mRuntime.reset();
			G.mbCompiling = false;
			G.mbUsingCompiledDescriptions = false;
			G.mCompile = {};
			G.mCompile.mExecution = eastl::make_shared<FArdaInductorExecutionState>();
			G.mCompile.mExecution->mDevice = Result.mExecution->mDevice;
			auto Retained = eastl::make_shared<FArdaInductorCompiledGraph>();
			Retained->mGraph = eastl::move(Snapshot);
			Result.mGraph = eastl::move(Retained);
			return {eastl::move(Result), {}};
		}
		catch (const std::exception& Exception)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			        (eastl::string(Applying) + ": " + Exception.what()).c_str())};
		}
		catch (...)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			        (eastl::string(Applying) + ": rule threw; compilation result discarded.").c_str())};
		}
	}

	FArdaRHIStatus FArdaInductor::CompilePending(FArdaDependencyGraph& Graph,
	    const FArdaInductorExecutionState* Context)
	{
		auto Compiled = CompileWithContext(Graph, Context);
		if (!Compiled)
		{
			return Compiled.mStatus;
		}
		Graph.mImpl->mCompile = eastl::move(Compiled.mValue);
		Graph.mImpl->mCompile.mExecution->mbExecutorClaimed = true;
		Graph.mImpl->mbUsingCompiledDescriptions = true;
		return {};
	}

	namespace
	{
		FArdaRHIStatus RehydrateEnvironment(FArdaDependencyNodeRequirements& Requirements,
		    const FArdaDependencyNodeRequirements& Declaration)
		{
			for (auto& Condition : Requirements.mEnvironment)
			{
				for (const auto& Fresh : Declaration.mEnvironment)
				{
					if (Fresh.mName == Condition.mName)
					{
						Condition.mCheck = Fresh.mCheck;
						break;
					}
				}
				if (!Condition.mCheck)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					    ("Archived environment predicate '" + Condition.mName +
					        "' is absent from the registered node declaration.")
					        .c_str());
				}
			}
			return {};
		}

		template <class Fn>
		FArdaRHIStatus RunRequirementCheck(const eastl::string& Prefix, const char* FallbackMessage, Fn&& Check)
		{
			FArdaRHIStatus Status;
			try
			{
				Status = Check();
			}
			catch (const std::exception& Error)
			{
				Status = FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what());
			}
			catch (...)
			{
				Status = FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, FallbackMessage);
			}
			if (!Status)
			{
				Status.mMessage = Prefix + Status.mMessage;
			}
			return Status;
		}

		FArdaRHIStatus CheckFeatures(const FArdaDependencyGraph::FArdaImpl& Graph, const FArdaRHIDeviceRef& Device)
		{
			if (Graph.mCompilerSource && Graph.mCompilerSource.get() != &Graph)
			{
				if (auto Status = CheckFeatures(*Graph.mCompilerSource, Device); !Status)
				{
					return Status;
				}
			}
			for (const auto& Admission : Graph.mSubgraphAdmissions)
			{
				auto Status = RunRequirementCheck("Subgraph '" + Admission.mName + "': ",
				    "An expanded subgraph required-feature predicate threw an exception.",
				    [&]() -> FArdaRHIStatus
				    {
					    if (!Admission.mDefinition || !Admission.mDefinition->mGetRequirements ||
					        !Admission.mParameters)
					    {
						    return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						        "Expanded subgraph admission requires its definition and frozen parameters.");
					    }
					    const auto Explicit = Admission.mDefinition->mGetRequirements(Admission.mParameters.get());
					    if (auto S = Explicit.Check(Device.Get()); !S || !Device)
					    {
						    return S;
					    }
					    auto Requirements = Admission.mRequirements;
					    if (auto Hydrated = RehydrateEnvironment(Requirements, Explicit); !Hydrated)
					    {
						    return Hydrated;
					    }
					    Admission.mDefinition->mAddIntrinsicRequirements(Requirements);
					    return Requirements.Check(Device.Get());
				    });
				if (!Status)
				{
					return Status;
				}
			}
			for (const auto Handle : Graph.mTopology.GetNodes())
			{
				const auto& Node = Graph.mTopology.TryGetNode(Handle)->mPayload;
				const eastl::string Prefix = "Node '" + Node.mName + "'" +
				    (Node.mDefinition ? " (" + Node.mDefinition->mName + ")" : eastl::string{}) + ": ";
				auto Status = RunRequirementCheck(Prefix,
				    "A required-feature predicate threw an exception.",
				    [&]() -> FArdaRHIStatus
				    {
					    if (!Node.mDefinition || !Node.mDefinition->mGetRequirements || !Node.mSourceParameters)
					    {
						    return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						        "Required-feature validation needs a registered definition and frozen public parameters.");
					    }
					    const auto Explicit = Node.mDefinition->mGetRequirements(Node.mSourceParameters.get());
					    if (auto S = Explicit.Check(Device.Get()); !S || !Device)
					    {
						    return S;
					    }
					    auto Description = Graph.GetNodeDescription(Node);
					    if (auto S = RehydrateEnvironment(Description.mRequirements, Explicit); !S)
					    {
						    return S;
					    }
					    if (Node.mDefinition->mAddIntrinsicRequirements)
					    {
						    Node.mDefinition->mAddIntrinsicRequirements(Description.mRequirements);
					    }
					    InferArdaNodeRequirements(Graph, Node.mDefinition->mKind, Description);
					    return Description.mRequirements.Check(Device.Get());
				    });
				if (!Status)
				{
					return Status;
				}
			}
			return {};
		}
	}

	FArdaRHIStatus CheckArdaGraphRequiredFeatures(const FArdaDependencyGraph::FArdaImpl& Graph)
	{
		return CheckFeatures(Graph, Graph.mCompile.mExecution->mDevice);
	}

	FArdaRHIStatus FArdaCheckRequiredFeaturesRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		return !Result.mStatus ? Result.mStatus
		                       : CheckArdaGraphRequiredFeatures(FArdaInductorGraphAccess::State(Graph));
	}

	FArdaRHIStatus FArdaInferPipelinesRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		const auto& G = FArdaInductorGraphAccess::State(Graph);
		if (auto S = inductor_detail::ValidateNodeOrder(G, Result); !S)
		{
			return S;
		}
		return inductor_detail::ValidatePipelines(G, Result.mExecutionOrder);
	}
}

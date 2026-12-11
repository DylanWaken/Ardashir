#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Graph/Node/ArdaGraphRevisionState.h"
#include "Graph/Node/ArdaGraphRecordingScope.h"
#include "Graph/Node/ArdaSubgraph.h"
#include "Inductor/Compiler/ArdaInductor.h"
#include "Inductor/Runtime/ArdaInductorRuntime.h"
#include <EASTL/algorithm.h>
#include <EASTL/atomic.h>
#include <cmath>

namespace arda
{
	namespace
	{
		thread_local eastl::unordered_map<const FArdaDependencyGraph*, const FArdaDependencyGraph*> ThreadEdits;
	}

	const FArdaDependencyGraph* GetArdaThreadGraphEdit(const FArdaDependencyGraph* Graph)
	{
		const auto Found = ThreadEdits.find(Graph);
		return Found == ThreadEdits.end() ? nullptr : Found->second;
	}

	void SetArdaThreadGraphEdit(const FArdaDependencyGraph* Graph, const FArdaDependencyGraph* Recording)
	{
		if (Recording)
		{
			ThreadEdits[Graph] = Recording;
		}
		else
		{
			ThreadEdits.erase(Graph);
		}
	}

	const FArdaDependencyGraph::FArdaImpl& FArdaDependencyGraph::GetReadImpl() const
	{
		const auto* Editing = GetArdaThreadGraphEdit(this);
		return *(Editing ? Editing->mImpl : mImpl);
	}

	FArdaDependencyGraph::FArdaDependencyGraph(FArdaRHIDeviceRef Device)
	    : mRevisions(eastl::make_shared<FArdaRevisionState>()),
	      mImpl(mRevisions->mCurrent)
	{
		static eastl::atomic<uint64_t> Next{1};
		mImpl->mIdentity = Next.fetch_add(1);
		mImpl->mCompile.mExecution->mDevice = eastl::move(Device);
		if (mImpl->mCompile.mExecution->mDevice)
		{
			mImpl->mCompile.mExecution->mPipelineCache =
			    eastl::make_shared<FArdaPipelineStateCache>(mImpl->mCompile.mExecution->mDevice);
		}
	}

	FArdaDependencyGraph::~FArdaDependencyGraph() = default;

	FArdaDependencyGraph::FArdaRevisionState::~FArdaRevisionState()
	{
		const auto Retire = [](FArdaImpl& Graph)
		{
			if (Graph.mCompile.mExecution->mRuntime)
			{
				(void)Graph.mCompile.mExecution->mRuntime->WaitAll();
			}
		};
		Retire(*mCurrent);
		for (const auto& Entry : mCache)
		{
			Retire(*Entry.mGraph);
		}
		if (mPersistent)
		{
			Retire(*mPersistent);
		}
	}

	bool FArdaDependencyGraph::IsEditing() const noexcept
	{
		// Recording admission requires closed edits, and its parent owns the revision mutex.
		if (FArdaGraphRecordingScope::Find(mRevisions.get()))
		{
			return false;
		}
		std::lock_guard<std::recursive_mutex> Lock(mRevisions->mMutex);
		return mImpl->mbEditing || mRevisions->mActiveEdits != 0;
	}

	const FArdaInductorOptions& FArdaDependencyGraph::GetOptions() const
	{
		return GetReadImpl().mOptions;
	}

	FArdaRHIDeviceRef FArdaDependencyGraph::GetDevice() const
	{
		return GetReadImpl().mCompile.mExecution->mDevice;
	}

	const FArdaDependencyTopology& FArdaDependencyGraph::GetTopology() const
	{
		return GetReadImpl().mTopology;
	}

	const FArdaDependencyNodeDesc& FArdaDependencyGraph::GetNodeDescription(FArdaGraphNodeHandle Node) const
	{
		const auto& G = GetReadImpl();
		return G.GetNodeDescription(G.mTopology.TryGetNode(G.ResolveNode(Node))->mPayload);
	}

	const FArdaInductorCompileResult& FArdaDependencyGraph::GetCompileResult() const
	{
		if (const auto* Editing = GetArdaThreadGraphEdit(this))
		{
			return Editing->mImpl->mCompile;
		}
		return mRevisions->mPersistent ? mRevisions->mPersistent->mCompile : mImpl->mCompile;
	}

	FArdaPipelineStateCacheStats FArdaDependencyGraph::GetPipelineCacheStats() const
	{
		const auto& Graph = GetReadImpl();
		return Graph.mCompile.mExecution->mPipelineCache ? Graph.mCompile.mExecution->mPipelineCache->GetStats()
		                                                 : FArdaPipelineStateCacheStats{};
	}

	FArdaGraphNodeHandle FArdaDependencyGraph::FindNode(const eastl::string& Name) const
	{
		const auto& Graph = GetReadImpl();
		auto I = Graph.mNames.find(Name);
		return I == Graph.mNames.end() ? FArdaGraphNodeHandle{} : I->second;
	}

	FArdaDependencyResourceHandle FArdaDependencyGraph::FindOutput(FArdaGraphNodeHandle Node,
	    const eastl::string& Name) const
	{
		const auto& Graph = GetReadImpl();
		const auto* N = Graph.mTopology.TryGetNode(Graph.ResolveNode(Node));
		if (N)
		{
			for (const auto& O : N->mPayload.mOutputs)
			{
				if (O.mName == Name)
				{
					return O.mResource;
				}
			}
		}
		return {};
	}

	FArdaRHIStatus FArdaDependencyGraph::SetOptions(const FArdaInductorOptions& O)
	{
		if (mImpl->mbCompiling || mImpl->mbPreprocessing)
		{
			return GraphCompiling();
		}
		if (!IsEditing())
		{
			return GraphNotEditing();
		}
		if (auto Status = ValidateArdaInductorRules(O.mRules); !Status)
		{
			return Status;
		}
		if (!O.mMinimumAsyncChain || !O.mMaxSearchStates || !O.mFramesInFlight || !O.mGpuTimingSampleInterval)
		{
			return GraphInvalid("Inductor chain, search and frame-slot limits must be positive.");
		}
		if (!std::isfinite(O.mGpuTimingEmaAlpha) || O.mGpuTimingEmaAlpha <= 0 || O.mGpuTimingEmaAlpha > 1)
		{
			return GraphInvalid("Telemetry requires EMA alpha in (0,1].");
		}
		if (O.mSearchMode > EArdaInductorSearchMode::Exhaustive || O.mObjective > EArdaInductorObjective::Memory ||
		    O.mCudaGraphMode > EArdaCudaGraphMode::Require)
		{
			return GraphInvalid("Invalid Inductor scheduling or capture mode.");
		}
		mImpl->mOptions = O;
		mImpl->mbPreprocessed = false;
		mImpl->mCompilerSource.reset();
		return {};
	}

	FArdaRHIStatus FArdaDependencyGraph::AddDependency(FArdaGraphNodeHandle P, FArdaGraphNodeHandle C)
	{
		auto& G = *mImpl;
		if (G.mbCompiling || (G.mbPreprocessing && !G.mbPreprocessEditing))
		{
			return GraphCompiling();
		}
		if (!G.mbEditing)
		{
			return GraphNotEditing();
		}
		if (P == C || !G.mTopology.ContainsNode(P) || !G.mTopology.ContainsNode(C))
		{
			return GraphInvalid("Manual dependencies require distinct nodes from this graph.");
		}
		for (const auto& E : G.mManualEdges)
		{
			if (E.first == P && E.second == C)
			{
				return {};
			}
		}
		G.mManualEdges.push_back({P, C});
		(void)G.mTopology.AddEdge(P, C, {});
		return {};
	}

	eastl::shared_ptr<FArdaDependencyGraph::FArdaImpl> CloneArdaGraphConstruction(
	    const FArdaDependencyGraph::FArdaImpl& Source,
	    bool bPreservePreprocessing)
	{
		const auto& Authored = !bPreservePreprocessing && Source.mCompilerSource ? *Source.mCompilerSource : Source;
		auto Snapshot = eastl::make_shared<FArdaDependencyGraph::FArdaImpl>();
		Snapshot->mIdentity = Authored.mIdentity;
		Snapshot->mNextResourceGeneration = Authored.mNextResourceGeneration;
		Snapshot->mNextAttachmentOrder = Authored.mNextAttachmentOrder;
		Snapshot->mNextOperationName = Authored.mNextOperationName;
		Snapshot->mOptions = Source.mOptions;
		Snapshot->mTopology = Authored.mTopology.CloneSnapshot();
		Snapshot->mNodePreparations = Authored.mNodePreparations;
		Snapshot->mExternalValues = Authored.mExternalValues;
		Snapshot->mArchiveNodes = Authored.mArchiveNodes;
		Snapshot->mResources = Authored.mResources;
		Snapshot->mCommittedEdits = Authored.mCommittedEdits;
		Snapshot->mResourceGenerations = Authored.mResourceGenerations;
		Snapshot->mResourceGenerationSource = Authored.mResourceGenerationSource;
		Snapshot->mResourceRemaps = Authored.mResourceRemaps;
		Snapshot->mCompiledResourceRemaps = Authored.mCompiledResourceRemaps;
		Snapshot->mNodeRemaps = Authored.mNodeRemaps;
		Snapshot->mGeneratedNames = Authored.mGeneratedNames;
		Snapshot->mImportedBuffers = Authored.mImportedBuffers;
		Snapshot->mImportedTextures = Authored.mImportedTextures;
		Snapshot->mImportedAccelerationStructures = Authored.mImportedAccelerationStructures;
		Snapshot->mResourceAliases = Authored.mResourceAliases;
		Snapshot->mCompiledResourceAliases = Authored.mCompiledResourceAliases;
		Snapshot->mNames = Authored.mNames;
		Snapshot->mResourceNames = Authored.mResourceNames;
		Snapshot->mManualEdges = Authored.mManualEdges;
		Snapshot->mSubgraphAdmissions = Authored.mSubgraphAdmissions;
		Snapshot->mbPreprocessed = Authored.mbPreprocessed;
		if (bPreservePreprocessing)
		{
			Snapshot->mCompilerSource = Source.mCompilerSource;
		}
		Snapshot->mCompile.mExecution->mDevice = Source.mCompile.mExecution->mDevice;
		Snapshot->mCompile.mExecution->mNextFrameSequence = Source.mCompile.mExecution->mNextFrameSequence;
		return Snapshot;
	}

	FArdaSubgraphContext::FArdaSubgraphContext(FArdaGraphEdit& Edit, eastl::vector<FArdaDependencyNodeOutput> Outputs)
	    : mEdit(Edit),
	      mOutputs(eastl::move(Outputs))
	{
	}

	FArdaGraphEdit& FArdaSubgraphContext::GetEdit() noexcept
	{
		return mEdit;
	}

	const FArdaRHIStatus& FArdaSubgraphContext::GetStatus() const noexcept
	{
		return mEdit.GetStatus();
	}

	FArdaDependencyResourceHandle FArdaSubgraphContext::FindInput(const eastl::string& Name)
	{
		for (const auto& Input : mInputs)
		{
			if (Input.mName == Name)
			{
				return Input.mResource;
			}
		}
		mEdit.ReportError(GraphInvalid("Subgraph input must name a readable resource parameter."));
		return {};
	}

	FArdaDependencyResourceHandle FArdaSubgraphContext::FindOutput(const eastl::string& Name)
	{
		for (const auto& Output : mOutputs)
		{
			if (Output.mName == Name)
			{
				return Output.mResource;
			}
		}
		mEdit.ReportError(GraphInvalid("Subgraph output must name a declared output slot."));
		return {};
	}

	FArdaGraphBuffer FArdaSubgraphContext::RequestBufferInput(const eastl::string& Name)
	{
		return mEdit.UseBuffer(FindInput(Name));
	}

	FArdaGraphTexture FArdaSubgraphContext::RequestTextureInput(const eastl::string& Name)
	{
		return mEdit.UseTexture(FindInput(Name));
	}

	FArdaGraphAccelerationStructure FArdaSubgraphContext::RequestAccelerationStructureInput(const eastl::string& Name)
	{
		return mEdit.UseAccelerationStructure(FindInput(Name));
	}

	FArdaGraphBuffer FArdaSubgraphContext::GetBufferOutput(const eastl::string& Name)
	{
		return mEdit.UseBuffer(FindOutput(Name));
	}

	FArdaGraphTexture FArdaSubgraphContext::GetTextureOutput(const eastl::string& Name)
	{
		return mEdit.UseTexture(FindOutput(Name));
	}

	FArdaRHIStatus FArdaSubgraphContext::DeclareOutput(const eastl::string& Name,
	    FArdaDependencyResourceHandle Resource)
	{
		const auto Expected = FindOutput(Name);
		if (!Resource || !mEdit.GetGraph().FindResource(Resource))
		{
			mEdit.ReportError(GraphInvalid("Subgraph output must refer to a live content resource."));
		}
		if (eastl::find(mDeclaredOutputs.begin(), mDeclaredOutputs.end(), Name) != mDeclaredOutputs.end())
		{
			mEdit.ReportError(GraphInvalid("Subgraph outputs must be declared exactly once."));
		}
		if (mEdit.GetStatus())
		{
			mDeclaredOutputs.push_back(Name);
			mOutputBindings.push_back({Expected, Resource});
		}
		return mEdit.GetStatus();
	}

	FArdaRHIStatus FArdaSubgraphContext::ValidateOutputs()
	{
		for (const auto& Output : mOutputs)
		{
			if (eastl::find(mDeclaredOutputs.begin(), mDeclaredOutputs.end(), Output.mName) == mDeclaredOutputs.end())
			{
				mEdit.ReportError(GraphInvalid("Subgraph Build must declare every parent output."));
			}
		}
		return mEdit.GetStatus();
	}
}

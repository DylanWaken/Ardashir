#pragma once

#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Graph/Node/ArdaInductorGraph.h"

#include <EASTL/sort.h>
#include <EASTL/unordered_set.h>

namespace arda::inductor_detail
{
	using FArdaHandle = FArdaGraphNodeHandle;

	inline FArdaRHIStatus Error(const char* Text)
	{
		return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Text);
	}

	template <class Graph>
	inline bool IsDeclaration(const Graph& G, const FArdaDependencyNode& Node)
	{
		const auto& Desc = G.GetNodeDescription(Node);
		return Desc.mbPipelineStageOnly ||
		    (Node.mDefinition->mKind == EArdaDependencyNodeKind::Synchronization && !Node.mDefinition->mRecord &&
		        Desc.mAccesses.empty());
	}

	inline bool AddBytes(uint64_t& A, uint64_t B)
	{
		if (B > UINT64_MAX - A)
		{
			return false;
		}
		A += B;
		return true;
	}

	inline bool IsValidBufferRange(const FArdaRHIBufferRange& Range, const FArdaRHIBufferDesc& Desc)
	{
		return Range.mByteOffset < Desc.mByteSize && Range.mByteSize &&
		    (Range.mByteSize == ArdaRHIWholeBuffer || Range.mByteSize <= Desc.mByteSize - Range.mByteOffset);
	}

	inline bool IsValidTextureRange(const FArdaRHITextureSubresourceRange& Range, const FArdaRHITextureDesc& Desc)
	{
		const auto Valid = [](uint32_t Base, uint32_t Count, uint32_t Total)
		{
			return Base < Total && Count && (Count == ArdaRHIAllSubresources || Count <= Total - Base);
		};
		return Valid(Range.mBaseMipLevel, Range.mMipLevelCount, Desc.mMipLevels) &&
		    Valid(Range.mBaseArraySlice, Range.mArraySliceCount, Desc.mArraySize) &&
		    Valid(Range.mBasePlane, Range.mPlaneCount, GetArdaRHIFormatPlaneCount(Desc.mFormat));
	}

	FArdaRHIStatus ValidateResourceAccesses(const FArdaDependencyGraph::FArdaImpl&, bool AllowAutomaticUsage = false);
	FArdaRHIStatus ValidateResourceUsage(const FArdaDependencyGraph::FArdaImpl&);
	bool HasDefaultPreprocessRules(const FArdaInductorRuleSet& Rules);
	bool HasDefaultCompileRules(const FArdaInductorRuleSet& Rules);
}

namespace arda
{
	struct FArdaInductorGraphAccess
	{
		static FArdaDependencyGraph::FArdaImpl& State(const FArdaInductorGraph& Graph)
		{
			return *static_cast<FArdaDependencyGraph::FArdaImpl*>(Graph.mState);
		}

		static FArdaInductorGraph View(FArdaDependencyGraph::FArdaImpl& Graph, FArdaDependencyGraph* Owner = nullptr)
		{
			return FArdaInductorGraph(&Graph, Owner);
		}

		static FArdaDependencyGraph* Owner(const FArdaInductorGraph& Graph)
		{
			return Graph.mOwner;
		}
	};

	/** Add value and overwrite edges to a topology with the same nodes as Graph. */
	FArdaRHIStatus ResolveArdaDependencyResourceEdges(const FArdaDependencyGraph::FArdaImpl& Graph,
	    FArdaDependencyTopology& Topology,
	    bool bValidate = true);

	/** Validates authored shader arguments and derives layout/resource effects. */
	FArdaRHIStatus DescribeArdaShaderBindings(FArdaDependencyGraph::FArdaImpl& Graph, FArdaDependencyNodeDesc& Desc);
	/** Derives physical effects without a pipeline or native layout, for checking declared stage outputs. */
	FArdaRHIStatus DescribeArdaShaderAccesses(const FArdaDependencyGraph::FArdaImpl& Graph,
	    FArdaDependencyNodeDesc& Desc);

	void InferArdaNodeRequirements(const FArdaDependencyGraph::FArdaImpl& Graph,
	    EArdaDependencyNodeKind Kind,
	    FArdaDependencyNodeDesc& Desc);
	/** Rechecks every attached node without GPU setup; null devices check explicit requirements only. */
	[[nodiscard]] FArdaRHIStatus CheckArdaGraphRequiredFeatures(const FArdaDependencyGraph::FArdaImpl& Graph);

	/** Checks prepared shader contracts independently of graph arguments. */
	FArdaRHIStatus ValidateArdaPipelineShaderContract(const FArdaInductorPipelineConfiguration& Configuration);
	/** Checks complete schema coverage and required access before graph compilation succeeds. */
	FArdaRHIStatus ValidateArdaNodeShaderContract(const FArdaDependencyNodeDesc& Description,
	    const FArdaInductorPipelineConfiguration& Configuration,
	    const eastl::string& Slot);

	inline FArdaRHIStatus BindingError(const eastl::string& Message)
	{
		return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str());
	}

	inline const FArdaDependencyShaderResource* FindArgument(const FArdaDependencyShaderBindings& B,
	    const eastl::string& Path,
	    uint32_t E)
	{
		for (const auto& R : B.mResources)
		{
			if (R.mMember == Path && R.mArrayElement == E)
			{
				return &R;
			}
		}
		return nullptr;
	}
}

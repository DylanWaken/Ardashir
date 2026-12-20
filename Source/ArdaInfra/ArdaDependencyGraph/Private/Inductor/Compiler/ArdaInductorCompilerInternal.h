#pragma once
#include "Inductor/Rules/ArdaInductorGraphInternal.h"
#include "Inductor/Compiler/ArdaInductorPipelineCompiler.h"
#include "Inductor/Rules/ArdaInductorRules.h"
#include <EASTL/unique_ptr.h>
#include <EASTL/sort.h>
#include <EASTL/unordered_set.h>
#include <EASTL/numeric_limits.h>

namespace arda::inductor_detail
{
	inline double NodeCost(const FArdaDependencyGraph::FArdaImpl& Graph, const FArdaDependencyNode& Node)
	{
		return IsDeclaration(Graph, Node) ? 0.0 : double(Graph.GetNodeDescription(Node).mEstimatedCost);
	}

	FArdaRHIStatus AssignQueues(const FArdaDependencyGraph::FArdaImpl&, FArdaInductorCompileResult&);

	inline bool UsesContextSwitch(const FArdaInductorCompileResult& Compile,
	    const FArdaDependencyNode& Node,
	    EArdaRHIQueueType Queue)
	{
		if (Node.mDefinition->mKind == EArdaDependencyNodeKind::Native)
		{
			const auto& Selection =
			    Compile.mNodes.at(Node.mHandle).mNativeRoutes[GetArdaRHIQueueIndex(Queue)].mSelection;
			return Selection && Selection.mValue == EArdaComputeExecutionMode::ContextSwitching;
		}
		return false;
	}

	FArdaRHIStatus ValidateNodeOrder(const FArdaDependencyGraph::FArdaImpl&, const FArdaInductorCompileResult&);
	FArdaRHIStatus ValidateQueueAssignment(const FArdaInductorQueueContext&, const FArdaInductorCompileResult&);
}

namespace arda
{
	FArdaRHIStatus InitializeArdaInductorNodes(FArdaDependencyGraph::FArdaImpl& Graph);
}

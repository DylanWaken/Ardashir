#include "Graph/Node/ArdaGraphEdit.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Graph/Resources/ArdaGraphResourceValidation.h"
#include "RHI/Config/ArdaAssert.h"
#include <EASTL/sort.h>
#include <functional>
#include <queue>
#include <vector>

namespace arda
{
	FArdaRHIStatus FArdaDependencyGraph::MergeGraphEdit(FArdaGraphEdit& Edit, FArdaDependencyGraph& Destination)
	{
		const auto& Source = *Edit.mRecordingGraph->mImpl;
		const auto& Base = *Edit.mBase;
		auto& Combined = *Destination.mImpl;
		eastl::vector<FArdaGraphNodeHandle> Added;
		eastl::unordered_map<FArdaDependencyResourceHandle, eastl::string, FArdaDependencyResourceHandleHash>
		    OutputNames;
		// Rebase generated names in recording order, not node/resource storage order. This gives
		// identical scripts the same names whether workers opened before or after prior commits.
		eastl::vector<eastl::string> Generated;
		for (const auto& Name : Source.mGeneratedNames)
		{
			if (!Base.mGeneratedNames.count(Name))
			{
				Generated.push_back(Name);
			}
		}
		const auto NameSequence = [](const eastl::string& Name)
		{
			uint64_t Sequence = 0;
			for (size_t Index = Name.find_last_of('#') + 1; Index < Name.size(); ++Index)
			{
				Sequence = Sequence * 10 + uint64_t(Name[Index] - '0');
			}
			return Sequence;
		};
		eastl::sort(Generated.begin(),
		    Generated.end(),
		    [&](const auto& Left, const auto& Right)
		    {
			    return NameSequence(Left) < NameSequence(Right);
		    });
		eastl::unordered_map<eastl::string, eastl::string> Names;
		for (const auto& Original : Generated)
		{
			const auto Prefix = Original.substr(0, Original.find_last_of('#'));
			eastl::string Name;
			do
			{
				Name = Prefix + "#" + eastl::to_string(Combined.mNextOperationName++);
			} while (Combined.mNames.count(Name) || Combined.mResourceNames.count(Name) ||
			    Combined.mGeneratedNames.count(Name));
			Combined.mGeneratedNames.insert(Name);
			Names.emplace(Original, eastl::move(Name));
		}
		for (const auto Handle : Source.mTopology.GetNodes())
		{
			if (Base.mTopology.ContainsNode(Handle))
			{
				if (Source.mTopology.TryGetNode(Handle)->mPayload.mbStageMaterialized)
				{
					Combined.mTopology.TryGetNode(Combined.ResolveNode(Handle))->mPayload.mbStageMaterialized = true;
				}
				continue;
			}
			auto Node = Source.mTopology.TryGetNode(Handle)->mPayload;
			if (Source.mGeneratedNames.count(Node.mName))
			{
				Node.mName = Names.at(Node.mName);
				Combined.mGeneratedNames.insert(Node.mName);
			}
			else if (Combined.mNames.count(Node.mName))
			{
				return GraphInvalid(
				    ("Concurrent edits declared the same explicit operation name: " + Node.mName).c_str());
			}
			Node.mAttachmentOrder = Combined.mNextAttachmentOrder++;
			const auto Inserted = Combined.mTopology.AddNode(eastl::move(Node));
			if (!Inserted)
			{
				return GraphInvalid("Cannot allocate a committed graph node.");
			}
			const auto& Name = Combined.mTopology.TryGetNode(Inserted)->mPayload.mName;
			Combined.mTopology.TryGetNode(Inserted)->mPayload.mHandle = Inserted;
			Combined.mNames.emplace(Name, Inserted);
			Combined.mNodeRemaps[Handle] = Inserted;
			const auto Prepared = Source.mNodePreparations.find(Handle);
			if (Prepared != Source.mNodePreparations.end())
			{
				Combined.mNodePreparations[Inserted] = Prepared->second;
			}
			Added.push_back(Inserted);
			for (const auto& Output : Combined.mTopology.TryGetNode(Inserted)->mPayload.mOutputs)
			{
				OutputNames.emplace(Output.mResource, "Node output " + Name + "/" + Output.mName + "/");
			}
		}
		for (size_t Index = 0; Index < Source.mResources.size(); ++Index)
		{
			if (Index < Base.mResources.size())
			{
				// Keep is monotonic: independent edits cannot erase another edit's outputs.
				Combined.mResources[Index].mbOutput |= Source.mResources[Index].mbOutput;
				Combined.mResources[Index].mbRevisionOrdered |= Source.mResources[Index].mbRevisionOrdered;
				continue;
			}
			auto Resource = Source.mResources[Index];
			const FArdaDependencyResourceHandle Original{Source.mIdentity,
			    uint32_t(Index),
			    Source.mResourceGenerations[Index]};
			const auto PhysicalIdentity = GetArdaGraphPhysicalIdentity(Resource);
			if (Resource.mbRevisionOrdered && PhysicalIdentity)
			{
				const auto Existing = eastl::find_if(Combined.mResources.begin(),
				    Combined.mResources.end(),
				    [&](const auto& Candidate)
				    {
					    return Candidate.mExternalKind == Resource.mExternalKind &&
					        GetArdaGraphPhysicalIdentity(Candidate) == PhysicalIdentity;
				    });
				if (Existing != Combined.mResources.end())
				{
					const auto CanonicalIndex = uint32_t(Existing - Combined.mResources.begin());
					Existing->mbRevisionOrdered = true;
					Existing->mbOutput |= Resource.mbOutput;
					Combined.mResourceRemaps[Original] = {Combined.mIdentity,
					    CanonicalIndex,
					    Combined.mResourceGenerations[CanonicalIndex]};
					continue;
				}
			}
			if (Source.mGeneratedNames.count(Resource.mName))
			{
				Resource.mName = Names.at(Resource.mName);
				Combined.mGeneratedNames.insert(Resource.mName);
			}
			else if (Resource.mName.find("Node output ") == 0)
			{
				const auto Output = OutputNames.find(Original);
				if (Output != OutputNames.end())
				{
					Resource.mName = Output->second + eastl::to_string(Combined.mResources.size());
				}
			}
			auto Created = Destination.CreateResource(eastl::move(Resource));
			if (!Created)
			{
				return Created.mStatus;
			}
			Combined.mResourceRemaps[Original] = Created.mValue;
		}
		for (const auto Handle : Added)
		{
			auto& Node = Combined.mTopology.TryGetNode(Handle)->mPayload;
			Combined.NormalizeDescription(Combined.GetNodeDescription(Node));
			for (auto& Output : Node.mOutputs)
			{
				Output.mResource = Combined.ResolveResource(Output.mResource);
			}
		}
		for (size_t Index = Base.mManualEdges.size(); Index < Source.mManualEdges.size(); ++Index)
		{
			const auto& Edge = Source.mManualEdges[Index];
			if (auto Status =
			        Destination.AddDependency(Combined.ResolveNode(Edge.first), Combined.ResolveNode(Edge.second));
			    !Status)
			{
				return Status;
			}
		}
		for (const auto& Layout : Source.mCompile.mExecution->mAutomaticLayouts)
		{
			if (eastl::find(Combined.mCompile.mExecution->mAutomaticLayouts.begin(),
			        Combined.mCompile.mExecution->mAutomaticLayouts.end(),
			        Layout) == Combined.mCompile.mExecution->mAutomaticLayouts.end())
			{
				Combined.mCompile.mExecution->mAutomaticLayouts.push_back(Layout);
			}
		}
		if (Edit.mbOptionsChanged)
		{
			Combined.mOptions = Source.mOptions;
		}
		Combined.mNextOperationName = eastl::max(Combined.mNextOperationName, Source.mNextOperationName);
		return {};
	}

	void FArdaDependencyGraph::RefreshConstructionKeys(FArdaImpl& Graph)
	{
		FArdaConstructionKeyScope Scope(Graph);
		for (const auto Handle : Graph.mTopology.GetNodes())
		{
			auto& Node = Graph.mTopology.TryGetNode(Handle)->mPayload;
			if (Node.mbUnboundExternalParameters)
			{
				Node.mConstructionKey = Node.mArchivedParameters;
			}
			else if (Node.mSourceParameters)
			{
				Node.mConstructionKey = Node.mDefinition->mCanonicalKey(Node.mSourceParameters.get());
			}
		}
	}

	namespace
	{
		struct FArdaEditResourceUse
		{
			uint32_t mEdit = 0;
			uint64_t mRevision = 0;
			bool mbVersioned = false;
		};
	}

	void NormalizeArdaGraphEditRevisions(FArdaDependencyGraph::FArdaImpl& Graph)
	{
		for (auto& Edit : Graph.mCommittedEdits)
		{
			eastl::unordered_map<FArdaDependencyResourceHandle, uint64_t, FArdaDependencyResourceHandleHash> Revisions;
			eastl::vector<FArdaGraphResourceRevision> Canonical;
			Canonical.reserve(Edit.mResources.size());
			for (const auto& Revision : Edit.mResources)
			{
				const auto Resource = Graph.ResolveResource(Revision.mResource);
				if (!Graph.HasResource(Resource))
				{
					ARDA_CHECK_MSG("Resource revision ordering contains a stale resource identity.");
				}
				const auto Existing = Revisions.emplace(Resource, Revision.mRevision);
				if (!Existing.second && Existing.first->second != Revision.mRevision)
				{
					ARDA_CHECK_MSG(
					    "Resource revision ordering is impossible: one edit assigns different versions to aliased storage.");
				}
				if (Existing.second)
				{
					Canonical.push_back({Resource, Revision.mRevision});
				}
				Graph.mResources[Resource.mIndex].mbRevisionOrdered = true;
			}
			Edit.mResources = eastl::move(Canonical);
		}
	}

	void OrderArdaGraphEdits(FArdaDependencyGraph::FArdaImpl& Graph)
	{
		bool bHasRevisions = false;
		for (const auto& Edit : Graph.mCommittedEdits)
		{
			bHasRevisions |= !Edit.mResources.empty();
		}
		if (!bHasRevisions)
		{
			return;
		}
		NormalizeArdaGraphEditRevisions(Graph);
		if (Graph.mCommittedEdits.size() > UINT32_MAX)
		{
			ARDA_CHECK_MSG("Resource revision ordering exceeds the supported edit count.");
		}
		const auto Count = uint32_t(Graph.mCommittedEdits.size());
		eastl::unordered_map<FArdaGraphNodeHandle, uint32_t, FArdaGraphNodeHandleHash> Owners;
		eastl::unordered_map<uint32_t, eastl::vector<FArdaEditResourceUse>> Resources;
		for (uint32_t EditIndex = 0; EditIndex < Count; ++EditIndex)
		{
			const auto& Edit = Graph.mCommittedEdits[EditIndex];
			eastl::unordered_map<uint32_t, uint64_t> Revisions;
			for (const auto& Revision : Edit.mResources)
			{
				const auto Resource = Graph.ResolveResource(Revision.mResource);
				if (!Graph.HasResource(Resource))
				{
					ARDA_CHECK_MSG("Resource revision ordering contains a stale resource identity.");
				}
				Revisions.emplace(Resource.mIndex, Revision.mRevision);
			}
			eastl::unordered_set<uint32_t> Accessed;
			for (auto Node : Edit.mNodes)
			{
				Node = Graph.ResolveNode(Node);
				const auto* Entry = Graph.mTopology.TryGetNode(Node);
				if (!Entry)
				{
					continue;
				}
				if (!Owners.emplace(Node, EditIndex).second)
				{
					ARDA_CHECK_MSG("Resource revision ordering assigns one operation to multiple edits.");
				}
				for (const auto& Access : Graph.GetNodeDescription(Entry->mPayload).mAccesses)
				{
					const auto Resource = Graph.ResolveResource(Access.mResource);
					if (!Graph.HasResource(Resource) || !Accessed.insert(Resource.mIndex).second)
					{
						continue;
					}
					const auto Revision = Revisions.find(Resource.mIndex);
					Resources[Resource.mIndex].push_back(
					    {EditIndex, Revision == Revisions.end() ? 0 : Revision->second, Revision != Revisions.end()});
				}
			}
		}
		eastl::vector<eastl::vector<uint32_t>> Edges(Count);
		eastl::vector<uint32_t> Incoming(Count, 0);
		eastl::unordered_set<uint64_t> UniqueEdges;
		const auto AddEdge = [&](uint32_t Before, uint32_t After)
		{
			if (Before != After && UniqueEdges.insert((uint64_t(Before) << 32) | After).second)
			{
				Edges[Before].push_back(After);
				++Incoming[After];
			}
		};
		for (const auto& Resource : Resources)
		{
			eastl::vector<FArdaEditResourceUse> Versioned;
			for (const auto& Use : Resource.second)
			{
				if (Use.mbVersioned)
				{
					Versioned.push_back(Use);
				}
			}
			if (Versioned.empty())
			{
				continue;
			}
			eastl::sort(Versioned.begin(),
			    Versioned.end(),
			    [](const auto& Left, const auto& Right)
			    {
				    return Left.mRevision != Right.mRevision ? Left.mRevision < Right.mRevision
				                                             : Left.mEdit < Right.mEdit;
			    });
			for (size_t Index = 1; Index < Versioned.size(); ++Index)
			{
				AddEdge(Versioned[Index - 1].mEdit, Versioned[Index].mEdit);
			}
			uint32_t PreviousUnversioned = UINT32_MAX;
			eastl::vector<uint32_t> Segment;
			for (const auto& Use : Resource.second)
			{
				if (PreviousUnversioned != UINT32_MAX)
				{
					AddEdge(PreviousUnversioned, Use.mEdit);
				}
				if (Use.mbVersioned)
				{
					Segment.push_back(Use.mEdit);
				}
				else
				{
					for (const auto Before : Segment)
					{
						AddEdge(Before, Use.mEdit);
					}
					Segment.clear();
					PreviousUnversioned = Use.mEdit;
				}
			}
		}
		const auto AddNodeEdge = [&](FArdaGraphNodeHandle Before, FArdaGraphNodeHandle After)
		{
			const auto From = Owners.find(Graph.ResolveNode(Before));
			const auto To = Owners.find(Graph.ResolveNode(After));
			if (From != Owners.end() && To != Owners.end())
			{
				AddEdge(From->second, To->second);
			}
		};
		for (const auto& Edge : Graph.mManualEdges)
		{
			AddNodeEdge(Edge.first, Edge.second);
		}
		for (const auto Node : Graph.mTopology.GetNodes())
		{
			const auto& Desc = Graph.GetNodeDescription(Graph.mTopology.TryGetNode(Node)->mPayload);
			AddNodeEdge(Desc.mGraphicsInput.GetProducer(), Node);
			for (const auto& Input : Desc.mRayInputs)
			{
				AddNodeEdge(Input.GetProducer(), Node);
			}
		}
		std::priority_queue<uint32_t, std::vector<uint32_t>, std::greater<uint32_t>> Ready;
		for (uint32_t Index = 0; Index < Count; ++Index)
		{
			if (Incoming[Index] == 0)
			{
				Ready.push(Index);
			}
		}
		eastl::vector<uint32_t> Order;
		Order.reserve(Count);
		while (!Ready.empty())
		{
			const auto Index = Ready.top();
			Ready.pop();
			Order.push_back(Index);
			for (const auto After : Edges[Index])
			{
				if (--Incoming[After] == 0)
				{
					Ready.push(After);
				}
			}
		}
		if (Order.size() != Count)
		{
			ARDA_CHECK_MSG(
			    "Resource revision ordering is impossible: shared resources or explicit dependencies form an edit cycle.");
		}
		auto Nodes = Graph.mTopology.GetNodes();
		eastl::sort(Nodes.begin(),
		    Nodes.end(),
		    [&](const auto Left, const auto Right)
		    {
			    return Graph.mTopology.TryGetNode(Left)->mPayload.mAttachmentOrder <
			        Graph.mTopology.TryGetNode(Right)->mPayload.mAttachmentOrder;
		    });
		uint64_t Attachment = 1;
		for (const auto Node : Nodes)
		{
			if (!Owners.count(Node))
			{
				Graph.mTopology.TryGetNode(Node)->mPayload.mAttachmentOrder = Attachment++;
			}
		}
		for (const auto EditIndex : Order)
		{
			for (const auto Node : Graph.mCommittedEdits[EditIndex].mNodes)
			{
				if (auto* Entry = Graph.mTopology.TryGetNode(Graph.ResolveNode(Node)))
				{
					Entry->mPayload.mAttachmentOrder = Attachment++;
				}
			}
		}
		Graph.mNextAttachmentOrder = Attachment;
	}
}

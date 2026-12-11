#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Graph/Node/ArdaGraphDescriptionArchive.h"
#include "Graph/Node/ArdaGraphRevisionState.h"
#include "Graph/Node/ArdaGraphRecordingScope.h"
#include "Graph/Resources/ArdaGraphResourceValidation.h"
#include "Inductor/Runtime/ArdaInductorRuntime.h"
#include <EASTL/algorithm.h>
#include <EASTL/sort.h>

namespace arda
{
	namespace
	{
		FArdaRHIStatus InvalidExternal(const eastl::string& Message)
		{
			return GraphInvalid(Message.c_str());
		}

		void ConfigureHandles(FArdaGraphArchiveWriter& Archive, const FArdaDependencyGraph::FArdaImpl& Graph)
		{
			Archive.mResourceIndex = [&Graph, &Archive](FArdaDependencyResourceHandle Handle)
			{
				if (!Graph.HasResource(Handle))
				{
					Archive.Fail("External parameter contains a stale resource handle.");
					return UINT32_MAX;
				}
				return Graph.ResolveResource(Handle).mIndex;
			};
			Archive.mNodeIndex = [&Graph, &Archive](FArdaGraphNodeHandle Handle)
			{
				Handle = Graph.ResolveNode(Handle);
				for (uint32_t Index = 0; Index < Graph.mArchiveNodes.size(); ++Index)
				{
					if (Graph.ResolveNode(Graph.mArchiveNodes[Index]) == Handle)
					{
						return Index;
					}
				}
				Archive.Fail("External parameter contains a stale node handle.");
				return UINT32_MAX;
			};
		}

		template <class MutateFn>
		FArdaRHIStatus MutateExternalBindings(const FArdaDependencyGraph& Self,
		    FArdaDependencyGraph::FArdaRevisionState& Revisions,
		    eastl::shared_ptr<FArdaDependencyGraph::FArdaImpl>& Impl,
		    MutateFn&& Mutate)
		{
			if (auto Status = CheckArdaGraphRecordingReentry(&Revisions); !Status)
			{
				return Status;
			}
			std::lock_guard<std::recursive_mutex> Lock(Revisions.mMutex);
			if (Self.IsEditing() || Impl->mbCompiling || Impl->mbPreprocessing || Impl->mbExecuting)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "Bind external slots only on a closed graph outside preprocessing, compilation and execution.");
			}
			auto RetireAndPublish = [&](eastl::shared_ptr<FArdaDependencyGraph::FArdaImpl> Bound) -> FArdaRHIStatus
			{
				Revisions.mCache.clear();
				Revisions.mEditKeys.assign(1, BuildArdaGraphConstructionKey(*Bound));
				Revisions.mbBuilding = true;
				Revisions.mbLocked = false;
				Impl = eastl::move(Bound);
				return {};
			};
			auto DrainCache = [&]() -> FArdaRHIStatus
			{
				for (const auto& Entry : Revisions.mCache)
				{
					if (Entry.mGraph->mCompile.mExecution->mRuntime)
					{
						if (auto Status = Entry.mGraph->mCompile.mExecution->mRuntime->WaitAll(); !Status)
						{
							return Status;
						}
					}
				}
				return {};
			};
			return Mutate(*Impl, DrainCache, RetireAndPublish);
		}
	}

	eastl::vector<FArdaGraphExternalValueSlot> FArdaDependencyGraph::GetExternalValueSlots(bool bOnlyUnbound) const
	{
		eastl::vector<FArdaGraphExternalValueSlot> Slots;
		for (const auto& Entry : GetReadImpl().mExternalValues)
		{
			if (!bOnlyUnbound || !Entry.second.mValue)
			{
				Slots.push_back({Entry.first, Entry.second.mTypeName, bool(Entry.second.mValue)});
			}
		}
		eastl::sort(Slots.begin(),
		    Slots.end(),
		    [](const auto& Left, const auto& Right)
		    {
			    return Left.mName < Right.mName;
		    });
		return Slots;
	}

	FArdaRHIStatus FArdaDependencyGraph::ApplyExternalValueBinding(FArdaGraphExternalValueBinding Binding)
	{
		return MutateExternalBindings(*this,
		    *mRevisions,
		    mImpl,
		    [&](FArdaImpl& Graph, auto&& DrainCache, auto&& Publish) -> FArdaRHIStatus
		    {
			    if (Binding.mName.empty())
			    {
				    return GraphInvalid("External value slots require an explicit nonempty name.");
			    }
			    const auto Found = Graph.mExternalValues.find(Binding.mName);
			    if (Found != Graph.mExternalValues.end())
			    {
				    if (Binding.mTypeName.empty())
				    {
					    Binding.mTypeName = Found->second.mTypeName;
				    }
				    if (Binding.mTypeName != Found->second.mTypeName ||
				        (Found->second.mType && Binding.mType != Found->second.mType))
				    {
					    return GraphInvalid("External value binding does not match its declared type.");
				    }
				    if (!Binding.mValue)
				    {
					    return {}; // Redeclaring an existing slot retains its binding.
				    }
			    }
			    if (Binding.mTypeName.empty())
			    {
				    return GraphInvalid("New external value slots require a portable type name.");
			    }
			    if (Binding.mIdentity)
			    {
				    for (const auto& Entry : Graph.mExternalValues)
				    {
					    if (Entry.first != Binding.mName && Entry.second.mIdentity == Binding.mIdentity &&
					        Entry.second.mType == Binding.mType)
					    {
						    return GraphInvalid(
						        "The same external reference cannot have two slot names for one parameter type.");
					    }
				    }
			    }
			    if (auto Status = DrainCache(); !Status)
			    {
				    return Status;
			    }
			    auto Bound = CloneArdaGraphConstruction(Graph);
			    Bound->mCompilerSource.reset();
			    const auto Captured = CaptureArdaGraphExternalParameters(*Bound);
			    if (Found != Graph.mExternalValues.end() && Found->second.mValue && !Captured)
			    {
				    return Captured;
			    }
			    Bound->mExternalValues[Binding.mName] = eastl::move(Binding);
			    if (auto Status = RebindArdaGraphExternalParameters(*Bound); !Status)
			    {
				    return Status;
			    }
			    return Publish(eastl::move(Bound));
		    });
	}

	FArdaRHIStatus FArdaDependencyGraph::ApplyExternalResourceBinding(FArdaDependencyResourceDesc Resource)
	{
		return MutateExternalBindings(*this,
		    *mRevisions,
		    mImpl,
		    [&](FArdaImpl& Graph, auto&& DrainCache, auto&& Publish) -> FArdaRHIStatus
		    {
			    const auto Found = Graph.mResourceNames.find(Resource.mName);
			    if (Found == Graph.mResourceNames.end() || !Graph.mResources[Found->second].IsExternal())
			    {
				    return GraphInvalid("External binding must name an existing external-resource slot.");
			    }
			    for (size_t Index = 0; Index < Graph.mResources.size(); ++Index)
			    {
				    if (Index == Found->second)
				    {
					    continue;
				    }
				    const auto& Other = Graph.mResources[Index];
				    if ((Resource.mExternalBuffer &&
				            GetArdaGraphPhysicalIdentity(Other.mExternalBuffer) ==
				                GetArdaGraphPhysicalIdentity(Resource.mExternalBuffer)) ||
				        (Resource.mExternalTexture &&
				            GetArdaGraphPhysicalIdentity(Other.mExternalTexture) ==
				                GetArdaGraphPhysicalIdentity(Resource.mExternalTexture)) ||
				        (Resource.mExternalAccelerationStructure &&
				            GetArdaGraphPhysicalIdentity(Other.mExternalAccelerationStructure) ==
				                GetArdaGraphPhysicalIdentity(Resource.mExternalAccelerationStructure)))
				    {
					    return GraphInvalid("The same native resource cannot bind two different graph slots.");
				    }
			    }
			    if (auto Status = DrainCache(); !Status)
			    {
				    return Status;
			    }
			    auto Bound = CloneArdaGraphConstruction(Graph);
			    Bound->mCompilerSource.reset();
			    Bound->mResources[Found->second] = eastl::move(Resource);
			    Bound->mImportedBuffers.clear();
			    Bound->mImportedTextures.clear();
			    Bound->mImportedAccelerationStructures.clear();
			    for (const auto& Value : Bound->mResources)
			    {
				    if (Value.mExternalBuffer)
				    {
					    Bound->mImportedBuffers.insert(GetArdaGraphPhysicalIdentity(Value.mExternalBuffer));
				    }
				    if (Value.mExternalTexture)
				    {
					    Bound->mImportedTextures.insert(GetArdaGraphPhysicalIdentity(Value.mExternalTexture));
				    }
				    if (Value.mExternalAccelerationStructure)
				    {
					    Bound->mImportedAccelerationStructures.insert(
					        GetArdaGraphPhysicalIdentity(Value.mExternalAccelerationStructure));
				    }
			    }
			    return Publish(eastl::move(Bound));
		    });
	}

	FArdaRHIStatus ValidateArdaGraphExternalBindings(const FArdaDependencyGraph::FArdaImpl& Graph)
	{
		for (const auto& Resource : Graph.mResources)
		{
			if (Resource.IsExternal() && !Resource.HasExternalBinding())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    (eastl::string("External resource slot '") + Resource.mName +
				        "' requires a binding before compilation.")
				        .c_str());
			}
		}
		for (const auto& Entry : Graph.mExternalValues)
		{
			if (!Entry.second.mValue)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    (eastl::string("External value slot '") + Entry.first + "' requires a binding before compilation.")
				        .c_str());
			}
		}
		return {};
	}

	void ConfigureArdaGraphExternalWriter(FArdaGraphArchiveWriter& Archive,
	    const FArdaDependencyGraph::FArdaImpl& Graph)
	{
		Archive.mExternalReference = [&Graph](const void* Identity, const void* Type) -> TArdaRHIResult<eastl::string>
		{
			for (const auto& Entry : Graph.mExternalValues)
			{
				const auto& Binding = Entry.second;
				if (Binding.mValue && Binding.mIdentity == Identity && Binding.mType == Type)
				{
					return {Entry.first, {}};
				}
			}
			return {{},
			    InvalidExternal(
			        "Caller-owned parameter references must be named with BindExternalValue before serialization.")};
		};
		Archive.mExternalSlot = [&Graph](const eastl::string& Name, const void* Type)
		{
			const auto Found = Graph.mExternalValues.find(Name);
			if (Found == Graph.mExternalValues.end())
			{
				return InvalidExternal("External value slot '" + Name + "' is not declared.");
			}
			if (Found->second.mType && Found->second.mType != Type)
			{
				return InvalidExternal("External value slot '" + Name + "' has a different parameter type.");
			}
			return FArdaRHIStatus{};
		};
	}

	void ConfigureArdaGraphExternalReader(FArdaGraphArchiveReader& Archive, FArdaDependencyGraph::FArdaImpl& Graph)
	{
		Archive.mExternalReference = [&Graph](const eastl::string& Name,
		                                 const void* Type) -> TArdaRHIResult<eastl::shared_ptr<const void>>
		{
			const auto Found = Graph.mExternalValues.find(Name);
			if (Found == Graph.mExternalValues.end())
			{
				return {{}, InvalidExternal("Archive references undeclared external value slot '" + Name + "'.")};
			}
			auto& Binding = Found->second;
			if (Binding.mType && Binding.mType != Type)
			{
				return {{}, InvalidExternal("External value slot '" + Name + "' has incompatible parameter types.")};
			}
			Binding.mType = Type;
			return {Binding.mValue, {}};
		};
	}

	FArdaRHIStatus WriteArdaGraphExternalValues(FArdaGraphArchiveWriter& Archive,
	    const FArdaDependencyGraph::FArdaImpl& Graph)
	{
		eastl::vector<eastl::string> Names;
		for (const auto& Entry : Graph.mExternalValues)
		{
			Names.push_back(Entry.first);
		}
		eastl::sort(Names.begin(), Names.end());
		Archive.WriteInteger(Names.size(), 8);
		for (const auto& Name : Names)
		{
			Archive.Fields(Name, Graph.mExternalValues.at(Name).mTypeName);
		}
		ConfigureArdaGraphExternalWriter(Archive, Graph);
		return Archive.GetStatus();
	}

	FArdaRHIStatus ReadArdaGraphExternalValues(FArdaGraphArchiveReader& Archive, FArdaDependencyGraph::FArdaImpl& Graph)
	{
		const auto Count = Archive.ReadCount();
		for (size_t Index = 0; Index < Count && Archive.GetStatus(); ++Index)
		{
			FArdaGraphExternalValueBinding Binding;
			Archive.Fields(Binding.mName, Binding.mTypeName);
			if (Binding.mName.empty() || Binding.mTypeName.empty() ||
			    !Graph.mExternalValues.emplace(Binding.mName, Binding).second)
			{
				Archive.Fail("External value slots require unique nonempty names and portable type names.");
			}
		}
		ConfigureArdaGraphExternalReader(Archive, Graph);
		return Archive.GetStatus();
	}

	FArdaRHIStatus CaptureArdaGraphExternalParameters(FArdaDependencyGraph::FArdaImpl& Graph)
	{
		FArdaRHIStatus Result;
		for (auto Handle : Graph.mTopology.GetNodes())
		{
			if (eastl::find(Graph.mArchiveNodes.begin(), Graph.mArchiveNodes.end(), Handle) ==
			    Graph.mArchiveNodes.end())
			{
				Graph.mArchiveNodes.push_back(Handle);
			}
		}
		const auto Capture = [&](auto& Node, const eastl::shared_ptr<const void>& Parameters)
		{
			if (!Node.mDefinition || !Node.mDefinition->mSerializeParameters || !Parameters)
			{
				if (Result)
				{
					Result =
					    InvalidExternal("Rebinding contextual parameters requires a portable node parameter schema.");
				}
				return;
			}
			FArdaGraphArchiveWriter Archive;
			ConfigureHandles(Archive, Graph);
			ConfigureArdaGraphExternalWriter(Archive, Graph);
			if (!Node.mExternalParameterNames.empty())
			{
				Archive.mExternalNames = &Node.mExternalParameterNames;
			}
			auto Status = Node.mDefinition->mSerializeParameters(Parameters.get(), Archive);
			if (Status && Archive.GetStatus())
			{
				Node.mArchivedParameters = Archive.GetData();
			}
			else if (Result)
			{
				Result = Status ? Archive.GetStatus() : Status;
				Result.mMessage = "Cannot rebind node '" + Node.mName + "': " + Result.mMessage;
			}
		};
		for (auto Handle : Graph.mTopology.GetNodes())
		{
			auto& Node = Graph.mTopology.TryGetNode(Handle)->mPayload;
			Capture(Node, Node.mSourceParameters);
		}
		for (auto& Admission : Graph.mSubgraphAdmissions)
		{
			Capture(Admission, Admission.mParameters);
		}
		return Result;
	}

	FArdaRHIStatus RebindArdaGraphExternalParameters(FArdaDependencyGraph::FArdaImpl& Graph)
	{
		eastl::vector<FArdaDependencyResourceHandle> Resources;
		eastl::vector<EArdaGraphResourceKind> Kinds;
		for (uint32_t Index = 0; Index < Graph.mResources.size(); ++Index)
		{
			Resources.push_back({Graph.mIdentity, Index, Graph.mResourceGenerations[Index]});
			const auto& Resource = Graph.mResources[Index];
			Kinds.push_back(Resource.mExternalKind == EArdaGraphExternalResourceKind::AccelerationStructure
			        ? EArdaGraphResourceKind::AccelerationStructure
			        : Resource.mbTexture ? EArdaGraphResourceKind::Texture
			                             : EArdaGraphResourceKind::Buffer);
		}
		const auto Rebind = [&](auto& Node, eastl::shared_ptr<const void>& Parameters) -> FArdaRHIStatus
		{
			if (Node.mArchivedParameters.empty() || !Node.mDefinition || !Node.mDefinition->mDeserializeParameters)
			{
				return {};
			}
			FArdaGraphArchiveReader Archive(Node.mArchivedParameters);
			Archive.mResources = &Resources;
			Archive.mResourceKinds = &Kinds;
			Archive.mNodes = &Graph.mArchiveNodes;
			eastl::vector<eastl::string> Names;
			Archive.mExternalNames = &Names;
			ConfigureArdaGraphExternalReader(Archive, Graph);
			auto Decoded = Node.mDefinition->mDeserializeParameters(Archive);
			if (!Decoded)
			{
				return Decoded.mStatus;
			}
			if (auto Status = Archive.Finish(); !Status)
			{
				return Status;
			}
			Parameters = eastl::move(Decoded.mValue);
			Node.mExternalParameterNames = eastl::move(Names);
			Node.mbUnboundExternalParameters = Archive.mbHasUnboundExternalReferences;
			return {};
		};
		for (auto Handle : Graph.mTopology.GetNodes())
		{
			auto& Node = Graph.mTopology.TryGetNode(Handle)->mPayload;
			if (auto Status = Rebind(Node, Node.mSourceParameters); !Status)
			{
				return Status;
			}
			if (!Node.mbUnboundExternalParameters && Node.mDefinition && Node.mDefinition->mCanonicalKey)
			{
				Node.mCanonicalKey = Node.mDefinition->mCanonicalKey(Node.mSourceParameters.get());
				Node.mConstructionKey.clear();
			}
			Graph.mNodePreparations.erase(Handle);
		}
		for (auto& Admission : Graph.mSubgraphAdmissions)
		{
			if (auto Status = Rebind(Admission, Admission.mParameters); !Status)
			{
				return Status;
			}
		}
		return {};
	}
}

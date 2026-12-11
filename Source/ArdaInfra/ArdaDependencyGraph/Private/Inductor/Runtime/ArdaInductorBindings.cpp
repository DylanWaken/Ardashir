#include "Inductor/Compiler/ArdaInductorPch.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Inductor/Rules/ArdaInductorGraphInternal.h"

#include <EASTL/algorithm.h>
#include <EASTL/sort.h>

namespace arda
{
	namespace
	{
		FArdaRHIResourceRef Physical(const FArdaDependencyGraph::FArdaImpl& G,
		    FArdaInductorFrame& Frame,
		    FArdaDependencyResourceHandle R,
		    const FArdaRHISamplerRef& Sampler)
		{
			if (Sampler)
			{
				return FArdaRHIResourceRef(Sampler.Get());
			}
			const auto& D = G.mResources[R.mIndex];
			if (D.mbTexture)
			{
				return FArdaRHIResourceRef(Frame.mMemory.mTextures[R.mIndex].Get());
			}
			if (D.mExternalAccelerationStructure)
			{
				return FArdaRHIResourceRef(Frame.mMemory.mAccelerationStructures[R.mIndex].Get());
			}
			return FArdaRHIResourceRef(Frame.mMemory.mBuffers[R.mIndex].Get());
		}

		bool MatchesSchema(const FArdaDependencyShaderBindings& B, const FArdaRHIBindingLayoutRef& Layout)
		{
			if (!B.mMetadata || !Layout || Layout->GetBindlessDesc())
			{
				return false;
			}
			eastl::vector<FArdaRHIBindingLayoutDesc> Generated;
			if (!B.mMetadata->BuildBindingLayoutDescs(Generated))
			{
				return false;
			}
			return eastl::any_of(Generated.begin(),
			    Generated.end(),
			    [&](const auto& D)
			    {
				    return D == Layout->GetDesc();
			    });
		}

		FArdaRHIBindingSetDesc MakeSet(const FArdaDependencyGraph::FArdaImpl& G,
		    FArdaInductorFrame& Frame,
		    const FArdaDependencyShaderBindings& B,
		    const FArdaRHIBindingLayoutRef& Layout)
		{
			FArdaRHIBindingSetDesc Set;
			Set.mLayout = Layout;
			eastl::vector<FArdaFlattenedShaderParameterMember> Members;
			B.mMetadata->GetFlattenedMembers(Members);
			for (const auto& F : Members)
			{
				const auto& M = *F.mMember;
				if (M.mKind == EArdaShaderParameterKind::Value || M.mKind == EArdaShaderParameterKind::PushConstants ||
				    M.mRegisterSpace != Layout->GetDesc().mRegisterSpace ||
				    M.mVisibility != Layout->GetDesc().mVisibility)
				{
					continue;
				}
				for (uint32_t E = 0; E < M.mArrayCount; ++E)
				{
					const auto* R = FindArgument(B, F.mPath, E);
					FArdaRHIBindingItem I;
					I.mSlot = M.mSlot;
					I.mArrayElement = E;
					I.mType = M.mBindingType;
					I.mView = R->mView;
					I.mResource = Physical(G, Frame, R->mResource, R->mSampler);
					Set.mItems.push_back(eastl::move(I));
				}
			}
			return Set;
		}

		FArdaRHIStatus PrepareRayTable(const FArdaDependencyGraph::FArdaImpl& G,
		    FArdaInductorFrame& Frame,
		    uint32_t NodeId,
		    const FArdaDependencyNode& Node,
		    const eastl::string& Slot,
		    const FArdaRHIRayTracingPipelineRef& Pipeline)
		{
			eastl::vector<FArdaDependencyShaderTableRecord> Records;
			const auto T = eastl::find_if(G.GetNodeDescription(Node).mShaderTables.begin(),
			    G.GetNodeDescription(Node).mShaderTables.end(),
			    [&](const auto& Table)
			    {
				    return Table.mPipelineSlot == Slot;
			    });
			const auto& PD = Pipeline->GetDesc();
			if (T != G.GetNodeDescription(Node).mShaderTables.end())
			{
				Records = T->mRecords;
			}
			else
			{
				uint32_t Counts[4]{};
				for (const auto& S : PD.mShaders)
				{
					EArdaRHIShaderTableRecordType Type;
					switch (S.mShader->GetStage())
					{
					case EArdaRHIShaderStage::RayGeneration:
						Type = EArdaRHIShaderTableRecordType::RayGeneration;
						break;
					case EArdaRHIShaderStage::Miss:
						Type = EArdaRHIShaderTableRecordType::Miss;
						break;
					case EArdaRHIShaderStage::Callable:
						Type = EArdaRHIShaderTableRecordType::Callable;
						break;
					default:
						continue;
					}
					Records.push_back({Type, Counts[static_cast<uint32_t>(Type)]++, S.mExportName});
				}
				for (const auto& H : PD.mHitGroups)
				{
					Records.push_back({EArdaRHIShaderTableRecordType::HitGroup, Counts[2]++, H.mExportName});
				}
			}
			uint32_t Counts[4]{};
			FArdaRHIShaderTableDesc Desc;
			Desc.mbPersistent = true;
			Desc.mDebugName = Node.mName + "/" + Slot;
			Desc.mMaxEntries = static_cast<uint32_t>(Records.size());
			for (const auto& R : Records)
			{
				const auto Type = static_cast<uint32_t>(R.mType);
				if (Type >= 4 || R.mExportName.empty() || R.mLocalArguments.size() > UINT32_MAX)
				{
					return BindingError("Invalid shader table record.");
				}
				++Counts[Type];
				Desc.mMaxLocalArgumentBytes =
				    eastl::max(Desc.mMaxLocalArgumentBytes, static_cast<uint32_t>(R.mLocalArguments.size()));
			}
			if (Counts[0] != 1)
			{
				return BindingError(
				    "A shader table requires exactly one ray-generation record; declare an explicit selection.");
			}
			for (size_t I = 0; I < Records.size(); ++I)
			{
				const auto& R = Records[I];
				if (R.mRecordIndex >= Counts[static_cast<uint32_t>(R.mType)])
				{
					return BindingError("Shader table indices must be dense within each record category.");
				}
				for (size_t J = 0; J < I; ++J)
				{
					if (R.mType == Records[J].mType && R.mRecordIndex == Records[J].mRecordIndex)
					{
						return BindingError("Duplicate shader table record index.");
					}
				}
			}
			auto Created = G.mCompile.mExecution->mDevice->CreateShaderTable(Pipeline, Desc);
			if (!Created)
			{
				return Created.mStatus;
			}
			for (const auto& R : Records)
			{
				FArdaRHIShaderTableRecordDesc Native;
				Native.mType = R.mType;
				Native.mRecordIndex = R.mRecordIndex;
				Native.mExportName = R.mExportName;
				for (uint32_t Type = 0; Type < static_cast<uint32_t>(R.mType); ++Type)
				{
					Native.mRecordIndex += Counts[Type];
				}
				Native.mLocalArguments = R.mLocalArguments;
				Native.mUserData = R.mUserData;
				Native.mGeometrySegment = R.mGeometrySegment;
				if (R.mGeometry)
				{
					Native.mGeometry = Frame.mMemory.mAccelerationStructures[R.mGeometry.mIndex];
				}
				FArdaRHIBindingLayoutRef Local;
				bool Found = false;
				if (R.mType == EArdaRHIShaderTableRecordType::HitGroup)
				{
					for (const auto& H : PD.mHitGroups)
					{
						if (H.mExportName == R.mExportName)
						{
							Found = true;
							Local = H.mLocalBindingLayout;
						}
					}
				}
				else
				{
					const auto Stage = R.mType == EArdaRHIShaderTableRecordType::RayGeneration
					    ? EArdaRHIShaderStage::RayGeneration
					    : R.mType == EArdaRHIShaderTableRecordType::Miss ? EArdaRHIShaderStage::Miss
					                                                     : EArdaRHIShaderStage::Callable;
					for (const auto& S : PD.mShaders)
					{
						if (S.mExportName == R.mExportName && S.mShader->GetStage() == Stage)
						{
							Found = true;
							Local = S.mLocalBindingLayout;
						}
					}
				}
				if (!Found)
				{
					return BindingError("Shader table record names a missing export or the wrong shader stage.");
				}
				if (R.mLocalBindings.mMetadata)
				{
					if (!MatchesSchema(R.mLocalBindings, Local))
					{
						return BindingError("Ray local shader schema does not match its export's layout.");
					}
					auto Set =
					    G.mCompile.mExecution->mDevice->CreateBindingSet(MakeSet(G, Frame, R.mLocalBindings, Local));
					if (!Set)
					{
						return Set.mStatus;
					}
					Native.mBindings = eastl::move(Set.mValue);
				}
				else if (Local && !Local->GetDesc().mItems.empty())
				{
					return BindingError("Shader table export needs declared local binding parameters.");
				}
				if (auto S = G.mCompile.mExecution->mDevice->SetShaderTableRecord(Created.mValue, Native); !S)
				{
					return S;
				}
			}
			if (auto S = G.mCompile.mExecution->mDevice->CommitShaderTable(Created.mValue); !S)
			{
				return S;
			}
			Frame.mNodeBindings[NodeId].mShaderTables[Slot] = eastl::move(Created.mValue);
			return {};
		}

		const eastl::vector<FArdaRHIBindingLayoutRef>& PipelineLayouts(const FArdaInductorResolvedPipeline& P)
		{
			if (P.mCompute)
			{
				return P.mCompute->GetDesc().mBindingLayouts;
			}
			if (P.mGraphics)
			{
				return P.mGraphics->GetDesc().mBindingLayouts;
			}
			if (P.mMeshlet)
			{
				return P.mMeshlet->GetDesc().mBindingLayouts;
			}
			if (P.mRayTracing)
			{
				return P.mRayTracing->GetDesc().mGlobalBindingLayouts;
			}
			if (P.mWorkGraph)
			{
				return P.mWorkGraph->GetDesc().mGlobalBindingLayouts;
			}
			static const eastl::vector<FArdaRHIBindingLayoutRef> Empty;
			return Empty;
		}

		bool SameItems(const FArdaRHIBindingSetDesc& A, const FArdaRHIBindingSetDesc& B)
		{
			if (A.mItems.size() != B.mItems.size())
			{
				return false;
			}
			for (const auto& I : A.mItems)
			{
				if (!eastl::any_of(B.mItems.begin(),
				        B.mItems.end(),
				        [&](const auto& J)
				        {
					        return I.mSlot == J.mSlot && I.mArrayElement == J.mArrayElement && I.mType == J.mType &&
					            I.mResource == J.mResource && I.mView == J.mView;
				        }))
				{
					return false;
				}
			}
			return true;
		}

	}

	FArdaRHIStatus PrepareArdaShaderBindings(const FArdaDependencyGraph::FArdaImpl& G, FArdaInductorFrame& Frame)
	{
		for (auto Handle : G.mCompile.mExecutionOrder)
		{
			const auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
			const auto Slots = Frame.mNodeBindings.find(Handle.GetIndex());
			if (Slots == Frame.mNodeBindings.end() || Slots->second.mPipelines.empty())
			{
				if (!G.GetNodeDescription(Node).mShaderBindings.empty() ||
				    !G.GetNodeDescription(Node).mBindlessTables.empty() ||
				    !G.GetNodeDescription(Node).mShaderTables.empty())
				{
					return BindingError("No compiled pipeline for declared shader arguments.");
				}
				continue;
			}

			// Prepare each resolved pipeline slot independently for this retained frame allocation.
			for (const auto& Slot : Slots->second.mPipelines)
			{
				const auto& Layouts = PipelineLayouts(Slot.second);
				const bool Automatic = eastl::any_of(G.GetNodeDescription(Node).mShaderBindings.begin(),
				                           G.GetNodeDescription(Node).mShaderBindings.end(),
				                           [&](const auto& B)
				                           {
					                           return B.mPipelineSlot == Slot.first;
				                           }) ||
				    eastl::any_of(G.GetNodeDescription(Node).mBindlessTables.begin(),
				        G.GetNodeDescription(Node).mBindlessTables.end(),
				        [&](const auto& B)
				        {
					        return B.mPipelineSlot == Slot.first;
				        });
				if (Automatic)
				{
					for (const auto& B : G.GetNodeDescription(Node).mShaderBindings)
					{
						if (B.mPipelineSlot != Slot.first)
						{
							continue;
						}
						eastl::vector<FArdaRHIBindingLayoutDesc> Generated;
						if (auto S = B.mMetadata->BuildBindingLayoutDescs(Generated); !S)
						{
							return BindingError(S.mMessage);
						}
						for (const auto& D : Generated)
						{
							if (!eastl::any_of(Layouts.begin(),
							        Layouts.end(),
							        [&](const auto& L)
							        {
								        return L && !L->GetBindlessDesc() && L->GetDesc() == D;
							        }))
							{
								return BindingError("Shader schema has a layout absent from the compiled pipeline.");
							}
						}
					}

					// Materialize fixed sets and bindless table entries from this frame's physical resources.
					auto& Sets = Slots->second.mBindings[Slot.first];
					for (const auto& Layout : Layouts)
					{
						if (!Layout)
						{
							return BindingError("Null compiled pipeline layout.");
						}
						if (Layout->GetBindlessDesc())
						{
							const auto B = eastl::find_if(G.GetNodeDescription(Node).mBindlessTables.begin(),
							    G.GetNodeDescription(Node).mBindlessTables.end(),
							    [&](const auto& T)
							    {
								    return T.mPipelineSlot == Slot.first &&
								        T.mLayout.mRegisterSpace == Layout->GetDesc().mRegisterSpace;
							    });
							if (B == G.GetNodeDescription(Node).mBindlessTables.end())
							{
								return BindingError("Pipeline bindless layout has no declared table.");
							}
							auto Table = G.mCompile.mExecution->mDevice->CreateDescriptorTable(Layout);
							if (!Table)
							{
								return Table.mStatus;
							}
							if (auto S =
							        G.mCompile.mExecution->mDevice->ResizeDescriptorTable(Table.mValue, B->mCapacity);
							    !S)
							{
								return S;
							}
							for (const auto& R : B->mEntries)
							{
								FArdaRHIBindingItem Item;
								Item.mSlot = R.mSlot;
								Item.mArrayElement = R.mArrayElement;
								Item.mType = R.mType;
								Item.mView = R.mView;
								Item.mResource = Physical(G, Frame, R.mResource, R.mSampler);
								if (auto S = G.mCompile.mExecution->mDevice->WriteDescriptorTable(Table.mValue, Item);
								    !S)
								{
									return S;
								}
							}
							Sets.push_back(FArdaRHIBindingSetRef(Table.mValue.Get()));
							Slots->second.mDescriptorTables[B->mName] = eastl::move(Table.mValue);
							continue;
						}
						FArdaRHIBindingSetDesc Set;
						bool Matched = false;
						for (const auto& B : G.GetNodeDescription(Node).mShaderBindings)
						{
							if (B.mPipelineSlot != Slot.first || !MatchesSchema(B, Layout))
							{
								continue;
							}
							auto Candidate = MakeSet(G, Frame, B, Layout);
							if (Matched && !SameItems(Set, Candidate))
							{
								return BindingError("Different shader arguments target the same pipeline layout.");
							}
							Set = eastl::move(Candidate);
							Matched = true;
						}
						if (!Matched)
						{
							return BindingError("Compiled pipeline layout has no matching shader parameter schema.");
						}
						Set.mDebugName = Node.mName;
						auto Created = G.mCompile.mExecution->mDevice->CreateBindingSet(Set);
						if (!Created)
						{
							return Created.mStatus;
						}
						Sets.push_back(eastl::move(Created.mValue));
					}
				}

				// Relocate logical descriptor references only after table storage and heap indices are known.
				bool HavePush = false;
				auto& Push = Slots->second.mShaderParameters[Slot.first];
				for (const auto& B : G.GetNodeDescription(Node).mShaderBindings)
				{
					if (B.mPipelineSlot != Slot.first)
					{
						continue;
					}
					for (const auto& V : B.mValues)
					{
						auto Bytes = V.mBytes;
						for (size_t I = 0; I < V.mDescriptorIndices.size(); ++I)
						{
							const auto& Index = V.mDescriptorIndices[I];
							if (Index.mByteOffset % 4 || Index.mByteOffset > Bytes.size() ||
							    Bytes.size() - Index.mByteOffset < 4)
							{
								return BindingError(
								    "Descriptor index parameter exceeds or misaligns its uint32 field.");
							}
							for (size_t J = 0; J < I; ++J)
							{
								if (V.mDescriptorIndices[J].mByteOffset == Index.mByteOffset)
								{
									return BindingError("Duplicate descriptor-index parameter field.");
								}
							}
							const auto Table = eastl::find_if(G.GetNodeDescription(Node).mBindlessTables.begin(),
							    G.GetNodeDescription(Node).mBindlessTables.end(),
							    [&](const auto& T)
							    {
								    return T.mName == Index.mTable && T.mPipelineSlot == Slot.first;
							    });
							if (Table == G.GetNodeDescription(Node).mBindlessTables.end() ||
							    !eastl::any_of(Table->mEntries.begin(),
							        Table->mEntries.end(),
							        [&](const auto& E)
							        {
								        return E.mSlot == Index.mSlot && E.mType == Index.mType &&
								            E.mArrayElement == Index.mArrayElement;
							        }))
							{
								return BindingError("Descriptor index parameter names an undeclared table entry.");
							}
							uint64_t Value = Index.mArrayElement;
							if (Index.mbAbsoluteHeapIndex)
							{
								if (!Table->mLayout.mbDirectHeapIndexing || Table->mLayout.mRegisterSpaces.size() != 1)
								{
									return BindingError(
									    "Absolute indices require a direct-heap table with exactly one descriptor bank.");
								}
								Value +=
								    Slots->second.mDescriptorTables.at(Table->mName)->GetFirstDescriptorIndexInHeap();
							}
							if (Value > UINT32_MAX)
							{
								return BindingError("Descriptor heap index overflows uint32.");
							}
							const uint32_t NativeIndex = static_cast<uint32_t>(Value);
							std::memcpy(Bytes.data() + Index.mByteOffset, &NativeIndex, sizeof(NativeIndex));
						}
						if (HavePush && Push != Bytes)
						{
							return BindingError(
							    "A pipeline slot must supply identical bytes for its shared push-constant block.");
						}
						Push = eastl::move(Bytes);
						HavePush = true;
					}
				}

				// Build shader records after their pipeline identifiers and local arguments are available.
				if (Slot.second.mRayTracing)
				{
					if (auto S =
					        PrepareRayTable(G, Frame, Handle.GetIndex(), Node, Slot.first, Slot.second.mRayTracing);
					    !S)
					{
						return S;
					}
				}
			}
		}
		return {};
	}
}

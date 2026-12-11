#include "Inductor/Compiler/ArdaInductorPch.h"
#include "Inductor/Rules/ArdaInductorGraphInternal.h"
#include "Inductor/Rules/ArdaInductorPipelineInternal.h"

#include <EASTL/algorithm.h>
#include <EASTL/sort.h>

namespace arda
{
	namespace
	{
		EArdaDependencyAccess ToDependencyAccess(EArdaShaderResourceAccess Access)
		{
			return Access == EArdaShaderResourceAccess::Read ? EArdaDependencyAccess::Read
			    : Access == EArdaShaderResourceAccess::Write ? EArdaDependencyAccess::Write
			                                                 : EArdaDependencyAccess::ReadWrite;
		}

		FArdaInductorPipelineRequest* FindRequest(FArdaDependencyNodeDesc& D, eastl::string& Slot)
		{
			if (Slot.empty())
			{
				Slot = "default";
			}
			for (auto& P : D.mPipelines)
			{
				if ((P.mSlot.empty() ? eastl::string("default") : P.mSlot) == Slot)
				{
					return &P;
				}
			}
			return nullptr;
		}

		TArdaRHIResult<FArdaRHIBindingLayoutRef> InternLayout(FArdaDependencyGraph::FArdaImpl& G,
		    const FArdaRHIBindingLayoutDesc& D)
		{
			for (const auto& L : G.mCompile.mExecution->mAutomaticLayouts)
			{
				if (!L->GetBindlessDesc() && L->GetDesc() == D)
				{
					return {L, {}};
				}
			}
			auto R = G.mCompile.mExecution->mDevice->CreateBindingLayout(D);
			if (R)
			{
				G.mCompile.mExecution->mAutomaticLayouts.push_back(R.mValue);
			}
			return R;
		}

		TArdaRHIResult<FArdaRHIBindingLayoutRef> InternLayout(FArdaDependencyGraph::FArdaImpl& G,
		    const FArdaRHIBindlessLayoutDesc& D)
		{
			for (const auto& L : G.mCompile.mExecution->mAutomaticLayouts)
			{
				if (L->GetBindlessDesc() && *L->GetBindlessDesc() == D)
				{
					return {L, {}};
				}
			}
			auto R = G.mCompile.mExecution->mDevice->CreateBindlessLayout(D);
			if (R)
			{
				G.mCompile.mExecution->mAutomaticLayouts.push_back(R.mValue);
			}
			return R;
		}

		FArdaRHIStatus DescribeResource(const FArdaDependencyGraph::FArdaImpl& G,
		    FArdaDependencyNodeDesc& D,
		    EArdaRHIBindingType Type,
		    FArdaDependencyResourceHandle Resource,
		    const FArdaRHIViewDesc& View,
		    EArdaDependencyAccess Access,
		    const FArdaRHISamplerRef& Sampler)
		{
			if (Type == EArdaRHIBindingType::Sampler)
			{
				return Sampler && !Resource ? FArdaRHIStatus{}
				                            : BindingError("A sampler argument requires only a retained sampler.");
			}
			if (Sampler || !G.HasResource(Resource))
			{
				return BindingError("Shader argument has a foreign, stale or missing resource.");
			}
			const auto& R = G.mResources[Resource.mIndex];
			bool Texture = false, Accel = false, UAV = false, Constant = false;
			switch (Type)
			{
			case EArdaRHIBindingType::TextureSRV:
				Texture = true;
				break;
			case EArdaRHIBindingType::TextureUAV:
				Texture = UAV = true;
				break;
			case EArdaRHIBindingType::TypedBufferSRV:
			case EArdaRHIBindingType::StructuredBufferSRV:
			case EArdaRHIBindingType::RawBufferSRV:
				break;
			case EArdaRHIBindingType::TypedBufferUAV:
			case EArdaRHIBindingType::StructuredBufferUAV:
			case EArdaRHIBindingType::RawBufferUAV:
				UAV = true;
				break;
			case EArdaRHIBindingType::ConstantBuffer:
			case EArdaRHIBindingType::VolatileConstantBuffer:
				Constant = true;
				break;
			case EArdaRHIBindingType::RayTracingAccelStruct:
				Accel = true;
				break;
			default:
				return BindingError("Unsupported automatic shader resource binding type.");
			}
			if (Texture != R.mbTexture || Accel != bool(R.mExternalAccelerationStructure))
			{
				return BindingError("Shader argument resource kind mismatch.");
			}
			if (Access > EArdaDependencyAccess::ReadWrite)
			{
				return BindingError("Invalid shader access direction.");
			}
			FArdaDependencyAccess A;
			A.mResource = Resource;
			A.mAccess = UAV ? Access : EArdaDependencyAccess::Read;
			A.mState = UAV ? EArdaRHIResourceState::UnorderedAccess
			    : Accel    ? EArdaRHIResourceState::AccelStructRead
			    : Constant ? EArdaRHIResourceState::ConstantBuffer
			               : EArdaRHIResourceState::ShaderResource;
			A.mBufferRange = View.mBufferRange;
			A.mTextureRange = View.mTextureRange;
			D.mAccesses.push_back(A);
			return {};
		}

		FArdaRHIStatus DescribeSchema(const FArdaDependencyGraph::FArdaImpl& G,
		    FArdaDependencyNodeDesc& D,
		    const FArdaDependencyShaderBindings& B,
		    bool Local = false)
		{
			if (!B.mMetadata || !B.mMetadata->GetStatus())
			{
				return BindingError("Invalid shader argument metadata.");
			}
			eastl::vector<FArdaFlattenedShaderParameterMember> Members;
			B.mMetadata->GetFlattenedMembers(Members);
			size_t Required = 0, Values = 0;
			for (const auto& F : Members)
			{
				const auto& M = *F.mMember;
				if (M.mKind == EArdaShaderParameterKind::Value)
				{
					continue;
				}
				if (M.mKind == EArdaShaderParameterKind::PushConstants)
				{
					if (Local)
					{
						return BindingError("Ray local argument bytes belong in mLocalArguments.");
					}
					++Values;
					const auto V = eastl::find_if(B.mValues.begin(),
					    B.mValues.end(),
					    [&](const auto& X)
					    {
						    return X.mMember == F.mPath;
					    });
					if (V == B.mValues.end() || V->mBytes.size() != M.mSize)
					{
						return BindingError("Missing or incorrectly sized push-constant argument: " + F.mPath);
					}
					continue;
				}
				for (uint32_t E = 0; E < M.mArrayCount; ++E)
				{
					++Required;
					const auto* R = FindArgument(B, F.mPath, E);
					if (!R)
					{
						return BindingError("Missing shader argument: " + F.mPath);
					}
					const auto DeclaredAccess = ToDependencyAccess(M.GetResourceAccess());
					const auto Access =
					    R->mAccess == EArdaDependencyAccess::AutoDeduction ? DeclaredAccess : R->mAccess;
					const bool UAV = M.mKind == EArdaShaderParameterKind::BufferUAV ||
					    M.mKind == EArdaShaderParameterKind::TextureUAV;
					if (Access > EArdaDependencyAccess::ReadWrite || (!UAV && Access != EArdaDependencyAccess::Read) ||
					    (Access != DeclaredAccess && Access != EArdaDependencyAccess::ReadWrite))
					{
						return BindingError("Node access does not cover its shader parameter requirement: " + F.mPath);
					}
					if (auto S = DescribeResource(G, D, M.mBindingType, R->mResource, R->mView, Access, R->mSampler);
					    !S)
					{
						return S;
					}
				}
			}
			if (Required != B.mResources.size() || Values != B.mValues.size())
			{
				return BindingError("Shader arguments contain duplicate or unknown members/elements.");
			}
			return {};
		}

		FArdaRHIStatus DescribeBindlessAccesses(const FArdaDependencyGraph::FArdaImpl& G,
		    FArdaDependencyNodeDesc& D,
		    bool bAllowDeferredPipeline = false)
		{
			// Validate table identities and indexed views before interning their native layout semantics.
			for (size_t I = 0; I < D.mBindlessTables.size(); ++I)
			{
				auto& B = D.mBindlessTables[I];
				auto* P = FindRequest(D, B.mPipelineSlot);
				const bool bDeferredPipeline = bAllowDeferredPipeline &&
				    (D.mGraphicsStage != EArdaGraphicsStage::None || D.mRayStage != EArdaRHIShaderStage::None);
				if ((!P && !bDeferredPipeline) || B.mName.empty() || B.mEntries.empty() || !B.mLayout.mMaxCapacity)
				{
					return BindingError(
					    "A bindless table needs a name, pipeline slot, entries and bounded maximum capacity.");
				}
				for (size_t J = 0; J < I; ++J)
				{
					if (D.mBindlessTables[J].mName == B.mName ||
					    (D.mBindlessTables[J].mPipelineSlot == B.mPipelineSlot &&
					        D.mBindlessTables[J].mLayout.mRegisterSpace == B.mLayout.mRegisterSpace))
					{
						return BindingError("Duplicate bindless table name or register space.");
					}
				}
				uint32_t Required = 0;
				for (size_t E = 0; E < B.mEntries.size(); ++E)
				{
					const auto& R = B.mEntries[E];
					if (R.mArrayElement >= B.mLayout.mMaxCapacity)
					{
						return BindingError("Bindless index exceeds maximum capacity.");
					}
					Required = eastl::max(Required, R.mArrayElement + 1);
					if (!eastl::any_of(B.mLayout.mRegisterSpaces.begin(),
					        B.mLayout.mRegisterSpaces.end(),
					        [&](const auto& L)
					        {
						        return uint64_t(L.mSlot) + B.mLayout.mFirstSlot == R.mSlot && L.mType == R.mType;
					        }))
					{
						return BindingError("Bindless entry does not match a declared register/type.");
					}
					for (size_t J = 0; J < E; ++J)
					{
						if (B.mEntries[J].mSlot == R.mSlot && B.mEntries[J].mType == R.mType &&
						    B.mEntries[J].mArrayElement == R.mArrayElement)
						{
							return BindingError("Duplicate bindless entry index.");
						}
					}
					const bool ReadOnly = R.mType == EArdaRHIBindingType::TextureSRV ||
					    R.mType == EArdaRHIBindingType::TypedBufferSRV ||
					    R.mType == EArdaRHIBindingType::StructuredBufferSRV ||
					    R.mType == EArdaRHIBindingType::RawBufferSRV ||
					    R.mType == EArdaRHIBindingType::ConstantBuffer ||
					    R.mType == EArdaRHIBindingType::VolatileConstantBuffer ||
					    R.mType == EArdaRHIBindingType::RayTracingAccelStruct ||
					    R.mType == EArdaRHIBindingType::Sampler;
					if (ReadOnly && R.mAccess != EArdaDependencyAccess::Read)
					{
						return BindingError("A read-only bindless descriptor cannot declare a write.");
					}
					if (D.mbArchivedShaderAccesses && R.mType == EArdaRHIBindingType::Sampler && !R.mSampler &&
					    !R.mResource)
					{
						continue;
					}
					if (auto S = DescribeResource(G, D, R.mType, R.mResource, R.mView, R.mAccess, R.mSampler); !S)
					{
						return S;
					}
				}
				if (!B.mCapacity)
				{
					B.mCapacity = Required;
				}
				if (B.mCapacity < Required || B.mCapacity > B.mLayout.mMaxCapacity)
				{
					return BindingError("Invalid bindless table capacity.");
				}
			}
			return {};
		}

		struct FArdaShaderContract
		{
			FArdaRHIShaderRef mShader;
			FArdaRHIBindingLayoutRef mLocalLayout;
			eastl::string mExportName;
		};

		eastl::vector<FArdaShaderContract> GetShaders(const FArdaInductorPipelineConfiguration& C)
		{
			eastl::vector<FArdaShaderContract> Result;
			const auto Add = [&](const FArdaRHIShaderRef& Shader,
			                     const FArdaRHIBindingLayoutRef& Local = {},
			                     const eastl::string& Export = {})
			{
				if (Shader)
				{
					Result.push_back({Shader, Local, Export});
				}
			};
			switch (C.mKind)
			{
			case EArdaPipelineStateKind::Compute:
				Add(C.mCompute.mDesc.mComputeShader);
				break;
			case EArdaPipelineStateKind::Graphics:
				Add(C.mGraphics.mDesc.mVertexShader);
				Add(C.mGraphics.mDesc.mHullShader);
				Add(C.mGraphics.mDesc.mDomainShader);
				Add(C.mGraphics.mDesc.mGeometryShader);
				Add(C.mGraphics.mDesc.mPixelShader);
				break;
			case EArdaPipelineStateKind::Meshlet:
				Add(C.mMeshlet.mDesc.mAmplificationShader);
				Add(C.mMeshlet.mDesc.mMeshShader);
				Add(C.mMeshlet.mDesc.mPixelShader);
				break;
			case EArdaPipelineStateKind::RayTracing:
				for (const auto& Shader : C.mRayTracing.mDesc.mShaders)
				{
					Add(Shader.mShader, Shader.mLocalBindingLayout, Shader.mExportName);
				}
				for (const auto& Hit : C.mRayTracing.mDesc.mHitGroups)
				{
					Add(Hit.mClosestHitShader, Hit.mLocalBindingLayout, Hit.mExportName);
					Add(Hit.mAnyHitShader, Hit.mLocalBindingLayout, Hit.mExportName);
					Add(Hit.mIntersectionShader, Hit.mLocalBindingLayout, Hit.mExportName);
				}
				break;
			default:
				for (const auto& Shader : C.mWorkGraph.mDesc.mShaders)
				{
					Add(Shader);
				}
				break;
			}
			return Result;
		}

		bool MatchesLayout(const FArdaRHIBindingLayoutRef& Layout, const FArdaRHIBindingLayoutDesc& Expected)
		{
			return Layout && !Layout->GetBindlessDesc() && Layout->GetDesc() == Expected;
		}

		bool SameBinding(const FArdaShaderParameterMember& A, const FArdaShaderParameterMember& B)
		{
			return A.mBindingType == B.mBindingType && A.mSlot == B.mSlot && A.mRegisterSpace == B.mRegisterSpace &&
			    A.mArrayCount == B.mArrayCount && A.mVisibility == B.mVisibility;
		}

		bool Covers(EArdaDependencyAccess Actual, EArdaShaderResourceAccess Required)
		{
			return Actual == EArdaDependencyAccess::ReadWrite ||
			    (Actual == EArdaDependencyAccess::Read && Required == EArdaShaderResourceAccess::Read) ||
			    (Actual == EArdaDependencyAccess::Write && Required == EArdaShaderResourceAccess::Write);
		}

		FArdaRHIStatus ValidateMember(const FArdaShaderParameterMember& Required,
		    const FArdaDependencyShaderBindings& Bindings,
		    bool& Found)
		{
			if (!Bindings.mMetadata)
			{
				return {};
			}
			eastl::vector<FArdaFlattenedShaderParameterMember> Members;
			Bindings.mMetadata->GetFlattenedMembers(Members);
			for (const auto& Member : Members)
			{
				if (!SameBinding(*Member.mMember, Required))
				{
					continue;
				}
				for (uint32_t E = 0; E < Required.mArrayCount; ++E)
				{
					const auto* Argument = FindArgument(Bindings, Member.mPath, E);
					if (!Argument)
					{
						return BindingError("Node shader contract is missing a required resource argument.");
					}
					const auto Access = Argument->mAccess == EArdaDependencyAccess::AutoDeduction
					    ? ToDependencyAccess(Member.mMember->GetResourceAccess())
					    : Argument->mAccess;
					if (!Covers(Access, Required.GetResourceAccess()))
					{
						return BindingError("Node resource access is narrower than the prepared shader requirement.");
					}
				}
				Found = true;
			}
			return {};
		}
	}

	FArdaRHIStatus DescribeArdaShaderAccesses(const FArdaDependencyGraph::FArdaImpl& G, FArdaDependencyNodeDesc& D)
	{
		for (const auto& B : D.mShaderBindings)
		{
			if (D.mbArchivedShaderAccesses && !B.mMetadata)
			{
				continue;
			}
			if (auto S = DescribeSchema(G, D, B); !S)
			{
				return S;
			}
		}
		if (auto Status = DescribeBindlessAccesses(G, D, true); !Status)
		{
			return Status;
		}
		for (const auto& Table : D.mShaderTables)
		{
			for (const auto& R : Table.mRecords)
			{
				if (R.mLocalBindings.mMetadata)
				{
					if (auto S = DescribeSchema(G, D, R.mLocalBindings, true); !S)
					{
						return S;
					}
				}
				if (R.mGeometry)
				{
					if (auto Status = DescribeResource(G,
					        D,
					        EArdaRHIBindingType::RayTracingAccelStruct,
					        R.mGeometry,
					        {},
					        EArdaDependencyAccess::Read,
					        {});
					    !Status)
					{
						return Status;
					}
				}
			}
		}
		return {};
	}

	FArdaRHIStatus DescribeArdaShaderBindings(FArdaDependencyGraph::FArdaImpl& G, FArdaDependencyNodeDesc& D)
	{
		if (D.mbPipelineStageOnly &&
		    (!D.mShaderBindings.empty() || !D.mBindlessTables.empty() || !D.mShaderTables.empty()))
		{
			return BindingError(
			    "Stage declarations cannot bind physical resources; bind them on the executable consumer.");
		}

		// Derive fixed layouts and resource effects from the shared shader-parameter metadata.
		for (auto& B : D.mShaderBindings)
		{
			auto* P = FindRequest(D, B.mPipelineSlot);
			if (!P)
			{
				return BindingError("Shader arguments name an undeclared pipeline slot.");
			}
			if (auto S = DescribeSchema(G, D, B); !S)
			{
				return S;
			}
			if (P->mKind == EArdaPipelineStateKind::WorkGraph && !B.mValues.empty())
			{
				return BindingError(
				    "Work-graph scalar parameters must use entry records or declared constant buffers.");
			}
			if (!G.mCompile.mExecution->mDevice)
			{
				return BindingError("Automatic shader layout preparation requires a device.");
			}
			eastl::vector<FArdaRHIBindingLayoutDesc> Generated;
			if (auto S = B.mMetadata->BuildBindingLayoutDescs(Generated); !S)
			{
				return BindingError(S.mMessage);
			}
			for (const auto& Layout : Generated)
			{
				auto Created = InternLayout(G, Layout);
				if (!Created)
				{
					return Created.mStatus;
				}
				P->mBindingLayouts.push_back(eastl::move(Created.mValue));
			}
		}

		if (auto Status = DescribeBindlessAccesses(G, D); !Status)
		{
			return Status;
		}
		for (auto& B : D.mBindlessTables)
		{
			if (!G.mCompile.mExecution->mDevice)
			{
				return BindingError("Bindless layout preparation requires a device.");
			}
			auto Created = InternLayout(G, B.mLayout);
			if (!Created)
			{
				return Created.mStatus;
			}
			FindRequest(D, B.mPipelineSlot)->mBindingLayouts.push_back(eastl::move(Created.mValue));
		}
		// Ray records add local layouts and geometry dependencies to the same node description.
		for (size_t I = 0; I < D.mShaderTables.size(); ++I)
		{
			auto& T = D.mShaderTables[I];
			auto* P = FindRequest(D, T.mPipelineSlot);
			if (!P || P->mKind != EArdaPipelineStateKind::RayTracing)
			{
				return BindingError("Shader table requires a ray-tracing pipeline slot.");
			}
			for (size_t J = 0; J < I; ++J)
			{
				if (D.mShaderTables[J].mPipelineSlot == T.mPipelineSlot)
				{
					return BindingError("Duplicate shader table slot.");
				}
			}
			for (auto& R : T.mRecords)
			{
				if (R.mLocalBindings.mMetadata)
				{
					if (auto S = DescribeSchema(G, D, R.mLocalBindings, true); !S)
					{
						return S;
					}
					if (!G.mCompile.mExecution->mDevice)
					{
						return BindingError("Ray local parameter preparation requires a device.");
					}
					eastl::vector<FArdaRHIBindingLayoutDesc> Layouts;
					if (auto S = R.mLocalBindings.mMetadata->BuildBindingLayoutDescs(Layouts); !S)
					{
						return BindingError(S.mMessage);
					}
					if (Layouts.size() != 1)
					{
						return BindingError("A ray record requires exactly one local parameter layout.");
					}
					auto Layout = InternLayout(G, Layouts.front());
					if (!Layout)
					{
						return Layout.mStatus;
					}
					P->mLocalBindingLayouts.push_back({R.mExportName, eastl::move(Layout.mValue)});
				}
				if (R.mGeometry)
				{
					if (auto S = DescribeResource(G,
					        D,
					        EArdaRHIBindingType::RayTracingAccelStruct,
					        R.mGeometry,
					        {},
					        EArdaDependencyAccess::Read,
					        {});
					    !S)
					{
						return S;
					}
				}
			}
		}
		return {};
	}

	FArdaRHIStatus ValidateArdaPipelineShaderContract(const FArdaInductorPipelineConfiguration& C)
	{
		const auto Shaders = GetShaders(C);
		const auto& Layouts = pipeline_detail::GlobalLayouts(C);
		eastl::vector<FArdaRHIBindingLayoutDesc> Required;
		for (const auto& Shader : Shaders)
		{
			const auto* Metadata = Shader.mShader->GetParameterMetadata();
			if (!Metadata)
			{
				return BindingError(
				    "Graph shaders require registered parameter metadata, including an explicit empty schema.");
			}
			eastl::vector<FArdaRHIBindingLayoutDesc> Expected;
			if (auto Status = Metadata->BuildBindingLayoutDescs(Expected); !Status)
			{
				return BindingError(Status.mMessage);
			}
			for (const auto& Layout : Expected)
			{
				if (!HasAnyFlags(Layout.mVisibility, Shader.mShader->GetStage()))
				{
					return BindingError("Shader parameter visibility does not include the prepared shader stage.");
				}
				if (!MatchesLayout(Shader.mLocalLayout, Layout))
				{
					if (!eastl::any_of(Layouts.begin(),
					        Layouts.end(),
					        [&](const auto& L)
					        {
						        return MatchesLayout(L, Layout);
					        }))
					{
						return BindingError(
						    "Prepared shader parameter contract is missing or mismatches a pipeline layout.");
					}
					Required.push_back(Layout);
				}
			}
			if (Shader.mLocalLayout && !Shader.mLocalLayout->GetBindlessDesc() &&
			    !eastl::any_of(Expected.begin(),
			        Expected.end(),
			        [&](const auto& L)
			        {
				        return MatchesLayout(Shader.mLocalLayout, L);
			        }))
			{
				return BindingError("Ray local layout is not declared by its prepared shader parameter contract.");
			}
		}
		for (const auto& Layout : Layouts)
		{
			if (!Layout)
			{
				return BindingError("Null pipeline layout in shader contract.");
			}
			// Bindless tables have their own explicit contract; fixed shader metadata does not describe them.
			if (Layout->GetBindlessDesc())
			{
				continue;
			}
			if (!eastl::any_of(Required.begin(),
			        Required.end(),
			        [&](const auto& L)
			        {
				        return MatchesLayout(Layout, L);
			        }))
			{
				return BindingError(
				    "Pipeline contains a fixed binding layout absent from its prepared shader contracts.");
			}
		}
		return {};
	}

	FArdaRHIStatus ValidateArdaNodeShaderContract(const FArdaDependencyNodeDesc& D,
	    const FArdaInductorPipelineConfiguration& C,
	    const eastl::string& Slot)
	{
		const auto InSlot = [&](const auto& B)
		{
			return (B.mPipelineSlot.empty() ? eastl::string("default") : B.mPipelineSlot) == Slot;
		};

		for (const auto& Layout : pipeline_detail::GlobalLayouts(C))
		{
			bool Found = false;
			if (Layout->GetBindlessDesc())
			{
				Found = eastl::any_of(D.mBindlessTables.begin(),
				    D.mBindlessTables.end(),
				    [&](const auto& B)
				    {
					    return InSlot(B) && B.mLayout == *Layout->GetBindlessDesc();
				    });
			}
			else
			{
				for (const auto& B : D.mShaderBindings)
				{
					if (!InSlot(B) || !B.mMetadata)
					{
						continue;
					}
					eastl::vector<FArdaRHIBindingLayoutDesc> Declared;
					if (auto Status = B.mMetadata->BuildBindingLayoutDescs(Declared); !Status)
					{
						return BindingError(Status.mMessage);
					}
					Found |= eastl::any_of(Declared.begin(),
					    Declared.end(),
					    [&](const auto& L)
					    {
						    return MatchesLayout(Layout, L);
					    });
				}
			}
			if (!Found)
			{
				return BindingError(
				    "Prepared pipeline requires a shader parameter layout with no node argument schema.");
			}
		}
		for (const auto& Shader : GetShaders(C))
		{
			const auto* Metadata = Shader.mShader->GetParameterMetadata();
			if (!Metadata)
			{
				continue;
			}
			eastl::vector<FArdaFlattenedShaderParameterMember> Required;
			Metadata->GetFlattenedMembers(Required);
			for (const auto& Requirement : Required)
			{
				const auto& M = *Requirement.mMember;
				if (M.mKind == EArdaShaderParameterKind::Value || M.mKind == EArdaShaderParameterKind::PushConstants)
				{
					continue;
				}
				bool Found = false;
				if (Shader.mLocalLayout && Shader.mLocalLayout->GetDesc().mRegisterSpace == M.mRegisterSpace &&
				    Shader.mLocalLayout->GetDesc().mVisibility == M.mVisibility)
				{
					for (const auto& Table : D.mShaderTables)
					{
						if (!InSlot(Table))
						{
							continue;
						}
						for (const auto& Record : Table.mRecords)
						{
							if (Record.mExportName != Shader.mExportName)
							{
								continue;
							}
							bool RecordFound = false;
							if (auto Status = ValidateMember(M, Record.mLocalBindings, RecordFound); !Status)
							{
								return Status;
							}
							if (!RecordFound)
							{
								return BindingError("Ray record omits a prepared shader resource parameter.");
							}
							Found = true;
						}
					}
				}
				else
				{
					for (const auto& B : D.mShaderBindings)
					{
						if (!InSlot(B))
						{
							continue;
						}
						if (auto Status = ValidateMember(M, B, Found); !Status)
						{
							return Status;
						}
					}
				}
				if (!Found)
				{
					return BindingError("Prepared shader resource has no matching node parameter declaration.");
				}
			}
		}
		return {};
	}
}

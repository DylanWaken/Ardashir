#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Graph/Node/ArdaDependencyNodeRegistry.h"
#include "Graph/Node/ArdaNodeParameters.h"
#include "Inductor/Rules/ArdaInductorGraphInternal.h"
#include "Inductor/Runtime/ArdaDependencyExecutionContext.h"
#include <EASTL/algorithm.h>
#include <EASTL/sort.h>
#include <EASTL/string.h>

namespace arda
{
	FArdaRHIStatus FArdaDependencyGraph::RevalidateCompilationParameters()
	{
		auto& G = *mImpl;
		if (!G.mbCompiling)
		{
			return GraphInvalid("Compilation parameter validation requires a private compiler snapshot.");
		}
		for (const auto Handle : G.mTopology.GetNodes())
		{
			auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
			if (!Node.mDesc.mbArchivedShaderAccesses &&
			    !(Node.mStageDeclaration && Node.mStageDeclaration->mbArchivedShaderAccesses))
			{
				continue;
			}
			if (!Node.mDefinition || !Node.mSourceParameters || !Node.mDefinition->mResolveResources)
			{
				return GraphInvalid("Compilation requires a registered node resource declaration.");
			}
			FArdaDependencyResourceContext Context(*this, Node.mName, Node.mOutputs);
			auto Resolved = Node.mDefinition->mResolveResources(Context, Node.mSourceParameters);
			if (!Resolved || !Resolved.mValue)
			{
				return Resolved ? GraphInvalid("Resource declaration returned no frozen public parameters.")
				                : Resolved.mStatus;
			}
			if (Context.mOutputs.size() != Node.mOutputs.size())
			{
				return GraphInvalid("Compiled node resource declarations differ from the preprocessed graph outputs.");
			}
			for (const auto& Output : Context.mOutputs)
			{
				const auto Found = eastl::find_if(Node.mOutputs.begin(),
				    Node.mOutputs.end(),
				    [&](const auto& Expected)
				    {
					    return Expected.mName == Output.mName &&
					        G.ResolveResource(Expected.mResource) == G.ResolveResource(Output.mResource);
				    });
				if (Found == Node.mOutputs.end())
				{
					return GraphInvalid("Compilation cannot change a node's declared output identity.");
				}
			}
			Node.mSourceParameters = eastl::move(Resolved.mValue);
		}
		return {};
	}

	TArdaRHIResult<FArdaGraphNodeHandle> FArdaDependencyGraph::AttachErased(eastl::string Name,
	    const eastl::string& Definition,
	    const void* Type,
	    eastl::shared_ptr<const void> Parameters,
	    eastl::shared_ptr<const FArdaDependencyNodeExecutable> RetainedDefinition)
	{
		auto& G = *mImpl;
		if (G.mbCompiling || (G.mbPreprocessing && !G.mbPreprocessEditing))
		{
			return {{}, GraphCompiling()};
		}
		if (!G.mbEditing)
		{
			return {{}, GraphNotEditing()};
		}
		auto D = RetainedDefinition ? eastl::move(RetainedDefinition) : FArdaNodeRegistry::Get().Find(Definition);
		if (Name.empty() || !D || D->mName != Definition || D->mParameterType != Type || !Parameters)
		{
			return {{}, GraphInvalid("Attach requires a known definition and matching typed parameters.")};
		}
		const auto AdmissionError = [&](FArdaRHIStatus Status)
		{
			Status.mMessage = "Node '" + Name + "' (" + Definition + "): " + Status.mMessage;
			return TArdaRHIResult<FArdaGraphNodeHandle>{{}, eastl::move(Status)};
		};
		// Admit explicit requirements before invoking any resource or device setup hook.
		auto Requirements = D->mGetRequirements(Parameters.get());
		// Offline authoring retains capability requirements for compilation against a destination device.
		if (G.mCompile.mExecution->mDevice)
		{
			D->mAddIntrinsicRequirements(Requirements);
		}
		if (auto S = G.mCompile.mExecution->mDevice ? Requirements.Check(G.mCompile.mExecution->mDevice.Get())
		                                            : Requirements.Validate();
		    !S)
		{
			return AdmissionError(eastl::move(S));
		}

		// Roll back only allocations made by this attachment; never reuse abandoned generations.
		struct FArdaResourceRollback
		{
			FArdaImpl& G;
			size_t Count;
			bool mbCommitted = false;

			~FArdaResourceRollback()
			{
				if (mbCommitted)
				{
					return;
				}
				while (G.mResources.size() > Count)
				{
					G.mResourceNames.erase(G.mResources.back().mName);
					G.mResources.pop_back();
					G.mResourceGenerations.pop_back();
				}
			}
		} Rollback{G, G.mResources.size()};

		// Normalize logical outputs before comparing the existing instance's canonical identity.
		const auto ExistingHandle = FindNode(Name);
		FArdaDependencyResourceContext Resources(*this,
		    Name,
		    ExistingHandle ? G.mTopology.TryGetNode(ExistingHandle)->mPayload.mOutputs
		                   : eastl::vector<FArdaDependencyNodeOutput>{});
		{
			auto Resolved = D->mResolveResources(Resources, Parameters);
			if (!Resolved)
			{
				return {{}, eastl::move(Resolved.mStatus)};
			}
			if (!Resolved.mValue)
			{
				return {{}, GraphInvalid("Resource declaration returned null parameters.")};
			}
			Parameters = eastl::move(Resolved.mValue);
		}
		auto Key = D->mCanonicalKey(Parameters.get());
		eastl::string ConstructionKey;
		{
			FArdaConstructionKeyScope Scope(G);
			ConstructionKey = D->mCanonicalKey(Parameters.get());
		}
		if (auto Existing = FindNode(Name))
		{
			const auto& N = G.mTopology.TryGetNode(Existing)->mPayload;
			if (N.mDefinition != D || (N.mCanonicalKey != Key && N.mConstructionKey != ConstructionKey))
			{
				return {{},
				    GraphInvalid(
				        "An operation name identifies different parameters; use a fresh operation name in this construction.")};
			}
			if (Resources.mOutputs.size() != N.mOutputs.size())
			{
				return {{}, GraphInvalid("Node output declaration changed under an existing name.")};
			}
			for (size_t I = 0; I < N.mOutputs.size(); ++I)
			{
				if (Resources.mOutputs[I].mName != N.mOutputs[I].mName ||
				    Resources.mOutputs[I].mResource.mIndex != N.mOutputs[I].mResource.mIndex ||
				    Resources.mOutputs[I].mRequiredBufferUsage != N.mOutputs[I].mRequiredBufferUsage ||
				    Resources.mOutputs[I].mRequiredTextureUsage != N.mOutputs[I].mRequiredTextureUsage ||
				    !G.HasResource(Resources.mOutputs[I].mResource))
				{
					return {{}, GraphInvalid("Node output declaration changed under an existing name.")};
				}
			}
			if (G.mCompile.mExecution->mDevice)
			{
				if (auto S = G.GetNodeDescription(N).mRequirements.Check(G.mCompile.mExecution->mDevice.Get()); !S)
				{
					return AdmissionError(eastl::move(S));
				}
			}
			return {Existing, {}};
		}

		const auto SourceParameters = Parameters;

		// Describe with immutable declaration state; mutable instances belong to compiled results.
		{
			auto Prepared = D->mPrepareDeclaration(G.mCompile.mExecution->mDevice, Parameters);
			if (!Prepared)
			{
				return {{}, eastl::move(Prepared.mStatus)};
			}
			if (!Prepared.mValue)
			{
				return {{}, GraphInvalid("Node preparation returned no retained execution parameters.")};
			}
			Parameters = eastl::move(Prepared.mValue);
		}

		// Infer descriptor requirements before automatic binding setup can create native objects.
		auto Description = D->mDescribe(Parameters.get());
		if (!Description)
		{
			return AdmissionError(eastl::move(Description.mStatus));
		}
		auto Desc = eastl::move(Description.mValue);
		G.NormalizeDescription(Desc);
		Desc.mRequirements = eastl::move(Requirements);
		InferArdaNodeRequirements(G, D->mKind, Desc);
		if (G.mCompile.mExecution->mDevice)
		{
			if (auto S = Desc.mRequirements.Check(G.mCompile.mExecution->mDevice.Get()); !S)
			{
				return AdmissionError(eastl::move(S));
			}
		}
		// Stage schemas are composed onto a draw by the preprocess assembler before native layouts are made.
		if (auto S = Desc.mGraphicsStage == EArdaGraphicsStage::None && Desc.mRayStage == EArdaRHIShaderStage::None
		        ? DescribeArdaShaderAccesses(G, Desc)
		        : FArdaRHIStatus{};
		    !S)
		{
			return {{}, eastl::move(S)};
		}

		// Freeze pipeline values even when the author retains a mutable shared pointer.
		for (auto& Stage : Desc.mPipelineStages)
		{
			if (Stage.mConfiguration)
			{
				Stage.mConfiguration =
				    eastl::make_shared<const FArdaInductorPipelineConfiguration>(*Stage.mConfiguration);
			}
		}
		for (auto& Pipeline : Desc.mPipelines)
		{
			if (Pipeline.mConfiguration)
			{
				Pipeline.mConfiguration =
				    eastl::make_shared<const FArdaInductorPipelineConfiguration>(*Pipeline.mConfiguration);
			}
		}

		// Validate graph-visible effects before committing the node and its provisional outputs.
		if (!Desc.mEstimatedCost)
		{
			return {{}, GraphInvalid("Node estimated cost must be positive.")};
		}
		for (const auto& A : Desc.mAccesses)
		{
			if (!G.HasResource(A.mResource))
			{
				return {{}, GraphInvalid("Node parameters contain a foreign or stale resource version.")};
			}
		}
		// Deferred stage layouts still need to prove that a node-owned physical output is written.
		// Keep the authored description unexpanded: preprocessing derives its complete draw accesses.
		auto OutputDesc = Desc;
		if (!Resources.mOutputs.empty() &&
		    (Desc.mGraphicsStage != EArdaGraphicsStage::None || Desc.mRayStage != EArdaRHIShaderStage::None))
		{
			if (auto S = DescribeArdaShaderAccesses(G, OutputDesc); !S)
			{
				return {{}, eastl::move(S)};
			}
		}
		for (const auto& Output : Resources.mOutputs)
		{
			if (!eastl::any_of(OutputDesc.mAccesses.begin(),
			        OutputDesc.mAccesses.end(),
			        [&](const auto& A)
			        {
				        return A.mResource == Output.mResource && A.mAccess != EArdaDependencyAccess::Read;
			        }))
			{
				return {{}, GraphInvalid("A declared node output must have a write access.")};
			}
		}
		if (G.mNextAttachmentOrder == UINT64_MAX)
		{
			return {{}, GraphInvalid("Node attachment order exhausted.")};
		}
		auto H = G.mTopology.AddNode({Name,
		    eastl::move(Key),
		    eastl::move(D),
		    eastl::move(Resources.mOutputs),
		    SourceParameters,
		    G.mNextAttachmentOrder,
		    eastl::move(ConstructionKey)});
		if (!H)
		{
			return {{}, GraphInvalid("Cannot allocate another graph node.")};
		}
		G.mTopology.TryGetNode(H)->mPayload.mHandle = H;
		StampArdaNodeDeclarationOrigins(Desc, H);
		G.mTopology.TryGetNode(H)->mPayload.mDesc = eastl::move(Desc);
		G.mNodePreparations[H] = eastl::move(Parameters);
		++G.mNextAttachmentOrder;
		G.mNames.emplace(eastl::move(Name), H);
		Rollback.mbCommitted = true;
		return {H, {}};
	}

	FArdaRHIStatus InitializeArdaBuiltinNodes(FArdaNodeRegistry& Registry);

	FArdaNodeRegistry& FArdaNodeRegistry::Get()
	{
		static FArdaNodeRegistry Registry;
		(void)InitializeArdaBuiltinNodes(Registry);
		return Registry;
	}

	FArdaRHIStatus FArdaNodeRegistry::RegisterExecutable(FArdaDependencyNodeExecutable D)
	{
		if (D.mName.empty() || !D.mVersion)
		{
			return GraphInvalid("Node metadata requires a nonempty name and a positive implementation revision.");
		}
		std::lock_guard<std::mutex> Lock(mMutex);
		if (mDefinitions.find(D.mName) != mDefinitions.end())
		{
			return GraphInvalid("A node definition with that name is already registered.");
		}
		const auto Name = D.mName;
		mDefinitions.emplace(Name,
		    eastl::shared_ptr<const FArdaDependencyNodeExecutable>(new FArdaDependencyNodeExecutable(eastl::move(D))));
		return {};
	}

	FArdaRHIStatus FArdaNodeRegistry::RegisterPortableDefinitions(
	    const eastl::vector<eastl::shared_ptr<const FArdaDependencyNodeExecutable>>& Definitions)
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		eastl::unordered_map<eastl::string, eastl::shared_ptr<const FArdaDependencyNodeExecutable>> Pending;
		for (const auto& Definition : Definitions)
		{
			if (!Definition || Definition->mName.empty() || Definition->mPortableDefinition.empty())
			{
				return GraphInvalid("Portable registration requires complete immutable definitions.");
			}
			const auto Existing = mDefinitions.find(Definition->mName);
			const auto Earlier = Pending.find(Definition->mName);
			const auto Match = Existing != mDefinitions.end() ? Existing->second
			    : Earlier != Pending.end()                    ? Earlier->second
			                                                  : nullptr;
			if (Match && Match->mPortableDefinition != Definition->mPortableDefinition)
			{
				return GraphInvalid("Another implementation owns the portable node registry name.");
			}
			Pending.emplace(Definition->mName, Definition);
		}
		for (const auto& Definition : Pending)
		{
			mDefinitions.emplace(Definition.first, Definition.second);
		}
		return {};
	}

	FArdaRHIStatus FArdaNodeRegistry::Unregister(const eastl::string& Name)
	{
		eastl::shared_ptr<const FArdaDependencyNodeExecutable> Retired;
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			const auto Found = mDefinitions.find(Name);
			if (Found == mDefinitions.end())
			{
				return GraphInvalid("No registered node definition has that name.");
			}
			Retired = eastl::move(Found->second);
			mDefinitions.erase(Found);
		}
		return {};
	}

	eastl::shared_ptr<const FArdaDependencyNodeExecutable> FArdaNodeRegistry::Find(const eastl::string& Name) const
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		auto I = mDefinitions.find(Name);
		return I == mDefinitions.end() ? nullptr : I->second;
	}

	eastl::vector<eastl::string> FArdaNodeRegistry::GetNames() const
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		eastl::vector<eastl::string> Names;
		for (const auto& D : mDefinitions)
		{
			Names.push_back(D.first);
		}
		eastl::sort(Names.begin(), Names.end());
		return Names;
	}

	namespace
	{
		FArdaRHIStatus MappingError(const FArdaNodeParameterMember& Member, const char* Reason)
		{
			const eastl::string Message =
			    eastl::string("Node parameter '") + (Member.mName ? Member.mName : "?") + "': " + Reason;
			return GraphInvalid(Message.c_str());
		}
	}

	FArdaRHIStatus ValidateArdaNodeShaderParameter(const FArdaNodeParameterMember& Member)
	{
		if (!Member.mShaderMetadata || !Member.mShaderMetadata->GetStatus() || !Member.mShaderMember ||
		    !Member.mPipelineSlot || !*Member.mPipelineSlot)
		{
			return MappingError(Member, "shader mapping requires valid metadata, a member and a pipeline slot.");
		}
		const auto* Shader = Member.mShaderMetadata->FindFlattenedMember(Member.mShaderMember);
		if (!Shader)
		{
			return MappingError(Member, "shader member does not exist in the referenced parameter schema.");
		}
		EArdaGraphResourceKind Expected;
		bool UAV = false;
		switch (Shader->mBindingType)
		{
		case EArdaRHIBindingType::TextureUAV:
			UAV = true;
			[[fallthrough]];
		case EArdaRHIBindingType::TextureSRV:
			Expected = EArdaGraphResourceKind::Texture;
			break;
		case EArdaRHIBindingType::StructuredBufferUAV:
		case EArdaRHIBindingType::RawBufferUAV:
		case EArdaRHIBindingType::TypedBufferUAV:
			UAV = true;
			[[fallthrough]];
		case EArdaRHIBindingType::StructuredBufferSRV:
		case EArdaRHIBindingType::RawBufferSRV:
		case EArdaRHIBindingType::TypedBufferSRV:
		case EArdaRHIBindingType::ConstantBuffer:
		case EArdaRHIBindingType::VolatileConstantBuffer:
			Expected = EArdaGraphResourceKind::Buffer;
			break;
		case EArdaRHIBindingType::RayTracingAccelStruct:
			Expected = EArdaGraphResourceKind::AccelerationStructure;
			break;
		default:
			return MappingError(Member, "shader member is not a GPU resource binding.");
		}
		if (Shader->mKind == EArdaShaderParameterKind::Value ||
		    Shader->mKind == EArdaShaderParameterKind::NestedStruct ||
		    Shader->mKind == EArdaShaderParameterKind::Sampler ||
		    Shader->mKind == EArdaShaderParameterKind::PushConstants || Expected != Member.mResourceKind)
		{
			return MappingError(Member, "graph resource category does not match the shader member.");
		}
		if (!Member.mElementCount || Member.mArrayElement >= Shader->mArrayCount ||
		    Member.mElementCount > Shader->mArrayCount - Member.mArrayElement)
		{
			return MappingError(Member, "graph resource mapping exceeds the shader member's array bounds.");
		}
		if (Member.mAccess != EArdaDependencyAccess::AutoDeduction)
		{
			if (Member.mAccess > EArdaDependencyAccess::ReadWrite ||
			    (!UAV && Member.mAccess != EArdaDependencyAccess::Read))
			{
				return MappingError(Member, "shader access override is incompatible with its binding type.");
			}
			const auto Required = Shader->GetResourceAccess();
			const auto Access = Member.mAccess == EArdaDependencyAccess::Read ? EArdaShaderResourceAccess::Read
			    : Member.mAccess == EArdaDependencyAccess::Write              ? EArdaShaderResourceAccess::Write
			                                                                  : EArdaShaderResourceAccess::ReadWrite;
			if (Access != EArdaShaderResourceAccess::ReadWrite && Access != Required)
			{
				return MappingError(Member, "node access omits a read or write required by the shader schema.");
			}
		}
		return {};
	}

	FArdaRHIStatus ValidateArdaNodeTensorParameter(const FArdaGraphTensor& Tensor,
	    const FArdaNodeParameterMember& Member)
	{
		if (!Tensor.mBuffer || Member.mAccess > EArdaDependencyAccess::ReadWrite)
		{
			return MappingError(Member, "tensor fields require a buffer and an explicit read/write access.");
		}
		return ValidateArdaRHITensorDesc(Tensor.mDesc, UINT64_MAX, Member.mAccess != EArdaDependencyAccess::Read);
	}

	EArdaDependencyAccess GetArdaNodeShaderParameterAccess(const FArdaNodeParameterMember& Member)
	{
		if (Member.mAccess != EArdaDependencyAccess::AutoDeduction)
		{
			return Member.mAccess;
		}
		const auto Access = Member.mShaderMetadata->FindFlattenedMember(Member.mShaderMember)->GetResourceAccess();
		return Access == EArdaShaderResourceAccess::Read ? EArdaDependencyAccess::Read
		    : Access == EArdaShaderResourceAccess::Write ? EArdaDependencyAccess::Write
		                                                 : EArdaDependencyAccess::ReadWrite;
	}
}

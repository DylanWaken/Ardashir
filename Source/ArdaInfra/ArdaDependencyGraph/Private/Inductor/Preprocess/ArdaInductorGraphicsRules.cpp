#include "Inductor/Preprocess/ArdaInductorGraphicsRules.h"
#include "Inductor/Preprocess/ArdaInductorRayTracingRules.h"
#include "Inductor/Rules/ArdaInductorGraphInternal.h"
#include "Inductor/Rules/ArdaInductorPipeline.h"
#include <EASTL/algorithm.h>

namespace arda
{
	namespace
	{
		/** Reopen prior stage declarations only when new stages require another assembly pass. */
		class FArdaStageDeclarationRestore
		{
		public:
			FArdaStageDeclarationRestore(FArdaDependencyGraph::FArdaImpl& Graph, bool bGraphics)
			    : mGraph(Graph)
			{
				const auto IsStage = [bGraphics](const FArdaDependencyNode& Node)
				{
					return bGraphics ? Node.mDesc.mGraphicsStage != EArdaGraphicsStage::None
					                 : Node.mDesc.mRayStage != EArdaRHIShaderStage::None;
				};
				const auto IsLowered = [bGraphics](const FArdaDependencyNode& Node)
				{
					return bGraphics ? Node.mbGraphicsLowered : Node.mbRayTracingLowered;
				};
				const auto Handles = Graph.mTopology.GetNodes();
				if (eastl::none_of(Handles.begin(),
				        Handles.end(),
				        [&](FArdaGraphNodeHandle Handle)
				        {
					        const auto& Node = Graph.mTopology.TryGetNode(Handle)->mPayload;
					        return IsStage(Node) && !IsLowered(Node);
				        }))
				{
					return;
				}
				for (auto Handle : Handles)
				{
					auto& Node = Graph.mTopology.TryGetNode(Handle)->mPayload;
					if (!IsStage(Node) || !IsLowered(Node) || !Node.mStageDeclaration)
					{
						continue;
					}
					mOptimizations.emplace(Handle,
					    FArdaStageOptimizations{Node.mDesc.mEstimatedCost,
					        Node.mDesc.mWorkspaceBytes,
					        Node.mDesc.mTransientWorkspaceBytes,
					        Node.mDesc.mbSideEffect,
					        Node.mDesc.mRequirements});
					Node.mDesc = *Node.mStageDeclaration;
					Graph.NormalizeDescription(Node.mDesc);
					if (bGraphics)
					{
						Node.mbGraphicsLowered = false;
						Node.mGraphicsStages.clear();
					}
					else
					{
						Node.mbRayTracingLowered = false;
					}
				}
			}

			/** Preserve previous graph optimizations without counting aggregated stage costs twice. */
			void PreserveOptimizations()
			{
				for (const auto& Entry : mOptimizations)
				{
					auto& Desc = mGraph.mTopology.TryGetNode(Entry.first)->mPayload.mDesc;
					Desc.mEstimatedCost = Entry.second.mEstimatedCost;
					Desc.mWorkspaceBytes = Entry.second.mWorkspaceBytes;
					Desc.mTransientWorkspaceBytes = Entry.second.mTransientWorkspaceBytes;
					Desc.mbSideEffect = Entry.second.mbSideEffect;
					Desc.mRequirements = Entry.second.mRequirements;
				}
			}

		private:
			struct FArdaStageOptimizations
			{
				uint32_t mEstimatedCost;
				uint64_t mWorkspaceBytes;
				uint64_t mTransientWorkspaceBytes;
				bool mbSideEffect;
				FArdaDependencyNodeRequirements mRequirements;
			};

			FArdaDependencyGraph::FArdaImpl& mGraph;
			eastl::unordered_map<FArdaGraphNodeHandle, FArdaStageOptimizations, FArdaGraphNodeHandleHash>
			    mOptimizations;
		};

		FArdaRHIStatus ValidateStageBindingsVisibility(const FArdaDependencyNodeDesc& D,
		    EArdaRHIShaderStage ExpectedStage,
		    bool bRequireDefaultSlot)
		{
			using namespace inductor_detail;
			for (const auto& B : D.mShaderBindings)
			{
				const bool bDefaultSlot = B.mPipelineSlot.empty() || B.mPipelineSlot == "default";
				if (!B.mMetadata && D.mbArchivedShaderAccesses && B.mDeclaration.mNode &&
				    (!bRequireDefaultSlot || bDefaultSlot))
				{
					continue;
				}
				if ((bRequireDefaultSlot && !bDefaultSlot) || !B.mMetadata || !B.mMetadata->GetStatus())
				{
					return Error("Stage shader bindings require valid metadata and the default pipeline slot.");
				}
				eastl::vector<FArdaFlattenedShaderParameterMember> Members;
				B.mMetadata->GetFlattenedMembers(Members);
				for (const auto& M : Members)
				{
					if (M.mMember->mKind != EArdaShaderParameterKind::Value && M.mMember->mVisibility != ExpectedStage)
					{
						return Error("Stage shader parameters must use the visibility of their owning stage.");
					}
				}
			}
			for (const auto& B : D.mBindlessTables)
			{
				if (B.mLayout.mVisibility != ExpectedStage)
				{
					return Error("Stage bindless tables must use the visibility of their owning stage.");
				}
			}
			return {};
		}

		template <class T>
		void Append(eastl::vector<T>& Destination, const eastl::vector<T>& Source)
		{
			Destination.insert(Destination.end(), Source.begin(), Source.end());
		}

		FArdaRHIStatus AppendStageDesc(FArdaDependencyNodeDesc& Target, const FArdaDependencyNodeDesc& Source)
		{
			Target.mbArchivedShaderAccesses |= Source.mbArchivedShaderAccesses;
			Append(Target.mPipelineStages, Source.mPipelineStages);
			Append(Target.mAccesses, Source.mAccesses);
			Append(Target.mShaderBindings, Source.mShaderBindings);
			Append(Target.mBindlessTables, Source.mBindlessTables);
			if (UINT32_MAX - Target.mEstimatedCost < Source.mEstimatedCost)
			{
				return inductor_detail::Error("Assembled stage cost overflows its scheduling hint.");
			}
			Target.mEstimatedCost += Source.mEstimatedCost;
			return {};
		}

		EArdaRHIShaderStage ShaderStage(EArdaGraphicsStage Stage)
		{
			switch (Stage)
			{
			case EArdaGraphicsStage::Vertex:
				return EArdaRHIShaderStage::Vertex;
			case EArdaGraphicsStage::Hull:
				return EArdaRHIShaderStage::Hull;
			case EArdaGraphicsStage::Domain:
				return EArdaRHIShaderStage::Domain;
			case EArdaGraphicsStage::Geometry:
				return EArdaRHIShaderStage::Geometry;
			case EArdaGraphicsStage::Amplification:
				return EArdaRHIShaderStage::Amplification;
			case EArdaGraphicsStage::Mesh:
				return EArdaRHIShaderStage::Mesh;
			case EArdaGraphicsStage::Pixel:
				return EArdaRHIShaderStage::Pixel;
			default:
				return EArdaRHIShaderStage::None;
			}
		}

		bool AcceptsProducer(EArdaGraphicsStage Stage, EArdaGraphicsStage Producer)
		{
			switch (Stage)
			{
			case EArdaGraphicsStage::Hull:
				return Producer == EArdaGraphicsStage::Vertex;
			case EArdaGraphicsStage::Domain:
				return Producer == EArdaGraphicsStage::Hull;
			case EArdaGraphicsStage::Geometry:
				return Producer == EArdaGraphicsStage::Vertex || Producer == EArdaGraphicsStage::Domain;
			case EArdaGraphicsStage::Mesh:
				return Producer == EArdaGraphicsStage::Amplification;
			case EArdaGraphicsStage::Raster:
				return Producer == EArdaGraphicsStage::Vertex || Producer == EArdaGraphicsStage::Domain ||
				    Producer == EArdaGraphicsStage::Geometry || Producer == EArdaGraphicsStage::Mesh;
			case EArdaGraphicsStage::Pixel:
				return Producer == EArdaGraphicsStage::Raster;
			default:
				return false;
			}
		}

		FArdaRHIStatus ValidateStage(const FArdaDependencyGraph::FArdaImpl& Graph, const FArdaDependencyNode& Node)
		{
			using namespace inductor_detail;
			const auto& D = Graph.GetNodeDescription(Node);
			const auto Stage = D.mGraphicsStage;
			if (D.mRayStage != EArdaRHIShaderStage::None || !D.mRayInputs.empty())
			{
				return Error("A graphics stage cannot also declare ray-tracing stage state.");
			}
			const auto ExpectedShader = ShaderStage(Stage);
			if (ExpectedShader == EArdaRHIShaderStage::None && Stage != EArdaGraphicsStage::Raster)
			{
				return Error("Unknown graphics stage.");
			}
			if (!Node.mDefinition || Node.mDefinition->mKind != EArdaDependencyNodeKind::Graphics ||
			    !Node.mDefinition->mConfigureGraphics || !Node.mDefinition->mCloneGraphicsParameters)
			{
				return Error("Graphics stages require a graphics definition and a ConfigureGraphics callback.");
			}
			if (!D.mPipelines.empty() || !D.mShaderTables.empty() || D.mWorkspaceBytes || D.mTransientWorkspaceBytes)
			{
				return Error("Graphics stages cannot request independent pipelines, ray tables or private workspaces.");
			}
			if (Stage != EArdaGraphicsStage::Pixel && (D.mbSideEffect || !D.mColorTargets.empty() || D.mDepthTarget))
			{
				return Error("Only a pixel terminal may declare draw side effects and framebuffer attachments.");
			}
			if (Stage != EArdaGraphicsStage::Vertex && D.mGraphicsInputLayout)
			{
				return Error("Only a vertex stage may declare the vertex input layout.");
			}
			const bool EmptyInput =
			    !D.mGraphicsInput.GetProducer() && D.mGraphicsInput.GetKind() == EArdaGraphStageValueKind::None;
			if (Stage == EArdaGraphicsStage::Vertex || Stage == EArdaGraphicsStage::Amplification)
			{
				if (!EmptyInput)
				{
					return Error("Vertex and amplification entry stages cannot consume another graphics stage.");
				}
			}
			else if (Stage != EArdaGraphicsStage::Mesh || !EmptyInput)
			{
				const auto* Producer = Graph.mTopology.TryGetNode(D.mGraphicsInput.GetProducer());
				if (!Producer || !AcceptsProducer(Stage, Graph.GetNodeDescription(Producer->mPayload).mGraphicsStage) ||
				    D.mGraphicsInput.GetKind() !=
				        GetArdaGraphicsStageOutput(Graph.GetNodeDescription(Producer->mPayload).mGraphicsStage))
				{
					return Error(
					    "Graphics state has a missing, foreign or incompatible producer for its pipeline stage.");
				}
			}
			uint32_t ShaderCount = 0, ConfigurationCount = 0;
			for (const auto& Contribution : D.mPipelineStages)
			{
				if (!Contribution.mGroup.empty() || !Contribution.mExportName.empty() ||
				    !Contribution.mHitGroupName.empty() || Contribution.mLocalBindingLayout)
				{
					return Error("Typed graphics stages cannot declare named pipeline branches or ray exports.");
				}
				if (Contribution.mShader)
				{
					if (Stage == EArdaGraphicsStage::Raster || Contribution.mShader->GetStage() != ExpectedShader)
					{
						return Error("A graphics stage contributes a shader for a different stage.");
					}
					++ShaderCount;
				}
				if (Contribution.mConfiguration)
				{
					const auto& C = *Contribution.mConfiguration;
					const auto& G = C.mGraphics.mDesc;
					const auto& M = C.mMeshlet.mDesc;
					if (Stage != EArdaGraphicsStage::Raster ||
					    (C.mKind != EArdaPipelineStateKind::Graphics && C.mKind != EArdaPipelineStateKind::Meshlet) ||
					    G.mVertexShader || G.mPixelShader || G.mGeometryShader || G.mHullShader || G.mDomainShader ||
					    G.mInputLayout || M.mAmplificationShader || M.mMeshShader || M.mPixelShader ||
					    ++ConfigurationCount > 1)
					{
						return Error(
						    "Raster state accepts one graphics configuration without shaders or a vertex input layout.");
					}
					if (C.mKind == EArdaPipelineStateKind::Meshlet
					        ? M.mTopology >= EArdaRHIPrimitiveTopology::PatchList
					        : G.mTopology > EArdaRHIPrimitiveTopology::PatchList ||
					            (G.mTopology == EArdaRHIPrimitiveTopology::PatchList
					                    ? G.mPatchControlPoints == 0 || G.mPatchControlPoints > 32
					                    : G.mPatchControlPoints != 0))
					{
						return Error(
						    "Raster topology or tessellation control-point count is invalid for its pipeline family.");
					}
				}
			}
			if (!D.mbArchivedShaderAccesses && ShaderCount != (Stage == EArdaGraphicsStage::Raster ? 0u : 1u))
			{
				return Error("A programmable graphics node must contribute exactly one shader of its declared stage.");
			}
			if (Stage == EArdaGraphicsStage::Raster && (!D.mShaderBindings.empty() || !D.mBindlessTables.empty()))
			{
				return Error("Rasterization has no programmable shader bindings.");
			}
			return ValidateStageBindingsVisibility(D, ExpectedShader, false);
		}

		bool Overlaps(const FArdaDependencyAccess& A,
		    const FArdaDependencyAccess& B,
		    const FArdaDependencyResourceDesc& Resource)
		{
			if (Resource.mExternalKind == EArdaGraphExternalResourceKind::AccelerationStructure)
			{
				return true;
			}
			const auto Intersects = [](uint64_t StartA, uint64_t CountA, uint64_t StartB, uint64_t CountB)
			{
				return StartA < StartB + CountB && StartB < StartA + CountA;
			};
			if (!Resource.mbTexture)
			{
				const auto RA = A.mBufferRange.Resolve(Resource.mBuffer), RB = B.mBufferRange.Resolve(Resource.mBuffer);
				return Intersects(RA.mByteOffset, RA.mByteSize, RB.mByteOffset, RB.mByteSize);
			}
			const auto RA = A.mTextureRange.Resolve(Resource.mTexture), RB = B.mTextureRange.Resolve(Resource.mTexture);
			return Intersects(RA.mBaseMipLevel, RA.mMipLevelCount, RB.mBaseMipLevel, RB.mMipLevelCount) &&
			    Intersects(RA.mBaseArraySlice, RA.mArraySliceCount, RB.mBaseArraySlice, RB.mArraySliceCount) &&
			    Intersects(RA.mBasePlane, RA.mPlaneCount, RB.mBasePlane, RB.mPlaneCount);
		}
	}

	FArdaRHIStatus FArdaAssembleGraphicsStagesRule::Preprocess(FArdaInductorGraph& Graph) const
	{
		using namespace inductor_detail;
		auto& G = FArdaInductorGraphAccess::State(Graph);
		FArdaStageDeclarationRestore Restored(G, true);
		eastl::unordered_map<uint32_t, FArdaDependencyNodeDesc> Authored;
		eastl::unordered_map<uint32_t, eastl::vector<FArdaDependencyAccess>> Accesses;
		bool Lowered = false;
		for (auto Handle : G.mTopology.GetNodes())
		{
			const auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
			if (G.GetNodeDescription(Node).mGraphicsStage == EArdaGraphicsStage::None)
			{
				if (G.GetNodeDescription(Node).mGraphicsInput.GetProducer() ||
				    G.GetNodeDescription(Node).mGraphicsInput.GetKind() != EArdaGraphStageValueKind::None)
				{
					return Error("Only a declared graphics stage may consume a logical stage value.");
				}
				continue;
			}
			if (Node.mbGraphicsLowered)
			{
				Lowered = true;
				continue;
			}
			if (auto S = ValidateStage(G, Node); !S)
			{
				S.mMessage = Node.mName + ": " + S.mMessage;
				return S;
			}
			Authored.emplace(Handle.GetIndex(), G.GetNodeDescription(Node));
		}
		if (Authored.empty())
		{
			return {};
		}
		if (Lowered)
		{
			return Error("Graphics assembly cannot mix authored and already lowered stages.");
		}
		// A declaration must belong to a complete draw or to an explicitly materialized
		// stage prefix. Validate this before culling so unused, incomplete pipelines are errors.
		eastl::unordered_set<uint32_t> Connected;
		for (auto Handle : G.mTopology.GetNodes())
		{
			const auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
			if (Authored.count(Handle.GetIndex()) &&
			    (G.GetNodeDescription(Node).mGraphicsStage == EArdaGraphicsStage::Pixel || Node.mbStageMaterialized))
			{
				auto Cursor = Handle;
				while (Cursor && Connected.insert(Cursor.GetIndex()).second)
				{
					Cursor = Authored.at(Cursor.GetIndex()).mGraphicsInput.GetProducer();
				}
			}
		}
		FArdaGraphNodeHandle Incomplete;
		for (auto Handle : G.mTopology.GetNodes())
		{
			if (!Authored.count(Handle.GetIndex()) || Connected.count(Handle.GetIndex()))
			{
				continue;
			}
			// Prefer the missing pixel consumer over its otherwise well-connected shader ancestors.
			if (!Incomplete || Authored.at(Handle.GetIndex()).mGraphicsStage == EArdaGraphicsStage::Raster)
			{
				Incomplete = Handle;
			}
		}
		if (Incomplete)
		{
			const auto& Node = G.mTopology.TryGetNode(Incomplete)->mPayload;
			const auto Stage = G.GetNodeDescription(Node).mGraphicsStage;
			const char* Missing = Stage == EArdaGraphicsStage::Raster ? "rasterization requires a pixel-stage consumer"
			    : Stage == EArdaGraphicsStage::Hull ? "hull output requires domain, rasterization and pixel stages"
			    : Stage == EArdaGraphicsStage::Amplification
			    ? "amplification output requires mesh, rasterization and pixel stages"
			    : "shader output requires rasterization and a pixel-stage consumer";
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    ("Incomplete graphics pipeline at '" + Node.mName + "': " + Missing +
			        " or explicit FetchBuffer materialization.")
			        .c_str());
		}
		// Validate every stage, including branches that culling will later discard. Bindings
		// are temporarily described on their owner so malformed dead resources cannot escape.
		for (auto Handle : G.mTopology.GetNodes())
		{
			auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
			if (!Authored.count(Handle.GetIndex()))
			{
				continue;
			}
			G.GetNodeDescription(Node).mbPipelineStageOnly = false;
			G.GetNodeDescription(Node).mPipelines.push_back({"default", 0, EArdaPipelineStateKind::Graphics});
			G.GetNodeDescription(Node).mPipelines.back().mDeclaration = {Handle, 0, 0};
			if (auto S = DescribeArdaShaderAccesses(G, G.GetNodeDescription(Node)); !S)
			{
				return S;
			}
			Accesses.emplace(Handle.GetIndex(), G.GetNodeDescription(Node).mAccesses);
		}
		// Usage is resolved after all graphics and ray stage descriptions have been assembled.
		if (auto S = ValidateResourceAccesses(G, true); !S)
		{
			return S;
		}
		for (auto Handle : G.mTopology.GetNodes())
		{
			auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
			const auto Found = Authored.find(Handle.GetIndex());
			if (Found == Authored.end())
			{
				continue;
			}
			const auto& Original = Found->second;
			Node.mStageDeclaration = eastl::make_shared<FArdaDependencyNodeDesc>(Original);
			Node.mbGraphicsLowered = true;
			if (Original.mGraphicsInput)
			{
				(void)G.mTopology.AddEdge(Original.mGraphicsInput.GetProducer(), Handle, {});
			}
			if (Original.mGraphicsStage != EArdaGraphicsStage::Pixel)
			{
				G.GetNodeDescription(Node) = {};
				G.GetNodeDescription(Node).mGraphicsStage = Original.mGraphicsStage;
				G.GetNodeDescription(Node).mGraphicsInput = Original.mGraphicsInput;
				G.GetNodeDescription(Node).mbPipelineStageOnly = true;
				continue;
			}
			const auto RasterHandle = Original.mGraphicsInput.GetProducer();
			const auto& Raster = Authored.at(RasterHandle.GetIndex());
			auto StageHandle = Handle;
			bool Meshlet = false;
			bool bTessellation = false;
			eastl::unordered_set<uint32_t> Seen;
			while (StageHandle)
			{
				if (!Seen.insert(StageHandle.GetIndex()).second)
				{
					return Error("Graphics stage dataflow contains a cycle.");
				}
				Node.mGraphicsStages.push_back(StageHandle);
				const auto& D = Authored.at(StageHandle.GetIndex());
				Meshlet |= D.mGraphicsStage == EArdaGraphicsStage::Mesh;
				bTessellation |=
				    D.mGraphicsStage == EArdaGraphicsStage::Hull || D.mGraphicsStage == EArdaGraphicsStage::Domain;
				StageHandle = D.mGraphicsInput.GetProducer();
			}
			eastl::reverse(Node.mGraphicsStages.begin(), Node.mGraphicsStages.end());
			for (size_t I = 0; I < Node.mGraphicsStages.size(); ++I)
			{
				for (size_t J = 0; J < I; ++J)
				{
					for (const auto& A : Accesses.at(Node.mGraphicsStages[I].GetIndex()))
					{
						for (const auto& B : Accesses.at(Node.mGraphicsStages[J].GetIndex()))
						{
							if (A.mResource.mIndex == B.mResource.mIndex &&
							    (A.mAccess != EArdaDependencyAccess::Read ||
							        B.mAccess != EArdaDependencyAccess::Read) &&
							    Overlaps(A, B, G.mResources[A.mResource.mIndex]))
							{
								return Error(
								    "Overlapping resource writes across graphics stages require separate work; a draw cannot insert an inter-stage memory barrier.");
							}
						}
					}
				}
			}
			auto Configuration = eastl::make_shared<FArdaInductorPipelineConfiguration>();
			Configuration->mKind = Meshlet ? EArdaPipelineStateKind::Meshlet : EArdaPipelineStateKind::Graphics;
			for (const auto& C : Raster.mPipelineStages)
			{
				if (C.mConfiguration)
				{
					if (C.mConfiguration->mKind != Configuration->mKind)
					{
						if (!Raster.mbAutomaticRasterFamily || !Meshlet ||
						    C.mConfiguration->mKind != EArdaPipelineStateKind::Graphics)
						{
							return Error(
							    "Raster configuration mixes traditional and meshlet graphics pipeline families.");
						}
						const auto& Source = C.mConfiguration->mGraphics.mDesc;
						if (Source.mTopology >= EArdaRHIPrimitiveTopology::PatchList)
						{
							return Error("Meshlet rasterization cannot consume tessellation patch topology.");
						}
						auto& Target = Configuration->mMeshlet.mDesc;
						Target.mTopology = Source.mTopology;
						Target.mBindingLayouts = Source.mBindingLayouts;
						Target.mBlendState = Source.mBlendState;
						Target.mRasterState = Source.mRasterState;
						Target.mDepthStencilState = Source.mDepthStencilState;
						Target.mColorFormats = Source.mColorFormats;
						Target.mDepthFormat = Source.mDepthFormat;
						Target.mSampleCount = Source.mSampleCount;
						continue;
					}
					*Configuration = *C.mConfiguration;
				}
			}
			if (!Meshlet &&
			    (Configuration->mGraphics.mDesc.mTopology == EArdaRHIPrimitiveTopology::PatchList) != bTessellation)
			{
				return Error(
				    "Tessellation stages require patch-list topology, and patch-list topology requires hull and domain stages.");
			}
			G.GetNodeDescription(Node) = Original;
			G.GetNodeDescription(Node).mbPipelineStageOnly = false;
			G.GetNodeDescription(Node).mPipelines.push_back({"default", 0, Configuration->mKind, {}, Configuration});
			G.GetNodeDescription(Node).mPipelines.back().mDeclaration = {Handle, 0, 0};
			for (auto Provider : Node.mGraphicsStages)
			{
				if (Provider == Handle)
				{
					continue;
				}
				const auto& D = Authored.at(Provider.GetIndex());
				if (D.mGraphicsStage == EArdaGraphicsStage::Vertex)
				{
					Configuration->mGraphics.mDesc.mInputLayout = D.mGraphicsInputLayout;
				}
				if (auto S = AppendStageDesc(G.GetNodeDescription(Node), D); !S)
				{
					return S;
				}
			}
			for (auto& C : G.GetNodeDescription(Node).mPipelineStages)
			{
				C.mConfiguration.reset();
			}
			if (auto S = DescribeArdaShaderAccesses(G, G.GetNodeDescription(Node)); !S)
			{
				return S;
			}
		}
		Restored.PreserveOptimizations();
		return {};
	}

	namespace
	{
		bool IsRayProvider(EArdaRHIShaderStage Stage)
		{
			return Stage == EArdaRHIShaderStage::Miss || Stage == EArdaRHIShaderStage::ClosestHit ||
			    Stage == EArdaRHIShaderStage::AnyHit || Stage == EArdaRHIShaderStage::Intersection ||
			    Stage == EArdaRHIShaderStage::Callable;
		}

		FArdaRHIStatus ValidateRayStage(const FArdaDependencyGraph::FArdaImpl& Graph, const FArdaDependencyNode& Node)
		{
			using namespace inductor_detail;
			const auto& D = Graph.GetNodeDescription(Node);
			const bool Terminal = D.mRayStage == EArdaRHIShaderStage::RayGeneration;
			if (!Terminal && !IsRayProvider(D.mRayStage))
			{
				return Error("A ray node must declare one recognized ray-tracing stage.");
			}
			if (!Node.mDefinition || Node.mDefinition->mKind != EArdaDependencyNodeKind::Compute ||
			    D.mGraphicsStage != EArdaGraphicsStage::None || D.mGraphicsInput || D.mGraphicsInputLayout ||
			    !D.mColorTargets.empty() || D.mDepthTarget)
			{
				return Error(
				    "Ray stages require a compute-domain definition without raster state or framebuffer attachments.");
			}
			if (!Terminal &&
			    (!D.mPipelines.empty() || !D.mShaderTables.empty() || D.mbSideEffect || D.mWorkspaceBytes ||
			        D.mTransientWorkspaceBytes || !D.mRayInputs.empty()))
			{
				return Error(
				    "Ray shader providers cannot request a dispatch, shader table, private workspace or other ray inputs.");
			}
			if (Terminal &&
			    (D.mPipelines.size() > 1 ||
			        (!D.mPipelines.empty() &&
			            (D.mPipelines.front().mKind != EArdaPipelineStateKind::RayTracing ||
			                (!D.mPipelines.front().mSlot.empty() && D.mPipelines.front().mSlot != "default")))))
			{
				return Error("An assembled ray-generation node owns one default ray-tracing pipeline.");
			}
			for (const auto Input : D.mRayInputs)
			{
				const auto* Provider = Graph.mTopology.TryGetNode(Input.GetProducer());
				if (Input.GetKind() != EArdaGraphStageValueKind::RayShader || !Provider ||
				    !IsRayProvider(Graph.GetNodeDescription(Provider->mPayload).mRayStage))
				{
					return Error(
					    "Ray inputs require live miss, hit or callable shader values from this graph construction.");
				}
			}
			uint32_t ShaderCount = 0;
			for (const auto& C : D.mPipelineStages)
			{
				if (!C.mGroup.empty())
				{
					return Error("Typed ray stages select providers through values rather than pipeline groups.");
				}
				if (C.mShader)
				{
					if (C.mShader->GetStage() != D.mRayStage)
					{
						return Error("A ray node contributes a shader for a different pipeline stage.");
					}
					++ShaderCount;
					const bool Hit = D.mRayStage == EArdaRHIShaderStage::ClosestHit ||
					    D.mRayStage == EArdaRHIShaderStage::AnyHit || D.mRayStage == EArdaRHIShaderStage::Intersection;
					if ((Hit && C.mHitGroupName.empty()) || (!Hit && C.mExportName.empty()))
					{
						return Error(
						    "Ray shader contributions require an export name or hit-group name for their stage.");
					}
				}
				if (C.mConfiguration)
				{
					const auto& Config = *C.mConfiguration;
					if (!Terminal || Config.mKind != EArdaPipelineStateKind::RayTracing ||
					    !Config.mRayTracing.mDesc.mShaders.empty() || !Config.mRayTracing.mDesc.mHitGroups.empty())
					{
						return Error(
						    "Only ray generation supplies ray configuration, without embedded shader exports or hit groups.");
					}
				}
			}
			if (!D.mbArchivedShaderAccesses && ShaderCount != 1)
			{
				return Error("A ray stage must contribute exactly one shader of its declared stage.");
			}
			for (const auto& Request : D.mPipelines)
			{
				if (!Request.mGroup.empty() ||
				    (Request.mConfiguration &&
				        (Request.mConfiguration->mKind != EArdaPipelineStateKind::RayTracing ||
				            !Request.mConfiguration->mRayTracing.mDesc.mShaders.empty() ||
				            !Request.mConfiguration->mRayTracing.mDesc.mHitGroups.empty())))
				{
					return Error("Ray-generation configuration must use its explicitly selected shader values.");
				}
			}
			return ValidateStageBindingsVisibility(D, D.mRayStage, true);
		}
	}

	FArdaRHIStatus FArdaAssembleRayTracingStagesRule::Preprocess(FArdaInductorGraph& Graph) const
	{
		using namespace inductor_detail;
		auto& G = FArdaInductorGraphAccess::State(Graph);
		FArdaStageDeclarationRestore Restored(G, false);
		eastl::unordered_map<uint32_t, FArdaDependencyNodeDesc> Authored;
		bool Lowered = false;
		for (auto Handle : G.mTopology.GetNodes())
		{
			const auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
			if (G.GetNodeDescription(Node).mRayStage == EArdaRHIShaderStage::None)
			{
				if (!G.GetNodeDescription(Node).mRayInputs.empty())
				{
					return Error("Only a declared ray-generation node may consume logical ray shader values.");
				}
				continue;
			}
			if (Node.mbRayTracingLowered)
			{
				Lowered = true;
				continue;
			}
			if (auto Status = ValidateRayStage(G, Node); !Status)
			{
				Status.mMessage = Node.mName + ": " + Status.mMessage;
				return Status;
			}
			Authored.emplace(Handle.GetIndex(), G.GetNodeDescription(Node));
		}
		if (Authored.empty())
		{
			return {};
		}
		if (Lowered)
		{
			return Error("Ray assembly cannot mix authored and already lowered stages.");
		}

		// Validate all declarations, even unconsumed providers, before discarding their physical descriptions.
		for (auto Handle : G.mTopology.GetNodes())
		{
			auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
			if (!Authored.count(Handle.GetIndex()))
			{
				continue;
			}
			G.GetNodeDescription(Node).mbPipelineStageOnly = false;
			if (G.GetNodeDescription(Node).mPipelines.empty())
			{
				G.GetNodeDescription(Node).mPipelines.push_back({"default", 0, EArdaPipelineStateKind::RayTracing});
				G.GetNodeDescription(Node).mPipelines.back().mDeclaration = {Handle, 0, 0};
			}
			if (auto Status = DescribeArdaShaderAccesses(G, G.GetNodeDescription(Node)); !Status)
			{
				return Status;
			}
		}
		// Usage is resolved after all graphics and ray stage descriptions have been assembled.
		if (auto Status = ValidateResourceAccesses(G, true); !Status)
		{
			return Status;
		}

		for (auto Handle : G.mTopology.GetNodes())
		{
			auto& Node = G.mTopology.TryGetNode(Handle)->mPayload;
			const auto Found = Authored.find(Handle.GetIndex());
			if (Found == Authored.end())
			{
				continue;
			}
			const auto& Original = Found->second;
			Node.mStageDeclaration = eastl::make_shared<FArdaDependencyNodeDesc>(Original);
			Node.mbRayTracingLowered = true;
			if (Original.mRayStage != EArdaRHIShaderStage::RayGeneration)
			{
				G.GetNodeDescription(Node) = {};
				G.GetNodeDescription(Node).mRayStage = Original.mRayStage;
				G.GetNodeDescription(Node).mbPipelineStageOnly = true;
				continue;
			}
			G.GetNodeDescription(Node) = Original;
			G.GetNodeDescription(Node).mbPipelineStageOnly = false;
			if (G.GetNodeDescription(Node).mPipelines.empty())
			{
				G.GetNodeDescription(Node).mPipelines.push_back({"default", 0, EArdaPipelineStateKind::RayTracing});
				G.GetNodeDescription(Node).mPipelines.back().mDeclaration = {Handle, 0, 0};
			}
			eastl::unordered_set<uint32_t> Included;
			for (const auto Input : Original.mRayInputs)
			{
				const auto Provider = Input.GetProducer();
				if (!Included.insert(Provider.GetIndex()).second)
				{
					continue;
				}
				const auto& Desc = Authored.at(Provider.GetIndex());
				(void)G.mTopology.AddEdge(Provider, Handle, {});
				if (auto S = AppendStageDesc(G.GetNodeDescription(Node), Desc); !S)
				{
					return S;
				}
			}
			if (auto Status = DescribeArdaShaderAccesses(G, G.GetNodeDescription(Node)); !Status)
			{
				return Status;
			}
		}
		Restored.PreserveOptimizations();
		return {};
	}
}

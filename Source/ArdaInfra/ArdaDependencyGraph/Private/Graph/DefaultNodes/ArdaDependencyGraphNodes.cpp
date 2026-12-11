#include "Graph/DefaultNodes/ArdaDependencyGraphNodes.h"
#include "Graph/DefaultNodes/ArdaGraphicsOperations.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/Resources/ArdaGraphResourceValidation.h"
#include <cmath>
#include <mutex>

namespace arda
{
	ARDA_DEFINE_GRAPH_NODE(FArdaGraphSyncNode, SyncNode);
	ARDA_DEFINE_GRAPH_NODE(FArdaGraphBufferToTextureNode, BufferToTexture);
	ARDA_DEFINE_GRAPH_NODE(FArdaGraphTextureToBufferNode, TextureToBuffer);
	ARDA_DEFINE_GRAPH_NODE(FArdaRasterizeNode, Rasterize);

	FArdaRHIStatus InitializeArdaMemoryNodes(FArdaNodeRegistry& Registry);

	namespace
	{
		template <typename ParametersType>
		FArdaRHIStatus ResolveTransfer(FArdaDependencyResourceContext& Context, ParametersType& Parameters)
		{
			const auto* Texture = Context.Find(Parameters.mTexture);
			const auto* Buffer = Context.Find(Parameters.mBuffer);
			if (!Texture || !Buffer || !Texture->mbTexture || Buffer->mbTexture ||
			    Buffer->mExternalKind == EArdaGraphExternalResourceKind::AccelerationStructure)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "A texture-buffer transfer requires resources of matching kinds from this graph.");
			}

			FArdaRHITextureCopyExtent Extent;
			if (auto Status = ValidateArdaRHITextureBufferCopy(ArdaGraphShapeDescription(Texture->mTexture),
			        Parameters.mSlice,
			        ArdaGraphShapeDescription(Buffer->mBuffer),
			        Parameters.mLayout,
			        Extent);
			    !Status)
			{
				return Status;
			}

			Parameters.mRowBytes = uint64_t(Extent.mWidth) * GetArdaRHIFormatElementSize(Texture->mTexture.mFormat);
			Parameters.mRowCount = uint64_t(Extent.mHeight) * Extent.mDepth;
			const auto& Slice = Parameters.mSlice;
			Parameters.mbWholeSubresource = !Slice.mX && !Slice.mY && !Slice.mZ &&
			    Extent.mWidth == GetArdaRHITextureMipExtent(Texture->mTexture.mWidth, Slice.mMipLevel) &&
			    Extent.mHeight == GetArdaRHITextureMipExtent(Texture->mTexture.mHeight, Slice.mMipLevel) &&
			    Extent.mDepth == GetArdaRHITextureMipExtent(Texture->mTexture.mDepth, Slice.mMipLevel);
			return {};
		}

		template <typename ParametersType>
		FArdaDependencyNodeDesc DescribeTransfer(const ParametersType& Parameters, bool bToTexture)
		{
			// Texture hazards cover the copied subresource; buffer hazards exclude untouched row padding.
			FArdaDependencyNodeDesc Desc;
			FArdaDependencyAccess Texture{Parameters.mTexture,
			    bToTexture
			        ? (Parameters.mbWholeSubresource ? EArdaDependencyAccess::Write : EArdaDependencyAccess::ReadWrite)
			        : EArdaDependencyAccess::Read,
			    bToTexture ? EArdaRHIResourceState::CopyDest : EArdaRHIResourceState::CopySource};
			Texture.mTextureRange =
			    {Parameters.mSlice.mMipLevel, 1, Parameters.mSlice.mArraySlice, 1, Parameters.mSlice.mPlane, 1};
			Desc.mAccesses.push_back(Texture);

			const bool bContiguous = Parameters.mRowBytes == Parameters.mLayout.mRowPitch;
			for (uint64_t Row = 0; Row < (bContiguous ? 1 : Parameters.mRowCount); ++Row)
			{
				FArdaDependencyAccess Buffer{Parameters.mBuffer,
				    bToTexture ? EArdaDependencyAccess::Read : EArdaDependencyAccess::Write,
				    bToTexture ? EArdaRHIResourceState::CopySource : EArdaRHIResourceState::CopyDest};
				Buffer.mBufferRange = {Parameters.mLayout.mByteOffset + Row * Parameters.mLayout.mRowPitch,
				    bContiguous ? Parameters.mRowCount * Parameters.mRowBytes : Parameters.mRowBytes};
				Desc.mAccesses.push_back(Buffer);
			}
			return Desc;
		}
	}

	FArdaDependencyNodeMetadata FArdaGraphSyncNode::GetMetadata()
	{
		return {"arda.sync", 1};
	}

	FArdaDependencyNodeDesc FArdaGraphSyncNode::Describe(const FArdaParameters&, const FArdaState&)
	{
		return FArdaDependencyNodeDesc{};
	}

	FArdaDependencyNodeMetadata FArdaGraphTextureToBufferNode::GetMetadata()
	{
		return {"arda.texture-to-buffer", 1};
	}

	FArdaRHIStatus FArdaGraphTextureToBufferNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		return ResolveTransfer(Context, Parameters);
	}

	FArdaDependencyNodeDesc FArdaGraphTextureToBufferNode::Describe(const FArdaParameters& Parameters,
	    const FArdaState&)
	{
		return DescribeTransfer(Parameters, false);
	}

	FArdaRHIStatus FArdaGraphTextureToBufferNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return Context.GetCommands().CopyTextureToBuffer(*Context.GetBuffer(Parameters.mBuffer),
		    Parameters.mLayout,
		    *Context.GetTexture(Parameters.mTexture),
		    Parameters.mSlice);
	}

	FArdaDependencyNodeMetadata FArdaGraphBufferToTextureNode::GetMetadata()
	{
		return {"arda.buffer-to-texture", 1};
	}

	FArdaRHIStatus FArdaGraphBufferToTextureNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		return ResolveTransfer(Context, Parameters);
	}

	FArdaDependencyNodeDesc FArdaGraphBufferToTextureNode::Describe(const FArdaParameters& Parameters,
	    const FArdaState&)
	{
		return DescribeTransfer(Parameters, true);
	}

	FArdaRHIStatus FArdaGraphBufferToTextureNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return Context.GetCommands().CopyBufferToTexture(*Context.GetTexture(Parameters.mTexture),
		    Parameters.mSlice,
		    *Context.GetBuffer(Parameters.mBuffer),
		    Parameters.mLayout);
	}

	FArdaDependencyNodeMetadata FArdaRasterizeNode::GetMetadata()
	{
		return {"graphics.rasterize", 2};
	}

	eastl::string FArdaRasterizeNode::GetCanonicalKey(const FArdaParameters& P)
	{
		FArdaDependencyKeyBuilder K;
		K.Value(P.mConfig.mViewport.mMinX)
		    .Value(P.mConfig.mViewport.mMaxX)
		    .Value(P.mConfig.mViewport.mMinY)
		    .Value(P.mConfig.mViewport.mMaxY)
		    .Value(P.mConfig.mViewport.mMinZ)
		    .Value(P.mConfig.mViewport.mMaxZ)
		    .Value(P.mConfig.mDraw.mVertexCount)
		    .Value(P.mConfig.mDraw.mInstanceCount)
		    .Value(P.mConfig.mDraw.mStartIndex)
		    .Value(P.mConfig.mDraw.mStartVertex)
		    .Value(P.mConfig.mDraw.mStartInstance)
		    .Value(P.mConfig.mScissor.mMinX)
		    .Value(P.mConfig.mScissor.mMaxX)
		    .Value(P.mConfig.mScissor.mMinY)
		    .Value(P.mConfig.mScissor.mMaxY)
		    .Value(P.mConfig.mRasterState.mFillMode)
		    .Value(P.mConfig.mRasterState.mCullMode)
		    .Value(P.mConfig.mRasterState.mbFrontCounterClockwise)
		    .Value(P.mConfig.mRasterState.mbDepthClip)
		    .Value(P.mConfig.mRasterState.mbScissor)
		    .Value(P.mConfig.mDepthStencilState.mbDepthTest)
		    .Value(P.mConfig.mDepthStencilState.mbDepthWrite)
		    .Value(P.mConfig.mDepthStencilState.mDepthFunc)
		    .Value(P.mConfig.mBlendState.mbAlphaToCoverage)
		    .Value(P.mConfig.mTopology)
		    .Value(P.mConfig.mPatchControlPoints);
		for (const auto& T : P.mConfig.mBlendState.mTargets)
		{
			K.Value(T.mbEnable)
			    .Value(T.mSourceColor)
			    .Value(T.mDestinationColor)
			    .Value(T.mSourceAlpha)
			    .Value(T.mDestinationAlpha);
		}
		return K.Build();
	}

	FArdaRHIStatus FArdaRasterizeNode::Validate(const FArdaParameters& P)
	{
		const auto& V = P.mConfig.mViewport;
		if (!std::isfinite(V.mMinX) || !std::isfinite(V.mMaxX) || !std::isfinite(V.mMinY) || !std::isfinite(V.mMaxY) ||
		    !std::isfinite(V.mMinZ) || !std::isfinite(V.mMaxZ) || V.mMaxX <= V.mMinX || V.mMaxY <= V.mMinY ||
		    V.mMinZ < 0.f || V.mMaxZ > 1.f || V.mMaxZ < V.mMinZ || V.mMinX < float(INT32_MIN) ||
		    double(V.mMaxX) > double(INT32_MAX) || V.mMinY < float(INT32_MIN) || double(V.mMaxY) > double(INT32_MAX))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Rasterization requires a finite nonempty viewport.");
		}
		if (P.mConfig.mRasterState.mbScissor &&
		    (P.mConfig.mScissor.mMaxX <= P.mConfig.mScissor.mMinX ||
		        P.mConfig.mScissor.mMaxY <= P.mConfig.mScissor.mMinY))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Enabled raster scissor must be nonempty.");
		}
		if (P.mConfig.mTopology > EArdaRHIPrimitiveTopology::PatchList || !P.mConfig.mDraw.mInstanceCount ||
		    (P.mConfig.mTopology == EArdaRHIPrimitiveTopology::PatchList
		            ? !P.mConfig.mPatchControlPoints || P.mConfig.mPatchControlPoints > 32
		            : P.mConfig.mPatchControlPoints != 0))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Rasterization requires a supported primitive topology and instance count.");
		}
		return {};
	}

	FArdaDependencyNodeDesc FArdaRasterizeNode::Describe(const FArdaParameters& P, const FArdaState&)
	{
		auto Config = eastl::make_shared<FArdaInductorPipelineConfiguration>();
		auto& D = Config->mGraphics.mDesc;
		D.mRasterState = P.mConfig.mRasterState;
		D.mDepthStencilState = P.mConfig.mDepthStencilState;
		D.mBlendState = P.mConfig.mBlendState;
		D.mTopology = P.mConfig.mTopology;
		D.mPatchControlPoints = P.mConfig.mPatchControlPoints;
		FArdaDependencyNodeDesc Result;
		Result.mbAutomaticRasterFamily = true;
		FArdaInductorPipelineContribution C;
		C.mConfiguration = eastl::move(Config);
		Result.mPipelineStages.push_back(eastl::move(C));
		return Result;
	}

	FArdaRHIStatus FArdaRasterizeNode::ConfigureGraphics(FArdaDependencyExecutionContext&,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&,
	    FArdaGraphicsWork& Work)
	{
		Work.mState.mViewports = {P.mConfig.mViewport};
		Work.mState.mScissors = {P.mConfig.mRasterState.mbScissor
		        ? P.mConfig.mScissor
		        : FArdaRHIRect{int32_t(std::floor(P.mConfig.mViewport.mMinX)),
		              int32_t(std::ceil(P.mConfig.mViewport.mMaxX)),
		              int32_t(std::floor(P.mConfig.mViewport.mMinY)),
		              int32_t(std::ceil(P.mConfig.mViewport.mMaxY))}};
		if (P.mConfig.mDraw.mVertexCount)
		{
			Work.mDraw = P.mConfig.mDraw;
		}
		Work.mMeshletState.mViewports = Work.mState.mViewports;
		Work.mMeshletState.mScissors = Work.mState.mScissors;
		return {};
	}

	FArdaGraphBuffer FetchBuffer(FArdaGraphEdit& Edit,
	    FArdaGraphStageValue Value,
	    const FArdaStageBufferRequest& Request)
	{
		return Edit.FetchBuffer(Value, Request);
	}

	FArdaRHIStatus InitializeArdaBuiltinNodes(FArdaNodeRegistry& Registry)
	{
		static std::once_flag Once;
		static FArdaRHIStatus Status;
		std::call_once(Once,
		    [&Registry]
		    {
			    const auto Step = [&](FArdaRHIStatus Next)
			    {
				    if (Status)
				    {
					    Status = eastl::move(Next);
				    }
			    };
			    Step(FArdaGraphSyncNode::Register(Registry));
			    Step(FArdaRasterizeNode::Register(Registry));
			    Step(FArdaGraphTextureToBufferNode::Register(Registry));
			    Step(FArdaGraphBufferToTextureNode::Register(Registry));
			    Step(InitializeArdaMemoryNodes(Registry));
		    });
		return Status;
	}

	FArdaRHIStatus RegisterArdaBuiltinNodes()
	{
		return InitializeArdaBuiltinNodes(FArdaNodeRegistry::Get());
	}
}

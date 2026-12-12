#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/DefaultNodes/ArdaMemoryTextureNodes.h"
#include "Graph/DefaultNodes/ArdaMemoryAccelerationStructureNodes.h"
#include "Graph/Node/ArdaDependencyKey.h"
#include "Graph/Resources/ArdaGraphResourceValidation.h"
#include <cstring>

namespace arda
{
	ARDA_DEFINE_GRAPH_NODE(FArdaMemoryClearBufferNode, ClearBuffer);
	ARDA_DEFINE_GRAPH_NODE(FArdaMemoryReadbackBufferNode, ReadbackBuffer);
	ARDA_DEFINE_GRAPH_NODE(FArdaMemoryCopyBufferNode, CopyBuffer);
	ARDA_DEFINE_GRAPH_NODE(FArdaMemoryUploadBufferNode, UploadBuffer);
	ARDA_DEFINE_GRAPH_NODE(FArdaMemoryClearTextureNode, ClearTexture);
	ARDA_DEFINE_GRAPH_NODE(FArdaMemoryCopyTextureNode, CopyTexture);
	ARDA_DEFINE_GRAPH_NODE(FArdaMemoryReadbackTextureNode, ReadbackTexture);
	ARDA_DEFINE_GRAPH_NODE(FArdaMemoryUploadTextureNode, UploadTexture);
	ARDA_DEFINE_GRAPH_NODE(FArdaMemoryCompactAccelerationStructureNode, CompactAccelerationStructure);
	ARDA_DEFINE_GRAPH_NODE(FArdaMemoryCopyAccelerationStructureNode, CopyAccelerationStructure);

	namespace
	{
		FArdaRHIStatus Invalid(const char* Message)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message);
		}

		const FArdaRHIBufferDesc* FindBuffer(FArdaDependencyResourceContext& Context,
		    FArdaDependencyResourceHandle Resource)
		{
			const auto* Description = Context.Find(Resource);
			return Description && !Description->mbTexture &&
			        Description->mExternalKind != EArdaGraphExternalResourceKind::AccelerationStructure
			    ? &Description->mBuffer
			    : nullptr;
		}

		const FArdaRHITextureDesc* FindTexture(FArdaDependencyResourceContext& Context,
		    FArdaDependencyResourceHandle Resource)
		{
			const auto* Description = Context.Find(Resource);
			return Description && Description->mbTexture ? &Description->mTexture : nullptr;
		}

		FArdaRHIStatus ResolveRange(const FArdaRHIBufferDesc& Buffer, uint64_t Offset, uint64_t& ByteSize)
		{
			if (Offset >= Buffer.mByteSize)
			{
				return Invalid("Memory operation offset must lie inside the buffer.");
			}
			const uint64_t Remaining = Buffer.mByteSize - Offset;
			if (ByteSize == ArdaRHIWholeBuffer)
			{
				ByteSize = Remaining;
			}
			if (!ByteSize || ByteSize > Remaining)
			{
				return Invalid("Memory operation requires a nonempty range contained in the buffer.");
			}
			return {};
		}

		FArdaDependencyAccess BufferAccess(FArdaDependencyResourceHandle Resource,
		    EArdaDependencyAccess Access,
		    EArdaRHIResourceState State,
		    uint64_t Offset = 0,
		    uint64_t ByteSize = ArdaRHIWholeBuffer)
		{
			return {Resource, Access, State, {Offset, ByteSize}, {}};
		}

		void SetExtent(FArdaRHITextureSlice& Slice, const FArdaRHITextureCopyExtent& Extent)
		{
			Slice.mWidth = Extent.mWidth;
			Slice.mHeight = Extent.mHeight;
			Slice.mDepth = Extent.mDepth;
		}

		bool IsWholeSubresource(const FArdaRHITextureDesc& Description, const FArdaRHITextureSlice& Slice)
		{
			return !Slice.mX && !Slice.mY && !Slice.mZ &&
			    Slice.mWidth == GetArdaRHITextureMipExtent(Description.mWidth, Slice.mMipLevel) &&
			    Slice.mHeight == GetArdaRHITextureMipExtent(Description.mHeight, Slice.mMipLevel) &&
			    Slice.mDepth == GetArdaRHITextureMipExtent(Description.mDepth, Slice.mMipLevel);
		}

		FArdaDependencyAccess TextureAccess(FArdaDependencyResourceHandle Resource,
		    const FArdaRHITextureSlice& Slice,
		    EArdaDependencyAccess Access,
		    EArdaRHIResourceState State)
		{
			return {Resource, Access, State, {}, {Slice.mMipLevel, 1, Slice.mArraySlice, 1, Slice.mPlane, 1}};
		}

		bool IsExactExtent(const FArdaRHITextureSlice& Slice, const FArdaRHITextureCopyExtent& Extent)
		{
			return (Slice.mWidth == ArdaRHIAllSubresources || Slice.mWidth == Extent.mWidth) &&
			    (Slice.mHeight == ArdaRHIAllSubresources || Slice.mHeight == Extent.mHeight) &&
			    (Slice.mDepth == ArdaRHIAllSubresources || Slice.mDepth == Extent.mDepth);
		}

		bool ResolveCount(uint32_t Base, uint32_t& Count, uint32_t Total)
		{
			if (Base >= Total)
			{
				return false;
			}
			if (Count == ArdaRHIAllSubresources)
			{
				Count = Total - Base;
			}
			return Count && Count <= Total - Base;
		}

		uint32_t TextureDimensions(EArdaRHITextureDimension Dimension)
		{
			switch (Dimension)
			{
			case EArdaRHITextureDimension::Texture1D:
			case EArdaRHITextureDimension::Texture1DArray:
				return 1;
			case EArdaRHITextureDimension::Texture3D:
				return 3;
			case EArdaRHITextureDimension::Unknown:
				return 0;
			default:
				return 2;
			}
		}

		FArdaRHIStatus ValidateAccelerationStructures(FArdaDependencyResourceContext& Context,
		    FArdaDependencyResourceHandle SourceHandle,
		    FArdaDependencyResourceHandle DestinationHandle)
		{
			const auto* Source = Context.Find(SourceHandle);
			const auto* Destination = Context.Find(DestinationHandle);
			if (!Source || !Destination ||
			    Source->mExternalKind != EArdaGraphExternalResourceKind::AccelerationStructure ||
			    Destination->mExternalKind != EArdaGraphExternalResourceKind::AccelerationStructure ||
			    SourceHandle == DestinationHandle)
			{
				return Invalid(
				    "Acceleration-structure memory operations require two distinct imported BLAS or TLAS objects.");
			}
			const auto& SourceDesc = Source->mAccelerationStructure;
			const auto& DestinationDesc = Destination->mAccelerationStructure;
			if (SourceDesc.mbTopLevel != DestinationDesc.mbTopLevel ||
			    SourceDesc.mBuildFlags != DestinationDesc.mBuildFlags)
			{
				return Invalid(
				    "Acceleration-structure memory operations require matching BLAS/TLAS kinds and build flags.");
			}
			return {};
		}

		template <class... Nodes>
		FArdaRHIStatus RegisterNodes(FArdaNodeRegistry& Registry)
		{
			FArdaRHIStatus Status;
			((Status = Status ? Nodes::Register(Registry) : eastl::move(Status)), ...);
			return Status;
		}
	}

	FArdaDependencyNodeMetadata FArdaMemoryUploadBufferNode::GetMetadata()
	{
		return {"arda.memory.upload-buffer", 1};
	}

	FArdaRHIStatus FArdaMemoryUploadBufferNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		const uint64_t ByteSize = Parameters.mBytes.size();
		if (!ByteSize || Parameters.mDestinationOffset > UINT64_MAX - ByteSize)
		{
			return Invalid("Buffer upload requires nonempty bytes and a nonoverflowing destination range.");
		}
		FArdaRHIBufferDesc Description;
		if (Parameters.mDestination)
		{
			const auto* Destination = FindBuffer(Context, Parameters.mDestination);
			if (!Destination || Destination->mCpuAccess != EArdaRHICpuAccess::None)
			{
				return Invalid("Buffer upload requires a valid GPU destination with no CPU access.");
			}
			Description = *Destination;
		}
		Description.mByteSize = Parameters.mDestinationOffset + ByteSize;
		return Context.Buffer(Parameters.mDestination, "Destination", Description);
	}

	FArdaDependencyNodeDesc FArdaMemoryUploadBufferNode::Describe(const FArdaParameters& Parameters, const FArdaState&)
	{
		FArdaDependencyNodeDesc Description;
		Description.mAccesses = {BufferAccess(Parameters.mDestination,
		    EArdaDependencyAccess::Write,
		    EArdaRHIResourceState::CopyDest,
		    Parameters.mDestinationOffset,
		    Parameters.mBytes.size())};
		return Description;
	}

	FArdaRHIStatus FArdaMemoryUploadBufferNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return Context.GetCommands().WriteBuffer(*Context.GetBuffer(Parameters.mDestination),
		    Parameters.mBytes.data(),
		    Parameters.mBytes.size(),
		    Parameters.mDestinationOffset);
	}

	FArdaDependencyNodeMetadata FArdaMemoryCopyBufferNode::GetMetadata()
	{
		return {"arda.memory.copy-buffer", 1};
	}

	FArdaRHIStatus FArdaMemoryCopyBufferNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		const auto* Source = FindBuffer(Context, Parameters.mSource);
		if (!Source || Source->mCpuAccess == EArdaRHICpuAccess::Read)
		{
			return Invalid("Buffer copy requires a valid source outside a CPU readback heap.");
		}
		if (auto Status = ResolveRange(*Source, Parameters.mSourceOffset, Parameters.mByteSize); !Status)
		{
			return Status;
		}
		if (Parameters.mSource == Parameters.mDestination ||
		    Parameters.mDestinationOffset > UINT64_MAX - Parameters.mByteSize)
		{
			return Invalid("Buffer copy requires distinct resources and a nonoverflowing destination range.");
		}
		FArdaRHIBufferDesc Description;
		Description.mStructureStride = Source->mStructureStride;
		Description.mFormat = Source->mFormat;
		Description.mUsage = static_cast<EArdaRHIBufferUsage>(
		    static_cast<uint16_t>(Source->mUsage) & ~static_cast<uint16_t>(EArdaRHIBufferUsage::Volatile));
		Description.mbExternalComputeInterop = Source->mbExternalComputeInterop;
		if (Parameters.mDestination)
		{
			const auto* Destination = FindBuffer(Context, Parameters.mDestination);
			if (!Destination || Destination->mCpuAccess == EArdaRHICpuAccess::Write)
			{
				return Invalid("Buffer copy requires a valid destination outside a CPU upload heap.");
			}
			Description = *Destination;
		}
		Description.mByteSize = Parameters.mDestinationOffset + Parameters.mByteSize;
		return Context.Buffer(Parameters.mDestination, "Destination", Description);
	}

	FArdaDependencyNodeDesc FArdaMemoryCopyBufferNode::Describe(const FArdaParameters& Parameters, const FArdaState&)
	{
		FArdaDependencyNodeDesc Description;
		Description.mAccesses = {BufferAccess(Parameters.mSource,
		                             EArdaDependencyAccess::Read,
		                             EArdaRHIResourceState::CopySource,
		                             Parameters.mSourceOffset,
		                             Parameters.mByteSize),
		    BufferAccess(Parameters.mDestination,
		        EArdaDependencyAccess::Write,
		        EArdaRHIResourceState::CopyDest,
		        Parameters.mDestinationOffset,
		        Parameters.mByteSize)};
		return Description;
	}

	FArdaRHIStatus FArdaMemoryCopyBufferNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return Context.GetCommands().CopyBuffer(*Context.GetBuffer(Parameters.mDestination),
		    Parameters.mDestinationOffset,
		    *Context.GetBuffer(Parameters.mSource),
		    Parameters.mSourceOffset,
		    Parameters.mByteSize);
	}

	FArdaDependencyNodeMetadata FArdaMemoryReadbackBufferNode::GetMetadata()
	{
		return {"arda.memory.readback-buffer", 1};
	}

	FArdaRHIStatus FArdaMemoryReadbackBufferNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		const auto* Source = FindBuffer(Context, Parameters.mSource);
		if (!Parameters.mDestination || !Source || Source->mCpuAccess == EArdaRHICpuAccess::Read)
		{
			return Invalid("Buffer readback requires a retained destination and a source outside a CPU readback heap.");
		}
		return ResolveRange(*Source, Parameters.mSourceOffset, Parameters.mByteSize);
	}

	eastl::string FArdaMemoryReadbackBufferNode::GetCanonicalKey(const FArdaParameters& Parameters)
	{
		return FArdaDependencyKeyBuilder()
		    .Resource(Parameters.mSource)
		    .Value(reinterpret_cast<uintptr_t>(Parameters.mDestination.get()))
		    .Value(Parameters.mSourceOffset)
		    .Value(Parameters.mByteSize)
		    .Build();
	}

	FArdaDependencyNodeDesc FArdaMemoryReadbackBufferNode::Describe(const FArdaParameters& Parameters,
	    const FArdaState&)
	{
		FArdaDependencyNodeDesc Description;
		Description.mbSideEffect = true;
		Description.mAccesses = {BufferAccess(Parameters.mSource,
		    EArdaDependencyAccess::Read,
		    EArdaRHIResourceState::CopySource,
		    Parameters.mSourceOffset,
		    Parameters.mByteSize)};
		return Description;
	}

	FArdaRHIStatus FArdaMemoryReadbackBufferNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return Context.ReadbackBuffer(Parameters.mSource,
		    Parameters.mDestination,
		    Parameters.mSourceOffset,
		    Parameters.mByteSize);
	}

	FArdaDependencyNodeMetadata FArdaMemoryClearBufferNode::GetMetadata()
	{
		return {"arda.memory.clear-buffer", 1};
	}

	FArdaRHIStatus FArdaMemoryClearBufferNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		const auto* Destination = FindBuffer(Context, Parameters.mDestination);
		if (!Destination || Destination->mCpuAccess != EArdaRHICpuAccess::None || !Destination->mByteSize ||
		    Destination->mByteSize % sizeof(uint32_t) != 0 ||
		    !HasAnyFlags(Destination->mUsage,
		        EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::AutoDeduction))
		{
			return Invalid("Buffer clear requires a GPU unordered-access buffer with a nonzero multiple-of-four size.");
		}
		return {};
	}

	FArdaRHIStatus FArdaMemoryClearBufferNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return Context.GetCommands().ClearBufferUInt(*Context.GetBuffer(Parameters.mDestination), Parameters.mValue);
	}

	FArdaDependencyNodeMetadata FArdaMemoryUploadTextureNode::GetMetadata()
	{
		return {"arda.memory.upload-texture", 1};
	}

	FArdaRHIStatus FArdaMemoryUploadTextureNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		const auto* Texture = FindTexture(Context, Parameters.mDestination);
		if (!Texture)
		{
			return Invalid("Texture upload requires a destination texture from this graph.");
		}
		const auto Footprint = GetArdaRHITextureBufferFootprint(ArdaGraphShapeDescription(*Texture), Parameters.mSlice);
		if (!Footprint)
		{
			return Footprint.mStatus;
		}
		Parameters.mFootprint = Footprint.mValue;
		if (Parameters.mBytes.size() != Footprint.mValue.mRowBytes * Footprint.mValue.mRowCount)
		{
			return Invalid("Texture upload bytes must exactly match the tightly packed region.");
		}
		SetExtent(Parameters.mSlice, Footprint.mValue.mExtent);
		Parameters.mbWholeSubresource = IsWholeSubresource(*Texture, Parameters.mSlice);
		return Context.Texture(Parameters.mDestination, "Destination", *Texture);
	}

	FArdaDependencyNodeDesc FArdaMemoryUploadTextureNode::Describe(const FArdaParameters& Parameters, const FArdaState&)
	{
		FArdaDependencyNodeDesc Description;
		Description.mTransientWorkspaceBytes = Parameters.mFootprint.mByteSize;
		Description.mAccesses = {TextureAccess(Parameters.mDestination,
		    Parameters.mSlice,
		    Parameters.mbWholeSubresource ? EArdaDependencyAccess::Write : EArdaDependencyAccess::ReadWrite,
		    EArdaRHIResourceState::CopyDest)};
		return Description;
	}

	FArdaRHIStatus FArdaMemoryUploadTextureNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		const auto& Footprint = Parameters.mFootprint;
		const auto Buffer = Context.GetWorkspaceBuffer();
		if (!Buffer)
		{
			return Invalid("Texture upload requires its declared transient workspace.");
		}
		eastl::vector<uint8_t> Pitched(Footprint.mByteSize, 0);
		for (uint64_t Row = 0; Row < Footprint.mRowCount; ++Row)
		{
			std::memcpy(Pitched.data() + Row * Footprint.mLayout.mRowPitch,
			    Parameters.mBytes.data() + Row * Footprint.mRowBytes,
			    Footprint.mRowBytes);
		}
		auto& Commands = Context.GetCommands();
		const auto Transition = [&](EArdaRHIResourceState State) -> FArdaRHIStatus
		{
			auto Status = Commands.SetBufferState(*Buffer, State);
			if (Status)
			{
				Commands.CommitBarriers();
			}
			return Status;
		};
		if (auto Status = Transition(EArdaRHIResourceState::CopyDest); !Status)
		{
			return Status;
		}
		if (auto Status = Commands.WriteBuffer(*Buffer, Pitched.data(), Pitched.size()); !Status)
		{
			return Status;
		}
		if (auto Status = Transition(EArdaRHIResourceState::CopySource); !Status)
		{
			return Status;
		}
		if (auto Status = Commands.CopyBufferToTexture(*Context.GetTexture(Parameters.mDestination),
		        Parameters.mSlice,
		        *Buffer,
		        Footprint.mLayout);
		    !Status)
		{
			return Status;
		}
		return Transition(EArdaRHIResourceState::UnorderedAccess);
	}

	FArdaDependencyNodeMetadata FArdaMemoryReadbackTextureNode::GetMetadata()
	{
		return {"arda.memory.readback-texture", 1};
	}

	FArdaRHIStatus FArdaMemoryReadbackTextureNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		const auto* Texture = FindTexture(Context, Parameters.mSource);
		if (!Texture || !Parameters.mDestination)
		{
			return Invalid("Texture readback requires a source texture and retained byte destination.");
		}
		const auto Footprint = GetArdaRHITextureBufferFootprint(ArdaGraphShapeDescription(*Texture), Parameters.mSlice);
		if (!Footprint)
		{
			return Footprint.mStatus;
		}
		SetExtent(Parameters.mSlice, Footprint.mValue.mExtent);
		Parameters.mWorkspaceBytes = Footprint.mValue.mByteSize;
		return {};
	}

	eastl::string FArdaMemoryReadbackTextureNode::GetCanonicalKey(const FArdaParameters& Parameters)
	{
		FArdaDependencyKeyBuilder Key;
		Key.Resource(Parameters.mSource).Value(reinterpret_cast<uintptr_t>(Parameters.mDestination.get()));
		TArdaNodeParameterKey<FArdaRHITextureSlice>::Append(Key, Parameters.mSlice);
		return Key.Build();
	}

	FArdaDependencyNodeDesc FArdaMemoryReadbackTextureNode::Describe(const FArdaParameters& Parameters,
	    const FArdaState&)
	{
		FArdaDependencyNodeDesc Description;
		Description.mTransientWorkspaceBytes = Parameters.mWorkspaceBytes;
		Description.mbSideEffect = true;
		Description.mAccesses = {TextureAccess(Parameters.mSource,
		    Parameters.mSlice,
		    EArdaDependencyAccess::Read,
		    EArdaRHIResourceState::CopySource)};
		return Description;
	}

	FArdaRHIStatus FArdaMemoryReadbackTextureNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return Context.ReadbackTexture(Parameters.mSource, Parameters.mDestination, Parameters.mSlice);
	}

	FArdaDependencyNodeMetadata FArdaMemoryCopyTextureNode::GetMetadata()
	{
		return {"arda.memory.copy-texture", 1};
	}

	FArdaRHIStatus FArdaMemoryCopyTextureNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		const auto* Source = FindTexture(Context, Parameters.mSource);
		const auto* Destination = FindTexture(Context, Parameters.mDestination);
		if (!Source || !Destination)
		{
			return Invalid("Texture copy requires two valid textures from this graph.");
		}
		const auto& Format = GetArdaRHIFormatInfo(Source->mFormat);
		if (TextureDimensions(Source->mDimension) != TextureDimensions(Destination->mDimension))
		{
			return Invalid("Texture copies require matching native texture dimensions (1D, 2D, or 3D).");
		}
		if (Source->mSampleCount != 1 || Destination->mSampleCount != 1 || Format.mbDepth || Format.mbStencil ||
		    HasAnyFlags(Source->mUsage | Destination->mUsage, EArdaRHITextureUsage::Typeless))
		{
			return Invalid("Memory texture copies require typed, single-sample color textures.");
		}
		if (Parameters.mSource == Parameters.mDestination &&
		    Parameters.mSourceSlice.mMipLevel == Parameters.mDestinationSlice.mMipLevel &&
		    Parameters.mSourceSlice.mArraySlice == Parameters.mDestinationSlice.mArraySlice &&
		    Parameters.mSourceSlice.mPlane == Parameters.mDestinationSlice.mPlane)
		{
			return Invalid("A texture copy cannot target its own source subresource.");
		}
		FArdaRHITextureCopyExtent Extent;
		if (auto Status = ResolveArdaRHITextureCopyExtent(*Destination,
		        Parameters.mDestinationSlice,
		        *Source,
		        Parameters.mSourceSlice,
		        Extent);
		    !Status)
		{
			return Status;
		}
		if (!IsExactExtent(Parameters.mSourceSlice, Extent) || !IsExactExtent(Parameters.mDestinationSlice, Extent))
		{
			return Invalid("Explicit texture copy extents must match and fit without clipping.");
		}
		SetExtent(Parameters.mSourceSlice, Extent);
		SetExtent(Parameters.mDestinationSlice, Extent);
		Parameters.mbWholeSubresource = IsWholeSubresource(*Destination, Parameters.mDestinationSlice);
		return Context.Texture(Parameters.mDestination, "Destination", *Destination);
	}

	FArdaDependencyNodeDesc FArdaMemoryCopyTextureNode::Describe(const FArdaParameters& Parameters, const FArdaState&)
	{
		FArdaDependencyNodeDesc Description;
		Description.mAccesses = {TextureAccess(Parameters.mSource,
		                             Parameters.mSourceSlice,
		                             EArdaDependencyAccess::Read,
		                             EArdaRHIResourceState::CopySource),
		    TextureAccess(Parameters.mDestination,
		        Parameters.mDestinationSlice,
		        Parameters.mbWholeSubresource ? EArdaDependencyAccess::Write : EArdaDependencyAccess::ReadWrite,
		        EArdaRHIResourceState::CopyDest)};
		return Description;
	}

	FArdaRHIStatus FArdaMemoryCopyTextureNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return Context.GetCommands().CopyTexture(*Context.GetTexture(Parameters.mDestination),
		    Parameters.mDestinationSlice,
		    *Context.GetTexture(Parameters.mSource),
		    Parameters.mSourceSlice);
	}

	FArdaDependencyNodeMetadata FArdaMemoryClearTextureNode::GetMetadata()
	{
		return {"arda.memory.clear-texture", 1};
	}

	FArdaRHIStatus FArdaMemoryClearTextureNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		const auto* Destination = FindTexture(Context, Parameters.mDestination);
		if (!Destination)
		{
			return Invalid("Texture clear requires a destination texture from this graph.");
		}
		const auto& Format = GetArdaRHIFormatInfo(Destination->mFormat);
		if (Format.mbDepth || Format.mbStencil || Format.mbInteger || Format.mBlockWidth != 1 ||
		    !HasAnyFlags(Destination->mUsage,
		        EArdaRHITextureUsage::RenderTarget | EArdaRHITextureUsage::AutoDeduction) ||
		    HasAnyFlags(Destination->mUsage, EArdaRHITextureUsage::Typeless))
		{
			return Invalid("Color clear requires a typed noninteger color render-target texture.");
		}
		auto& Range = Parameters.mRange;
		if (!ResolveCount(Range.mBaseMipLevel, Range.mMipLevelCount, Destination->mMipLevels) ||
		    !ResolveCount(Range.mBaseArraySlice, Range.mArraySliceCount, Destination->mArraySize) ||
		    !ResolveCount(Range.mBasePlane, Range.mPlaneCount, 1))
		{
			return Invalid("Texture clear subresource range is empty or out of bounds.");
		}
		return Context.Texture(Parameters.mDestination, "Destination", *Destination);
	}

	FArdaDependencyNodeDesc FArdaMemoryClearTextureNode::Describe(const FArdaParameters& Parameters, const FArdaState&)
	{
		FArdaDependencyNodeDesc Description;
		Description.mAccesses = {{Parameters.mDestination,
		    EArdaDependencyAccess::Write,
		    EArdaRHIResourceState::RenderTarget,
		    {},
		    Parameters.mRange}};
		return Description;
	}

	FArdaRHIStatus FArdaMemoryClearTextureNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return Context.GetCommands().ClearTexture(*Context.GetTexture(Parameters.mDestination),
		    Parameters.mRange,
		    Parameters.mColor);
	}

	FArdaDependencyNodeMetadata FArdaMemoryCopyAccelerationStructureNode::GetMetadata()
	{
		return {"arda.memory.copy-acceleration-structure", 1};
	}

	FArdaDependencyNodeRequirements FArdaMemoryCopyAccelerationStructureNode::GetRequirements(const FArdaParameters&)
	{
		FArdaDependencyNodeRequirements Requirements;
		Requirements.mFeatures.Require("ray-tracing.acceleration-structure");
		return Requirements;
	}

	FArdaRHIStatus FArdaMemoryCopyAccelerationStructureNode::DeclareResources(FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		return ValidateAccelerationStructures(Context, Parameters.mSource, Parameters.mDestination);
	}

	FArdaRHIStatus FArdaMemoryCopyAccelerationStructureNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		return Context.GetCommands().CopyAccelStruct(*Context.GetAccelerationStructure(Parameters.mDestination),
		    *Context.GetAccelerationStructure(Parameters.mSource));
	}

	FArdaDependencyNodeMetadata FArdaMemoryCompactAccelerationStructureNode::GetMetadata()
	{
		return {"arda.memory.compact-acceleration-structure", 1};
	}

	FArdaDependencyNodeRequirements FArdaMemoryCompactAccelerationStructureNode::GetRequirements(const FArdaParameters&)
	{
		FArdaDependencyNodeRequirements Requirements;
		Requirements.mFeatures.Require("ray-tracing.acceleration-structure");
		Requirements.mFeatures.Require("ray-tracing.acceleration-structure-compaction");
		return Requirements;
	}

	FArdaRHIStatus FArdaMemoryCompactAccelerationStructureNode::DeclareResources(
	    FArdaDependencyResourceContext& Context,
	    FArdaParameters& Parameters)
	{
		if (auto Status = ValidateAccelerationStructures(Context, Parameters.mSource, Parameters.mDestination); !Status)
		{
			return Status;
		}
		const auto& Source = *Context.Find(Parameters.mSource);
		const auto& Destination = *Context.Find(Parameters.mDestination);
		if (!HasAnyFlags(Source.mAccelerationStructure.mBuildFlags, EArdaRHIAccelStructBuildFlags::AllowCompaction) ||
		    !Destination.mAccelerationStructure.mResultSizeOverride)
		{
			return Invalid(
			    "Compaction requires AllowCompaction and a destination with an explicit compact result size.");
		}
		if (Source.mExternalAccelerationStructure &&
		    Source.mExternalAccelerationStructure->GetBuildState() == EArdaRHIAccelStructBuildState::Unbuilt)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Compaction requires a previously submitted source build and completed-size query.");
		}
		return {};
	}

	FArdaRHIStatus FArdaMemoryCompactAccelerationStructureNode::Record(FArdaDependencyExecutionContext& Context,
	    const FArdaParameters& Parameters,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		const auto Source = Context.GetAccelerationStructure(Parameters.mSource);
		const auto Destination = Context.GetAccelerationStructure(Parameters.mDestination);
		const auto Size = Context.GetDevice()->GetAccelStructCompactedSize(Source);
		if (!Size)
		{
			return Size.mStatus;
		}
		if (Destination->GetDesc().mResultSizeOverride < Size.mValue)
		{
			return Invalid("Acceleration-structure compaction destination is smaller than the queried compact size.");
		}
		return Context.GetCommands().CompactAccelStruct(*Destination, *Source);
	}

	FArdaRHIStatus InitializeArdaMemoryTextureNodes(FArdaNodeRegistry& Registry)
	{
		return RegisterNodes<FArdaMemoryUploadTextureNode,
		    FArdaMemoryReadbackTextureNode,
		    FArdaMemoryCopyTextureNode,
		    FArdaMemoryClearTextureNode>(Registry);
	}

	FArdaRHIStatus RegisterArdaMemoryTextureNodes()
	{
		return InitializeArdaMemoryTextureNodes(FArdaNodeRegistry::Get());
	}

	FArdaRHIStatus InitializeArdaMemoryAccelerationStructureNodes(FArdaNodeRegistry& Registry)
	{
		return RegisterNodes<FArdaMemoryCopyAccelerationStructureNode, FArdaMemoryCompactAccelerationStructureNode>(
		    Registry);
	}

	FArdaRHIStatus RegisterArdaMemoryAccelerationStructureNodes()
	{
		return InitializeArdaMemoryAccelerationStructureNodes(FArdaNodeRegistry::Get());
	}

	FArdaRHIStatus InitializeArdaMemoryNodes(FArdaNodeRegistry& Registry)
	{
		if (auto Status = RegisterNodes<FArdaMemoryUploadBufferNode,
		        FArdaMemoryCopyBufferNode,
		        FArdaMemoryReadbackBufferNode,
		        FArdaMemoryClearBufferNode>(Registry);
		    !Status)
		{
			return Status;
		}
		if (auto Status = InitializeArdaMemoryTextureNodes(Registry); !Status)
		{
			return Status;
		}
		return InitializeArdaMemoryAccelerationStructureNodes(Registry);
	}

	FArdaRHIStatus RegisterArdaMemoryNodes()
	{
		return InitializeArdaMemoryNodes(FArdaNodeRegistry::Get());
	}
}

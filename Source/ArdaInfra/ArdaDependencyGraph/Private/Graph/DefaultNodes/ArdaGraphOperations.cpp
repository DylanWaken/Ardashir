#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "Graph/DefaultNodes/ArdaDependencyGraphNodes.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/Node/ArdaGraphAccess.h"
#include "Graph/Resources/ArdaGraphResourceValidation.h"
#include "RHI/Scheduling/ArdaRHIResourceCopies.h"
#include <EASTL/utility.h>

namespace arda
{
	namespace
	{
		template <class ResultType, class CreateFn, class UseFn>
		ResultType RecordResource(FArdaGraphEdit& Edit, CreateFn&& Create, UseFn&& Use)
		{
			if (!Edit.CanRecord())
			{
				return {};
			}
			auto Result = Create(FArdaGraphAccess::GetGraph(Edit));
			Edit.ReportError(Result.mStatus);
			return Result ? Use(Result.mValue) : ResultType{};
		}

		bool ValidateLifetime(FArdaGraphEdit& Edit, EArdaGraphResourceLifetime Lifetime)
		{
			if (Lifetime != EArdaGraphResourceLifetime::Transient && Lifetime != EArdaGraphResourceLifetime::Persistent)
			{
				Edit.ReportError(GraphInvalid("Invalid graph resource lifetime."));
				return false;
			}
			return true;
		}

		template <class ResourceType, class ImportType, class UseType>
		auto BindVersionedResource(FArdaGraphEdit& Edit,
		    const TArdaRHIRef<ResourceType>& Resource,
		    eastl::string Name,
		    uint64_t Revision,
		    EArdaGraphExternalResourceKind Kind,
		    ImportType&& Import,
		    UseType&& Use)
		{
			using FArdaResult = decltype(Use(FArdaDependencyResourceHandle{}));
			if (!Edit.CanRecord())
			{
				return FArdaResult{};
			}
			if (!Resource || Name.empty())
			{
				Edit.ReportError(GraphInvalid("Versioned imports require non-null storage and a nonempty name."));
				return FArdaResult{};
			}
			auto Handle = FArdaGraphAccess::FindPhysicalResource(FArdaGraphAccess::GetGraph(Edit),
			    GetArdaGraphPhysicalIdentity(Resource),
			    Kind);
			const auto Named = Edit.GetGraph().FindResource(Name);
			if (Named && Named != Handle)
			{
				Edit.ReportError(GraphInvalid("A versioned import name already identifies different storage."));
				return FArdaResult{};
			}
			if (!Handle)
			{
				auto Imported = Import(eastl::move(Name));
				Edit.ReportError(Imported.mStatus);
				if (!Imported)
				{
					return FArdaResult{};
				}
				Handle = Imported.mValue;
			}
			Edit.SetResourceRevision(Handle, Revision);
			return Edit.GetStatus() ? Use(Handle) : FArdaResult{};
		}

		bool ResolveBufferLayout(FArdaGraphEdit& Edit,
		    FArdaGraphTexture Texture,
		    const FArdaRHITextureSlice& Slice,
		    FArdaRHITextureBufferLayout& Layout)
		{
			if (Layout.mRowPitch)
			{
				return true;
			}
			const auto* Description = Edit.GetGraph().FindResource(Texture.GetHandle());
			const auto Footprint =
			    GetArdaRHITextureBufferFootprint(ArdaGraphShapeDescription(Description->mTexture), Slice);
			Edit.ReportError(Footprint.mStatus);
			if (!Footprint)
			{
				return false;
			}
			Layout.mRowPitch = Footprint.mValue.mLayout.mRowPitch;
			return true;
		}
	}

	FArdaGraphBuffer AllocateBuffer(FArdaGraphEdit& Edit,
	    const FArdaRHIBufferDesc& Description,
	    eastl::string Name,
	    EArdaGraphResourceLifetime Lifetime)
	{
		return RecordResource<FArdaGraphBuffer>(
		    Edit,
		    [&](auto& Graph) -> TArdaRHIResult<FArdaDependencyResourceHandle>
		    {
			    if (!ValidateLifetime(Edit, Lifetime))
			    {
				    return {{}, Edit.GetStatus()};
			    }
			    FArdaDependencyResourceDesc Desc;
			    Desc.mName = FArdaGraphAccess::ResolveResourceName(Edit, "buffer", eastl::move(Name));
			    Desc.mBuffer = Description;
			    Desc.mbPersistent = Lifetime == EArdaGraphResourceLifetime::Persistent;
			    return FArdaGraphAccess::CreateResource(Graph, eastl::move(Desc));
		    },
		    [&](auto H)
		    {
			    return Edit.UseBuffer(H);
		    });
	}

	FArdaGraphTexture AllocateTexture(FArdaGraphEdit& Edit,
	    const FArdaRHITextureDesc& Description,
	    eastl::string Name,
	    EArdaGraphResourceLifetime Lifetime)
	{
		return RecordResource<FArdaGraphTexture>(
		    Edit,
		    [&](auto& Graph) -> TArdaRHIResult<FArdaDependencyResourceHandle>
		    {
			    if (!ValidateLifetime(Edit, Lifetime))
			    {
				    return {{}, Edit.GetStatus()};
			    }
			    FArdaDependencyResourceDesc Desc;
			    Desc.mName = FArdaGraphAccess::ResolveResourceName(Edit, "texture", eastl::move(Name));
			    Desc.mbTexture = true;
			    Desc.mTexture = Description;
			    Desc.mbPersistent = Lifetime == EArdaGraphResourceLifetime::Persistent;
			    return FArdaGraphAccess::CreateResource(Graph, eastl::move(Desc));
		    },
		    [&](auto H)
		    {
			    return Edit.UseTexture(H);
		    });
	}

	FArdaGraphBuffer AllocateInitializedBuffer(FArdaGraphEdit& Edit,
	    const FArdaRHIBufferDesc& Description,
	    eastl::vector<uint8_t> Bytes,
	    eastl::string Name)
	{
		return RecordResource<FArdaGraphBuffer>(
		    Edit,
		    [&](auto& Graph) -> TArdaRHIResult<FArdaDependencyResourceHandle>
		    {
			    if (Bytes.empty())
			    {
				    return {{}, GraphInvalid("Initialized buffers require a nonempty byte prefix.")};
			    }
			    FArdaDependencyResourceDesc Desc;
			    Desc.mName = FArdaGraphAccess::ResolveResourceName(Edit, "buffer", eastl::move(Name));
			    Desc.mBuffer = Description;
			    Desc.mbPersistent = true;
			    Desc.mBufferInitializer = FArdaGraphBufferInitializer(eastl::move(Bytes));
			    return FArdaGraphAccess::CreateResource(Graph, eastl::move(Desc));
		    },
		    [&](auto H)
		    {
			    return Edit.UseBuffer(H);
		    });
	}

	FArdaGraphBuffer BindBuffer(FArdaGraphEdit& Edit, FArdaRHIBufferRef Buffer, eastl::string Name)
	{
		return RecordResource<FArdaGraphBuffer>(
		    Edit,
		    [&](auto& Graph)
		    {
			    return FArdaGraphAccess::ImportBuffer(Graph, eastl::move(Name), eastl::move(Buffer));
		    },
		    [&](auto H)
		    {
			    return Edit.UseBuffer(H);
		    });
	}

	FArdaGraphBuffer DeclareExternalBuffer(FArdaGraphEdit& Edit, const FArdaRHIBufferDesc& Expected, eastl::string Name)
	{
		return RecordResource<FArdaGraphBuffer>(
		    Edit,
		    [&](auto& Graph)
		    {
			    FArdaDependencyResourceDesc Desc;
			    Desc.mName = eastl::move(Name);
			    Desc.mBuffer = Expected;
			    Desc.mExternalKind = EArdaGraphExternalResourceKind::Buffer;
			    return FArdaGraphAccess::CreateResource(Graph, eastl::move(Desc));
		    },
		    [&](auto H)
		    {
			    return Edit.UseBuffer(H);
		    });
	}

	FArdaGraphTexture DeclareExternalTexture(FArdaGraphEdit& Edit,
	    const FArdaRHITextureDesc& Expected,
	    eastl::string Name)
	{
		return RecordResource<FArdaGraphTexture>(
		    Edit,
		    [&](auto& Graph)
		    {
			    FArdaDependencyResourceDesc Desc;
			    Desc.mName = eastl::move(Name);
			    Desc.mTexture = Expected;
			    Desc.mbTexture = true;
			    Desc.mExternalKind = EArdaGraphExternalResourceKind::Texture;
			    return FArdaGraphAccess::CreateResource(Graph, eastl::move(Desc));
		    },
		    [&](auto H)
		    {
			    return Edit.UseTexture(H);
		    });
	}

	FArdaGraphAccelerationStructure DeclareExternalAccelerationStructure(FArdaGraphEdit& Edit,
	    const FArdaRHIAccelStructDesc& Expected,
	    eastl::string Name)
	{
		return RecordResource<FArdaGraphAccelerationStructure>(
		    Edit,
		    [&](auto& Graph)
		    {
			    FArdaDependencyResourceDesc Desc;
			    Desc.mName = eastl::move(Name);
			    Desc.mAccelerationStructure = ArdaGraphAccelerationStructureShape(Expected);
			    Desc.mExternalKind = EArdaGraphExternalResourceKind::AccelerationStructure;
			    return FArdaGraphAccess::CreateResource(Graph, eastl::move(Desc));
		    },
		    [&](auto H)
		    {
			    return Edit.UseAccelerationStructure(H);
		    });
	}

	FArdaGraphTexture BindTexture(FArdaGraphEdit& Edit, FArdaRHITextureRef Texture, eastl::string Name)
	{
		return RecordResource<FArdaGraphTexture>(
		    Edit,
		    [&](auto& Graph)
		    {
			    return FArdaGraphAccess::ImportTexture(Graph, eastl::move(Name), eastl::move(Texture));
		    },
		    [&](auto H)
		    {
			    return Edit.UseTexture(H);
		    });
	}

	FArdaGraphAccelerationStructure BindAccelerationStructure(FArdaGraphEdit& Edit,
	    FArdaRHIAccelStructRef AccelerationStructure,
	    eastl::string Name)
	{
		return RecordResource<FArdaGraphAccelerationStructure>(
		    Edit,
		    [&](auto& Graph)
		    {
			    return FArdaGraphAccess::ImportAccelerationStructure(Graph,
			        eastl::move(Name),
			        eastl::move(AccelerationStructure));
		    },
		    [&](auto H)
		    {
			    return Edit.UseAccelerationStructure(H);
		    });
	}

	FArdaGraphBuffer BindBuffer(FArdaGraphEdit& Edit, FArdaRHIBufferRef Buffer, eastl::string Name, uint64_t Revision)
	{
		return BindVersionedResource(
		    Edit,
		    Buffer,
		    eastl::move(Name),
		    Revision,
		    EArdaGraphExternalResourceKind::Buffer,
		    [&](eastl::string Slot)
		    {
			    return FArdaGraphAccess::ImportBuffer(FArdaGraphAccess::GetGraph(Edit), eastl::move(Slot), Buffer);
		    },
		    [&](FArdaDependencyResourceHandle Handle)
		    {
			    return Edit.UseBuffer(Handle);
		    });
	}

	FArdaGraphTexture BindTexture(FArdaGraphEdit& Edit,
	    FArdaRHITextureRef Texture,
	    eastl::string Name,
	    uint64_t Revision)
	{
		return BindVersionedResource(
		    Edit,
		    Texture,
		    eastl::move(Name),
		    Revision,
		    EArdaGraphExternalResourceKind::Texture,
		    [&](eastl::string Slot)
		    {
			    return FArdaGraphAccess::ImportTexture(FArdaGraphAccess::GetGraph(Edit), eastl::move(Slot), Texture);
		    },
		    [&](FArdaDependencyResourceHandle Handle)
		    {
			    return Edit.UseTexture(Handle);
		    });
	}

	FArdaGraphAccelerationStructure BindAccelerationStructure(FArdaGraphEdit& Edit,
	    FArdaRHIAccelStructRef Structure,
	    eastl::string Name,
	    uint64_t Revision)
	{
		return BindVersionedResource(
		    Edit,
		    Structure,
		    eastl::move(Name),
		    Revision,
		    EArdaGraphExternalResourceKind::AccelerationStructure,
		    [&](eastl::string Slot)
		    {
			    return FArdaGraphAccess::ImportAccelerationStructure(FArdaGraphAccess::GetGraph(Edit),
			        eastl::move(Slot),
			        Structure);
		    },
		    [&](FArdaDependencyResourceHandle Handle)
		    {
			    return Edit.UseAccelerationStructure(Handle);
		    });
	}

	FArdaGraphBuffer Upload(FArdaGraphEdit& Edit,
	    FArdaGraphBuffer Destination,
	    eastl::vector<uint8_t> Bytes,
	    uint64_t DestinationOffset)
	{
		if (!Edit.CanRecord() || !Edit.UseBuffer(Destination.GetHandle()))
		{
			return {};
		}
		UploadBuffer(Edit, {Destination.GetHandle(), eastl::move(Bytes), DestinationOffset});
		return Edit.GetStatus() ? Destination : FArdaGraphBuffer{};
	}

	FArdaGraphTexture Upload(FArdaGraphEdit& Edit,
	    FArdaGraphTexture Destination,
	    eastl::vector<uint8_t> Bytes,
	    FArdaRHITextureSlice Slice)
	{
		if (!Edit.CanRecord() || !Edit.UseTexture(Destination.GetHandle()))
		{
			return {};
		}
		UploadTexture(Edit, {Destination.GetHandle(), eastl::move(Bytes), Slice});
		return Edit.GetStatus() ? Destination : FArdaGraphTexture{};
	}

	FArdaGraphBuffer CopyTo(FArdaGraphEdit& Edit,
	    FArdaGraphBuffer Source,
	    FArdaGraphBuffer Destination,
	    uint64_t ByteSize,
	    uint64_t SourceOffset,
	    uint64_t DestinationOffset)
	{
		if (!Edit.CanRecord() || !Edit.UseBuffer(Source.GetHandle()) || !Edit.UseBuffer(Destination.GetHandle()))
		{
			return {};
		}
		CopyBuffer(Edit, {Source.GetHandle(), Destination.GetHandle(), ByteSize, SourceOffset, DestinationOffset});
		return Edit.GetStatus() ? Destination : FArdaGraphBuffer{};
	}

	FArdaGraphTexture CopyTo(FArdaGraphEdit& Edit,
	    FArdaGraphTexture Source,
	    FArdaGraphTexture Destination,
	    FArdaRHITextureSlice SourceSlice,
	    FArdaRHITextureSlice DestinationSlice)
	{
		if (!Edit.CanRecord() || !Edit.UseTexture(Source.GetHandle()) || !Edit.UseTexture(Destination.GetHandle()))
		{
			return {};
		}
		CopyTexture(Edit, {Source.GetHandle(), Destination.GetHandle(), SourceSlice, DestinationSlice});
		return Edit.GetStatus() ? Destination : FArdaGraphTexture{};
	}

	FArdaGraphTexture CopyTo(FArdaGraphEdit& Edit,
	    FArdaGraphBuffer Source,
	    FArdaGraphTexture Destination,
	    FArdaRHITextureSlice DestinationSlice,
	    FArdaRHITextureBufferLayout SourceLayout)
	{
		if (!Edit.CanRecord() || !Edit.UseBuffer(Source.GetHandle()) || !Edit.UseTexture(Destination.GetHandle()) ||
		    !ResolveBufferLayout(Edit, Destination, DestinationSlice, SourceLayout))
		{
			return {};
		}
		BufferToTexture(Edit, {Destination.GetHandle(), DestinationSlice, Source.GetHandle(), SourceLayout});
		return Edit.GetStatus() ? Destination : FArdaGraphTexture{};
	}

	FArdaGraphBuffer CopyTo(FArdaGraphEdit& Edit,
	    FArdaGraphTexture Source,
	    FArdaGraphBuffer Destination,
	    FArdaRHITextureSlice SourceSlice,
	    FArdaRHITextureBufferLayout DestinationLayout)
	{
		if (!Edit.CanRecord() || !Edit.UseTexture(Source.GetHandle()) || !Edit.UseBuffer(Destination.GetHandle()) ||
		    !ResolveBufferLayout(Edit, Source, SourceSlice, DestinationLayout))
		{
			return {};
		}
		TextureToBuffer(Edit, {Source.GetHandle(), SourceSlice, Destination.GetHandle(), DestinationLayout});
		return Edit.GetStatus() ? Destination : FArdaGraphBuffer{};
	}

	FArdaGraphAccelerationStructure CopyTo(FArdaGraphEdit& Edit,
	    FArdaGraphAccelerationStructure Source,
	    FArdaGraphAccelerationStructure Destination)
	{
		if (!Edit.CanRecord() || !Edit.UseAccelerationStructure(Source.GetHandle()) ||
		    !Edit.UseAccelerationStructure(Destination.GetHandle()))
		{
			return {};
		}
		CopyAccelerationStructure(Edit, {Source, Destination});
		return Edit.GetStatus() ? Destination : FArdaGraphAccelerationStructure{};
	}

	FArdaGraphBuffer Clear(FArdaGraphEdit& Edit, FArdaGraphBuffer Destination, uint32_t Value)
	{
		if (!Edit.CanRecord() || !Edit.UseBuffer(Destination.GetHandle()))
		{
			return {};
		}
		ClearBuffer(Edit, {Destination, Value});
		return Edit.GetStatus() ? Destination : FArdaGraphBuffer{};
	}

	FArdaGraphTexture Clear(FArdaGraphEdit& Edit,
	    FArdaGraphTexture Destination,
	    FArdaRHIColor Color,
	    FArdaRHITextureSubresourceRange Range)
	{
		if (!Edit.CanRecord() || !Edit.UseTexture(Destination.GetHandle()))
		{
			return {};
		}
		ClearTexture(Edit, {Destination.GetHandle(), Color, Range});
		return Edit.GetStatus() ? Destination : FArdaGraphTexture{};
	}

	FArdaGraphBuffer Clone(FArdaGraphEdit& Edit, FArdaGraphBuffer Source)
	{
		if (!Edit.CanRecord() || !Edit.UseBuffer(Source.GetHandle()))
		{
			return {};
		}
		FArdaMemoryCopyBufferParameters Parameters;
		Parameters.mSource = Source.GetHandle();
		return CopyBuffer(Edit, eastl::move(Parameters)).GetBuffer();
	}

	eastl::shared_ptr<eastl::vector<uint8_t>> Readback(FArdaGraphEdit& Edit,
	    FArdaGraphBuffer Source,
	    uint64_t SourceOffset,
	    uint64_t ByteSize)
	{
		if (!Edit.CanRecord() || !Edit.UseBuffer(Source.GetHandle()))
		{
			return {};
		}
		auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
		ReadbackBuffer(Edit, {Source.GetHandle(), Bytes, SourceOffset, ByteSize});
		return Edit.GetStatus() ? Bytes : eastl::shared_ptr<eastl::vector<uint8_t>>{};
	}

	eastl::shared_ptr<eastl::vector<uint8_t>> Readback(FArdaGraphEdit& Edit,
	    FArdaGraphTexture Source,
	    FArdaRHITextureSlice Slice)
	{
		if (!Edit.CanRecord() || !Edit.UseTexture(Source.GetHandle()))
		{
			return {};
		}
		auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
		ReadbackTexture(Edit, {Source.GetHandle(), Bytes, Slice});
		return Edit.GetStatus() ? Bytes : eastl::shared_ptr<eastl::vector<uint8_t>>{};
	}
}

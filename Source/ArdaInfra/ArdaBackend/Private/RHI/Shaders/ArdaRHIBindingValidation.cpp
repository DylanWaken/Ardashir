#include "RHI/Config/ArdaRHIValidation.h"
#include "RHI/Pipelines/ArdaRHIPipelineImpl.h"
#include "RHI/Resources/ArdaHash.h"
#include "RHI/Resources/ArdaRHIAccelerationImpl.h"
#include "RHI/Resources/ArdaRHIFormat.h"
#include "RHI/Resources/ArdaRHITextureBufferImpl.h"
#include "RHI/Shaders/ArdaRHIBindingLayout.h"
#include "RHI/Shaders/ArdaRHIBindingValidation.h"
#include "RHI/Shaders/ArdaRHIInputLayout.h"
#include "RHI/Shaders/ArdaRHIShader.h"
#include "RHI/Shaders/ArdaRHIShaderImpl.h"

namespace arda
{
	size_t HashValue(const FArdaRHIBindingLayoutDesc& V) noexcept
	{
		size_t H = 0;
		ArdaHashCombine(H, static_cast<uint16_t>(V.mVisibility));
		ArdaHashCombine(H, V.mRegisterSpace);
		ArdaHashCombine(H, V.mbRegisterSpaceIsDescriptorSet);
		ArdaHashCombine(H, V.mItems.size());
		for (const auto& I : V.mItems)
		{
			ArdaHashCombine(H, I.mSlot);
			ArdaHashCombine(H, I.mArraySize);
			ArdaHashCombine(H, static_cast<uint8_t>(I.mType));
		}
		return H;
	}

	FArdaRHIStatus Validate(const FArdaRHIBindingLayoutDesc& V) noexcept
	{
		if (V.mVisibility == EArdaRHIShaderStage::None || V.mItems.empty())
		{
			return detail::Invalid("Binding layout visibility and items are required.");
		}
		for (size_t I = 0; I < V.mItems.size(); ++I)
		{
			if (V.mItems[I].mArraySize == 0 || V.mItems[I].mArraySize > 65535)
			{
				return detail::Invalid("Binding array size must be between 1 and 65535.");
			}
			for (size_t J = I + 1; J < V.mItems.size(); ++J)
			{
				if (V.mItems[I].mSlot == V.mItems[J].mSlot && V.mItems[I].mType == V.mItems[J].mType)
				{
					return detail::Invalid("Binding layout contains a duplicate slot and type.");
				}
			}
		}
		return {};
	}

	size_t HashValue(const FArdaRHIVertexAttributeDesc& V) noexcept
	{
		size_t H = 0;
		ArdaHashString(H, V.mSemanticName);
		ArdaHashCombine(H, static_cast<uint8_t>(V.mFormat));
		ArdaHashCombine(H, V.mArraySize);
		ArdaHashCombine(H, V.mBufferIndex);
		ArdaHashCombine(H, V.mOffset);
		ArdaHashCombine(H, V.mElementStride);
		ArdaHashCombine(H, V.mbInstanced);
		return H;
	}

	size_t HashValue(const FArdaRHIInputLayoutDesc& V) noexcept
	{
		size_t H = 0;
		ArdaHashCombine(H, V.mAttributes.size());
		for (const auto& A : V.mAttributes)
		{
			ArdaHashCombine(H, HashValue(A));
		}
		return H;
	}

	FArdaRHIStatus Validate(const FArdaRHIVertexAttributeDesc& V) noexcept
	{
		if (V.mSemanticName.empty() || !IsArdaRHIFormatKnown(V.mFormat) || V.mArraySize == 0 || V.mElementStride == 0)
		{
			return detail::Invalid("Vertex attributes require a semantic, format, array size, and stride.");
		}
		const uint32_t ElementSize = GetArdaRHIFormatElementSize(V.mFormat);
		const uint32_t Alignment = GetArdaRHIVertexFormatAlignment(V.mFormat);
		if (!Alignment)
		{
			return detail::Invalid("Vertex attributes require an uncompressed color format.");
		}
		if (V.mOffset % Alignment || V.mElementStride % Alignment)
		{
			return detail::Invalid("Vertex attribute offset and stride must align to the format component size.");
		}
		const uint64_t ByteSize = uint64_t(ElementSize) * V.mArraySize;
		if (V.mOffset > V.mElementStride || ByteSize > V.mElementStride - V.mOffset)
		{
			return detail::Invalid("Vertex attribute elements must fit within their declared stride.");
		}
		return {};
	}

	FArdaRHIStatus Validate(const FArdaRHIInputLayoutDesc& V)
	{
		if (V.mAttributes.empty())
		{
			return detail::Invalid("Input layout requires attributes.");
		}
		for (const auto& A : V.mAttributes)
		{
			if (auto S = Validate(A); !S)
			{
				return S;
			}
			for (const auto& B : V.mAttributes)
			{
				if (A.mBufferIndex == B.mBufferIndex &&
				    (A.mElementStride != B.mElementStride || A.mbInstanced != B.mbInstanced))
				{
					return detail::Invalid(
					    "Attributes sharing a vertex binding must agree on stride and instance rate.");
				}
			}
		}
		return {};
	}
}

namespace arda::detail
{
	FArdaRHIStatus ResolveBindingItem(const FArdaRHIBindingLayoutDesc& Layout,
	    FArdaRHIBindingItem& Item,
	    const FArdaRHIDeviceLimits& Limits)
	{
		// Validate the descriptor address before either provider writes native descriptor storage.
		const auto Declared = eastl::find_if(Layout.mItems.begin(),
		    Layout.mItems.end(),
		    [&Item](const FArdaRHIBindingLayoutItem& Candidate)
		    {
			    return Candidate.mSlot == Item.mSlot && Candidate.mType == Item.mType;
		    });
		if (Declared == Layout.mItems.end() || Item.mType == EArdaRHIBindingType::PushConstants ||
		    Item.mArrayElement >= Declared->mArraySize)
		{
			return Invalid("Binding item is undeclared or its array element exceeds the layout.");
		}

		// Typed views own the descriptor; inline data can confirm it but cannot replace its range or access kind.
		IArdaRHIResource* Resource = Item.mResource.Get();
		const FArdaRHIViewDesc* RetainedView = nullptr;
		if (const auto* View = Cast<FArdaShaderResourceView>(Resource))
		{
			if (Item.mType != EArdaRHIBindingType::TextureSRV && Item.mType != EArdaRHIBindingType::TypedBufferSRV &&
			    Item.mType != EArdaRHIBindingType::StructuredBufferSRV &&
			    Item.mType != EArdaRHIBindingType::RawBufferSRV)
			{
				return Invalid("A shader-resource view requires an SRV binding type.");
			}
			RetainedView = &View->mDesc;
			Resource = View->mResource.Get();
		}
		else if (const auto* View = Cast<FArdaUnorderedAccessView>(Resource))
		{
			if (Item.mType != EArdaRHIBindingType::TextureUAV && Item.mType != EArdaRHIBindingType::TypedBufferUAV &&
			    Item.mType != EArdaRHIBindingType::StructuredBufferUAV &&
			    Item.mType != EArdaRHIBindingType::RawBufferUAV)
			{
				return Invalid("An unordered-access view requires a UAV binding type.");
			}
			RetainedView = &View->mDesc;
			Resource = View->mResource.Get();
		}
		if (RetainedView)
		{
			if (!(Item.mView == FArdaRHIViewDesc{}) && !(Item.mView == *RetainedView))
			{
				return Invalid("An inline binding view conflicts with its retained resource view.");
			}
			Item.mView = *RetainedView;
		}

		// Validate the effective descriptor against its underlying native storage before either provider sees it.
		bool Matches = false;
		switch (Item.mType)
		{
		case EArdaRHIBindingType::TextureSRV:
		case EArdaRHIBindingType::TextureUAV:
			Matches = Cast<FArdaTexture>(Resource) != nullptr;
			break;
		case EArdaRHIBindingType::TypedBufferSRV:
		case EArdaRHIBindingType::TypedBufferUAV:
		case EArdaRHIBindingType::StructuredBufferSRV:
		case EArdaRHIBindingType::StructuredBufferUAV:
		case EArdaRHIBindingType::RawBufferSRV:
		case EArdaRHIBindingType::RawBufferUAV:
		case EArdaRHIBindingType::ConstantBuffer:
		case EArdaRHIBindingType::VolatileConstantBuffer:
			Matches = Cast<FArdaBuffer>(Resource) != nullptr;
			break;
		case EArdaRHIBindingType::Sampler:
			Matches = Cast<FArdaSampler>(Resource) != nullptr;
			break;
		case EArdaRHIBindingType::RayTracingAccelStruct:
			Matches = Cast<FArdaAccelStruct>(Resource) != nullptr;
			break;
		case EArdaRHIBindingType::SamplerFeedbackTextureUAV:
			Matches = Cast<FArdaSamplerFeedbackTexture>(Resource) != nullptr;
			break;
		default:
			break;
		}
		if (!Matches)
		{
			return Invalid("Binding descriptor type does not match the resource kind.");
		}

		// Do not let Resolve silently clamp invalid user ranges into different shader accesses.
		if (const auto* Buffer = Cast<FArdaBuffer>(Resource))
		{
			const auto& Range = Item.mView.mBufferRange;
			if (Range.mByteOffset >= Buffer->mDesc.mByteSize || !Range.mByteSize ||
			    (Range.mByteSize != ArdaRHIWholeBuffer &&
			        Range.mByteSize > Buffer->mDesc.mByteSize - Range.mByteOffset))
			{
				return Invalid("Binding buffer view exceeds its resource or is empty.");
			}
			const bool bUniform = Item.mType == EArdaRHIBindingType::ConstantBuffer ||
			    Item.mType == EArdaRHIBindingType::VolatileConstantBuffer;
			const bool bStorage = Item.mType == EArdaRHIBindingType::StructuredBufferSRV ||
			    Item.mType == EArdaRHIBindingType::StructuredBufferUAV ||
			    Item.mType == EArdaRHIBindingType::RawBufferSRV || Item.mType == EArdaRHIBindingType::RawBufferUAV;
			const uint64_t Size =
			    Range.mByteSize == ArdaRHIWholeBuffer ? Buffer->mDesc.mByteSize - Range.mByteOffset : Range.mByteSize;
			const uint64_t Limit = bUniform ? Limits.mMaxUniformBufferRange
			    : bStorage                  ? Limits.mMaxStorageBufferRange
			                                : 0;
			const uint64_t Alignment = bUniform ? Limits.mMinUniformBufferOffsetAlignment
			    : bStorage                      ? Limits.mMinStorageBufferOffsetAlignment
			                                    : 0;
			if ((Limit && Size > Limit) || (Alignment && Range.mByteOffset % Alignment))
			{
				return Invalid("Buffer binding exceeds the device range or offset-alignment limit.");
			}
		}
		else if (const auto* Texture = Cast<FArdaTexture>(Resource))
		{
			const auto RequiredUsage = Item.mType == EArdaRHIBindingType::TextureUAV
			    ? EArdaRHITextureUsage::UnorderedAccess
			    : EArdaRHITextureUsage::ShaderResource;
			if (!HasAnyFlags(Texture->mDesc.mUsage, RequiredUsage))
			{
				return Invalid(
				    "Texture binding requires its matching declared shader-resource or unordered-access usage.");
			}
			const auto& Range = Item.mView.mTextureRange;
			const auto Fits = [](uint32_t Base, uint32_t Count, uint32_t Limit)
			{
				return Base < Limit && Count && (Count == ArdaRHIAllSubresources || Count <= Limit - Base);
			};
			if (!Fits(Range.mBaseMipLevel, Range.mMipLevelCount, Texture->mDesc.mMipLevels) ||
			    !Fits(Range.mBaseArraySlice, Range.mArraySliceCount, Texture->mDesc.mArraySize) ||
			    !Fits(Range.mBasePlane, Range.mPlaneCount, GetArdaRHIFormatPlaneCount(Texture->mDesc.mFormat)))
			{
				return Invalid("Binding texture view exceeds its resource or is empty.");
			}
		}
		return {};
	}

	size_t PushConstantCapacity(const eastl::vector<FArdaRHIBindingLayoutRef>& Layouts)
	{
		// One portable update is broadcast to every push block, so it must fit the smallest block.
		size_t Capacity = SIZE_MAX;
		for (const auto& Layout : Layouts)
		{
			for (const auto& Item : Layout->GetDesc().mItems)
			{
				if (Item.mType == EArdaRHIBindingType::PushConstants)
				{
					Capacity = eastl::min(Capacity, size_t(Item.mArraySize));
				}
			}
		}
		return Capacity == SIZE_MAX ? 0 : Capacity;
	}
}

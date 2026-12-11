#include "RHI/Config/ArdaRHIValidation.h"
#include "RHI/Pipelines/ArdaRHIFixedFunctionStates.h"
#include "RHI/Resources/ArdaHash.h"
#include "RHI/Resources/ArdaRHIFormat.h"
#include "RHI/Resources/ArdaRHIFramebuffer.h"
#include "RHI/Resources/ArdaRHISampler.h"
#include "RHI/Resources/ArdaRHITexture.h"
#include "RHI/Resources/ArdaRHIViews.h"

#include <cmath>

namespace arda
{
	namespace
	{
		using detail::Invalid;
	}

	bool FArdaRHISamplerDesc::operator==(const FArdaRHISamplerDesc& O) const noexcept
	{
		return mBorderColor == O.mBorderColor && mMaxAnisotropy == O.mMaxAnisotropy && mMipBias == O.mMipBias &&
		    mbMinFilter == O.mbMinFilter && mbMagFilter == O.mbMagFilter && mbMipFilter == O.mbMipFilter &&
		    mAddressU == O.mAddressU && mAddressV == O.mAddressV && mAddressW == O.mAddressW &&
		    mReduction == O.mReduction;
	}

	size_t HashValue(const FArdaRHISamplerDesc& V) noexcept
	{
		size_t H = 0;
		ArdaHashCombine(H, V.mBorderColor.mR);
		ArdaHashCombine(H, V.mBorderColor.mG);
		ArdaHashCombine(H, V.mBorderColor.mB);
		ArdaHashCombine(H, V.mBorderColor.mA);
		ArdaHashCombine(H, V.mMaxAnisotropy);
		ArdaHashCombine(H, V.mMipBias);
		ArdaHashCombine(H, V.mbMinFilter);
		ArdaHashCombine(H, V.mbMagFilter);
		ArdaHashCombine(H, V.mbMipFilter);
		ArdaHashCombine(H, static_cast<uint8_t>(V.mAddressU));
		ArdaHashCombine(H, static_cast<uint8_t>(V.mAddressV));
		ArdaHashCombine(H, static_cast<uint8_t>(V.mAddressW));
		ArdaHashCombine(H, static_cast<uint8_t>(V.mReduction));
		return H;
	}

	FArdaRHIStatus Validate(const FArdaRHISamplerDesc& V) noexcept
	{
		if (!std::isfinite(V.mMaxAnisotropy) || V.mMaxAnisotropy < 1.f || !std::isfinite(V.mMipBias))
		{
			return Invalid("Sampler anisotropy and mip bias must be finite; anisotropy must be at least one.");
		}
		return {};
	}

	size_t HashValue(const FArdaRHIViewDesc& V) noexcept
	{
		size_t H = 0;
		ArdaHashCombine(H, static_cast<uint8_t>(V.mFormat));
		ArdaHashCombine(H, static_cast<uint8_t>(V.mDimension));
		ArdaHashCombine(H, HashValue(V.mTextureRange));
		ArdaHashCombine(H, HashValue(V.mBufferRange));
		return H;
	}

	FArdaRHIStatus Validate(const FArdaRHIViewDesc& V) noexcept
	{
		if (V.mTextureRange.mMipLevelCount == 0 || V.mTextureRange.mArraySliceCount == 0 ||
		    V.mBufferRange.mByteSize == 0)
		{
			return Invalid("View ranges must not be empty.");
		}
		return {};
	}

	FArdaRHIStatus ResolveArdaRHIFramebufferAttachment(const FArdaRHITextureDesc& Texture,
	    const FArdaRHIFramebufferAttachment& Attachment,
	    bool bDepthAttachment,
	    FArdaRHIFramebufferAttachment& Out) noexcept
	{
		Out = {};
		if (auto Status = Validate(Texture); !Status)
		{
			return Status;
		}
		const auto RequiredUsage =
		    bDepthAttachment ? EArdaRHITextureUsage::DepthStencil : EArdaRHITextureUsage::RenderTarget;
		const auto Format = Attachment.mFormat == EArdaRHIFormat::Unknown ? Texture.mFormat : Attachment.mFormat;
		if (!HasAnyFlags(Texture.mUsage, RequiredUsage) || !IsArdaRHITextureViewFormatCompatible(Texture, Format) ||
		    GetArdaRHIFormatInfo(Format).mbDepth != bDepthAttachment || (!bDepthAttachment && Attachment.mbReadOnly))
		{
			return Invalid("Framebuffer attachment usage, format, or read-only mode is incompatible with its slot.");
		}
		auto Range = Attachment.mSubresources;
		if (Range.mMipLevelCount == ArdaRHIAllSubresources)
		{
			Range.mMipLevelCount = 1;
		}
		const auto Fits = [](uint32_t Base, uint32_t Count, uint32_t Limit)
		{
			return Base < Limit && Count && (Count == ArdaRHIAllSubresources || Count <= Limit - Base);
		};
		const uint32_t Planes = GetArdaRHIFormatPlaneCount(Texture.mFormat);
		if (Range.mMipLevelCount != 1 || !Fits(Range.mBaseMipLevel, Range.mMipLevelCount, Texture.mMipLevels) ||
		    !Fits(Range.mBaseArraySlice, Range.mArraySliceCount, Texture.mArraySize) ||
		    !Fits(Range.mBasePlane, Range.mPlaneCount, Planes))
		{
			return Invalid("Framebuffer attachment must select one mip and nonempty in-range layers and aspects.");
		}
		Range = Range.Resolve(Texture);
		if (bDepthAttachment && Range.mBasePlane != 0)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "Stencil-only framebuffer attachments are unsupported.");
		}
		Out = Attachment;
		Out.mFormat = Format;
		Out.mSubresources = Range;
		return {};
	}

	FArdaRHIStatus Validate(const FArdaRHIFramebufferDesc& V)
	{
		if ((V.mColorAttachments.empty() && !V.mDepthAttachment.mTexture) ||
		    V.mColorAttachments.size() > ArdaRHIMaxRenderTargets)
		{
			return Invalid("Framebuffer requires attachments within the portable color-attachment limit.");
		}
		uint32_t SampleCount = 0;
		const auto ValidateTarget = [&](const FArdaRHIFramebufferTarget& Target, bool bDepthAttachment)
		{
			if (!Target.mTexture)
			{
				return Invalid("Framebuffer attachment texture is missing.");
			}
			const auto& Texture = Target.mTexture->GetDesc();
			FArdaRHIFramebufferAttachment Resolved;
			if (auto Status =
			        ResolveArdaRHIFramebufferAttachment(Texture, Target.mAttachment, bDepthAttachment, Resolved);
			    !Status)
			{
				return Status;
			}
			if (SampleCount && Texture.mSampleCount != SampleCount)
			{
				return Invalid("Framebuffer attachments must have matching sample counts.");
			}
			SampleCount = Texture.mSampleCount;
			return FArdaRHIStatus{};
		};
		for (const auto& Target : V.mColorAttachments)
		{
			if (auto Status = ValidateTarget(Target, false); !Status)
			{
				return Status;
			}
		}
		return V.mDepthAttachment.mTexture ? ValidateTarget(V.mDepthAttachment, true) : FArdaRHIStatus{};
	}
}

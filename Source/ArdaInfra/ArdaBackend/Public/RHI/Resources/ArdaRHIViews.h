/** @file ArdaRHIViews.h
 * Declares Views definitions for the RHI resources module.
 */

#pragma once

#include "RHI/Config/ArdaRHIStatus.h"
#include "RHI/Resources/ArdaRHIBuffer.h"
#include "RHI/Resources/ArdaRHIFormat.h"
#include "RHI/Resources/ArdaRHIResource.h"
#include "RHI/Resources/ArdaRHITexture.h"

#include <cstddef>

namespace arda
{
	// ================================
	// Resource view descriptions and validation
	// ================================

	/** Describes view desc. */
	struct FArdaRHIViewDesc
	{
		/** Stores the format. */
		EArdaRHIFormat mFormat = EArdaRHIFormat::Unknown;
		/** Stores the dimension. */
		EArdaRHITextureDimension mDimension = EArdaRHITextureDimension::Unknown;
		/** Stores the texture range. */
		FArdaRHITextureSubresourceRange mTextureRange;
		/** Stores the buffer range. */
		FArdaRHIBufferRange mBufferRange;

		bool operator==(const FArdaRHIViewDesc& O) const noexcept
		{
			return mFormat == O.mFormat && mDimension == O.mDimension && mTextureRange == O.mTextureRange &&
			    mBufferRange == O.mBufferRange;
		}
	};

	[[nodiscard]] size_t HashValue(const FArdaRHIViewDesc& Value) noexcept;

	[[nodiscard]] FArdaRHIStatus Validate(const FArdaRHIViewDesc& Value) noexcept;

	// ================================
	// Shader resource and unordered access views
	// ================================

	/** Interface for shader resource view. */
	class IArdaRHIShaderResourceView : public virtual IArdaRHIResource
	{
	public:
		[[nodiscard]] virtual IArdaRHIResource* GetResource() const noexcept = 0;

		[[nodiscard]] virtual const FArdaRHIViewDesc& GetDesc() const noexcept = 0;
	};

	/** Interface for unordered access view. */
	class IArdaRHIUnorderedAccessView : public virtual IArdaRHIResource
	{
	public:
		[[nodiscard]] virtual IArdaRHIResource* GetResource() const noexcept = 0;

		[[nodiscard]] virtual const FArdaRHIViewDesc& GetDesc() const noexcept = 0;
	};
}

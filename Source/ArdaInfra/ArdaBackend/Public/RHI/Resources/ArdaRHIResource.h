/** @file ArdaRHIResource.h
 * Declares Resource definitions for the RHI resources module.
 */

#pragma once

#include "RHI/Memory/ArdaRHIMemoryTypes.h"
#include "RHI/Resources/ArdaRHIFwd.h"

#include <cstdint>

namespace arda
{
	// ================================
	// RHI resource kinds
	// ================================

	/** Enumerates resource type values. */
	enum class EArdaRHIResourceType : uint8_t
	{
		Device,
		Texture,
		Buffer,
		Heap,
		StagingTexture,
		EventQuery,
		TimerQuery,
		GpuFence,
		ShaderResourceView,
		UnorderedAccessView,
		Sampler,
		Shader,
		InputLayout,
		BindingLayout,
		BindingSet,
		DescriptorTable,
		Framebuffer,
		GraphicsPipeline,
		ComputePipeline,
		MeshletPipeline,
		AccelStruct,
		RayTracingPipeline,
		ShaderTable,
		WorkGraphPipeline,
		SamplerFeedbackTexture,
		OpacityMicromap,
		CommandList,
		Count
	};

	// ================================
	// Resource identity and lifetime
	// ================================

	/** Device-affine intrusive lifetime shared by storage, views, pipelines and command objects.
     * Retained references preserve CPU object lifetime; submitted work additionally retains its
     * native dependencies until the owning queue completes. Resource kind is not a capability.
     */
	class IArdaRHIResource
	{
	public:
		/** Performs the add operation. */
		virtual void AddRef() noexcept = 0;

		/** Performs the release operation. */
		virtual void Release() noexcept = 0;

		[[nodiscard]] virtual EArdaRHIResourceType GetResourceType() const noexcept = 0;

		[[nodiscard]] virtual const char* GetDebugName() const noexcept = 0;

		/** Non-RTTI downcasts to buffer/texture interfaces for bUseRTTI=false host modules. */
		[[nodiscard]] virtual IArdaRHIBuffer* AsBuffer() noexcept
		{
			return nullptr;
		}

		[[nodiscard]] virtual const IArdaRHIBuffer* AsBuffer() const noexcept
		{
			return nullptr;
		}

		[[nodiscard]] virtual IArdaRHITexture* AsTexture() noexcept
		{
			return nullptr;
		}

		[[nodiscard]] virtual const IArdaRHITexture* AsTexture() const noexcept
		{
			return nullptr;
		}

		/** Allocation metadata without GPU work or allocation; unknown is not a zero-byte allocation. */
		[[nodiscard]] virtual FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept
		{
			return {};
		}

		/** Query an optional backend or provider extension interface by its stable string ID. */
		[[nodiscard]] virtual void* QueryExtension(const char* ExtensionId) noexcept
		{
			(void)ExtensionId;
			return nullptr;
		}

		/** Query a read-only backend or provider extension interface by its stable string ID. */
		[[nodiscard]] virtual const void* QueryExtension(const char* ExtensionId) const noexcept
		{
			(void)ExtensionId;
			return nullptr;
		}

	protected:
		/** Releases the retained resource object. */
		virtual ~IArdaRHIResource() = default;
	};

	/** Typed helper to query an optional extension interface from any extensible Arda object. */
	template <typename TExtension, typename TTarget>
	[[nodiscard]] TExtension* QueryArdaExtension(TTarget& Target, const char* ExtensionId) noexcept
	{
		return static_cast<TExtension*>(Target.QueryExtension(ExtensionId));
	}

	/** Typed const helper to query an optional extension interface from any extensible Arda object. */
	template <typename TExtension, typename TTarget>
	[[nodiscard]] const TExtension* QueryArdaExtension(const TTarget& Target, const char* ExtensionId) noexcept
	{
		return static_cast<const TExtension*>(Target.QueryExtension(ExtensionId));
	}
}

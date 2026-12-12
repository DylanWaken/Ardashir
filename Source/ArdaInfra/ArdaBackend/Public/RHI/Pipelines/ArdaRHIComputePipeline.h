/** @file ArdaRHIComputePipeline.h
 * Declares ComputePipeline definitions for the RHI pipelines module.
 */

#pragma once

#include "RHI/Config/ArdaRHIStatus.h"
#include "RHI/Resources/ArdaRHIRef.h"
#include "RHI/Resources/ArdaRHIResource.h"
#include "RHI/Shaders/ArdaRHIBindingLayout.h"
#include "RHI/Shaders/ArdaRHIBindingSet.h"
#include "RHI/Shaders/ArdaRHIShader.h"

#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/vector.h>
#include <cstddef>
#include <cstdint>

namespace arda
{
	// ================================
	// Compute pipeline descriptors
	// ================================

	/** Immutable backend extension request included in compute pipeline identity. */
	struct FArdaRHIComputePipelineExtension
	{
		/** Backend-defined contract ID. An empty ID requests a standard compute pipeline. */
		eastl::string mId;
		/** Ordered words defined by that contract. */
		eastl::vector<uint32_t> mArguments;

		bool operator==(const FArdaRHIComputePipelineExtension& Other) const noexcept
		{
			return mId == Other.mId && mArguments == Other.mArguments;
		}
	};

	/** Describes compute pipeline desc. */
	struct FArdaRHIComputePipelineDesc
	{
		/** Stores the compute shader. */
		FArdaRHIShaderRef mComputeShader;
		/** Stores the binding layouts. */
		eastl::vector<FArdaRHIBindingLayoutRef> mBindingLayouts;
		/**
         * Stable metadata key used by backend-native persistent caches.
         * Zero disables named lookup. It is intentionally ignored by equality
         * and semantic descriptor hashing.
         */
		uint64_t mPersistentCacheKey = 0;
		/** Stores the debug name. */
		eastl::string mDebugName;
		/** Required provider extension. The device rejects unrecognized requests. */
		FArdaRHIComputePipelineExtension mExtension;

		bool operator==(const FArdaRHIComputePipelineDesc& O) const noexcept
		{
			return mComputeShader == O.mComputeShader && mBindingLayouts == O.mBindingLayouts &&
			    mExtension == O.mExtension;
		}
	};

	// ================================
	// Compute pipeline resource and dispatch state
	// ================================

	/** Interface for compute pipeline. */
	class IArdaRHIComputePipeline : public virtual IArdaRHIResource
	{
	public:
		[[nodiscard]] virtual const FArdaRHIComputePipelineDesc& GetDesc() const noexcept = 0;
	};

	/** Describes compute state. */
	struct FArdaRHIComputeState
	{
		/** Stores the pipeline. */
		FArdaRHIComputePipelineRef mPipeline;
		/** Stores the bindings. */
		eastl::vector<FArdaRHIBindingSetRef> mBindings;
	};

	[[nodiscard]] size_t HashValue(const FArdaRHIComputePipelineDesc& Value) noexcept;

	[[nodiscard]] FArdaRHIStatus Validate(const FArdaRHIComputePipelineDesc& Value);

	// ================================
	// Pluggable compute pipeline extensions
	// ================================

	/** Backend-opaque compute pipeline extension handler registered dynamically by vendor/provider modules. */
	class IArdaComputePipelineExtensionHandler
	{
	public:
		virtual ~IArdaComputePipelineExtensionHandler() = default;
		/** Extension ID matched against FArdaRHIComputePipelineExtension::mId. */
		[[nodiscard]] virtual const char* GetExtensionId() const noexcept = 0;
		/** Target graphics backend name (for example "native-d3d12"). */
		[[nodiscard]] virtual const char* GetBackendName() const noexcept = 0;

		/** Required hardware PCI vendor ID, or 0 for any adapter. */
		[[nodiscard]] virtual uint32_t GetRequiredVendorId() const noexcept
		{
			return 0;
		}

		/** True when the underlying driver/runtime extension library is available on this host. */
		[[nodiscard]] virtual bool IsAvailable() const noexcept = 0;
		/** Validate extension arguments against a backend-native device handle. */
		[[nodiscard]] virtual FArdaRHIStatus Check(void* NativeDevice,
		    const FArdaRHIComputePipelineExtension& Extension) const = 0;

		/** Optionally describe one hidden binding layout appended to the compute pipeline layout. */
		[[nodiscard]] virtual bool GetHiddenBindingLayout(const FArdaRHIComputePipelineExtension&,
		    FArdaRHIBindingLayoutDesc&) const
		{
			return false;
		}

		/** Create the backend-native compute pipeline handle using the extension API. */
		[[nodiscard]] virtual FArdaRHIStatus CreateNativePipeline(void* NativeDevice,
		    const FArdaRHIComputePipelineExtension& Extension,
		    const void* NativeDesc,
		    void* OutNativePipeline) const = 0;
	};

	/** Register a backend compute pipeline extension handler (idempotent for the same extension ID). */
	[[nodiscard]] FArdaRHIStatus RegisterArdaComputePipelineExtension(
	    eastl::shared_ptr<const IArdaComputePipelineExtensionHandler> Handler);
	/** Unregister a previously registered backend compute pipeline extension handler. */
	[[nodiscard]] FArdaRHIStatus UnregisterArdaComputePipelineExtension(const char* BackendName,
	    const char* ExtensionId);
	/** Look up a compute pipeline extension handler for a graphics backend. */
	[[nodiscard]] eastl::shared_ptr<const IArdaComputePipelineExtensionHandler> FindArdaComputePipelineExtension(
	    const char* BackendName,
	    const char* ExtensionId);
}

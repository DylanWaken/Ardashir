/** @file ArdaCudaExtensions.h
 * Provider extension interfaces and public helpers for CUDA interoperability.
 */
#pragma once

#include "RHI/Config/ArdaCudaConfig.h"
#include "RHI/Config/ArdaRHIStatus.h"
#include "RHI/Interop/ArdaRHICudaResourceInfo.h"
#include <EASTL/vector.h>

namespace arda
{
	class IArdaRHIDevice;
	class IArdaRHICommandList;
	class IArdaRHIResource;
	struct FArdaCudaDispatch;
	struct FArdaCudaKernel;
	struct FArdaProviderCudaBinding;
	struct FArdaRHIBufferDesc;
	struct FArdaRHITextureDesc;

	inline constexpr char ArdaCudaDeviceExtensionId[] = "arda.interop.cuda.device.v1";
	inline constexpr char ArdaCudaResourceExtensionId[] = "arda.interop.cuda.resource.v1";
	inline constexpr char ArdaCudaCommandListExtensionId[] = "arda.interop.cuda.command-list.v1";

	/** Optional device extension implemented by graphics providers that expose CUDA interop. */
	class IArdaCudaDeviceExtension
	{
	public:
		virtual ~IArdaCudaDeviceExtension() = default;

		/** Reads qualified CUDA launch mode, architecture, limits and surface support for this device. */
		[[nodiscard]] virtual FArdaCudaCapabilities GetCudaCapabilities() const = 0;
	};

	/** Optional resource extension implemented by allocations that expose CUDA representation metadata. */
	class IArdaCudaResourceExtension
	{
	public:
		virtual ~IArdaCudaResourceExtension() = default;

		/** Reads CUDA representation and sharing facts qualified for this allocation. */
		[[nodiscard]] virtual FArdaCudaResourceInfo GetCudaResourceInfo() const noexcept = 0;
	};

	/** Optional command-list extension implemented by graphics providers that record CUDA batches. */
	class IArdaCudaCommandListExtension
	{
	public:
		virtual ~IArdaCudaCommandListExtension() = default;

		/** Records a nonempty CUDA batch on one stream with one graphics handoff or capture. */
		[[nodiscard]] virtual FArdaRHIStatus DispatchCuda(const eastl::vector<FArdaProviderCudaBinding>& Bindings,
		    const eastl::vector<FArdaCudaKernel>& Kernels) = 0;
	};

	/** Queries CUDA capabilities through the device's extension interface; returns unavailable when absent. */
	[[nodiscard]] FArdaCudaCapabilities GetArdaCudaCapabilities(const IArdaRHIDevice& Device);

	/** Queries CUDA resource sharing metadata through the resource's extension interface. */
	[[nodiscard]] FArdaCudaResourceInfo GetArdaCudaResourceInfo(const IArdaRHIResource& Resource) noexcept;

	/** Records one validated CUDA dispatch on an open graphics or compute command list. */
	[[nodiscard]] FArdaRHIStatus DispatchArdaCuda(IArdaRHICommandList& Commands, const FArdaCudaDispatch& Dispatch);

	/** Records an ordered sequence of single-operation CUDA dispatches as one native batch. */
	[[nodiscard]] FArdaRHIStatus DispatchArdaCudaSequence(IArdaRHICommandList& Commands,
	    const eastl::vector<FArdaCudaDispatch>& Dispatches);

	/** Validates a CUDA interop texture descriptor against device CUDA capabilities. */
	[[nodiscard]] FArdaRHIStatus ValidateArdaCudaTextureForCapabilities(const FArdaRHITextureDesc& Desc,
	    const FArdaCudaCapabilities& Capabilities);

	/** Validates a CUDA interop buffer descriptor against device CUDA capabilities. */
	[[nodiscard]] FArdaRHIStatus ValidateArdaCudaBufferForCapabilities(const FArdaRHIBufferDesc& Desc,
	    const FArdaCudaCapabilities& Capabilities);
}

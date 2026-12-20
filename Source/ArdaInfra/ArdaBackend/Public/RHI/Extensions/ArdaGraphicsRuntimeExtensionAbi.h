/** @file ArdaGraphicsRuntimeExtensionAbi.h
 * Versioned dynamic shared-library entry point and host service table for
 * Graphics Runtime Extensions (Vulkan, Direct3D 12, Metal, WebGPU, etc.).
 *
 * Mirrors ArdaComputeRuntimeExtensionAbi.h so graphics and compute runtime
 * extensions share one consistent loading, discovery, and lifecycle contract.
 */
#pragma once

#include "RHI/Config/ArdaRHIStatus.h"
#include "RHI/Pipelines/ArdaRHIComputePipeline.h"
#include "RHI/Providers/ArdaExternalResourceProvider.h"

#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/vector.h>

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#define ARDA_GRAPHICS_EXTENSION_EXPORT __declspec(dllexport)
#else
#define ARDA_GRAPHICS_EXTENSION_EXPORT __attribute__((visibility("default")))
#endif

namespace arda
{
	class IArdaGraphicsRuntimeExtension;

	/** ABI version required by FArdaGraphicsRuntimeExtensionDescriptorV1. */
	inline constexpr uint32_t ArdaGraphicsRuntimeExtensionAbiVersion = 1u;

	/** Unified RHI interface version matched at extension admission time. */
	inline constexpr uint32_t ArdaGraphicsRuntimeRhiInterfaceVersion = 18u;

	/** Exported C entry-point symbol resolved from Graphics Runtime Extension shared libraries. */
	inline constexpr char ArdaGraphicsRuntimeExtensionExportName[] = "ArdaGetGraphicsRuntimeExtensionV1";

	/**
	 * Host service table supplied by FArdaGraphicsRuntimeRegistry to dynamically loaded
	 * Graphics Runtime Extensions, keeping all process-wide registries owned by the host.
	 */
	struct FArdaGraphicsRuntimeHostApiV1
	{
		uint32_t mAbiVersion = ArdaGraphicsRuntimeExtensionAbiVersion;
		uint32_t mStructSize = sizeof(FArdaGraphicsRuntimeHostApiV1);

		/** Registers a versioned pure-C host interop service table (for example "arda.interop.cuda.v1"). */
		FArdaRHIStatus (*mRegisterHostInteropService)(void* OwnerToken,
		    const char* ServiceId,
		    const void* ServiceTable) = nullptr;

		/** Unregisters a host interop service table previously registered under OwnerToken. */
		void (*mUnregisterHostInteropService)(void* OwnerToken,
		    const char* ServiceId,
		    const void* ServiceTable) = nullptr;

		/** Looks up a registered host interop service table by ID. */
		const void* (*mFindHostInteropService)(const char* ServiceId) = nullptr;

		/** Looks up a dynamically registered compute pipeline extension (for example NVAPI) in the host registry. */
		eastl::shared_ptr<const IArdaComputePipelineExtensionHandler> (*mFindComputePipelineExtension)(
		    const char* BackendName,
		    const char* ExtensionId) = nullptr;

		/** Looks up a host-registered external resource provider by name. */
		const IArdaExternalResourceProvider* (*mGetExternalResourceProvider)(const char* Name) = nullptr;
	};

	/**
	 * Top-level descriptor exported by a dynamically loaded Graphics Runtime Extension shared library
	 * (for example ArdaVulkanRuntimeExtension.dll or ArdaD3D12RuntimeExtension.dll).
	 */
	struct FArdaGraphicsRuntimeExtensionDescriptorV1
	{
		uint32_t mAbiVersion = ArdaGraphicsRuntimeExtensionAbiVersion;
		uint32_t mStructSize = sizeof(FArdaGraphicsRuntimeExtensionDescriptorV1);
		uint32_t mRhiInterfaceVersion = ArdaGraphicsRuntimeRhiInterfaceVersion;
		uint32_t mReserved = 0;

		/** Unique stable extension package identifier (for example "arda.graphics.vulkan"). */
		const char* mExtensionId = nullptr;
		/** Semantic version string (for example "1.0.0"). */
		const char* mExtensionVersion = nullptr;

		/** Factory instantiating the IArdaGraphicsRuntimeExtension backend(s) exported by this library. */
		FArdaRHIStatus (*mCreateRuntimes)(const FArdaGraphicsRuntimeHostApiV1* HostApi,
		    void* OwnerToken,
		    eastl::vector<eastl::shared_ptr<IArdaGraphicsRuntimeExtension>>& OutRuntimes) = nullptr;

		/** Optional initialization hook invoked when the extension is admitted into a registry. */
		FArdaRHIStatus (*mInitialize)(const FArdaGraphicsRuntimeHostApiV1* HostApi, void* OwnerToken) = nullptr;

		/** Optional teardown hook invoked right before the extension is unloaded. */
		void (*mShutdown)(const FArdaGraphicsRuntimeHostApiV1* HostApi, void* OwnerToken) = nullptr;
	};

	/** Entry-point function signature resolved from a Graphics Runtime Extension shared library. */
	using FArdaGetGraphicsRuntimeExtensionV1Fn = const FArdaGraphicsRuntimeExtensionDescriptorV1* (*)();
}

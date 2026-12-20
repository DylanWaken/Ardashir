/** @file ArdaGraphicsRuntimeExtension.h
 * Graphics Runtime Extension interface and dynamic registry (Vulkan, Direct3D 12, Unreal RHI, etc.).
 *
 * Mirrors ArdaComputeRuntimeExtension.h so graphics and compute runtime extensions follow
 * one unified API pattern:
 *  - FArdaGraphicsRuntimeDesc / IArdaGraphicsRuntimeExtension
 *  - FArdaGraphicsRuntimeRegistry / GetArdaGraphicsRuntimeRegistry()
 *  - LoadRuntimeExtension / LoadRuntimeExtensionsFromDirectory / RegisterRuntime / UnloadRuntimeExtension
 *  - FindRuntime / FindDefaultRuntime / GetRuntimeIds / DiscoverExtensions
 */
#pragma once

#include "RHI/Config/ArdaBackendConfiguration.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeDevice.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtensionAbi.h"
#include "RHI/Interop/ArdaNativeObject.h"
#include "RHI/Scheduling/ArdaSwapChain.h"
#include "RHI/Shaders/ArdaShaderTarget.h"

#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/unordered_map.h>
#include <EASTL/vector.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <shared_mutex>

namespace arda
{
	class IArdaExternalDeviceProvider;

	// ================================
	// Well-known built-in graphics runtime IDs
	// ================================

	/** Graphics Runtime Extension ID for the native Direct3D 12 runtime. */
	inline constexpr char ArdaGraphicsRuntimeD3D12Id[] = "native-d3d12";
	/** Graphics Runtime Extension ID for the native Vulkan 1.4 runtime. */
	inline constexpr char ArdaGraphicsRuntimeVulkanId[] = "native-vulkan";

	// ================================
	// Graphics runtime identity and metadata
	// ================================

	/** Immutable identity and capabilities metadata for one registered Graphics Runtime Extension. */
	struct FArdaGraphicsRuntimeDesc
	{
		/** Unified RHI interface version used to compile this extension. */
		uint32_t mRhiInterfaceVersion = ArdaGraphicsRuntimeRhiInterfaceVersion;
		/** Unique stable runtime identifier (e.g. "native-vulkan", "native-d3d12", "unreal-rhi"). */
		eastl::string mRuntimeId;
		/** Optional human-readable display name used by diagnostics and tools. */
		eastl::string mDisplayName;
		/** Optional short description. */
		eastl::string mDescription;
		/** Shader bytecode family accepted by this graphics runtime. */
		EArdaShaderBinaryFormat mShaderBinaryFormat = EArdaShaderBinaryFormat::BackendDefined;
		/** Compiled shader artifact suffix, including the leading period (e.g. ".spv", ".dxil"). */
		eastl::string mShaderArtifactExtension;
		/** Stable cache identity for an in-process or engine-owned shader compiler. */
		eastl::string mShaderCompilerIdentity;
		/** True if this runtime can create and own a native graphics device. */
		bool mbSupportsOwnedDevice = false;
		/** True if this runtime can adopt a device supplied by an external provider. */
		bool mbSupportsExternalDevice = false;
		/** Default-selection priority among registered graphics runtimes. */
		int32_t mPriority = 0;
	};

	// ================================
	// Presentation and per-device runtime context
	// ================================

	/** Result of creating presentation resources for an initialized graphics runtime device. */
	struct FArdaSwapChainCreateResult
	{
		/** Created swap chain, or empty on failure. */
		eastl::unique_ptr<IArdaSwapChain> mSwapChain;
		/** Failure diagnostic. Empty on success. */
		eastl::string mError;

		[[nodiscard]] explicit operator bool() const noexcept
		{
			return mSwapChain != nullptr;
		}
	};

	/** Owns the extension-private device context and presentation lifetime accompanying an RHI device. */
	class IArdaGraphicsRuntimeDeviceContext
	{
	public:
		/** Destroys the context after Arda has released its RHI device and swap-chain references. */
		virtual ~IArdaGraphicsRuntimeDeviceContext() = default;

		/**
		 * Creates presentation resources for an initialized presentation device.
		 * Headless/offscreen runtimes may leave this unimplemented.
		 */
		[[nodiscard]] virtual FArdaSwapChainCreateResult CreateSwapChain(uint32_t Width,
		    uint32_t Height,
		    FArdaRHIDeviceRef Device)
		{
			(void)Width;
			(void)Height;
			(void)Device;
			return {{}, "CreateSwapChain is unimplemented by this graphics runtime extension."};
		}
	};

	// ================================
	// Device creation result
	// ================================

	/** Result of atomically creating and initializing a graphics runtime device. */
	struct FArdaGraphicsRuntimeDeviceCreateResult
	{
		/** Initialization outcome. */
		EArdaInitializeResult mResult = EArdaInitializeResult::Failure;
		/** Actual physical adapter used by this device; required on success. */
		FArdaAdapterInfo mAdapter;
		/** Extension-private per-device context and lifetime owner. Empty unless initialization succeeded. */
		eastl::unique_ptr<IArdaGraphicsRuntimeDeviceContext> mContext;
		/** Unified RHI device implementation wrapped by ArdaBackend's concrete RHI facade. */
		eastl::shared_ptr<IArdaGraphicsRuntimeDevice> mDevice;
		/** Failure diagnostic. Empty on success. */
		eastl::string mError;

		[[nodiscard]] explicit operator bool() const noexcept
		{
			return mResult == EArdaInitializeResult::Success && mContext != nullptr && mDevice != nullptr;
		}
	};

	// ================================
	// Graphics runtime extension interface
	// ================================

	/**
	 * Backend interface for a Graphics Runtime Extension (Vulkan, D3D12, Unreal RHI, Metal, etc.).
	 * Dynamically loaded shared libraries and in-process engine adapters both implement this contract.
	 */
	class IArdaGraphicsRuntimeExtension
	{
	public:
		virtual ~IArdaGraphicsRuntimeExtension() = default;

		/** Returns this graphics runtime's immutable descriptor. */
		[[nodiscard]] virtual const FArdaGraphicsRuntimeDesc& GetDesc() const noexcept = 0;

		/**
		 * Enumerates adapter identities without changing any live device's state.
		 * External-only runtimes may leave this unimplemented.
		 */
		[[nodiscard]] virtual TArdaRHIResult<eastl::vector<FArdaAdapterInfo>> EnumerateAdapters() const
		{
			return MakeArdaRHIUnimplemented<eastl::vector<FArdaAdapterInfo>>("EnumerateAdapters");
		}

		/** Creates and initializes a graphics device as one atomic operation. */
		[[nodiscard]] virtual FArdaGraphicsRuntimeDeviceCreateResult CreateDevice(
		    const FArdaBackendConfiguration& Configuration,
		    const FArdaAdapterId& Adapter,
		    IArdaWindowSurface* WindowSurface,
		    const IArdaExternalDeviceProvider* ExternalProvider) = 0;

		/**
		 * Validates or adjusts a shader compiler invocation for this runtime.
		 * Defaults to accepting the core DXC-compatible invocation unchanged.
		 */
		[[nodiscard]] virtual FArdaRHIStatus ConfigureShaderCompileInvocation(
		    FArdaBackendShaderCompileInvocation& Invocation) const
		{
			(void)Invocation;
			return {};
		}

		/**
		 * Optionally executes shader compilation in-process (e.g. engine shader services).
		 * Defaults to NotHandled so the host falls back to the configured shader compiler.
		 */
		[[nodiscard]] virtual EArdaBackendShaderCompileResult InvokeShaderCompiler(
		    const FArdaBackendShaderCompileInvocation& Invocation,
		    eastl::string& OutDiagnostics) const
		{
			(void)Invocation;
			OutDiagnostics.clear();
			return EArdaBackendShaderCompileResult::NotHandled;
		}
	};

	// ================================
	// Graphics runtime extension registry
	// ================================

	/**
	 * Thread-safe registry owning dynamically loaded and in-process Graphics Runtime Extensions
	 * (Vulkan, D3D12, Unreal RHI, Metal, WebGPU, etc.).
	 *
	 * Mirrors FArdaComputeRuntimeRegistry so users learn one extension registration,
	 * discovery, and dynamic loading API across both graphics and compute runtimes.
	 */
	class FArdaGraphicsRuntimeRegistry final
	{
	public:
		FArdaGraphicsRuntimeRegistry();
		~FArdaGraphicsRuntimeRegistry();

		FArdaGraphicsRuntimeRegistry(const FArdaGraphicsRuntimeRegistry&) = delete;
		FArdaGraphicsRuntimeRegistry& operator=(const FArdaGraphicsRuntimeRegistry&) = delete;

		/** Dynamically loads a Graphics Runtime Extension shared library exporting ArdaGetGraphicsRuntimeExtensionV1. */
		[[nodiscard]] TArdaRHIResult<eastl::string> LoadRuntimeExtension(const std::filesystem::path& LibraryPath);

		/** Scans Directory for Graphics Runtime Extension shared libraries and loads each valid extension. */
		[[nodiscard]] TArdaRHIResult<eastl::vector<eastl::string>> LoadRuntimeExtensionsFromDirectory(
		    const std::filesystem::path& Directory);

		/** Registers an in-process Graphics Runtime Extension descriptor (same validation path as dynamic libraries). */
		[[nodiscard]] FArdaRHIStatus RegisterRuntimeExtension(
		    const FArdaGraphicsRuntimeExtensionDescriptorV1* Descriptor);

		/** Registers a single in-process C++ Graphics Runtime Extension implementation. */
		[[nodiscard]] FArdaRHIStatus RegisterRuntime(eastl::shared_ptr<IArdaGraphicsRuntimeExtension> Runtime);

		/** Unloads a dynamically loaded (or descriptor-registered) Graphics Runtime Extension and all runtimes it exported. */
		[[nodiscard]] FArdaRHIStatus UnloadRuntimeExtension(const char* ExtensionId);

		/** Unregisters a single in-process graphics runtime registered via RegisterRuntime. */
		[[nodiscard]] FArdaRHIStatus UnregisterRuntime(const char* RuntimeId);

		/** Looks up a registered Graphics Runtime Extension by its stable RuntimeId (e.g. "native-d3d12"). */
		[[nodiscard]] eastl::shared_ptr<IArdaGraphicsRuntimeExtension> FindRuntime(const char* RuntimeId) const;

		/** Returns the highest-priority registered Graphics Runtime Extension, or null when none are loaded. */
		[[nodiscard]] eastl::shared_ptr<IArdaGraphicsRuntimeExtension> FindDefaultRuntime() const;

		/** Copies the cached immutable descriptor for RuntimeId without invoking extension code. */
		[[nodiscard]] bool FindRuntimeDesc(const char* RuntimeId, FArdaGraphicsRuntimeDesc& OutDesc) const;

		/** Copies the cached immutable descriptor for the highest-priority runtime without invoking extension code. */
		[[nodiscard]] bool FindDefaultRuntimeDesc(FArdaGraphicsRuntimeDesc& OutDesc) const;

		/** Returns sorted IDs of all registered graphics runtimes. */
		[[nodiscard]] eastl::vector<eastl::string> GetRuntimeIds() const;

		/** Returns descriptors of all registered graphics runtimes in sorted RuntimeId order. */
		[[nodiscard]] eastl::vector<FArdaGraphicsRuntimeDesc> GetRuntimeDescs() const;

		/** Returns sorted IDs of all loaded Graphics Runtime Extension packages. */
		[[nodiscard]] eastl::vector<eastl::string> GetLoadedExtensionIds() const;

		/** Returns the owning extension ID for RuntimeId, or empty for standalone C++ registrations. */
		[[nodiscard]] eastl::string GetRuntimeExtensionId(const char* RuntimeId) const;

		/** Returns an opaque shared lifetime token keeping RuntimeId's shared library loaded while held. */
		[[nodiscard]] eastl::shared_ptr<const void> RetainRuntimeLifetime(const char* RuntimeId) const;

		/** Adds a search directory scanned by DiscoverExtensions(). */
		void AddSearchDirectory(const std::filesystem::path& Directory);

		/** Loads any undiscovered Graphics Runtime Extension shared libraries from registered search directories. */
		void DiscoverExtensions();

		/** Monotonically increasing epoch incremented on any runtime load/unload/register/unregister. */
		[[nodiscard]] uint64_t GetMutationEpoch() const noexcept;

	private:
		struct FArdaLoadedGraphicsExtension;
		struct FArdaRegisteredGraphicsRuntime
		{
			FArdaGraphicsRuntimeDesc mDesc;
			eastl::shared_ptr<IArdaGraphicsRuntimeExtension> mRuntime;
			eastl::shared_ptr<const void> mLibraryLifetime;
			eastl::string mExtensionId;
		};

		mutable std::shared_mutex mMutex;
		eastl::unordered_map<eastl::string, FArdaRegisteredGraphicsRuntime> mRuntimes;
		eastl::unordered_map<eastl::string, eastl::shared_ptr<FArdaLoadedGraphicsExtension>> mExtensions;
		eastl::vector<std::filesystem::path> mSearchDirectories;
		std::atomic<uint64_t> mEpoch{1};
	};

	/**
	 * Process-wide Graphics Runtime Extension registry.
	 * Automatically discovers dynamic Graphics Runtime Extensions placed in
	 * `<exe_dir>/GraphicsExtensions/Runtimes` or `ARDA_GRAPHICS_RUNTIME_EXTENSION_DIR`.
	 */
	[[nodiscard]] FArdaGraphicsRuntimeRegistry& GetArdaGraphicsRuntimeRegistry();
}

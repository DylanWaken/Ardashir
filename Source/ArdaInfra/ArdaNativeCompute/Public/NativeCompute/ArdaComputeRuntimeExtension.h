/** @file ArdaComputeRuntimeExtension.h
 * Runtime Extension interface and dynamic registry (CUDA, CiG, NVAPI, ROCm, CoreML, etc.).
 *
 * Runtime Extensions hold the execution backend for computing invoked operands:
 * device probing, feature publication, resource handoff & staging, kernel binary loading,
 * work preparation, and command-list / batch recording.
 */
#pragma once

#include "NativeCompute/ArdaComputeRuntimeExtensionAbi.h"
#include "NativeCompute/ArdaComputeTypes.h"

#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/unordered_map.h>
#include <EASTL/vector.h>

#include <atomic>
#include <filesystem>
#include <shared_mutex>

namespace arda
{
	struct FArdaComputeOperand;

	/** Immutable identity and capabilities metadata for one registered Runtime Extension backend. */
	struct FArdaComputeRuntimeDesc
	{
		/** Unique stable runtime identifier (e.g. "cuda", "cuda-in-graphics", "nvapi", "rocm", "coreml"). */
		eastl::string mRuntimeId;
		/** Optional human-readable display name. */
		eastl::string mDisplayName;
		/** Optional short description. */
		eastl::string mDescription;
		/** Supported graphics backend names, or {"*"} for capability-driven probing on any backend. */
		eastl::vector<eastl::string> mGraphicsApis;
		/** Supported kernel binary format strings (e.g. "ptx", "cubin", "nvapi-dxil", "hsaco"). */
		eastl::vector<eastl::string> mKernelFormats;
		/** Named native resource categories exposed by this runtime. */
		eastl::vector<FArdaComputeResourceCategoryDesc> mResourceCategories;
	};

	/** Opaque per-device runtime state retained on the device until GPU idle and teardown. */
	class IArdaComputeRuntimeDeviceContext
	{
	public:
		virtual ~IArdaComputeRuntimeDeviceContext() = default;
	};

	/** Device probe result published by a Runtime Extension for one RHI device. */
	struct FArdaComputeRuntimeSupport
	{
		/** Direct inline recording vs synchronized context-switching batch execution. */
		EArdaComputeExecutionMode mMode = EArdaComputeExecutionMode::Direct;
		/** Compute architecture number reported to kernel selectors (e.g. CUDA SM 89), or 0. */
		uint32_t mComputeArch = 0;
		/** Maximum threads per workgroup/block reported by this runtime, or 0. */
		uint32_t mMaxThreadsPerBlock = 0;
		/** Maximum dynamic shared memory per block reported by this runtime, or 0. */
		uint32_t mMaxSharedMemoryBytes = 0;
		/** Runtime-published device features merged into IArdaRHIDevice::GetFeatures(). */
		FArdaBackendFeatureList mFeatures;
		/** Optional runtime-owned per-device context (e.g. CUDA Graph cache or command pool). */
		eastl::shared_ptr<IArdaComputeRuntimeDeviceContext> mContext;
	};

	/** Immutable runtime-loaded kernel artifact produced by IArdaComputeRuntimeExtension::LoadKernel. */
	class IArdaComputePreparedKernel
	{
	public:
		virtual ~IArdaComputePreparedKernel() = default;

		/** Owning Runtime Extension ID that loaded this kernel. */
		[[nodiscard]] virtual const char* GetRuntimeId() const noexcept = 0;

		/** Binary format string (e.g. "ptx", "cubin", "nvapi-dxil"). */
		[[nodiscard]] virtual const char* GetFormat() const noexcept = 0;
	};

	/**
	 * Backend interface for a Compute Runtime Extension (CUDA, CiG, NVAPI, ROCm, CoreML, etc.).
	 * Dynamically loaded shared libraries are automatically adapted into this interface;
	 * custom host or test runtimes may also implement it directly.
	 */
	class IArdaComputeRuntimeExtension
	{
	public:
		virtual ~IArdaComputeRuntimeExtension() = default;

		/** Returns this runtime's immutable descriptor. */
		[[nodiscard]] virtual const FArdaComputeRuntimeDesc& GetDesc() const noexcept = 0;

		/** Probes whether Device supports this runtime and returns capabilities + optional device context. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaComputeRuntimeSupport> ProbeDevice(
		    const IArdaRHIDevice& Device) const = 0;

		/** Adjusts a buffer descriptor for optimal direct interop with this runtime (used by RDG planner). */
		virtual void ConfigureBuffer(FArdaRHIBufferDesc&) const
		{
		}

		/** Adjusts a texture descriptor for optimal direct interop with this runtime (used by RDG planner). */
		virtual void ConfigureTexture(FArdaRHITextureDesc&) const
		{
		}

		/** Returns the RHI resource state required on entry to this runtime for Slot. */
		[[nodiscard]] virtual EArdaRHIResourceState GetRequiredState(const FArdaComputeResourceSlot&) const
		{
			return EArdaRHIResourceState::UnorderedAccess;
		}

		/** Queries whether View can be handed off directly to Slot or requires staging/conversion. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaComputeResourceHandoff> QueryHandoff(
		    const FArdaComputeContext& Context,
		    const FArdaComputeResourceSlot& Slot,
		    const FArdaComputeResourceView& View) const = 0;

		/** Validates and loads one precompiled kernel binary for execution on this runtime. */
		[[nodiscard]] virtual TArdaRHIResult<eastl::shared_ptr<const IArdaComputePreparedKernel>> LoadKernel(
		    const FArdaComputeKernelBinary& Binary,
		    const FArdaComputeKernelLayout& Layout) const = 0;

		/** Checks whether this runtime supports executing Operand + Kernel on Context.mDevice / Context.mQueue. */
		[[nodiscard]] virtual FArdaRHIStatus CheckSupport(const FArdaComputeContext& Context,
		    const FArdaComputeOperand& Operand,
		    const IArdaComputePreparedKernel& Kernel,
		    const eastl::shared_ptr<IArdaComputeRuntimeDeviceContext>& DeviceContext) const = 0;

		/** Prepares an immutable work unit for one invocation. */
		[[nodiscard]] virtual TArdaRHIResult<FArdaComputeWorkRef> Prepare(const FArdaComputeContext& Context,
		    const FArdaComputeOperand& Operand,
		    const IArdaComputePreparedKernel& Kernel,
		    const FArdaComputeInvocation& Invocation,
		    const FArdaComputeLaunch& Launch,
		    const eastl::shared_ptr<IArdaComputeRuntimeDeviceContext>& DeviceContext) const = 0;

		/** Records a batch of consecutive work items prepared by this runtime (defaults to sequential Record). */
		[[nodiscard]] virtual FArdaRHIStatus RecordBatch(IArdaRHICommandList& Commands,
		    const eastl::vector<FArdaComputeWorkRef>& Work) const;

		/** Default ingress staging/conversion used when an operand enables runtime default conversions. */
		[[nodiscard]] virtual FArdaRHIStatus PrepareDefaultGraphicsToNative(
		    const FArdaComputeConversionContext& Context,
		    FArdaComputeConversion& Conversion) const;

		/** Default egress staging/copy-back used when an operand enables runtime default conversions. */
		[[nodiscard]] virtual FArdaRHIStatus PrepareDefaultNativeToGraphics(
		    const FArdaComputeConversionContext& Context,
		    FArdaComputeConversion& Conversion) const;
	};

	/**
	 * Thread-safe registry owning dynamically loaded Runtime Extensions (CUDA, CiG, NVAPI, ROCm, CoreML, etc.).
	 *
	 * Runtime Extensions can be loaded dynamically from shared libraries (.dll/.so/.dylib) by file path
	 * or directory scan, or registered directly in-process for testing.
	 */
	class FArdaComputeRuntimeRegistry final
	{
	public:
		FArdaComputeRuntimeRegistry();
		~FArdaComputeRuntimeRegistry();

		FArdaComputeRuntimeRegistry(const FArdaComputeRuntimeRegistry&) = delete;
		FArdaComputeRuntimeRegistry& operator=(const FArdaComputeRuntimeRegistry&) = delete;

		/** Dynamically loads a Runtime Extension shared library exporting ArdaGetComputeRuntimeExtensionV1. */
		[[nodiscard]] TArdaRHIResult<eastl::string> LoadRuntimeExtension(const std::filesystem::path& LibraryPath);

		/** Scans Directory for Runtime Extension shared libraries and loads each valid extension. */
		[[nodiscard]] TArdaRHIResult<eastl::vector<eastl::string>> LoadRuntimeExtensionsFromDirectory(
		    const std::filesystem::path& Directory);

		/** Registers an in-process C-ABI Runtime Extension descriptor (same validation path as dynamic libraries). */
		[[nodiscard]] FArdaRHIStatus RegisterRuntimeExtension(
		    const FArdaComputeRuntimeExtensionDescriptorV1* Descriptor);

		/** Registers a single in-process C++ Runtime Extension implementation. */
		[[nodiscard]] FArdaRHIStatus RegisterRuntime(eastl::shared_ptr<const IArdaComputeRuntimeExtension> Runtime);

		/** Unloads a dynamically loaded (or C-ABI registered) Runtime Extension and all runtimes it exported. */
		[[nodiscard]] FArdaRHIStatus UnloadRuntimeExtension(const char* ExtensionId);

		/** Unregisters a single in-process runtime registered via RegisterRuntime. */
		[[nodiscard]] FArdaRHIStatus UnregisterRuntime(const char* RuntimeId);

		/** Looks up a registered Runtime Extension backend by its stable RuntimeId (e.g. "cuda"). */
		[[nodiscard]] eastl::shared_ptr<const IArdaComputeRuntimeExtension> FindRuntime(const char* RuntimeId) const;

		/** Returns sorted IDs of all registered compute runtimes. */
		[[nodiscard]] eastl::vector<eastl::string> GetRuntimeIds() const;

		/** Returns sorted IDs of all loaded Runtime Extension packages. */
		[[nodiscard]] eastl::vector<eastl::string> GetLoadedExtensionIds() const;

		/** Returns the owning extension ID for RuntimeId, or empty for standalone C++ registrations. */
		[[nodiscard]] eastl::string GetRuntimeExtensionId(const char* RuntimeId) const;

		/** Looks up a named native resource category advertised by RuntimeId. */
		[[nodiscard]] TArdaRHIResult<FArdaComputeResourceCategoryDesc> FindResourceCategory(const char* RuntimeId,
		    const char* CategoryName) const;

		/** Probes (and caches per device) whether Device supports RuntimeId. */
		[[nodiscard]] TArdaRHIResult<FArdaComputeRuntimeSupport> QueryRuntimeSupport(const char* RuntimeId,
		    const IArdaRHIDevice& Device) const;

		/** Convenience overload accepting an FArdaRHIDeviceRef. */
		[[nodiscard]] TArdaRHIResult<FArdaComputeRuntimeSupport> QueryRuntimeSupport(const char* RuntimeId,
		    const FArdaRHIDeviceRef& Device) const;

		/** Convenience overload accepting an FArdaComputeContext. */
		[[nodiscard]] TArdaRHIResult<FArdaComputeRuntimeSupport> QueryRuntimeSupport(const char* RuntimeId,
		    const FArdaComputeContext& Context) const
		{
			return QueryRuntimeSupport(RuntimeId, Context.mDevice);
		}

		/** Eagerly probes all currently loaded runtimes against Device. */
		void ProbeDeviceRuntimes(const IArdaRHIDevice& Device) const;

		/** Adds a search directory scanned by DiscoverExtensions(). */
		void AddSearchDirectory(const std::filesystem::path& Directory);

		/** Loads any undiscovered Runtime Extension shared libraries from registered search directories. */
		void DiscoverExtensions();

		/** Monotonically increasing epoch incremented on any runtime load/unload/register/unregister. */
		[[nodiscard]] uint64_t GetMutationEpoch() const noexcept;

		/** Populates device features contributed by all supported runtimes in this registry. */
		void PopulateDeviceFeatures(const IArdaRHIDevice& Device, FArdaBackendFeatureList& OutFeatures) const;

	private:
		struct FArdaLoadedRuntimeExtension;
		struct FArdaRegisteredRuntime
		{
			eastl::shared_ptr<const IArdaComputeRuntimeExtension> mRuntime;
			eastl::string mExtensionId;
		};

		mutable std::shared_mutex mMutex;
		eastl::unordered_map<eastl::string, FArdaRegisteredRuntime> mRuntimes;
		eastl::unordered_map<eastl::string, eastl::shared_ptr<FArdaLoadedRuntimeExtension>> mExtensions;
		eastl::vector<std::filesystem::path> mSearchDirectories;
		std::atomic<uint64_t> mEpoch{1};
		uint64_t mInstanceId = 0;
	};

	/**
	 * Process-wide Runtime Extension registry.
	 * Automatically registers its device feature contributor with ArdaBackend and discovers
	 * dynamic Runtime Extensions placed in `<exe_dir>/ComputeExtensions/Runtimes` or `ARDA_RUNTIME_EXTENSION_DIR`.
	 */
	[[nodiscard]] FArdaComputeRuntimeRegistry& GetArdaComputeRuntimeRegistry();
}

/** @file ArdaComputeKernelExtension.h
 * Kernel / Operator Extension data model and dynamic registry.
 *
 * Kernel Extensions own device kernels, multi-architecture precompiled binaries,
 * fastest-kernel selection logic, and optional portable shader fallbacks.
 * They are loaded dynamically at runtime and referenced by operands via mRequiredKernelId.
 */
#pragma once

#include "NativeCompute/ArdaComputeKernelExtensionAbi.h"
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
	/** Immutable copy of one portable precompiled shader fallback packaged inside a Kernel Extension. */
	struct FArdaComputeKernelShaderFallbackDesc
	{
		/** Fallback identifier (e.g. "fill.spirv", "fill.dxil"). */
		eastl::string mFallbackId;
		/** Shader binary format ("spirv" or "dxil"). */
		eastl::string mShaderFormat;
		/** Shader entry point name. */
		eastl::string mEntryPoint;
		/** Owned immutable shader bytecode. */
		eastl::vector<uint8_t> mBytecode;
		/** Binding slots per operand resource (defaults to 0, 1, ...). */
		eastl::vector<uint32_t> mBindingSlots;
		/** Binding kinds per operand resource. */
		eastl::vector<EArdaComputeKernelShaderBindingKind> mBindingKinds;
		/** Push constant register slot. */
		uint32_t mPushConstantSlot = 0;
		/** Descriptor register space. */
		uint32_t mRegisterSpace = 0;
		/** Optional required RHI device feature names. */
		eastl::vector<eastl::string> mRequiredFeatures;
		/** Dispatch parameter callback (owned by the loaded extension library lifetime). */
		FArdaComputeKernelShaderDispatchFn mSelectDispatch = nullptr;
	};

	/** Result of invoking a kernel's variant selector for one device + invocation. */
	struct FArdaComputeKernelSelection
	{
		/** Selected index into FArdaComputeKernelDesc::mBinaries. */
		uint32_t mBinaryIndex = 0;
		/** Resolved launch geometry. */
		FArdaComputeLaunch mLaunch;
	};

	/** Immutable descriptor for one registered kernel/operator in FArdaComputeKernelRegistry. */
	struct FArdaComputeKernelDesc
	{
		/** Unique stable kernel identifier (single source of truth referenced by operands). */
		eastl::string mKernelId;
		/** Owning Kernel Extension ID (empty for standalone in-process kernel registrations). */
		eastl::string mExtensionId;
		/** Optional human-readable display name. */
		eastl::string mDisplayName;
		/** Optional short description. */
		eastl::string mDescription;
		/** ABI signature verified against operand expectations. */
		eastl::string mSignature;
		/** Discovery tags describing the kernel's functionality. */
		eastl::vector<eastl::string> mFunctionalities;
		/** Graphics-domain resource slot schema. */
		eastl::vector<FArdaComputeResourceSlot> mResources;
		/** Optional native-domain resource slot schema when converting resource types. */
		eastl::vector<FArdaComputeResourceSlot> mNativeResources;
		/** Optional expected graphics resource states per slot. */
		eastl::vector<EArdaRHIResourceState> mGraphicsStates;
		/** Packed parameter ABI layout. */
		FArdaComputeKernelLayout mLayout;
		/** True to allow Runtime Extension default staging/conversion when needed. */
		bool mbUseRuntimeDefaultConversions = true;
		/** Runtime Extension IDs supported by this kernel's binaries (in preference order). */
		eastl::vector<eastl::string> mSupportedRuntimeIds;
		/** Owned immutable precompiled binary variants. */
		eastl::vector<FArdaComputeKernelBinary> mBinaries;
		/** Owned immutable portable precompiled shader fallbacks. */
		eastl::vector<FArdaComputeKernelShaderFallbackDesc> mShaderFallbacks;
		/** Optional custom fastest-kernel selector (defaults to binary 0 when null and 1 binary exists). */
		FArdaComputeKernelSelectFn mSelectKernel = nullptr;
		/** Optional invocation validator callback. */
		FArdaComputeKernelValidateFn mValidateInvocation = nullptr;
		/** Retains the owning dynamic library while any descriptor copy or prepared plan stays alive. */
		eastl::shared_ptr<const void> mLibraryLifetime;
	};

	/**
	 * Thread-safe registry owning dynamically loaded Kernel / Operator Extensions.
	 *
	 * Kernel Extensions are completely decoupled from Runtime Extensions: they supply device binaries,
	 * variant selection, and optional portable shader fallbacks, and are looked up by Operand::mRequiredKernelId.
	 */
	class FArdaComputeKernelRegistry final
	{
	public:
		FArdaComputeKernelRegistry();
		~FArdaComputeKernelRegistry();

		FArdaComputeKernelRegistry(const FArdaComputeKernelRegistry&) = delete;
		FArdaComputeKernelRegistry& operator=(const FArdaComputeKernelRegistry&) = delete;

		/** Dynamically loads a Kernel Extension shared library exporting ArdaGetComputeKernelExtensionV1. */
		[[nodiscard]] TArdaRHIResult<eastl::string> LoadKernelExtension(const std::filesystem::path& LibraryPath);

		/** Scans Directory for Kernel Extension shared libraries and loads each valid extension. */
		[[nodiscard]] TArdaRHIResult<eastl::vector<eastl::string>> LoadKernelExtensionsFromDirectory(
		    const std::filesystem::path& Directory);

		/** Registers an in-process C-ABI Kernel Extension descriptor (same validation path as dynamic libraries). */
		[[nodiscard]] FArdaRHIStatus RegisterKernelExtension(
		    const FArdaComputeKernelExtensionDescriptorV1* Descriptor);

		/** Registers a single immutable kernel descriptor directly (e.g. deserialized model package kernels). */
		[[nodiscard]] FArdaRHIStatus RegisterKernel(FArdaComputeKernelDesc Kernel);

		/** Unloads a Kernel Extension and removes all kernels it exported. */
		[[nodiscard]] FArdaRHIStatus UnloadKernelExtension(const char* ExtensionId);

		/** Unregisters a single kernel registered via RegisterKernel. */
		[[nodiscard]] FArdaRHIStatus UnregisterKernel(const char* KernelId);

		/** Looks up an immutable kernel descriptor by its stable KernelId. */
		[[nodiscard]] eastl::shared_ptr<const FArdaComputeKernelDesc> FindKernel(const char* KernelId) const;

		/** Discovers all registered kernels advertising FunctionalityTag, sorted by KernelId. */
		[[nodiscard]] eastl::vector<eastl::shared_ptr<const FArdaComputeKernelDesc>> FindKernelsByFunctionality(
		    const char* FunctionalityTag) const;

		/** Discovers all registered kernels supporting RuntimeId, sorted by KernelId. */
		[[nodiscard]] eastl::vector<eastl::shared_ptr<const FArdaComputeKernelDesc>> FindKernelsForRuntime(
		    const char* RuntimeId) const;

		/** Returns sorted IDs of all registered kernels. */
		[[nodiscard]] eastl::vector<eastl::string> GetKernelIds() const;

		/** Returns sorted IDs of all loaded Kernel Extension packages. */
		[[nodiscard]] eastl::vector<eastl::string> GetLoadedExtensionIds() const;

		/** Adds a search directory scanned by DiscoverExtensions(). */
		void AddSearchDirectory(const std::filesystem::path& Directory);

		/** Loads any undiscovered Kernel Extension shared libraries from registered search directories. */
		void DiscoverExtensions();

		/** Monotonically increasing epoch incremented on any kernel load/unload/register/unregister. */
		[[nodiscard]] uint64_t GetMutationEpoch() const noexcept;

	private:
		struct FArdaLoadedKernelExtension;

		mutable std::shared_mutex mMutex;
		eastl::unordered_map<eastl::string, eastl::shared_ptr<const FArdaComputeKernelDesc>> mKernels;
		eastl::unordered_map<eastl::string, eastl::shared_ptr<FArdaLoadedKernelExtension>> mExtensions;
		eastl::vector<std::filesystem::path> mSearchDirectories;
		std::atomic<uint64_t> mEpoch{1};
	};

	/**
	 * Process-wide Kernel / Operator Extension registry.
	 * Automatically discovers dynamic Kernel Extensions placed in
	 * `<exe_dir>/ComputeExtensions/Kernels` or `ARDA_KERNEL_EXTENSION_DIR`.
	 */
	[[nodiscard]] FArdaComputeKernelRegistry& GetArdaComputeKernelRegistry();
}

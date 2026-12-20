/** @file ArdaNativeCompute.h
 * Umbrella public entry point for Arda's dynamic Native Compute system:
 *  - Runtime Extensions (CUDA, CiG, NVAPI, ROCm, CoreML, ...) via FArdaComputeRuntimeRegistry
 *  - Kernel / Operator Extensions via FArdaComputeKernelRegistry
 *  - Single-Source-of-Truth Operands (FArdaComputeOperand) via FArdaNativeCompute
 *  - Immutable prepared execution plans (FArdaComputePlan) and batched sessions (FArdaComputeSession)
 */
#pragma once

#include "NativeCompute/ArdaComputeKernelExtension.h"
#include "NativeCompute/ArdaComputeOperand.h"
#include "NativeCompute/ArdaComputeRuntimeExtension.h"
#include "NativeCompute/ArdaComputeTypes.h"

#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/unordered_map.h>
#include <EASTL/vector.h>

#include <filesystem>
#include <mutex>
#include <shared_mutex>

namespace arda
{
	class FArdaComputeSession;

	/** Immutable prepared compute dispatch plan ready to record on an open RHI command list. */
	class FArdaComputePlan final : public IArdaRHIComputeCommand
	{
	public:
		/** Resolved route (Native, ComputeShader, or GraphicsShader). */
		[[nodiscard]] EArdaComputeRoute GetRoute() const noexcept
		{
			return mRoute;
		}

		/** Selected Runtime Extension ID, or empty when executed via a portable shader fallback. */
		[[nodiscard]] const eastl::string& GetRuntimeId() const noexcept
		{
			return mRuntimeId;
		}

		/** Selected Kernel ID, or empty when executed purely via an operand-level shader fallback. */
		[[nodiscard]] const eastl::string& GetKernelId() const noexcept
		{
			return mKernelId;
		}

		/** Selected binary variant ID (or fallback ID when using a shader fallback). */
		[[nodiscard]] const eastl::string& GetSelectedBinaryId() const noexcept
		{
			return mSelectedBinaryId;
		}

		/** Execution mode (Direct vs ContextSwitching) for scheduling and session batching. */
		[[nodiscard]] EArdaComputeExecutionMode GetExecutionMode() const noexcept
		{
			return mExecutionMode;
		}

		/** Records ingress conversions, compute work, and egress conversions onto Commands. */
		[[nodiscard]] FArdaRHIStatus Record(IArdaRHICommandList& Commands) const;

		/** IArdaRHIComputeCommand entry point invoked by IArdaRHICommandList::RecordNativeCompute. */
		[[nodiscard]] FArdaRHIStatus RecordOn(IArdaRHICommandList& Commands) const override;

	private:
		friend class FArdaNativeCompute;
		friend class FArdaComputeSession;

		FArdaComputeContext mContext;
		EArdaComputeRoute mRoute = EArdaComputeRoute::Native;
		EArdaComputeExecutionMode mExecutionMode = EArdaComputeExecutionMode::Direct;
		eastl::string mRuntimeId;
		eastl::string mKernelId;
		eastl::string mSelectedBinaryId;
		eastl::shared_ptr<const IArdaComputeRuntimeExtension> mRuntime;
		eastl::vector<FArdaComputeWorkRef> mBeforeNative;
		FArdaComputeWorkRef mWork;
		eastl::vector<FArdaComputeWorkRef> mAfterNative;
		/** Retains kernel/runtime extension library lifetime through plan recording. */
		eastl::shared_ptr<const void> mExtensionLifetime;
	};

	/**
	 * Groups consecutive context-switching native plans targeting the same Runtime Extension
	 * into a single batched submission while recording direct plans immediately.
	 */
	class FArdaComputeSession final
	{
	public:
		/** Appends Plan to the current recording batch or records it immediately if Direct. */
		[[nodiscard]] FArdaRHIStatus Append(FArdaComputePlan Plan, IArdaRHICommandList& Commands);

		/** Flushes any pending batched native work onto Commands. */
		[[nodiscard]] FArdaRHIStatus Flush(IArdaRHICommandList& Commands);

	private:
		IArdaRHICommandList* mCommands = nullptr;
		eastl::shared_ptr<const IArdaComputeRuntimeExtension> mRuntime;
		eastl::vector<FArdaComputeWorkRef> mBeforeNative;
		eastl::vector<FArdaComputeWorkRef> mWork;
		eastl::vector<FArdaComputeWorkRef> mAfterNative;
		eastl::vector<eastl::shared_ptr<const void>> mExtensionLifetimes;
	};

	/**
	 * Unified, human-friendly Native Compute coordinator.
	 *
	 * Cleanly separates responsibilities across:
	 *  - Runtimes() -> FArdaComputeRuntimeRegistry (dynamic Runtime Extensions: CUDA, CiG, NVAPI, ROCm, CoreML, ...)
	 *  - Kernels()  -> FArdaComputeKernelRegistry  (dynamic Kernel / Operator Extensions)
	 *  - Operands   -> Single-Source-of-Truth FArdaComputeOperand definitions linking required runtime & kernel IDs.
	 */
	class FArdaNativeCompute final
	{
	public:
		/** Creates an isolated compute system owning private Runtime and Kernel registries (ideal for unit tests). */
		FArdaNativeCompute();

		/** Creates a compute system bound to externally owned Runtime and Kernel registries. */
		FArdaNativeCompute(FArdaComputeRuntimeRegistry& RuntimeRegistry, FArdaComputeKernelRegistry& KernelRegistry);

		~FArdaNativeCompute();

		FArdaNativeCompute(const FArdaNativeCompute&) = delete;
		FArdaNativeCompute& operator=(const FArdaNativeCompute&) = delete;

		// ================================
		// Direct access to the two separated registries
		// ================================

		/** Accesses the Runtime Extension registry (CUDA, CiG, NVAPI, ROCm, CoreML, ...). */
		[[nodiscard]] FArdaComputeRuntimeRegistry& Runtimes() noexcept
		{
			return *mRuntimeRegistry;
		}

		/** Accesses the Runtime Extension registry (const). */
		[[nodiscard]] const FArdaComputeRuntimeRegistry& Runtimes() const noexcept
		{
			return *mRuntimeRegistry;
		}

		/** Accesses the Kernel / Operator Extension registry. */
		[[nodiscard]] FArdaComputeKernelRegistry& Kernels() noexcept
		{
			return *mKernelRegistry;
		}

		/** Accesses the Kernel / Operator Extension registry (const). */
		[[nodiscard]] const FArdaComputeKernelRegistry& Kernels() const noexcept
		{
			return *mKernelRegistry;
		}

		// ================================
		// One-line ergonomic dynamic extension loading
		// ================================

		/** Dynamically loads a Runtime Extension shared library (.dll/.so/.dylib). */
		[[nodiscard]] TArdaRHIResult<eastl::string> LoadRuntime(const std::filesystem::path& LibraryPath)
		{
			return mRuntimeRegistry->LoadRuntimeExtension(LibraryPath);
		}

		/** Dynamically loads all Runtime Extension shared libraries in Directory. */
		[[nodiscard]] TArdaRHIResult<eastl::vector<eastl::string>> LoadRuntimesFromDirectory(
		    const std::filesystem::path& Directory)
		{
			return mRuntimeRegistry->LoadRuntimeExtensionsFromDirectory(Directory);
		}

		/** Unloads a Runtime Extension by extension ID. */
		[[nodiscard]] FArdaRHIStatus UnloadRuntime(const char* ExtensionId)
		{
			return mRuntimeRegistry->UnloadRuntimeExtension(ExtensionId);
		}

		/** Dynamically loads a Kernel / Operator Extension shared library (.dll/.so/.dylib). */
		[[nodiscard]] TArdaRHIResult<eastl::string> LoadKernel(const std::filesystem::path& LibraryPath)
		{
			return mKernelRegistry->LoadKernelExtension(LibraryPath);
		}

		/** Dynamically loads all Kernel / Operator Extension shared libraries in Directory. */
		[[nodiscard]] TArdaRHIResult<eastl::vector<eastl::string>> LoadKernelsFromDirectory(
		    const std::filesystem::path& Directory)
		{
			return mKernelRegistry->LoadKernelExtensionsFromDirectory(Directory);
		}

		/** Unloads a Kernel / Operator Extension by extension ID. */
		[[nodiscard]] FArdaRHIStatus UnloadKernel(const char* ExtensionId)
		{
			return mKernelRegistry->UnloadKernelExtension(ExtensionId);
		}

		// ================================
		// Operand registration and discovery (Single Source of Truth)
		// ================================

		/** Validates and registers a canonical operand (re-registering an identical ID is rejected). */
		[[nodiscard]] FArdaRHIStatus RegisterOperand(FArdaComputeOperand Operand);

		/**
		 * One-line helper: creates and registers an operand directly from a loaded kernel ID
		 * with explicit required Runtime Extension ID(s).
		 */
		[[nodiscard]] FArdaRHIStatus RegisterOperandFromKernel(const char* KernelId,
		    eastl::vector<eastl::string> RequiredRuntimeIds = {},
		    eastl::string OperandId = {});

		/** Appends a portable shader fallback to an already-registered operand. */
		[[nodiscard]] FArdaRHIStatus AttachOperandFallback(const char* OperandId, FArdaComputeShaderFallback Fallback);

		/** Removes a registered operand by ID. */
		[[nodiscard]] FArdaRHIStatus UnregisterOperand(const char* OperandId);

		/** Looks up an immutable registered operand by ID. */
		[[nodiscard]] eastl::shared_ptr<const FArdaComputeOperand> FindOperand(const char* OperandId) const;

		/** Discovers all registered operands advertising FunctionalityTag, sorted by operand ID. */
		[[nodiscard]] eastl::vector<eastl::shared_ptr<const FArdaComputeOperand>> FindOperandsByFunctionality(
		    const char* FunctionalityTag) const;

		/** Returns sorted IDs of all registered operands. */
		[[nodiscard]] eastl::vector<eastl::string> GetOperandIds() const;

		// ================================
		// Checking, planning, and recording operands
		// ================================

		/** Checks whether a registered operand can run under Context. */
		[[nodiscard]] FArdaRHIStatus CheckSupport(const char* OperandId,
		    const FArdaComputeContext& Context,
		    const FArdaComputeRouteCheck& CheckRoute = {}) const;

		/** Checks whether an operand value (registered or ad-hoc) can run under Context. */
		[[nodiscard]] FArdaRHIStatus CheckSupport(const FArdaComputeOperand& Operand,
		    const FArdaComputeContext& Context,
		    const FArdaComputeRouteCheck& CheckRoute = {}) const;

		/** Queries the execution mode (and optional selected runtime ID) for a registered operand. */
		[[nodiscard]] TArdaRHIResult<EArdaComputeExecutionMode> QueryExecutionMode(const char* OperandId,
		    const FArdaComputeContext& Context,
		    eastl::string* OutRuntimeId = nullptr,
		    const FArdaComputeRouteCheck& CheckRoute = {}) const;

		/** Queries the execution mode (and optional selected runtime ID) for an operand value. */
		[[nodiscard]] TArdaRHIResult<EArdaComputeExecutionMode> QueryExecutionMode(const FArdaComputeOperand& Operand,
		    const FArdaComputeContext& Context,
		    eastl::string* OutRuntimeId = nullptr,
		    const FArdaComputeRouteCheck& CheckRoute = {}) const;

		/** Prepares an immutable execution plan for a registered operand. */
		[[nodiscard]] TArdaRHIResult<FArdaComputePlan> Prepare(const char* OperandId,
		    const FArdaComputeContext& Context,
		    const FArdaComputeInvocation& Invocation,
		    const FArdaComputeRouteCheck& CheckRoute = {}) const;

		/** Prepares an immutable execution plan for an operand value (registered or ad-hoc). */
		[[nodiscard]] TArdaRHIResult<FArdaComputePlan> Prepare(const FArdaComputeOperand& Operand,
		    const FArdaComputeContext& Context,
		    const FArdaComputeInvocation& Invocation,
		    const FArdaComputeRouteCheck& CheckRoute = {}) const;

		/** Ergonomic 1-call prepare for a device on the Graphics queue with default preference. */
		[[nodiscard]] TArdaRHIResult<FArdaComputePlan> Prepare(const char* OperandId,
		    const FArdaRHIDeviceRef& Device,
		    const FArdaComputeInvocation& Invocation,
		    EArdaComputePreference Preference = EArdaComputePreference::PreferNative) const
		{
			return Prepare(OperandId,
			    FArdaComputeContext::ForDevice(Device).WithPreference(Preference),
			    Invocation);
		}

		/** Ergonomic 1-call prepare + record directly onto an open command list. */
		[[nodiscard]] FArdaRHIStatus Record(const char* OperandId,
		    IArdaRHICommandList& Commands,
		    const FArdaComputeInvocation& Invocation,
		    EArdaComputePreference Preference = EArdaComputePreference::PreferNative) const;

		/** Validates an operand's standalone structural contract (without querying devices/registries). */
		[[nodiscard]] static FArdaRHIStatus ValidateOperand(const FArdaComputeOperand& Operand);

		/** Validates a kernel ABI layout against a parameter byte size. */
		[[nodiscard]] static FArdaRHIStatus ValidateKernelLayout(const FArdaComputeKernelLayout& Layout,
		    size_t ParameterSize);

	private:
		struct FArdaKernelCacheEntry;

		eastl::unique_ptr<FArdaComputeRuntimeRegistry> mOwnedRuntimes;
		eastl::unique_ptr<FArdaComputeKernelRegistry> mOwnedKernels;
		FArdaComputeRuntimeRegistry* mRuntimeRegistry = nullptr;
		FArdaComputeKernelRegistry* mKernelRegistry = nullptr;
		mutable std::shared_mutex mMutex;
		eastl::unordered_map<eastl::string, eastl::shared_ptr<const FArdaComputeOperand>> mOperands;
		mutable std::mutex mPreparedKernelMutex;
		mutable eastl::unordered_map<eastl::string, eastl::shared_ptr<const IArdaComputePreparedKernel>>
		    mPreparedKernelCache;
		mutable uint64_t mPreparedKernelRuntimeEpoch = 0;
		mutable uint64_t mPreparedKernelExtensionEpoch = 0;
	};

	/**
	 * Process-wide Native Compute system bound to GetArdaComputeRuntimeRegistry()
	 * and GetArdaComputeKernelRegistry().
	 */
	[[nodiscard]] FArdaNativeCompute& GetArdaNativeCompute();
}

/** @file ArdaTestRuntimeExtension.cpp
 * Synthetic pure C-ABI Runtime Extension DLL used by ArdaNativeComputeTests to verify:
 *  - Dynamic shared-library loading, unloading, and directory discovery
 *  - Device probing, feature publication, and compute-arch reporting
 *  - Direct vs ContextSwitching (batched) execution modes
 *  - Clean zero-linkage isolation from ArdaBackend and EASTL
 */
#include "NativeCompute/ArdaComputeRuntimeExtensionAbi.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace arda
{
	namespace
	{
		struct FArdaTestRuntimeConfig
		{
			EArdaComputeExtExecutionMode mMode = EArdaComputeExtExecutionMode::Direct;
			uint32_t mComputeArch = 89u;
			const char* mFeatureName = nullptr;
		};

		struct FArdaTestRuntimeKernel
		{
			std::string mBinaryId;
			std::string mEntryPoint;
			uint32_t mTargetArch = 0;
		};

		struct FArdaTestRuntimeWork
		{
			std::string mBinaryId;
			FArdaComputeExtLaunchV1 mLaunch;
		};

		std::atomic<uint32_t> gTestRuntimeDirectRecords{0};
		std::atomic<uint32_t> gTestRuntimeBatchCalls{0};
		std::atomic<uint32_t> gTestRuntimeBatchItems{0};

		void WriteTestError(char* OutError, size_t Capacity, const char* Message) noexcept
		{
			if (OutError && Capacity)
			{
				std::snprintf(OutError, Capacity, "%s", Message ? Message : "");
			}
		}

		EArdaComputeExtStatus TestProbeDevice(void* UserData,
		    const FArdaComputeRuntimeHostApiV1*,
		    const void* HostDevice,
		    FArdaComputeRuntimeProbeResultV1* OutProbe,
		    void** OutDeviceContext,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostDevice || !OutProbe || !OutDeviceContext)
			{
				WriteTestError(OutError, OutErrorCapacity, "Invalid test runtime probe arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			const auto* Config = static_cast<const FArdaTestRuntimeConfig*>(UserData);
			*OutProbe = {};
			*OutDeviceContext = nullptr;
			OutProbe->mExecutionMode = Config ? Config->mMode : EArdaComputeExtExecutionMode::Direct;
			OutProbe->mComputeArch = Config ? Config->mComputeArch : 89u;
			OutProbe->mMaxThreadsPerBlock = 1024u;
			OutProbe->mMaxSharedMemoryBytes = 49152u;
			if (Config && Config->mFeatureName)
			{
				OutProbe->mFeatures[0] = {Config->mFeatureName, 1u};
				OutProbe->mFeatureCount = 1u;
			}
			return EArdaComputeExtStatus::Ok;
		}

		uint32_t TestGetRequiredState(void*, const FArdaComputeRuntimeSlotV1*)
		{
			return ArdaComputeExtStateUnorderedAccess;
		}

		EArdaComputeExtStatus TestQueryHandoff(void*,
		    const FArdaComputeRuntimeHostApiV1*,
		    const void*,
		    void*,
		    const FArdaComputeRuntimeSlotV1*,
		    const FArdaComputeRuntimeViewV1*,
		    FArdaComputeRuntimeHandoffResultV1* OutHandoff,
		    char*,
		    size_t)
		{
			if (!OutHandoff)
			{
				return EArdaComputeExtStatus::InvalidArgument;
			}
			OutHandoff->mKind = EArdaComputeExtHandoff::Direct;
			OutHandoff->mRequiredRhiState = ArdaComputeExtStateUnorderedAccess;
			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus TestLoadKernel(void*,
		    const FArdaComputeRuntimeHostApiV1*,
		    const FArdaComputeRuntimeBinaryV1* Binary,
		    const FArdaComputeRuntimeKernelLayoutV1*,
		    void** OutKernelHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!Binary || !Binary->mFormat || std::strcmp(Binary->mFormat, "test-bin") != 0 || !Binary->mBytes ||
			    Binary->mByteSize == 0 || !OutKernelHandle)
			{
				WriteTestError(OutError, OutErrorCapacity, "Synthetic test runtime accepts 'test-bin' binaries only.");
				return EArdaComputeExtStatus::Unsupported;
			}
			auto* Kernel = new FArdaTestRuntimeKernel();
			Kernel->mBinaryId = Binary->mBinaryId ? Binary->mBinaryId : "";
			Kernel->mEntryPoint = Binary->mEntryPoint ? Binary->mEntryPoint : "";
			Kernel->mTargetArch = Binary->mTargetArch;
			*OutKernelHandle = Kernel;
			return EArdaComputeExtStatus::Ok;
		}

		void TestDestroyKernel(void*, void* KernelHandle)
		{
			delete static_cast<FArdaTestRuntimeKernel*>(KernelHandle);
		}

		EArdaComputeExtStatus TestCheckSupport(void*,
		    const FArdaComputeRuntimeHostApiV1*,
		    const void*,
		    void*,
		    EArdaComputeExtQueueType Queue,
		    const FArdaComputeRuntimeOperandInfoV1*,
		    void* KernelHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!KernelHandle)
			{
				WriteTestError(OutError, OutErrorCapacity, "Null test kernel handle.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			if (Queue == EArdaComputeExtQueueType::Copy)
			{
				WriteTestError(OutError, OutErrorCapacity, "Test runtime does not execute on Copy queues.");
				return EArdaComputeExtStatus::Unsupported;
			}
			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus TestPrepareWork(void*,
		    const FArdaComputeRuntimeHostApiV1*,
		    void*,
		    void*,
		    EArdaComputeExtQueueType,
		    const FArdaComputeRuntimeOperandInfoV1*,
		    void* KernelHandle,
		    const FArdaComputeRuntimeViewV1*,
		    uint32_t,
		    const uint8_t*,
		    size_t,
		    const FArdaComputeExtLaunchV1* Launch,
		    void** OutWorkHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			const auto* Kernel = static_cast<const FArdaTestRuntimeKernel*>(KernelHandle);
			if (!Kernel || !Launch || !OutWorkHandle)
			{
				WriteTestError(OutError, OutErrorCapacity, "Invalid test runtime PrepareWork arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			auto* Work = new FArdaTestRuntimeWork();
			Work->mBinaryId = Kernel->mBinaryId;
			Work->mLaunch = *Launch;
			*OutWorkHandle = Work;
			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus TestRecordWork(void*,
		    const FArdaComputeRuntimeHostApiV1*,
		    void*,
		    void* WorkHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!WorkHandle)
			{
				WriteTestError(OutError, OutErrorCapacity, "Null test work handle.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			gTestRuntimeDirectRecords.fetch_add(1u, std::memory_order_relaxed);
			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus TestRecordBatch(void*,
		    const FArdaComputeRuntimeHostApiV1*,
		    void*,
		    void* const* WorkHandles,
		    uint32_t WorkCount,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!WorkHandles || WorkCount == 0)
			{
				WriteTestError(OutError, OutErrorCapacity, "Empty test batch.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			gTestRuntimeBatchCalls.fetch_add(1u, std::memory_order_relaxed);
			gTestRuntimeBatchItems.fetch_add(WorkCount, std::memory_order_relaxed);
			return EArdaComputeExtStatus::Ok;
		}

		void TestDestroyWork(void*, void* WorkHandle)
		{
			delete static_cast<FArdaTestRuntimeWork*>(WorkHandle);
		}

		FArdaTestRuntimeConfig gDirectConfig{
		    EArdaComputeExtExecutionMode::Direct, 89u, "native-compute.test-direct"};
		FArdaTestRuntimeConfig gBatchedConfig{
		    EArdaComputeExtExecutionMode::ContextSwitching, 80u, "native-compute.test-batched"};

		const char* const gTestApis[] = {"*"};
		const char* const gTestFormats[] = {"test-bin"};
		const FArdaComputeRuntimeCategoryV1 gTestCategories[] = {
		    {"test-buffer", EArdaComputeExtResourceKind::Buffer, {}}};

		FArdaComputeRuntimeDescV1 MakeTestRuntimeDesc(const char* RuntimeId, FArdaTestRuntimeConfig* Config)
		{
			FArdaComputeRuntimeDescV1 Desc;
			Desc.mRuntimeId = RuntimeId;
			Desc.mDisplayName = RuntimeId;
			Desc.mDescription = "Synthetic dynamic Runtime Extension for unit testing.";
			Desc.mGraphicsApis = gTestApis;
			Desc.mGraphicsApiCount = 1u;
			Desc.mKernelFormats = gTestFormats;
			Desc.mKernelFormatCount = 1u;
			Desc.mResourceCategories = gTestCategories;
			Desc.mResourceCategoryCount = 1u;
			Desc.mUserData = Config;
			Desc.mProbeDevice = &TestProbeDevice;
			Desc.mGetRequiredState = &TestGetRequiredState;
			Desc.mQueryHandoff = &TestQueryHandoff;
			Desc.mLoadKernel = &TestLoadKernel;
			Desc.mDestroyKernel = &TestDestroyKernel;
			Desc.mCheckSupport = &TestCheckSupport;
			Desc.mPrepareWork = &TestPrepareWork;
			Desc.mRecordWork = &TestRecordWork;
			Desc.mRecordBatch = &TestRecordBatch;
			Desc.mDestroyWork = &TestDestroyWork;
			return Desc;
		}

		const FArdaComputeRuntimeDescV1 gTestRuntimes[] = {
		    MakeTestRuntimeDesc("test-runtime-direct", &gDirectConfig),
		    MakeTestRuntimeDesc("test-runtime-batched", &gBatchedConfig)};

		const FArdaComputeRuntimeExtensionDescriptorV1 gArdaTestRuntimeExtensionDesc{
		    ArdaComputeRuntimeExtensionAbiVersion,
		    sizeof(FArdaComputeRuntimeExtensionDescriptorV1),
		    "arda.test.runtime",
		    "1.0.0",
		    gTestRuntimes,
		    2u,
		    nullptr,
		    nullptr};
	}
}

ARDA_EXPORT_COMPUTE_RUNTIME_EXTENSION(arda::gArdaTestRuntimeExtensionDesc)

ARDA_COMPUTE_RUNTIME_EXT_EXPORT void ArdaTestRuntimeResetCounters()
{
	arda::gTestRuntimeDirectRecords.store(0u, std::memory_order_relaxed);
	arda::gTestRuntimeBatchCalls.store(0u, std::memory_order_relaxed);
	arda::gTestRuntimeBatchItems.store(0u, std::memory_order_relaxed);
}

ARDA_COMPUTE_RUNTIME_EXT_EXPORT uint32_t ArdaTestRuntimeGetDirectRecords()
{
	return arda::gTestRuntimeDirectRecords.load(std::memory_order_relaxed);
}

ARDA_COMPUTE_RUNTIME_EXT_EXPORT uint32_t ArdaTestRuntimeGetBatchCalls()
{
	return arda::gTestRuntimeBatchCalls.load(std::memory_order_relaxed);
}

ARDA_COMPUTE_RUNTIME_EXT_EXPORT uint32_t ArdaTestRuntimeGetBatchItems()
{
	return arda::gTestRuntimeBatchItems.load(std::memory_order_relaxed);
}

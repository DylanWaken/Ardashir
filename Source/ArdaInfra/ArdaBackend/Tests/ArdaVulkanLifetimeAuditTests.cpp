#include "ArdaTestBackend.h"
#include "ArdaTestRhiHelpers.h"
#include "ArdaBackend.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"

#include <gtest/gtest.h>

#if defined(ARDA_TEST_NATIVE_VULKAN)
#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#define VK_ENABLE_BETA_EXTENSIONS
#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#include <vulkan/vulkan.hpp>

#include <atomic>
#include <cstring>
#include <thread>
#include <vector>

namespace arda
{
	namespace
	{
		using namespace arda::test_helpers;

		// Match provider platform/beta definitions: default dispatcher layout depends on them.
		class FArdaVulkanAuditHooks
		{
		public:
			static vk::detail::DispatchLoaderDynamic& ResolveDispatcher()
			{
				if (const auto Device = GetDevice())
				{
					if (auto* Dispatch = static_cast<vk::detail::DispatchLoaderDynamic*>(
					        Device->QueryExtension("arda.vulkan.dispatch_loader.v1")))
					{
						return *Dispatch;
					}
				}
				return VULKAN_HPP_DEFAULT_DISPATCHER;
			}

			FArdaVulkanAuditHooks()
			    : mTarget(&ResolveDispatcher()),
			      mOriginal(*mTarget)
			{
				mActive = this;
				auto& D = *mTarget;
				D.vkBeginCommandBuffer = BeginCommandBuffer;
				D.vkCreateFence = CreateFence;
				D.vkDestroyFence = DestroyFence;
				D.vkWaitForFences = WaitForFences;
				D.vkGetFenceStatus = GetFenceStatus;
				D.vkQueueBindSparse = BindSparse;
				D.vkAllocateMemory = AllocateMemory;
				D.vkFreeMemory = FreeMemory;
				D.vkCreateBuffer = CreateBuffer;
				D.vkDestroyBuffer = DestroyBuffer;
				D.vkQueueSubmit2 = Submit;
			}

			~FArdaVulkanAuditHooks()
			{
				*mTarget = mOriginal;
				mActive = nullptr;
			}

			vk::detail::DispatchLoaderDynamic* mTarget = nullptr;
			vk::detail::DispatchLoaderDynamic mOriginal;
			bool mbFailCreateFence = false, mbFailBindSparse = false, mbFailWaitAfterCompletion = false;
			bool mbFailWaitBeforeCompletion = false, mbFailCreateBuffer = false, mbCaptureNativeAllocations = false;
			VkDevice mNativeDevice = VK_NULL_HANDLE;
			VkFence mWithheldFence = VK_NULL_HANDLE;
			uint32_t mDestroyedFences = 0, mWaitCalls = 0, mAllocations = 0, mFrees = 0;
			std::vector<VkCommandBuffer> mBegunBuffers;
			std::vector<VkFence> mCreatedFences;
			std::vector<VkDeviceMemory> mAllocatedMemory;
			std::vector<VkBuffer> mDestroyedBuffers;
			std::vector<uint64_t> mTimelineValues;

		private:
			static inline FArdaVulkanAuditHooks* mActive = nullptr;

			static VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer Buf,
			    const VkCommandBufferBeginInfo* Info)
			{
				mActive->mBegunBuffers.push_back(Buf);
				return mActive->mOriginal.vkBeginCommandBuffer(Buf, Info);
			}

			static VKAPI_ATTR VkResult VKAPI_CALL CreateFence(VkDevice Dev,
			    const VkFenceCreateInfo* Info,
			    const VkAllocationCallbacks* Alloc,
			    VkFence* Fence)
			{
				const auto R = mActive->mbFailCreateFence ? VK_ERROR_OUT_OF_HOST_MEMORY
				                                          : mActive->mOriginal.vkCreateFence(Dev, Info, Alloc, Fence);
				if (R == VK_SUCCESS && mActive->mbCaptureNativeAllocations)
				{
					mActive->mNativeDevice = Dev;
					mActive->mCreatedFences.push_back(*Fence);
				}
				return R;
			}

			static VKAPI_ATTR void VKAPI_CALL DestroyFence(VkDevice Dev,
			    VkFence Fence,
			    const VkAllocationCallbacks* Alloc)
			{
				++mActive->mDestroyedFences;
				mActive->mOriginal.vkDestroyFence(Dev, Fence, Alloc);
			}

			static VKAPI_ATTR VkResult VKAPI_CALL
			WaitForFences(VkDevice Dev, uint32_t N, const VkFence* Fences, VkBool32 All, uint64_t Timeout)
			{
				++mActive->mWaitCalls;
				if (mActive->mbFailWaitBeforeCompletion)
				{
					return VK_ERROR_OUT_OF_HOST_MEMORY;
				}
				if (mActive->mbFailBindSparse)
				{
					return VK_ERROR_DEVICE_LOST;
				}
				const auto R = mActive->mOriginal.vkWaitForFences(Dev, N, Fences, All, Timeout);
				return R == VK_SUCCESS && mActive->mbFailWaitAfterCompletion ? VK_ERROR_DEVICE_LOST : R;
			}

			static VKAPI_ATTR VkResult VKAPI_CALL GetFenceStatus(VkDevice Dev, VkFence Fence)
			{
				return Fence == mActive->mWithheldFence ? VK_NOT_READY
				                                        : mActive->mOriginal.vkGetFenceStatus(Dev, Fence);
			}

			static VKAPI_ATTR VkResult VKAPI_CALL BindSparse(VkQueue Q,
			    uint32_t N,
			    const VkBindSparseInfo* Info,
			    VkFence Fence)
			{
				return mActive->mbFailBindSparse ? VK_ERROR_OUT_OF_DEVICE_MEMORY
				                                 : mActive->mOriginal.vkQueueBindSparse(Q, N, Info, Fence);
			}

			static VKAPI_ATTR VkResult VKAPI_CALL AllocateMemory(VkDevice Dev,
			    const VkMemoryAllocateInfo* Info,
			    const VkAllocationCallbacks* Alloc,
			    VkDeviceMemory* Mem)
			{
				const auto R = mActive->mOriginal.vkAllocateMemory(Dev, Info, Alloc, Mem);
				mActive->mAllocations += R == VK_SUCCESS;
				if (R == VK_SUCCESS && mActive->mbCaptureNativeAllocations)
				{
					mActive->mAllocatedMemory.push_back(*Mem);
				}
				return R;
			}

			static VKAPI_ATTR void VKAPI_CALL FreeMemory(VkDevice Dev,
			    VkDeviceMemory Mem,
			    const VkAllocationCallbacks* Alloc)
			{
				++mActive->mFrees;
				mActive->mOriginal.vkFreeMemory(Dev, Mem, Alloc);
			}

			static VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice Dev,
			    const VkBufferCreateInfo* Info,
			    const VkAllocationCallbacks* Alloc,
			    VkBuffer* Buf)
			{
				return mActive->mbFailCreateBuffer ? VK_ERROR_OUT_OF_DEVICE_MEMORY
				                                   : mActive->mOriginal.vkCreateBuffer(Dev, Info, Alloc, Buf);
			}

			static VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice Dev,
			    VkBuffer Buf,
			    const VkAllocationCallbacks* Alloc)
			{
				mActive->mDestroyedBuffers.push_back(Buf);
				mActive->mOriginal.vkDestroyBuffer(Dev, Buf, Alloc);
			}

			static VKAPI_ATTR VkResult VKAPI_CALL Submit(VkQueue Q,
			    uint32_t N,
			    const VkSubmitInfo2* Info,
			    VkFence Fence)
			{
				for (uint32_t I = 0; I < N; ++I)
				{
					for (uint32_t S = 0; S < Info[I].signalSemaphoreInfoCount; ++S)
					{
						if (const auto V = Info[I].pSignalSemaphoreInfos[S].value)
						{
							mActive->mTimelineValues.push_back(V);
						}
					}
				}
				return mActive->mOriginal.vkQueueSubmit2(Q, N, Info, Fence);
			}
		};

		class FArdaVulkanLifetimeAuditTest : public testing::Test
		{
		protected:
			void SetUp() override
			{
				if (!mScope.Init("native-vulkan",
				        [](FArdaBackendConfiguration& C)
				        {
					        C.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
				        }))
				{
					return;
				}
				mDevice = mScope.mDevice;
			}

			FArdaRHIBufferRef CreateTiledBuffer(uint64_t Bytes)
			{
				auto Desc = MakeBufferDesc(Bytes, EArdaRHIBufferUsage::None);
				Desc.mbTiled = true;
				auto Res = mDevice->CreateBuffer(Desc);
				EXPECT_TRUE(Res);
				return Res.mValue;
			}

			FArdaTestBackendScope mScope;
			FArdaRHIDeviceRef mDevice;
		};

		TEST_F(FArdaVulkanLifetimeAuditTest, FenceWaitFailuresReopenLimitsAndConcurrentTimelines)
		{
			// Device-loss wait failure destroys fence; recoverable wait failure defers to GC.
			{
				auto Fence = mDevice->CreateGpuFence();
				ASSERT_TRUE(Fence && mDevice->SignalGpuFence(Fence.mValue, EArdaRHIQueueType::Graphics));
				FArdaVulkanAuditHooks Hooks;
				Hooks.mbFailWaitAfterCompletion = true;
				Fence.mValue = {};
				EXPECT_EQ(Hooks.mWaitCalls, 1u);
				EXPECT_EQ(Hooks.mDestroyedFences, 1u);
			}
			{
				FArdaVulkanAuditHooks Hooks;
				Hooks.mbCaptureNativeAllocations = true;
				auto Fence = mDevice->CreateGpuFence();
				ASSERT_TRUE(Fence && mDevice->SignalGpuFence(Fence.mValue, EArdaRHIQueueType::Graphics));
				ASSERT_EQ(Hooks.mCreatedFences.size(), 1u);
				Hooks.mbFailWaitBeforeCompletion = true;
				Fence.mValue = {};
				EXPECT_EQ(Hooks.mWaitCalls, 1u);
				EXPECT_EQ(Hooks.mDestroyedFences, 0u);
				EXPECT_EQ(Hooks.mOriginal.vkWaitForFences(Hooks.mNativeDevice,
				              1,
				              Hooks.mCreatedFences.data(),
				              VK_TRUE,
				              UINT64_MAX),
				    VK_SUCCESS);
				mDevice->RunGarbageCollection();
				EXPECT_EQ(Hooks.mDestroyedFences, 1u);
			}

			// Reopening a submitted command list allocates a fresh native command buffer.
			{
				auto Cmd = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
				ASSERT_TRUE(Cmd);
				FArdaVulkanAuditHooks Hooks;
				ASSERT_TRUE(Cmd.mValue->Open() && Cmd.mValue->Close());
				const auto Sub = mDevice->ExecuteCommandList(Cmd.mValue);
				ASSERT_TRUE(Sub && Cmd.mValue->Open() && Cmd.mValue->Close());
				ASSERT_EQ(Hooks.mBegunBuffers.size(), 2u);
				EXPECT_NE(Hooks.mBegunBuffers[0], Hooks.mBegunBuffers[1]);
				ASSERT_TRUE(mDevice->WaitForSubmission(Sub.mValue));
			}

			// Native formats & limits.
			const auto& Limits = mDevice->GetLimits();
			EXPECT_GT(Limits.mMaxTexture2D, 0u);
			EXPECT_GT(Limits.mMaxComputeWorkGroupInvocations, 0u);
			EXPECT_GT(Limits.mMaxBufferSize, 0u);
			const auto Color = mDevice->QueryFormatSupport(EArdaRHIFormat::RGBA8UNorm);
			EXPECT_EQ(Color.mNativeFormat, static_cast<uint64_t>(VK_FORMAT_R8G8B8A8_UNORM));
			EXPECT_TRUE(
			    Color.mbTexture2D && Color.mbShaderResource && Color.mbColorAttachment && (Color.mSampleCounts & 1u));
			const auto Depth = mDevice->QueryFormatSupport(EArdaRHIFormat::D32);
			EXPECT_TRUE(Depth.mbDepthStencilAttachment && !Depth.mbColorAttachment);

			// Concurrent submissions signal strictly increasing timeline values.
			constexpr uint32_t ThreadCount = 4, PerThread = 32;
			std::vector<FArdaRHICommandListRef> Lists;
			for (uint32_t I = 0; I < ThreadCount * PerThread; ++I)
			{
				auto C = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
				ASSERT_TRUE(C && C.mValue->Open() && C.mValue->Close());
				Lists.push_back(C.mValue);
			}
			FArdaVulkanAuditHooks Hooks;
			std::atomic<bool> bStart{false};
			std::atomic<uint32_t> Failures{0};
			std::vector<std::thread> Threads;
			for (uint32_t T = 0; T < ThreadCount; ++T)
			{
				Threads.emplace_back(
				    [&, T]
				    {
					    while (!bStart.load(std::memory_order_acquire))
					    {
						    std::this_thread::yield();
					    }
					    for (uint32_t I = 0; I < PerThread; ++I)
					    {
						    if (!mDevice->ExecuteCommandList(Lists[T * PerThread + I]))
						    {
							    ++Failures;
						    }
					    }
				    });
			}
			bStart.store(true, std::memory_order_release);
			for (auto& Thread : Threads)
			{
				Thread.join();
			}
			EXPECT_EQ(Failures.load(), 0u);
			ASSERT_EQ(Hooks.mTimelineValues.size(), Lists.size());
			for (size_t I = 1; I < Hooks.mTimelineValues.size(); ++I)
			{
				EXPECT_LT(Hooks.mTimelineValues[I - 1], Hooks.mTimelineValues[I]);
			}
			ASSERT_TRUE(mDevice->WaitForIdle());
		}

		TEST_F(FArdaVulkanLifetimeAuditTest, SparseCommitFailureWaitRecoveryAndPrefixPreservation)
		{
			if (!mDevice->GetFeatures()->Supports("resource.reserved-buffer"))
			{
				GTEST_SKIP() << "Vulkan sparse buffers are unavailable.";
			}
			// Fence/bind failures release temporary native allocations immediately.
			{
				auto Buf = CreateTiledBuffer(65536);
				ASSERT_TRUE(Buf);
				FArdaVulkanAuditHooks Hooks;
				Hooks.mbFailCreateFence = true;
				EXPECT_EQ(
				    mDevice->CommitReservedResource(FArdaRHIResourceRef(Buf.Get()), 65536, EArdaRHIQueueType::Graphics)
				        .mCode,
				    EArdaRHIResult::BackendFailure);
				EXPECT_EQ(Hooks.mAllocations, 1u);
				EXPECT_EQ(Hooks.mFrees, 1u);
				Hooks.mbFailCreateFence = false;
				Hooks.mbFailBindSparse = true;
				EXPECT_EQ(
				    mDevice->CommitReservedResource(FArdaRHIResourceRef(Buf.Get()), 65536, EArdaRHIQueueType::Graphics)
				        .mCode,
				    EArdaRHIResult::BackendFailure);
				EXPECT_EQ(Hooks.mAllocations, 2u);
				EXPECT_EQ(Hooks.mFrees, 2u);
				EXPECT_EQ(Hooks.mDestroyedFences, 1u);
				EXPECT_EQ(Hooks.mWaitCalls, 0u);
			}

			// Recoverable wait failure keeps submitted memory alive until unbind.
			{
				auto Buf = CreateTiledBuffer(65536);
				ASSERT_TRUE(Buf);
				FArdaVulkanAuditHooks Hooks;
				Hooks.mbCaptureNativeAllocations = Hooks.mbFailWaitBeforeCompletion = true;
				EXPECT_EQ(
				    mDevice->CommitReservedResource(FArdaRHIResourceRef(Buf.Get()), 65536, EArdaRHIQueueType::Graphics)
				        .mCode,
				    EArdaRHIResult::BackendFailure);
				EXPECT_EQ(Hooks.mWaitCalls, 1u);
				EXPECT_EQ(Hooks.mFrees, 0u);
				EXPECT_EQ(Hooks.mDestroyedFences, 0u);
				ASSERT_EQ(Hooks.mCreatedFences.size(), 1u);
				ASSERT_EQ(Hooks.mAllocatedMemory.size(), 1u);
				EXPECT_EQ(Hooks.mOriginal.vkWaitForFences(Hooks.mNativeDevice,
				              1,
				              Hooks.mCreatedFences.data(),
				              VK_TRUE,
				              UINT64_MAX),
				    VK_SUCCESS);
				Hooks.mbFailWaitBeforeCompletion = Hooks.mbCaptureNativeAllocations = false;
				mDevice->RunGarbageCollection();
				EXPECT_EQ(Hooks.mDestroyedFences, 1u);
				EXPECT_EQ(Hooks.mFrees, 0u);
				EXPECT_TRUE(
				    mDevice->CommitReservedResource(FArdaRHIResourceRef(Buf.Get()), 0, EArdaRHIQueueType::Graphics));
				EXPECT_EQ(Hooks.mFrees, 1u);
				EXPECT_EQ(Hooks.mDestroyedFences, 2u);
			}

			// Prefix growth, shrink, and clamping preserve existing data.
			{
				auto Buf = CreateTiledBuffer(1024 * 1024);
				ASSERT_TRUE(Buf);
				const auto Reqs = mDevice->GetBufferMemoryRequirements(Buf);
				ASSERT_TRUE(Reqs);
				const uint64_t Tile = Reqs.mValue.mAlignment;
				ASSERT_LE(Tile * 2, 1024u * 1024u);
				ASSERT_TRUE(
				    mDevice->CommitReservedResource(FArdaRHIResourceRef(Buf.Get()), Tile, EArdaRHIQueueType::Graphics));
				const uint32_t Expected = 0xBADC0DE;
				ASSERT_TRUE(SubmitAndWait(*mDevice,
				    [&](IArdaRHICommandList& C)
				    {
					    return C.WriteBuffer(*Buf, &Expected, sizeof(Expected), 0);
				    }));
				for (const uint64_t Size : {Tile, Tile * 2, Tile, uint64_t{UINT64_MAX}})
				{
					ASSERT_TRUE(mDevice->CommitReservedResource(FArdaRHIResourceRef(Buf.Get()),
					    Size,
					    EArdaRHIQueueType::Graphics));
					auto Rb = ReadbackBuffer<uint32_t>(*mDevice, *Buf, 1);
					ASSERT_TRUE(Rb);
					EXPECT_EQ(Rb.mValue[0], Expected) << "Committed size " << Size;
				}
				ASSERT_TRUE(
				    mDevice->CommitReservedResource(FArdaRHIResourceRef(Buf.Get()), 0, EArdaRHIQueueType::Graphics));
			}
		}

		TEST_F(FArdaVulkanLifetimeAuditTest, SparseOwnerRetirementRemapRetentionAndImageModeSwitching)
		{
			if (!mDevice->GetFeatures()->Supports("resource.reserved-buffer"))
			{
				GTEST_SKIP() << "Vulkan sparse buffers are unavailable.";
			}
			// Owners retire only after their last mapped range unbinds.
			{
				auto Buf = CreateTiledBuffer(1024 * 1024);
				const auto Reqs = mDevice->GetBufferMemoryRequirements(Buf);
				ASSERT_TRUE(Buf && Reqs);
				const uint64_t Tile = Reqs.mValue.mAlignment;
				FArdaRHIHeapDesc HD;
				HD.mCapacity = Tile * 2;
				HD.mMemoryTypeBits = Reqs.mValue.mMemoryTypeBits;
				FArdaVulkanAuditHooks Hooks;
				auto H1 = mDevice->CreateHeap(HD), H2 = mDevice->CreateHeap(HD);
				ASSERT_TRUE(H1 && H2);
				FArdaRHIBufferTileMapping M;
				M.mByteSize = Tile * 2;
				M.mHeap = H1.mValue;
				ASSERT_TRUE(mDevice->UpdateBufferTileMappings(Buf, {M}, EArdaRHIQueueType::Graphics));
				H1.mValue = {};
				M.mByteSize = Tile;
				M.mHeap = H2.mValue;
				ASSERT_TRUE(mDevice->UpdateBufferTileMappings(Buf, {M}, EArdaRHIQueueType::Graphics));
				H2.mValue = {};
				M.mHeap = {};
				EXPECT_EQ(Hooks.mFrees, 0u);
				M.mbCommit = false;
				M.mBufferOffset = Tile;
				ASSERT_TRUE(mDevice->UpdateBufferTileMappings(Buf, {M}, EArdaRHIQueueType::Graphics));
				mDevice->TrimGpuAllocator();
				EXPECT_EQ(Hooks.mFrees, 1u);
				M.mBufferOffset = 0;
				ASSERT_TRUE(mDevice->UpdateBufferTileMappings(Buf, {M}, EArdaRHIQueueType::Graphics));
				mDevice->TrimGpuAllocator();
				EXPECT_EQ(Hooks.mFrees, 2u);
			}

			// Accepted sparse remap retains both generations until retirement proof arrives.
			{
				auto Buf = CreateTiledBuffer(1024 * 1024);
				const auto Reqs = mDevice->GetBufferMemoryRequirements(Buf);
				ASSERT_TRUE(Buf && Reqs);
				FArdaRHIHeapDesc HD;
				HD.mCapacity = Reqs.mValue.mAlignment;
				HD.mMemoryTypeBits = Reqs.mValue.mMemoryTypeBits;
				FArdaVulkanAuditHooks Hooks;
				auto H1 = mDevice->CreateHeap(HD), H2 = mDevice->CreateHeap(HD), H3 = mDevice->CreateHeap(HD);
				ASSERT_TRUE(H1 && H2 && H3);
				FArdaRHIBufferTileMapping M;
				M.mByteSize = HD.mCapacity;
				M.mHeap = H1.mValue;
				ASSERT_TRUE(mDevice->UpdateBufferTileMappings(Buf, {M}, EArdaRHIQueueType::Graphics));
				H1.mValue = {};
				M.mHeap = H2.mValue;
				Hooks.mbCaptureNativeAllocations = Hooks.mbFailWaitBeforeCompletion = true;
				EXPECT_FALSE(mDevice->UpdateBufferTileMappings(Buf, {M}, EArdaRHIQueueType::Graphics));
				Hooks.mbFailWaitBeforeCompletion = false;
				ASSERT_EQ(Hooks.mCreatedFences.size(), 1u);
				Hooks.mWithheldFence = Hooks.mCreatedFences.front();
				ASSERT_EQ(Hooks.mOriginal.vkWaitForFences(Hooks.mNativeDevice,
				              1,
				              Hooks.mCreatedFences.data(),
				              VK_TRUE,
				              UINT64_MAX),
				    VK_SUCCESS);
				H2.mValue = {};
				M.mHeap = H3.mValue;
				auto Status = mDevice->UpdateBufferTileMappings(Buf, {M}, EArdaRHIQueueType::Compute);
				if (Status.mCode == EArdaRHIResult::Unsupported)
				{
					Status = mDevice->UpdateBufferTileMappings(Buf, {M}, EArdaRHIQueueType::Graphics);
				}
				ASSERT_TRUE(Status) << Status.mMessage.c_str();
				M.mHeap = {};
				mDevice->TrimGpuAllocator();
				EXPECT_EQ(Hooks.mFrees, 0u);
				Hooks.mWithheldFence = VK_NULL_HANDLE;
				ASSERT_TRUE(mDevice->WaitForIdle());
				mDevice->RunGarbageCollection();
				mDevice->TrimGpuAllocator();
				EXPECT_EQ(Hooks.mFrees, 2u);
				M.mHeap = H3.mValue;
				const uint32_t FencesBefore = Hooks.mDestroyedFences;
				EXPECT_EQ(mDevice->UpdateBufferTileMappings(Buf, {M, M}, EArdaRHIQueueType::Graphics).mCode,
				    EArdaRHIResult::InvalidArgument);
				EXPECT_EQ(Hooks.mDestroyedFences, FencesBefore);
			}

			// Sparse image modes require full unbind before switching.
			if (mDevice->GetFeatures()->Supports("resource.reserved-texture-2d"))
			{
				auto Desc = MakeTextureDesc(512, 512, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::ShaderResource);
				Desc.mbTiled = true;
				auto Tex = mDevice->CreateTexture(Desc);
				ASSERT_TRUE(Tex);
				const auto Tiling = mDevice->GetTextureTiling(Tex.mValue);
				ASSERT_TRUE(Tiling);
				if (Tiling.mValue.mPackedMips.mStandardMipCount)
				{
					const auto Reqs = mDevice->GetTextureMemoryRequirements(Tex.mValue);
					ASSERT_TRUE(Reqs);
					FArdaRHIHeapDesc HD;
					HD.mCapacity = Reqs.mValue.mAlignment;
					HD.mMemoryTypeBits = Reqs.mValue.mMemoryTypeBits;
					auto Heap = mDevice->CreateHeap(HD);
					ASSERT_TRUE(Heap);
					FArdaRHITextureTileMapping TM;
					TM.mCoordinates = {{0, 0, 0, 0, 0}};
					TM.mRegions = {{1, 1, 1, 1}};
					TM.mByteOffsets = {0};
					TM.mHeap = Heap.mValue;
					ASSERT_TRUE(mDevice->UpdateTextureTileMappings(Tex.mValue, {TM}, EArdaRHIQueueType::Graphics));
					FArdaVulkanAuditHooks Hooks;
					const FArdaRHIResourceRef Res(Tex.mValue.Get());
					EXPECT_EQ(mDevice->CommitReservedResource(Res, HD.mCapacity, EArdaRHIQueueType::Graphics).mCode,
					    EArdaRHIResult::Unsupported);
					EXPECT_EQ(Hooks.mDestroyedFences, 0u);
					ASSERT_TRUE(mDevice->CommitReservedResource(Res, 0, EArdaRHIQueueType::Graphics));
					ASSERT_TRUE(mDevice->CommitReservedResource(Res, HD.mCapacity, EArdaRHIQueueType::Graphics));
					const auto FencesBefore = Hooks.mDestroyedFences;
					EXPECT_EQ(mDevice->UpdateTextureTileMappings(Tex.mValue, {TM}, EArdaRHIQueueType::Graphics).mCode,
					    EArdaRHIResult::Unsupported);
					EXPECT_EQ(Hooks.mDestroyedFences, FencesBefore);
					ASSERT_TRUE(mDevice->CommitReservedResource(Res, 0, EArdaRHIQueueType::Graphics));
					ASSERT_TRUE(mDevice->UpdateTextureTileMappings(Tex.mValue, {TM}, EArdaRHIQueueType::Graphics));
					TM.mHeap = {};
					ASSERT_TRUE(mDevice->UpdateTextureTileMappings(Tex.mValue, {TM}, EArdaRHIQueueType::Graphics));
				}
			}
		}

		TEST_F(FArdaVulkanLifetimeAuditTest, ShaderTableRecommitRetainsRecordedStorageAndSurvivesAllocationFailure)
		{
			if (!mDevice->GetFeatures()->Supports("ray-tracing.pipeline"))
			{
				GTEST_SKIP() << "Vulkan ray-tracing pipelines are unavailable.";
			}
			auto Shader = LoadShaderArtifact(*mDevice,
			    ARDA_BACKEND_TEST_SHADER_DIR,
			    "native-vulkan",
			    "ArdaRayTracingTest",
			    "RayGen",
			    EArdaRHIShaderStage::RayGeneration);
			auto Layout = MakeSingleBindingLayout(*mDevice,
			    EArdaRHIShaderStage::AllRayTracing,
			    EArdaRHIBindingType::StructuredBufferUAV);
			auto Output = mDevice->CreateBuffer(MakeBufferDesc(sizeof(uint32_t),
			    EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess,
			    sizeof(uint32_t)));
			ASSERT_TRUE(Shader && Layout && Output);
			FArdaRHIRayTracingPipelineDesc PipeDesc;
			PipeDesc.mShaders = {{"RayGen", Shader.mValue, {}}};
			PipeDesc.mGlobalBindingLayouts = {Layout.mValue};
			PipeDesc.mMaxPayloadSize = sizeof(uint32_t);
			PipeDesc.mMaxRecursionDepth = 1;
			auto Pipe = mDevice->CreateRayTracingPipeline(PipeDesc);
			auto Set = MakeSingleBindingSet(*mDevice,
			    Layout.mValue,
			    EArdaRHIBindingType::StructuredBufferUAV,
			    Output.mValue.Get());
			ASSERT_TRUE(Pipe && Set);
			FArdaRHIShaderTableDesc TD;
			TD.mMaxEntries = 1;
			auto Table = mDevice->CreateShaderTable(Pipe.mValue, TD);
			ASSERT_TRUE(Table &&
			    mDevice->SetShaderTableRecord(Table.mValue,
			        {EArdaRHIShaderTableRecordType::RayGeneration, 0, "RayGen"}) &&
			    mDevice->CommitShaderTable(Table.mValue));

			auto Cmd = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
			ASSERT_TRUE(Cmd && Cmd.mValue->Open() &&
			    Cmd.mValue->SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			const FArdaRHIRayTracingState State{Table.mValue, {Set.mValue}};
			ASSERT_TRUE(Cmd.mValue->SetRayTracingState(State));

			FArdaVulkanAuditHooks Hooks;
			ASSERT_TRUE(mDevice->CommitShaderTable(Table.mValue));
			EXPECT_EQ(Hooks.mDestroyedBuffers.size(), 0u);
			ASSERT_TRUE(Cmd.mValue->DispatchRays(1, 1, 1) && mDevice->CommitShaderTable(Table.mValue));
			EXPECT_EQ(Hooks.mDestroyedBuffers.size(), 1u);
			Hooks.mbFailCreateBuffer = true;
			EXPECT_EQ(mDevice->CommitShaderTable(Table.mValue).mCode, EArdaRHIResult::BackendFailure);
			Hooks.mbFailCreateBuffer = false;
			EXPECT_EQ(Hooks.mDestroyedBuffers.size(), 1u);

			eastl::vector<uint8_t> Readback;
			ASSERT_TRUE(Cmd.mValue->CopyBufferDeviceToHost(*Output.mValue, Readback) && Cmd.mValue->Close() &&
			    mDevice->ExecuteCommandList(Cmd.mValue));
			uint32_t Value = 0;
			ASSERT_EQ(Readback.size(), sizeof(Value));
			std::memcpy(&Value, Readback.data(), sizeof(Value));
			EXPECT_EQ(Value, 0xA11CEu);

			ASSERT_TRUE(Cmd.mValue->Reset() && Cmd.mValue->SetRayTracingState(State) &&
			    Cmd.mValue->DispatchRays(1, 1, 1) && Cmd.mValue->CopyBufferDeviceToHost(*Output.mValue, Readback) &&
			    Cmd.mValue->Close() && mDevice->ExecuteCommandList(Cmd.mValue));
			std::memcpy(&Value, Readback.data(), sizeof(Value));
			EXPECT_EQ(Value, 0xA11CEu);
		}
	}
}
#endif

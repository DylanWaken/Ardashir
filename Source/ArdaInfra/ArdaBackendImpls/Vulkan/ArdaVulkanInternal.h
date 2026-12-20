#pragma once

#include "../ArdaBackendCommon.h"
#include "../ArdaSparseMapping.h"
#include "ArdaBackend.h"
#include "CUDA/ArdaCudaProviderCommands.h"
#include "RHI/Config/ArdaBackendFeatures.h"
#include "RHI/Interop/ArdaExternalInterop.h"
#include "RHI/Pipelines/ArdaRHIProviderPipelineCache.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"
#include "RHI/Providers/ArdaCudaContextProvider.h"
#include "RHI/Providers/ArdaExternalDeviceProvider.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif
#ifndef VULKAN_HPP_DISPATCH_LOADER_DYNAMIC
#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#endif
#include <vulkan/vulkan.hpp>

#include <EASTL/algorithm.h>
#include <EASTL/array.h>
#include <EASTL/shared_ptr.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/vector.h>

#include <array>
#include <atomic>
#include <cstring>
#include <exception>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace arda::vk_detail
{
	using namespace arda::backend_detail;

#if defined(_WIN32)
	constexpr auto VulkanCudaMemoryHandleType = vk::ExternalMemoryHandleTypeFlagBits::eOpaqueWin32;
	constexpr const char* VulkanCudaMemoryExtension = VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME;
	constexpr auto VulkanCudaSemaphoreHandleType = vk::ExternalSemaphoreHandleTypeFlagBits::eOpaqueWin32;
	constexpr const char* VulkanCudaSemaphoreExtension = VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME;
#else
	constexpr auto VulkanCudaMemoryHandleType = vk::ExternalMemoryHandleTypeFlagBits::eOpaqueFd;
	constexpr const char* VulkanCudaMemoryExtension = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
	constexpr auto VulkanCudaSemaphoreHandleType = vk::ExternalSemaphoreHandleTypeFlagBits::eOpaqueFd;
	constexpr const char* VulkanCudaSemaphoreExtension = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
#endif

	constexpr uint32_t ArdaVulkanHeaderVersion = VK_HEADER_VERSION;
	constexpr uint32_t VulkanResourceDescriptorCapacity = 4096;
	constexpr uint32_t VulkanSamplerDescriptorCapacity = 1024;

	// Shader compilation and native layouts share one register-class mapping.
	constexpr uint32_t TextureBindingOffset = 0;
	constexpr uint32_t SamplerBindingOffset = 128;
	constexpr uint32_t ConstantBindingOffset = 256;
	constexpr uint32_t UnorderedBindingOffset = 384;

	[[nodiscard]] inline FArdaRHIStatus VulkanFailure(const char* Message,
	    vk::Result Result = vk::Result::eErrorUnknown)
	{
		eastl::string Text = Message ? Message : "Vulkan operation failed.";
		Text += " (VkResult ";
		Text += vk::to_string(Result).c_str();
		Text += ")";
		return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Text.c_str());
	}

	template <typename Fn>
	[[nodiscard]] inline FArdaRHIStatus VulkanTry(Fn&& Body)
	{
		try
		{
			return Body();
		}
		catch (const vk::SystemError& Error)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what());
		}
	}

	template <typename T, typename Fn>
	[[nodiscard]] inline TArdaRHIResult<T> VulkanTryResult(Fn&& Body)
	{
		try
		{
			return Body();
		}
		catch (const vk::SystemError& Error)
		{
			return Fail<T>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what()));
		}
	}

	struct FArdaVulkanFormatMapping
	{
		vk::Format mFormat = vk::Format::eUndefined;
		const char* mFeatureName = nullptr;
	};

	struct FArdaVulkanSyncState
	{
		vk::PipelineStageFlags2 mStages;
		vk::AccessFlags2 mAccess;
	};

	[[nodiscard]] FArdaVulkanFormatMapping GetVulkanFormatMapping(EArdaRHIFormat Format) noexcept;
	[[nodiscard]] vk::Format ToVulkan(EArdaRHIFormat Format) noexcept;
	void PublishVulkanFormatFeatures(vk::PhysicalDevice Physical, FArdaBackendFeatureList& Features);
	[[nodiscard]] vk::ShaderStageFlags ToStages(EArdaRHIShaderStage Stage) noexcept;
	[[nodiscard]] vk::ShaderStageFlagBits ToRayTracingStage(EArdaRHIShaderStage Stage) noexcept;
	[[nodiscard]] vk::DescriptorType ToDescriptorType(EArdaRHIBindingType Type) noexcept;
	[[nodiscard]] uint32_t BindingOffset(EArdaRHIBindingType Type) noexcept;
	[[nodiscard]] vk::SpirvResourceTypeFlagsEXT ToSpirvResourceMask(EArdaRHIBindingType Type) noexcept;
	[[nodiscard]] vk::PrimitiveTopology ToTopology(EArdaRHIPrimitiveTopology Value) noexcept;
	[[nodiscard]] vk::BlendFactor ToBlend(EArdaRHIBlendFactor Value) noexcept;
	[[nodiscard]] vk::ImageAspectFlags ImageAspect(EArdaRHIFormat Format) noexcept;
	[[nodiscard]] vk::ImageAspectFlags ImageAspect(EArdaRHIFormat Format, uint32_t Plane) noexcept;
	[[nodiscard]] vk::ImageViewType ToViewType(EArdaRHITextureDimension Dimension, uint32_t Layers = 1) noexcept;
	[[nodiscard]] vk::ImageLayout ToImageLayout(EArdaRHIResourceState State, bool bDepth) noexcept;
	[[nodiscard]] FArdaVulkanSyncState ToVulkanSyncState(EArdaRHIResourceState State) noexcept;
	[[nodiscard]] vk::BuildAccelerationStructureFlagsKHR ToVulkanBuildFlags(
	    EArdaRHIAccelStructBuildFlags Flags) noexcept;
	[[nodiscard]] vk::BuildMicromapFlagsEXT ToVulkanMicromapBuildFlags(
	    EArdaRHIOpacityMicromapBuildFlags Flags) noexcept;
	[[nodiscard]] eastl::vector<vk::MicromapUsageEXT> ToVulkanMicromapUsages(
	    const eastl::vector<FArdaRHIOpacityMicromapUsageCount>& Counts);
	[[nodiscard]] vk::GeometryFlagsKHR ToVulkanGeometryFlags(EArdaRHIRayTracingGeometryFlags Flags) noexcept;

	[[nodiscard]] inline vk::DeviceSize AlignDeviceSize(vk::DeviceSize Value, vk::DeviceSize Alignment) noexcept
	{
		return (Value + Alignment - 1) & ~(Alignment - 1);
	}

	[[nodiscard]] inline vk::CompareOp ToCompare(EArdaRHIComparisonFunc Value) noexcept
	{
		return static_cast<vk::CompareOp>(Value);
	}

	[[nodiscard]] inline uint64_t VulkanStageMask(vk::PipelineStageFlags2 Stages) noexcept
	{
		return static_cast<uint64_t>(static_cast<VkPipelineStageFlags2>(Stages));
	}

	[[nodiscard]] inline uint64_t VulkanAccessMask(vk::AccessFlags2 Access) noexcept
	{
		return static_cast<uint64_t>(static_cast<VkAccessFlags2>(Access));
	}

	inline void EmitMemoryBarrier(vk::CommandBuffer Cmd,
	    vk::PipelineStageFlags2 SrcStage,
	    vk::AccessFlags2 SrcAccess,
	    vk::PipelineStageFlags2 DstStage,
	    vk::AccessFlags2 DstAccess)
	{
		vk::MemoryBarrier2 Barrier(SrcStage, SrcAccess, DstStage, DstAccess);
		vk::DependencyInfo Dependency;
		Dependency.memoryBarrierCount = 1;
		Dependency.pMemoryBarriers = &Barrier;
		Cmd.pipelineBarrier2(Dependency);
	}

	struct FArdaVulkanContext
	{
		struct FArdaRetiredFence
		{
			vk::Fence mFence;
			eastl::shared_ptr<FArdaVulkanContext> mContext;
			eastl::unique_ptr<FArdaRetiredFence> mNext;
		};

		struct FArdaDescriptorHeapState
		{
			vk::Buffer mBuffer;
			vk::DeviceMemory mMemory;
			void* mMapped = nullptr;
			vk::BindHeapInfoEXT mBindInfo;
			FArdaFreeListAllocator mAllocator;
			uint32_t mCapacity = 0;
			uint32_t mDescriptorSize = 0;
			bool mbHostCoherent = false;
		};

		~FArdaVulkanContext() noexcept
		{
			if (mDevice)
			{
				// A lost device is a valid shutdown condition after a watchdog reset or driver failure.
				(void)VULKAN_HPP_DEFAULT_DISPATCHER.vkDeviceWaitIdle(mDevice);
				const auto DestroyDescriptorHeap = [this](FArdaDescriptorHeapState& Heap)
				{
					if (Heap.mMapped && Heap.mMemory)
					{
						mDevice.unmapMemory(Heap.mMemory);
					}
					if (Heap.mBuffer)
					{
						mDevice.destroyBuffer(Heap.mBuffer);
					}
					if (Heap.mMemory)
					{
						mDevice.freeMemory(Heap.mMemory);
					}
					Heap.mMapped = nullptr;
					Heap.mBuffer = nullptr;
					Heap.mMemory = nullptr;
				};
				DestroyDescriptorHeap(mResourceDescriptorHeap);
				DestroyDescriptorHeap(mSamplerDescriptorHeap);
				for (vk::Semaphore Semaphore : mQueueTimelines)
				{
					if (Semaphore)
					{
						mDevice.destroySemaphore(Semaphore);
					}
				}
				if (mDescriptorPool)
				{
					mDevice.destroyDescriptorPool(mDescriptorPool);
				}
				mCudaContext.reset();
				if (mExternalComputeQueue && mDestroyExternalComputeQueue)
				{
					mDestroyExternalComputeQueue(mDevice, mExternalComputeQueue, nullptr);
				}
				if (mbOwnsDevice)
				{
					mDevice.destroy();
				}
			}
			if (mDebugMessenger && mInstance)
			{
				mInstance.destroyDebugUtilsMessengerEXT(mDebugMessenger);
			}
			if (mSurface && mInstance)
			{
				mInstance.destroySurfaceKHR(mSurface);
			}
			if (mbOwnsDevice && mInstance)
			{
				mInstance.destroy();
			}
		}

		[[nodiscard]] vk::DeviceAddress GetBufferAddress(vk::Buffer Buffer) const
		{
			return mDevice.getBufferAddress(vk::BufferDeviceAddressInfo(Buffer));
		}

		[[nodiscard]] FArdaRHIStatus AllocateBufferMemory(vk::DeviceSize Size,
		    vk::BufferUsageFlags Usage,
		    vk::MemoryPropertyFlags Properties,
		    bool bDeviceAddress,
		    vk::Buffer& OutBuffer,
		    vk::DeviceMemory& OutMemory,
		    vk::DeviceSize* OutAllocSize = nullptr,
		    const char* FailureMessage = "No compatible Vulkan buffer memory type is available.") const
		{
			vk::BufferCreateInfo Info;
			Info.size = Size;
			Info.usage = Usage;
			Info.sharingMode = vk::SharingMode::eExclusive;
			OutBuffer = mDevice.createBuffer(Info);
			const auto Req = mDevice.getBufferMemoryRequirements(OutBuffer);
			const uint32_t MemoryType = FindMemoryType(Req.memoryTypeBits, Properties);
			if (MemoryType == UINT32_MAX)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, FailureMessage);
			}
			vk::MemoryAllocateFlagsInfo Flags(vk::MemoryAllocateFlagBits::eDeviceAddress);
			vk::MemoryAllocateInfo Alloc(Req.size, MemoryType);
			if (bDeviceAddress)
			{
				Alloc.pNext = &Flags;
			}
			OutMemory = mDevice.allocateMemory(Alloc);
			mDevice.bindBufferMemory(OutBuffer, OutMemory, 0);
			if (OutAllocSize)
			{
				*OutAllocSize = Req.size;
			}
			return {};
		}

		[[nodiscard]] uint32_t FindMemoryType(uint32_t Bits, vk::MemoryPropertyFlags Flags) const
		{
			const auto Properties = mPhysicalDevice.getMemoryProperties();
			for (uint32_t Index = 0; Index < Properties.memoryTypeCount; ++Index)
			{
				if ((Bits & (1u << Index)) && (Properties.memoryTypes[Index].propertyFlags & Flags) == Flags)
				{
					return Index;
				}
			}
			return UINT32_MAX;
		}

		[[nodiscard]] uint32_t AllocateDescriptorHeapRange(bool bSampler, uint32_t Count)
		{
			std::lock_guard<std::mutex> Lock(mDescriptorHeapMutex);
			auto& Heap = bSampler ? mSamplerDescriptorHeap : mResourceDescriptorHeap;
			uint32_t Offset = UINT32_MAX;
			return Heap.mAllocator.Allocate(Count, Offset) ? Offset : UINT32_MAX;
		}

		void FreeDescriptorHeapRange(bool bSampler, uint32_t Offset, uint32_t Count) noexcept
		{
			std::lock_guard<std::mutex> Lock(mDescriptorHeapMutex);
			(bSampler ? mSamplerDescriptorHeap : mResourceDescriptorHeap).mAllocator.Free(Offset, Count);
		}

		[[nodiscard]] uint32_t GetQueueFamily(EArdaRHIQueueType Queue) const noexcept
		{
			return Queue == EArdaRHIQueueType::Compute ? mComputeQueueFamily
			    : Queue == EArdaRHIQueueType::Copy     ? mCopyQueueFamily
			                                           : mQueueFamily;
		}

		[[nodiscard]] vk::Queue GetQueue(EArdaRHIQueueType Queue) const noexcept
		{
			return Queue == EArdaRHIQueueType::Compute ? mComputeQueue
			    : Queue == EArdaRHIQueueType::Copy     ? mCopyQueue
			                                           : mQueue;
		}

		TArdaRHIResult<eastl::shared_ptr<IArdaCudaMapping>> ImportCudaMemory(vk::DeviceMemory Memory,
		    uint64_t AllocationSize,
		    uint64_t BufferSize,
		    const FArdaRHITextureDesc* Texture);

		// Declared first so the host outlives every Arda-created child object.
		eastl::shared_ptr<void> mNativeLifetime;
		bool mbOwnsDevice = true;
		bool mbHostQueryReset = false;
		vk::PhysicalDeviceFeatures mEnabledFeatures;
		vk::detail::DynamicLoader mLoader;
		vk::Instance mInstance;
		FArdaCudaCapabilities mCudaCapabilities;
		eastl::shared_ptr<IArdaCudaContext> mCudaContext;
		bool mbCudaExternalMemory = false;
		bool mbCudaExternalQueue = false;
		VkExternalComputeQueueNV mExternalComputeQueue = VK_NULL_HANDLE;
		PFN_vkDestroyExternalComputeQueueNV mDestroyExternalComputeQueue = nullptr;
		eastl::vector<uint8_t> mExternalComputeData;
		vk::PhysicalDevice mPhysicalDevice;
		vk::Device mDevice;
		vk::Queue mQueue;
		vk::Queue mComputeQueue;
		vk::Queue mCopyQueue;
		vk::SurfaceKHR mSurface;
		vk::DebugUtilsMessengerEXT mDebugMessenger;
		vk::DescriptorPool mDescriptorPool;
		eastl::array<vk::Semaphore, ArdaRHIQueueTypeCount> mQueueTimelines{};
		eastl::array<std::atomic<uint64_t>, ArdaRHIQueueTypeCount> mQueueTimelineValues{};
		eastl::array<std::atomic<uint64_t>, ArdaRHIQueueTypeCount> mQueueLastSubmitted{};
		uint32_t mQueueFamily = 0;
		uint32_t mComputeQueueFamily = 0;
		uint32_t mCopyQueueFamily = 0;
		uint32_t mQueueCount = 1;
		eastl::array<bool, ArdaRHIQueueTypeCount> mQueueSparseBinding{};
		bool mbAccelerationStructure = false;
		bool mbRayTracingPipeline = false;
		bool mbRayQuery = false;
		bool mbMeshShader = false;
		uint32_t mMaxIndirectDrawCount = 1;
		bool mbOpacityMicromap = false;
		bool mbDescriptorIndexing = false;
		bool mbDescriptorBuffer = false;
		vk::PhysicalDeviceDescriptorBufferPropertiesEXT mDescriptorBufferProperties;
		FArdaRHIMachineLearningCapabilities mMachineLearning;
		bool mbDescriptorHeap = false;
		bool mbMemoryBudget = false;
		bool mbDeviceFault = false;
		bool mbBufferDeviceAddress = false;
		vk::PhysicalDeviceRayTracingPipelinePropertiesKHR mRayTracingPipelineProperties;
		vk::PhysicalDeviceAccelerationStructurePropertiesKHR mAccelerationStructureProperties;
		vk::PhysicalDeviceMeshShaderPropertiesEXT mMeshShaderProperties;
		vk::PhysicalDeviceDescriptorHeapPropertiesEXT mDescriptorHeapProperties;
		vk::PhysicalDeviceDescriptorIndexingFeatures mDescriptorIndexingFeatures;
		vk::PhysicalDeviceRayTracingPipelineFeaturesKHR mRayTracingPipelineFeatures;
		vk::PhysicalDeviceMeshShaderFeaturesEXT mMeshShaderFeatures;
		std::mutex mQueueMutex;
		std::mutex mDescriptorMutex;
		std::mutex mDescriptorHeapMutex;
		mutable std::mutex mDiagnosticMutex;
		eastl::vector<eastl::string> mRecentMarkers;
		bool mbMarkersTruncated = false;
		FArdaDescriptorHeapState mResourceDescriptorHeap;
		FArdaDescriptorHeapState mSamplerDescriptorHeap;
		std::atomic<IArdaDiagnosticCallback*> mDiagnosticCallback{nullptr};
		std::atomic<size_t> mAllocatedDescriptorSets{0};
		std::atomic<uint64_t> mSubmission{0};
	};

	void RetireVulkanFence(eastl::unique_ptr<FArdaVulkanContext::FArdaRetiredFence> Entry);
	void CollectVulkanQuarantine();

	struct FArdaVulkanSparseState
	{
		std::mutex mMutex;
		TArdaSparseMappingSet<FArdaProviderObjectRef> mMappings;
		bool mbOpaquePrefix = false;
	};

	class FArdaVulkanTexture final : public IArdaProviderObject, public IArdaCudaResourceExtension
	{
	public:
		~FArdaVulkanTexture() override
		{
			mCudaMapping.reset();
			if (mContext && mContext->mDevice)
			{
				if (mView)
				{
					mContext->mDevice.destroyImageView(mView);
				}
				if (mbOwned && mImage)
				{
					mContext->mDevice.destroyImage(mImage);
				}
				if (mMemory)
				{
					mContext->mDevice.freeMemory(mMemory);
				}
			}
		}

		FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return mHeap ? mHeap->GetMemoryAllocationInfo() : mMemoryAllocationInfo;
		}

		void* QueryExtension(const char* ExtensionId) noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaResourceExtensionId) == 0
			    ? static_cast<IArdaCudaResourceExtension*>(this)
			    : nullptr;
		}

		const void* QueryExtension(const char* ExtensionId) const noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaResourceExtensionId) == 0
			    ? static_cast<const IArdaCudaResourceExtension*>(this)
			    : nullptr;
		}

		FArdaCudaResourceInfo GetCudaResourceInfo() const noexcept override
		{
			return bool(mCudaMapping) ? FArdaCudaResourceInfo{EArdaCudaRepresentation::Surface,
			                                EArdaResourceRepresentations::GraphicsAndCuda,
			                                true}
			                          : FArdaCudaResourceInfo{};
		}

		const void* GetIdentity() const noexcept override
		{
			return reinterpret_cast<const void*>(static_cast<VkImage>(mImage));
		}

		void CreateDefaultView()
		{
			constexpr auto ViewUsage = EArdaRHITextureUsage::ShaderResource | EArdaRHITextureUsage::UnorderedAccess |
			    EArdaRHITextureUsage::RenderTarget | EArdaRHITextureUsage::DepthStencil;
			if (!HasAnyFlags(mDesc.mUsage, ViewUsage))
			{
				return;
			}
			vk::ImageViewCreateInfo ViewInfo;
			ViewInfo.image = mImage;
			ViewInfo.viewType = ToViewType(mDesc.mDimension, mDesc.mArraySize);
			ViewInfo.format = ToVulkan(mDesc.mFormat);
			ViewInfo.subresourceRange =
			    vk::ImageSubresourceRange(ImageAspect(mDesc.mFormat), 0, mDesc.mMipLevels, 0, mDesc.mArraySize);
			mView = mContext->mDevice.createImageView(ViewInfo);
		}

		FArdaRHIMemoryAllocationInfo mMemoryAllocationInfo;
		eastl::shared_ptr<IArdaCudaMapping> mCudaMapping;
		eastl::shared_ptr<FArdaVulkanContext> mContext;
		FArdaRHITextureDesc mDesc;
		vk::Image mImage;
		vk::DeviceMemory mMemory;
		vk::ImageView mView;
		eastl::vector<vk::ImageLayout> mLayouts;
		eastl::vector<EArdaRHIResourceState> mAbstractStates;
		eastl::vector<vk::PipelineStageFlags2> mStageMasks;
		eastl::vector<vk::AccessFlags2> mAccessMasks;
		uint32_t mQueueFamily = 0;
		std::mutex mLayoutMutex;
		FArdaProviderObjectRef mHeap;
		FArdaVulkanSparseState mSparse;
		bool mbOwned = true;
	};

	class FArdaVulkanBuffer final : public IArdaProviderObject, public IArdaCudaResourceExtension
	{
	public:
		~FArdaVulkanBuffer() override
		{
			mCudaMapping.reset();
			if (mContext && mContext->mDevice)
			{
				if (mbOwned && mBuffer)
				{
					mContext->mDevice.destroyBuffer(mBuffer);
				}
				if (mMemory)
				{
					mContext->mDevice.freeMemory(mMemory);
				}
			}
		}

		FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return mHeap ? mHeap->GetMemoryAllocationInfo() : mMemoryAllocationInfo;
		}

		void* QueryExtension(const char* ExtensionId) noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaResourceExtensionId) == 0
			    ? static_cast<IArdaCudaResourceExtension*>(this)
			    : nullptr;
		}

		const void* QueryExtension(const char* ExtensionId) const noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaResourceExtensionId) == 0
			    ? static_cast<const IArdaCudaResourceExtension*>(this)
			    : nullptr;
		}

		FArdaCudaResourceInfo GetCudaResourceInfo() const noexcept override
		{
			return mDesc.mbExternalComputeInterop ? FArdaCudaResourceInfo{EArdaCudaRepresentation::LinearBuffer,
			                                            EArdaResourceRepresentations::GraphicsAndCuda,
			                                            true}
			                                      : FArdaCudaResourceInfo{};
		}

		const void* GetIdentity() const noexcept override
		{
			return reinterpret_cast<const void*>(static_cast<VkBuffer>(mBuffer));
		}

		FArdaRHIMemoryAllocationInfo mMemoryAllocationInfo;
		eastl::shared_ptr<IArdaCudaMapping> mCudaMapping;
		eastl::shared_ptr<FArdaVulkanContext> mContext;
		FArdaRHIBufferDesc mDesc;
		vk::Buffer mBuffer;
		vk::DeviceMemory mMemory;
		mutable std::mutex mStateMutex;
		EArdaRHIResourceState mAbstractState = EArdaRHIResourceState::Unknown;
		vk::PipelineStageFlags2 mStageMask;
		vk::AccessFlags2 mAccessMask;
		uint32_t mQueueFamily = 0;
		FArdaProviderObjectRef mHeap;
		FArdaVulkanSparseState mSparse;
		bool mbStateKnown = false;
		bool mbOwned = true;
	};

	class FArdaVulkanAccelStruct final : public IArdaProviderObject
	{
	public:
		~FArdaVulkanAccelStruct() override
		{
			if (!mContext || !mContext->mDevice)
			{
				return;
			}
			if (mQueryPool)
			{
				mContext->mDevice.destroyQueryPool(mQueryPool);
			}
			if (mAccelStruct)
			{
				mContext->mDevice.destroyAccelerationStructureKHR(mAccelStruct);
			}
			if (mBuffer)
			{
				mContext->mDevice.destroyBuffer(mBuffer);
			}
			if (mMemory)
			{
				mContext->mDevice.freeMemory(mMemory);
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return reinterpret_cast<const void*>(static_cast<VkAccelerationStructureKHR>(mAccelStruct));
		}

		FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return mMemoryAllocationInfo;
		}

		FArdaRHIMemoryAllocationInfo mMemoryAllocationInfo;
		eastl::shared_ptr<FArdaVulkanContext> mContext;
		FArdaRHIAccelStructDesc mDesc;
		FArdaRHIAccelStructMemoryRequirements mRequirements;
		vk::Buffer mBuffer;
		vk::DeviceMemory mMemory;
		vk::AccelerationStructureKHR mAccelStruct;
		vk::QueryPool mQueryPool;
		mutable std::mutex mStateMutex;
		EArdaRHIResourceState mAbstractState = EArdaRHIResourceState::AccelStructRead;
		EArdaRHIAccelStructBuildState mBuildState = EArdaRHIAccelStructBuildState::Unbuilt;
		bool mbCompactedSizePending = false;
	};

	class FArdaVulkanOpacityMicromap final : public IArdaProviderObject
	{
	public:
		~FArdaVulkanOpacityMicromap() override
		{
			if (!mContext || !mContext->mDevice)
			{
				return;
			}
			if (mQueryPool)
			{
				mContext->mDevice.destroyQueryPool(mQueryPool);
			}
			if (mMicromap)
			{
				mContext->mDevice.destroyMicromapEXT(mMicromap);
			}
			if (mBuffer)
			{
				mContext->mDevice.destroyBuffer(mBuffer);
			}
			if (mMemory)
			{
				mContext->mDevice.freeMemory(mMemory);
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return reinterpret_cast<const void*>(static_cast<VkMicromapEXT>(mMicromap));
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		FArdaRHIOpacityMicromapDesc mDesc;
		FArdaProviderObjectRef mInputBuffer;
		FArdaProviderObjectRef mTriangleBuffer;
		eastl::vector<vk::MicromapUsageEXT> mUsageCounts;
		vk::Buffer mBuffer;
		vk::DeviceMemory mMemory;
		vk::MicromapEXT mMicromap;
		vk::QueryPool mQueryPool;
		uint64_t mStorageAddress = 0;
		uint64_t mStorageSize = 0;
		uint64_t mBuildScratchSize = 0;
		mutable std::mutex mStateMutex;
		EArdaRHIResourceState mAbstractState = EArdaRHIResourceState::OpacityMicromapWrite;
		EArdaRHIAccelStructBuildState mBuildState = EArdaRHIAccelStructBuildState::Unbuilt;
		bool mbCompactedSizePending = false;
	};

	class FArdaVulkanHeap final : public IArdaProviderObject
	{
	public:
		~FArdaVulkanHeap() override
		{
			if (mContext && mContext->mDevice && mMemory)
			{
				mContext->mDevice.freeMemory(mMemory);
			}
		}

		FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return {GetIdentity(), mDesc.mCapacity, true};
		}

		const void* GetIdentity() const noexcept override
		{
			return reinterpret_cast<const void*>(static_cast<VkDeviceMemory>(mMemory));
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		FArdaRHIHeapDesc mDesc;
		vk::DeviceMemory mMemory;
		uint32_t mMemoryType = UINT32_MAX;
	};

	class FArdaVulkanStagingTexture final : public IArdaProviderObject
	{
	public:
		~FArdaVulkanStagingTexture() override
		{
			if (mContext && mContext->mDevice)
			{
				if (mBuffer)
				{
					mContext->mDevice.destroyBuffer(mBuffer);
				}
				if (mMemory)
				{
					mContext->mDevice.freeMemory(mMemory);
				}
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return reinterpret_cast<const void*>(static_cast<VkBuffer>(mBuffer));
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		FArdaRHIStagingTextureDesc mDesc;
		vk::Buffer mBuffer;
		vk::DeviceMemory mMemory;
		eastl::vector<vk::DeviceSize> mOffsets;
		eastl::vector<size_t> mRowPitches;
		eastl::vector<vk::DeviceSize> mByteSizes;
		std::mutex mMapMutex;
		bool mbMapped = false;
	};

	class FArdaVulkanSampler final : public IArdaProviderObject
	{
	public:
		~FArdaVulkanSampler() override
		{
			if (mSampler)
			{
				mContext->mDevice.destroySampler(mSampler);
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::Sampler mSampler;
		vk::SamplerCreateInfo mCreateInfo;
	};

	class FArdaVulkanShader final : public IArdaProviderObject
	{
	public:
		~FArdaVulkanShader() override
		{
			if (mModule)
			{
				mContext->mDevice.destroyShaderModule(mModule);
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::ShaderModule mModule;
		EArdaRHIShaderStage mStage = EArdaRHIShaderStage::None;
		eastl::string mEntryPoint;
	};

	class FArdaVulkanBindingLayout final : public IArdaProviderObject
	{
	public:
		~FArdaVulkanBindingLayout() override
		{
			if (mLayout)
			{
				mContext->mDevice.destroyDescriptorSetLayout(mLayout);
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		FArdaRHIBindingLayoutDesc mDesc;
		FArdaRHIBindlessLayoutDesc mBindlessDesc;
		bool mbBindless = false;
		vk::DescriptorSetLayout mLayout;
	};

	class FArdaVulkanBindingSet final : public IArdaProviderObject
	{
	public:
		~FArdaVulkanBindingSet() override
		{
			if (mContext && mSet && mContext->mDescriptorPool)
			{
				std::lock_guard<std::mutex> Lock(mContext->mDescriptorMutex);
				(void)mContext->mDevice.freeDescriptorSets(mContext->mDescriptorPool, 1, &mSet);
				mContext->mAllocatedDescriptorSets.fetch_sub(1, std::memory_order_relaxed);
			}
			for (auto View : mOwnedViews)
			{
				if (View)
				{
					mContext->mDevice.destroyImageView(View);
				}
			}
			if (mDescriptorData)
			{
				mContext->mDevice.unmapMemory(mDescriptorMemory);
			}
			if (mDescriptorBuffer)
			{
				mContext->mDevice.destroyBuffer(mDescriptorBuffer);
			}
			if (mDescriptorMemory)
			{
				mContext->mDevice.freeMemory(mDescriptorMemory);
			}
			if (mContext && mbDescriptorHeap)
			{
				mContext->FreeDescriptorHeapRange(mbSamplerHeap, mDescriptorBaseIndex, mDescriptorCount);
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		uint32_t GetDescriptorBaseIndex() const noexcept override
		{
			return mDescriptorBaseIndex;
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::DescriptorSet mSet;
		vk::Buffer mDescriptorBuffer;
		vk::DeviceMemory mDescriptorMemory;
		void* mDescriptorData = nullptr;
		vk::DeviceAddress mDescriptorAddress = 0;
		vk::BufferUsageFlags mDescriptorUsage;
		FArdaProviderObjectRef mLayoutObject;
		eastl::vector<vk::ImageView> mOwnedViews;
		eastl::vector<FArdaProviderObjectRef> mRetainedObjects;
		uint32_t mDescriptorBaseIndex = 0;
		uint32_t mDescriptorCount = 0;
		bool mbDescriptorHeap = false;
		bool mbSamplerHeap = false;
	};

	class FArdaVulkanFramebuffer final : public IArdaProviderObject
	{
	public:
		struct FArdaAttachment
		{
			FArdaProviderObjectRef mTexture;
			FArdaRHIFramebufferAttachment mDesc;
			vk::ImageAspectFlags mAspects;
			vk::UniqueImageView mView;
		};

		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		eastl::vector<FArdaAttachment> mColors;
		FArdaAttachment mDepth;
		vk::Extent2D mExtent;
		uint32_t mLayerCount = 0;
	};

	class FArdaVulkanPipeline final : public IArdaProviderObject
	{
	public:
		struct FArdaDescriptorSetGroup
		{
			uint32_t mRegisterSpace = 0;
			vk::DescriptorSetLayout mLayout;
			eastl::vector<FArdaProviderObjectRef> mLogicalLayouts;
			bool mbDescriptorHeap = false;
			uint32_t mHeapPushOffset = 0;
		};

		~FArdaVulkanPipeline() override
		{
			if (mPipeline)
			{
				mContext->mDevice.destroyPipeline(mPipeline);
			}
			if (mLayout)
			{
				mContext->mDevice.destroyPipelineLayout(mLayout);
			}
			for (vk::DescriptorSetLayout Layout : mOwnedSetLayouts)
			{
				if (Layout)
				{
					mContext->mDevice.destroyDescriptorSetLayout(Layout);
				}
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return reinterpret_cast<const void*>(static_cast<VkPipeline>(mPipeline));
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::Pipeline mPipeline;
		vk::PipelineLayout mLayout;
		vk::ShaderStageFlags mPushStages{};
		uint32_t mPushSize = 0;
		eastl::vector<FArdaDescriptorSetGroup> mSetGroups;
		eastl::vector<vk::DescriptorSetAndBindingMappingEXT> mDescriptorHeapMappings;
		eastl::vector<vk::DescriptorSetLayout> mOwnedSetLayouts;
		eastl::vector<FArdaProviderObjectRef> mRetainedLayouts;
		bool mbDescriptorHeapPipeline = false;
		bool mbDescriptorBufferPipeline = false;
	};

	inline void ApplyDescriptorHeapShaderMappings(FArdaVulkanPipeline& Pipeline,
	    eastl::vector<vk::PipelineShaderStageCreateInfo>& Stages,
	    vk::ShaderDescriptorSetAndBindingMappingInfoEXT& Info)
	{
		if (!Pipeline.mbDescriptorHeapPipeline)
		{
			return;
		}
		Info.mappingCount = static_cast<uint32_t>(Pipeline.mDescriptorHeapMappings.size());
		Info.pMappings = Pipeline.mDescriptorHeapMappings.data();
		for (auto& Stage : Stages)
		{
			Stage.pNext = &Info;
		}
	}

	inline void ApplyDescriptorStoragePipelineFlags(const FArdaVulkanPipeline& Pipeline,
	    const void*& PNext,
	    vk::PipelineCreateFlags2CreateInfo& Flags)
	{
		if (!Pipeline.mbDescriptorHeapPipeline && !Pipeline.mbDescriptorBufferPipeline)
		{
			return;
		}
		Flags.flags = Pipeline.mbDescriptorHeapPipeline ? vk::PipelineCreateFlagBits2::eDescriptorHeapEXT
		                                                : vk::PipelineCreateFlagBits2::eDescriptorBufferEXT;
		Flags.pNext = PNext;
		PNext = &Flags;
	}

	class FArdaVulkanRayTracingPipeline final : public IArdaProviderObject
	{
	public:
		struct FArdaExportGroup
		{
			eastl::string mExportName;
			uint32_t mGroupIndex = 0;
			FArdaProviderObjectRef mLocalBindingLayout;
		};

		~FArdaVulkanRayTracingPipeline() override
		{
			if (mPipeline)
			{
				mContext->mDevice.destroyPipeline(mPipeline);
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return reinterpret_cast<const void*>(static_cast<VkPipeline>(mPipeline));
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::Pipeline mPipeline;
		FArdaVulkanPipeline mBindings;
		eastl::vector<FArdaExportGroup> mExportGroups;
	};

	class FArdaVulkanShaderTableStorage final : public IArdaProviderObject
	{
	public:
		~FArdaVulkanShaderTableStorage() override
		{
			if (mMapped)
			{
				mContext->mDevice.unmapMemory(mMemory);
			}
			if (mBuffer)
			{
				mContext->mDevice.destroyBuffer(mBuffer);
			}
			if (mMemory)
			{
				mContext->mDevice.freeMemory(mMemory);
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		eastl::vector<FArdaProviderObjectRef> mRetainedObjects;
		void* mMapped = nullptr;
		vk::Buffer mBuffer;
		vk::DeviceMemory mMemory;
		vk::StridedDeviceAddressRegionKHR mRayGeneration;
		vk::StridedDeviceAddressRegionKHR mMiss;
		vk::StridedDeviceAddressRegionKHR mHit;
		vk::StridedDeviceAddressRegionKHR mCallable;
	};

	class FArdaVulkanShaderTable final : public IArdaProviderObject
	{
	public:
		struct FArdaRecord
		{
			bool mbWritten = false;
			EArdaRHIShaderTableRecordType mType = EArdaRHIShaderTableRecordType::RayGeneration;
			uint32_t mRecordIndex = 0;
			eastl::string mExportName;
			eastl::vector<uint8_t> mLocalArguments;
			uint32_t mUserData = 0;
			uint32_t mGeometrySegment = 0;
			FArdaProviderObjectRef mGeometry;
			FArdaProviderObjectRef mBindings;
		};

		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		FArdaProviderObjectRef mPipelineObject;
		FArdaVulkanRayTracingPipeline* mPipeline = nullptr;
		FArdaRHIShaderTableDesc mDesc;
		eastl::vector<FArdaRecord> mRecords;
		eastl::shared_ptr<FArdaVulkanShaderTableStorage> mStorage;
	};

	class FArdaVulkanQueueSignal final : public IArdaProviderObject
	{
	public:
		~FArdaVulkanQueueSignal() override
		{
			if (!mContext || !mContext->mDevice || !mFence)
			{
				return;
			}
			std::lock_guard<std::mutex> Lock(mMutex);
			if (mbArmed)
			{
				const auto Result = mContext->mDevice.waitForFences(1, &mFence, true, UINT64_MAX);
				if (Result != vk::Result::eSuccess && Result != vk::Result::eErrorDeviceLost)
				{
					mRetirement->mFence = mFence;
					mRetirement->mContext = mContext;
					RetireVulkanFence(eastl::move(mRetirement));
					return;
				}
			}
			mContext->mDevice.destroyFence(mFence);
		}

		const void* GetIdentity() const noexcept override
		{
			return reinterpret_cast<const void*>(static_cast<VkFence>(mFence));
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::Fence mFence;
		eastl::unique_ptr<FArdaVulkanContext::FArdaRetiredFence> mRetirement =
		    eastl::make_unique<FArdaVulkanContext::FArdaRetiredFence>();
		std::mutex mMutex;
		bool mbArmed = false;
	};

	class FArdaVulkanTimerQuery final : public TArdaTimerQueryBase<FArdaVulkanTimerQuery>
	{
	public:
		~FArdaVulkanTimerQuery() override
		{
			if (mContext && mContext->mDevice && mQueryPool)
			{
				mContext->mDevice.destroyQueryPool(mQueryPool);
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return reinterpret_cast<const void*>(static_cast<VkQueryPool>(mQueryPool));
		}

		FArdaRHIStatus RecordBeginLocked(vk::CommandBuffer CommandBuffer, uint32_t TimestampValidBits)
		{
			if (mContext->mbHostQueryReset)
			{
				mContext->mDevice.resetQueryPool(mQueryPool, 0, 2);
			}
			else
			{
				CommandBuffer.resetQueryPool(mQueryPool, 0, 2);
			}
			CommandBuffer.writeTimestamp2(vk::PipelineStageFlagBits2::eTopOfPipe, mQueryPool, 0);
			mTimestampValidBits = TimestampValidBits;
			return {};
		}

		void RecordEndLocked(vk::CommandBuffer CommandBuffer)
		{
			CommandBuffer.writeTimestamp2(vk::PipelineStageFlagBits2::eBottomOfPipe, mQueryPool, 1);
		}

		void OnSubmittedLocked(EArdaRHIQueueType Queue)
		{
			mCompletionTimeline = mContext->mQueueTimelines[GetArdaRHIQueueIndex(Queue)];
		}

		[[nodiscard]] TArdaRHIResult<bool> PollLocked()
		{
			if (mState == EArdaTimerQueryState::Complete)
			{
				return {true, {}};
			}
			if (mState != EArdaTimerQueryState::Submitted)
			{
				return {false, {}};
			}
			return VulkanTryResult<bool>(
			    [this]() -> TArdaRHIResult<bool>
			    {
				    if (!mCompletionTimeline ||
				        mContext->mDevice.getSemaphoreCounterValue(mCompletionTimeline) < mCompletionValue)
				    {
					    return {false, {}};
				    }
				    struct FArdaTimestampResult
				    {
					    uint64_t mTimestamp = 0;
					    uint64_t mAvailable = 0;
				    };
				    FArdaTimestampResult Results[2]{};
				    const vk::Result Result = mContext->mDevice.getQueryPoolResults(mQueryPool,
				        0,
				        2,
				        sizeof(Results),
				        Results,
				        sizeof(FArdaTimestampResult),
				        vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWithAvailability);
				    if (Result != vk::Result::eSuccess && Result != vk::Result::eNotReady)
				    {
					    return {false, VulkanFailure("Failed to poll a Vulkan timer query.", Result)};
				    }
				    if (!Results[0].mAvailable || !Results[1].mAvailable)
				    {
					    return {false, {}};
				    }
				    const uint64_t Elapsed =
				        ArdaTimestampElapsedTicks(Results[0].mTimestamp, Results[1].mTimestamp, mTimestampValidBits);
				    mSeconds = static_cast<float>(
				        static_cast<double>(Elapsed) * static_cast<double>(mTimestampPeriodNanoseconds) * 1.0e-9);
				    mState = EArdaTimerQueryState::Complete;
				    return {true, {}};
			    });
		}

		[[nodiscard]] TArdaRHIResult<float> ReadSecondsLocked() const noexcept
		{
			return {mSeconds, {}};
		}

		void OnResetLocked() noexcept
		{
			mCompletionTimeline = nullptr;
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::QueryPool mQueryPool;
		float mTimestampPeriodNanoseconds = 0.f;
		uint32_t mTimestampValidBits = 64;
		vk::Semaphore mCompletionTimeline;
	};

	struct FArdaVulkanCudaHandoff
	{
		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::Semaphore mReady, mDone;

		~FArdaVulkanCudaHandoff()
		{
			if (mReady)
			{
				mContext->mDevice.destroySemaphore(mReady);
			}
			if (mDone)
			{
				mContext->mDevice.destroySemaphore(mDone);
			}
		}

		TArdaRHIResult<eastl::shared_ptr<IArdaCudaSemaphore>> Import(vk::Semaphore Semaphore);
	};

	struct FArdaVulkanCommandRecording
	{
		struct FArdaSegment
		{
			vk::CommandBuffer mGraphics;
			eastl::shared_ptr<FArdaVulkanCudaHandoff> mHandoff;
			eastl::shared_ptr<IArdaCudaBatch> mCuda;
		};

		~FArdaVulkanCommandRecording()
		{
			if (mContext && mCommandPool)
			{
				mContext->mDevice.destroyCommandPool(mCommandPool);
			}
		}

		eastl::vector<FArdaSegment> mCudaSegments;
		bool mbSubmitted = false;
		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::CommandPool mCommandPool;
		vk::CommandBuffer mCommandBuffer;
		eastl::vector<FArdaProviderObjectRef> mRetainedObjects;
		eastl::vector<eastl::string> mMarkers;
		bool mbMarkersTruncated = false;
	};

	struct FArdaPendingSparseBinding
	{
		vk::UniqueFence mFence;
		FArdaProviderObjectRef mResource;
		TArdaSparseMappingSet<FArdaProviderObjectRef> mPreviousMappings;
		TArdaSparseMappingSet<FArdaProviderObjectRef> mAcceptedMappings;
	};

	struct FArdaPendingSubmission
	{
		uint64_t mValue = 0;
		eastl::shared_ptr<FArdaVulkanQueueSignal> mFenceLease;
		eastl::shared_ptr<FArdaVulkanCommandRecording> mRecording;
	};

	struct FArdaVulkanQuarantinedWork
	{
		eastl::shared_ptr<FArdaVulkanContext> mContext;
		eastl::vector<FArdaPendingSubmission> mSubmissions;
		eastl::vector<eastl::shared_ptr<FArdaPendingSparseBinding>> mSparseBindings;
		eastl::unique_ptr<FArdaVulkanQuarantinedWork> mNext;
	};

	class FArdaVulkanProviderDevice;

	class FArdaVulkanCommandList final : public IArdaGraphicsRuntimeCommandList, public IArdaCudaCommandListExtension
	{
	public:
		struct FArdaTextureTracking
		{
			FArdaVulkanTexture* mTexture = nullptr;
			eastl::vector<vk::ImageLayout> mLayouts;
			eastl::vector<EArdaRHIResourceState> mAbstractStates;
			eastl::vector<EArdaRHIResourceState> mExpectedStartStates;
			eastl::vector<vk::PipelineStageFlags2> mStageMasks;
			eastl::vector<vk::AccessFlags2> mAccessMasks;
			eastl::vector<uint8_t> mTouchedSubresources;
			uint32_t mQueueFamily = 0;
			bool mbQueueFamilyWritten = false;
		};

		struct FArdaBufferTracking
		{
			EArdaRHIResourceState mAbstractState = EArdaRHIResourceState::Unknown;
			vk::PipelineStageFlags2 mStageMask;
			vk::AccessFlags2 mAccessMask;
			bool mbKnown = false;
			uint32_t mQueueFamily = 0;
			EArdaRHIResourceState mExpectedStartState = EArdaRHIResourceState::Unknown;
			bool mbExpectedStartState = false;
		};

		bool IsOpen() const noexcept override
		{
			return mbOpen;
		}

		FArdaVulkanCommandList(FArdaVulkanProviderDevice& Device, EArdaRHIQueueType Queue)
		    : mDevice(Device),
		      mQueue(Queue)
		{
		}

		~FArdaVulkanCommandList() override;
		FArdaRHIStatus Initialize();
		FArdaRHIStatus Open() override;
		FArdaRHIStatus Close() override;
		FArdaRHIStatus Reset() override;

		void* QueryExtension(const char* ExtensionId) noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaCommandListExtensionId) == 0
			    ? static_cast<IArdaCudaCommandListExtension*>(this)
			    : nullptr;
		}

		const void* QueryExtension(const char* ExtensionId) const noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaCommandListExtensionId) == 0
			    ? static_cast<const IArdaCudaCommandListExtension*>(this)
			    : nullptr;
		}

		FArdaRHIStatus DispatchCuda(const eastl::vector<FArdaProviderCudaBinding>&,
		    const eastl::vector<FArdaCudaKernel>&) override;
		FArdaRHIStatus WriteBuffer(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const void*,
		    size_t,
		    uint64_t) override;
		FArdaRHIStatus CopyBuffer(const FArdaProviderObjectRef&,
		    uint64_t,
		    const FArdaProviderObjectRef&,
		    uint64_t,
		    uint64_t) override;
		FArdaRHIStatus CopyTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus CopyBufferToTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaRHITextureBufferLayout&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus CopyTextureToBuffer(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaRHITextureBufferLayout&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus ResolveTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus CopyTextureToStaging(const FArdaProviderObjectRef&,
		    const FArdaRHIStagingTextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus CopyTextureFromStaging(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIStagingTextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus ClearTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    const FArdaRHIColor&) override;
		FArdaRHIStatus ClearTextureUInt(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    uint32_t) override;
		FArdaRHIStatus ClearBufferUInt(const FArdaProviderObjectRef&, const FArdaRHIBufferDesc&, uint32_t) override;
		FArdaRHIStatus ClearColorTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    const vk::ClearColorValue&);
		FArdaRHIStatus ClearDepthStencilTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    bool,
		    float,
		    bool,
		    uint8_t) override;
		FArdaRHIStatus SetTextureState(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    EArdaRHIResourceState) override;
		FArdaRHIStatus SetBufferState(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    EArdaRHIResourceState) override;
		FArdaRHIStatus TransitionTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureTransitionDesc&) override;
		FArdaRHIStatus TransitionBuffer(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaRHIBufferTransitionDesc&) override;

		void SetAutomaticBarriers(bool Enabled) override
		{
			mbAutomaticBarriers = Enabled;
		}

		FArdaRHIStatus BeginTrackingTextureState(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    EArdaRHIResourceState) override;
		FArdaRHIStatus BeginTrackingBufferState(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    EArdaRHIResourceState) override;
		TArdaRHIResult<FArdaRHINativeResourceState> QueryTextureState(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&) const override;
		TArdaRHIResult<FArdaRHINativeResourceState> QueryBufferState(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&) const override;
		FArdaRHIStatus SetUAVBarriersForTexture(const FArdaProviderObjectRef&, bool) override;
		FArdaRHIStatus SetUAVBarriersForBuffer(const FArdaProviderObjectRef&, bool) override;

		void CommitBarriers() override
		{
		}

		FArdaRHIStatus AliasingBarrier(const FArdaProviderObjectRef&, const FArdaProviderObjectRef&) override;
		FArdaRHIStatus SetGraphicsState(const FArdaProviderGraphicsState&) override;
		FArdaRHIStatus SetComputeState(const FArdaProviderComputeState&) override;
		FArdaRHIStatus SetMeshletState(const FArdaProviderMeshletState&) override;
		FArdaRHIStatus SetRayTracingState(const FArdaProviderRayTracingState&) override;
		FArdaRHIStatus SetPushConstants(const void*, size_t) override;
		FArdaRHIStatus Draw(const FArdaRHIDrawArguments&) override;
		FArdaRHIStatus DrawIndexed(const FArdaRHIDrawArguments&) override;
		FArdaRHIStatus DrawIndirect(const FArdaProviderObjectRef&, uint64_t, uint32_t, uint32_t) override;
		FArdaRHIStatus DrawIndexedIndirect(const FArdaProviderObjectRef&, uint64_t, uint32_t, uint32_t) override;
		FArdaRHIStatus Dispatch(uint32_t, uint32_t, uint32_t) override;
		FArdaRHIStatus DispatchIndirect(const FArdaProviderObjectRef&, uint64_t) override;
		FArdaRHIStatus DispatchMesh(uint32_t, uint32_t, uint32_t) override;
		FArdaRHIStatus DispatchRays(uint32_t, uint32_t, uint32_t) override;
		FArdaRHIStatus DispatchRaysIndirect(const FArdaProviderObjectRef&, uint64_t) override;
		FArdaRHIStatus SetAccelStructState(const FArdaProviderObjectRef&, EArdaRHIResourceState) override;
		TArdaRHIResult<FArdaRHINativeResourceState> QueryAccelStructState(const FArdaProviderObjectRef&) const override;
		FArdaRHIStatus BuildBottomLevelAccelStruct(const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderRayTracingGeometry>&,
		    EArdaRHIAccelStructBuildFlags) override;
		FArdaRHIStatus BuildTopLevelAccelStruct(const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderRayTracingInstance>&,
		    EArdaRHIAccelStructBuildFlags) override;
		FArdaRHIStatus BuildTopLevelAccelStructFromBuffer(const FArdaProviderObjectRef&,
		    const FArdaProviderObjectRef&,
		    uint64_t,
		    size_t,
		    EArdaRHIAccelStructBuildFlags) override;
		FArdaRHIStatus CopyAccelStruct(const FArdaProviderObjectRef&, const FArdaProviderObjectRef&) override;
		FArdaRHIStatus CompactAccelStruct(const FArdaProviderObjectRef&, const FArdaProviderObjectRef&) override;
		FArdaRHIStatus RecordAccelStructCopy(const FArdaProviderObjectRef& Destination,
		    const FArdaProviderObjectRef& Source,
		    vk::CopyAccelerationStructureModeKHR Mode);
		FArdaRHIStatus BuildOpacityMicromap(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus CompactOpacityMicromap(const FArdaProviderObjectRef&, const FArdaProviderObjectRef&) override;
		TArdaRHIResult<FArdaRHINativeResourceState> QueryOpacityMicromapState(
		    const FArdaProviderObjectRef&) const override;
		FArdaRHIStatus BeginTimerQuery(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus EndTimerQuery(const FArdaProviderObjectRef&) override;

		void BeginMarker(const char* Name) override
		{
			if (mRecording)
			{
				AppendDiagnosticMarker(mRecording->mMarkers, mRecording->mbMarkersTruncated, Name, 1024);
			}
		}

		void EndMarker() override
		{
		}

		vk::CommandBuffer GetCommandBuffer() const noexcept
		{
			return mRecording ? mRecording->mCommandBuffer : vk::CommandBuffer{};
		}

		eastl::shared_ptr<FArdaVulkanCommandRecording> GetRecording() const
		{
			return mRecording;
		}

		[[nodiscard]] FArdaRHIStatus ValidateTrackedStartStates() const;
		[[nodiscard]] FArdaRHIStatus ValidateTimerQueries() const;
		void MarkTimerQueriesSubmitted(EArdaRHIQueueType Queue, uint64_t Value);
		void CommitTrackedStates();

	private:
		FArdaRHIStatus CreateRecording();

		void Retain(const FArdaProviderObjectRef& Object)
		{
			if (Object && mRecording)
			{
				mRecording->mRetainedObjects.push_back(Object);
			}
		}

		void EndRendering();
		FArdaRHIStatus RecordCudaSegment(const eastl::vector<FArdaProviderCudaBinding>&,
		    const eastl::vector<FArdaCudaKernel>&,
		    const eastl::vector<uint64_t>&);
		void CudaOwnershipBarrier(const eastl::vector<FArdaProviderCudaBinding>&, bool bRelease);
		void GlobalBarrier();
		FArdaRHIStatus CopyStagingTexture(bool bToTexture,
		    const FArdaProviderObjectRef& TextureObject,
		    const FArdaRHITextureDesc& TextureDesc,
		    const FArdaRHITextureSlice& TextureSlice,
		    const FArdaProviderObjectRef& StagingObject,
		    const FArdaRHIStagingTextureDesc& StagingDesc,
		    const FArdaRHITextureSlice& StagingSlice,
		    const FArdaRHITextureCopyExtent& CopyExtent);
		FArdaRHIStatus CopyTextureBuffer(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaRHITextureBufferLayout&,
		    const FArdaRHITextureCopyExtent&,
		    bool);
		FArdaTextureTracking& GetTextureTracking(FArdaVulkanTexture&, const FArdaRHITextureDesc&);
		FArdaBufferTracking& GetBufferTracking(FArdaVulkanBuffer& Buffer);
		FArdaProviderObjectResult AllocateInternalBuffer(const FArdaRHIBufferDesc& Desc);
		FArdaRHIStatus RestoreInternalBufferState(const FArdaProviderObjectRef& Object,
		    const FArdaRHIBufferDesc& Desc,
		    vk::PipelineStageFlags2 Stages,
		    vk::AccessFlags2 Access);
		template <typename ClearOperation>
		FArdaRHIStatus ClearTextureWithStateRestore(const FArdaProviderObjectRef& Object,
		    const FArdaRHITextureDesc& Desc,
		    const FArdaRHITextureSubresourceRange& InputRange,
		    ClearOperation&& Clear);
		FArdaRHIStatus TransitionTextureLayout(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    EArdaRHIResourceState);
		FArdaRHIStatus BindSets(const FArdaVulkanPipeline&,
		    const eastl::vector<FArdaProviderObjectRef>&,
		    vk::PipelineBindPoint);
		FArdaRHIStatus BindRayTracingState(const FArdaProviderRayTracingState&,
		    const eastl::shared_ptr<FArdaVulkanShaderTableStorage>&);
		FArdaRHIStatus EnsureRendering();
		FArdaRHIStatus RecordAccelStructBuild(const FArdaProviderObjectRef&,
		    vk::AccelerationStructureBuildGeometryInfoKHR&,
		    const eastl::vector<vk::AccelerationStructureBuildRangeInfoKHR>&,
		    EArdaRHIAccelStructBuildFlags);
		void CancelTimerQueries();

		FArdaVulkanProviderDevice& mDevice;
		EArdaRHIQueueType mQueue = EArdaRHIQueueType::Graphics;
		eastl::shared_ptr<FArdaVulkanCommandRecording> mRecording;
		vk::CommandBuffer mCommandBuffer;
		eastl::vector<FArdaProviderObjectRef> mTimerQueries;
		FArdaVulkanPipeline* mBoundGraphics = nullptr;
		FArdaVulkanPipeline* mBoundCompute = nullptr;
		std::function<FArdaRHIStatus()> mRestoreState;
		eastl::vector<uint8_t> mPushConstants;
		std::unordered_map<const void*, FArdaTextureTracking> mTextureStates;
		std::unordered_map<FArdaVulkanBuffer*, FArdaBufferTracking> mBufferStates;
		std::unordered_map<FArdaVulkanAccelStruct*, FArdaAccelStructTracking> mAccelStructStates;
		std::unordered_map<FArdaVulkanOpacityMicromap*, FArdaAccelStructTracking> mOpacityMicromapStates;
		FArdaVulkanRayTracingPipeline* mBoundRayTracing = nullptr;
		FArdaVulkanShaderTableStorage* mBoundShaderTable = nullptr;
		bool mbOpen = false;
		bool mbNeedsReset = false;
		FArdaRHIStatus mRecordingError;
		bool mbRendering = false;
		FArdaVulkanFramebuffer* mRenderingFramebuffer = nullptr;
		bool mbAutomaticBarriers = true;
		bool mbDescriptorHeapsBound = false;
	};

	class FArdaVulkanProviderDevice final : public IArdaGraphicsRuntimeDevice, public IArdaCudaDeviceExtension
	{
	public:
		FArdaVulkanProviderDevice(eastl::shared_ptr<FArdaVulkanContext> Context,
		    std::filesystem::path PipelineCacheDirectory,
		    IArdaDiagnosticCallback* DiagnosticCallback)
		    : mContext(eastl::move(Context)),
		      mPipelineCacheDirectory(eastl::move(PipelineCacheDirectory)),
		      mDiagnosticCallback(DiagnosticCallback)
		{
		}

		~FArdaVulkanProviderDevice() override;
		FArdaRHIStatus Initialize(eastl::shared_ptr<FArdaBackendFeatureList> BackendFeatures);

		void* QueryExtension(const char* ExtensionId) noexcept override
		{
			if (!ExtensionId)
			{
				return nullptr;
			}
			if (std::strcmp(ExtensionId, ArdaCudaDeviceExtensionId) == 0)
			{
				return static_cast<IArdaCudaDeviceExtension*>(this);
			}
			if (std::strcmp(ExtensionId, "arda.vulkan.dispatch_loader.v1") == 0)
			{
				return &VULKAN_HPP_DEFAULT_DISPATCHER;
			}
			return nullptr;
		}

		const void* QueryExtension(const char* ExtensionId) const noexcept override
		{
			if (!ExtensionId)
			{
				return nullptr;
			}
			if (std::strcmp(ExtensionId, ArdaCudaDeviceExtensionId) == 0)
			{
				return static_cast<const IArdaCudaDeviceExtension*>(this);
			}
			if (std::strcmp(ExtensionId, "arda.vulkan.dispatch_loader.v1") == 0)
			{
				return &VULKAN_HPP_DEFAULT_DISPATCHER;
			}
			return nullptr;
		}

		FArdaRHIStatus ValidateExternalComputeTexture(const FArdaRHITextureDesc& Desc) const override
		{
			return ValidateArdaCudaTextureForCapabilities(Desc, mContext->mCudaCapabilities);
		}

		FArdaRHIStatus ValidateExternalComputeBuffer(const FArdaRHIBufferDesc& Desc) const override
		{
			return ValidateArdaCudaBufferForCapabilities(Desc, mContext->mCudaCapabilities);
		}

		FArdaCudaCapabilities GetCudaCapabilities() const override
		{
			return mContext->mCudaCapabilities;
		}

		const FArdaRHICapabilities& GetCapabilities() const noexcept override
		{
			return mCapabilities;
		}

		FArdaRHIFormatSupport QueryFormatSupport(EArdaRHIFormat) const noexcept override;
		TArdaRHIResult<FArdaRHIDiagnosticSnapshot> CaptureDiagnosticSnapshot() const override;

		const char* GetTextureImportTypeName() const noexcept override
		{
			return "vulkan.image";
		}

		const char* GetBufferImportTypeName() const noexcept override
		{
			return "vulkan.buffer";
		}

		FArdaProviderObjectResult CreateTexture(const FArdaRHITextureDesc&) override;
		FArdaProviderObjectResult CreateBuffer(const FArdaRHIBufferDesc&) override;
		FArdaProviderObjectResult CreateHeap(const FArdaRHIHeapDesc&) override;
		bool CanReuseTexture(const FArdaProviderObjectRef&, const FArdaRHITextureDesc&) const noexcept override;
		bool CanReuseBuffer(const FArdaProviderObjectRef&, const FArdaRHIBufferDesc&) const noexcept override;
		bool CanReuseBufferForQueue(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    EArdaRHIQueueType) const noexcept override;
		TArdaRHIResult<FArdaRHIMemoryRequirements> QueryTextureMemoryRequirements(const FArdaRHITextureDesc&) override;
		TArdaRHIResult<FArdaRHIMemoryRequirements> QueryBufferMemoryRequirements(const FArdaRHIBufferDesc&) override;
		TArdaRHIResult<FArdaRHIMemoryRequirements> GetTextureMemoryRequirements(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&) override;
		TArdaRHIResult<FArdaRHIMemoryRequirements> GetBufferMemoryRequirements(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&) override;
		FArdaRHIStatus BindTextureMemory(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaProviderObjectRef&,
		    uint64_t) override;
		FArdaRHIStatus BindBufferMemory(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaProviderObjectRef&,
		    uint64_t) override;
		TArdaRHIResult<FArdaRHITextureTiling> GetTextureTiling(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus UpdateTextureTileMappings(const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderTextureTileMapping>&,
		    EArdaRHIQueueType) override;
		FArdaRHIStatus UpdateBufferTileMappings(const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderBufferTileMapping>&,
		    EArdaRHIQueueType) override;
		FArdaRHIStatus CommitReservedResource(const FArdaProviderObjectRef&,
		    bool,
		    uint64_t,
		    EArdaRHIQueueType) override;
		TArdaRHIResult<FArdaRHIStreamingBudget> QueryStreamingBudget(bool) const override;
		FArdaProviderObjectResult CreateStagingTexture(const FArdaRHIStagingTextureDesc&) override;
		TArdaRHIResult<FArdaRHIStagingTextureMapping> MapStagingTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureSlice&,
		    EArdaRHICpuAccess) override;
		FArdaRHIStatus UnmapStagingTexture(const FArdaProviderObjectRef&) override;
		TArdaRHIResult<void*> MapBuffer(const FArdaProviderObjectRef&, uint64_t, size_t) override;
		void UnmapBuffer(const FArdaProviderObjectRef&) noexcept override;
		FArdaProviderObjectResult ImportTexture(const FArdaRHINativeTextureImportDesc&) override;
		FArdaProviderObjectResult ImportBuffer(const FArdaRHINativeBufferImportDesc&) override;
		FArdaProviderObjectResult CreateSampler(const FArdaRHISamplerDesc&) override;
		FArdaProviderObjectResult CreateShader(const FArdaRHIShaderDesc&) override;
		FArdaProviderObjectResult CreateBindingLayout(const FArdaRHIBindingLayoutDesc&) override;
		FArdaProviderObjectResult CreateBindlessLayout(const FArdaRHIBindlessLayoutDesc&,
		    const FArdaRHIBindingLayoutDesc&) override;
		FArdaProviderObjectResult CreateBindingSet(const FArdaRHIBindingSetDesc&,
		    const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderBinding>&) override;
		FArdaProviderObjectResult CreateFramebuffer(const FArdaProviderFramebufferCreateInfo&) override;
		FArdaProviderObjectResult CreateGraphicsPipeline(const FArdaProviderGraphicsPipelineCreateInfo&) override;
		FArdaProviderObjectResult CreateComputePipeline(const FArdaProviderComputePipelineCreateInfo&) override;
		FArdaProviderObjectResult CreateMeshletPipeline(const FArdaProviderMeshletPipelineCreateInfo&) override;
		FArdaProviderObjectResult CreateRayTracingPipeline(const FArdaProviderRayTracingPipelineCreateInfo&) override;
		FArdaProviderObjectResult CreateShaderTable(const FArdaProviderObjectRef&,
		    const FArdaRHIShaderTableDesc&) override;
		TArdaRHIResult<FArdaRHIAccelStructMemoryRequirements> GetAccelStructBuildMemoryRequirements(
		    const FArdaRHIAccelStructDesc&,
		    const eastl::vector<FArdaProviderRayTracingGeometry>&) override;
		FArdaProviderObjectResult CreateAccelStruct(const FArdaRHIAccelStructDesc&,
		    const FArdaRHIAccelStructMemoryRequirements&) override;
		FArdaProviderObjectResult CreateOpacityMicromap(const FArdaRHIOpacityMicromapDesc&,
		    const FArdaProviderObjectRef&,
		    const FArdaProviderObjectRef&) override;
		TArdaRHIResult<uint64_t> GetOpacityMicromapCompactedSize(const FArdaProviderObjectRef&) override;
		TArdaRHIResult<uint64_t> GetAccelStructCompactedSize(const FArdaProviderObjectRef&) override;
		uint64_t GetAccelStructDeviceAddress(const FArdaProviderObjectRef&) const noexcept override;
		uint64_t GetOpacityMicromapDeviceAddress(const FArdaProviderObjectRef&) const noexcept override;
		FArdaRHIStatus SetShaderTableRecord(const FArdaProviderObjectRef&,
		    const FArdaRHIShaderTableRecordDesc&,
		    const FArdaProviderObjectRef&,
		    const FArdaProviderObjectRef&) override;
		FArdaRHIStatus CommitShaderTable(const FArdaProviderObjectRef&) override;
		FArdaProviderObjectResult CreateEventQuery() override;
		FArdaProviderObjectResult CreateTimerQuery() override;
		FArdaProviderObjectResult CreateGpuFence() override;
		FArdaRHIStatus SignalEventQuery(const FArdaProviderObjectRef&, EArdaRHIQueueType) override;
		TArdaRHIResult<bool> PollEventQuery(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus WaitEventQuery(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus ResetEventQuery(const FArdaProviderObjectRef&) override;
		TArdaRHIResult<bool> PollTimerQuery(const FArdaProviderObjectRef&) override;
		TArdaRHIResult<float> GetTimerQuerySeconds(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus ResetTimerQuery(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus SignalGpuFence(const FArdaProviderObjectRef&, EArdaRHIQueueType) override;
		TArdaRHIResult<bool> PollGpuFence(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus WaitGpuFence(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus ResetGpuFence(const FArdaProviderObjectRef&) override;
		TArdaRHIResult<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>> CreateCommandList(EArdaRHIQueueType,
		    bool) override;
		TArdaRHIResult<uint64_t> ExecuteCommandList(IArdaGraphicsRuntimeCommandList&, EArdaRHIQueueType) override;
		FArdaRHIStatus QueueWait(EArdaRHIQueueType, EArdaRHIQueueType, uint64_t) override;
		FArdaRHIStatus WaitForSubmission(uint64_t) override;
		TArdaRHIResult<bool> PollSubmission(uint64_t) override;
		FArdaRHIStatus WaitForIdle() override;
		void RunGarbageCollection() override;
		FArdaProviderLifetimeStats GetLifetimeStats() const noexcept override;
		void FlushPipelineCache() noexcept override;

		TArdaRHIResult<vk::PipelineLayout> CreatePipelineLayout(const eastl::vector<FArdaProviderObjectRef>&,
		    FArdaVulkanPipeline&);
		FArdaProviderObjectResult CreateMergedBindingSet(vk::DescriptorSetLayout,
		    const eastl::vector<FArdaProviderObjectRef>&,
		    const eastl::vector<FArdaProviderObjectRef>&);

		eastl::shared_ptr<FArdaVulkanContext> GetContext() const
		{
			return mContext;
		}

	private:
		template <typename PipelineInfo>
		FArdaProviderObjectResult CreateRasterPipeline(const PipelineInfo& Info);
		FArdaRHIStatus SubmitSparseBinding(const FArdaProviderObjectRef& Resource,
		    FArdaVulkanSparseState& State,
		    TArdaSparseMappingSet<FArdaProviderObjectRef> Mappings,
		    const vk::BindSparseInfo& Info,
		    EArdaRHIQueueType Queue,
		    bool bOpaquePrefix = false);

		eastl::unique_ptr<FArdaVulkanQuarantinedWork> mQuarantine = eastl::make_unique<FArdaVulkanQuarantinedWork>();
		FArdaRHICapabilities mCapabilities;
		vk::DeviceSize mStorageBufferOffsetAlignment = 1;
		vk::DeviceSize mUniformBufferOffsetAlignment = 1;
		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::PipelineCache mPipelineCache;
		std::filesystem::path mPipelineCacheDirectory;
		IArdaDiagnosticCallback* mDiagnosticCallback = nullptr;
		std::mutex mPipelineCacheMutex;
		mutable std::mutex mSubmissionMutex;
		eastl::vector<FArdaPendingSubmission> mPendingSubmissions;
		std::mutex mSparseBindingMutex;
		eastl::vector<eastl::shared_ptr<FArdaPendingSparseBinding>> mPendingSparseBindings;
		bool mbPipelineCacheDirty = false;
	};
}

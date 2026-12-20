#include "ArdaVulkanInternal.h"
#include "CUDA/ArdaCudaHostInteropAbi.h"

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

namespace arda::vk_detail
{
	eastl::shared_ptr<FArdaBackendFeatureList> ProbeVulkanBackendFeatures(vk::PhysicalDevice Physical,
	    uint32_t ApiVersion,
	    const std::vector<vk::ExtensionProperties>& Extensions)
	{
		auto Features = eastl::make_shared<FArdaBackendFeatureList>();
		const auto Report = [&Features](const char* Name, bool Supported)
		{
			// Core and extension paths can report the same capability.
			if (Supported || !Features->Find(Name))
			{
				Features->Add(Name, Supported);
			}
		};
		const auto HasExtension = [&Extensions](const char* Name)
		{
			return eastl::any_of(Extensions.begin(),
			    Extensions.end(),
			    [Name](const vk::ExtensionProperties& Extension)
			    {
				    return std::strcmp(Extension.extensionName.data(), Name) == 0;
			    });
		};

		// Physical-device support is independent of logical device enablement.
		const auto CoreFeatures = Physical.getFeatures();
		const auto Query = [Physical](void* Next)
		{
			// Query each structure independently so aggregate core structures and their
			// individual feature structures do not share a chain.
			vk::PhysicalDeviceFeatures2 Result;
			Result.pNext = Next;
			Physical.getFeatures2(&Result);
		};
#include "ArdaVulkanFeatureQueries.inl"
		Report("rendering.conservative-rasterization.hardware-support", false);
		Report("rendering.variable-rate-shading.hardware-support",
		    Features->Supports("rendering.variable-rate-shading.per-draw") ||
		        Features->Supports("rendering.variable-rate-shading.per-primitive") ||
		        Features->Supports("rendering.variable-rate-shading.attachment"));
		if (HasExtension(VK_EXT_SAMPLE_LOCATIONS_EXTENSION_NAME))
		{
			vk::PhysicalDeviceSampleLocationsPropertiesEXT SampleLocations;
			vk::PhysicalDeviceProperties2 Properties;
			Properties.pNext = &SampleLocations;
			Physical.getProperties2(&Properties);
			const bool Supported = bool(SampleLocations.sampleLocationSampleCounts);
			Report("rendering.programmable-sample-locations", Supported);
			Report("rendering.per-pixel-sample-locations",
			    Supported && SampleLocations.maxSampleLocationGridSize.width >= 2 &&
			        SampleLocations.maxSampleLocationGridSize.height >= 2);
		}
		return Features;
	}

	FArdaAdapterInfo DescribeVulkanAdapter(VkPhysicalDevice Physical, const vk::detail::DispatchLoaderDynamic& Dispatch)
	{
		VkPhysicalDeviceIDProperties Identity{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
		VkPhysicalDeviceProperties2 Properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
		Properties.pNext = &Identity;
		Dispatch.vkGetPhysicalDeviceProperties2(Physical, &Properties);
		VkPhysicalDeviceMemoryProperties Memory{};
		Dispatch.vkGetPhysicalDeviceMemoryProperties(Physical, &Memory);

		FArdaAdapterInfo Info;
		Info.mId.mBackendName = "native-vulkan";
		Info.mId.mValue = "uuid:";
		constexpr char HexDigits[] = "0123456789abcdef";
		for (const uint8_t Byte : Identity.deviceUUID)
		{
			Info.mId.mValue.push_back(HexDigits[Byte >> 4]);
			Info.mId.mValue.push_back(HexDigits[Byte & 15]);
		}
		Info.mName = Properties.properties.deviceName;
		Info.mVendorId = Properties.properties.vendorID;
		Info.mDeviceId = Properties.properties.deviceID;
		Info.mbSoftware = Properties.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
		for (uint32_t Index = 0; Index < Memory.memoryHeapCount; ++Index)
		{
			if (Memory.memoryHeaps[Index].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
			{
				Info.mDeviceLocalMemoryBytes += Memory.memoryHeaps[Index].size;
			}
		}
		return Info;
	}

	TArdaRHIResult<eastl::vector<FArdaAdapterInfo>> EnumerateVulkanAdapters()
	{
		// Discovery owns a separate dispatcher so it cannot replace live devices' entry points.
		struct FArdaVulkanAdapterDiscovery
		{
			vk::detail::DynamicLoader mLoader;
			vk::detail::DispatchLoaderDynamic mDispatch;
			VkInstance mInstance = VK_NULL_HANDLE;

			~FArdaVulkanAdapterDiscovery()
			{
				if (mInstance)
				{
					mDispatch.vkDestroyInstance(mInstance, nullptr);
				}
			}
		};

		try
		{
			FArdaVulkanAdapterDiscovery Discovery;
			const auto GetInstanceProcAddr =
			    Discovery.mLoader.getProcAddress<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr");
			if (!GetInstanceProcAddr)
			{
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "The Vulkan loader is unavailable.")};
			}
			Discovery.mDispatch.init(GetInstanceProcAddr);
			uint32_t LoaderVersion = VK_API_VERSION_1_0;
			if (Discovery.mDispatch.vkEnumerateInstanceVersion)
			{
				const auto Result = Discovery.mDispatch.vkEnumerateInstanceVersion(&LoaderVersion);
				if (Result != VK_SUCCESS)
				{
					return {{},
					    VulkanFailure("Cannot query the Vulkan loader version.", static_cast<vk::Result>(Result))};
				}
			}
			if (LoaderVersion < VK_API_VERSION_1_3)
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "Vulkan adapter discovery requires Vulkan 1.3 or newer.")};
			}
			VkApplicationInfo Application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
			Application.apiVersion = VK_API_VERSION_1_3;
			VkInstanceCreateInfo InstanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
			InstanceInfo.pApplicationInfo = &Application;
			const auto CreateResult =
			    Discovery.mDispatch.vkCreateInstance(&InstanceInfo, nullptr, &Discovery.mInstance);
			if (CreateResult != VK_SUCCESS)
			{
				return {{},
				    VulkanFailure("Cannot create a Vulkan adapter discovery instance.",
				        static_cast<vk::Result>(CreateResult))};
			}
			Discovery.mDispatch.init(vk::Instance(Discovery.mInstance));

			eastl::vector<VkPhysicalDevice> PhysicalDevices;
			VkResult Result;
			do
			{
				uint32_t Count = 0;
				Result = Discovery.mDispatch.vkEnumeratePhysicalDevices(Discovery.mInstance, &Count, nullptr);
				if (Result != VK_SUCCESS)
				{
					return {{}, VulkanFailure("Cannot enumerate Vulkan adapters.", static_cast<vk::Result>(Result))};
				}
				if (Count == 0)
				{
					return {{}, {}};
				}
				PhysicalDevices.resize(Count);
				Result =
				    Discovery.mDispatch.vkEnumeratePhysicalDevices(Discovery.mInstance, &Count, PhysicalDevices.data());
				PhysicalDevices.resize(Count);
			} while (Result == VK_INCOMPLETE);
			if (Result != VK_SUCCESS)
			{
				return {{}, VulkanFailure("Cannot enumerate Vulkan adapters.", static_cast<vk::Result>(Result))};
			}

			eastl::vector<FArdaAdapterInfo> Adapters;
			for (const auto Physical : PhysicalDevices)
			{
				Adapters.push_back(DescribeVulkanAdapter(Physical, Discovery.mDispatch));
			}
			return {eastl::move(Adapters), {}};
		}
		catch (const std::exception& Error)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what())};
		}
	}

	VKAPI_ATTR vk::Bool32 VKAPI_CALL VulkanDebugCallback(vk::DebugUtilsMessageSeverityFlagBitsEXT MessageSeverity,
	    vk::DebugUtilsMessageTypeFlagsEXT,
	    const vk::DebugUtilsMessengerCallbackDataEXT* CallbackData,
	    void* UserData) noexcept
	{
		auto* CallbackSlot = static_cast<std::atomic<IArdaDiagnosticCallback*>*>(UserData);
		IArdaDiagnosticCallback* Callback = CallbackSlot ? CallbackSlot->load(std::memory_order_acquire) : nullptr;
		if (!Callback)
		{
			return VK_FALSE;
		}
		EArdaDiagnosticSeverity Severity = EArdaDiagnosticSeverity::Info;
		if (MessageSeverity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eError)
		{
			Severity = EArdaDiagnosticSeverity::Error;
		}
		else if (MessageSeverity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning)
		{
			Severity = EArdaDiagnosticSeverity::Warning;
		}
		try
		{
			Callback->Message(Severity,
			    CallbackData && CallbackData->pMessage ? CallbackData->pMessage
			                                           : "Vulkan validation emitted an empty diagnostic.");
		}
		catch (...)
		{
			// Diagnostics must never unwind through a Vulkan callback.
		}
		return VK_FALSE;
	}

	namespace
	{
		template <typename TInfo, typename TFn>
		auto ExportVulkanCudaHandle(vk::Device Device,
		    const char* ProcName,
		    const TInfo& Info,
		    const char* Operation,
		    TFn&& ImportFn) -> decltype(ImportFn(static_cast<void*>(nullptr)))
		{
			using FArdaResult = decltype(ImportFn(static_cast<void*>(nullptr)));
			void* Handle = nullptr;
#if defined(_WIN32)
			using FArdaExportFn = VkResult(VKAPI_PTR*)(VkDevice, const TInfo*, HANDLE*);
			auto Export = reinterpret_cast<FArdaExportFn>(Device.getProcAddr(ProcName));
			if (!Export)
			{
				return FArdaResult{{},
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Vulkan handle export is unavailable.")};
			}
			const VkResult Result = Export(Device, &Info, &Handle);
#else
			using FArdaExportFn = VkResult(VKAPI_PTR*)(VkDevice, const TInfo*, int*);
			auto Export = reinterpret_cast<FArdaExportFn>(Device.getProcAddr(ProcName));
			if (!Export)
			{
				return FArdaResult{{},
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Vulkan FD export is unavailable.")};
			}
			int Fd = -1;
			const VkResult Result = Export(Device, &Info, &Fd);
			Handle = reinterpret_cast<void*>(static_cast<intptr_t>(Fd));
#endif
			if (Result != VK_SUCCESS)
			{
				return FArdaResult{{}, VulkanFailure(Operation, static_cast<vk::Result>(Result))};
			}
			auto Imported = ImportFn(Handle);
#if defined(_WIN32)
			CloseHandle(Handle);
#endif
			return Imported;
		}
	}

	TArdaRHIResult<eastl::shared_ptr<IArdaCudaMapping>> FArdaVulkanContext::ImportCudaMemory(vk::DeviceMemory Memory,
	    uint64_t AllocationSize,
	    uint64_t BufferSize,
	    const FArdaRHITextureDesc* Texture)
	{
#if defined(_WIN32)
		VkMemoryGetWin32HandleInfoKHR Info{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR,
		    nullptr,
		    Memory,
		    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT};
		constexpr const char* Proc = "vkGetMemoryWin32HandleKHR";
#else
		VkMemoryGetFdInfoKHR Info{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
		    nullptr,
		    Memory,
		    VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		constexpr const char* Proc = "vkGetMemoryFdKHR";
#endif
		return ExportVulkanCudaHandle(mDevice,
		    Proc,
		    Info,
		    "Export CUDA allocation",
		    [&](void* Handle)
		    {
			    return mCudaContext->ImportMemory(Handle, AllocationSize, BufferSize, Texture);
		    });
	}

	TArdaRHIResult<eastl::shared_ptr<IArdaCudaSemaphore>> FArdaVulkanCudaHandoff::Import(vk::Semaphore Semaphore)
	{
#if defined(_WIN32)
		VkSemaphoreGetWin32HandleInfoKHR Info{VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR,
		    nullptr,
		    Semaphore,
		    VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT};
		constexpr const char* Proc = "vkGetSemaphoreWin32HandleKHR";
#else
		VkSemaphoreGetFdInfoKHR Info{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
		    nullptr,
		    Semaphore,
		    VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
		constexpr const char* Proc = "vkGetSemaphoreFdKHR";
#endif
		return ExportVulkanCudaHandle(mContext->mDevice,
		    Proc,
		    Info,
		    "Export CUDA semaphore",
		    [&](void* Handle)
		    {
			    return mContext->mCudaContext->ImportSemaphore(Handle);
		    });
	}

	struct FArdaVulkanQuarantine
	{
		std::mutex mMutex;
		eastl::unique_ptr<FArdaVulkanQuarantinedWork> mEntries;
		eastl::unique_ptr<FArdaVulkanContext::FArdaRetiredFence> mFences;
	};

	FArdaVulkanQuarantine& GetVulkanQuarantine()
	{
		// Survives static destruction: unproven GPU retirement must not free pending handles.
		static auto* Registry = new FArdaVulkanQuarantine;
		return *Registry;
	}

	void RetireVulkanFence(eastl::unique_ptr<FArdaVulkanContext::FArdaRetiredFence> Entry)
	{
		auto& Registry = GetVulkanQuarantine();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		Entry->mNext = eastl::move(Registry.mFences);
		Registry.mFences = eastl::move(Entry);
	}

	void CollectVulkanQuarantine()
	{
		auto& Registry = GetVulkanQuarantine();
		eastl::unique_ptr<FArdaVulkanQuarantinedWork> CompletedWork;
		eastl::unique_ptr<FArdaVulkanContext::FArdaRetiredFence> CompletedFences;
		{
			std::lock_guard<std::mutex> Lock(Registry.mMutex);
			const auto IsComplete = [](const FArdaVulkanContext& Context, vk::Fence Fence)
			{
				const auto Result = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetFenceStatus(Context.mDevice, Fence);
				return Result == VK_SUCCESS || Result == VK_ERROR_DEVICE_LOST;
			};
			for (auto* Entry = &Registry.mFences; *Entry;)
			{
				if (!IsComplete(*(*Entry)->mContext, (*Entry)->mFence))
				{
					Entry = &(*Entry)->mNext;
					continue;
				}
				auto Retired = eastl::move(*Entry);
				*Entry = eastl::move(Retired->mNext);
				Retired->mNext = eastl::move(CompletedFences);
				CompletedFences = eastl::move(Retired);
			}
			for (auto* Entry = &Registry.mEntries; *Entry;)
			{
				auto& Work = **Entry;
				bool bComplete = true;
				for (const auto& Pending : Work.mSubmissions)
				{
					bComplete &= IsComplete(*Work.mContext, Pending.mFenceLease->mFence);
				}
				for (const auto& Pending : Work.mSparseBindings)
				{
					bComplete &= IsComplete(*Work.mContext, *Pending->mFence);
				}
				if (!bComplete)
				{
					Entry = &Work.mNext;
					continue;
				}
				for (const auto& Pending : Work.mSubmissions)
				{
					Pending.mFenceLease->mbArmed = false;
				}
				auto Retired = eastl::move(*Entry);
				*Entry = eastl::move(Retired->mNext);
				Retired->mNext = eastl::move(CompletedWork);
				CompletedWork = eastl::move(Retired);
			}
		}
		// Owner destructors may enqueue other fences; release them outside the registry lock.
		while (CompletedFences)
		{
			auto Retired = eastl::move(CompletedFences);
			CompletedFences = eastl::move(Retired->mNext);
			Retired->mContext->mDevice.destroyFence(Retired->mFence);
		}
		while (CompletedWork)
		{
			auto Retired = eastl::move(CompletedWork);
			CompletedWork = eastl::move(Retired->mNext);
		}
	}

	FArdaVulkanProviderDevice::~FArdaVulkanProviderDevice()
	{
		if (!WaitForIdle())
		{
			mQuarantine->mContext = mContext;
			mQuarantine->mSubmissions = eastl::move(mPendingSubmissions);
			mQuarantine->mSparseBindings = eastl::move(mPendingSparseBindings);
			{
				auto& Registry = GetVulkanQuarantine();
				std::lock_guard<std::mutex> Lock(Registry.mMutex);
				mQuarantine->mNext = eastl::move(Registry.mEntries);
				Registry.mEntries = eastl::move(mQuarantine);
			}
			LogArdaPipelineCacheMessage(mDiagnosticCallback,
			    EArdaDiagnosticSeverity::Warning,
			    "Vulkan shutdown could not prove GPU retirement; owned work is quarantined until a later initialization/GC proves completion or the process exits.");
		}
		FlushPipelineCache();
		mContext->mDiagnosticCallback.store(nullptr, std::memory_order_relaxed);
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::Initialize(eastl::shared_ptr<FArdaBackendFeatureList> BackendFeatures)
	{
		CollectVulkanQuarantine();
		try
		{
			const auto Limits = mContext->mPhysicalDevice.getProperties().limits;
			mStorageBufferOffsetAlignment = Limits.minStorageBufferOffsetAlignment;
			mUniformBufferOffsetAlignment = Limits.minUniformBufferOffsetAlignment;
			mContext->mMaxIndirectDrawCount =
			    mContext->mEnabledFeatures.multiDrawIndirect ? Limits.maxDrawIndirectCount : 1u;
			auto& Reported = mCapabilities.mLimits;
			Reported.mMaxTexture1D = Limits.maxImageDimension1D;
			Reported.mMaxTexture2D = Limits.maxImageDimension2D;
			Reported.mMaxTexture3D = Limits.maxImageDimension3D;
			Reported.mMaxTextureCube = Limits.maxImageDimensionCube;
			Reported.mMaxTextureArrayLayers = Limits.maxImageArrayLayers;
			Reported.mMaxColorAttachments = Limits.maxColorAttachments;
			// Raster pipelines use one viewport/scissor with dynamic values, not dynamic counts.
			Reported.mMaxViewports = 1u;
			Reported.mMaxViewportDimensions[0] = Limits.maxViewportDimensions[0];
			Reported.mMaxViewportDimensions[1] = Limits.maxViewportDimensions[1];
			Reported.mViewportBounds[0] = Limits.viewportBoundsRange[0];
			Reported.mViewportBounds[1] = Limits.viewportBoundsRange[1];
			Reported.mMaxVertexAttributes = Limits.maxVertexInputAttributes;
			Reported.mMaxVertexBindings = Limits.maxVertexInputBindings;
			Reported.mMaxVertexStride = Limits.maxVertexInputBindingStride;
			for (uint32_t Axis = 0; Axis < 3; ++Axis)
			{
				Reported.mMaxComputeWorkGroupCount[Axis] = Limits.maxComputeWorkGroupCount[Axis];
				Reported.mMaxComputeWorkGroupSize[Axis] = Limits.maxComputeWorkGroupSize[Axis];
			}
			Reported.mMaxComputeWorkGroupInvocations = Limits.maxComputeWorkGroupInvocations;
			Reported.mMaxUniformBufferRange = Limits.maxUniformBufferRange;
			Reported.mMaxStorageBufferRange = Limits.maxStorageBufferRange;
			Reported.mMinUniformBufferOffsetAlignment = Limits.minUniformBufferOffsetAlignment;
			Reported.mMinStorageBufferOffsetAlignment = Limits.minStorageBufferOffsetAlignment;
			vk::PhysicalDeviceMaintenance4Properties Maintenance;
			vk::PhysicalDeviceProperties2 Properties;
			Properties.pNext = &Maintenance;
			mContext->mPhysicalDevice.getProperties2(&Properties);
			Reported.mMaxBufferSize = Maintenance.maxBufferSize;

			eastl::vector<vk::DescriptorPoolSize> Sizes = {{vk::DescriptorType::eSampler, 2048},
			    {vk::DescriptorType::eSampledImage, 8192},
			    {vk::DescriptorType::eStorageImage, 4096},
			    {vk::DescriptorType::eUniformBuffer, 4096},
			    {vk::DescriptorType::eStorageBuffer, 8192},
			    {vk::DescriptorType::eAccelerationStructureKHR, 4096}};
			if (!mContext->mbAccelerationStructure)
			{
				Sizes.pop_back();
			}
			vk::DescriptorPoolCreateInfo PoolInfo;
			PoolInfo.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
			if (mContext->mbDescriptorIndexing)
			{
				PoolInfo.flags |= vk::DescriptorPoolCreateFlagBits::eUpdateAfterBind;
			}
			PoolInfo.maxSets = 8192;
			PoolInfo.poolSizeCount = static_cast<uint32_t>(Sizes.size());
			PoolInfo.pPoolSizes = Sizes.data();
			mContext->mDescriptorPool = mContext->mDevice.createDescriptorPool(PoolInfo);
			if (mContext->mbDescriptorHeap)
			{
				const auto InitializeDescriptorHeap = [this](FArdaVulkanContext::FArdaDescriptorHeapState& Heap,
				                                          bool bSampler,
				                                          uint32_t RequestedCapacity) -> FArdaRHIStatus
				{
					const auto& Properties = mContext->mDescriptorHeapProperties;
					const uint64_t DescriptorSize = bSampler
					    ? Properties.samplerDescriptorSize
					    : eastl::max<uint64_t>(Properties.bufferDescriptorSize, Properties.imageDescriptorSize);
					const uint64_t ReservedSize =
					    bSampler ? Properties.minSamplerHeapReservedRange : Properties.minResourceHeapReservedRange;
					const uint64_t MaximumSize =
					    bSampler ? Properties.maxSamplerHeapSize : Properties.maxResourceHeapSize;
					if (!DescriptorSize || MaximumSize <= ReservedSize)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
						    "Vulkan reported invalid descriptor-heap sizes.");
					}
					const uint64_t MaximumCapacity = (MaximumSize - ReservedSize) / DescriptorSize;
					Heap.mCapacity = static_cast<uint32_t>(eastl::min<uint64_t>(RequestedCapacity, MaximumCapacity));
					Heap.mDescriptorSize = static_cast<uint32_t>(DescriptorSize);
					if (!Heap.mCapacity)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
						    "Vulkan descriptor-heap capacity is zero.");
					}
					const uint64_t HeapSize = static_cast<uint64_t>(Heap.mCapacity) * DescriptorSize + ReservedSize;
					vk::BufferCreateInfo BufferInfo;
					BufferInfo.size = HeapSize;
					BufferInfo.usage = vk::BufferUsageFlagBits::eDescriptorHeapEXT |
					    vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eTransferDst;
					Heap.mBuffer = mContext->mDevice.createBuffer(BufferInfo);
					const auto Requirements = mContext->mDevice.getBufferMemoryRequirements(Heap.mBuffer);
					const auto MemoryProperties = mContext->mPhysicalDevice.getMemoryProperties();
					uint32_t MemoryType = mContext->FindMemoryType(Requirements.memoryTypeBits,
					    vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
					if (MemoryType == UINT32_MAX)
					{
						MemoryType = mContext->FindMemoryType(Requirements.memoryTypeBits,
						    vk::MemoryPropertyFlagBits::eHostVisible);
					}
					if (MemoryType == UINT32_MAX)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
						    "No host-visible Vulkan descriptor-heap memory type is available.");
					}
					Heap.mbHostCoherent = static_cast<bool>(MemoryProperties.memoryTypes[MemoryType].propertyFlags &
					    vk::MemoryPropertyFlagBits::eHostCoherent);
					vk::MemoryAllocateFlagsInfo AddressFlags(vk::MemoryAllocateFlagBits::eDeviceAddress);
					vk::MemoryAllocateInfo Allocate(Requirements.size, MemoryType);
					Allocate.pNext = &AddressFlags;
					Heap.mMemory = mContext->mDevice.allocateMemory(Allocate);
					mContext->mDevice.bindBufferMemory(Heap.mBuffer, Heap.mMemory, 0);
					Heap.mMapped = mContext->mDevice.mapMemory(Heap.mMemory, 0, VK_WHOLE_SIZE);
					const vk::DeviceAddress Address =
					    mContext->mDevice.getBufferAddress(vk::BufferDeviceAddressInfo(Heap.mBuffer));
					Heap.mBindInfo.heapRange.address = Address;
					Heap.mBindInfo.heapRange.size = HeapSize;
					Heap.mBindInfo.reservedRangeOffset = static_cast<uint64_t>(Heap.mCapacity) * DescriptorSize;
					Heap.mBindInfo.reservedRangeSize = ReservedSize;
					Heap.mAllocator.Reset(Heap.mCapacity);
					return {};
				};
				if (auto Status = InitializeDescriptorHeap(mContext->mResourceDescriptorHeap,
				        false,
				        VulkanResourceDescriptorCapacity);
				    !Status)
				{
					return Status;
				}
				if (auto Status = InitializeDescriptorHeap(mContext->mSamplerDescriptorHeap,
				        true,
				        VulkanSamplerDescriptorCapacity);
				    !Status)
				{
					return Status;
				}
			}
			vk::SemaphoreTypeCreateInfo TimelineType(vk::SemaphoreType::eTimeline, 0);
			vk::SemaphoreCreateInfo TimelineInfo;
			TimelineInfo.pNext = &TimelineType;
			for (vk::Semaphore& Semaphore : mContext->mQueueTimelines)
			{
				Semaphore = mContext->mDevice.createSemaphore(TimelineInfo);
			}

			if (!mPipelineCacheDirectory.empty())
			{
				const eastl::string BackendName = "native-vulkan";
				const auto Path = MakeArdaPipelineCachePath(mPipelineCacheDirectory, BackendName);
				eastl::vector<uint8_t> Payload;
				std::error_code Error;
				const bool bExists = std::filesystem::exists(Path, Error);
				const bool bValid = bExists && ReadArdaPipelineCacheBlob(Path, BackendName, Payload);
				vk::PipelineCacheCreateInfo CacheInfo;
				if (bValid)
				{
					CacheInfo.initialDataSize = Payload.size();
					CacheInfo.pInitialData = Payload.data();
				}
				try
				{
					mPipelineCache = mContext->mDevice.createPipelineCache(CacheInfo);
					if (bValid)
					{
						LogArdaPipelineCacheMessage(mDiagnosticCallback,
						    EArdaDiagnosticSeverity::Info,
						    "Vulkan persistent pipeline cache data was accepted.");
					}
					else if (bExists)
					{
						LogArdaPipelineCacheMessage(mDiagnosticCallback,
						    EArdaDiagnosticSeverity::Warning,
						    "Ignoring a corrupt, truncated, or wrong-backend pipeline cache blob.");
					}
				}
				catch (const vk::SystemError&)
				{
					if (bValid)
					{
						LogArdaPipelineCacheMessage(mDiagnosticCallback,
						    EArdaDiagnosticSeverity::Warning,
						    "Vulkan rejected persistent pipeline cache data; using an empty cache.");
						mPipelineCache = mContext->mDevice.createPipelineCache({});
					}
				}
			}
		}
		catch (const vk::SystemError& Error)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what());
		}
		mCapabilities.mQueues.mbGraphics = true;
		mCapabilities.mQueues.mbCompute = mContext->mComputeQueue != nullptr;
		mCapabilities.mQueues.mbCopy = mContext->mCopyQueue != nullptr;
		mCapabilities.mQueues.mGraphicsFamily = mContext->mQueueFamily;
		mCapabilities.mQueues.mComputeFamily = mContext->mComputeQueueFamily;
		mCapabilities.mQueues.mCopyFamily = mContext->mCopyQueueFamily;
		mCapabilities.mQueues.mbDedicatedComputeFamily = mContext->mComputeQueueFamily != mContext->mQueueFamily;
		mCapabilities.mQueues.mbDedicatedCopyFamily = mContext->mCopyQueueFamily != mContext->mQueueFamily &&
		    mContext->mCopyQueueFamily != mContext->mComputeQueueFamily;
		mCapabilities.mQueues.mbGpuWaits = true;
		mCapabilities.mQueues.mbTimelineSynchronization = true;
		const auto TimestampQueueProperties = mContext->mPhysicalDevice.getQueueFamilyProperties();
		const auto TimestampBits = [&](EArdaRHIQueueType Queue) -> uint32_t
		{
			const uint32_t Family = mContext->GetQueueFamily(Queue);
			if (!mCapabilities.mQueues.IsSupported(Queue) || Family >= TimestampQueueProperties.size())
			{
				return 0u;
			}
			const auto& Properties = TimestampQueueProperties[Family];
			const bool CommandReset =
			    bool(Properties.queueFlags & (vk::QueueFlagBits::eGraphics | vk::QueueFlagBits::eCompute));
			// Transfer-only command pools cannot record vkCmdResetQueryPool. Never move
			// a reset to another queue or wait just to enable timestamp instrumentation.
			return mContext->mbHostQueryReset || CommandReset ? Properties.timestampValidBits : 0u;
		};
		mCapabilities.mQueues.mGraphicsTimestampValidBits = TimestampBits(EArdaRHIQueueType::Graphics);
		mCapabilities.mQueues.mComputeTimestampValidBits = TimestampBits(EArdaRHIQueueType::Compute);
		mCapabilities.mQueues.mCopyTimestampValidBits = TimestampBits(EArdaRHIQueueType::Copy);
		mCapabilities.mQueues.mbQueueFamilyOwnershipTransfer =
		    mCapabilities.mQueues.mbDedicatedComputeFamily || mCapabilities.mQueues.mbDedicatedCopyFamily;
		mCapabilities.mQueues.mbSparseBindingQueue = eastl::any_of(mContext->mQueueSparseBinding.begin(),
		    mContext->mQueueSparseBinding.end(),
		    [](bool bSupported)
		    {
			    return bSupported;
		    });
		// These exact feature bits are copied into VkDeviceCreateInfo's enabled core features.
		mCapabilities.mbGeometryShaders = mContext->mEnabledFeatures.geometryShader == VK_TRUE;
		mCapabilities.mbTessellationShaders = mContext->mEnabledFeatures.tessellationShader == VK_TRUE;
		mCapabilities.mbVertexShaderStoresAndAtomics =
		    mContext->mEnabledFeatures.vertexPipelineStoresAndAtomics == VK_TRUE;
		mCapabilities.mbFragmentShaderStoresAndAtomics = mContext->mEnabledFeatures.fragmentStoresAndAtomics == VK_TRUE;
		mCapabilities.mbStagingTextures = true;
		mCapabilities.mbTextureCopies = true;
		mCapabilities.mbTextureResolve = true;
		mCapabilities.mbExplicitTransitions = true;
		mCapabilities.mbSplitTransitions = true;
		mCapabilities.mbIndirectCommands = true;
		mCapabilities.mbFormatSupportReported = true;
		mCapabilities.mbIndirectFirstInstance = mContext->mEnabledFeatures.drawIndirectFirstInstance == VK_TRUE;
		mCapabilities.mbAliasingBarriers = true;
		mCapabilities.mbQueries = true;
		mCapabilities.mbVirtualResources = true;
		mCapabilities.mbHeaps = true;
		mCapabilities.mHeapAllocationAlignment = 1;
		mCapabilities.mbCustomPresent = true;
		const auto& SparseFeatures = mContext->mEnabledFeatures;
		auto& Residency = mCapabilities.mResidency;
		Residency.mbSparseBinding = SparseFeatures.sparseBinding && mCapabilities.mQueues.mbSparseBindingQueue;
		Residency.mbReservedBuffers = Residency.mbSparseBinding && SparseFeatures.sparseResidencyBuffer;
		Residency.mbReservedTexture2D = Residency.mbSparseBinding && SparseFeatures.sparseResidencyImage2D;
		Residency.mbReservedTexture3D = Residency.mbSparseBinding && SparseFeatures.sparseResidencyImage3D;
		Residency.mbAliasedMappings = Residency.mbSparseBinding && SparseFeatures.sparseResidencyAliased;
		Residency.mbStreamingBudget = mContext->mbMemoryBudget;
		Residency.mTileSizeInBytes = 65536;
		mCapabilities.mDescriptors.mbBindless = true;
		const auto& Indexing = mContext->mDescriptorIndexingFeatures;
		auto& Descriptors = mCapabilities.mDescriptors;
		Descriptors.mbRuntimeDescriptorArrays = Indexing.runtimeDescriptorArray;
		Descriptors.mbUnboundedArrays = Indexing.runtimeDescriptorArray;
		Descriptors.mbPartiallyBound = Indexing.descriptorBindingPartiallyBound;
		Descriptors.mbUpdateAfterBind = Indexing.descriptorBindingSampledImageUpdateAfterBind &&
		    Indexing.descriptorBindingStorageImageUpdateAfterBind &&
		    Indexing.descriptorBindingStorageBufferUpdateAfterBind &&
		    Indexing.descriptorBindingUniformBufferUpdateAfterBind;
		Descriptors.mbUpdateUnusedWhilePending = Indexing.descriptorBindingUpdateUnusedWhilePending;
		Descriptors.mbVariableDescriptorCount = Indexing.descriptorBindingVariableDescriptorCount;
		Descriptors.mbDescriptorBuffer = mContext->mbDescriptorBuffer;
		Descriptors.mbDescriptorHeap = mContext->mbDescriptorHeap;
		Descriptors.mbDirectResourceHeapIndexing =
		    mContext->mbDescriptorHeap && mContext->mResourceDescriptorHeap.mBuffer;
		Descriptors.mbDirectSamplerHeapIndexing =
		    mContext->mbDescriptorHeap && mContext->mSamplerDescriptorHeap.mBuffer;

		// These are deliberately bounded by the native pool owned by this
		// device. "Unbounded" describes the shader runtime array; its
		// backing allocation still has a device-selected finite capacity.
		Descriptors.mMaxResourceDescriptors =
		    mContext->mbDescriptorHeap ? mContext->mResourceDescriptorHeap.mCapacity : VulkanResourceDescriptorCapacity;
		Descriptors.mMaxSamplerDescriptors =
		    mContext->mbDescriptorHeap ? mContext->mSamplerDescriptorHeap.mCapacity : VulkanSamplerDescriptorCapacity;
		mCapabilities.mMeshShaderTier = !mContext->mbMeshShader ? EArdaRHIMeshShaderTier::None
		    : mContext->mMeshShaderFeatures.taskShader          ? EArdaRHIMeshShaderTier::MeshAndAmplificationShaders
		                                                        : EArdaRHIMeshShaderTier::MeshShadersOnly;
		if (mContext->mbAccelerationStructure)
		{
			auto& Ray = mCapabilities.mRayTracing;
			Ray.mbInfrastructure = true;
			Ray.mbHardwareAccelerated = true;
			Ray.mbAccelerationStructures = true;
			Ray.mbBottomLevel = true;
			Ray.mbTopLevel = true;
			Ray.mbBuildUpdate = true;
			Ray.mbCompaction = true;

			// vkCmdBuildAccelerationStructuresIndirectKHR is not exposed
			// by the public RHI command surface yet.
			Ray.mbIndirectTopLevelBuild = false;
			Ray.mAccelerationStructureAlignment = 256;
			if (mContext->mbRayTracingPipeline)
			{
				Ray.mbPipelineShaders = true;
				Ray.mbIndirectDispatch = mContext->mRayTracingPipelineFeatures.rayTracingPipelineTraceRaysIndirect;
				Ray.mbLocalShaderTableArguments = true;
				Ray.mbPersistentShaderTables = true;
				Ray.mShaderIdentifierSize = mContext->mRayTracingPipelineProperties.shaderGroupHandleSize;
				Ray.mShaderRecordAlignment = mContext->mRayTracingPipelineProperties.shaderGroupHandleAlignment;
				Ray.mShaderTableAlignment = mContext->mRayTracingPipelineProperties.shaderGroupBaseAlignment;
				Ray.mMaxRecursionDepth = mContext->mRayTracingPipelineProperties.maxRayRecursionDepth;
				Ray.mMaxRayDispatchInvocations = mContext->mRayTracingPipelineProperties.maxRayDispatchInvocationCount;
			}
			Ray.mbInlineRayQueries = mContext->mbRayQuery;
			Ray.mbOpacityMicromaps = mContext->mbOpacityMicromap;
		}
		mCapabilities.mbPipelineCachePersistence = mPipelineCache != nullptr;
		mCapabilities.mMachineLearning = mContext->mMachineLearning;
		mCapabilities.mMachineLearning.mbBufferDeviceAddress = mContext->mbBufferDeviceAddress;
		const auto& Enabled = mContext->mEnabledFeatures;
		BackendFeatures->Add(ArdaBackendFeature::ShaderFloat64, Enabled.shaderFloat64 == VK_TRUE);
		BackendFeatures->Add(ArdaBackendFeature::ShaderInt16, Enabled.shaderInt16 == VK_TRUE);
		BackendFeatures->Add(ArdaBackendFeature::ShaderInt64, Enabled.shaderInt64 == VK_TRUE);
		BackendFeatures->Add(ArdaBackendFeature::TaskShader,
		    mCapabilities.SupportsMeshShaderTier(EArdaRHIMeshShaderTier::MeshAndAmplificationShaders));
		BackendFeatures->Add("rendering.fill-mode-non-solid", Enabled.fillModeNonSolid == VK_TRUE);
		BackendFeatures->Add("rendering.multi-draw-indirect", Enabled.multiDrawIndirect == VK_TRUE);
		BackendFeatures->Add("rendering.sampler-anisotropy", Enabled.samplerAnisotropy == VK_TRUE);
		PublishVulkanFormatFeatures(mContext->mPhysicalDevice, *BackendFeatures);
		mCapabilities.PublishBackendFeatures(eastl::move(BackendFeatures));
		return {};
	}

	namespace
	{
		FArdaProviderObjectResult CreateVulkanQueueSignal(const eastl::shared_ptr<FArdaVulkanContext>& Context)
		{
			return VulkanTryResult<FArdaProviderObjectRef>(
			    [&]() -> FArdaProviderObjectResult
			    {
				    auto Signal = eastl::make_shared<FArdaVulkanQueueSignal>();
				    Signal->mContext = Context;
				    Signal->mFence = Context->mDevice.createFence({});
				    return {Signal, {}};
			    });
		}

		FArdaRHIStatus SignalVulkanQueueObject(const FArdaProviderObjectRef& Object,
		    const eastl::shared_ptr<FArdaVulkanContext>& Context,
		    EArdaRHIQueueType QueueType)
		{
			auto* Signal = As<FArdaVulkanQueueSignal>(Object);
			const vk::Queue Queue = Context->GetQueue(QueueType);
			if (!Queue)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "The requested Vulkan queue is unavailable.");
			}
			std::lock_guard<std::mutex> Lock(Signal->mMutex);
			if (Signal->mbArmed)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "The Vulkan queue signal must be reset before reuse.");
			}
			return VulkanTry(
			    [&]() -> FArdaRHIStatus
			    {
				    {
					    std::lock_guard<std::mutex> QueueLock(Context->mQueueMutex);
					    Queue.submit2(vk::SubmitInfo2{}, Signal->mFence);
				    }
				    Signal->mbArmed = true;
				    return {};
			    });
		}

		TArdaRHIResult<bool> PollVulkanQueueObject(const FArdaProviderObjectRef& Object,
		    const eastl::shared_ptr<FArdaVulkanContext>& Context)
		{
			auto* Signal = As<FArdaVulkanQueueSignal>(Object);
			std::lock_guard<std::mutex> Lock(Signal->mMutex);
			if (!Signal->mbArmed)
			{
				return {false, {}};
			}
			return VulkanTryResult<bool>(
			    [&]() -> TArdaRHIResult<bool>
			    {
				    const vk::Result Result = Context->mDevice.getFenceStatus(Signal->mFence);
				    if (Result == vk::Result::eSuccess || Result == vk::Result::eNotReady)
				    {
					    return {Result == vk::Result::eSuccess, {}};
				    }
				    return {false, VulkanFailure("Failed to poll a Vulkan queue signal.", Result)};
			    });
		}

		FArdaRHIStatus WaitVulkanQueueObject(const FArdaProviderObjectRef& Object,
		    const eastl::shared_ptr<FArdaVulkanContext>& Context)
		{
			auto* Signal = As<FArdaVulkanQueueSignal>(Object);
			std::lock_guard<std::mutex> Lock(Signal->mMutex);
			if (!Signal->mbArmed)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "The Vulkan queue signal has not been inserted.");
			}
			return VulkanTry(
			    [&]() -> FArdaRHIStatus
			    {
				    const vk::Result Result = Context->mDevice.waitForFences(Signal->mFence, true, UINT64_MAX);
				    return Result == vk::Result::eSuccess
				        ? FArdaRHIStatus{}
				        : VulkanFailure("Failed while waiting for a Vulkan queue signal.", Result);
			    });
		}

		FArdaRHIStatus ResetVulkanQueueObject(const FArdaProviderObjectRef& Object,
		    const eastl::shared_ptr<FArdaVulkanContext>& Context)
		{
			auto* Signal = As<FArdaVulkanQueueSignal>(Object);
			std::lock_guard<std::mutex> Lock(Signal->mMutex);
			return VulkanTry(
			    [&]() -> FArdaRHIStatus
			    {
				    if (Signal->mbArmed && Context->mDevice.getFenceStatus(Signal->mFence) != vk::Result::eSuccess)
				    {
					    return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
					        "The Vulkan queue signal has not completed.");
				    }
				    Context->mDevice.resetFences(Signal->mFence);
				    Signal->mbArmed = false;
				    return {};
			    });
		}
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateEventQuery()
	{
		return CreateVulkanQueueSignal(mContext);
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateGpuFence()
	{
		return CreateVulkanQueueSignal(mContext);
	}

	FArdaProviderObjectResult FArdaVulkanProviderDevice::CreateTimerQuery()
	{
		auto Query = eastl::make_shared<FArdaVulkanTimerQuery>();
		Query->mContext = mContext;
		Query->mTimestampPeriodNanoseconds = mContext->mPhysicalDevice.getProperties().limits.timestampPeriod;
		if (!(Query->mTimestampPeriodNanoseconds > 0.f))
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "The Vulkan device does not expose timestamp timing."));
		}
		return VulkanTryResult<FArdaProviderObjectRef>(
		    [&]() -> FArdaProviderObjectResult
		    {
			    Query->mQueryPool =
			        mContext->mDevice.createQueryPool(vk::QueryPoolCreateInfo({}, vk::QueryType::eTimestamp, 2));
			    return {Query, {}};
		    });
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::SignalEventQuery(const FArdaProviderObjectRef& Object,
	    EArdaRHIQueueType Queue)
	{
		return SignalVulkanQueueObject(Object, mContext, Queue);
	}

	TArdaRHIResult<bool> FArdaVulkanProviderDevice::PollEventQuery(const FArdaProviderObjectRef& Object)
	{
		return PollVulkanQueueObject(Object, mContext);
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::WaitEventQuery(const FArdaProviderObjectRef& Object)
	{
		return WaitVulkanQueueObject(Object, mContext);
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::ResetEventQuery(const FArdaProviderObjectRef& Object)
	{
		return ResetVulkanQueueObject(Object, mContext);
	}

	TArdaRHIResult<bool> FArdaVulkanProviderDevice::PollTimerQuery(const FArdaProviderObjectRef& Object)
	{
		return As<FArdaVulkanTimerQuery>(Object)->Poll();
	}

	TArdaRHIResult<float> FArdaVulkanProviderDevice::GetTimerQuerySeconds(const FArdaProviderObjectRef& Object)
	{
		return As<FArdaVulkanTimerQuery>(Object)->GetSeconds();
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::ResetTimerQuery(const FArdaProviderObjectRef& Object)
	{
		return As<FArdaVulkanTimerQuery>(Object)->Reset();
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::SignalGpuFence(const FArdaProviderObjectRef& Object,
	    EArdaRHIQueueType Queue)
	{
		return SignalVulkanQueueObject(Object, mContext, Queue);
	}

	TArdaRHIResult<bool> FArdaVulkanProviderDevice::PollGpuFence(const FArdaProviderObjectRef& Object)
	{
		return PollVulkanQueueObject(Object, mContext);
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::WaitGpuFence(const FArdaProviderObjectRef& Object)
	{
		return WaitVulkanQueueObject(Object, mContext);
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::ResetGpuFence(const FArdaProviderObjectRef& Object)
	{
		return ResetVulkanQueueObject(Object, mContext);
	}

	TArdaRHIResult<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>> FArdaVulkanProviderDevice::CreateCommandList(
	    EArdaRHIQueueType Queue,
	    bool)
	{
		if (!mCapabilities.IsQueueSupported(Queue))
		{
			return Fail<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			        "The requested Vulkan command queue is unavailable."));
		}
		auto Commands = eastl::make_unique<FArdaVulkanCommandList>(*this, Queue);
		if (auto Status = Commands->Initialize(); !Status)
		{
			return Fail<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>>(eastl::move(Status));
		}
		return {eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>(Commands.release()), {}};
	}

	TArdaRHIResult<uint64_t> FArdaVulkanProviderDevice::ExecuteCommandList(IArdaGraphicsRuntimeCommandList& CommandList,
	    EArdaRHIQueueType QueueType)
	{
		auto* Commands = static_cast<FArdaVulkanCommandList*>(&CommandList);
		if (const FArdaRHIStatus Status = Commands->ValidateTrackedStartStates(); !Status)
		{
			return Fail<uint64_t>(Status);
		}
		if (const FArdaRHIStatus Status = Commands->ValidateTimerQueries(); !Status)
		{
			return Fail<uint64_t>(Status);
		}
		vk::Fence Fence;
		eastl::shared_ptr<FArdaVulkanQueueSignal> FenceLease;
		try
		{
			FenceLease = eastl::make_shared<FArdaVulkanQueueSignal>();
			FenceLease->mContext = mContext;
			Fence = mContext->mDevice.createFence({});
			FenceLease->mFence = Fence;
			const vk::CommandBuffer Buffer = Commands->GetCommandBuffer();
			const size_t TimelineIndex = GetArdaRHIQueueIndex(QueueType);
			uint64_t TimelineValue = 0;
			vk::CommandBufferSubmitInfo CommandInfo(Buffer);
			vk::SemaphoreSubmitInfo SignalInfo(mContext->mQueueTimelines[TimelineIndex],
			    TimelineValue,
			    vk::PipelineStageFlagBits2::eAllCommands);
			vk::SubmitInfo2 Submit;
			Submit.commandBufferInfoCount = 1;
			Submit.pCommandBufferInfos = &CommandInfo;
			Submit.signalSemaphoreInfoCount = 1;
			Submit.pSignalSemaphoreInfos = &SignalInfo;
			{
				std::lock_guard<std::mutex> Lock(mContext->mQueueMutex);
				// Values must be assigned in native submission order, including concurrent callers.
				TimelineValue =
				    mContext->mQueueTimelineValues[TimelineIndex].fetch_add(1, std::memory_order_relaxed) + 1;
				SignalInfo.value = TimelineValue;
				vk::Queue Queue = mContext->GetQueue(QueueType);
				const auto Recording = Commands->GetRecording();
				vk::SemaphoreSubmitInfo PreviousDone;
				if (!Recording->mCudaSegments.empty())
				{
					if (Recording->mbSubmitted)
					{
						return Fail<uint64_t>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
						    "Context-switching CUDA lists are single-use."));
					}
					for (const auto& Segment : Recording->mCudaSegments)
					{
						if (auto Status = Segment.mCuda->ValidateSubmit(); !Status)
						{
							return Fail<uint64_t>(Status);
						}
					}
					Recording->mbSubmitted = true;
					for (const auto& Segment : Recording->mCudaSegments)
					{
						vk::CommandBufferSubmitInfo Graphics(Segment.mGraphics);
						vk::SubmitInfo2 GraphicsSubmit;
						GraphicsSubmit.commandBufferInfoCount = 1;
						GraphicsSubmit.pCommandBufferInfos = &Graphics;
						vk::SemaphoreSubmitInfo Ready(Segment.mHandoff->mReady,
						    0,
						    vk::PipelineStageFlagBits2::eAllCommands);
						GraphicsSubmit.signalSemaphoreInfoCount = 1;
						GraphicsSubmit.pSignalSemaphoreInfos = &Ready;
						if (PreviousDone.semaphore)
						{
							GraphicsSubmit.waitSemaphoreInfoCount = 1;
							GraphicsSubmit.pWaitSemaphoreInfos = &PreviousDone;
						}
						Queue.submit2(GraphicsSubmit, {});
						if (auto Status = Segment.mCuda->Execute(); !Status)
						{
							// CUDA drains its stream on failure, but that does not retire Vulkan's
							// pending command buffer and semaphore references. No wait on this
							// segment's unsignaled Done semaphore has been submitted yet.
							Queue.waitIdle();
							return Fail<uint64_t>(Status);
						}
						PreviousDone = vk::SemaphoreSubmitInfo(Segment.mHandoff->mDone,
						    0,
						    vk::PipelineStageFlagBits2::eAllCommands);
					}
					Submit.waitSemaphoreInfoCount = 1;
					Submit.pWaitSemaphoreInfos = &PreviousDone;
				}
				Queue.submit2(Submit, Fence);
				FenceLease->mbArmed = true;
				mContext->mQueueLastSubmitted[TimelineIndex].store(TimelineValue, std::memory_order_relaxed);
			}
			{
				const auto Recording = Commands->GetRecording();
				std::lock_guard<std::mutex> Lock(mContext->mDiagnosticMutex);
				mContext->mbMarkersTruncated |= Recording->mbMarkersTruncated;
				for (const auto& Marker : Recording->mMarkers)
				{
					if (mContext->mRecentMarkers.size() == ArdaRHIMaxDiagnosticEntries)
					{
						mContext->mRecentMarkers.erase(mContext->mRecentMarkers.begin());
						mContext->mbMarkersTruncated = true;
					}
					mContext->mRecentMarkers.push_back(Marker);
				}
			}
			Commands->MarkTimerQueriesSubmitted(QueueType, TimelineValue);
			Commands->CommitTrackedStates();
			{
				std::lock_guard<std::mutex> Lock(mSubmissionMutex);
				const uint64_t Value = EncodeQueueSubmission(QueueType, TimelineValue);
				mPendingSubmissions.push_back({Value, FenceLease, Commands->GetRecording()});
				return {Value, {}};
			}
		}
		catch (const vk::SystemError& Error)
		{
			return Fail<uint64_t>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what()));
		}
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::QueueWait(EArdaRHIQueueType WaitQueue,
	    EArdaRHIQueueType ExecutionQueue,
	    uint64_t Submission)
	{
		if (!mCapabilities.IsQueueSupported(WaitQueue) || !mCapabilities.IsQueueSupported(ExecutionQueue))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "A Vulkan GPU queue wait referenced an unavailable queue.");
		}
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    vk::SemaphoreSubmitInfo WaitInfo(mContext->mQueueTimelines[GetArdaRHIQueueIndex(ExecutionQueue)],
			        DecodeQueueSubmissionValue(Submission),
			        vk::PipelineStageFlagBits2::eAllCommands);
			    vk::SubmitInfo2 Submit;
			    Submit.waitSemaphoreInfoCount = 1;
			    Submit.pWaitSemaphoreInfos = &WaitInfo;
			    std::lock_guard<std::mutex> Lock(mContext->mQueueMutex);
			    mContext->GetQueue(WaitQueue).submit2(Submit, {});
			    return {};
		    });
	}

	TArdaRHIResult<bool> FArdaVulkanProviderDevice::PollSubmission(uint64_t Value)
	{
		return VulkanTryResult<bool>(
		    [&]() -> TArdaRHIResult<bool>
		    {
			    const uint32_t QueueIndex = DecodeQueueSubmissionQueue(Value);
			    const uint64_t QueueValue = DecodeQueueSubmissionValue(Value);
			    if (QueueIndex >= mContext->mQueueTimelines.size() || !mContext->mQueueTimelines[QueueIndex] ||
			        QueueValue > mContext->mQueueTimelineValues[QueueIndex].load(std::memory_order_relaxed))
			    {
				    return {false,
				        FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Invalid Vulkan submission token.")};
			    }
			    return {mContext->mDevice.getSemaphoreCounterValue(mContext->mQueueTimelines[QueueIndex]) >= QueueValue,
			        {}};
		    });
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::WaitForSubmission(uint64_t Value)
	{
		if (const auto Poll = PollSubmission(Value); !Poll)
		{
			return Poll.mStatus;
		}
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    eastl::shared_ptr<FArdaVulkanQueueSignal> FenceLease;
			    {
				    std::lock_guard<std::mutex> Lock(mSubmissionMutex);
				    const auto It = eastl::find_if(mPendingSubmissions.begin(),
				        mPendingSubmissions.end(),
				        [Value](const FArdaPendingSubmission& Submission)
				        {
					        return Submission.mValue == Value;
				        });
				    if (It == mPendingSubmissions.end())
				    {
					    return {};
				    }
				    FenceLease = It->mFenceLease;
			    }
			    const vk::Result Result =
			        FenceLease->mContext->mDevice.waitForFences(FenceLease->mFence, true, UINT64_MAX);
			    if (Result != vk::Result::eSuccess)
			    {
				    return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
				        "Failed while waiting for a Vulkan submission fence.");
			    }
			    RunGarbageCollection();
			    return {};
		    });
	}

	void FArdaVulkanProviderDevice::RunGarbageCollection()
	{
		CollectVulkanQuarantine();
		{
			std::lock_guard<std::mutex> Lock(mSparseBindingMutex);
			for (size_t Index = 0; Index < mPendingSparseBindings.size();)
			{
				const auto Result =
				    static_cast<vk::Result>(VULKAN_HPP_DEFAULT_DISPATCHER.vkGetFenceStatus(mContext->mDevice,
				        *mPendingSparseBindings[Index]->mFence));
				if (Result == vk::Result::eSuccess || Result == vk::Result::eErrorDeviceLost)
				{
					mPendingSparseBindings.erase(mPendingSparseBindings.begin() + Index);
				}
				else
				{
					++Index;
				}
			}
		}
		std::lock_guard<std::mutex> Lock(mSubmissionMutex);
		for (size_t Index = 0; Index < mPendingSubmissions.size();)
		{
			const auto Status = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetFenceStatus(mContext->mDevice,
			    mPendingSubmissions[Index].mFenceLease->mFence);
			if (Status != VK_SUCCESS && Status != VK_ERROR_DEVICE_LOST)
			{
				++Index;
				continue;
			}
			mPendingSubmissions[Index].mFenceLease->mbArmed = false;
			mPendingSubmissions.erase(mPendingSubmissions.begin() + Index);
		}
	}

	FArdaProviderLifetimeStats FArdaVulkanProviderDevice::GetLifetimeStats() const noexcept
	{
		FArdaProviderLifetimeStats Stats;
		Stats.mDescriptorSets = mContext->mAllocatedDescriptorSets.load(std::memory_order_relaxed);
		std::lock_guard<std::mutex> Lock(mSubmissionMutex);
		Stats.mPendingSubmissions = mPendingSubmissions.size();
		return Stats;
	}

	TArdaRHIResult<FArdaRHIDiagnosticSnapshot> FArdaVulkanProviderDevice::CaptureDiagnosticSnapshot() const
	{
		FArdaRHIDiagnosticSnapshot Snapshot;
		Snapshot.mBackendName = "native-vulkan";
		const auto Properties = mContext->mPhysicalDevice.getProperties();
		Snapshot.mAdapterName = Properties.deviceName.data();
		Snapshot.mDriverVersion = std::to_string(Properties.driverVersion).c_str();
		const EArdaRHIQueueType Queues[] = {EArdaRHIQueueType::Graphics,
		    EArdaRHIQueueType::Compute,
		    EArdaRHIQueueType::Copy};
		for (const auto Queue : Queues)
		{
			if (!mCapabilities.IsQueueSupported(Queue))
			{
				continue;
			}
			const auto Index = GetArdaRHIQueueIndex(Queue);
			FArdaRHIQueueDiagnostic Progress;
			Progress.mQueue = Queue;
			Progress.mLastSubmitted = mContext->mQueueLastSubmitted[Index].load(std::memory_order_relaxed);
			const auto Status = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetSemaphoreCounterValue(mContext->mDevice,
			    mContext->mQueueTimelines[Index],
			    &Progress.mLastCompleted);
			Progress.mbCompletedValueKnown = Status == VK_SUCCESS;
			if (Status != VK_SUCCESS && Snapshot.mNativeErrorCode != VK_ERROR_DEVICE_LOST)
			{
				Snapshot.mDeviceStatus = EArdaRHIResult::BackendFailure;
				Snapshot.mNativeErrorCode = Status;
			}
			Snapshot.mQueues.push_back(Progress);
		}
		{
			std::lock_guard<std::mutex> Lock(mContext->mDiagnosticMutex);
			Snapshot.mBreadcrumbs = mContext->mRecentMarkers;
			Snapshot.mbTruncated = mContext->mbMarkersTruncated;
		}
		Snapshot.mMessages.push_back("Breadcrumbs are recent CPU-submitted markers, not GPU execution positions.");
		const auto FaultQuery = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceFaultInfoEXT;
		if (!mContext->mbDeviceFault || !FaultQuery)
		{
			Snapshot.mMessages.push_back("VK_EXT_device_fault was not enabled by this device owner.");
		}
		else if (Snapshot.mNativeErrorCode == VK_ERROR_DEVICE_LOST)
		{
			VkDeviceFaultCountsEXT Counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
			const auto CountStatus = FaultQuery(mContext->mDevice, &Counts, nullptr);
			if (CountStatus == VK_SUCCESS)
			{
				std::array<VkDeviceFaultAddressInfoEXT, ArdaRHIMaxDiagnosticEntries> Addresses{};
				std::array<VkDeviceFaultVendorInfoEXT, ArdaRHIMaxDiagnosticEntries> Vendors{};
				Snapshot.mbTruncated |= Counts.addressInfoCount > Addresses.size() ||
				    Counts.vendorInfoCount > Vendors.size() || Counts.vendorBinarySize != 0;
				Counts.addressInfoCount =
				    eastl::min<uint32_t>(Counts.addressInfoCount, static_cast<uint32_t>(Addresses.size()));
				Counts.vendorInfoCount =
				    eastl::min<uint32_t>(Counts.vendorInfoCount, static_cast<uint32_t>(Vendors.size()));
				Counts.vendorBinarySize = 0;
				VkDeviceFaultInfoEXT Info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
				Info.pAddressInfos = Addresses.data();
				Info.pVendorInfos = Vendors.data();
				const auto Status = FaultQuery(mContext->mDevice, &Counts, &Info);
				if (Status == VK_SUCCESS || Status == VK_INCOMPLETE)
				{
					Snapshot.mbNativeFaultDataAvailable = true;
					Snapshot.mbTruncated |= Status == VK_INCOMPLETE;
					Snapshot.mMessages.emplace_back(Info.description,
					    strnlen(Info.description, sizeof(Info.description)));
					for (uint32_t Index = 0;
					    Index < eastl::min<uint32_t>(Counts.addressInfoCount, static_cast<uint32_t>(Addresses.size()));
					    ++Index)
					{
						const auto& Address = Addresses[Index];
						FArdaRHIFaultDiagnostic Fault;
						Fault.mAddress = Address.reportedAddress;
						Fault.mDescription =
						    vk::to_string(static_cast<vk::DeviceFaultAddressTypeEXT>(Address.addressType)).c_str();
						Snapshot.mFaults.push_back(eastl::move(Fault));
					}
					for (uint32_t Index = 0;
					    Index < eastl::min<uint32_t>(Counts.vendorInfoCount, static_cast<uint32_t>(Vendors.size()));
					    ++Index)
					{
						if (Snapshot.mMessages.size() == ArdaRHIMaxDiagnosticEntries)
						{
							Snapshot.mbTruncated = true;
							break;
						}
						Snapshot.mMessages.emplace_back(Vendors[Index].description,
						    strnlen(Vendors[Index].description, sizeof(Vendors[Index].description)));
					}
				}
				else
				{
					Snapshot.mMessages.push_back("Vulkan device-fault details could not be retrieved.");
				}
			}
			else
			{
				Snapshot.mMessages.push_back("Vulkan device-fault counts could not be retrieved.");
			}
		}
		return {eastl::move(Snapshot), {}};
	}

	FArdaRHIStatus FArdaVulkanProviderDevice::WaitForIdle()
	{
		return VulkanTry(
		    [&]() -> FArdaRHIStatus
		    {
			    {
				    std::lock_guard<std::mutex> Lock(mContext->mQueueMutex);
				    mContext->mQueue.waitIdle();
				    if (mContext->mComputeQueue && mContext->mComputeQueue != mContext->mQueue)
				    {
					    mContext->mComputeQueue.waitIdle();
				    }
				    if (mContext->mCopyQueue && mContext->mCopyQueue != mContext->mQueue &&
				        mContext->mCopyQueue != mContext->mComputeQueue)
				    {
					    mContext->mCopyQueue.waitIdle();
				    }
			    }
			    CollectVulkanQuarantine();
			    {
				    std::lock_guard<std::mutex> Lock(mSparseBindingMutex);
				    mPendingSparseBindings.clear();
			    }
			    std::lock_guard<std::mutex> Lock(mSubmissionMutex);
			    for (auto& Submission : mPendingSubmissions)
			    {
				    Submission.mFenceLease->mbArmed = false;
			    }
			    mPendingSubmissions.clear();
			    return {};
		    });
	}

	class FArdaVulkanSwapChain final : public FArdaSwapChainBase
	{
	public:
		FArdaVulkanSwapChain(eastl::shared_ptr<FArdaVulkanContext> Context,
		    eastl::shared_ptr<FArdaVulkanProviderDevice> ProviderDevice,
		    FArdaRHIDeviceRef ArdaDevice,
		    uint32_t Width,
		    uint32_t Height)
		    : FArdaSwapChainBase(eastl::move(ProviderDevice), eastl::move(ArdaDevice), Width, Height),
		      mContext(eastl::move(Context))
		{
		}

		~FArdaVulkanSwapChain() override
		{
			WaitForIdle();
			ReleaseResources();
			if (mAcquireFence)
			{
				mContext->mDevice.destroyFence(mAcquireFence);
			}
			if (mSwapchain)
			{
				mContext->mDevice.destroySwapchainKHR(mSwapchain);
			}
		}

		bool Initialize()
		{
			try
			{
				mAcquireFence = mContext->mDevice.createFence({});
				return CreateResources();
			}
			catch (const vk::SystemError& Error)
			{
				mError = Error.what();
				return false;
			}
		}

		bool Resize(uint32_t Width, uint32_t Height) override
		{
			if (Width == 0 || Height == 0 || (Width == mWidth && Height == mHeight))
			{
				return true;
			}
			WaitForIdle();
			ReleaseResources();
			if (mSwapchain)
			{
				mContext->mDevice.destroySwapchainKHR(mSwapchain);
				mSwapchain = nullptr;
			}
			mWidth = Width;
			mHeight = Height;
			const bool bCreated = CreateResources();
			if (bCreated)
			{
				NotifyCustomPresentResize();
			}
			return bCreated;
		}

		bool AcquireFrame(FArdaRHIFramebufferRef& OutFramebuffer) override
		{
			OutFramebuffer = nullptr;
			try
			{
				const auto ResetResult = mContext->mDevice.resetFences(1, &mAcquireFence);
				if (ResetResult != vk::Result::eSuccess)
				{
					mError = VulkanFailure("Failed to reset the Vulkan acquisition fence.", ResetResult).mMessage;
					return false;
				}
				const auto Acquired = mContext->mDevice.acquireNextImageKHR(mSwapchain, UINT64_MAX, {}, mAcquireFence);
				if (Acquired.result != vk::Result::eSuccess && Acquired.result != vk::Result::eSuboptimalKHR)
				{
					mError = VulkanFailure("Failed to acquire a Vulkan swap-chain image.", Acquired.result).mMessage;
					return false;
				}
				const auto WaitResult = mContext->mDevice.waitForFences(1, &mAcquireFence, true, UINT64_MAX);
				if (WaitResult != vk::Result::eSuccess)
				{
					mError = VulkanFailure("Failed to wait for Vulkan image acquisition.", WaitResult).mMessage;
					return false;
				}
				mImageIndex = Acquired.value;
				auto& InitialTransition = mInitialTransitions[mImageIndex];
				if (InitialTransition)
				{
					const auto Submitted = mArdaDevice->ExecuteCommandList(InitialTransition);
					if (!Submitted)
					{
						mError = Submitted.mStatus.mMessage;
						return false;
					}
					InitialTransition = nullptr;
				}
				OutFramebuffer = mFramebuffers[mImageIndex];
				mError.clear();
				return static_cast<bool>(OutFramebuffer);
			}
			catch (const vk::OutOfDateKHRError&)
			{
				mError = "The Vulkan swap chain is out of date.";
				return false;
			}
			catch (const vk::SystemError& Error)
			{
				mError = Error.what();
				return false;
			}
		}

		bool Present() override
		{
			try
			{
				if (mImageIndex >= mRenderFinished.size())
				{
					mError = "The Vulkan swap-chain image has no presentation semaphore.";
					return false;
				}
				const auto CustomOutcome =
				    RunCustomPresent(mTextures[mImageIndex], "The Vulkan custom-present callback failed.");
				if (CustomOutcome != EArdaCustomPresentOutcome::ContinueNative)
				{
					return CustomOutcome == EArdaCustomPresentOutcome::Handled;
				}
				const vk::Semaphore RenderFinished = mRenderFinished[mImageIndex];
				vk::SubmitInfo Signal;
				Signal.signalSemaphoreCount = 1;
				Signal.pSignalSemaphores = &RenderFinished;
				vk::PresentInfoKHR Info;
				Info.waitSemaphoreCount = 1;
				Info.pWaitSemaphores = &RenderFinished;
				Info.swapchainCount = 1;
				Info.pSwapchains = &mSwapchain;
				Info.pImageIndices = &mImageIndex;
				std::lock_guard<std::mutex> Lock(mContext->mQueueMutex);
				mContext->mQueue.submit(Signal, {});
				const vk::Result Result = mContext->mQueue.presentKHR(Info);
				if (Result != vk::Result::eSuccess && Result != vk::Result::eSuboptimalKHR)
				{
					mError = VulkanFailure("Failed to present the Vulkan swap chain.", Result).mMessage;
					return false;
				}
				PostCustomPresent();
				mError.clear();
				return true;
			}
			catch (const vk::OutOfDateKHRError&)
			{
				mError = "The Vulkan swap chain is out of date.";
				return false;
			}
			catch (const vk::SystemError& Error)
			{
				mError = Error.what();
				return false;
			}
		}

	private:
		bool CreateResources()
		{
			try
			{
				const auto Capabilities = mContext->mPhysicalDevice.getSurfaceCapabilitiesKHR(mContext->mSurface);
				const auto Formats = mContext->mPhysicalDevice.getSurfaceFormatsKHR(mContext->mSurface);
				if (Formats.empty())
				{
					mError = "The Vulkan surface exposes no presentation formats.";
					return false;
				}
				vk::SurfaceFormatKHR SurfaceFormat = Formats.front();
				for (const auto& Candidate : Formats)
				{
					if (Candidate.format == vk::Format::eB8G8R8A8Unorm &&
					    Candidate.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear)
					{
						SurfaceFormat = Candidate;
						break;
					}
				}
				mFormat = SurfaceFormat.format == vk::Format::eB8G8R8A8Unorm ? EArdaRHIFormat::BGRA8UNorm
				                                                             : EArdaRHIFormat::RGBA8UNorm;
				vk::Extent2D Extent(mWidth, mHeight);
				if (Capabilities.currentExtent.width != UINT32_MAX)
				{
					Extent = Capabilities.currentExtent;
				}
				else
				{
					Extent.width = eastl::max(Capabilities.minImageExtent.width,
					    eastl::min(Capabilities.maxImageExtent.width, Extent.width));
					Extent.height = eastl::max(Capabilities.minImageExtent.height,
					    eastl::min(Capabilities.maxImageExtent.height, Extent.height));
				}
				mWidth = Extent.width;
				mHeight = Extent.height;
				uint32_t ImageCount = eastl::max(2u, Capabilities.minImageCount);
				if (Capabilities.maxImageCount)
				{
					ImageCount = eastl::min(ImageCount, Capabilities.maxImageCount);
				}
				vk::SwapchainCreateInfoKHR Info;
				Info.surface = mContext->mSurface;
				Info.minImageCount = ImageCount;
				Info.imageFormat = SurfaceFormat.format;
				Info.imageColorSpace = SurfaceFormat.colorSpace;
				Info.imageExtent = Extent;
				Info.imageArrayLayers = 1;
				Info.imageUsage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst;
				Info.imageSharingMode = vk::SharingMode::eExclusive;
				Info.preTransform = Capabilities.currentTransform;
				Info.compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque;
				Info.presentMode = vk::PresentModeKHR::eFifo;
				Info.clipped = true;
				mSwapchain = mContext->mDevice.createSwapchainKHR(Info);
				const auto Images = mContext->mDevice.getSwapchainImagesKHR(mSwapchain);
				mFramebuffers.resize(Images.size());
				mTextures.resize(Images.size());
				mInitialTransitions.resize(Images.size());
				mRenderFinished.resize(Images.size());
				for (size_t Index = 0; Index < Images.size(); ++Index)
				{
					mRenderFinished[Index] = mContext->mDevice.createSemaphore({});
#if VK_USE_64_BIT_PTR_DEFINES
					const auto Handle = reinterpret_cast<uintptr_t>(static_cast<VkImage>(Images[Index]));
#else
					const auto Handle = static_cast<uintptr_t>(static_cast<VkImage>(Images[Index]));
#endif
					if (!ImportSwapChainImage(Handle,
					        "vulkan.image",
					        EArdaRHIResourceState::Discard,
					        "Vulkan swap-chain image",
					        mTextures[Index],
					        mFramebuffers[Index]))
					{
						ReleaseResources();
						return false;
					}
					auto Commands = mArdaDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
					FArdaRHIStatus Status = Commands ? Commands.mValue->Open() : Commands.mStatus;
					if (Status)
					{
						Status =
						    Commands.mValue->SetTextureState(*mTextures[Index], {}, EArdaRHIResourceState::Present);
					}
					if (Status)
					{
						Status = Commands.mValue->Close();
					}
					if (!Status)
					{
						mError = Status.mMessage;
						ReleaseResources();
						return false;
					}
					mInitialTransitions[Index] = Commands.mValue;
				}
				mError.clear();
				return true;
			}
			catch (const vk::SystemError& Error)
			{
				mError = Error.what();
				ReleaseResources();
				return false;
			}
		}

		void ReleaseResources()
		{
			mInitialTransitions.clear();
			mFramebuffers.clear();
			mTextures.clear();
			for (vk::Semaphore Semaphore : mRenderFinished)
			{
				if (Semaphore)
				{
					mContext->mDevice.destroySemaphore(Semaphore);
				}
			}
			mRenderFinished.clear();
			if (mArdaDevice)
			{
				mArdaDevice->TrimDescriptorCaches();
			}
		}

		eastl::shared_ptr<FArdaVulkanContext> mContext;
		vk::SwapchainKHR mSwapchain;
		vk::Fence mAcquireFence;
		eastl::vector<FArdaRHIFramebufferRef> mFramebuffers;
		eastl::vector<FArdaRHITextureRef> mTextures;
		eastl::vector<FArdaRHICommandListRef> mInitialTransitions;
		eastl::vector<vk::Semaphore> mRenderFinished;
		uint32_t mImageIndex = 0;
	};

	class FArdaVulkanDeviceContext final : public IArdaGraphicsRuntimeDeviceContext
	{
	public:
		~FArdaVulkanDeviceContext() override
		{
			if (mProviderDevice)
			{
				(void)mProviderDevice->WaitForIdle();
			}
			mProviderDevice.reset();
			if (mContext)
			{
				mContext->mDiagnosticCallback.store(nullptr, std::memory_order_release);
			}
			mContext.reset();
		}

		static FArdaGraphicsRuntimeDeviceCreateResult Create(const FArdaBackendConfiguration& Configuration,
		    const FArdaAdapterId& RequestedAdapter,
		    IArdaWindowSurface* WindowSurface,
		    const IArdaExternalDeviceProvider* ExternalProvider)
		{
			FArdaGraphicsRuntimeDeviceCreateResult Result;
			auto Context = eastl::make_unique<FArdaVulkanDeviceContext>();
			Result.mResult = Context->Initialize(Configuration, RequestedAdapter, WindowSurface, ExternalProvider);
			if (Result.mResult == EArdaInitializeResult::Success)
			{
				Result.mAdapter = Context->mAdapter;
				Result.mDevice = Context->mProviderDevice;
				Result.mContext = eastl::move(Context);
			}
			else
			{
				Result.mError = eastl::move(Context->mError);
			}
			return Result;
		}

		FArdaSwapChainCreateResult CreateSwapChain(uint32_t Width, uint32_t Height, FArdaRHIDeviceRef Device) override
		{
			FArdaSwapChainCreateResult Result;
			if (!mContext || !mContext->mSurface)
			{
				Result.mError = "Vulkan presentation was not initialized with a window surface.";
				return Result;
			}
			if (!Device)
			{
				Result.mError = "Vulkan presentation requires the core RHI device.";
				return Result;
			}
			auto SwapChain =
			    eastl::make_unique<FArdaVulkanSwapChain>(mContext, mProviderDevice, eastl::move(Device), Width, Height);
			if (!SwapChain->Initialize())
			{
				Result.mError = SwapChain->GetError();
				return Result;
			}
			Result.mSwapChain = eastl::move(SwapChain);
			return Result;
		}

	private:
		EArdaInitializeResult Initialize(const FArdaBackendConfiguration& Configuration,
		    const FArdaAdapterId& RequestedAdapter,
		    IArdaWindowSurface* WindowSurface,
		    const IArdaExternalDeviceProvider* ExternalProvider)
		{
			const bool bExternal = Configuration.mDeviceSource == EArdaDeviceSource::ExternalProvider;
			const bool bRequestedAdapter = !RequestedAdapter.mValue.empty();
			if (RequestedAdapter.mBackendName.empty() != RequestedAdapter.mValue.empty() ||
			    (bRequestedAdapter && (RequestedAdapter.mBackendName != "native-vulkan" || bExternal)))
			{
				mError =
				    "Vulkan requires its own adapter identity for owned devices and an empty identity for external devices.";
				return EArdaInitializeResult::Failure;
			}
			FArdaExternalDeviceDesc External;
			const auto HasProperty = [&External](const char* Name, const char* Value)
			{
				return eastl::any_of(External.mProperties.begin(),
				    External.mProperties.end(),
				    [=](const FArdaExternalDeviceProperty& Property)
				    {
					    return Property.mName == Name && Property.mValue == Value;
				    });
			};
			if (bExternal &&
			    (!ExternalProvider || !ExternalProvider->GetExternalDeviceDesc(External) ||
			        External.mBackendName != "native-vulkan" || External.mNativeApi != "vulkan" ||
			        !External.mInstance || !External.mAdapter || !External.mDevice))
			{
				mError =
				    "External Vulkan requires a native-vulkan descriptor with instance, physical device, and device.";
				return EArdaInitializeResult::Failure;
			}
			if (bExternal && Configuration.mbEnableValidation && !HasProperty("vulkan.validation", "enabled"))
			{
				mError =
				    "The host must enable Vulkan validation before device adoption and report vulkan.validation=enabled.";
				return EArdaInitializeResult::ValidationUnavailable;
			}
			if (bExternal && !HasProperty("vulkan.api-version", "1.3") && !HasProperty("vulkan.api-version", "1.4"))
			{
				mError = "The host must report vulkan.api-version=1.3 or 1.4 for its instance and device.";
				return EArdaInitializeResult::Unavailable;
			}
			mContext = eastl::make_shared<FArdaVulkanContext>();
			if (bExternal)
			{
				mContext->mbOwnsDevice = false;
				mContext->mNativeLifetime = ExternalProvider->GetLifetimeToken();
				mContext->mInstance = External.mInstance.As<VkInstance>();
				mContext->mPhysicalDevice = External.mAdapter.As<VkPhysicalDevice>();
				mContext->mDevice = External.mDevice.As<VkDevice>();
			}
			mContext->mDiagnosticCallback.store(Configuration.mMessageCallback, std::memory_order_release);
			try
			{
				const auto GetInstanceProcAddr =
				    mContext->mLoader.getProcAddress<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr");
				if (!GetInstanceProcAddr)
				{
					mError = "The Vulkan loader is unavailable.";
					return EArdaInitializeResult::Unavailable;
				}
				VULKAN_HPP_DEFAULT_DISPATCHER.init(GetInstanceProcAddr);
				uint32_t LoaderVersion = VK_API_VERSION_1_0;
				if (VULKAN_HPP_DEFAULT_DISPATCHER.vkEnumerateInstanceVersion)
				{
					LoaderVersion = vk::enumerateInstanceVersion();
				}
				if (LoaderVersion < VK_API_VERSION_1_3)
				{
					mError = "Vulkan 1.3 or newer is required by the native Vulkan 1.4 backend.";
					return EArdaInitializeResult::Unavailable;
				}
				const uint32_t InstanceApiVersion = bExternal
				    ? (HasProperty("vulkan.api-version", "1.4") ? VK_API_VERSION_1_4 : VK_API_VERSION_1_3)
				    : eastl::min(LoaderVersion, VK_API_VERSION_1_4);
				bool bValidationLayerEnabled = bExternal && HasProperty("vulkan.validation", "enabled");
				if (!bExternal)
				{
					eastl::vector<const char*> Extensions;
					if (WindowSurface)
					{
						const FArdaNativeWindowDesc WindowDesc = WindowSurface->GetNativeWindowDesc();
						if (WindowDesc.mType == EArdaNativeWindowType::Win32)
						{
#if defined(_WIN32)
							Extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
							Extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#else
							mError = "Win32 Vulkan presentation is unsupported on this platform.";
							return EArdaInitializeResult::Failure;
#endif
						}
						else
						{
							mError = "Vulkan presentation does not support this native window surface type.";
							return EArdaInitializeResult::Failure;
						}
					}
					eastl::vector<const char*> Layers;
					bool bDebugUtilsEnabled = false;
					if (Configuration.mbEnableValidation)
					{
						for (const auto& Layer : vk::enumerateInstanceLayerProperties())
						{
							if (std::strcmp(Layer.layerName, "VK_LAYER_KHRONOS_validation") == 0)
							{
								Layers.push_back("VK_LAYER_KHRONOS_validation");
								bValidationLayerEnabled = true;
								break;
							}
						}
						if (!bValidationLayerEnabled)
						{
							mError =
							    "Vulkan validation was requested, but VK_LAYER_KHRONOS_validation is unavailable. Install the layer or configure VK_LAYER_PATH. "
							    "Elevated applications ignore VK_LAYER_PATH and VK_ADD_LAYER_PATH; run from a non-elevated terminal or use a system-installed validation layer.";
							return EArdaInitializeResult::ValidationUnavailable;
						}
						if (bValidationLayerEnabled)
						{
							for (const auto& Extension : vk::enumerateInstanceExtensionProperties())
							{
								if (std::strcmp(Extension.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0)
								{
									bDebugUtilsEnabled = true;
									break;
								}
							}
							if (bDebugUtilsEnabled)
							{
								const bool bAlreadyEnabled = eastl::any_of(Extensions.begin(),
								    Extensions.end(),
								    [](const char* Extension)
								    {
									    return Extension &&
									        std::strcmp(Extension, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0;
								    });
								if (!bAlreadyEnabled)
								{
									Extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
								}
							}
							else if (Configuration.mMessageCallback)
							{
								Configuration.mMessageCallback->Message(EArdaDiagnosticSeverity::Warning,
								    "VK_EXT_debug_utils is unavailable; Vulkan validation messages cannot be forwarded.");
							}
						}
					}
					vk::DebugUtilsMessengerCreateInfoEXT DebugInfo;
					DebugInfo.messageSeverity = vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning |
					    vk::DebugUtilsMessageSeverityFlagBitsEXT::eError;
					DebugInfo.messageType = vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral |
					    vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation |
					    vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance;
					DebugInfo.pfnUserCallback = VulkanDebugCallback;
					DebugInfo.pUserData = &mContext->mDiagnosticCallback;
					vk::ApplicationInfo Application("Ardashir",
					    VK_MAKE_VERSION(0, 1, 0),
					    "Ardashir native Vulkan",
					    VK_MAKE_VERSION(0, 1, 0),
					    InstanceApiVersion);
					vk::InstanceCreateInfo InstanceInfo;
					InstanceInfo.pNext = bDebugUtilsEnabled ? &DebugInfo : nullptr;
					InstanceInfo.pApplicationInfo = &Application;
					InstanceInfo.enabledExtensionCount = static_cast<uint32_t>(Extensions.size());
					InstanceInfo.ppEnabledExtensionNames = Extensions.data();
					InstanceInfo.enabledLayerCount = static_cast<uint32_t>(Layers.size());
					InstanceInfo.ppEnabledLayerNames = Layers.data();
					mContext->mInstance = vk::createInstance(InstanceInfo);
					VULKAN_HPP_DEFAULT_DISPATCHER.init(mContext->mInstance);
					if (bDebugUtilsEnabled)
					{
						mContext->mDebugMessenger = mContext->mInstance.createDebugUtilsMessengerEXT(DebugInfo);
					}
				}
				else
				{
					VULKAN_HPP_DEFAULT_DISPATCHER.init(mContext->mInstance);
					VULKAN_HPP_DEFAULT_DISPATCHER.init(mContext->mDevice);
				}
				if (WindowSurface && bExternal &&
				    !HasProperty("vulkan.device-extension", VK_KHR_SWAPCHAIN_EXTENSION_NAME))
				{
					mError = "Host Vulkan presentation requires an enabled VK_KHR_swapchain extension.";
					return EArdaInitializeResult::Failure;
				}
				if (WindowSurface)
				{
					const FArdaNativeWindowDesc WindowDesc = WindowSurface->GetNativeWindowDesc();
					if (WindowDesc.mType == EArdaNativeWindowType::Win32 && WindowDesc.mWindow)
					{
#if defined(_WIN32)
						vk::Win32SurfaceCreateInfoKHR SurfaceInfo;
						SurfaceInfo.hinstance =
						    WindowDesc.mDisplay ? WindowDesc.mDisplay.As<HINSTANCE>() : GetModuleHandleW(nullptr);
						SurfaceInfo.hwnd = WindowDesc.mWindow.As<HWND>();
						mContext->mSurface = mContext->mInstance.createWin32SurfaceKHR(SurfaceInfo);
#endif
					}
					if (!mContext->mSurface)
					{
						mError = "Failed to create the Vulkan presentation surface from native window handles.";
						return EArdaInitializeResult::Failure;
					}
				}

				if (!bExternal)
				{
					int SelectedScore = -1;
					for (const auto& Physical : mContext->mInstance.enumeratePhysicalDevices())
					{
						if (bRequestedAdapter &&
						    !(DescribeVulkanAdapter(Physical, VULKAN_HPP_DEFAULT_DISPATCHER).mId == RequestedAdapter))
						{
							continue;
						}
						const auto QueueFamilies = Physical.getQueueFamilyProperties();
						for (uint32_t Index = 0; Index < QueueFamilies.size(); ++Index)
						{
							if (!(QueueFamilies[Index].queueFlags & vk::QueueFlagBits::eGraphics))
							{
								continue;
							}
							if (mContext->mSurface && !Physical.getSurfaceSupportKHR(Index, mContext->mSurface))
							{
								continue;
							}
							vk::PhysicalDeviceVulkan13Features Vulkan13;
							vk::PhysicalDeviceFeatures2 Features;
							Features.pNext = &Vulkan13;
							Physical.getFeatures2(&Features);
							if (!Vulkan13.dynamicRendering || !Vulkan13.synchronization2)
							{
								continue;
							}
							const auto Properties = Physical.getProperties();
							const int Score = Properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu ? 100 : 10;
							if (Score > SelectedScore)
							{
								SelectedScore = Score;
								mContext->mPhysicalDevice = Physical;
								mContext->mQueueFamily = Index;
							}
							break;
						}
					}
					if (!mContext->mPhysicalDevice)
					{
						mError = bRequestedAdapter
						    ? "The requested Vulkan adapter is unavailable or lacks graphics, presentation, dynamic rendering, or synchronization2 support."
						    : "No Vulkan adapter supports graphics, dynamic rendering, and synchronization2.";
						return EArdaInitializeResult::Unavailable;
					}
				}
				mAdapter = DescribeVulkanAdapter(mContext->mPhysicalDevice, VULKAN_HPP_DEFAULT_DISPATCHER);
				const auto SelectedQueueFamilies = mContext->mPhysicalDevice.getQueueFamilyProperties();
				mContext->mComputeQueueFamily = mContext->mQueueFamily;
				mContext->mCopyQueueFamily = mContext->mQueueFamily;
				for (uint32_t Index = 0; Index < SelectedQueueFamilies.size(); ++Index)
				{
					const auto Flags = SelectedQueueFamilies[Index].queueFlags;
					if ((Flags & vk::QueueFlagBits::eCompute) && !(Flags & vk::QueueFlagBits::eGraphics))
					{
						mContext->mComputeQueueFamily = Index;
						break;
					}
				}
				for (uint32_t Index = 0; Index < SelectedQueueFamilies.size(); ++Index)
				{
					const auto Flags = SelectedQueueFamilies[Index].queueFlags;
					if ((Flags & vk::QueueFlagBits::eTransfer) && !(Flags & vk::QueueFlagBits::eGraphics) &&
					    !(Flags & vk::QueueFlagBits::eCompute))
					{
						mContext->mCopyQueueFamily = Index;
						break;
					}
				}
				uint32_t GraphicsQueueIndex = 0;
				uint32_t ComputeQueueIndex = 0;
				uint32_t CopyQueueIndex = 0;
				uint32_t GraphicsQueueCount = 1;
				if (mContext->mComputeQueueFamily == mContext->mQueueFamily &&
				    SelectedQueueFamilies[mContext->mQueueFamily].queueCount > 1)
				{
					ComputeQueueIndex = 1;
					GraphicsQueueCount = 2;
				}
				if (mContext->mCopyQueueFamily == mContext->mQueueFamily &&
				    SelectedQueueFamilies[mContext->mQueueFamily].queueCount > 2)
				{
					CopyQueueIndex = 2;
					GraphicsQueueCount = 3;
				}
				else if (mContext->mCopyQueueFamily == mContext->mComputeQueueFamily &&
				    mContext->mCopyQueueFamily != mContext->mQueueFamily &&
				    SelectedQueueFamilies[mContext->mCopyQueueFamily].queueCount > 1)
				{
					CopyQueueIndex = 1;
				}
				if (bExternal)
				{
					eastl::array<bool, ArdaRHIQueueTypeCount> Seen{};
					for (const auto& Queue : External.mQueues)
					{
						const auto Role = GetArdaRHIQueueIndex(Queue.mType);
						if (Role >= Seen.size() || Seen[Role] || !Queue.mQueue ||
						    Queue.mFamilyIndex >= SelectedQueueFamilies.size() ||
						    Queue.mQueueIndex >= SelectedQueueFamilies[Queue.mFamilyIndex].queueCount)
						{
							mError = "Invalid or duplicate external Vulkan queue descriptor.";
							return EArdaInitializeResult::Failure;
						}
						const auto Flags = SelectedQueueFamilies[Queue.mFamilyIndex].queueFlags;
						const bool bEligible = Queue.mType == EArdaRHIQueueType::Graphics
						    ? bool(Flags & vk::QueueFlagBits::eGraphics)
						    : Queue.mType == EArdaRHIQueueType::Compute
						    ? bool(Flags & vk::QueueFlagBits::eCompute)
						    : bool(Flags &
						          (vk::QueueFlagBits::eTransfer | vk::QueueFlagBits::eGraphics |
						              vk::QueueFlagBits::eCompute));
						if (!bEligible)
						{
							mError = "The external Vulkan queue family cannot execute its declared role.";
							return EArdaInitializeResult::Failure;
						}
						Seen[Role] = true;
						if (Queue.mType == EArdaRHIQueueType::Graphics)
						{
							mContext->mQueueFamily = Queue.mFamilyIndex;
							mContext->mQueue = Queue.mQueue.As<VkQueue>();
						}
						else if (Queue.mType == EArdaRHIQueueType::Compute)
						{
							mContext->mComputeQueueFamily = Queue.mFamilyIndex;
							mContext->mComputeQueue = Queue.mQueue.As<VkQueue>();
						}
						else
						{
							mContext->mCopyQueueFamily = Queue.mFamilyIndex;
							mContext->mCopyQueue = Queue.mQueue.As<VkQueue>();
						}
					}
					if (!mContext->mQueue ||
					    (mContext->mSurface &&
					        !mContext->mPhysicalDevice.getSurfaceSupportKHR(mContext->mQueueFamily,
					            mContext->mSurface)))
					{
						mError =
						    "External Vulkan requires a graphics queue with presentation support when a surface is requested.";
						return EArdaInitializeResult::Failure;
					}
					if (!mContext->mComputeQueue)
					{
						mContext->mComputeQueueFamily = mContext->mQueueFamily;
						if (SelectedQueueFamilies[mContext->mQueueFamily].queueFlags & vk::QueueFlagBits::eCompute)
						{
							mContext->mComputeQueue = mContext->mQueue;
						}
					}
					if (!mContext->mCopyQueue)
					{
						mContext->mCopyQueueFamily = mContext->mQueueFamily;
						mContext->mCopyQueue = mContext->mQueue;
					}
				}
				mContext->mQueueCount = GraphicsQueueCount;
				mContext->mQueueSparseBinding[GetArdaRHIQueueIndex(EArdaRHIQueueType::Graphics)] = static_cast<bool>(
				    SelectedQueueFamilies[mContext->mQueueFamily].queueFlags & vk::QueueFlagBits::eSparseBinding);
				mContext->mQueueSparseBinding[GetArdaRHIQueueIndex(EArdaRHIQueueType::Compute)] =
				    static_cast<bool>(SelectedQueueFamilies[mContext->mComputeQueueFamily].queueFlags &
				        vk::QueueFlagBits::eSparseBinding);
				mContext->mQueueSparseBinding[GetArdaRHIQueueIndex(EArdaRHIQueueType::Copy)] = static_cast<bool>(
				    SelectedQueueFamilies[mContext->mCopyQueueFamily].queueFlags & vk::QueueFlagBits::eSparseBinding);
				eastl::array<float, ArdaRHIQueueTypeCount> Priorities{};
				Priorities.fill(1.f);
				eastl::vector<vk::DeviceQueueCreateInfo> QueueInfos;
				QueueInfos.emplace_back(vk::DeviceQueueCreateFlags{},
				    mContext->mQueueFamily,
				    GraphicsQueueCount,
				    Priorities.data());
				if (mContext->mComputeQueueFamily != mContext->mQueueFamily)
				{
					const uint32_t Count =
					    mContext->mCopyQueueFamily == mContext->mComputeQueueFamily && CopyQueueIndex == 1 ? 2u : 1u;
					QueueInfos.emplace_back(vk::DeviceQueueCreateFlags{},
					    mContext->mComputeQueueFamily,
					    Count,
					    Priorities.data());
				}
				if (mContext->mCopyQueueFamily != mContext->mQueueFamily &&
				    mContext->mCopyQueueFamily != mContext->mComputeQueueFamily)
				{
					QueueInfos.emplace_back(vk::DeviceQueueCreateFlags{},
					    mContext->mCopyQueueFamily,
					    1,
					    Priorities.data());
				}
				const auto AvailableExtensions = mContext->mPhysicalDevice.enumerateDeviceExtensionProperties();
				const auto HasExtension = [&AvailableExtensions, &HasProperty, bExternal](const char* Name)
				{
					if (bExternal && !HasProperty("vulkan.device-extension", Name))
					{
						return false;
					}
					return eastl::any_of(AvailableExtensions.begin(),
					    AvailableExtensions.end(),
					    [Name](const vk::ExtensionProperties& Extension)
					    {
						    return std::strcmp(Extension.extensionName, Name) == 0;
					    });
				};

#if defined(ARDA_ENABLE_CUDA)
				mContext->mbCudaExternalMemory =
				    HasExtension(VulkanCudaMemoryExtension) && HasExtension(VulkanCudaSemaphoreExtension);

				// External hosts must explicitly configure their external queue capacity;
				// the borrowed-device contract does not currently describe that capacity.
				mContext->mbCudaExternalQueue = !bExternal &&
				    Configuration.mNativeInteropMode != EArdaNativeInteropMode::ContextSwitch &&
				    HasExtension(VK_NV_EXTERNAL_COMPUTE_QUEUE_EXTENSION_NAME);
				if (mContext->mbCudaExternalQueue)
				{
					VkPhysicalDeviceExternalComputeQueuePropertiesNV ExternalProperties{
					    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_COMPUTE_QUEUE_PROPERTIES_NV};
					VkPhysicalDeviceProperties2 Properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
					Properties.pNext = &ExternalProperties;
					VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceProperties2(mContext->mPhysicalDevice,
					    &Properties);
					mContext->mbCudaExternalQueue =
					    ExternalProperties.maxExternalQueues > 0 && ExternalProperties.externalDataSize > 0;
				}
#endif
				vk::PhysicalDeviceVulkan13Features Supported13;
				vk::PhysicalDeviceShaderFloat16Int8Features SupportedPrecision;
				vk::PhysicalDeviceSeparateDepthStencilLayoutsFeatures SupportedSeparateLayouts;
				vk::PhysicalDeviceHostQueryResetFeatures SupportedHostQueryReset;
				vk::PhysicalDeviceFaultFeaturesEXT SupportedFault;
				vk::PhysicalDeviceTimelineSemaphoreFeatures SupportedTimeline;
				vk::PhysicalDeviceDescriptorIndexingFeatures SupportedIndexing;
				vk::PhysicalDeviceBufferDeviceAddressFeatures SupportedAddress;
				vk::PhysicalDeviceAccelerationStructureFeaturesKHR SupportedAS;
				vk::PhysicalDeviceRayTracingPipelineFeaturesKHR SupportedRT;
				vk::PhysicalDeviceRayQueryFeaturesKHR SupportedRayQuery;
				vk::PhysicalDeviceMeshShaderFeaturesEXT SupportedMesh;
				vk::PhysicalDeviceOpacityMicromapFeaturesEXT SupportedMicromap;
				vk::PhysicalDeviceDescriptorBufferFeaturesEXT SupportedDescriptorBuffer;
				vk::PhysicalDeviceDescriptorHeapFeaturesEXT SupportedDescriptorHeap;
				vk::PhysicalDeviceFeatures2 SupportedFeatures;
				SupportedFeatures.pNext = &Supported13;
				Supported13.pNext = &SupportedTimeline;
				SupportedTimeline.pNext = &SupportedIndexing;
				SupportedIndexing.pNext = &SupportedAddress;
				SupportedAddress.pNext = &SupportedAS;
				SupportedAS.pNext = &SupportedRT;
				SupportedRT.pNext = &SupportedRayQuery;
				SupportedRayQuery.pNext = &SupportedMesh;
				SupportedMesh.pNext = &SupportedMicromap;
				SupportedMicromap.pNext = &SupportedDescriptorBuffer;
				SupportedDescriptorBuffer.pNext = &SupportedDescriptorHeap;
				SupportedDescriptorHeap.pNext = &SupportedPrecision;
				SupportedPrecision.pNext = &SupportedSeparateLayouts;
				SupportedSeparateLayouts.pNext = &SupportedHostQueryReset;
				SupportedHostQueryReset.pNext = &SupportedFault;
				mContext->mPhysicalDevice.getFeatures2(&SupportedFeatures);

				// Supported features are queried from hardware. Adopted devices may only use
				// the subset the host explicitly enabled at vkCreateDevice time.
				if (bExternal)
				{
					const auto MaskFeature = [&](auto& Feature, const char* Name)
					{
						Feature = Feature && HasProperty("vulkan.enabled-feature", Name);
					};
					MaskFeature(Supported13.dynamicRendering, "dynamicRendering");
					MaskFeature(Supported13.synchronization2, "synchronization2");
					MaskFeature(Supported13.shaderIntegerDotProduct, "shaderIntegerDotProduct");
					MaskFeature(SupportedTimeline.timelineSemaphore, "timelineSemaphore");
					MaskFeature(SupportedHostQueryReset.hostQueryReset, "hostQueryReset");
					MaskFeature(SupportedFault.deviceFault, "deviceFault");
					MaskFeature(SupportedPrecision.shaderFloat16, "shaderFloat16");
					MaskFeature(SupportedPrecision.shaderInt8, "shaderInt8");
					MaskFeature(SupportedSeparateLayouts.separateDepthStencilLayouts, "separateDepthStencilLayouts");
					MaskFeature(SupportedIndexing.shaderSampledImageArrayNonUniformIndexing,
					    "shaderSampledImageArrayNonUniformIndexing");
					MaskFeature(SupportedIndexing.shaderStorageImageArrayNonUniformIndexing,
					    "shaderStorageImageArrayNonUniformIndexing");
					MaskFeature(SupportedIndexing.shaderStorageBufferArrayNonUniformIndexing,
					    "shaderStorageBufferArrayNonUniformIndexing");
					MaskFeature(SupportedIndexing.runtimeDescriptorArray, "runtimeDescriptorArray");
					MaskFeature(SupportedIndexing.descriptorBindingPartiallyBound, "descriptorBindingPartiallyBound");
					MaskFeature(SupportedIndexing.descriptorBindingVariableDescriptorCount,
					    "descriptorBindingVariableDescriptorCount");
					MaskFeature(SupportedIndexing.descriptorBindingSampledImageUpdateAfterBind,
					    "descriptorBindingSampledImageUpdateAfterBind");
					MaskFeature(SupportedIndexing.descriptorBindingStorageImageUpdateAfterBind,
					    "descriptorBindingStorageImageUpdateAfterBind");
					MaskFeature(SupportedIndexing.descriptorBindingStorageBufferUpdateAfterBind,
					    "descriptorBindingStorageBufferUpdateAfterBind");
					MaskFeature(SupportedIndexing.descriptorBindingUniformBufferUpdateAfterBind,
					    "descriptorBindingUniformBufferUpdateAfterBind");
					MaskFeature(SupportedIndexing.descriptorBindingUpdateUnusedWhilePending,
					    "descriptorBindingUpdateUnusedWhilePending");
					MaskFeature(SupportedAddress.bufferDeviceAddress, "bufferDeviceAddress");
					MaskFeature(SupportedAS.accelerationStructure, "accelerationStructure");
					MaskFeature(SupportedRT.rayTracingPipeline, "rayTracingPipeline");
					MaskFeature(SupportedRT.rayTracingPipelineTraceRaysIndirect, "rayTracingPipelineTraceRaysIndirect");
					MaskFeature(SupportedRayQuery.rayQuery, "rayQuery");
					MaskFeature(SupportedMesh.taskShader, "taskShader");
					MaskFeature(SupportedMesh.meshShader, "meshShader");
					MaskFeature(SupportedMicromap.micromap, "micromap");
					MaskFeature(SupportedDescriptorBuffer.descriptorBuffer, "descriptorBuffer");
					MaskFeature(SupportedDescriptorHeap.descriptorHeap, "descriptorHeap");
					MaskFeature(SupportedFeatures.features.fillModeNonSolid, "fillModeNonSolid");
					MaskFeature(SupportedFeatures.features.samplerAnisotropy, "samplerAnisotropy");
					MaskFeature(SupportedFeatures.features.geometryShader, "geometryShader");
					MaskFeature(SupportedFeatures.features.tessellationShader, "tessellationShader");
					MaskFeature(SupportedFeatures.features.shaderFloat64, "shaderFloat64");
					MaskFeature(SupportedFeatures.features.shaderInt16, "shaderInt16");
					MaskFeature(SupportedFeatures.features.shaderInt64, "shaderInt64");
					MaskFeature(SupportedFeatures.features.vertexPipelineStoresAndAtomics,
					    "vertexPipelineStoresAndAtomics");
					MaskFeature(SupportedFeatures.features.fragmentStoresAndAtomics, "fragmentStoresAndAtomics");
					MaskFeature(SupportedFeatures.features.multiDrawIndirect, "multiDrawIndirect");
					MaskFeature(SupportedFeatures.features.drawIndirectFirstInstance, "drawIndirectFirstInstance");
					MaskFeature(SupportedFeatures.features.sparseBinding, "sparseBinding");
					MaskFeature(SupportedFeatures.features.sparseResidencyBuffer, "sparseResidencyBuffer");
					MaskFeature(SupportedFeatures.features.sparseResidencyImage2D, "sparseResidencyImage2D");
					MaskFeature(SupportedFeatures.features.sparseResidencyImage3D, "sparseResidencyImage3D");
					MaskFeature(SupportedFeatures.features.sparseResidencyAliased, "sparseResidencyAliased");
				}
				if (!Supported13.dynamicRendering || !Supported13.synchronization2 ||
				    !SupportedTimeline.timelineSemaphore)
				{
					mError =
					    "Vulkan requires enabled dynamicRendering, synchronization2, and timelineSemaphore features.";
					return EArdaInitializeResult::Unavailable;
				}
				mContext->mEnabledFeatures = SupportedFeatures.features;

				const bool bDeferredHost = HasExtension(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
				mContext->mbAccelerationStructure = bDeferredHost &&
				    HasExtension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && SupportedAS.accelerationStructure &&
				    SupportedAddress.bufferDeviceAddress;
				mContext->mbBufferDeviceAddress = SupportedAddress.bufferDeviceAddress;
				mContext->mbRayTracingPipeline = mContext->mbAccelerationStructure &&
				    HasExtension(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME) && SupportedRT.rayTracingPipeline;
				mContext->mbRayQuery = mContext->mbAccelerationStructure &&
				    HasExtension(VK_KHR_RAY_QUERY_EXTENSION_NAME) && SupportedRayQuery.rayQuery;
				mContext->mbMeshShader = HasExtension(VK_EXT_MESH_SHADER_EXTENSION_NAME) && SupportedMesh.meshShader;
				mContext->mbOpacityMicromap = mContext->mbAccelerationStructure &&
				    HasExtension(VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME) && SupportedMicromap.micromap;
				mContext->mbDescriptorIndexing = SupportedIndexing.runtimeDescriptorArray &&
				    SupportedIndexing.descriptorBindingPartiallyBound &&
				    SupportedIndexing.descriptorBindingVariableDescriptorCount;
				mContext->mbDescriptorBuffer =
				    HasExtension(VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME) && SupportedDescriptorBuffer.descriptorBuffer;
				mContext->mbDescriptorHeap =
				    HasExtension(VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME) && SupportedDescriptorHeap.descriptorHeap;
				mContext->mbMemoryBudget = HasExtension(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
				mContext->mbDeviceFault =
				    HasExtension(VK_EXT_DEVICE_FAULT_EXTENSION_NAME) && SupportedFault.deviceFault;
				mContext->mDescriptorIndexingFeatures = SupportedIndexing;
				mContext->mDescriptorIndexingFeatures.pNext = nullptr;
				mContext->mRayTracingPipelineFeatures = SupportedRT;
				mContext->mRayTracingPipelineFeatures.pNext = nullptr;
				mContext->mMeshShaderFeatures = SupportedMesh;
				mContext->mMeshShaderFeatures.pNext = nullptr;

				vk::PhysicalDeviceVulkan13Features Vulkan13;
				Vulkan13.synchronization2 = true;
				Vulkan13.dynamicRendering = true;
				Vulkan13.shaderIntegerDotProduct = Supported13.shaderIntegerDotProduct;
				vk::PhysicalDeviceShaderFloat16Int8Features Precision;
				Precision.shaderFloat16 = SupportedPrecision.shaderFloat16;
				Precision.shaderInt8 = SupportedPrecision.shaderInt8;
				vk::PhysicalDeviceSeparateDepthStencilLayoutsFeatures SeparateLayouts;
				SeparateLayouts.separateDepthStencilLayouts = SupportedSeparateLayouts.separateDepthStencilLayouts;
				vk::PhysicalDeviceHostQueryResetFeatures HostQueryReset;
				HostQueryReset.hostQueryReset = SupportedHostQueryReset.hostQueryReset;
				vk::PhysicalDeviceFaultFeaturesEXT Fault;
				Fault.deviceFault = mContext->mbDeviceFault;
				HostQueryReset.pNext = mContext->mbDeviceFault ? &Fault : nullptr;
				mContext->mbHostQueryReset = HostQueryReset.hostQueryReset;
				mContext->mMachineLearning.mbNativeFloat16 = Precision.shaderFloat16;
				mContext->mMachineLearning.mbNativeInt8 = Vulkan13.shaderIntegerDotProduct;
				vk::PhysicalDeviceTimelineSemaphoreFeatures TimelineFeatures;
				TimelineFeatures.timelineSemaphore = SupportedTimeline.timelineSemaphore;
				vk::PhysicalDeviceDescriptorIndexingFeatures Indexing;
				Indexing.shaderSampledImageArrayNonUniformIndexing =
				    SupportedIndexing.shaderSampledImageArrayNonUniformIndexing;
				Indexing.shaderStorageImageArrayNonUniformIndexing =
				    SupportedIndexing.shaderStorageImageArrayNonUniformIndexing;
				Indexing.shaderStorageBufferArrayNonUniformIndexing =
				    SupportedIndexing.shaderStorageBufferArrayNonUniformIndexing;
				Indexing.runtimeDescriptorArray = SupportedIndexing.runtimeDescriptorArray;
				Indexing.descriptorBindingPartiallyBound = SupportedIndexing.descriptorBindingPartiallyBound;
				Indexing.descriptorBindingVariableDescriptorCount =
				    SupportedIndexing.descriptorBindingVariableDescriptorCount;
				Indexing.descriptorBindingSampledImageUpdateAfterBind =
				    SupportedIndexing.descriptorBindingSampledImageUpdateAfterBind;
				Indexing.descriptorBindingStorageImageUpdateAfterBind =
				    SupportedIndexing.descriptorBindingStorageImageUpdateAfterBind;
				Indexing.descriptorBindingStorageBufferUpdateAfterBind =
				    SupportedIndexing.descriptorBindingStorageBufferUpdateAfterBind;
				Indexing.descriptorBindingUniformBufferUpdateAfterBind =
				    SupportedIndexing.descriptorBindingUniformBufferUpdateAfterBind;
				Indexing.descriptorBindingUpdateUnusedWhilePending =
				    SupportedIndexing.descriptorBindingUpdateUnusedWhilePending;
				vk::PhysicalDeviceBufferDeviceAddressFeatures Address;
				Address.bufferDeviceAddress = SupportedAddress.bufferDeviceAddress;
				vk::PhysicalDeviceAccelerationStructureFeaturesKHR AS;
				AS.accelerationStructure = mContext->mbAccelerationStructure;
				vk::PhysicalDeviceRayTracingPipelineFeaturesKHR RT;
				RT.rayTracingPipeline = mContext->mbRayTracingPipeline;
				RT.rayTracingPipelineTraceRaysIndirect =
				    mContext->mbRayTracingPipeline && SupportedRT.rayTracingPipelineTraceRaysIndirect;
				vk::PhysicalDeviceRayQueryFeaturesKHR RayQuery;
				RayQuery.rayQuery = mContext->mbRayQuery;
				vk::PhysicalDeviceMeshShaderFeaturesEXT Mesh;
				Mesh.taskShader = mContext->mbMeshShader && SupportedMesh.taskShader;
				Mesh.meshShader = mContext->mbMeshShader;
				vk::PhysicalDeviceOpacityMicromapFeaturesEXT Micromap;
				Micromap.micromap = mContext->mbOpacityMicromap;
				vk::PhysicalDeviceDescriptorBufferFeaturesEXT DescriptorBuffer;
				DescriptorBuffer.descriptorBuffer = mContext->mbDescriptorBuffer;
				vk::PhysicalDeviceDescriptorHeapFeaturesEXT DescriptorHeap;
				DescriptorHeap.descriptorHeap = mContext->mbDescriptorHeap;
				Vulkan13.pNext = &TimelineFeatures;
				TimelineFeatures.pNext = &Indexing;
				Indexing.pNext = &Address;
				Address.pNext = &AS;
				AS.pNext = &RT;
				RT.pNext = &RayQuery;
				RayQuery.pNext = &Mesh;
				Mesh.pNext = &Micromap;
				Micromap.pNext = &DescriptorBuffer;
				DescriptorBuffer.pNext = &DescriptorHeap;
				DescriptorHeap.pNext = &Precision;
				Precision.pNext = &SeparateLayouts;
				SeparateLayouts.pNext = &HostQueryReset;
				const auto& Supported = mContext->mEnabledFeatures;
				vk::PhysicalDeviceFeatures Enabled;
				Enabled.fillModeNonSolid = Supported.fillModeNonSolid;
				Enabled.samplerAnisotropy = Supported.samplerAnisotropy;
				Enabled.geometryShader = Supported.geometryShader;
				Enabled.tessellationShader = Supported.tessellationShader;
				Enabled.shaderFloat64 = Supported.shaderFloat64;
				Enabled.shaderInt16 = Supported.shaderInt16;
				Enabled.shaderInt64 = Supported.shaderInt64;
				Enabled.vertexPipelineStoresAndAtomics = Supported.vertexPipelineStoresAndAtomics;
				Enabled.fragmentStoresAndAtomics = Supported.fragmentStoresAndAtomics;
				Enabled.multiDrawIndirect = Supported.multiDrawIndirect;
				Enabled.drawIndirectFirstInstance = Supported.drawIndirectFirstInstance;
				Enabled.sparseBinding = Supported.sparseBinding;
				Enabled.sparseResidencyBuffer = Supported.sparseResidencyBuffer;
				Enabled.sparseResidencyImage2D = Supported.sparseResidencyImage2D;
				Enabled.sparseResidencyImage3D = Supported.sparseResidencyImage3D;
				Enabled.sparseResidencyAliased = Supported.sparseResidencyAliased;
				eastl::vector<const char*> DeviceExtensions;
				const auto AddExtension = [&DeviceExtensions](const char* Name)
				{
					if (eastl::find(DeviceExtensions.begin(), DeviceExtensions.end(), Name) == DeviceExtensions.end())
					{
						DeviceExtensions.push_back(Name);
					}
				};
				if (mContext->mSurface)
				{
					AddExtension(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
				}
				if (mContext->mbCudaExternalMemory)
				{
					AddExtension(VulkanCudaMemoryExtension);
					AddExtension(VulkanCudaSemaphoreExtension);
				}
				if (mContext->mbAccelerationStructure)
				{
					AddExtension(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
					AddExtension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
				}
				if (mContext->mbRayTracingPipeline)
				{
					AddExtension(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
				}
				if (mContext->mbRayQuery)
				{
					AddExtension(VK_KHR_RAY_QUERY_EXTENSION_NAME);
				}
				if (mContext->mbMeshShader)
				{
					AddExtension(VK_EXT_MESH_SHADER_EXTENSION_NAME);
				}
				if (mContext->mbOpacityMicromap)
				{
					AddExtension(VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME);
				}
				if (mContext->mbDescriptorBuffer)
				{
					AddExtension(VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME);
				}
				if (mContext->mbDescriptorHeap)
				{
					AddExtension(VK_EXT_DESCRIPTOR_HEAP_EXTENSION_NAME);
				}
				if (mContext->mbMemoryBudget)
				{
					AddExtension(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
				}
				if (mContext->mbDeviceFault)
				{
					AddExtension(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
				}
				if (HasExtension(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME))
				{
					AddExtension(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);
				}
				if (HasExtension(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME))
				{
					AddExtension(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
				}
				vk::DeviceCreateInfo DeviceInfo;
				DeviceInfo.pNext = &Vulkan13;
				VkExternalComputeQueueDeviceCreateInfoNV ExternalQueues{
				    VK_STRUCTURE_TYPE_EXTERNAL_COMPUTE_QUEUE_DEVICE_CREATE_INFO_NV};
				if (mContext->mbCudaExternalQueue)
				{
					AddExtension(VK_NV_EXTERNAL_COMPUTE_QUEUE_EXTENSION_NAME);
					ExternalQueues.reservedExternalQueues = 1;
					ExternalQueues.pNext = DeviceInfo.pNext;
					DeviceInfo.pNext = &ExternalQueues;
				}
				DeviceInfo.queueCreateInfoCount = static_cast<uint32_t>(QueueInfos.size());
				DeviceInfo.pQueueCreateInfos = QueueInfos.data();
				DeviceInfo.enabledExtensionCount = static_cast<uint32_t>(DeviceExtensions.size());
				DeviceInfo.ppEnabledExtensionNames = DeviceExtensions.data();
				DeviceInfo.pEnabledFeatures = &Enabled;
				if (!bExternal)
				{
					mContext->mEnabledFeatures = Enabled;
					mContext->mDevice = mContext->mPhysicalDevice.createDevice(DeviceInfo);
				}
				VULKAN_HPP_DEFAULT_DISPATCHER.init(mContext->mDevice);
				vk::PhysicalDeviceSubgroupProperties Subgroups;
				vk::PhysicalDeviceProperties2 ComputeProperties;
				ComputeProperties.pNext = &Subgroups;
				mContext->mPhysicalDevice.getProperties2(&ComputeProperties);
				auto& Compute = mContext->mMachineLearning;
				const auto RequiredOperations =
				    vk::SubgroupFeatureFlagBits::eBasic | vk::SubgroupFeatureFlagBits::eArithmetic;
				Compute.mbSubgroupOperations = (Subgroups.supportedStages & vk::ShaderStageFlagBits::eCompute) &&
				    (Subgroups.supportedOperations & RequiredOperations) == RequiredOperations;
				if (Compute.mbSubgroupOperations)
				{
					Compute.mSubgroupMinSize = Subgroups.subgroupSize;
					Compute.mSubgroupMaxSize = Subgroups.subgroupSize;
				}
				vk::PhysicalDeviceProperties2 Properties;
				Properties.pNext = &mContext->mRayTracingPipelineProperties;
				mContext->mRayTracingPipelineProperties.pNext = &mContext->mAccelerationStructureProperties;
				mContext->mAccelerationStructureProperties.pNext = &mContext->mMeshShaderProperties;
				mContext->mMeshShaderProperties.pNext = &mContext->mDescriptorHeapProperties;
				mContext->mDescriptorHeapProperties.pNext = &mContext->mDescriptorBufferProperties;
				mContext->mPhysicalDevice.getProperties2(&Properties);
				if (!bExternal)
				{
					mContext->mQueue = mContext->mDevice.getQueue(mContext->mQueueFamily, GraphicsQueueIndex);
					mContext->mComputeQueue =
					    mContext->mDevice.getQueue(mContext->mComputeQueueFamily, ComputeQueueIndex);
					mContext->mCopyQueue = mContext->mDevice.getQueue(mContext->mCopyQueueFamily, CopyQueueIndex);
				}
				if (mContext->mbCudaExternalMemory)
				{
					if (mContext->mbCudaExternalQueue)
					{
						auto Create = reinterpret_cast<PFN_vkCreateExternalComputeQueueNV>(
						    mContext->mDevice.getProcAddr("vkCreateExternalComputeQueueNV"));
						auto GetData = reinterpret_cast<PFN_vkGetExternalComputeQueueDataNV>(
						    mContext->mDevice.getProcAddr("vkGetExternalComputeQueueDataNV"));
						mContext->mDestroyExternalComputeQueue = reinterpret_cast<PFN_vkDestroyExternalComputeQueueNV>(
						    mContext->mDevice.getProcAddr("vkDestroyExternalComputeQueueNV"));
						if (Create && GetData && mContext->mDestroyExternalComputeQueue)
						{
							VkPhysicalDeviceExternalComputeQueuePropertiesNV Properties{
							    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_COMPUTE_QUEUE_PROPERTIES_NV};
							VkPhysicalDeviceProperties2 Query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
							Query.pNext = &Properties;
							VULKAN_HPP_DEFAULT_DISPATCHER.vkGetPhysicalDeviceProperties2(mContext->mPhysicalDevice,
							    &Query);
							VkExternalComputeQueueCreateInfoNV Info{
							    VK_STRUCTURE_TYPE_EXTERNAL_COMPUTE_QUEUE_CREATE_INFO_NV};
							Info.preferredQueue = mContext->mQueue;
							if (Properties.externalDataSize &&
							    Create(mContext->mDevice, &Info, nullptr, &mContext->mExternalComputeQueue) ==
							        VK_SUCCESS)
							{
								mContext->mExternalComputeData.resize(Properties.externalDataSize);
								VkExternalComputeQueueDataParamsNV Params{
								    VK_STRUCTURE_TYPE_EXTERNAL_COMPUTE_QUEUE_DATA_PARAMS_NV};
								GetData(mContext->mExternalComputeQueue,
								    &Params,
								    mContext->mExternalComputeData.data());
							}
						}
					}
					vk::PhysicalDeviceIDProperties Identity;
					vk::PhysicalDeviceProperties2 IdentityQuery;
					IdentityQuery.pNext = &Identity;
					mContext->mPhysicalDevice.getProperties2(&IdentityQuery);
					auto Cuda = CreateArdaVulkanCudaContext(Identity.deviceUUID.data(),
					    mContext->mExternalComputeData.empty() ? nullptr : mContext->mExternalComputeData.data(),
					    Configuration.mNativeInteropMode);
					if (Cuda)
					{
						mContext->mCudaContext = eastl::move(Cuda.mValue);
						mContext->mCudaCapabilities = mContext->mCudaContext->GetCapabilities();
					}
					else
					{
						mContext->mCudaCapabilities.mUnavailableReason = Cuda.mStatus.mMessage;
					}
				}
				mProviderDevice = eastl::make_shared<FArdaVulkanProviderDevice>(mContext,
				    Configuration.mPipelineCacheDirectory,
				    Configuration.mMessageCallback);
				auto BackendFeatures = ProbeVulkanBackendFeatures(mContext->mPhysicalDevice,
				    eastl::min(InstanceApiVersion, mContext->mPhysicalDevice.getProperties().apiVersion),
				    AvailableExtensions);
				BackendFeatures->Add("diagnostics.validation-enabled", bValidationLayerEnabled);
				if (auto Status = mProviderDevice->Initialize(eastl::move(BackendFeatures)); !Status)
				{
					mError = Status.mMessage;
					return EArdaInitializeResult::Failure;
				}
				if (mContext->mCudaContext)
				{
					FArdaRHITextureDesc Probe;
					Probe.mbExternalComputeInterop = true;
					Probe.mWidth = Probe.mHeight = 64;
					Probe.mFormat = EArdaRHIFormat::R32UInt;
					Probe.mUsage = EArdaRHITextureUsage::UnorderedAccess;
					const auto Image = mProviderDevice->CreateTexture(Probe);
					mContext->mCudaCapabilities.mbSurfaceAccess = bool(Image);
					mContext->mCudaCapabilities.mSurfaceUnavailableReason =
					    Image ? eastl::string{} : Image.mStatus.mMessage;
				}
				FArdaRHIFeatureRequirements GraphicsRequirements;
				for (const auto& Entry : Configuration.mRequiredFeatures.GetEntries())
				{
					if (Entry.mName.compare(0, 15, "native-compute.") != 0)
					{
						GraphicsRequirements.Require(Entry.mName,
						    Entry.mMinimumValue,
						    Entry.mRequiredBits,
						    Entry.mMaximumValue);
					}
				}
				if (auto Status = mProviderDevice->GetCapabilities()
				        .GetBackendFeatureList()
				        ->Evaluate(GraphicsRequirements)
				        .ToStatus();
				    !Status)
				{
					mError = Status.mMessage;
					mProviderDevice.reset();
					return EArdaInitializeResult::Unavailable;
				}
				mError.clear();
				return EArdaInitializeResult::Success;
			}
			catch (const vk::LayerNotPresentError& Error)
			{
				mError = Error.what();
				return Configuration.mbEnableValidation ? EArdaInitializeResult::ValidationUnavailable
				                                        : EArdaInitializeResult::Unavailable;
			}
			catch (const vk::SystemError& Error)
			{
				mError = Error.what();
				return EArdaInitializeResult::Unavailable;
			}
		}

		FArdaAdapterInfo mAdapter;
		eastl::string mError;
		eastl::shared_ptr<FArdaVulkanContext> mContext;
		eastl::shared_ptr<FArdaVulkanProviderDevice> mProviderDevice;
	};

	class FArdaVulkanRuntimeExtension final : public IArdaGraphicsRuntimeExtension
	{
	public:
		FArdaVulkanRuntimeExtension()
		{
			mDesc.mRuntimeId = ArdaGraphicsRuntimeVulkanId;
			mDesc.mDisplayName = "Native Vulkan 1.4";
			mDesc.mDescription =
			    "Vulkan 1.4 runtime supporting dynamic rendering, synchronization2, mesh shaders, ray tracing, and CUDA/CiG interop.";
			mDesc.mShaderBinaryFormat = EArdaShaderBinaryFormat::Spirv;
			mDesc.mShaderArtifactExtension = ".spv";
			mDesc.mShaderCompilerIdentity = "dxc-vulkan1.3-native-v2";
			mDesc.mbSupportsOwnedDevice = true;
			mDesc.mbSupportsExternalDevice = true;
			mDesc.mPriority = 200;
		}

		const FArdaGraphicsRuntimeDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		TArdaRHIResult<eastl::vector<FArdaAdapterInfo>> EnumerateAdapters() const override
		{
			return EnumerateVulkanAdapters();
		}

		FArdaGraphicsRuntimeDeviceCreateResult CreateDevice(const FArdaBackendConfiguration& Configuration,
		    const FArdaAdapterId& RequestedAdapter,
		    IArdaWindowSurface* WindowSurface,
		    const IArdaExternalDeviceProvider* ExternalProvider) override
		{
			return FArdaVulkanDeviceContext::Create(Configuration, RequestedAdapter, WindowSurface, ExternalProvider);
		}

		FArdaRHIStatus ConfigureShaderCompileInvocation(FArdaBackendShaderCompileInvocation& Invocation) const override
		{
			Invocation.mArguments.push_back("-spirv");
			Invocation.mArguments.push_back("-fspv-target-env=vulkan1.3");
			using FArdaShaderStage = EArdaRHIShaderStage;
			if (IsArdaRHIRayTracingShaderStage(Invocation.mStage))
			{
				Invocation.mArguments.push_back("-fspv-extension=SPV_KHR_ray_tracing");
			}
			if (Invocation.mStage == FArdaShaderStage::Amplification || Invocation.mStage == FArdaShaderStage::Mesh)
			{
				Invocation.mArguments.push_back("-fspv-extension=SPV_EXT_mesh_shader");
			}
			const auto AddShift = [&Invocation](const char* Flag, uint32_t Value, uint32_t Space)
			{
				Invocation.mArguments.push_back(Flag);
				const std::string ValueText = std::to_string(Value);
				Invocation.mArguments.push_back(ValueText.c_str());
				const std::string SpaceText = std::to_string(Space);
				Invocation.mArguments.push_back(SpaceText.c_str());
			};

			// DXC applies each shift to one register space only. Emit the
			// namespace-preserving mapping for every descriptor-set index
			// the native backend accepts so t/s/b/u never alias outside
			// space zero.
			for (uint32_t Space = 0; Space < 32; ++Space)
			{
				AddShift("-fvk-t-shift", TextureBindingOffset, Space);
				AddShift("-fvk-s-shift", SamplerBindingOffset, Space);
				AddShift("-fvk-b-shift", ConstantBindingOffset, Space);
				AddShift("-fvk-u-shift", UnorderedBindingOffset, Space);
			}
			return {};
		}

	private:
		FArdaGraphicsRuntimeDesc mDesc;
	};

	FArdaRHIStatus VulkanExtensionInitialize(const FArdaGraphicsRuntimeHostApiV1* HostApi, void* OwnerToken)
	{
		if (HostApi && HostApi->mRegisterHostInteropService)
		{
			return HostApi->mRegisterHostInteropService(OwnerToken,
			    ArdaCudaHostInteropServiceId,
			    GetArdaCudaHostInteropApi());
		}
		return {};
	}

	FArdaRHIStatus VulkanExtensionCreateRuntimes(const FArdaGraphicsRuntimeHostApiV1*,
	    void*,
	    eastl::vector<eastl::shared_ptr<IArdaGraphicsRuntimeExtension>>& OutRuntimes)
	{
		OutRuntimes.push_back(eastl::make_shared<FArdaVulkanRuntimeExtension>());
		return {};
	}

	void VulkanExtensionShutdown(const FArdaGraphicsRuntimeHostApiV1* HostApi, void* OwnerToken)
	{
		if (HostApi && HostApi->mUnregisterHostInteropService)
		{
			HostApi->mUnregisterHostInteropService(OwnerToken,
			    ArdaCudaHostInteropServiceId,
			    GetArdaCudaHostInteropApi());
		}
	}
}

extern "C" ARDA_GRAPHICS_EXTENSION_EXPORT const arda::FArdaGraphicsRuntimeExtensionDescriptorV1*
ArdaGetGraphicsRuntimeExtensionV1()
{
	static const arda::FArdaGraphicsRuntimeExtensionDescriptorV1 Descriptor{
	    arda::ArdaGraphicsRuntimeExtensionAbiVersion,
	    sizeof(arda::FArdaGraphicsRuntimeExtensionDescriptorV1),
	    arda::ArdaGraphicsRuntimeRhiInterfaceVersion,
	    0u,
	    "arda.graphics.vulkan",
	    "1.0.0",
	    &arda::vk_detail::VulkanExtensionCreateRuntimes,
	    &arda::vk_detail::VulkanExtensionInitialize,
	    &arda::vk_detail::VulkanExtensionShutdown};
	return &Descriptor;
}

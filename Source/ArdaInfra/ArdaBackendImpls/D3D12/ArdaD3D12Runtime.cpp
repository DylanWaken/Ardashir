#include "ArdaD3D12Internal.h"
#include "ArdaD3D12Features.h"
#include "CUDA/ArdaCudaHostInteropAbi.h"

namespace arda::d3d12_detail
{
	namespace
	{
		const FArdaGraphicsRuntimeHostApiV1* gD3D12HostApi = nullptr;
	}

	eastl::shared_ptr<const IArdaComputePipelineExtensionHandler> FindD3D12ComputePipelineExtension(
	    const char* ExtensionId)
	{
		if (gD3D12HostApi && gD3D12HostApi->mFindComputePipelineExtension)
		{
			return gD3D12HostApi->mFindComputePipelineExtension(ArdaGraphicsRuntimeD3D12Id, ExtensionId);
		}
		return FindArdaComputePipelineExtension(ArdaGraphicsRuntimeD3D12Id, ExtensionId);
	}
	FArdaAdapterInfo DescribeD3D12Adapter(const DXGI_ADAPTER_DESC1& Desc)
	{
		FArdaAdapterInfo Info;
		Info.mId.mBackendName = "native-d3d12";
		char Identity[32]{};
		std::snprintf(Identity,
		    sizeof(Identity),
		    "luid:%08x%08x",
		    static_cast<unsigned>(Desc.AdapterLuid.HighPart),
		    static_cast<unsigned>(Desc.AdapterLuid.LowPart));
		Info.mId.mValue = Identity;
		char Name[sizeof(Desc.Description) * 2]{};
		WideCharToMultiByte(CP_UTF8, 0, Desc.Description, -1, Name, sizeof(Name), nullptr, nullptr);
		Info.mName = Name;
		Info.mVendorId = Desc.VendorId;
		Info.mDeviceId = Desc.DeviceId;
		Info.mDeviceLocalMemoryBytes = Desc.DedicatedVideoMemory;
		Info.mbSoftware = (Desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
		return Info;
	}

	TArdaRHIResult<eastl::vector<FArdaAdapterInfo>> EnumerateD3D12Adapters()
	{
		// DXGI discovery does not create a device or enable the D3D12 debug layer.
		ComPtr<IDXGIFactory6> Factory;
		ARDA_D3D12_TRY_RET(eastl::vector<FArdaAdapterInfo>,
		    CreateDXGIFactory2(0, IID_PPV_ARGS(&Factory)),
		    "Cannot enumerate D3D12 adapters.");
		eastl::vector<FArdaAdapterInfo> Adapters;
		for (UINT Index = 0;; ++Index)
		{
			ComPtr<IDXGIAdapter1> Adapter;
			HRESULT Result = Factory->EnumAdapterByGpuPreference(Index,
			    DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
			    IID_PPV_ARGS(&Adapter));
			if (Result == DXGI_ERROR_NOT_FOUND)
			{
				break;
			}
			DXGI_ADAPTER_DESC1 Desc{};
			if (FAILED(Result) || FAILED(Result = Adapter->GetDesc1(&Desc)))
			{
				return {{}, D3D12Failure("Cannot read a D3D12 adapter.", Result)};
			}
			Adapters.push_back(DescribeD3D12Adapter(Desc));
		}
		return {eastl::move(Adapters), {}};
	}

	struct FArdaD3D12Quarantine
	{
		std::mutex mMutex;
		FArdaD3D12ProviderDevice* mDevices = nullptr;
	};

	FArdaD3D12Quarantine& GetD3D12Quarantine()
	{
		// Process lifetime: static destruction cannot prove retirement of a failed device wait.
		static auto* Registry = new FArdaD3D12Quarantine;
		return *Registry;
	}

	void CollectD3D12Quarantine()
	{
		auto& Registry = GetD3D12Quarantine();
		FArdaD3D12ProviderDevice* Retired = nullptr;
		{
			std::lock_guard<std::mutex> Lock(Registry.mMutex);
			for (auto** Entry = &Registry.mDevices; *Entry;)
			{
				auto* Device = *Entry;
				if (!Device->TryRetireForShutdown())
				{
					Entry = &Device->mNextQuarantined;
					continue;
				}
				*Entry = Device->mNextQuarantined;
				Device->mNextQuarantined = Retired;
				Retired = Device;
			}
		}
		// Releasing imported lifetime tokens may run application code. Keep it outside the registry lock.
		while (Retired)
		{
			auto* Device = Retired;
			Retired = Device->mNextQuarantined;
			delete Device;
		}
	}

	void ReleaseD3D12ProviderDevice(FArdaD3D12ProviderDevice* Device)
	{
		if (Device->TryRetireForShutdown())
		{
			delete Device;
			return;
		}
		Device->ReportDeferredShutdown();
		auto& Registry = GetD3D12Quarantine();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		Device->mNextQuarantined = Registry.mDevices;
		Registry.mDevices = Device;
	}

	void FArdaD3D12ProviderDevice::ReportDeferredShutdown() const
	{
		constexpr const char* Message =
		    "D3D12 shutdown could not prove GPU retirement; the device and submitted resources remain owned until a later initialization/GC proves completion or the process exits.";
		LogArdaPipelineCacheMessage(mDiagnosticCallback, EArdaDiagnosticSeverity::Warning, Message);
		OutputDebugStringA(Message);
	}

	bool FArdaD3D12ProviderDevice::TryRetireForShutdown()
	{
		if (FAILED(mD3DDevice->GetDeviceRemovedReason()))
		{
			return true;
		}
		bool bComplete = true;
		for (uint32_t Index = 0; Index < ArdaRHIQueueTypeCount; ++Index)
		{
			auto* Queue = GetQueue(static_cast<EArdaRHIQueueType>(Index));
			auto* Fence = mQueueFences[Index].Get();
			if (!Queue || !Fence)
			{
				continue;
			}
			uint64_t Value = mQueueFenceValues[Index].load(std::memory_order_relaxed);
			if (Fence->GetCompletedValue() >= Value)
			{
				continue;
			}
			if (mQueueLastSubmittedValues[Index].load(std::memory_order_relaxed) < Value)
			{
				// A failed signal reserved a value without enqueuing proof of retirement. Retry once.
				Value = mQueueFenceValues[Index].fetch_add(1, std::memory_order_relaxed) + 1;
				if (SUCCEEDED(Queue->Signal(Fence, Value)))
				{
					mQueueLastSubmittedValues[Index].store(Value, std::memory_order_relaxed);
				}
			}
			bComplete &= Fence->GetCompletedValue() >= Value;
		}
		for (const auto& Pending : mPendingSubmissions)
		{
			bComplete &= !Pending.mCudaReturnFence || Pending.mCudaReturnFence->GetCompletedValue() >= 2;
		}
		return bComplete;
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::Initialize()
	{
		CollectD3D12Quarantine();
		if (mD3DDevice->GetNodeCount() == 1)
		{
			const auto Luid = mD3DDevice->GetAdapterLuid();
			auto Lifetime =
			    eastl::make_shared<std::pair<ComPtr<ID3D12Device>, ComPtr<ID3D12CommandQueue>>>(mD3DDevice, mQueue);
			const auto Qualify = [&](EArdaNativeInteropMode Mode) -> FArdaRHIStatus
			{
				auto Context = CreateArdaD3D12CudaContext(mQueue.Get(), &Luid, Lifetime, Mode);
				if (!Context)
				{
					return Context.mStatus;
				}
				mCudaContext = Context.mValue;
				mCudaCapabilities = mCudaContext->GetCapabilities();
				FArdaRHITextureDesc Probe;
				Probe.mbExternalComputeInterop = true;
				Probe.mWidth = Probe.mHeight = 64;
				Probe.mFormat = EArdaRHIFormat::R32UInt;
				Probe.mUsage = EArdaRHITextureUsage::UnorderedAccess;
				const auto Image = CreateTexture(Probe);
				mCudaCapabilities.mbSurfaceAccess = bool(Image);
				mCudaCapabilities.mbLayeredSurfaceAccess &= mCudaCapabilities.mbSurfaceAccess;
				mCudaCapabilities.mSurfaceUnavailableReason = Image ? eastl::string{} : Image.mStatus.mMessage;
				return {};
			};
			auto Status = Qualify(mNativeInteropMode);
			if (!Status && mNativeInteropMode == EArdaNativeInteropMode::Automatic)
			{
				const auto Reason = Status.mMessage;
				Status = Qualify(EArdaNativeInteropMode::ContextSwitch);
				if (Status)
				{
					mCudaCapabilities.mFallbackReason = Reason;
				}
			}
			if (Status && mNativeInteropMode == EArdaNativeInteropMode::Automatic &&
			    mCudaCapabilities.mLaunchMode == EArdaCudaLaunchMode::D3D12CiG && !mCudaCapabilities.mbSurfaceAccess)
			{
				const auto Reason = mCudaCapabilities.mSurfaceUnavailableReason;
				auto CigContext = mCudaContext;
				const auto CigCapabilities = mCudaCapabilities;
				Status = Qualify(EArdaNativeInteropMode::ContextSwitch);
				if (Status)
				{
					mCudaCapabilities.mFallbackReason = Reason;
				}
				else
				{
					// Preserve qualified buffer CiG if even ordinary context creation fails.
					mCudaContext = eastl::move(CigContext);
					mCudaCapabilities = CigCapabilities;
					Status = {};
				}
			}
			if (!Status)
			{
				mCudaCapabilities.mUnavailableReason = Status.mMessage;
			}
		}
		D3D12_DESCRIPTOR_HEAP_DESC HeapDesc{};
		HeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		HeapDesc.NumDescriptors = D3D12ResourceDescriptorHeapCapacity;
		HeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		ARDA_D3D12_TRY(mD3DDevice->CreateDescriptorHeap(&HeapDesc, IID_PPV_ARGS(&mResourceHeap)),
		    "Failed to create the D3D12 resource descriptor heap.");
		HeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
		HeapDesc.NumDescriptors = D3D12SamplerDescriptorHeapCapacity;
		ARDA_D3D12_TRY(mD3DDevice->CreateDescriptorHeap(&HeapDesc, IID_PPV_ARGS(&mSamplerHeap)),
		    "Failed to create the D3D12 sampler descriptor heap.");
		mResourceDescriptorSize = mD3DDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		mSamplerDescriptorSize = mD3DDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
		mDescriptorAllocator = eastl::make_shared<FArdaD3D12DescriptorAllocator>();
		mDescriptorAllocator->Initialize(mResourceHeap, mSamplerHeap, mResourceDescriptorSize, mSamplerDescriptorSize);
		for (auto& Fence : mQueueFences)
		{
			ARDA_D3D12_TRY(mD3DDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&Fence)),
			    "Failed to create a D3D12 queue fence.");
		}
		ComPtr<IDXGIFactory4> Factory;
		if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&Factory))))
		{
			const LUID DeviceLuid = mD3DDevice->GetAdapterLuid();
			for (UINT Index = 0;; ++Index)
			{
				ComPtr<IDXGIAdapter1> Candidate;
				if (Factory->EnumAdapters1(Index, &Candidate) == DXGI_ERROR_NOT_FOUND)
				{
					break;
				}
				DXGI_ADAPTER_DESC1 AdapterDesc{};
				if (SUCCEEDED(Candidate->GetDesc1(&AdapterDesc)) &&
				    AdapterDesc.AdapterLuid.HighPart == DeviceLuid.HighPart &&
				    AdapterDesc.AdapterLuid.LowPart == DeviceLuid.LowPart)
				{
					(void)Candidate.As(&mDxgiAdapter);
					break;
				}
			}
		}
		mCapabilities.mQueues.mbGraphics = true;
		mCapabilities.mQueues.mbCompute = mComputeQueue != nullptr;
		mCapabilities.mQueues.mbCopy = mCopyQueue != nullptr;
		mCapabilities.mQueues.mbDedicatedComputeFamily = mComputeQueue != nullptr;
		mCapabilities.mQueues.mbDedicatedCopyFamily = mCopyQueue != nullptr;
		mCapabilities.mQueues.mbGpuWaits = true;
		// Every queue fence was created above; submissions signal increasing retained fence values.
		mCapabilities.mQueues.mbTimelineSynchronization = true;
		const auto TimestampBits = [](ID3D12CommandQueue* Queue) -> uint32_t
		{
			uint64_t Frequency = 0;
			return Queue && SUCCEEDED(Queue->GetTimestampFrequency(&Frequency)) && Frequency ? 64u : 0u;
		};
		mCapabilities.mQueues.mGraphicsTimestampValidBits = TimestampBits(mQueue.Get());
		mCapabilities.mQueues.mComputeTimestampValidBits = TimestampBits(mComputeQueue.Get());
		D3D12_FEATURE_DATA_D3D12_OPTIONS3 TimestampOptions{};
		if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3,
		        &TimestampOptions,
		        sizeof(TimestampOptions))) &&
		    TimestampOptions.CopyQueueTimestampQueriesSupported)
		{
			mCapabilities.mQueues.mCopyTimestampValidBits = TimestampBits(mCopyQueue.Get());
		}
		// Backend device creation requires feature level 12_0; GS/HS/DS are mandatory at this level.
		mCapabilities.mbGeometryShaders = true;
		mCapabilities.mbTessellationShaders = true;
		mCapabilities.mbVertexShaderStoresAndAtomics = true;
		mCapabilities.mbFragmentShaderStoresAndAtomics = true;
		mCapabilities.mbStagingTextures = true;
		mCapabilities.mbTextureCopies = true;
		mCapabilities.mbTextureResolve = true;
		mCapabilities.mbExplicitTransitions = true;
		mCapabilities.mbSplitTransitions = true;
		mCapabilities.mbIndirectCommands = true;
		mCapabilities.mbIndirectFirstInstance = true;
		mCapabilities.mbFormatSupportReported = true;
		auto& Limits = mCapabilities.mLimits;
		Limits.mMaxTexture1D = D3D12_REQ_TEXTURE1D_U_DIMENSION;
		Limits.mMaxTexture2D = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
		Limits.mMaxTexture3D = D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION;
		Limits.mMaxTextureCube = D3D12_REQ_TEXTURECUBE_DIMENSION;
		Limits.mMaxTextureArrayLayers = D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION;
		Limits.mMaxColorAttachments = D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT;
		Limits.mMaxViewports = D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
		Limits.mViewportBounds[0] = D3D12_VIEWPORT_BOUNDS_MIN;
		Limits.mViewportBounds[1] = D3D12_VIEWPORT_BOUNDS_MAX;
		Limits.mMaxViewportDimensions[0] = Limits.mMaxViewportDimensions[1] =
		    D3D12_VIEWPORT_BOUNDS_MAX - D3D12_VIEWPORT_BOUNDS_MIN;
		Limits.mMaxVertexAttributes = D3D12_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT;
		Limits.mMaxVertexBindings = D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;
		Limits.mMaxVertexStride = D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES;
		Limits.mMaxComputeWorkGroupCount[0] = Limits.mMaxComputeWorkGroupCount[1] =
		    Limits.mMaxComputeWorkGroupCount[2] = D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
		Limits.mMaxComputeWorkGroupSize[0] = D3D12_CS_THREAD_GROUP_MAX_X;
		Limits.mMaxComputeWorkGroupSize[1] = D3D12_CS_THREAD_GROUP_MAX_Y;
		Limits.mMaxComputeWorkGroupSize[2] = D3D12_CS_THREAD_GROUP_MAX_Z;
		Limits.mMaxComputeWorkGroupInvocations = D3D12_CS_THREAD_GROUP_MAX_THREADS_PER_GROUP;
		Limits.mMaxUniformBufferRange = D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16ull;
		Limits.mMinUniformBufferOffsetAlignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
		// Typed/structured storage ranges depend on element size; a universal byte cap would reject legal views.
		Limits.mMinStorageBufferOffsetAlignment =
		    1; // Element/stride-specific alignment is checked by the binding schema.
		D3D12_FEATURE_DATA_GPU_VIRTUAL_ADDRESS_SUPPORT AddressSupport{};
		if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_GPU_VIRTUAL_ADDRESS_SUPPORT,
		        &AddressSupport,
		        sizeof(AddressSupport))) &&
		    AddressSupport.MaxGPUVirtualAddressBitsPerResource &&
		    AddressSupport.MaxGPUVirtualAddressBitsPerResource < 64)
		{
			Limits.mMaxBufferSize = uint64_t(1) << AddressSupport.MaxGPUVirtualAddressBitsPerResource;
		}
		mCapabilities.mbAliasingBarriers = true;
		mCapabilities.mbQueries = true;
		mCapabilities.mbVirtualResources = true;
		mCapabilities.mbHeaps = true;
		mCapabilities.mbCustomPresent = true;
		D3D12_FEATURE_DATA_D3D12_OPTIONS Options{};
		if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &Options, sizeof(Options))))
		{
			auto& Residency = mCapabilities.mResidency;
			Residency.mbSparseBinding = Options.TiledResourcesTier != D3D12_TILED_RESOURCES_TIER_NOT_SUPPORTED;
			Residency.mbReservedBuffers = Residency.mbSparseBinding;
			Residency.mbReservedTexture2D = Residency.mbSparseBinding;
			Residency.mbReservedTexture3D = Options.TiledResourcesTier >= D3D12_TILED_RESOURCES_TIER_3;
			Residency.mbAliasedMappings = Residency.mbSparseBinding;
			Residency.mTileSizeInBytes = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
			mCapabilities.mQueues.mbSparseBindingQueue = Residency.mbSparseBinding;
		}
		mCapabilities.mResidency.mbStreamingBudget = mDxgiAdapter != nullptr;
		mCapabilities.mResidency.mbBudgetReservation = mDxgiAdapter != nullptr;
		mCapabilities.mDescriptors.mbBindless = true;
		// Both shader-visible heaps and their retained allocator are initialized above.
		// Shader Model 6.6 direct indexing is a separate capability checked below.
		mCapabilities.mDescriptors.mbDescriptorHeap = true;

		// Half of the physical heap is the safe logical maximum so a
		// table can be versioned while its previous allocation remains
		// live for update-after-bind command lists.
		mCapabilities.mDescriptors.mMaxResourceDescriptors = mResourceHeap->GetDesc().NumDescriptors / 2;
		mCapabilities.mDescriptors.mMaxSamplerDescriptors = mSamplerHeap->GetDesc().NumDescriptors / 2;
		mCapabilities.mDescriptors.mbRuntimeDescriptorArrays = true;
		mCapabilities.mDescriptors.mbUnboundedArrays = true;
		mCapabilities.mDescriptors.mbPartiallyBound = true;
		mCapabilities.mDescriptors.mbUpdateAfterBind = true;
		mCapabilities.mDescriptors.mbUpdateUnusedWhilePending = true;
		mCapabilities.mDescriptors.mbVariableDescriptorCount = true;
		D3D12_FEATURE_DATA_SHADER_MODEL ShaderModel{D3D_SHADER_MODEL_6_6};
		const bool bShaderModelKnown =
		    SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &ShaderModel, sizeof(ShaderModel)));
		mCapabilities.mMachineLearning.mbNativeInt8 =
		    bShaderModelKnown && ShaderModel.HighestShaderModel >= D3D_SHADER_MODEL_6_4;
		if (bShaderModelKnown && ShaderModel.HighestShaderModel >= D3D_SHADER_MODEL_6_6)
		{
			mCapabilities.mDescriptors.mbDirectResourceHeapIndexing = true;
			mCapabilities.mDescriptors.mbDirectSamplerHeapIndexing = true;
		}
		D3D12_FEATURE_DATA_D3D12_OPTIONS5 Options5{};
		const bool bRayTracing =
		    SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &Options5, sizeof(Options5))) &&
		    Options5.RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED;
		if (bRayTracing)
		{
			auto& Ray = mCapabilities.mRayTracing;
			Ray.mbInfrastructure = true;
			Ray.mbHardwareAccelerated = mbHardwareAdapter;
			Ray.mbPipelineShaders = true;
			Ray.mbAccelerationStructures = true;
			Ray.mbBottomLevel = true;
			Ray.mbTopLevel = true;
			Ray.mbBuildUpdate = true;
			Ray.mbCompaction = true;
			Ray.mbIndirectDispatch = Options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1;
			Ray.mbInlineRayQueries = Options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1;

			// Do not advertise provider/hardware abilities that the
			// public RHI cannot execute. D3D12 opacity-micromap objects
			// and indirect TLAS builds have no facade implementation yet.
			Ray.mbOpacityMicromaps = false;
			Ray.mbIndirectTopLevelBuild = false;
			Ray.mbLocalShaderTableArguments = true;
			Ray.mbPersistentShaderTables = true;
			Ray.mShaderIdentifierSize = D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES;
			Ray.mShaderRecordAlignment = D3D12_RAYTRACING_SHADER_RECORD_BYTE_ALIGNMENT;
			Ray.mShaderTableAlignment = D3D12_RAYTRACING_SHADER_TABLE_BYTE_ALIGNMENT;
			Ray.mAccelerationStructureAlignment = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT;
			Ray.mMaxRecursionDepth = D3D12_RAYTRACING_MAX_DECLARABLE_TRACE_RECURSION_DEPTH;
			Ray.mMaxRayDispatchInvocations = D3D12_RAYTRACING_MAX_RAY_GENERATION_SHADER_THREADS;
		}
		D3D12_FEATURE_DATA_D3D12_OPTIONS7 Options7{};
		const bool bMeshShaders =
		    SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &Options7, sizeof(Options7))) &&
		    Options7.MeshShaderTier != D3D12_MESH_SHADER_TIER_NOT_SUPPORTED;
		mCapabilities.mMeshShaderTier =
		    bMeshShaders ? EArdaRHIMeshShaderTier::MeshAndAmplificationShaders : EArdaRHIMeshShaderTier::None;
		mCapabilities.mSamplerFeedbackTier = Options7.SamplerFeedbackTier >= D3D12_SAMPLER_FEEDBACK_TIER_1_0
		    ? EArdaRHISamplerFeedbackTier::UnrestrictedAddressingAndViews
		    : Options7.SamplerFeedbackTier >= D3D12_SAMPLER_FEEDBACK_TIER_0_9
		    ? EArdaRHISamplerFeedbackTier::RestrictedAddressingAndViews
		    : EArdaRHISamplerFeedbackTier::None;
		D3D12_FEATURE_DATA_D3D12_OPTIONS21 Options21{};
		if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS21, &Options21, sizeof(Options21))) &&
		    Options21.WorkGraphsTier != D3D12_WORK_GRAPHS_TIER_NOT_SUPPORTED)
		{
			mCapabilities.mWorkGraphTier = EArdaRHIWorkGraphTier::ComputeNodes;
		}
		D3D12_FEATURE_DATA_D3D12_OPTIONS1 Options1{};
		if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &Options1, sizeof(Options1))))
		{
			mCapabilities.mMachineLearning.mbSubgroupOperations = Options1.WaveOps != FALSE;
			mCapabilities.mMachineLearning.mSubgroupMinSize = Options1.WaveLaneCountMin;
			mCapabilities.mMachineLearning.mSubgroupMaxSize = Options1.WaveLaneCountMax;
		}
		D3D12_FEATURE_DATA_D3D12_OPTIONS4 Options4{};
		if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS4, &Options4, sizeof(Options4))))
		{
			mCapabilities.mMachineLearning.mbNativeFloat16 = Options4.Native16BitShaderOpsSupported != FALSE;
		}
		mCapabilities.mMachineLearning.mbBufferDeviceAddress = true;
		InitializePipelineCache();
		mCapabilities.mbPipelineCachePersistence = mPipelineLibrary != nullptr;
		mCapabilities.PublishBackendFeatures(DiscoverD3D12Features(*mD3DDevice.Get()));
		return {};
	}

	TArdaRHIResult<FArdaRHIDiagnosticSnapshot> FArdaD3D12ProviderDevice::CaptureDiagnosticSnapshot() const
	{
		FArdaRHIDiagnosticSnapshot Snapshot;
		Snapshot.mBackendName = "native-d3d12";
		const HRESULT Removed = mD3DDevice->GetDeviceRemovedReason();
		Snapshot.mNativeErrorCode = Removed;
		Snapshot.mDeviceStatus = SUCCEEDED(Removed) ? EArdaRHIResult::Success : EArdaRHIResult::BackendFailure;
		if (mDxgiAdapter)
		{
			DXGI_ADAPTER_DESC1 Desc{};
			if (SUCCEEDED(mDxgiAdapter->GetDesc1(&Desc)))
			{
				Snapshot.mAdapterName = DescribeD3D12Adapter(Desc).mName;
			}
			LARGE_INTEGER Version{};
			if (SUCCEEDED(mDxgiAdapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &Version)))
			{
				char Text[64]{};
				std::snprintf(Text,
				    sizeof(Text),
				    "%u.%u.%u.%u",
				    HIWORD(Version.HighPart),
				    LOWORD(Version.HighPart),
				    HIWORD(Version.LowPart),
				    LOWORD(Version.LowPart));
				Snapshot.mDriverVersion = Text;
			}
		}
		for (uint32_t Index = 0; Index < ArdaRHIQueueTypeCount; ++Index)
		{
			const auto Queue = static_cast<EArdaRHIQueueType>(Index);
			if (GetQueue(Queue) && mQueueFences[Index])
			{
				const uint64_t Completed = mQueueFences[Index]->GetCompletedValue();
				Snapshot.mQueues.push_back({Queue,
				    mQueueLastSubmittedValues[Index].load(std::memory_order_relaxed),
				    Completed == UINT64_MAX ? 0 : Completed,
				    Completed != UINT64_MAX});
			}
		}
		const auto Name = [&](const char* Narrow, const wchar_t* Wide) -> eastl::string
		{
			constexpr size_t Maximum = 1024;
			size_t Length = 0;
			if (Narrow)
			{
				while (Length < Maximum && Narrow[Length])
				{
					++Length;
				}
				Snapshot.mbTruncated |= Length == Maximum;
				return eastl::string(Narrow, Length);
			}
			if (Wide)
			{
				while (Length < Maximum && Wide[Length])
				{
					++Length;
				}
				char Buffer[Maximum * 4 + 1]{};
				const int Written = WideCharToMultiByte(CP_UTF8,
				    0,
				    Wide,
				    static_cast<int>(Length),
				    Buffer,
				    Maximum * 4,
				    nullptr,
				    nullptr);
				size_t Bytes = eastl::min(Maximum, static_cast<size_t>(eastl::max(0, Written)));
				while (Bytes && (static_cast<unsigned char>(Buffer[Bytes]) & 0xC0) == 0x80)
				{
					--Bytes;
				}
				Snapshot.mbTruncated |= Length == Maximum || static_cast<size_t>(Written) > Bytes;
				return eastl::string(Buffer, Bytes);
			}
			return "unnamed";
		};
		const auto LimitText = [&](eastl::string Text)
		{
			if (Text.size() > 1024)
			{
				Text.resize(1024);
				Snapshot.mbTruncated = true;
			}
			return Text;
		};
		const auto AppendSubmittedMarkers = [&]
		{
			std::lock_guard<std::mutex> Lock(mDiagnosticMutex);
			Snapshot.mbTruncated |= mbSubmittedMarkersTruncated;
			for (const auto& Marker : mSubmittedMarkers)
			{
				if (Snapshot.mBreadcrumbs.size() == ArdaRHIMaxDiagnosticEntries)
				{
					Snapshot.mbTruncated = true;
					break;
				}
				Snapshot.mBreadcrumbs.push_back(Marker);
			}
		};
		ComPtr<ID3D12DeviceRemovedExtendedData1> Dred;
		if (FAILED(mD3DDevice.As(&Dred)))
		{
			Snapshot.mMessages.push_back("DRED extended data is unavailable on this native device.");
			AppendSubmittedMarkers();
			return {eastl::move(Snapshot), {}};
		}
		D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 Breadcrumbs{};
		if (SUCCEEDED(Dred->GetAutoBreadcrumbsOutput1(&Breadcrumbs)))
		{
			Snapshot.mbNativeFaultDataAvailable = true;
			const auto* Node = Breadcrumbs.pHeadAutoBreadcrumbNode;
			while (Node && Snapshot.mBreadcrumbs.size() < ArdaRHIMaxDiagnosticEntries)
			{
				char Progress[128]{};
				if (Node->pLastBreadcrumbValue)
				{
					const UINT Completed = eastl::min(*Node->pLastBreadcrumbValue, Node->BreadcrumbCount);
					std::snprintf(Progress,
					    sizeof(Progress),
					    ": completed %u/%u native operations",
					    Completed,
					    Node->BreadcrumbCount);
				}
				else
				{
					std::snprintf(Progress,
					    sizeof(Progress),
					    ": completion unavailable (%u native operations)",
					    Node->BreadcrumbCount);
				}
				Snapshot.mBreadcrumbs.push_back(LimitText(eastl::string("DRED queue ") +
				    Name(Node->pCommandQueueDebugNameA, Node->pCommandQueueDebugNameW) + ", list " +
				    Name(Node->pCommandListDebugNameA, Node->pCommandListDebugNameW) + Progress));
				Node = Node->pNext;
			}
			Snapshot.mbTruncated |= Node != nullptr;
		}
		D3D12_DRED_PAGE_FAULT_OUTPUT1 Fault{};
		if (SUCCEEDED(Dred->GetPageFaultAllocationOutput1(&Fault)))
		{
			Snapshot.mbNativeFaultDataAvailable = true;
			if (Fault.PageFaultVA)
			{
				Snapshot.mFaults.push_back({Fault.PageFaultVA, "DRED GPU page-fault virtual address"});
			}
			const auto AppendAllocations = [&](const D3D12_DRED_ALLOCATION_NODE1* Node, const char* Kind)
			{
				while (Node && Snapshot.mFaults.size() < ArdaRHIMaxDiagnosticEntries)
				{
					char Type[48]{};
					std::snprintf(Type,
					    sizeof(Type),
					    " (D3D12 allocation type %u)",
					    static_cast<unsigned>(Node->AllocationType));
					Snapshot.mFaults.push_back({0,
					    LimitText(eastl::string("DRED ") + Kind +
					        " allocation: " + Name(Node->ObjectNameA, Node->ObjectNameW) + Type)});
					Node = Node->pNext;
				}
				Snapshot.mbTruncated |= Node != nullptr;
			};
			AppendAllocations(Fault.pHeadExistingAllocationNode, "existing");
			AppendAllocations(Fault.pHeadRecentFreedAllocationNode, "recently freed");
		}
		if (!Snapshot.mbNativeFaultDataAvailable)
		{
			Snapshot.mMessages.push_back(
			    "No DRED report is available; collection must be enabled before device creation and generally requires device removal.");
		}
		AppendSubmittedMarkers();
		return {eastl::move(Snapshot), {}};
	}

	namespace
	{
		FArdaProviderObjectResult CreateD3D12QueueSignal(ID3D12Device& Device)
		{
			auto Signal = eastl::make_shared<FArdaD3D12QueueSignal>();
			ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
			    Device.CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&Signal->mFence)),
			    "Failed to create a D3D12 queue signal fence.");
			Signal->mEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			if (!Signal->mEvent)
			{
				return Fail<FArdaProviderObjectRef>(
				    D3D12Failure("Failed to create a D3D12 queue signal event.", HRESULT_FROM_WIN32(GetLastError())));
			}
			return {Signal, {}};
		}

		FArdaRHIStatus SignalD3D12QueueObject(const FArdaProviderObjectRef& Object, ID3D12CommandQueue* Queue)
		{
			auto* Signal = As<FArdaD3D12QueueSignal>(Object);
			if (!Queue)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
				    "The D3D12 queue signal has an invalid object or queue.");
			}
			std::lock_guard<std::mutex> Lock(Signal->mMutex);
			if (Signal->mbArmed)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "The D3D12 queue signal must be reset before reuse.");
			}
			const uint64_t Value = ++Signal->mNextValue;
			ARDA_D3D12_TRY(Queue->Signal(Signal->mFence.Get(), Value), "Failed to insert a D3D12 queue signal.");
			Signal->mTargetValue = Value;
			Signal->mbArmed = true;
			return {};
		}

		TArdaRHIResult<bool> PollD3D12QueueObject(const FArdaProviderObjectRef& Object)
		{
			auto* Signal = As<FArdaD3D12QueueSignal>(Object);
			std::lock_guard<std::mutex> Lock(Signal->mMutex);
			return {Signal->mbArmed && Signal->mFence->GetCompletedValue() >= Signal->mTargetValue, {}};
		}

		FArdaRHIStatus WaitD3D12QueueObject(const FArdaProviderObjectRef& Object)
		{
			auto* Signal = As<FArdaD3D12QueueSignal>(Object);
			std::lock_guard<std::mutex> Lock(Signal->mMutex);
			if (!Signal->mbArmed)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "The D3D12 queue signal has not been inserted.");
			}
			if (Signal->mFence->GetCompletedValue() >= Signal->mTargetValue)
			{
				return {};
			}
			ARDA_D3D12_TRY(Signal->mFence->SetEventOnCompletion(Signal->mTargetValue, Signal->mEvent),
			    "Failed to arm the D3D12 queue signal event.");
			const DWORD WaitResult = WaitForSingleObject(Signal->mEvent, INFINITE);
			return WaitResult == WAIT_OBJECT_0
			    ? FArdaRHIStatus{}
			    : D3D12Failure("Failed while waiting for the D3D12 queue signal.", HRESULT_FROM_WIN32(GetLastError()));
		}

		FArdaRHIStatus ResetD3D12QueueObject(const FArdaProviderObjectRef& Object)
		{
			auto* Signal = As<FArdaD3D12QueueSignal>(Object);
			std::lock_guard<std::mutex> Lock(Signal->mMutex);
			if (Signal->mbArmed && Signal->mFence->GetCompletedValue() < Signal->mTargetValue)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "The D3D12 queue signal has not completed.");
			}
			Signal->mbArmed = false;
			Signal->mTargetValue = 0;
			return {};
		}
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateEventQuery()
	{
		return CreateD3D12QueueSignal(*mD3DDevice.Get());
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateGpuFence()
	{
		return CreateD3D12QueueSignal(*mD3DDevice.Get());
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateTimerQuery()
	{
		auto Query = eastl::make_shared<FArdaD3D12TimerQuery>();
		D3D12_QUERY_HEAP_DESC Heap{};
		Heap.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
		Heap.Count = 2;
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    mD3DDevice->CreateQueryHeap(&Heap, IID_PPV_ARGS(&Query->mQueryHeap)),
		    "Failed to create a D3D12 timestamp query heap.");
		auto Readback = CreateD3D12BufferResource(mD3DDevice.Get(),
		    sizeof(uint64_t) * 2,
		    D3D12_HEAP_TYPE_READBACK,
		    D3D12_RESOURCE_STATE_COPY_DEST);
		if (!Readback)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Readback.mStatus));
		}
		Query->mReadback = eastl::move(Readback.mValue);
		return {Query, {}};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::SignalEventQuery(const FArdaProviderObjectRef& Object,
	    EArdaRHIQueueType Queue)
	{
		return SignalD3D12QueueObject(Object, GetQueue(Queue));
	}

	TArdaRHIResult<bool> FArdaD3D12ProviderDevice::PollEventQuery(const FArdaProviderObjectRef& Object)
	{
		return PollD3D12QueueObject(Object);
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::WaitEventQuery(const FArdaProviderObjectRef& Object)
	{
		return WaitD3D12QueueObject(Object);
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::ResetEventQuery(const FArdaProviderObjectRef& Object)
	{
		return ResetD3D12QueueObject(Object);
	}

	TArdaRHIResult<bool> FArdaD3D12ProviderDevice::PollTimerQuery(const FArdaProviderObjectRef& Object)
	{
		return As<FArdaD3D12TimerQuery>(Object)->Poll();
	}

	TArdaRHIResult<float> FArdaD3D12ProviderDevice::GetTimerQuerySeconds(const FArdaProviderObjectRef& Object)
	{
		return As<FArdaD3D12TimerQuery>(Object)->GetSeconds();
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::ResetTimerQuery(const FArdaProviderObjectRef& Object)
	{
		return As<FArdaD3D12TimerQuery>(Object)->Reset();
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::SignalGpuFence(const FArdaProviderObjectRef& Object,
	    EArdaRHIQueueType Queue)
	{
		return SignalD3D12QueueObject(Object, GetQueue(Queue));
	}

	TArdaRHIResult<bool> FArdaD3D12ProviderDevice::PollGpuFence(const FArdaProviderObjectRef& Object)
	{
		return PollD3D12QueueObject(Object);
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::WaitGpuFence(const FArdaProviderObjectRef& Object)
	{
		return WaitD3D12QueueObject(Object);
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::ResetGpuFence(const FArdaProviderObjectRef& Object)
	{
		return ResetD3D12QueueObject(Object);
	}

	TArdaRHIResult<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>> FArdaD3D12ProviderDevice::CreateCommandList(
	    EArdaRHIQueueType Queue,
	    bool)
	{
		if (!GetQueue(Queue))
		{
			return Fail<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>>(
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			        "The requested D3D12 command queue is unavailable."));
		}
		const auto Type = Queue == EArdaRHIQueueType::Compute ? D3D12_COMMAND_LIST_TYPE_COMPUTE
		    : Queue == EArdaRHIQueueType::Copy                ? D3D12_COMMAND_LIST_TYPE_COPY
		                                                      : D3D12_COMMAND_LIST_TYPE_DIRECT;
		auto Commands = eastl::make_unique<FArdaD3D12CommandList>(*this, Type);
		if (auto Status = Commands->Initialize(); !Status)
		{
			return Fail<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>>(eastl::move(Status));
		}
		return {eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>(Commands.release()), {}};
	}

	TArdaRHIResult<uint64_t> FArdaD3D12ProviderDevice::ExecuteCommandList(IArdaGraphicsRuntimeCommandList& CommandList,
	    EArdaRHIQueueType QueueType)
	{
		std::lock_guard<std::mutex> ExecutionLock(mExecutionMutex);
		auto* Native = static_cast<FArdaD3D12CommandList*>(&CommandList);
		ID3D12CommandQueue* Queue = GetQueue(QueueType);
		if (!Queue)
		{
			return Fail<uint64_t>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "The requested D3D12 command queue is unavailable."));
		}
		if (const FArdaRHIStatus Status = Native->ValidateTrackedStartStates(); !Status)
		{
			return Fail<uint64_t>(Status);
		}
		if (const FArdaRHIStatus Status = Native->ValidateTimerQueries(); !Status)
		{
			return Fail<uint64_t>(Status);
		}
		uint64_t TimestampFrequency = 0;
		if (Native->HasTimerQueries())
		{
			const HRESULT FrequencyResult = Queue->GetTimestampFrequency(&TimestampFrequency);
			if (FAILED(FrequencyResult) || !TimestampFrequency)
			{
				return Fail<uint64_t>(
				    D3D12Failure("Failed to query the D3D12 queue timestamp frequency.", FrequencyResult));
			}
		}
		if (Native->mCudaBatch)
		{
			if (auto Status = Native->mCudaBatch->ValidateSubmit(); !Status)
			{
				return Fail<uint64_t>(Status);
			}
		}
		if (!Native->mCudaSegments.empty())
		{
			if (Native->mbContextSubmitted)
			{
				return Fail<uint64_t>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "Context-switching CUDA lists are single-use."));
			}
			for (const auto& Segment : Native->mCudaSegments)
			{
				if (auto Status = Segment->mCudaBatch->ValidateSubmit(); !Status)
				{
					return Fail<uint64_t>(Status);
				}
			}
		}
		if (const auto Status = PrepareWorkGraphs(Native->GetWorkGraphs(), QueueType); !Status)
		{
			return Fail<uint64_t>(Status);
		}
		// Keep stable ownership from the first graphics segment through the final queue signal.
		// An in-progress entry cannot be collected, and no submission mutex is held while CUDA
		// adapters execute user code. Captured objects include all segment allocators and handoffs.
		eastl::list<FArdaPendingSubmission>::iterator Pending;
		{
			std::lock_guard<std::mutex> Lock(mSubmissionMutex);
			mPendingSubmissions.push_back({QueueType, UINT64_MAX, Native->CaptureSubmissionLifetime()});
			Pending = eastl::prev(mPendingSubmissions.end());
		}
		const size_t QueueIndex = GetArdaRHIQueueIndex(QueueType);
		uint64_t QueueValue = 0;
		const auto FinishSubmission = [&](FArdaRHIStatus Status,
		                                  ID3D12Fence* CudaReturnFence = nullptr) -> TArdaRHIResult<uint64_t>
		{
			{
				std::lock_guard<std::mutex> Lock(mDiagnosticMutex);
				mbSubmittedMarkersTruncated |= Native->WereMarkersTruncated();
				for (const auto& Marker : Native->GetMarkers())
				{
					if (mSubmittedMarkers.size() == ArdaRHIMaxDiagnosticEntries)
					{
						mSubmittedMarkers.erase(mSubmittedMarkers.begin());
						mbSubmittedMarkersTruncated = true;
					}
					mSubmittedMarkers.push_back(
					    eastl::string("Submitted D3D12 command-list marker (GPU execution unconfirmed): ") + Marker);
				}
			}
			std::lock_guard<std::mutex> Lock(mSubmissionMutex);
			Pending->mCudaReturnFence = CudaReturnFence;
			// Reserve after the last enqueued segment. Even on failure, a later completed value
			// proves graphics retirement; CUDA batches additionally drain their stream at destruction.
			QueueValue = mQueueFenceValues[QueueIndex].fetch_add(1, std::memory_order_relaxed) + 1;
			Pending->mQueueValue = QueueValue;
			Native->TrackSubmission(mQueueFences[QueueIndex].Get(), QueueValue);
			const HRESULT Result = Queue->Signal(mQueueFences[QueueIndex].Get(), QueueValue);
			if (SUCCEEDED(Result))
			{
				mQueueLastSubmittedValues[QueueIndex].store(QueueValue, std::memory_order_relaxed);
			}
			if (Status && FAILED(Result))
			{
				Status = D3D12Failure("Failed to signal the D3D12 submission fence.", Result);
			}
			const uint64_t Receipt = EncodeQueueSubmission(QueueType, QueueValue);
			for (const auto& Object : Native->GetWorkGraphs())
			{
				auto* Pipeline = static_cast<FArdaD3D12WorkGraph*>(Object.get());
				if (!Status)
				{
					Pipeline->mFailedBackingMemorySubmission = Receipt;
				}
				else
				{
					Pipeline->mBackingMemorySubmission = Receipt;
				}
			}
			return Status ? TArdaRHIResult<uint64_t>{Receipt, {}} : Fail<uint64_t>(eastl::move(Status));
		};

		if (!Native->mCudaSegments.empty())
		{
			Native->mbContextSubmitted = true;
			for (const auto& Segment : Native->mCudaSegments)
			{
				ID3D12CommandList* Graphics[] = {Segment->mCommands.Get()};
				Queue->ExecuteCommandLists(1, Graphics);
				auto HandoffResult = Queue->Signal(Segment->mHandoff.Get(), 1);
				if (FAILED(HandoffResult))
				{
					return FinishSubmission(D3D12Failure("Signal graphics to CUDA", HandoffResult));
				}
				if (auto Status = Segment->mCudaBatch->Execute(); !Status)
				{
					// Execute drains partially enqueued CUDA work before reporting failure.
					return FinishSubmission(eastl::move(Status));
				}
				HandoffResult = Queue->Wait(Segment->mHandoff.Get(), 2);
				if (FAILED(HandoffResult))
				{
					// The graphics fence cannot prove CUDA retirement when its return wait failed.
					return FinishSubmission(D3D12Failure("Wait for CUDA completion", HandoffResult),
					    Segment->mHandoff.Get());
				}
			}
		}
		ID3D12CommandList* Lists[] = {Native->GetSubmitList()};
		Queue->ExecuteCommandLists(1, Lists);
		if (Native->mCudaBatch)
		{
			Native->mCudaBatch->MarkSubmitted();
		}
		const auto Submission = FinishSubmission({});
		if (!Submission)
		{
			return Submission;
		}
		Native->MarkTimerQueriesSubmitted(mQueueFences[QueueIndex].Get(), QueueValue, TimestampFrequency);
		Native->CommitTrackedStates();
		return {EncodeQueueSubmission(QueueType, QueueValue), {}};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::QueueWait(EArdaRHIQueueType WaitQueue,
	    EArdaRHIQueueType ExecutionQueue,
	    uint64_t Value)
	{
		ID3D12CommandQueue* Queue = GetQueue(WaitQueue);
		if (!Queue)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "The requested D3D12 wait queue is unavailable.");
		}
		const uint32_t EncodedQueue = DecodeQueueSubmissionQueue(Value);
		if (EncodedQueue != GetArdaRHIQueueIndex(ExecutionQueue))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "The D3D12 submission does not belong to the declared execution queue.");
		}
		const HRESULT Result = Queue->Wait(mQueueFences[EncodedQueue].Get(), DecodeQueueSubmissionValue(Value));
		return FAILED(Result) ? D3D12Failure("Failed to enqueue a D3D12 GPU fence wait.", Result) : FArdaRHIStatus{};
	}

	TArdaRHIResult<bool> FArdaD3D12ProviderDevice::PollSubmission(uint64_t Value)
	{
		const uint32_t QueueIndex = DecodeQueueSubmissionQueue(Value);
		const uint64_t QueueValue = DecodeQueueSubmissionValue(Value);
		if (QueueIndex >= mQueueFences.size() || !mQueueFences[QueueIndex] ||
		    QueueValue > mQueueFenceValues[QueueIndex].load(std::memory_order_relaxed))
		{
			return {false, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Invalid D3D12 submission token.")};
		}
		const uint64_t Completed = mQueueFences[QueueIndex]->GetCompletedValue();
		if (Completed == UINT64_MAX)
		{
			return {false,
			    D3D12Failure("The D3D12 device was removed while polling a submission.",
			        mD3DDevice->GetDeviceRemovedReason())};
		}
		return {Completed >= QueueValue, {}};
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::WaitForSubmission(uint64_t Value)
	{
		const auto Poll = PollSubmission(Value);
		if (!Poll || Poll.mValue)
		{
			if (Poll)
			{
				RunGarbageCollection();
			}
			return Poll.mStatus;
		}
		const uint32_t QueueIndex = DecodeQueueSubmissionQueue(Value);
		if (QueueIndex >= mQueueFences.size())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "The D3D12 submission queue encoding is invalid.");
		}
		const uint64_t QueueValue = DecodeQueueSubmissionValue(Value);
		const ComPtr<ID3D12Fence> Fence = mQueueFences[QueueIndex];
		if (!Fence)
		{
			RunGarbageCollection();
			return {};
		}

		// Concurrent readback completions must not consume another submission's
		// wakeup. Each CPU wait owns its event, including waits issued by WaitForIdle.
		struct FArdaWaitEvent
		{
			HANDLE mHandle = nullptr;

			~FArdaWaitEvent()
			{
				if (mHandle)
				{
					CloseHandle(mHandle);
				}
			}
		} Event;

		for (;;)
		{
			const uint64_t CompletedValue = Fence->GetCompletedValue();
			if (CompletedValue == UINT64_MAX)
			{
				return D3D12Failure("The D3D12 device was removed while waiting for a submission.",
				    mD3DDevice->GetDeviceRemovedReason());
			}
			if (CompletedValue >= QueueValue)
			{
				RunGarbageCollection();
				return {};
			}
			if (!Event.mHandle)
			{
				Event.mHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
				if (!Event.mHandle)
				{
					return D3D12Failure("Failed to create a D3D12 submission wait event.",
					    HRESULT_FROM_WIN32(GetLastError()));
				}
			}
			ARDA_D3D12_TRY(Fence->SetEventOnCompletion(QueueValue, Event.mHandle),
			    "Failed to arm the D3D12 submission fence.");
			if (WaitForSingleObject(Event.mHandle, INFINITE) != WAIT_OBJECT_0)
			{
				return D3D12Failure("Failed while waiting for the D3D12 submission fence.",
				    HRESULT_FROM_WIN32(GetLastError()));
			}
			// Recheck completion after every wakeup, including device-removal signals.
		}
	}

	FArdaRHIStatus FArdaD3D12ProviderDevice::WaitForIdle()
	{
		ID3D12CommandQueue* Queues[] = {mQueue.Get(), mComputeQueue.Get(), mCopyQueue.Get()};
		for (uint32_t QueueIndex = 0; QueueIndex < eastl::size(Queues); ++QueueIndex)
		{
			ID3D12CommandQueue* Queue = Queues[QueueIndex];
			ID3D12Fence* Fence = mQueueFences[QueueIndex].Get();
			// Initialization can fail before every queue has a retirement fence.
			if (!Queue || !Fence)
			{
				continue;
			}
			uint64_t Value = 0;
			HRESULT Result;
			{
				// Reserve and enqueue in the same order as submissions; fence signals may not regress.
				std::lock_guard<std::mutex> Lock(mExecutionMutex);
				Value = mQueueFenceValues[QueueIndex].fetch_add(1, std::memory_order_relaxed) + 1;
				Result = Queue->Signal(Fence, Value);
				if (SUCCEEDED(Result))
				{
					mQueueLastSubmittedValues[QueueIndex].store(Value, std::memory_order_relaxed);
				}
			}
			if (FAILED(Result))
			{
				return D3D12Failure("Failed to signal the D3D12 idle fence.", Result);
			}
			if (auto Status =
			        WaitForSubmission(EncodeQueueSubmission(static_cast<EArdaRHIQueueType>(QueueIndex), Value));
			    !Status)
			{
				return Status;
			}
		}
		RunGarbageCollection();
		return {};
	}

	void FArdaD3D12ProviderDevice::RunGarbageCollection()
	{
		CollectD3D12Quarantine();
		std::lock_guard<std::mutex> Lock(mSubmissionMutex);
		mPendingSubmissions.remove_if(
		    [this](const FArdaPendingSubmission& Submission)
		    {
			    // A submission still enqueueing segments owns this stable list entry until finalization.
			    if (Submission.mQueueValue == UINT64_MAX)
			    {
				    return false;
			    }
			    if (Submission.mCudaReturnFence && Submission.mCudaReturnFence->GetCompletedValue() < 2)
			    {
				    return false;
			    }
			    const uint32_t QueueIndex = GetArdaRHIQueueIndex(Submission.mQueue);
			    ID3D12Fence* Fence = mQueueFences[QueueIndex].Get();
			    return !Fence || Fence->GetCompletedValue() >= Submission.mQueueValue;
		    });
	}

	ID3D12CommandQueue* FArdaD3D12ProviderDevice::GetQueue(EArdaRHIQueueType Queue) const noexcept
	{
		switch (Queue)
		{
		case EArdaRHIQueueType::Graphics:
			return mQueue.Get();
		case EArdaRHIQueueType::Compute:
			return mComputeQueue.Get();
		case EArdaRHIQueueType::Copy:
			return mCopyQueue.Get();
		default:
			return nullptr;
		}
	}

	class FArdaD3D12SwapChain final : public FArdaSwapChainBase
	{
	public:
		FArdaD3D12SwapChain(ComPtr<IDXGIFactory6> Factory,
		    ComPtr<ID3D12CommandQueue> Queue,
		    eastl::shared_ptr<FArdaD3D12ProviderDevice> ProviderDevice,
		    FArdaRHIDeviceRef ArdaDevice,
		    HWND Window,
		    uint32_t Width,
		    uint32_t Height)
		    : FArdaSwapChainBase(eastl::move(ProviderDevice), eastl::move(ArdaDevice), Width, Height),
		      mFactory(eastl::move(Factory)),
		      mQueue(eastl::move(Queue)),
		      mWindow(Window)
		{
		}

		~FArdaD3D12SwapChain() override
		{
			WaitForIdle();
			ReleaseResources();
		}

		bool Initialize()
		{
			DXGI_SWAP_CHAIN_DESC1 Desc{};
			Desc.Width = mWidth;
			Desc.Height = mHeight;
			Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
			Desc.SampleDesc.Count = 1;
			Desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			Desc.BufferCount = BufferCount;
			Desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			ComPtr<IDXGISwapChain1> Base;
			HRESULT Result = mFactory->CreateSwapChainForHwnd(mQueue.Get(), mWindow, &Desc, nullptr, nullptr, &Base);
			if (FAILED(Result))
			{
				mError = D3D12Failure("Failed to create the D3D12 swap chain.", Result).mMessage;
				return false;
			}
			(void)mFactory->MakeWindowAssociation(mWindow, DXGI_MWA_NO_ALT_ENTER);
			Result = Base.As(&mSwapChain);
			if (FAILED(Result))
			{
				mError = "The D3D12 swap chain does not expose IDXGISwapChain3.";
				return false;
			}
			return CreateResources();
		}

		bool Resize(uint32_t Width, uint32_t Height) override
		{
			if (Width == 0 || Height == 0 || (Width == mWidth && Height == mHeight))
			{
				return true;
			}
			WaitForIdle();
			ReleaseResources();
			HRESULT Result = mSwapChain->ResizeBuffers(BufferCount, Width, Height, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
			if (FAILED(Result))
			{
				mError = D3D12Failure("Failed to resize the D3D12 swap chain.", Result).mMessage;
				return false;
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
			if (!mSwapChain)
			{
				mError = "The D3D12 swap chain is not initialized.";
				OutFramebuffer = nullptr;
				return false;
			}
			OutFramebuffer = mFramebuffers[mSwapChain->GetCurrentBackBufferIndex()];
			return static_cast<bool>(OutFramebuffer);
		}

		bool Present() override
		{
			const uint32_t BackBufferIndex = mSwapChain->GetCurrentBackBufferIndex();
			const auto CustomOutcome =
			    RunCustomPresent(mTextures[BackBufferIndex], "The D3D12 custom-present callback failed.");
			if (CustomOutcome != EArdaCustomPresentOutcome::ContinueNative)
			{
				return CustomOutcome == EArdaCustomPresentOutcome::Handled;
			}
			HRESULT Result = mSwapChain->Present(1, 0);
			if (FAILED(Result))
			{
				mError = D3D12Failure("Failed to present the D3D12 swap chain.", Result).mMessage;
				return false;
			}
			PostCustomPresent();
			mError.clear();
			return true;
		}

	private:
		static constexpr uint32_t BufferCount = 2;

		bool CreateResources()
		{
			for (uint32_t Index = 0; Index < BufferCount; ++Index)
			{
				ComPtr<ID3D12Resource> Resource;
				HRESULT Result = mSwapChain->GetBuffer(Index, IID_PPV_ARGS(&Resource));
				if (FAILED(Result))
				{
					mError = D3D12Failure("Failed to get a D3D12 swap-chain image.", Result).mMessage;
					ReleaseResources();
					return false;
				}
				if (!ImportSwapChainImage(reinterpret_cast<uintptr_t>(Resource.Get()),
				        "d3d12.resource",
				        EArdaRHIResourceState::Present,
				        "D3D12 swap-chain image",
				        mTextures[Index],
				        mFramebuffers[Index]))
				{
					ReleaseResources();
					return false;
				}
			}
			mError.clear();
			return true;
		}

		void ReleaseResources()
		{
			for (auto& Framebuffer : mFramebuffers)
			{
				Framebuffer = nullptr;
			}
			for (auto& Texture : mTextures)
			{
				Texture = nullptr;
			}
			if (mArdaDevice)
			{
				mArdaDevice->TrimDescriptorCaches();
			}
		}

		ComPtr<IDXGIFactory6> mFactory;
		ComPtr<ID3D12CommandQueue> mQueue;
		HWND mWindow = nullptr;
		ComPtr<IDXGISwapChain3> mSwapChain;
		eastl::array<FArdaRHIFramebufferRef, BufferCount> mFramebuffers;
		eastl::array<FArdaRHITextureRef, BufferCount> mTextures;
	};

	class FArdaD3D12DeviceContext final : public IArdaGraphicsRuntimeDeviceContext
	{
	public:
		~FArdaD3D12DeviceContext() override
		{
			if (mProviderDevice)
			{
				(void)mProviderDevice->WaitForIdle();
			}
			mProviderDevice.reset();
			mCopyQueue.Reset();
			mComputeQueue.Reset();
			mQueue.Reset();
			mD3DDevice.Reset();
			mFactory.Reset();
			mLifetimeToken.reset();
		}

		static FArdaGraphicsRuntimeDeviceCreateResult Create(const FArdaBackendConfiguration& Configuration,
		    const FArdaAdapterId& RequestedAdapter,
		    IArdaWindowSurface* WindowSurface,
		    const IArdaExternalDeviceProvider* ExternalProvider)
		{
			FArdaGraphicsRuntimeDeviceCreateResult Result;
			auto Context = eastl::make_unique<FArdaD3D12DeviceContext>();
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
			if (!mWindow)
			{
				Result.mError = "D3D12 presentation was not initialized with a window surface.";
				return Result;
			}
			if (!Device)
			{
				Result.mError = "D3D12 presentation requires the core RHI device.";
				return Result;
			}
			auto SwapChain = eastl::make_unique<FArdaD3D12SwapChain>(mFactory,
			    mQueue,
			    mProviderDevice,
			    eastl::move(Device),
			    mWindow,
			    Width,
			    Height);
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
			if (WindowSurface)
			{
				const FArdaNativeWindowDesc WindowDesc = WindowSurface->GetNativeWindowDesc();
				mWindow = WindowDesc.mType == EArdaNativeWindowType::Win32 ? WindowDesc.mWindow.As<HWND>() : nullptr;
				if (!mWindow)
				{
					mError = "The window surface did not provide a Win32 window handle.";
					return EArdaInitializeResult::Failure;
				}
			}
			if (Configuration.mDeviceSource == EArdaDeviceSource::ExternalProvider)
			{
				if (!InitializeExternal(ExternalProvider))
				{
					return EArdaInitializeResult::Failure;
				}
			}
			else
			{
				const auto Result = InitializeOwned(Configuration, RequestedAdapter);
				if (Result != EArdaInitializeResult::Success)
				{
					return Result;
				}
			}
			if (!mFactory)
			{
				HRESULT Result = CreateDXGIFactory2(0, IID_PPV_ARGS(&mFactory));
				if (FAILED(Result))
				{
					mError = D3D12Failure("Failed to create a DXGI factory.", Result).mMessage;
					return EArdaInitializeResult::Failure;
				}
			}
			ComPtr<IDXGIAdapter1> ActualAdapter;
			DXGI_ADAPTER_DESC1 AdapterDesc{};
			if (FAILED(mFactory->EnumAdapterByLuid(mD3DDevice->GetAdapterLuid(), IID_PPV_ARGS(&ActualAdapter))) ||
			    FAILED(ActualAdapter->GetDesc1(&AdapterDesc)))
			{
				mError = "Cannot identify the initialized D3D12 device's adapter.";
				return EArdaInitializeResult::Failure;
			}
			mAdapter = DescribeD3D12Adapter(AdapterDesc);

			mProviderDevice = eastl::shared_ptr<FArdaD3D12ProviderDevice>(new FArdaD3D12ProviderDevice(mD3DDevice,
			                                                                  mQueue,
			                                                                  mComputeQueue,
			                                                                  mCopyQueue,
			                                                                  Configuration.mPipelineCacheDirectory,
			                                                                  Configuration.mMessageCallback,
			                                                                  mLifetimeToken,
			                                                                  Configuration.mNativeInteropMode,
			                                                                  mAdapter),
			    ReleaseD3D12ProviderDevice);
			if (auto Status = mProviderDevice->Initialize(); !Status)
			{
				mError = Status.mMessage;
				return EArdaInitializeResult::Failure;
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

		EArdaInitializeResult InitializeOwned(const FArdaBackendConfiguration& Configuration,
		    const FArdaAdapterId& RequestedAdapter)
		{
			static bool bDebugLayerEnabled = false;
			if (Configuration.mbEnableValidation && !bDebugLayerEnabled)
			{
				ComPtr<ID3D12Debug> Debug;
				if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&Debug))))
				{
					mError = "D3D12 validation was requested but the debug layer is unavailable.";
					return EArdaInitializeResult::ValidationUnavailable;
				}
				Debug->EnableDebugLayer();
				ComPtr<ID3D12DeviceRemovedExtendedDataSettings> DredSettings;
				if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&DredSettings))))
				{
					DredSettings->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
					DredSettings->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
				}
				char GpuValidation[2]{};
				if (GetEnvironmentVariableA("ARDA_D3D12_GPU_VALIDATION", GpuValidation, 2) == 1 &&
				    GpuValidation[0] == '1')
				{
					ComPtr<ID3D12Debug1> Debug1;
					if (FAILED(Debug.As(&Debug1)))
					{
						mError = "D3D12 GPU validation was requested but ID3D12Debug1 is unavailable.";
						return EArdaInitializeResult::ValidationUnavailable;
					}
					Debug1->SetEnableGPUBasedValidation(TRUE);
				}
				bDebugLayerEnabled = true;
			}

			UINT FactoryFlags = Configuration.mbEnableValidation ? DXGI_CREATE_FACTORY_DEBUG : 0;
			HRESULT Result = CreateDXGIFactory2(FactoryFlags, IID_PPV_ARGS(&mFactory));
			if (FAILED(Result) && FactoryFlags != 0)
			{
				if (Configuration.mMessageCallback)
				{
					Configuration.mMessageCallback->Message(EArdaDiagnosticSeverity::Warning,
					    "The DXGI debug factory is unavailable; retrying D3D12 initialization without DXGI factory debugging.");
				}
				mFactory.Reset();
				Result = CreateDXGIFactory2(0, IID_PPV_ARGS(&mFactory));
			}
			if (FAILED(Result))
			{
				mError = D3D12Failure("CreateDXGIFactory2 failed; D3D12 is unavailable.", Result).mMessage;
				return EArdaInitializeResult::Unavailable;
			}
			// Explicit identities are matched independently of DXGI enumeration order.
			// Only automatic selection may fall back to WARP.
			ComPtr<IDXGIAdapter1> Adapter;
			for (UINT Index = 0;; ++Index)
			{
				Result = mFactory->EnumAdapterByGpuPreference(Index,
				    DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
				    IID_PPV_ARGS(&Adapter));
				if (Result == DXGI_ERROR_NOT_FOUND)
				{
					break;
				}
				DXGI_ADAPTER_DESC1 Desc{};
				if (FAILED(Result) || FAILED(Result = Adapter->GetDesc1(&Desc)))
				{
					mError = D3D12Failure("Cannot read the requested D3D12 adapter.", Result).mMessage;
					return EArdaInitializeResult::Unavailable;
				}
				const auto Info = DescribeD3D12Adapter(Desc);
				if (!RequestedAdapter.mValue.empty() ? Info.mId == RequestedAdapter
				                                     : (!Info.mbSoftware &&
				                                           SUCCEEDED(D3D12CreateDevice(Adapter.Get(),
				                                               D3D_FEATURE_LEVEL_12_0,
				                                               __uuidof(ID3D12Device),
				                                               nullptr))))
				{
					break;
				}
				Adapter.Reset();
			}
			if (!Adapter &&
			    (!RequestedAdapter.mValue.empty() || FAILED(mFactory->EnumWarpAdapter(IID_PPV_ARGS(&Adapter)))))
			{
				mError = RequestedAdapter.mValue.empty()
				    ? "No D3D12 adapter or WARP adapter is available."
				    : "The requested D3D12 adapter is unavailable; enumerate adapters again.";
				return EArdaInitializeResult::Unavailable;
			}
			Result = D3D12CreateDevice(Adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&mD3DDevice));
			if (FAILED(Result))
			{
				mError = D3D12Failure("D3D12CreateDevice failed.", Result).mMessage;
				return EArdaInitializeResult::Unavailable;
			}
			const auto CreateQueue = [&](D3D12_COMMAND_LIST_TYPE Type, ComPtr<ID3D12CommandQueue>& Out, const char* Msg)
			{
				D3D12_COMMAND_QUEUE_DESC QueueDesc{};
				QueueDesc.Type = Type;
				const HRESULT QueueResult = mD3DDevice->CreateCommandQueue(&QueueDesc, IID_PPV_ARGS(&Out));
				if (FAILED(QueueResult))
				{
					mError = D3D12Failure(Msg, QueueResult).mMessage;
					return false;
				}
				return true;
			};
			if (!CreateQueue(D3D12_COMMAND_LIST_TYPE_DIRECT, mQueue, "Failed to create the D3D12 graphics queue.") ||
			    !CreateQueue(D3D12_COMMAND_LIST_TYPE_COMPUTE,
			        mComputeQueue,
			        "Failed to create the D3D12 compute queue.") ||
			    !CreateQueue(D3D12_COMMAND_LIST_TYPE_COPY, mCopyQueue, "Failed to create the D3D12 copy queue."))
			{
				return EArdaInitializeResult::Failure;
			}
			return EArdaInitializeResult::Success;
		}

		bool InitializeExternal(const IArdaExternalDeviceProvider* Provider)
		{
			if (!Provider)
			{
				mError = "External D3D12 initialization requires a registered provider.";
				return false;
			}
			FArdaExternalDeviceDesc Desc;
			if (!Provider->GetExternalDeviceDesc(Desc))
			{
				mError = "The external provider did not supply a D3D12 device descriptor.";
				return false;
			}
			if (Desc.mNativeApi != "d3d12" || !Desc.mDevice)
			{
				mError = "The external device descriptor is not a valid D3D12 descriptor.";
				return false;
			}
			mD3DDevice = Desc.mDevice.As<ID3D12Device*>();
			for (const auto& Queue : Desc.mQueues)
			{
				if (Queue.mType == EArdaRHIQueueType::Graphics && Queue.mQueue)
				{
					mQueue = Queue.mQueue.As<ID3D12CommandQueue*>();
				}
				else if (Queue.mType == EArdaRHIQueueType::Compute && Queue.mQueue)
				{
					mComputeQueue = Queue.mQueue.As<ID3D12CommandQueue*>();
				}
				else if (Queue.mType == EArdaRHIQueueType::Copy && Queue.mQueue)
				{
					mCopyQueue = Queue.mQueue.As<ID3D12CommandQueue*>();
				}
			}
			if (!mD3DDevice || !mQueue)
			{
				mError = "The external D3D12 descriptor requires a device and graphics queue.";
				return false;
			}
			if (mQueue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
			{
				mError = "The external D3D12 graphics queue must be a direct command queue.";
				return false;
			}
			if (mComputeQueue && mComputeQueue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_COMPUTE)
			{
				mError = "The external D3D12 compute queue must be a compute command queue.";
				return false;
			}
			if (mCopyQueue && mCopyQueue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_COPY)
			{
				mError = "The external D3D12 copy queue must be a copy command queue.";
				return false;
			}
			mLifetimeToken = Provider->GetLifetimeToken();
			return true;
		}

		HWND mWindow = nullptr;
		FArdaAdapterInfo mAdapter;
		eastl::string mError;
		eastl::shared_ptr<void> mLifetimeToken;
		ComPtr<IDXGIFactory6> mFactory;
		ComPtr<ID3D12Device> mD3DDevice;
		ComPtr<ID3D12CommandQueue> mQueue;
		ComPtr<ID3D12CommandQueue> mComputeQueue;
		ComPtr<ID3D12CommandQueue> mCopyQueue;
		eastl::shared_ptr<FArdaD3D12ProviderDevice> mProviderDevice;
	};

	class FArdaD3D12RuntimeExtension final : public IArdaGraphicsRuntimeExtension
	{
	public:
		FArdaD3D12RuntimeExtension()
		{
			mDesc.mRuntimeId = ArdaGraphicsRuntimeD3D12Id;
			mDesc.mDisplayName = "Native Direct3D 12 (Agility SDK 1.620.2)";
			mDesc.mDescription =
			    "Direct3D 12 runtime supporting Agility SDK 1.620.2, enhanced barriers, mesh shaders, ray tracing, work graphs, and CUDA/CiG interop.";
			mDesc.mShaderBinaryFormat = EArdaShaderBinaryFormat::Dxil;
			mDesc.mShaderArtifactExtension = ".dxil";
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
			return EnumerateD3D12Adapters();
		}

		FArdaGraphicsRuntimeDeviceCreateResult CreateDevice(const FArdaBackendConfiguration& Configuration,
		    const FArdaAdapterId& RequestedAdapter,
		    IArdaWindowSurface* WindowSurface,
		    const IArdaExternalDeviceProvider* ExternalProvider) override
		{
			return FArdaD3D12DeviceContext::Create(Configuration, RequestedAdapter, WindowSurface, ExternalProvider);
		}

		FArdaRHIStatus ConfigureShaderCompileInvocation(FArdaBackendShaderCompileInvocation&) const override
		{
			return {};
		}

	private:
		FArdaGraphicsRuntimeDesc mDesc;
	};

	FArdaRHIStatus D3D12ExtensionInitialize(const FArdaGraphicsRuntimeHostApiV1* HostApi, void* OwnerToken)
	{
		gD3D12HostApi = HostApi;
		if (HostApi && HostApi->mRegisterHostInteropService)
		{
			return HostApi->mRegisterHostInteropService(OwnerToken,
			    ArdaCudaHostInteropServiceId,
			    GetArdaCudaHostInteropApi());
		}
		return {};
	}

	FArdaRHIStatus D3D12ExtensionCreateRuntimes(const FArdaGraphicsRuntimeHostApiV1* HostApi,
	    void*,
	    eastl::vector<eastl::shared_ptr<IArdaGraphicsRuntimeExtension>>& OutRuntimes)
	{
		gD3D12HostApi = HostApi;
		OutRuntimes.push_back(eastl::make_shared<FArdaD3D12RuntimeExtension>());
		return {};
	}

	void D3D12ExtensionShutdown(const FArdaGraphicsRuntimeHostApiV1* HostApi, void* OwnerToken)
	{
		if (HostApi && HostApi->mUnregisterHostInteropService)
		{
			HostApi->mUnregisterHostInteropService(OwnerToken,
			    ArdaCudaHostInteropServiceId,
			    GetArdaCudaHostInteropApi());
		}
		gD3D12HostApi = nullptr;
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
	    "arda.graphics.d3d12",
	    "1.0.0",
	    &arda::d3d12_detail::D3D12ExtensionCreateRuntimes,
	    &arda::d3d12_detail::D3D12ExtensionInitialize,
	    &arda::d3d12_detail::D3D12ExtensionShutdown};
	return &Descriptor;
}

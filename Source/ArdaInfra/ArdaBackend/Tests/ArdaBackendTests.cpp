#include "ArdaTestBackend.h"
#include "ArdaTestRhiHelpers.h"
#include "ArdaBackend.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"
#include "RHI/Interop/ArdaExternalInterop.h"
#include "RHI/Resources/ArdaHash.h"

#include <gtest/gtest.h>

#include <fstream>
#include <thread>
#include <vector>

#if defined(_WIN32) && defined(ARDA_TEST_NATIVE_D3D12)
#include <d3d12.h>
#include <wrl/client.h>
#endif

#ifndef ARDA_BACKEND_TEST_SHADER_DIR
#define ARDA_BACKEND_TEST_SHADER_DIR "."
#endif

namespace
{
	using namespace arda;
	using namespace arda::test_helpers;

	eastl::shared_ptr<IArdaGraphicsRuntimeExtension> FindLinkedTestGraphicsRuntime()
	{
		auto& Registry = GetArdaGraphicsRuntimeRegistry();
		if (auto Runtime = Registry.FindDefaultRuntime())
		{
			return Runtime;
		}
		const auto Descs = Registry.GetRuntimeDescs();
		return Descs.empty() ? eastl::shared_ptr<IArdaGraphicsRuntimeExtension>{}
		                     : Registry.FindRuntime(Descs.front().mRuntimeId.c_str());
	}

	class FArdaExternalTestCleanup
	{
	public:
		~FArdaExternalTestCleanup()
		{
			ShutdownBackend();
			for (auto It = mResourceProviders.rbegin(); It != mResourceProviders.rend(); ++It)
			{
				static_cast<void>(UnregisterExternalResourceProvider(**It));
			}
			for (auto It = mDeviceProviders.rbegin(); It != mDeviceProviders.rend(); ++It)
			{
				static_cast<void>(UnregisterExternalDeviceProvider(**It));
			}
			static_cast<void>(ConfigureBackend(MakeArdaTestBackendConfiguration()));
		}

		bool Register(IArdaExternalDeviceProvider& Provider)
		{
			if (!RegisterExternalDeviceProvider(Provider))
			{
				return false;
			}
			if (std::find(mDeviceProviders.begin(), mDeviceProviders.end(), &Provider) == mDeviceProviders.end())
			{
				mDeviceProviders.push_back(&Provider);
			}
			return true;
		}

		bool Register(IArdaExternalResourceProvider& Provider)
		{
			if (!RegisterExternalResourceProvider(Provider))
			{
				return false;
			}
			if (std::find(mResourceProviders.begin(), mResourceProviders.end(), &Provider) == mResourceProviders.end())
			{
				mResourceProviders.push_back(&Provider);
			}
			return true;
		}

	private:
		std::vector<IArdaExternalDeviceProvider*> mDeviceProviders;
		std::vector<IArdaExternalResourceProvider*> mResourceProviders;
	};

	class FArdaTestDeviceProvider final : public IArdaExternalDeviceProvider
	{
	public:
		const char* mBackendName = "native-vulkan";
		eastl::shared_ptr<void> mToken;
#if defined(_WIN32)
		FArdaExternalDeviceDesc mExternal;
		bool mbSupplyD3D12 = false;
#endif
		const char* GetBackendName() const noexcept override
		{
			return mBackendName;
		}
#if defined(_WIN32)
		bool GetExternalDeviceDesc(FArdaExternalDeviceDesc& OutDesc) const override
		{
			OutDesc = mExternal;
			return mbSupplyD3D12;
		}
#endif
		eastl::shared_ptr<void> GetLifetimeToken() const override
		{
			return mToken;
		}
	};

	class FArdaTestResourceProvider final : public IArdaExternalResourceProvider
	{
	public:
		const char* mName = "test.resources";
		const char* mBackendName = "native-vulkan";
		FArdaRHIStatus mTextureStatus = FArdaRHIStatus::Success();
		FArdaRHIStatus mBufferStatus = FArdaRHIStatus::Success();
		FArdaRHINativeTextureImportDesc mTexture;
		FArdaRHINativeBufferImportDesc mBuffer;
		uint64_t mLastTextureId = 0;
		uint64_t mLastBufferId = 0;

		const char* GetName() const noexcept override
		{
			return mName;
		}

		const char* GetBackendName() const noexcept override
		{
			return mBackendName;
		}

		FArdaRHIStatus ResolveNativeTexture(uint64_t Id, FArdaRHINativeTextureImportDesc& OutDesc) override
		{
			mLastTextureId = Id;
			OutDesc = mTexture;
			return mTextureStatus;
		}

		FArdaRHIStatus ResolveNativeBuffer(uint64_t Id, FArdaRHINativeBufferImportDesc& OutDesc) override
		{
			mLastBufferId = Id;
			OutDesc = mBuffer;
			return mBufferStatus;
		}
	};

	class FArdaTestGraphicsRuntime final : public IArdaGraphicsRuntimeExtension
	{
	public:
		EArdaInitializeResult mCreateResult = EArdaInitializeResult::Failure;

		explicit FArdaTestGraphicsRuntime(const char* Name)
		{
			mDesc.mRuntimeId = Name;
			mDesc.mDisplayName = "Test backend";
			mDesc.mShaderBinaryFormat = EArdaShaderBinaryFormat::BackendDefined;
			mDesc.mShaderArtifactExtension = ".testbin";
			mDesc.mbSupportsOwnedDevice = true;
		}

		const FArdaGraphicsRuntimeDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		TArdaRHIResult<eastl::vector<FArdaAdapterInfo>> EnumerateAdapters() const override
		{
			return {};
		}

		FArdaGraphicsRuntimeDeviceCreateResult CreateDevice(const FArdaBackendConfiguration&,
		    const FArdaAdapterId&,
		    IArdaWindowSurface*,
		    const IArdaExternalDeviceProvider*) override
		{
			FArdaGraphicsRuntimeDeviceCreateResult Res;
			Res.mResult = mCreateResult;
			Res.mError = "Test device initialization result";
			return Res;
		}

		FArdaRHIStatus ConfigureShaderCompileInvocation(FArdaBackendShaderCompileInvocation&) const override
		{
			return FArdaRHIStatus::Success();
		}

	private:
		FArdaGraphicsRuntimeDesc mDesc;
	};

	void VerifyAdvancedResources(IArdaRHIDevice& Device, const char* BackendName)
	{
		const auto Features = Device.GetFeatures();
		ASSERT_TRUE(Features != nullptr);

		auto Event = Device.CreateEventQuery();
		auto Timer = Device.CreateTimerQuery();
		auto Fence = Device.CreateGpuFence();
		ASSERT_TRUE(Event && Timer && Fence);
		ASSERT_TRUE(Device.SignalEventQuery(Event.mValue, EArdaRHIQueueType::Graphics));
		ASSERT_TRUE(Device.WaitEventQuery(Event.mValue));
		EXPECT_TRUE(Device.PollEventQuery(Event.mValue).mValue);
		EXPECT_TRUE(Device.ResetEventQuery(Event.mValue));
		ASSERT_TRUE(Device.SignalGpuFence(Fence.mValue, EArdaRHIQueueType::Graphics));
		ASSERT_TRUE(Device.WaitGpuFence(Fence.mValue));
		EXPECT_TRUE(Device.PollGpuFence(Fence.mValue).mValue);
		EXPECT_TRUE(Device.ResetGpuFence(Fence.mValue));

		FArdaRHIStagingTextureDesc StagingDesc;
		StagingDesc.mDebugName = "Readback";
		StagingDesc.mTexture =
		    MakeTextureDesc(4, 4, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::None, "Readback");
		StagingDesc.mCpuAccess = EArdaRHICpuAccess::Read;
		EXPECT_TRUE(Device.CreateStagingTexture(StagingDesc));

		if (Features->Supports("memory.explicit-heap"))
		{
			auto BufDesc = MakeBufferDesc(4096, EArdaRHIBufferUsage::None, 0, "PlacedBuffer");
			BufDesc.mbVirtual = true;
			auto Buffer = Device.CreateBuffer(BufDesc);
			ASSERT_TRUE(Buffer);
			auto Reqs = Device.GetBufferMemoryRequirements(Buffer.mValue);
			ASSERT_TRUE(Reqs);
			FArdaRHIHeapDesc HeapDesc;
			HeapDesc.mDebugName = "PlacedHeap";
			HeapDesc.mCapacity = Reqs.mValue.mSize;
			auto Heap = Device.CreateHeap(HeapDesc);
			ASSERT_TRUE(Heap);
			EXPECT_TRUE(Device.BindBufferMemory(Buffer.mValue, Heap.mValue, 0));
		}

		if (Features->Supports("descriptor.bindless"))
		{
			FArdaRHIBindlessLayoutDesc LayoutDesc;
			LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
			LayoutDesc.mMaxCapacity = 16;
			LayoutDesc.mRegisterSpaces.push_back({0, 1, EArdaRHIBindingType::TextureSRV});
			auto Layout = Device.CreateBindlessLayout(LayoutDesc);
			ASSERT_TRUE(Layout);
			auto Table = Device.CreateDescriptorTable(Layout.mValue);
			ASSERT_TRUE(Table);
			EXPECT_TRUE(Device.ResizeDescriptorTable(Table.mValue, 8));
			EXPECT_GE(Table.mValue->GetCapacity(), 8u);
		}

		if (Features->Supports("ray-tracing.acceleration-structure"))
		{
			FArdaRHIAccelStructDesc Desc;
			Desc.mDebugName = "EmptyTLAS";
			Desc.mbTopLevel = true;
			Desc.mTopLevelMaxInstances = 1;
			EXPECT_TRUE(Device.CreateAccelStruct(Desc));
		}

		if (Features->Supports("ray-tracing.pipeline"))
		{
			auto Shader = LoadShaderArtifact(Device,
			    ARDA_BACKEND_TEST_SHADER_DIR,
			    BackendName,
			    "ArdaRayTracingTest",
			    "RayGen",
			    EArdaRHIShaderStage::RayGeneration);
			auto RayLayout = MakeSingleBindingLayout(Device,
			    EArdaRHIShaderStage::AllRayTracing,
			    EArdaRHIBindingType::StructuredBufferUAV);
			ASSERT_TRUE(Shader && RayLayout);
			FArdaRHIRayTracingPipelineDesc PipelineDesc;
			PipelineDesc.mMaxPayloadSize = 4;
			PipelineDesc.mShaders.push_back({"RayGen", Shader.mValue, {}});
			PipelineDesc.mGlobalBindingLayouts.push_back(RayLayout.mValue);
			auto Relabeled = PipelineDesc;
			Relabeled.mDebugName = "Diagnostic-only label";
			EXPECT_EQ(PipelineDesc, Relabeled);
			EXPECT_EQ(HashValue(PipelineDesc), HashValue(Relabeled));
			ASSERT_TRUE(Device.CreateRayTracingPipeline(PipelineDesc));
			ASSERT_TRUE(Device.CreateRayTracingPipeline(Relabeled));
			EXPECT_EQ(Device.GetDescriptorCacheStats().mRayTracingPipelines, 0u);
		}
	}

	void VerifyDeviceInitialization(const char* BackendName)
	{
		ShutdownBackend();
		auto Config = MakeArdaTestBackendConfiguration();
		Config.mBackendName = BackendName;
		Config.mRequiredFeatures.Require("queue.graphics");
		if (Config.mbEnableValidation)
		{
			Config.mRequiredFeatures.Require("diagnostics.validation-enabled");
		}
		ASSERT_TRUE(ConfigureBackend(Config));
		ARDA_REQUIRE_BACKEND();

		EXPECT_TRUE(IsBackendInitialized());
		EXPECT_EQ(GetBackendConfiguration().mBackendName, BackendName);
		FArdaRHIDeviceRef Device = GetDevice();
		ASSERT_TRUE(Device);
		const auto Features = GetBackendFeatures();
		ASSERT_EQ(Features, Device->GetFeatures());
		EXPECT_TRUE(Features->Supports("queue.graphics"));
		EXPECT_TRUE(Device->RequireFeatures(Config.mRequiredFeatures));
		EXPECT_NE(Features->Find(ArdaBackendFeature::ShaderFloat64), nullptr);
		EXPECT_NE(Features->Find(ArdaBackendFeature::GeometryShader), nullptr);
		for (const auto& Entry : Features->GetEntries())
		{
			EXPECT_TRUE(IsArdaBackendFeatureName(Entry.first)) << Entry.first.c_str();
		}

		for (const auto Queue : {EArdaRHIQueueType::Graphics, EArdaRHIQueueType::Compute, EArdaRHIQueueType::Copy})
		{
			if (!Device->IsQueueSupported(Queue))
			{
				continue;
			}
			auto Cmd = Device->CreateCommandList(Queue);
			ASSERT_TRUE(Cmd);
			EXPECT_TRUE(Cmd.mValue->Open());
			EXPECT_TRUE(Cmd.mValue->Close());
			auto Sub = Device->ExecuteCommandList(Cmd.mValue);
			EXPECT_TRUE(Sub && Sub.mValue != 0);
			EXPECT_TRUE(Device->WaitForIdle());
			EXPECT_TRUE(Cmd.mValue->Reset());
			EXPECT_TRUE(Cmd.mValue->Close());
			EXPECT_TRUE(Device->ExecuteCommandList(Cmd.mValue));
		}
		EXPECT_TRUE(Device->WaitForIdle());
		VerifyAdvancedResources(*Device, BackendName);

		FArdaRHIDeviceRef Surviving = Device;
		ShutdownBackend();
		EXPECT_FALSE(IsBackendInitialized());
		EXPECT_EQ(GetDevice(), nullptr);
		EXPECT_TRUE(Surviving->GetFeatures()->Supports("queue.graphics"));
		EXPECT_TRUE(Surviving->CreateSampler({}));
	}
}

TEST(ArdaBackend, CoreUtilitiesRegistryAndCacheConfig)
{
	uint64_t Hash = ArdaFnv1a64OffsetBasis;
	AppendArdaFnv1a64(Hash, "hello", 5);
	EXPECT_EQ(Hash, 0xa430d84680aabd0bull);

	FArdaRHIQueueCapabilities QueueCaps;
	QueueCaps.mbGraphics = QueueCaps.mbCopy = true;
	EXPECT_TRUE(QueueCaps.IsSupported(EArdaRHIQueueType::Graphics));
	EXPECT_FALSE(QueueCaps.IsSupported(EArdaRHIQueueType::Compute));
	EXPECT_TRUE(QueueCaps.IsSupported(EArdaRHIQueueType::Copy));

	FArdaRHIDeviceRef EmptyA, EmptyB = EmptyA;
	EXPECT_FALSE(EmptyA || EmptyB);
	EXPECT_STREQ(GetBackendModuleName(), "ArdaBackend");

	// Dynamic graphics runtime extension separation.
	auto& GraphicsRegistry = GetArdaGraphicsRuntimeRegistry();
	const auto Vulkan = GraphicsRegistry.FindRuntime(ArdaGraphicsRuntimeVulkanId);
	const auto D3D12 = GraphicsRegistry.FindRuntime(ArdaGraphicsRuntimeD3D12Id);
#if defined(ARDA_TEST_NATIVE_VULKAN)
	ASSERT_NE(Vulkan, nullptr);
	EXPECT_EQ(Vulkan->GetDesc().mShaderArtifactExtension, ".spv");
	EXPECT_EQ(GraphicsRegistry.GetRuntimeExtensionId(ArdaGraphicsRuntimeVulkanId), "arda.graphics.vulkan");
#else
	EXPECT_EQ(Vulkan, nullptr);
#endif
#if defined(ARDA_TEST_NATIVE_D3D12)
	ASSERT_NE(D3D12, nullptr);
	EXPECT_EQ(D3D12->GetDesc().mShaderArtifactExtension, ".dxil");
	EXPECT_EQ(GraphicsRegistry.GetRuntimeExtensionId(ArdaGraphicsRuntimeD3D12Id), "arda.graphics.d3d12");
	if (Vulkan)
	{
		EXPECT_NE(D3D12, Vulkan);
	}
#else
	EXPECT_EQ(D3D12, nullptr);
#endif

	// Custom graphics runtime registration and init result propagation.
	ShutdownBackend();
	const FArdaBackendConfiguration Original = GetBackendConfiguration();
	auto Module = eastl::make_shared<FArdaTestGraphicsRuntime>("test-custom-rhi");
	auto Collision = eastl::make_shared<FArdaTestGraphicsRuntime>("test-custom-rhi");
	ASSERT_TRUE(GraphicsRegistry.RegisterRuntime(Module));
	EXPECT_TRUE(GraphicsRegistry.RegisterRuntime(Module));
	EXPECT_FALSE(GraphicsRegistry.RegisterRuntime(Collision));
	EXPECT_EQ(GraphicsRegistry.FindRuntime("test-custom-rhi"), Module);
	auto CustomCfg = MakeArdaTestBackendConfiguration();
	CustomCfg.mBackendName = "test-custom-rhi";
	CustomCfg.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
	ASSERT_TRUE(ConfigureBackend(CustomCfg));
	for (const auto Result : {EArdaInitializeResult::ValidationUnavailable,
	         EArdaInitializeResult::Failure,
	         EArdaInitializeResult::Unavailable})
	{
		Module->mCreateResult = Result;
		EXPECT_FALSE(InitializeBackend());
		EXPECT_EQ(GetBackendInitializeResult(), Result);
		EXPECT_STREQ(GetBackendError().c_str(), "Test device initialization result");
	}
	ASSERT_TRUE(ConfigureBackend(Original));
	EXPECT_TRUE(GraphicsRegistry.UnregisterRuntime("test-custom-rhi"));
	EXPECT_EQ(GraphicsRegistry.FindRuntime("test-custom-rhi"), nullptr);

	// Shader and pipeline cache configuration validation.
	auto CacheCfg = MakeArdaTestBackendConfiguration();
	CacheCfg.mShaderCompilationMode = EArdaShaderCompilationMode::Startup;
	CacheCfg.mShaderCacheDirectory.clear();
	EXPECT_FALSE(ConfigureBackend(CacheCfg));
	CacheCfg.mShaderCompilationMode = EArdaShaderCompilationMode::OnDemand;
	CacheCfg.mShaderCacheDirectory = std::filesystem::path(".arda-test-cache") / "shaders";
	CacheCfg.mPipelineCacheDirectory = std::filesystem::path(".arda-test-cache") / "pipelines";
	ASSERT_TRUE(ConfigureBackend(CacheCfg));
	EXPECT_TRUE(GetBackendConfiguration().mShaderCacheDirectory.is_absolute());
	EXPECT_TRUE(GetBackendConfiguration().mPipelineCacheDirectory.is_absolute());
	CacheCfg.mPipelineCacheDirectory.clear();
	ASSERT_TRUE(ConfigureBackend(CacheCfg));
	EXPECT_TRUE(GetBackendConfiguration().mPipelineCacheDirectory.empty());

	FArdaTempTestDir TempDir("arda-pso-path");
	std::filesystem::create_directories(TempDir.mPath);
	const auto FilePath = TempDir.mPath / "not-a-dir.tmp";
	{
		std::ofstream File(FilePath, std::ios::binary);
		File << "x";
	}
	CacheCfg.mPipelineCacheDirectory = FilePath;
	EXPECT_FALSE(ConfigureBackend(CacheCfg));
	EXPECT_NE(GetBackendError().find("not a directory"), eastl::string::npos);
	static_cast<void>(ConfigureBackend(MakeArdaTestBackendConfiguration()));
}

TEST(ArdaBackend, ExternalDeviceAndResourceProviderRegistriesAndErrors)
{
	ShutdownBackend();
	FArdaExternalTestCleanup Cleanup;

	// Device provider registry + missing/mismatched backend module checks.
	FArdaTestDeviceProvider DevFirst, DevCollision;
	EXPECT_EQ(GetExternalDeviceProvider(), nullptr);
	ASSERT_TRUE(Cleanup.Register(DevFirst));
	EXPECT_TRUE(RegisterExternalDeviceProvider(DevFirst));
	EXPECT_FALSE(RegisterExternalDeviceProvider(DevCollision));
	EXPECT_FALSE(UnregisterExternalDeviceProvider(DevCollision));
	EXPECT_TRUE(UnregisterExternalDeviceProvider(DevFirst));
	EXPECT_EQ(GetExternalDeviceProvider(), nullptr);

	const auto Runtime = FindLinkedTestGraphicsRuntime();
	ASSERT_NE(Runtime, nullptr);
	auto ExtCfg = MakeArdaTestBackendConfiguration();
	ExtCfg.mBackendName = Runtime->GetDesc().mRuntimeId;
	ExtCfg.mDeviceSource = EArdaDeviceSource::ExternalProvider;
	ExtCfg.mbEnableValidation = false;
	ASSERT_TRUE(ConfigureBackend(ExtCfg));
	EXPECT_FALSE(InitializeBackend());
	EXPECT_NE(GetBackendError().find("registered provider"), eastl::string::npos);
	DevFirst.mBackendName = "not-the-configured-module";
	ASSERT_TRUE(Cleanup.Register(DevFirst));
	EXPECT_FALSE(InitializeBackend());
	EXPECT_NE(GetBackendError().find("different backend module"), eastl::string::npos);

	// Resource provider registry + import error paths.
	FArdaTestResourceProvider Empty, ResFirst, ResCollision;
	Empty.mName = "";
	EXPECT_FALSE(RegisterExternalResourceProvider(Empty));
	EXPECT_EQ(ImportExternalBuffer("missing.resources", 11).mStatus.mCode, EArdaRHIResult::InvalidArgument);
	ASSERT_TRUE(Cleanup.Register(ResFirst));
	EXPECT_TRUE(RegisterExternalResourceProvider(ResFirst));
	EXPECT_EQ(GetExternalResourceProvider("test.resources"), &ResFirst);
	EXPECT_FALSE(RegisterExternalResourceProvider(ResCollision));
	EXPECT_FALSE(UnregisterExternalResourceProvider(ResCollision));
	EXPECT_EQ(ImportExternalBuffer(ResFirst.mName, 12).mStatus.mCode, EArdaRHIResult::InvalidState);

	ExtCfg.mDeviceSource = EArdaDeviceSource::ArdaCreated;
	ASSERT_TRUE(ConfigureBackend(ExtCfg));
	if (!InitializeBackend())
	{
		GTEST_SKIP() << GetBackendError().c_str();
	}
	ResFirst.mBackendName = "not-the-configured-module";
	EXPECT_EQ(ImportExternalBuffer(ResFirst.mName, 13).mStatus.mCode, EArdaRHIResult::WrongDevice);
	ResFirst.mBackendName = Runtime->GetDesc().mRuntimeId.c_str();
	ResFirst.mBufferStatus = FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "buf-err");
	auto BufErr = ImportExternalBuffer(ResFirst.mName, 14);
	EXPECT_EQ(BufErr.mStatus.mCode, EArdaRHIResult::BackendFailure);
	EXPECT_STREQ(BufErr.mStatus.mMessage.c_str(), "buf-err");
	EXPECT_EQ(ResFirst.mLastBufferId, 14u);
	ResFirst.mTextureStatus = FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "tex-err");
	auto TexErr = ImportExternalTexture(ResFirst.mName, 15);
	EXPECT_EQ(TexErr.mStatus.mCode, EArdaRHIResult::InvalidArgument);
	EXPECT_EQ(ResFirst.mLastTextureId, 15u);
}

#if defined(_WIN32) && defined(ARDA_TEST_NATIVE_D3D12)
TEST(ArdaBackend, ExternalAndBorrowedD3D12DeviceAndResources)
{
	ShutdownBackend();
	Microsoft::WRL::ComPtr<ID3D12Device> NativeDevice;
	if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&NativeDevice))))
	{
		GTEST_SKIP() << "D3D12 is unavailable.";
	}
	const auto MakeQueue = [&](D3D12_COMMAND_LIST_TYPE Type)
	{
		Microsoft::WRL::ComPtr<ID3D12CommandQueue> Queue;
		D3D12_COMMAND_QUEUE_DESC Desc{};
		Desc.Type = Type;
		NativeDevice->CreateCommandQueue(&Desc, IID_PPV_ARGS(&Queue));
		return Queue;
	};
	auto GraphicsQueue = MakeQueue(D3D12_COMMAND_LIST_TYPE_DIRECT);
	auto ComputeQueue = MakeQueue(D3D12_COMMAND_LIST_TYPE_COMPUTE);
	auto CopyQueue = MakeQueue(D3D12_COMMAND_LIST_TYPE_COPY);
	ASSERT_TRUE(GraphicsQueue && CopyQueue);

	// Reject incomplete/mismatched external D3D12 device descriptors.
	{
		FArdaExternalTestCleanup Cleanup;
		FArdaTestDeviceProvider BadProvider;
		BadProvider.mBackendName = "native-d3d12";
		BadProvider.mbSupplyD3D12 = true;
		BadProvider.mExternal.mNativeApi = "d3d12";
		BadProvider.mExternal.mDevice = FArdaNativeObject(NativeDevice.Get());
		ASSERT_TRUE(Cleanup.Register(BadProvider));
		auto Cfg = MakeArdaTestBackendConfiguration();
		Cfg.mBackendName = "native-d3d12";
		Cfg.mDeviceSource = EArdaDeviceSource::ExternalProvider;
		Cfg.mbEnableValidation = false;
		ASSERT_TRUE(ConfigureBackend(Cfg));
		EXPECT_FALSE(InitializeBackend());
		BadProvider.mExternal.mQueues = {{EArdaRHIQueueType::Graphics, FArdaNativeObject(CopyQueue.Get())}};
		EXPECT_FALSE(InitializeBackend());
	}

	// Adopt external D3D12 device + import named buffer/texture + verify lifetime tokens.
	{
		FArdaExternalTestCleanup Cleanup;
		D3D12_HEAP_PROPERTIES HeapProps{};
		HeapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
		D3D12_RESOURCE_DESC BufDesc{D3D12_RESOURCE_DIMENSION_BUFFER,
		    0,
		    4096,
		    1,
		    1,
		    1,
		    DXGI_FORMAT_UNKNOWN,
		    {1, 0},
		    D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
		    D3D12_RESOURCE_FLAG_NONE};
		D3D12_RESOURCE_DESC TexDesc{D3D12_RESOURCE_DIMENSION_TEXTURE2D,
		    0,
		    4,
		    4,
		    1,
		    1,
		    DXGI_FORMAT_R8G8B8A8_UNORM,
		    {1, 0},
		    D3D12_TEXTURE_LAYOUT_UNKNOWN,
		    D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
		Microsoft::WRL::ComPtr<ID3D12Resource> NativeBuf, NativeTex;
		ASSERT_TRUE(SUCCEEDED(NativeDevice->CreateCommittedResource(&HeapProps,
		    D3D12_HEAP_FLAG_NONE,
		    &BufDesc,
		    D3D12_RESOURCE_STATE_COMMON,
		    nullptr,
		    IID_PPV_ARGS(&NativeBuf))));
		ASSERT_TRUE(SUCCEEDED(NativeDevice->CreateCommittedResource(&HeapProps,
		    D3D12_HEAP_FLAG_NONE,
		    &TexDesc,
		    D3D12_RESOURCE_STATE_COMMON,
		    nullptr,
		    IID_PPV_ARGS(&NativeTex))));

		auto Token = eastl::make_shared<int>(42);
		eastl::weak_ptr<void> WeakToken(Token);
		FArdaTestDeviceProvider DevProvider;
		DevProvider.mBackendName = "native-d3d12";
		DevProvider.mbSupplyD3D12 = true;
		DevProvider.mToken = Token;
		DevProvider.mExternal.mNativeApi = "d3d12";
		DevProvider.mExternal.mDevice = FArdaNativeObject(NativeDevice.Get());
		DevProvider.mExternal.mQueues = {{EArdaRHIQueueType::Graphics, FArdaNativeObject(GraphicsQueue.Get())},
		    {EArdaRHIQueueType::Compute, FArdaNativeObject(ComputeQueue.Get())},
		    {EArdaRHIQueueType::Copy, FArdaNativeObject(CopyQueue.Get())}};

		FArdaTestResourceProvider ResProvider;
		ResProvider.mBackendName = "native-d3d12";
		ResProvider.mBuffer.mNativeObject = reinterpret_cast<uintptr_t>(NativeBuf.Get());
		ResProvider.mBuffer.mNativeTypeName = "d3d12.resource";
		ResProvider.mBuffer.mBuffer = MakeBufferDesc(4096, EArdaRHIBufferUsage::None);
		ResProvider.mBuffer.mLifetimeToken = Token;
		ResProvider.mTexture.mNativeObject = reinterpret_cast<uintptr_t>(NativeTex.Get());
		ResProvider.mTexture.mNativeTypeName = "d3d12.resource";
		ResProvider.mTexture.mTexture =
		    MakeTextureDesc(4, 4, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::ShaderResource);
		ResProvider.mTexture.mLifetimeToken = Token;

		ASSERT_TRUE(Cleanup.Register(DevProvider) && Cleanup.Register(ResProvider));
		auto Cfg = MakeArdaTestBackendConfiguration();
		Cfg.mBackendName = "native-d3d12";
		Cfg.mDeviceSource = EArdaDeviceSource::ExternalProvider;
		Cfg.mbEnableValidation = false;
		ASSERT_TRUE(ConfigureBackend(Cfg));
		ARDA_REQUIRE_BACKEND() << GetBackendError().c_str();

		FArdaRHIDeviceRef Surviving = GetDevice();
		ASSERT_TRUE(Surviving->CreateBuffer(MakeBufferDesc(256, EArdaRHIBufferUsage::None)));
		auto B0 = ImportExternalBuffer(ResProvider.mName, 101);
		auto B1 = ImportExternalBuffer(ResProvider.mName, 101);
		auto T0 = ImportExternalTexture(ResProvider.mName, 202);
		auto T1 = ImportExternalTexture(ResProvider.mName, 202);
		ASSERT_TRUE(B0 && B1 && T0 && T1);
		EXPECT_EQ(B0.mValue.Get(), B1.mValue.Get());
		EXPECT_EQ(T0.mValue.Get(), T1.mValue.Get());

		// Borrowed texture ref-count deduplication.
		const auto RefCount = [&]()
		{
			const ULONG C = NativeTex->AddRef();
			NativeTex->Release();
			return C - 1;
		};
		const ULONG BaseRefs = RefCount();
		FArdaRHINativeTextureImportDesc Borrowed;
		Borrowed.mNativeObject = reinterpret_cast<uintptr_t>(NativeTex.Get());
		Borrowed.mNativeTypeName = "d3d12.resource";
		Borrowed.mOwnership = EArdaRHINativeOwnership::Borrowed;
		Borrowed.mInitialState = EArdaRHIResourceState::Present;
		Borrowed.mTexture = MakeTextureDesc(4, 4, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::RenderTarget);
		Borrowed.mTexture.mInitialState = EArdaRHIResourceState::Present;
		Borrowed.mTexture.mbKeepInitialState = true;
		auto Imp0 = Surviving->ImportNativeTexture(Borrowed);
		auto Imp1 = Surviving->ImportNativeTexture(Borrowed);
		ASSERT_TRUE(Imp0 && Imp1);
		EXPECT_EQ(Imp0.mValue.Get(), Imp1.mValue.Get());
		EXPECT_GT(RefCount(), BaseRefs);
		Imp0.mValue = Imp1.mValue = nullptr;
		Surviving->TrimDescriptorCaches();
		Surviving->RunGarbageCollection();
		EXPECT_EQ(RefCount(), BaseRefs);

		Token.reset();
		DevProvider.mToken.reset();
		ResProvider.mBuffer.mLifetimeToken.reset();
		ResProvider.mTexture.mLifetimeToken.reset();
		B0.mValue = B1.mValue = nullptr;
		T0.mValue = T1.mValue = nullptr;
		ShutdownBackend();
		EXPECT_FALSE(WeakToken.expired());
		Surviving = nullptr;
		EXPECT_TRUE(WeakToken.expired());
	}
}

TEST(ArdaBackend, D3D12ValidationInitializationAllowsDxgiDebugFallback)
{
	if constexpr (!ArdaTestValidationEnabled)
	{
		GTEST_SKIP() << "Native GPU validation is disabled in this build.";
	}
	FArdaTestBackendScope Scope;
	static_cast<void>(Scope.Init("native-d3d12",
	    [](FArdaBackendConfiguration& C)
	    {
		    C.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
	    }));
}
#endif

TEST(ArdaBackend, NativeLifetimeDescriptorsAndHostDeviceCopies)
{
	size_t TestedBackends = 0;
	for (const FArdaGraphicsRuntimeDesc& Runtime : GetArdaGraphicsRuntimeRegistry().GetRuntimeDescs())
	{
		if (!Runtime.mbSupportsOwnedDevice)
		{
			continue;
		}
		FArdaTestBackendScope Scope(false);
		if (!Scope.Init(Runtime.mRuntimeId.c_str(),
		        [](FArdaBackendConfiguration& C)
		        {
			        C.mbEnableValidation = false;
			        C.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
		        }))
		{
			continue;
		}
		++TestedBackends;
		auto& Device = Scope.mDevice;
		Device->TrimDescriptorCaches();
		const auto Baseline = Device->GetResourceLifetimeStats();

		// Transient resources + views + pipelines + descriptor heap reuse return to baseline.
		{
			auto TexDesc = MakeTextureDesc(8,
			    8,
			    EArdaRHIFormat::RGBA8UNorm,
			    EArdaRHITextureUsage::ShaderResource | EArdaRHITextureUsage::UnorderedAccess |
			        EArdaRHITextureUsage::RenderTarget);
			auto Texture = Device->CreateTexture(TexDesc);
			auto Buffer = Device->CreateBuffer(MakeBufferDesc(256,
			    EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::ShaderResource |
			        EArdaRHIBufferUsage::UnorderedAccess,
			    sizeof(uint32_t)));
			FArdaRHIStagingTextureDesc StagingDesc;
			StagingDesc.mTexture = TexDesc;
			StagingDesc.mTexture.mUsage = EArdaRHITextureUsage::ShaderResource;
			StagingDesc.mCpuAccess = EArdaRHICpuAccess::Read;
			auto Staging = Device->CreateStagingTexture(StagingDesc);
			auto Sampler = Device->CreateSampler({});
			ASSERT_TRUE(Texture && Buffer && Staging && Sampler);

			FArdaRHIResourceRef TexRes(Texture.mValue.Get()), BufRes(Buffer.mValue.Get()),
			    SampRes(Sampler.mValue.Get());
			ASSERT_TRUE(Device->CreateShaderResourceView(TexRes, {}) && Device->CreateUnorderedAccessView(TexRes, {}) &&
			    Device->CreateShaderResourceView(BufRes, {}) && Device->CreateUnorderedAccessView(BufRes, {}));

			FArdaRHIBindingLayoutDesc LayoutDesc;
			LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
			LayoutDesc.mItems = {{0, 1, EArdaRHIBindingType::TextureUAV},
			    {1, 1, EArdaRHIBindingType::StructuredBufferUAV},
			    {0, 1, EArdaRHIBindingType::Sampler}};
			auto Layout = Device->CreateBindingLayout(LayoutDesc);
			ASSERT_TRUE(Layout);
			FArdaRHIBindingSetDesc SetDesc;
			SetDesc.mLayout = Layout.mValue;
			SetDesc.mItems = {{0, 0, EArdaRHIBindingType::TextureUAV, TexRes, {}},
			    {1, 0, EArdaRHIBindingType::StructuredBufferUAV, BufRes, {}},
			    {0, 0, EArdaRHIBindingType::Sampler, SampRes, {}}};
			auto Set = Device->CreateBindingSet(SetDesc);
			ASSERT_TRUE(Set);

			auto VS = LoadShaderArtifact(*Device,
			    ARDA_BACKEND_TEST_SHADER_DIR,
			    Runtime.mRuntimeId.c_str(),
			    "ArdaPipelineStateTestVS",
			    "PipelineStateTestVS",
			    EArdaRHIShaderStage::Vertex);
			auto PS = LoadShaderArtifact(*Device,
			    ARDA_BACKEND_TEST_SHADER_DIR,
			    Runtime.mRuntimeId.c_str(),
			    "ArdaPipelineStateTestPS",
			    "PipelineStateTestPS",
			    EArdaRHIShaderStage::Pixel);
			auto CS = LoadShaderArtifact(*Device,
			    ARDA_BACKEND_TEST_SHADER_DIR,
			    Runtime.mRuntimeId.c_str(),
			    "ArdaShaderStructTest",
			    "ShaderStructTestCS",
			    EArdaRHIShaderStage::Compute);
			ASSERT_TRUE(VS && PS && CS);

			FArdaRHIVertexAttributeDesc Attr;
			Attr.mSemanticName = "POSITION";
			Attr.mFormat = EArdaRHIFormat::RG32Float;
			Attr.mElementStride = 8;
			auto InputLayout = Device->CreateInputLayout({Attr});
			ASSERT_TRUE(InputLayout);
			FArdaRHIGraphicsPipelineDesc GfxDesc;
			GfxDesc.mVertexShader = VS.mValue;
			GfxDesc.mPixelShader = PS.mValue;
			GfxDesc.mInputLayout = InputLayout.mValue;
			GfxDesc.mColorFormats.push_back(EArdaRHIFormat::RGBA8UNorm);
			GfxDesc.mDepthStencilState.mbDepthTest = GfxDesc.mDepthStencilState.mbDepthWrite = false;
			auto ComputeLayout = MakeSingleBindingLayout(*Device,
			    EArdaRHIShaderStage::Compute,
			    EArdaRHIBindingType::StructuredBufferUAV);
			ASSERT_TRUE(ComputeLayout);
			ASSERT_TRUE(Device->CreateGraphicsPipeline(GfxDesc));
			ASSERT_TRUE(MakeComputePipeline(*Device, CS.mValue, {ComputeLayout.mValue}));

			const auto During = Device->GetResourceLifetimeStats();
			EXPECT_GT(During.GetLiveResourceCount(EArdaRHIResourceType::BindingSet),
			    Baseline.GetLiveResourceCount(EArdaRHIResourceType::BindingSet));

			// Stress descriptor recycling beyond initial pool/heap chunk size.
			auto SampLayout =
			    MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::Compute, EArdaRHIBindingType::Sampler);
			ASSERT_TRUE(SampLayout);
			for (uint32_t I = 0; I < 8224u; ++I)
			{
				ASSERT_TRUE(MakeSingleBindingSet(*Device,
				    ComputeLayout.mValue,
				    EArdaRHIBindingType::StructuredBufferUAV,
				    Buffer.mValue.Get()));
			}
			for (uint32_t I = 0; I < 2080u; ++I)
			{
				ASSERT_TRUE(MakeSingleBindingSet(*Device,
				    SampLayout.mValue,
				    EArdaRHIBindingType::Sampler,
				    Sampler.mValue.Get()));
			}
		}

		// Blocking and async host/device buffer copies.
		{
			auto CopyBuf = Device->CreateBuffer(MakeBufferDesc(64, EArdaRHIBufferUsage::None));
			ASSERT_TRUE(CopyBuf);
			eastl::vector<uint8_t> Expected(64);
			for (size_t I = 0; I < Expected.size(); ++I)
			{
				Expected[I] = static_cast<uint8_t>(I * 13u + 7u);
			}
			eastl::vector<uint8_t> BlockingReadback;
			auto Cmd = Device->CreateCommandList(EArdaRHIQueueType::Graphics);
			ASSERT_TRUE(Cmd && Cmd.mValue->Open());
			ASSERT_TRUE(Cmd.mValue->CopyBufferHostToDevice(*CopyBuf.mValue, Expected.data(), Expected.size()));
			ASSERT_TRUE(Cmd.mValue->CopyBufferDeviceToHost(*CopyBuf.mValue, BlockingReadback));
			ASSERT_TRUE(Cmd.mValue->Close() && Device->ExecuteCommandList(Cmd.mValue));
			EXPECT_EQ(BlockingReadback, Expected);

			for (size_t I = 0; I < Expected.size(); ++I)
			{
				Expected[I] = static_cast<uint8_t>(I * 29u + 3u);
			}
			uint32_t Callbacks = 0;
			FArdaRHIStatus UploadStatus;
			FArdaRHIBufferReadbackResult AsyncReadback;
			std::thread::id UploadThread, ReadbackThread;
			const auto CallingThread = std::this_thread::get_id();
			auto AsyncCmd = Device->CreateCommandList(EArdaRHIQueueType::Graphics);
			ASSERT_TRUE(AsyncCmd && AsyncCmd.mValue->Open());
			ASSERT_TRUE(AsyncCmd.mValue->CopyBufferHostToDeviceAsync(*CopyBuf.mValue,
			    Expected.data(),
			    Expected.size(),
			    [&](FArdaRHIStatus S)
			    {
				    UploadStatus = eastl::move(S);
				    UploadThread = std::this_thread::get_id();
				    ++Callbacks;
			    }));
			ASSERT_TRUE(AsyncCmd.mValue->CopyBufferDeviceToHostAsync(*CopyBuf.mValue,
			    [&](FArdaRHIBufferReadbackResult R)
			    {
				    AsyncReadback = eastl::move(R);
				    ReadbackThread = std::this_thread::get_id();
				    ++Callbacks;
			    }));
			ASSERT_TRUE(AsyncCmd.mValue->Close());
			auto Sub = Device->ExecuteCommandList(AsyncCmd.mValue);
			ASSERT_TRUE(Sub);
			EXPECT_EQ(Callbacks, 0u);
			ASSERT_TRUE(Device->WaitForSubmission(Sub.mValue));
			EXPECT_EQ(Callbacks, 2u);
			EXPECT_TRUE(UploadStatus && AsyncReadback);
			EXPECT_EQ(AsyncReadback.mValue, Expected);
			EXPECT_EQ(UploadThread, CallingThread);
			EXPECT_EQ(ReadbackThread, CallingThread);
		}

		ASSERT_TRUE(Device->WaitForIdle());
		Device->RunGarbageCollection();
		Device->TrimDescriptorCaches();
		const auto After = Device->GetResourceLifetimeStats();
		for (size_t I = 0; I < static_cast<size_t>(EArdaRHIResourceType::Count); ++I)
		{
			EXPECT_EQ(After.mLiveResources[I], Baseline.mLiveResources[I]) << "Leaked RHI resource type " << I;
		}
		EXPECT_EQ(After.mResourceDescriptors, Baseline.mResourceDescriptors);
		EXPECT_EQ(After.mSamplerDescriptors, Baseline.mSamplerDescriptors);
		EXPECT_EQ(After.mDescriptorSets, Baseline.mDescriptorSets);
		EXPECT_EQ(After.mPendingSubmissions, Baseline.mPendingSubmissions);
	}
	EXPECT_GT(TestedBackends, 0u);
}

#if defined(ARDA_TEST_NATIVE_VULKAN)
TEST(ArdaBackend, VulkanStageLayoutMergingAndPerMipLayouts)
{
	FArdaTestBackendScope Scope;
	if (!Scope.Init("native-vulkan",
	        [](FArdaBackendConfiguration& C)
	        {
		        C.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
	        }))
	{
		return;
	}
	auto& Device = Scope.mDevice;
	Device->TrimDescriptorCaches();
	const auto Baseline = Device->GetResourceLifetimeStats();

	// Stage layout merging across shared register space 0.
	{
		auto VS = LoadShaderArtifact(*Device,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    "native-vulkan",
		    "ArdaBindingSpaceVS",
		    "BindingSpaceVS",
		    EArdaRHIShaderStage::Vertex);
		auto PS = LoadShaderArtifact(*Device,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    "native-vulkan",
		    "ArdaBindingSpacePS",
		    "BindingSpacePS",
		    EArdaRHIShaderStage::Pixel);
		auto VLayout =
		    MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::Vertex, EArdaRHIBindingType::ConstantBuffer);
		auto PLayout = MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::Pixel, EArdaRHIBindingType::TextureSRV);
		ASSERT_TRUE(VS && PS && VLayout && PLayout);

		auto ConstDesc = MakeBufferDesc(256, EArdaRHIBufferUsage::Constant);
		ConstDesc.mCpuAccess = EArdaRHICpuAccess::Write;
		ConstDesc.mInitialState = EArdaRHIResourceState::ConstantBuffer;
		ConstDesc.mbKeepInitialState = true;
		auto SrcDesc = MakeTextureDesc(1, 1, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::ShaderResource);
		SrcDesc.mInitialState = EArdaRHIResourceState::ShaderResource;
		SrcDesc.mbKeepInitialState = true;
		auto TgtDesc = MakeTextureDesc(1, 1, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::RenderTarget);
		TgtDesc.mInitialState = EArdaRHIResourceState::RenderTarget;
		TgtDesc.mbKeepInitialState = true;

		auto Constants = Device->CreateBuffer(ConstDesc);
		auto Source = Device->CreateTexture(SrcDesc);
		auto Target = Device->CreateTexture(TgtDesc);
		ASSERT_TRUE(Constants && Source && Target);
		FArdaRHIFramebufferDesc FbDesc;
		FbDesc.mColorAttachments.push_back({Target.mValue, {}});
		auto Fb = Device->CreateFramebuffer(FbDesc);
		auto VSet =
		    MakeSingleBindingSet(*Device, VLayout.mValue, EArdaRHIBindingType::ConstantBuffer, Constants.mValue.Get());
		auto PSet = MakeSingleBindingSet(*Device, PLayout.mValue, EArdaRHIBindingType::TextureSRV, Source.mValue.Get());
		ASSERT_TRUE(Fb && VSet && PSet);

		FArdaRHIGraphicsPipelineDesc PipeDesc;
		PipeDesc.mVertexShader = VS.mValue;
		PipeDesc.mPixelShader = PS.mValue;
		PipeDesc.mBindingLayouts = {VLayout.mValue, PLayout.mValue};
		PipeDesc.mColorFormats.push_back(EArdaRHIFormat::RGBA8UNorm);
		PipeDesc.mDepthStencilState.mbDepthTest = PipeDesc.mDepthStencilState.mbDepthWrite = false;
		auto Pipe = Device->CreateGraphicsPipeline(PipeDesc);
		ASSERT_TRUE(Pipe);

		auto Cmd = Device->CreateCommandList(EArdaRHIQueueType::Graphics);
		ASSERT_TRUE(Cmd && Cmd.mValue->Open());
		Cmd.mValue->SetAutomaticBarriers(false);
		ASSERT_TRUE(Cmd.mValue->BeginTrackingTextureState(*Source.mValue, {}, EArdaRHIResourceState::ShaderResource));
		ASSERT_TRUE(Cmd.mValue->SetTextureState(*Source.mValue, {}, EArdaRHIResourceState::ShaderResource));
		ASSERT_TRUE(Cmd.mValue->BeginTrackingTextureState(*Target.mValue, {}, EArdaRHIResourceState::RenderTarget));
		ASSERT_TRUE(Cmd.mValue->SetTextureState(*Target.mValue, {}, EArdaRHIResourceState::RenderTarget));
		ASSERT_TRUE(Cmd.mValue->ClearTexture(*Target.mValue, {}, {0.f, 0.f, 0.f, 1.f}));
		FArdaRHIGraphicsState State;
		State.mPipeline = Pipe.mValue;
		State.mFramebuffer = Fb.mValue;
		State.mBindings = {VSet.mValue, PSet.mValue};
		ASSERT_TRUE(Cmd.mValue->SetGraphicsState(State));
		Cmd.mValue->Draw({3});
		ASSERT_TRUE(Cmd.mValue->Close());
		EXPECT_GE(Device->GetResourceLifetimeStats().mDescriptorSets, Baseline.mDescriptorSets + 3u);
		ASSERT_TRUE(Device->ExecuteCommandList(Cmd.mValue) && Device->WaitForIdle());
	}
	Device->RunGarbageCollection();
	Device->TrimDescriptorCaches();
	EXPECT_EQ(Device->GetResourceLifetimeStats().mDescriptorSets, Baseline.mDescriptorSets);

	// Per-mip layout tracking across clear + compute.
	auto Shader = LoadShaderArtifact(*Device,
	    ARDA_BACKEND_TEST_SHADER_DIR,
	    "native-vulkan",
	    "ArdaVulkanLayoutTest",
	    "VulkanLayoutTestCS",
	    EArdaRHIShaderStage::Compute);
	auto Layout = MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::Compute, EArdaRHIBindingType::TextureUAV);
	auto TexDesc = MakeTextureDesc(4,
	    4,
	    EArdaRHIFormat::RGBA32Float,
	    EArdaRHITextureUsage::ShaderResource | EArdaRHITextureUsage::UnorderedAccess,
	    "Vulkan per-mip layout test",
	    2);
	TexDesc.mInitialState = EArdaRHIResourceState::Common;
	auto Texture = Device->CreateTexture(TexDesc);
	ASSERT_TRUE(Shader && Layout && Texture);
	FArdaRHIBindingSetDesc SetDesc;
	SetDesc.mLayout = Layout.mValue;
	FArdaRHIBindingItem Out{0, 0, EArdaRHIBindingType::TextureUAV, FArdaRHIResourceRef(Texture.mValue.Get()), {}};
	Out.mView.mTextureRange = {0, 1, 0, 1};
	SetDesc.mItems.push_back(eastl::move(Out));
	auto Set = Device->CreateBindingSet(SetDesc);
	auto Pipe = MakeComputePipeline(*Device, Shader.mValue, {Layout.mValue});
	ASSERT_TRUE(Set && Pipe);

	const FArdaRHITextureSubresourceRange Mip0{0, 1, 0, 1}, Mip1{1, 1, 0, 1};
	const auto MipStatus = SubmitAndWait(*Device,
	    [&](IArdaRHICommandList& Cmd)
	    {
		    Cmd.SetAutomaticBarriers(false);
		    EXPECT_TRUE(Cmd.BeginTrackingTextureState(*Texture.mValue, Mip0, EArdaRHIResourceState::Common));
		    EXPECT_TRUE(Cmd.SetTextureState(*Texture.mValue, Mip0, EArdaRHIResourceState::UnorderedAccess));
		    EXPECT_TRUE(Cmd.ClearTexture(*Texture.mValue, Mip0, {0.f, 0.f, 0.f, 0.f}));
		    FArdaRHIComputeState State;
		    State.mPipeline = Pipe.mValue;
		    State.mBindings = {Set.mValue};
		    EXPECT_TRUE(Cmd.SetComputeState(State));
		    Cmd.Dispatch(1, 1, 1);
		    EXPECT_TRUE(Cmd.SetTextureState(*Texture.mValue, Mip0, EArdaRHIResourceState::ShaderResource));
		    EXPECT_TRUE(Cmd.BeginTrackingTextureState(*Texture.mValue, Mip1, EArdaRHIResourceState::Common));
		    return Cmd.SetTextureState(*Texture.mValue, Mip1, EArdaRHIResourceState::ShaderResource);
	    });
	ASSERT_TRUE(MipStatus) << MipStatus.mMessage.c_str();
}
#endif

#if defined(_WIN32) && defined(ARDA_TEST_NATIVE_D3D12)
TEST(ArdaBackend, InitializesD3D12Device)
{
	VerifyDeviceInitialization("native-d3d12");
}
#endif

TEST(ArdaBackend, InitializesVulkanDevice)
{
#if !defined(ARDA_TEST_NATIVE_VULKAN)
	GTEST_SKIP() << "The native Vulkan backend is disabled in this build.";
#else
	VerifyDeviceInitialization("native-vulkan");
#endif
}

TEST(ArdaBackend, GraphicsRuntimeRegistryDynamicLoadingAndValidation)
{
	FArdaGraphicsRuntimeRegistry Registry;
	const uint64_t InitialEpoch = Registry.GetMutationEpoch();

	// Reject malformed descriptors and mismatched ABI / RHI interface versions.
	EXPECT_EQ(Registry.RegisterRuntimeExtension(nullptr).mCode, EArdaRHIResult::InvalidArgument);

	FArdaGraphicsRuntimeExtensionDescriptorV1 BadAbi;
	BadAbi.mAbiVersion = 999u;
	BadAbi.mExtensionId = "test.bad.abi";
	EXPECT_EQ(Registry.RegisterRuntimeExtension(&BadAbi).mCode, EArdaRHIResult::Unsupported);

	FArdaGraphicsRuntimeExtensionDescriptorV1 BadRhi;
	BadRhi.mRhiInterfaceVersion = 1u;
	BadRhi.mExtensionId = "test.bad.rhi";
	EXPECT_EQ(Registry.RegisterRuntimeExtension(&BadRhi).mCode, EArdaRHIResult::Unsupported);

	FArdaGraphicsRuntimeExtensionDescriptorV1 NoFactory;
	NoFactory.mExtensionId = "test.no.factory";
	EXPECT_EQ(Registry.RegisterRuntimeExtension(&NoFactory).mCode, EArdaRHIResult::InvalidArgument);

	// Register a valid descriptor in-process and verify epoch + unload lifecycle.
	FArdaGraphicsRuntimeExtensionDescriptorV1 GoodExt;
	GoodExt.mExtensionId = "test.graphics.descriptor";
	GoodExt.mExtensionVersion = "1.0.0";
	GoodExt.mCreateRuntimes = [](const FArdaGraphicsRuntimeHostApiV1*,
	                              void*,
	                              eastl::vector<eastl::shared_ptr<IArdaGraphicsRuntimeExtension>>& OutRuntimes)
	{
		OutRuntimes.push_back(eastl::make_shared<FArdaTestGraphicsRuntime>("test-descriptor-runtime"));
		return FArdaRHIStatus::Success();
	};
	ASSERT_TRUE(Registry.RegisterRuntimeExtension(&GoodExt));
	EXPECT_GT(Registry.GetMutationEpoch(), InitialEpoch);
	EXPECT_EQ(Registry.GetRuntimeExtensionId("test-descriptor-runtime"), "test.graphics.descriptor");
	EXPECT_EQ(Registry.UnregisterRuntime("test-descriptor-runtime").mCode, EArdaRHIResult::InvalidState);
	EXPECT_EQ(Registry.RegisterRuntimeExtension(&GoodExt).mCode, EArdaRHIResult::InvalidArgument);
	ASSERT_TRUE(Registry.UnloadRuntimeExtension("test.graphics.descriptor"));
	EXPECT_EQ(Registry.FindRuntime("test-descriptor-runtime"), nullptr);

	// Dynamically discover and load built-in graphics extension shared libraries into an isolated registry.
	const auto ProcessExtensions = GetArdaGraphicsRuntimeRegistry().GetLoadedExtensionIds();
	const auto ProcessRuntimes = GetArdaGraphicsRuntimeRegistry().GetRuntimeIds();
#if defined(ARDA_TEST_NATIVE_VULKAN)
	EXPECT_NE(eastl::find(ProcessExtensions.begin(), ProcessExtensions.end(), eastl::string("arda.graphics.vulkan")),
	    ProcessExtensions.end());
	EXPECT_NE(eastl::find(ProcessRuntimes.begin(), ProcessRuntimes.end(), eastl::string(ArdaGraphicsRuntimeVulkanId)),
	    ProcessRuntimes.end());
#endif
#if defined(_WIN32) && defined(ARDA_TEST_NATIVE_D3D12)
	EXPECT_NE(eastl::find(ProcessExtensions.begin(), ProcessExtensions.end(), eastl::string("arda.graphics.d3d12")),
	    ProcessExtensions.end());
	EXPECT_NE(eastl::find(ProcessRuntimes.begin(), ProcessRuntimes.end(), eastl::string(ArdaGraphicsRuntimeD3D12Id)),
	    ProcessRuntimes.end());
#endif
}

TEST(ArdaBackend, UnimplementedGraphicsRuntimeDefaultsReturnUnsupported)
{
	struct FArdaMinimalObject final : IArdaProviderObject
	{
		const void* GetIdentity() const noexcept override
		{
			return this;
		}
	};

	class FArdaMinimalCommandList final : public IArdaGraphicsRuntimeCommandList
	{
	public:
		bool IsOpen() const noexcept override
		{
			return mbOpen;
		}

		FArdaRHIStatus Open() override
		{
			mbOpen = true;
			return {};
		}

		FArdaRHIStatus Close() override
		{
			mbOpen = false;
			return {};
		}

		FArdaRHIStatus Reset() override
		{
			mbOpen = false;
			return {};
		}

		FArdaRHIStatus SetComputeState(const FArdaProviderComputeState&) override
		{
			return {};
		}

	private:
		bool mbOpen = false;
	};

	class FArdaMinimalDevice final : public IArdaGraphicsRuntimeDevice
	{
	public:
		FArdaMinimalDevice()
		{
			mCapabilities.mLimits.mMaxComputeWorkGroupCount[0] = 65535;
			mCapabilities.mLimits.mMaxComputeWorkGroupCount[1] = 65535;
			mCapabilities.mLimits.mMaxComputeWorkGroupCount[2] = 65535;
		}

		const FArdaRHICapabilities& GetCapabilities() const noexcept override
		{
			return mCapabilities;
		}

		FArdaProviderObjectResult CreateShader(const FArdaRHIShaderDesc&) override
		{
			return {eastl::make_shared<FArdaMinimalObject>(), {}};
		}

		FArdaProviderObjectResult CreateBindingLayout(const FArdaRHIBindingLayoutDesc&) override
		{
			return {eastl::make_shared<FArdaMinimalObject>(), {}};
		}

		FArdaProviderObjectResult CreateBindingSet(const FArdaRHIBindingSetDesc&,
		    const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderBinding>&) override
		{
			return {eastl::make_shared<FArdaMinimalObject>(), {}};
		}

		FArdaProviderObjectResult CreateComputePipeline(const FArdaProviderComputePipelineCreateInfo&) override
		{
			return {eastl::make_shared<FArdaMinimalObject>(), {}};
		}

		TArdaRHIResult<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>> CreateCommandList(EArdaRHIQueueType,
		    bool) override
		{
			return {eastl::make_unique<FArdaMinimalCommandList>(), {}};
		}

		FArdaRHIStatus WaitForIdle() override
		{
			return {};
		}

	private:
		FArdaRHICapabilities mCapabilities;
	};

	class FArdaMinimalContext final : public IArdaGraphicsRuntimeDeviceContext
	{
	};

	class FArdaMinimalRuntime final : public IArdaGraphicsRuntimeExtension
	{
	public:
		FArdaMinimalRuntime()
		{
			mDesc.mRuntimeId = "test-minimal-unimplemented";
			mDesc.mDisplayName = "Minimal Unimplemented Test Runtime";
			mDesc.mShaderBinaryFormat = EArdaShaderBinaryFormat::BackendDefined;
			mDesc.mShaderArtifactExtension = ".minbin";
			mDesc.mbSupportsOwnedDevice = true;
		}

		const FArdaGraphicsRuntimeDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		FArdaGraphicsRuntimeDeviceCreateResult CreateDevice(const FArdaBackendConfiguration&,
		    const FArdaAdapterId&,
		    IArdaWindowSurface*,
		    const IArdaExternalDeviceProvider*) override
		{
			FArdaAdapterInfo Adapter;
			Adapter.mId = {mDesc.mRuntimeId, "minimal-0"};
			Adapter.mName = "Minimal Unimplemented Adapter";
			return {EArdaInitializeResult::Success,
			    eastl::move(Adapter),
			    eastl::make_unique<FArdaMinimalContext>(),
			    eastl::make_shared<FArdaMinimalDevice>(),
			    {}};
		}

	private:
		FArdaGraphicsRuntimeDesc mDesc;
	};

	ShutdownBackend();
	const auto OriginalCfg = GetBackendConfiguration();
	auto& Registry = GetArdaGraphicsRuntimeRegistry();
	auto Minimal = eastl::make_shared<FArdaMinimalRuntime>();
	ASSERT_TRUE(Registry.RegisterRuntime(Minimal));

	struct FArdaCleanupGuard
	{
		FArdaBackendConfiguration mOriginal;
		~FArdaCleanupGuard()
		{
			ShutdownBackend();
			(void)GetArdaGraphicsRuntimeRegistry().UnregisterRuntime("test-minimal-unimplemented");
			(void)ConfigureBackend(mOriginal);
		}
	} Guard{OriginalCfg};

	// EnumerateAdapters defaults to Unimplemented -> Unsupported.
	EXPECT_EQ(EnumerateAdapters("test-minimal-unimplemented").mStatus.mCode, EArdaRHIResult::Unsupported);

	FArdaBackendConfiguration Config;
	Config.mBackendName = "test-minimal-unimplemented";
	Config.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
	Config.mPipelineCacheDirectory.clear();
	ASSERT_TRUE(ConfigureBackend(Config)) << GetBackendError().c_str();
	ASSERT_TRUE(InitializeBackend()) << GetBackendError().c_str();

	const auto Device = GetDevice();
	ASSERT_TRUE(Device);

	// Unimplemented device operations cleanly report EArdaRHIResult::Unsupported.
	FArdaRHIBufferDesc BufDesc;
	BufDesc.mByteSize = 64;
	BufDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
	const auto Buf = Device->CreateBuffer(BufDesc);
	EXPECT_EQ(Buf.mStatus.mCode, EArdaRHIResult::Unsupported);
	EXPECT_NE(Buf.mStatus.mMessage.find("unimplemented"), eastl::string::npos);

	FArdaRHITextureDesc TexDesc;
	TexDesc.mWidth = 4;
	TexDesc.mHeight = 4;
	TexDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
	TexDesc.mUsage = EArdaRHITextureUsage::ShaderResource;
	EXPECT_EQ(Device->CreateTexture(TexDesc).mStatus.mCode, EArdaRHIResult::Unsupported);
	EXPECT_EQ(Device->CreateSampler(FArdaRHISamplerDesc{}).mStatus.mCode, EArdaRHIResult::Unsupported);
	EXPECT_EQ(Device->CreateEventQuery().mStatus.mCode, EArdaRHIResult::Unsupported);
	EXPECT_EQ(Device->CreateTimerQuery().mStatus.mCode, EArdaRHIResult::Unsupported);
	EXPECT_EQ(Device->CreateGpuFence().mStatus.mCode, EArdaRHIResult::Unsupported);

	// Unimplemented void-signature command list calls (Dispatch, SetPushConstants) latch Unsupported on Close().
	const uint8_t DummyCode[4] = {1, 2, 3, 4};
	FArdaRHIShaderDesc ShaderDesc;
	ShaderDesc.mStage = EArdaRHIShaderStage::Compute;
	ShaderDesc.mBytecode = DummyCode;
	ShaderDesc.mBytecodeSize = sizeof(DummyCode);
	ShaderDesc.mEntryPoint = "Main";
	auto Shader = Device->CreateShader(ShaderDesc);
	ASSERT_TRUE(Shader);

	FArdaRHIBindingLayoutDesc LayoutDesc;
	LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
	FArdaRHIBindingLayoutItem PushItem;
	PushItem.mType = EArdaRHIBindingType::PushConstants;
	PushItem.mArraySize = 16;
	LayoutDesc.mItems.push_back(PushItem);
	auto Layout = Device->CreateBindingLayout(LayoutDesc);
	ASSERT_TRUE(Layout);

	FArdaRHIComputePipelineDesc PipeDesc;
	PipeDesc.mComputeShader = Shader.mValue;
	PipeDesc.mBindingLayouts.push_back(Layout.mValue);
	auto Pipe = Device->CreateComputePipeline(PipeDesc);
	ASSERT_TRUE(Pipe);

	auto Cmd = Device->CreateCommandList(EArdaRHIQueueType::Graphics);
	ASSERT_TRUE(Cmd);
	ASSERT_TRUE(Cmd.mValue->Open());
	FArdaRHIComputeState ComputeState;
	ComputeState.mPipeline = Pipe.mValue;
	ASSERT_TRUE(Cmd.mValue->SetComputeState(ComputeState));
	Cmd.mValue->Dispatch(1, 1, 1);
	const auto CloseDispatchStatus = Cmd.mValue->Close();
	EXPECT_EQ(CloseDispatchStatus.mCode, EArdaRHIResult::Unsupported);
	EXPECT_NE(CloseDispatchStatus.mMessage.find("unimplemented"), eastl::string::npos);

	ASSERT_TRUE(Cmd.mValue->Reset());
	ASSERT_TRUE(Cmd.mValue->SetComputeState(ComputeState));
	const uint32_t PushData[4] = {1, 2, 3, 4};
	Cmd.mValue->SetPushConstants(PushData, sizeof(PushData));
	const auto ClosePushStatus = Cmd.mValue->Close();
	EXPECT_EQ(ClosePushStatus.mCode, EArdaRHIResult::Unsupported);
	EXPECT_NE(ClosePushStatus.mMessage.find("unimplemented"), eastl::string::npos);
}

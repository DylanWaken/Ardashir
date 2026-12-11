#include "ArdaTestBackend.h"
#include "ArdaTestFakes.h"
#include "ArdaTestRhiHelpers.h"
#include "RHI/Pipelines/ArdaPipelineStateCache.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

namespace
{
	using namespace arda;
	using namespace arda::test_helpers;

	FArdaRHIStatus CreatePersistentTestPipelines(const char* BackendName,
	    uint64_t& OutComputeKey,
	    uint64_t& OutGraphicsKey,
	    uint64_t* OutMeshletKey = nullptr)
	{
		auto Device = GetDevice();
		auto ComputeShader = LoadShaderArtifact(*Device,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    BackendName,
		    "ArdaShaderStructTest",
		    "ShaderStructTestCS",
		    EArdaRHIShaderStage::Compute);
		if (!ComputeShader)
		{
			return ComputeShader.mStatus;
		}
		auto Layout =
		    MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::Compute, EArdaRHIBindingType::StructuredBufferUAV);
		if (!Layout)
		{
			return Layout.mStatus;
		}
		FArdaComputePipelineStateInitializer ComputeInit;
		ComputeInit.mDesc.mComputeShader = ComputeShader.mValue;
		ComputeInit.mDesc.mBindingLayouts.push_back(Layout.mValue);
		FArdaPipelineStateCache Cache(Device);
		FArdaRHIComputePipelineRef ComputePipeline;
		if (auto Status = Cache.GetOrCreateCompute(ComputeInit, ComputePipeline); !Status)
		{
			return Status;
		}
		OutComputeKey = ComputePipeline->GetDesc().mPersistentCacheKey;

		auto VS = LoadShaderArtifact(*Device,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    BackendName,
		    "ArdaPipelineStateTestVS",
		    "PipelineStateTestVS",
		    EArdaRHIShaderStage::Vertex);
		auto PS = LoadShaderArtifact(*Device,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    BackendName,
		    "ArdaPipelineStateTestPS",
		    "PipelineStateTestPS",
		    EArdaRHIShaderStage::Pixel);
		if (!VS || !PS)
		{
			return !VS ? VS.mStatus : PS.mStatus;
		}
		FArdaGraphicsPipelineStateInitializer GraphicsInit;
		GraphicsInit.mDesc.mVertexShader = VS.mValue;
		GraphicsInit.mDesc.mPixelShader = PS.mValue;
		GraphicsInit.mDesc.mColorFormats.push_back(EArdaRHIFormat::RGBA8UNorm);
		GraphicsInit.mDesc.mSampleCount = 1;
		GraphicsInit.mDesc.mDepthStencilState.mbDepthTest = false;
		GraphicsInit.mDesc.mDepthStencilState.mbDepthWrite = false;
		FArdaRHIGraphicsPipelineRef GraphicsPipeline;
		if (auto Status = Cache.GetOrCreateGraphics(GraphicsInit, {}, GraphicsPipeline); !Status)
		{
			return Status;
		}
		OutGraphicsKey = GraphicsPipeline->GetDesc().mPersistentCacheKey;

		if (OutMeshletKey)
		{
			*OutMeshletKey = 0;
			if (Device->GetFeatures()->Supports("shader.mesh"))
			{
				auto MS = LoadShaderArtifact(*Device,
				    ARDA_BACKEND_TEST_SHADER_DIR,
				    BackendName,
				    "ArdaMeshPipelineTestMS",
				    "MeshPipelineTestMS",
				    EArdaRHIShaderStage::Mesh);
				auto MPS = LoadShaderArtifact(*Device,
				    ARDA_BACKEND_TEST_SHADER_DIR,
				    BackendName,
				    "ArdaMeshPipelineTestPS",
				    "MeshPipelineTestPS",
				    EArdaRHIShaderStage::Pixel);
				if (!MS || !MPS)
				{
					return !MS ? MS.mStatus : MPS.mStatus;
				}
				FArdaMeshletPipelineStateInitializer MeshInit;
				MeshInit.mDesc.mMeshShader = MS.mValue;
				MeshInit.mDesc.mPixelShader = MPS.mValue;
				MeshInit.mDesc.mColorFormats.push_back(EArdaRHIFormat::RGBA8UNorm);
				MeshInit.mDesc.mSampleCount = 1;
				MeshInit.mDesc.mRasterState.mCullMode = EArdaRHICullMode::None;
				MeshInit.mDesc.mDepthStencilState.mbDepthTest = false;
				MeshInit.mDesc.mDepthStencilState.mbDepthWrite = false;
				FArdaRHIMeshletPipelineRef MeshPipeline;
				if (auto Status = Cache.GetOrCreateMeshlet(MeshInit, {}, MeshPipeline); !Status)
				{
					return Status;
				}
				*OutMeshletKey = MeshPipeline->GetDesc().mPersistentCacheKey;
			}
		}
		return {};
	}

	void VerifyPersistentPipelineCache(const char* BackendName, bool bTestD3D12CorruptAndStale)
	{
		ShutdownBackend();
		FArdaTempTestDir TempDir("arda-pso-cache");
		FArdaCapturingDiagnosticCallback Diagnostics;
		FArdaBackendConfiguration Config = MakeArdaTestBackendConfiguration();
		Config.mBackendName = BackendName;
		Config.mbEnableValidation = false;
		Config.mPipelineCacheDirectory = TempDir.mPath;
		Config.mMessageCallback = &Diagnostics;

		ASSERT_TRUE(ConfigureBackend(Config));
		if (!InitializeBackend())
		{
			GTEST_SKIP() << GetBackendError().c_str();
		}
		if (!GetDevice()->GetFeatures()->Supports("pipeline.cache-persistence"))
		{
			ShutdownBackend();
			GTEST_SKIP() << "The selected backend does not expose native pipeline-cache persistence.";
		}
		FArdaRHIDeviceRef RetainedFirstDevice = GetDevice();
		uint64_t Compute0 = 0, Graphics0 = 0, Meshlet0 = 0;
		const auto Status0 = CreatePersistentTestPipelines(BackendName, Compute0, Graphics0, &Meshlet0);
		ASSERT_TRUE(Status0) << Status0.mMessage.c_str();
		EXPECT_NE(Compute0, 0u);
		EXPECT_NE(Graphics0, 0u);
		ShutdownBackend();

		const auto CacheFile = TempDir.mPath / (std::string(BackendName) + ".pso-cache");
		ASSERT_TRUE(std::filesystem::is_regular_file(CacheFile));
		EXPECT_GT(std::filesystem::file_size(CacheFile), 24u);

		Diagnostics.Clear();
		ASSERT_TRUE(ConfigureBackend(Config));
		ARDA_REQUIRE_BACKEND() << GetBackendError().c_str();
		uint64_t Compute1 = 0, Graphics1 = 0, Meshlet1 = 0;
		const auto Status1 = CreatePersistentTestPipelines(BackendName, Compute1, Graphics1, &Meshlet1);
		EXPECT_TRUE(Status1) << Status1.mMessage.c_str();
		EXPECT_EQ(Compute1, Compute0);
		EXPECT_EQ(Graphics1, Graphics0);
		EXPECT_EQ(Meshlet1, Meshlet0);
		if (bTestD3D12CorruptAndStale)
		{
			EXPECT_TRUE(Diagnostics.Contains("LoadComputePipeline accepted"));
			EXPECT_TRUE(Diagnostics.Contains("LoadGraphicsPipeline accepted"));
			if (Meshlet0 != 0)
			{
				EXPECT_TRUE(Diagnostics.Contains("cached D3D12 meshlet PSO"));
			}
		}
		else
		{
			EXPECT_TRUE(Diagnostics.Contains("Vulkan persistent pipeline cache data was accepted"));
		}
		ShutdownBackend();

		if (bTestD3D12CorruptAndStale)
		{
			// Destroying the older retained device must not overwrite a newer cache file.
			const std::string NewerContents = "newer pipeline cache generation";
			{
				std::ofstream Newer(CacheFile, std::ios::binary | std::ios::trunc);
				Newer.write(NewerContents.data(), NewerContents.size());
				ASSERT_TRUE(Newer);
			}
			RetainedFirstDevice = nullptr;
			{
				std::ifstream Verify(CacheFile, std::ios::binary);
				EXPECT_EQ(std::string(std::istreambuf_iterator<char>(Verify), {}), NewerContents);
			}
			// Non-zero reserved header and corrupt payload both fall back cleanly.
			{
				std::fstream InvalidHeader(CacheFile, std::ios::binary | std::ios::in | std::ios::out);
				constexpr uint32_t NonZero = 1;
				InvalidHeader.seekp(12);
				InvalidHeader.write(reinterpret_cast<const char*>(&NonZero), sizeof(NonZero));
			}
			for (const bool bOverwriteCorrupt : {false, true})
			{
				if (bOverwriteCorrupt)
				{
					std::ofstream Corrupt(CacheFile, std::ios::binary | std::ios::trunc);
					Corrupt << "not a pipeline cache";
				}
				ASSERT_TRUE(ConfigureBackend(Config));
				ARDA_REQUIRE_BACKEND() << GetBackendError().c_str();
				uint64_t Ck = 0, Gk = 0;
				EXPECT_TRUE(CreatePersistentTestPipelines(BackendName, Ck, Gk));
				if (bOverwriteCorrupt)
				{
					EXPECT_EQ(Ck, Compute0);
					EXPECT_EQ(Gk, Graphics0);
				}
				ShutdownBackend();
			}
		}
		RetainedFirstDevice = nullptr;
		static_cast<void>(ConfigureBackend(MakeArdaTestBackendConfiguration()));
	}

	bool InitDefaultNoValidationScope(FArdaTestBackendScope& Scope)
	{
		return Scope.Init(nullptr,
		    [](FArdaBackendConfiguration& C)
		    {
			    C.mbEnableValidation = false;
		    });
	}
}

TEST(ArdaPipelineStateCache, DescriptorIdentityIgnoresNonSemanticMetadata)
{
	FArdaRHIComputePipelineDesc ComputeA, ComputeB;
	ComputeA.mPersistentCacheKey = 1;
	ComputeB.mPersistentCacheKey = 2;
	EXPECT_EQ(ComputeA, ComputeB);
	EXPECT_EQ(HashValue(ComputeA), HashValue(ComputeB));

	FArdaRHIGraphicsPipelineDesc GraphicsA, GraphicsB;
	GraphicsA.mPersistentCacheKey = 3;
	GraphicsB.mPersistentCacheKey = 4;
	EXPECT_EQ(GraphicsA, GraphicsB);
	EXPECT_EQ(HashValue(GraphicsA), HashValue(GraphicsB));

	FArdaRHIMeshletPipelineDesc MeshletA, MeshletB;
	MeshletA.mPersistentCacheKey = 5;
	MeshletB.mPersistentCacheKey = 6;
	EXPECT_EQ(MeshletA, MeshletB);
	EXPECT_EQ(HashValue(MeshletA), HashValue(MeshletB));

	FArdaRHIWorkGraphPipelineDesc WgA;
	WgA.mProgramName = "Program";
	WgA.mEntryPoint = "Entry";
	WgA.mMaxInputRecords = 8;
	WgA.mPersistentCacheKey = 11;
	WgA.mDebugName = "First";
	auto WgB = WgA;
	WgB.mPersistentCacheKey = 22;
	WgB.mDebugName = "Second";
	EXPECT_EQ(WgA, WgB);
	EXPECT_EQ(HashValue(WgA), HashValue(WgB));
	WgB.mMaxInputRecords = 9;
	EXPECT_FALSE(WgA == WgB);
	EXPECT_NE(HashValue(WgA), HashValue(WgB));
}

#if defined(_WIN32)
TEST(ArdaPipelineStateCache, PersistsReloadsAndRejectsCorruptD3D12Blobs)
{
	VerifyPersistentPipelineCache("native-d3d12", true);
}
#endif

TEST(ArdaPipelineStateCache, PersistsAndReloadsVulkanBlobsWhenAvailable)
{
#if !defined(ARDA_TEST_NATIVE_VULKAN)
	GTEST_SKIP() << "The native Vulkan backend is disabled in this build.";
#else
	VerifyPersistentPipelineCache("native-vulkan", false);
#endif
}

TEST(ArdaPipelineStateCache, ComputeCachingLruConcurrencyAndDiagnostics)
{
	FArdaTestBackendScope Scope(false);
	if (!InitDefaultNoValidationScope(Scope))
	{
		return;
	}
	auto& Device = Scope.mDevice;
	const char* BackendName = GetBackendConfiguration().mBackendName.c_str();
	auto Layout =
	    MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::Compute, EArdaRHIBindingType::StructuredBufferUAV);
	ASSERT_TRUE(Layout);

	FArdaComputePipelineStateInitializer Inits[3];
	for (auto& Init : Inits)
	{
		auto Shader = LoadShaderArtifact(*Device,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    BackendName,
		    "ArdaShaderStructTest",
		    "ShaderStructTestCS",
		    EArdaRHIShaderStage::Compute);
		ASSERT_TRUE(Shader);
		Init.mDesc.mComputeShader = Shader.mValue;
		Init.mDesc.mBindingLayouts.push_back(Layout.mValue);
	}
	Inits[0].mDesc.mDebugName = "Compute A";

	// Direct creation bypasses outer cache.
	auto Direct0 = Device->CreateComputePipeline(Inits[0].mDesc);
	auto Direct1 = Device->CreateComputePipeline(Inits[0].mDesc);
	ASSERT_TRUE(Direct0 && Direct1);
	EXPECT_NE(Direct0.mValue.Get(), Direct1.mValue.Get());
	EXPECT_EQ(Device->GetDescriptorCacheStats().mComputePipelines, 0u);

	FArdaPipelineStateCacheConfiguration Config;
	Config.mMaxComputeEntries = 2;
	Config.mMaxGraphicsEntries = 2;
	FArdaPipelineStateCache Cache(Device, Config);
	ASSERT_TRUE(Cache.PrecacheCompute(Inits[0]));
	EXPECT_EQ(Cache.GetStats().mMisses, 1u);

	FArdaRHIComputePipelineRef First, RelabeledPipe;
	ASSERT_TRUE(Cache.GetOrCreateCompute(Inits[0], First));
	ASSERT_TRUE(First);
	EXPECT_EQ(Cache.GetStats().mHits, 1u);
	auto Relabeled = Inits[0];
	Relabeled.mDesc.mDebugName = "Diagnostic label only";
	ASSERT_TRUE(Cache.GetOrCreateCompute(Relabeled, RelabeledPipe));
	EXPECT_EQ(RelabeledPipe.Get(), First.Get());

	// Bind via cache helper; reject missing binding sets.
	auto Cmd = Device->CreateCommandList(EArdaRHIQueueType::Compute);
	ASSERT_TRUE(Cmd && Cmd.mValue->Open());
	EXPECT_EQ(Cache.SetComputePipelineState(*Cmd.mValue, Relabeled, {}).mCode, EArdaRHIResult::InvalidArgument);
	auto Output = Device->CreateBuffer(MakeBufferDesc(sizeof(uint32_t),
	    EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess,
	    sizeof(uint32_t)));
	ASSERT_TRUE(Output);
	auto Set =
	    MakeSingleBindingSet(*Device, Layout.mValue, EArdaRHIBindingType::StructuredBufferUAV, Output.mValue.Get());
	ASSERT_TRUE(Set);
	FArdaRHIComputeState State;
	State.mBindings = {Set.mValue};
	EXPECT_TRUE(Cache.SetComputePipelineState(*Cmd.mValue, Relabeled, State));
	EXPECT_TRUE(Cmd.mValue->Close());

	// Deterministic LRU keeps recently hit A while evicting B when C arrives.
	FArdaRHIComputePipelineRef B, C, AHit, BRecreated;
	ASSERT_TRUE(Cache.GetOrCreateCompute(Inits[1], B));
	ASSERT_TRUE(Cache.GetOrCreateCompute(Inits[0], AHit));
	EXPECT_EQ(AHit.Get(), First.Get());
	ASSERT_TRUE(Cache.GetOrCreateCompute(Inits[2], C));
	EXPECT_EQ(Cache.GetStats().mComputeEntries, 2u);
	ASSERT_TRUE(Cache.GetOrCreateCompute(Inits[0], AHit));
	EXPECT_EQ(AHit.Get(), First.Get());
	ASSERT_TRUE(Cache.GetOrCreateCompute(Inits[1], BRecreated));
	EXPECT_NE(BRecreated.Get(), B.Get());
	ASSERT_NE(First->GetDesc().mPersistentCacheKey, 0u);
	EXPECT_EQ(First->GetDesc().mPersistentCacheKey, BRecreated->GetDesc().mPersistentCacheKey);

	// Layout changes alter persistent cache key.
	FArdaRHIBindingLayoutDesc ChangedLayoutDesc;
	ChangedLayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
	ChangedLayoutDesc.mItems = {{0, 1, EArdaRHIBindingType::StructuredBufferUAV},
	    {1, 1, EArdaRHIBindingType::StructuredBufferUAV}};
	auto ChangedLayout = Device->CreateBindingLayout(ChangedLayoutDesc);
	ASSERT_TRUE(ChangedLayout);
	auto Changed = Inits[0];
	Changed.mDesc.mBindingLayouts[0] = ChangedLayout.mValue;
	FArdaRHIComputePipelineRef ChangedPipe;
	ASSERT_TRUE(Cache.GetOrCreateCompute(Changed, ChangedPipe));
	EXPECT_NE(First->GetDesc().mPersistentCacheKey, ChangedPipe->GetDesc().mPersistentCacheKey);

	// Trim, Clear, wrong-device, and failure diagnostics.
	Cache.Trim(1, 1);
	EXPECT_EQ(Cache.GetStats().mComputeEntries, 1u);
	Cache.Clear();
	EXPECT_EQ(Cache.GetStats().mComputeEntries, 0u);
	EXPECT_EQ(Cache.PrecacheCompute(Inits[0], reinterpret_cast<const IArdaRHIDevice*>(uintptr_t{1})).mCode,
	    EArdaRHIResult::WrongDevice);
	FArdaComputePipelineStateInitializer Invalid;
	Invalid.mDesc.mDebugName = "Invalid compute";
	EXPECT_FALSE(Cache.PrecacheCompute(Invalid));
	EXPECT_EQ(Cache.GetStats().mCreateFailures, 1u);
	ASSERT_FALSE(Cache.GetDiagnostics().empty());
	EXPECT_EQ(Cache.GetDiagnostics().back().mCode, EArdaRHIResult::InvalidArgument);

	// Concurrent same-key lookup creates exactly one outer entry.
	FArdaPipelineStateCache ConcurrentCache(Device);
	constexpr size_t ThreadCount = 8;
	std::atomic<size_t> Ready{0};
	std::atomic<bool> Go{false};
	std::vector<FArdaRHIComputePipelineRef> Pipelines(ThreadCount);
	std::vector<FArdaRHIStatus> Statuses(ThreadCount);
	std::vector<std::thread> Threads;
	for (size_t I = 0; I < ThreadCount; ++I)
	{
		Threads.emplace_back(
		    [&, I]
		    {
			    Ready.fetch_add(1, std::memory_order_release);
			    while (!Go.load(std::memory_order_acquire))
			    {
				    std::this_thread::yield();
			    }
			    Statuses[I] = ConcurrentCache.GetOrCreateCompute(Inits[0], Pipelines[I]);
		    });
	}
	while (Ready.load(std::memory_order_acquire) != ThreadCount)
	{
		std::this_thread::yield();
	}
	Go.store(true, std::memory_order_release);
	for (auto& T : Threads)
	{
		T.join();
	}
	for (size_t I = 0; I < ThreadCount; ++I)
	{
		EXPECT_TRUE(Statuses[I]);
		ASSERT_TRUE(Pipelines[I]);
		EXPECT_EQ(Pipelines[I].Get(), Pipelines[0].Get());
	}
	const auto Stats = ConcurrentCache.GetStats();
	EXPECT_EQ(Stats.mMisses, 1u);
	EXPECT_EQ(Stats.mHits, ThreadCount - 1);
	EXPECT_LE(Stats.mWaits, Stats.mHits);
	EXPECT_EQ(Stats.mInFlight, 0u);
	EXPECT_EQ(Stats.mComputeEntries, 1u);
}

TEST(ArdaPipelineStateCache, GraphicsMeshletRayTracingAndWorkGraphCaching)
{
	FArdaTestBackendScope Scope(false);
	if (!InitDefaultNoValidationScope(Scope))
	{
		return;
	}
	auto& Device = Scope.mDevice;
	const char* BackendName = GetBackendConfiguration().mBackendName.c_str();

	// Graphics format derivation, binding, and mismatch rejection.
	auto VS = LoadShaderArtifact(*Device,
	    ARDA_BACKEND_TEST_SHADER_DIR,
	    BackendName,
	    "ArdaPipelineStateTestVS",
	    "PipelineStateTestVS",
	    EArdaRHIShaderStage::Vertex);
	auto PS = LoadShaderArtifact(*Device,
	    ARDA_BACKEND_TEST_SHADER_DIR,
	    BackendName,
	    "ArdaPipelineStateTestPS",
	    "PipelineStateTestPS",
	    EArdaRHIShaderStage::Pixel);
	ASSERT_TRUE(VS && PS);

	FArdaRHITextureRef FakeColor(
	    new FArdaFakeTexture(MakeTextureDesc(16, 16, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::RenderTarget)));
	FArdaRHITextureRef FakeDepth(
	    new FArdaFakeTexture(MakeTextureDesc(16, 16, EArdaRHIFormat::D32, EArdaRHITextureUsage::DepthStencil)));
	FArdaRHIFramebufferDesc FakeFbDesc;
	FakeFbDesc.mColorAttachments.push_back({FakeColor, {}});
	FakeFbDesc.mDepthAttachment = {FakeDepth, {}};
	FArdaRHIFramebufferRef FakeFb(new FArdaFakeFramebuffer(FakeFbDesc));

	FArdaGraphicsPipelineStateInitializer GfxInit;
	GfxInit.mDesc.mVertexShader = VS.mValue;
	GfxInit.mDesc.mPixelShader = PS.mValue;
	FArdaPipelineStateCache Cache(Device);
	FArdaRHIGraphicsPipelineRef GfxPipe, Reused;
	ASSERT_TRUE(Cache.GetOrCreateGraphics(GfxInit, FakeFb, GfxPipe));
	ASSERT_EQ(GfxPipe->GetDesc().mColorFormats.size(), 1u);
	EXPECT_EQ(GfxPipe->GetDesc().mColorFormats[0], EArdaRHIFormat::RGBA8UNorm);
	EXPECT_EQ(GfxPipe->GetDesc().mDepthFormat, EArdaRHIFormat::D32);
	EXPECT_EQ(GfxPipe->GetDesc().mSampleCount, 1u);
	auto RelabeledGfx = GfxInit;
	RelabeledGfx.mDesc.mDebugName = "Relabeled";
	ASSERT_TRUE(Cache.GetOrCreateGraphics(RelabeledGfx, FakeFb, Reused));
	EXPECT_EQ(Reused.Get(), GfxPipe.Get());

	auto DepthDesc = MakeTextureDesc(16, 16, EArdaRHIFormat::D32, EArdaRHITextureUsage::DepthStencil);
	DepthDesc.mInitialState = EArdaRHIResourceState::DepthWrite;
	DepthDesc.mbKeepInitialState = true;
	auto NativeDepth = Device->CreateTexture(DepthDesc);
	ASSERT_TRUE(NativeDepth);
	FArdaRHIFramebufferDesc NativeFbDesc;
	NativeFbDesc.mDepthAttachment = {NativeDepth.mValue, {}};
	auto NativeFb = Device->CreateFramebuffer(NativeFbDesc);
	ASSERT_TRUE(NativeFb);
	EXPECT_FALSE(Device->CreateFramebuffer({}));

	FArdaGraphicsPipelineStateInitializer DepthOnlyInit;
	DepthOnlyInit.mDesc.mVertexShader = VS.mValue;
	ASSERT_TRUE(Cache.PrecacheGraphics(DepthOnlyInit, NativeFb.mValue));
	auto Cmd = Device->CreateCommandList(EArdaRHIQueueType::Graphics);
	ASSERT_TRUE(Cmd && Cmd.mValue->Open());
	FArdaRHIGraphicsState GfxState;
	GfxState.mFramebuffer = NativeFb.mValue;
	GfxState.mViewports = {{1.f, 15.f, 2.f, 14.f, 0.f, 1.f}};
	GfxState.mScissors = {{1, 15, 2, 14}};
	ASSERT_TRUE(Cache.SetGraphicsPipelineState(*Cmd.mValue, DepthOnlyInit, eastl::move(GfxState)));
	FArdaRHIGraphicsState WrongFbState;
	WrongFbState.mFramebuffer = FakeFb;
	EXPECT_EQ(Cache.SetGraphicsPipelineState(*Cmd.mValue, GfxInit, eastl::move(WrongFbState)).mCode,
	    EArdaRHIResult::WrongDevice);
	EXPECT_TRUE(Cmd.mValue->Close());

	auto BadFormat = GfxInit;
	BadFormat.mDesc.mColorFormats.push_back(EArdaRHIFormat::BGRA8UNorm);
	EXPECT_EQ(Cache.GetOrCreateGraphics(BadFormat, FakeFb, Reused).mCode, EArdaRHIResult::InvalidArgument);
	auto BadSamples = GfxInit;
	BadSamples.mDesc.mSampleCount = 2;
	EXPECT_EQ(Cache.GetOrCreateGraphics(BadSamples, FakeFb, Reused).mCode, EArdaRHIResult::InvalidArgument);

	// Meshlet caching when supported.
	if (Device->GetFeatures()->Supports("shader.mesh"))
	{
		auto MS = LoadShaderArtifact(*Device,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    BackendName,
		    "ArdaMeshPipelineTestMS",
		    "MeshPipelineTestMS",
		    EArdaRHIShaderStage::Mesh);
		auto MPS = LoadShaderArtifact(*Device,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    BackendName,
		    "ArdaMeshPipelineTestPS",
		    "MeshPipelineTestPS",
		    EArdaRHIShaderStage::Pixel);
		ASSERT_TRUE(MS && MPS);
		auto RtDesc = MakeTextureDesc(4, 4, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::RenderTarget);
		RtDesc.mInitialState = EArdaRHIResourceState::RenderTarget;
		RtDesc.mbKeepInitialState = true;
		auto Target = Device->CreateTexture(RtDesc);
		ASSERT_TRUE(Target);
		FArdaRHIFramebufferDesc FbDesc;
		FbDesc.mColorAttachments.push_back({Target.mValue, {}});
		auto Fb = Device->CreateFramebuffer(FbDesc);
		ASSERT_TRUE(Fb);
		FArdaMeshletPipelineStateInitializer MeshInit;
		MeshInit.mDesc.mMeshShader = MS.mValue;
		MeshInit.mDesc.mPixelShader = MPS.mValue;
		MeshInit.mDesc.mRasterState.mCullMode = EArdaRHICullMode::None;
		MeshInit.mDesc.mDepthStencilState.mbDepthTest = false;
		MeshInit.mDesc.mDepthStencilState.mbDepthWrite = false;
		ASSERT_TRUE(Cache.PrecacheMeshlet(MeshInit, Fb.mValue));
		FArdaRHIMeshletPipelineRef MeshPipe, MeshReused;
		ASSERT_TRUE(Cache.GetOrCreateMeshlet(MeshInit, Fb.mValue, MeshPipe));
		EXPECT_NE(MeshPipe->GetDesc().mPersistentCacheKey, 0u);
		auto RelabeledMesh = MeshInit;
		RelabeledMesh.mDesc.mDebugName = "Relabeled";
		ASSERT_TRUE(Cache.GetOrCreateMeshlet(RelabeledMesh, Fb.mValue, MeshReused));
		EXPECT_EQ(MeshReused.Get(), MeshPipe.Get());
		Cache.Trim(128, 128, 0);
		EXPECT_EQ(Cache.GetStats().mMeshletEntries, 0u);
	}

	// Ray-tracing caching when supported.
	if (Device->GetFeatures()->Supports("ray-tracing.pipeline"))
	{
		auto RayGen = LoadShaderArtifact(*Device,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    BackendName,
		    "ArdaRayTracingTest",
		    "RayGen",
		    EArdaRHIShaderStage::RayGeneration);
		auto Layout = MakeSingleBindingLayout(*Device,
		    EArdaRHIShaderStage::AllRayTracing,
		    EArdaRHIBindingType::StructuredBufferUAV);
		ASSERT_TRUE(RayGen && Layout);
		FArdaRayTracingPipelineStateInitializer RtInit;
		RtInit.mDesc.mShaders.push_back({"RayGen", RayGen.mValue, {}});
		RtInit.mDesc.mGlobalBindingLayouts.push_back(Layout.mValue);
		RtInit.mDesc.mMaxPayloadSize = sizeof(uint32_t);
		RtInit.mDesc.mMaxRecursionDepth = 1;
		ASSERT_TRUE(Cache.PrecacheRayTracing(RtInit));
		FArdaRHIRayTracingPipelineRef First, ReusedRt;
		ASSERT_TRUE(Cache.GetOrCreateRayTracing(RtInit, First));
		EXPECT_NE(First->GetDesc().mPersistentCacheKey, 0u);
		auto RelabeledRt = RtInit;
		RelabeledRt.mDesc.mDebugName = "Relabeled";
		ASSERT_TRUE(Cache.GetOrCreateRayTracing(RelabeledRt, ReusedRt));
		EXPECT_EQ(ReusedRt.Get(), First.Get());
		Cache.Trim(128, 128, 128, 0, 128);
		EXPECT_EQ(Cache.GetStats().mRayTracingEntries, 0u);
		FArdaRayTracingPipelineStateInitializer InvalidRt;
		EXPECT_EQ(Cache.PrecacheRayTracing(InvalidRt).mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(Cache.GetDiagnostics().back().mKind, EArdaPipelineStateKind::RayTracing);
	}

	// Work-graph caching when supported.
	if (Device->GetFeatures()->Supports("work-graph.dispatch"))
	{
		auto WgShader = LoadShaderArtifact(*Device,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    BackendName,
		    "ArdaWorkGraphTest",
		    "WorkGraphMain",
		    EArdaRHIShaderStage::WorkGraph);
		auto Layout =
		    MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::WorkGraph, EArdaRHIBindingType::StructuredBufferUAV);
		ASSERT_TRUE(WgShader && Layout);
		FArdaWorkGraphPipelineStateInitializer WgInit;
		WgInit.mDesc.mProgramName = "ArdaWorkGraphProgram";
		WgInit.mDesc.mEntryPoint = "WorkGraphMain";
		WgInit.mDesc.mShaders.push_back(WgShader.mValue);
		WgInit.mDesc.mGlobalBindingLayouts.push_back(Layout.mValue);
		WgInit.mDesc.mMaxInputRecords = 4;
		ASSERT_TRUE(Cache.PrecacheWorkGraph(WgInit));
		FArdaRHIWorkGraphPipelineRef First, ReusedWg;
		ASSERT_TRUE(Cache.GetOrCreateWorkGraph(WgInit, First));
		EXPECT_NE(First->GetDesc().mPersistentCacheKey, 0u);
		auto RelabeledWg = WgInit;
		RelabeledWg.mDesc.mDebugName = "Relabeled";
		ASSERT_TRUE(Cache.GetOrCreateWorkGraph(RelabeledWg, ReusedWg));
		EXPECT_EQ(ReusedWg.Get(), First.Get());
		Cache.Trim(128, 128, 128, 128, 0);
		EXPECT_EQ(Cache.GetStats().mWorkGraphEntries, 0u);
		FArdaWorkGraphPipelineStateInitializer InvalidWg;
		EXPECT_EQ(Cache.PrecacheWorkGraph(InvalidWg).mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(Cache.GetDiagnostics().back().mKind, EArdaPipelineStateKind::WorkGraph);
	}
	Cache.Clear();
}

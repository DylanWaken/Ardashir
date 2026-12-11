#include "ArdaTestBackend.h"
#include "ArdaTestRhiHelpers.h"
#include "ArdaBackend.h"
#include "RHI/Providers/ArdaBackendProvider.h"
#include "../../ArdaBackendImpls/ArdaGpuTimestamp.h"
#include "RHI/Pipelines/ArdaPipelineStateCache.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <regex>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#if defined(ARDA_TEST_NATIVE_VULKAN)
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
#endif
#endif

#ifndef ARDA_BACKEND_TEST_SHADER_DIR
#define ARDA_BACKEND_TEST_SHADER_DIR "."
#endif

namespace
{
	using namespace arda;
	using namespace arda::test_helpers;

	bool InitLoadOnlyScope(FArdaTestBackendScope& Scope,
	    const char* BackendName,
	    const std::filesystem::path& CacheDir = {})
	{
		return Scope.Init(BackendName,
		    [&CacheDir](FArdaBackendConfiguration& Config)
		    {
			    Config.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
			    if (!CacheDir.empty())
			    {
				    Config.mPipelineCacheDirectory = CacheDir;
			    }
		    });
	}

	TArdaRHIResult<FArdaRHIShaderRef> LoadShader(IArdaRHIDevice& Device,
	    const char* BackendName,
	    const char* Artifact,
	    const char* EntryPoint,
	    EArdaRHIShaderStage Stage)
	{
		return LoadShaderArtifact(Device, ARDA_BACKEND_TEST_SHADER_DIR, BackendName, Artifact, EntryPoint, Stage);
	}

	TArdaRHIResult<FArdaRHIShaderRef> LoadComputeShader(IArdaRHIDevice& Device, const char* BackendName)
	{
		return LoadShader(Device,
		    BackendName,
		    "ArdaShaderStructTest",
		    "ShaderStructTestCS",
		    EArdaRHIShaderStage::Compute);
	}

	FArdaRHIBufferDesc MakeUavBufferDesc(uint64_t Bytes, uint32_t Stride = sizeof(uint32_t), const char* Name = "")
	{
		auto Desc =
		    MakeBufferDesc(Bytes, EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess, Stride, Name);
		Desc.mInitialState = EArdaRHIResourceState::Common;
		return Desc;
	}

	FArdaRHITextureDesc MakeSimpleTexDesc(uint32_t W,
	    uint32_t H,
	    EArdaRHIFormat Format,
	    EArdaRHITextureUsage Usage,
	    EArdaRHIResourceState InitialState = EArdaRHIResourceState::Common,
	    uint32_t Mips = 1,
	    uint32_t Samples = 1)
	{
		auto Desc = MakeTextureDesc(W, H, Format, Usage, "", Mips);
		Desc.mSampleCount = Samples;
		Desc.mInitialState = InitialState;
		return Desc;
	}

	TArdaRHIResult<FArdaRHIStagingTextureRef> MakeStaging(IArdaRHIDevice& Device,
	    const FArdaRHITextureDesc& TexDesc,
	    EArdaRHICpuAccess Access)
	{
		FArdaRHIStagingTextureDesc Desc;
		Desc.mTexture = TexDesc;
		Desc.mCpuAccess = Access;
		return Device.CreateStagingTexture(Desc);
	}

	FArdaRHITextureSlice MakeSlice(uint32_t W,
	    uint32_t H,
	    uint32_t X = 0,
	    uint32_t Y = 0,
	    uint32_t Mip = 0,
	    uint32_t D = 1)
	{
		FArdaRHITextureSlice Slice;
		Slice.mX = X;
		Slice.mY = Y;
		Slice.mWidth = W;
		Slice.mHeight = H;
		Slice.mDepth = D;
		Slice.mMipLevel = Mip;
		return Slice;
	}

	template <typename TSnapshot>
	void ExpectStateMatch(const TSnapshot& Snapshot, EArdaRHIResourceState Expected)
	{
		ASSERT_TRUE(Snapshot) << Snapshot.mStatus.mMessage.c_str();
		EXPECT_TRUE(Snapshot.mValue.IsConsistent());
		EXPECT_TRUE(Snapshot.mValue.mNative.mbNativeCompatible);
		EXPECT_EQ(Snapshot.mValue.mFacadeState, Expected);
		EXPECT_EQ(Snapshot.mValue.mNative.mState, Expected);
	}

	void ExpectTextureState(IArdaRHICommandList& Cmd,
	    IArdaRHITexture& Tex,
	    const FArdaRHITextureSubresourceRange& Range,
	    EArdaRHIResourceState Expected)
	{
		ExpectStateMatch(Cmd.QueryTextureState(Tex, Range), Expected);
	}

	void ExpectBufferState(IArdaRHICommandList& Cmd, IArdaRHIBuffer& Buf, EArdaRHIResourceState Expected)
	{
		ExpectStateMatch(Cmd.QueryBufferState(Buf), Expected);
	}

	void ExpectSamplerFeedbackState(IArdaRHICommandList& Cmd,
	    IArdaRHISamplerFeedbackTexture& Tex,
	    EArdaRHIResourceState Expected)
	{
		ExpectStateMatch(Cmd.QuerySamplerFeedbackTextureState(Tex), Expected);
	}

	template <typename T>
	T UnpackBytes(const eastl::vector<uint8_t>& Bytes)
	{
		T Value{};
		EXPECT_EQ(Bytes.size(), sizeof(T));
		if (Bytes.size() >= sizeof(T))
		{
			std::memcpy(&Value, Bytes.data(), sizeof(T));
		}
		return Value;
	}

	FArdaRHIStatus SubmitAndIdle(IArdaRHIDevice& Device,
	    const eastl::function<FArdaRHIStatus(IArdaRHICommandList&)>& Fn,
	    EArdaRHIQueueType Queue = EArdaRHIQueueType::Graphics,
	    bool bWaitIdle = true)
	{
		auto Cmd = Device.CreateCommandList(Queue);
		if (!Cmd)
		{
			return Cmd.mStatus;
		}
		if (auto S = Cmd.mValue->Open(); !S)
		{
			return S;
		}
		if (auto S = Fn(*Cmd.mValue); !S)
		{
			return S;
		}
		if (auto S = Cmd.mValue->Close(); !S)
		{
			return S;
		}
		if (auto Sub = Device.ExecuteCommandList(Cmd.mValue); !Sub)
		{
			return Sub.mStatus;
		}
		return bWaitIdle ? Device.WaitForIdle() : FArdaRHIStatus{};
	}

	/** Shared triangle vertex buffer + BLAS builder for ray-tracing conformance probes. */
	void CreateTriangleBlas(IArdaRHIDevice& Device,
	    const float Vertices[9],
	    EArdaRHIAccelStructBuildFlags Flags,
	    FArdaRHIBufferRef& OutVtx,
	    FArdaRHIRayTracingGeometryDesc& OutGeom,
	    FArdaRHIAccelStructRef& OutBlas,
	    FArdaRHIOpacityMicromapRef Micromap = {},
	    const eastl::vector<FArdaRHIOpacityMicromapUsageCount>& MicromapCounts = {})
	{
		auto VtxDesc =
		    MakeBufferDesc(sizeof(float) * 9, EArdaRHIBufferUsage::Vertex | EArdaRHIBufferUsage::AccelStructBuildInput);
		VtxDesc.mCpuAccess = EArdaRHICpuAccess::Write;
		VtxDesc.mInitialState = EArdaRHIResourceState::AccelStructBuildInput;
		auto Vtx = Device.CreateBuffer(VtxDesc);
		ASSERT_TRUE(Vtx) << Vtx.mStatus.mMessage.c_str();
		OutVtx = Vtx.mValue;

		OutGeom = {};
		OutGeom.mType = EArdaRHIRayTracingGeometryType::Triangles;
		OutGeom.mFlags = Micromap ? EArdaRHIRayTracingGeometryFlags::None : EArdaRHIRayTracingGeometryFlags::Opaque;
		OutGeom.mVertexOrAABBBuffer = OutVtx;
		OutGeom.mVertexFormat = EArdaRHIFormat::RGB32Float;
		OutGeom.mVertexOrAABBCount = 3;
		OutGeom.mStride = sizeof(float) * 3;
		OutGeom.mOpacityMicromap = eastl::move(Micromap);
		OutGeom.mOpacityMicromapUsageCounts = MicromapCounts;

		FArdaRHIAccelStructDesc BlasDesc;
		BlasDesc.mBottomLevelGeometries.push_back(OutGeom);
		BlasDesc.mBuildFlags = Flags;
		auto Blas = Device.CreateAccelStruct(BlasDesc);
		ASSERT_TRUE(Blas) << Blas.mStatus.mMessage.c_str();
		OutBlas = Blas.mValue;
		(void)Vertices;
	}

	TArdaRHIResult<FArdaRHIAccelStructRef> CreateSingleInstanceTlas(IArdaRHIDevice& Device,
	    EArdaRHIAccelStructBuildFlags Flags)
	{
		FArdaRHIAccelStructDesc Desc;
		Desc.mbTopLevel = true;
		Desc.mTopLevelMaxInstances = 1;
		Desc.mBuildFlags = Flags;
		return Device.CreateAccelStruct(Desc);
	}

	void VerifyStreamingBudget(IArdaRHIDevice& Device)
	{
		const auto Features = Device.GetFeatures();
		ASSERT_TRUE(Features->Supports("memory.streaming-budget"));
		const auto Budget = Device.QueryStreamingBudget(true);
		ASSERT_TRUE(Budget) << Budget.mStatus.mMessage.c_str();
		EXPECT_GT(Budget.mValue.mBudgetBytes, 0u);
		EXPECT_TRUE(Budget.mValue.mbLocalMemory);
		if (Features->Supports("memory.budget-reservation"))
		{
			ASSERT_TRUE(Device.SetStreamingBudgetReservation(Budget.mValue.mCurrentReservationBytes, true));
		}
	}

#if defined(_WIN32)
	class FArdaWin32TestSurface final : public IArdaWindowSurface
	{
	public:
		FArdaWin32TestSurface()
		    : mWindow(CreateWindowExW(0,
		          L"STATIC",
		          L"Arda custom-present conformance",
		          WS_OVERLAPPED,
		          CW_USEDEFAULT,
		          CW_USEDEFAULT,
		          64,
		          64,
		          nullptr,
		          nullptr,
		          GetModuleHandleW(nullptr),
		          nullptr))
		{
		}

		~FArdaWin32TestSurface() override
		{
			if (mWindow)
			{
				DestroyWindow(mWindow);
			}
		}

		[[nodiscard]] bool IsValid() const noexcept
		{
			return mWindow != nullptr;
		}

		[[nodiscard]] FArdaNativeObject GetD3D12WindowHandle() const noexcept override
		{
			return FArdaNativeObject(mWindow);
		}

		[[nodiscard]] eastl::vector<const char*> GetVulkanInstanceExtensions() const override
		{
#if defined(ARDA_TEST_NATIVE_VULKAN)
			return {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
#else
			return {};
#endif
		}

		[[nodiscard]] FArdaNativeObject CreateVulkanSurface(FArdaNativeObject NativeInstance,
		    eastl::string& OutError) override
		{
#if defined(ARDA_TEST_NATIVE_VULKAN)
			const HMODULE Loader = GetModuleHandleW(L"vulkan-1.dll");
			const auto GetProc = Loader
			    ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(Loader, "vkGetInstanceProcAddr"))
			    : nullptr;
			const VkInstance Instance = NativeInstance.As<VkInstance>();
			const auto CreateSurf = GetProc
			    ? reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(GetProc(Instance, "vkCreateWin32SurfaceKHR"))
			    : nullptr;
			if (!Instance || !CreateSurf)
			{
				OutError = "VK_KHR_win32_surface is unavailable.";
				return {};
			}
			VkWin32SurfaceCreateInfoKHR Info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
			    nullptr,
			    0,
			    GetModuleHandleW(nullptr),
			    mWindow};
			VkSurfaceKHR Surface = VK_NULL_HANDLE;
			if (CreateSurf(Instance, &Info, nullptr, &Surface) != VK_SUCCESS || Surface == VK_NULL_HANDLE)
			{
				OutError = "vkCreateWin32SurfaceKHR failed.";
				return {};
			}
			OutError.clear();
			return FArdaNativeObject(reinterpret_cast<uintptr_t>(Surface));
#else
			(void)NativeInstance;
			OutError = "Vulkan test support was not compiled.";
			return {};
#endif
		}

	private:
		HWND mWindow = nullptr;
	};

	class FArdaCustomPresentTracker final : public IArdaCustomPresent
	{
	public:
		void OnBackBufferResize(uint32_t W, uint32_t H) override
		{
			++mResizeCount;
			mWidth = W;
			mHeight = H;
		}

		[[nodiscard]] bool NeedsNativePresent() const noexcept override
		{
			return false;
		}

		[[nodiscard]] bool Present(FArdaNativeObject BackBuffer, uint32_t W, uint32_t H) override
		{
			++mPresentCount;
			mBackBuffer = BackBuffer;
			mWidth = W;
			mHeight = H;
			return static_cast<bool>(BackBuffer);
		}

		void PostPresent() override
		{
			++mPostPresentCount;
		}

		uint32_t mResizeCount = 0, mPresentCount = 0, mPostPresentCount = 0, mWidth = 0, mHeight = 0;
		FArdaNativeObject mBackBuffer;
	};
#endif

	void VerifySamplerFeedbackStateParity(bool bMipRegionUsed = false)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, "native-d3d12"))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		if (!Device->GetFeatures()->Supports("sampler.feedback"))
		{
			GTEST_SKIP() << "The D3D12 adapter has no sampler-feedback tier.";
		}

		const auto PairedDesc = MakeSimpleTexDesc(512,
		    512,
		    EArdaRHIFormat::RGBA8UNorm,
		    EArdaRHITextureUsage::ShaderResource,
		    EArdaRHIResourceState::Common,
		    10);
		auto Paired = Device->CreateTexture(PairedDesc);
		ASSERT_TRUE(Paired) << Paired.mStatus.mMessage.c_str();

		FArdaRHISamplerFeedbackTextureDesc FbDesc;
		FbDesc.mFormat = bMipRegionUsed ? EArdaRHISamplerFeedbackFormat::MipRegionUsedOpaque
		                                : EArdaRHISamplerFeedbackFormat::MinMipOpaque;
		FbDesc.mMipRegionX = FbDesc.mMipRegionY = 64;
		FbDesc.mMipRegionZ = 1;
		FbDesc.mInitialState = EArdaRHIResourceState::UnorderedAccess;
		auto Feedback = Device->CreateSamplerFeedbackTexture(Paired.mValue, FbDesc);
		ASSERT_TRUE(Feedback) << Feedback.mStatus.mMessage.c_str();
		EXPECT_NE(Feedback.mValue->GetPhysicalIdentity(), nullptr);

		uint32_t DecW = (PairedDesc.mWidth + FbDesc.mMipRegionX - 1u) / FbDesc.mMipRegionX;
		uint32_t DecH = (PairedDesc.mHeight + FbDesc.mMipRegionY - 1u) / FbDesc.mMipRegionY;
		const uint32_t ReadbackW = bMipRegionUsed ? DecW >> 2 : DecW;
		const uint32_t ReadbackH = bMipRegionUsed ? DecH >> 2 : DecH;
		auto DecodedDesc = MakeSimpleTexDesc(bMipRegionUsed ? PairedDesc.mWidth : DecW,
		    bMipRegionUsed ? PairedDesc.mHeight : DecH,
		    EArdaRHIFormat::R8UInt,
		    EArdaRHITextureUsage::ShaderResource,
		    EArdaRHIResourceState::Common,
		    bMipRegionUsed ? PairedDesc.mMipLevels : 1u);
		auto Decoded = Device->CreateTexture(DecodedDesc);
		auto Readback = MakeStaging(*Device, DecodedDesc, EArdaRHICpuAccess::Read);
		auto Upload = MakeStaging(*Device, PairedDesc, EArdaRHICpuAccess::Write);
		auto Shader = LoadShader(*Device,
		    "native-d3d12",
		    bMipRegionUsed ? "ArdaSamplerFeedbackRegion" : "ArdaSamplerFeedback",
		    bMipRegionUsed ? "SamplerFeedbackRegionCS" : "SamplerFeedbackCS",
		    EArdaRHIShaderStage::Compute);
		ASSERT_TRUE(Decoded && Readback && Upload && Shader);

		FArdaRHIBindingLayoutDesc LayoutDesc;
		LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
		LayoutDesc.mItems = {{0, 1, EArdaRHIBindingType::TextureSRV},
		    {0, 1, EArdaRHIBindingType::Sampler},
		    {bMipRegionUsed ? 2u : 0u, 1, EArdaRHIBindingType::SamplerFeedbackTextureUAV},
		    {1, 1, EArdaRHIBindingType::StructuredBufferUAV}};
		auto Layout = Device->CreateBindingLayout(LayoutDesc);
		FArdaRHISamplerDesc SamplerDesc;
		SamplerDesc.mbMinFilter = SamplerDesc.mbMagFilter = SamplerDesc.mbMipFilter = true;
		auto Sampler = Device->CreateSampler(SamplerDesc);
		auto Metadata = Device->CreateBuffer(MakeUavBufferDesc(5 * sizeof(uint32_t)));
		ASSERT_TRUE(Layout && Sampler && Metadata);

		FArdaRHIBindingSetDesc SetDesc;
		SetDesc.mLayout = Layout.mValue;
		SetDesc.mItems = {{0, 0, EArdaRHIBindingType::TextureSRV, FArdaRHIResourceRef(Paired.mValue.Get()), {}},
		    {0, 0, EArdaRHIBindingType::Sampler, FArdaRHIResourceRef(Sampler.mValue.Get()), {}},
		    {bMipRegionUsed ? 2u : 0u,
		        0,
		        EArdaRHIBindingType::SamplerFeedbackTextureUAV,
		        FArdaRHIResourceRef(Feedback.mValue.Get()),
		        {}},
		    {1, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Metadata.mValue.Get()), {}}};
		auto Set = Device->CreateBindingSet(SetDesc);
		auto Pipeline = MakeComputePipeline(*Device, Shader.mValue, {Layout.mValue});
		ASSERT_TRUE(Set && Pipeline);

		eastl::vector<uint8_t> MetadataReadback;
		const auto Slice = MakeSlice(ReadbackW, ReadbackH, 0, 0, bMipRegionUsed ? 2u : 0u);
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    ExpectSamplerFeedbackState(Cmd, *Feedback.mValue, EArdaRHIResourceState::UnorderedAccess);
			    EXPECT_TRUE(Cmd.ClearSamplerFeedbackTexture(*Feedback.mValue));
			    ExpectSamplerFeedbackState(Cmd, *Feedback.mValue, EArdaRHIResourceState::UnorderedAccess);
			    for (uint32_t Mip = 0; Mip < PairedDesc.mMipLevels; ++Mip)
			    {
				    const auto Region = MakeSlice(eastl::max(1u, PairedDesc.mWidth >> Mip),
				        eastl::max(1u, PairedDesc.mHeight >> Mip),
				        0,
				        0,
				        Mip);
				    auto Map = Device->MapStagingTexture(Upload.mValue, Region, EArdaRHICpuAccess::Write);
				    EXPECT_TRUE(Map);
				    const uint32_t Color = 0xff000000u | (Mip + 1u);
				    for (uint32_t Y = 0; Y < Region.mHeight; ++Y)
				    {
					    auto* Row = static_cast<uint8_t*>(Map.mValue.mData) + Y * Map.mValue.mRowPitch;
					    for (uint32_t X = 0; X < Region.mWidth; ++X)
					    {
						    std::memcpy(Row + X * sizeof(Color), &Color, sizeof(Color));
					    }
				    }
				    EXPECT_TRUE(Device->UnmapStagingTexture(Upload.mValue));
				    EXPECT_TRUE(Cmd.CopyTextureFromStaging(*Paired.mValue, Region, *Upload.mValue, Region));
			    }
			    const uint32_t MetadataValues[] = {2, 0, 0, 0, 0};
			    EXPECT_TRUE(Cmd.WriteBuffer(*Metadata.mValue, MetadataValues, sizeof(MetadataValues)));
			    EXPECT_TRUE(Cmd.SetBufferState(*Metadata.mValue, EArdaRHIResourceState::UnorderedAccess));
			    EXPECT_TRUE(Cmd.SetTextureState(*Paired.mValue, {}, EArdaRHIResourceState::ShaderResource));
			    EXPECT_TRUE(Cmd.SetComputeState({Pipeline.mValue, {Set.mValue}}));
			    Cmd.Dispatch(1, 1, 1);
			    EXPECT_TRUE(
			        Cmd.DecodeSamplerFeedbackTexture(*Decoded.mValue, *Feedback.mValue, EArdaRHIFormat::R8UInt));
			    ExpectSamplerFeedbackState(Cmd, *Feedback.mValue, EArdaRHIResourceState::ResolveSource);
			    ExpectTextureState(Cmd, *Decoded.mValue, {}, EArdaRHIResourceState::ResolveDest);
			    FArdaRHITextureTransitionDesc ToReadback;
			    ToReadback.mStateBefore = EArdaRHIResourceState::ResolveDest;
			    ToReadback.mStateAfter = EArdaRHIResourceState::CopySource;
			    ToReadback.mSourcePipelines = ToReadback.mDestinationPipelines = EArdaRHIPipeline::Copy;
			    EXPECT_TRUE(Cmd.TransitionTexture(*Decoded.mValue, ToReadback));
			    ExpectTextureState(Cmd, *Decoded.mValue, {}, EArdaRHIResourceState::CopySource);
			    EXPECT_TRUE(Cmd.CopyTextureToStaging(*Readback.mValue, Slice, *Decoded.mValue, Slice));
			    return Cmd.CopyBufferDeviceToHost(*Metadata.mValue, MetadataReadback, 0, sizeof(MetadataValues));
		    }));

		const auto ActualMetadata = UnpackBytes<std::array<uint32_t, 5>>(MetadataReadback);
		EXPECT_EQ(ActualMetadata[0], 2u);
		EXPECT_EQ(ActualMetadata[1], PairedDesc.mWidth);
		EXPECT_EQ(ActualMetadata[2], PairedDesc.mHeight);
		EXPECT_EQ(ActualMetadata[3], PairedDesc.mMipLevels);
		EXPECT_EQ(ActualMetadata[4], 3u);

		auto Map = Device->MapStagingTexture(Readback.mValue, Slice, EArdaRHICpuAccess::Read);
		ASSERT_TRUE(Map) << Map.mStatus.mMessage.c_str();
		uint32_t WrittenRegions = 0;
		const uint8_t WrittenValue = bMipRegionUsed ? 0xffu : 2u, ClearValue = bMipRegionUsed ? 0u : 0xffu;
		for (uint32_t Y = 0; Y < ReadbackH; ++Y)
		{
			const auto* Row = static_cast<const uint8_t*>(Map.mValue.mData) + Y * Map.mValue.mRowPitch;
			for (uint32_t X = 0; X < ReadbackW; ++X)
			{
				EXPECT_TRUE(Row[X] == WrittenValue || Row[X] == ClearValue)
				    << unsigned(Row[X]) << " at " << X << "," << Y;
				WrittenRegions += Row[X] == WrittenValue ? 1u : 0u;
			}
		}
		EXPECT_GT(WrittenRegions, 0u);
		ASSERT_TRUE(Device->UnmapStagingTexture(Readback.mValue));
	}

	void VerifyExtendedCommands(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		const auto Features = Device->GetFeatures();
		for (const char* Name : {"texture.staging",
		         "texture.copy",
		         "texture.resolve",
		         "synchronization.explicit-transition",
		         "synchronization.split-transition",
		         "command.indirect",
		         "synchronization.aliasing-barrier"})
		{
			EXPECT_TRUE(Features->Supports(Name)) << Name;
		}

		const auto TexDesc = MakeSimpleTexDesc(4,
		    4,
		    EArdaRHIFormat::RGBA8UNorm,
		    EArdaRHITextureUsage::ShaderResource | EArdaRHITextureUsage::UnorderedAccess);
		auto Source = Device->CreateTexture(TexDesc);
		auto Destination = Device->CreateTexture(TexDesc);
		auto Upload = MakeStaging(*Device, TexDesc, EArdaRHICpuAccess::Write);
		auto Readback = MakeStaging(*Device, TexDesc, EArdaRHICpuAccess::Read);
		ASSERT_TRUE(Source && Destination && Upload && Readback);

		const auto WholeSlice = MakeSlice(4, 4);
		auto UpMap = Device->MapStagingTexture(Upload.mValue, WholeSlice, EArdaRHICpuAccess::Write);
		ASSERT_TRUE(UpMap && UpMap.mValue.mData != nullptr && UpMap.mValue.mRowPitch >= 16u);
		for (uint32_t Y = 0; Y < 4; ++Y)
		{
			auto* Row = static_cast<uint8_t*>(UpMap.mValue.mData) + Y * UpMap.mValue.mRowPitch;
			for (uint32_t X = 0; X < 4; ++X)
			{
				const uint8_t Px[4] = {static_cast<uint8_t>(17 + X), static_cast<uint8_t>(91 + Y), 203, 255};
				std::memcpy(Row + X * 4, Px, 4);
			}
		}
		ASSERT_TRUE(Device->UnmapStagingTexture(Upload.mValue));

		auto Output = Device->CreateBuffer(MakeUavBufferDesc(sizeof(uint32_t)));
		auto ArgDesc = MakeBufferDesc(3 * sizeof(uint32_t), EArdaRHIBufferUsage::Indirect);
		ArgDesc.mInitialState = EArdaRHIResourceState::Common;
		auto Arguments = Device->CreateBuffer(ArgDesc);
		auto Shader = LoadComputeShader(*Device, BackendName);
		auto Layout =
		    MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::Compute, EArdaRHIBindingType::StructuredBufferUAV);
		ASSERT_TRUE(Output && Arguments && Shader && Layout);
		auto Set =
		    MakeSingleBindingSet(*Device, Layout.mValue, EArdaRHIBindingType::StructuredBufferUAV, Output.mValue.Get());
		auto Pipeline = MakeComputePipeline(*Device, Shader.mValue, {Layout.mValue});
		ASSERT_TRUE(Set && Pipeline);

		const auto TexRegion = MakeSlice(2, 2);
		const auto StgRegion = MakeSlice(2, 2, 1, 1);
		const FArdaRHITextureSubresourceRange WholeRange{};
		eastl::vector<uint8_t> OutputReadback;
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    ExpectTextureState(Cmd, *Source.mValue, WholeRange, EArdaRHIResourceState::Common);
			    ExpectTextureState(Cmd, *Destination.mValue, WholeRange, EArdaRHIResourceState::Common);
			    EXPECT_TRUE(Cmd.CopyTextureFromStaging(*Source.mValue, TexRegion, *Upload.mValue, StgRegion));
			    ExpectTextureState(Cmd, *Source.mValue, WholeRange, EArdaRHIResourceState::Common);
			    EXPECT_TRUE(Cmd.CopyTexture(*Destination.mValue, TexRegion, *Source.mValue, TexRegion));
			    ExpectTextureState(Cmd, *Source.mValue, WholeRange, EArdaRHIResourceState::Common);
			    ExpectTextureState(Cmd, *Destination.mValue, WholeRange, EArdaRHIResourceState::Common);
			    EXPECT_TRUE(Cmd.CopyTextureToStaging(*Readback.mValue, StgRegion, *Destination.mValue, TexRegion));
			    ExpectTextureState(Cmd, *Destination.mValue, WholeRange, EArdaRHIResourceState::Common);

			    FArdaRHITextureTransitionDesc Tr;
			    Tr.mStateBefore = EArdaRHIResourceState::Common;
			    Tr.mStateAfter = EArdaRHIResourceState::CopyDest;
			    Tr.mSourcePipelines = EArdaRHIPipeline::Copy;
			    Tr.mDestinationPipelines = EArdaRHIPipeline::Graphics;
			    EXPECT_TRUE(Cmd.TransitionTexture(*Destination.mValue, Tr));
			    ExpectTextureState(Cmd, *Destination.mValue, WholeRange, EArdaRHIResourceState::CopyDest);

			    auto BadBefore = Tr;
			    BadBefore.mStateAfter = EArdaRHIResourceState::UnorderedAccess;
			    EXPECT_EQ(Cmd.TransitionTexture(*Destination.mValue, BadBefore).mCode, EArdaRHIResult::InvalidState);
			    ExpectTextureState(Cmd, *Destination.mValue, WholeRange, EArdaRHIResourceState::CopyDest);

			    FArdaRHITextureTransitionDesc Split;
			    Split.mStateBefore = EArdaRHIResourceState::CopyDest;
			    Split.mStateAfter = EArdaRHIResourceState::ShaderResource;
			    Split.mSourcePipelines = EArdaRHIPipeline::Copy;
			    Split.mDestinationPipelines = EArdaRHIPipeline::Graphics;
			    Split.mFlags = EArdaRHITransitionFlags::BeginOnly;
			    EXPECT_TRUE(Cmd.TransitionTexture(*Destination.mValue, Split));
			    ExpectTextureState(Cmd, *Destination.mValue, WholeRange, EArdaRHIResourceState::CopyDest);
			    Split.mFlags = EArdaRHITransitionFlags::EndOnly;
			    EXPECT_TRUE(Cmd.TransitionTexture(*Destination.mValue, Split));
			    ExpectTextureState(Cmd, *Destination.mValue, WholeRange, EArdaRHIResourceState::ShaderResource);

			    const uint32_t DispatchArgs[3] = {1, 1, 1};
			    EXPECT_TRUE(Cmd.WriteBuffer(*Arguments.mValue, DispatchArgs, sizeof(DispatchArgs)));
			    ExpectBufferState(Cmd, *Arguments.mValue, EArdaRHIResourceState::Common);
			    FArdaRHIBufferTransitionDesc ArgTr;
			    ArgTr.mStateBefore = EArdaRHIResourceState::Common;
			    ArgTr.mStateAfter = EArdaRHIResourceState::IndirectArgument;
			    ArgTr.mSourcePipelines = EArdaRHIPipeline::Copy;
			    ArgTr.mDestinationPipelines = EArdaRHIPipeline::AsyncCompute;
			    EXPECT_TRUE(Cmd.TransitionBuffer(*Arguments.mValue, ArgTr));
			    ExpectBufferState(Cmd, *Arguments.mValue, EArdaRHIResourceState::IndirectArgument);
			    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::UnorderedAccess);

			    EXPECT_TRUE(Cmd.SetComputeState({Pipeline.mValue, {Set.mValue}}));
			    EXPECT_TRUE(Cmd.DispatchIndirect(*Arguments.mValue));
			    ExpectBufferState(Cmd, *Arguments.mValue, EArdaRHIResourceState::IndirectArgument);
			    EXPECT_EQ(Cmd.DispatchIndirect(*Arguments.mValue, 4).mCode, EArdaRHIResult::InvalidArgument);
			    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Output.mValue, OutputReadback, 0, sizeof(uint32_t)));
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::CopySource);
			    return {};
		    }));

		auto RbMap = Device->MapStagingTexture(Readback.mValue, WholeSlice, EArdaRHICpuAccess::Read);
		ASSERT_TRUE(RbMap && RbMap.mValue.mData != nullptr && RbMap.mValue.mRowPitch >= 16u);
		for (uint32_t Y = 0; Y < 2; ++Y)
		{
			const auto* Row =
			    static_cast<const uint8_t*>(RbMap.mValue.mData) + (Y + StgRegion.mY) * RbMap.mValue.mRowPitch;
			for (uint32_t X = 0; X < 2; ++X)
			{
				const uint8_t Expected[4] = {static_cast<uint8_t>(17 + X + StgRegion.mX),
				    static_cast<uint8_t>(91 + Y + StgRegion.mY),
				    203,
				    255};
				EXPECT_EQ(0, std::memcmp(Row + (X + StgRegion.mX) * 4, Expected, 4));
			}
		}
		ASSERT_TRUE(Device->UnmapStagingTexture(Readback.mValue));
		EXPECT_EQ(UnpackBytes<uint32_t>(OutputReadback), 0xA2DAu);

		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    ExpectTextureState(Cmd, *Destination.mValue, WholeRange, EArdaRHIResourceState::ShaderResource);
			    ExpectBufferState(Cmd, *Arguments.mValue, EArdaRHIResourceState::IndirectArgument);
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::CopySource);
			    return {};
		    }));
	}

	void VerifyResolveAndPlaneTracking(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;

		const auto SrcDesc = MakeSimpleTexDesc(4,
		    4,
		    EArdaRHIFormat::RGBA8UNorm,
		    EArdaRHITextureUsage::RenderTarget,
		    EArdaRHIResourceState::Common,
		    1,
		    2);
		const auto DstDesc = MakeSimpleTexDesc(4, 4, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::ShaderResource);
		const auto DepthDesc = MakeSimpleTexDesc(4, 4, EArdaRHIFormat::D24S8, EArdaRHITextureUsage::DepthStencil);
		auto Source = Device->CreateTexture(SrcDesc);
		auto Destination = Device->CreateTexture(DstDesc);
		auto Readback = MakeStaging(*Device, DstDesc, EArdaRHICpuAccess::Read);
		auto DepthStencil = Device->CreateTexture(DepthDesc);
		ASSERT_TRUE(Source && Destination && Readback && DepthStencil);

		const auto Slice = MakeSlice(4, 4);
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    const FArdaRHITextureSubresourceRange Whole{};
			    EXPECT_TRUE(Cmd.SetTextureState(*Source.mValue, Whole, EArdaRHIResourceState::RenderTarget));
			    ExpectTextureState(Cmd, *Source.mValue, Whole, EArdaRHIResourceState::RenderTarget);
			    EXPECT_TRUE(Cmd.ClearTexture(*Source.mValue, Whole, {0.25f, 0.5f, 0.75f, 1.0f}));
			    ExpectTextureState(Cmd, *Source.mValue, Whole, EArdaRHIResourceState::RenderTarget);
			    EXPECT_TRUE(Cmd.ResolveTexture(*Destination.mValue, Slice, *Source.mValue, Slice));
			    ExpectTextureState(Cmd, *Source.mValue, Whole, EArdaRHIResourceState::RenderTarget);
			    ExpectTextureState(Cmd, *Destination.mValue, Whole, EArdaRHIResourceState::Common);
			    EXPECT_TRUE(Cmd.CopyTextureToStaging(*Readback.mValue, Slice, *Destination.mValue, Slice));
			    ExpectTextureState(Cmd, *Destination.mValue, Whole, EArdaRHIResourceState::Common);

			    const FArdaRHITextureSubresourceRange DepthPlane{0, 1, 0, 1, 0, 1}, StencilPlane{0, 1, 0, 1, 1, 1};
			    EXPECT_TRUE(Cmd.SetTextureState(*DepthStencil.mValue, DepthPlane, EArdaRHIResourceState::DepthWrite));
			    ExpectTextureState(Cmd, *DepthStencil.mValue, DepthPlane, EArdaRHIResourceState::DepthWrite);
			    ExpectTextureState(Cmd, *DepthStencil.mValue, StencilPlane, EArdaRHIResourceState::Common);
			    EXPECT_EQ(Cmd.QueryTextureState(*DepthStencil.mValue, Whole).mStatus.mCode,
			        EArdaRHIResult::InvalidState);
			    return {};
		    }));

		auto Map = Device->MapStagingTexture(Readback.mValue, Slice, EArdaRHICpuAccess::Read);
		ASSERT_TRUE(Map && Map.mValue.mRowPitch >= 16u);
		for (uint32_t Y = 0; Y < 4; ++Y)
		{
			const auto* Row = static_cast<const uint8_t*>(Map.mValue.mData) + Y * Map.mValue.mRowPitch;
			for (uint32_t X = 0; X < 4; ++X)
			{
				EXPECT_NEAR(Row[X * 4 + 0], 64, 1);
				EXPECT_NEAR(Row[X * 4 + 1], 128, 1);
				EXPECT_NEAR(Row[X * 4 + 2], 191, 1);
				EXPECT_EQ(Row[X * 4 + 3], 255);
			}
		}
		ASSERT_TRUE(Device->UnmapStagingTexture(Readback.mValue));
	}

	void VerifyExplicitHeapAliasing(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		ASSERT_TRUE(Device->GetFeatures()->Supports("resource.virtual") &&
		    Device->GetFeatures()->Supports("memory.explicit-heap"));

		auto BufDesc = MakeBufferDesc(256,
		    EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::ShaderResource |
		        EArdaRHIBufferUsage::UnorderedAccess,
		    sizeof(uint32_t));
		BufDesc.mInitialState = EArdaRHIResourceState::Common;
		BufDesc.mbVirtual = true;
		auto First = Device->CreateBuffer(BufDesc);
		auto Second = Device->CreateBuffer(BufDesc);
		ASSERT_TRUE(First && Second);
		auto ReqA = Device->GetBufferMemoryRequirements(First.mValue);
		auto ReqB = Device->GetBufferMemoryRequirements(Second.mValue);
		ASSERT_TRUE(ReqA && ReqB);
		EXPECT_GT(ReqA.mValue.mSize, 0u);
		EXPECT_GT(ReqA.mValue.mAlignment, 0u);
		EXPECT_EQ(ReqA.mValue.mSize, ReqB.mValue.mSize);
		EXPECT_EQ(ReqA.mValue.mAlignment, ReqB.mValue.mAlignment);

		FArdaRHIHeapDesc HeapDesc;
		HeapDesc.mCapacity = eastl::max(ReqA.mValue.mSize, ReqB.mValue.mSize);
		HeapDesc.mMemoryTypeBits = ReqA.mValue.mMemoryTypeBits & ReqB.mValue.mMemoryTypeBits;
		ASSERT_NE(HeapDesc.mMemoryTypeBits, 0u);
		auto Heap = Device->CreateHeap(HeapDesc);
		ASSERT_TRUE(Heap) << Heap.mStatus.mMessage.c_str();
		ASSERT_TRUE(Device->BindBufferMemory(First.mValue, Heap.mValue, 0));
		ASSERT_TRUE(Device->BindBufferMemory(Second.mValue, Heap.mValue, 0));
		EXPECT_EQ(Device->BindBufferMemory(First.mValue, Heap.mValue, 0).mCode, EArdaRHIResult::InvalidState);

		const uint32_t FirstPattern = 0x11111111u, SecondPattern = 0x6a7b8c9du;
		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    ExpectBufferState(Cmd, *First.mValue, EArdaRHIResourceState::Common);
			    ExpectBufferState(Cmd, *Second.mValue, EArdaRHIResourceState::Common);
			    EXPECT_TRUE(Cmd.WriteBuffer(*First.mValue, &FirstPattern, sizeof(FirstPattern)));
			    ExpectBufferState(Cmd, *First.mValue, EArdaRHIResourceState::Common);
			    EXPECT_TRUE(Cmd.AliasingBarrier(First.mValue.Get(), Second.mValue.Get()));
			    ExpectBufferState(Cmd, *Second.mValue, EArdaRHIResourceState::Common);
			    EXPECT_TRUE(Cmd.WriteBuffer(*Second.mValue, &SecondPattern, sizeof(SecondPattern)));
			    ExpectBufferState(Cmd, *Second.mValue, EArdaRHIResourceState::Common);
			    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Second.mValue, Readback, 0, sizeof(SecondPattern)));
			    ExpectBufferState(Cmd, *Second.mValue, EArdaRHIResourceState::CopySource);
			    return {};
		    }));
		EXPECT_EQ(UnpackBytes<uint32_t>(Readback), SecondPattern);
	}

	void VerifyComputeArithmetic(const char* BackendName, const char* Artifact, const char* Entry)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		const bool bSubgroup = std::strcmp(Entry, "SubgroupCS") == 0;
		const bool bFloat16 = std::strcmp(Entry, "Float16CS") == 0;
		const uint64_t ByteSize = (bSubgroup ? 128u : 4u) * sizeof(uint32_t);
		auto Shader = LoadShader(*Device, BackendName, Artifact, Entry, EArdaRHIShaderStage::Compute);
		auto Output = Device->CreateBuffer(MakeUavBufferDesc(ByteSize));
		auto Layout =
		    MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::Compute, EArdaRHIBindingType::StructuredBufferUAV);
		ASSERT_TRUE(Shader && Output && Layout);
		auto Set =
		    MakeSingleBindingSet(*Device, Layout.mValue, EArdaRHIBindingType::StructuredBufferUAV, Output.mValue.Get());
		auto Pipeline = MakeComputePipeline(*Device, Shader.mValue, {Layout.mValue});
		ASSERT_TRUE(Set && Pipeline);

		eastl::vector<uint8_t> Bytes;
		const uint32_t Data[] = {bFloat16 ? 0x3fc00000u : 0xff030201u, bFloat16 ? 0x40200000u : 0x04030201u, 0, 0};
		ASSERT_TRUE(SubmitAndIdle(
		    *Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.WriteBuffer(*Output.mValue, Data, sizeof(Data)));
			    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    EXPECT_TRUE(Cmd.SetComputeState({Pipeline.mValue, {Set.mValue}}));
			    Cmd.Dispatch(1, 1, 1);
			    return Cmd.CopyBufferDeviceToHost(*Output.mValue, Bytes, 0, ByteSize);
		    },
		    EArdaRHIQueueType::Compute));

		ASSERT_EQ(Bytes.size(), ByteSize);
		eastl::vector<uint32_t> Values(ByteSize / sizeof(uint32_t));
		std::memcpy(Values.data(), Bytes.data(), Bytes.size());
		if (bSubgroup)
		{
			const auto Features = Device->GetFeatures();
			for (uint32_t Thread = 0; Thread < 64; ++Thread)
			{
				const uint32_t Width = Values[Thread * 2 + 1];
				ASSERT_GE(Width, Features->GetValueOr("shader.subgroup-min-size", 0));
				ASSERT_LE(Width, Features->GetValueOr("shader.subgroup-max-size", 0));
				const uint32_t First = (Thread / Width) * Width;
				const uint32_t Count = eastl::min(Width, 64u - First);
				EXPECT_EQ(Values[Thread * 2], Count * (2 * First + Count + 1) / 2);
			}
		}
		else if (bFloat16)
		{
			EXPECT_EQ(Values[2], 0x40700000u);
		}
		else
		{
			EXPECT_EQ(Values[2], 1041u);
			EXPECT_EQ(Values[3], 7u);
		}
	}

	void VerifyRuntimeDescriptorVersions(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		const auto Features = Device->GetFeatures();
		FArdaRHIBindlessLayoutDesc Desc;
		Desc.mVisibility = EArdaRHIShaderStage::Compute;
		Desc.mMaxCapacity = 4;
		Desc.mbUnbounded = Features->Supports("descriptor.unbounded-arrays");
		Desc.mbUpdateAfterBind = Features->Supports("descriptor.update-after-bind");
		Desc.mbVariableDescriptorCount = Features->Supports("descriptor.variable-count");
		Desc.mRegisterSpaces = {{0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
		auto Layout = Device->CreateBindlessLayout(Desc);
		ASSERT_TRUE(Layout);
		auto Table = Device->CreateDescriptorTable(Layout.mValue);
		ASSERT_TRUE(Table);

		eastl::vector<FArdaRHIBufferRef> Outputs;
		for (uint32_t I = 0; I < 3; ++I)
		{
			auto Out = Device->CreateBuffer(MakeUavBufferDesc(sizeof(uint32_t)));
			ASSERT_TRUE(Out);
			Outputs.push_back(Out.mValue);
		}
		const auto Write = [&](uint32_t Slot, uint32_t Idx)
		{
			return Device->WriteDescriptorTable(Table.mValue,
			    {0, Slot, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Outputs[Idx].Get()), {}});
		};
		ASSERT_TRUE(Write(0, 0) && Write(2, 1));
		auto Shader = LoadShader(*Device,
		    BackendName,
		    "ArdaRuntimeDescriptors",
		    "RuntimeDescriptorsCS",
		    EArdaRHIShaderStage::Compute);
		ASSERT_TRUE(Shader);
		auto Pipeline = MakeComputePipeline(*Device, Shader.mValue, {Layout.mValue});
		ASSERT_TRUE(Pipeline) << Pipeline.mStatus.mMessage.c_str();

		const FArdaRHIComputeState State{Pipeline.mValue, {FArdaRHIBindingSetRef(Table.mValue.Get())}};
		ASSERT_TRUE(SubmitAndIdle(
		    *Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    for (const auto& Out : Outputs)
			    {
				    EXPECT_TRUE(Cmd.ClearBufferUInt(*Out, 0));
				    EXPECT_TRUE(Cmd.SetBufferState(*Out, EArdaRHIResourceState::UnorderedAccess));
			    }
			    EXPECT_TRUE(Cmd.SetComputeState(State));
			    Cmd.Dispatch(2, 1, 1);
			    return {};
		    },
		    EArdaRHIQueueType::Graphics,
		    false));

		// Mutate without CPU/GPU wait: submitted descriptor version must remain alive.
		ASSERT_TRUE(Write(3, 2) && Write(2, 2) && Device->ResizeDescriptorTable(Table.mValue, 3, true));
		ASSERT_EQ(Table.mValue->GetCapacity(), 3u);
		eastl::vector<uint8_t> Before, After;
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Outputs[1], Before, 0, sizeof(uint32_t)));
			    EXPECT_TRUE(Cmd.SetComputeState(State));
			    Cmd.Dispatch(2, 1, 1);
			    return Cmd.CopyBufferDeviceToHost(*Outputs[2], After, 0, sizeof(uint32_t));
		    }));
		EXPECT_EQ(UnpackBytes<uint32_t>(Before), 0xA2DBu);
		EXPECT_EQ(UnpackBytes<uint32_t>(After), 0xA2DBu);
	}

	void VerifyBindlessDescriptorTable(const char* BackendName,
	    bool bDirectHeapIndexing = false,
	    bool bDescriptorBuffer = false)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		ASSERT_TRUE(Device->GetFeatures()->Supports("descriptor.bindless"));
		if (std::strcmp(BackendName, "native-d3d12") == 0)
		{
			FArdaRHIFeatureRequirements Reqs;
			Reqs.Require("descriptor.heap");
			ASSERT_TRUE(Device->RequireFeatures(Reqs));
		}
		if (bDirectHeapIndexing && !Device->GetFeatures()->Supports("descriptor.direct-resource-heap-indexing"))
		{
			GTEST_SKIP() << "Direct native resource-heap indexing is unavailable.";
		}

		auto Output = Device->CreateBuffer(MakeUavBufferDesc(sizeof(uint32_t)));
		FArdaRHIBindlessLayoutDesc LayoutDesc;
		LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
		LayoutDesc.mMaxCapacity = 4;
		LayoutDesc.mLayoutType = EArdaRHIBindlessLayoutType::MutableSrvUavCbv;
		LayoutDesc.mbDirectHeapIndexing = bDirectHeapIndexing;
		LayoutDesc.mbDescriptorBuffer = bDescriptorBuffer;
		LayoutDesc.mRegisterSpaces = {{0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
		auto Layout = Device->CreateBindlessLayout(LayoutDesc);
		ASSERT_TRUE(Output && Layout) << Layout.mStatus.mMessage.c_str();
		auto Table = Device->CreateDescriptorTable(Layout.mValue);
		ASSERT_TRUE(Table) << Table.mStatus.mMessage.c_str();
		EXPECT_EQ(Table.mValue->GetCapacity(), 4u);
		EXPECT_EQ(Table.mValue->GetFirstDescriptorIndexInHeap(), 0u);
		for (uint32_t El = 0; El < 4; ++El)
		{
			ASSERT_TRUE(Device->WriteDescriptorTable(Table.mValue,
			    {0, El, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Output.mValue.Get()), {}}));
		}

		auto Shader = LoadComputeShader(*Device, BackendName);
		ASSERT_TRUE(Shader);
		auto Pipeline = MakeComputePipeline(*Device, Shader.mValue, {Layout.mValue});
		ASSERT_TRUE(Pipeline) << Pipeline.mStatus.mMessage.c_str();

		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::UnorderedAccess);
			    EXPECT_TRUE(Cmd.SetComputeState({Pipeline.mValue, {FArdaRHIBindingSetRef(Table.mValue.Get())}}));
			    Cmd.Dispatch(1, 1, 1);
			    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Output.mValue, Readback, 0, sizeof(uint32_t)));
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::CopySource);
			    return {};
		    }));
		EXPECT_EQ(UnpackBytes<uint32_t>(Readback), 0xA2DAu);

		ASSERT_TRUE(Device->ResizeDescriptorTable(Table.mValue, 2, true));
		EXPECT_EQ(Table.mValue->GetCapacity(), 2u);
		EXPECT_EQ(
		    Device
		        ->WriteDescriptorTable(Table.mValue,
		            {0, 2, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Output.mValue.Get()), {}})
		        .mCode,
		    EArdaRHIResult::InvalidArgument);
	}

	void VerifyDirectResourceAndSamplerHeapIndexing(const char* BackendName, bool bDescriptorBuffer = false)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		const auto Features = Device->GetFeatures();
		if (bDescriptorBuffer ? !Features->Supports("descriptor.buffer")
		                      : (!Features->Supports("descriptor.direct-resource-heap-indexing") ||
		                            !Features->Supports("descriptor.direct-sampler-heap-indexing")))
		{
			GTEST_SKIP() << "Direct resource and sampler heaps are unavailable.";
		}

		auto Texture = Device->CreateTexture(MakeSimpleTexDesc(1,
		    1,
		    EArdaRHIFormat::RGBA8UNorm,
		    EArdaRHITextureUsage::ShaderResource | EArdaRHITextureUsage::RenderTarget,
		    EArdaRHIResourceState::RenderTarget));
		auto Output = Device->CreateBuffer(MakeUavBufferDesc(sizeof(uint32_t)));
		FArdaRHISamplerDesc SamplerDesc;
		SamplerDesc.mbMinFilter = SamplerDesc.mbMagFilter = SamplerDesc.mbMipFilter = false;
		auto Sampler = Device->CreateSampler(SamplerDesc);
		ASSERT_TRUE(Texture && Output && Sampler);

		FArdaRHIBindlessLayoutDesc ResDesc;
		ResDesc.mVisibility = EArdaRHIShaderStage::Compute;
		ResDesc.mMaxCapacity = 1;
		ResDesc.mbDirectHeapIndexing = !bDescriptorBuffer;
		ResDesc.mbDescriptorBuffer = bDescriptorBuffer;
		ResDesc.mLayoutType = EArdaRHIBindlessLayoutType::MutableSrvUavCbv;
		ResDesc.mRegisterSpaces = {{0, 1, EArdaRHIBindingType::TextureSRV},
		    {0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
		auto ResLayout = Device->CreateBindlessLayout(ResDesc);
		ASSERT_TRUE(ResLayout);
		auto ResTable = Device->CreateDescriptorTable(ResLayout.mValue);
		ASSERT_TRUE(ResTable);
		ASSERT_TRUE(Device->WriteDescriptorTable(ResTable.mValue,
		    {0, 0, EArdaRHIBindingType::TextureSRV, FArdaRHIResourceRef(Texture.mValue.Get()), {}}));
		ASSERT_TRUE(Device->WriteDescriptorTable(ResTable.mValue,
		    {0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Output.mValue.Get()), {}}));

		FArdaRHIBindlessLayoutDesc SampDesc = ResDesc;
		SampDesc.mRegisterSpace = 1;
		SampDesc.mLayoutType = EArdaRHIBindlessLayoutType::MutableSampler;
		SampDesc.mRegisterSpaces = {{0, 1, EArdaRHIBindingType::Sampler}};
		auto SampLayout = Device->CreateBindlessLayout(SampDesc);
		ASSERT_TRUE(SampLayout);
		auto SampTable = Device->CreateDescriptorTable(SampLayout.mValue);
		ASSERT_TRUE(SampTable);
		ASSERT_TRUE(Device->WriteDescriptorTable(SampTable.mValue,
		    {0, 0, EArdaRHIBindingType::Sampler, FArdaRHIResourceRef(Sampler.mValue.Get()), {}}));

		auto Shader = LoadShader(*Device,
		    BackendName,
		    "ArdaDirectHeapSamplerTest",
		    "DirectHeapSamplerTestCS",
		    EArdaRHIShaderStage::Compute);
		ASSERT_TRUE(Shader);
		auto Pipeline = MakeComputePipeline(*Device, Shader.mValue, {ResLayout.mValue, SampLayout.mValue});
		ASSERT_TRUE(Pipeline) << Pipeline.mStatus.mMessage.c_str();

		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.ClearTexture(*Texture.mValue, {}, {0.25f, 0.5f, 0.75f, 1.f}));
			    EXPECT_TRUE(Cmd.SetTextureState(*Texture.mValue, {}, EArdaRHIResourceState::ShaderResource));
			    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    EXPECT_TRUE(Cmd.SetComputeState({Pipeline.mValue,
			        {FArdaRHIBindingSetRef(ResTable.mValue.Get()), FArdaRHIBindingSetRef(SampTable.mValue.Get())}}));
			    Cmd.Dispatch(1, 1, 1);
			    return Cmd.CopyBufferDeviceToHost(*Output.mValue, Readback, 0, sizeof(uint32_t));
		    }));
		EXPECT_EQ(UnpackBytes<uint32_t>(Readback), 0x5A4Du);
	}

	void VerifyD3D12WorkGraphExecution()
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, "native-d3d12"))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		if (!Device->GetFeatures()->Supports("work-graph.dispatch"))
		{
			GTEST_SKIP() << "D3D12 work graphs are unavailable.";
		}

		auto Shader =
		    LoadShader(*Device, "native-d3d12", "ArdaWorkGraphTest", "WorkGraphMain", EArdaRHIShaderStage::WorkGraph);
		auto Layout =
		    MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::WorkGraph, EArdaRHIBindingType::StructuredBufferUAV);
		auto Output = Device->CreateBuffer(MakeUavBufferDesc(sizeof(uint32_t)));
		ASSERT_TRUE(Shader && Layout && Output);
		auto Set =
		    MakeSingleBindingSet(*Device, Layout.mValue, EArdaRHIBindingType::StructuredBufferUAV, Output.mValue.Get());
		FArdaRHIWorkGraphPipelineDesc PipeDesc;
		PipeDesc.mProgramName = "ArdaWorkGraphProgram";
		PipeDesc.mEntryPoint = "WorkGraphMain";
		PipeDesc.mShaders = {Shader.mValue};
		PipeDesc.mGlobalBindingLayouts = {Layout.mValue};
		PipeDesc.mMaxInputRecords = 4;
		auto Pipeline = Device->CreateWorkGraphPipeline(PipeDesc);
		ASSERT_TRUE(Set && Pipeline) << Pipeline.mStatus.mMessage.c_str();

		const uint32_t InputRecord = 0xB16B00B5u;
		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    EXPECT_TRUE(
			        Cmd.DispatchWorkGraph(*Pipeline.mValue, &InputRecord, 1, sizeof(InputRecord), {Set.mValue}));
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::UnorderedAccess);
			    return Cmd.CopyBufferDeviceToHost(*Output.mValue, Readback, 0, sizeof(uint32_t));
		    }));
		EXPECT_EQ(UnpackBytes<uint32_t>(Readback), InputRecord);
	}

	void VerifyRasterStageCapabilityAndExecution(const char* BackendName,
	    bool bTessellation,
	    bool bIndirectFirstInstance = false)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		FArdaRHIFeatureRequirements Reqs;
		Reqs.Require(bIndirectFirstInstance ? "command.indirect-first-instance"
		                                    : (bTessellation ? "shader.tessellation" : "shader.geometry"));
		ASSERT_TRUE(Device->RequireFeatures(Reqs));

		auto Vertex =
		    LoadShader(*Device, BackendName, "ArdaRasterStageVS", "RasterStageVS", EArdaRHIShaderStage::Vertex);
		auto Pixel = LoadShader(*Device, BackendName, "ArdaRasterStagePS", "RasterStagePS", EArdaRHIShaderStage::Pixel);
		ASSERT_TRUE(Vertex && Pixel);
		FArdaRHIGraphicsPipelineDesc PipeDesc;
		PipeDesc.mVertexShader = Vertex.mValue;
		PipeDesc.mPixelShader = Pixel.mValue;
		PipeDesc.mColorFormats = {EArdaRHIFormat::RGBA8UNorm};
		PipeDesc.mRasterState.mCullMode = EArdaRHICullMode::None;
		PipeDesc.mDepthStencilState.mbDepthTest = PipeDesc.mDepthStencilState.mbDepthWrite = false;
		if (bTessellation)
		{
			auto Hull =
			    LoadShader(*Device, BackendName, "ArdaRasterStageHS", "RasterStageHS", EArdaRHIShaderStage::Hull);
			auto Domain =
			    LoadShader(*Device, BackendName, "ArdaRasterStageDS", "RasterStageDS", EArdaRHIShaderStage::Domain);
			ASSERT_TRUE(Hull && Domain);
			PipeDesc.mHullShader = Hull.mValue;
			PipeDesc.mDomainShader = Domain.mValue;
			PipeDesc.mTopology = EArdaRHIPrimitiveTopology::PatchList;
			PipeDesc.mPatchControlPoints = 3;
		}
		else if (!bIndirectFirstInstance)
		{
			auto Geom =
			    LoadShader(*Device, BackendName, "ArdaRasterStageGS", "RasterStageGS", EArdaRHIShaderStage::Geometry);
			ASSERT_TRUE(Geom);
			PipeDesc.mGeometryShader = Geom.mValue;
		}
		auto Pipeline = Device->CreateGraphicsPipeline(PipeDesc);
		const auto TargetDesc = MakeSimpleTexDesc(4,
		    4,
		    EArdaRHIFormat::RGBA8UNorm,
		    EArdaRHITextureUsage::RenderTarget,
		    EArdaRHIResourceState::RenderTarget);
		auto Target = Device->CreateTexture(TargetDesc);
		ASSERT_TRUE(Pipeline && Target);
		auto Framebuffer = Device->CreateFramebuffer({{{Target.mValue, {}}}, {}});
		auto Readback = MakeStaging(*Device, TargetDesc, EArdaRHICpuAccess::Read);
		ASSERT_TRUE(Framebuffer && Readback);

		const auto Slice = MakeSlice(4, 4);
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.ClearTexture(*Target.mValue, {}, {0, 0, 0, 1}));
			    FArdaRHIGraphicsState State;
			    State.mPipeline = Pipeline.mValue;
			    State.mFramebuffer = Framebuffer.mValue;
			    State.mViewports = {{0, 4, 0, 4, 0, 1}};
			    State.mScissors = {{0, 4, 0, 4}};
			    FArdaRHIBufferRef Indirect;
			    if (bIndirectFirstInstance)
			    {
				    const uint32_t Args[] = {3, 1, 0, 7};
				    auto Buf = Device->CreateBuffer(MakeBufferDesc(sizeof(Args), EArdaRHIBufferUsage::Indirect));
				    EXPECT_TRUE(Buf && Cmd.WriteBuffer(*Buf.mValue, Args, sizeof(Args)) &&
				        Cmd.SetBufferState(*Buf.mValue, EArdaRHIResourceState::IndirectArgument));
				    Indirect = Buf.mValue;
			    }
			    EXPECT_TRUE(Cmd.SetGraphicsState(State));
			    if (Indirect)
			    {
				    EXPECT_TRUE(Cmd.DrawIndirect(*Indirect));
			    }
			    else
			    {
				    Cmd.Draw({3});
			    }
			    EXPECT_TRUE(Cmd.SetTextureState(*Target.mValue, {}, EArdaRHIResourceState::CopySource));
			    Cmd.CommitBarriers();
			    return Cmd.CopyTextureToStaging(*Readback.mValue, Slice, *Target.mValue, Slice);
		    }));

		auto Map = Device->MapStagingTexture(Readback.mValue, Slice, EArdaRHICpuAccess::Read);
		ASSERT_TRUE(Map && Map.mValue.mRowPitch >= 16u);
		for (uint32_t Y = 0; Y < 4; ++Y)
		{
			const auto* Row = static_cast<const uint8_t*>(Map.mValue.mData) + Y * Map.mValue.mRowPitch;
			for (uint32_t X = 0; X < 4; ++X)
			{
				EXPECT_NEAR(Row[X * 4], bIndirectFirstInstance ? 255 : 0, 1);
				EXPECT_NEAR(Row[X * 4 + 1], bIndirectFirstInstance ? 0 : 255, 1);
				EXPECT_NEAR(Row[X * 4 + 2], bTessellation ? 255 : 0, 1);
				EXPECT_EQ(Row[X * 4 + 3], 255u);
			}
		}
		ASSERT_TRUE(Device->UnmapStagingTexture(Readback.mValue));
	}

	void VerifyRasterStorageAndAtomics(const char* BackendName, bool bPixelStage)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		FArdaRHIFeatureRequirements Reqs;
		Reqs.Require(bPixelStage ? "shader.fragment-stores-and-atomics" : "shader.vertex-stores-and-atomics");
		ASSERT_TRUE(Device->RequireFeatures(Reqs));

		auto Vertex = LoadShader(*Device,
		    BackendName,
		    bPixelStage ? "ArdaRasterStageVS" : "ArdaRasterStorageVS",
		    bPixelStage ? "RasterStageVS" : "RasterStorageVS",
		    EArdaRHIShaderStage::Vertex);
		auto Pixel = LoadShader(*Device,
		    BackendName,
		    bPixelStage ? "ArdaRasterStoragePS" : "ArdaRasterStagePS",
		    bPixelStage ? "RasterStoragePS" : "RasterStagePS",
		    EArdaRHIShaderStage::Pixel);
		auto Layout = MakeSingleBindingLayout(*Device,
		    bPixelStage ? EArdaRHIShaderStage::Pixel : EArdaRHIShaderStage::Vertex,
		    EArdaRHIBindingType::StructuredBufferUAV);
		auto Output = Device->CreateBuffer(MakeUavBufferDesc(17 * sizeof(uint32_t)));
		auto Target = Device->CreateTexture(MakeSimpleTexDesc(4,
		    4,
		    EArdaRHIFormat::RGBA8UNorm,
		    EArdaRHITextureUsage::RenderTarget,
		    EArdaRHIResourceState::RenderTarget));
		ASSERT_TRUE(Vertex && Pixel && Layout && Output && Target);

		FArdaRHIGraphicsPipelineDesc PipeDesc;
		PipeDesc.mVertexShader = Vertex.mValue;
		PipeDesc.mPixelShader = Pixel.mValue;
		PipeDesc.mBindingLayouts = {Layout.mValue};
		PipeDesc.mColorFormats = {EArdaRHIFormat::RGBA8UNorm};
		PipeDesc.mRasterState.mCullMode = EArdaRHICullMode::None;
		PipeDesc.mDepthStencilState.mbDepthTest = PipeDesc.mDepthStencilState.mbDepthWrite = false;
		auto Pipeline = Device->CreateGraphicsPipeline(PipeDesc);
		auto Set =
		    MakeSingleBindingSet(*Device, Layout.mValue, EArdaRHIBindingType::StructuredBufferUAV, Output.mValue.Get());
		auto Framebuffer = Device->CreateFramebuffer({{{Target.mValue, {}}}, {}});
		ASSERT_TRUE(Pipeline && Set && Framebuffer);

		eastl::vector<uint8_t> Readback;
		const uint32_t Zero[17]{};
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.WriteBuffer(*Output.mValue, Zero, sizeof(Zero)));
			    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    FArdaRHIGraphicsState State;
			    State.mPipeline = Pipeline.mValue;
			    State.mFramebuffer = Framebuffer.mValue;
			    State.mBindings = {Set.mValue};
			    State.mViewports = {{0, 4, 0, 4, 0, 1}};
			    State.mScissors = {{0, 4, 0, 4}};
			    EXPECT_TRUE(Cmd.SetGraphicsState(State));
			    Cmd.Draw({3});
			    return Cmd.CopyBufferDeviceToHost(*Output.mValue, Readback, 0, sizeof(Zero));
		    }));
		const auto Values = UnpackBytes<std::array<uint32_t, 17>>(Readback);
		const uint32_t Count = bPixelStage ? 16u : 3u;
		EXPECT_GE(Values[0], Count);
		for (uint32_t I = 0; I < Count; ++I)
		{
			EXPECT_EQ(Values[I + 1], 0xface0000u + I);
		}
	}

	void VerifyMeshPipelineCapabilityAndExecution(const char* BackendName, bool bBundle = false)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		auto MeshShader =
		    LoadShader(*Device, BackendName, "ArdaMeshPipelineTestMS", "MeshPipelineTestMS", EArdaRHIShaderStage::Mesh);
		auto PixelShader = LoadShader(*Device,
		    BackendName,
		    bBundle ? "ArdaMeshTablePS" : "ArdaMeshPipelineTestPS",
		    bBundle ? "MeshTablePS" : "MeshPipelineTestPS",
		    EArdaRHIShaderStage::Pixel);
		ASSERT_TRUE(MeshShader && PixelShader);

		FArdaRHIMeshletPipelineDesc PipeDesc;
		PipeDesc.mMeshShader = MeshShader.mValue;
		PipeDesc.mPixelShader = PixelShader.mValue;
		PipeDesc.mColorFormats = {EArdaRHIFormat::RGBA8UNorm};
		PipeDesc.mRasterState.mCullMode = EArdaRHICullMode::None;
		PipeDesc.mDepthStencilState.mbDepthTest = PipeDesc.mDepthStencilState.mbDepthWrite = false;
		FArdaRHIDescriptorTableRef ColorTable;
		FArdaRHIBufferRef Colors;
		if (bBundle)
		{
			FArdaRHIBindlessLayoutDesc LayoutDesc;
			LayoutDesc.mVisibility = EArdaRHIShaderStage::Pixel;
			LayoutDesc.mMaxCapacity = 1;
			LayoutDesc.mRegisterSpaces = {{0, 1, EArdaRHIBindingType::StructuredBufferSRV}};
			auto Layout = Device->CreateBindlessLayout(LayoutDesc);
			ASSERT_TRUE(Layout);
			PipeDesc.mBindingLayouts.push_back(Layout.mValue);
			auto Table = Device->CreateDescriptorTable(Layout.mValue);
			auto Buf = Device->CreateBuffer(MakeBufferDesc(sizeof(float) * 4,
			    EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::ShaderResource,
			    sizeof(float) * 4));
			ASSERT_TRUE(Table && Buf);
			ColorTable = Table.mValue;
			Colors = Buf.mValue;
			ASSERT_TRUE(Device->WriteDescriptorTable(ColorTable,
			    {0, 0, EArdaRHIBindingType::StructuredBufferSRV, FArdaRHIResourceRef(Colors.Get()), {}}));
		}
		auto Pipeline = Device->CreateMeshletPipeline(PipeDesc);
		if (!Device->GetFeatures()->Supports("shader.mesh"))
		{
			EXPECT_EQ(Pipeline.mStatus.mCode, EArdaRHIResult::Unsupported);
			return;
		}
		ASSERT_TRUE(Pipeline) << Pipeline.mStatus.mMessage.c_str();

		const auto TargetDesc = MakeSimpleTexDesc(4,
		    4,
		    EArdaRHIFormat::RGBA8UNorm,
		    EArdaRHITextureUsage::RenderTarget,
		    EArdaRHIResourceState::RenderTarget);
		auto Target = Device->CreateTexture(TargetDesc);
		ASSERT_TRUE(Target);
		auto Framebuffer = Device->CreateFramebuffer({{{Target.mValue, {}}}, {}});
		auto Readback = MakeStaging(*Device, TargetDesc, EArdaRHICpuAccess::Read);
		ASSERT_TRUE(Framebuffer && Readback);

		const auto Slice = MakeSlice(4, 4);
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    Cmd.SetAutomaticBarriers(false);
			    EXPECT_TRUE(Cmd.BeginTrackingTextureState(*Target.mValue, {}, EArdaRHIResourceState::RenderTarget));
			    ExpectTextureState(Cmd, *Target.mValue, {}, EArdaRHIResourceState::RenderTarget);
			    EXPECT_TRUE(Cmd.ClearTexture(*Target.mValue, {}, {0.f, 0.f, 0.f, 1.f}));
			    ExpectTextureState(Cmd, *Target.mValue, {}, EArdaRHIResourceState::RenderTarget);
			    FArdaRHIMeshletState State;
			    State.mPipeline = Pipeline.mValue;
			    State.mFramebuffer = Framebuffer.mValue;
			    State.mViewports = {{0.f, 4.f, 0.f, 4.f, 0.f, 1.f}};
			    State.mScissors = {{0, 4, 0, 4}};
			    if (bBundle)
			    {
				    const float Color[] = {0, 1, 0, 1};
				    EXPECT_TRUE(Cmd.WriteBuffer(*Colors, Color, sizeof(Color)));
				    EXPECT_TRUE(Cmd.SetBufferState(*Colors, EArdaRHIResourceState::ShaderResource));
				    State.mBindings = {FArdaRHIBindingSetRef(ColorTable.Get())};
			    }
			    EXPECT_TRUE(Cmd.SetMeshletState(State));
			    EXPECT_TRUE(Cmd.DispatchMesh(1, 1, 1));
			    ExpectTextureState(Cmd, *Target.mValue, {}, EArdaRHIResourceState::RenderTarget);
			    FArdaRHITextureTransitionDesc ToReadback;
			    ToReadback.mStateBefore = EArdaRHIResourceState::RenderTarget;
			    ToReadback.mStateAfter = EArdaRHIResourceState::CopySource;
			    ToReadback.mSourcePipelines = EArdaRHIPipeline::Graphics;
			    ToReadback.mDestinationPipelines = EArdaRHIPipeline::Copy;
			    EXPECT_TRUE(Cmd.TransitionTexture(*Target.mValue, ToReadback));
			    ExpectTextureState(Cmd, *Target.mValue, {}, EArdaRHIResourceState::CopySource);
			    EXPECT_TRUE(Cmd.CopyTextureToStaging(*Readback.mValue, Slice, *Target.mValue, Slice));
			    ExpectTextureState(Cmd, *Target.mValue, {}, EArdaRHIResourceState::CopySource);
			    return {};
		    }));

		auto Map = Device->MapStagingTexture(Readback.mValue, Slice, EArdaRHICpuAccess::Read);
		ASSERT_TRUE(Map && Map.mValue.mRowPitch >= 16u);
		const auto* Center = static_cast<const uint8_t*>(Map.mValue.mData) + 2u * Map.mValue.mRowPitch + 8u;
		EXPECT_LE(Center[0], 1u);
		EXPECT_GE(Center[1], 254u);
		EXPECT_LE(Center[2], 1u);
		EXPECT_EQ(Center[3], 255u);
		ASSERT_TRUE(Device->UnmapStagingTexture(Readback.mValue));
	}

	void VerifyQueueBreadth(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		const auto Features = Device->GetFeatures();
		const bool bD3D12 = std::strcmp(BackendName, "native-d3d12") == 0;
		if (bD3D12)
		{
			FArdaRHIFeatureRequirements Reqs;
			Reqs.Require("synchronization.timeline-semaphore");
			Reqs.Require("queue.gpu-waits");
			ASSERT_TRUE(Device->RequireFeatures(Reqs));
		}

		if (Features->Supports("queue.copy"))
		{
			auto BufDesc = MakeBufferDesc(sizeof(uint32_t), EArdaRHIBufferUsage::None);
			BufDesc.mInitialState = EArdaRHIResourceState::Common;
			auto Source = Device->CreateBuffer(BufDesc);
			auto Destination = Device->CreateBuffer(BufDesc);
			auto CopyCmd = Device->CreateCommandList(EArdaRHIQueueType::Copy);
			ASSERT_TRUE(Source && Destination && CopyCmd && CopyCmd.mValue->Open());
			const uint32_t Expected = 0xC0A1C0A1u;
			ASSERT_TRUE(CopyCmd.mValue->WriteBuffer(*Source.mValue, &Expected, sizeof(Expected)));
			ExpectBufferState(*CopyCmd.mValue, *Source.mValue, EArdaRHIResourceState::Common);
			FArdaRHIBufferTransitionDesc Tr;
			Tr.mStateBefore = EArdaRHIResourceState::Common;
			Tr.mStateAfter = EArdaRHIResourceState::CopySource;
			Tr.mSourcePipelines = EArdaRHIPipeline::Graphics;
			Tr.mDestinationPipelines = EArdaRHIPipeline::Copy;
			ASSERT_TRUE(CopyCmd.mValue->TransitionBuffer(*Source.mValue, Tr));
			Tr.mStateAfter = EArdaRHIResourceState::CopyDest;
			ASSERT_TRUE(CopyCmd.mValue->TransitionBuffer(*Destination.mValue, Tr));
			ExpectBufferState(*CopyCmd.mValue, *Source.mValue, EArdaRHIResourceState::CopySource);
			ExpectBufferState(*CopyCmd.mValue, *Destination.mValue, EArdaRHIResourceState::CopyDest);
			ASSERT_TRUE(CopyCmd.mValue->CopyBuffer(*Destination.mValue, 0, *Source.mValue, 0, sizeof(Expected)));
			ExpectBufferState(*CopyCmd.mValue, *Source.mValue, EArdaRHIResourceState::CopySource);
			ExpectBufferState(*CopyCmd.mValue, *Destination.mValue, EArdaRHIResourceState::CopyDest);
			ASSERT_TRUE(CopyCmd.mValue->Close());
			auto Submission = Device->ExecuteCommandList(CopyCmd.mValue);
			ASSERT_TRUE(Submission);
			ASSERT_TRUE(Device->QueueWait(EArdaRHIQueueType::Graphics, EArdaRHIQueueType::Copy, Submission.mValue));

			eastl::vector<uint8_t> Readback;
			ASSERT_TRUE(SubmitAndIdle(
			    *Device,
			    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
			    {
				    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Destination.mValue, Readback, 0, sizeof(Expected)));
				    ExpectBufferState(Cmd, *Destination.mValue, EArdaRHIResourceState::CopySource);
				    return {};
			    },
			    EArdaRHIQueueType::Graphics,
			    false));
			EXPECT_EQ(UnpackBytes<uint32_t>(Readback), Expected);
			if (bD3D12)
			{
				const auto Completed = Device->PollSubmission(Submission.mValue);
				ASSERT_TRUE(Completed && Completed.mValue);
			}
		}
		else
		{
			EXPECT_EQ(Device->CreateCommandList(EArdaRHIQueueType::Copy).mStatus.mCode, EArdaRHIResult::Unsupported);
		}

		if (Features->Supports("queue.compute"))
		{
			auto Output = Device->CreateBuffer(MakeUavBufferDesc(sizeof(uint32_t)));
			auto Shader = LoadComputeShader(*Device, BackendName);
			auto Layout = MakeSingleBindingLayout(*Device,
			    EArdaRHIShaderStage::Compute,
			    EArdaRHIBindingType::StructuredBufferUAV);
			ASSERT_TRUE(Output && Shader && Layout);
			auto Set = MakeSingleBindingSet(*Device,
			    Layout.mValue,
			    EArdaRHIBindingType::StructuredBufferUAV,
			    Output.mValue.Get());
			auto Pipeline = MakeComputePipeline(*Device, Shader.mValue, {Layout.mValue});
			ASSERT_TRUE(Set && Pipeline);
			eastl::vector<uint8_t> Readback;
			ASSERT_TRUE(SubmitAndIdle(
			    *Device,
			    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
			    {
				    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
				    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::UnorderedAccess);
				    EXPECT_TRUE(Cmd.SetComputeState({Pipeline.mValue, {Set.mValue}}));
				    Cmd.Dispatch(1, 1, 1);
				    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Output.mValue, Readback, 0, sizeof(uint32_t)));
				    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::CopySource);
				    return {};
			    },
			    EArdaRHIQueueType::Compute,
			    false));
			EXPECT_EQ(UnpackBytes<uint32_t>(Readback), 0xA2DAu);
		}
		else
		{
			EXPECT_EQ(Device->CreateCommandList(EArdaRHIQueueType::Compute).mStatus.mCode, EArdaRHIResult::Unsupported);
		}
	}

	void VerifyRayTracingPipelineCapabilityAndExecution(const char* BackendName, bool bLocalDescriptors = false)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		auto RayGen =
		    LoadShader(*Device, BackendName, "ArdaRayTracingTest", "RayGen", EArdaRHIShaderStage::RayGeneration);
		ASSERT_TRUE(RayGen);
		TArdaRHIResult<FArdaRHIBindingLayoutRef> Layout;
		if (bLocalDescriptors)
		{
			if (!Device->GetFeatures()->Supports("descriptor.direct-resource-heap-indexing"))
			{
				GTEST_SKIP() << "Local direct-heap descriptors are unavailable.";
			}
			FArdaRHIBindlessLayoutDesc Bindless;
			Bindless.mVisibility = EArdaRHIShaderStage::AllRayTracing;
			Bindless.mMaxCapacity = 1;
			Bindless.mbDirectHeapIndexing = true;
			Bindless.mRegisterSpaces = {{0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
			Layout = Device->CreateBindlessLayout(Bindless);
		}
		else
		{
			Layout = MakeSingleBindingLayout(*Device,
			    EArdaRHIShaderStage::AllRayTracing,
			    EArdaRHIBindingType::StructuredBufferUAV);
		}
		ASSERT_TRUE(Layout);

		FArdaRHIRayTracingPipelineDesc PipeDesc;
		PipeDesc.mShaders.push_back(
		    {"RayGen", RayGen.mValue, bLocalDescriptors ? Layout.mValue : FArdaRHIBindingLayoutRef{}});
		if (!bLocalDescriptors)
		{
			PipeDesc.mGlobalBindingLayouts.push_back(Layout.mValue);
		}
		PipeDesc.mMaxPayloadSize = sizeof(uint32_t);
		PipeDesc.mMaxRecursionDepth = 1;
		auto Pipeline = Device->CreateRayTracingPipeline(PipeDesc);
		if (!Device->GetFeatures()->Supports("ray-tracing.pipeline"))
		{
			EXPECT_EQ(Pipeline.mStatus.mCode, EArdaRHIResult::Unsupported);
			return;
		}
		EXPECT_GT(Device->GetFeatures()->GetValueOr("ray-tracing.max-dispatch-invocations", 0), 0u);
		ASSERT_TRUE(Pipeline) << Pipeline.mStatus.mMessage.c_str();

		auto Output = Device->CreateBuffer(MakeUavBufferDesc(sizeof(uint32_t)));
		ASSERT_TRUE(Output);
		FArdaRHIBindingSetRef BindingSet;
		if (bLocalDescriptors)
		{
			auto Table = Device->CreateDescriptorTable(Layout.mValue);
			ASSERT_TRUE(Table &&
			    Device->WriteDescriptorTable(Table.mValue,
			        {0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Output.mValue.Get()), {}}));
			BindingSet = Table.mValue;
		}
		else
		{
			auto Set = MakeSingleBindingSet(*Device,
			    Layout.mValue,
			    EArdaRHIBindingType::StructuredBufferUAV,
			    Output.mValue.Get());
			ASSERT_TRUE(Set);
			BindingSet = Set.mValue;
		}

		FArdaRHIShaderTableDesc TableDesc;
		TableDesc.mMaxEntries = 1;
		auto ShaderTable = Device->CreateShaderTable(Pipeline.mValue, TableDesc);
		ASSERT_TRUE(ShaderTable);
		FArdaRHIShaderTableRecordDesc Rec{EArdaRHIShaderTableRecordType::RayGeneration, 0, "RayGen"};
		if (bLocalDescriptors)
		{
			Rec.mBindings = BindingSet;
		}
		ASSERT_TRUE(
		    Device->SetShaderTableRecord(ShaderTable.mValue, Rec) && Device->CommitShaderTable(ShaderTable.mValue));
		EXPECT_EQ(ShaderTable.mValue->GetEntryCount(), 1u);

		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(SubmitAndIdle(
		    *Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::UnorderedAccess);
			    FArdaRHIRayTracingState State;
			    State.mShaderTable = ShaderTable.mValue;
			    if (!bLocalDescriptors)
			    {
				    State.mBindings.push_back(BindingSet);
			    }
			    EXPECT_TRUE(Cmd.SetRayTracingState(State));
			    EXPECT_EQ(Cmd.DispatchRays(UINT32_MAX, 2, 1).mCode, EArdaRHIResult::InvalidArgument);
			    EXPECT_TRUE(Cmd.DispatchRays(1, 1, 1));
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::UnorderedAccess);
			    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Output.mValue, Readback, 0, sizeof(uint32_t)));
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::CopySource);
			    return {};
		    },
		    EArdaRHIQueueType::Graphics,
		    false));
		EXPECT_EQ(UnpackBytes<uint32_t>(Readback), 0xA11CEu);
	}

	void VerifyAccelerationStructureLifecycleAndStateParity(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		const auto Features = Device->GetFeatures();
		if (!Features->Supports("ray-tracing.acceleration-structure"))
		{
			GTEST_SKIP() << "Native acceleration structures unavailable.";
		}
		for (const char* F : {"ray-tracing.bottom-level-acceleration-structure",
		         "ray-tracing.top-level-acceleration-structure",
		         "ray-tracing.acceleration-structure-update",
		         "ray-tracing.acceleration-structure-compaction"})
		{
			EXPECT_TRUE(Features->Supports(F)) << F;
		}
		EXPECT_GT(Features->GetValueOr("ray-tracing.acceleration-structure-alignment", 0), 0u);

		const float Vertices[9] = {-1.f, -1.f, 0.f, 0.f, 1.f, 0.f, 1.f, -1.f, 0.f};
		const auto Flags = EArdaRHIAccelStructBuildFlags::AllowUpdate | EArdaRHIAccelStructBuildFlags::AllowCompaction |
		    EArdaRHIAccelStructBuildFlags::PreferFastTrace;
		FArdaRHIBufferRef VertexBuf;
		FArdaRHIRayTracingGeometryDesc Geom;
		FArdaRHIAccelStructRef Blas;
		CreateTriangleBlas(*Device, Vertices, Flags, VertexBuf, Geom, Blas);
		ASSERT_TRUE(Blas);

		FArdaRHIAccelStructDesc BlasDesc;
		BlasDesc.mBottomLevelGeometries.push_back(Geom);
		BlasDesc.mBuildFlags = Flags;
		const auto BlasReqs = Device->GetAccelStructBuildMemoryRequirements(BlasDesc);
		ASSERT_TRUE(BlasReqs);
		EXPECT_GT(BlasReqs.mValue.mResultSize, 0u);
		EXPECT_GT(BlasReqs.mValue.mBuildScratchSize, 0u);
		EXPECT_NE(Blas->GetDeviceAddress(), 0u);
		EXPECT_EQ(Blas->GetBuildState(), EArdaRHIAccelStructBuildState::Unbuilt);

		auto Tlas = CreateSingleInstanceTlas(*Device, Flags);
		ASSERT_TRUE(Tlas);

		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.WriteBuffer(*VertexBuf, Vertices, sizeof(Vertices), 0));
			    EXPECT_TRUE(Cmd.BuildBottomLevelAccelStruct(*Blas, {Geom}, Flags));
			    ExpectStateMatch(Cmd.QueryAccelStructState(*Blas), EArdaRHIResourceState::AccelStructRead);
			    FArdaRHIRayTracingInstanceDesc Inst;
			    Inst.mBottomLevelAccelStruct = Blas;
			    EXPECT_TRUE(Cmd.BuildTopLevelAccelStruct(*Tlas.mValue, {Inst}, Flags));
			    auto TlasState = Cmd.QueryAccelStructState(*Tlas.mValue);
			    EXPECT_TRUE(
			        TlasState && TlasState.mValue.IsConsistent() && TlasState.mValue.mNative.mbNativeCompatible);
			    return {};
		    }));
		EXPECT_EQ(Blas->GetBuildState(), EArdaRHIAccelStructBuildState::Built);
		EXPECT_EQ(Tlas.mValue->GetBuildState(), EArdaRHIAccelStructBuildState::Built);

		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.BuildBottomLevelAccelStruct(*Blas,
			        {Geom},
			        Flags | EArdaRHIAccelStructBuildFlags::PerformUpdate));
			    auto S = Cmd.QueryAccelStructState(*Blas);
			    EXPECT_TRUE(
			        S && S.mValue.IsConsistent() && S.mValue.mFacadeState == EArdaRHIResourceState::AccelStructRead);
			    return {};
		    }));
		EXPECT_EQ(Blas->GetBuildState(), EArdaRHIAccelStructBuildState::Updated);

		const auto CompactedSize = Device->GetAccelStructCompactedSize(Blas);
		ASSERT_TRUE(CompactedSize);
		EXPECT_GT(CompactedSize.mValue, 0u);
		EXPECT_LE(CompactedSize.mValue, BlasReqs.mValue.mResultSize);
		BlasDesc.mResultSizeOverride = CompactedSize.mValue;
		auto CompactBlas = Device->CreateAccelStruct(BlasDesc);
		ASSERT_TRUE(CompactBlas);
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.CompactAccelStruct(*CompactBlas.mValue, *Blas));
			    auto S = Cmd.QueryAccelStructState(*CompactBlas.mValue);
			    EXPECT_TRUE(
			        S && S.mValue.IsConsistent() && S.mValue.mFacadeState == EArdaRHIResourceState::AccelStructRead);
			    return {};
		    }));
		EXPECT_TRUE(CompactBlas.mValue->IsCompacted());
		EXPECT_EQ(CompactBlas.mValue->GetBuildState(), EArdaRHIAccelStructBuildState::Compacted);
	}

	void VerifyRayTracingSceneHitGroupsLocalArgumentsAndIndirect(const char* BackendName,
	    bool bInlineQuery = false,
	    bool bInstanceBuffer = false)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		const auto Features = Device->GetFeatures();
		if (!Features->Supports("ray-tracing.pipeline") || !Features->Supports("ray-tracing.acceleration-structure") ||
		    !Features->Supports("ray-tracing.indirect-dispatch") ||
		    !Features->Supports("ray-tracing.local-shader-table-arguments"))
		{
			GTEST_SKIP() << "Native scene tracing, indirect dispatch, or local SBT arguments are unavailable.";
		}

		auto RayGen = LoadShader(*Device,
		    BackendName,
		    "ArdaLocalRayTracingTest",
		    "KnownSceneRayGen",
		    EArdaRHIShaderStage::RayGeneration);
		auto Miss = LoadShader(*Device, BackendName, "ArdaLocalRayTracingTest", "KnownMiss", EArdaRHIShaderStage::Miss);
		auto Hit = LoadShader(*Device,
		    BackendName,
		    "ArdaLocalRayTracingTest",
		    "KnownClosestHit",
		    EArdaRHIShaderStage::ClosestHit);
		ASSERT_TRUE(RayGen && Miss && Hit);

		// Asymmetric affine matrix at the Eigen-to-native TLAS instance boundary.
		FArdaAffineTransform3f ObjectToWorld = FArdaAffineTransform3f::Identity();
		ObjectToWorld.matrix() << 2.f, 0.25f, 0.5f, 7.f, -0.5f, 1.5f, 0.25f, -3.f, 0.125f, -0.25f, 0.75f, 2.f, 0.f, 0.f,
		    0.f, 1.f;
		const FArdaAffineTransform3f WorldToObject = ObjectToWorld.inverse();
		const FArdaVector3f WorldVerts[] = {{-1.f, -1.f, 0.f}, {0.f, 1.f, 0.f}, {1.f, -1.f, 0.f}};
		float Vertices[9];
		for (size_t I = 0; I < 3; ++I)
		{
			const FArdaVector3f Pos = WorldToObject * WorldVerts[I];
			std::memcpy(Vertices + I * 3, Pos.data(), sizeof(float) * 3);
		}
		const auto BlasFlags = EArdaRHIAccelStructBuildFlags::AllowUpdate |
		    EArdaRHIAccelStructBuildFlags::AllowCompaction | EArdaRHIAccelStructBuildFlags::PreferFastTrace;
		const auto TlasFlags =
		    EArdaRHIAccelStructBuildFlags::AllowUpdate | EArdaRHIAccelStructBuildFlags::PreferFastTrace;
		FArdaRHIBufferRef VertexBuf;
		FArdaRHIRayTracingGeometryDesc Geom;
		FArdaRHIAccelStructRef Blas;
		CreateTriangleBlas(*Device, Vertices, BlasFlags, VertexBuf, Geom, Blas);
		auto Tlas = CreateSingleInstanceTlas(*Device, TlasFlags);
		ASSERT_TRUE(Blas && Tlas);

		FArdaRHIBindlessLayoutDesc BindlessDesc;
		BindlessDesc.mVisibility = EArdaRHIShaderStage::AllRayTracing | EArdaRHIShaderStage::Compute;
		BindlessDesc.mMaxCapacity = 1;
		BindlessDesc.mRegisterSpaces = {{0, 1, EArdaRHIBindingType::RayTracingAccelStruct},
		    {0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
		auto Layout = Device->CreateBindlessLayout(BindlessDesc);
		FArdaRHIBindingLayoutDesc LocalDesc;
		LocalDesc.mVisibility = EArdaRHIShaderStage::AllRayTracing;
		LocalDesc.mRegisterSpace = 1;
		LocalDesc.mItems = {{0, sizeof(uint32_t), EArdaRHIBindingType::PushConstants}};
		auto LocalLayout = Device->CreateBindingLayout(LocalDesc);
		ASSERT_TRUE(Layout && LocalLayout);

		FArdaRHIRayTracingPipelineDesc PipeDesc;
		PipeDesc.mShaders = {{"KnownSceneRayGen", RayGen.mValue, LocalLayout.mValue},
		    {"KnownMiss", Miss.mValue, LocalLayout.mValue}};
		FArdaRHIRayTracingHitGroupDesc HitGroup;
		HitGroup.mExportName = "KnownHitGroup";
		HitGroup.mClosestHitShader = Hit.mValue;
		HitGroup.mLocalBindingLayout = LocalLayout.mValue;
		PipeDesc.mHitGroups = {HitGroup};
		PipeDesc.mGlobalBindingLayouts = {Layout.mValue};
		PipeDesc.mMaxPayloadSize = sizeof(uint32_t);
		PipeDesc.mMaxRecursionDepth = 1;
		auto Pipeline = Device->CreateRayTracingPipeline(PipeDesc);
		auto Output = Device->CreateBuffer(MakeUavBufferDesc(sizeof(uint32_t) * 2u));
		auto Table = Device->CreateDescriptorTable(Layout.mValue);
		ASSERT_TRUE(Pipeline && Output && Table);
		ASSERT_TRUE(Device->WriteDescriptorTable(Table.mValue,
		    {0, 0, EArdaRHIBindingType::RayTracingAccelStruct, FArdaRHIResourceRef(Tlas.mValue.Get()), {}}));
		ASSERT_TRUE(Device->WriteDescriptorTable(Table.mValue,
		    {0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Output.mValue.Get()), {}}));
		FArdaRHIBindingSetRef BindingSet(Table.mValue.Get());

		FArdaRHIShaderTableDesc SbtDesc;
		SbtDesc.mMaxEntries = 3;
		SbtDesc.mMaxLocalArgumentBytes = sizeof(uint32_t);
		SbtDesc.mbPersistent = true;
		auto ShaderTable = Device->CreateShaderTable(Pipeline.mValue, SbtDesc);
		ASSERT_TRUE(ShaderTable);
		const auto WriteRec = [&](uint32_t Idx, EArdaRHIShaderTableRecordType Type, const char* Export, uint32_t Val)
		{
			FArdaRHIShaderTableRecordDesc Rec{Type, Idx, Export};
			Rec.mLocalArguments.resize(sizeof(Val));
			std::memcpy(Rec.mLocalArguments.data(), &Val, sizeof(Val));
			return Device->SetShaderTableRecord(ShaderTable.mValue, Rec);
		};
		ASSERT_TRUE(WriteRec(0, EArdaRHIShaderTableRecordType::RayGeneration, "KnownSceneRayGen", 0x11111111u) &&
		    WriteRec(1, EArdaRHIShaderTableRecordType::Miss, "KnownMiss", 0x22222222u) &&
		    WriteRec(2, EArdaRHIShaderTableRecordType::HitGroup, "KnownHitGroup", 0x33333333u) &&
		    Device->CommitShaderTable(ShaderTable.mValue));
		EXPECT_EQ(ShaderTable.mValue->GetEntryCount(), 3u);
		FArdaRHIShaderTableRecordDesc Oversized{EArdaRHIShaderTableRecordType::HitGroup, 2, "KnownHitGroup"};
		Oversized.mLocalArguments.resize(sizeof(uint64_t));
		EXPECT_EQ(Device->SetShaderTableRecord(ShaderTable.mValue, Oversized).mCode, EArdaRHIResult::InvalidArgument);

		const uint32_t Dims[3] = {2, 1, 1};
		auto IndDesc = MakeBufferDesc(sizeof(Dims), EArdaRHIBufferUsage::Indirect);
		IndDesc.mInitialState = EArdaRHIResourceState::Common;
		auto Indirect = Device->CreateBuffer(IndDesc);
		ASSERT_TRUE(Indirect);

		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(SubmitAndIdle(
		    *Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.WriteBuffer(*VertexBuf, Vertices, sizeof(Vertices), 0));
			    EXPECT_TRUE(Cmd.BuildBottomLevelAccelStruct(*Blas, {Geom}, BlasFlags));
			    FArdaRHIRayTracingInstanceDesc Inst;
			    Inst.mTransform = ObjectToWorld.matrix().topRows<3>();
			    Inst.mBottomLevelAccelStruct = Blas;
			    for (float Bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
			    {
				    auto Invalid = Inst;
				    Invalid.mTransform(1, 2) = Bad;
				    EXPECT_EQ(Cmd.BuildTopLevelAccelStruct(*Tlas.mValue, {Invalid}, TlasFlags).mCode,
				        EArdaRHIResult::InvalidArgument);
			    }
			    if (bInstanceBuffer)
			    {
				    struct FArdaNativeInstance
				    {
					    float mTransform[12]{};
					    uint32_t mIdAndMask = 0xff000000, mContributionAndFlags = 0;
					    uint64_t mBlasAddress = 0;
				    } Native;
				    static_assert(sizeof(Native) == 64);
				    std::memcpy(Native.mTransform, Inst.mTransform.data(), sizeof(Native.mTransform));
				    Native.mBlasAddress = Blas->GetDeviceAddress();
				    EXPECT_NE(Native.mBlasAddress, 0u);
				    auto Instances = Device->CreateBuffer(
				        MakeBufferDesc(sizeof(Native), EArdaRHIBufferUsage::AccelStructBuildInput));
				    EXPECT_TRUE(Instances && Cmd.WriteBuffer(*Instances.mValue, &Native, sizeof(Native)) &&
				        Cmd.SetBufferState(*Instances.mValue, EArdaRHIResourceState::AccelStructBuildInput) &&
				        Cmd.BuildTopLevelAccelStructFromBuffer(*Tlas.mValue, *Instances.mValue, 0, 1, TlasFlags));
				    EXPECT_EQ(
				        Cmd.BuildTopLevelAccelStructFromBuffer(*Tlas.mValue, *Instances.mValue, 16, 1, TlasFlags).mCode,
				        EArdaRHIResult::InvalidArgument);
			    }
			    else
			    {
				    EXPECT_TRUE(Cmd.BuildTopLevelAccelStruct(*Tlas.mValue, {Inst}, TlasFlags));
			    }
			    auto BS = Cmd.QueryAccelStructState(*Blas), TS = Cmd.QueryAccelStructState(*Tlas.mValue);
			    EXPECT_TRUE(BS && TS && BS.mValue.IsConsistent() && TS.mValue.IsConsistent());
			    EXPECT_EQ(BS.mValue.mFacadeState, EArdaRHIResourceState::AccelStructRead);
			    EXPECT_EQ(TS.mValue.mFacadeState, EArdaRHIResourceState::AccelStructRead);
			    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    EXPECT_TRUE(Cmd.WriteBuffer(*Indirect.mValue, Dims, sizeof(Dims), 0));
			    EXPECT_TRUE(Cmd.SetBufferState(*Indirect.mValue, EArdaRHIResourceState::IndirectArgument));
			    ExpectBufferState(Cmd, *Indirect.mValue, EArdaRHIResourceState::IndirectArgument);
			    if (bInlineQuery)
			    {
				    auto Cs = LoadShader(*Device,
				        BackendName,
				        "ArdaInlineRayQuery",
				        "InlineRayQueryCS",
				        EArdaRHIShaderStage::Compute);
				    auto Compute = Cs ? MakeComputePipeline(*Device, Cs.mValue, {Layout.mValue})
				                      : TArdaRHIResult<FArdaRHIComputePipelineRef>{};
				    EXPECT_TRUE(Cs && Compute && Cmd.SetComputeState({Compute.mValue, {BindingSet}}));
				    Cmd.Dispatch(2, 1, 1);
			    }
			    else
			    {
				    EXPECT_TRUE(Cmd.SetRayTracingState({ShaderTable.mValue, {BindingSet}}));
				    EXPECT_TRUE(Cmd.DispatchRaysIndirect(*Indirect.mValue));
			    }
			    ExpectBufferState(Cmd, *Indirect.mValue, EArdaRHIResourceState::IndirectArgument);
			    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Output.mValue, Readback, 0, sizeof(uint32_t) * 2u));
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::CopySource);
			    return {};
		    },
		    EArdaRHIQueueType::Graphics,
		    false));
		const auto Actual = UnpackBytes<std::array<uint32_t, 2>>(Readback);
		EXPECT_EQ(Actual[0], 0xC105E57u);
		EXPECT_EQ(Actual[1], 0xB055u);
	}

	void VerifyVulkanOpacityMicromapLifecycleAndStateParity()
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, "native-vulkan"))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		if (!Device->GetFeatures()->Supports("ray-tracing.opacity-micromap"))
		{
			GTEST_SKIP() << "VK_EXT_opacity_micromap is unavailable.";
		}

		auto InDesc = MakeBufferDesc(256, EArdaRHIBufferUsage::OpacityMicromapBuildInput);
		InDesc.mCpuAccess = EArdaRHICpuAccess::Write;
		InDesc.mInitialState = EArdaRHIResourceState::OpacityMicromapBuildInput;
		auto Input = Device->CreateBuffer(InDesc);
		auto Triangles = Device->CreateBuffer(InDesc);
		ASSERT_TRUE(Input && Triangles);

		FArdaRHIOpacityMicromapDesc Desc;
		Desc.mCounts = {{1, 0, EArdaRHIOpacityMicromapFormat::TwoState}};
		Desc.mInputBuffer = Input.mValue;
		Desc.mPerMicromapDescBuffer = Triangles.mValue;
		Desc.mFlags = EArdaRHIOpacityMicromapBuildFlags::FastTrace | EArdaRHIOpacityMicromapBuildFlags::AllowCompaction;
		auto Micromap = Device->CreateOpacityMicromap(Desc);
		ASSERT_TRUE(Micromap) << Micromap.mStatus.mMessage.c_str();
		EXPECT_NE(Micromap.mValue->GetPhysicalIdentity(), nullptr);
		EXPECT_NE(Micromap.mValue->GetDeviceAddress(), 0u);
		EXPECT_EQ(Micromap.mValue->GetBuildState(), EArdaRHIAccelStructBuildState::Unbuilt);

		struct FArdaMicromapTriangle
		{
			uint32_t mDataOffset;
			uint16_t mSubdivisionLevel;
			uint16_t mFormat;
		};

		static_assert(sizeof(FArdaMicromapTriangle) == 8);
		const uint8_t EncodedOpacity = 0xff;
		const FArdaMicromapTriangle Tri{0, 0, static_cast<uint16_t>(EArdaRHIOpacityMicromapFormat::TwoState)};
		const float Vertices[9] = {-1.f, -1.f, 0.f, 0.f, 1.f, 0.f, 1.f, -1.f, 0.f};

		FArdaRHIBufferRef VertexBuf;
		FArdaRHIRayTracingGeometryDesc Geom;
		FArdaRHIAccelStructRef Blas;
		CreateTriangleBlas(*Device,
		    Vertices,
		    EArdaRHIAccelStructBuildFlags::PreferFastTrace,
		    VertexBuf,
		    Geom,
		    Blas,
		    Micromap.mValue,
		    Desc.mCounts);
		ASSERT_TRUE(Blas);

		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.WriteBuffer(*Input.mValue, &EncodedOpacity, sizeof(EncodedOpacity)));
			    EXPECT_TRUE(Cmd.WriteBuffer(*Triangles.mValue, &Tri, sizeof(Tri)));
			    EXPECT_TRUE(Cmd.WriteBuffer(*VertexBuf, Vertices, sizeof(Vertices)));
			    auto Before = Cmd.QueryOpacityMicromapState(*Micromap.mValue);
			    EXPECT_TRUE(Before && Before.mValue.IsConsistent() &&
			        Before.mValue.mFacadeState == EArdaRHIResourceState::OpacityMicromapWrite);
			    EXPECT_TRUE(Cmd.BuildOpacityMicromap(*Micromap.mValue));
			    auto Built = Cmd.QueryOpacityMicromapState(*Micromap.mValue);
			    EXPECT_TRUE(Built && Built.mValue.IsConsistent() && Built.mValue.mNative.mbNativeCompatible);
			    EXPECT_EQ(Built.mValue.mNative.mNativeType, EArdaRHINativeResourceType::VulkanOpacityMicromap);
			    EXPECT_EQ(Built.mValue.mFacadeState, EArdaRHIResourceState::OpacityMicromapBuildInput);
			    EXPECT_TRUE(
			        Cmd.BuildBottomLevelAccelStruct(*Blas, {Geom}, EArdaRHIAccelStructBuildFlags::PreferFastTrace));
			    auto BS = Cmd.QueryAccelStructState(*Blas);
			    EXPECT_TRUE(
			        BS && BS.mValue.IsConsistent() && BS.mValue.mFacadeState == EArdaRHIResourceState::AccelStructRead);
			    return {};
		    }));
		EXPECT_EQ(Micromap.mValue->GetBuildState(), EArdaRHIAccelStructBuildState::Built);
		EXPECT_EQ(Blas->GetBuildState(), EArdaRHIAccelStructBuildState::Built);

		const auto CompactedSize = Device->GetOpacityMicromapCompactedSize(Micromap.mValue);
		ASSERT_TRUE(CompactedSize && CompactedSize.mValue > 0u);
		Desc.mResultSizeOverride = CompactedSize.mValue;
		auto CompactMicromap = Device->CreateOpacityMicromap(Desc);
		ASSERT_TRUE(CompactMicromap && CompactMicromap.mValue->GetPhysicalIdentity() != nullptr);

		auto CompactGeom = Geom;
		CompactGeom.mOpacityMicromap = CompactMicromap.mValue;
		FArdaRHIAccelStructDesc CompactBlasDesc;
		CompactBlasDesc.mBottomLevelGeometries = {CompactGeom};
		CompactBlasDesc.mBuildFlags = EArdaRHIAccelStructBuildFlags::PreferFastTrace;
		auto CompactBlas = Device->CreateAccelStruct(CompactBlasDesc);
		auto Tlas = CreateSingleInstanceTlas(*Device, EArdaRHIAccelStructBuildFlags::PreferFastTrace);
		auto RayGen = LoadShader(*Device,
		    "native-vulkan",
		    "ArdaRayTracingTest",
		    "KnownSceneRayGen",
		    EArdaRHIShaderStage::RayGeneration);
		auto Miss = LoadShader(*Device, "native-vulkan", "ArdaRayTracingTest", "KnownMiss", EArdaRHIShaderStage::Miss);
		auto Hit = LoadShader(*Device,
		    "native-vulkan",
		    "ArdaRayTracingTest",
		    "KnownClosestHit",
		    EArdaRHIShaderStage::ClosestHit);
		FArdaRHIBindingLayoutDesc LayoutDesc;
		LayoutDesc.mVisibility = EArdaRHIShaderStage::AllRayTracing;
		LayoutDesc.mItems = {{0, 1, EArdaRHIBindingType::RayTracingAccelStruct},
		    {0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
		auto Layout = Device->CreateBindingLayout(LayoutDesc);
		ASSERT_TRUE(CompactBlas && Tlas && RayGen && Miss && Hit && Layout);

		FArdaRHIRayTracingPipelineDesc PipeDesc;
		PipeDesc.mShaders = {{"KnownSceneRayGen", RayGen.mValue, {}}, {"KnownMiss", Miss.mValue, {}}};
		FArdaRHIRayTracingHitGroupDesc HitGroup;
		HitGroup.mExportName = "KnownHitGroup";
		HitGroup.mClosestHitShader = Hit.mValue;
		PipeDesc.mHitGroups = {HitGroup};
		PipeDesc.mGlobalBindingLayouts = {Layout.mValue};
		PipeDesc.mMaxPayloadSize = sizeof(uint32_t);
		PipeDesc.mMaxRecursionDepth = 1;
		PipeDesc.mbAllowOpacityMicromaps = true;
		auto Pipeline = Device->CreateRayTracingPipeline(PipeDesc);
		auto Output = Device->CreateBuffer(MakeUavBufferDesc(sizeof(uint32_t) * 2u));
		ASSERT_TRUE(Pipeline && Output);
		FArdaRHIBindingSetDesc SetDesc;
		SetDesc.mLayout = Layout.mValue;
		SetDesc.mItems = {
		    {0, 0, EArdaRHIBindingType::RayTracingAccelStruct, FArdaRHIResourceRef(Tlas.mValue.Get()), {}},
		    {0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Output.mValue.Get()), {}}};
		auto BindingSet = Device->CreateBindingSet(SetDesc);
		FArdaRHIShaderTableDesc SbtDesc;
		SbtDesc.mMaxEntries = 3;
		auto ShaderTable = Device->CreateShaderTable(Pipeline.mValue, SbtDesc);
		ASSERT_TRUE(BindingSet && ShaderTable);
		ASSERT_TRUE(Device->SetShaderTableRecord(ShaderTable.mValue,
		                {EArdaRHIShaderTableRecordType::RayGeneration, 0, "KnownSceneRayGen"}) &&
		    Device->SetShaderTableRecord(ShaderTable.mValue, {EArdaRHIShaderTableRecordType::Miss, 1, "KnownMiss"}) &&
		    Device->SetShaderTableRecord(ShaderTable.mValue,
		        {EArdaRHIShaderTableRecordType::HitGroup, 2, "KnownHitGroup"}) &&
		    Device->CommitShaderTable(ShaderTable.mValue));

		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(SubmitAndIdle(*Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.CompactOpacityMicromap(*CompactMicromap.mValue, *Micromap.mValue));
			    auto CS = Cmd.QueryOpacityMicromapState(*CompactMicromap.mValue);
			    EXPECT_TRUE(CS && CS.mValue.IsConsistent() && CS.mValue.mNative.mbNativeCompatible &&
			        CS.mValue.mFacadeState == EArdaRHIResourceState::OpacityMicromapBuildInput);
			    EXPECT_TRUE(
			        Cmd.BuildBottomLevelAccelStruct(*CompactBlas.mValue, {CompactGeom}, CompactBlasDesc.mBuildFlags));
			    FArdaRHIRayTracingInstanceDesc Inst;
			    Inst.mBottomLevelAccelStruct = CompactBlas.mValue;
			    EXPECT_TRUE(
			        Cmd.BuildTopLevelAccelStruct(*Tlas.mValue, {Inst}, EArdaRHIAccelStructBuildFlags::PreferFastTrace));
			    auto TS = Cmd.QueryAccelStructState(*Tlas.mValue);
			    EXPECT_TRUE(
			        TS && TS.mValue.IsConsistent() && TS.mValue.mFacadeState == EArdaRHIResourceState::AccelStructRead);
			    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    EXPECT_TRUE(Cmd.SetRayTracingState({ShaderTable.mValue, {BindingSet.mValue}}));
			    EXPECT_TRUE(Cmd.DispatchRays(2, 1, 1));
			    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Output.mValue, Readback, 0, sizeof(uint32_t) * 2u));
			    ExpectBufferState(Cmd, *Output.mValue, EArdaRHIResourceState::CopySource);
			    return {};
		    }));
		EXPECT_TRUE(CompactMicromap.mValue->IsCompacted());
		EXPECT_EQ(CompactMicromap.mValue->GetBuildState(), EArdaRHIAccelStructBuildState::Compacted);
		EXPECT_EQ(CompactBlas.mValue->GetBuildState(), EArdaRHIAccelStructBuildState::Built);
		const auto Values = UnpackBytes<std::array<uint32_t, 2>>(Readback);
		EXPECT_EQ(Values[0], 0xC105E57u);
		EXPECT_EQ(Values[1], 0xB055u);
	}

	void VerifyExpandedDescriptors(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		const auto Features = Device->GetFeatures();
		ASSERT_TRUE(Features->Supports("descriptor.unbounded-arrays") &&
		    Features->Supports("descriptor.update-after-bind") && Features->Supports("descriptor.variable-count"));

		FArdaRHIBindlessLayoutDesc Bindless;
		Bindless.mVisibility = EArdaRHIShaderStage::All;
		Bindless.mbUnbounded = Bindless.mbUpdateAfterBind = Bindless.mbVariableDescriptorCount = true;
		Bindless.mLayoutType = EArdaRHIBindlessLayoutType::MutableSrvUavCbv;
		Bindless.mRegisterSpaces = {{0, 1, EArdaRHIBindingType::RawBufferSRV}};
		auto Layout = Device->CreateBindlessLayout(Bindless);
		ASSERT_TRUE(Layout);
		auto Table = Device->CreateDescriptorTable(Layout.mValue);
		ASSERT_TRUE(Table && Table.mValue->GetCapacity() > 0u);
		ASSERT_TRUE(Device->ResizeDescriptorTable(Table.mValue, 8));
		EXPECT_EQ(Table.mValue->GetCapacity(), 8u);
		auto Buf =
		    Device->CreateBuffer(MakeBufferDesc(256, EArdaRHIBufferUsage::Raw | EArdaRHIBufferUsage::ShaderResource));
		ASSERT_TRUE(Buf);
		ASSERT_TRUE(Device->WriteDescriptorTable(Table.mValue,
		    {0, 7, EArdaRHIBindingType::RawBufferSRV, FArdaRHIResourceRef(Buf.mValue.Get()), {}}));
	}

	void VerifyMappedTextureContents(IArdaRHIDevice& Device, const FArdaRHITextureRef& Texture)
	{
		auto TexDesc = Texture->GetDesc();
		TexDesc.mbTiled = false;
		TexDesc.mWidth = TexDesc.mHeight = 4;
		TexDesc.mDepth = eastl::min(4u, TexDesc.mDepth);
		auto Upload = MakeStaging(Device, TexDesc, EArdaRHICpuAccess::Write);
		auto Readback = MakeStaging(Device, TexDesc, EArdaRHICpuAccess::Read);
		ASSERT_TRUE(Upload && Readback);
		const auto Region = MakeSlice(4, 4, 0, 0, 0, TexDesc.mDepth);
		auto Write = Device.MapStagingTexture(Upload.mValue, Region, EArdaRHICpuAccess::Write);
		ASSERT_TRUE(Write);
		for (uint32_t Z = 0; Z < Region.mDepth; ++Z)
		{
			for (uint32_t Y = 0; Y < Region.mHeight; ++Y)
			{
				auto* Row = static_cast<uint8_t*>(Write.mValue.mData) + Z * Write.mValue.mDepthPitch +
				    Y * Write.mValue.mRowPitch;
				std::memset(Row, 17 + Z * Region.mHeight + Y, Region.mWidth * 4);
			}
		}
		ASSERT_TRUE(Device.UnmapStagingTexture(Upload.mValue));
		ASSERT_TRUE(SubmitAndIdle(Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.CopyTextureFromStaging(*Texture, Region, *Upload.mValue, Region));
			    return Cmd.CopyTextureToStaging(*Readback.mValue, Region, *Texture, Region);
		    }));
		auto Read = Device.MapStagingTexture(Readback.mValue, Region, EArdaRHICpuAccess::Read);
		ASSERT_TRUE(Read);
		for (uint32_t Z = 0; Z < Region.mDepth; ++Z)
		{
			for (uint32_t Y = 0; Y < Region.mHeight; ++Y)
			{
				const auto* Row = static_cast<const uint8_t*>(Read.mValue.mData) + Z * Read.mValue.mDepthPitch +
				    Y * Read.mValue.mRowPitch;
				for (uint32_t X = 0; X < Region.mWidth * 4; ++X)
				{
					EXPECT_EQ(Row[X], 17 + Z * Region.mHeight + Y);
				}
			}
		}
		ASSERT_TRUE(Device.UnmapStagingTexture(Readback.mValue));
	}

	void VerifySparseResidencyAndStreamingBudget(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		const auto Features = Device->GetFeatures();
		if (!Features->Supports("resource.sparse-binding") || !Features->Supports("resource.reserved-buffer") ||
		    !Features->Supports("resource.reserved-texture-2d"))
		{
			GTEST_SKIP() << "Native sparse residency is unavailable.";
		}
		const uint64_t TileBytes = Features->GetValueOr("resource.sparse-tile-bytes", 0);
		ASSERT_GT(TileBytes, 0u);

		auto BufDesc = MakeBufferDesc(TileBytes * 2, EArdaRHIBufferUsage::Raw | EArdaRHIBufferUsage::ShaderResource);
		BufDesc.mbTiled = true;
		auto Buffer = Device->CreateBuffer(BufDesc);
		ASSERT_TRUE(Buffer);
		auto BufMem = Device->GetBufferMemoryRequirements(Buffer.mValue);
		ASSERT_TRUE(BufMem);
		FArdaRHIHeapDesc HeapDesc;
		HeapDesc.mCapacity = eastl::max<uint64_t>(BufMem.mValue.mAlignment, TileBytes * 2);
		HeapDesc.mMemoryTypeBits = BufMem.mValue.mMemoryTypeBits;
		auto Heap = Device->CreateHeap(HeapDesc);
		ASSERT_TRUE(Heap);
		const uint64_t BufTile = BufMem.mValue.mAlignment;

		FArdaRHIBufferTileMapping Map;
		Map.mByteSize = BufTile;
		Map.mHeap = Heap.mValue;
		ASSERT_TRUE(Device->UpdateBufferTileMappings(Buffer.mValue, {Map}, EArdaRHIQueueType::Graphics));
		Map.mbCommit = false;
		Map.mHeap = {};
		ASSERT_TRUE(Device->UpdateBufferTileMappings(Buffer.mValue, {Map}, EArdaRHIQueueType::Graphics));
		ASSERT_TRUE(Device->CommitReservedResource(FArdaRHIResourceRef(Buffer.mValue.Get()),
		    BufTile,
		    EArdaRHIQueueType::Graphics));

		const uint32_t Expected = 0x51A25EEDu;
		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(SubmitAndIdle(
		    *Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.WriteBuffer(*Buffer.mValue, &Expected, sizeof(Expected), 0));
			    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Buffer.mValue, Readback, 0, sizeof(Expected)));
			    ExpectBufferState(Cmd, *Buffer.mValue, EArdaRHIResourceState::CopySource);
			    return {};
		    },
		    EArdaRHIQueueType::Graphics,
		    false));
		EXPECT_EQ(UnpackBytes<uint32_t>(Readback), Expected);
		ASSERT_TRUE(
		    Device->CommitReservedResource(FArdaRHIResourceRef(Buffer.mValue.Get()), 0, EArdaRHIQueueType::Graphics));

		const auto VerifySparseTex = [&](FArdaRHITextureDesc Desc)
		{
			auto Tex = Device->CreateTexture(Desc);
			ASSERT_TRUE(Tex);
			const auto Tiling = Device->GetTextureTiling(Tex.mValue);
			ASSERT_TRUE(Tiling && Tiling.mValue.mTileCount > 0u && !Tiling.mValue.mSubresources.empty());
			FArdaRHITextureTileMapping TM;
			TM.mCoordinates = {{0, 0, 0, 0, 0}};
			TM.mRegions = {{1, 1, 1, 1}};
			TM.mByteOffsets = {0};
			TM.mHeap = Heap.mValue;
			ASSERT_TRUE(Device->UpdateTextureTileMappings(Tex.mValue, {TM}, EArdaRHIQueueType::Graphics));
			VerifyMappedTextureContents(*Device, Tex.mValue);
			TM.mHeap = {};
			ASSERT_TRUE(Device->UpdateTextureTileMappings(Tex.mValue, {TM}, EArdaRHIQueueType::Graphics));
		};
		auto TexDesc = MakeTextureDesc(256, 256, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::ShaderResource);
		TexDesc.mbTiled = true;
		VerifySparseTex(TexDesc);
		if (Features->Supports("resource.reserved-texture-3d"))
		{
			auto VolDesc = TexDesc;
			VolDesc.mDimension = EArdaRHITextureDimension::Texture3D;
			VolDesc.mWidth = VolDesc.mHeight = 64;
			VolDesc.mDepth = 16;
			VerifySparseTex(VolDesc);
		}
		if (Features->Supports("resource.aliased-sparse-mapping"))
		{
			auto Alias = Device->CreateBuffer(BufDesc);
			ASSERT_TRUE(Alias);
			FArdaRHIBufferTileMapping AM;
			AM.mByteSize = BufTile;
			AM.mHeap = Heap.mValue;
			ASSERT_TRUE(Device->UpdateBufferTileMappings(Buffer.mValue, {AM}, EArdaRHIQueueType::Graphics) &&
			    Device->UpdateBufferTileMappings(Alias.mValue, {AM}, EArdaRHIQueueType::Graphics));
			eastl::vector<uint8_t> AliasRb;
			ASSERT_TRUE(SubmitAndIdle(
			    *Device,
			    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
			    {
				    EXPECT_TRUE(Cmd.WriteBuffer(*Buffer.mValue, &Expected, sizeof(Expected)));
				    EXPECT_TRUE(Cmd.AliasingBarrier(Buffer.mValue.Get(), Alias.mValue.Get()));
				    return Cmd.CopyBufferDeviceToHost(*Alias.mValue, AliasRb, 0, sizeof(Expected));
			    },
			    EArdaRHIQueueType::Graphics,
			    false));
			EXPECT_EQ(UnpackBytes<uint32_t>(AliasRb), Expected);
			AM.mbCommit = false;
			AM.mHeap = {};
			ASSERT_TRUE(Device->UpdateBufferTileMappings(Alias.mValue, {AM}, EArdaRHIQueueType::Graphics) &&
			    Device->UpdateBufferTileMappings(Buffer.mValue, {AM}, EArdaRHIQueueType::Graphics));
		}
		if (Features->Supports("memory.streaming-budget"))
		{
			VerifyStreamingBudget(*Device);
		}
	}

	void VerifyQueryExecution(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		ASSERT_TRUE(Device->GetFeatures()->Supports("query.gpu"));
		auto Event = Device->CreateEventQuery();
		auto Timer = Device->CreateTimerQuery();
		auto Fence = Device->CreateGpuFence();
		ASSERT_TRUE(Event && Timer && Fence);

		auto InitEv = Device->PollEventQuery(Event.mValue);
		ASSERT_TRUE(InitEv && !InitEv.mValue);
		EXPECT_EQ(Device->WaitEventQuery(Event.mValue).mCode, EArdaRHIResult::InvalidState);
		ASSERT_TRUE(Device->SignalEventQuery(Event.mValue, EArdaRHIQueueType::Graphics));
		EXPECT_EQ(Device->SignalEventQuery(Event.mValue, EArdaRHIQueueType::Graphics).mCode,
		    EArdaRHIResult::InvalidState);
		ASSERT_TRUE(Device->WaitEventQuery(Event.mValue));
		EXPECT_TRUE(Device->PollEventQuery(Event.mValue).mValue);
		ASSERT_TRUE(Device->ResetEventQuery(Event.mValue));
		EXPECT_FALSE(Device->PollEventQuery(Event.mValue).mValue);

		EXPECT_EQ(Device->GetTimerQuerySeconds(Timer.mValue).mStatus.mCode, EArdaRHIResult::InvalidState);
		auto TimedDesc = MakeBufferDesc(1024 * 1024, EArdaRHIBufferUsage::None);
		TimedDesc.mInitialState = EArdaRHIResourceState::Common;
		auto TimedBuf = Device->CreateBuffer(TimedDesc);
		ASSERT_TRUE(TimedBuf);
		std::vector<uint8_t> Data(1024 * 1024, 0x5a);
		ASSERT_TRUE(SubmitAndIdle(
		    *Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.BeginTimerQuery(*Timer.mValue));
			    EXPECT_TRUE(Cmd.WriteBuffer(*TimedBuf.mValue, Data.data(), Data.size()));
			    return Cmd.EndTimerQuery(*Timer.mValue);
		    },
		    EArdaRHIQueueType::Graphics,
		    false));
		ASSERT_TRUE(Device->SignalGpuFence(Fence.mValue, EArdaRHIQueueType::Graphics));
		EXPECT_EQ(Device->SignalGpuFence(Fence.mValue, EArdaRHIQueueType::Graphics).mCode,
		    EArdaRHIResult::InvalidState);
		ASSERT_TRUE(Device->WaitGpuFence(Fence.mValue));
		EXPECT_TRUE(Device->PollGpuFence(Fence.mValue).mValue && Device->PollTimerQuery(Timer.mValue).mValue);
		const auto Secs = Device->GetTimerQuerySeconds(Timer.mValue);
		ASSERT_TRUE(Secs && std::isfinite(Secs.mValue) && Secs.mValue > 0.f);
		ASSERT_TRUE(Device->ResetTimerQuery(Timer.mValue) && Device->ResetGpuFence(Fence.mValue));
		EXPECT_FALSE(Device->PollTimerQuery(Timer.mValue).mValue || Device->PollGpuFence(Fence.mValue).mValue);
	}

	void VerifyPerQueueTimerExecution(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		auto Timer = Device->CreateTimerQuery();
		auto BufDesc = MakeBufferDesc(2 * 1024 * 1024, EArdaRHIBufferUsage::None);
		BufDesc.mInitialState = EArdaRHIResourceState::Common;
		BufDesc.mbKeepInitialState = true;
		auto Buffer = Device->CreateBuffer(BufDesc);
		ASSERT_TRUE(Timer && Buffer);
		std::vector<uint8_t> Bytes(2 * 1024 * 1024, 0x6b);

		for (auto Queue : {EArdaRHIQueueType::Graphics,
		         EArdaRHIQueueType::Compute,
		         EArdaRHIQueueType::Copy,
		         EArdaRHIQueueType::Graphics})
		{
			if (!Device->IsQueueSupported(Queue))
			{
				continue;
			}
			SCOPED_TRACE(static_cast<unsigned>(Queue));
			auto Cmd = Device->CreateCommandList(Queue);
			ASSERT_TRUE(Cmd);
			EXPECT_EQ(Cmd.mValue->BeginTimerQuery(*Timer.mValue).mCode, EArdaRHIResult::InvalidState);
			ASSERT_TRUE(Cmd.mValue->Open());
			if (Device->GetTimestampValidBits(Queue) == 0)
			{
				EXPECT_EQ(Cmd.mValue->BeginTimerQuery(*Timer.mValue).mCode, EArdaRHIResult::Unsupported);
				ASSERT_TRUE(Cmd.mValue->Close());
				continue;
			}
			EXPECT_LE(Device->GetTimestampValidBits(Queue), 64u);
			for (unsigned Gen = 0; Gen < 2; ++Gen)
			{
				if (Gen)
				{
					ASSERT_TRUE(Cmd.mValue->Open());
				}
				ASSERT_TRUE(Cmd.mValue->BeginTimerQuery(*Timer.mValue));
				EXPECT_EQ(Device->ResetTimerQuery(Timer.mValue).mCode, EArdaRHIResult::InvalidState);
				ASSERT_TRUE(Cmd.mValue->WriteBuffer(*Buffer.mValue, Bytes.data(), Bytes.size()));
				ASSERT_TRUE(Cmd.mValue->EndTimerQuery(*Timer.mValue) && Cmd.mValue->Close());
				EXPECT_EQ(Cmd.mValue->EndTimerQuery(*Timer.mValue).mCode, EArdaRHIResult::InvalidState);
				EXPECT_FALSE(Device->PollTimerQuery(Timer.mValue).mValue);
				EXPECT_EQ(Device->GetTimerQuerySeconds(Timer.mValue).mStatus.mCode, EArdaRHIResult::InvalidState);
				auto Sub = Device->ExecuteCommandList(Cmd.mValue);
				ASSERT_TRUE(Sub);
				auto Ready = Device->PollTimerQuery(Timer.mValue);
				auto SubReady = Device->PollSubmission(Sub.mValue);
				ASSERT_TRUE(Ready && SubReady);
				if (!SubReady.mValue)
				{
					EXPECT_FALSE(Ready.mValue);
				}
				ASSERT_TRUE(Device->WaitForSubmission(Sub.mValue));
				EXPECT_TRUE(Device->PollTimerQuery(Timer.mValue).mValue);
				auto Secs = Device->GetTimerQuerySeconds(Timer.mValue);
				ASSERT_TRUE(Secs && std::isfinite(Secs.mValue) && Secs.mValue > 0.f);
				EXPECT_FLOAT_EQ(Device->GetTimerQuerySeconds(Timer.mValue).mValue, Secs.mValue);
				ASSERT_TRUE(Device->ResetTimerQuery(Timer.mValue));
				EXPECT_FALSE(Device->PollTimerQuery(Timer.mValue).mValue);
			}
		}

		if (Device->GetFeatures()->Supports("queue.graphics.timestamp-bits"))
		{
			auto RecordEmptyTimer = [&]()
			{
				auto C = Device->CreateCommandList(EArdaRHIQueueType::Graphics);
				EXPECT_TRUE(C && C.mValue->Open() && C.mValue->BeginTimerQuery(*Timer.mValue) &&
				    C.mValue->EndTimerQuery(*Timer.mValue) && C.mValue->Close());
				return C.mValue;
			};
			auto Old = RecordEmptyTimer();
			auto Prior = Device->ExecuteCommandList(Old);
			ASSERT_TRUE(Prior && Device->WaitForSubmission(Prior.mValue) && Device->ResetTimerQuery(Timer.mValue));
			auto Current = RecordEmptyTimer();
			EXPECT_EQ(Device->ExecuteCommandList(Old).mStatus.mCode, EArdaRHIResult::InvalidState);
			EXPECT_FALSE(Device->PollTimerQuery(Timer.mValue).mValue);
			auto Sub = Device->ExecuteCommandList(Current);
			ASSERT_TRUE(Sub && Device->WaitForSubmission(Sub.mValue));
			const auto Secs = Device->GetTimerQuerySeconds(Timer.mValue);
			ASSERT_TRUE(Secs && std::isfinite(Secs.mValue));
			ASSERT_TRUE(Device->ResetTimerQuery(Timer.mValue));
		}
	}

	void VerifyCachedComputeShaderExecution(const char* BackendName, const std::filesystem::path& CacheDir = {})
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName, CacheDir))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		auto Shader = LoadComputeShader(*Device, BackendName);
		auto Layout =
		    MakeSingleBindingLayout(*Device, EArdaRHIShaderStage::Compute, EArdaRHIBindingType::StructuredBufferUAV);
		auto Output = Device->CreateBuffer(MakeUavBufferDesc(sizeof(uint32_t)));
		ASSERT_TRUE(Shader && Layout && Output);
		auto Set =
		    MakeSingleBindingSet(*Device, Layout.mValue, EArdaRHIBindingType::StructuredBufferUAV, Output.mValue.Get());
		ASSERT_TRUE(Set);

		FArdaPipelineStateCache Cache(Device);
		FArdaComputePipelineStateInitializer Init;
		Init.mDesc.mComputeShader = Shader.mValue;
		Init.mDesc.mBindingLayouts = {Layout.mValue};
		FArdaRHIComputePipelineRef Pipeline;
		ASSERT_TRUE(Cache.GetOrCreateCompute(Init, Pipeline));

		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(SubmitAndIdle(
		    *Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    EXPECT_TRUE(Cmd.SetComputeState({Pipeline, {Set.mValue}}));
			    Cmd.Dispatch(1, 1, 1);
			    return Cmd.CopyBufferDeviceToHost(*Output.mValue, Readback, 0, sizeof(uint32_t));
		    },
		    EArdaRHIQueueType::Graphics,
		    false));
		EXPECT_EQ(UnpackBytes<uint32_t>(Readback), 0xA2DAu);
	}

#if defined(_WIN32)
	void VerifyD3D12DeferredSubmissionLifetime()
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, "native-d3d12"))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		auto BufDesc = MakeBufferDesc(sizeof(uint32_t), EArdaRHIBufferUsage::Raw | EArdaRHIBufferUsage::ShaderResource);
		BufDesc.mInitialState = EArdaRHIResourceState::Common;
		auto Buffer = Device->CreateBuffer(BufDesc);
		ASSERT_TRUE(Buffer);

		constexpr uint32_t Count = 256;
		for (uint32_t V = 1; V <= Count; ++V)
		{
			auto Cmd = Device->CreateCommandList(EArdaRHIQueueType::Graphics);
			ASSERT_TRUE(Cmd && Cmd.mValue->Open() && Cmd.mValue->WriteBuffer(*Buffer.mValue, &V, sizeof(V), 0) &&
			    Cmd.mValue->Close() && Device->ExecuteCommandList(Cmd.mValue));
			Cmd.mValue = nullptr;
			Device->RunGarbageCollection();
		}
		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(SubmitAndIdle(
		    *Device,
		    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
		    {
			    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Buffer.mValue, Readback, 0, sizeof(uint32_t)));
			    ExpectBufferState(Cmd, *Buffer.mValue, EArdaRHIResourceState::CopySource);
			    return {};
		    },
		    EArdaRHIQueueType::Graphics,
		    false));
		EXPECT_EQ(UnpackBytes<uint32_t>(Readback), Count);
		Device->RunGarbageCollection();
	}

	void VerifyCustomPresentExecution(const char* BackendName)
	{
		const bool bD3D12 = std::strcmp(BackendName, "native-d3d12") == 0;
		const uint32_t W1 = bD3D12 ? 16u : 64u, H1 = bD3D12 ? 16u : 64u;
		const uint32_t W2 = bD3D12 ? 24u : 72u, H2 = bD3D12 ? 20u : 68u;

		ShutdownBackend();
		FArdaTestBackendScope Scope;
		FArdaWin32TestSurface Surface;
		ASSERT_TRUE(Surface.IsValid());
		auto Config = MakeArdaTestBackendConfiguration();
		Config.mBackendName = BackendName;
		Config.mMessageCallback = &Scope.mDiagnostics;
		Config.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
		ASSERT_TRUE(ConfigureBackend(Config));

		eastl::unique_ptr<IArdaSwapChain> SwapChain;
		const auto Result = InitializeBackendForPresentation(Surface, W1, H1, SwapChain);
		if (Result == EArdaInitializeResult::ValidationUnavailable)
		{
			GTEST_SKIP() << GetBackendError().c_str();
		}
		ASSERT_EQ(Result, EArdaInitializeResult::Success) << GetBackendError().c_str();
		Scope.mDevice = GetDevice();
		ASSERT_TRUE(
		    SwapChain && Scope.mDevice && Scope.mDevice->GetFeatures()->Supports("presentation.custom-present"));

		auto Tracker = eastl::make_shared<FArdaCustomPresentTracker>();
		SwapChain->SetCustomPresent(Tracker);
		ASSERT_EQ(SwapChain->GetCustomPresent().get(), Tracker.get());
		EXPECT_EQ(Tracker->mResizeCount, 1u);
		EXPECT_EQ(Tracker->mWidth, SwapChain->GetWidth());
		EXPECT_EQ(Tracker->mHeight, SwapChain->GetHeight());

		FArdaRHIFramebufferRef Fb;
		ASSERT_TRUE(SwapChain->AcquireFrame(Fb) && Fb);
		SwapChain->PrepareSubmit();
		ASSERT_TRUE(SwapChain->Present()) << SwapChain->GetError().c_str();
		EXPECT_EQ(Tracker->mPresentCount, 1u);
		EXPECT_EQ(Tracker->mPostPresentCount, 1u);
		EXPECT_TRUE(static_cast<bool>(Tracker->mBackBuffer));

		Fb = nullptr;
		ASSERT_TRUE(SwapChain->Resize(W2, H2)) << SwapChain->GetError().c_str();
		EXPECT_EQ(Tracker->mResizeCount, 2u);
		EXPECT_EQ(Tracker->mWidth, SwapChain->GetWidth());
		EXPECT_EQ(Tracker->mHeight, SwapChain->GetHeight());
		if (bD3D12)
		{
			ASSERT_TRUE(SwapChain->AcquireFrame(Fb) && SwapChain->Present());
			EXPECT_EQ(Tracker->mPresentCount, 2u);
			EXPECT_EQ(Tracker->mPostPresentCount, 2u);
		}
		SwapChain->SetCustomPresent({});
		EXPECT_FALSE(SwapChain->GetCustomPresent());
		SwapChain->WaitForIdle();
		SwapChain.reset();
	}
#endif

	struct FArdaResourceLimitFact
	{
		const char* mName;
		uint64_t mValue;
	};

	auto GetResourceLimitFacts(const FArdaRHIDeviceLimits& L)
	{
		return std::array<FArdaResourceLimitFact, 24>{{
		    {"buffer.max-bytes", L.mMaxBufferSize},
		    {"buffer.max-uniform-range", L.mMaxUniformBufferRange},
		    {"buffer.max-storage-range", L.mMaxStorageBufferRange},
		    {"buffer.uniform-offset-alignment", L.mMinUniformBufferOffsetAlignment},
		    {"buffer.storage-offset-alignment", L.mMinStorageBufferOffsetAlignment},
		    {"compute.max-workgroup-invocations", L.mMaxComputeWorkGroupInvocations},
		    {"rendering.max-color-attachments", L.mMaxColorAttachments},
		    {"rendering.max-viewports", L.mMaxViewports},
		    {"rendering.max-viewport-width", L.mMaxViewportDimensions[0]},
		    {"rendering.max-viewport-height", L.mMaxViewportDimensions[1]},
		    {"vertex.max-attributes", L.mMaxVertexAttributes},
		    {"vertex.max-bindings", L.mMaxVertexBindings},
		    {"vertex.max-stride", L.mMaxVertexStride},
		    {"compute.max-workgroup-size-x", L.mMaxComputeWorkGroupSize[0]},
		    {"compute.max-workgroup-size-y", L.mMaxComputeWorkGroupSize[1]},
		    {"compute.max-workgroup-size-z", L.mMaxComputeWorkGroupSize[2]},
		    {"compute.max-workgroup-count-x", L.mMaxComputeWorkGroupCount[0]},
		    {"compute.max-workgroup-count-y", L.mMaxComputeWorkGroupCount[1]},
		    {"compute.max-workgroup-count-z", L.mMaxComputeWorkGroupCount[2]},
		    {"texture.max-1d-dimension", L.mMaxTexture1D},
		    {"texture.max-2d-dimension", L.mMaxTexture2D},
		    {"texture.max-3d-dimension", L.mMaxTexture3D},
		    {"texture.max-cube-dimension", L.mMaxTextureCube},
		    {"texture.max-array-layers", L.mMaxTextureArrayLayers},
		}};
	}

	void VerifyResourceAdmissionFacts(const char* BackendName)
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, BackendName))
		{
			return;
		}
		auto& Device = Scope.mDevice;
		const auto Features = Device->GetFeatures();
		const auto& L = Device->GetLimits();
		ASSERT_TRUE(Features->Supports("format.support-reported"));
		for (const auto& Fact : GetResourceLimitFacts(L))
		{
			const auto* Val = Features->Find(Fact.mName);
			ASSERT_NE(Val, nullptr) << Fact.mName;
			EXPECT_EQ(*Val, Fact.mValue) << Fact.mName;
			if (std::strcmp(Fact.mName, "buffer.max-bytes") != 0 &&
			    (std::strcmp(Fact.mName, "buffer.max-storage-range") != 0 ||
			        std::strcmp(BackendName, "native-vulkan") == 0))
			{
				EXPECT_GT(Fact.mValue, 0u) << Fact.mName;
			}
		}
		EXPECT_LT(L.mViewportBounds[0], L.mViewportBounds[1]);

		for (const auto Fmt : {EArdaRHIFormat::Unknown, EArdaRHIFormat::Count, static_cast<EArdaRHIFormat>(255)})
		{
			const auto S = Device->QueryFormatSupport(Fmt);
			EXPECT_EQ(S.mNativeFormat, 0u);
			EXPECT_EQ(S.mSampleCounts, 0u);
			EXPECT_FALSE(S.mbTexture1D || S.mbTexture2D || S.mbTexture3D || S.mbTextureCube || S.mbShaderResource ||
			    S.mbFilterable || S.mbStorage || S.mbStorageLoad || S.mbStorageStore || S.mbColorAttachment ||
			    S.mbDepthStencilAttachment || S.mbBlendable || S.mbVertexBuffer || S.mbBufferShaderResource ||
			    S.mbBufferStorage);
		}
		const auto Color = Device->QueryFormatSupport(EArdaRHIFormat::RGBA8UNorm);
		ASSERT_NE(Color.mNativeFormat, 0u);
		EXPECT_TRUE(Color.mbTexture2D && Color.mbShaderResource && Color.mbFilterable && Color.mbColorAttachment &&
		    (Color.mSampleCounts & 1u));

		auto TexDesc = MakeTextureDesc(4, 4, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::ShaderResource);
		ASSERT_TRUE(Device->CreateTexture(TexDesc));
		if (L.mMaxTexture2D != UINT32_MAX)
		{
			TexDesc.mWidth = L.mMaxTexture2D + 1;
			EXPECT_EQ(Device->CreateTexture(TexDesc).mStatus.mCode, EArdaRHIResult::Unsupported);
		}
		if (L.mMaxBufferSize && L.mMaxBufferSize != UINT64_MAX)
		{
			EXPECT_EQ(
			    Device->CreateBuffer(MakeBufferDesc(L.mMaxBufferSize + 1, EArdaRHIBufferUsage::None)).mStatus.mCode,
			    EArdaRHIResult::Unsupported);
		}
	}

	enum class EArdaCapabilityProbe : uint8_t
	{
		Contract,
		ResourceAdmission,
		IndirectFirstInstance,
		PipelineCache,
		ExtendedCommands,
		Resolve,
		HeapAliasing,
		Bindless,
		DescriptorBuffer,
		RuntimeDescriptors,
		DirectResourceHeap,
		DirectResourceAndSamplerHeaps,
		ExpandedDescriptors,
		QueueBreadth,
		Subgroup,
		Float16,
		Int8,
		SparseResidency,
		StreamingBudget,
		WorkGraph,
		MeshShader,
		GeometryShader,
		TessellationShaders,
		VertexStorage,
		FragmentStorage,
		RayTracingPipeline,
		AccelerationStructure,
		RayTracingScene,
		InlineRayQuery,
		InstanceBuffer,
		OpacityMicromap,
		SamplerFeedback,
		CustomPresent,
		Queries,
		QueueTimestamps
	};

	using FArdaCapabilityPredicate = bool (*)(const IArdaRHIDevice&);

	struct FArdaCapabilityDefinition
	{
		const char* mName = nullptr;
		const char* mFeatureName = nullptr;
		EArdaCapabilityProbe mProbe = EArdaCapabilityProbe::Contract;
		FArdaCapabilityPredicate mIsAdvertised = nullptr;
	};

	struct FArdaCapabilityConformanceCase
	{
		const char* mBackendName = nullptr;
		const char* mBackendLabel = nullptr;
		FArdaCapabilityDefinition mCapability;
	};

	void VerifyCapabilityInvariants(const FArdaBackendFeatureList& F)
	{
		static constexpr std::pair<const char*, const char*> Implications[] = {
		    {"ray-tracing.hardware", "ray-tracing.infrastructure"},
		    {"ray-tracing.pipeline", "ray-tracing.infrastructure"},
		    {"ray-tracing.pipeline", "ray-tracing.hardware"},
		    {"ray-tracing.inline-query", "ray-tracing.hardware"},
		    {"ray-tracing.inline-query", "ray-tracing.acceleration-structure"},
		    {"ray-tracing.bottom-level-acceleration-structure", "ray-tracing.acceleration-structure"},
		    {"ray-tracing.top-level-acceleration-structure", "ray-tracing.acceleration-structure"},
		    {"ray-tracing.acceleration-structure-update", "ray-tracing.acceleration-structure"},
		    {"ray-tracing.acceleration-structure-compaction", "ray-tracing.acceleration-structure"},
		    {"ray-tracing.indirect-dispatch", "ray-tracing.pipeline"},
		    {"ray-tracing.local-shader-table-arguments", "ray-tracing.pipeline"},
		    {"ray-tracing.persistent-shader-tables", "ray-tracing.pipeline"},
		    {"ray-tracing.indirect-top-level-build", "ray-tracing.top-level-acceleration-structure"},
		    {"ray-tracing.opacity-micromap", "ray-tracing.acceleration-structure"},
		    {"descriptor.runtime-arrays", "descriptor.bindless"},
		    {"descriptor.unbounded-arrays", "descriptor.bindless"},
		    {"descriptor.partially-bound", "descriptor.bindless"},
		    {"descriptor.update-after-bind", "descriptor.bindless"},
		    {"descriptor.update-unused-while-pending", "descriptor.bindless"},
		    {"descriptor.variable-count", "descriptor.bindless"},
		    {"descriptor.direct-resource-heap-indexing", "descriptor.bindless"},
		    {"descriptor.direct-sampler-heap-indexing", "descriptor.bindless"},
		    {"descriptor.direct-sampler-heap-indexing", "descriptor.direct-resource-heap-indexing"},
		    {"descriptor.buffer", "descriptor.bindless"},
		    {"descriptor.heap", "descriptor.bindless"},
		    {"queue.dedicated-compute", "queue.compute"},
		    {"queue.dedicated-copy", "queue.copy"},
		    {"resource.reserved-buffer", "resource.sparse-binding"},
		    {"resource.reserved-texture-2d", "resource.sparse-binding"},
		    {"resource.reserved-texture-3d", "resource.sparse-binding"},
		    {"resource.aliased-sparse-mapping", "resource.sparse-binding"},
		    {"memory.budget-reservation", "memory.streaming-budget"},
		    {"shader.task", "shader.mesh"},
		};
		for (const auto& [Feature, Required] : Implications)
		{
			if (F.Supports(Feature))
			{
				EXPECT_TRUE(F.Supports(Required)) << Feature << " requires " << Required;
			}
		}
		if (F.Supports("queue.sparse-binding"))
		{
			EXPECT_TRUE(F.Supports("queue.graphics") || F.Supports("queue.compute") || F.Supports("queue.copy"));
		}
		if (F.Supports("shader.wave-operations"))
		{
			EXPECT_GT(F.GetValueOr("shader.subgroup-min-size", 0), 0u);
			EXPECT_GE(F.GetValueOr("shader.subgroup-max-size", 0), F.GetValueOr("shader.subgroup-min-size", 0));
		}
		if (F.Supports("shader.task"))
		{
			EXPECT_GE(F.GetValueOr("shader.mesh-tier", 0), 2u);
		}
	}

	void RunCapabilityProbe(const FArdaCapabilityConformanceCase& TC)
	{
		switch (TC.mCapability.mProbe)
		{
		case EArdaCapabilityProbe::Contract:
			FAIL() << "An advertised capability has no native conformance workload.";
			return;
		case EArdaCapabilityProbe::ResourceAdmission:
			VerifyResourceAdmissionFacts(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::IndirectFirstInstance:
			VerifyRasterStageCapabilityAndExecution(TC.mBackendName, false, true);
			return;
		case EArdaCapabilityProbe::GeometryShader:
			VerifyRasterStageCapabilityAndExecution(TC.mBackendName, false);
			return;
		case EArdaCapabilityProbe::TessellationShaders:
			VerifyRasterStageCapabilityAndExecution(TC.mBackendName, true);
			return;
		case EArdaCapabilityProbe::VertexStorage:
			VerifyRasterStorageAndAtomics(TC.mBackendName, false);
			return;
		case EArdaCapabilityProbe::FragmentStorage:
			VerifyRasterStorageAndAtomics(TC.mBackendName, true);
			return;
		case EArdaCapabilityProbe::PipelineCache:
		{
			const auto Dir =
			    std::filesystem::path(ARDA_BACKEND_TEST_SHADER_DIR) / "CapabilityPipelineCache" / TC.mBackendName;
			VerifyCachedComputeShaderExecution(TC.mBackendName, Dir);
			const auto File = Dir / (std::string(TC.mBackendName) + ".pso-cache");
			ASSERT_TRUE(std::filesystem::is_regular_file(File));
			EXPECT_GT(std::filesystem::file_size(File), 24u);
			VerifyCachedComputeShaderExecution(TC.mBackendName, Dir);
			return;
		}
		case EArdaCapabilityProbe::ExtendedCommands:
			VerifyExtendedCommands(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::Resolve:
			VerifyResolveAndPlaneTracking(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::HeapAliasing:
			VerifyExplicitHeapAliasing(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::Bindless:
			VerifyBindlessDescriptorTable(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::RuntimeDescriptors:
			VerifyRuntimeDescriptorVersions(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::DescriptorBuffer:
			VerifyBindlessDescriptorTable(TC.mBackendName, false, true);
			VerifyDirectResourceAndSamplerHeapIndexing(TC.mBackendName, true);
			return;
		case EArdaCapabilityProbe::DirectResourceHeap:
			VerifyBindlessDescriptorTable(TC.mBackendName, true);
			return;
		case EArdaCapabilityProbe::DirectResourceAndSamplerHeaps:
			VerifyDirectResourceAndSamplerHeapIndexing(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::ExpandedDescriptors:
			VerifyExpandedDescriptors(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::Subgroup:
			VerifyComputeArithmetic(TC.mBackendName, "ArdaSubgroup", "SubgroupCS");
			return;
		case EArdaCapabilityProbe::Float16:
			VerifyComputeArithmetic(TC.mBackendName, "ArdaFloat16", "Float16CS");
			return;
		case EArdaCapabilityProbe::Int8:
			VerifyComputeArithmetic(TC.mBackendName, "ArdaInt8", "Int8CS");
			return;
		case EArdaCapabilityProbe::QueueBreadth:
			VerifyQueueBreadth(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::SparseResidency:
			VerifySparseResidencyAndStreamingBudget(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::StreamingBudget:
		{
			FArdaTestBackendScope Scope;
			if (InitLoadOnlyScope(Scope, TC.mBackendName))
			{
				VerifyStreamingBudget(*Scope.mDevice);
			}
			return;
		}
		case EArdaCapabilityProbe::WorkGraph:
			ASSERT_STREQ(TC.mBackendName, "native-d3d12");
			VerifyD3D12WorkGraphExecution();
			return;
		case EArdaCapabilityProbe::MeshShader:
			VerifyMeshPipelineCapabilityAndExecution(TC.mBackendName);
			VerifyMeshPipelineCapabilityAndExecution(TC.mBackendName, true);
			return;
		case EArdaCapabilityProbe::RayTracingPipeline:
			VerifyRayTracingPipelineCapabilityAndExecution(TC.mBackendName);
			VerifyRayTracingPipelineCapabilityAndExecution(TC.mBackendName, true);
			return;
		case EArdaCapabilityProbe::AccelerationStructure:
			VerifyAccelerationStructureLifecycleAndStateParity(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::InlineRayQuery:
			VerifyRayTracingSceneHitGroupsLocalArgumentsAndIndirect(TC.mBackendName, true);
			return;
		case EArdaCapabilityProbe::InstanceBuffer:
			VerifyRayTracingSceneHitGroupsLocalArgumentsAndIndirect(TC.mBackendName, false, true);
			return;
		case EArdaCapabilityProbe::RayTracingScene:
			VerifyRayTracingSceneHitGroupsLocalArgumentsAndIndirect(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::OpacityMicromap:
#if defined(ARDA_TEST_NATIVE_VULKAN)
			ASSERT_STREQ(TC.mBackendName, "native-vulkan");
			VerifyVulkanOpacityMicromapLifecycleAndStateParity();
#else
			FAIL() << "Opacity micromaps were advertised without Vulkan conformance support.";
#endif
			return;
		case EArdaCapabilityProbe::SamplerFeedback:
			ASSERT_STREQ(TC.mBackendName, "native-d3d12");
			VerifySamplerFeedbackStateParity();
			VerifySamplerFeedbackStateParity(true);
			return;
		case EArdaCapabilityProbe::CustomPresent:
#if defined(_WIN32)
			VerifyCustomPresentExecution(TC.mBackendName);
			return;
#endif
			FAIL() << "Custom present was advertised without a platform conformance implementation.";
			return;
		case EArdaCapabilityProbe::Queries:
			VerifyQueryExecution(TC.mBackendName);
			return;
		case EArdaCapabilityProbe::QueueTimestamps:
			VerifyPerQueueTimerExecution(TC.mBackendName);
			return;
		}
		FAIL() << "Unknown RHI capability conformance probe.";
	}

	bool HasReportedResourceLimits(const IArdaRHIDevice& Device)
	{
		for (const auto& Fact : GetResourceLimitFacts(Device.GetLimits()))
		{
			if (Fact.mValue)
			{
				return true;
			}
		}
		return false;
	}

	const std::vector<FArdaCapabilityDefinition>& GetCapabilityDefinitions()
	{
		static const std::vector<FArdaCapabilityDefinition> Defs = {
		    {"RayTracingInfrastructure", "ray-tracing.infrastructure", EArdaCapabilityProbe::RayTracingPipeline},
		    {"HardwareRayTracing", "ray-tracing.hardware", EArdaCapabilityProbe::AccelerationStructure},
		    {"RayTracingPipelineShaders", "ray-tracing.pipeline", EArdaCapabilityProbe::RayTracingPipeline},
		    {"InlineRayQueries", "ray-tracing.inline-query", EArdaCapabilityProbe::InlineRayQuery},
		    {"AccelerationStructures",
		        "ray-tracing.acceleration-structure",
		        EArdaCapabilityProbe::AccelerationStructure},
		    {"BottomLevelAccelerationStructures",
		        "ray-tracing.bottom-level-acceleration-structure",
		        EArdaCapabilityProbe::AccelerationStructure},
		    {"TopLevelAccelerationStructures",
		        "ray-tracing.top-level-acceleration-structure",
		        EArdaCapabilityProbe::AccelerationStructure},
		    {"AccelerationStructureBuildUpdate",
		        "ray-tracing.acceleration-structure-update",
		        EArdaCapabilityProbe::AccelerationStructure},
		    {"AccelerationStructureCompaction",
		        "ray-tracing.acceleration-structure-compaction",
		        EArdaCapabilityProbe::AccelerationStructure},
		    {"IndirectRayDispatch", "ray-tracing.indirect-dispatch", EArdaCapabilityProbe::RayTracingScene},
		    {"IndirectTopLevelBuild",
		        "ray-tracing.indirect-top-level-build",
		        EArdaCapabilityProbe::AccelerationStructure},
		    {"LocalShaderTableArguments",
		        "ray-tracing.local-shader-table-arguments",
		        EArdaCapabilityProbe::RayTracingScene},
		    {"PersistentShaderTables", "ray-tracing.persistent-shader-tables", EArdaCapabilityProbe::RayTracingScene},
		    {"OpacityMicromaps", "ray-tracing.opacity-micromap", EArdaCapabilityProbe::OpacityMicromap},
		    {"RayTracingTier", "ray-tracing.tier", EArdaCapabilityProbe::AccelerationStructure},
		    {"RayShaderIdentifierSize",
		        "ray-tracing.shader-identifier-bytes",
		        EArdaCapabilityProbe::RayTracingPipeline},
		    {"RayShaderRecordAlignment",
		        "ray-tracing.shader-record-alignment",
		        EArdaCapabilityProbe::RayTracingPipeline},
		    {"RayShaderTableAlignment", "ray-tracing.shader-table-alignment", EArdaCapabilityProbe::RayTracingPipeline},
		    {"AccelerationStructureAlignment",
		        "ray-tracing.acceleration-structure-alignment",
		        EArdaCapabilityProbe::AccelerationStructure},
		    {"MaximumRayRecursionDepth", "ray-tracing.recursion-depth", EArdaCapabilityProbe::RayTracingPipeline},
		    {"MaximumRayPayloadSize", "ray-tracing.max-payload-bytes", EArdaCapabilityProbe::RayTracingPipeline},
		    {"MaximumRayDispatchInvocations",
		        "ray-tracing.max-dispatch-invocations",
		        EArdaCapabilityProbe::RayTracingPipeline},
		    {"BindlessDescriptors", "descriptor.bindless", EArdaCapabilityProbe::Bindless},
		    {"RuntimeDescriptorArrays", "descriptor.runtime-arrays", EArdaCapabilityProbe::RuntimeDescriptors},
		    {"UnboundedDescriptorArrays", "descriptor.unbounded-arrays", EArdaCapabilityProbe::RuntimeDescriptors},
		    {"PartiallyBoundDescriptors", "descriptor.partially-bound", EArdaCapabilityProbe::RuntimeDescriptors},
		    {"DescriptorUpdateAfterBind", "descriptor.update-after-bind", EArdaCapabilityProbe::RuntimeDescriptors},
		    {"UpdateUnusedDescriptorsWhilePending",
		        "descriptor.update-unused-while-pending",
		        EArdaCapabilityProbe::RuntimeDescriptors},
		    {"VariableDescriptorCount", "descriptor.variable-count", EArdaCapabilityProbe::ExpandedDescriptors},
		    {"DirectResourceHeapIndexing",
		        "descriptor.direct-resource-heap-indexing",
		        EArdaCapabilityProbe::DirectResourceHeap},
		    {"DirectSamplerHeapIndexing",
		        "descriptor.direct-sampler-heap-indexing",
		        EArdaCapabilityProbe::DirectResourceAndSamplerHeaps},
		    {"DescriptorBuffer", "descriptor.buffer", EArdaCapabilityProbe::DescriptorBuffer},
		    {"DescriptorHeap", "descriptor.heap", EArdaCapabilityProbe::Bindless},
		    {"MaximumResourceDescriptors", "descriptor.resource-capacity", EArdaCapabilityProbe::Bindless},
		    {"MaximumSamplerDescriptors", "descriptor.sampler-capacity", EArdaCapabilityProbe::Bindless},
		    {"GraphicsQueue", "queue.graphics", EArdaCapabilityProbe::QueueBreadth},
		    {"ComputeQueue", "queue.compute", EArdaCapabilityProbe::QueueBreadth},
		    {"CopyQueue", "queue.copy", EArdaCapabilityProbe::QueueBreadth},
		    {"DedicatedComputeQueueFamily", "queue.dedicated-compute", EArdaCapabilityProbe::QueueBreadth},
		    {"DedicatedCopyQueueFamily", "queue.dedicated-copy", EArdaCapabilityProbe::QueueBreadth},
		    {"GpuQueueWaits", "queue.gpu-waits", EArdaCapabilityProbe::QueueBreadth},
		    {"TimelineSynchronization", "synchronization.timeline-semaphore", EArdaCapabilityProbe::QueueBreadth},
		    {"QueueFamilyOwnershipTransfer", "queue.family-ownership-transfer", EArdaCapabilityProbe::QueueBreadth},
		    {"SparseBindingQueue", "queue.sparse-binding", EArdaCapabilityProbe::SparseResidency},
		    {"GraphicsQueueFamilyIndex",
		        nullptr,
		        EArdaCapabilityProbe::QueueBreadth,
		        +[](const IArdaRHIDevice& D)
		        {
			        return D.GetQueueFamily(EArdaRHIQueueType::Graphics) != ArdaRHIInvalidQueueFamily;
		        }},
		    {"ComputeQueueFamilyIndex",
		        nullptr,
		        EArdaCapabilityProbe::QueueBreadth,
		        +[](const IArdaRHIDevice& D)
		        {
			        return D.GetQueueFamily(EArdaRHIQueueType::Compute) != ArdaRHIInvalidQueueFamily;
		        }},
		    {"CopyQueueFamilyIndex",
		        nullptr,
		        EArdaCapabilityProbe::QueueBreadth,
		        +[](const IArdaRHIDevice& D)
		        {
			        return D.GetQueueFamily(EArdaRHIQueueType::Copy) != ArdaRHIInvalidQueueFamily;
		        }},
		    {"SparseBinding", "resource.sparse-binding", EArdaCapabilityProbe::SparseResidency},
		    {"ReservedBuffers", "resource.reserved-buffer", EArdaCapabilityProbe::SparseResidency},
		    {"ReservedTexture2D", "resource.reserved-texture-2d", EArdaCapabilityProbe::SparseResidency},
		    {"ReservedTexture3D", "resource.reserved-texture-3d", EArdaCapabilityProbe::SparseResidency},
		    {"AliasedSparseMappings", "resource.aliased-sparse-mapping", EArdaCapabilityProbe::SparseResidency},
		    {"StreamingBudget", "memory.streaming-budget", EArdaCapabilityProbe::StreamingBudget},
		    {"StreamingBudgetReservation", "memory.budget-reservation", EArdaCapabilityProbe::StreamingBudget},
		    {"SparseTileSize", "resource.sparse-tile-bytes", EArdaCapabilityProbe::SparseResidency},
		    {"SubgroupOperations", "shader.wave-operations", EArdaCapabilityProbe::Subgroup},
		    {"NativeFloat16", "shader.float16", EArdaCapabilityProbe::Float16},
		    {"NativeInt8", "shader.integer-dot-product", EArdaCapabilityProbe::Int8},
		    {"BufferDeviceAddress", "resource.buffer-device-address", EArdaCapabilityProbe::InstanceBuffer},
		    {"MinimumSubgroupSize", "shader.subgroup-min-size", EArdaCapabilityProbe::Subgroup},
		    {"MaximumSubgroupSize", "shader.subgroup-max-size", EArdaCapabilityProbe::Subgroup},
		    {"MeshShaders", "shader.mesh", EArdaCapabilityProbe::MeshShader},
		    {"TaskShaders", "shader.task", EArdaCapabilityProbe::MeshShader},
		    {"MeshShaderTier", "shader.mesh-tier", EArdaCapabilityProbe::MeshShader},
		    {"WorkGraphs", "work-graph.dispatch", EArdaCapabilityProbe::WorkGraph},
		    {"WorkGraphTier", "work-graph.tier", EArdaCapabilityProbe::WorkGraph},
		    {"SamplerFeedback", "sampler.feedback", EArdaCapabilityProbe::SamplerFeedback},
		    {"SamplerFeedbackTier", "sampler.feedback-tier", EArdaCapabilityProbe::SamplerFeedback},
		    {"CustomPresent", "presentation.custom-present", EArdaCapabilityProbe::CustomPresent},
		    {"ConservativeRasterization", "rendering.conservative-rasterization", EArdaCapabilityProbe::Contract},
		    {"VariableRateShading", "rendering.variable-rate-shading", EArdaCapabilityProbe::Contract},
		    {"VirtualResources", "resource.virtual", EArdaCapabilityProbe::HeapAliasing},
		    {"ExplicitHeaps", "memory.explicit-heap", EArdaCapabilityProbe::HeapAliasing},
		    {"HeapCapacityAlignment", "memory.heap-capacity-alignment", EArdaCapabilityProbe::HeapAliasing},
		    {"StagingTextures", "texture.staging", EArdaCapabilityProbe::ExtendedCommands},
		    {"GeometryShaders", "shader.geometry", EArdaCapabilityProbe::GeometryShader},
		    {"TessellationShaders", "shader.tessellation", EArdaCapabilityProbe::TessellationShaders},
		    {"VertexShaderStoresAndAtomics", "shader.vertex-stores-and-atomics", EArdaCapabilityProbe::VertexStorage},
		    {"FragmentShaderStoresAndAtomics",
		        "shader.fragment-stores-and-atomics",
		        EArdaCapabilityProbe::FragmentStorage},
		    {"TextureCopies", "texture.copy", EArdaCapabilityProbe::ExtendedCommands},
		    {"TextureResolve", "texture.resolve", EArdaCapabilityProbe::Resolve},
		    {"ExplicitTransitions", "synchronization.explicit-transition", EArdaCapabilityProbe::ExtendedCommands},
		    {"SplitTransitions", "synchronization.split-transition", EArdaCapabilityProbe::ExtendedCommands},
		    {"IndirectCommands", "command.indirect", EArdaCapabilityProbe::ExtendedCommands},
		    {"IndirectFirstInstance", "command.indirect-first-instance", EArdaCapabilityProbe::IndirectFirstInstance},
		    {"FormatSupport", "format.support-reported", EArdaCapabilityProbe::ResourceAdmission},
		    {"ResourceLimits", nullptr, EArdaCapabilityProbe::ResourceAdmission, HasReportedResourceLimits},
		    {"AliasingBarriers", "synchronization.aliasing-barrier", EArdaCapabilityProbe::HeapAliasing},
		    {"Queries", "query.gpu", EArdaCapabilityProbe::Queries},
		    {"GraphicsTimestamps", "queue.graphics.timestamp-bits", EArdaCapabilityProbe::QueueTimestamps},
		    {"ComputeTimestamps", "queue.compute.timestamp-bits", EArdaCapabilityProbe::QueueTimestamps},
		    {"CopyTimestamps", "queue.copy.timestamp-bits", EArdaCapabilityProbe::QueueTimestamps},
		    {"PipelineCachePersistence", "pipeline.cache-persistence", EArdaCapabilityProbe::PipelineCache}};
		return Defs;
	}

	const std::vector<FArdaCapabilityConformanceCase>& GetCapabilityConformanceCases()
	{
		static const std::vector<FArdaCapabilityConformanceCase> Cases = []
		{
			std::vector<FArdaCapabilityConformanceCase> Result;
			std::vector<FArdaCapabilityDefinition> Unique;
			for (const auto& Def : GetCapabilityDefinitions())
			{
				if (std::none_of(Unique.begin(),
				        Unique.end(),
				        [&](const auto& E)
				        {
					        return E.mProbe == Def.mProbe;
				        }))
				{
					Unique.push_back(Def);
				}
			}
			const auto Add = [&](const char* Name, const char* Label)
			{
				for (const auto& Def : Unique)
				{
					Result.push_back({Name, Label, Def});
				}
			};
#if defined(_WIN32) && defined(ARDA_TEST_NATIVE_D3D12)
			Add("native-d3d12", "NativeD3D12Module");
#endif
#if defined(ARDA_TEST_NATIVE_VULKAN)
			Add("native-vulkan", "NativeVulkanModule");
#endif
			return Result;
		}();
		return Cases;
	}

	class FArdaRHICapabilityConformanceTest : public testing::TestWithParam<FArdaCapabilityConformanceCase>
	{
	};
}

TEST(ArdaBackend, CapabilityMatrixCoversSharedFeatures)
{
	std::ifstream Mapping(ARDA_BACKEND_TEST_SHADER_SOURCE_DIR "/../Private/RHI/Config/ArdaRHICapabilities.cpp");
	ASSERT_TRUE(Mapping);
	const std::string Source((std::istreambuf_iterator<char>(Mapping)), {});
	const std::regex Published(R"key(Features\.Add\("([a-z0-9.-]+)",)key");
	const auto& Defs = GetCapabilityDefinitions();
	const auto Limits = GetResourceLimitFacts({});
	const auto First = std::sregex_iterator(Source.begin(), Source.end(), Published);
	ASSERT_NE(First, std::sregex_iterator{});
	for (auto It = First; It != std::sregex_iterator{}; ++It)
	{
		const std::string Name = (*It)[1];
		const bool bHasWorkload = std::any_of(Defs.begin(),
		    Defs.end(),
		    [&](const auto& D)
		    {
			    return D.mFeatureName && Name == D.mFeatureName;
		    });
		const bool bIsLimit = std::any_of(Limits.begin(),
		    Limits.end(),
		    [&](const auto& F)
		    {
			    return Name == F.mName;
		    });
		EXPECT_TRUE(bHasWorkload || bIsLimit) << "Shared feature " << Name << " has no conformance case.";
	}
}

TEST_P(FArdaRHICapabilityConformanceTest, AdvertisedCapabilityConforms)
{
	const auto& TC = GetParam();
	bool bAnyAdvertised = false;
	{
		FArdaTestBackendScope Scope;
		if (!InitLoadOnlyScope(Scope, TC.mBackendName))
		{
			return;
		}
		const auto Features = Scope.mDevice->GetFeatures();
		ASSERT_TRUE(Features);
		VerifyCapabilityInvariants(*Features);
		for (const auto& Def : GetCapabilityDefinitions())
		{
			if (Def.mProbe == TC.mCapability.mProbe)
			{
				bAnyAdvertised |=
				    Def.mFeatureName ? Features->Supports(Def.mFeatureName) : Def.mIsAdvertised(*Scope.mDevice);
			}
		}
	}
	if (!bAnyAdvertised)
	{
		GTEST_SKIP() << TC.mBackendLabel << " does not advertise " << TC.mCapability.mName << " on this adapter.";
	}
	RunCapabilityProbe(TC);
}

INSTANTIATE_TEST_SUITE_P(NativeHardware,
    FArdaRHICapabilityConformanceTest,
    testing::ValuesIn(GetCapabilityConformanceCases()),
    [](const testing::TestParamInfo<FArdaCapabilityConformanceCase>& Info)
    {
	    return std::string(Info.param.mBackendLabel) + "_" + Info.param.mCapability.mName;
    });

#if defined(_WIN32) && defined(ARDA_TEST_NATIVE_D3D12)
TEST(ArdaBackend, D3D12DeferredSubmissionLifetimeSurvivesImmediateRelease)
{
	VerifyD3D12DeferredSubmissionLifetime();
}
#endif

TEST(ArdaBackend, TimestampCountersWrapAtQueueValidWidth)
{
	EXPECT_EQ(ArdaTimestampElapsedTicks((uint64_t{1} << 36) - 3, 4, 36), 7u);
	EXPECT_EQ(ArdaTimestampElapsedTicks(UINT64_MAX - 2, 4, 64), 7u);
	EXPECT_EQ(ArdaTimestampElapsedTicks(12, 29, 48), 17u);
	EXPECT_EQ(ArdaTimestampElapsedTicks(12, 29, 0), 0u);
	EXPECT_EQ(ArdaTimestampElapsedTicks(12, 29, 65), 0u);
	FArdaRHIQueueCapabilities Caps;
	EXPECT_FALSE(Caps.SupportsTimestamps(EArdaRHIQueueType::Graphics));
	Caps.mGraphicsTimestampValidBits = 36;
	Caps.mCopyTimestampValidBits = 64;
	EXPECT_TRUE(Caps.SupportsTimestamps(EArdaRHIQueueType::Graphics));
	EXPECT_FALSE(Caps.SupportsTimestamps(EArdaRHIQueueType::Copy));
	Caps.mbCopy = true;
	EXPECT_TRUE(Caps.SupportsTimestamps(EArdaRHIQueueType::Copy));
}

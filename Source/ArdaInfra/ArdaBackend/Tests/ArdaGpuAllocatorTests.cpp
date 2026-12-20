#include "ArdaBackend.h"
#include "ArdaTestBackend.h"
#include "ArdaTestFakes.h"
#include "ArdaTestRhiHelpers.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Device/ArdaRHIDevicePrivate.h"
#include "RHI/Memory/ArdaGpuAllocator.h"

#include <gtest/gtest.h>

#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>
#include <unordered_set>

namespace
{
	using namespace arda;

	struct FArdaAllocatorObjectCounts
	{
		std::atomic<uint64_t> mDestroyedBuffers{0};
		std::atomic<uint64_t> mDestroyedTextures{0};
		std::atomic<uint64_t> mDestroyedHeaps{0};
	};

	class FArdaAllocatorObject final : public FArdaStubProviderObject
	{
	public:
		FArdaAllocatorObject(EArdaRHIResourceType Type,
		    uint64_t ByteSize,
		    eastl::shared_ptr<FArdaAllocatorObjectCounts> Counts)
		    : mType(Type),
		      mByteSize(ByteSize),
		      mCounts(eastl::move(Counts)),
		      mIdentity(NextIdentity())
		{
		}

		const void* GetIdentity() const noexcept override
		{
			return mIdentity;
		}

		~FArdaAllocatorObject() override
		{
			if (mType == EArdaRHIResourceType::Buffer)
			{
				++mCounts->mDestroyedBuffers;
			}
			else if (mType == EArdaRHIResourceType::Texture)
			{
				++mCounts->mDestroyedTextures;
			}
			else
			{
				++mCounts->mDestroyedHeaps;
			}
		}

		FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return mHeap ? mHeap->GetMemoryAllocationInfo()
			             : FArdaRHIMemoryAllocationInfo{mIdentity, mByteSize, mByteSize != 0};
		}

		FArdaProviderObjectRef mHeap;

	private:
		static const void* NextIdentity() noexcept
		{
			static std::atomic<uintptr_t> Next{0x10000};
			return reinterpret_cast<const void*>(Next.fetch_add(16, std::memory_order_relaxed));
		}

		EArdaRHIResourceType mType;
		uint64_t mByteSize;
		eastl::shared_ptr<FArdaAllocatorObjectCounts> mCounts;
		const void* mIdentity = nullptr;
	};

	class FArdaAllocatorProvider final : public FArdaStubProviderDevice
	{
	public:
		explicit FArdaAllocatorProvider(eastl::shared_ptr<FArdaBackendFeatureList> Features = {})
		{
			mCapabilities.mbHeaps = true;
			mCapabilities.mbVirtualResources = true;
			mCapabilities.PublishBackendFeatures(eastl::move(Features));
		}

		const char* GetTextureImportTypeName() const noexcept override
		{
			return "";
		}

		const char* GetBufferImportTypeName() const noexcept override
		{
			return "";
		}

		FArdaProviderObjectResult CreateBuffer(const FArdaRHIBufferDesc& Desc) override
		{
			++mBufferCreationAttempts;
			if (mbFailBufferCreation)
			{
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Injected allocation failure.")};
			}
			return {eastl::make_shared<FArdaAllocatorObject>(EArdaRHIResourceType::Buffer,
			            Desc.mbVirtual ? 0 : Desc.mByteSize,
			            mCounts),
			    {}};
		}

		FArdaProviderObjectResult CreateTexture(const FArdaRHITextureDesc& Desc) override
		{
			++mTextureCreationAttempts;
			return {eastl::make_shared<FArdaAllocatorObject>(EArdaRHIResourceType::Texture,
			            Desc.mbVirtual ? 0 : TextureSize(Desc),
			            mCounts),
			    {}};
		}

		FArdaProviderObjectResult CreateHeap(const FArdaRHIHeapDesc& Desc) override
		{
			++mHeapCreationAttempts;
			return {eastl::make_shared<FArdaAllocatorObject>(EArdaRHIResourceType::Heap, Desc.mCapacity, mCounts), {}};
		}

		bool CanReuseBuffer(const FArdaProviderObjectRef&, const FArdaRHIBufferDesc&) const noexcept override
		{
			return mbAllowResourceReuse;
		}

		bool CanReuseBufferForQueue(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    EArdaRHIQueueType) const noexcept override
		{
			return mbAllowResourceReuse;
		}

		bool CanReuseTexture(const FArdaProviderObjectRef&, const FArdaRHITextureDesc&) const noexcept override
		{
			return mbAllowResourceReuse;
		}

		TArdaRHIResult<FArdaRHIMemoryRequirements> QueryBufferMemoryRequirements(
		    const FArdaRHIBufferDesc& Desc) override
		{
			return {{Desc.mByteSize, 256, 1}, {}};
		}

		TArdaRHIResult<FArdaRHIMemoryRequirements> QueryTextureMemoryRequirements(
		    const FArdaRHITextureDesc& Desc) override
		{
			return {{TextureSize(Desc), 256, 1}, {}};
		}

		TArdaRHIResult<FArdaRHIMemoryRequirements> GetBufferMemoryRequirements(const FArdaProviderObjectRef& Buffer,
		    const FArdaRHIBufferDesc& Desc) override
		{
			if (mbRetainQueriedBuffer)
			{
				mPendingBuffer = Buffer;
			}
			return QueryBufferMemoryRequirements(Desc);
		}

		TArdaRHIResult<FArdaRHIMemoryRequirements> GetTextureMemoryRequirements(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc& Desc) override
		{
			return QueryTextureMemoryRequirements(Desc);
		}

		FArdaRHIStatus BindBufferMemory(const FArdaProviderObjectRef& Buffer,
		    const FArdaRHIBufferDesc&,
		    const FArdaProviderObjectRef& Heap,
		    uint64_t) override
		{
			++mBufferBindingAttempts;
			if (mbFailMemoryBinding)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Injected heap binding failure.");
			}
			static_cast<FArdaAllocatorObject*>(Buffer.get())->mHeap = Heap;
			return {};
		}

		FArdaRHIStatus BindTextureMemory(const FArdaProviderObjectRef& Texture,
		    const FArdaRHITextureDesc&,
		    const FArdaProviderObjectRef& Heap,
		    uint64_t) override
		{
			++mTextureBindingAttempts;
			if (mbFailMemoryBinding)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Injected heap binding failure.");
			}
			static_cast<FArdaAllocatorObject*>(Texture.get())->mHeap = Heap;
			return {};
		}

		FArdaProviderObjectResult CreateShader(const FArdaRHIShaderDesc&) override
		{
			return {eastl::make_shared<FArdaStubProviderObject>(), {}};
		}

		FArdaProviderObjectResult CreateBindingLayout(const FArdaRHIBindingLayoutDesc&) override
		{
			return {eastl::make_shared<FArdaStubProviderObject>(), {}};
		}

		FArdaProviderObjectResult CreateGraphicsPipeline(const FArdaProviderGraphicsPipelineCreateInfo&) override
		{
			return {eastl::make_shared<FArdaStubProviderObject>(), {}};
		}

		FArdaProviderObjectResult CreateBindingSet(const FArdaRHIBindingSetDesc&,
		    const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderBinding>&) override
		{
			return {eastl::make_shared<FArdaStubProviderObject>(), {}};
		}

		FArdaRHIStatus WaitForIdle() override
		{
			mPendingBuffer.reset();
			return {};
		}

		eastl::shared_ptr<FArdaAllocatorObjectCounts> mCounts = eastl::make_shared<FArdaAllocatorObjectCounts>();
		FArdaProviderObjectRef mPendingBuffer;
		std::atomic<uint64_t> mBufferCreationAttempts{0}, mTextureCreationAttempts{0}, mHeapCreationAttempts{0};
		std::atomic<uint64_t> mBufferBindingAttempts{0}, mTextureBindingAttempts{0};
		bool mbFailBufferCreation = false, mbFailMemoryBinding = false, mbAllowResourceReuse = true;
		bool mbRetainQueriedBuffer = false;

	private:
		static uint64_t TextureSize(const FArdaRHITextureDesc& Desc)
		{
			return uint64_t(Desc.mWidth) * Desc.mHeight * Desc.mDepth * Desc.mArraySize * 4;
		}
	};

	class FArdaTestWindowSurface final : public IArdaWindowSurface
	{
	public:
		FArdaNativeWindowDesc GetNativeWindowDesc() const noexcept override
		{
			return {};
		}
	};

	class FArdaTestSwapChain final : public IArdaSwapChain
	{
	public:
		FArdaTestSwapChain(uint32_t W, uint32_t H, bool* OutDestroyed = nullptr)
		    : mWidth(W),
		      mHeight(H),
		      mOutDestroyed(OutDestroyed)
		{
		}

		~FArdaTestSwapChain() override
		{
			if (mOutDestroyed)
			{
				static_cast<void>(GetBackendError());
				*mOutDestroyed = true;
			}
		}

		bool Resize(uint32_t, uint32_t) override
		{
			return false;
		}

		bool AcquireFrame(FArdaRHIFramebufferRef&) override
		{
			return false;
		}

		void PrepareSubmit() override
		{
		}

		bool Present() override
		{
			return false;
		}

		void WaitForIdle() noexcept override
		{
		}

		EArdaRHIFormat GetFormat() const noexcept override
		{
			return EArdaRHIFormat::RGBA8UNorm;
		}

		uint32_t GetWidth() const noexcept override
		{
			return mWidth;
		}

		uint32_t GetHeight() const noexcept override
		{
			return mHeight;
		}

		const eastl::string& GetError() const noexcept override
		{
			return mError;
		}

	private:
		uint32_t mWidth, mHeight;
		bool* mOutDestroyed;
		eastl::string mError;
	};

	struct FArdaTestPresentationState
	{
		uint32_t mSwapChainAttempts = 0, mDestroyedRuntimes = 0;
		bool mbFailSwapChainCreation = false;
	};

	class FArdaTestPresentationRuntime final : public IArdaGraphicsRuntimeDeviceContext
	{
	public:
		explicit FArdaTestPresentationRuntime(FArdaTestPresentationState& State)
		    : mState(State)
		{
		}

		~FArdaTestPresentationRuntime() override
		{
			++mState.mDestroyedRuntimes;
		}

		FArdaSwapChainCreateResult CreateSwapChain(uint32_t W, uint32_t H, FArdaRHIDeviceRef Device) override
		{
			++mState.mSwapChainAttempts;
			EXPECT_TRUE(Device);
			EXPECT_FALSE(IsBackendInitialized());
			EXPECT_FALSE(GetDevice());
			EXPECT_TRUE(GetDevices().empty());
			EXPECT_EQ(GetActiveGraphicsRuntime(), nullptr);
			if (mState.mbFailSwapChainCreation)
			{
				return {{}, "Injected swap chain creation failure."};
			}
			return {eastl::make_unique<FArdaTestSwapChain>(W, H), {}};
		}

	private:
		FArdaTestPresentationState& mState;
	};

	class FArdaTestPresentationModule final : public IArdaGraphicsRuntimeExtension
	{
	public:
		FArdaTestPresentationModule()
		{
			mDescriptor.mRuntimeId = "test-presentation";
			mDescriptor.mDisplayName = "Presentation test backend";
			mDescriptor.mShaderBinaryFormat = EArdaShaderBinaryFormat::BackendDefined;
			mDescriptor.mShaderArtifactExtension = ".testbin";
			mDescriptor.mbSupportsOwnedDevice = true;
		}

		const FArdaGraphicsRuntimeDesc& GetDesc() const noexcept override
		{
			++mDescriptorReads;
			static_cast<void>(IsBackendInitialized());
			return mDescriptor;
		}

		TArdaRHIResult<eastl::vector<FArdaAdapterInfo>> EnumerateAdapters() const override
		{
			return {{GetAdapter("test-adapter"), GetAdapter("second-adapter")}, {}};
		}

		FArdaGraphicsRuntimeDeviceCreateResult CreateDevice(const FArdaBackendConfiguration&,
		    const FArdaAdapterId& RequestedAdapter,
		    IArdaWindowSurface*,
		    const IArdaExternalDeviceProvider*) override
		{
			const bool bSecond = RequestedAdapter.mValue == "second-adapter";
			auto Features = eastl::make_shared<FArdaBackendFeatureList>();
			Features->Add("example.tier", bSecond ? 1 : 3);
			Features->Add("example.mask", bSecond ? 0 : 4);
			return {EArdaInitializeResult::Success,
			    GetAdapter(bSecond ? "second-adapter" : "test-adapter"),
			    eastl::make_unique<FArdaTestPresentationRuntime>(mState),
			    eastl::make_shared<FArdaAllocatorProvider>(eastl::move(Features)),
			    {}};
		}

		FArdaRHIStatus ConfigureShaderCompileInvocation(FArdaBackendShaderCompileInvocation&) const override
		{
			return FArdaRHIStatus::Success();
		}

		FArdaTestPresentationState mState;
		mutable uint32_t mDescriptorReads = 0;

	private:
		FArdaAdapterInfo GetAdapter(const char* Id) const
		{
			FArdaAdapterInfo Adapter;
			Adapter.mId = {mDescriptor.mRuntimeId, Id};
			Adapter.mName = "Test adapter";
			return Adapter;
		}

		FArdaGraphicsRuntimeDesc mDescriptor;
	};

	class FArdaBackendPresentationTest : public testing::Test
	{
	protected:
		void SetUp() override
		{
			ShutdownBackend();
			mOriginalConfiguration = GetBackendConfiguration();
			mModule = eastl::make_shared<FArdaTestPresentationModule>();
			ASSERT_TRUE(GetArdaGraphicsRuntimeRegistry().RegisterRuntime(mModule));
			FArdaBackendConfiguration Config;
			Config.mBackendName = mModule->GetDesc().mRuntimeId;
			Config.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
			Config.mPipelineCacheDirectory.clear();
			ASSERT_TRUE(ConfigureBackend(Config)) << GetBackendError().c_str();
		}

		void TearDown() override
		{
			ShutdownBackend();
			EXPECT_TRUE(GetArdaGraphicsRuntimeRegistry().UnregisterRuntime("test-presentation"));
			if (!mOriginalConfiguration.mBackendName.empty() ||
			    GetArdaGraphicsRuntimeRegistry().FindDefaultRuntime())
			{
				EXPECT_TRUE(ConfigureBackend(mOriginalConfiguration));
			}
		}

		eastl::shared_ptr<FArdaTestPresentationModule> mModule;
		FArdaTestWindowSurface mSurface;
		FArdaBackendConfiguration mOriginalConfiguration;
	};

	class FArdaGpuAllocatorTest : public testing::Test
	{
	protected:
		static FArdaRHIBufferDesc BufferDesc(bool bVirtual = false)
		{
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 1024;
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			Desc.mbVirtual = bVirtual;
			return Desc;
		}

		static FArdaRHITextureDesc TextureDesc(bool bVirtual = false)
		{
			FArdaRHITextureDesc Desc;
			Desc.mUsage = EArdaRHITextureUsage::ShaderResource;
			Desc.mWidth = Desc.mHeight = 16;
			Desc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			Desc.mbVirtual = bVirtual;
			return Desc;
		}

		static FArdaRHIHeapDesc HeapDesc()
		{
			FArdaRHIHeapDesc Desc;
			Desc.mCapacity = 65536;
			Desc.mMemoryTypeBits = 1;
			return Desc;
		}

		eastl::shared_ptr<FArdaAllocatorProvider> mProvider = eastl::make_shared<FArdaAllocatorProvider>();
		FArdaRHIDeviceRef mDevice = CreateArdaRHIDevice(mProvider);
	};

	class FArdaGpuAllocatorGpuTest : public FArdaTestBackendFixture
	{
	protected:
		void ConfigureTestBackend(FArdaBackendConfiguration& Config) override
		{
			Config.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
		}

		void SetUp() override
		{
			FArdaTestBackendFixture::SetUp();
			if (mDevice)
			{
				mDevice->TrimGpuAllocator();
			}
		}

		void TearDown() override
		{
			if (mDevice)
			{
				EXPECT_TRUE(mDevice->WaitForIdle());
				mDevice->RunGarbageCollection();
				mDevice->TrimGpuAllocator();
			}
			FArdaTestBackendFixture::TearDown();
		}

		static FArdaRHIBufferDesc MakeGpuBufferDesc(bool bVirtual = false)
		{
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 1024;
			Desc.mUsage = EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess;
			Desc.mInitialState = EArdaRHIResourceState::Common;
			Desc.mbVirtual = bVirtual;
			Desc.mDebugName = "GPU allocator buffer";
			return Desc;
		}
	};

	// ================================
	// Presentation & Feature Publication Tests
	// ================================

	TEST_F(FArdaBackendPresentationTest, DuplicateInitAndFailedSwapChainPreserveState)
	{
		const auto Reads = mModule->mDescriptorReads;
		EXPECT_EQ(GetArdaGraphicsRuntimeRegistry().FindRuntime("test-presentation").get(), mModule.get());
		FArdaShaderTarget Target;
		EXPECT_TRUE(ResolveShaderTarget("test-presentation", Target));
		EXPECT_EQ(mModule->mDescriptorReads, Reads);

		eastl::unique_ptr<IArdaSwapChain> SwapChain;
		ASSERT_EQ(InitializeBackendForPresentation(mSurface, 32, 24, SwapChain), EArdaInitializeResult::Success);
		ASSERT_TRUE(SwapChain);
		const auto* OrigSwap = SwapChain.get();
		const auto OrigDev = GetDevice();
		EXPECT_EQ(InitializeBackendForPresentation(mSurface, 64, 48, SwapChain), EArdaInitializeResult::Failure);
		EXPECT_EQ(SwapChain.get(), OrigSwap);
		EXPECT_EQ(GetDevice(), OrigDev);
		EXPECT_EQ(mModule->mState.mSwapChainAttempts, 1u);

		ShutdownBackend();
		mModule->mState.mbFailSwapChainCreation = true;
		const auto DestroyedBefore = mModule->mState.mDestroyedRuntimes;
		bool bOrigDestroyed = false;
		SwapChain = eastl::make_unique<FArdaTestSwapChain>(16, 12, &bOrigDestroyed);
		OrigSwap = SwapChain.get();
		EXPECT_EQ(InitializeBackendForPresentation(mSurface, 32, 24, SwapChain), EArdaInitializeResult::Failure);
		EXPECT_STREQ(GetBackendError().c_str(), "Injected swap chain creation failure.");
		EXPECT_EQ(mModule->mState.mDestroyedRuntimes, DestroyedBefore + 1);
		EXPECT_EQ(SwapChain.get(), OrigSwap);
		EXPECT_FALSE(bOrigDestroyed || IsBackendInitialized() || GetDevice() || !GetDevices().empty());

		mModule->mState.mbFailSwapChainCreation = false;
		ASSERT_EQ(InitializeBackendForPresentation(mSurface, 32, 24, SwapChain), EArdaInitializeResult::Success);
		EXPECT_TRUE(SwapChain && bOrigDestroyed && IsBackendInitialized() && GetDevice());
		EXPECT_EQ(GetActiveGraphicsRuntime().get(), mModule.get());
	}

	TEST_F(FArdaBackendPresentationTest, PerDeviceFeaturesAndRequirementValidation)
	{
		const char* Provider = "test-presentation";
		auto Config = GetBackendConfiguration();
		Config.mAdapters = {{Provider, "test-adapter"}, {Provider, "second-adapter"}};
		Config.mRequiredFeatures = {{"example.tier", 1}};
		ASSERT_TRUE(ConfigureBackend(Config) && InitializeBackend());

		const auto First = GetBackendFeatures(0);
		const auto Second = GetBackendFeatures(1);
		ASSERT_TRUE(First && Second);
		EXPECT_EQ(First, GetBackendFeatures());
		EXPECT_EQ(Second, GetDevice(1)->GetFeatures());
		EXPECT_TRUE(First->Supports("example.tier", 3));
		EXPECT_FALSE(Second->Supports("example.tier", 3));
		EXPECT_TRUE(First->Supports("example.mask", 0, 4));
		EXPECT_FALSE(First->Supports("example.mask", 0, 2));
		EXPECT_FALSE(Second->Supports("example.missing", 0));
		EXPECT_FALSE(GetBackendFeatures(2));
		ASSERT_TRUE(SetDefaultDevice(1));
		EXPECT_EQ(Second, GetBackendFeatures());
		ShutdownBackend();
		EXPECT_FALSE(GetBackendFeatures());
		EXPECT_TRUE(First->Supports("example.tier", 3));

		Config.mRequiredFeatures = {{"example.mask", 0, 4}};
		ASSERT_TRUE(ConfigureBackend(Config));
		EXPECT_FALSE(InitializeBackend());
		EXPECT_EQ(GetBackendInitializeResult(), EArdaInitializeResult::Unavailable);
		EXPECT_NE(GetBackendError().find("example.mask"), eastl::string::npos);

		Config.mRequiredFeatures = {{"VK_EXT_example"}};
		EXPECT_FALSE(ConfigureBackend(Config));
		Config.mRequiredFeatures = {{"example.unreported", 0}};
		ASSERT_TRUE(ConfigureBackend(Config));
		EXPECT_FALSE(InitializeBackend());
	}

	// ================================
	// CPU GPU Allocator & Facade Lifetime Tests
	// ================================

	TEST_F(FArdaGpuAllocatorTest, ReuseExclusivityPendingLeasesAndDeviceIsolation)
	{
		// Reuse across debug names
		auto BufDesc = BufferDesc();
		BufDesc.mDebugName = "First";
		auto Buf = mDevice->CreateBuffer(BufDesc);
		ASSERT_TRUE(Buf);
		const void* BufId = Buf.mValue->GetPhysicalIdentity();
		Buf.mValue.Reset();
		BufDesc.mDebugName = "Second";
		auto ReusedBuf = mDevice->CreateBuffer(BufDesc);
		ASSERT_TRUE(ReusedBuf);
		EXPECT_EQ(ReusedBuf.mValue->GetPhysicalIdentity(), BufId);
		EXPECT_STREQ(ReusedBuf.mValue->GetDebugName(), "Second");
		EXPECT_EQ(mProvider->mBufferCreationAttempts, 1u);

		// Concurrent live allocations never alias
		auto Buf2 = mDevice->CreateBuffer(BufferDesc());
		auto Tex1 = mDevice->CreateTexture(TextureDesc());
		auto Tex2 = mDevice->CreateTexture(TextureDesc());
		auto Heap1 = mDevice->CreateHeap(HeapDesc());
		auto Heap2 = mDevice->CreateHeap(HeapDesc());
		ASSERT_TRUE(Buf2 && Tex1 && Tex2 && Heap1 && Heap2);
		EXPECT_NE(ReusedBuf.mValue->GetPhysicalIdentity(), Buf2.mValue->GetPhysicalIdentity());
		EXPECT_NE(Tex1.mValue->GetPhysicalIdentity(), Tex2.mValue->GetPhysicalIdentity());
		EXPECT_NE(Heap1.mValue->GetMemoryAllocationInfo().mIdentity, Heap2.mValue->GetMemoryAllocationInfo().mIdentity);
		EXPECT_EQ(mDevice->GetGpuAllocatorStats().mCachedResources, 0u);

		// Native submission lease blocks reuse and trim until released
		mProvider->mbRetainQueriedBuffer = true;
		ASSERT_TRUE(mDevice->GetBufferMemoryRequirements(Buf2.mValue));
		mProvider->mbRetainQueriedBuffer = false;
		const void* PendingId = Buf2.mValue->GetPhysicalIdentity();
		Buf2.mValue.Reset();
		mDevice->RunGarbageCollection();
		mDevice->TrimGpuAllocator();
		EXPECT_EQ(mProvider->mCounts->mDestroyedBuffers, 0u);
		auto Indep = mDevice->CreateBuffer(BufferDesc());
		ASSERT_TRUE(Indep);
		EXPECT_NE(Indep.mValue->GetPhysicalIdentity(), PendingId);
		mProvider->mPendingBuffer.reset();
		auto Recovered = mDevice->CreateBuffer(BufferDesc());
		ASSERT_TRUE(Recovered);
		EXPECT_EQ(Recovered.mValue->GetPhysicalIdentity(), PendingId);

		// Separate devices have isolated caches
		Recovered.mValue.Reset();
		const auto OtherProvider = eastl::make_shared<FArdaAllocatorProvider>();
		const auto OtherDevice = CreateArdaRHIDevice(OtherProvider);
		const auto OtherBuf = OtherDevice->CreateBuffer(BufferDesc());
		ASSERT_TRUE(OtherBuf);
		EXPECT_NE(OtherBuf.mValue->GetPhysicalIdentity(), PendingId);
		EXPECT_EQ(OtherDevice->GetGpuAllocatorStats().mBufferCacheHits, 0u);
	}

	TEST_F(FArdaGpuAllocatorTest, PlacedCacheAndDescriptorCompatibility)
	{
		auto Heap = mDevice->CreateHeap(HeapDesc());
		ASSERT_TRUE(Heap);
		auto VBufDesc = BufferDesc(true);
		auto VTexDesc = TextureDesc(true);
		auto Buf = mDevice->CreatePlacedBuffer(VBufDesc, Heap.mValue, 0);
		auto Tex = mDevice->CreatePlacedTexture(VTexDesc, Heap.mValue, 4096);
		ASSERT_TRUE(Buf && Tex);
		const void* HeapId = Heap.mValue->GetMemoryAllocationInfo().mIdentity;
		const void* BufId = Buf.mValue->GetPhysicalIdentity();
		const void* TexId = Tex.mValue->GetPhysicalIdentity();

		// Releasing graph returns heap + placed objects cleanly
		Buf.mValue.Reset();
		Tex.mValue.Reset();
		Heap.mValue.Reset();
		mDevice->RunGarbageCollection();
		auto ReusedHeap = mDevice->CreateHeap(HeapDesc());
		ASSERT_TRUE(ReusedHeap);
		EXPECT_EQ(ReusedHeap.mValue->GetMemoryAllocationInfo().mIdentity, HeapId);
		auto ReusedBuf = mDevice->CreatePlacedBuffer(VBufDesc, ReusedHeap.mValue, 0);
		auto ReusedTex = mDevice->CreatePlacedTexture(VTexDesc, ReusedHeap.mValue, 4096);
		ASSERT_TRUE(ReusedBuf && ReusedTex);
		EXPECT_EQ(ReusedBuf.mValue->GetPhysicalIdentity(), BufId);
		EXPECT_EQ(ReusedTex.mValue->GetPhysicalIdentity(), TexId);

		// Different offset, heap, or size misses placed cache
		ReusedBuf.mValue.Reset();
		auto Heap2 = mDevice->CreateHeap(HeapDesc());
		ASSERT_TRUE(Heap2);
		auto DiffOff = mDevice->CreatePlacedBuffer(VBufDesc, ReusedHeap.mValue, 4096);
		auto DiffHeap = mDevice->CreatePlacedBuffer(VBufDesc, Heap2.mValue, 0);
		auto Bigger = VBufDesc;
		Bigger.mByteSize *= 2;
		auto DiffSize = mDevice->CreatePlacedBuffer(Bigger, ReusedHeap.mValue, 0);
		ASSERT_TRUE(DiffOff && DiffHeap && DiffSize);
		EXPECT_NE(DiffOff.mValue->GetPhysicalIdentity(), BufId);
		EXPECT_NE(DiffHeap.mValue->GetPhysicalIdentity(), BufId);
		EXPECT_NE(DiffSize.mValue->GetPhysicalIdentity(), BufId);
		EXPECT_EQ(mDevice->CreatePlacedBuffer(VBufDesc, ReusedHeap.mValue, 0).mValue->GetPhysicalIdentity(), BufId);

		// Committed descriptor mismatches miss cache (stride, usage, state, restore policy)
		auto Orig = mDevice->CreateBuffer(BufferDesc());
		ASSERT_TRUE(Orig);
		const void* OrigId = Orig.mValue->GetPhysicalIdentity();
		Orig.mValue.Reset();
		auto CheckBufMiss = [&](auto Mutate)
		{
			auto D = BufferDesc();
			Mutate(D);
			auto R = mDevice->CreateBuffer(D);
			ASSERT_TRUE(R);
			EXPECT_NE(R.mValue->GetPhysicalIdentity(), OrigId);
		};
		CheckBufMiss(
		    [](auto& D)
		    {
			    D.mStructureStride = 16;
		    });
		CheckBufMiss(
		    [](auto& D)
		    {
			    D.mUsage = EArdaRHIBufferUsage::ShaderResource;
		    });
		CheckBufMiss(
		    [](auto& D)
		    {
			    D.mInitialState = EArdaRHIResourceState::CopyDest;
		    });
		CheckBufMiss(
		    [](auto& D)
		    {
			    D.mbKeepInitialState = true;
		    });
		EXPECT_EQ(mDevice->CreateBuffer(BufferDesc()).mValue->GetPhysicalIdentity(), OrigId);

		auto OrigTexDesc = TextureDesc();
		OrigTexDesc.mInitialState = EArdaRHIResourceState::Common;
		auto OrigTex = mDevice->CreateTexture(OrigTexDesc);
		ASSERT_TRUE(OrigTex);
		const void* OrigTexId = OrigTex.mValue->GetPhysicalIdentity();
		OrigTex.mValue.Reset();
		auto DTex = OrigTexDesc;
		DTex.mInitialState = EArdaRHIResourceState::CopyDest;
		EXPECT_NE(mDevice->CreateTexture(DTex).mValue->GetPhysicalIdentity(), OrigTexId);
		DTex = OrigTexDesc;
		DTex.mbKeepInitialState = true;
		EXPECT_NE(mDevice->CreateTexture(DTex).mValue->GetPhysicalIdentity(), OrigTexId);
		EXPECT_EQ(mDevice->CreateTexture(OrigTexDesc).mValue->GetPhysicalIdentity(), OrigTexId);
	}

	TEST_F(FArdaGpuAllocatorTest, FacadeGenerationIsolationAndFramebufferValidation)
	{
		auto OldBuf = mDevice->CreateBuffer(BufferDesc());
		auto OldTex = mDevice->CreateTexture(TextureDesc());
		auto OldHeap = mDevice->CreateHeap(HeapDesc());
		ASSERT_TRUE(OldBuf && OldTex && OldHeap);
		auto OldView = mDevice->CreateShaderResourceView(OldTex.mValue, {});
		FArdaRHIBindingLayoutDesc BLDesc;
		BLDesc.mVisibility = EArdaRHIShaderStage::Pixel;
		BLDesc.mItems.push_back({0, 1, EArdaRHIBindingType::TextureSRV});
		auto OldBL = mDevice->CreateBindingLayout(BLDesc);
		FArdaRHIVertexAttributeDesc Attr;
		Attr.mSemanticName = "POSITION";
		Attr.mFormat = EArdaRHIFormat::RGB32Float;
		Attr.mElementStride = 12;
		auto OldIL = mDevice->CreateInputLayout({Attr});
		const uint32_t Code = 1;
		FArdaRHIShaderDesc ShDesc{EArdaRHIShaderStage::Vertex, &Code, sizeof(Code), "main", {}, nullptr};
		auto OldSh = mDevice->CreateShader(ShDesc);
		ASSERT_TRUE(OldView && OldBL && OldIL && OldSh);

		mDevice.Reset();
		mDevice = CreateArdaRHIDevice(mProvider);
		auto NewBuf = mDevice->CreateBuffer(BufferDesc());
		auto NewTex = mDevice->CreateTexture(TextureDesc());
		auto NewBL = mDevice->CreateBindingLayout(BLDesc);
		auto NewIL = mDevice->CreateInputLayout({Attr});
		auto NewSh = mDevice->CreateShader(ShDesc);
		ASSERT_TRUE(NewBuf && NewTex && NewBL && NewIL && NewSh);
		auto NewView = mDevice->CreateShaderResourceView(NewTex.mValue, {});
		ASSERT_TRUE(NewView);

		EXPECT_EQ(mDevice->GetBufferMemoryRequirements(OldBuf.mValue).mStatus.mCode, EArdaRHIResult::WrongDevice);
		EXPECT_EQ(mDevice->GetTextureMemoryRequirements(OldTex.mValue).mStatus.mCode, EArdaRHIResult::WrongDevice);
		EXPECT_EQ(mDevice->CreateShaderResourceView(OldTex.mValue, {}).mStatus.mCode, EArdaRHIResult::WrongDevice);
		EXPECT_EQ(mDevice->CreatePlacedBuffer(BufferDesc(), OldHeap.mValue, 0).mStatus.mCode,
		    EArdaRHIResult::WrongDevice);
		auto MakeSet = [&](const FArdaRHIBindingLayoutRef& L, const FArdaRHIShaderResourceViewRef& V)
		{
			FArdaRHIBindingSetDesc D;
			D.mLayout = L;
			D.mItems.push_back({0, 0, EArdaRHIBindingType::TextureSRV, V, {}});
			return mDevice->CreateBindingSet(D);
		};
		EXPECT_EQ(MakeSet(OldBL.mValue, NewView.mValue).mStatus.mCode, EArdaRHIResult::WrongDevice);
		EXPECT_EQ(MakeSet(NewBL.mValue, OldView.mValue).mStatus.mCode, EArdaRHIResult::WrongDevice);
		EXPECT_TRUE(MakeSet(NewBL.mValue, NewView.mValue));

		auto MakePipe = [&](const FArdaRHIInputLayoutRef& L, const FArdaRHIShaderRef& S)
		{
			FArdaRHIGraphicsPipelineDesc D;
			D.mInputLayout = L;
			D.mVertexShader = S;
			return mDevice->CreateGraphicsPipeline(D);
		};
		EXPECT_EQ(MakePipe(OldIL.mValue, NewSh.mValue).mStatus.mCode, EArdaRHIResult::WrongDevice);
		EXPECT_EQ(MakePipe(NewIL.mValue, OldSh.mValue).mStatus.mCode, EArdaRHIResult::WrongDevice);
		EXPECT_TRUE(MakePipe(NewIL.mValue, NewSh.mValue));

		OldBuf.mValue.Reset();
		OldTex.mValue.Reset();
		OldHeap.mValue.Reset();
		EXPECT_EQ(mProvider->mCounts->mDestroyedBuffers, 1u);
		EXPECT_EQ(mProvider->mCounts->mDestroyedHeaps, 1u);
		EXPECT_EQ(mProvider->mCounts->mDestroyedTextures, 0u);
		OldView.mValue.Reset();
		EXPECT_EQ(mProvider->mCounts->mDestroyedTextures, 1u);

		// Framebuffer attachment validation
		FArdaRHIFramebufferDesc FB;
		EXPECT_FALSE(Validate(FB));
		auto RTDesc = TextureDesc();
		RTDesc.mUsage = EArdaRHITextureUsage::RenderTarget;
		const auto Color = mDevice->CreateTexture(RTDesc);
		RTDesc.mWidth = RTDesc.mHeight = 8;
		const auto Small = mDevice->CreateTexture(RTDesc);
		RTDesc.mSampleCount = 4;
		const auto MSAA = mDevice->CreateTexture(RTDesc);
		RTDesc.mFormat = EArdaRHIFormat::D24S8;
		RTDesc.mUsage = EArdaRHITextureUsage::DepthStencil;
		const auto Depth = mDevice->CreateTexture(RTDesc);
		ASSERT_TRUE(Color && Small && MSAA && Depth);
		FB.mColorAttachments = {{Color.mValue, {}}, {Small.mValue, {}}};
		EXPECT_TRUE(Validate(FB));
		FB.mColorAttachments.back().mTexture = MSAA.mValue;
		EXPECT_FALSE(Validate(FB));
		FB.mColorAttachments.assign(ArdaRHIMaxRenderTargets + 1, {Color.mValue, {}});
		EXPECT_FALSE(Validate(FB));
		FB.mColorAttachments.clear();
		FB.mDepthAttachment.mTexture = Depth.mValue;
		EXPECT_TRUE(Validate(FB));
		FB.mColorAttachments.push_back({Color.mValue, {}});
		EXPECT_FALSE(Validate(FB));
	}

	TEST_F(FArdaGpuAllocatorTest, TrimEvictionRetentionAndZeroBudgets)
	{
		// Explicit trim preserves live allocations
		auto IdleB = mDevice->CreateBuffer(BufferDesc());
		auto IdleT = mDevice->CreateTexture(TextureDesc());
		auto IdleH = mDevice->CreateHeap(HeapDesc());
		const auto LiveB = mDevice->CreateBuffer(BufferDesc());
		ASSERT_TRUE(IdleB && IdleT && IdleH && LiveB);
		IdleB.mValue.Reset();
		IdleT.mValue.Reset();
		IdleH.mValue.Reset();
		mDevice->TrimGpuAllocator();
		EXPECT_EQ(mProvider->mCounts->mDestroyedBuffers, 1u);
		EXPECT_EQ(mProvider->mCounts->mDestroyedTextures, 1u);
		EXPECT_EQ(mProvider->mCounts->mDestroyedHeaps, 1u);
		EXPECT_EQ(mDevice->GetGpuAllocatorStats().mCachedResources, 0u);
		EXPECT_EQ(mDevice->GetGpuAllocatorStats().mCommittedBytes, BufferDesc().mByteSize);

		// Eviction requires both idle age and exceeded capacity
		FArdaGpuAllocatorOptions Opt;
		Opt.mResourceRetentionCycles = 3;
		Opt.mBufferCacheCapacity = 1;
		Opt.mHeapRetentionCycles = 3;
		ASSERT_TRUE(mDevice->SetGpuAllocatorOptions(Opt));
		auto B1 = mDevice->CreateBuffer(BufferDesc());
		auto B2 = mDevice->CreateBuffer(BufferDesc());
		auto H1 = mDevice->CreateHeap(HeapDesc());
		ASSERT_TRUE(B1 && B2 && H1);
		const void* H1Id = H1.mValue->GetMemoryAllocationInfo().mIdentity;
		B1.mValue.Reset();
		B2.mValue.Reset();
		H1.mValue.Reset();
		mDevice->RunGarbageCollection();
		mDevice->RunGarbageCollection();
		EXPECT_EQ(mProvider->mCounts->mDestroyedBuffers, 1u);
		EXPECT_EQ(mProvider->mCounts->mDestroyedHeaps, 1u);
		// Reusing heap restarts its retention age
		auto H1Reused = mDevice->CreateHeap(HeapDesc());
		ASSERT_TRUE(H1Reused);
		EXPECT_EQ(H1Reused.mValue->GetMemoryAllocationInfo().mIdentity, H1Id);
		H1Reused.mValue.Reset();
		mDevice->RunGarbageCollection(); // B1/B2 hits cycle 3 -> 1 evicted, 1 kept within capacity
		EXPECT_EQ(mProvider->mCounts->mDestroyedBuffers, 2u);
		EXPECT_EQ(mProvider->mCounts->mDestroyedHeaps, 1u);
		mDevice->RunGarbageCollection();
		EXPECT_EQ(mProvider->mCounts->mDestroyedHeaps, 1u);
		mDevice->RunGarbageCollection(); // H1 hits 3 idle cycles after reuse
		EXPECT_EQ(mProvider->mCounts->mDestroyedHeaps, 2u);

		// Zero byte budget reclaims idle storage immediately while preserving active leases
		auto IdleB2 = mDevice->CreateBuffer(BufferDesc());
		ASSERT_TRUE(IdleB2);
		IdleB2.mValue.Reset();
		Opt.mMaxCachedBytes = 0;
		ASSERT_TRUE(mDevice->SetGpuAllocatorOptions(Opt));
		mDevice->RunGarbageCollection();
		EXPECT_EQ(mDevice->GetGpuAllocatorStats().mCachedCommittedBytes, 0u);
		EXPECT_EQ(mDevice->GetGpuAllocatorStats().mCommittedBytes, BufferDesc().mByteSize);
	}

	TEST_F(FArdaGpuAllocatorTest, ErrorHandlingInvalidPlacementAndQueueQualification)
	{
		// Failed creation leaves cache intact; provider reuse rejection allocates fresh
		auto Orig = mDevice->CreateBuffer(BufferDesc());
		ASSERT_TRUE(Orig);
		const void* OrigId = Orig.mValue->GetPhysicalIdentity();
		Orig.mValue.Reset();
		mProvider->mbFailBufferCreation = true;
		auto Larger = BufferDesc();
		Larger.mByteSize *= 2;
		EXPECT_EQ(mDevice->CreateBuffer(Larger).mStatus.mCode, EArdaRHIResult::BackendFailure);
		EXPECT_EQ(mDevice->CreateBuffer(BufferDesc()).mValue->GetPhysicalIdentity(), OrigId);
		mProvider->mbFailBufferCreation = false;
		mProvider->mbAllowResourceReuse = false;
		auto Fresh = mDevice->CreateBuffer(BufferDesc());
		ASSERT_TRUE(Fresh);
		EXPECT_NE(Fresh.mValue->GetPhysicalIdentity(), OrigId);
		mProvider->mbAllowResourceReuse = true;
		Fresh.mValue.Reset();
		mDevice->TrimGpuAllocator();

		// Failed placed binding does not cache failed resources or pin heap; virtual binding can retry
		auto Heap = mDevice->CreateHeap(HeapDesc());
		ASSERT_TRUE(Heap);
		mProvider->mbFailMemoryBinding = true;
		EXPECT_EQ(mDevice->CreatePlacedBuffer(BufferDesc(true), Heap.mValue, 0).mStatus.mCode,
		    EArdaRHIResult::BackendFailure);
		EXPECT_EQ(mDevice->CreatePlacedTexture(TextureDesc(true), Heap.mValue, 4096).mStatus.mCode,
		    EArdaRHIResult::BackendFailure);
		auto VBuf = mDevice->CreateBuffer(BufferDesc(true));
		ASSERT_TRUE(VBuf);
		EXPECT_EQ(mDevice->BindBufferMemory(VBuf.mValue, Heap.mValue, 0).mCode, EArdaRHIResult::BackendFailure);
		mProvider->mbFailMemoryBinding = false;
		ASSERT_TRUE(mDevice->BindBufferMemory(VBuf.mValue, Heap.mValue, 0));
		EXPECT_EQ(mDevice->BindBufferMemory(VBuf.mValue, Heap.mValue, 4096).mCode, EArdaRHIResult::InvalidState);

		// Invalid placement rejected before native creation
		const auto BeforeAttempts = mProvider->mBufferCreationAttempts.load();
		for (const uint64_t Offset : {uint64_t(1), HeapDesc().mCapacity, std::numeric_limits<uint64_t>::max()})
		{
			EXPECT_EQ(mDevice->CreatePlacedBuffer(BufferDesc(true), Heap.mValue, Offset).mStatus.mCode,
			    EArdaRHIResult::InvalidArgument);
		}
		EXPECT_EQ(mDevice->CreatePlacedBuffer(BufferDesc(false), Heap.mValue, 0).mStatus.mCode,
		    EArdaRHIResult::InvalidArgument);
		auto BadHeapDesc = HeapDesc();
		BadHeapDesc.mMemoryTypeBits = 2;
		auto BadHeap = mDevice->CreateHeap(BadHeapDesc);
		ASSERT_TRUE(BadHeap);
		EXPECT_EQ(mDevice->CreatePlacedBuffer(BufferDesc(true), BadHeap.mValue, 0).mStatus.mCode,
		    EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(mProvider->mBufferCreationAttempts.load(), BeforeAttempts);

		// Queue-qualified internal allocator isolates Compute/Copy and shares Graphics with facade
		mDevice->TrimGpuAllocator();
		auto CompB = mProvider->AllocateBuffer(BufferDesc(), EArdaRHIQueueType::Compute);
		ASSERT_TRUE(CompB);
		const void* CompId = CompB.mValue->GetIdentity();
		CompB.mValue.reset();
		auto CopyB = mProvider->AllocateBuffer(BufferDesc(), EArdaRHIQueueType::Copy);
		ASSERT_TRUE(CopyB);
		const void* CopyId = CopyB.mValue->GetIdentity();
		EXPECT_NE(CopyId, CompId);
		CopyB.mValue.reset();
		auto GfxB = mDevice->CreateBuffer(BufferDesc());
		ASSERT_TRUE(GfxB);
		const void* GfxId = GfxB.mValue->GetPhysicalIdentity();
		EXPECT_NE(GfxId, CompId);
		EXPECT_NE(GfxId, CopyId);
		GfxB.mValue.Reset();
		EXPECT_EQ(mProvider->AllocateBuffer(BufferDesc(), EArdaRHIQueueType::Compute).mValue->GetIdentity(), CompId);
		EXPECT_EQ(mProvider->AllocateBuffer(BufferDesc(), EArdaRHIQueueType::Copy).mValue->GetIdentity(), CopyId);
		EXPECT_EQ(mProvider->AllocateBuffer(BufferDesc()).mValue->GetIdentity(), GfxId);
	}

	TEST_F(FArdaGpuAllocatorTest, ConcurrentAcquisitionReturnAndTrimPreserveExclusiveLeases)
	{
		std::atomic<bool> bStart{false};
		std::atomic<uint32_t> WorkersRemaining{4}, Failures{0};
		std::mutex IdentityMutex;
		std::unordered_set<const void*> Active;
		eastl::vector<std::thread> Workers;
		for (uint32_t W = 0; W < 4; ++W)
		{
			Workers.emplace_back(
			    [&]
			    {
				    while (!bStart.load(std::memory_order_acquire))
				    {
					    std::this_thread::yield();
				    }
				    for (uint32_t Iter = 0; Iter < 64; ++Iter)
				    {
					    const auto Heap = mDevice->CreateHeap(HeapDesc());
					    if (!Heap)
					    {
						    ++Failures;
						    continue;
					    }
					    const auto Buf = mDevice->CreatePlacedBuffer(BufferDesc(true), Heap.mValue, 0);
					    const auto Tex = mDevice->CreatePlacedTexture(TextureDesc(true), Heap.mValue, 4096);
					    if (!Buf || !Tex)
					    {
						    ++Failures;
						    continue;
					    }
					    const void* Ids[] = {Heap.mValue->GetMemoryAllocationInfo().mIdentity,
					        Buf.mValue->GetPhysicalIdentity(),
					        Tex.mValue->GetPhysicalIdentity()};
					    {
						    std::lock_guard<std::mutex> Lock(IdentityMutex);
						    for (const void* Id : Ids)
						    {
							    if (!Active.insert(Id).second)
							    {
								    ++Failures;
							    }
						    }
					    }
					    std::this_thread::yield();
					    {
						    std::lock_guard<std::mutex> Lock(IdentityMutex);
						    for (const void* Id : Ids)
						    {
							    Active.erase(Id);
						    }
					    }
				    }
				    --WorkersRemaining;
			    });
		}
		std::thread Collector(
		    [&]
		    {
			    while (!bStart.load(std::memory_order_acquire))
			    {
				    std::this_thread::yield();
			    }
			    while (WorkersRemaining.load(std::memory_order_acquire))
			    {
				    mDevice->RunGarbageCollection();
				    mDevice->TrimGpuAllocator();
				    (void)mDevice->GetGpuAllocatorStats();
				    std::this_thread::yield();
			    }
		    });
		bStart.store(true, std::memory_order_release);
		for (auto& W : Workers)
		{
			W.join();
		}
		Collector.join();

		mDevice->TrimGpuAllocator();
		EXPECT_EQ(Failures.load(), 0u);
		EXPECT_TRUE(Active.empty());
		EXPECT_EQ(mProvider->mCounts->mDestroyedBuffers.load(), mProvider->mBufferCreationAttempts.load());
		EXPECT_EQ(mProvider->mCounts->mDestroyedTextures.load(), mProvider->mTextureCreationAttempts.load());
		EXPECT_EQ(mProvider->mCounts->mDestroyedHeaps.load(), mProvider->mHeapCreationAttempts.load());
		EXPECT_EQ(mDevice->GetGpuAllocatorStats().mCachedResources, 0u);
	}

	// ================================
	// GPU Allocator Hardware Tests
	// ================================

	TEST_P(FArdaGpuAllocatorGpuTest, PlacedCommittedAndWrittenBufferCreationsPlateau)
	{
		// Placed heap + buffer plateau
		const auto VDesc = MakeGpuBufferDesc(true);
		const auto Reqs = mDevice->QueryBufferMemoryRequirements(VDesc);
		ASSERT_TRUE(Reqs);
		FArdaRHIHeapDesc HDesc;
		HDesc.mCapacity = Reqs.mValue.mSize;
		HDesc.mMemoryTypeBits = Reqs.mValue.mMemoryTypeBits;
		const auto BeforePlaced = mDevice->GetGpuAllocatorStats();
		FArdaRHIMemoryAllocationInfo PlacedAlloc;
		for (uint32_t Iter = 0; Iter < 3; ++Iter)
		{
			{
				auto Heap = mDevice->CreateHeap(HDesc);
				ASSERT_TRUE(Heap);
				auto Buf = mDevice->CreatePlacedBuffer(VDesc, Heap.mValue, 0);
				ASSERT_TRUE(Buf);
				const auto Cur = Buf.mValue->GetMemoryAllocationInfo();
				ASSERT_TRUE(Cur.mbKnown && Cur.mIdentity != nullptr);
				EXPECT_EQ(Cur, Heap.mValue->GetMemoryAllocationInfo());
				if (Iter == 0)
				{
					PlacedAlloc = Cur;
				}
				else
				{
					EXPECT_EQ(Cur, PlacedAlloc);
				}
			}
			mDevice->RunGarbageCollection();
			const auto After = mDevice->GetGpuAllocatorStats();
			EXPECT_EQ(After.mHeapCreations, BeforePlaced.mHeapCreations + 1);
			EXPECT_EQ(After.mBufferCreations, BeforePlaced.mBufferCreations + 1);
			EXPECT_EQ(After.mHeapCacheHits, BeforePlaced.mHeapCacheHits + Iter);
			EXPECT_EQ(After.mBufferCacheHits, BeforePlaced.mBufferCacheHits + Iter);
		}

		// Written & read-back committed buffer reuse with consistent Common state
		const auto Desc = MakeGpuBufferDesc(false);
		const auto Before = mDevice->GetGpuAllocatorStats();
		FArdaRHIMemoryAllocationInfo Alloc;
		uint64_t WarmCreations = 0;
		for (uint32_t Iter = 0; Iter < 3; ++Iter)
		{
			{
				auto Buf = mDevice->CreateBuffer(Desc);
				ASSERT_TRUE(Buf);
				if (Iter == 0)
				{
					Alloc = Buf.mValue->GetMemoryAllocationInfo();
				}
				else
				{
					EXPECT_EQ(Buf.mValue->GetMemoryAllocationInfo(), Alloc);
				}
				const uint32_t Pattern = 0x1234ab00u + Iter;
				eastl::vector<uint8_t> Readback;
				ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
				    [&](IArdaRHICommandList& Cmd)
				    {
					    const auto Init = Cmd.QueryBufferState(*Buf.mValue);
					    ASSERT_TRUE(Init && Init.mValue.IsConsistent());
					    EXPECT_EQ(Init.mValue.mFacadeState, EArdaRHIResourceState::Common);
					    ASSERT_TRUE(Cmd.WriteBuffer(*Buf.mValue, &Pattern, sizeof(Pattern)));
					    ASSERT_TRUE(Cmd.CopyBufferDeviceToHost(*Buf.mValue, Readback, 0, sizeof(Pattern)));
					    ASSERT_TRUE(Cmd.SetBufferState(*Buf.mValue, EArdaRHIResourceState::Common));
				    }));
				uint32_t Actual = 0;
				ASSERT_EQ(Readback.size(), sizeof(Actual));
				std::memcpy(&Actual, Readback.data(), sizeof(Actual));
				EXPECT_EQ(Actual, Pattern);
			}
			mDevice->RunGarbageCollection();
			const auto After = mDevice->GetGpuAllocatorStats();
			if (Iter == 0)
			{
				WarmCreations = After.mBufferCreations;
			}
			EXPECT_EQ(After.mBufferCreations, WarmCreations);
			EXPECT_GE(After.mBufferCacheHits, Before.mBufferCacheHits + Iter);
		}
	}

	TEST_P(FArdaGpuAllocatorGpuTest, UploadReadbackPerQueueChangedStatePendingLeaseAndTextureReuse)
	{
		// Upload/readback creations plateau on every supported queue
		for (const auto Queue : {EArdaRHIQueueType::Graphics, EArdaRHIQueueType::Compute, EArdaRHIQueueType::Copy})
		{
			if (!mDevice->IsQueueSupported(Queue))
			{
				continue;
			}
			mDevice->TrimGpuAllocator();
			FArdaRHIBufferDesc Desc;
			Desc.mUsage = EArdaRHIBufferUsage::None;
			Desc.mByteSize = sizeof(uint32_t);
			Desc.mInitialState = EArdaRHIResourceState::Common;
			auto Buf = mDevice->CreateBuffer(Desc);
			ASSERT_TRUE(Buf);
			const auto Before = mDevice->GetGpuAllocatorStats();
			uint64_t Warm = 0;
			for (uint32_t Iter = 0; Iter < 3; ++Iter)
			{
				const uint32_t Pattern = 0xabc00000u + static_cast<uint32_t>(Queue) * 16u + Iter;
				eastl::vector<uint8_t> Readback;
				ASSERT_TRUE(test_helpers::SubmitAndWait(
				    *mDevice,
				    [&](IArdaRHICommandList& Cmd)
				    {
					    ASSERT_TRUE(Cmd.WriteBuffer(*Buf.mValue, &Pattern, sizeof(Pattern)));
					    ASSERT_TRUE(Cmd.CopyBufferDeviceToHost(*Buf.mValue, Readback, 0, sizeof(Pattern)));
					    ASSERT_TRUE(Cmd.SetBufferState(*Buf.mValue, EArdaRHIResourceState::Common));
				    },
				    Queue));
				uint32_t Actual = 0;
				ASSERT_EQ(Readback.size(), sizeof(Actual));
				std::memcpy(&Actual, Readback.data(), sizeof(Actual));
				EXPECT_EQ(Actual, Pattern);
				mDevice->RunGarbageCollection();
				const auto After = mDevice->GetGpuAllocatorStats();
				if (Iter == 0)
				{
					Warm = After.mBufferCreations;
					EXPECT_EQ(Warm, Before.mBufferCreations + 2);
				}
				EXPECT_EQ(After.mBufferCreations, Warm);
				EXPECT_EQ(After.mBufferCacheHits, Before.mBufferCacheHits + Iter * 2u);
			}
		}

		// Changed native state declines reuse
		mDevice->TrimGpuAllocator();
		const auto Desc = MakeGpuBufferDesc();
		{
			auto Buf = mDevice->CreateBuffer(Desc);
			ASSERT_TRUE(Buf);
			ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
			    [&](IArdaRHICommandList& Cmd)
			    {
				    ASSERT_TRUE(Cmd.SetBufferState(*Buf.mValue, EArdaRHIResourceState::CopyDest));
			    }));
		}
		mDevice->RunGarbageCollection();
		const auto BeforeChanged = mDevice->GetGpuAllocatorStats();
		auto Fresh = mDevice->CreateBuffer(Desc);
		ASSERT_TRUE(Fresh);
		EXPECT_EQ(mDevice->GetGpuAllocatorStats().mBufferCreations, BeforeChanged.mBufferCreations + 1);
		EXPECT_EQ(mDevice->GetGpuAllocatorStats().mBufferCacheHits, BeforeChanged.mBufferCacheHits);

		// Submitted command ownership prevents early reuse until retired
		const auto Alloc = Fresh.mValue->GetMemoryAllocationInfo();
		auto Cmd = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
		ASSERT_TRUE(Cmd && Cmd.mValue->Open());
		const uint32_t Pattern = 0x4321dcba;
		ASSERT_TRUE(Cmd.mValue->WriteBuffer(*Fresh.mValue, &Pattern, sizeof(Pattern)));
		ASSERT_TRUE(Cmd.mValue->SetBufferState(*Fresh.mValue, EArdaRHIResourceState::Common));
		ASSERT_TRUE(Cmd.mValue->Close());
		const auto Sub = mDevice->ExecuteCommandList(Cmd.mValue);
		ASSERT_TRUE(Sub);
		Fresh.mValue.Reset();
		const auto BeforeConc = mDevice->GetGpuAllocatorStats();
		auto Conc = mDevice->CreateBuffer(Desc);
		ASSERT_TRUE(Conc);
		EXPECT_EQ(mDevice->GetGpuAllocatorStats().mBufferCreations, BeforeConc.mBufferCreations + 1);
		ASSERT_TRUE(mDevice->WaitForSubmission(Sub.mValue));
		Cmd.mValue.Reset();
		mDevice->RunGarbageCollection();
		const auto Reused = mDevice->CreateBuffer(Desc);
		ASSERT_TRUE(Reused);
		EXPECT_EQ(Reused.mValue->GetMemoryAllocationInfo(), Alloc);

		// Texture restored to Common reuses storage and all subresource states
		FArdaRHITextureDesc TexDesc;
		TexDesc.mWidth = TexDesc.mHeight = 16;
		TexDesc.mDimension = EArdaRHITextureDimension::Texture2DArray;
		TexDesc.mArraySize = TexDesc.mMipLevels = 2;
		TexDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
		TexDesc.mUsage = EArdaRHITextureUsage::ShaderResource | EArdaRHITextureUsage::UnorderedAccess;
		TexDesc.mInitialState = EArdaRHIResourceState::Common;
		const auto BeforeTex = mDevice->GetGpuAllocatorStats();
		FArdaRHIMemoryAllocationInfo TexAlloc;
		for (uint32_t Iter = 0; Iter < 3; ++Iter)
		{
			{
				auto Tex = mDevice->CreateTexture(TexDesc);
				ASSERT_TRUE(Tex);
				if (Iter == 0)
				{
					TexAlloc = Tex.mValue->GetMemoryAllocationInfo();
					ASSERT_TRUE(TexAlloc.mbKnown);
				}
				else
				{
					EXPECT_EQ(Tex.mValue->GetMemoryAllocationInfo(), TexAlloc);
				}
				ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
				    [&](IArdaRHICommandList& C)
				    {
					    ASSERT_TRUE(C.SetTextureState(*Tex.mValue, {}, EArdaRHIResourceState::UnorderedAccess));
					    ASSERT_TRUE(C.SetTextureState(*Tex.mValue, {}, EArdaRHIResourceState::Common));
				    }));
			}
			mDevice->RunGarbageCollection();
			const auto After = mDevice->GetGpuAllocatorStats();
			EXPECT_EQ(After.mTextureCreations, BeforeTex.mTextureCreations + 1);
			EXPECT_EQ(After.mTextureCacheHits, BeforeTex.mTextureCacheHits + Iter);
		}
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(NativeProviders, FArdaGpuAllocatorGpuTest);
}

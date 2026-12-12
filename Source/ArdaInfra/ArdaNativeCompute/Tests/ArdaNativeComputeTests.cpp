#include "NativeCompute/ArdaNativeCompute.h"
#include "ArdaTestBackend.h"
#include "FileOperations/ArdaFileOperations.h"
#include <gtest/gtest.h>
#include <cstring>
#include <fstream>

namespace arda
{
	namespace
	{
		class FArdaTestNativeSource final : public IArdaNativeKernelSource
		{
		public:
			explicit FArdaTestNativeSource(eastl::string ProviderId = "example", eastl::string Format = "example-image")
			    : mProviderId(eastl::move(ProviderId)),
			      mFormat(eastl::move(Format))
			{
			}

			const char* GetProviderId() const noexcept override
			{
				return mProviderId.c_str();
			}

			const char* GetFormat() const noexcept override
			{
				return mFormat.c_str();
			}

		private:
			eastl::string mProviderId;
			eastl::string mFormat;
		};

		class FArdaTestNativeProvider final : public IArdaNativeComputeProvider
		{
		public:
			FArdaNativeProviderDesc mDesc{"example", {"native-vulkan", "native-d3d12"}, {"example-image"}};
			mutable unsigned mProbeCount = 0;
			mutable eastl::vector<size_t> mBatchSizes;
			FArdaNativeProviderSupport mSupport;
			FArdaRHIStatus mProbeStatus;
			eastl::function<void()> mOnRecord;
			FArdaRHIStatus mPrepareStatus;
			FArdaRHIStatus mRecordStatus;
			bool mbDirectBufferHandoff = false;

			TArdaRHIResult<FArdaNativeProviderSupport> ProbeDevice(const IArdaRHIDevice&) const override
			{
				++mProbeCount;
				return {mSupport, mProbeStatus};
			}

			TArdaRHIResult<eastl::shared_ptr<const IArdaNativeKernelSource>> LoadKernel(
			    const FArdaNativeKernelBinary& Binary,
			    const FArdaNativeKernelLayout&) const override
			{
				if (eastl::find(mDesc.mSourceFormats.begin(), mDesc.mSourceFormats.end(), Binary.mFormat) ==
				    mDesc.mSourceFormats.end())
				{
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Unsupported fake binary format.")};
				}
				return {eastl::make_shared<FArdaTestNativeSource>(mDesc.mId, Binary.mFormat), {}};
			}

			FArdaRHIStatus RecordBatch(IArdaRHICommandList& Commands,
			    const eastl::vector<FArdaNativeWorkRef>& Work) const override
			{
				mBatchSizes.push_back(Work.size());
				for (const auto& Item : Work)
				{
					if (auto Status = Item->Record(Commands); !Status)
					{
						return Status;
					}
				}
				return {};
			}

			const FArdaNativeProviderDesc& GetDesc() const noexcept override
			{
				return mDesc;
			}

			FArdaRHIStatus CheckSupport(const FArdaNativeComputeContext&,
			    const FArdaNativeOperand&,
			    const IArdaNativeKernelSource&) const override
			{
				return {};
			}

			TArdaRHIResult<FArdaNativeResourceHandoff> QueryHandoff(const FArdaNativeComputeContext&,
			    const FArdaNativeResourceSlot& Slot,
			    const FArdaNativeResourceView& View) const override
			{
				if (Slot.mType == EArdaRHIResourceType::Count && View.mNativeResource)
				{
					return {{EArdaNativeHandoff::Direct, EArdaRHIResourceState::Common}, {}};
				}
				if (mbDirectBufferHandoff && Slot.mType == EArdaRHIResourceType::Buffer)
				{
					return {{EArdaNativeHandoff::Direct, EArdaRHIResourceState::UnorderedAccess}, {}};
				}
				return {{EArdaNativeHandoff::ConversionRequired, EArdaRHIResourceState::UnorderedAccess}, {}};
			}

			TArdaRHIResult<FArdaNativeWorkRef> Prepare(const FArdaNativeComputeContext&,
			    const FArdaNativeOperand&,
			    const IArdaNativeKernelSource&,
			    const FArdaNativeInvocation&,
			    const FArdaNativeLaunch&) const override
			{
				return {MakeArdaNativeWork(
				            [Status = mRecordStatus, OnRecord = mOnRecord](IArdaRHICommandList&)
				            {
					            if (OnRecord)
					            {
						            OnRecord();
					            }
					            return Status;
				            }),
				    mPrepareStatus};
			}
		};

		FArdaNativeShaderFallback MakeNoopShaderFallback(
		    EArdaNativeComputeRoute Route = EArdaNativeComputeRoute::ComputeShader)
		{
			FArdaNativeShaderFallback Fallback;
			Fallback.mRoute = Route;
			Fallback.mPrepare = [](const FArdaNativeComputeContext&,
			                        const FArdaNativeInvocation&) -> TArdaRHIResult<FArdaNativeWorkRef>
			{
				return {MakeArdaNativeWork(
				            [](IArdaRHICommandList&)
				            {
					            return FArdaRHIStatus{};
				            }),
				    {}};
			};
			return Fallback;
		}

		EArdaNativePluginStatus SelectSingleBinary(const FArdaNativePluginSelectInputV1* Input,
		    FArdaNativePluginSelectionV1* OutSelection)
		{
			OutSelection->mBinaryIndex = 0;
			OutSelection->mLaunch = Input->mDefaultLaunch;
			return EArdaNativePluginStatus::Ok;
		}

		EArdaNativePluginStatus SelectByProviderOrWidth(const FArdaNativePluginSelectInputV1* Input,
		    FArdaNativePluginSelectionV1* OutSelection)
		{
			OutSelection->mLaunch = Input->mDefaultLaunch;
			if (!Input->mbProbeOnly && Input->mDefaultLaunch.mBlockSize[0] >= 128)
			{
				OutSelection->mBinaryIndex = 1;
				return EArdaNativePluginStatus::Ok;
			}
			OutSelection->mBinaryIndex = 0;
			return EArdaNativePluginStatus::Ok;
		}

		FArdaRHIStatus RegisterExamplePlugin(FArdaNativeComputeRegistry& Registry,
		    const char* PluginId = "test.plugin.example",
		    const char* OperatorId = "example.fill",
		    const char* const* Providers = nullptr,
		    uint32_t ProviderCount = 0,
		    const FArdaNativePluginSlotDescV1* Slots = nullptr,
		    uint32_t SlotCount = 0,
		    const FArdaNativePluginSlotDescV1* NativeSlots = nullptr,
		    uint32_t NativeSlotCount = 0,
		    const uint32_t* GraphicsStates = nullptr,
		    uint32_t GraphicsStateCount = 0,
		    bool bWithShaderFallback = true)
		{
			static const uint8_t BaselineBytes[] = {'B', 'A', 'S', 'E'};
			static const uint8_t WideBytes[] = {'W', 'I', 'D', 'E'};
			static const char* const DefaultProviders[] = {"example"};
			static const char* const DefaultTags[] = {"example-fill", "test-op"};
			static const FArdaNativePluginBinaryDescV1 Binaries[] = {
			    {"baseline", "*", "example-image", 0, 0, "Baseline", BaselineBytes, sizeof(BaselineBytes), nullptr, 0},
			    {"wide", "*", "example-image", 0, 0, "Wide", WideBytes, sizeof(WideBytes), nullptr, 0}};

			FArdaNativePluginOperatorDescV1 Op;
			Op.mOperatorId = OperatorId;
			Op.mDisplayName = "Example Fill";
			Op.mDescription = "Synthetic test plugin operand.";
			Op.mSignature = "example-v1";
			Op.mFunctionalities = DefaultTags;
			Op.mFunctionalityCount = 2;
			Op.mSlots = Slots;
			Op.mSlotCount = SlotCount;
			Op.mNativeSlots = NativeSlots;
			Op.mNativeSlotCount = NativeSlotCount;
			Op.mGraphicsStates = GraphicsStates;
			Op.mGraphicsStateCount = GraphicsStateCount;
			Op.mSupportedProviders = Providers ? Providers : DefaultProviders;
			Op.mSupportedProviderCount = Providers ? ProviderCount : 1;
			Op.mBinaries = Binaries;
			Op.mBinaryCount = 2;
			Op.mSelectKernel = SelectByProviderOrWidth;

			FArdaNativeComputePluginDescriptorV1 Plugin;
			Plugin.mPluginId = PluginId;
			Plugin.mPluginVersion = "1.0.0";
			Plugin.mOperators = &Op;
			Plugin.mOperatorCount = 1;
			if (auto Status = Registry.RegisterPlugin(&Plugin); !Status)
			{
				return Status;
			}
			if (bWithShaderFallback)
			{
				return Registry.AttachOperandFallback(OperatorId, "example-v1", MakeNoopShaderFallback());
			}
			return {};
		}
	}

	TEST(ArdaNativeComputeRegistry, SlotsCollisionsPluginAbiValidationAndDiscovery)
	{
		// Finalizes resource slots in binding order and resets for subsequent lists.
		{
			FArdaNativeResourceSlotsCreator Slots;
			Slots.AddBuffer("Input", EArdaComputeAccess::Read)
			    .AddTexture("Output", EArdaComputeAccess::Write, EArdaRHIFormat::RGBA8UInt, "surface");
			FArdaNativeResourceSlot Scratch;
			Scratch.mName = "Scratch";
			Scratch.mType = EArdaRHIResourceType::Count;
			Scratch.mAccess = EArdaComputeAccess::ReadWrite;
			Scratch.mCategory = "opaque";
			Slots.AddSlot(Scratch);
			const auto First = Slots.Finalize();
			EXPECT_TRUE(Slots.Finalize().empty());
			Slots.AddBuffer("Next", EArdaComputeAccess::ReadWrite, "device-buffer");
			const auto Second = Slots.Finalize();
			ASSERT_EQ(First.size(), 3u);
			EXPECT_STREQ(First[0].mName.c_str(), "Input");
			EXPECT_EQ(First[0].mType, EArdaRHIResourceType::Buffer);
			EXPECT_EQ(First[0].mAccess, EArdaComputeAccess::Read);
			EXPECT_EQ(First[0].mFormat, EArdaRHIFormat::Unknown);
			EXPECT_TRUE(First[0].mCategory.empty());
			EXPECT_STREQ(First[1].mName.c_str(), "Output");
			EXPECT_EQ(First[1].mType, EArdaRHIResourceType::Texture);
			EXPECT_EQ(First[1].mFormat, EArdaRHIFormat::RGBA8UInt);
			EXPECT_STREQ(First[1].mCategory.c_str(), "surface");
			EXPECT_STREQ(First[2].mName.c_str(), "Scratch");
			EXPECT_EQ(First[2].mType, EArdaRHIResourceType::Count);
			EXPECT_STREQ(First[2].mCategory.c_str(), "opaque");
			ASSERT_EQ(Second.size(), 1u);
			EXPECT_STREQ(Second[0].mName.c_str(), "Next");
			EXPECT_STREQ(Second[0].mCategory.c_str(), "device-buffer");
		}

		// Validates provider categories, plugin ABI checks, functionality discovery, and UnloadPlugin.
		{
			FArdaNativeComputeRegistry Registry;
			auto Provider = eastl::make_shared<FArdaTestNativeProvider>();
			Provider->mDesc.mResourceCategories = {{"linear", EArdaRHIResourceType::Buffer}};
			Provider->mDesc.mResourceCategories.push_back(Provider->mDesc.mResourceCategories.front());
			EXPECT_FALSE(Registry.RegisterProvider(Provider));
			Provider->mDesc.mResourceCategories.pop_back();
			ASSERT_TRUE(Registry.RegisterProvider(Provider));
			EXPECT_FALSE(Registry.RegisterProvider(eastl::make_shared<FArdaTestNativeProvider>()));
			EXPECT_EQ(Registry.FindProvider("example"), Provider);
			auto Category = Registry.FindResourceCategory("example", "linear");
			ASSERT_TRUE(Category);
			EXPECT_EQ(Category.mValue.mType, EArdaRHIResourceType::Buffer);
			EXPECT_FALSE(Registry.FindResourceCategory("absent", "linear"));

			// Rejects bad ABI descriptors and forged bindings.
			EXPECT_FALSE(Registry.RegisterPlugin(nullptr));
			FArdaNativeComputePluginDescriptorV1 BadVersion;
			BadVersion.mAbiVersion = ARDA_NATIVE_COMPUTE_PLUGIN_ABI_VERSION + 99;
			EXPECT_FALSE(Registry.RegisterPlugin(&BadVersion));
			FArdaNativeComputePluginDescriptorV1 BadSize;
			BadSize.mStructSize = 1;
			EXPECT_FALSE(Registry.RegisterPlugin(&BadSize));
			EXPECT_FALSE(Registry.LoadPlugin("nonexistent_arda_plugin_binary.dll"));

			// Rejects custom un-admitted IArdaNativePluginBinding subclasses.
			struct FArdaForgedBinding final : IArdaNativePluginBinding
			{
				eastl::vector<eastl::string> mProviders{"example"};

				const char* GetPluginId() const noexcept override
				{
					return "forged";
				}

				const eastl::vector<eastl::string>& GetSupportedProviders() const noexcept override
				{
					return mProviders;
				}
			};

			FArdaNativeOperand Forged;
			Forged.mId = "forged.op";
			Forged.mPluginBinding = eastl::make_shared<FArdaForgedBinding>();
			UseArdaNativeDirectResources(Forged);
			EXPECT_FALSE(Registry.RegisterOperand(Forged));

			ASSERT_TRUE(RegisterExamplePlugin(Registry, "test.plugin.a", "example.fill"));
			EXPECT_FALSE(RegisterExamplePlugin(Registry, "test.plugin.a", "example.other"));
			EXPECT_FALSE(RegisterExamplePlugin(Registry, "test.plugin.b", "example.fill"));

			const auto Found = Registry.FindOperand("example.fill");
			ASSERT_TRUE(Found);
			EXPECT_TRUE(Found->HasNativePlugin());
			EXPECT_TRUE(Found->HasShaderFallback());
			EXPECT_TRUE(Found->HasFunctionality("example-fill"));
			EXPECT_FALSE(Found->HasFunctionality("missing-tag"));
			const auto ByTag = Registry.FindOperandsByFunctionality("example-fill");
			ASSERT_EQ(ByTag.size(), 1u);
			EXPECT_EQ(ByTag.front()->mId, "example.fill");
			EXPECT_EQ(Registry.GetPluginIds(), (eastl::vector<eastl::string>{"test.plugin.a"}));

			// Unloading detaches the plugin binding while keeping host-attached shader fallback intact.
			ASSERT_TRUE(Registry.UnloadPlugin("test.plugin.a"));
			EXPECT_TRUE(Registry.GetPluginIds().empty());
			const auto AfterUnload = Registry.FindOperand("example.fill");
			ASSERT_TRUE(AfterUnload);
			EXPECT_FALSE(AfterUnload->HasNativePlugin());
			EXPECT_TRUE(AfterUnload->HasShaderFallback());
		}
	}

	TEST(ArdaNativeKernelLibrary, ValidatesTheWholeLibraryBeforePublishingEntries)
	{
		const FArdaNativeKernelKey Key{"arda-atomic-a", "sample", "operand", "v1"};
		const FArdaNativeKernelBinary Binary{"sample-format", "entry", {1, 2}, {81, 82, 83}};
		ASSERT_TRUE(RegisterArdaNativeKernelBinary(Key, Binary));
		ASSERT_TRUE(RegisterArdaNativeKernelBinary(Key, Binary));
		auto Different = Binary;
		Different.mBytes.pop_back();
		EXPECT_FALSE(RegisterArdaNativeKernelBinary(Key, Different));
		const auto TestDirectory =
		    fileops::TemporaryPath(std::filesystem::temp_directory_path() / "arda-catalog", "test");
		const auto Original = TestDirectory / "arda-atomic-a.ardakernels";
		const auto Changed = TestDirectory / "arda-atomic-b.ardakernels";

		struct FArdaCleanup
		{
			std::filesystem::path mDirectory, mA, mB;

			~FArdaCleanup()
			{
				std::error_code Error;
				for (const auto& Path :
				    {mDirectory / "save-as" / mB.filename(), mDirectory / "save-as", mA, mB, mDirectory})
				{
					std::filesystem::remove(Path, Error);
				}
			}
		} Cleanup{TestDirectory, Original, Changed};

		ASSERT_TRUE(SaveArdaNativeKernelLibrary(Key.mLibrary, TestDirectory));
		ASSERT_TRUE(SaveArdaNativeKernelLibrary(Key.mLibrary, TestDirectory));
		eastl::string Bytes;
		ASSERT_EQ(fileops::ReadBinaryFile(Original, Bytes, 4096), fileops::EArdaFileReadResult::Success);
		const auto Name = Bytes.find("arda-atomic-a");
		ASSERT_NE(Name, eastl::string::npos);
		Bytes[Name + Key.mLibrary.size() - 1] = 'b';
		auto OtherKey = Key;
		OtherKey.mLibrary = "arda-atomic-b";
		ASSERT_TRUE(fileops::AtomicWrite(Changed, Bytes + "trailing"));
		EXPECT_FALSE(LoadArdaNativeKernelLibrary(Changed));
		EXPECT_FALSE(FindArdaNativeKernelBinary(OtherKey));
		ASSERT_TRUE(fileops::AtomicWrite(Changed, Bytes));
		ASSERT_TRUE(LoadArdaNativeKernelLibrary(Changed));
		auto Found = FindArdaNativeKernelBinary(OtherKey);
		ASSERT_TRUE(Found);
		EXPECT_EQ(Found.mValue->mBytes, Binary.mBytes);
		const auto Export = TestDirectory / "save-as";
		ASSERT_TRUE(StageArdaNativeKernelLibrary(OtherKey.mLibrary, Export));
		eastl::string Restored;
		ASSERT_EQ(fileops::ReadBinaryFile(Export / Changed.filename(), Restored, 4096),
		    fileops::EArdaFileReadResult::Success);
		EXPECT_EQ(Restored, Bytes);
		EXPECT_TRUE(StageArdaNativeKernelLibrary("absent-deployment", Export));
		EXPECT_FALSE(std::filesystem::exists(Export / "absent-deployment.ardakernels"));
		OtherKey.mSignature = "v2";
		EXPECT_FALSE(FindArdaNativeKernelBinary(OtherKey));
	}

	class FArdaNativeRegistryDevice : public FArdaTestBackendFixture
	{
	};

	TEST_P(FArdaNativeRegistryDevice, ExternalPluginDllMultiArchAndDimensionSelection)
	{
		FArdaNativeComputeRegistry Registry;
		auto Loaded = Registry.LoadPlugin(ARDA_TEST_NATIVE_PLUGIN_PATH);
		ASSERT_TRUE(Loaded) << Loaded.mStatus.mMessage.c_str();
		EXPECT_EQ(Loaded.mValue, "arda.test.native-plugin");

		// Discover operands by advertised functionalities.
		const auto MultiArchOps = Registry.FindOperandsByFunctionality("multi-arch");
		ASSERT_EQ(MultiArchOps.size(), 1u);
		EXPECT_EQ(MultiArchOps.front()->mId, "plugin.multiarch.demo");

		const auto FillOps = Registry.FindOperandsByFunctionality("plugin-cuda");
		ASSERT_EQ(FillOps.size(), 1u);
		EXPECT_EQ(FillOps.front()->mId, "plugin.cuda.fill");

		// Verify plugin-owned multi-arch (sm86/sm89/sm120) and input-dimension selection.
		auto Provider86 = eastl::make_shared<FArdaTestNativeProvider>();
		Provider86->mDesc.mId = "example";
		Provider86->mSupport.mComputeArch = 86;
		Provider86->mbDirectBufferHandoff = true;
		auto Provider120 = eastl::make_shared<FArdaTestNativeProvider>();
		Provider120->mDesc.mId = "other";
		Provider120->mSupport.mComputeArch = 120;
		Provider120->mbDirectBufferHandoff = true;
		ASSERT_TRUE(Registry.RegisterProvider(Provider86) && Registry.RegisterProvider(Provider120));

		FArdaRHIBufferDesc SmallDesc;
		SmallDesc.mByteSize = 256;
		SmallDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		auto SmallBuf = mDevice->CreateBuffer(SmallDesc);
		ASSERT_TRUE(SmallBuf);

		FArdaRHIBufferDesc LargeDesc;
		LargeDesc.mByteSize = 4096;
		LargeDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		auto LargeBuf = mDevice->CreateBuffer(LargeDesc);
		ASSERT_TRUE(LargeBuf);

		FArdaNativeComputeContext Context{mDevice,
		    EArdaRHIQueueType::Graphics,
		    EArdaNativeComputePreference::NativeOnly};
		FArdaNativeInvocation SmallInv;
		SmallInv.mResources = {{SmallBuf.mValue}};
		FArdaNativeInvocation LargeInv;
		LargeInv.mResources = {{LargeBuf.mValue}};

		// Provider priority in plugin is {"other" (sm120), "example" (sm86)}.
		auto Plan120Small = Registry.Prepare("plugin.multiarch.demo", Context, SmallInv);
		ASSERT_TRUE(Plan120Small) << Plan120Small.mStatus.mMessage.c_str();
		EXPECT_EQ(Plan120Small.mValue.GetProviderId(), "other");
		EXPECT_EQ(Plan120Small.mValue.GetSelectedBinaryId(), "small.sm120");

		auto Plan120Large = Registry.Prepare("plugin.multiarch.demo", Context, LargeInv);
		ASSERT_TRUE(Plan120Large) << Plan120Large.mStatus.mMessage.c_str();
		EXPECT_EQ(Plan120Large.mValue.GetProviderId(), "other");
		EXPECT_EQ(Plan120Large.mValue.GetSelectedBinaryId(), "large.sm120");

		// Restrict to SM 86 provider: plugin picks sm86 binaries for small/large inputs.
		Context.mAllowedProviderIds = {"example"};
		auto Plan86Small = Registry.Prepare("plugin.multiarch.demo", Context, SmallInv);
		ASSERT_TRUE(Plan86Small) << Plan86Small.mStatus.mMessage.c_str();
		EXPECT_EQ(Plan86Small.mValue.GetProviderId(), "example");
		EXPECT_EQ(Plan86Small.mValue.GetSelectedBinaryId(), "small.sm86");

		auto Plan86Large = Registry.Prepare("plugin.multiarch.demo", Context, LargeInv);
		ASSERT_TRUE(Plan86Large) << Plan86Large.mStatus.mMessage.c_str();
		EXPECT_EQ(Plan86Large.mValue.GetProviderId(), "example");
		EXPECT_EQ(Plan86Large.mValue.GetSelectedBinaryId(), "large.sm86");

		// Unload removes plugin-only operands cleanly.
		ASSERT_TRUE(Registry.UnloadPlugin("arda.test.native-plugin"));
		EXPECT_EQ(Registry.FindOperand("plugin.multiarch.demo"), nullptr);
		EXPECT_EQ(Registry.FindOperand("plugin.cuda.fill"), nullptr);
	}

	TEST_P(FArdaNativeRegistryDevice, ProviderFilteringFallbacksAndProbing)
	{
		// Filters selected provider when plugin supports multiple providers.
		{
			FArdaNativeComputeRegistry Registry;
			auto Default = eastl::make_shared<FArdaTestNativeProvider>();
			auto Other = eastl::make_shared<FArdaTestNativeProvider>();
			Other->mDesc.mId = "other";
			ASSERT_TRUE(Registry.RegisterProvider(Default) && Registry.RegisterProvider(Other));
			const char* const Providers[] = {"other", "example"};
			ASSERT_TRUE(RegisterExamplePlugin(Registry, "test.multi", "example.fill", Providers, 2));
			FArdaNativeComputeContext Context{mDevice,
			    EArdaRHIQueueType::Graphics,
			    EArdaNativeComputePreference::NativeOnly};
			Context.mAllowedProviderIds = {"example", "other"};
			EXPECT_STREQ(Registry.Prepare("example.fill", Context, {}).mValue.GetProviderId().c_str(), "other");
			Context.mAllowedProviderIds = {"example"};
			EXPECT_STREQ(Registry.Prepare("example.fill", Context, {}).mValue.GetProviderId().c_str(), "example");
			Context.mRequiredProviderId = "other";
			EXPECT_EQ(Registry.CheckSupport("example.fill", Context).mCode, EArdaRHIResult::Unsupported);
			Context.mAllowedProviderIds.clear();
			EXPECT_STREQ(Registry.Prepare("example.fill", Context, {}).mValue.GetProviderId().c_str(), "other");
		}

		// Plugin selector chooses between binaries and freezes before recording; failed record closes with error.
		{
			FArdaNativeComputeRegistry Registry;
			auto Provider = eastl::make_shared<FArdaTestNativeProvider>();
			Provider->mRecordStatus = FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Recording failed.");
			ASSERT_TRUE(Registry.RegisterProvider(Provider));
			ASSERT_TRUE(RegisterExamplePlugin(Registry, "test.select", "example.fill"));
			FArdaNativeComputeContext Context{mDevice};
			FArdaNativeInvocation Inv;
			ASSERT_TRUE(Registry.CheckSupport("example.fill", Context));
			EXPECT_STREQ(Registry.Prepare("example.fill", Context, Inv).mValue.GetSelectedBinaryId().c_str(),
			    "baseline");
			Inv.mLaunch.mBlockSize[0] = 256;
			auto Wide = Registry.Prepare("example.fill", Context, Inv);
			ASSERT_TRUE(Wide);
			EXPECT_STREQ(Wide.mValue.GetSelectedBinaryId().c_str(), "wide");
			auto Commands = mDevice->CreateCommandList(Context.mQueue);
			ASSERT_TRUE(Commands);
			EXPECT_EQ(Commands.mValue->RecordNativeCompute(Wide.mValue).mCode, EArdaRHIResult::InvalidState);
			ASSERT_TRUE(Commands.mValue->Open());
			EXPECT_EQ(Commands.mValue->RecordNativeCompute(Wide.mValue).mCode, EArdaRHIResult::BackendFailure);
			EXPECT_FALSE(Commands.mValue->Close());
		}

		// Shader fallback handles absence, prepare failure, range validation, and queue eligibility.
		{
			FArdaNativeComputeRegistry Registry;
			ASSERT_TRUE(RegisterExamplePlugin(Registry, "test.fallback", "example.fill"));
			FArdaNativeComputeContext Context{mDevice};
			ASSERT_TRUE(Registry.CheckSupport("example.fill", Context));
			EXPECT_EQ(Registry.Prepare("example.fill", Context, {}).mValue.GetRoute(),
			    EArdaNativeComputeRoute::ComputeShader);
			auto Provider = eastl::make_shared<FArdaTestNativeProvider>();
			Provider->mPrepareStatus = FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Kernel load failed.");
			ASSERT_TRUE(Registry.RegisterProvider(Provider));
			EXPECT_EQ(Registry.Prepare("example.fill", Context, {}).mValue.GetRoute(),
			    EArdaNativeComputeRoute::ComputeShader);
			Context.mPreference = EArdaNativeComputePreference::NativeOnly;
			EXPECT_EQ(Registry.Prepare("example.fill", Context, {}).mStatus.mCode, EArdaRHIResult::BackendFailure);

			const FArdaNativePluginSlotDescV1 StoreSlots[] = {
			    {"output", EArdaNativePluginResourceKind::Buffer, EArdaNativePluginAccess::Write, 0, nullptr}};
			ASSERT_TRUE(RegisterExamplePlugin(Registry, "test.store", "example.store", nullptr, 0, StoreSlots, 1));
			FArdaRHIBufferDesc BufferDesc;
			BufferDesc.mByteSize = 16;
			BufferDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			auto Buffer = mDevice->CreateBuffer(BufferDesc);
			ASSERT_TRUE(Buffer);
			FArdaNativeInvocation Inv;
			Inv.mResources.push_back({Buffer.mValue});
			EXPECT_EQ(Registry.Prepare("example.store", Context, Inv).mStatus.mCode, EArdaRHIResult::Unsupported);
			Context.mPreference = EArdaNativeComputePreference::PreferNative;
			EXPECT_EQ(Registry.Prepare("example.store", Context, Inv).mValue.GetRoute(),
			    EArdaNativeComputeRoute::ComputeShader);
			Inv.mResources[0].mBufferRange = {12, 8};
			EXPECT_EQ(Registry.Prepare("example.store", Context, Inv).mStatus.mCode, EArdaRHIResult::InvalidArgument);

			FArdaNativeComputeRegistry FallbackReg;
			FArdaNativeOperand Multi;
			Multi.mId = "example.fill";
			Multi.mShaderFallbacks = {MakeNoopShaderFallback(EArdaNativeComputeRoute::GraphicsShader),
			    MakeNoopShaderFallback(EArdaNativeComputeRoute::ComputeShader)};
			ASSERT_TRUE(FallbackReg.RegisterOperand(eastl::move(Multi)));
			FArdaNativeComputeContext Ctx{mDevice};
			EXPECT_EQ(FallbackReg.Prepare("example.fill", Ctx, {}).mValue.GetRoute(),
			    EArdaNativeComputeRoute::GraphicsShader);
			if (mDevice->GetFeatures()->Supports("queue.compute"))
			{
				Ctx.mQueue = EArdaRHIQueueType::Compute;
				EXPECT_EQ(FallbackReg.Prepare("example.fill", Ctx, {}).mValue.GetRoute(),
				    EArdaNativeComputeRoute::ComputeShader);
			}
		}

		// Failed probe disables only that provider on the device.
		{
			FArdaNativeComputeRegistry Registry;
			auto Disabled = eastl::make_shared<FArdaTestNativeProvider>();
			Disabled->mProbeStatus = FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Driver unavailable.");
			ASSERT_TRUE(
			    Registry.RegisterProvider(Disabled) && RegisterExamplePlugin(Registry, "test.probe", "example.fill"));
			FArdaNativeComputeContext Context{mDevice};
			Registry.ProbeDeviceProviders(mDevice);
			EXPECT_FALSE(Registry.QueryProviderSupport("example", Context));
			EXPECT_EQ(Registry.Prepare("example.fill", Context, {}).mValue.GetRoute(),
			    EArdaNativeComputeRoute::ComputeShader);
			EXPECT_EQ(Disabled->mProbeCount, 1u);

			FArdaNativeComputeRegistry Independent;
			auto Enabled = eastl::make_shared<FArdaTestNativeProvider>();
			Enabled->mSupport.mComputeArch = 120;
			ASSERT_TRUE(Independent.RegisterProvider(Enabled));
			auto Support = Independent.QueryProviderSupport("example", Context);
			ASSERT_TRUE(Support);
			EXPECT_EQ(Support.mValue.mComputeArch, 120u);
			EXPECT_EQ(Enabled->mProbeCount, 1u);
		}
	}

	TEST_P(FArdaNativeRegistryDevice, ConversionsProviderStorageAndSessionBoundaries)
	{
		// Conversion can bind provider-owned opaque storage via plugin native slot override.
		{
			struct FArdaTestNativeTile final : IArdaNativeResource
			{
				const char* GetProviderId() const noexcept override
				{
					return "example";
				}

				const char* GetCategoryId() const noexcept override
				{
					return "tile";
				}
			};

			FArdaNativeComputeRegistry Registry;
			auto Provider = eastl::make_shared<FArdaTestNativeProvider>();
			Provider->mDesc.mResourceCategories = {{"tile", EArdaRHIResourceType::Count}};
			ASSERT_TRUE(Registry.RegisterProvider(Provider));
			const FArdaNativePluginSlotDescV1 Slots[] = {
			    {"input", EArdaNativePluginResourceKind::Buffer, EArdaNativePluginAccess::Read, 0, nullptr}};
			const FArdaNativePluginSlotDescV1 NativeSlots[] = {
			    {"input", EArdaNativePluginResourceKind::Opaque, EArdaNativePluginAccess::Read, 0, "tile"}};
			const uint32_t States[] = {static_cast<uint32_t>(EArdaNativePluginResourceState::Common)};
			ASSERT_TRUE(RegisterExamplePlugin(Registry,
			    "test.opaque",
			    "example.fill",
			    nullptr,
			    0,
			    Slots,
			    1,
			    NativeSlots,
			    1,
			    States,
			    1,
			    false));
			ASSERT_TRUE(Registry.AttachOperandConversions(
			    "example.fill",
			    "example-v1",
			    [](const auto&, FArdaNativeConversion& Conversion)
			    {
				    auto& View = Conversion.mNative.mResources.front();
				    View.mResource.Reset();
				    View.mNativeResource = eastl::make_shared<FArdaTestNativeTile>();
				    return FArdaRHIStatus{};
			    },
			    [](const auto&, auto&)
			    {
				    return FArdaRHIStatus{};
			    }));
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 16;
			Desc.mUsage = EArdaRHIBufferUsage::ShaderResource;
			auto Buffer = mDevice->CreateBuffer(Desc);
			ASSERT_TRUE(Buffer);
			FArdaNativeInvocation Inv;
			Inv.mResources.push_back({Buffer.mValue});
			FArdaNativeComputeContext Context{mDevice};
			Context.mPreference = EArdaNativeComputePreference::NativeOnly;
			auto Plan = Registry.Prepare("example.fill", Context, Inv);
			ASSERT_TRUE(Plan) << Plan.mStatus.mMessage.c_str();
			EXPECT_EQ(Plan.mValue.GetRoute(), EArdaNativeComputeRoute::Native);
		}

		// Conversion work surrounds native batch and fallback discards it.
		{
			FArdaNativeComputeRegistry Registry;
			eastl::vector<int> Recorded;
			auto Provider = eastl::make_shared<FArdaTestNativeProvider>();
			Provider->mSupport.mMode = EArdaNativeExecutionMode::ContextSwitching;
			Provider->mOnRecord = [&]
			{
				Recorded.push_back(2);
			};
			ASSERT_TRUE(Registry.RegisterProvider(Provider));
			ASSERT_TRUE(RegisterExamplePlugin(Registry, "test.conv", "example.fill"));
			auto Mark = [&](int Value)
			{
				return MakeArdaNativeWork(
				    [&, Value](IArdaRHICommandList&)
				    {
					    Recorded.push_back(Value);
					    return FArdaRHIStatus{};
				    });
			};
			ASSERT_TRUE(Registry.AttachOperandConversions(
			    "example.fill",
			    "example-v1",
			    [&](const FArdaNativeConversionContext&, FArdaNativeConversion& Conversion)
			    {
				    Conversion.mBeforeNative.push_back(Mark(1));
				    return FArdaRHIStatus{};
			    },
			    [&](const FArdaNativeConversionContext&, FArdaNativeConversion& Conversion)
			    {
				    Conversion.mAfterNative.push_back(Mark(3));
				    return FArdaRHIStatus{};
			    }));
			EXPECT_TRUE(HasArdaNativeResourceConversions(*Registry.FindOperand("example.fill")));
			FArdaNativeComputeContext Context{mDevice};
			auto Plan = Registry.Prepare("example.fill", Context, {});
			ASSERT_TRUE(Plan);
			EXPECT_TRUE(Recorded.empty());
			auto Commands = mDevice->CreateCommandList(Context.mQueue);
			ASSERT_TRUE(Commands && Commands.mValue->Open());
			FArdaNativeComputeSession Session;
			ASSERT_TRUE(Session.Append(Plan.mValue, *Commands.mValue) && Session.Flush(*Commands.mValue));
			EXPECT_EQ(Recorded, (eastl::vector<int>{1, 2, 3}));
			EXPECT_EQ(Provider->mBatchSizes, (eastl::vector<size_t>{1}));

			ASSERT_TRUE(RegisterExamplePlugin(Registry, "test.conv.fb", "conversion-fallback"));
			ASSERT_TRUE(Registry.AttachOperandConversions(
			    "conversion-fallback",
			    "example-v1",
			    [&](const FArdaNativeConversionContext&, FArdaNativeConversion& Conversion)
			    {
				    Conversion.mBeforeNative.push_back(Mark(99));
				    return FArdaRHIStatus{};
			    },
			    [](const auto&, auto&)
			    {
				    return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Cannot restore format.");
			    }));
			auto Shader = Registry.Prepare("conversion-fallback", Context, {});
			ASSERT_TRUE(Shader);
			EXPECT_EQ(Shader.mValue.GetRoute(), EArdaNativeComputeRoute::ComputeShader);
			ASSERT_TRUE(Session.Append(Shader.mValue, *Commands.mValue));
			EXPECT_EQ(Recorded, (eastl::vector<int>{1, 2, 3}));
			ASSERT_TRUE(Commands.mValue->Close());
		}

		// Session flushes at shader and command-list boundaries.
		{
			FArdaNativeComputeRegistry Registry;
			auto Provider = eastl::make_shared<FArdaTestNativeProvider>();
			Provider->mSupport.mMode = EArdaNativeExecutionMode::ContextSwitching;
			ASSERT_TRUE(
			    Registry.RegisterProvider(Provider) && RegisterExamplePlugin(Registry, "test.session", "example.fill"));
			FArdaNativeComputeContext Context{mDevice};
			auto Plan = Registry.Prepare("example.fill", Context, {});
			ASSERT_TRUE(Plan);
			EXPECT_EQ(Plan.mValue.GetExecutionMode(), EArdaNativeExecutionMode::ContextSwitching);
			auto Commands = mDevice->CreateCommandList(Context.mQueue);
			auto Other = mDevice->CreateCommandList(Context.mQueue);
			ASSERT_TRUE(Commands && Other && Commands.mValue->Open());
			FArdaNativeComputeSession Session;
			ASSERT_TRUE(Session.Append(Plan.mValue, *Commands.mValue));
			EXPECT_FALSE(Session.Flush(*Other.mValue));
			ASSERT_TRUE(Session.Append(Plan.mValue, *Commands.mValue));
			EXPECT_TRUE(Provider->mBatchSizes.empty());
			Context.mPreference = EArdaNativeComputePreference::ShaderOnly;
			auto Shader = Registry.Prepare("example.fill", Context, {});
			ASSERT_TRUE(Shader && Session.Append(Shader.mValue, *Commands.mValue));
			EXPECT_EQ(Provider->mBatchSizes, (eastl::vector<size_t>{2}));
			ASSERT_TRUE(Session.Append(Plan.mValue, *Commands.mValue) && Session.Flush(*Commands.mValue) &&
			    Session.Flush(*Commands.mValue));
			EXPECT_EQ(Provider->mBatchSizes, (eastl::vector<size_t>{2, 1}));
			ASSERT_TRUE(Commands.mValue->Close());
		}

		// Dynamic UnregisterProvider/UnregisterOperand invalidates device probe cache and dynamic features.
		{
			FArdaNativeComputeRegistry Registry;
			auto First = eastl::make_shared<FArdaTestNativeProvider>();
			ASSERT_TRUE(
			    Registry.RegisterProvider(First) && RegisterExamplePlugin(Registry, "test.unreg", "example.fill"));
			EXPECT_FALSE(Registry.UnregisterProvider(nullptr));
			EXPECT_FALSE(Registry.UnregisterProvider("unknown"));
			EXPECT_FALSE(Registry.UnregisterOperand(nullptr));
			EXPECT_FALSE(Registry.UnregisterOperand("unknown"));

			FArdaNativeComputeContext Context{mDevice};
			Context.mPreference = EArdaNativeComputePreference::NativeOnly;
			ASSERT_TRUE(Registry.CheckSupport("example.fill", Context));
			EXPECT_EQ(First->mProbeCount, 1u);

			ASSERT_TRUE(Registry.UnregisterProvider("example"));
			EXPECT_EQ(Registry.FindProvider("example"), nullptr);
			EXPECT_EQ(Registry.CheckSupport("example.fill", Context).mCode, EArdaRHIResult::Unsupported);

			auto Replacement = eastl::make_shared<FArdaTestNativeProvider>();
			Replacement->mSupport.mMode = EArdaNativeExecutionMode::ContextSwitching;
			ASSERT_TRUE(Registry.RegisterProvider(Replacement));
			eastl::string Selected;
			const auto Mode = Registry.QueryExecutionMode("example.fill", Context, &Selected);
			ASSERT_TRUE(Mode);
			EXPECT_EQ(Mode.mValue, EArdaNativeExecutionMode::ContextSwitching);
			EXPECT_EQ(Selected, "example");
			EXPECT_EQ(Replacement->mProbeCount, 1u);
			ASSERT_TRUE(Registry.UnregisterOperand("example.fill"));
			EXPECT_EQ(Registry.FindOperand("example.fill"), nullptr);

			// Global provider registration dynamically publishes features into Device->GetFeatures().
			auto FeatureProvider = eastl::make_shared<FArdaTestNativeProvider>();
			FeatureProvider->mDesc.mId = "dynamic.feature.test";
			FeatureProvider->mDesc.mGraphicsApis = {"*"};
			FeatureProvider->mSupport.mFeatures.Add("native-compute.dynamic-test", 42);
			ASSERT_TRUE(GetArdaNativeComputeRegistry().RegisterProvider(FeatureProvider));
			EXPECT_EQ(mDevice->GetFeatures()->GetValueOr("native-compute.dynamic-test", 0), 42u);
			ASSERT_TRUE(GetArdaNativeComputeRegistry().UnregisterProvider("dynamic.feature.test"));
			EXPECT_EQ(mDevice->GetFeatures()->Find("native-compute.dynamic-test"), nullptr);
		}
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaNativeRegistryDevice);
}

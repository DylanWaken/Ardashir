#include "ArdaBackend.h"
#include "ArdaTestBackend.h"
#include "CUDA/ArdaCudaExtensions.h"
#include "CUDA/ArdaNativeCudaProvider.h"
#include "NVAPI/ArdaNativeNvapiProvider.h"
#include "RHI/Providers/ArdaBackendProvider.h"

#include <EASTL/algorithm.h>
#include <gtest/gtest.h>
#include <cstring>
#include <fstream>

namespace arda
{
	namespace
	{
		FArdaNativeCudaSourceDesc MakeNativeCudaFillPtx()
		{
			FArdaNativeCudaSourceDesc Desc;
			Desc.mModuleKernel.mEntryPoint = "ArdaNativeFill";
			Desc.mModuleKernel.mParameterSize = 16;
			Desc.mModuleKernel.mParameterAlignment = 8;
			Desc.mModuleKernel.mArguments = {{0, 8, 8, EArdaCudaModuleArgumentKind::Buffer},
			    {8, 4, 4, EArdaCudaModuleArgumentKind::Value}};
			Desc.mPatches = {{0, 0, alignof(uint32_t)}};
			constexpr char Source[] = R"ptx(.version 8.0
.target sm_75
.address_size 64
.visible .entry ArdaNativeFill(.param .u64 output, .param .u32 base)
{
 .reg .b32 index, value;
 .reg .b64 pointer, offset;
 mov.u32 index, %tid.x;
 ld.param.u32 value, [base];
 add.u32 value, value, index;
 mul.wide.u32 offset, index, 4;
 ld.param.u64 pointer, [output];
 add.u64 pointer, pointer, offset;
 st.global.u32 [pointer], value;
 ret;
}
)ptx";
			Desc.mModule.mFormat = EArdaCudaModuleFormat::Ptx;
			Desc.mModule.mImage.assign(Source, Source + sizeof(Source) - 1);
			Desc.mModule.mBuild.mIdentity = "ArdaNativeFill.ptx";
			Desc.mModule.mBuild.mArchitectures.push_back({75, false});
			return Desc;
		}

		EArdaNativePluginStatus SelectFirstBinary(const FArdaNativePluginSelectInputV1* Input,
		    FArdaNativePluginSelectionV1* OutSelection)
		{
			OutSelection->mBinaryIndex = 0;
			OutSelection->mLaunch = Input->mDefaultLaunch;
			return EArdaNativePluginStatus::Ok;
		}

#ifdef ARDA_NVAPI_TEST_SHADER
		FArdaNativeNvapiSourceDesc LoadNvapiTestSource()
		{
			FArdaNativeNvapiSourceDesc Source;
			std::ifstream File(ARDA_NVAPI_TEST_SHADER, std::ios::binary | std::ios::ate);
			if (!File)
			{
				return Source;
			}
			Source.mDxil.resize(static_cast<size_t>(File.tellg()));
			File.seekg(0);
			File.read(reinterpret_cast<char*>(Source.mDxil.data()), static_cast<std::streamsize>(Source.mDxil.size()));
			Source.mRequiredOpcodes = {8}; // NV_EXTN_OP_GET_LANE_ID
			return Source;
		}
#endif
	}

	TEST(ArdaNativeProviders, CudaAndNvapiRegistrationAndSourceValidation)
	{
		// CUDA source validation & wildcard capability-driven provider metadata.
		EXPECT_FALSE(CreateArdaNativeCudaSource({}));
		auto Desc = MakeNativeCudaFillPtx();
		ASSERT_TRUE(CreateArdaNativeCudaSource(Desc));
		Desc.mModuleKernel.mArguments[0].mSize = 4;
		EXPECT_EQ(CreateArdaNativeCudaSource(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);

		const auto CudaProvider = CreateArdaNativeCudaProvider({"custom-d3d12"});
		ASSERT_EQ(CudaProvider->GetDesc().mGraphicsApis.size(), 1u);
		EXPECT_STREQ(CudaProvider->GetDesc().mGraphicsApis.front().c_str(), "custom-d3d12");
		const auto CiG = CreateArdaNativeCudaInGraphicsProvider();
		EXPECT_STREQ(CiG->GetDesc().mId.c_str(), ArdaNativeCudaInGraphicsProviderId);
		EXPECT_EQ(CiG->GetDesc().mGraphicsApis, (eastl::vector<eastl::string>{"*"}));
		EXPECT_EQ(CiG->GetDesc().mSourceFormats, CudaProvider->GetDesc().mSourceFormats);
		// No runtime CUDA C++ compilation format inside Ardashir.
		EXPECT_EQ(eastl::find(CudaProvider->GetDesc().mSourceFormats.begin(),
		              CudaProvider->GetDesc().mSourceFormats.end(),
		              "cuda-cpp"),
		    CudaProvider->GetDesc().mSourceFormats.end());

		FArdaNativeComputeRegistry Registry;
		ASSERT_TRUE(Registry.RegisterProvider(CudaProvider) && Registry.RegisterProvider(CiG));
		for (const char* Id : {ArdaNativeCudaProviderId, ArdaNativeCudaInGraphicsProviderId})
		{
			EXPECT_EQ(Registry.FindResourceCategory(Id, ArdaNativeCudaBufferCategory).mValue.mType,
			    EArdaRHIResourceType::Buffer);
			EXPECT_EQ(Registry.FindResourceCategory(Id, ArdaNativeCudaSurfaceCategory).mValue.mType,
			    EArdaRHIResourceType::Texture);
		}

		// NVAPI source validation & wildcard capability-driven advertisement.
		EXPECT_FALSE(CreateArdaNativeNvapiSource({}));
		const auto Nvapi = CreateArdaNativeNvapiProvider();
		ASSERT_EQ(Nvapi->GetDesc().mGraphicsApis.size(), 1u);
		EXPECT_EQ(Nvapi->GetDesc().mGraphicsApis.front(), "*");
		EXPECT_EQ(Nvapi->GetDesc().mId, "nvapi");
		ASSERT_TRUE(Registry.RegisterProvider(Nvapi));
		EXPECT_EQ(
		    Registry.FindResourceCategory(ArdaNativeNvapiProviderId, ArdaNativeNvapiRawBufferCategory).mValue.mType,
		    EArdaRHIResourceType::Buffer);
		EXPECT_EQ(Registry.FindResourceCategory(ArdaNativeNvapiProviderId, ArdaNativeNvapiTextureCategory).mValue.mType,
		    EArdaRHIResourceType::Texture);
#ifdef ARDA_NVAPI_TEST_SHADER
		auto Source = LoadNvapiTestSource();
		ASSERT_TRUE(CreateArdaNativeNvapiSource(Source));
		Source.mExtensionRegisterSpace = 2;
		EXPECT_FALSE(CreateArdaNativeNvapiSource(Source));
		Source.mExtensionRegisterSpace = 1;
		Source.mDxil.resize(32);
		EXPECT_FALSE(CreateArdaNativeNvapiSource(eastl::move(Source)));
#endif
	}

	class FArdaNativeCudaGpu : public FArdaTestBackendFixture
	{
	protected:
		virtual EArdaNativeInteropMode GetExecutionMode() const
		{
			return EArdaNativeInteropMode::ContextSwitch;
		}

		void ConfigureTestBackend(FArdaBackendConfiguration& Config) override
		{
			Config.mNativeInteropMode = GetExecutionMode();
		}

		void SetUp() override
		{
			FArdaTestBackendFixture::SetUp();
			if (!mDevice)
			{
				return;
			}
			const auto CudaCaps = GetArdaCudaCapabilities(*mDevice);
			if (!CudaCaps)
			{
				GTEST_SKIP() << CudaCaps.mUnavailableReason.c_str();
			}
			const auto Expected = GetExecutionMode() == EArdaNativeInteropMode::ContextSwitch
			    ? EArdaCudaLaunchMode::ContextSwitch
			    : (std::strcmp(GetParam(), "native-d3d12") == 0 ? EArdaCudaLaunchMode::D3D12CiG
			                                                    : EArdaCudaLaunchMode::VulkanCiG);
			ASSERT_EQ(CudaCaps.mLaunchMode, Expected);
		}

		void RunExternalPluginFill()
		{
			static constexpr uint32_t Count = 16;
			constexpr uint32_t Base = 78241, SecondBase = Base + 100, Guard = 0xdeadbeef;
			const bool bCiG = GetExecutionMode() == EArdaNativeInteropMode::InlineGraphics;
			const char* ProviderId = bCiG ? ArdaNativeCudaInGraphicsProviderId : ArdaNativeCudaProviderId;
			FArdaNativeComputeRegistry Registry;
			ASSERT_TRUE(
			    RegisterArdaCudaNativeComputeProvider(Registry) && RegisterArdaCiGNativeComputeProvider(Registry));
			const auto Provider = Registry.FindProvider(ProviderId);
			ASSERT_TRUE(Provider);
			auto DeviceSupport = Registry.QueryProviderSupport(ProviderId, {mDevice});
			ASSERT_TRUE(DeviceSupport) << DeviceSupport.mStatus.mMessage.c_str();
			const auto ExpectedMode = GetArdaCudaCapabilities(*mDevice).mLaunchMode == EArdaCudaLaunchMode::D3D12CiG
			    ? EArdaNativeExecutionMode::Direct
			    : EArdaNativeExecutionMode::ContextSwitching;
			EXPECT_EQ(DeviceSupport.mValue.mMode, ExpectedMode);
			EXPECT_EQ(DeviceSupport.mValue.mComputeArch, GetArdaCudaCapabilities(*mDevice).mComputeCapability);

			// Dynamically load external plugin DLL exporting "plugin.cuda.fill" with PTX + SPIR-V/DXIL fallbacks.
			auto Loaded = Registry.LoadPlugin(ARDA_TEST_NATIVE_PLUGIN_PATH);
			ASSERT_TRUE(Loaded) << Loaded.mStatus.mMessage.c_str();
			constexpr char Id[] = "plugin.cuda.fill";
			const auto Operand = Registry.FindOperand(Id);
			ASSERT_TRUE(Operand);
			EXPECT_TRUE(Operand->HasNativePlugin());

			FArdaNativeComputeContext Context{mDevice,
			    EArdaRHIQueueType::Graphics,
			    EArdaNativeComputePreference::NativeOnly};
			Context.mRequiredProviderId = ArdaNativeCudaInGraphicsProviderId;
			if (!bCiG)
			{
				EXPECT_EQ(Registry.CheckSupport(Id, Context).mCode, EArdaRHIResult::Unsupported);
				Context.mRequiredProviderId.clear();
			}
			ASSERT_TRUE(Registry.CheckSupport(Id, Context));
			auto OtherQueue = Context;
			OtherQueue.mQueue = EArdaRHIQueueType::Copy;
			EXPECT_EQ(Registry.CheckSupport(Id, OtherQueue).mCode, EArdaRHIResult::Unsupported);
			OtherQueue.mQueue = EArdaRHIQueueType::Compute;
			EXPECT_EQ(bool(Registry.CheckSupport(Id, OtherQueue)),
			    GetArdaCudaCapabilities(*mDevice).mLaunchMode != EArdaCudaLaunchMode::D3D12CiG);

			FArdaRHIBufferDesc BufferDesc;
			BufferDesc.mByteSize = (2 * Count + 3) * sizeof(uint32_t);
			BufferDesc.mUsage =
			    EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::Raw;
			auto GraphicsBuffer = mDevice->CreateBuffer(BufferDesc);
			ASSERT_TRUE(GraphicsBuffer);
			FArdaNativeInvocation Inv;
			Inv.mResources.push_back({GraphicsBuffer.mValue, {sizeof(uint32_t), Count * sizeof(uint32_t)}});
			Inv.mParameters.resize(16);
			Inv.mLaunch.mBlockSize[0] = Count;
			std::memcpy(Inv.mParameters.data() + 8, &Base, sizeof(Base));
			const auto Handoff = Provider->QueryHandoff(Context, Operand->mResources.front(), Inv.mResources.front());
			ASSERT_TRUE(Handoff);
			EXPECT_EQ(Handoff.mValue.mKind, EArdaNativeHandoff::ConversionRequired);
			auto Staged = Registry.Prepare(Id, Context, Inv);
			ASSERT_TRUE(Staged) << Staged.mStatus.mMessage.c_str();

			Provider->ConfigureBuffer(BufferDesc);
			auto SharedBuffer = mDevice->CreateBuffer(BufferDesc);
			ASSERT_TRUE(SharedBuffer);
			Inv.mResources.front().mResource = SharedBuffer.mValue;
			auto Plan = Registry.Prepare(Id, Context, Inv);
			ASSERT_TRUE(Plan) << Plan.mStatus.mMessage.c_str();
			ASSERT_EQ(Plan.mValue.GetRoute(), EArdaNativeComputeRoute::Native);
			EXPECT_EQ(Plan.mValue.GetProviderId(), ProviderId);
			EXPECT_EQ(Plan.mValue.GetSelectedBinaryId(), "fill.ptx");
			EXPECT_EQ(Plan.mValue.GetExecutionMode(), ExpectedMode);
			Inv.mResources.front().mBufferRange.mByteOffset = (Count + 2) * sizeof(uint32_t);
			std::memcpy(Inv.mParameters.data() + 8, &SecondBase, sizeof(SecondBase));
			auto Second = Registry.Prepare(Id, Context, Inv);
			ASSERT_TRUE(Second);
			Inv = {};

			auto Commands = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
			ASSERT_TRUE(Commands && Commands.mValue->Open());
			const eastl::vector<uint32_t> Initial(2 * Count + 3, Guard);
			ASSERT_TRUE(Commands.mValue->WriteBuffer(*GraphicsBuffer.mValue, Initial.data(), BufferDesc.mByteSize));
			ASSERT_TRUE(
			    Commands.mValue->SetBufferState(*GraphicsBuffer.mValue, EArdaRHIResourceState::UnorderedAccess));
			Commands.mValue->CommitBarriers();
			ASSERT_TRUE(Commands.mValue->WriteBuffer(*SharedBuffer.mValue, Initial.data(), BufferDesc.mByteSize));
			FArdaNativeComputeSession Session;
			ASSERT_TRUE(Session.Append(eastl::move(Staged.mValue), *Commands.mValue) &&
			    Session.Append(eastl::move(Plan.mValue), *Commands.mValue) &&
			    Session.Append(eastl::move(Second.mValue), *Commands.mValue) && Session.Flush(*Commands.mValue));
			eastl::vector<uint8_t> Bytes, StagedBytes;
			ASSERT_TRUE(Commands.mValue->CopyBufferDeviceToHost(*GraphicsBuffer.mValue, StagedBytes) &&
			    Commands.mValue->CopyBufferDeviceToHost(*SharedBuffer.mValue, Bytes) && Commands.mValue->Close());
			SharedBuffer.mValue.Reset();
			ASSERT_TRUE(mDevice->ExecuteCommandList(Commands.mValue));
			Commands.mValue.Reset();
			ASSERT_TRUE(mDevice->WaitForIdle());
			ASSERT_EQ(Bytes.size(), BufferDesc.mByteSize);
			ASSERT_EQ(StagedBytes.size(), BufferDesc.mByteSize);
			for (uint32_t Index = 0; Index < 2 * Count + 3; ++Index)
			{
				uint32_t Actual = 0, StagedWord = 0;
				std::memcpy(&Actual, Bytes.data() + Index * sizeof(Actual), sizeof(Actual));
				std::memcpy(&StagedWord, StagedBytes.data() + Index * sizeof(StagedWord), sizeof(StagedWord));
				EXPECT_EQ(StagedWord, Index > 0 && Index <= Count ? Base + Index - 1 : Guard);
				EXPECT_EQ(Actual,
				    (Index == 0 || Index == Count + 1 || Index == 2 * Count + 2)
				        ? Guard
				        : (Index <= Count ? Base + Index - 1 : SecondBase + Index - Count - 2));
			}

#if defined(ARDA_TEST_PLUGIN_HAS_SHADERS)
			// Verify the plugin-packaged SPIR-V / DXIL compute shader fallback executes cleanly on the graphics RHI.
			{
				FArdaRHIBufferDesc FallbackBufDesc;
				FallbackBufDesc.mByteSize = Count * sizeof(uint32_t);
				FallbackBufDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::Raw;
				auto FallbackBuf = mDevice->CreateBuffer(FallbackBufDesc);
				ASSERT_TRUE(FallbackBuf);
				FArdaNativeInvocation FallbackInv;
				FallbackInv.mResources = {{FallbackBuf.mValue, {0, FallbackBufDesc.mByteSize}}};
				FallbackInv.mParameters.resize(16);
				constexpr uint32_t FallbackBase = 9001;
				std::memcpy(FallbackInv.mParameters.data() + 8, &FallbackBase, sizeof(FallbackBase));
				FArdaNativeComputeContext ShaderCtx{mDevice,
				    EArdaRHIQueueType::Graphics,
				    EArdaNativeComputePreference::ShaderOnly};
				auto ShaderPlan = Registry.Prepare(Id, ShaderCtx, FallbackInv);
				ASSERT_TRUE(ShaderPlan) << ShaderPlan.mStatus.mMessage.c_str();
				EXPECT_EQ(ShaderPlan.mValue.GetRoute(), EArdaNativeComputeRoute::ComputeShader);

				auto FallbackCmds = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
				ASSERT_TRUE(FallbackCmds && FallbackCmds.mValue->Open());
				ASSERT_TRUE(
				    FallbackCmds.mValue->SetBufferState(*FallbackBuf.mValue, EArdaRHIResourceState::UnorderedAccess));
				FallbackCmds.mValue->CommitBarriers();
				ASSERT_TRUE(ShaderPlan.mValue.Record(*FallbackCmds.mValue));
				eastl::vector<uint8_t> FallbackBytes;
				ASSERT_TRUE(FallbackCmds.mValue->CopyBufferDeviceToHost(*FallbackBuf.mValue, FallbackBytes) &&
				    FallbackCmds.mValue->Close());
				ASSERT_TRUE(mDevice->ExecuteCommandList(FallbackCmds.mValue) && mDevice->WaitForIdle());
				ASSERT_EQ(FallbackBytes.size(), FallbackBufDesc.mByteSize);
				for (uint32_t I = 0; I < Count; ++I)
				{
					uint32_t Word = 0;
					std::memcpy(&Word, FallbackBytes.data() + I * sizeof(Word), sizeof(Word));
					EXPECT_EQ(Word, FallbackBase + I);
				}
			}
#endif
		}
	};

	TEST_P(FArdaNativeCudaGpu, ExecutesExternalPluginPtxShaderFallbackAndPitchedTextureMip)
	{
		RunExternalPluginFill();

		constexpr uint32_t Width = 13, Height = 3, Addend = 71;
		ASSERT_TRUE(LoadArdaNativeKernelLibrary(
		    std::filesystem::path(ARDA_NATIVE_TEST_KERNEL_DIR) / "arda-native-test.ardakernels"));
		auto TextureAddBin =
		    FindArdaNativeKernelBinary({"arda-native-test", ArdaNativeCudaProviderId, "texture-add", "texture-add-v1"});
		ASSERT_TRUE(TextureAddBin);

		FArdaNativeComputeRegistry Registry;
		ASSERT_TRUE(RegisterArdaCudaNativeComputeProvider(Registry));

		const FArdaNativePluginSlotDescV1 Slots[] = {{"Image",
		    EArdaNativePluginResourceKind::Texture,
		    EArdaNativePluginAccess::ReadWrite,
		    static_cast<uint32_t>(EArdaRHIFormat::R32UInt),
		    nullptr}};
		const FArdaNativePluginSlotDescV1 NativeSlots[] = {{"Image",
		    EArdaNativePluginResourceKind::Buffer,
		    EArdaNativePluginAccess::ReadWrite,
		    0,
		    ArdaNativeCudaBufferCategory}};
		const FArdaNativePluginArgLayoutV1 Args[] = {{0, 8, 8, EArdaNativePluginArgKind::Buffer},
		    {8, 4, 4, EArdaNativePluginArgKind::Value},
		    {12, 4, 4, EArdaNativePluginArgKind::Value}};
		const uint32_t States[] = {static_cast<uint32_t>(EArdaNativePluginResourceState::UnorderedAccess)};
		const char* const Providers[] = {ArdaNativeCudaProviderId};
		const FArdaNativePluginBinaryDescV1 Binaries[] = {{"texture-add.ptx",
		    ArdaNativeCudaProviderId,
		    TextureAddBin.mValue->mFormat.c_str(),
		    75,
		    0,
		    TextureAddBin.mValue->mEntryPoint.c_str(),
		    TextureAddBin.mValue->mBytes.data(),
		    TextureAddBin.mValue->mBytes.size(),
		    TextureAddBin.mValue->mAttributes.data(),
		    static_cast<uint32_t>(TextureAddBin.mValue->mAttributes.size())}};

		FArdaNativePluginOperatorDescV1 Op;
		Op.mOperatorId = "cuda-pitched-texture-test";
		Op.mSignature = "texture-add-v1";
		Op.mParameterSize = 16;
		Op.mParameterAlignment = 8;
		Op.mSlots = Slots;
		Op.mSlotCount = 1;
		Op.mArgLayouts = Args;
		Op.mArgLayoutCount = 3;
		Op.mGraphicsStates = States;
		Op.mGraphicsStateCount = 1;
		Op.mNativeSlots = NativeSlots;
		Op.mNativeSlotCount = 1;
		Op.mbUseProviderConversions = 1;
		Op.mSupportedProviders = Providers;
		Op.mSupportedProviderCount = 1;
		Op.mBinaries = Binaries;
		Op.mBinaryCount = 1;
		Op.mSelectKernel = SelectFirstBinary;

		FArdaNativeComputePluginDescriptorV1 Plugin;
		Plugin.mPluginId = "test.pitched.texture";
		Plugin.mPluginVersion = "1.0.0";
		Plugin.mOperators = &Op;
		Plugin.mOperatorCount = 1;
		ASSERT_TRUE(Registry.RegisterPlugin(&Plugin));

		FArdaRHITextureDesc TextureDesc;
		TextureDesc.mWidth = Width * 2;
		TextureDesc.mHeight = Height * 2;
		TextureDesc.mMipLevels = 2;
		TextureDesc.mFormat = EArdaRHIFormat::R32UInt;
		TextureDesc.mUsage = EArdaRHITextureUsage::UnorderedAccess;
		auto Texture = mDevice->CreateTexture(TextureDesc);
		ASSERT_TRUE(Texture);
		FArdaRHITextureSlice Slice;
		Slice.mMipLevel = 1;
		const auto Footprint = GetArdaRHITextureBufferFootprint(TextureDesc, Slice);
		ASSERT_TRUE(Footprint);
		const auto Pitch = Footprint.mValue.mLayout.mRowPitch;
		FArdaRHIBufferDesc BufferDesc;
		BufferDesc.mByteSize = Pitch * Height;
		BufferDesc.mUsage = EArdaRHIBufferUsage::None;
		auto Upload = mDevice->CreateBuffer(BufferDesc);
		auto Download = mDevice->CreateBuffer(BufferDesc);
		ASSERT_TRUE(Upload && Download);
		eastl::vector<uint32_t> Initial(BufferDesc.mByteSize / sizeof(uint32_t));
		for (uint32_t Y = 0; Y < Height; ++Y)
		{
			for (uint32_t X = 0; X < Width; ++X)
			{
				Initial[Y * Pitch / sizeof(uint32_t) + X] = Y * Width + X;
			}
		}
		FArdaNativeInvocation Inv;
		Inv.mResources = {{Texture.mValue, {}, 1}};
		Inv.mParameters.resize(16);
		std::memcpy(Inv.mParameters.data() + 8, &Pitch, sizeof(Pitch));
		std::memcpy(Inv.mParameters.data() + 12, &Addend, sizeof(Addend));
		Inv.mLaunch.mGridSize[0] = Height;
		Inv.mLaunch.mBlockSize[0] = Width;
		const FArdaNativeComputeContext Context{mDevice,
		    EArdaRHIQueueType::Graphics,
		    EArdaNativeComputePreference::NativeOnly};
		auto Plan = Registry.Prepare("cuda-pitched-texture-test", Context, Inv);
		ASSERT_TRUE(Plan) << Plan.mStatus.mMessage.c_str();

		auto Commands = mDevice->CreateCommandList(Context.mQueue);
		ASSERT_TRUE(Commands && Commands.mValue->Open());
		auto& List = *Commands.mValue;
		List.SetAutomaticBarriers(false);
		const FArdaRHITextureSubresourceRange Mip{1, 1};
		ASSERT_TRUE(List.SetBufferState(*Upload.mValue, EArdaRHIResourceState::CopyDest));
		List.CommitBarriers();
		ASSERT_TRUE(List.WriteBuffer(*Upload.mValue, Initial.data(), BufferDesc.mByteSize));
		ASSERT_TRUE(List.SetBufferState(*Upload.mValue, EArdaRHIResourceState::CopySource) &&
		    List.SetTextureState(*Texture.mValue, Mip, EArdaRHIResourceState::CopyDest));
		List.CommitBarriers();
		ASSERT_TRUE(List.CopyBufferToTexture(*Texture.mValue, Slice, *Upload.mValue, Footprint.mValue.mLayout) &&
		    List.SetTextureState(*Texture.mValue, Mip, EArdaRHIResourceState::UnorderedAccess));
		List.CommitBarriers();
		FArdaNativeComputeSession Session;
		ASSERT_TRUE(Session.Append(eastl::move(Plan.mValue), List) && Session.Flush(List) &&
		    List.AssertTextureState(*Texture.mValue, Mip, EArdaRHIResourceState::UnorderedAccess) &&
		    List.SetTextureState(*Texture.mValue, Mip, EArdaRHIResourceState::CopySource) &&
		    List.SetBufferState(*Download.mValue, EArdaRHIResourceState::CopyDest));
		List.CommitBarriers();
		ASSERT_TRUE(List.CopyTextureToBuffer(*Download.mValue, Footprint.mValue.mLayout, *Texture.mValue, Slice) &&
		    List.SetBufferState(*Download.mValue, EArdaRHIResourceState::CopySource));
		List.CommitBarriers();
		eastl::vector<uint8_t> Bytes;
		ASSERT_TRUE(List.CopyBufferDeviceToHost(*Download.mValue, Bytes) && List.Close() &&
		    mDevice->ExecuteCommandList(Commands.mValue) && mDevice->WaitForIdle());
		ASSERT_EQ(Bytes.size(), BufferDesc.mByteSize);
		for (uint32_t Y = 0; Y < Height; ++Y)
		{
			for (uint32_t X = 0; X < Width; ++X)
			{
				uint32_t Actual = 0;
				std::memcpy(&Actual, Bytes.data() + Y * Pitch + X * sizeof(Actual), sizeof(Actual));
				EXPECT_EQ(Actual, Y * Width + X + Addend);
			}
		}
	}

	class FArdaNativeCudaInGraphicsGpu : public FArdaNativeCudaGpu
	{
	protected:
		EArdaNativeInteropMode GetExecutionMode() const override
		{
			return EArdaNativeInteropMode::InlineGraphics;
		}
	};

	TEST_P(FArdaNativeCudaInGraphicsGpu, RecordsExternalPluginPtxOnTheQualifiedGraphicsQueue)
	{
		RunExternalPluginFill();
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaNativeCudaGpu);
	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaNativeCudaInGraphicsGpu);

#ifdef ARDA_NVAPI_TEST_SHADER
	class FArdaNativeNvapiGpu : public FArdaTestBackendFixture
	{
	};

	TEST_P(FArdaNativeNvapiGpu, QualifiesOpcodesAndExecutesVendorLaneIntrinsic)
	{
		auto SourceDesc = LoadNvapiTestSource();
		ASSERT_FALSE(SourceDesc.mDxil.empty());
		const auto Source = CreateArdaNativeNvapiSource(SourceDesc);
		ASSERT_TRUE(Source);

		FArdaNativeComputeRegistry Registry;
		ASSERT_TRUE(RegisterArdaNvapiNativeComputeProvider(Registry));
		const auto Provider = Registry.FindProvider(ArdaNativeNvapiProviderId);
		ASSERT_TRUE(Provider);

		const FArdaNativePluginSlotDescV1 Slots[] = {
		    {"Output", EArdaNativePluginResourceKind::Buffer, EArdaNativePluginAccess::Write, 0, nullptr}};
		const FArdaNativePluginArgLayoutV1 Args[] = {{0, 4, 4, EArdaNativePluginArgKind::Value}};
		const uint32_t States[] = {static_cast<uint32_t>(EArdaNativePluginResourceState::UnorderedAccess)};
		const char* const Categories[] = {ArdaNativeNvapiRawBufferCategory};
		const char* const Providers[] = {ArdaNativeNvapiProviderId};
		const uint32_t ValidAttrs[] = {0, 1, 8};
		const uint32_t BadOpcodeAttrs[] = {0, 1, 0xffffffffu};

		const FArdaNativePluginBinaryDescV1 ValidBinaries[] = {{"lane-id.dxil",
		    ArdaNativeNvapiProviderId,
		    "nvapi-dxil",
		    0,
		    0,
		    "main",
		    SourceDesc.mDxil.data(),
		    SourceDesc.mDxil.size(),
		    ValidAttrs,
		    3}};
		const FArdaNativePluginBinaryDescV1 BadBinaries[] = {{"lane-id.bad.dxil",
		    ArdaNativeNvapiProviderId,
		    "nvapi-dxil",
		    0,
		    0,
		    "main",
		    SourceDesc.mDxil.data(),
		    SourceDesc.mDxil.size(),
		    BadOpcodeAttrs,
		    3}};

		FArdaNativePluginOperatorDescV1 Ops[2];
		Ops[0].mOperatorId = "nvapi-lane-id";
		Ops[0].mSignature = "lane-id-v1";
		Ops[0].mParameterSize = 4;
		Ops[0].mParameterAlignment = 4;
		Ops[0].mSlots = Slots;
		Ops[0].mSlotCount = 1;
		Ops[0].mArgLayouts = Args;
		Ops[0].mArgLayoutCount = 1;
		Ops[0].mGraphicsStates = States;
		Ops[0].mGraphicsStateCount = 1;
		Ops[0].mNativeCategories = Categories;
		Ops[0].mNativeCategoryCount = 1;
		Ops[0].mbUseProviderConversions = 1;
		Ops[0].mSupportedProviders = Providers;
		Ops[0].mSupportedProviderCount = 1;
		Ops[0].mBinaries = ValidBinaries;
		Ops[0].mBinaryCount = 1;
		Ops[0].mSelectKernel = SelectFirstBinary;

		Ops[1] = Ops[0];
		Ops[1].mOperatorId = "unsupported-nvapi";
		Ops[1].mBinaries = BadBinaries;

		FArdaNativeComputePluginDescriptorV1 Plugin;
		Plugin.mPluginId = "test.nvapi.lane-id";
		Plugin.mPluginVersion = "1.0.0";
		Plugin.mOperators = Ops;
		Plugin.mOperatorCount = 2;
		ASSERT_TRUE(Registry.RegisterPlugin(&Plugin));
		ASSERT_TRUE(Registry.AttachOperandFallback("unsupported-nvapi",
		    "lane-id-v1",
		    {EArdaNativeComputeRoute::ComputeShader,
		        [](const FArdaNativeComputeContext&, const FArdaNativeInvocation&) -> TArdaRHIResult<FArdaNativeWorkRef>
		        {
			        return {MakeArdaNativeWork(
			                    [](IArdaRHICommandList&)
			                    {
				                    return FArdaRHIStatus{};
			                    }),
			            {}};
		        }}));

		const FArdaNativeComputeContext Context{mDevice,
		    EArdaRHIQueueType::Graphics,
		    EArdaNativeComputePreference::NativeOnly};
		const auto Probe = Registry.QueryProviderSupport(ArdaNativeNvapiProviderId, Context);
		auto Large = *Registry.FindOperand("nvapi-lane-id");
		Large.mParameterSize = 252;
		EXPECT_EQ(Provider->CheckSupport(Context, Large, *Source.mValue).mCode, EArdaRHIResult::Unsupported);
		const auto Supported = Registry.CheckSupport("nvapi-lane-id", Context);
		if (std::strcmp(GetParam(), "native-vulkan") == 0)
		{
			EXPECT_EQ(Probe.mStatus.mCode, EArdaRHIResult::Unsupported);
			EXPECT_EQ(Supported.mCode, EArdaRHIResult::Unsupported);
			return;
		}
		if (!Supported)
		{
			GTEST_SKIP() << Supported.mMessage.c_str();
		}
		ASSERT_TRUE(Probe);
		EXPECT_EQ(Probe.mValue.mMode, EArdaNativeExecutionMode::Direct);

		constexpr uint32_t Base = 4331, Guard = 93711, Count = 32;
		FArdaRHIBufferDesc Desc;
		Desc.mByteSize = (Count + 8) * sizeof(uint32_t);
		Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		auto Buffer = mDevice->CreateBuffer(Desc);
		ASSERT_TRUE(Buffer);
		FArdaNativeInvocation Inv;
		Inv.mResources.push_back({Buffer.mValue, {16, Count * sizeof(uint32_t)}});
		auto Misaligned = Inv.mResources.front();
		Misaligned.mBufferRange.mByteOffset = 1;
		EXPECT_EQ(Provider->QueryHandoff(Context, Large.mResources.front(), Misaligned).mValue.mKind,
		    EArdaNativeHandoff::ConversionRequired);
		Inv.mParameters.resize(sizeof(Base));
		std::memcpy(Inv.mParameters.data(), &Base, sizeof(Base));

		EXPECT_EQ(Registry.CheckSupport("unsupported-nvapi", Context).mCode, EArdaRHIResult::Unsupported);
		const auto Fallback = Registry.Prepare("unsupported-nvapi", {mDevice}, Inv);
		ASSERT_TRUE(Fallback);
		EXPECT_EQ(Fallback.mValue.GetRoute(), EArdaNativeComputeRoute::ComputeShader);

		for (const auto Queue : {EArdaRHIQueueType::Graphics, EArdaRHIQueueType::Compute})
		{
			auto QueueContext = Context;
			QueueContext.mQueue = Queue;
			auto Plan = Registry.Prepare("nvapi-lane-id", QueueContext, Inv);
			ASSERT_TRUE(Plan);
			EXPECT_EQ(Plan.mValue.GetRoute(), EArdaNativeComputeRoute::Native);
			EXPECT_EQ(Plan.mValue.GetExecutionMode(), EArdaNativeExecutionMode::Direct);
			auto Commands = mDevice->CreateCommandList(Queue);
			ASSERT_TRUE(Commands && Commands.mValue->Open());
			eastl::vector<uint32_t> Initial(Count + 8, Guard);
			ASSERT_TRUE(Commands.mValue->CopyBufferHostToDevice(*Buffer.mValue, Initial.data(), Desc.mByteSize) &&
			    Commands.mValue->SetBufferState(*Buffer.mValue, EArdaRHIResourceState::UnorderedAccess));
			Commands.mValue->CommitBarriers();
			ASSERT_TRUE(Plan.mValue.Record(*Commands.mValue));
			eastl::vector<uint8_t> Bytes;
			ASSERT_TRUE(Commands.mValue->CopyBufferDeviceToHost(*Buffer.mValue, Bytes) && Commands.mValue->Close());
			Plan = {};
			ASSERT_TRUE(mDevice->ExecuteCommandList(Commands.mValue) && mDevice->WaitForIdle());
			ASSERT_EQ(Bytes.size(), Desc.mByteSize);
			for (uint32_t Index = 0; Index < Count + 8; ++Index)
			{
				uint32_t Word;
				std::memcpy(&Word, Bytes.data() + Index * sizeof(Word), sizeof(Word));
				EXPECT_EQ(Word, Index < 4 || Index >= Count + 4 ? Guard : Base + Index - 4);
			}
		}
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaNativeNvapiGpu);
#endif
}

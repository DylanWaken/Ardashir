#include "ArdaBackend.h"
#include "ArdaTestBackend.h"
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
		FArdaNativeCudaSourceDesc MakeNativeCudaFill(bool bCudaCpp)
		{
			FArdaNativeCudaSourceDesc Desc;
			Desc.mModuleKernel.mEntryPoint = "ArdaNativeFill";
			Desc.mModuleKernel.mParameterSize = 16;
			Desc.mModuleKernel.mParameterAlignment = 8;
			Desc.mModuleKernel.mArguments = {{0, 8, 8, EArdaCudaModuleArgumentKind::Buffer},
			    {8, 4, 4, EArdaCudaModuleArgumentKind::Value}};
			Desc.mPatches = {{0, 0, alignof(uint32_t)}};
			if (bCudaCpp)
			{
				Desc.mCudaCpp = R"cuda(
extern "C" __global__ void ArdaNativeFill(unsigned int* Output, unsigned int Base)
{
	Output[threadIdx.x] = Base + threadIdx.x;
}
)cuda";
			}
			else
			{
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
			}
			return Desc;
		}

		class FArdaForeignPtxSource final : public IArdaNativeKernelSource
		{
		public:
			const char* GetProviderId() const noexcept override
			{
				return "foreign";
			}

			const char* GetFormat() const noexcept override
			{
				return "ptx";
			}
		};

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
		// CUDA invalid/ambiguous sources & explicit registered graphics API names.
		EXPECT_FALSE(CreateArdaNativeCudaSource({}));
		auto Desc = MakeNativeCudaFill(false);
		Desc.mCudaCpp = MakeNativeCudaFill(true).mCudaCpp;
		EXPECT_EQ(CreateArdaNativeCudaSource(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		Desc.mCudaCpp.clear();
		Desc.mModuleKernel.mArguments[0].mSize = 4;
		EXPECT_EQ(CreateArdaNativeCudaSource(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		Desc = MakeNativeCudaFill(true);
		auto CudaCpp = CreateArdaNativeCudaSource(Desc);
		ASSERT_TRUE(CudaCpp);
		FArdaNativeComputeRegistry Registry;
		FArdaNativeOperandDesc Operand;
		Operand.mId = "cuda-source-registration";
		Operand.mResources = {{"Output", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Write}};
		Operand.mParameterSize = 16;
		UseArdaNativeDirectResources(Operand);
		Operand.mVariants.push_back({"cuda-cpp", eastl::move(CudaCpp.mValue), {}});
		EXPECT_TRUE(Registry.RegisterOperand(eastl::move(Operand)));
		Desc.mModuleKernel.mArguments[0].mSize = 4;
		EXPECT_EQ(CreateArdaNativeCudaSource(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);

		const auto CudaProvider = CreateArdaNativeCudaProvider({"custom-d3d12"});
		ASSERT_EQ(CudaProvider->GetDesc().mGraphicsApis.size(), 1u);
		EXPECT_STREQ(CudaProvider->GetDesc().mGraphicsApis.front().c_str(), "custom-d3d12");
		const auto CiG = CreateArdaNativeCudaInGraphicsProvider();
		EXPECT_STREQ(CiG->GetDesc().mId.c_str(), ArdaNativeCudaInGraphicsProviderId);
		EXPECT_EQ(CiG->GetDesc().mGraphicsApis, (eastl::vector<eastl::string>{"native-d3d12", "native-vulkan"}));
		EXPECT_EQ(CiG->GetDesc().mSourceFormats, CudaProvider->GetDesc().mSourceFormats);
		ASSERT_TRUE(Registry.RegisterProvider(CudaProvider) && Registry.RegisterProvider(CiG));
		for (const char* Id : {ArdaNativeCudaProviderId, ArdaNativeCudaInGraphicsProviderId})
		{
			EXPECT_EQ(Registry.FindResourceCategory(Id, ArdaNativeCudaBufferCategory).mValue.mType,
			    EArdaRHIResourceType::Buffer);
			EXPECT_EQ(Registry.FindResourceCategory(Id, ArdaNativeCudaSurfaceCategory).mValue.mType,
			    EArdaRHIResourceType::Texture);
		}

		// NVAPI source validation & D3D12-only advertisement.
		EXPECT_FALSE(CreateArdaNativeNvapiSource({}));
		const auto Nvapi = CreateArdaNativeNvapiProvider();
		ASSERT_EQ(Nvapi->GetDesc().mGraphicsApis.size(), 1u);
		EXPECT_EQ(Nvapi->GetDesc().mGraphicsApis.front(), "native-d3d12");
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

	enum class EArdaNativeCudaTestMode
	{
		Ptx,
		CudaCpp,
		InvalidCudaCppWithPtxAlternative
	};

	class FArdaNativeCudaGpu : public FArdaTestBackendFixture
	{
	protected:
		virtual EArdaCudaExecutionMode GetExecutionMode() const
		{
			return EArdaCudaExecutionMode::ContextSwitch;
		}

		void ConfigureTestBackend(FArdaBackendConfiguration& Config) override
		{
			Config.mCudaExecutionMode = GetExecutionMode();
		}

		void SetUp() override
		{
			FArdaTestBackendFixture::SetUp();
			if (!mDevice)
			{
				return;
			}
			if (!mDevice->GetCudaCapabilities())
			{
				GTEST_SKIP() << mDevice->GetCudaCapabilities().mUnavailableReason.c_str();
			}
			const auto Expected = GetExecutionMode() == EArdaCudaExecutionMode::ContextSwitch
			    ? EArdaCudaLaunchMode::ContextSwitch
			    : (std::strcmp(GetParam(), "native-d3d12") == 0 ? EArdaCudaLaunchMode::D3D12CiG
			                                                    : EArdaCudaLaunchMode::VulkanCiG);
			ASSERT_EQ(mDevice->GetCudaCapabilities().mLaunchMode, Expected);
		}

		void RunFill(EArdaNativeCudaTestMode Mode)
		{
			static constexpr uint32_t Count = 16;
			constexpr uint32_t Base = 78241, SecondBase = Base + 100, Guard = 0xdeadbeef;
			const bool bCiG = GetExecutionMode() == EArdaCudaExecutionMode::GraphicsQueue;
			const bool bCudaCpp = Mode == EArdaNativeCudaTestMode::CudaCpp;
			const bool bInvalidCudaCpp = Mode == EArdaNativeCudaTestMode::InvalidCudaCppWithPtxAlternative;
			const char* ProviderId = bCiG ? ArdaNativeCudaInGraphicsProviderId : ArdaNativeCudaProviderId;
			FArdaNativeComputeRegistry Registry;
			ASSERT_TRUE(
			    RegisterArdaCudaNativeComputeProvider(Registry) && RegisterArdaCiGNativeComputeProvider(Registry));
			const auto Provider = Registry.FindProvider(ProviderId);
			ASSERT_TRUE(Provider);
			auto DeviceSupport = Registry.QueryProviderSupport(ProviderId, {mDevice});
			ASSERT_TRUE(DeviceSupport) << DeviceSupport.mStatus.mMessage.c_str();
			const auto ExpectedMode = mDevice->GetCudaCapabilities().mLaunchMode == EArdaCudaLaunchMode::D3D12CiG
			    ? EArdaNativeExecutionMode::Direct
			    : EArdaNativeExecutionMode::ContextSwitching;
			EXPECT_EQ(DeviceSupport.mValue.mMode, ExpectedMode);
			const auto& Formats = Provider->GetDesc().mSourceFormats;
			EXPECT_EQ(DeviceSupport.mValue.mbRuntimeCompilation,
			    eastl::find(Formats.begin(), Formats.end(), "cuda-cpp") != Formats.end());
			if ((bCudaCpp || bInvalidCudaCpp) && !DeviceSupport.mValue.mbRuntimeCompilation)
			{
				GTEST_SKIP() << "NVRTC is unavailable";
			}

			FArdaNativeOperandDesc Operand;
			Operand.mId = "test-native-cuda-fill";
			Operand.mResources = {{"Output", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Write}};
			Operand.mParameterSize = 16;
			UseArdaNativeCudaResources(Operand);
			constexpr char BrokenId[] = "test-native-cuda-broken-only";
			if (bInvalidCudaCpp)
			{
				auto Broken = MakeNativeCudaFill(true);
				Broken.mCudaCpp = "extern \"C\" __global__ void ArdaNativeFill(";
				auto BrokenSource = CreateArdaNativeCudaSource(eastl::move(Broken));
				ASSERT_TRUE(BrokenSource);
				Operand.mVariants.push_back({"broken-cuda-cpp", eastl::move(BrokenSource.mValue), {}});
				auto BrokenOnly = Operand;
				BrokenOnly.mId = BrokenId;
				ASSERT_TRUE(Registry.RegisterOperand(eastl::move(BrokenOnly)));
			}
			if (bCudaCpp)
			{
				auto Source = CreateArdaNativeCudaSource(MakeNativeCudaFill(true));
				ASSERT_TRUE(Source);
				AddArdaNativeCudaVariants(Operand, {"fill", eastl::move(Source.mValue), {}});
			}
			else
			{
				ASSERT_TRUE(LoadArdaNativeKernelLibrary(
				    std::filesystem::path(ARDA_NATIVE_TEST_KERNEL_DIR) / "arda-native-test.ardakernels"));
				const FArdaNativeKernelLayout Layout{16,
				    8,
				    {{0, 8, 8, EArdaNativeArgumentKind::Buffer}, {8, 4, 4, EArdaNativeArgumentKind::Value}}};
				auto CiG = MakeArdaPackagedNativeOperand(
				    {"arda-native-test", ArdaNativeCudaInGraphicsProviderId, "fill", "fill-v1"},
				    Layout,
				    eastl::move(Operand));
				ASSERT_TRUE(CiG);
				CiG.mValue.mVariants.back().mName = "fill.cig";
				auto Cuda =
				    MakeArdaPackagedNativeOperand({"arda-native-test", ArdaNativeCudaProviderId, "fill", "fill-v1"},
				        Layout,
				        eastl::move(CiG.mValue));
				ASSERT_TRUE(Cuda);
				Operand = eastl::move(Cuda.mValue);
			}
			for (auto& Variant : Operand.mVariants)
			{
				Variant.mNativeResources = Operand.mResources;
				Variant.mNativeResources.front().mCategory = ArdaNativeCudaBufferCategory;
				Variant.mGraphicsStates = {EArdaRHIResourceState::UnorderedAccess};
			}
			const auto Slot = Operand.mResources.front();
			const auto Id = Operand.mId;
			auto DirectOnly = Operand;
			DirectOnly.mId = "cuda-direct-only";
			UseArdaNativeDirectResources(DirectOnly);
			ASSERT_TRUE(Registry.RegisterOperand(eastl::move(DirectOnly)));
			auto Foreign = Operand;
			Foreign.mId = "foreign-ptx";
			Foreign.mVariants = {
			    {"foreign", eastl::make_shared<FArdaForeignPtxSource>(), {}, ArdaNativeCudaInGraphicsProviderId}};
			ASSERT_TRUE(
			    Registry.RegisterOperand(eastl::move(Foreign)) && Registry.RegisterOperand(eastl::move(Operand)));

			FArdaNativeComputeContext Context{mDevice,
			    EArdaRHIQueueType::Graphics,
			    EArdaNativeComputePreference::NativeOnly};
			Context.mRequiredProviderId = ArdaNativeCudaInGraphicsProviderId;
			const auto ForeignStatus = Registry.CheckSupport("foreign-ptx", Context);
			EXPECT_EQ(ForeignStatus.mCode, EArdaRHIResult::Unsupported);
			EXPECT_NE(ForeignStatus.mMessage.find(bCiG ? "source metadata" : "qualified CiG context"),
			    eastl::string::npos);
			if (!bCiG)
			{
				EXPECT_EQ(Registry.CheckSupport(Id.c_str(), Context).mCode, EArdaRHIResult::Unsupported);
				Context.mRequiredProviderId.clear();
			}
			ASSERT_TRUE(Registry.CheckSupport(Id.c_str(), Context));
			auto OtherQueue = Context;
			OtherQueue.mQueue = EArdaRHIQueueType::Copy;
			EXPECT_EQ(Registry.CheckSupport(Id.c_str(), OtherQueue).mCode, EArdaRHIResult::Unsupported);
			OtherQueue.mQueue = EArdaRHIQueueType::Compute;
			EXPECT_EQ(bool(Registry.CheckSupport(Id.c_str(), OtherQueue)),
			    mDevice->GetCudaCapabilities().mLaunchMode != EArdaCudaLaunchMode::D3D12CiG);

			FArdaRHIBufferDesc BufferDesc;
			BufferDesc.mByteSize = (2 * Count + 3) * sizeof(uint32_t);
			BufferDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource;
			auto GraphicsBuffer = mDevice->CreateBuffer(BufferDesc);
			ASSERT_TRUE(GraphicsBuffer);
			FArdaNativeInvocation Inv;
			Inv.mResources.push_back({GraphicsBuffer.mValue, {sizeof(uint32_t), Count * sizeof(uint32_t)}});
			Inv.mParameters.resize(16);
			Inv.mLaunch.mBlockSize[0] = Count;
			std::memcpy(Inv.mParameters.data() + 8, &Base, sizeof(Base));
			const auto Handoff = Provider->QueryHandoff(Context, Slot, Inv.mResources.front());
			ASSERT_TRUE(Handoff);
			EXPECT_EQ(Handoff.mValue.mKind, EArdaNativeHandoff::ConversionRequired);
			EXPECT_EQ(Registry.Prepare("cuda-direct-only", Context, Inv).mStatus.mCode, EArdaRHIResult::Unsupported);
			auto Staged = Registry.Prepare(Id.c_str(), Context, Inv);
			ASSERT_TRUE(Staged);

			Provider->ConfigureBuffer(BufferDesc);
			auto SharedBuffer = mDevice->CreateBuffer(BufferDesc);
			ASSERT_TRUE(SharedBuffer);
			Inv.mResources.front().mResource = SharedBuffer.mValue;
			if (bInvalidCudaCpp)
			{
				const auto Failed = Registry.Prepare(BrokenId, Context, Inv);
				ASSERT_EQ(Failed.mStatus.mCode, EArdaRHIResult::BackendFailure);
				EXPECT_NE(Failed.mStatus.mMessage.find("CUDA C++ compilation failed"), eastl::string::npos);
			}
			auto Plan = Registry.Prepare(Id.c_str(), Context, Inv);
			ASSERT_TRUE(Plan);
			ASSERT_EQ(Plan.mValue.GetRoute(), EArdaNativeComputeRoute::Native);
			EXPECT_STREQ(Plan.mValue.GetVariantName().c_str(), bCiG ? "fill.cig" : "fill");
			EXPECT_EQ(Plan.mValue.GetExecutionMode(), ExpectedMode);
			Inv.mResources.front().mBufferRange.mByteOffset = (Count + 2) * sizeof(uint32_t);
			std::memcpy(Inv.mParameters.data() + 8, &SecondBase, sizeof(SecondBase));
			auto Second = Registry.Prepare(Id.c_str(), Context, Inv);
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
		}
	};

	TEST_P(FArdaNativeCudaGpu, ExecutesImportedPtxAndCopiesTextureMipThroughPitchedBuffer)
	{
		RunFill(EArdaNativeCudaTestMode::Ptx);

		constexpr uint32_t Width = 13, Height = 3, Addend = 71;
		ASSERT_TRUE(LoadArdaNativeKernelLibrary(
		    std::filesystem::path(ARDA_NATIVE_TEST_KERNEL_DIR) / "arda-native-test.ardakernels"));
		FArdaNativeComputeRegistry Registry;
		ASSERT_TRUE(RegisterArdaCudaNativeComputeProvider(Registry));
		FArdaNativeOperand Operand;
		Operand.mId = "cuda-pitched-texture-test";
		Operand.mResources = {
		    {"Image", EArdaRHIResourceType::Texture, EArdaComputeAccess::ReadWrite, EArdaRHIFormat::R32UInt}};
		Operand.mParameterSize = 16;
		UseArdaNativeCudaResources(Operand);
		const FArdaNativeKernelLayout Layout{16,
		    8,
		    {{0, 8, 8, EArdaNativeArgumentKind::Buffer},
		        {8, 4, 4, EArdaNativeArgumentKind::Value},
		        {12, 4, 4, EArdaNativeArgumentKind::Value}}};
		auto Packaged = MakeArdaPackagedNativeOperand(
		    {"arda-native-test", ArdaNativeCudaProviderId, "texture-add", "texture-add-v1"},
		    Layout,
		    eastl::move(Operand));
		ASSERT_TRUE(Packaged);
		const auto Id = Packaged.mValue.mId;
		auto& Variant = Packaged.mValue.mVariants.front();
		Variant.mNativeResources = {{"Image",
		    EArdaRHIResourceType::Buffer,
		    EArdaComputeAccess::ReadWrite,
		    EArdaRHIFormat::Unknown,
		    ArdaNativeCudaBufferCategory}};
		Variant.mGraphicsStates = {EArdaRHIResourceState::UnorderedAccess};
		ASSERT_TRUE(Registry.RegisterOperand(eastl::move(Packaged.mValue)));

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
		auto Plan = Registry.Prepare(Id.c_str(), Context, Inv);
		ASSERT_TRUE(Plan);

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

	TEST_P(FArdaNativeCudaGpu, CompilesCudaCppAndFallsBackToPtxAfterNvrtcFailure)
	{
		RunFill(EArdaNativeCudaTestMode::CudaCpp);
		RunFill(EArdaNativeCudaTestMode::InvalidCudaCppWithPtxAlternative);
	}

	class FArdaNativeCudaInGraphicsGpu : public FArdaNativeCudaGpu
	{
	protected:
		EArdaCudaExecutionMode GetExecutionMode() const override
		{
			return EArdaCudaExecutionMode::GraphicsQueue;
		}
	};

	TEST_P(FArdaNativeCudaInGraphicsGpu, RecordsImportedPtxOnTheQualifiedGraphicsQueue)
	{
		RunFill(EArdaNativeCudaTestMode::Ptx);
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
		ASSERT_TRUE(LoadArdaNativeKernelLibrary(
		    std::filesystem::path(ARDA_NATIVE_TEST_KERNEL_DIR) / "arda-native-test.ardakernels"));
		FArdaNativeComputeRegistry Registry;
		ASSERT_TRUE(RegisterArdaNvapiNativeComputeProvider(Registry));
		const auto Provider = Registry.FindProvider(ArdaNativeNvapiProviderId);
		ASSERT_TRUE(Provider);
		FArdaNativeOperandDesc Operand;
		Operand.mId = "nvapi-lane-id";
		Operand.mResources = {{"Output", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Write}};
		Operand.mParameterSize = 4;
		UseArdaNativeNvapiResources(Operand);
		const FArdaNativeKernelLayout Layout{4, 4, {{0, 4, 4, EArdaNativeArgumentKind::Value}}};
		auto Packaged =
		    MakeArdaPackagedNativeOperand({"arda-native-test", ArdaNativeNvapiProviderId, "lane-id", "lane-id-v1"},
		        Layout,
		        eastl::move(Operand));
		ASSERT_TRUE(Packaged);
		Operand = eastl::move(Packaged.mValue);
		Operand.mVariants.front().mNativeResources = Operand.mResources;
		Operand.mVariants.front().mNativeResources.front().mCategory = ArdaNativeNvapiRawBufferCategory;
		Operand.mVariants.front().mGraphicsStates = {EArdaRHIResourceState::UnorderedAccess};
		ASSERT_TRUE(Registry.RegisterOperand(Operand));

		const FArdaNativeComputeContext Context{mDevice,
		    EArdaRHIQueueType::Graphics,
		    EArdaNativeComputePreference::NativeOnly};
		const auto Probe = Registry.QueryProviderSupport(ArdaNativeNvapiProviderId, Context);
		auto Large = Operand;
		Large.mParameterSize = 252;
		EXPECT_EQ(Provider->CheckSupport(Context, Large, *Source.mValue).mCode, EArdaRHIResult::Unsupported);
		const auto Supported = Registry.CheckSupport(Operand.mId.c_str(), Context);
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
		EXPECT_FALSE(Probe.mValue.mbRuntimeCompilation);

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
		EXPECT_EQ(Provider->QueryHandoff(Context, Operand.mResources.front(), Misaligned).mValue.mKind,
		    EArdaNativeHandoff::ConversionRequired);
		Inv.mParameters.resize(sizeof(Base));
		std::memcpy(Inv.mParameters.data(), &Base, sizeof(Base));
		SourceDesc.mRequiredOpcodes = {0xffffffffu};
		const auto UnknownOpcode = CreateArdaNativeNvapiSource(eastl::move(SourceDesc));
		ASSERT_TRUE(UnknownOpcode);
		Operand.mId = "unsupported-nvapi";
		Operand.mVariants.front().mSource = UnknownOpcode.mValue;
		Operand.mFallback.mPrepare = [](const FArdaNativeComputeContext&,
		                                 const FArdaNativeInvocation&) -> TArdaRHIResult<FArdaNativeWorkRef>
		{
			return {MakeArdaNativeWork(
			            [](IArdaRHICommandList&)
			            {
				            return FArdaRHIStatus{};
			            }),
			    {}};
		};
		ASSERT_TRUE(Registry.RegisterOperand(Operand));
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

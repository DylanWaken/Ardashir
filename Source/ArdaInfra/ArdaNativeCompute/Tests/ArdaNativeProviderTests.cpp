#include "ArdaBackend.h"
#include "ArdaTestBackend.h"
#include "CUDA/ArdaCudaExtensions.h"
#include "NativeCompute/ArdaNativeCompute.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"

#include <EASTL/algorithm.h>
#include <gtest/gtest.h>

#include <cstring>

namespace arda
{
	TEST(ArdaDynamicComputeExtensions, LoadsBuiltInRuntimeAndKernelExtensionDlls)
	{
		FArdaNativeCompute Compute;

		auto CudaExt = Compute.LoadRuntime(ARDA_CUDA_RUNTIME_EXTENSION_PATH);
		ASSERT_TRUE(CudaExt) << CudaExt.mStatus.mMessage.c_str();
		EXPECT_EQ(CudaExt.mValue, "arda.runtime.cuda");

		const auto Cuda = Compute.Runtimes().FindRuntime(ArdaComputeRuntimeCudaId);
		const auto CiG = Compute.Runtimes().FindRuntime(ArdaComputeRuntimeCudaInGraphicsId);
		ASSERT_TRUE(Cuda && CiG);
		EXPECT_EQ(Cuda->GetDesc().mGraphicsApis, (eastl::vector<eastl::string>{"*"}));
		EXPECT_EQ(CiG->GetDesc().mGraphicsApis, (eastl::vector<eastl::string>{"*"}));
		// No runtime CUDA C++ compilation format inside Ardashir.
		EXPECT_EQ(eastl::find(Cuda->GetDesc().mKernelFormats.begin(),
		              Cuda->GetDesc().mKernelFormats.end(),
		              "cuda-cpp"),
		    Cuda->GetDesc().mKernelFormats.end());

		for (const char* Id : {ArdaComputeRuntimeCudaId, ArdaComputeRuntimeCudaInGraphicsId})
		{
			const auto BufCat = Compute.Runtimes().FindResourceCategory(Id, ArdaComputeCategoryCudaBuffer);
			const auto SurfCat = Compute.Runtimes().FindResourceCategory(Id, ArdaComputeCategoryCudaSurface);
			ASSERT_TRUE(BufCat && SurfCat);
			EXPECT_EQ(BufCat.mValue.mType, EArdaRHIResourceType::Buffer);
			EXPECT_EQ(SurfCat.mValue.mType, EArdaRHIResourceType::Texture);
		}

		auto TransferExt = Compute.LoadKernel(ARDA_TRANSFER_KERNEL_EXTENSION_PATH);
		ASSERT_TRUE(TransferExt) << TransferExt.mStatus.mMessage.c_str();
		EXPECT_EQ(TransferExt.mValue, "arda.kernels.transfers");
		EXPECT_TRUE(Compute.Kernels().FindKernel("arda.transfer.fill.v1") != nullptr);
		EXPECT_TRUE(Compute.Kernels().FindKernel("arda.transfer.copy.v1") != nullptr);

#if defined(_WIN32)
		auto NvapiExt = Compute.LoadRuntime(ARDA_NVAPI_RUNTIME_EXTENSION_PATH);
		ASSERT_TRUE(NvapiExt) << NvapiExt.mStatus.mMessage.c_str();
		EXPECT_EQ(NvapiExt.mValue, "arda.runtime.nvapi");
		const auto Nvapi = Compute.Runtimes().FindRuntime(ArdaComputeRuntimeNvapiId);
		ASSERT_TRUE(Nvapi);
		EXPECT_EQ(Nvapi->GetDesc().mGraphicsApis, (eastl::vector<eastl::string>{"*"}));
		const auto NvapiBuf = Compute.Runtimes().FindResourceCategory(
		    ArdaComputeRuntimeNvapiId, ArdaComputeCategoryNvapiBuffer);
		const auto NvapiTex = Compute.Runtimes().FindResourceCategory(
		    ArdaComputeRuntimeNvapiId, ArdaComputeCategoryNvapiTexture);
		ASSERT_TRUE(NvapiBuf && NvapiTex);
		EXPECT_EQ(NvapiBuf.mValue.mType, EArdaRHIResourceType::Buffer);
		EXPECT_EQ(NvapiTex.mValue.mType, EArdaRHIResourceType::Texture);
#endif
	}

	class FArdaDynamicCudaGpu : public FArdaTestBackendFixture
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

		void RunDynamicCudaFill()
		{
			static constexpr uint32_t Count = 16;
			constexpr uint32_t Base = 78241, SecondBase = Base + 100, Guard = 0xdeadbeef;
			const bool bCiG = GetExecutionMode() == EArdaNativeInteropMode::InlineGraphics;
			const char* RuntimeId = bCiG ? ArdaComputeRuntimeCudaInGraphicsId : ArdaComputeRuntimeCudaId;

			FArdaNativeCompute Compute;
			ASSERT_TRUE(Compute.LoadRuntime(ARDA_CUDA_RUNTIME_EXTENSION_PATH));
			ASSERT_TRUE(Compute.LoadKernel(ARDA_TEST_KERNEL_EXTENSION_PATH));
			ASSERT_TRUE(Compute.RegisterOperandFromKernel("test.cuda.fill"));

			const auto Runtime = Compute.Runtimes().FindRuntime(RuntimeId);
			ASSERT_TRUE(Runtime);
			auto DeviceSupport = Compute.Runtimes().QueryRuntimeSupport(RuntimeId, FArdaComputeContext::ForDevice(mDevice));
			ASSERT_TRUE(DeviceSupport) << DeviceSupport.mStatus.mMessage.c_str();
			const auto ExpectedMode = GetArdaCudaCapabilities(*mDevice).mLaunchMode == EArdaCudaLaunchMode::D3D12CiG
			    ? EArdaComputeExecutionMode::Direct
			    : EArdaComputeExecutionMode::ContextSwitching;
			EXPECT_EQ(DeviceSupport.mValue.mMode, ExpectedMode);
			EXPECT_EQ(DeviceSupport.mValue.mComputeArch, GetArdaCudaCapabilities(*mDevice).mComputeCapability);

			constexpr char OpId[] = "test.cuda.fill";
			const auto Operand = Compute.FindOperand(OpId);
			ASSERT_TRUE(Operand);

			auto Context = FArdaComputeContext::ForDevice(mDevice)
			                   .WithPreference(EArdaComputePreference::NativeOnly)
			                   .RequireRuntime(ArdaComputeRuntimeCudaInGraphicsId);
			if (!bCiG)
			{
				EXPECT_EQ(Compute.CheckSupport(OpId, Context).mCode, EArdaRHIResult::Unsupported);
				Context.mRequiredRuntimeId.clear();
			}
			ASSERT_TRUE(Compute.CheckSupport(OpId, Context));
			EXPECT_EQ(Compute.CheckSupport(OpId, Context.OnQueue(EArdaRHIQueueType::Copy)).mCode,
			    EArdaRHIResult::Unsupported);
			EXPECT_EQ(bool(Compute.CheckSupport(OpId, Context.OnQueue(EArdaRHIQueueType::Compute))),
			    GetArdaCudaCapabilities(*mDevice).mLaunchMode != EArdaCudaLaunchMode::D3D12CiG);

			FArdaRHIBufferDesc BufferDesc;
			BufferDesc.mByteSize = (2 * Count + 3) * sizeof(uint32_t);
			BufferDesc.mUsage =
			    EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::Raw;
			auto GraphicsBuffer = mDevice->CreateBuffer(BufferDesc);
			ASSERT_TRUE(GraphicsBuffer);

			auto Inv = FArdaComputeInvocation::Create()
			               .BindBuffer(GraphicsBuffer.mValue, {sizeof(uint32_t), Count * sizeof(uint32_t)})
			               .SetBlock(Count);
			Inv.mParameters.assign(16, 0);
			std::memcpy(Inv.mParameters.data() + 8, &Base, sizeof(Base));

			const auto Handoff = Runtime->QueryHandoff(Context, Operand->mResources.front(), Inv.mResources.front());
			ASSERT_TRUE(Handoff);
			EXPECT_EQ(Handoff.mValue.mKind, EArdaComputeHandoff::ConversionRequired);
			auto Staged = Compute.Prepare(OpId, Context, Inv);
			ASSERT_TRUE(Staged) << Staged.mStatus.mMessage.c_str();

			Runtime->ConfigureBuffer(BufferDesc);
			auto SharedBuffer = mDevice->CreateBuffer(BufferDesc);
			ASSERT_TRUE(SharedBuffer);
			Inv.mResources.front().mResource = SharedBuffer.mValue;
			auto Plan = Compute.Prepare(OpId, Context, Inv);
			ASSERT_TRUE(Plan) << Plan.mStatus.mMessage.c_str();
			ASSERT_EQ(Plan.mValue.GetRoute(), EArdaComputeRoute::Native);
			EXPECT_EQ(Plan.mValue.GetRuntimeId(), RuntimeId);
			EXPECT_EQ(Plan.mValue.GetKernelId(), "test.cuda.fill");
			EXPECT_EQ(Plan.mValue.GetSelectedBinaryId(), "fill.ptx");
			EXPECT_EQ(Plan.mValue.GetExecutionMode(), ExpectedMode);

			Inv.mResources.front().mBufferRange.mByteOffset = (Count + 2) * sizeof(uint32_t);
			std::memcpy(Inv.mParameters.data() + 8, &SecondBase, sizeof(SecondBase));
			auto Second = Compute.Prepare(OpId, Context, Inv);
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

			FArdaComputeSession Session;
			const auto S1 = Session.Append(eastl::move(Staged.mValue), *Commands.mValue);
			ASSERT_TRUE(S1) << "Staged Append: " << S1.mMessage.c_str();
			const auto S2 = Session.Append(eastl::move(Plan.mValue), *Commands.mValue);
			ASSERT_TRUE(S2) << "Plan Append: " << S2.mMessage.c_str();
			const auto S3 = Session.Append(eastl::move(Second.mValue), *Commands.mValue);
			ASSERT_TRUE(S3) << "Second Append: " << S3.mMessage.c_str();
			const auto S4 = Session.Flush(*Commands.mValue);
			ASSERT_TRUE(S4) << "Session Flush: " << S4.mMessage.c_str();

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

#if defined(ARDA_TEST_KERNEL_HAS_SHADERS)
			// Verify the kernel-extension-packaged SPIR-V / DXIL compute shader fallback runs cleanly on graphics RHI.
			{
				FArdaRHIBufferDesc FallbackBufDesc;
				FallbackBufDesc.mByteSize = Count * sizeof(uint32_t);
				FallbackBufDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::Raw;
				auto FallbackBuf = mDevice->CreateBuffer(FallbackBufDesc);
				ASSERT_TRUE(FallbackBuf);
				auto FallbackInv = FArdaComputeInvocation::Create().BindBuffer(
				    FallbackBuf.mValue, {0, FallbackBufDesc.mByteSize});
				FallbackInv.mParameters.assign(16, 0);
				constexpr uint32_t FallbackBase = 9001;
				std::memcpy(FallbackInv.mParameters.data() + 8, &FallbackBase, sizeof(FallbackBase));
				const auto ShaderCtx = FArdaComputeContext::ForDevice(mDevice).WithPreference(
				    EArdaComputePreference::ShaderOnly);
				auto ShaderPlan = Compute.Prepare(OpId, ShaderCtx, FallbackInv);
				ASSERT_TRUE(ShaderPlan) << ShaderPlan.mStatus.mMessage.c_str();
				EXPECT_EQ(ShaderPlan.mValue.GetRoute(), EArdaComputeRoute::ComputeShader);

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

	TEST_P(FArdaDynamicCudaGpu, ExecutesDynamicCudaFillShaderFallbackPitchedTextureAndTransfers)
	{
		RunDynamicCudaFill();

		// Pitched Texture mip staging via dynamically loaded test.cuda.texture_add kernel extension.
		constexpr uint32_t Width = 13, Height = 3, Addend = 71;
		FArdaNativeCompute Compute;
		ASSERT_TRUE(Compute.LoadRuntime(ARDA_CUDA_RUNTIME_EXTENSION_PATH));
		ASSERT_TRUE(Compute.LoadKernel(ARDA_TEST_KERNEL_EXTENSION_PATH));
		ASSERT_TRUE(Compute.RegisterOperandFromKernel("test.cuda.texture_add"));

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

		auto Inv = FArdaComputeInvocation::Create()
		               .BindTexture(Texture.mValue, 1u)
		               .SetGrid(Height)
		               .SetBlock(Width);
		Inv.mParameters.assign(16, 0);
		std::memcpy(Inv.mParameters.data() + 8, &Pitch, sizeof(Pitch));
		std::memcpy(Inv.mParameters.data() + 12, &Addend, sizeof(Addend));

		const auto Context = FArdaComputeContext::ForDevice(mDevice).WithPreference(EArdaComputePreference::NativeOnly);
		auto Plan = Compute.Prepare("test.cuda.texture_add", Context, Inv);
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

		FArdaComputeSession Session;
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

		// Built-in dynamically loaded transfer kernels (arda.transfer.fill.v1 + arda.transfer.copy.v1).
		ASSERT_TRUE(Compute.LoadKernel(ARDA_TRANSFER_KERNEL_EXTENSION_PATH));
		ASSERT_TRUE(Compute.RegisterOperandFromKernel("arda.transfer.fill.v1"));
		ASSERT_TRUE(Compute.RegisterOperandFromKernel("arda.transfer.copy.v1"));
		FArdaRHIBufferDesc XferDesc;
		XferDesc.mByteSize = 64;
		XferDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		Compute.Runtimes().FindRuntime(ArdaComputeRuntimeCudaId)->ConfigureBuffer(XferDesc);
		auto BufA = mDevice->CreateBuffer(XferDesc);
		auto BufB = mDevice->CreateBuffer(XferDesc);
		ASSERT_TRUE(BufA && BufB);

		const uint64_t CountBytes = 64;
		const uint32_t Pattern = 0x12345678u;
		auto FillInv = FArdaComputeInvocation::Create().BindBuffer(BufA.mValue).SetGrid(1).SetBlock(64);
		FillInv.mParameters.assign(24, 0);
		std::memcpy(FillInv.mParameters.data() + 8, &CountBytes, sizeof(CountBytes));
		std::memcpy(FillInv.mParameters.data() + 16, &Pattern, sizeof(Pattern));

		auto CopyInv = FArdaComputeInvocation::Create()
		                   .BindBuffer(BufA.mValue)
		                   .BindBuffer(BufB.mValue)
		                   .SetGrid(1)
		                   .SetBlock(64);
		CopyInv.mParameters.assign(24, 0);
		std::memcpy(CopyInv.mParameters.data() + 16, &CountBytes, sizeof(CountBytes));

		auto XferCmds = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
		ASSERT_TRUE(XferCmds && XferCmds.mValue->Open());
		ASSERT_TRUE(Compute.Record("arda.transfer.fill.v1", *XferCmds.mValue, FillInv, EArdaComputePreference::NativeOnly));
		ASSERT_TRUE(Compute.Record("arda.transfer.copy.v1", *XferCmds.mValue, CopyInv, EArdaComputePreference::NativeOnly));
		eastl::vector<uint8_t> CopiedBytes;
		ASSERT_TRUE(XferCmds.mValue->CopyBufferDeviceToHost(*BufB.mValue, CopiedBytes) && XferCmds.mValue->Close());
		ASSERT_TRUE(mDevice->ExecuteCommandList(XferCmds.mValue) && mDevice->WaitForIdle());
		ASSERT_EQ(CopiedBytes.size(), 64u);
		for (uint32_t I = 0; I < 16; ++I)
		{
			uint32_t Word = 0;
			std::memcpy(&Word, CopiedBytes.data() + I * sizeof(Word), sizeof(Word));
			EXPECT_EQ(Word, Pattern);
		}
	}

	class FArdaDynamicCudaInGraphicsGpu : public FArdaDynamicCudaGpu
	{
	protected:
		EArdaNativeInteropMode GetExecutionMode() const override
		{
			return EArdaNativeInteropMode::InlineGraphics;
		}
	};

	TEST_P(FArdaDynamicCudaInGraphicsGpu, ExecutesInlineCudaInGraphics)
	{
		RunDynamicCudaFill();
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaDynamicCudaGpu);
	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaDynamicCudaInGraphicsGpu);

#if defined(_WIN32) && defined(ARDA_TEST_KERNEL_HAS_NVAPI_SHADER)
	class FArdaDynamicNvapiGpu : public FArdaTestBackendFixture
	{
	};

	TEST_P(FArdaDynamicNvapiGpu, QualifiesOpcodesAndExecutesVendorLaneIntrinsic)
	{
		FArdaNativeCompute Compute;
		ASSERT_TRUE(Compute.LoadRuntime(ARDA_NVAPI_RUNTIME_EXTENSION_PATH));
		ASSERT_TRUE(Compute.LoadKernel(ARDA_TEST_KERNEL_EXTENSION_PATH));
		ASSERT_TRUE(Compute.RegisterOperandFromKernel("test.nvapi.lane_id"));
		ASSERT_TRUE(Compute.RegisterOperandFromKernel("test.nvapi.bad_opcode"));
		ASSERT_TRUE(Compute.AttachOperandFallback("test.nvapi.bad_opcode",
		    {EArdaComputeRoute::ComputeShader,
		        [](const FArdaComputeContext&, const FArdaComputeInvocation&) -> TArdaRHIResult<FArdaComputeWorkRef>
		        {
			        return {MakeArdaComputeWork(
			                    [](IArdaRHICommandList&)
			                    {
				                    return FArdaRHIStatus{};
			                    }),
			            {}};
		        },
		        {},
		        "nvapi.bad.fallback"}));

		const auto Runtime = Compute.Runtimes().FindRuntime(ArdaComputeRuntimeNvapiId);
		ASSERT_TRUE(Runtime);

		const auto Context = FArdaComputeContext::ForDevice(mDevice).WithPreference(EArdaComputePreference::NativeOnly);
		const auto Probe = Compute.Runtimes().QueryRuntimeSupport(ArdaComputeRuntimeNvapiId, Context);

		// Oversized parameters exceed D3D12 64-DWORD root signature limit.
		auto LargeKernel = *Compute.Kernels().FindKernel("test.nvapi.lane_id");
		LargeKernel.mKernelId = "test.nvapi.lane_id.large_params";
		LargeKernel.mLayout.mParameterSize = 252;
		ASSERT_TRUE(Compute.Kernels().RegisterKernel(LargeKernel));
		auto LargeOp = FArdaComputeOperand::FromKernel(LargeKernel);
		const auto Supported = Compute.CheckSupport("test.nvapi.lane_id", Context);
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
		EXPECT_EQ(Probe.mValue.mMode, EArdaComputeExecutionMode::Direct);
		EXPECT_EQ(Compute.CheckSupport(LargeOp, Context).mCode, EArdaRHIResult::Unsupported);

		constexpr uint32_t Base = 4331, Guard = 93711, Count = 32;
		FArdaRHIBufferDesc Desc;
		Desc.mByteSize = (Count + 8) * sizeof(uint32_t);
		Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		auto Buffer = mDevice->CreateBuffer(Desc);
		ASSERT_TRUE(Buffer);

		auto Inv = FArdaComputeInvocation::Create()
		               .BindBuffer(Buffer.mValue, {16, Count * sizeof(uint32_t)})
		               .SetParameters(Base);
		auto Misaligned = Inv.mResources.front();
		Misaligned.mBufferRange.mByteOffset = 1;
		EXPECT_EQ(Runtime->QueryHandoff(Context, LargeOp.mResources.front(), Misaligned).mValue.mKind,
		    EArdaComputeHandoff::ConversionRequired);

		EXPECT_EQ(Compute.CheckSupport("test.nvapi.bad_opcode", Context).mCode, EArdaRHIResult::Unsupported);
		const auto Fallback = Compute.Prepare("test.nvapi.bad_opcode", mDevice, Inv);
		ASSERT_TRUE(Fallback);
		EXPECT_EQ(Fallback.mValue.GetRoute(), EArdaComputeRoute::ComputeShader);

		for (const auto Queue : {EArdaRHIQueueType::Graphics, EArdaRHIQueueType::Compute})
		{
			auto QueueContext = Context.OnQueue(Queue);
			auto Plan = Compute.Prepare("test.nvapi.lane_id", QueueContext, Inv);
			ASSERT_TRUE(Plan) << Plan.mStatus.mMessage.c_str();
			EXPECT_EQ(Plan.mValue.GetRoute(), EArdaComputeRoute::Native);
			EXPECT_EQ(Plan.mValue.GetExecutionMode(), EArdaComputeExecutionMode::Direct);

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
				uint32_t Word = 0;
				std::memcpy(&Word, Bytes.data() + Index * sizeof(Word), sizeof(Word));
				EXPECT_EQ(Word, Index < 4 || Index >= Count + 4 ? Guard : Base + Index - 4);
			}
		}
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaDynamicNvapiGpu);
#endif
}

/** Consolidated CUDA interop, PTX module, tensor-type precision, and CUDA Graph tests. */
#include "ArdaBackend.h"
#include "ArdaTestBackend.h"
#include "ArdaTestRhiHelpers.h"
#include "CUDA/ArdaCudaModule.h"
#include "CUDA/ArdaRHICuda.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"
#include "RHI/Resources/ArdaCudaTextureBuffer.h"

#include <gtest/gtest.h>
#include <cstring>
#include <vector>

namespace arda
{
	namespace
	{
		FArdaCudaCapabilities MakeCudaCaps(uint32_t Architecture)
		{
			FArdaCudaCapabilities Caps;
			Caps.mLaunchMode = EArdaCudaLaunchMode::ContextSwitch;
			Caps.mComputeCapability = Architecture;
			Caps.mMaxThreadsPerBlock = 1024;
			for (uint32_t Axis = 0; Axis < 3; ++Axis)
			{
				Caps.mMaxBlockSize[Axis] = 1024;
				Caps.mMaxGridSize[Axis] = 65535;
			}
			return Caps;
		}

		TArdaRHIResult<eastl::shared_ptr<const IArdaCudaKernelEntry>> MakeSingleBufferPtxKernel(const char* Source,
		    uint32_t Architecture,
		    const char* Identity)
		{
			FArdaCudaModuleDesc ModDesc;
			ModDesc.mFormat = EArdaCudaModuleFormat::Ptx;
			ModDesc.mBuild.mIdentity = Identity;
			ModDesc.mBuild.mArchitectures.push_back({Architecture, false});
			ModDesc.mImage.assign(Source, Source + std::strlen(Source));
			auto Mod = CreateArdaCudaModule(ModDesc);
			if (!Mod)
			{
				return {{}, Mod.mStatus};
			}
			FArdaCudaModuleKernelDesc KDesc;
			KDesc.mEntryPoint = "ArdaPrecision";
			KDesc.mParameterSize = 8;
			KDesc.mParameterAlignment = 8;
			KDesc.mArguments = {{0, 8, 8, EArdaCudaModuleArgumentKind::Buffer}};
			return CreateArdaCudaModuleKernel(Mod.mValue, KDesc);
		}

		FArdaCudaModuleDesc MakeImportedFillArtifact()
		{
			constexpr char Source[] = R"ptx(.version 8.0
.target sm_75
.address_size 64
.visible .entry ArdaImportedFill(.param .u64 output, .param .u32 count, .param .u64 base, .param .f32 bias)
{
 .reg .pred p;
 .reg .b32 i, n;
 .reg .b64 ptr, off, value, extra;
 .reg .f32 f;
 mov.u32 i, %tid.x;
 ld.param.u32 n, [count];
 setp.ge.u32 p, i, n;
 @p bra done;
 ld.param.u64 ptr, [output];
 ld.param.u64 value, [base];
 ld.param.f32 f, [bias];
 cvt.rzi.u64.f32 extra, f;
 add.u64 value, value, extra;
 cvt.u64.u32 off, i;
 add.u64 value, value, off;
 shl.b64 off, off, 3;
 add.u64 ptr, ptr, off;
 st.global.u64 [ptr], value;
done:
 ret;
}
)ptx";
			FArdaCudaModuleDesc Desc;
			Desc.mFormat = EArdaCudaModuleFormat::Ptx;
			Desc.mBuild.mIdentity = "ArdaImportedFill.ptx.v1";
			Desc.mBuild.mArchitectures.push_back({75, false});
			Desc.mImage.assign(Source, Source + sizeof(Source) - 1);
			return Desc;
		}

		FArdaCudaModuleKernelDesc MakeImportedFillSignature()
		{
			FArdaCudaModuleKernelDesc Desc;
			Desc.mEntryPoint = "ArdaImportedFill";
			Desc.mParameterSize = 32;
			Desc.mParameterAlignment = 8;
			Desc.mArguments = {{0, 8, 8, EArdaCudaModuleArgumentKind::Buffer},
			    {8, 4, 4, EArdaCudaModuleArgumentKind::Value},
			    {16, 8, 8, EArdaCudaModuleArgumentKind::Value},
			    {24, 4, 4, EArdaCudaModuleArgumentKind::Value}};
			return Desc;
		}

		struct FArdaCudaTestMode
		{
			const char* mBackend;
			EArdaNativeInteropMode mMode;
			const char* mLabel;
		};

		class FArdaCudaGpu : public ::testing::TestWithParam<FArdaCudaTestMode>
		{
		protected:
			void SetUp() override
			{
				const auto Mode = GetParam();
				auto Config = MakeArdaTestBackendConfiguration();
				Config.mBackendName = Mode.mBackend;
				Config.mNativeInteropMode = Mode.mMode;
				ASSERT_TRUE(ConfigureBackend(Config));
				if (!InitializeBackend())
				{
					GTEST_SKIP() << GetBackendError().c_str();
				}
				mDevice = GetDevice();
				ASSERT_TRUE(mDevice);
				if (const auto Caps = GetArdaCudaCapabilities(*mDevice); !Caps)
				{
					GTEST_SKIP() << Caps.mUnavailableReason.c_str();
				}
			}

			void TearDown() override
			{
				mDevice.Reset();
				ShutdownBackend();
				static_cast<void>(ConfigureBackend(MakeArdaTestBackendConfiguration()));
			}

			static FArdaRHIBufferDesc BufferDesc(uint64_t Bytes, bool bCudaInterop = true)
			{
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = Bytes;
				Desc.mUsage = EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess;
				Desc.mbExternalComputeInterop = bCudaInterop;
				return Desc;
			}

			static eastl::shared_ptr<const IArdaCudaKernelEntry> MakeAddKernel()
			{
				constexpr char Ptx[] = R"ptx(.version 8.0
.target sm_75
.address_size 64
.visible .entry ArdaAddBias(.param .u64 buf, .param .u32 count, .param .u32 bias)
{
 .reg .pred p;
 .reg .b32 i, n, v, b;
 .reg .b64 ptr, off;
 mov.u32 i, %tid.x;
 ld.param.u32 n, [count];
 setp.ge.u32 p, i, n;
 @p bra done;
 ld.param.u64 ptr, [buf];
 ld.param.u32 b, [bias];
 cvt.u64.u32 off, i;
 shl.b64 off, off, 2;
 add.u64 ptr, ptr, off;
 ld.global.u32 v, [ptr];
 add.u32 v, v, b;
 st.global.u32 [ptr], v;
done:
 ret;
}
)ptx";
				FArdaCudaModuleDesc ModDesc;
				ModDesc.mFormat = EArdaCudaModuleFormat::Ptx;
				ModDesc.mBuild.mIdentity = "ArdaAddBias.ptx.v2";
				ModDesc.mBuild.mArchitectures.push_back({75, false});
				ModDesc.mImage.assign(Ptx, Ptx + sizeof(Ptx) - 1);
				auto Mod = CreateArdaCudaModule(eastl::move(ModDesc));
				EXPECT_TRUE(Mod);
				FArdaCudaModuleKernelDesc KDesc;
				KDesc.mEntryPoint = "ArdaAddBias";
				KDesc.mParameterSize = 16;
				KDesc.mParameterAlignment = 8;
				KDesc.mArguments = {{0, 8, 8, EArdaCudaModuleArgumentKind::Buffer},
				    {8, 4, 4, EArdaCudaModuleArgumentKind::Value},
				    {12, 4, 4, EArdaCudaModuleArgumentKind::Value}};
				auto Entry = CreateArdaCudaModuleKernel(Mod.mValue, eastl::move(KDesc));
				EXPECT_TRUE(Entry);
				return Entry.mValue;
			}

			FArdaRHIDeviceRef mDevice;
		};

		class FArdaCudaModuleGpu : public FArdaTestBackendFixture
		{
		protected:
			void ConfigureTestBackend(FArdaBackendConfiguration& Config) override
			{
				Config.mNativeInteropMode = EArdaNativeInteropMode::ContextSwitch;
			}

			void SetUp() override
			{
				FArdaTestBackendFixture::SetUp();
				if (testing::Test::IsSkipped() || !mDevice)
				{
					return;
				}
				if (const auto Caps = GetArdaCudaCapabilities(*mDevice); !Caps)
				{
					GTEST_SKIP() << Caps.mUnavailableReason.c_str();
				}
			}
		};

		std::vector<FArdaCudaTestMode> MakeCudaModes()
		{
			std::vector<FArdaCudaTestMode> Modes;
#if defined(_WIN32) && defined(ARDA_TEST_NATIVE_D3D12)
			Modes.push_back({"native-d3d12", EArdaNativeInteropMode::ContextSwitch, "D3D12ContextSwitch"});
			Modes.push_back({"native-d3d12", EArdaNativeInteropMode::InlineGraphics, "D3D12CiG"});
#endif
#if defined(ARDA_TEST_NATIVE_VULKAN)
			Modes.push_back({"native-vulkan", EArdaNativeInteropMode::ContextSwitch, "VulkanContextSwitch"});
			Modes.push_back({"native-vulkan", EArdaNativeInteropMode::InlineGraphics, "VulkanCiG"});
#endif
			return Modes;
		}
	}

	// ================================
	// CPU CUDA Module & Tensor-Type Tests
	// ================================

	TEST(ArdaCudaModule, OwnershipValidationInterningAndVirtualArch)
	{
		// Ownership & malformed images
		auto Desc = MakeImportedFillArtifact();
		auto Mod = CreateArdaCudaModule(Desc);
		ASSERT_TRUE(Mod);
		EXPECT_EQ(Mod.mValue->GetDesc().mImage.back(), 0);
		Desc.mImage[0] = '!';
		EXPECT_EQ(Mod.mValue->GetDesc().mImage.front(), '.');
		Desc.mImage[4] = 0;
		EXPECT_FALSE(CreateArdaCudaModule(Desc));
		Desc = MakeImportedFillArtifact();
		Desc.mBuild.mArchitectures.clear();
		EXPECT_FALSE(CreateArdaCudaModule(Desc));
		Desc = MakeImportedFillArtifact();
		Desc.mFormat = EArdaCudaModuleFormat::Cubin;
		EXPECT_FALSE(CreateArdaCudaModule(Desc));

		// Interning & non-owning weak cache
		auto Same = CreateArdaCudaModule(MakeImportedFillArtifact());
		ASSERT_TRUE(Same);
		EXPECT_EQ(Mod.mValue.get(), Same.mValue.get());
		auto OtherCode = MakeImportedFillArtifact();
		OtherCode.mImage.push_back(' ');
		EXPECT_NE(Mod.mValue.get(), CreateArdaCudaModule(OtherCode).mValue.get());
		auto OtherBuild = MakeImportedFillArtifact();
		OtherBuild.mBuild.mbFastMath = true;
		auto Fast = CreateArdaCudaModule(OtherBuild);
		ASSERT_TRUE(Fast);
		EXPECT_NE(Mod.mValue.get(), Fast.mValue.get());
		eastl::weak_ptr<const FArdaCudaModule> Weak = Fast.mValue;
		Fast.mValue.reset();
		EXPECT_TRUE(Weak.expired());

		// Parameter validation, overlap, overflow & arch advancement
		auto Sig = MakeImportedFillSignature();
		auto Entry = CreateArdaCudaModuleKernel(Mod.mValue, Sig);
		ASSERT_TRUE(Entry);
		FArdaCudaKernel Kernel;
		Kernel.mEntry = Entry.mValue;
		Kernel.mParameters.resize(32);
		EXPECT_FALSE(ValidateArdaCudaModuleParameters(Sig, Kernel));
		Kernel.mPatches.push_back({0, 0, 8});
		EXPECT_TRUE(ValidateArdaCudaModuleParameters(Sig, Kernel));
		EXPECT_TRUE(ValidateArdaCudaKernels({Kernel}, 1, MakeCudaCaps(120)));
		EXPECT_FALSE(ValidateArdaCudaKernels({Kernel}, 1, MakeCudaCaps(70)));
		Kernel.mPatches.push_back({0, 16, 8});
		EXPECT_FALSE(ValidateArdaCudaModuleParameters(Sig, Kernel));

		Sig.mArguments[1].mOffset = 4;
		EXPECT_FALSE(CreateArdaCudaModuleKernel(Mod.mValue, Sig));
		Sig = MakeImportedFillSignature();
		Sig.mArguments.back().mSize = size_t(-1);
		EXPECT_FALSE(CreateArdaCudaModuleKernel(Mod.mValue, Sig));
		Sig = MakeImportedFillSignature();
		Sig.mArguments[0].mSize = 4;
		EXPECT_FALSE(CreateArdaCudaModuleKernel(Mod.mValue, Sig));
	}

	TEST(ArdaCudaTensorType, InstructionProfileBoundariesAndArtifacts)
	{
		struct FArdaExpectedPrecision
		{
			uint32_t mArch;
			bool mbHalfArith, mbHalfMatrix, mbBf16CvtFma, mbBf16AddMul;
		};

		constexpr FArdaExpectedPrecision Cases[] = {{50, false, false, false, false},
		    {53, true, false, false, false},
		    {61, true, false, false, false},
		    {70, true, true, false, false},
		    {75, true, true, false, false},
		    {80, true, true, true, false},
		    {89, true, true, true, false},
		    {90, true, true, true, true},
		    {120, true, true, true, true}};
		for (const auto& E : Cases)
		{
			const auto Caps = MakeCudaCaps(E.mArch);
			const auto Half = GetArdaCudaTensorTypeSupport(Caps, EArdaRHIDataType::Float16);
			EXPECT_TRUE(Half.mbStorage && Half.mbInstructionProfileKnown && Half.mbFloat32Conversion);
			EXPECT_EQ(Half.mbScalarAddMultiply, E.mbHalfArith);
			EXPECT_EQ(Half.mbScalarFma, E.mbHalfArith);
			EXPECT_EQ(Half.mbTensorCore, E.mbHalfMatrix);
			EXPECT_FALSE(Half.mbPackedInt8DotProduct);

			const auto Bf16 = GetArdaCudaTensorTypeSupport(Caps, EArdaRHIDataType::BFloat16);
			EXPECT_TRUE(Bf16.mbStorage && Bf16.mbInstructionProfileKnown);
			EXPECT_EQ(Bf16.mbFloat32Conversion, E.mbBf16CvtFma);
			EXPECT_EQ(Bf16.mbScalarFma, E.mbBf16CvtFma);
			EXPECT_EQ(Bf16.mbTensorCore, E.mbBf16CvtFma);
			EXPECT_EQ(Bf16.mbScalarAddMultiply, E.mbBf16AddMul);
		}

		for (const auto Dt : {EArdaRHIDataType::Float8E4M3FN, EArdaRHIDataType::Float8E5M2})
		{
			for (const auto Arch : {60u, 80u, 86u, 89u, 90u, 120u})
			{
				const auto S = GetArdaCudaTensorTypeSupport(MakeCudaCaps(Arch), Dt);
				EXPECT_TRUE(S.mbStorage && S.mbInstructionProfileKnown);
				EXPECT_EQ(S.mbFloat32Conversion, Arch >= 89);
				EXPECT_EQ(S.mbTensorCore, Arch >= 89);
				EXPECT_FALSE(S.mbScalarAddMultiply || S.mbScalarFma || S.mbPackedInt8DotProduct);
			}
		}

		for (const auto Dt : {EArdaRHIDataType::Int8, EArdaRHIDataType::UInt8})
		{
			for (const auto Arch : {50u, 60u, 61u, 70u, 72u, 75u, 80u, 89u, 120u})
			{
				const auto S = GetArdaCudaTensorTypeSupport(MakeCudaCaps(Arch), Dt);
				EXPECT_TRUE(S.mbStorage && S.mbInstructionProfileKnown && S.mbFloat32Conversion);
				EXPECT_EQ(S.mbPackedInt8DotProduct, Arch >= 61);
				EXPECT_EQ(S.mbTensorCore, Arch >= 72);
				EXPECT_FALSE(S.mbScalarAddMultiply || S.mbScalarFma);
			}
		}

		// Unknown profiles, disabled devices, and Float32 non-TF32 rule
		const auto CheckNoInstr = [](const FArdaCudaTensorTypeSupport& S)
		{
			EXPECT_FALSE(S.mbInstructionProfileKnown || S.mbFloat32Conversion || S.mbScalarAddMultiply ||
			    S.mbScalarFma || S.mbPackedInt8DotProduct || S.mbTensorCore);
		};
		auto Caps = MakeCudaCaps(120);
		for (const auto Dt : {EArdaRHIDataType::Float64, EArdaRHIDataType::Complex64})
		{
			const auto S = GetArdaCudaTensorTypeSupport(Caps, Dt);
			EXPECT_TRUE(S.mbStorage);
			CheckNoInstr(S);
		}
		CheckNoInstr(GetArdaCudaTensorTypeSupport(Caps, static_cast<EArdaRHIDataType>(65535)));
		Caps.mComputeCapability = 0;
		EXPECT_FALSE(GetArdaCudaTensorTypeSupport(Caps, EArdaRHIDataType::Float16).mbStorage);
		Caps = MakeCudaCaps(120);
		Caps.mLaunchMode = EArdaCudaLaunchMode::None;
		EXPECT_FALSE(GetArdaCudaTensorTypeSupport(Caps, EArdaRHIDataType::Float16).mbStorage);
		const auto F32 = GetArdaCudaTensorTypeSupport(MakeCudaCaps(120), EArdaRHIDataType::Float32);
		EXPECT_TRUE(F32.mbStorage && F32.mbInstructionProfileKnown && F32.mbScalarFma && !F32.mbTensorCore);

		// Native vs storage-only PTX artifacts
		constexpr char Bf16Ptx[] = R"ptx(.version 7.0
.target sm_80
.address_size 64
.visible .entry ArdaPrecision(.param .u64 output)
{ .reg .b64 ptr; .reg .b16 v; ld.param.u64 ptr, [output]; cvt.rn.bf16.f32 v, 0f3f800000; st.global.b16 [ptr], v; ret; }
)ptx";
		auto Bf16Entry = MakeSingleBufferPtxKernel(Bf16Ptx, 80, "precision-test-native-bfloat16");
		ASSERT_TRUE(Bf16Entry);
		FArdaCudaKernel K;
		K.mEntry = Bf16Entry.mValue;
		K.mParameters.resize(8);
		K.mPatches.push_back({0, 0, 8});
		EXPECT_FALSE(ValidateArdaCudaKernels({K}, 1, MakeCudaCaps(75)));
		EXPECT_TRUE(ValidateArdaCudaKernels({K}, 1, MakeCudaCaps(80)));

		constexpr char Fp8Ptx[] = R"ptx(.version 6.0
.target sm_60
.address_size 64
.visible .entry ArdaPrecision(.param .u64 output)
{ .reg .b64 ptr; .reg .b16 v; ld.param.u64 ptr, [output]; mov.b16 v, 0x38; st.global.u8 [ptr], v; ret; }
)ptx";
		auto Fp8Entry = MakeSingleBufferPtxKernel(Fp8Ptx, 60, "precision-test-float8-byte-store");
		ASSERT_TRUE(Fp8Entry);
		K.mEntry = Fp8Entry.mValue;
		EXPECT_TRUE(ValidateArdaCudaKernels({K}, 1, MakeCudaCaps(60)));
	}

	// ================================
	// GPU CUDA Interop & Graph Tests
	// ================================

	TEST_P(FArdaCudaGpu, RetainedGraphReplaysRebuildsAndRejectsInvalidBindings)
	{
		auto Entry = MakeAddKernel();
		ASSERT_TRUE(Entry);
		constexpr uint32_t Count = 4;
		auto BufA = mDevice->CreateBuffer(BufferDesc(Count * sizeof(uint32_t)));
		auto BufB = mDevice->CreateBuffer(BufferDesc(Count * sizeof(uint32_t)));
		auto NonShared = mDevice->CreateBuffer(BufferDesc(16, false));
		ASSERT_TRUE(BufA && BufB && NonShared);

		const uint32_t Zeros[Count]{};
		ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
		    [&](IArdaRHICommandList& Cmd)
		    {
			    ASSERT_TRUE(Cmd.WriteBuffer(*BufA.mValue, Zeros, sizeof(Zeros)));
			    ASSERT_TRUE(Cmd.WriteBuffer(*BufB.mValue, Zeros, sizeof(Zeros)));
		    }));

		auto Cache = eastl::make_shared<FArdaCudaGraphCache>(EArdaCudaGraphMode::Require, 2);
		const auto Run = [&](const FArdaRHIBufferRef& Buffer, uint32_t Bias) -> uint32_t
		{
			auto Batch = eastl::make_shared<FArdaCudaGraphBatch>();
			Batch->mCache = Cache;
			Batch->mResources.push_back(Buffer);
			FArdaCudaDispatch Dispatch;
			Dispatch.mBindings.push_back({Buffer, EArdaComputeAccess::ReadWrite});
			FArdaCudaKernel Kernel;
			Kernel.mEntry = Entry;
			Kernel.mBlockSize[0] = Count;
			Kernel.mParameters.resize(16, 0);
			std::memcpy(Kernel.mParameters.data() + 8, &Count, sizeof(Count));
			std::memcpy(Kernel.mParameters.data() + 12, &Bias, sizeof(Bias));
			Kernel.mPatches.push_back({0, 0, 8});
			Kernel.mGraphBatch = Batch;
			Dispatch.mKernels.push_back(eastl::move(Kernel));

			eastl::vector<uint8_t> Readback;
			EXPECT_TRUE(test_helpers::SubmitAndWait(*mDevice,
			    [&](IArdaRHICommandList& Cmd)
			    {
				    EXPECT_TRUE(DispatchArdaCudaSequence(Cmd, {Dispatch}));
				    EXPECT_TRUE(Cmd.CopyBufferDeviceToHost(*Buffer, Readback, 0, sizeof(uint32_t)));
			    }));
			uint32_t First = 0;
			if (Readback.size() >= sizeof(First))
			{
				std::memcpy(&First, Readback.data(), sizeof(First));
			}
			return First;
		};

		EXPECT_EQ(Run(BufA.mValue, 5), 5u);
		EXPECT_EQ(Cache->GetStats().mCaptureCount, 1u);
		EXPECT_EQ(Run(BufA.mValue, 5), 10u);
		EXPECT_EQ(Cache->GetStats().mCacheHitCount, 1u);
		EXPECT_GE(Cache->GetStats().mReplayCount, 1u);
		EXPECT_EQ(Run(BufA.mValue, 7), 17u);
		EXPECT_EQ(Cache->GetStats().mRebuildCount, 1u);
		EXPECT_EQ(Run(BufB.mValue, 3), 3u);
		EXPECT_EQ(Cache->GetStats().mEvictionCount, 1u);
		EXPECT_EQ(Cache->GetStats().mCachedVariantCount, 2u);

		// Reject non-shared resources & out-of-bounds ranges
		auto Cmd = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
		ASSERT_TRUE(Cmd && Cmd.mValue->Open());
		FArdaCudaDispatch Bad;
		Bad.mBindings.push_back({NonShared.mValue, EArdaComputeAccess::ReadWrite});
		FArdaCudaKernel K;
		K.mEntry = Entry;
		K.mParameters.resize(16, 0);
		K.mPatches.push_back({0, 0, 8});
		Bad.mKernels.push_back(K);
		EXPECT_EQ(DispatchArdaCuda(*Cmd.mValue, Bad).mCode, EArdaRHIResult::Unsupported);
		Bad.mBindings[0] = {BufA.mValue, EArdaComputeAccess::ReadWrite, {16, 4}, 0};
		EXPECT_EQ(DispatchArdaCuda(*Cmd.mValue, Bad).mCode, EArdaRHIResult::InvalidArgument);
	}

	TEST_P(FArdaCudaGpu, TextureBufferCopiesAcceptOffsetsAndMinimalFinalRow)
	{
		FArdaRHITextureDesc Desc;
		Desc.mWidth = 37;
		Desc.mHeight = 17;
		Desc.mFormat = EArdaRHIFormat::R32UInt;
		Desc.mUsage = EArdaRHITextureUsage::UnorderedAccess | EArdaRHITextureUsage::ShaderResource;
		auto Texture = mDevice->CreateTexture(Desc);
		ASSERT_TRUE(Texture);
		FArdaRHITextureSlice Crop;
		Crop.mX = 3;
		Crop.mY = 2;
		Crop.mWidth = 29;
		Crop.mHeight = 11;
		const FArdaRHITextureBufferLayout Layout{512, 256};
		const uint64_t ByteSize = Layout.mByteOffset + uint64_t(Crop.mHeight - 1) * Layout.mRowPitch + Crop.mWidth * 4;
		auto Source = mDevice->CreateBuffer(BufferDesc(ByteSize, false));
		auto Destination = mDevice->CreateBuffer(BufferDesc(ByteSize, false));
		ASSERT_TRUE(Source && Destination);

		constexpr uint32_t SrcGuard = 0xc001d00du, DstGuard = 0x7eca0001u;
		eastl::vector<uint32_t> SrcWords(static_cast<size_t>(ByteSize / 4), SrcGuard);
		eastl::vector<uint32_t> Expected(SrcWords.size(), DstGuard);
		for (uint32_t Y = 0; Y < Crop.mHeight; ++Y)
		{
			for (uint32_t X = 0; X < Crop.mWidth; ++X)
			{
				const size_t Idx = static_cast<size_t>((Layout.mByteOffset + uint64_t(Y) * Layout.mRowPitch) / 4 + X);
				SrcWords[Idx] = Expected[Idx] = Y * 1000 + X * 3 + 7;
			}
		}
		eastl::vector<uint32_t> InitDst(Expected.size(), DstGuard);
		eastl::vector<uint8_t> ResultBytes;
		ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
		    [&](IArdaRHICommandList& Cmd)
		    {
			    ASSERT_TRUE(Cmd.ClearTextureUInt(*Texture.mValue, {}, 13));
			    ASSERT_TRUE(Cmd.WriteBuffer(*Source.mValue, SrcWords.data(), ByteSize));
			    ASSERT_TRUE(Cmd.WriteBuffer(*Destination.mValue, InitDst.data(), ByteSize));
			    ASSERT_TRUE(Cmd.CopyBufferToTexture(*Texture.mValue, Crop, *Source.mValue, Layout));
			    ASSERT_TRUE(Cmd.CopyTextureToBuffer(*Destination.mValue, Layout, *Texture.mValue, Crop));
			    ASSERT_TRUE(Cmd.CopyBufferDeviceToHost(*Destination.mValue, ResultBytes));
		    }));
		ASSERT_EQ(ResultBytes.size(), ByteSize);
		for (size_t I = 0; I < Expected.size(); ++I)
		{
			uint32_t Word = 0;
			std::memcpy(&Word, ResultBytes.data() + I * 4, 4);
			EXPECT_EQ(Word, Expected[I]) << "word=" << I;
		}
	}

	TEST_P(FArdaCudaModuleGpu, ImportsMixedArgumentPtxRetainsReplayAndRejectsAbiMismatch)
	{
		constexpr uint32_t Count = 65;
		constexpr uint64_t Base = 0x100000007ull;
		const float Bias = 3.5f;
		FArdaRHIBufferDesc BufDesc;
		BufDesc.mByteSize = (Count + 4) * sizeof(uint64_t);
		BufDesc.mbExternalComputeInterop = true;
		BufDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource;
		auto Buffer = mDevice->CreateBuffer(BufDesc);
		auto Module = CreateArdaCudaModule(MakeImportedFillArtifact());
		ASSERT_TRUE(Buffer && Module);
		auto Entry = CreateArdaCudaModuleKernel(Module.mValue, MakeImportedFillSignature());
		ASSERT_TRUE(Entry);

		auto Batch = eastl::make_shared<FArdaCudaGraphBatch>();
		Batch->mCache = eastl::make_shared<FArdaCudaGraphCache>(EArdaCudaGraphMode::Require);
		Batch->mResources.push_back(Buffer.mValue);
		FArdaCudaDispatch Dispatch;
		Dispatch.mBindings.push_back({Buffer.mValue, EArdaComputeAccess::Write, {16, Count * 8}, 0});
		Dispatch.mKernels.resize(1);
		auto& Kernel = Dispatch.mKernels.front();
		Kernel.mEntry = Entry.mValue;
		Kernel.mParameters.resize(32, 0);
		std::memcpy(Kernel.mParameters.data() + 8, &Count, sizeof(Count));
		std::memcpy(Kernel.mParameters.data() + 16, &Base, sizeof(Base));
		std::memcpy(Kernel.mParameters.data() + 24, &Bias, sizeof(Bias));
		Kernel.mPatches.push_back({0, 0, 8});
		Kernel.mBlockSize[0] = 128;
		Kernel.mGraphBatch = Batch;
		Entry.mValue.reset();
		Module.mValue.reset();

		for (uint32_t Repeat = 0; Repeat < 2; ++Repeat)
		{
			eastl::vector<uint64_t> Guards(Count + 4, 0xdeadbeefdeadbeefull);
			eastl::vector<uint8_t> Bytes;
			ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
			    [&](IArdaRHICommandList& Cmd)
			    {
				    ASSERT_TRUE(Cmd.WriteBuffer(*Buffer.mValue, Guards.data(), Guards.size() * 8));
				    auto Status = DispatchArdaCuda(Cmd, Dispatch);
				    ASSERT_TRUE(Status) << Status.mMessage.c_str();
				    ASSERT_TRUE(Cmd.CopyBufferDeviceToHost(*Buffer.mValue, Bytes));
			    }));
			ASSERT_EQ(Bytes.size(), Guards.size() * 8);
			for (uint32_t I = 0; I < Count + 4; ++I)
			{
				uint64_t Actual = 0;
				std::memcpy(&Actual, Bytes.data() + I * 8, 8);
				EXPECT_EQ(Actual, I < 2 || I >= Count + 2 ? Guards[I] : Base + 3 + I - 2);
			}
			if (Repeat == 0)
			{
				auto OtherMod = CreateArdaCudaModule(MakeImportedFillArtifact());
				ASSERT_TRUE(OtherMod);
				eastl::vector<FArdaCudaDispatch> Evictions;
				for (uint32_t I = 0; I < 257; ++I)
				{
					auto OtherEntry = CreateArdaCudaModuleKernel(OtherMod.mValue, MakeImportedFillSignature());
					ASSERT_TRUE(OtherEntry);
					auto D = Dispatch;
					D.mKernels.front().mEntry = eastl::move(OtherEntry.mValue);
					D.mKernels.front().mGraphBatch.reset();
					Evictions.push_back(eastl::move(D));
				}
				ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
				    [&](IArdaRHICommandList& Cmd)
				    {
					    ASSERT_TRUE(DispatchArdaCudaSequence(Cmd, Evictions));
				    }));
			}
		}
		EXPECT_EQ(Batch->mCache->GetStats().mCaptureCount, 1u);
		EXPECT_EQ(Batch->mCache->GetStats().mCacheHitCount, 1u);

		// Reject ABI mismatch before enqueue
		auto BadMod = CreateArdaCudaModule(MakeImportedFillArtifact());
		ASSERT_TRUE(BadMod);
		auto BadSig = MakeImportedFillSignature();
		BadSig.mArguments[0].mKind = EArdaCudaModuleArgumentKind::Value;
		BadSig.mArguments[1].mSize = 8;
		auto BadEntry = CreateArdaCudaModuleKernel(BadMod.mValue, BadSig);
		ASSERT_TRUE(BadEntry);
		FArdaCudaDispatch BadDispatch;
		BadDispatch.mKernels.resize(1);
		BadDispatch.mKernels.front().mEntry = BadEntry.mValue;
		BadDispatch.mKernels.front().mParameters.resize(32);
		auto Cmd = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
		ASSERT_TRUE(Cmd && Cmd.mValue->Open());
		const auto Status = DispatchArdaCuda(*Cmd.mValue, BadDispatch);
		EXPECT_EQ(Status.mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_NE(Status.mMessage.find("ABI"), eastl::string::npos);
	}

	INSTANTIATE_TEST_SUITE_P(Backends,
	    FArdaCudaGpu,
	    ::testing::ValuesIn(MakeCudaModes()),
	    [](const auto& Info)
	    {
		    return Info.param.mLabel;
	    });
	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaCudaModuleGpu);
}

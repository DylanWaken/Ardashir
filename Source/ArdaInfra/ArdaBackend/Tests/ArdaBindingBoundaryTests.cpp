#include "ArdaTestBackend.h"
#include "ArdaTestRhiHelpers.h"
#include "CUDA/ArdaCudaModule.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"

#include <gtest/gtest.h>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace
{
	using namespace arda;
	using namespace arda::test_helpers;

	class FArdaBindingBoundaryDiagnostics final : public IArdaDiagnosticCallback
	{
	public:
		void Message(EArdaDiagnosticSeverity Severity, const char* Text) override
		{
			if (Severity >= EArdaDiagnosticSeverity::Warning)
			{
				++mWarnings;
				std::fprintf(stderr, "%s\n", Text ? Text : "");
			}
		}

		std::atomic<uint32_t> mWarnings{0};
	};

	class FArdaBindingBoundaryBase : public testing::Test
	{
	protected:
		virtual const char* GetBackendName() const = 0;

		virtual EArdaNativeInteropMode GetNativeInteropMode() const
		{
			return EArdaNativeInteropMode::Automatic;
		}

		void SetUp() override
		{
			ShutdownBackend();
			auto Config = MakeArdaTestBackendConfiguration();
			Config.mBackendName = GetBackendName();
			Config.mNativeInteropMode = GetNativeInteropMode();
			Config.mMessageCallback = &mDiagnostics;
			Config.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
			Config.mPipelineCacheDirectory.clear();
			ASSERT_TRUE(ConfigureBackend(Config));
			ARDA_REQUIRE_BACKEND() << GetBackendError().c_str();
			mDevice = GetDevice();
			ASSERT_TRUE(mDevice);
		}

		void TearDown() override
		{
			const bool bSkip = testing::Test::IsSkipped() && ArdaTestValidationEnabled &&
			    GetBackendInitializeResult() == EArdaInitializeResult::ValidationUnavailable;
			if (mDevice)
			{
				EXPECT_TRUE(mDevice->WaitForIdle());
			}
			mDevice = {};
			ShutdownBackend();
			if (!bSkip)
			{
				EXPECT_EQ(mDiagnostics.mWarnings.load(), 0u);
			}
			static_cast<void>(ConfigureBackend(MakeArdaTestBackendConfiguration()));
		}

		FArdaRHIBufferRef MakeBuffer(uint64_t ByteSize = 16)
		{
			auto Desc = MakeBufferDesc(ByteSize,
			    EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess,
			    sizeof(uint32_t));
			Desc.mInitialState = EArdaRHIResourceState::UnorderedAccess;
			return mDevice->CreateBuffer(Desc).mValue;
		}

		FArdaRHIShaderRef MakeComputeShader(const char* Artifact, const char* EntryPoint)
		{
			auto Shader = LoadShaderArtifact(*mDevice,
			    ARDA_BACKEND_TEST_SHADER_DIR,
			    GetBackendName(),
			    Artifact,
			    EntryPoint,
			    EArdaRHIShaderStage::Compute);
			EXPECT_TRUE(Shader) << Shader.mStatus.mMessage.c_str();
			return Shader.mValue;
		}

		FArdaBindingBoundaryDiagnostics mDiagnostics;
		FArdaRHIDeviceRef mDevice;
	};

	class FArdaBindingBoundaryTest : public FArdaBindingBoundaryBase, public testing::WithParamInterface<const char*>
	{
	protected:
		const char* GetBackendName() const override
		{
			return GetParam();
		}
	};

	TEST_P(FArdaBindingBoundaryTest, FixedAndBindlessDescriptorValidation)
	{
		auto Buffer = MakeBuffer();
		auto Sampler = mDevice->CreateSampler({});
		ASSERT_TRUE(Buffer && Sampler);
		auto UavLayout =
		    MakeSingleBindingLayout(*mDevice, EArdaRHIShaderStage::Compute, EArdaRHIBindingType::StructuredBufferUAV);
		ASSERT_TRUE(UavLayout);

		// Extra, duplicate, out-of-range, and wrong-kind fixed descriptors.
		FArdaRHIBindingItem Item{0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Buffer.Get()), {}};
		FArdaRHIBindingSetDesc Desc{UavLayout.mValue, {Item}};
		ASSERT_TRUE(mDevice->CreateBindingSet(Desc));
		for (uint32_t Slot : {0u, 1u, UINT32_MAX})
		{
			Desc.mItems = {Item, Item};
			Desc.mItems.back().mSlot = Slot;
			EXPECT_EQ(mDevice->CreateBindingSet(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		}
		Desc.mItems = {Item, Item};
		Desc.mItems.back().mArrayElement = UINT32_MAX;
		EXPECT_EQ(mDevice->CreateBindingSet(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		Desc.mItems = {{0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Sampler.mValue.Get()), {}}};
		EXPECT_EQ(mDevice->CreateBindingSet(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);

		// Invalid buffer/texture view ranges rejected without clamping.
		Desc.mItems = {Item};
		for (const FArdaRHIBufferRange Range : {FArdaRHIBufferRange{16, ArdaRHIWholeBuffer},
		         FArdaRHIBufferRange{0, 17},
		         FArdaRHIBufferRange{UINT64_MAX, 4},
		         FArdaRHIBufferRange{0, 0}})
		{
			Desc.mItems[0].mView.mBufferRange = Range;
			EXPECT_EQ(mDevice->CreateBindingSet(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		}
		auto Tex = mDevice->CreateTexture(
		    MakeTextureDesc(4, 4, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::ShaderResource));
		auto SrvLayout =
		    MakeSingleBindingLayout(*mDevice, EArdaRHIShaderStage::Compute, EArdaRHIBindingType::TextureSRV);
		ASSERT_TRUE(Tex && SrvLayout);
		Desc = {SrvLayout.mValue, {{0, 0, EArdaRHIBindingType::TextureSRV, FArdaRHIResourceRef(Tex.mValue.Get()), {}}}};
		for (const FArdaRHITextureSubresourceRange Range : {FArdaRHITextureSubresourceRange{1, 1},
		         FArdaRHITextureSubresourceRange{0, 2},
		         FArdaRHITextureSubresourceRange{0, 1, 0, 1, 1, 1},
		         FArdaRHITextureSubresourceRange{0, 1, 0, 1, 0, 0}})
		{
			Desc.mItems[0].mView.mTextureRange = Range;
			EXPECT_EQ(mDevice->CreateBindingSet(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		}

		// Texture views and bindings require matching declared usage.
		for (auto Usage :
		    {EArdaRHITextureUsage::None, EArdaRHITextureUsage::ShaderResource, EArdaRHITextureUsage::UnorderedAccess})
		{
			auto T = mDevice->CreateTexture(MakeTextureDesc(4, 4, EArdaRHIFormat::R32Float, Usage));
			ASSERT_TRUE(T);
			const FArdaRHIResourceRef Res(T.mValue.Get());
			EXPECT_EQ(bool(mDevice->CreateShaderResourceView(Res, {})),
			    HasAnyFlags(Usage, EArdaRHITextureUsage::ShaderResource));
			EXPECT_EQ(bool(mDevice->CreateUnorderedAccessView(Res, {})),
			    HasAnyFlags(Usage, EArdaRHITextureUsage::UnorderedAccess));
			for (auto Type : {EArdaRHIBindingType::TextureSRV, EArdaRHIBindingType::TextureUAV})
			{
				const auto Req = Type == EArdaRHIBindingType::TextureSRV ? EArdaRHITextureUsage::ShaderResource
				                                                         : EArdaRHITextureUsage::UnorderedAccess;
				auto L = MakeSingleBindingLayout(*mDevice, EArdaRHIShaderStage::Compute, Type);
				ASSERT_TRUE(L);
				EXPECT_EQ(bool(MakeSingleBindingSet(*mDevice, L.mValue, Type, T.mValue.Get())),
				    HasAnyFlags(Usage, Req));
			}
		}

		// Transactional bindless writes reject invalid ranges/kinds without mutating prior entries.
		FArdaRHIBindlessLayoutDesc BindDesc;
		BindDesc.mVisibility = EArdaRHIShaderStage::Compute;
		BindDesc.mMaxCapacity = 2;
		BindDesc.mRegisterSpaces = {{0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
		auto BindLayout = mDevice->CreateBindlessLayout(BindDesc);
		ASSERT_TRUE(BindLayout);
		auto Table = mDevice->CreateDescriptorTable(BindLayout.mValue);
		ASSERT_TRUE(Table && mDevice->WriteDescriptorTable(Table.mValue, Item));
		const auto Before = Table.mValue->GetDesc().mItems;
		Item.mView.mBufferRange = {16, 4};
		EXPECT_EQ(mDevice->WriteDescriptorTable(Table.mValue, Item).mCode, EArdaRHIResult::InvalidArgument);
		Item.mView = {};
		Item.mResource = FArdaRHIResourceRef(Sampler.mValue.Get());
		EXPECT_EQ(mDevice->WriteDescriptorTable(Table.mValue, Item).mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(Table.mValue->GetDesc().mItems[0].mResource, Before[0].mResource);
		EXPECT_EQ(Table.mValue->GetDesc().mItems[0].mView, Before[0].mView);
	}

	TEST_P(FArdaBindingBoundaryTest, TypedViewsOwnRangesAcrossFixedBindlessAndGpuDispatch)
	{
		auto Buffer = MakeBuffer(512);
		ASSERT_TRUE(Buffer);
		FArdaRHIViewDesc ViewDesc;
		ViewDesc.mBufferRange = {256, 16};
		auto SRV = mDevice->CreateShaderResourceView(FArdaRHIResourceRef(Buffer.Get()), ViewDesc);
		auto UAV = mDevice->CreateUnorderedAccessView(FArdaRHIResourceRef(Buffer.Get()), ViewDesc);
		ASSERT_TRUE(SRV && UAV);

		for (bool bWrite : {false, true})
		{
			const auto Type =
			    bWrite ? EArdaRHIBindingType::StructuredBufferUAV : EArdaRHIBindingType::StructuredBufferSRV;
			FArdaRHIBindingItem Item{5,
			    0,
			    Type,
			    bWrite ? FArdaRHIResourceRef(UAV.mValue.Get()) : FArdaRHIResourceRef(SRV.mValue.Get()),
			    {}};
			auto Layout = MakeSingleBindingLayout(*mDevice, EArdaRHIShaderStage::Compute, Type, 5, 3);
			ASSERT_TRUE(Layout);
			FArdaRHIBindingSetDesc Desc{Layout.mValue, {Item}};
			auto Set = mDevice->CreateBindingSet(Desc);
			ASSERT_TRUE(Set);
			EXPECT_EQ(Set.mValue->GetDesc().mItems[0].mView, ViewDesc);

			FArdaRHIBindlessLayoutDesc BindDesc;
			BindDesc.mVisibility = EArdaRHIShaderStage::Compute;
			BindDesc.mRegisterSpace = 3;
			BindDesc.mMaxCapacity = 2;
			BindDesc.mRegisterSpaces = {{5, 1, Type}};
			auto BindLayout = mDevice->CreateBindlessLayout(BindDesc);
			ASSERT_TRUE(BindLayout);
			auto Table = mDevice->CreateDescriptorTable(BindLayout.mValue);
			ASSERT_TRUE(Table && mDevice->WriteDescriptorTable(Table.mValue, Item));
			EXPECT_EQ(Table.mValue->GetDesc().mItems[0].mView, ViewDesc);

			// Conflicting inline range or opposite view type rejected on both boundaries.
			auto BadItem = Item;
			BadItem.mView.mBufferRange = {272, 16};
			Desc.mItems = {BadItem};
			EXPECT_EQ(mDevice->CreateBindingSet(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);
			EXPECT_EQ(mDevice->WriteDescriptorTable(Table.mValue, BadItem).mCode, EArdaRHIResult::InvalidArgument);
			BadItem = Item;
			BadItem.mResource = bWrite ? FArdaRHIResourceRef(SRV.mValue.Get()) : FArdaRHIResourceRef(UAV.mValue.Get());
			Desc.mItems = {BadItem};
			EXPECT_EQ(mDevice->CreateBindingSet(Desc).mStatus.mCode, EArdaRHIResult::InvalidArgument);
			EXPECT_EQ(mDevice->WriteDescriptorTable(Table.mValue, BadItem).mCode, EArdaRHIResult::InvalidArgument);
			ASSERT_TRUE(mDevice->ResizeDescriptorTable(Table.mValue, 2, true));
			EXPECT_EQ(Table.mValue->GetDesc().mItems[0].mView, ViewDesc);
		}

		// GPU write through typed UAV range writes only element 64 (byte offset 256).
		auto Shader = MakeComputeShader("ArdaShaderStructTest", "ShaderStructTestCS");
		ASSERT_TRUE(Shader);
		FArdaRHIViewDesc Narrow;
		Narrow.mBufferRange = {256, 4};
		auto NarrowUav = mDevice->CreateUnorderedAccessView(FArdaRHIResourceRef(Buffer.Get()), Narrow);
		ASSERT_TRUE(NarrowUav);
		FArdaRHIBindingItem Item{0,
		    0,
		    EArdaRHIBindingType::StructuredBufferUAV,
		    FArdaRHIResourceRef(NarrowUav.mValue.Get()),
		    {}};
		for (bool bBindless : {false, true})
		{
			FArdaRHIBindingLayoutRef Layout;
			FArdaRHIBindingSetRef Set;
			if (bBindless)
			{
				FArdaRHIBindlessLayoutDesc D;
				D.mVisibility = EArdaRHIShaderStage::Compute;
				D.mMaxCapacity = 1;
				D.mRegisterSpaces = {{0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
				Layout = mDevice->CreateBindlessLayout(D).mValue;
				auto Table = mDevice->CreateDescriptorTable(Layout);
				ASSERT_TRUE(Layout && Table && mDevice->WriteDescriptorTable(Table.mValue, Item));
				Set = Table.mValue;
			}
			else
			{
				Layout = MakeSingleBindingLayout(*mDevice,
				    EArdaRHIShaderStage::Compute,
				    EArdaRHIBindingType::StructuredBufferUAV)
				             .mValue;
				Set = MakeSingleBindingSet(*mDevice,
				    Layout,
				    EArdaRHIBindingType::StructuredBufferUAV,
				    NarrowUav.mValue.Get())
				          .mValue;
				ASSERT_TRUE(Layout && Set);
			}
			auto Pipe = MakeComputePipeline(*mDevice, Shader, {Layout});
			ASSERT_TRUE(Pipe);
			const uint32_t Zero[128] = {};
			ASSERT_TRUE(SubmitAndWait(*mDevice,
			    [&](IArdaRHICommandList& Cmd)
			    {
				    EXPECT_TRUE(Cmd.WriteBuffer(*Buffer, Zero, sizeof(Zero)));
				    EXPECT_TRUE(Cmd.SetBufferState(*Buffer, EArdaRHIResourceState::UnorderedAccess));
				    FArdaRHIComputeState State;
				    State.mPipeline = Pipe.mValue;
				    State.mBindings = {Set};
				    EXPECT_TRUE(Cmd.SetComputeState(State));
				    Cmd.Dispatch(1, 1, 1);
			    }));
			auto Out = ReadbackBuffer<uint32_t>(*mDevice, *Buffer, 128);
			ASSERT_TRUE(Out);
			for (uint32_t I = 0; I < 128; ++I)
			{
				EXPECT_EQ(Out.mValue[I], I == 64 ? 0xA2DAu : 0u) << I;
			}
		}
	}

	TEST_P(FArdaBindingBoundaryTest, InvalidPushConstantsFailCloseAndSubmissionUntilReset)
	{
		auto Shader = MakeComputeShader("ArdaShaderStructTest", "ShaderStructTestCS");
		auto Buffer = MakeBuffer();
		ASSERT_TRUE(Shader && Buffer);
		FArdaRHIBindingLayoutDesc LayoutDesc;
		LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
		LayoutDesc.mItems = {{0, 1, EArdaRHIBindingType::StructuredBufferUAV},
		    {0, sizeof(uint32_t), EArdaRHIBindingType::PushConstants}};
		auto Layout = mDevice->CreateBindingLayout(LayoutDesc);
		ASSERT_TRUE(Layout);
		auto Pipe = MakeComputePipeline(*mDevice, Shader, {Layout.mValue});
		auto Set =
		    MakeSingleBindingSet(*mDevice, Layout.mValue, EArdaRHIBindingType::StructuredBufferUAV, Buffer.Get());
		ASSERT_TRUE(Pipe && Set);
		FArdaRHIComputeState State;
		State.mPipeline = Pipe.mValue;
		State.mBindings = {Set.mValue};
		auto Cmd = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
		ASSERT_TRUE(Cmd && Cmd.mValue->Open());
		const uint32_t Value = 7;

		Cmd.mValue->SetPushConstants(&Value, sizeof(Value));
		EXPECT_EQ(Cmd.mValue->Close().mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(mDevice->ExecuteCommandList(Cmd.mValue).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		for (size_t Size : {size_t(0), size_t(3), size_t(8), SIZE_MAX})
		{
			ASSERT_TRUE(Cmd.mValue->Reset() && Cmd.mValue->SetComputeState(State));
			Cmd.mValue->SetPushConstants(&Value, Size);
			EXPECT_EQ(Cmd.mValue->Close().mCode, EArdaRHIResult::InvalidArgument);
			EXPECT_EQ(mDevice->ExecuteCommandList(Cmd.mValue).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		}
		ASSERT_TRUE(Cmd.mValue->Reset() && Cmd.mValue->SetComputeState(State));
		Cmd.mValue->SetPushConstants(nullptr, sizeof(Value));
		EXPECT_EQ(Cmd.mValue->Close().mCode, EArdaRHIResult::InvalidArgument);
		ASSERT_TRUE(Cmd.mValue->Reset() && Cmd.mValue->SetComputeState(State));
		Cmd.mValue->SetPushConstants(&Value, sizeof(Value));
		ASSERT_TRUE(Cmd.mValue->Close() && mDevice->ExecuteCommandList(Cmd.mValue));
	}

#if defined(ARDA_TEST_NATIVE_D3D12)
	class FArdaD3D12PushConstantBoundaryTest : public FArdaBindingBoundaryBase
	{
	protected:
		const char* GetBackendName() const override
		{
			return "native-d3d12";
		}
	};

	class FArdaD3D12CudaPushConstantBoundaryTest : public FArdaD3D12PushConstantBoundaryTest
	{
	protected:
		EArdaNativeInteropMode GetNativeInteropMode() const override
		{
			return EArdaNativeInteropMode::ContextSwitch;
		}
	};

	TEST_F(FArdaD3D12CudaPushConstantBoundaryTest, ReplayDropsConstantsOnlyWhenPipelineIdentityChanges)
	{
		const auto Cuda = GetArdaCudaCapabilities(*mDevice);
		if (!Cuda)
		{
			GTEST_SKIP() << Cuda.mUnavailableReason.c_str();
		}
		ASSERT_EQ(Cuda.mLaunchMode, EArdaCudaLaunchMode::ContextSwitch);
		constexpr char AddPtx[] = R"ptx(.version 8.0
.target sm_75
.address_size 64
.visible .entry ArdaAddBias(.param .u64 buf, .param .u32 bias)
{ .reg .b32 v, b; .reg .b64 p; ld.param.u64 p, [buf]; ld.param.u32 b, [bias]; ld.global.u32 v, [p]; add.u32 v, v, b; st.global.u32 [p], v; ret; }
)ptx";
		FArdaCudaModuleDesc ModDesc;
		ModDesc.mFormat = EArdaCudaModuleFormat::Ptx;
		ModDesc.mBuild.mIdentity = "ArdaAddBias.ptx.v1";
		ModDesc.mBuild.mArchitectures.push_back({75, false});
		ModDesc.mImage.assign(AddPtx, AddPtx + sizeof(AddPtx) - 1);
		auto Module = CreateArdaCudaModule(eastl::move(ModDesc));
		ASSERT_TRUE(Module);
		FArdaCudaModuleKernelDesc KDesc{"ArdaAddBias",
		    16,
		    8,
		    {{0, 8, 8, EArdaCudaModuleArgumentKind::Buffer}, {8, 4, 4, EArdaCudaModuleArgumentKind::Value}}};
		auto Entry = CreateArdaCudaModuleKernel(Module.mValue, eastl::move(KDesc));
		auto Shader = MakeComputeShader("ArdaPushConstantReplayTest", "PushConstantReplayCS");
		auto Output = MakeBuffer();
		ASSERT_TRUE(Entry && Shader && Output);

		FArdaRHIComputeState States[2];
		for (uint32_t I = 0; I < 2; ++I)
		{
			FArdaRHIBindingLayoutDesc D;
			D.mVisibility = EArdaRHIShaderStage::Compute;
			D.mItems = {{0, 2, EArdaRHIBindingType::StructuredBufferUAV},
			    {0, (2 - I) * uint32_t(sizeof(uint32_t)), EArdaRHIBindingType::PushConstants}};
			auto Layout = mDevice->CreateBindingLayout(D);
			ASSERT_TRUE(Layout);
			FArdaRHIBindingSetDesc SDesc{Layout.mValue,
			    {{0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Output.Get()), {}},
			        {0, 1, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Output.Get()), {}}}};
			auto Set = mDevice->CreateBindingSet(SDesc);
			auto Pipe = MakeComputePipeline(*mDevice, Shader, {Layout.mValue});
			ASSERT_TRUE(Set && Pipe);
			States[I].mPipeline = Pipe.mValue;
			States[I].mBindings = {Set.mValue};
		}

		auto CudaDesc = MakeBufferDesc(sizeof(uint32_t),
		    EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess);
		CudaDesc.mbExternalComputeInterop = true;
		auto CudaBuf = mDevice->CreateBuffer(CudaDesc);
		ASSERT_TRUE(CudaBuf);
		eastl::vector<FArdaCudaDispatch> Seq;
		for (uint32_t Bias : {3u, 5u})
		{
			FArdaCudaDispatch D;
			D.mBindings.push_back({CudaBuf.mValue, EArdaComputeAccess::ReadWrite});
			FArdaCudaKernel K;
			K.mEntry = Entry.mValue;
			K.mParameters.resize(16, 0);
			std::memcpy(K.mParameters.data() + 8, &Bias, sizeof(Bias));
			K.mPatches.push_back({0, 0, 8});
			D.mKernels.push_back(eastl::move(K));
			Seq.push_back(eastl::move(D));
		}
		const uint32_t Initial = 11, Previous[2] = {7, 19}, Value = 37;
		ASSERT_TRUE(SubmitAndWait(*mDevice,
		    [&](IArdaRHICommandList& Cmd)
		    {
			    EXPECT_TRUE(Cmd.WriteBuffer(*CudaBuf.mValue, &Initial, sizeof(Initial)));
			    EXPECT_TRUE(Cmd.SetComputeState(States[0]));
			    Cmd.SetPushConstants(Previous, sizeof(Previous));
			    EXPECT_TRUE(Cmd.SetComputeState(States[1]));
			    EXPECT_TRUE(DispatchArdaCudaSequence(Cmd, Seq));
			    Cmd.SetPushConstants(&Value, sizeof(Value));
			    Cmd.Dispatch(1, 1, 1);
			    EXPECT_TRUE(Cmd.SetComputeState(States[1]));
			    EXPECT_TRUE(DispatchArdaCudaSequence(Cmd, Seq));
			    Cmd.Dispatch(1, 1, 1);
		    }));
		auto OutVals = ReadbackBuffer<uint32_t>(*mDevice, *Output, 1);
		auto CudaVals = ReadbackBuffer<uint32_t>(*mDevice, *CudaBuf.mValue, 1);
		ASSERT_TRUE(OutVals && CudaVals);
		EXPECT_EQ(OutVals.mValue[0], Value);
		EXPECT_EQ(CudaVals.mValue[0], Initial + 2 * (3 + 5));
	}

	TEST_F(FArdaD3D12PushConstantBoundaryTest, BroadcastsEveryBlockAcrossDescriptorAndRegisterSpaceBoundaries)
	{
		auto Shader = MakeComputeShader("ArdaPushConstantBroadcastTest", "PushConstantBroadcastCS");
		ASSERT_TRUE(Shader);
		FArdaRHIBufferRef Outputs[] = {MakeBuffer(), MakeBuffer(), MakeBuffer()};
		ASSERT_TRUE(Outputs[0] && Outputs[1] && Outputs[2]);

		for (uint32_t Arrangement = 0; Arrangement < 4; ++Arrangement)
		{
			SCOPED_TRACE(Arrangement);
			FArdaRHIBindingLayoutDesc FirstDesc;
			FirstDesc.mVisibility = EArdaRHIShaderStage::Compute;
			FirstDesc.mItems = {{0, sizeof(uint32_t), EArdaRHIBindingType::PushConstants},
			    {1, sizeof(uint32_t), EArdaRHIBindingType::PushConstants}};
			if (Arrangement < 3)
			{
				FirstDesc.mItems.insert(FirstDesc.mItems.begin() + Arrangement,
				    {0, 2, EArdaRHIBindingType::StructuredBufferUAV});
			}
			auto FirstLayout = mDevice->CreateBindingLayout(FirstDesc);
			ASSERT_TRUE(FirstLayout);
			FArdaRHIBindingSetDesc FirstSetDesc{FirstLayout.mValue, {}};
			if (Arrangement < 3)
			{
				FirstSetDesc.mItems = {
				    {0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Outputs[0].Get()), {}},
				    {0, 1, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Outputs[1].Get()), {}}};
			}
			auto FirstSet = mDevice->CreateBindingSet(FirstSetDesc);
			ASSERT_TRUE(FirstSet);
			eastl::vector<FArdaRHIBindingLayoutRef> Layouts = {FirstLayout.mValue};
			eastl::vector<FArdaRHIBindingSetRef> Sets = {FirstSet.mValue};

			if (Arrangement == 3)
			{
				FArdaRHIBindingLayoutDesc ArrDesc;
				ArrDesc.mVisibility = EArdaRHIShaderStage::Compute;
				ArrDesc.mItems = {{0, 2, EArdaRHIBindingType::StructuredBufferUAV}};
				auto ArrLayout = mDevice->CreateBindingLayout(ArrDesc);
				ASSERT_TRUE(ArrLayout);
				FArdaRHIBindingSetDesc ArrSetDesc{ArrLayout.mValue,
				    {{0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Outputs[0].Get()), {}},
				        {0, 1, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Outputs[1].Get()), {}}}};
				auto ArrSet = mDevice->CreateBindingSet(ArrSetDesc);
				ASSERT_TRUE(ArrSet);
				Layouts.push_back(ArrLayout.mValue);
				Sets.push_back(ArrSet.mValue);
			}

			FArdaRHIBindingLayoutDesc LastDesc;
			LastDesc.mVisibility = EArdaRHIShaderStage::Compute;
			LastDesc.mRegisterSpace = 3;
			LastDesc.mItems = {{0, sizeof(uint32_t), EArdaRHIBindingType::PushConstants},
			    {0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
			auto LastLayout = mDevice->CreateBindingLayout(LastDesc);
			ASSERT_TRUE(LastLayout);
			auto LastSet = MakeSingleBindingSet(*mDevice,
			    LastLayout.mValue,
			    EArdaRHIBindingType::StructuredBufferUAV,
			    Outputs[2].Get());
			ASSERT_TRUE(LastSet);
			Layouts.push_back(LastLayout.mValue);
			Sets.push_back(LastSet.mValue);

			auto Pipe = MakeComputePipeline(*mDevice, Shader, Layouts);
			ASSERT_TRUE(Pipe);
			FArdaRHIComputeState State;
			State.mPipeline = Pipe.mValue;
			State.mBindings = Sets;
			auto Cmd = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
			ASSERT_TRUE(Cmd && Cmd.mValue->Open());
			for (uint32_t Iter = 0; Iter < 2; ++Iter)
			{
				if (Iter)
				{
					ASSERT_TRUE(Cmd.mValue->Reset());
				}
				for (const auto& Out : Outputs)
				{
					ASSERT_TRUE(Cmd.mValue->SetBufferState(*Out, EArdaRHIResourceState::UnorderedAccess));
				}
				ASSERT_TRUE(Cmd.mValue->SetComputeState(State));
				const uint32_t Value = 37 + Arrangement * 100 + Iter;
				Cmd.mValue->SetPushConstants(&Value, sizeof(Value));
				Cmd.mValue->Dispatch(1, 1, 1);
				eastl::vector<uint8_t> Readbacks[3];
				for (uint32_t I = 0; I < 3; ++I)
				{
					ASSERT_TRUE(Cmd.mValue->CopyBufferDeviceToHost(*Outputs[I], Readbacks[I], 0, sizeof(uint32_t)));
				}
				ASSERT_TRUE(Cmd.mValue->Close() && mDevice->ExecuteCommandList(Cmd.mValue));
				for (const auto& Rb : Readbacks)
				{
					ASSERT_EQ(Rb.size(), sizeof(uint32_t));
					uint32_t Actual = 0;
					std::memcpy(&Actual, Rb.data(), sizeof(Actual));
					EXPECT_EQ(Actual, Value);
				}
			}
		}
	}
#endif

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaBindingBoundaryTest);
}

#include "ArdaBackend.h"
#include "ArdaTestBackend.h"
#include "ArdaTestRhiHelpers.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"

#include <gtest/gtest.h>
#include <limits>

namespace
{
	using namespace arda;

	class FArdaCommandValidationTest : public FArdaTestBackendFixture
	{
	protected:
		void ConfigureTestBackend(FArdaBackendConfiguration& Config) override
		{
			Config.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
		}

		FArdaRHIShaderRef Shader(const char* Artifact, const char* Entry, EArdaRHIShaderStage Stage)
		{
			auto Res = test_helpers::LoadShaderArtifact(*mDevice,
			    ARDA_BACKEND_TEST_SHADER_DIR,
			    GetParam(),
			    Artifact,
			    Entry,
			    Stage);
			EXPECT_TRUE(Res) << Res.mStatus.mMessage.c_str();
			return Res.mValue;
		}

		FArdaRHIGraphicsState GraphicsState(bool bVertexInput = false)
		{
			FArdaRHIGraphicsPipelineDesc Pipe;
			Pipe.mVertexShader = Shader("ArdaRasterStageVS", "RasterStageVS", EArdaRHIShaderStage::Vertex);
			Pipe.mPixelShader = Shader("ArdaRasterStagePS", "RasterStagePS", EArdaRHIShaderStage::Pixel);
			Pipe.mColorFormats = {EArdaRHIFormat::RGBA8UNorm};
			Pipe.mDepthStencilState.mbDepthTest = Pipe.mDepthStencilState.mbDepthWrite = false;
			Pipe.mRasterState.mCullMode = EArdaRHICullMode::None;
			if (bVertexInput)
			{
				FArdaRHIVertexAttributeDesc Attr;
				Attr.mSemanticName = "POSITION";
				Attr.mFormat = EArdaRHIFormat::RGB32Float;
				Attr.mElementStride = 12;
				Pipe.mInputLayout = mDevice->CreateInputLayout({Attr}).mValue;
				EXPECT_TRUE(Pipe.mInputLayout);
			}
			auto CreatedPipe = mDevice->CreateGraphicsPipeline(Pipe);
			EXPECT_TRUE(CreatedPipe) << CreatedPipe.mStatus.mMessage.c_str();
			FArdaRHITextureDesc Target;
			Target.mWidth = Target.mHeight = 4;
			Target.mFormat = EArdaRHIFormat::RGBA8UNorm;
			Target.mUsage = EArdaRHITextureUsage::RenderTarget;
			Target.mInitialState = EArdaRHIResourceState::RenderTarget;
			auto Tex = mDevice->CreateTexture(Target);
			EXPECT_TRUE(Tex);
			auto FB = mDevice->CreateFramebuffer({{{Tex.mValue, {}}}, {}});
			EXPECT_TRUE(FB);
			FArdaRHIGraphicsState State;
			State.mPipeline = CreatedPipe.mValue;
			State.mFramebuffer = FB.mValue;
			State.mViewports = {{0, 4, 0, 4, 0, 1}};
			State.mScissors = {{0, 4, 0, 4}};
			return State;
		}

		FArdaRHIComputeState ComputeState()
		{
			FArdaRHIBindingLayoutDesc LayoutDesc;
			LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
			LayoutDesc.mItems = {{0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
			auto Layout = mDevice->CreateBindingLayout(LayoutDesc);
			EXPECT_TRUE(Layout);
			FArdaRHIComputePipelineDesc PipeDesc;
			PipeDesc.mComputeShader =
			    Shader("ArdaShaderStructTest", "ShaderStructTestCS", EArdaRHIShaderStage::Compute);
			PipeDesc.mBindingLayouts = {Layout.mValue};
			auto Pipe = mDevice->CreateComputePipeline(PipeDesc);
			EXPECT_TRUE(Pipe) << Pipe.mStatus.mMessage.c_str();
			FArdaRHIBufferDesc BufDesc;
			BufDesc.mByteSize = 16;
			BufDesc.mStructureStride = 4;
			BufDesc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess;
			auto Buf = mDevice->CreateBuffer(BufDesc);
			EXPECT_TRUE(Buf);
			FArdaRHIBindingSetDesc SetDesc;
			SetDesc.mLayout = Layout.mValue;
			SetDesc.mItems = {
			    {0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Buf.mValue.Get()), {}}};
			auto Set = mDevice->CreateBindingSet(SetDesc);
			EXPECT_TRUE(Set);
			return {Pipe.mValue, {Set.mValue}};
		}
	};

	TEST_P(FArdaCommandValidationTest, InvalidVoidCallsDispatchLimitsAndQueueMixing)
	{
		// Invalid void calls latch until Reset
		for (const auto Queue : {EArdaRHIQueueType::Graphics, EArdaRHIQueueType::Compute, EArdaRHIQueueType::Copy})
		{
			if (!mDevice->IsQueueSupported(Queue))
			{
				continue;
			}
			for (uint32_t Op = 0; Op < 3; ++Op)
			{
				auto Cmd = mDevice->CreateCommandList(Queue);
				ASSERT_TRUE(Cmd && Cmd.mValue->Open());
				if (Op == 0)
				{
					Cmd.mValue->Draw({3});
				}
				else if (Op == 1)
				{
					Cmd.mValue->DrawIndexed({3});
				}
				else
				{
					Cmd.mValue->Dispatch(1, 1, 1);
				}
				EXPECT_EQ(Cmd.mValue->Close().mCode, EArdaRHIResult::InvalidState);
				EXPECT_EQ(mDevice->ExecuteCommandList(Cmd.mValue).mStatus.mCode, EArdaRHIResult::InvalidState);
				ASSERT_TRUE(Cmd.mValue->Reset() && Cmd.mValue->Close());
				auto Sub = mDevice->ExecuteCommandList(Cmd.mValue);
				ASSERT_TRUE(Sub && mDevice->WaitForSubmission(Sub.mValue));
			}
		}

		// Zero-work dispatch, closed recording, and per-axis workgroup limits
		auto Compute = ComputeState();
		ASSERT_TRUE(Compute.mPipeline);
		auto Cmd = mDevice->CreateCommandList();
		ASSERT_TRUE(Cmd);
		EXPECT_EQ(Cmd.mValue->SetComputeState(Compute).mCode, EArdaRHIResult::InvalidState);
		ASSERT_TRUE(Cmd.mValue->Open() && Cmd.mValue->SetComputeState(Compute));
		Cmd.mValue->Dispatch(0, 1, 1);
		ASSERT_TRUE(Cmd.mValue->Close());
		auto Sub = mDevice->ExecuteCommandList(Cmd.mValue);
		ASSERT_TRUE(Sub && mDevice->WaitForSubmission(Sub.mValue));
		Cmd.mValue->Dispatch(1, 1, 1);
		EXPECT_EQ(mDevice->ExecuteCommandList(Cmd.mValue).mStatus.mCode, EArdaRHIResult::InvalidState);
		for (uint32_t Axis = 0; Axis < 3; ++Axis)
		{
			const uint32_t Limit = mDevice->GetLimits().mMaxComputeWorkGroupCount[Axis];
			ASSERT_GT(Limit, 0u);
			ASSERT_LT(Limit, UINT32_MAX);
			ASSERT_TRUE(Cmd.mValue->Reset() && Cmd.mValue->SetComputeState(Compute));
			uint32_t Groups[] = {1, 1, 1};
			Groups[Axis] = Limit;
			Groups[(Axis + 1) % 3] = 0;
			Cmd.mValue->Dispatch(Groups[0], Groups[1], Groups[2]);
			ASSERT_TRUE(Cmd.mValue->Close());
			ASSERT_TRUE(Cmd.mValue->Reset() && Cmd.mValue->SetComputeState(Compute));
			Groups[(Axis + 1) % 3] = 1;
			Groups[Axis] = Limit + 1;
			Cmd.mValue->Dispatch(Groups[0], Groups[1], Groups[2]);
			EXPECT_EQ(Cmd.mValue->Close().mCode, EArdaRHIResult::InvalidArgument);
		}

		// Pipeline kinds & queue classes cannot be mixed
		auto Graphics = GraphicsState();
		ASSERT_TRUE(Graphics.mPipeline);
		ASSERT_TRUE(Cmd.mValue->Reset() && Cmd.mValue->SetGraphicsState(Graphics));
		Cmd.mValue->Dispatch(1, 1, 1);
		EXPECT_EQ(Cmd.mValue->Close().mCode, EArdaRHIResult::InvalidState);
		ASSERT_TRUE(Cmd.mValue->Reset() && Cmd.mValue->SetComputeState(Compute));
		Cmd.mValue->Draw({3});
		EXPECT_EQ(Cmd.mValue->Close().mCode, EArdaRHIResult::InvalidState);
		for (const auto Queue : {EArdaRHIQueueType::Compute, EArdaRHIQueueType::Copy})
		{
			if (!mDevice->IsQueueSupported(Queue))
			{
				continue;
			}
			auto Other = mDevice->CreateCommandList(Queue);
			ASSERT_TRUE(Other && Other.mValue->Open());
			EXPECT_EQ(Other.mValue->SetGraphicsState(Graphics).mCode, EArdaRHIResult::InvalidState);
			if (Queue == EArdaRHIQueueType::Copy)
			{
				EXPECT_EQ(Other.mValue->SetComputeState(Compute).mCode, EArdaRHIResult::InvalidState);
			}
			ASSERT_TRUE(Other.mValue->Close());
		}
	}

	TEST_P(FArdaCommandValidationTest, BindingValidationAndPushOnlySetReuse)
	{
		auto State = ComputeState();
		ASSERT_TRUE(State.mPipeline);
		auto Cmd = mDevice->CreateCommandList();
		ASSERT_TRUE(Cmd && Cmd.mValue->Open() && Cmd.mValue->SetComputeState(State));
		auto Invalid = State;
		Invalid.mBindings.clear();
		EXPECT_EQ(Cmd.mValue->SetComputeState(Invalid).mCode, EArdaRHIResult::InvalidArgument);
		Invalid = State;
		Invalid.mBindings.push_back(State.mBindings.front());
		EXPECT_EQ(Cmd.mValue->SetComputeState(Invalid).mCode, EArdaRHIResult::InvalidArgument);
		Cmd.mValue->Dispatch(1, 1, 1);
		ASSERT_TRUE(Cmd.mValue->Close());
		auto Sub = mDevice->ExecuteCommandList(Cmd.mValue);
		ASSERT_TRUE(Sub && mDevice->WaitForSubmission(Sub.mValue));

		// Omitted push-only binding set is reused across 8200 binds without exhausting Vulkan pool
		FArdaRHIBindingLayoutDesc PushDesc;
		PushDesc.mVisibility = EArdaRHIShaderStage::Compute;
		PushDesc.mRegisterSpace = 1;
		PushDesc.mItems = {{0, 4, EArdaRHIBindingType::PushConstants}};
		auto PushLayout = mDevice->CreateBindingLayout(PushDesc);
		ASSERT_TRUE(PushLayout);
		auto PipeDesc = State.mPipeline->GetDesc();
		PipeDesc.mBindingLayouts.insert(PipeDesc.mBindingLayouts.begin(), PushLayout.mValue);
		auto Pipe = mDevice->CreateComputePipeline(PipeDesc);
		ASSERT_TRUE(Pipe);
		State.mPipeline = Pipe.mValue;

		ASSERT_TRUE(Cmd.mValue->Reset());
		const auto Base = mDevice->GetResourceLifetimeStats();
		ASSERT_TRUE(Cmd.mValue->SetComputeState(State));
		const auto First = mDevice->GetResourceLifetimeStats();
		EXPECT_EQ(First.GetLiveResourceCount(EArdaRHIResourceType::BindingSet),
		    Base.GetLiveResourceCount(EArdaRHIResourceType::BindingSet) + 1);
		for (uint32_t I = 0; I < 8200; ++I)
		{
			ASSERT_TRUE(Cmd.mValue->SetComputeState(State)) << "bind " << I;
		}
		const auto Repeated = mDevice->GetResourceLifetimeStats();
		EXPECT_EQ(Repeated.GetLiveResourceCount(EArdaRHIResourceType::BindingSet),
		    First.GetLiveResourceCount(EArdaRHIResourceType::BindingSet));
		EXPECT_EQ(Repeated.mDescriptorSets, First.mDescriptorSets);
		ASSERT_TRUE(Cmd.mValue->Close() && Cmd.mValue->Reset());
		const auto Reset = mDevice->GetResourceLifetimeStats();
		EXPECT_EQ(Reset.GetLiveResourceCount(EArdaRHIResourceType::BindingSet),
		    Base.GetLiveResourceCount(EArdaRHIResourceType::BindingSet));
		EXPECT_EQ(Reset.mDescriptorSets, Base.mDescriptorSets);
		ASSERT_TRUE(Cmd.mValue->Close());
	}

	TEST_P(FArdaCommandValidationTest, GraphicsTargetsViewportsVertexIndexRangesAndDiagnostics)
	{
		// Targets & viewports
		auto State = GraphicsState();
		ASSERT_TRUE(State.mPipeline);
		auto Cmd = mDevice->CreateCommandList();
		ASSERT_TRUE(Cmd && Cmd.mValue->Open());
		for (const float Bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -1.f})
		{
			auto Inv = State;
			Inv.mViewports[0].mMaxX = Bad;
			EXPECT_EQ(Cmd.mValue->SetGraphicsState(Inv).mCode, EArdaRHIResult::InvalidArgument);
		}
		auto Inv = State;
		Inv.mScissors[0].mMinX = -1;
		EXPECT_EQ(Cmd.mValue->SetGraphicsState(Inv).mCode, EArdaRHIResult::InvalidArgument);
		Inv = State;
		Inv.mViewports.push_back(State.mViewports[0]);
		EXPECT_EQ(Cmd.mValue->SetGraphicsState(Inv).mCode, EArdaRHIResult::InvalidArgument);
		auto PipeDesc = State.mPipeline->GetDesc();
		PipeDesc.mColorFormats = {EArdaRHIFormat::RGBA16Float};
		auto Pipe = mDevice->CreateGraphicsPipeline(PipeDesc);
		ASSERT_TRUE(Pipe);
		Inv = State;
		Inv.mPipeline = Pipe.mValue;
		EXPECT_EQ(Cmd.mValue->SetGraphicsState(Inv).mCode, EArdaRHIResult::InvalidArgument);
		if (mDevice->QueryFormatSupport(EArdaRHIFormat::RGBA8UNorm).mSampleCounts & 4u)
		{
			PipeDesc = State.mPipeline->GetDesc();
			PipeDesc.mSampleCount = 4;
			Pipe = mDevice->CreateGraphicsPipeline(PipeDesc);
			ASSERT_TRUE(Pipe);
			Inv.mPipeline = Pipe.mValue;
			EXPECT_EQ(Cmd.mValue->SetGraphicsState(Inv).mCode, EArdaRHIResult::InvalidArgument);
		}
		ASSERT_TRUE(Cmd.mValue->SetGraphicsState(State));
		Cmd.mValue->Draw({0});
		ASSERT_TRUE(Cmd.mValue->Close() && mDevice->ExecuteCommandList(Cmd.mValue));

		// Index bindings & draw ranges
		ASSERT_TRUE(Cmd.mValue->Reset() && Cmd.mValue->SetGraphicsState(State));
		Cmd.mValue->DrawIndexed({3});
		EXPECT_EQ(Cmd.mValue->Close().mCode, EArdaRHIResult::InvalidState);
		ASSERT_TRUE(Cmd.mValue->Reset());
		FArdaRHIBufferDesc IdxDesc;
		IdxDesc.mByteSize = 12;
		IdxDesc.mUsage = EArdaRHIBufferUsage::Index;
		auto Indices = mDevice->CreateBuffer(IdxDesc);
		ASSERT_TRUE(Indices);
		State.mIndexBuffer = Indices.mValue;
		State.mIndexFormat = EArdaRHIFormat::R32UInt;
		for (const uint32_t Off : {1u, 12u, UINT32_MAX})
		{
			State.mIndexOffset = Off;
			EXPECT_EQ(Cmd.mValue->SetGraphicsState(State).mCode, EArdaRHIResult::InvalidArgument);
		}
		State.mIndexOffset = 0;
		ASSERT_TRUE(Cmd.mValue->SetGraphicsState(State));
		Cmd.mValue->DrawIndexed({4});
		EXPECT_EQ(Cmd.mValue->Close().mCode, EArdaRHIResult::InvalidArgument);

		// Vertex bindings & draw ranges
		auto VState = GraphicsState(true);
		ASSERT_TRUE(VState.mPipeline && Cmd.mValue->Reset());
		EXPECT_EQ(Cmd.mValue->SetGraphicsState(VState).mCode, EArdaRHIResult::InvalidArgument);
		FArdaRHIBufferDesc VtxDesc;
		VtxDesc.mByteSize = 36;
		VtxDesc.mUsage = EArdaRHIBufferUsage::Vertex;
		auto Verts = mDevice->CreateBuffer(VtxDesc);
		ASSERT_TRUE(Verts);
		VState.mVertexBuffers = {{Verts.mValue, 0, 0}};
		auto Dup = VState;
		Dup.mVertexBuffers.push_back(VState.mVertexBuffers[0]);
		EXPECT_EQ(Cmd.mValue->SetGraphicsState(Dup).mCode, EArdaRHIResult::InvalidArgument);
		for (const uint32_t BadOff : {36u, 1u})
		{
			VState.mVertexBuffers[0].mOffset = BadOff;
			EXPECT_EQ(Cmd.mValue->SetGraphicsState(VState).mCode, EArdaRHIResult::InvalidArgument);
		}
		VState.mVertexBuffers[0].mOffset = 0;
		ASSERT_TRUE(Cmd.mValue->SetGraphicsState(VState));
		Cmd.mValue->Draw({4});
		EXPECT_EQ(Cmd.mValue->Close().mCode, EArdaRHIResult::InvalidArgument);

		// Owned bounded diagnostic snapshot + breadcrumb marker
		auto Snap = mDevice->CaptureDiagnosticSnapshot();
		ASSERT_TRUE(Snap);
		EXPECT_FALSE(Snap.mValue.mBackendName.empty() || Snap.mValue.mAdapterName.empty());
		EXPECT_LE(Snap.mValue.mBreadcrumbs.size(), ArdaRHIMaxDiagnosticEntries);
		EXPECT_LE(Snap.mValue.mFaults.size(), ArdaRHIMaxDiagnosticEntries);
		EXPECT_LE(Snap.mValue.mMessages.size(), ArdaRHIMaxDiagnosticEntries);
		ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
		    [](IArdaRHICommandList& C)
		    {
			    C.BeginMarker("audit snapshot marker");
			    C.EndMarker();
		    }));
		Snap = mDevice->CaptureDiagnosticSnapshot();
		ASSERT_TRUE(Snap);
		bool bFound = false;
		for (const auto& M : Snap.mValue.mBreadcrumbs)
		{
			bFound |= M.find("audit snapshot marker") != eastl::string::npos;
		}
		EXPECT_TRUE(bFound);
		Cmd.mValue.Reset();
		mDevice.Reset();
		ShutdownBackend();
		EXPECT_FALSE(Snap.mValue.mAdapterName.empty());
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(NativeProviders, FArdaCommandValidationTest);
}

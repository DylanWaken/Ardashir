#include "Nodes/ArdaPixelSortAuxiliaryNodes.h"
#include "ArdaPixelSortNodeInternal.h"

#include <cstring>

namespace arda
{
	ARDA_DEFINE_GRAPH_NODE(FArdaPixelSortUploadFrameNode, PixelSortUploadFrame);
	ARDA_DEFINE_GRAPH_NODE(FArdaPixelSortNoiseNode, PixelSortNoise);
	ARDA_DEFINE_GRAPH_NODE(FArdaPixelSortPresentNode, PixelSortPresent);
	ARDA_DEFINE_GRAPH_NODE(FArdaPixelSortReadbackNode, PixelSortReadback);

	class FArdaPixelSortNoiseShader final : public FArdaGlobalShader
	{
	public:
		using FArdaParameters = FArdaPixelSortNoiseShaderParameters;
		ARDA_DECLARE_GLOBAL_SHADER(FArdaPixelSortNoiseShader);
	};

	class FArdaPixelSortVertexShader final : public FArdaGlobalShader
	{
	public:
		ARDA_DECLARE_GLOBAL_SHADER(FArdaPixelSortVertexShader);
	};

	class FArdaPixelSortPixelShader final : public FArdaGlobalShader
	{
	public:
		using FArdaParameters = FArdaPixelSortPresentShaderParameters;
		ARDA_DECLARE_GLOBAL_SHADER(FArdaPixelSortPixelShader);
	};

	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaPixelSortNoiseShader,
	    GetPixelSortShaderSource(),
	    "PixelSortNoise",
	    "NoiseCS",
	    EArdaRHIShaderStage::Compute)
	ARDA_IMPLEMENT_GLOBAL_SHADER_WITHOUT_PARAMETERS(FArdaPixelSortVertexShader,
	    GetPixelSortShaderSource(),
	    "PixelSortVertex",
	    "PresentVS",
	    EArdaRHIShaderStage::Vertex)
	ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaPixelSortPixelShader,
	    GetPixelSortShaderSource(),
	    "PixelSortPixel",
	    "PresentPS",
	    EArdaRHIShaderStage::Pixel)

	struct FArdaPixelSortPipelineState
	{
		FArdaGlobalShaderMap mShaderMap;
		eastl::shared_ptr<const FArdaInductorPipelineConfiguration> mConfiguration;
	};

	struct FArdaPixelSortConstants
	{
		uint32_t mWidth;
		uint32_t mHeight;
		float mTime;
		uint32_t mOriginal;
	};

	static_assert(sizeof(FArdaPixelSortConstants) == 16);

	FArdaRHIStatus FArdaPixelSortUploadFrameNode::DeclareResources(FArdaDependencyResourceContext& C,
	    FArdaParameters& P)
	{
		FArdaRHIBufferDesc D;
		D.mByteSize = 256;
		D.mUsage = EArdaRHIBufferUsage::Constant;
		return C.Buffer(P.mConstants, "Constants", D);
	}

	FArdaDependencyNodeMetadata FArdaPixelSortUploadFrameNode::GetMetadata()
	{
		return {"example.pixel-sort.upload", 1};
	}

	eastl::string FArdaPixelSortUploadFrameNode::GetCanonicalKey(const FArdaParameters& P)
	{
		return FArdaDependencyKeyBuilder()
		    .Resource(P.mConstants)
		    .Value(reinterpret_cast<uintptr_t>(P.mInput.get()))
		    .Value(P.mWidth)
		    .Value(P.mHeight)
		    .Build();
	}

	FArdaRHIStatus FArdaPixelSortUploadFrameNode::Validate(const FArdaParameters& P)
	{
		if (!P.mInput)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "PixelSort frame upload requires dynamic upload inputs.");
		}
		return ValidatePixelSortExtent(P.mWidth, P.mHeight);
	}

	FArdaRHIStatus FArdaPixelSortUploadFrameNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		const FArdaPixelSortConstants Constants{P.mWidth, P.mHeight, P.mInput->mTime, P.mInput->mbOriginal ? 1u : 0u};
		return C.GetCommands().WriteBuffer(*C.GetBuffer(P.mConstants), &Constants, sizeof(Constants));
	}

	FArdaRHIStatus FArdaPixelSortNoiseNode::DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
	{
		FArdaRHITextureDesc D;
		D.mWidth = P.mWidth;
		D.mHeight = P.mHeight;
		D.mFormat = EArdaRHIFormat::RGBA8UInt;
		D.mbExternalComputeInterop = bool(CheckPixelSortNativeSupport(C.GetDevice()));
		D.mUsage = EArdaRHITextureUsage::UnorderedAccess | EArdaRHITextureUsage::ShaderResource;
		return C.Texture(P.mNoise, "Output", D);
	}

	FArdaDependencyNodeMetadata FArdaPixelSortNoiseNode::GetMetadata()
	{
		return {"example.pixel-sort.noise", 1};
	}

	FArdaRHIStatus FArdaPixelSortNoiseNode::Validate(const FArdaParameters& P)
	{
		return ValidatePixelSortExtent(P.mWidth, P.mHeight);
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaPixelSortPipelineState>> FArdaPixelSortNoiseNode::Prepare(
	    FArdaRHIDeviceRef Device)
	{
		if (!Device)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "This node requires an initialized device.")};
		}
		auto State = eastl::make_shared<FArdaPixelSortPipelineState>();
		if (!State->mShaderMap.Initialize(Device))
		{
			return {{}, PixelSortShaderError(State->mShaderMap)};
		}
		const auto* Shader = State->mShaderMap.Find(FArdaPixelSortNoiseShader::GetStaticType());
		if (!Shader)
		{
			return {{}, PixelSortShaderError(State->mShaderMap)};
		}
		auto Configuration = eastl::make_shared<FArdaInductorPipelineConfiguration>();
		Configuration->mKind = EArdaPipelineStateKind::Compute;
		Configuration->mCompute = FArdaComputePipelineStateInitializer::FromGlobalShader(*Shader, "PixelSort noise");
		State->mConfiguration = eastl::move(Configuration);
		return {eastl::move(State), {}};
	}

	FArdaDependencyNodeDesc FArdaPixelSortNoiseNode::Describe(const FArdaParameters&, const FArdaState& Prepared)
	{
		FArdaDependencyNodeDesc D;
		D.mPipelines = {{"default", 0, EArdaPipelineStateKind::Compute, {}, Prepared.mConfiguration}};
		return D;
	}

	FArdaRHIStatus FArdaPixelSortNoiseNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		if (auto S = C.SetComputeState(); !S)
		{
			return S;
		}
		C.GetCommands().Dispatch((P.mWidth + 7) / 8, (P.mHeight + 7) / 8);
		return {};
	}

	FArdaDependencyNodeMetadata FArdaPixelSortPresentNode::GetMetadata()
	{
		return {"example.pixel-sort.present", 1};
	}

	FArdaRHIStatus FArdaPixelSortPresentNode::Validate(const FArdaParameters& P)
	{
		return ValidatePixelSortExtent(P.mWidth, P.mHeight);
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaPixelSortPipelineState>> FArdaPixelSortPresentNode::Prepare(
	    FArdaRHIDeviceRef Device)
	{
		if (!Device)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "This node requires an initialized device.")};
		}
		auto State = eastl::make_shared<FArdaPixelSortPipelineState>();
		if (!State->mShaderMap.Initialize(Device))
		{
			return {{}, PixelSortShaderError(State->mShaderMap)};
		}
		const auto* Vertex = State->mShaderMap.Find(FArdaPixelSortVertexShader::GetStaticType());
		const auto* Pixel = State->mShaderMap.Find(FArdaPixelSortPixelShader::GetStaticType());
		if (!Vertex || !Pixel)
		{
			return {{}, PixelSortShaderError(State->mShaderMap)};
		}
		FArdaRHIGraphicsPipelineDesc FixedState;
		FixedState.mSampleCount = 0;
		FixedState.mDepthStencilState.mbDepthTest = false;
		FixedState.mDepthStencilState.mbDepthWrite = false;
		FixedState.mRasterState.mCullMode = EArdaRHICullMode::None;
		FixedState.mDebugName = "PixelSort presentation";
		auto Configuration = eastl::make_shared<FArdaInductorPipelineConfiguration>();
		Configuration->mKind = EArdaPipelineStateKind::Graphics;
		Configuration->mGraphics =
		    FArdaGraphicsPipelineStateInitializer::FromGlobalShaders(*Vertex, Pixel, {}, FixedState);
		State->mConfiguration = eastl::move(Configuration);
		return {eastl::move(State), {}};
	}

	FArdaDependencyNodeDesc FArdaPixelSortPresentNode::Describe(const FArdaParameters&, const FArdaState& Prepared)
	{
		FArdaDependencyNodeDesc D;
		D.mPipelines = {{"default", 0, EArdaPipelineStateKind::Graphics, {}, Prepared.mConfiguration}};
		return D;
	}

	FArdaRHIStatus FArdaPixelSortPresentNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		FArdaRHIGraphicsState State;
		State.mViewports = {{0.f, float(P.mWidth), 0.f, float(P.mHeight), 0.f, 1.f}};
		State.mScissors = {{0, int32_t(P.mWidth), 0, int32_t(P.mHeight)}};
		if (auto S = C.SetGraphicsState(State); !S)
		{
			return S;
		}
		C.GetCommands().Draw({3});
		return {};
	}

	std::vector<uint32_t> FArdaPixelSortReadbackNode::ReadPixels(FArdaRHIDeviceRef Device,
	    const FArdaPixelSortReadback& Readback)
	{
		if (!Device || !Readback.mStaging)
		{
			throw std::runtime_error("PixelSort readback has not been recorded.");
		}
		const auto& Desc = Readback.mStaging->GetDesc().mTexture;
		auto Mapped = TakeArdaExampleValue(Device->MapStagingTexture(Readback.mStaging, {}, EArdaRHICpuAccess::Read));
		std::vector<uint32_t> Pixels(size_t(Desc.mWidth) * Desc.mHeight);
		for (uint32_t Y = 0; Y < Desc.mHeight; ++Y)
		{
			std::memcpy(Pixels.data() + size_t(Y) * Desc.mWidth,
			    static_cast<const uint8_t*>(Mapped.mData) + Y * Mapped.mRowPitch,
			    Desc.mWidth * 4);
		}
		CheckArdaExampleStatus(Device->UnmapStagingTexture(Readback.mStaging));
		return Pixels;
	}

	FArdaDependencyNodeRequirements FArdaPixelSortReadbackNode::GetRequirements(const FArdaParameters&)
	{
		FArdaDependencyNodeRequirements R;
		R.mFeatures.Require("texture.staging");
		R.mFeatures.Require("texture.copy");
		return R;
	}

	FArdaDependencyNodeMetadata FArdaPixelSortReadbackNode::GetMetadata()
	{
		return {"example.pixel-sort.readback", 1};
	}

	eastl::string FArdaPixelSortReadbackNode::GetCanonicalKey(const FArdaParameters& P)
	{
		FArdaDependencyKeyBuilder Key;
		Key.Resource(P.mSource);
		Key.Value(reinterpret_cast<uintptr_t>(P.mDestination.get()));
		return Key.Build();
	}

	FArdaRHIStatus FArdaPixelSortReadbackNode::Validate(const FArdaParameters& P)
	{
		return P.mDestination
		    ? FArdaRHIStatus{}
		    : FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Readback requires a destination.");
	}

	FArdaDependencyNodeDesc FArdaPixelSortReadbackNode::Describe(const FArdaParameters&, const FArdaState&)
	{
		FArdaDependencyNodeDesc D;
		D.mbSideEffect = true;
		return D;
	}

	FArdaRHIStatus FArdaPixelSortReadbackNode::Record(FArdaDependencyExecutionContext& C,
	    const FArdaParameters& P,
	    const FArdaState&,
	    FArdaInstanceState&)
	{
		const auto Texture = C.GetTexture(P.mSource);
		FArdaRHIStagingTextureDesc D;
		D.mTexture = Texture->GetDesc();
		D.mTexture.mbExternalComputeInterop = false;
		D.mCpuAccess = EArdaRHICpuAccess::Read;
		auto Staging = C.GetDevice()->CreateStagingTexture(D);
		if (!Staging)
		{
			return Staging.mStatus;
		}
		P.mDestination->mStaging = eastl::move(Staging.mValue);
		return C.GetCommands().CopyTextureToStaging(*P.mDestination->mStaging, {}, *Texture, {});
	}
}

#include "ArdaTestValidation.h"
#include "ArdaBackend.h"
#include "RHI/Config/ArdaRHICapabilities.h"
#include "RHI/Providers/ArdaBackendProvider.h"
#include "RHI/Resources/ArdaRHIRef.h"
#include "RHI/Resources/ArdaRHIResource.h"

#include <gtest/gtest.h>
#include <atomic>

namespace
{
	using namespace arda;

	bool ConfigureLinkedBackend(FArdaBackendConfiguration& Configuration)
	{
		const auto Modules = EnumerateBackendModules();
		if (Modules.empty())
		{
			return false;
		}
		Configuration.mBackendName = Modules.front().mName;
		return ConfigureBackend(Configuration);
	}

	struct FArdaBackendShutdownGuard
	{
		~FArdaBackendShutdownGuard()
		{
			ShutdownBackend();
		}
	};

	class FArdaFakeResource final : public IArdaRHIResource
	{
	public:
		explicit FArdaFakeResource(std::atomic<int>& Destructions)
		    : mDestructions(Destructions)
		{
		}

		void AddRef() noexcept override
		{
			++mReferences;
		}

		void Release() noexcept override
		{
			if (--mReferences == 0)
			{
				delete this;
			}
		}

		EArdaRHIResourceType GetResourceType() const noexcept override
		{
			return EArdaRHIResourceType::Buffer;
		}

		const char* GetDebugName() const noexcept override
		{
			return "Fake";
		}

	private:
		~FArdaFakeResource() override
		{
			++mDestructions;
		}

		std::atomic<uint32_t> mReferences{0};
		std::atomic<int>& mDestructions;
	};
}

TEST(ArdaRHI, RefCountingBindingRetentionAndDescriptorHashing)
{
	std::atomic<int> Destructions{0};
	TArdaRHIRef<IArdaRHIResource> A(new FArdaFakeResource(Destructions));
	ASSERT_TRUE(A);
	{
		auto B = A;
		auto C = std::move(B);
		EXPECT_FALSE(B);
		EXPECT_EQ(C.Get(), A.Get());
		FArdaRHIBindingItem Item;
		Item.mResource = A;
		A.Reset();
		C.Reset();
		EXPECT_EQ(Destructions.load(), 0);
	}
	EXPECT_EQ(Destructions.load(), 1);

	// Descriptor equality, hash stability, debug-label invariance, and signed-zero equivalence.
	FArdaRHITextureDesc TexA;
	TexA.mWidth = 128;
	TexA.mHeight = 64;
	TexA.mFormat = EArdaRHIFormat::RGBA8UNorm;
	TexA.mDebugName = "Color";
	auto TexB = TexA;
	EXPECT_EQ(TexA, TexB);
	EXPECT_EQ(HashValue(TexA), HashValue(TexB));
	TexB.mMipLevels = 2;
	EXPECT_FALSE(TexA == TexB);
	EXPECT_NE(HashValue(TexA), HashValue(TexB));

	FArdaRHISamplerDesc SampA;
	SampA.mDebugName = "First";
	auto SampB = SampA;
	SampB.mDebugName = "Second";
	EXPECT_EQ(SampA, SampB);
	EXPECT_EQ(HashValue(SampA), HashValue(SampB));

	FArdaRHIBindingLayoutDesc LayA;
	LayA.mVisibility = EArdaRHIShaderStage::Pixel;
	LayA.mItems.push_back({0, 1, EArdaRHIBindingType::Sampler});
	auto LayB = LayA;
	LayB.mDebugName = "Label";
	EXPECT_EQ(LayA, LayB);
	EXPECT_EQ(HashValue(LayA), HashValue(LayB));
	EXPECT_TRUE(Validate(LayA));

	for (auto Ch : {&FArdaRHIColor::mR, &FArdaRHIColor::mG, &FArdaRHIColor::mB, &FArdaRHIColor::mA})
	{
		FArdaRHITextureDesc Pos;
		Pos.mClearValue.*Ch = 0.0f;
		auto Neg = Pos;
		Neg.mClearValue.*Ch = -0.0f;
		EXPECT_EQ(Pos, Neg);
		EXPECT_EQ(HashValue(Pos), HashValue(Neg));

		FArdaRHISamplerDesc SPos;
		SPos.mBorderColor.*Ch = 0.0f;
		auto SNeg = SPos;
		SNeg.mBorderColor.*Ch = -0.0f;
		EXPECT_EQ(SPos, SNeg);
		EXPECT_EQ(HashValue(SPos), HashValue(SNeg));
	}
	for (auto Field : {&FArdaRHISamplerDesc::mMaxAnisotropy, &FArdaRHISamplerDesc::mMipBias})
	{
		FArdaRHISamplerDesc SPos;
		SPos.*Field = 0.0f;
		auto SNeg = SPos;
		SNeg.*Field = -0.0f;
		EXPECT_EQ(SPos, SNeg);
		EXPECT_EQ(HashValue(SPos), HashValue(SNeg));
	}

	// Native import descriptors compare lifetime token identity.
	auto T0 = eastl::make_shared<int>(1), T1 = eastl::make_shared<int>(1);
	FArdaRHINativeTextureImportDesc ImpTex;
	ImpTex.mNativeObject = 77;
	ImpTex.mNativeType = EArdaRHINativeResourceType::D3D12Resource;
	ImpTex.mTexture.mFormat = EArdaRHIFormat::RGBA8UNorm;
	ImpTex.mLifetimeToken = T0;
	auto ImpTexOther = ImpTex;
	ImpTexOther.mLifetimeToken = T1;
	EXPECT_FALSE(ImpTex == ImpTexOther);

	FArdaRHINativeBufferImportDesc ImpBuf;
	ImpBuf.mNativeObject = 88;
	ImpBuf.mNativeType = EArdaRHINativeResourceType::D3D12Resource;
	ImpBuf.mBuffer.mByteSize = 64;
	ImpBuf.mLifetimeToken = T0;
	auto ImpBufOther = ImpBuf;
	ImpBufOther.mLifetimeToken = T1;
	EXPECT_FALSE(ImpBuf == ImpBufOther);
}

TEST(ArdaRHI, BufferDescriptorsInitialStatesAndAdmission)
{
	// AutoDeduction default requires explicit resolution.
	FArdaRHIBufferDesc Desc;
	Desc.mByteSize = 256;
	EXPECT_EQ(Desc.mUsage, EArdaRHIBufferUsage::AutoDeduction);
	EXPECT_EQ(Validate(Desc).mCode, EArdaRHIResult::InvalidArgument);
	Desc.mUsage |= EArdaRHIBufferUsage::ShaderResource;
	EXPECT_EQ(Validate(Desc).mCode, EArdaRHIResult::InvalidArgument);
	EXPECT_EQ(ValidateResourceCapabilities(Desc, {}, {}).mCode, EArdaRHIResult::InvalidArgument);
	Desc.mUsage = EArdaRHIBufferUsage::None;
	EXPECT_TRUE(Validate(Desc));

	// Structured strides, format domains, CPU access, and volatile versions.
	Desc.mByteSize = 68;
	Desc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::Raw;
	Desc.mStructureStride = 16;
	EXPECT_TRUE(Validate(Desc));
	for (uint32_t BadStride : {0u, 3u, 72u})
	{
		Desc.mStructureStride = BadStride;
		EXPECT_FALSE(Validate(Desc));
	}
	Desc.mStructureStride = 16;
	for (auto BadFmt : {EArdaRHIFormat::Count, EArdaRHIFormat::D32, EArdaRHIFormat::BC1UNorm})
	{
		Desc.mFormat = BadFmt;
		EXPECT_FALSE(Validate(Desc));
	}
	Desc.mFormat = EArdaRHIFormat::Unknown;
	Desc.mCpuAccess = static_cast<EArdaRHICpuAccess>(255);
	EXPECT_FALSE(Validate(Desc));
	Desc.mCpuAccess = EArdaRHICpuAccess::None;
	Desc.mUsage = static_cast<EArdaRHIBufferUsage>(1u << 14);
	EXPECT_FALSE(Validate(Desc));

	// CPU heap, initial state, and storage contracts.
	Desc = {};
	Desc.mByteSize = 256;
	Desc.mCpuAccess = EArdaRHICpuAccess::Write;
	Desc.mUsage = EArdaRHIBufferUsage::Vertex | EArdaRHIBufferUsage::AccelStructBuildInput;
	Desc.mInitialState = EArdaRHIResourceState::AccelStructBuildInput;
	EXPECT_TRUE(Validate(Desc));
	Desc.mUsage |= EArdaRHIBufferUsage::UnorderedAccess;
	EXPECT_FALSE(Validate(Desc));
	Desc.mUsage = EArdaRHIBufferUsage::None;
	Desc.mInitialState = EArdaRHIResourceState::CopySource;
	Desc.mbKeepInitialState = true;
	EXPECT_TRUE(Validate(Desc));
	Desc.mInitialState = EArdaRHIResourceState::CopyDest;
	EXPECT_FALSE(Validate(Desc));
	Desc.mCpuAccess = EArdaRHICpuAccess::Read;
	EXPECT_TRUE(Validate(Desc));
	Desc.mInitialState = EArdaRHIResourceState::CopySource;
	EXPECT_FALSE(Validate(Desc));
	Desc.mInitialState = EArdaRHIResourceState::Common;
	Desc.mUsage = EArdaRHIBufferUsage::Constant;
	EXPECT_FALSE(Validate(Desc));
	Desc.mUsage = EArdaRHIBufferUsage::None;
	Desc.mbTiled = true;
	EXPECT_FALSE(Validate(Desc));
	Desc.mCpuAccess = EArdaRHICpuAccess::None;
	EXPECT_TRUE(Validate(Desc));
	Desc.mbVirtual = true;
	EXPECT_FALSE(Validate(Desc));
	Desc.mbTiled = Desc.mbVirtual = false;
	Desc.mUsage = EArdaRHIBufferUsage::Constant | EArdaRHIBufferUsage::Volatile;
	EXPECT_FALSE(Validate(Desc));
	Desc.mMaxVersions = 3;
	EXPECT_TRUE(Validate(Desc));

	// Initial state compatibility with declared usage.
	Desc = {};
	Desc.mByteSize = 64;
	Desc.mUsage = EArdaRHIBufferUsage::None;
	for (auto OkState : {EArdaRHIResourceState::Unknown,
	         EArdaRHIResourceState::Common,
	         EArdaRHIResourceState::CopySource,
	         EArdaRHIResourceState::CopyDest})
	{
		Desc.mInitialState = OkState;
		EXPECT_TRUE(Validate(Desc));
	}
	for (auto BadState : {EArdaRHIResourceState::ShaderResource,
	         EArdaRHIResourceState::UnorderedAccess,
	         EArdaRHIResourceState::VertexBuffer,
	         EArdaRHIResourceState::IndexBuffer,
	         EArdaRHIResourceState::ConstantBuffer,
	         EArdaRHIResourceState::IndirectArgument,
	         EArdaRHIResourceState::RenderTarget})
	{
		Desc.mInitialState = BadState;
		EXPECT_FALSE(Validate(Desc));
	}
	Desc.mInitialState = EArdaRHIResourceState::VertexBuffer | EArdaRHIResourceState::ShaderResource;
	Desc.mUsage = EArdaRHIBufferUsage::Vertex | EArdaRHIBufferUsage::ShaderResource;
	EXPECT_TRUE(Validate(Desc));

	// Capability admission (size, format support, residency).
	FArdaRHICapabilities C;
	C.mLimits.mMaxBufferSize = 1024;
	C.mLimits.mMaxUniformBufferRange = C.mLimits.mMaxStorageBufferRange = 256;
	Desc = {};
	Desc.mByteSize = 1024;
	Desc.mUsage = EArdaRHIBufferUsage::Constant;
	EXPECT_TRUE(ValidateResourceCapabilities(Desc, C, {}));
	Desc.mByteSize = 1025;
	EXPECT_EQ(ValidateResourceCapabilities(Desc, C, {}).mCode, EArdaRHIResult::Unsupported);
	Desc.mByteSize = 1024;
	Desc.mUsage = EArdaRHIBufferUsage::ShaderResource;
	Desc.mFormat = EArdaRHIFormat::R32UInt;
	C.mbFormatSupportReported = true;
	FArdaRHIFormatSupport Fmt;
	EXPECT_FALSE(ValidateResourceCapabilities(Desc, C, Fmt));
	Fmt.mNativeFormat = 1;
	Fmt.mbBufferShaderResource = true;
	EXPECT_TRUE(ValidateResourceCapabilities(Desc, C, Fmt));
	Desc.mUsage |= EArdaRHIBufferUsage::UnorderedAccess;
	EXPECT_FALSE(ValidateResourceCapabilities(Desc, C, Fmt));
	Fmt.mbBufferStorage = true;
	EXPECT_TRUE(ValidateResourceCapabilities(Desc, C, Fmt));
	Desc.mUsage |= EArdaRHIBufferUsage::Structured;
	Desc.mStructureStride = 16;
	EXPECT_TRUE(ValidateResourceCapabilities(Desc, C, {}));

	FArdaRHIBufferDesc Tiled;
	Tiled.mUsage = EArdaRHIBufferUsage::None;
	Tiled.mByteSize = 256;
	Tiled.mbTiled = true;
	EXPECT_FALSE(ValidateResourceCapabilities(Tiled, C, {}));
	C.mResidency.mbReservedBuffers = true;
	EXPECT_TRUE(ValidateResourceCapabilities(Tiled, C, {}));
}

TEST(ArdaRHI, TextureDescriptorsFormatsCopiesAndAdmission)
{
	FArdaRHITextureDesc Auto;
	Auto.mFormat = EArdaRHIFormat::RGBA8UNorm;
	EXPECT_EQ(Auto.mUsage, EArdaRHITextureUsage::AutoDeduction);
	EXPECT_EQ(Validate(Auto).mCode, EArdaRHIResult::InvalidArgument);

	FArdaRHITextureDesc Base;
	Base.mUsage = EArdaRHITextureUsage::ShaderResource;
	Base.mWidth = 16;
	Base.mHeight = 8;
	Base.mFormat = EArdaRHIFormat::RGBA8UNorm;
	ASSERT_TRUE(Validate(Base));
	const auto Reject = [&Base](auto Change)
	{
		auto D = Base;
		Change(D);
		EXPECT_EQ(Validate(D).mCode, EArdaRHIResult::InvalidArgument);
	};
	Reject(
	    [](auto& D)
	    {
		    D.mDimension = static_cast<EArdaRHITextureDimension>(255);
	    });
	Reject(
	    [](auto& D)
	    {
		    D.mFormat = EArdaRHIFormat::Count;
	    });
	Reject(
	    [](auto& D)
	    {
		    D.mUsage = static_cast<EArdaRHITextureUsage>(1u << 14);
	    });
	Reject(
	    [](auto& D)
	    {
		    D.mInitialState = EArdaRHIResourceState::VertexBuffer;
	    });
	Reject(
	    [](auto& D)
	    {
		    D.mWidth = 0;
	    });
	Reject(
	    [](auto& D)
	    {
		    D.mDepth = 2;
	    });
	Reject(
	    [](auto& D)
	    {
		    D.mArraySize = 2;
	    });
	Reject(
	    [](auto& D)
	    {
		    D.mDimension = EArdaRHITextureDimension::Texture1D;
	    });
	Reject(
	    [](auto& D)
	    {
		    D.mbVirtual = D.mbTiled = true;
	    });

	// Arrays, 3D, mips, cubes, MSAA, format usage, and initial states.
	Base.mDimension = EArdaRHITextureDimension::Texture2DArray;
	Base.mArraySize = 3;
	EXPECT_TRUE(Validate(Base));
	Base.mDimension = EArdaRHITextureDimension::Texture3D;
	Base.mArraySize = 1;
	Base.mDepth = 3;
	EXPECT_TRUE(Validate(Base));
	Base.mArraySize = 2;
	EXPECT_FALSE(Validate(Base));

	FArdaRHITextureDesc D;
	D.mUsage = EArdaRHITextureUsage::ShaderResource;
	D.mFormat = EArdaRHIFormat::RGBA8UNorm;
	D.mWidth = 9;
	D.mHeight = 5;
	D.mMipLevels = 4;
	EXPECT_TRUE(Validate(D));
	D.mMipLevels = 5;
	EXPECT_FALSE(Validate(D));
	D.mWidth = UINT32_MAX;
	D.mMipLevels = 32;
	EXPECT_TRUE(Validate(D));
	D.mMipLevels = 33;
	EXPECT_FALSE(Validate(D));

	D.mDimension = EArdaRHITextureDimension::TextureCube;
	D.mWidth = D.mHeight = 8;
	D.mMipLevels = 4;
	D.mArraySize = 6;
	EXPECT_TRUE(Validate(D));
	D.mWidth = 7;
	EXPECT_FALSE(Validate(D));
	D.mWidth = 8;
	D.mArraySize = 12;
	EXPECT_FALSE(Validate(D));
	D.mDimension = EArdaRHITextureDimension::TextureCubeArray;
	EXPECT_TRUE(Validate(D));
	D.mArraySize = 7;
	EXPECT_FALSE(Validate(D));

	D = {};
	D.mUsage = EArdaRHITextureUsage::ShaderResource;
	D.mWidth = D.mHeight = 8;
	D.mFormat = EArdaRHIFormat::RGBA8UNorm;
	D.mSampleCount = 4;
	EXPECT_TRUE(Validate(D));
	D.mDimension = EArdaRHITextureDimension::Texture2DMS;
	EXPECT_TRUE(Validate(D));
	for (uint32_t BadS : {1u, 3u})
	{
		D.mSampleCount = BadS;
		EXPECT_FALSE(Validate(D));
	}
	D.mSampleCount = 4;
	D.mMipLevels = 2;
	EXPECT_FALSE(Validate(D));
	D.mMipLevels = 1;
	D.mDimension = EArdaRHITextureDimension::Texture2D;
	D.mFormat = EArdaRHIFormat::BC1UNorm;
	EXPECT_FALSE(Validate(D));

	// Depth/color/BC format-usage compatibility & initial states.
	D = {};
	D.mFormat = EArdaRHIFormat::D24S8;
	D.mUsage = EArdaRHITextureUsage::DepthStencil | EArdaRHITextureUsage::ShaderResource;
	EXPECT_TRUE(Validate(D));
	D.mUsage |= EArdaRHITextureUsage::RenderTarget;
	EXPECT_FALSE(Validate(D));
	D.mFormat = EArdaRHIFormat::BC1UNorm;
	D.mUsage = EArdaRHITextureUsage::ShaderResource;
	EXPECT_TRUE(Validate(D));
	D.mUsage |= EArdaRHITextureUsage::RenderTarget;
	EXPECT_FALSE(Validate(D));
	D.mFormat = EArdaRHIFormat::RGBA8UNorm;
	D.mUsage = EArdaRHITextureUsage::None;
	D.mInitialState = EArdaRHIResourceState::CopyDest;
	EXPECT_TRUE(Validate(D));
	for (auto Bad : {EArdaRHIResourceState::ShaderResource,
	         EArdaRHIResourceState::UnorderedAccess,
	         EArdaRHIResourceState::RenderTarget,
	         EArdaRHIResourceState::DepthRead,
	         EArdaRHIResourceState::DepthWrite})
	{
		D.mInitialState = Bad;
		EXPECT_FALSE(Validate(D));
	}

	// Copy & resolve region validation.
	FArdaRHITextureDesc Src;
	Src.mUsage = EArdaRHITextureUsage::ShaderResource;
	Src.mWidth = 16;
	Src.mHeight = 8;
	Src.mMipLevels = 2;
	Src.mFormat = EArdaRHIFormat::RGBA8UNorm;
	auto Dst = Src;
	FArdaRHITextureSlice SSlice, DSlice;
	SSlice.mMipLevel = DSlice.mMipLevel = 1;
	SSlice.mX = 2;
	DSlice.mX = 1;
	FArdaRHITextureCopyExtent Ext;
	EXPECT_TRUE(ResolveArdaRHITextureCopyExtent(Dst, DSlice, Src, SSlice, Ext));
	EXPECT_EQ(Ext.mWidth, 6u);
	EXPECT_EQ(Ext.mHeight, 4u);
	DSlice.mX = 3;
	EXPECT_FALSE(ResolveArdaRHITextureCopyExtent(Dst, DSlice, Src, SSlice, Ext));
	Src.mFormat = Dst.mFormat = EArdaRHIFormat::BC1UNorm;
	SSlice = DSlice = {};
	SSlice.mX = 1;
	EXPECT_FALSE(ResolveArdaRHITextureCopyExtent(Dst, DSlice, Src, SSlice, Ext));
	SSlice.mX = DSlice.mX = SSlice.mWidth = 4;
	EXPECT_TRUE(ResolveArdaRHITextureCopyExtent(Dst, DSlice, Src, SSlice, Ext));
	Src.mFormat = Dst.mFormat = EArdaRHIFormat::RGBA8UNorm;
	Src.mSampleCount = 4;
	Dst.mSampleCount = 1;
	SSlice = DSlice = {};
	EXPECT_TRUE(ValidateArdaRHITextureResolve(Dst, DSlice, Src, SSlice, Ext));
	SSlice.mX = 1;
	EXPECT_FALSE(ValidateArdaRHITextureResolve(Dst, DSlice, Src, SSlice, Ext));

	// Capability admission (limits, formats, residency).
	FArdaRHICapabilities C;
	C.mLimits.mMaxTexture2D = 8;
	C.mLimits.mMaxTexture3D = 4;
	C.mLimits.mMaxTextureArrayLayers = 6;
	FArdaRHITextureDesc Ad;
	Ad.mUsage = EArdaRHITextureUsage::ShaderResource;
	Ad.mWidth = Ad.mHeight = 8;
	Ad.mFormat = EArdaRHIFormat::RGBA8UNorm;
	EXPECT_TRUE(ValidateResourceCapabilities(Ad, C, {}));
	Ad.mWidth = 9;
	EXPECT_EQ(ValidateResourceCapabilities(Ad, C, {}).mCode, EArdaRHIResult::Unsupported);
	Ad.mWidth = 8;
	Ad.mDimension = EArdaRHITextureDimension::Texture3D;
	EXPECT_FALSE(ValidateResourceCapabilities(Ad, C, {}));
	Ad.mWidth = Ad.mHeight = Ad.mDepth = 4;
	EXPECT_TRUE(ValidateResourceCapabilities(Ad, C, {}));
	Ad.mDimension = EArdaRHITextureDimension::Texture2DArray;
	Ad.mDepth = 1;
	Ad.mArraySize = 6;
	C.mbFormatSupportReported = true;
	EXPECT_FALSE(ValidateResourceCapabilities(Ad, C, {}));
	FArdaRHIFormatSupport Fmt;
	Fmt.mNativeFormat = 1;
	Fmt.mbTexture2D = Fmt.mbShaderResource = true;
	Fmt.mSampleCounts = 1 | 4;
	EXPECT_TRUE(ValidateResourceCapabilities(Ad, C, Fmt));
	Ad.mSampleCount = 2;
	EXPECT_FALSE(ValidateResourceCapabilities(Ad, C, Fmt));
	Ad.mSampleCount = 4;
	Ad.mUsage |= EArdaRHITextureUsage::UnorderedAccess;
	EXPECT_FALSE(ValidateResourceCapabilities(Ad, C, Fmt));
	Fmt.mbStorage = true;
	EXPECT_TRUE(ValidateResourceCapabilities(Ad, C, Fmt));
	C.mbFormatSupportReported = false;
	Ad = {};
	Ad.mUsage = EArdaRHITextureUsage::ShaderResource;
	Ad.mFormat = EArdaRHIFormat::RGBA8UNorm;
	Ad.mbTiled = true;
	EXPECT_FALSE(ValidateResourceCapabilities(Ad, C, {}));
	C.mResidency.mbReservedTexture2D = true;
	EXPECT_TRUE(ValidateResourceCapabilities(Ad, C, {}));
	Ad.mDimension = EArdaRHITextureDimension::Texture3D;
	EXPECT_FALSE(ValidateResourceCapabilities(Ad, C, {}));
	C.mResidency.mbReservedTexture3D = true;
	EXPECT_TRUE(ValidateResourceCapabilities(Ad, C, {}));
	Ad.mbTiled = false;
	Ad.mbVirtual = true;
	EXPECT_FALSE(ValidateResourceCapabilities(Ad, C, {}));
	C.mbVirtualResources = true;
	EXPECT_TRUE(ValidateResourceCapabilities(Ad, C, {}));
}

TEST(ArdaRHI, VertexInputLayoutsFramebufferAttachmentsAndMetadata)
{
	// Vertex attributes, alignment, overflow, and input-layout consistency.
	FArdaRHIVertexAttributeDesc Attr;
	Attr.mSemanticName = "POSITION";
	Attr.mFormat = EArdaRHIFormat::RGB32Float;
	Attr.mElementStride = 32;
	Attr.mOffset = 20;
	EXPECT_TRUE(Validate(Attr));
	Attr.mOffset = 21;
	EXPECT_FALSE(Validate(Attr));
	Attr.mOffset = UINT32_MAX;
	EXPECT_FALSE(Validate(Attr));
	Attr.mOffset = 0;
	Attr.mArraySize = UINT32_MAX;
	EXPECT_FALSE(Validate(Attr));
	Attr.mArraySize = 1;
	for (auto Bad : {EArdaRHIFormat::D32, EArdaRHIFormat::BC1UNorm, EArdaRHIFormat::Count})
	{
		Attr.mFormat = Bad;
		EXPECT_FALSE(Validate(Attr));
		EXPECT_EQ(GetArdaRHIVertexFormatAlignment(Bad), 0u);
	}
	for (auto Fmt : {EArdaRHIFormat::RGBA8UNorm,
	         EArdaRHIFormat::RGBA16Float,
	         EArdaRHIFormat::RGB32Float,
	         EArdaRHIFormat::R10G10B10A2UNorm})
	{
		const uint32_t Align = Fmt == EArdaRHIFormat::RGBA8UNorm ? 1 : (Fmt == EArdaRHIFormat::RGBA16Float ? 2 : 4);
		EXPECT_EQ(GetArdaRHIVertexFormatAlignment(Fmt), Align);
		Attr.mFormat = Fmt;
		Attr.mOffset = Align;
		Attr.mElementStride = GetArdaRHIFormatElementSize(Fmt) + Align;
		EXPECT_TRUE(Validate(Attr));
		if (Align > 1)
		{
			--Attr.mOffset;
			EXPECT_FALSE(Validate(Attr));
		}
	}

	FArdaRHIVertexAttributeDesc Pos{"POSITION", EArdaRHIFormat::RGB32Float, 1, 0, 0, 24, false};
	auto Norm = Pos;
	Norm.mSemanticName = "NORMAL";
	Norm.mOffset = 12;
	FArdaRHIInputLayoutDesc IL{{Pos, Norm}};
	EXPECT_TRUE(Validate(IL));
	EXPECT_EQ(HashValue(IL), HashValue(FArdaRHIInputLayoutDesc{{Pos, Norm}}));
	IL.mAttributes[1].mElementStride = 28;
	EXPECT_FALSE(Validate(IL));
	IL.mAttributes[1].mElementStride = 24;
	IL.mAttributes[1].mbInstanced = true;
	EXPECT_FALSE(Validate(IL));
	IL.mAttributes[1].mBufferIndex = 1;
	EXPECT_TRUE(Validate(IL));

	// Framebuffer attachment resolution & view format compatibility.
	FArdaRHITextureDesc Tex;
	Tex.mWidth = Tex.mHeight = 16;
	Tex.mMipLevels = 5;
	Tex.mArraySize = 4;
	Tex.mDimension = EArdaRHITextureDimension::Texture2DArray;
	Tex.mFormat = EArdaRHIFormat::D24S8;
	Tex.mUsage = EArdaRHITextureUsage::DepthStencil;
	FArdaRHIFramebufferAttachment Att, Res;
	Att.mSubresources.mBaseMipLevel = 2;
	Att.mSubresources.mBaseArraySlice = 1;
	Att.mbReadOnly = true;
	ASSERT_TRUE(ResolveArdaRHIFramebufferAttachment(Tex, Att, true, Res));
	EXPECT_EQ(Res.mSubresources.mMipLevelCount, 1u);
	EXPECT_EQ(Res.mSubresources.mArraySliceCount, 3u);
	EXPECT_EQ(Res.mSubresources.mPlaneCount, 2u);
	Att.mSubresources.mMipLevelCount = 2;
	EXPECT_FALSE(ResolveArdaRHIFramebufferAttachment(Tex, Att, true, Res));
	Att.mSubresources.mMipLevelCount = 1;
	Att.mSubresources.mBasePlane = 1;
	Att.mSubresources.mPlaneCount = 1;
	EXPECT_EQ(ResolveArdaRHIFramebufferAttachment(Tex, Att, true, Res).mCode, EArdaRHIResult::Unsupported);

	FArdaRHITextureDesc Color;
	Color.mUsage = EArdaRHITextureUsage::RenderTarget;
	Color.mFormat = EArdaRHIFormat::RGBA8UNorm;
	Att = {};
	EXPECT_TRUE(ResolveArdaRHIFramebufferAttachment(Color, Att, false, Res));
	Att.mFormat = EArdaRHIFormat::SRGBA8UNorm;
	EXPECT_FALSE(ResolveArdaRHIFramebufferAttachment(Color, Att, false, Res));
	Color.mUsage |= EArdaRHITextureUsage::Typeless;
	EXPECT_TRUE(ResolveArdaRHIFramebufferAttachment(Color, Att, false, Res));
	EXPECT_TRUE(IsArdaRHITextureViewFormatCompatible(Color, EArdaRHIFormat::RGBA8UInt));
	EXPECT_FALSE(IsArdaRHITextureViewFormatCompatible(Color, EArdaRHIFormat::BGRA8UNorm));

	// Format table, queue/stage classification, and ray-tracing tier derivation.
	for (uint32_t V = 1; V < static_cast<uint32_t>(EArdaRHIFormat::Count); ++V)
	{
		const auto& Info = GetArdaRHIFormatInfo(static_cast<EArdaRHIFormat>(V));
		EXPECT_GT(Info.mBytesPerBlock, 0u);
		EXPECT_GT(Info.mBlockWidth, 0u);
		EXPECT_GT(Info.mBlockHeight, 0u);
	}
	EXPECT_EQ(GetArdaRHIFormatPlaneCount(EArdaRHIFormat::D32S8), 2u);
	EXPECT_EQ(GetArdaRHITextureMipExtent(16, 2), 4u);
	EXPECT_EQ(GetArdaRHIQueueIndex(EArdaRHIQueueType::Graphics), 0u);
	EXPECT_EQ(GetArdaRHIQueueIndex(EArdaRHIQueueType::Compute), 1u);
	EXPECT_EQ(GetArdaRHIQueueIndex(EArdaRHIQueueType::Copy), 2u);
	EXPECT_TRUE(IsArdaRHIRayTracingShaderStage(EArdaRHIShaderStage::RayGeneration));
	EXPECT_FALSE(IsArdaRHIRayTracingShaderStage(EArdaRHIShaderStage::Vertex));
	EXPECT_FALSE(IsArdaRHIRayTracingShaderStage(EArdaRHIShaderStage::RayGeneration | EArdaRHIShaderStage::Miss));

	FArdaRHIRayTracingCapabilities Rt;
	EXPECT_EQ(Rt.GetTier(), EArdaRHIRayTracingTier::None);
	Rt.mbInfrastructure = true;
	EXPECT_EQ(Rt.GetTier(), EArdaRHIRayTracingTier::Software);
	Rt.mbHardwareAccelerated = true;
	EXPECT_EQ(Rt.GetTier(), EArdaRHIRayTracingTier::None);
	Rt.mbAccelerationStructures = true;
	EXPECT_EQ(Rt.GetTier(), EArdaRHIRayTracingTier::HardwareAccelerationStructures);
	Rt.mbInlineRayQueries = true;
	EXPECT_EQ(Rt.GetTier(), EArdaRHIRayTracingTier::HardwareInlineQueries);
	Rt.mbOpacityMicromaps = true;
	EXPECT_EQ(Rt.GetTier(), EArdaRHIRayTracingTier::HardwareOpacityMicromaps);
}

TEST(ArdaRHI, CapabilityAdmissionReportsMissingAndAcceptsFullProfile)
{
	constexpr const char* AdvancedFeatures[] = {"ray-tracing.infrastructure",
	    "ray-tracing.hardware",
	    "ray-tracing.pipeline",
	    "ray-tracing.acceleration-structure",
	    "ray-tracing.acceleration-structure-update",
	    "ray-tracing.acceleration-structure-compaction",
	    "ray-tracing.indirect-dispatch",
	    "ray-tracing.local-shader-table-arguments",
	    "ray-tracing.opacity-micromap",
	    "shader.mesh",
	    "descriptor.unbounded-arrays",
	    "descriptor.update-after-bind",
	    "descriptor.direct-resource-heap-indexing",
	    "queue.dedicated-compute",
	    "queue.dedicated-copy",
	    "queue.gpu-waits",
	    "resource.sparse-binding",
	    "memory.streaming-budget",
	    "sampler.feedback",
	    "work-graph.dispatch",
	    "presentation.custom-present",
	    "shader.float16",
	    "shader.integer-dot-product"};
	FArdaRHIFeatureRequirements Reqs;
	for (const char* Name : AdvancedFeatures)
	{
		Reqs.Require(Name);
	}

	const auto EmptyReport = FArdaRHICapabilities{}.Evaluate(Reqs);
	EXPECT_FALSE(EmptyReport.IsSupported());
	EXPECT_EQ(EmptyReport.mMissingAbilities.size(), std::size(AdvancedFeatures));
	const auto Status = EmptyReport.ToStatus();
	EXPECT_EQ(Status.mCode, EArdaRHIResult::Unsupported);
	for (const char* Name : AdvancedFeatures)
	{
		EXPECT_NE(Status.mMessage.find(Name), eastl::string::npos) << Name;
	}

	FArdaRHICapabilities Full;
	Full.mQueues.mbCompute = Full.mQueues.mbDedicatedComputeFamily = Full.mQueues.mbDedicatedCopyFamily =
	    Full.mQueues.mbGpuWaits = true;
	Full.mRayTracing.mbInfrastructure = Full.mRayTracing.mbHardwareAccelerated = Full.mRayTracing.mbPipelineShaders =
	    Full.mRayTracing.mbAccelerationStructures = Full.mRayTracing.mbBuildUpdate = Full.mRayTracing.mbCompaction =
	        Full.mRayTracing.mbIndirectDispatch = Full.mRayTracing.mbLocalShaderTableArguments =
	            Full.mRayTracing.mbOpacityMicromaps = true;
	Full.mMeshShaderTier = EArdaRHIMeshShaderTier::MeshAndAmplificationShaders;
	Full.mDescriptors.mbUnboundedArrays = Full.mDescriptors.mbUpdateAfterBind =
	    Full.mDescriptors.mbDirectResourceHeapIndexing = true;
	Full.mResidency.mbSparseBinding = Full.mResidency.mbStreamingBudget = true;
	Full.mSamplerFeedbackTier = EArdaRHISamplerFeedbackTier::UnrestrictedAddressingAndViews;
	Full.mWorkGraphTier = EArdaRHIWorkGraphTier::MeshNodes;
	Full.mbCustomPresent = true;
	Full.mMachineLearning.mbNativeFloat16 = Full.mMachineLearning.mbNativeInt8 = true;

	EXPECT_TRUE(Full.IsQueueSupported(EArdaRHIQueueType::Graphics));
	EXPECT_TRUE(Full.IsQueueSupported(EArdaRHIQueueType::Compute));
	EXPECT_FALSE(Full.IsQueueSupported(EArdaRHIQueueType::Copy));
	const auto FullReport = Full.Evaluate(Reqs);
	EXPECT_TRUE(FullReport.IsSupported() && FullReport.ToStatus() && FullReport.mMissingAbilities.empty());
}

TEST(ArdaRHI, DeviceSamplerCacheAndNativeImportValidation)
{
	ShutdownBackend();
	FArdaBackendShutdownGuard Shutdown;
	auto Config = MakeArdaTestBackendConfiguration();
	Config.mbEnableValidation = false;
	ASSERT_TRUE(ConfigureLinkedBackend(Config));
	if (!InitializeBackend())
	{
		GTEST_SKIP() << GetBackendError().c_str();
	}
	FArdaRHIDeviceRef Device = GetDevice();
	ASSERT_TRUE(Device);

	// Sampler & binding-layout caching, eviction, and trimming.
	FArdaRHISamplerDesc Desc;
	auto First = Device->CreateSampler(Desc);
	auto Reused = Device->CreateSampler(Desc);
	ASSERT_TRUE(First && Reused);
	EXPECT_EQ(First.mValue.Get(), Reused.mValue.Get());

	FArdaRHIBindingLayoutDesc LayDesc;
	LayDesc.mVisibility = EArdaRHIShaderStage::Pixel;
	LayDesc.mItems.push_back({0, 1, EArdaRHIBindingType::Sampler});
	auto LayA = Device->CreateBindingLayout(LayDesc), LayB = Device->CreateBindingLayout(LayDesc);
	ASSERT_TRUE(LayA && LayB);
	EXPECT_EQ(LayA.mValue.Get(), LayB.mValue.Get());

	for (uint32_t I = 1; I <= 64; ++I)
	{
		auto Unique = Desc;
		Unique.mMipBias = static_cast<float>(I);
		ASSERT_TRUE(Device->CreateSampler(Unique));
	}
	auto Recreated = Device->CreateSampler(Desc);
	ASSERT_TRUE(Recreated);
	EXPECT_NE(First.mValue.Get(), Recreated.mValue.Get());
	EXPECT_LE(Device->GetDescriptorCacheStats().mSamplers, 64u);
	Device->TrimDescriptorCaches();
	EXPECT_EQ(Device->GetDescriptorCacheStats().mSamplers, 0u);
	EXPECT_EQ(Device->GetDescriptorCacheStats().mBindingLayouts, 0u);

	// Native texture & buffer import error contracts.
	FArdaRHINativeTextureImportDesc TexImp;
	TexImp.mNativeObject = 1;
	TexImp.mOwnership = EArdaRHINativeOwnership::Transferred;
	TexImp.mTexture.mFormat = EArdaRHIFormat::RGBA8UNorm;
	TexImp.mTexture.mUsage = EArdaRHITextureUsage::ShaderResource;
	EXPECT_EQ(Device->ImportNativeTexture(TexImp).mStatus.mCode, EArdaRHIResult::Unsupported);

	FArdaRHINativeBufferImportDesc BufImp;
	BufImp.mBuffer.mByteSize = 64;
	BufImp.mBuffer.mUsage = EArdaRHIBufferUsage::None;
	EXPECT_EQ(Device->ImportNativeBuffer(BufImp).mStatus.mCode, EArdaRHIResult::InvalidArgument);
	BufImp.mNativeObject = 1;
	BufImp.mOwnership = EArdaRHINativeOwnership::Transferred;
	EXPECT_EQ(Device->ImportNativeBuffer(BufImp).mStatus.mCode, EArdaRHIResult::Unsupported);
	BufImp.mOwnership = EArdaRHINativeOwnership::Borrowed;
	BufImp.mBuffer.mByteSize = 0;
	EXPECT_EQ(Device->ImportNativeBuffer(BufImp).mStatus.mCode, EArdaRHIResult::InvalidArgument);
	BufImp.mBuffer.mByteSize = 64;
	BufImp.mNativeType = GetBackendConfiguration().mBackendName == "native-d3d12"
	    ? EArdaRHINativeResourceType::VulkanBuffer
	    : EArdaRHINativeResourceType::D3D12Resource;
	EXPECT_EQ(Device->ImportNativeBuffer(BufImp).mStatus.mCode, EArdaRHIResult::Unsupported);
}

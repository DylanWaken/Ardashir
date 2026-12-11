#include "ArdaTestBackend.h"
#include "ArdaTestFakes.h"
#include "ArdaTestRhiHelpers.h"
#include "ArdaBackend.h"
#include "ArdaMath.h"
#include "RHI/Pipelines/ArdaPipelineStateCache.h"
#include "RHI/Pipelines/ArdaRHIFixedFunctionStates.h"
#include "RHI/Providers/ArdaBackendProvider.h"
#include "RHI/Providers/ArdaProviderCommandTypes.h"
#include "RHI/Resources/ArdaRHITensor.h"
#include "../../ArdaBackendImpls/ArdaSparseMapping.h"

#include <EASTL/shared_ptr.h>
#include <EASTL/weak_ptr.h>
#include <gtest/gtest.h>

#include <cstring>
#include <limits>
#include <set>
#include <string_view>

namespace arda
{
	namespace
	{
		using FArdaSparseOwner = eastl::shared_ptr<int>;
		using FArdaSparseMappings = TArdaSparseMappingSet<FArdaSparseOwner>;

		class FArdaRHIContractGpuTest : public FArdaTestBackendFixture
		{
		protected:
			void ConfigureTestBackend(FArdaBackendConfiguration& Configuration) override
			{
				Configuration.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
			}
		};

		void ExpectEqualRequirements(const FArdaRHIMemoryRequirements& A, const FArdaRHIMemoryRequirements& B)
		{
			EXPECT_GT(A.mSize, 0u);
			EXPECT_GT(A.mAlignment, 0u);
			EXPECT_NE(A.mMemoryTypeBits, 0u);
			EXPECT_EQ(A.mSize, B.mSize);
			EXPECT_EQ(A.mAlignment, B.mAlignment);
			EXPECT_EQ(A.mMemoryTypeBits, B.mMemoryTypeBits);
		}
	}

	// ================================
	// CPU RHI Contract Tests: Tensors
	// ================================

	TEST(ArdaRHITensor, ScalarTypesViewsRangesAndOverflowValidation)
	{
		EXPECT_EQ(uint16_t(EArdaRHIDataType::Float32), 12);
		EXPECT_EQ(GetArdaRHIDataTypeInfo(EArdaRHIDataType::Float16).mByteSize, 2);
		EXPECT_EQ(GetArdaRHIDataTypeInfo(EArdaRHIDataType::BFloat16).mByteSize, 2);
		EXPECT_EQ(GetArdaRHIDataTypeInfo(EArdaRHIDataType::Complex128).mByteSize, 16);
		EXPECT_EQ(GetArdaRHIDataTypeInfo(EArdaRHIDataType::Complex128).mAlignment, 8);
		EXPECT_EQ(GetArdaRHIDataTypeInfo(EArdaRHIDataType::Bool8).mKind, EArdaRHIDataTypeKind::Boolean);
		EXPECT_EQ(GetArdaRHIDataTypeInfo(static_cast<EArdaRHIDataType>(65535)).mByteSize, 0);
		for (uint16_t Index = 1; Index <= uint16_t(EArdaRHIDataType::Complex128); ++Index)
		{
			const auto Info = GetArdaRHIDataTypeInfo(static_cast<EArdaRHIDataType>(Index));
			EXPECT_GT(Info.mByteSize, 0);
			EXPECT_GT(Info.mAlignment, 0);
			EXPECT_EQ(Info.mByteSize % Info.mAlignment, 0);
		}

		// Scalars & empty tensors
		const auto Scalar = MakeArdaContiguousTensorDesc(EArdaRHIDataType::Float32, {}, 8);
		ASSERT_TRUE(Scalar);
		EXPECT_EQ(GetArdaRHITensorElementCount(Scalar.mValue).mValue, 1u);
		EXPECT_EQ(GetArdaRHITensorByteRange(Scalar.mValue).mValue, (FArdaRHIBufferRange{8, 4}));
		EXPECT_TRUE(ValidateArdaRHITensorDesc(Scalar.mValue, 12, true));
		EXPECT_FALSE(ValidateArdaRHITensorDesc(Scalar.mValue, 11));

		const auto Empty = MakeArdaContiguousTensorDesc(EArdaRHIDataType::Float64, {UINT64_MAX, UINT64_MAX, 0}, 24);
		ASSERT_TRUE(Empty);
		EXPECT_EQ(GetArdaRHITensorElementCount(Empty.mValue).mValue, 0u);
		EXPECT_EQ(GetArdaRHITensorByteRange(Empty.mValue).mValue, (FArdaRHIBufferRange{24, 0}));
		EXPECT_TRUE(ValidateArdaRHITensorDesc(Empty.mValue, 24, true));
		EXPECT_FALSE(ValidateArdaRHITensorDesc(Empty.mValue, 23));

		// Contiguous, permuted, sliced, reversed, broadcast, overlapping
		const auto Contiguous = MakeArdaContiguousTensorDesc(EArdaRHIDataType::Float32, {2, 3, 4}, 16);
		ASSERT_TRUE(Contiguous);
		EXPECT_EQ(Contiguous.mValue.mStrides, (eastl::vector<int64_t>{12, 4, 1}));
		EXPECT_EQ(GetArdaRHITensorByteRange(Contiguous.mValue).mValue, (FArdaRHIBufferRange{16, 96}));
		EXPECT_TRUE(ValidateArdaRHITensorDesc({EArdaRHIDataType::Float32, {4, 2, 3}, {1, 12, 4}, 16}, 112, true));
		const FArdaRHITensorDesc Sliced{EArdaRHIDataType::Float32, {2, 3}, {12, 2}, 16};
		EXPECT_EQ(GetArdaRHITensorByteRange(Sliced).mValue, (FArdaRHIBufferRange{16, 68}));
		EXPECT_TRUE(ValidateArdaRHITensorDesc(Sliced, 84, true));
		const FArdaRHITensorDesc Reversed{EArdaRHIDataType::Float32, {2, 3}, {-3, -1}, 20};
		EXPECT_EQ(GetArdaRHITensorByteRange(Reversed).mValue, (FArdaRHIBufferRange{0, 24}));
		EXPECT_TRUE(ValidateArdaRHITensorDesc(Reversed, 24, true));

		const FArdaRHITensorDesc Broadcast{EArdaRHIDataType::Float32, {100, 4}, {0, 1}, 0};
		EXPECT_EQ(GetArdaRHITensorElementCount(Broadcast).mValue, 400u);
		EXPECT_TRUE(ValidateArdaRHITensorDesc(Broadcast, 16));
		EXPECT_FALSE(ValidateArdaRHITensorDesc(Broadcast, 16, true));
		const FArdaRHITensorDesc Overlap{EArdaRHIDataType::Float32, {2, 3}, {2, 1}, 0};
		EXPECT_TRUE(ValidateArdaRHITensorDesc(Overlap, 20));
		EXPECT_FALSE(IsArdaRHITensorNonOverlapping(Overlap));
		EXPECT_TRUE(ValidateArdaRHITensorDesc({EArdaRHIDataType::UInt8, {1, 2}, {INT64_MIN, 1}, 0}, 2, true));

		// Invalid layouts and overflow rejection
		EXPECT_FALSE(GetArdaRHITensorByteRange({}));
		EXPECT_FALSE(GetArdaRHITensorByteRange({EArdaRHIDataType::Float32, {2}, {}, 0}));
		EXPECT_FALSE(GetArdaRHITensorByteRange({EArdaRHIDataType::Float32, {2}, {1}, 2}));
		EXPECT_FALSE(GetArdaRHITensorByteRange({EArdaRHIDataType::Float32, {2}, {-1}, 0}));
		EXPECT_FALSE(GetArdaRHITensorByteRange({EArdaRHIDataType::Float32, {UINT64_MAX, 2}, {0, 0}, 0}));
		EXPECT_FALSE(GetArdaRHITensorByteRange({EArdaRHIDataType::Float64, {2}, {INT64_MAX}, 0}));
		EXPECT_FALSE(GetArdaRHITensorByteRange({EArdaRHIDataType::UInt8, {}, {}, UINT64_MAX}));
		EXPECT_FALSE(GetArdaRHITensorByteRange({EArdaRHIDataType::UInt8, {4}, {INT64_MIN}, UINT64_MAX}));
		EXPECT_FALSE(MakeArdaContiguousTensorDesc(EArdaRHIDataType::UInt8, {1, uint64_t(INT64_MAX) + 1}));
		EXPECT_FALSE(MakeArdaContiguousTensorDesc(EArdaRHIDataType::Float64, {UINT64_MAX}));
		const auto MinStride =
		    GetArdaRHITensorByteRange({EArdaRHIDataType::UInt8, {2}, {INT64_MIN}, uint64_t(INT64_MAX) + 1});
		ASSERT_TRUE(MinStride);
		EXPECT_EQ(MinStride.mValue.mByteOffset, 0u);
		EXPECT_EQ(MinStride.mValue.mByteSize, uint64_t(INT64_MAX) + 2);
	}

	TEST(ArdaRHITensor, ExhaustiveRangeNonOverlapAndViewValidation)
	{
		for (uint64_t Height = 1; Height <= 4; ++Height)
		{
			for (uint64_t Width = 1; Width <= 4; ++Width)
			{
				for (int64_t RowStride = -4; RowStride <= 4; ++RowStride)
				{
					for (int64_t ColStride = -4; ColStride <= 4; ++ColStride)
					{
						const FArdaRHITensorDesc Desc{EArdaRHIDataType::UInt8,
						    {Height, Width},
						    {RowStride, ColStride},
						    64};
						std::set<uint64_t> Addresses;
						for (uint64_t R = 0; R < Height; ++R)
						{
							for (uint64_t C = 0; C < Width; ++C)
							{
								Addresses.insert(uint64_t(64 + int64_t(R) * RowStride + int64_t(C) * ColStride));
							}
						}
						const auto Range = GetArdaRHITensorByteRange(Desc);
						ASSERT_TRUE(Range);
						EXPECT_EQ(Range.mValue.mByteOffset, *Addresses.begin());
						EXPECT_EQ(Range.mValue.mByteSize, *Addresses.rbegin() - *Addresses.begin() + 1);
						if (IsArdaRHITensorNonOverlapping(Desc))
						{
							EXPECT_EQ(Addresses.size(), Height * Width);
						}
					}
				}
			}
		}

		FArdaRHIBufferDesc BufDesc;
		BufDesc.mByteSize = 64;
		BufDesc.mDebugName = "tensor-test-buffer";
		auto* RawBuf = new FArdaFakeBuffer(BufDesc);
		FArdaRHIBufferRef Buffer(RawBuf);
		EXPECT_EQ(RawBuf->GetRefCount(), 1u);
		{
			FArdaRHITensorView Output{Buffer, {EArdaRHIDataType::Float32, {4}, {1}, 16}};
			FArdaRHITensorView Broadcast{Buffer, {EArdaRHIDataType::Float32, {4, 4}, {0, 1}, 16}};
			EXPECT_EQ(RawBuf->GetRefCount(), 3u);
			EXPECT_TRUE(ValidateArdaRHITensorView(Output, true));
			EXPECT_TRUE(ValidateArdaRHITensorView(Broadcast, false));
			EXPECT_FALSE(ValidateArdaRHITensorView(Broadcast, true));
			EXPECT_FALSE(ValidateArdaRHITensorView({}));
			Output.mDesc.mStrides = {0};
			EXPECT_FALSE(ValidateArdaRHITensorView(Output, true));
			Output.mDesc = {EArdaRHIDataType::Float32, {4}, {1}, 60};
			EXPECT_FALSE(ValidateArdaRHITensorView(Output, true));
		}
		EXPECT_EQ(RawBuf->GetRefCount(), 1u);
	}

	// ================================
	// CPU RHI Contract Tests: Texture-Buffer & Sparse Mappings
	// ================================

	TEST(ArdaTextureBuffer, ValidatesPitchedRegionsLimitsFormatsAndDimensions)
	{
		FArdaRHITextureDesc Texture;
		Texture.mUsage = EArdaRHITextureUsage::ShaderResource;
		Texture.mWidth = 75;
		Texture.mHeight = 31;
		Texture.mMipLevels = 2;
		Texture.mFormat = EArdaRHIFormat::R32UInt;
		FArdaRHITextureSlice Slice;
		Slice.mMipLevel = 1;
		Slice.mX = 3;
		Slice.mY = 2;
		Slice.mWidth = 29;
		Slice.mHeight = 11;
		FArdaRHIBufferDesc Buffer;
		Buffer.mUsage = EArdaRHIBufferUsage::None;
		Buffer.mByteSize = 512 + 256 * 11;
		FArdaRHITextureBufferLayout Layout{512, 256};
		FArdaRHITextureCopyExtent Extent;
		EXPECT_TRUE(ValidateArdaRHITextureBufferCopy(Texture, Slice, Buffer, Layout, Extent));
		EXPECT_EQ(Extent.mWidth, 29u);
		EXPECT_EQ(Extent.mHeight, 11u);
		EXPECT_EQ(Extent.mDepth, 1u);

		for (const FArdaRHITextureBufferLayout BadLayout : {FArdaRHITextureBufferLayout{512, 0}, {512, 128}, {4, 256}})
		{
			EXPECT_FALSE(ValidateArdaRHITextureBufferCopy(Texture, Slice, Buffer, BadLayout, Extent));
		}
		Buffer.mByteSize = 512 + 256 * 10 + 29 * 4 - 1;
		EXPECT_FALSE(ValidateArdaRHITextureBufferCopy(Texture, Slice, Buffer, Layout, Extent));
		++Buffer.mByteSize;
		EXPECT_TRUE(ValidateArdaRHITextureBufferCopy(Texture, Slice, Buffer, Layout, Extent));
		Buffer.mByteSize = std::numeric_limits<uint64_t>::max();
		EXPECT_FALSE(
		    ValidateArdaRHITextureBufferCopy(Texture, Slice, Buffer, {Buffer.mByteSize & ~uint64_t(511), 256}, Extent));

		// Signed row-pitch limit
		FArdaRHITextureDesc SmallTex;
		SmallTex.mUsage = EArdaRHITextureUsage::ShaderResource;
		SmallTex.mWidth = SmallTex.mHeight = 1;
		SmallTex.mFormat = EArdaRHIFormat::R32UInt;
		Buffer.mByteSize = 4;
		FArdaRHITextureBufferLayout PitchLimit{0, uint32_t(INT32_MAX) & ~uint32_t(255)};
		EXPECT_TRUE(ValidateArdaRHITextureBufferCopy(SmallTex, {}, Buffer, PitchLimit, Extent));
		PitchLimit.mRowPitch += 256;
		EXPECT_FALSE(ValidateArdaRHITextureBufferCopy(SmallTex, {}, Buffer, PitchLimit, Extent));
		EXPECT_EQ(Extent.mWidth, 0u);

		// Unsupported formats, subresources & dimensions
		FArdaRHITextureDesc Tex8;
		Tex8.mUsage = EArdaRHITextureUsage::ShaderResource;
		Tex8.mWidth = Tex8.mHeight = 8;
		Tex8.mFormat = EArdaRHIFormat::R32UInt;
		Buffer.mByteSize = 4096;
		auto Reject = [&](FArdaRHITextureDesc Bad, FArdaRHITextureSlice BadSlice = {})
		{
			EXPECT_FALSE(ValidateArdaRHITextureBufferCopy(Bad, BadSlice, Buffer, {0, 256}, Extent));
		};
		auto Mutate = [&](auto Fn)
		{
			auto Copy = Tex8;
			Fn(Copy);
			Reject(Copy);
		};
		Mutate(
		    [](auto& T)
		    {
			    T.mSampleCount = 4;
		    });
		Mutate(
		    [](auto& T)
		    {
			    T.mFormat = EArdaRHIFormat::D32;
		    });
		Mutate(
		    [](auto& T)
		    {
			    T.mWidth = 0;
		    });
		Mutate(
		    [](auto& T)
		    {
			    T.mHeight = 0;
		    });
		Mutate(
		    [](auto& T)
		    {
			    T.mDepth = 0;
		    });
		Mutate(
		    [](auto& T)
		    {
			    T.mDepth = 2;
		    });
		Mutate(
		    [](auto& T)
		    {
			    T.mDimension = EArdaRHITextureDimension::Unknown;
		    });
		Mutate(
		    [](auto& T)
		    {
			    T.mDimension = EArdaRHITextureDimension::Texture1D;
		    });
		Mutate(
		    [](auto& T)
		    {
			    T.mDimension = EArdaRHITextureDimension::Texture3D;
			    T.mArraySize = 2;
		    });
		FArdaRHITextureSlice BadSlice;
		BadSlice.mMipLevel = 1;
		Reject(Tex8, BadSlice);
		BadSlice = {};
		BadSlice.mArraySlice = 1;
		Reject(Tex8, BadSlice);
		BadSlice = {};
		BadSlice.mWidth = 0;
		Reject(Tex8, BadSlice);
	}

	TEST(ArdaSparseMappings, SplitsCoalescesTransactionsAndPrefixRounding)
	{
		FArdaSparseMappings Mappings;
		auto First = eastl::make_shared<int>(1);
		auto Second = eastl::make_shared<int>(2);
		eastl::weak_ptr<int> FirstLife = First;
		ASSERT_TRUE(Mappings.Replace(0, 0, 100, First, 200));
		ASSERT_TRUE(Mappings.Replace(0, 30, 40, Second, 500));
		ASSERT_EQ(Mappings.GetRanges().size(), 3u);
		EXPECT_EQ(Mappings.GetRanges()[0].mEnd, 30u);
		EXPECT_EQ(Mappings.GetRanges()[1].mOwnerOffset, 500u);
		EXPECT_EQ(Mappings.GetRanges()[2].mOwnerOffset, 270u);
		EXPECT_EQ(Mappings.GetPrefixSize(), 100u);
		First.reset();
		EXPECT_FALSE(FirstLife.expired());
		ASSERT_TRUE(Mappings.Replace(0, 0, 30, {}));
		EXPECT_FALSE(FirstLife.expired());
		ASSERT_TRUE(Mappings.Replace(0, 70, 30, {}));
		EXPECT_TRUE(FirstLife.expired());
		EXPECT_EQ(Mappings.GetPrefixSize(), 0u);
		ASSERT_EQ(Mappings.GetRanges().size(), 1u);

		// Coalescing and domain independence
		FArdaSparseMappings Coalesce;
		auto Owner = eastl::make_shared<int>(1);
		ASSERT_TRUE(Coalesce.Replace(1, 0, 20, Owner, 0));
		ASSERT_TRUE(Coalesce.Replace(0, 0, 10, Owner, 100));
		ASSERT_TRUE(Coalesce.Replace(0, 10, 10, Owner, 110));
		ASSERT_EQ(Coalesce.GetRanges().size(), 2u);
		EXPECT_EQ(Coalesce.GetPrefixSize(0), 20u);
		EXPECT_EQ(Coalesce.GetPrefixSize(1), 20u);
		ASSERT_TRUE(Coalesce.Replace(0, 20, 10, Owner, 0));
		EXPECT_EQ(Coalesce.GetRanges().size(), 3u);
		ASSERT_TRUE(Coalesce.Replace(0, 0, 30, {}));
		EXPECT_EQ(Coalesce.GetPrefixSize(1), 20u);

		// Transactions & overflow
		FArdaSparseMappings Published;
		ASSERT_TRUE(Published.Replace(0, 0, 16, Owner));
		auto Proposed = Published;
		ASSERT_TRUE(Proposed.Replace(0, 0, 16, {}));
		EXPECT_EQ(Published.GetPrefixSize(), 16u);
		EXPECT_FALSE(Published.Replace(0, UINT64_MAX - 1, 4, Owner));
		EXPECT_FALSE(Published.Replace(0, 0, 4, Owner, UINT64_MAX - 1));
		EXPECT_FALSE(Published.Replace(0, 0, 0, Owner));
		Published = eastl::move(Proposed);
		EXPECT_TRUE(Published.GetRanges().empty());

		// Prefix rounding
		constexpr uint64_t Tile = 65536;
		uint64_t Result = 1;
		ASSERT_TRUE(CalculateArdaSparsePrefixSize(UINT64_MAX, Tile * 3, Tile, Result));
		EXPECT_EQ(Result, Tile * 3);
		ASSERT_TRUE(CalculateArdaSparsePrefixSize(Tile + 1, Tile * 3, Tile, Result));
		EXPECT_EQ(Result, Tile * 2);
		ASSERT_TRUE(CalculateArdaSparsePrefixSize(0, Tile * 3, Tile, Result));
		EXPECT_EQ(Result, 0u);
		EXPECT_FALSE(CalculateArdaSparsePrefixSize(1, Tile * 3 - 1, Tile, Result));
		EXPECT_FALSE(CalculateArdaSparsePrefixSize(1, Tile * 3, 0, Result));
	}

	TEST(ArdaRHI, DepthStateAndRayTracingInstanceMatrixLayout)
	{
		const FArdaRHIDepthStencilState Depth;
		EXPECT_EQ(Depth.mDepthFunc, EArdaRHIComparisonFunc::GreaterOrEqual);
		EXPECT_FLOAT_EQ(ArdaDepthClearValue, 0.f);
		EXPECT_FLOAT_EQ(ArdaDeviceZNear, 1.f);

		FArdaRHIRayTracingInstanceDesc Instance;
		EXPECT_TRUE(Instance.mTransform.isApprox(FArdaMatrix3x4f::Identity()));
		static_assert(FArdaMatrix3x4f::IsRowMajor);
		static_assert(std::is_same_v<decltype(FArdaProviderRayTracingInstance::mTransform), float[3][4]>);

		FArdaAffineTransform3f ObjectToWorld = FArdaAffineTransform3f::Identity();
		ObjectToWorld.matrix() << 2.f, 3.f, 5.f, 7.f, 11.f, 13.f, 17.f, 19.f, 23.f, 29.f, 31.f, 37.f, 0.f, 0.f, 0.f,
		    1.f;
		Instance.mTransform = ObjectToWorld.matrix().topRows<3>();
		const float Expected[3][4] = {{2.f, 3.f, 5.f, 7.f}, {11.f, 13.f, 17.f, 19.f}, {23.f, 29.f, 31.f, 37.f}};
		FArdaProviderRayTracingInstance Native;
		std::memcpy(Native.mTransform, Instance.mTransform.data(), sizeof(Native.mTransform));
		EXPECT_EQ(std::memcmp(Native.mTransform, Expected, sizeof(Expected)), 0);
	}

	// ================================
	// GPU Contract & Regression Tests
	// ================================

	TEST_P(FArdaRHIContractGpuTest, MemoryRequirementsMatchNativeResourcesAndRejectInvalidDescs)
	{
		for (const bool Virtual : {false, true})
		{
			FArdaRHIBufferDesc BufDesc;
			BufDesc.mByteSize = 65540;
			BufDesc.mUsage = EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess;
			BufDesc.mbVirtual = Virtual;
			const auto BufQuery = mDevice->QueryBufferMemoryRequirements(BufDesc);
			const auto Buffer = mDevice->CreateBuffer(BufDesc);
			ASSERT_TRUE(BufQuery && Buffer);
			const auto BufExisting = mDevice->GetBufferMemoryRequirements(Buffer.mValue);
			ASSERT_TRUE(BufExisting);
			ExpectEqualRequirements(BufQuery.mValue, BufExisting.mValue);

			FArdaRHITextureDesc TexDesc;
			TexDesc.mDimension = EArdaRHITextureDimension::Texture2DArray;
			TexDesc.mWidth = 127;
			TexDesc.mHeight = 65;
			TexDesc.mArraySize = 3;
			TexDesc.mMipLevels = 4;
			TexDesc.mFormat = EArdaRHIFormat::RGBA16Float;
			TexDesc.mUsage = EArdaRHITextureUsage::ShaderResource | EArdaRHITextureUsage::UnorderedAccess;
			TexDesc.mbVirtual = Virtual;
			const auto TexQuery = mDevice->QueryTextureMemoryRequirements(TexDesc);
			const auto Texture = mDevice->CreateTexture(TexDesc);
			ASSERT_TRUE(TexQuery && Texture);
			const auto TexExisting = mDevice->GetTextureMemoryRequirements(Texture.mValue);
			ASSERT_TRUE(TexExisting);
			ExpectEqualRequirements(TexQuery.mValue, TexExisting.mValue);
		}

		FArdaRHIBufferDesc BadBuf;
		BadBuf.mUsage = EArdaRHIBufferUsage::None;
		BadBuf.mByteSize = 0;
		EXPECT_EQ(mDevice->QueryBufferMemoryRequirements(BadBuf).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		BadBuf.mByteSize = 256;
		BadBuf.mbVirtual = BadBuf.mbTiled = true;
		EXPECT_EQ(mDevice->QueryBufferMemoryRequirements(BadBuf).mStatus.mCode, EArdaRHIResult::InvalidArgument);

		FArdaRHITextureDesc BadTex;
		BadTex.mUsage = EArdaRHITextureUsage::ShaderResource;
		BadTex.mFormat = EArdaRHIFormat::R32Float;
		BadTex.mWidth = 0;
		EXPECT_EQ(mDevice->QueryTextureMemoryRequirements(BadTex).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		BadTex.mWidth = 16;
		BadTex.mbVirtual = BadTex.mbTiled = true;
		EXPECT_EQ(mDevice->QueryTextureMemoryRequirements(BadTex).mStatus.mCode, EArdaRHIResult::InvalidArgument);
	}

	TEST_P(FArdaRHIContractGpuTest, ResourceStateMatchesFacadeAndNativeEncoding)
	{
		const bool bD3D12 = std::string_view(GetParam()) == "native-d3d12";
		const auto TexNativeType =
		    bD3D12 ? EArdaRHINativeResourceType::D3D12Resource : EArdaRHINativeResourceType::VulkanImage;
		const auto BufNativeType =
		    bD3D12 ? EArdaRHINativeResourceType::D3D12Resource : EArdaRHINativeResourceType::VulkanBuffer;

		FArdaRHITextureDesc TexDesc;
		TexDesc.mWidth = TexDesc.mHeight = 8;
		TexDesc.mArraySize = TexDesc.mMipLevels = 2;
		TexDesc.mDimension = EArdaRHITextureDimension::Texture2DArray;
		TexDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
		TexDesc.mUsage = EArdaRHITextureUsage::ShaderResource | EArdaRHITextureUsage::UnorderedAccess;
		TexDesc.mInitialState = EArdaRHIResourceState::Common;
		auto Texture = mDevice->CreateTexture(TexDesc);
		ASSERT_TRUE(Texture);

		FArdaRHIBufferDesc BufDesc;
		BufDesc.mByteSize = 256;
		BufDesc.mUsage = EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess;
		BufDesc.mInitialState = EArdaRHIResourceState::Common;
		auto Buffer = mDevice->CreateBuffer(BufDesc);
		ASSERT_TRUE(Buffer);

		const FArdaRHITextureSubresourceRange Mip0Slice0{0, 1, 0, 1};
		const FArdaRHITextureSubresourceRange Mip1Slice1{1, 1, 1, 1};

		ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
		    [&](IArdaRHICommandList& Cmd)
		    {
			    Cmd.SetAutomaticBarriers(false);
			    auto InitTex = Cmd.QueryTextureState(*Texture.mValue, {});
			    ASSERT_TRUE(InitTex && InitTex.mValue.IsConsistent());
			    EXPECT_EQ(InitTex.mValue.mFacadeState, EArdaRHIResourceState::Common);
			    EXPECT_EQ(InitTex.mValue.mNative.mNativeType, TexNativeType);

			    ASSERT_TRUE(Cmd.SetTextureState(*Texture.mValue, Mip0Slice0, EArdaRHIResourceState::UnorderedAccess));
			    auto UavTex = Cmd.QueryTextureState(*Texture.mValue, Mip0Slice0);
			    ASSERT_TRUE(UavTex && UavTex.mValue.IsConsistent());
			    EXPECT_EQ(UavTex.mValue.mNative.mState, EArdaRHIResourceState::UnorderedAccess);
			    EXPECT_NE(UavTex.mValue.mNative.mPrimaryState, InitTex.mValue.mNative.mPrimaryState);
			    EXPECT_TRUE(
			        Cmd.AssertTextureState(*Texture.mValue, Mip0Slice0, EArdaRHIResourceState::UnorderedAccess));

			    auto Untouched = Cmd.QueryTextureState(*Texture.mValue, Mip1Slice1);
			    ASSERT_TRUE(Untouched && Untouched.mValue.IsConsistent());
			    EXPECT_EQ(Untouched.mValue.mFacadeState, EArdaRHIResourceState::Common);
			    EXPECT_EQ(Cmd.QueryTextureState(*Texture.mValue, {}).mStatus.mCode, EArdaRHIResult::InvalidState);
			    EXPECT_EQ(Cmd.AssertTextureState(*Texture.mValue, Mip0Slice0, EArdaRHIResourceState::CopyDest).mCode,
			        EArdaRHIResult::InvalidState);

			    ASSERT_TRUE(Cmd.SetBufferState(*Buffer.mValue, EArdaRHIResourceState::CopyDest));
			    auto CopyBuf = Cmd.QueryBufferState(*Buffer.mValue);
			    ASSERT_TRUE(CopyBuf && CopyBuf.mValue.IsConsistent());
			    EXPECT_EQ(CopyBuf.mValue.mNative.mNativeType, BufNativeType);
			    EXPECT_EQ(CopyBuf.mValue.mFacadeState, EArdaRHIResourceState::CopyDest);

			    ASSERT_TRUE(Cmd.SetBufferState(*Buffer.mValue, EArdaRHIResourceState::ShaderResource));
			    auto ReadBuf = Cmd.QueryBufferState(*Buffer.mValue);
			    ASSERT_TRUE(ReadBuf && ReadBuf.mValue.IsConsistent());
			    EXPECT_NE(ReadBuf.mValue.mNative.mPrimaryState | ReadBuf.mValue.mNative.mPipelineStageMask |
			            ReadBuf.mValue.mNative.mAccessMask,
			        CopyBuf.mValue.mNative.mPrimaryState | CopyBuf.mValue.mNative.mPipelineStageMask |
			            CopyBuf.mValue.mNative.mAccessMask);
		    }));

		// Verify persisted state across submissions + WriteBuffer/CopyBufferDeviceToHost state transitions
		const uint32_t Pattern = 0x1234abcd;
		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
		    [&](IArdaRHICommandList& Cmd)
		    {
			    auto TexState = Cmd.QueryTextureState(*Texture.mValue, Mip0Slice0);
			    auto BufState = Cmd.QueryBufferState(*Buffer.mValue);
			    ASSERT_TRUE(TexState && BufState && TexState.mValue.IsConsistent() && BufState.mValue.IsConsistent());
			    EXPECT_EQ(TexState.mValue.mFacadeState, EArdaRHIResourceState::UnorderedAccess);
			    EXPECT_EQ(BufState.mValue.mFacadeState, EArdaRHIResourceState::ShaderResource);

			    ASSERT_TRUE(Cmd.WriteBuffer(*Buffer.mValue, &Pattern, sizeof(Pattern)));
			    EXPECT_EQ(Cmd.QueryBufferState(*Buffer.mValue).mValue.mFacadeState,
			        EArdaRHIResourceState::ShaderResource);
			    ASSERT_TRUE(Cmd.CopyBufferDeviceToHost(*Buffer.mValue, Readback, 0, sizeof(Pattern)));
			    EXPECT_EQ(Cmd.QueryBufferState(*Buffer.mValue).mValue.mFacadeState, EArdaRHIResourceState::CopySource);
		    }));
		ASSERT_EQ(Readback.size(), sizeof(Pattern));
		uint32_t Actual = 0;
		std::memcpy(&Actual, Readback.data(), sizeof(Actual));
		EXPECT_EQ(Actual, Pattern);

		// Wrong starting state submission is rejected without mutating persisted state
		auto WrongCmd = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
		ASSERT_TRUE(WrongCmd && WrongCmd.mValue->Open());
		WrongCmd.mValue->SetAutomaticBarriers(false);
		ASSERT_TRUE(
		    WrongCmd.mValue->BeginTrackingTextureState(*Texture.mValue, Mip0Slice0, EArdaRHIResourceState::Common));
		ASSERT_TRUE(
		    WrongCmd.mValue->SetTextureState(*Texture.mValue, Mip0Slice0, EArdaRHIResourceState::ShaderResource));
		ASSERT_TRUE(WrongCmd.mValue->Close());
		EXPECT_EQ(mDevice->ExecuteCommandList(WrongCmd.mValue).mStatus.mCode, EArdaRHIResult::InvalidState);

		ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
		    [&](IArdaRHICommandList& Cmd)
		    {
			    EXPECT_EQ(Cmd.QueryTextureState(*Texture.mValue, Mip0Slice0).mValue.mFacadeState,
			        EArdaRHIResourceState::UnorderedAccess);
			    EXPECT_EQ(Cmd.QueryBufferState(*Buffer.mValue).mValue.mFacadeState, EArdaRHIResourceState::CopySource);
		    }));
	}

	TEST_P(FArdaRHIContractGpuTest, SubmissionTokensIndirectValidationAndRecordingFailure)
	{
		for (const auto Queue : {EArdaRHIQueueType::Graphics, EArdaRHIQueueType::Compute, EArdaRHIQueueType::Copy})
		{
			if (!mDevice->IsQueueSupported(Queue))
			{
				continue;
			}
			const auto Cmd = mDevice->CreateCommandList(Queue);
			ASSERT_TRUE(Cmd && Cmd.mValue->Open() && Cmd.mValue->Close());
			const auto Sub = mDevice->ExecuteCommandList(Cmd.mValue);
			ASSERT_TRUE(Sub);
			EXPECT_TRUE(mDevice->PollSubmission(Sub.mValue));
			ASSERT_TRUE(mDevice->WaitForSubmission(Sub.mValue));
			mDevice->RunGarbageCollection();
			const auto Complete = mDevice->PollSubmission(Sub.mValue);
			ASSERT_TRUE(Complete && Complete.mValue);
			EXPECT_TRUE(mDevice->WaitForSubmission(Sub.mValue));
		}
		EXPECT_EQ(mDevice->PollSubmission(UINT64_MAX).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(mDevice->WaitForSubmission(UINT64_MAX).mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(mDevice->PollSubmission((uint64_t(1) << 59) - 1).mStatus.mCode, EArdaRHIResult::InvalidArgument);

		// Misaligned indirect arguments & overflowing ray dispatch
		FArdaRHIBufferDesc IndDesc;
		IndDesc.mByteSize = 128;
		IndDesc.mUsage = EArdaRHIBufferUsage::Indirect;
		const auto IndBuf = mDevice->CreateBuffer(IndDesc);
		const auto Cmd = mDevice->CreateCommandList();
		ASSERT_TRUE(IndBuf && Cmd && Cmd.mValue->Open());
		ASSERT_TRUE(Cmd.mValue->SetBufferState(*IndBuf.mValue, EArdaRHIResourceState::IndirectArgument));
		for (uint64_t Offset : {1u, 2u, 3u})
		{
			EXPECT_EQ(Cmd.mValue->DrawIndirect(*IndBuf.mValue, Offset).mCode, EArdaRHIResult::InvalidArgument);
			EXPECT_EQ(Cmd.mValue->DrawIndexedIndirect(*IndBuf.mValue, Offset).mCode, EArdaRHIResult::InvalidArgument);
			EXPECT_EQ(Cmd.mValue->DispatchIndirect(*IndBuf.mValue, Offset).mCode, EArdaRHIResult::InvalidArgument);
			if (mDevice->GetFeatures()->Supports("ray-tracing.indirect-dispatch"))
			{
				EXPECT_EQ(Cmd.mValue->DispatchRaysIndirect(*IndBuf.mValue, Offset).mCode,
				    EArdaRHIResult::InvalidArgument);
			}
		}
		for (uint32_t Pad : {1u, 2u, 3u})
		{
			EXPECT_EQ(Cmd.mValue->DrawIndirect(*IndBuf.mValue, 0, 2, 16 + Pad).mCode, EArdaRHIResult::InvalidArgument);
			EXPECT_EQ(Cmd.mValue->DrawIndexedIndirect(*IndBuf.mValue, 0, 2, 20 + Pad).mCode,
			    EArdaRHIResult::InvalidArgument);
		}
		if (mDevice->GetFeatures()->Supports("ray-tracing.pipeline"))
		{
			EXPECT_EQ(Cmd.mValue->DispatchRays(1u << 31, 1u << 31, 4).mCode, EArdaRHIResult::InvalidArgument);
			EXPECT_EQ(Cmd.mValue->DispatchRays(UINT32_MAX, UINT32_MAX, UINT32_MAX).mCode,
			    EArdaRHIResult::InvalidArgument);
		}
		ASSERT_TRUE(Cmd.mValue->Close());
		ASSERT_TRUE(mDevice->ExecuteCommandList(Cmd.mValue));
		ASSERT_TRUE(mDevice->WaitForIdle());

		// Recording failure blocks submission until Reset
		const auto FailCmd = mDevice->CreateCommandList();
		ASSERT_TRUE(FailCmd && FailCmd.mValue->Open());
		FailCmd.mValue->SetPushConstants(nullptr, sizeof(uint32_t));
		EXPECT_EQ(FailCmd.mValue->Close().mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(mDevice->ExecuteCommandList(FailCmd.mValue).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(mDevice->ExecuteCommandLists({FailCmd.mValue}, EArdaRHIQueueType::Graphics).mStatus.mCode,
		    EArdaRHIResult::InvalidArgument);
		ASSERT_TRUE(FailCmd.mValue->Reset() && FailCmd.mValue->Close());
		const auto Recovered = mDevice->ExecuteCommandList(FailCmd.mValue);
		ASSERT_TRUE(Recovered && mDevice->WaitForSubmission(Recovered.mValue));
	}

	TEST_P(FArdaRHIContractGpuTest, CommandListRetainsDeviceAfterBackendShutdown)
	{
		auto Cmd = mDevice->CreateCommandList();
		ASSERT_TRUE(Cmd);
		auto* Device = mDevice.Get();
		mDevice.Reset();
		ShutdownBackend();
		ASSERT_EQ(Cmd.mValue->GetDevice(), Device);

		FArdaRHIBufferDesc Desc;
		Desc.mUsage = EArdaRHIBufferUsage::None;
		Desc.mByteSize = sizeof(uint32_t);
		const auto Buffer = Device->CreateBuffer(Desc);
		ASSERT_TRUE(Buffer && Cmd.mValue->Open());
		constexpr uint32_t Expected = 0xBA51C123;
		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(Cmd.mValue->WriteBuffer(*Buffer.mValue, &Expected, sizeof(Expected)));
		ASSERT_TRUE(Cmd.mValue->CopyBufferDeviceToHost(*Buffer.mValue, Readback));
		ASSERT_TRUE(Cmd.mValue->Close());
		const auto Sub = Device->ExecuteCommandList(Cmd.mValue);
		ASSERT_TRUE(Sub && Device->WaitForSubmission(Sub.mValue));
		ASSERT_EQ(Readback.size(), sizeof(Expected));
		EXPECT_EQ(std::memcmp(Readback.data(), &Expected, sizeof(Expected)), 0);
	}

	TEST_P(FArdaRHIContractGpuTest, SamplerCacheIntegerClearsAndBindlessRegressions)
	{
		// Signed-zero sampler cache equivalence
		FArdaRHISamplerDesc SampDesc;
		SampDesc.mMipBias = 0.0f;
		auto Pos = mDevice->CreateSampler(SampDesc);
		SampDesc.mMipBias = -0.0f;
		auto Neg = mDevice->CreateSampler(SampDesc);
		ASSERT_TRUE(Pos && Neg);
		EXPECT_EQ(Pos.mValue.Get(), Neg.mValue.Get());

		// Integer buffer clear preserves state and fills all words
		FArdaRHIBufferDesc BufDesc;
		BufDesc.mByteSize = 1024;
		BufDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		BufDesc.mInitialState = EArdaRHIResourceState::Common;
		auto Buffer = mDevice->CreateBuffer(BufDesc);
		ASSERT_TRUE(Buffer);
		eastl::vector<uint8_t> BufReadback;
		ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
		    [&](IArdaRHICommandList& Cmd)
		    {
			    ASSERT_TRUE(Cmd.ClearBufferUInt(*Buffer.mValue, 0x12345678u));
			    auto State = Cmd.QueryBufferState(*Buffer.mValue);
			    ASSERT_TRUE(State && State.mValue.IsConsistent());
			    EXPECT_EQ(State.mValue.mFacadeState, BufDesc.mInitialState);
			    ASSERT_TRUE(Cmd.CopyBufferDeviceToHost(*Buffer.mValue, BufReadback, 0, BufDesc.mByteSize));
		    }));
		ASSERT_EQ(BufReadback.size(), BufDesc.mByteSize);
		for (size_t Off = 0; Off < BufReadback.size(); Off += sizeof(uint32_t))
		{
			uint32_t Val = 0;
			std::memcpy(&Val, BufReadback.data() + Off, sizeof(Val));
			EXPECT_EQ(Val, 0x12345678u) << Off;
		}

		// Integer texture clear honors mip and array range
		FArdaRHITextureDesc TexDesc;
		TexDesc.mWidth = TexDesc.mHeight = 8;
		TexDesc.mMipLevels = TexDesc.mArraySize = 2;
		TexDesc.mDimension = EArdaRHITextureDimension::Texture2DArray;
		TexDesc.mFormat = EArdaRHIFormat::R32UInt;
		TexDesc.mUsage = EArdaRHITextureUsage::UnorderedAccess;
		TexDesc.mInitialState = EArdaRHIResourceState::Common;
		auto Texture = mDevice->CreateTexture(TexDesc);
		auto Staging = mDevice->CreateStagingTexture({TexDesc, EArdaRHICpuAccess::Read, {}});
		ASSERT_TRUE(Texture && Staging);
		ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
		    [&](IArdaRHICommandList& Cmd)
		    {
			    ASSERT_TRUE(Cmd.ClearTextureUInt(*Texture.mValue, {}, 0x10203040u));
			    ASSERT_TRUE(Cmd.ClearTextureUInt(*Texture.mValue, {1, 1, 1, 1}, 0xabcdef12u));
			    auto State = Cmd.QueryTextureState(*Texture.mValue, {});
			    ASSERT_TRUE(State && State.mValue.IsConsistent());
			    EXPECT_EQ(State.mValue.mFacadeState, TexDesc.mInitialState);
			    for (uint32_t S = 0; S < 2; ++S)
			    {
				    for (uint32_t M = 0; M < 2; ++M)
				    {
					    FArdaRHITextureSlice Region;
					    Region.mMipLevel = M;
					    Region.mArraySlice = S;
					    Region.mWidth = TexDesc.mWidth >> M;
					    Region.mHeight = TexDesc.mHeight >> M;
					    Region.mDepth = 1;
					    ASSERT_TRUE(Cmd.CopyTextureToStaging(*Staging.mValue, Region, *Texture.mValue, Region));
				    }
			    }
		    }));
		for (uint32_t S = 0; S < 2; ++S)
		{
			for (uint32_t M = 0; M < 2; ++M)
			{
				FArdaRHITextureSlice MapRegion;
				MapRegion.mMipLevel = M;
				MapRegion.mArraySlice = S;
				auto Map = mDevice->MapStagingTexture(Staging.mValue, MapRegion, EArdaRHICpuAccess::Read);
				ASSERT_TRUE(Map);
				for (uint32_t Y = 0; Y < (TexDesc.mHeight >> M); ++Y)
				{
					for (uint32_t X = 0; X < (TexDesc.mWidth >> M); ++X)
					{
						uint32_t Val = 0;
						std::memcpy(&Val,
						    static_cast<const uint8_t*>(Map.mValue.mData) + Y * Map.mValue.mRowPitch + X * sizeof(Val),
						    sizeof(Val));
						EXPECT_EQ(Val, M == 1 && S == 1 ? 0xabcdef12u : 0x10203040u);
					}
				}
				ASSERT_TRUE(mDevice->UnmapStagingTexture(Staging.mValue));
			}
		}

		// Unbounded sampler capacity & replacement versions
		const auto Features = mDevice->GetFeatures();
		if (Features->Supports("descriptor.unbounded-arrays"))
		{
			const auto SamplerCap = static_cast<uint32_t>(Features->GetValueOr("descriptor.sampler-capacity", 0));
			FArdaRHIBindlessLayoutDesc BindDesc;
			BindDesc.mVisibility = EArdaRHIShaderStage::Compute;
			BindDesc.mbUnbounded = true;
			BindDesc.mLayoutType = EArdaRHIBindlessLayoutType::MutableSampler;
			BindDesc.mRegisterSpaces.push_back({0, 1, EArdaRHIBindingType::Sampler});
			auto Layout = mDevice->CreateBindlessLayout(BindDesc);
			ASSERT_TRUE(Layout);
			EXPECT_EQ(Layout.mValue->GetDesc().mItems.front().mArraySize, SamplerCap);
			EXPECT_EQ(Layout.mValue->GetBindlessDesc()->mMaxCapacity, SamplerCap);
			auto Table = mDevice->CreateDescriptorTable(Layout.mValue);
			ASSERT_TRUE(Table);
			FArdaRHIBindingItem Item;
			Item.mType = EArdaRHIBindingType::Sampler;
			Item.mArrayElement = SamplerCap - 1;
			Item.mResource = FArdaRHIResourceRef(Pos.mValue.Get());
			for (uint32_t V = 0; V < 3; ++V)
			{
				ASSERT_TRUE(mDevice->WriteDescriptorTable(Table.mValue, Item));
			}
			BindDesc.mMaxCapacity = SamplerCap + 1;
			EXPECT_EQ(mDevice->CreateBindlessLayout(BindDesc).mStatus.mCode, EArdaRHIResult::InvalidArgument);
		}

		// Persistent pipeline key distinguishes bindless layout ABI
		if (Features->Supports("descriptor.direct-resource-heap-indexing"))
		{
			auto Shader = test_helpers::LoadShaderArtifact(*mDevice,
			    ARDA_BACKEND_TEST_SHADER_DIR,
			    GetParam(),
			    "ArdaShaderStructTest",
			    "ShaderStructTestCS",
			    EArdaRHIShaderStage::Compute);
			ASSERT_TRUE(Shader) << Shader.mStatus.mMessage.c_str();
			FArdaRHIBindlessLayoutDesc Desc;
			Desc.mVisibility = EArdaRHIShaderStage::Compute;
			Desc.mMaxCapacity = 4;
			Desc.mLayoutType = EArdaRHIBindlessLayoutType::MutableSrvUavCbv;
			Desc.mRegisterSpaces.push_back({0, 1, EArdaRHIBindingType::StructuredBufferUAV});
			auto ConventionalLayout = mDevice->CreateBindlessLayout(Desc);
			Desc.mbDirectHeapIndexing = true;
			auto DirectLayout = mDevice->CreateBindlessLayout(Desc);
			ASSERT_TRUE(ConventionalLayout && DirectLayout);
			FArdaPipelineStateCache Cache(mDevice);
			FArdaComputePipelineStateInitializer Init;
			Init.mDesc.mComputeShader = Shader.mValue;
			Init.mDesc.mBindingLayouts = {ConventionalLayout.mValue};
			FArdaRHIComputePipelineRef Conventional, Direct;
			ASSERT_TRUE(Cache.GetOrCreateCompute(Init, Conventional));
			Init.mDesc.mBindingLayouts = {DirectLayout.mValue};
			ASSERT_TRUE(Cache.GetOrCreateCompute(Init, Direct));
			EXPECT_NE(Conventional->GetDesc().mPersistentCacheKey, Direct->GetDesc().mPersistentCacheKey);
		}
	}

	TEST_P(FArdaRHIContractGpuTest, PackedShaderMatricesAndReversedDeviceZ)
	{
		struct alignas(16) FArdaMatrixShaderConstants
		{
			FArdaShaderMatrix4f mModelToClip;
			FArdaShaderMatrix3f mNormalToWorld;
			FArdaShaderCameraMatrices mCamera;
			float mPosition[4];
			float mNormal[4];
			float mViewDepths[4];
		};

		static_assert(offsetof(FArdaMatrixShaderConstants, mNormalToWorld) == 64);
		static_assert(offsetof(FArdaMatrixShaderConstants, mCamera) == 112);
		static_assert(offsetof(FArdaMatrixShaderConstants, mPosition) == 240);
		static_assert(sizeof(FArdaMatrixShaderConstants) == 288);

		auto Shader = test_helpers::LoadShaderArtifact(*mDevice,
		    ARDA_BACKEND_TEST_SHADER_DIR,
		    GetParam(),
		    "ArdaMatrixInterop",
		    "MatrixInteropCS",
		    EArdaRHIShaderStage::Compute);
		ASSERT_TRUE(Shader) << Shader.mStatus.mMessage.c_str();

		FArdaModelMatrix Model;
		Model << 2.f, 0.3f, -0.2f, 1.5f, -0.1f, 0.75f, 0.4f, -2.f, 0.2f, -0.35f, 1.5f, 4.f, 0.f, 0.f, 0.f, 1.f;
		FArdaCameraMatrices Camera;
		Camera.mWorldToView = MakeArdaViewMatrix({3.f, -2.f, -4.f}, {-0.2f, 0.1f, 1.f}, {0.f, 1.f, 0.f});
		constexpr float Near = 0.2f, Far = 100.f;
		Camera.mViewToClip = MakeArdaPerspectiveProjection(0.9f, 1.7f, Near, Far);
		const FArdaMatrix4f ModelToClip = Camera.GetWorldToClip() * Model;
		const FArdaNormalMatrix NormalToWorld = MakeArdaNormalMatrix(Model);
		const FArdaVector4f Position{2.f, -1.f, 9.f, 1.f};
		const FArdaVector3f Normal{0.3f, 0.7f, -0.2f};
		FArdaMatrixShaderConstants Data{};
		Data.mModelToClip = PackArdaShaderMatrix(ModelToClip);
		Data.mNormalToWorld = PackArdaShaderMatrix(NormalToWorld);
		Data.mCamera = PackArdaShaderCameraMatrices(Camera);
		std::memcpy(Data.mPosition, Position.data(), sizeof(Data.mPosition));
		std::memcpy(Data.mNormal, Normal.data(), sizeof(float) * 3);
		Data.mViewDepths[0] = Near;
		Data.mViewDepths[1] = Far;
		Data.mViewDepths[2] = 5.f;
		Data.mViewDepths[3] = 29.f;

		FArdaRHIBufferDesc ConstDesc;
		ConstDesc.mByteSize = 512;
		ConstDesc.mUsage = EArdaRHIBufferUsage::Constant;
		FArdaRHIBufferDesc OutDesc;
		OutDesc.mByteSize = sizeof(float) * 16;
		OutDesc.mStructureStride = sizeof(float) * 4;
		OutDesc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess;
		auto Constants = mDevice->CreateBuffer(ConstDesc);
		auto Output = mDevice->CreateBuffer(OutDesc);
		ASSERT_TRUE(Constants && Output);

		FArdaRHIBindingLayoutDesc LayoutDesc;
		LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
		LayoutDesc.mItems = {{0, 1, EArdaRHIBindingType::ConstantBuffer},
		    {0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
		auto Layout = mDevice->CreateBindingLayout(LayoutDesc);
		ASSERT_TRUE(Layout);
		FArdaRHIBindingSetDesc SetDesc;
		SetDesc.mLayout = Layout.mValue;
		SetDesc.mItems = {{0, 0, EArdaRHIBindingType::ConstantBuffer, FArdaRHIResourceRef(Constants.mValue.Get()), {}},
		    {0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Output.mValue.Get()), {}}};
		auto Set = mDevice->CreateBindingSet(SetDesc);
		FArdaRHIComputePipelineDesc PipeDesc;
		PipeDesc.mComputeShader = Shader.mValue;
		PipeDesc.mBindingLayouts = {Layout.mValue};
		auto Pipeline = mDevice->CreateComputePipeline(PipeDesc);
		ASSERT_TRUE(Set && Pipeline);

		eastl::vector<uint8_t> Readback;
		ASSERT_TRUE(test_helpers::SubmitAndWait(
		    *mDevice,
		    [&](IArdaRHICommandList& Cmd)
		    {
			    ASSERT_TRUE(Cmd.WriteBuffer(*Constants.mValue, &Data, sizeof(Data)));
			    ASSERT_TRUE(Cmd.SetBufferState(*Constants.mValue, EArdaRHIResourceState::ConstantBuffer));
			    ASSERT_TRUE(Cmd.SetBufferState(*Output.mValue, EArdaRHIResourceState::UnorderedAccess));
			    FArdaRHIComputeState State;
			    State.mPipeline = Pipeline.mValue;
			    State.mBindings = {Set.mValue};
			    ASSERT_TRUE(Cmd.SetComputeState(State));
			    Cmd.Dispatch(1, 1, 1);
			    ASSERT_TRUE(Cmd.CopyBufferDeviceToHost(*Output.mValue, Readback, 0, OutDesc.mByteSize));
		    },
		    EArdaRHIQueueType::Compute));
		ASSERT_EQ(Readback.size(), OutDesc.mByteSize);
		float Actual[4][4];
		std::memcpy(Actual, Readback.data(), sizeof(Actual));
		const FArdaVector4f ExpectedClip = ModelToClip * Position;
		const FArdaVector4f ExpectedCamera = Camera.GetWorldToClip() * Position;
		const FArdaVector3f ExpectedNormal = (NormalToWorld * Normal).normalized();
		for (int I = 0; I < 4; ++I)
		{
			EXPECT_NEAR(Actual[0][I], ExpectedClip[I], 2e-5f);
			EXPECT_NEAR(Actual[2][I], ExpectedCamera[I], 2e-5f);
		}
		for (int I = 0; I < 3; ++I)
		{
			EXPECT_NEAR(Actual[1][I], ExpectedNormal[I], 2e-6f);
			const FArdaVector4f Clip = Camera.mViewToClip * FArdaVector4f{0, 0, Data.mViewDepths[I], 1};
			EXPECT_NEAR(Actual[3][I], Clip.z() / Clip.w(), 1e-6f);
		}
		EXPECT_FLOAT_EQ(Actual[1][3], 0.f);
		EXPECT_NEAR(Actual[3][0], ArdaDeviceZNear, 1e-6f);
		EXPECT_NEAR(Actual[3][1], ArdaDeviceZFar, 1e-6f);
		EXPECT_GT(Actual[3][0], Actual[3][2]);
		EXPECT_GT(Actual[3][2], Actual[3][1]);
		EXPECT_FLOAT_EQ(Actual[3][3], 29.f);
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(NativeProviders, FArdaRHIContractGpuTest);
}

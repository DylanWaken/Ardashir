/** @file ArdaGraphTestHelpers.h
 * Shared buffer/texture builders, edit/compile/reject helpers, and shader prep for ArdaGraphTests.
 */
#pragma once

#include "ArdaDependencyGraph.h"
#include "ArdaTestFakes.h"
#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"

#include <gtest/gtest.h>
#include <cstring>

namespace arda::graph_test_helpers
{
	[[nodiscard]] inline FArdaRHIBufferDesc MakeGraphBufferDesc(uint64_t Bytes = 256,
	    EArdaRHIBufferUsage Usage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource,
	    uint32_t Stride = 0)
	{
		FArdaRHIBufferDesc Desc;
		Desc.mByteSize = Bytes;
		Desc.mStructureStride = Stride;
		Desc.mUsage = Usage;
		return Desc;
	}

	[[nodiscard]] inline FArdaRHITextureDesc MakeGraphTextureDesc(uint32_t W = 4,
	    uint32_t H = 4,
	    EArdaRHIFormat Format = EArdaRHIFormat::RGBA8UNorm,
	    EArdaRHITextureUsage Usage = EArdaRHITextureUsage::AutoDeduction,
	    uint32_t Mips = 1,
	    uint32_t Layers = 1,
	    EArdaRHITextureDimension Dim = EArdaRHITextureDimension::Texture2D)
	{
		FArdaRHITextureDesc Desc;
		Desc.mWidth = W;
		Desc.mHeight = H;
		Desc.mMipLevels = Mips;
		Desc.mArraySize = Layers;
		Desc.mDimension = Dim;
		Desc.mFormat = Format;
		Desc.mUsage = Usage;
		return Desc;
	}

	inline FArdaGraphBuffer AllocTestBuffer(FArdaGraphEdit& Edit,
	    const char* Name,
	    uint64_t Bytes = 256,
	    EArdaRHIBufferUsage Usage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource,
	    uint32_t Stride = 0)
	{
		const auto Created = AllocateBuffer(Edit, MakeGraphBufferDesc(Bytes, Usage, Stride), Name);
		EXPECT_TRUE(Created) << Edit.GetStatus().mMessage.c_str();
		return Created;
	}

	inline FArdaGraphTexture AllocTestTexture(FArdaGraphEdit& Edit,
	    const char* Name,
	    const FArdaRHITextureDesc& Desc = MakeGraphTextureDesc())
	{
		const auto Created = AllocateTexture(Edit, Desc, Name);
		EXPECT_TRUE(Created) << Edit.GetStatus().mMessage.c_str();
		return Created;
	}

	[[nodiscard]] inline FArdaRHIBufferRef MakeFakeTestBuffer(uint64_t Bytes = 256,
	    EArdaRHIBufferUsage Usage = EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess,
	    const void* Identity = nullptr,
	    bool bKnownAlloc = false,
	    uint64_t AllocSize = 65536)
	{
		auto* Buf = new FArdaFakeBuffer(MakeGraphBufferDesc(Bytes, Usage), Identity);
		if (bKnownAlloc)
		{
			Buf->mAllocationInfo = {Identity, AllocSize, true};
		}
		return FArdaRHIBufferRef(Buf);
	}

	[[nodiscard]] inline FArdaRHITextureRef MakeFakeTestTexture(const FArdaRHITextureDesc& Desc)
	{
		return FArdaRHITextureRef(new FArdaFakeTexture(Desc));
	}

	[[nodiscard]] inline FArdaRHIAccelStructRef MakeFakeTestAS(const void* Identity,
	    const FArdaRHIBufferRef& Input = {},
	    uint64_t AllocSize = 131072)
	{
		FArdaRHIAccelStructDesc Desc;
		if (Input)
		{
			FArdaRHIRayTracingGeometryDesc Geom;
			Geom.mVertexOrAABBBuffer = Input;
			Geom.mIndexBuffer = Input;
			Desc.mBottomLevelGeometries = {Geom};
		}
		auto* As = new FArdaFakeAccelStruct(Desc, 256, false);
		As->mPhysicalIdentity = Identity;
		As->mAllocationInfo = {Identity, AllocSize, true};
		return FArdaRHIAccelStructRef(As);
	}

	[[nodiscard]] inline eastl::vector<uint8_t> MakePatternBytes(size_t ByteCount)
	{
		eastl::vector<uint8_t> Bytes(ByteCount);
		for (size_t I = 0; I < ByteCount; ++I)
		{
			Bytes[I] = static_cast<uint8_t>((I * 37 + I / 11) % 251);
		}
		return Bytes;
	}

	template <typename TFn>
	inline FArdaRHIStatus EditAndCommit(FArdaDependencyGraph& Graph, TFn&& BuildFn)
	{
		FArdaGraphEdit Edit(Graph);
		if (!Edit.GetStatus())
		{
			return Edit.GetStatus();
		}
		BuildFn(Edit);
		return Edit.Commit();
	}

	template <typename TFn>
	inline FArdaRHIStatus EditAndCompile(FArdaDependencyGraph& Graph, TFn&& BuildFn)
	{
		if (auto Status = EditAndCommit(Graph, eastl::forward<TFn>(BuildFn)); !Status)
		{
			return Status;
		}
		return Graph.Compile();
	}

	template <typename TFn>
	inline FArdaRHIStatus ExpectRejectedEdit(FArdaDependencyGraph& Graph, TFn&& RecordFn)
	{
		FArdaGraphEdit Edit(Graph);
		EXPECT_TRUE(Edit.GetStatus());
		EXPECT_FALSE(RecordFn(Edit));
		const auto Status = Edit.GetStatus();
		EXPECT_FALSE(Status);
		EXPECT_FALSE(Edit.Commit());
		EXPECT_TRUE(Edit.Cancel());
		return Status;
	}

	template <class TOp, class TParams>
	inline void ExpectRejectedOp(FArdaDependencyGraph& Graph,
	    const TOp& Invoke,
	    TParams Params,
	    const eastl::string& Name = {})
	{
		ExpectRejectedEdit(Graph,
		    [&](FArdaGraphEdit& Edit)
		    {
			    return Invoke(Edit, eastl::move(Params), Name);
		    });
	}

	struct FArdaPreparedTestShaderState
	{
		FArdaGlobalShaderMap mShaders;
		FArdaInductorPipelineContribution mStage;
		FArdaRHIInputLayoutRef mInputLayout;
	};

	template <class TShader>
	inline TArdaRHIResult<eastl::shared_ptr<const FArdaPreparedTestShaderState>> PrepareTestShader(
	    FArdaRHIDeviceRef Device,
	    FArdaRHIInputLayoutRef InputLayout = {})
	{
		auto State = eastl::make_shared<FArdaPreparedTestShaderState>();
		if (!State->mShaders.Initialize(Device))
		{
			const auto Errors = State->mShaders.GetDiagnostics();
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			        Errors.empty() ? "Test shader initialization failed." : Errors.back().mMessage.c_str())};
		}
		const auto* Compiled = State->mShaders.Find(TShader::GetStaticType());
		if (!Compiled)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Test shader is missing.")};
		}
		State->mStage.mShader = Compiled->GetShader();
		State->mStage.mBindingLayouts = Compiled->GetBindingLayouts();
		State->mInputLayout = eastl::move(InputLayout);
		return {eastl::move(State), {}};
	}

	[[nodiscard]] inline FArdaDependencyShaderValue MakeUintShaderValue(const char* Member, uint32_t Value)
	{
		FArdaDependencyShaderValue Out;
		Out.mMember = Member;
		Out.mBytes.resize(sizeof(Value));
		std::memcpy(Out.mBytes.data(), &Value, sizeof(Value));
		return Out;
	}

	class FArdaFakeBindingLayout final
	    : public TArdaFakeRHIResource<IArdaRHIBindingLayout, EArdaRHIResourceType::BindingLayout>
	{
	public:
		explicit FArdaFakeBindingLayout(FArdaRHIBindingLayoutDesc Desc)
		    : TArdaFakeRHIResource("TestBindingLayout"),
		      mDesc(eastl::move(Desc))
		{
		}

		const FArdaRHIBindingLayoutDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

	private:
		FArdaRHIBindingLayoutDesc mDesc;
	};

	[[nodiscard]] inline FArdaRHIBindingLayoutRef MakeContractBindingLayout(
	    const FArdaShaderParameterMetadata& Metadata)
	{
		eastl::vector<FArdaRHIBindingLayoutDesc> Descs;
		EXPECT_TRUE(Metadata.BuildBindingLayoutDescs(Descs));
		return FArdaRHIBindingLayoutRef(new FArdaFakeBindingLayout(Descs.front()));
	}
}

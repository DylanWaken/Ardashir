/** Unified descriptor visitor for in-process and persistent pipeline hashing. */
#pragma once

#include "RHI/Pipelines/ArdaRHIComputePipeline.h"
#include "RHI/Pipelines/ArdaRHIFixedFunctionStates.h"
#include "RHI/Pipelines/ArdaRHIGraphicsPipeline.h"
#include "RHI/Pipelines/ArdaRHIMeshletPipeline.h"
#include "RHI/Pipelines/ArdaRHIRayTracingPipeline.h"
#include "RHI/Pipelines/ArdaRHIWorkGraphPipeline.h"
#include "RHI/Resources/ArdaHash.h"
#include "RHI/Resources/ArdaRHIRef.h"
#include "RHI/Shaders/ArdaRHIBindingLayout.h"
#include "RHI/Shaders/ArdaRHIInputLayout.h"
#include "RHI/Shaders/ArdaRHIShader.h"

#include <EASTL/type_traits.h>
#include <EASTL/vector.h>

namespace arda
{
	class FArdaInProcessPipelineHasher
	{
	public:
		template <typename T>
		void Add(const T& Value) noexcept
		{
			ArdaHashCombine(mHash, Value);
		}

		template <typename T>
		void AddEnum(T Value) noexcept
		{
			ArdaHashCombine(mHash, static_cast<uint64_t>(Value));
		}

		void AddString(const eastl::string& Value) noexcept
		{
			ArdaHashString(mHash, Value);
		}

		void AddShader(const FArdaRHIShaderRef& Shader) noexcept
		{
			ArdaHashCombine(mHash, reinterpret_cast<uintptr_t>(Shader.Get()));
		}

		void AddBindingLayout(const FArdaRHIBindingLayoutRef& Layout) noexcept
		{
			ArdaHashCombine(mHash, reinterpret_cast<uintptr_t>(Layout.Get()));
		}

		void AddInputLayout(const FArdaRHIInputLayoutRef& Layout) noexcept
		{
			ArdaHashCombine(mHash, reinterpret_cast<uintptr_t>(Layout.Get()));
		}

		void AddTag(uint64_t) noexcept
		{
		}

		size_t Finish() const noexcept
		{
			return mHash;
		}

	private:
		size_t mHash = 0;
	};

	class FArdaStablePipelineHasher
	{
	public:
		template <typename T,
		    eastl::enable_if_t<eastl::is_integral_v<T> && !eastl::is_same_v<eastl::remove_cv_t<T>, bool>, int> = 0>
		void Add(T Value) noexcept
		{
			AppendArdaFnv1a64LittleEndian(mHash, static_cast<uint64_t>(Value));
		}

		void Add(bool Value) noexcept
		{
			AppendArdaFnv1a64LittleEndian(mHash, Value ? 1u : 0u);
		}

		template <typename T>
		void AddEnum(T Value) noexcept
		{
			AppendArdaFnv1a64LittleEndian(mHash, static_cast<uint64_t>(Value));
		}

		void AddString(const eastl::string& Value) noexcept
		{
			Add(Value.size());
			AppendArdaFnv1a64(mHash, Value.data(), Value.size());
		}

		void AddShader(const FArdaRHIShaderRef& Shader) noexcept
		{
			Add(Shader ? Shader->GetPersistentCacheHash() : 0ull);
		}

		void AddBindingLayout(const FArdaRHIBindingLayoutRef& Layout) noexcept
		{
			if (!Layout)
			{
				Add(0u);
				return;
			}
			Add(1u);
			const auto& Desc = Layout->GetDesc();
			const auto* Bindless = Layout->GetBindlessDesc();
			Add(Bindless != nullptr);
			if (Bindless)
			{
				Bindless->VisitSemantics(
				    [this](uint64_t Value)
				    {
					    Add(Value);
				    });
			}
			AddEnum(Desc.mVisibility);
			Add(Desc.mRegisterSpace);
			Add(Desc.mbRegisterSpaceIsDescriptorSet);
			Add(Desc.mItems.size());
			for (const auto& Item : Desc.mItems)
			{
				Add(Item.mSlot);
				Add(Item.mArraySize);
				AddEnum(Item.mType);
			}
		}

		void AddInputLayout(const FArdaRHIInputLayoutRef& Layout) noexcept
		{
			if (!Layout)
			{
				Add(0u);
				return;
			}
			Add(1u);
			const auto& Desc = Layout->GetDesc();
			Add(Desc.mAttributes.size());
			for (const auto& Attribute : Desc.mAttributes)
			{
				AddString(Attribute.mSemanticName);
				AddEnum(Attribute.mFormat);
				Add(Attribute.mArraySize);
				Add(Attribute.mBufferIndex);
				Add(Attribute.mOffset);
				Add(Attribute.mElementStride);
				Add(Attribute.mbInstanced);
			}
		}

		void AddTag(uint64_t Tag) noexcept
		{
			Add(Tag);
		}

		uint64_t Finish() const noexcept
		{
			return FinishArdaPersistentHash(mHash);
		}

	private:
		uint64_t mHash = ArdaFnv1a64OffsetBasis;
	};

	template <typename Hasher>
	void VisitBindingLayouts(Hasher& Hash, const eastl::vector<FArdaRHIBindingLayoutRef>& Layouts) noexcept
	{
		Hash.Add(Layouts.size());
		for (const auto& Layout : Layouts)
		{
			Hash.AddBindingLayout(Layout);
		}
	}

	template <typename Hasher, typename PipelineDesc>
	void VisitRasterFixedFunctionState(Hasher& Hash, const PipelineDesc& Desc) noexcept
	{
		Hash.Add(Desc.mBlendState.mbAlphaToCoverage);
		for (const auto& Target : Desc.mBlendState.mTargets)
		{
			Hash.Add(Target.mbEnable);
			Hash.AddEnum(Target.mSourceColor);
			Hash.AddEnum(Target.mDestinationColor);
			Hash.AddEnum(Target.mSourceAlpha);
			Hash.AddEnum(Target.mDestinationAlpha);
		}
		Hash.AddEnum(Desc.mRasterState.mFillMode);
		Hash.AddEnum(Desc.mRasterState.mCullMode);
		Hash.Add(Desc.mRasterState.mbFrontCounterClockwise);
		Hash.Add(Desc.mRasterState.mbDepthClip);
		Hash.Add(Desc.mRasterState.mbScissor);
		Hash.Add(Desc.mDepthStencilState.mbDepthTest);
		Hash.Add(Desc.mDepthStencilState.mbDepthWrite);
		Hash.AddEnum(Desc.mDepthStencilState.mDepthFunc);
		Hash.Add(Desc.mColorFormats.size());
		for (auto Format : Desc.mColorFormats)
		{
			Hash.AddEnum(Format);
		}
		Hash.AddEnum(Desc.mDepthFormat);
		Hash.Add(Desc.mSampleCount);
	}

	template <typename Hasher>
	void VisitPipelineDesc(Hasher& Hash, const FArdaRHIComputePipelineDesc& Desc) noexcept
	{
		Hash.AddTag(0x434F4D50555445ull);
		Hash.AddShader(Desc.mComputeShader);
		VisitBindingLayouts(Hash, Desc.mBindingLayouts);
		if (!Desc.mExtension.mId.empty())
		{
			Hash.AddString(Desc.mExtension.mId);
			Hash.Add(Desc.mExtension.mArguments.size());
			for (const auto Word : Desc.mExtension.mArguments)
			{
				Hash.Add(Word);
			}
		}
	}

	template <typename Hasher>
	void VisitPipelineDesc(Hasher& Hash, const FArdaRHIGraphicsPipelineDesc& Desc) noexcept
	{
		Hash.AddTag(0x47524150484943ull);
		Hash.AddEnum(Desc.mTopology);
		Hash.Add(Desc.mPatchControlPoints);
		Hash.AddInputLayout(Desc.mInputLayout);
		Hash.AddShader(Desc.mVertexShader);
		Hash.AddShader(Desc.mHullShader);
		Hash.AddShader(Desc.mDomainShader);
		Hash.AddShader(Desc.mGeometryShader);
		Hash.AddShader(Desc.mPixelShader);
		VisitBindingLayouts(Hash, Desc.mBindingLayouts);
		VisitRasterFixedFunctionState(Hash, Desc);
	}

	template <typename Hasher>
	void VisitPipelineDesc(Hasher& Hash, const FArdaRHIMeshletPipelineDesc& Desc) noexcept
	{
		Hash.AddTag(0x4D4553484C4554ull);
		Hash.AddEnum(Desc.mTopology);
		Hash.AddShader(Desc.mAmplificationShader);
		Hash.AddShader(Desc.mMeshShader);
		Hash.AddShader(Desc.mPixelShader);
		VisitBindingLayouts(Hash, Desc.mBindingLayouts);
		VisitRasterFixedFunctionState(Hash, Desc);
	}

	template <typename Hasher>
	void VisitPipelineDesc(Hasher& Hash, const FArdaRHIRayTracingPipelineShaderDesc& Shader) noexcept
	{
		Hash.AddString(Shader.mExportName);
		Hash.AddShader(Shader.mShader);
		Hash.AddBindingLayout(Shader.mLocalBindingLayout);
	}

	template <typename Hasher>
	void VisitPipelineDesc(Hasher& Hash, const FArdaRHIRayTracingHitGroupDesc& Group) noexcept
	{
		Hash.AddString(Group.mExportName);
		Hash.AddShader(Group.mClosestHitShader);
		Hash.AddShader(Group.mAnyHitShader);
		Hash.AddShader(Group.mIntersectionShader);
		Hash.AddBindingLayout(Group.mLocalBindingLayout);
		Hash.Add(Group.mbProceduralPrimitive);
	}

	template <typename Hasher>
	void VisitPipelineDesc(Hasher& Hash, const FArdaRHIRayTracingPipelineDesc& Desc) noexcept
	{
		Hash.AddTag(0x52415954524143ull);
		Hash.Add(Desc.mShaders.size());
		for (const auto& Shader : Desc.mShaders)
		{
			VisitPipelineDesc(Hash, Shader);
		}
		Hash.Add(Desc.mHitGroups.size());
		for (const auto& Group : Desc.mHitGroups)
		{
			VisitPipelineDesc(Hash, Group);
		}
		VisitBindingLayouts(Hash, Desc.mGlobalBindingLayouts);
		Hash.Add(Desc.mMaxPayloadSize);
		Hash.Add(Desc.mMaxAttributeSize);
		Hash.Add(Desc.mMaxRecursionDepth);
		Hash.Add(Desc.mbAllowOpacityMicromaps);
	}

	template <typename Hasher>
	void VisitPipelineDesc(Hasher& Hash, const FArdaRHIWorkGraphPipelineDesc& Desc) noexcept
	{
		Hash.AddTag(0x574F524B475241ull);
		Hash.AddString(Desc.mProgramName);
		Hash.AddString(Desc.mEntryPoint);
		Hash.Add(Desc.mShaders.size());
		for (const auto& Shader : Desc.mShaders)
		{
			Hash.AddShader(Shader);
		}
		VisitBindingLayouts(Hash, Desc.mGlobalBindingLayouts);
		Hash.Add(Desc.mMaxInputRecords);
	}

	template <typename Desc>
	size_t HashPipelineDesc(const Desc& Value) noexcept
	{
		FArdaInProcessPipelineHasher Hash;
		VisitPipelineDesc(Hash, Value);
		return Hash.Finish();
	}

	template <typename Desc>
	uint64_t PersistentPipelineKey(const Desc& Value) noexcept
	{
		FArdaStablePipelineHasher Hash;
		VisitPipelineDesc(Hash, Value);
		return Hash.Finish();
	}
}

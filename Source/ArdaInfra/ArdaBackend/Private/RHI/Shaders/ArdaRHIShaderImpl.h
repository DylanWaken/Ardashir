/** Shader, binding, bindless table and shader-table facade resources. */
#pragma once

#include "RHI/Resources/ArdaRHIResourceImpl.h"
#include "RHI/Pipelines/ArdaRHIRayTracingPipeline.h"
#include "RHI/Shaders/ArdaShaderIdentity.h"
#include "RHI/Shaders/ArdaRHIShaderTable.h"
#include "RHI/Shaders/ArdaRHIDescriptorTable.h"
#include "RHI/Shaders/ArdaRHIInputLayout.h"
#include <EASTL/algorithm.h>
#include <mutex>
#include <EASTL/optional.h>

namespace arda::detail
{
	using FArdaBindingLayoutBase =
	    TArdaNativeResource<IArdaRHIBindingLayout, FArdaRHIBindingLayoutDesc, EArdaRHIResourceType::BindingLayout>;

	class FArdaBindingLayout final : public FArdaBindingLayoutBase
	{
	public:
		using FArdaBindingLayoutBase::FArdaBindingLayoutBase;

		const FArdaRHIBindlessLayoutDesc* GetBindlessDesc() const noexcept override
		{
			return mbBindless ? &mBindlessDesc : nullptr;
		}

		bool mbBindless = false;
		FArdaRHIBindlessLayoutDesc mBindlessDesc;
	};

	using FArdaBindingSet =
	    TArdaNativeResource<IArdaRHIBindingSet, FArdaRHIBindingSetDesc, EArdaRHIResourceType::BindingSet>;

	class FArdaDescriptorTable final : public FArdaResource, public IArdaRHIDescriptorTable
	{
	public:
		FArdaDescriptorTable(FArdaRHIBindingSetDesc Desc,
		    FArdaProviderObjectRef Native,
		    uint32_t Capacity,
		    uint32_t MaxCapacity,
		    const void* Owner,
		    eastl::shared_ptr<FArdaLifetimeTracker> LifetimeTracker)
		    : FArdaResource(EArdaRHIResourceType::DescriptorTable,
		          Desc.mDebugName,
		          Owner,
		          eastl::move(LifetimeTracker)),
		      mDesc(eastl::move(Desc)),
		      mNative(eastl::move(Native)),
		      mCapacity(Capacity),
		      mMaxCapacity(MaxCapacity)
		{
		}

		const FArdaRHIBindingSetDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		uint32_t GetCapacity() const noexcept override
		{
			return mCapacity;
		}

		uint32_t GetFirstDescriptorIndexInHeap() const noexcept override
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			return mNative ? mNative->GetDescriptorBaseIndex() : 0u;
		}

		FArdaProviderObjectRef GetProviderObject() const override
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			return mNative;
		}

		FArdaRHIBindingSetDesc mDesc;
		FArdaProviderObjectRef mNative;
		uint32_t mCapacity = 0;
		uint32_t mMaxCapacity = 0;
		mutable std::mutex mMutex;
	};

	class FArdaShaderTable final : public FArdaResource, public IArdaRHIShaderTable
	{
	public:
		FArdaShaderTable(FArdaRHIShaderTableDesc Desc,
		    FArdaRHIRayTracingPipelineRef Pipeline,
		    FArdaProviderObjectRef Native,
		    const void* Owner,
		    eastl::shared_ptr<FArdaLifetimeTracker> LifetimeTracker)
		    : FArdaResource(EArdaRHIResourceType::ShaderTable, Desc.mDebugName, Owner, eastl::move(LifetimeTracker)),
		      mDesc(eastl::move(Desc)),
		      mPipeline(eastl::move(Pipeline)),
		      mNative(eastl::move(Native)),
		      mRecordTypes(mDesc.mMaxEntries)
		{
		}

		const FArdaRHIShaderTableDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		uint32_t GetEntryCount() const noexcept override
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			return CountEntries();
		}

		uint32_t CountEntries() const noexcept
		{
			return static_cast<uint32_t>(eastl::count_if(mRecordTypes.begin(),
			    mRecordTypes.end(),
			    [](const auto& Type)
			    {
				    return Type.has_value();
			    }));
		}

		bool HasRayGeneration() const noexcept
		{
			return eastl::find(mRecordTypes.begin(),
			           mRecordTypes.end(),
			           EArdaRHIShaderTableRecordType::RayGeneration) != mRecordTypes.end();
		}

		FArdaProviderObjectRef GetProviderObject() const override
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			return mNative;
		}

		FArdaRHIShaderTableDesc mDesc;
		FArdaRHIRayTracingPipelineRef mPipeline;
		FArdaProviderObjectRef mNative;
		mutable std::mutex mMutex;
		eastl::vector<eastl::optional<EArdaRHIShaderTableRecordType>> mRecordTypes;
	};

	class FArdaShader final : public FArdaResource, public IArdaRHIShader
	{
	public:
		FArdaShader(const FArdaRHIShaderDesc& Desc,
		    FArdaProviderObjectRef Native,
		    const void* Owner,
		    eastl::shared_ptr<FArdaLifetimeTracker> LifetimeTracker)
		    : FArdaResource(EArdaRHIResourceType::Shader, Desc.mDebugName, Owner, eastl::move(LifetimeTracker)),
		      mStage(Desc.mStage),
		      mEntryPoint(Desc.mEntryPoint),
		      mPersistentCacheHash(PersistentShaderHash(Desc)),
		      mParameterMetadata(Desc.mParameterMetadata),
		      mNative(eastl::move(Native))
		{
		}

		EArdaRHIShaderStage GetStage() const noexcept override
		{
			return mStage;
		}

		uint64_t GetPersistentCacheHash() const noexcept override
		{
			return mPersistentCacheHash;
		}

		const FArdaShaderParameterMetadata* GetParameterMetadata() const noexcept override
		{
			return mParameterMetadata;
		}

		FArdaProviderObjectRef GetProviderObject() const override
		{
			return mNative;
		}

		EArdaRHIShaderStage mStage = EArdaRHIShaderStage::None;
		eastl::string mEntryPoint;
		uint64_t mPersistentCacheHash = 0;
		const FArdaShaderParameterMetadata* mParameterMetadata = nullptr;
		FArdaProviderObjectRef mNative;
	};

	class FArdaInputLayout final : public FArdaResource, public IArdaRHIInputLayout
	{
	public:
		FArdaInputLayout(FArdaRHIInputLayoutDesc Desc,
		    const void* Owner,
		    eastl::shared_ptr<FArdaLifetimeTracker> LifetimeTracker)
		    : FArdaResource(EArdaRHIResourceType::InputLayout, "InputLayout", Owner, eastl::move(LifetimeTracker)),
		      mDesc(eastl::move(Desc))
		{
		}

		const FArdaRHIInputLayoutDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		FArdaRHIInputLayoutDesc mDesc;
	};
}

/** @file ArdaTestFakes.h
 * Reusable fake RHI resources and provider stubs for CPU unit tests.
 */
#pragma once

#include "RHI/Providers/ArdaRHIProviderDevice.h"
#include "RHI/Resources/ArdaRHIAccelerationStructures.h"
#include "RHI/Resources/ArdaRHIBuffer.h"
#include "RHI/Resources/ArdaRHITexture.h"
#include "RHI/Shaders/ArdaRHIShader.h"

#include <atomic>
#include <EASTL/functional.h>
#include <EASTL/string.h>

namespace arda
{
	// ================================
	// Ref-counted RHI resource fakes
	// ================================

	template <typename TBase, EArdaRHIResourceType ResourceType>
	class TArdaFakeRHIResource : public TBase
	{
	public:
		explicit TArdaFakeRHIResource(const char* DebugName = "")
		    : mDebugName(DebugName ? DebugName : "")
		{
		}

		void AddRef() noexcept override
		{
			mRefCount.fetch_add(1, std::memory_order_relaxed);
		}

		void Release() noexcept override
		{
			if (mRefCount.fetch_sub(1, std::memory_order_acq_rel) == 1)
			{
				delete this;
			}
		}

		[[nodiscard]] EArdaRHIResourceType GetResourceType() const noexcept override
		{
			return ResourceType;
		}

		[[nodiscard]] const char* GetDebugName() const noexcept override
		{
			return mDebugName.c_str();
		}

		[[nodiscard]] FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return mAllocationInfo;
		}

		[[nodiscard]] FArdaCudaResourceInfo GetCudaResourceInfo() const noexcept override
		{
			return mCudaInfo;
		}

		[[nodiscard]] uint32_t GetRefCount() const noexcept
		{
			return mRefCount.load(std::memory_order_relaxed);
		}

		eastl::string mDebugName;
		FArdaRHIMemoryAllocationInfo mAllocationInfo;
		FArdaCudaResourceInfo mCudaInfo;

	private:
		std::atomic<uint32_t> mRefCount{0};
	};

	class FArdaFakeShader : public TArdaFakeRHIResource<IArdaRHIShader, EArdaRHIResourceType::Shader>
	{
	public:
		explicit FArdaFakeShader(EArdaRHIShaderStage Stage,
		    const FArdaShaderParameterMetadata* Metadata = nullptr,
		    const char* DebugName = "FakeShader",
		    uint64_t CacheHash = 0)
		    : TArdaFakeRHIResource(DebugName),
		      mStage(Stage),
		      mMetadata(Metadata),
		      mCacheHash(CacheHash)
		{
		}

		[[nodiscard]] EArdaRHIShaderStage GetStage() const noexcept override
		{
			return mStage;
		}

		[[nodiscard]] const FArdaShaderParameterMetadata* GetParameterMetadata() const noexcept override
		{
			return mMetadata;
		}

		[[nodiscard]] uint64_t GetPersistentCacheHash() const noexcept override
		{
			return mCacheHash;
		}

		EArdaRHIShaderStage mStage = EArdaRHIShaderStage::Compute;
		const FArdaShaderParameterMetadata* mMetadata = nullptr;
		uint64_t mCacheHash = 0;
	};

	class FArdaFakeBuffer : public TArdaFakeRHIResource<IArdaRHIBuffer, EArdaRHIResourceType::Buffer>
	{
	public:
		explicit FArdaFakeBuffer(const FArdaRHIBufferDesc& Desc = {}, const void* PhysicalIdentity = nullptr)
		    : TArdaFakeRHIResource(Desc.mDebugName.c_str()),
		      mDesc(Desc),
		      mPhysicalIdentity(PhysicalIdentity)
		{
		}

		[[nodiscard]] const FArdaRHIBufferDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		[[nodiscard]] const void* GetPhysicalIdentity() const noexcept override
		{
			return mPhysicalIdentity ? mPhysicalIdentity : this;
		}

		FArdaRHIBufferDesc mDesc;
		const void* mPhysicalIdentity = nullptr;
	};

	class FArdaFakeTexture : public TArdaFakeRHIResource<IArdaRHITexture, EArdaRHIResourceType::Texture>
	{
	public:
		explicit FArdaFakeTexture(const FArdaRHITextureDesc& Desc = {}, const void* PhysicalIdentity = nullptr)
		    : TArdaFakeRHIResource(Desc.mDebugName.c_str()),
		      mDesc(Desc),
		      mPhysicalIdentity(PhysicalIdentity)
		{
		}

		[[nodiscard]] const FArdaRHITextureDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		[[nodiscard]] const void* GetPhysicalIdentity() const noexcept override
		{
			return mPhysicalIdentity ? mPhysicalIdentity : this;
		}

		FArdaRHITextureDesc mDesc;
		const void* mPhysicalIdentity = nullptr;
	};

	class FArdaFakeFramebuffer : public TArdaFakeRHIResource<IArdaRHIFramebuffer, EArdaRHIResourceType::Framebuffer>
	{
	public:
		explicit FArdaFakeFramebuffer(const FArdaRHIFramebufferDesc& Desc = {})
		    : TArdaFakeRHIResource("FakeFramebuffer"),
		      mDesc(Desc)
		{
		}

		[[nodiscard]] const FArdaRHIFramebufferDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		FArdaRHIFramebufferDesc mDesc;
	};

	class FArdaFakeAccelStruct : public TArdaFakeRHIResource<IArdaRHIAccelStruct, EArdaRHIResourceType::AccelStruct>
	{
	public:
		explicit FArdaFakeAccelStruct(const FArdaRHIAccelStructDesc& Desc = {},
		    uint64_t DeviceAddress = 0x1000,
		    bool bCompacted = false,
		    EArdaRHIAccelStructBuildState BuildState = EArdaRHIAccelStructBuildState::Built)
		    : TArdaFakeRHIResource(Desc.mDebugName.c_str()),
		      mDesc(Desc),
		      mDeviceAddress(DeviceAddress),
		      mbCompacted(bCompacted),
		      mBuildState(BuildState)
		{
		}

		[[nodiscard]] const FArdaRHIAccelStructDesc& GetDesc() const noexcept override
		{
			return mDesc;
		}

		[[nodiscard]] bool IsCompacted() const noexcept override
		{
			return mbCompacted;
		}

		[[nodiscard]] uint64_t GetDeviceAddress() const noexcept override
		{
			return mDeviceAddress;
		}

		[[nodiscard]] const void* GetPhysicalIdentity() const noexcept override
		{
			return mPhysicalIdentity ? mPhysicalIdentity : this;
		}

		[[nodiscard]] EArdaRHIAccelStructBuildState GetBuildState() const noexcept override
		{
			return mBuildState;
		}

		FArdaRHIAccelStructDesc mDesc;
		uint64_t mDeviceAddress = 0;
		bool mbCompacted = false;
		EArdaRHIAccelStructBuildState mBuildState = EArdaRHIAccelStructBuildState::Unbuilt;
		const void* mPhysicalIdentity = nullptr;
	};

	// ================================
	// Provider object, command-list, and device stubs
	// ================================

	class FArdaStubProviderObject : public IArdaProviderObject
	{
	public:
		explicit FArdaStubProviderObject(eastl::function<void()> OnDestroy = {})
		    : mOnDestroy(eastl::move(OnDestroy))
		{
		}

		~FArdaStubProviderObject() override
		{
			if (mOnDestroy)
			{
				mOnDestroy();
			}
		}

		[[nodiscard]] const void* GetIdentity() const noexcept override
		{
			return this;
		}

		[[nodiscard]] FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return mAllocationInfo;
		}

		[[nodiscard]] FArdaCudaResourceInfo GetCudaResourceInfo() const noexcept override
		{
			return mCudaInfo;
		}

		[[nodiscard]] uint32_t GetDescriptorBaseIndex() const noexcept override
		{
			return mDescriptorBaseIndex;
		}

		[[nodiscard]] uint64_t GetWorkGraphBackingMemorySize() const noexcept override
		{
			return mWorkGraphBackingMemorySize;
		}

		FArdaRHIMemoryAllocationInfo mAllocationInfo;
		FArdaCudaResourceInfo mCudaInfo;
		uint32_t mDescriptorBaseIndex = 0;
		uint64_t mWorkGraphBackingMemorySize = 0;
		eastl::function<void()> mOnDestroy;
	};

	/** No-op provider command list; subclasses override OnStatusCommand or individual commands. */
	class FArdaStubProviderCommandList : public IArdaProviderCommandList
	{
	public:
		virtual FArdaRHIStatus OnStatusCommand(const char*)
		{
			return {};
		}

		[[nodiscard]] bool IsOpen() const noexcept override
		{
			return mbOpen;
		}

		FArdaRHIStatus Open() override
		{
			mbOpen = true;
			return {};
		}

		FArdaRHIStatus Close() override
		{
			mbOpen = false;
			return {};
		}

		FArdaRHIStatus Reset() override
		{
			mbOpen = false;
			return {};
		}

#define ARDA_STUB_CMD_STATUS(Method, ...)                                                                              \
	FArdaRHIStatus Method(__VA_ARGS__) override                                                                        \
	{                                                                                                                  \
		return OnStatusCommand(#Method);                                                                               \
	}
		ARDA_STUB_CMD_STATUS(WriteBuffer,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const void*,
		    size_t,
		    uint64_t)
		ARDA_STUB_CMD_STATUS(CopyBuffer,
		    const FArdaProviderObjectRef&,
		    uint64_t,
		    const FArdaProviderObjectRef&,
		    uint64_t,
		    uint64_t)
		ARDA_STUB_CMD_STATUS(CopyTexture,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&)
		ARDA_STUB_CMD_STATUS(ResolveTexture,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&)
		ARDA_STUB_CMD_STATUS(CopyTextureToStaging,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIStagingTextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&)
		ARDA_STUB_CMD_STATUS(CopyTextureFromStaging,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIStagingTextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&)
		ARDA_STUB_CMD_STATUS(ClearTexture,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    const FArdaRHIColor&)
		ARDA_STUB_CMD_STATUS(ClearTextureUInt,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    uint32_t)
		ARDA_STUB_CMD_STATUS(ClearBufferUInt, const FArdaProviderObjectRef&, const FArdaRHIBufferDesc&, uint32_t)
		ARDA_STUB_CMD_STATUS(ClearDepthStencilTexture,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    bool,
		    float,
		    bool,
		    uint8_t)
		ARDA_STUB_CMD_STATUS(SetTextureState,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    EArdaRHIResourceState)
		ARDA_STUB_CMD_STATUS(SetBufferState,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    EArdaRHIResourceState)
		ARDA_STUB_CMD_STATUS(TransitionTexture,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureTransitionDesc&)
		ARDA_STUB_CMD_STATUS(TransitionBuffer,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaRHIBufferTransitionDesc&)
		ARDA_STUB_CMD_STATUS(BeginTrackingTextureState,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    EArdaRHIResourceState)
		ARDA_STUB_CMD_STATUS(BeginTrackingBufferState,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    EArdaRHIResourceState)
		ARDA_STUB_CMD_STATUS(SetUAVBarriersForTexture, const FArdaProviderObjectRef&, bool)
		ARDA_STUB_CMD_STATUS(SetUAVBarriersForBuffer, const FArdaProviderObjectRef&, bool)
		ARDA_STUB_CMD_STATUS(AliasingBarrier, const FArdaProviderObjectRef&, const FArdaProviderObjectRef&)
		ARDA_STUB_CMD_STATUS(SetAccelStructState, const FArdaProviderObjectRef&, EArdaRHIResourceState)
		ARDA_STUB_CMD_STATUS(SetGraphicsState, const FArdaProviderGraphicsState&)
		ARDA_STUB_CMD_STATUS(SetComputeState, const FArdaProviderComputeState&)
		ARDA_STUB_CMD_STATUS(DrawIndirect, const FArdaProviderObjectRef&, uint64_t, uint32_t, uint32_t)
		ARDA_STUB_CMD_STATUS(DrawIndexedIndirect, const FArdaProviderObjectRef&, uint64_t, uint32_t, uint32_t)
		ARDA_STUB_CMD_STATUS(DispatchIndirect, const FArdaProviderObjectRef&, uint64_t)
#undef ARDA_STUB_CMD_STATUS

		void SetAutomaticBarriers(bool) override
		{
		}

		void CommitBarriers() override
		{
		}

		void SetPushConstants(const void*, size_t) override
		{
		}

		void Draw(const FArdaRHIDrawArguments&) override
		{
		}

		void DrawIndexed(const FArdaRHIDrawArguments&) override
		{
		}

		void Dispatch(uint32_t, uint32_t, uint32_t) override
		{
		}

		void BeginMarker(const char*) override
		{
		}

		void EndMarker() override
		{
		}

		TArdaRHIResult<FArdaRHINativeResourceState> QueryTextureState(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&) const override
		{
			return {{}, {}};
		}

		TArdaRHIResult<FArdaRHINativeResourceState> QueryBufferState(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&) const override
		{
			return {{}, {}};
		}

		bool mbOpen = false;
	};

	/** Reject-by-default provider device stub; subclasses override only the entry points they exercise. */
	class FArdaStubProviderDevice : public IArdaRHIProviderDevice
	{
	public:
		FArdaRHICapabilities mCapabilities;
		FArdaCudaCapabilities mCuda;
		uint32_t mNativeAttempts = 0;

		[[nodiscard]] virtual FArdaRHIStatus OnUnhandledCall()
		{
			++mNativeAttempts;
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Stub provider operation unsupported.");
		}

		[[nodiscard]] const FArdaRHICapabilities& GetCapabilities() const noexcept override
		{
			return mCapabilities;
		}

		[[nodiscard]] FArdaCudaCapabilities GetCudaCapabilities() const override
		{
			return mCuda;
		}

		[[nodiscard]] EArdaRHINativeResourceType GetTextureImportType() const noexcept override
		{
			return {};
		}

		[[nodiscard]] EArdaRHINativeResourceType GetBufferImportType() const noexcept override
		{
			return {};
		}

#define ARDA_STUB_PROVIDER_OBJECT_METHOD(Method, ParamType)                                                            \
	FArdaProviderObjectResult Method(const ParamType&) override                                                        \
	{                                                                                                                  \
		return {{}, OnUnhandledCall()};                                                                                \
	}
		ARDA_STUB_PROVIDER_OBJECT_METHOD(CreateTexture, FArdaRHITextureDesc)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(CreateBuffer, FArdaRHIBufferDesc)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(CreateHeap, FArdaRHIHeapDesc)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(CreateStagingTexture, FArdaRHIStagingTextureDesc)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(ImportTexture, FArdaRHINativeTextureImportDesc)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(ImportBuffer, FArdaRHINativeBufferImportDesc)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(CreateSampler, FArdaRHISamplerDesc)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(CreateShader, FArdaRHIShaderDesc)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(CreateBindingLayout, FArdaRHIBindingLayoutDesc)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(CreateFramebuffer, FArdaProviderFramebufferCreateInfo)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(CreateGraphicsPipeline, FArdaProviderGraphicsPipelineCreateInfo)
		ARDA_STUB_PROVIDER_OBJECT_METHOD(CreateComputePipeline, FArdaProviderComputePipelineCreateInfo)
#undef ARDA_STUB_PROVIDER_OBJECT_METHOD

		TArdaRHIResult<FArdaRHIMemoryRequirements> GetTextureMemoryRequirements(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&) override
		{
			return {{}, OnUnhandledCall()};
		}

		TArdaRHIResult<FArdaRHIMemoryRequirements> GetBufferMemoryRequirements(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&) override
		{
			return {{}, OnUnhandledCall()};
		}

		FArdaRHIStatus BindTextureMemory(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaProviderObjectRef&,
		    uint64_t) override
		{
			return OnUnhandledCall();
		}

		FArdaRHIStatus BindBufferMemory(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaProviderObjectRef&,
		    uint64_t) override
		{
			return OnUnhandledCall();
		}

		FArdaProviderObjectResult CreateBindingSet(const FArdaRHIBindingSetDesc&,
		    const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderBinding>&) override
		{
			return {{}, OnUnhandledCall()};
		}

		TArdaRHIResult<FArdaRHIStagingTextureMapping> MapStagingTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureSlice&,
		    EArdaRHICpuAccess) override
		{
			return {{}, OnUnhandledCall()};
		}

		FArdaRHIStatus UnmapStagingTexture(const FArdaProviderObjectRef&) override
		{
			return OnUnhandledCall();
		}

		TArdaRHIResult<void*> MapBuffer(const FArdaProviderObjectRef&, uint64_t, size_t) override
		{
			return {{}, OnUnhandledCall()};
		}

		void UnmapBuffer(const FArdaProviderObjectRef&) noexcept override
		{
			++mNativeAttempts;
		}

		TArdaRHIResult<eastl::unique_ptr<IArdaProviderCommandList>> CreateCommandList(EArdaRHIQueueType, bool) override
		{
			return {{}, OnUnhandledCall()};
		}

		TArdaRHIResult<uint64_t> ExecuteCommandList(IArdaProviderCommandList&, EArdaRHIQueueType) override
		{
			return {{}, OnUnhandledCall()};
		}

		FArdaRHIStatus WaitForIdle() override
		{
			return {};
		}

		void RunGarbageCollection() override
		{
		}

		void FlushPipelineCache() noexcept override
		{
		}
	};
}

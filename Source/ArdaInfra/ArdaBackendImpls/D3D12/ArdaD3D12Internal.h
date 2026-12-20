#pragma once

#include "../ArdaBackendCommon.h"
#include "../ArdaSparseMapping.h"
#include "ArdaBackend.h"
#include "CUDA/ArdaCudaProviderCommands.h"
#include "RHI/Interop/ArdaExternalInterop.h"
#include "RHI/Pipelines/ArdaRHIProviderPipelineCache.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"
#include "RHI/Providers/ArdaCudaContextProvider.h"
#include "RHI/Providers/ArdaExternalDeviceProvider.h"

#if !defined(_WIN32)
#error The native D3D12 backend is Windows-only.
#endif

#include <d3d12.h>
#include <d3dx12/d3dx12_state_object.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

#include "RHI/Pipelines/ArdaRHIComputePipeline.h"

#include <EASTL/algorithm.h>
#include <EASTL/array.h>
#include <EASTL/list.h>
#include <EASTL/shared_ptr.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/vector.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace arda::d3d12_detail
{
	using namespace arda::backend_detail;
	using Microsoft::WRL::ComPtr;
	using FArdaD3D12SparseMappings = TArdaSparseMappingSet<FArdaProviderObjectRef>;

	struct FArdaD3D12SparseUpdate
	{
		uint64_t mOffset = 0;
		uint64_t mSize = 0;
		uint64_t mHeapOffset = 0;
		FArdaProviderObjectRef mHeap;
	};

	constexpr uint32_t D3D12ResourceDescriptorHeapCapacity = 65536;
	// A 2048-entry heap corrupts sampler-feedback LOD writes on NVIDIA 610.62.
	constexpr uint32_t D3D12SamplerDescriptorHeapCapacity = 1024;

	template <typename T, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE Type>
	struct alignas(void*) TArdaD3D12PipelineSubobject
	{
		D3D12_PIPELINE_STATE_SUBOBJECT_TYPE mType = Type;
		T mValue{};
	};

	struct FArdaMeshPipelineStream
	{
		TArdaD3D12PipelineSubobject<ID3D12RootSignature*, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE> mRoot;
		TArdaD3D12PipelineSubobject<D3D12_SHADER_BYTECODE, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS> mAmplificationShader;
		TArdaD3D12PipelineSubobject<D3D12_SHADER_BYTECODE, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS> mMeshShader;
		TArdaD3D12PipelineSubobject<D3D12_SHADER_BYTECODE, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS> mPixelShader;
		TArdaD3D12PipelineSubobject<D3D12_BLEND_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND> mBlend;
		TArdaD3D12PipelineSubobject<UINT, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK> mSampleMask;
		TArdaD3D12PipelineSubobject<D3D12_RASTERIZER_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER> mRasterizer;
		TArdaD3D12PipelineSubobject<D3D12_DEPTH_STENCIL_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL>
		    mDepthStencil;
		TArdaD3D12PipelineSubobject<D3D12_PRIMITIVE_TOPOLOGY_TYPE,
		    D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY>
		    mTopology;
		TArdaD3D12PipelineSubobject<D3D12_RT_FORMAT_ARRAY, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS>
		    mRenderTargets;
		TArdaD3D12PipelineSubobject<DXGI_FORMAT, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT> mDepthFormat;
		TArdaD3D12PipelineSubobject<DXGI_SAMPLE_DESC, D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC> mSampleDesc;
	};

	[[nodiscard]] inline FArdaRHIStatus D3D12Failure(const char* Message, HRESULT Result = E_FAIL)
	{
		eastl::string Text = Message ? Message : "D3D12 operation failed.";
		char Suffix[32]{};
		std::snprintf(Suffix, sizeof(Suffix), " (HRESULT 0x%08X)", static_cast<unsigned>(Result));
		Text += Suffix;
		return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Text.c_str());
	}

	[[nodiscard]] FArdaRHIStatus D3D12FailureWithInfo(ID3D12Device* Device, const char* Message, HRESULT Result);

#define ARDA_D3D12_TRY(Expr, Message)                                                                                  \
	do                                                                                                                 \
	{                                                                                                                  \
		if (const HRESULT ArdaHr_ = (Expr); FAILED(ArdaHr_))                                                           \
		{                                                                                                              \
			return D3D12Failure((Message), ArdaHr_);                                                                   \
		}                                                                                                              \
	} while (false)

#define ARDA_D3D12_TRY_RET(Type, Expr, Message)                                                                        \
	do                                                                                                                 \
	{                                                                                                                  \
		if (const HRESULT ArdaHr_ = (Expr); FAILED(ArdaHr_))                                                           \
		{                                                                                                              \
			return Fail<Type>(D3D12Failure((Message), ArdaHr_));                                                       \
		}                                                                                                              \
	} while (false)

#define ARDA_D3D12_TRY_INFO(Type, Device, Expr, Message)                                                               \
	do                                                                                                                 \
	{                                                                                                                  \
		if (const HRESULT ArdaHr_ = (Expr); FAILED(ArdaHr_))                                                           \
		{                                                                                                              \
			return Fail<Type>(D3D12FailureWithInfo((Device), (Message), ArdaHr_));                                     \
		}                                                                                                              \
	} while (false)

	[[nodiscard]] inline D3D12_CLEAR_VALUE* BuildD3D12ClearValue(const FArdaRHITextureDesc& Desc,
	    DXGI_FORMAT Format,
	    D3D12_CLEAR_VALUE& OutClear) noexcept
	{
		if (!Desc.mbUseClearValue && !HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::DepthStencil))
		{
			return nullptr;
		}
		OutClear = {};
		OutClear.Format = Format;
		if (HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::DepthStencil))
		{
			OutClear.DepthStencil.Depth = Desc.mbUseClearValue ? Desc.mClearValue.mR : ArdaDepthClearValue;
			OutClear.DepthStencil.Stencil = Desc.mbUseClearValue ? static_cast<UINT8>(Desc.mClearValue.mG) : 0;
		}
		else
		{
			OutClear.Color[0] = Desc.mClearValue.mR;
			OutClear.Color[1] = Desc.mClearValue.mG;
			OutClear.Color[2] = Desc.mClearValue.mB;
			OutClear.Color[3] = Desc.mClearValue.mA;
		}
		return &OutClear;
	}

	[[nodiscard]] DXGI_FORMAT ToDxgi(EArdaRHIFormat Format) noexcept;
	[[nodiscard]] D3D12_RESOURCE_STATES ToD3D12State(EArdaRHIResourceState State) noexcept;
	[[nodiscard]] D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS ToD3D12BuildFlags(
	    EArdaRHIAccelStructBuildFlags Flags) noexcept;
	[[nodiscard]] D3D12_RAYTRACING_GEOMETRY_FLAGS ToD3D12GeometryFlags(EArdaRHIRayTracingGeometryFlags Flags) noexcept;
	[[nodiscard]] TArdaRHIResult<ComPtr<ID3D12Resource>> CreateD3D12BufferResource(ID3D12Device* Device,
	    uint64_t Size,
	    D3D12_HEAP_TYPE HeapType,
	    D3D12_RESOURCE_STATES State,
	    D3D12_RESOURCE_FLAGS Flags = D3D12_RESOURCE_FLAG_NONE);
	[[nodiscard]] D3D12_RESOURCE_DESC ToD3D12ResourceDesc(const FArdaRHITextureDesc& Desc) noexcept;
	[[nodiscard]] D3D12_RESOURCE_DESC ToD3D12ResourceDesc(const FArdaRHIBufferDesc& Desc) noexcept;
	[[nodiscard]] D3D12_BLEND ToD3D12Blend(EArdaRHIBlendFactor Value) noexcept;
	[[nodiscard]] D3D12_DESCRIPTOR_RANGE_TYPE ToRangeType(EArdaRHIBindingType Type) noexcept;
	[[nodiscard]] D3D12_SHADER_VISIBILITY ToVisibility(EArdaRHIShaderStage Stage) noexcept;
	[[nodiscard]] D3D12_BLEND_DESC ToD3D12BlendState(const FArdaRHIBlendState& State);
	[[nodiscard]] D3D12_RASTERIZER_DESC ToD3D12RasterizerState(const FArdaRHIRasterState& State, uint32_t SampleCount);
	[[nodiscard]] D3D12_DEPTH_STENCIL_DESC ToD3D12DepthStencilState(const FArdaRHIDepthStencilState& State);

	[[nodiscard]] inline uint32_t ArdaD3D12CalcSubresource(uint32_t MipLevel,
	    uint32_t ArraySlice,
	    uint32_t Plane,
	    uint32_t MipLevels,
	    uint32_t ArraySize) noexcept
	{
		return MipLevel + ArraySlice * MipLevels + Plane * MipLevels * ArraySize;
	}

	[[nodiscard]] inline D3D12_COMPARISON_FUNC ToD3D12Comparison(EArdaRHIComparisonFunc Value) noexcept
	{
		return static_cast<D3D12_COMPARISON_FUNC>(static_cast<uint32_t>(Value) + 1);
	}

	class FArdaD3D12Texture : public IArdaProviderObject, public IArdaCudaResourceExtension
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return mResource.Get();
		}

		FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return mHeap ? mHeap->GetMemoryAllocationInfo() : mMemoryAllocationInfo;
		}

		void* QueryExtension(const char* ExtensionId) noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaResourceExtensionId) == 0
			    ? static_cast<IArdaCudaResourceExtension*>(this)
			    : nullptr;
		}

		const void* QueryExtension(const char* ExtensionId) const noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaResourceExtensionId) == 0
			    ? static_cast<const IArdaCudaResourceExtension*>(this)
			    : nullptr;
		}

		FArdaCudaResourceInfo GetCudaResourceInfo() const noexcept override
		{
			return mCudaMapping ? FArdaCudaResourceInfo{EArdaCudaRepresentation::Surface,
			                          EArdaResourceRepresentations::GraphicsAndCuda,
			                          true}
			                    : FArdaCudaResourceInfo{};
		}

		struct FArdaAttachmentView
		{
			FArdaRHITextureSubresourceRange mRange;
			bool mbDepth = false;
			bool mbReadOnly = false;
			EArdaRHIFormat mFormat = EArdaRHIFormat::Unknown;
			ComPtr<ID3D12DescriptorHeap> mHeap;
			D3D12_CPU_DESCRIPTOR_HANDLE mHandle{};
		};

		FArdaRHIMemoryAllocationInfo mMemoryAllocationInfo;
		ComPtr<ID3D12Resource> mResource;
		eastl::shared_ptr<IArdaCudaMapping> mCudaMapping;
		FArdaRHITextureDesc mDesc;
		mutable std::mutex mStateMutex;
		eastl::vector<EArdaRHIResourceState> mAbstractStates;
		eastl::vector<D3D12_RESOURCE_STATES> mNativeStates;
		eastl::vector<FArdaAttachmentView> mAttachmentViews;
		std::mutex mAttachmentMutex;
		D3D12_CPU_DESCRIPTOR_HANDLE mRtv{};
		D3D12_CPU_DESCRIPTOR_HANDLE mDsv{};
		FArdaProviderObjectRef mHeap;
		std::mutex mSparseMutex;
		FArdaD3D12SparseMappings mSparseMappings;
	};

	class FArdaD3D12Buffer final : public IArdaProviderObject, public IArdaCudaResourceExtension
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return mResource.Get();
		}

		FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return mHeap ? mHeap->GetMemoryAllocationInfo() : mMemoryAllocationInfo;
		}

		void* QueryExtension(const char* ExtensionId) noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaResourceExtensionId) == 0
			    ? static_cast<IArdaCudaResourceExtension*>(this)
			    : nullptr;
		}

		const void* QueryExtension(const char* ExtensionId) const noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaResourceExtensionId) == 0
			    ? static_cast<const IArdaCudaResourceExtension*>(this)
			    : nullptr;
		}

		FArdaCudaResourceInfo GetCudaResourceInfo() const noexcept override
		{
			return mCudaMapping ? FArdaCudaResourceInfo{EArdaCudaRepresentation::LinearBuffer,
			                          EArdaResourceRepresentations::GraphicsAndCuda,
			                          true}
			                    : FArdaCudaResourceInfo{};
		}

		FArdaRHIMemoryAllocationInfo mMemoryAllocationInfo;
		ComPtr<ID3D12Resource> mResource;
		eastl::shared_ptr<IArdaCudaMapping> mCudaMapping;
		FArdaRHIBufferDesc mDesc;
		mutable std::mutex mStateMutex;
		EArdaRHIResourceState mAbstractState = EArdaRHIResourceState::Unknown;
		D3D12_RESOURCE_STATES mNativeState = D3D12_RESOURCE_STATE_COMMON;
		bool mbStateKnown = false;
		FArdaProviderObjectRef mHeap;
		std::mutex mSparseMutex;
		FArdaD3D12SparseMappings mSparseMappings;
	};

	class FArdaD3D12AccelStruct final : public IArdaProviderObject
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return mResource.Get();
		}

		FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return mMemoryAllocationInfo;
		}

		FArdaRHIMemoryAllocationInfo mMemoryAllocationInfo;
		FArdaRHIAccelStructDesc mDesc;
		FArdaRHIAccelStructMemoryRequirements mRequirements;
		ComPtr<ID3D12Resource> mResource;
		ComPtr<ID3D12Resource> mCompactedSizeGpu;
		ComPtr<ID3D12Resource> mCompactedSizeReadback;
		mutable std::mutex mStateMutex;
		EArdaRHIResourceState mAbstractState = EArdaRHIResourceState::AccelStructRead;
		EArdaRHIAccelStructBuildState mBuildState = EArdaRHIAccelStructBuildState::Unbuilt;
		bool mbCompactedSizePending = false;
	};

	class FArdaD3D12Heap final : public IArdaProviderObject
	{
	public:
		FArdaRHIMemoryAllocationInfo GetMemoryAllocationInfo() const noexcept override
		{
			return {GetIdentity(), mDesc.mCapacity, true};
		}

		const void* GetIdentity() const noexcept override
		{
			return mHeap.Get();
		}

		ComPtr<ID3D12Heap> mHeap;
		FArdaRHIHeapDesc mDesc;
	};

	class FArdaD3D12StagingTexture final : public IArdaProviderObject
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return mResource.Get();
		}

		ComPtr<ID3D12Resource> mResource;
		FArdaRHIStagingTextureDesc mDesc;
		eastl::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> mFootprints;
		eastl::vector<UINT> mRowCounts;
		eastl::vector<UINT64> mRowSizes;
		std::mutex mMapMutex;
		bool mbMapped = false;
	};

	class FArdaD3D12Sampler final : public IArdaProviderObject
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		D3D12_SAMPLER_DESC mDesc{};
	};

	class FArdaD3D12Shader final : public IArdaProviderObject
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		eastl::vector<uint8_t> mBytecode;
		EArdaRHIShaderStage mStage = EArdaRHIShaderStage::None;
	};

	class FArdaD3D12BindingLayout final : public IArdaProviderObject
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		FArdaRHIBindingLayoutDesc mDesc;
		bool mbBindless = false;
		FArdaRHIBindlessLayoutDesc mBindlessDesc;
	};

	struct FArdaD3D12DescriptorTable
	{
		EArdaRHIBindingType mType = EArdaRHIBindingType::TextureSRV;
		D3D12_GPU_DESCRIPTOR_HANDLE mGpu{};
	};

	struct FArdaD3D12DescriptorAllocation
	{
		D3D12_CPU_DESCRIPTOR_HANDLE mCpu{};
		D3D12_GPU_DESCRIPTOR_HANDLE mGpu{};
		uint32_t mOffset = 0;
		uint32_t mCount = 0;
		bool mbSampler = false;
	};

	class FArdaD3D12DescriptorAllocator
	{
	public:
		void Initialize(ComPtr<ID3D12DescriptorHeap> ResourceHeap,
		    ComPtr<ID3D12DescriptorHeap> SamplerHeap,
		    uint32_t ResourceIncrement,
		    uint32_t SamplerIncrement)
		{
			mResourceHeap = eastl::move(ResourceHeap);
			mSamplerHeap = eastl::move(SamplerHeap);
			mResourceIncrement = ResourceIncrement;
			mSamplerIncrement = SamplerIncrement;
			mResourceFree.Reset(mResourceHeap->GetDesc().NumDescriptors);
			mSamplerFree.Reset(mSamplerHeap->GetDesc().NumDescriptors);
		}

		[[nodiscard]] TArdaRHIResult<FArdaD3D12DescriptorAllocation> Allocate(bool bSampler, uint32_t Count)
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			if (Count == 0)
			{
				return Fail<FArdaD3D12DescriptorAllocation>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "A D3D12 descriptor allocation must contain at least one descriptor."));
			}
			uint32_t Offset = 0;
			auto& Pool = bSampler ? mSamplerFree : mResourceFree;
			if (!Pool.Allocate(Count, Offset))
			{
				return Fail<FArdaD3D12DescriptorAllocation>(FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
				    "The native D3D12 descriptor heap is exhausted."));
			}
			FArdaD3D12DescriptorAllocation Allocation;
			Allocation.mOffset = Offset;
			Allocation.mCount = Count;
			Allocation.mbSampler = bSampler;
			ID3D12DescriptorHeap* Heap = bSampler ? mSamplerHeap.Get() : mResourceHeap.Get();
			const uint32_t Increment = bSampler ? mSamplerIncrement : mResourceIncrement;
			Allocation.mCpu = Heap->GetCPUDescriptorHandleForHeapStart();
			Allocation.mGpu = Heap->GetGPUDescriptorHandleForHeapStart();
			Allocation.mCpu.ptr += static_cast<SIZE_T>(Offset) * Increment;
			Allocation.mGpu.ptr += static_cast<UINT64>(Offset) * Increment;
			return {Allocation, {}};
		}

		void Free(const FArdaD3D12DescriptorAllocation& Allocation) noexcept
		{
			if (!Allocation.mCount)
			{
				return;
			}
			std::lock_guard<std::mutex> Lock(mMutex);
			(Allocation.mbSampler ? mSamplerFree : mResourceFree).Free(Allocation.mOffset, Allocation.mCount);
		}

		[[nodiscard]] size_t GetActiveCount(bool bSampler) const noexcept
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			return (bSampler ? mSamplerFree : mResourceFree).GetActiveCount();
		}

	private:
		mutable std::mutex mMutex;
		ComPtr<ID3D12DescriptorHeap> mResourceHeap;
		ComPtr<ID3D12DescriptorHeap> mSamplerHeap;
		FArdaFreeListAllocator mResourceFree;
		FArdaFreeListAllocator mSamplerFree;
		uint32_t mResourceIncrement = 0;
		uint32_t mSamplerIncrement = 0;
	};

	class FArdaD3D12SamplerFeedbackTexture final : public FArdaD3D12Texture
	{
	public:
		~FArdaD3D12SamplerFeedbackTexture() override
		{
			if (mAllocator && mDescriptor.mCount)
			{
				mAllocator->Free(mDescriptor);
			}
		}

		FArdaRHISamplerFeedbackTextureDesc mFeedbackDesc;
		FArdaProviderObjectRef mPairedTexture;
		eastl::shared_ptr<FArdaD3D12DescriptorAllocator> mAllocator;
		FArdaD3D12DescriptorAllocation mDescriptor;
		ComPtr<ID3D12DescriptorHeap> mCpuDescriptorHeap;
		D3D12_CPU_DESCRIPTOR_HANDLE mCpuDescriptor{};
	};

	class FArdaD3D12BindingSet final : public IArdaProviderObject
	{
	public:
		~FArdaD3D12BindingSet() override
		{
			if (mAllocator)
			{
				for (const FArdaD3D12DescriptorAllocation& Allocation : mAllocations)
				{
					mAllocator->Free(Allocation);
				}
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		uint32_t GetDescriptorBaseIndex() const noexcept override
		{
			return mAllocations.empty() ? 0u : mAllocations.front().mOffset;
		}

		eastl::vector<FArdaD3D12DescriptorTable> mTables;
		eastl::vector<FArdaProviderObjectRef> mRetainedObjects;
		eastl::shared_ptr<FArdaD3D12DescriptorAllocator> mAllocator;
		eastl::vector<FArdaD3D12DescriptorAllocation> mAllocations;
		ComPtr<ID3D12DescriptorHeap> mClearCpuHeap;
	};

	class FArdaD3D12Framebuffer final : public IArdaProviderObject
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		eastl::vector<D3D12_CPU_DESCRIPTOR_HANDLE> mRtvs;
		D3D12_CPU_DESCRIPTOR_HANDLE mDsv{};
		bool mbHasDepth = false;
		eastl::vector<FArdaProviderObjectRef> mRetainedTextures;
	};

	class FArdaD3D12Pipeline final : public IArdaProviderObject
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return mPipeline.Get();
		}

		ComPtr<ID3D12PipelineState> mPipeline;
		ComPtr<ID3D12RootSignature> mRootSignature;
		eastl::vector<uint32_t> mLayoutItemCounts;
		eastl::shared_ptr<FArdaD3D12BindingSet> mExtensionBinding;
		eastl::vector<uint32_t> mPushConstantRoots;
		D3D12_PRIMITIVE_TOPOLOGY mTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
	};

	class FArdaD3D12RayTracingPipeline final : public IArdaProviderObject
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return mStateObject.Get();
		}

		ComPtr<ID3D12StateObject> mStateObject;
		ComPtr<ID3D12StateObjectProperties> mProperties;
		FArdaD3D12Pipeline mGlobalBindings;
		eastl::vector<ComPtr<ID3D12RootSignature>> mLocalRootSignatures;
	};

	class FArdaD3D12WorkGraph final : public IArdaProviderObject
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return mStateObject.Get();
		}

		uint64_t GetWorkGraphBackingMemorySize() const noexcept override
		{
			return mMemoryRequirements.MaxSizeInBytes;
		}

		ComPtr<ID3D12StateObject> mStateObject;
		ComPtr<ID3D12StateObjectProperties1> mStateProperties;
		ComPtr<ID3D12WorkGraphProperties> mWorkGraphProperties;
		FArdaD3D12Pipeline mGlobalBindings;
		ComPtr<ID3D12Resource> mBackingMemory;
		D3D12_WORK_GRAPH_MEMORY_REQUIREMENTS mMemoryRequirements{};
		D3D12_PROGRAM_IDENTIFIER mProgramIdentifier{};
		UINT mEntrypointIndex = 0;
		UINT mEntrypointRecordSize = 0;
		uint64_t mBackingMemorySubmission = 0;
		uint64_t mFailedBackingMemorySubmission = 0;
	};

	class FArdaD3D12ShaderTable final : public IArdaProviderObject
	{
	public:
		struct FArdaRecord
		{
			bool mbWritten = false;
			EArdaRHIShaderTableRecordType mType = EArdaRHIShaderTableRecordType::RayGeneration;
			eastl::string mExportName;
			eastl::vector<uint8_t> mLocalArguments;
			uint32_t mUserData = 0;
			uint32_t mGeometrySegment = 0;
			FArdaProviderObjectRef mBindings;
			FArdaProviderObjectRef mGeometry;
		};

		struct FArdaGeneration
		{
			ComPtr<ID3D12Resource> mBuffer;
			D3D12_GPU_VIRTUAL_ADDRESS_RANGE mRayGenerationRange{};
			D3D12_GPU_VIRTUAL_ADDRESS_RANGE_AND_STRIDE mMissRange{};
			D3D12_GPU_VIRTUAL_ADDRESS_RANGE_AND_STRIDE mHitGroupRange{};
			D3D12_GPU_VIRTUAL_ADDRESS_RANGE_AND_STRIDE mCallableRange{};
			eastl::vector<FArdaProviderObjectRef> mObjects;
		};

		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		FArdaProviderObjectRef mPipelineObject;
		FArdaD3D12RayTracingPipeline* mPipeline = nullptr;
		uint32_t mMaxEntries = 0;
		uint32_t mMaxLocalArgumentBytes = 0;
		eastl::vector<FArdaRecord> mRecords;
		FArdaGeneration mGeneration;
	};

	class FArdaD3D12QueueSignal final : public IArdaProviderObject
	{
	public:
		~FArdaD3D12QueueSignal() override
		{
			if (mFence && mEvent && mbArmed && mFence->GetCompletedValue() < mTargetValue &&
			    SUCCEEDED(mFence->SetEventOnCompletion(mTargetValue, mEvent)))
			{
				(void)WaitForSingleObject(mEvent, INFINITE);
			}
			if (mEvent)
			{
				CloseHandle(mEvent);
			}
		}

		const void* GetIdentity() const noexcept override
		{
			return mFence.Get();
		}

		ComPtr<ID3D12Fence> mFence;
		HANDLE mEvent = nullptr;
		std::mutex mMutex;
		uint64_t mNextValue = 0;
		uint64_t mTargetValue = 0;
		bool mbArmed = false;
	};

	class FArdaD3D12TimerQuery final : public TArdaTimerQueryBase<FArdaD3D12TimerQuery>
	{
	public:
		const void* GetIdentity() const noexcept override
		{
			return mQueryHeap.Get();
		}

		FArdaRHIStatus RecordBeginLocked(ID3D12Device& Device, ID3D12GraphicsCommandList& CommandList, bool bCopyQueue)
		{
			if (bCopyQueue && !mCopyQueryHeap)
			{
				D3D12_QUERY_HEAP_DESC Desc{};
				Desc.Type = D3D12_QUERY_HEAP_TYPE_COPY_QUEUE_TIMESTAMP;
				Desc.Count = 2;
				ARDA_D3D12_TRY(Device.CreateQueryHeap(&Desc, IID_PPV_ARGS(&mCopyQueryHeap)),
				    "Failed to create a D3D12 copy timestamp heap.");
			}
			mRecordingHeap = bCopyQueue ? mCopyQueryHeap.Get() : mQueryHeap.Get();
			CommandList.EndQuery(mRecordingHeap, D3D12_QUERY_TYPE_TIMESTAMP, 0);
			return {};
		}

		void RecordEndLocked(ID3D12GraphicsCommandList& CommandList)
		{
			CommandList.EndQuery(mRecordingHeap, D3D12_QUERY_TYPE_TIMESTAMP, 1);
			CommandList.ResolveQueryData(mRecordingHeap, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, mReadback.Get(), 0);
		}

		void OnSubmittedLocked(ID3D12Fence* Fence, uint64_t Frequency)
		{
			mCompletionFence = Fence;
			mTimestampFrequency = Frequency;
		}

		[[nodiscard]] TArdaRHIResult<bool> PollLocked()
		{
			if (mState == EArdaTimerQueryState::Submitted && mCompletionFence)
			{
				const uint64_t Completed = mCompletionFence->GetCompletedValue();
				if (Completed == UINT64_MAX)
				{
					return {false,
					    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "The D3D12 timer device was removed.")};
				}
				if (Completed >= mCompletionValue)
				{
					mState = EArdaTimerQueryState::Complete;
				}
			}
			return {mState == EArdaTimerQueryState::Complete, {}};
		}

		[[nodiscard]] TArdaRHIResult<float> ReadSecondsLocked()
		{
			if (mbSecondsCached)
			{
				return {mSeconds, {}};
			}
			if (!mTimestampFrequency)
			{
				return {0.f,
				    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
				        "The D3D12 timer query has no timestamp frequency.")};
			}
			void* Mapped = nullptr;
			const D3D12_RANGE ReadRange{0, sizeof(uint64_t) * 2};
			ARDA_D3D12_TRY_RET(float,
			    mReadback->Map(0, &ReadRange, &Mapped),
			    "Failed to map the D3D12 timer query result.");
			const auto* Timestamps = static_cast<const uint64_t*>(Mapped);
			const uint64_t Elapsed = ArdaTimestampElapsedTicks(Timestamps[0], Timestamps[1], 64);
			const D3D12_RANGE WrittenRange{0, 0};
			mReadback->Unmap(0, &WrittenRange);
			mSeconds = static_cast<float>(static_cast<double>(Elapsed) / static_cast<double>(mTimestampFrequency));
			mbSecondsCached = true;
			return {mSeconds, {}};
		}

		void OnResetLocked() noexcept
		{
			mCompletionFence.Reset();
			mTimestampFrequency = 0;
			mRecordingHeap = nullptr;
			mbSecondsCached = false;
		}

		ComPtr<ID3D12QueryHeap> mQueryHeap, mCopyQueryHeap;
		ID3D12QueryHeap* mRecordingHeap = nullptr;
		bool mbSecondsCached = false;
		ComPtr<ID3D12Resource> mReadback;
		ComPtr<ID3D12Fence> mCompletionFence;
		uint64_t mTimestampFrequency = 0;
	};

	struct FArdaD3D12SubmissionLifetime
	{
		ComPtr<ID3D12CommandAllocator> mAllocator;
		ComPtr<ID3D12GraphicsCommandList> mCommandList;
		eastl::vector<ComPtr<ID3D12CommandSignature>> mCommandSignatures;
		eastl::vector<FArdaProviderObjectRef> mObjects;
	};

	struct FArdaD3D12CudaSegment final : IArdaProviderObject
	{
		const void* GetIdentity() const noexcept override
		{
			return this;
		}

		ComPtr<ID3D12CommandAllocator> mAllocator;
		ComPtr<ID3D12GraphicsCommandList> mCommands;
		ComPtr<ID3D12Fence> mHandoff;
		eastl::shared_ptr<IArdaCudaBatch> mCudaBatch;
	};

	class FArdaD3D12ProviderDevice;

	[[nodiscard]] eastl::shared_ptr<const IArdaComputePipelineExtensionHandler> FindD3D12ComputePipelineExtension(
	    const char* ExtensionId);

	class FArdaD3D12CommandList final : public IArdaGraphicsRuntimeCommandList, public IArdaCudaCommandListExtension
	{
	public:
		bool IsOpen() const noexcept override
		{
			return mbOpen;
		}

		void* QueryExtension(const char* ExtensionId) noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaCommandListExtensionId) == 0
			    ? static_cast<IArdaCudaCommandListExtension*>(this)
			    : nullptr;
		}

		const void* QueryExtension(const char* ExtensionId) const noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaCommandListExtensionId) == 0
			    ? static_cast<const IArdaCudaCommandListExtension*>(this)
			    : nullptr;
		}

		FArdaRHIStatus DispatchCuda(const eastl::vector<FArdaProviderCudaBinding>&,
		    const eastl::vector<FArdaCudaKernel>&) override;
		eastl::shared_ptr<IArdaCudaBatch> mCudaBatch;
		eastl::vector<eastl::shared_ptr<FArdaD3D12CudaSegment>> mCudaSegments;
		bool mbContextSubmitted = false;
		FArdaRHIStatus RecordCudaSegment(const eastl::vector<FArdaCudaKernel>&, const eastl::vector<uint64_t>&);
		FArdaD3D12CommandList(FArdaD3D12ProviderDevice& Device, D3D12_COMMAND_LIST_TYPE Type);

		~FArdaD3D12CommandList() override
		{
			CancelTimerQueries();
		}

		FArdaRHIStatus Initialize();
		FArdaRHIStatus Open() override;
		FArdaRHIStatus Close() override;
		FArdaRHIStatus Reset() override;
		FArdaRHIStatus WriteBuffer(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const void*,
		    size_t,
		    uint64_t) override;
		FArdaRHIStatus CopyBuffer(const FArdaProviderObjectRef&,
		    uint64_t,
		    const FArdaProviderObjectRef&,
		    uint64_t,
		    uint64_t) override;
		FArdaRHIStatus CopyTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus CopyBufferToTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaRHITextureBufferLayout&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus CopyTextureToBuffer(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaRHITextureBufferLayout&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus ResolveTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus CopyTextureToStaging(const FArdaProviderObjectRef&,
		    const FArdaRHIStagingTextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus CopyTextureFromStaging(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIStagingTextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaRHITextureCopyExtent&) override;
		FArdaRHIStatus ClearTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    const FArdaRHIColor&) override;
		FArdaRHIStatus ClearTextureUInt(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    uint32_t) override;
		FArdaRHIStatus ClearBufferUInt(const FArdaProviderObjectRef&, const FArdaRHIBufferDesc&, uint32_t) override;
		FArdaRHIStatus ClearDepthStencilTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    bool,
		    float,
		    bool,
		    uint8_t) override;
		FArdaRHIStatus SetTextureState(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    EArdaRHIResourceState) override;
		FArdaRHIStatus SetBufferState(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    EArdaRHIResourceState) override;
		FArdaRHIStatus TransitionTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureTransitionDesc&) override;
		FArdaRHIStatus TransitionBuffer(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaRHIBufferTransitionDesc&) override;

		void SetAutomaticBarriers(bool bEnabled) override
		{
			mbAutomaticBarriers = bEnabled;
		}

		FArdaRHIStatus BeginTrackingTextureState(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    EArdaRHIResourceState) override;
		FArdaRHIStatus BeginTrackingBufferState(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    EArdaRHIResourceState) override;
		TArdaRHIResult<FArdaRHINativeResourceState> QueryTextureState(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&) const override;
		TArdaRHIResult<FArdaRHINativeResourceState> QueryBufferState(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&) const override;
		FArdaRHIStatus SetUAVBarriersForTexture(const FArdaProviderObjectRef&, bool) override;
		FArdaRHIStatus SetUAVBarriersForBuffer(const FArdaProviderObjectRef&, bool) override;

		void CommitBarriers() override
		{
		}

		FArdaRHIStatus AliasingBarrier(const FArdaProviderObjectRef&, const FArdaProviderObjectRef&) override;
		FArdaRHIStatus SetGraphicsState(const FArdaProviderGraphicsState&) override;
		FArdaRHIStatus SetComputeState(const FArdaProviderComputeState&) override;
		FArdaRHIStatus SetMeshletState(const FArdaProviderMeshletState&) override;
		FArdaRHIStatus SetRayTracingState(const FArdaProviderRayTracingState&) override;
		FArdaRHIStatus SetPushConstants(const void*, size_t) override;
		FArdaRHIStatus Draw(const FArdaRHIDrawArguments&) override;
		FArdaRHIStatus DrawIndexed(const FArdaRHIDrawArguments&) override;
		FArdaRHIStatus DrawIndirect(const FArdaProviderObjectRef&, uint64_t, uint32_t, uint32_t) override;
		FArdaRHIStatus DrawIndexedIndirect(const FArdaProviderObjectRef&, uint64_t, uint32_t, uint32_t) override;
		FArdaRHIStatus Dispatch(uint32_t, uint32_t, uint32_t) override;
		FArdaRHIStatus DispatchIndirect(const FArdaProviderObjectRef&, uint64_t) override;
		FArdaRHIStatus DispatchMesh(uint32_t, uint32_t, uint32_t) override;
		FArdaRHIStatus DispatchRays(uint32_t, uint32_t, uint32_t) override;
		FArdaRHIStatus DispatchRaysIndirect(const FArdaProviderObjectRef&, uint64_t) override;
		FArdaRHIStatus DispatchWorkGraph(const FArdaProviderObjectRef&,
		    const void*,
		    uint32_t,
		    uint32_t,
		    const eastl::vector<FArdaProviderObjectRef>&) override;
		FArdaRHIStatus ClearSamplerFeedbackTexture(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus DecodeSamplerFeedbackTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaProviderObjectRef&,
		    EArdaRHIFormat) override;
		FArdaRHIStatus SetSamplerFeedbackTextureState(const FArdaProviderObjectRef&, EArdaRHIResourceState) override;
		TArdaRHIResult<FArdaRHINativeResourceState> QuerySamplerFeedbackTextureState(
		    const FArdaProviderObjectRef&) const override;
		FArdaRHIStatus SetAccelStructState(const FArdaProviderObjectRef&, EArdaRHIResourceState) override;
		TArdaRHIResult<FArdaRHINativeResourceState> QueryAccelStructState(const FArdaProviderObjectRef&) const override;
		FArdaRHIStatus BuildBottomLevelAccelStruct(const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderRayTracingGeometry>&,
		    EArdaRHIAccelStructBuildFlags) override;
		FArdaRHIStatus BuildTopLevelAccelStruct(const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderRayTracingInstance>&,
		    EArdaRHIAccelStructBuildFlags) override;
		FArdaRHIStatus BuildTopLevelAccelStructFromBuffer(const FArdaProviderObjectRef&,
		    const FArdaProviderObjectRef&,
		    uint64_t,
		    size_t,
		    EArdaRHIAccelStructBuildFlags) override;
		FArdaRHIStatus CopyAccelStruct(const FArdaProviderObjectRef&, const FArdaProviderObjectRef&) override;
		FArdaRHIStatus CompactAccelStruct(const FArdaProviderObjectRef&, const FArdaProviderObjectRef&) override;
		FArdaRHIStatus RecordAccelStructCopy(const FArdaProviderObjectRef& Destination,
		    const FArdaProviderObjectRef& Source,
		    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE Mode);
		FArdaRHIStatus BeginTimerQuery(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus EndTimerQuery(const FArdaProviderObjectRef&) override;

		void BeginMarker(const char* Name) override
		{
			if (mbOpen)
			{
				AppendDiagnosticMarker(mMarkers, mbMarkersTruncated, Name, 896);
			}
		}

		void EndMarker() override
		{
		}

		const eastl::vector<eastl::string>& GetMarkers() const noexcept
		{
			return mMarkers;
		}

		bool WereMarkersTruncated() const noexcept
		{
			return mbMarkersTruncated;
		}

		ID3D12CommandList* GetSubmitList() const noexcept
		{
			return mCommandList.Get();
		}

		const eastl::vector<FArdaProviderObjectRef>& GetWorkGraphs() const noexcept
		{
			return mWorkGraphs;
		}

		[[nodiscard]] FArdaD3D12SubmissionLifetime CaptureSubmissionLifetime() const
		{
			FArdaD3D12SubmissionLifetime Lifetime;
			Lifetime.mAllocator = mAllocator;
			Lifetime.mCommandList = mCommandList;
			Lifetime.mCommandSignatures = mCommandSignatures;
			Lifetime.mObjects = mRetainedObjects;
			return Lifetime;
		}

		[[nodiscard]] FArdaRHIStatus ValidateTrackedStartStates() const;
		[[nodiscard]] FArdaRHIStatus ValidateTimerQueries() const;

		[[nodiscard]] bool HasTimerQueries() const noexcept
		{
			return !mTimerQueries.empty();
		}

		void MarkTimerQueriesSubmitted(ID3D12Fence*, uint64_t, uint64_t);
		void CommitTrackedStates();

		void TrackSubmission(ID3D12Fence* Fence, uint64_t Value)
		{
			mSubmissionFence = Fence;
			mSubmissionValue = Value;
		}

	private:
		struct FArdaTextureTracking
		{
			eastl::vector<EArdaRHIResourceState> mAbstractStates;
			eastl::vector<D3D12_RESOURCE_STATES> mNativeStates;
			eastl::vector<EArdaRHIResourceState> mExpectedStartStates;
			eastl::vector<uint8_t> mTouchedSubresources;
		};

		struct FArdaBufferTracking
		{
			EArdaRHIResourceState mAbstractState = EArdaRHIResourceState::Unknown;
			D3D12_RESOURCE_STATES mNativeState = D3D12_RESOURCE_STATE_COMMON;
			bool mbKnown = false;
			EArdaRHIResourceState mExpectedStartState = EArdaRHIResourceState::Unknown;
			bool mbExpectedStartState = false;
		};

		void Retain(const FArdaProviderObjectRef& Object)
		{
			if (Object)
			{
				mRetainedObjects.push_back(Object);
			}
		}

		FArdaRHIStatus CopyStagingTexture(bool bToTexture,
		    const FArdaProviderObjectRef& TextureObject,
		    const FArdaRHITextureDesc& TextureDesc,
		    const FArdaRHITextureSlice& TextureSlice,
		    const FArdaProviderObjectRef& StagingObject,
		    const FArdaRHIStagingTextureDesc& StagingDesc,
		    const FArdaRHITextureSlice& StagingSlice,
		    const FArdaRHITextureCopyExtent& CopyExtent);
		FArdaRHIStatus CopyTextureBuffer(bool,
		    const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSlice&,
		    const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaRHITextureBufferLayout&,
		    const FArdaRHITextureCopyExtent&);
		FArdaRHIStatus TransitionBuffer(const FArdaProviderObjectRef&, EArdaRHIResourceState);
		FArdaRHIStatus TransitionTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&,
		    EArdaRHIResourceState);
		FArdaTextureTracking& GetTextureTracking(FArdaD3D12Texture& Texture);
		FArdaBufferTracking& GetBufferTracking(FArdaD3D12Buffer& Buffer);
		FArdaRHIStatus BindDescriptorSets(const FArdaD3D12Pipeline&,
		    const eastl::vector<FArdaProviderObjectRef>&,
		    bool);
		FArdaRHIStatus RecordAccelStructBuild(const FArdaProviderObjectRef&,
		    const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS&,
		    EArdaRHIAccelStructBuildFlags);

		void EmitUavBarrier(ID3D12Resource* Resource = nullptr)
		{
			D3D12_RESOURCE_BARRIER Barrier{};
			Barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
			Barrier.UAV.pResource = Resource;
			mCommandList->ResourceBarrier(1, &Barrier);
		}

		void EmitCompactedSizePostbuild(ID3D12GraphicsCommandList4& RayCommands, FArdaD3D12AccelStruct& AccelStruct);

		bool BeginAccelStructCompactedSizeWrite(FArdaD3D12AccelStruct& AccelStruct);
		FArdaRHIStatus ExecuteIndirect(const FArdaProviderObjectRef& Arguments,
		    uint64_t Offset,
		    uint32_t Count,
		    uint32_t Stride,
		    D3D12_INDIRECT_ARGUMENT_TYPE Type);
		void CancelTimerQueries();

		void SelectPushConstantPipeline(FArdaD3D12Pipeline* Pipeline)
		{
			if (mPushConstantPipeline != Pipeline)
			{
				mPushConstants.clear();
				mPushConstantPipeline = Pipeline;
			}
		}

		FArdaRHIStatus ClearUInt(ID3D12Resource*, const D3D12_UNORDERED_ACCESS_VIEW_DESC&, uint32_t);

		FArdaD3D12ProviderDevice& mDevice;
		D3D12_COMMAND_LIST_TYPE mType = D3D12_COMMAND_LIST_TYPE_DIRECT;
		ComPtr<ID3D12CommandAllocator> mAllocator;
		ComPtr<ID3D12GraphicsCommandList> mCommandList;
		ComPtr<ID3D12Fence> mSubmissionFence;
		uint64_t mSubmissionValue = 0;
		eastl::vector<ComPtr<ID3D12CommandSignature>> mCommandSignatures;
		eastl::vector<FArdaProviderObjectRef> mRetainedObjects;
		eastl::vector<FArdaProviderObjectRef> mTimerQueries;
		eastl::vector<FArdaProviderObjectRef> mWorkGraphs;
		eastl::vector<eastl::string> mMarkers;
		bool mbMarkersTruncated = false;
		std::unordered_map<FArdaD3D12Texture*, FArdaTextureTracking> mTextureStates;
		std::unordered_map<FArdaD3D12Buffer*, FArdaBufferTracking> mBufferStates;
		std::unordered_map<FArdaD3D12AccelStruct*, FArdaAccelStructTracking> mAccelStructStates;
		std::unordered_map<FArdaD3D12AccelStruct*, bool> mCompactedSizeStartStates;
		FArdaD3D12Pipeline* mBoundGraphicsPipeline = nullptr;
		FArdaD3D12Pipeline* mBoundComputePipeline = nullptr;
		FArdaD3D12ShaderTable* mBoundShaderTable = nullptr;
		std::function<FArdaRHIStatus()> mRestoreState;
		eastl::vector<uint8_t> mPushConstants;
		FArdaD3D12Pipeline* mPushConstantPipeline = nullptr;
		bool mbOpen = false;
		bool mbAutomaticBarriers = true;
	};

	class FArdaD3D12ProviderDevice final : public IArdaGraphicsRuntimeDevice, public IArdaCudaDeviceExtension
	{
	public:
		FArdaD3D12ProviderDevice(ComPtr<ID3D12Device> Device,
		    ComPtr<ID3D12CommandQueue> GraphicsQueue,
		    ComPtr<ID3D12CommandQueue> ComputeQueue,
		    ComPtr<ID3D12CommandQueue> CopyQueue,
		    std::filesystem::path PipelineCacheDirectory,
		    IArdaDiagnosticCallback* DiagnosticCallback,
		    eastl::shared_ptr<void> LifetimeToken,
		    EArdaNativeInteropMode NativeInteropMode,
		    const FArdaAdapterInfo& Adapter)
		    : mNativeInteropMode(NativeInteropMode),
		      mAdapterVendorId(Adapter.mbSoftware ? 0u : Adapter.mVendorId),
		      mbHardwareAdapter(!Adapter.mbSoftware),
		      mD3DDevice(eastl::move(Device)),
		      mQueue(eastl::move(GraphicsQueue)),
		      mComputeQueue(eastl::move(ComputeQueue)),
		      mCopyQueue(eastl::move(CopyQueue)),
		      mLifetimeToken(eastl::move(LifetimeToken)),
		      mPipelineCacheDirectory(eastl::move(PipelineCacheDirectory)),
		      mDiagnosticCallback(DiagnosticCallback)
		{
		}

		~FArdaD3D12ProviderDevice() override = default;
		[[nodiscard]] bool TryRetireForShutdown();
		void ReportDeferredShutdown() const;
		FArdaD3D12ProviderDevice* mNextQuarantined = nullptr;
		FArdaRHIStatus Initialize();
		FArdaRHIFormatSupport QueryFormatSupport(EArdaRHIFormat Format) const noexcept override;

		FArdaRHIStatus CheckComputePipelineExtension(const FArdaRHIComputePipelineExtension& Extension) const override
		{
			const auto Handler = FindD3D12ComputePipelineExtension(Extension.mId.c_str());
			if (!Handler || !Handler->IsAvailable() ||
			    (Handler->GetRequiredVendorId() && Handler->GetRequiredVendorId() != mAdapterVendorId))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "The selected D3D12 adapter and driver do not expose this compute pipeline extension.");
			}
			return Handler->Check(mD3DDevice.Get(), Extension);
		}

		FArdaRHIStatus CheckComputePipelineExtensionAvailability(const char* Id) const override
		{
			const auto Handler = FindD3D12ComputePipelineExtension(Id);
			if (!Handler || !Handler->IsAvailable() ||
			    (Handler->GetRequiredVendorId() && Handler->GetRequiredVendorId() != mAdapterVendorId))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "The selected D3D12 adapter and driver do not expose this compute pipeline extension.");
			}
			return {};
		}

		TArdaRHIResult<FArdaRHIDiagnosticSnapshot> CaptureDiagnosticSnapshot() const override;

		void* QueryExtension(const char* ExtensionId) noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaDeviceExtensionId) == 0
			    ? static_cast<IArdaCudaDeviceExtension*>(this)
			    : nullptr;
		}

		const void* QueryExtension(const char* ExtensionId) const noexcept override
		{
			return ExtensionId && std::strcmp(ExtensionId, ArdaCudaDeviceExtensionId) == 0
			    ? static_cast<const IArdaCudaDeviceExtension*>(this)
			    : nullptr;
		}

		FArdaRHIStatus ValidateExternalComputeTexture(const FArdaRHITextureDesc& Desc) const override
		{
			return ValidateArdaCudaTextureForCapabilities(Desc, mCudaCapabilities);
		}

		FArdaRHIStatus ValidateExternalComputeBuffer(const FArdaRHIBufferDesc& Desc) const override
		{
			return ValidateArdaCudaBufferForCapabilities(Desc, mCudaCapabilities);
		}

		FArdaCudaCapabilities GetCudaCapabilities() const override
		{
			return mCudaCapabilities;
		}

		TArdaRHIResult<eastl::shared_ptr<IArdaCudaMapping>> MapCudaResource(ID3D12Resource*,
		    uint64_t,
		    const FArdaRHITextureDesc*);

		const FArdaRHICapabilities& GetCapabilities() const noexcept override
		{
			return mCapabilities;
		}

		const char* GetTextureImportTypeName() const noexcept override
		{
			return "d3d12.resource";
		}

		const char* GetBufferImportTypeName() const noexcept override
		{
			return "d3d12.resource";
		}

		FArdaProviderObjectResult CreateTexture(const FArdaRHITextureDesc&) override;
		FArdaProviderObjectResult CreateSamplerFeedbackTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHISamplerFeedbackTextureDesc&) override;
		FArdaProviderObjectResult CreateBuffer(const FArdaRHIBufferDesc&) override;
		FArdaProviderObjectResult CreateHeap(const FArdaRHIHeapDesc&) override;
		bool CanReuseTexture(const FArdaProviderObjectRef&, const FArdaRHITextureDesc&) const noexcept override;
		bool CanReuseBuffer(const FArdaProviderObjectRef&, const FArdaRHIBufferDesc&) const noexcept override;

		bool CanReuseBufferForQueue(const FArdaProviderObjectRef& Object,
		    const FArdaRHIBufferDesc& Desc,
		    EArdaRHIQueueType) const noexcept override
		{
			return CanReuseBuffer(Object, Desc);
		}

		TArdaRHIResult<FArdaRHIMemoryRequirements> QueryTextureMemoryRequirements(const FArdaRHITextureDesc&) override;
		TArdaRHIResult<FArdaRHIMemoryRequirements> QueryBufferMemoryRequirements(const FArdaRHIBufferDesc&) override;
		TArdaRHIResult<FArdaRHIMemoryRequirements> GetTextureMemoryRequirements(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&) override;
		TArdaRHIResult<FArdaRHIMemoryRequirements> GetBufferMemoryRequirements(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&) override;
		FArdaRHIStatus BindTextureMemory(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaProviderObjectRef&,
		    uint64_t) override;
		FArdaRHIStatus BindBufferMemory(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&,
		    const FArdaProviderObjectRef&,
		    uint64_t) override;
		TArdaRHIResult<FArdaRHITextureTiling> GetTextureTiling(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus UpdateTextureTileMappings(const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderTextureTileMapping>&,
		    EArdaRHIQueueType) override;
		FArdaRHIStatus UpdateBufferTileMappings(const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderBufferTileMapping>&,
		    EArdaRHIQueueType) override;
		FArdaRHIStatus CommitReservedResource(const FArdaProviderObjectRef&,
		    bool,
		    uint64_t,
		    EArdaRHIQueueType) override;
		TArdaRHIResult<FArdaRHIStreamingBudget> QueryStreamingBudget(bool) const override;
		FArdaRHIStatus SetStreamingBudgetReservation(uint64_t, bool) override;
		FArdaProviderObjectResult CreateStagingTexture(const FArdaRHIStagingTextureDesc&) override;
		TArdaRHIResult<FArdaRHIStagingTextureMapping> MapStagingTexture(const FArdaProviderObjectRef&,
		    const FArdaRHITextureSlice&,
		    EArdaRHICpuAccess) override;
		FArdaRHIStatus UnmapStagingTexture(const FArdaProviderObjectRef&) override;
		TArdaRHIResult<void*> MapBuffer(const FArdaProviderObjectRef&, uint64_t, size_t) override;
		void UnmapBuffer(const FArdaProviderObjectRef&) noexcept override;
		FArdaProviderObjectResult ImportTexture(const FArdaRHINativeTextureImportDesc&) override;
		FArdaProviderObjectResult ImportBuffer(const FArdaRHINativeBufferImportDesc&) override;
		FArdaProviderObjectResult CreateSampler(const FArdaRHISamplerDesc&) override;
		FArdaProviderObjectResult CreateShader(const FArdaRHIShaderDesc&) override;
		FArdaProviderObjectResult CreateBindingLayout(const FArdaRHIBindingLayoutDesc&) override;
		FArdaProviderObjectResult CreateBindlessLayout(const FArdaRHIBindlessLayoutDesc&,
		    const FArdaRHIBindingLayoutDesc&) override;
		FArdaProviderObjectResult CreateBindingSet(const FArdaRHIBindingSetDesc&,
		    const FArdaProviderObjectRef&,
		    const eastl::vector<FArdaProviderBinding>&) override;
		FArdaProviderObjectResult CreateFramebuffer(const FArdaProviderFramebufferCreateInfo&) override;
		FArdaProviderObjectResult CreateGraphicsPipeline(const FArdaProviderGraphicsPipelineCreateInfo&) override;
		FArdaProviderObjectResult CreateComputePipeline(const FArdaProviderComputePipelineCreateInfo&) override;
		FArdaProviderObjectResult CreateMeshletPipeline(const FArdaProviderMeshletPipelineCreateInfo&) override;
		FArdaProviderObjectResult CreateRayTracingPipeline(const FArdaProviderRayTracingPipelineCreateInfo&) override;
		FArdaProviderObjectResult CreateWorkGraphPipeline(const FArdaProviderWorkGraphPipelineCreateInfo&) override;
		FArdaProviderObjectResult CreateShaderTable(const FArdaProviderObjectRef&,
		    const FArdaRHIShaderTableDesc&) override;
		TArdaRHIResult<FArdaRHIAccelStructMemoryRequirements> GetAccelStructBuildMemoryRequirements(
		    const FArdaRHIAccelStructDesc&,
		    const eastl::vector<FArdaProviderRayTracingGeometry>&) override;
		FArdaProviderObjectResult CreateAccelStruct(const FArdaRHIAccelStructDesc&,
		    const FArdaRHIAccelStructMemoryRequirements&) override;
		TArdaRHIResult<uint64_t> GetAccelStructCompactedSize(const FArdaProviderObjectRef&) override;
		uint64_t GetAccelStructDeviceAddress(const FArdaProviderObjectRef&) const noexcept override;
		FArdaRHIStatus SetShaderTableRecord(const FArdaProviderObjectRef&,
		    const FArdaRHIShaderTableRecordDesc&,
		    const FArdaProviderObjectRef&,
		    const FArdaProviderObjectRef&) override;
		FArdaRHIStatus CommitShaderTable(const FArdaProviderObjectRef&) override;
		FArdaProviderObjectResult CreateEventQuery() override;
		FArdaProviderObjectResult CreateTimerQuery() override;
		FArdaProviderObjectResult CreateGpuFence() override;
		FArdaRHIStatus SignalEventQuery(const FArdaProviderObjectRef&, EArdaRHIQueueType) override;
		TArdaRHIResult<bool> PollEventQuery(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus WaitEventQuery(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus ResetEventQuery(const FArdaProviderObjectRef&) override;
		TArdaRHIResult<bool> PollTimerQuery(const FArdaProviderObjectRef&) override;
		TArdaRHIResult<float> GetTimerQuerySeconds(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus ResetTimerQuery(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus SignalGpuFence(const FArdaProviderObjectRef&, EArdaRHIQueueType) override;
		TArdaRHIResult<bool> PollGpuFence(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus WaitGpuFence(const FArdaProviderObjectRef&) override;
		FArdaRHIStatus ResetGpuFence(const FArdaProviderObjectRef&) override;
		TArdaRHIResult<eastl::unique_ptr<IArdaGraphicsRuntimeCommandList>> CreateCommandList(EArdaRHIQueueType,
		    bool) override;
		TArdaRHIResult<uint64_t> ExecuteCommandList(IArdaGraphicsRuntimeCommandList&, EArdaRHIQueueType) override;
		FArdaRHIStatus QueueWait(EArdaRHIQueueType, EArdaRHIQueueType, uint64_t) override;
		FArdaRHIStatus WaitForSubmission(uint64_t) override;
		TArdaRHIResult<bool> PollSubmission(uint64_t) override;
		FArdaRHIStatus WaitForIdle() override;
		void RunGarbageCollection() override;

		FArdaProviderLifetimeStats GetLifetimeStats() const noexcept override
		{
			FArdaProviderLifetimeStats Stats;
			if (mDescriptorAllocator)
			{
				Stats.mResourceDescriptors = mDescriptorAllocator->GetActiveCount(false);
				Stats.mSamplerDescriptors = mDescriptorAllocator->GetActiveCount(true);
			}
			return Stats;
		}

		void FlushPipelineCache() noexcept override;

		ID3D12Device& GetDevice() const noexcept
		{
			return *mD3DDevice.Get();
		}

		ID3D12DescriptorHeap* GetResourceHeap() const noexcept
		{
			return mResourceHeap.Get();
		}

		ID3D12DescriptorHeap* GetSamplerHeap() const noexcept
		{
			return mSamplerHeap.Get();
		}

		TArdaRHIResult<eastl::shared_ptr<FArdaD3D12BindingSet>> CreateClearView(ID3D12Resource*,
		    const D3D12_UNORDERED_ACCESS_VIEW_DESC&);
		TArdaRHIResult<D3D12_CPU_DESCRIPTOR_HANDLE> GetAttachmentView(FArdaD3D12Texture&,
		    FArdaRHITextureSubresourceRange,
		    bool bDepth,
		    EArdaRHIFormat Format = EArdaRHIFormat::Unknown,
		    bool bReadOnly = false);

		eastl::shared_ptr<IArdaCudaContext> mCudaContext;
		FArdaCudaCapabilities mCudaCapabilities;
		EArdaNativeInteropMode mNativeInteropMode;
		const uint32_t mAdapterVendorId;
		const bool mbHardwareAdapter;
		std::mutex mExecutionMutex;

	private:
		template <typename LoadFn, typename CreateFn>
		HRESULT LoadOrCreateCachedPipeline(uint64_t CacheKey,
		    const wchar_t* Prefix,
		    const char* HitLog,
		    LoadFn&& Load,
		    CreateFn&& Create,
		    ComPtr<ID3D12PipelineState>& OutPipeline)
		{
			if (mPipelineLibrary && CacheKey != 0)
			{
				std::lock_guard<std::mutex> Lock(mPipelineCacheMutex);
				const std::wstring Name = std::wstring(Prefix) + std::to_wstring(CacheKey);
				HRESULT Result = Load(Name.c_str());
				if (SUCCEEDED(Result))
				{
					LogArdaPipelineCacheMessage(mDiagnosticCallback, EArdaDiagnosticSeverity::Info, HitLog);
					return Result;
				}
				OutPipeline.Reset();
				Result = Create();
				if (SUCCEEDED(Result) && SUCCEEDED(mPipelineLibrary->StorePipeline(Name.c_str(), OutPipeline.Get())))
				{
					mbPipelineCacheDirty = true;
				}
				return Result;
			}
			return Create();
		}

		TArdaRHIResult<FArdaD3D12DescriptorAllocation> AllocateDescriptors(bool bSampler, uint32_t Count);
		FArdaRHIStatus CreateTextureViews(FArdaD3D12Texture& Texture);
		TArdaRHIResult<ComPtr<ID3D12RootSignature>> CreateRootSignature(
		    const eastl::vector<FArdaProviderObjectRef>& Layouts,
		    eastl::vector<uint32_t>& OutItemCounts,
		    eastl::vector<uint32_t>& OutPushConstantRoots,
		    bool bLocal = false);
		[[nodiscard]] ID3D12CommandQueue* GetQueue(EArdaRHIQueueType Queue) const noexcept;
		void InitializePipelineCache();
		FArdaRHIStatus RebuildShaderTable(FArdaD3D12ShaderTable&);
		FArdaRHIStatus PrepareWorkGraphs(const eastl::vector<FArdaProviderObjectRef>&, EArdaRHIQueueType);
		FArdaRHIStatus SubmitSparseMappings(const FArdaProviderObjectRef&,
		    ID3D12Resource*,
		    FArdaD3D12SparseMappings&,
		    const eastl::vector<FArdaD3D12SparseUpdate>&,
		    uint64_t,
		    EArdaRHIQueueType);

		struct FArdaPendingSubmission
		{
			EArdaRHIQueueType mQueue = EArdaRHIQueueType::Graphics;
			uint64_t mQueueValue = 0;
			FArdaD3D12SubmissionLifetime mLifetime;
			ComPtr<ID3D12Fence> mCudaReturnFence;
		};

		FArdaRHICapabilities mCapabilities;
		ComPtr<ID3D12Device> mD3DDevice;
		ComPtr<ID3D12CommandQueue> mQueue;
		ComPtr<ID3D12CommandQueue> mComputeQueue;
		ComPtr<ID3D12CommandQueue> mCopyQueue;
		ComPtr<ID3D12DescriptorHeap> mResourceHeap;
		ComPtr<ID3D12DescriptorHeap> mSamplerHeap;
		eastl::array<ComPtr<ID3D12Fence>, ArdaRHIQueueTypeCount> mQueueFences;
		eastl::array<std::atomic<uint64_t>, ArdaRHIQueueTypeCount> mQueueFenceValues{};
		eastl::array<std::atomic<uint64_t>, ArdaRHIQueueTypeCount> mQueueLastSubmittedValues{};
		ComPtr<IDXGIAdapter3> mDxgiAdapter;
		eastl::shared_ptr<void> mLifetimeToken;
		eastl::shared_ptr<FArdaD3D12DescriptorAllocator> mDescriptorAllocator;
		uint32_t mResourceDescriptorSize = 0;
		uint32_t mSamplerDescriptorSize = 0;
		std::mutex mSubmissionMutex;
		mutable std::mutex mDiagnosticMutex;
		eastl::vector<eastl::string> mSubmittedMarkers;
		bool mbSubmittedMarkersTruncated = false;
		eastl::list<FArdaPendingSubmission> mPendingSubmissions;
		ComPtr<ID3D12PipelineLibrary> mPipelineLibrary;
		eastl::vector<uint8_t> mPipelineCacheSource;
		std::filesystem::path mPipelineCacheDirectory;
		IArdaDiagnosticCallback* mDiagnosticCallback = nullptr;
		std::mutex mPipelineCacheMutex;
		bool mbPipelineCacheDirty = false;
	};

	void CollectD3D12Quarantine();
	void ReleaseD3D12ProviderDevice(FArdaD3D12ProviderDevice* Device);
}

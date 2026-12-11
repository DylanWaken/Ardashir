#include "ArdaD3D12Internal.h"

namespace arda::d3d12_detail
{
	TArdaRHIResult<FArdaD3D12DescriptorAllocation> FArdaD3D12ProviderDevice::AllocateDescriptors(bool bSampler,
	    uint32_t Count)
	{
		return mDescriptorAllocator->Allocate(bSampler, Count);
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateBindingLayout(const FArdaRHIBindingLayoutDesc& Desc)
	{
		auto Layout = eastl::make_shared<FArdaD3D12BindingLayout>();
		Layout->mDesc = Desc;
		return {Layout, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateBindlessLayout(const FArdaRHIBindlessLayoutDesc& Desc,
	    const FArdaRHIBindingLayoutDesc& NativeDesc)
	{
		auto Layout = eastl::make_shared<FArdaD3D12BindingLayout>();
		Layout->mDesc = NativeDesc;
		Layout->mbBindless = true;
		Layout->mBindlessDesc = Desc;
		return {Layout, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateBindingSet(const FArdaRHIBindingSetDesc& Desc,
	    const FArdaProviderObjectRef& LayoutObject,
	    const eastl::vector<FArdaProviderBinding>& Bindings)
	{
		auto* Layout = As<FArdaD3D12BindingLayout>(LayoutObject);
		auto Set = eastl::make_shared<FArdaD3D12BindingSet>();
		Set->mAllocator = mDescriptorAllocator;
		Set->mRetainedObjects.push_back(LayoutObject);
		for (const auto& Binding : Bindings)
		{
			Set->mRetainedObjects.push_back(Binding.mObject);
		}

		for (const auto& Item : Layout->mDesc.mItems)
		{
			if (Item.mType == EArdaRHIBindingType::PushConstants)
			{
				continue;
			}
			const bool bSampler = Item.mType == EArdaRHIBindingType::Sampler;
			const uint32_t DescriptorCount = Layout->mbBindless && Layout->mBindlessDesc.mbVariableDescriptorCount
			    ? eastl::max(1u, Desc.mVariableDescriptorCount)
			    : eastl::max(1u, Item.mArraySize);
			auto Allocation = AllocateDescriptors(bSampler, DescriptorCount);
			if (!Allocation)
			{
				return Fail<FArdaProviderObjectRef>(eastl::move(Allocation.mStatus));
			}
			Set->mAllocations.push_back(Allocation.mValue);
			Set->mTables.push_back({Item.mType, Allocation.mValue.mGpu});
			const uint32_t Increment = bSampler ? mSamplerDescriptorSize : mResourceDescriptorSize;
			for (uint32_t Element = 0; Element < DescriptorCount; ++Element)
			{
				const FArdaProviderBinding* Binding = nullptr;
				for (const auto& Candidate : Bindings)
				{
					if (Candidate.mItem.mSlot == Item.mSlot && Candidate.mItem.mArrayElement == Element &&
					    Candidate.mItem.mType == Item.mType)
					{
						Binding = &Candidate;
						break;
					}
				}
				D3D12_CPU_DESCRIPTOR_HANDLE Destination = Allocation.mValue.mCpu;
				Destination.ptr += static_cast<SIZE_T>(Element) * Increment;
				if (!Binding)
				{
					switch (Item.mType)
					{
					case EArdaRHIBindingType::Sampler:
					{
						D3D12_SAMPLER_DESC NullSampler{};
						NullSampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
						NullSampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
						NullSampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
						NullSampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
						NullSampler.MaxLOD = D3D12_FLOAT32_MAX;
						mD3DDevice->CreateSampler(&NullSampler, Destination);
						break;
					}
					case EArdaRHIBindingType::TextureSRV:
					{
						D3D12_SHADER_RESOURCE_VIEW_DESC View{};
						View.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
						View.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
						View.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
						View.Texture2D.MipLevels = 1;
						mD3DDevice->CreateShaderResourceView(nullptr, &View, Destination);
						break;
					}
					case EArdaRHIBindingType::TextureUAV:
					{
						D3D12_UNORDERED_ACCESS_VIEW_DESC View{};
						View.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
						View.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
						mD3DDevice->CreateUnorderedAccessView(nullptr, nullptr, &View, Destination);
						break;
					}
					case EArdaRHIBindingType::SamplerFeedbackTextureUAV:
					{
						ComPtr<ID3D12Device8> Device8;
						if (FAILED(mD3DDevice.As(&Device8)))
						{
							return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
							    "D3D12 sampler-feedback descriptors are unsupported."));
						}
						D3D12_DESCRIPTOR_HEAP_DESC CpuHeapDesc{};
						CpuHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
						CpuHeapDesc.NumDescriptors = 1;
						ComPtr<ID3D12DescriptorHeap> CpuHeap;
						ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
						    mD3DDevice->CreateDescriptorHeap(&CpuHeapDesc, IID_PPV_ARGS(&CpuHeap)),
						    "Failed to allocate a null sampler-feedback descriptor.");
						const auto Cpu = CpuHeap->GetCPUDescriptorHandleForHeapStart();
						Device8->CreateSamplerFeedbackUnorderedAccessView(nullptr, nullptr, Cpu);
						mD3DDevice->CopyDescriptorsSimple(1, Destination, Cpu, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
						break;
					}
					case EArdaRHIBindingType::ConstantBuffer:
					case EArdaRHIBindingType::VolatileConstantBuffer:
						mD3DDevice->CreateConstantBufferView(nullptr, Destination);
						break;
					case EArdaRHIBindingType::RayTracingAccelStruct:
					{
						D3D12_SHADER_RESOURCE_VIEW_DESC View{};
						View.Format = DXGI_FORMAT_UNKNOWN;
						View.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
						View.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
						View.RaytracingAccelerationStructure.Location = 0;
						mD3DDevice->CreateShaderResourceView(nullptr, &View, Destination);
						break;
					}
					case EArdaRHIBindingType::TypedBufferUAV:
					case EArdaRHIBindingType::StructuredBufferUAV:
					case EArdaRHIBindingType::RawBufferUAV:
					{
						D3D12_UNORDERED_ACCESS_VIEW_DESC View{};
						View.Format = Item.mType == EArdaRHIBindingType::StructuredBufferUAV
						    ? DXGI_FORMAT_UNKNOWN
						    : (Item.mType == EArdaRHIBindingType::RawBufferUAV ? DXGI_FORMAT_R32_TYPELESS
						                                                       : DXGI_FORMAT_R32_UINT);
						View.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
						View.Buffer.NumElements = 1;
						View.Buffer.StructureByteStride =
						    Item.mType == EArdaRHIBindingType::StructuredBufferUAV ? 4u : 0u;
						View.Buffer.Flags = Item.mType == EArdaRHIBindingType::RawBufferUAV
						    ? D3D12_BUFFER_UAV_FLAG_RAW
						    : D3D12_BUFFER_UAV_FLAG_NONE;
						mD3DDevice->CreateUnorderedAccessView(nullptr, nullptr, &View, Destination);
						break;
					}
					default:
					{
						D3D12_SHADER_RESOURCE_VIEW_DESC View{};
						View.Format = Item.mType == EArdaRHIBindingType::StructuredBufferSRV
						    ? DXGI_FORMAT_UNKNOWN
						    : (Item.mType == EArdaRHIBindingType::RawBufferSRV ? DXGI_FORMAT_R32_TYPELESS
						                                                       : DXGI_FORMAT_R32_UINT);
						View.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
						View.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
						View.Buffer.NumElements = 1;
						View.Buffer.StructureByteStride =
						    Item.mType == EArdaRHIBindingType::StructuredBufferSRV ? 4u : 0u;
						View.Buffer.Flags = Item.mType == EArdaRHIBindingType::RawBufferSRV
						    ? D3D12_BUFFER_SRV_FLAG_RAW
						    : D3D12_BUFFER_SRV_FLAG_NONE;
						mD3DDevice->CreateShaderResourceView(nullptr, &View, Destination);
						break;
					}
					}
					continue;
				}
				if (Item.mType == EArdaRHIBindingType::Sampler)
				{
					mD3DDevice->CreateSampler(&As<FArdaD3D12Sampler>(Binding->mObject)->mDesc, Destination);
					continue;
				}

				switch (Item.mType)
				{
				case EArdaRHIBindingType::RayTracingAccelStruct:
				{
					auto* AccelStruct = As<FArdaD3D12AccelStruct>(Binding->mObject);
					if (!AccelStruct->mResource)
					{
						return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "D3D12 acceleration-structure SRV has no backing allocation."));
					}
					D3D12_SHADER_RESOURCE_VIEW_DESC View{};
					View.Format = DXGI_FORMAT_UNKNOWN;
					View.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
					View.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
					View.RaytracingAccelerationStructure.Location = AccelStruct->mResource->GetGPUVirtualAddress();
					mD3DDevice->CreateShaderResourceView(nullptr, &View, Destination);
					break;
				}
				case EArdaRHIBindingType::TextureSRV:
				{
					auto* Texture = As<FArdaD3D12Texture>(Binding->mObject);
					D3D12_SHADER_RESOURCE_VIEW_DESC View{};
					View.Format =
					    ToDxgi(Binding->mItem.mView.mFormat == EArdaRHIFormat::Unknown ? Texture->mDesc.mFormat
					                                                                   : Binding->mItem.mView.mFormat);
					View.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
					View.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
					View.Texture2D.MostDetailedMip = Binding->mItem.mView.mTextureRange.mBaseMipLevel;
					View.Texture2D.MipLevels =
					    Binding->mItem.mView.mTextureRange.mMipLevelCount == ArdaRHIAllSubresources
					    ? Texture->mDesc.mMipLevels - View.Texture2D.MostDetailedMip
					    : Binding->mItem.mView.mTextureRange.mMipLevelCount;
					mD3DDevice->CreateShaderResourceView(Texture->mResource.Get(), &View, Destination);
					break;
				}
				case EArdaRHIBindingType::TextureUAV:
				{
					auto* Texture = As<FArdaD3D12Texture>(Binding->mObject);
					D3D12_UNORDERED_ACCESS_VIEW_DESC View{};
					View.Format =
					    ToDxgi(Binding->mItem.mView.mFormat == EArdaRHIFormat::Unknown ? Texture->mDesc.mFormat
					                                                                   : Binding->mItem.mView.mFormat);
					View.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
					View.Texture2D.MipSlice = Binding->mItem.mView.mTextureRange.mBaseMipLevel;
					mD3DDevice->CreateUnorderedAccessView(Texture->mResource.Get(), nullptr, &View, Destination);
					break;
				}
				case EArdaRHIBindingType::SamplerFeedbackTextureUAV:
				{
					auto* Feedback = As<FArdaD3D12SamplerFeedbackTexture>(Binding->mObject);
					auto* Paired = AsOrNull<FArdaD3D12Texture>(Feedback->mPairedTexture);
					if (!Paired || !Paired->mResource || !Feedback->mResource)
					{
						return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "D3D12 sampler-feedback UAV has no backing allocation."));
					}
					mD3DDevice->CopyDescriptorsSimple(1,
					    Destination,
					    Feedback->mCpuDescriptor,
					    D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
					break;
				}
				case EArdaRHIBindingType::ConstantBuffer:
				case EArdaRHIBindingType::VolatileConstantBuffer:
				{
					auto* Buffer = As<FArdaD3D12Buffer>(Binding->mObject);
					const auto Range = Binding->mItem.mView.mBufferRange.Resolve(Buffer->mDesc);
					D3D12_CONSTANT_BUFFER_VIEW_DESC View{};
					View.BufferLocation = Buffer->mResource->GetGPUVirtualAddress() + Range.mByteOffset;
					View.SizeInBytes = static_cast<UINT>((Range.mByteSize + 255u) & ~255ull);
					mD3DDevice->CreateConstantBufferView(&View, Destination);
					break;
				}
				case EArdaRHIBindingType::TypedBufferSRV:
				case EArdaRHIBindingType::StructuredBufferSRV:
				case EArdaRHIBindingType::RawBufferSRV:
				case EArdaRHIBindingType::TypedBufferUAV:
				case EArdaRHIBindingType::StructuredBufferUAV:
				case EArdaRHIBindingType::RawBufferUAV:
				{
					auto* Buffer = As<FArdaD3D12Buffer>(Binding->mObject);
					const auto Range = Binding->mItem.mView.mBufferRange.Resolve(Buffer->mDesc);
					const bool bUav = Item.mType == EArdaRHIBindingType::TypedBufferUAV ||
					    Item.mType == EArdaRHIBindingType::StructuredBufferUAV ||
					    Item.mType == EArdaRHIBindingType::RawBufferUAV;
					const bool bRaw = Item.mType == EArdaRHIBindingType::RawBufferSRV ||
					    Item.mType == EArdaRHIBindingType::RawBufferUAV;
					const bool bStructured = Item.mType == EArdaRHIBindingType::StructuredBufferSRV ||
					    Item.mType == EArdaRHIBindingType::StructuredBufferUAV;
					const EArdaRHIFormat Format = Binding->mItem.mView.mFormat == EArdaRHIFormat::Unknown
					    ? Buffer->mDesc.mFormat
					    : Binding->mItem.mView.mFormat;
					const uint32_t Stride = bStructured
					    ? Buffer->mDesc.mStructureStride
					    : (bRaw ? 4u : eastl::max(1u, GetArdaRHIFormatElementSize(Format)));
					const DXGI_FORMAT NativeFormat =
					    bRaw ? DXGI_FORMAT_R32_TYPELESS : (bStructured ? DXGI_FORMAT_UNKNOWN : ToDxgi(Format));
					const uint64_t FirstElement = Range.mByteOffset / Stride;
					const UINT NumElements = static_cast<UINT>(Range.mByteSize / Stride);
					const UINT StructureStride = bStructured ? Stride : 0u;
					if (bUav)
					{
						D3D12_UNORDERED_ACCESS_VIEW_DESC View{};
						View.Format = NativeFormat;
						View.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
						View.Buffer = {FirstElement,
						    NumElements,
						    StructureStride,
						    0,
						    bRaw ? D3D12_BUFFER_UAV_FLAG_RAW : D3D12_BUFFER_UAV_FLAG_NONE};
						mD3DDevice->CreateUnorderedAccessView(Buffer->mResource.Get(), nullptr, &View, Destination);
					}
					else
					{
						D3D12_SHADER_RESOURCE_VIEW_DESC View{};
						View.Format = NativeFormat;
						View.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
						View.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
						View.Buffer = {FirstElement,
						    NumElements,
						    StructureStride,
						    bRaw ? D3D12_BUFFER_SRV_FLAG_RAW : D3D12_BUFFER_SRV_FLAG_NONE};
						mD3DDevice->CreateShaderResourceView(Buffer->mResource.Get(), &View, Destination);
					}
					break;
				}
				default:
					return Fail<FArdaProviderObjectRef>(
					    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "The D3D12 binding type is unsupported."));
				}
			}
		}
		return {Set, {}};
	}

	TArdaRHIResult<ComPtr<ID3D12RootSignature>> FArdaD3D12ProviderDevice::CreateRootSignature(
	    const eastl::vector<FArdaProviderObjectRef>& Layouts,
	    eastl::vector<uint32_t>& OutItemCounts,
	    eastl::vector<uint32_t>& OutPushConstantRoots,
	    bool bLocal)
	{
		eastl::vector<D3D12_ROOT_PARAMETER1> Parameters;
		eastl::vector<D3D12_DESCRIPTOR_RANGE1> Ranges;
		size_t RangeCount = 0;
		bool bDirectHeapIndexing = false;
		for (const auto& LayoutObject : Layouts)
		{
			auto* Layout = As<FArdaD3D12BindingLayout>(LayoutObject);
			bDirectHeapIndexing =
			    bDirectHeapIndexing || (Layout->mbBindless && Layout->mBindlessDesc.mbDirectHeapIndexing);
			for (const auto& Item : Layout->mDesc.mItems)
			{
				if (Item.mType != EArdaRHIBindingType::PushConstants)
				{
					++RangeCount;
				}
			}
		}
		Ranges.resize(RangeCount);
		Parameters.reserve(RangeCount + Layouts.size());
		size_t RangeIndex = 0;
		for (const auto& LayoutObject : Layouts)
		{
			auto* Layout = static_cast<FArdaD3D12BindingLayout*>(LayoutObject.get());
			uint32_t TableCount = 0;
			for (const auto& Item : Layout->mDesc.mItems)
			{
				D3D12_ROOT_PARAMETER1 Parameter{};
				Parameter.ShaderVisibility = ToVisibility(Layout->mDesc.mVisibility);
				if (Item.mType == EArdaRHIBindingType::PushConstants)
				{
					Parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
					Parameter.Constants.ShaderRegister = Item.mSlot;
					Parameter.Constants.RegisterSpace = Layout->mDesc.mRegisterSpace;
					Parameter.Constants.Num32BitValues = eastl::max(1u, (Item.mArraySize + 3u) / 4u);
					OutPushConstantRoots.push_back(static_cast<uint32_t>(Parameters.size()));
				}
				else
				{
					auto& Range = Ranges[RangeIndex++];
					Range.RangeType = ToRangeType(Item.mType);
					Range.NumDescriptors = Layout->mbBindless && Layout->mBindlessDesc.mbUnbounded
					    ? UINT_MAX
					    : eastl::max(1u, Item.mArraySize);
					Range.BaseShaderRegister = Item.mSlot;
					Range.RegisterSpace = Layout->mDesc.mRegisterSpace;
					Range.OffsetInDescriptorsFromTableStart = 0;
					if (Layout->mbBindless && Layout->mBindlessDesc.mbUpdateAfterBind)
					{
						Range.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE |
						    (Range.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER
						            ? D3D12_DESCRIPTOR_RANGE_FLAG_NONE
						            : D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
					}
					Parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
					Parameter.DescriptorTable.NumDescriptorRanges = 1;
					Parameter.DescriptorTable.pDescriptorRanges = &Range;
					++TableCount;
				}
				Parameters.push_back(Parameter);
			}
			OutItemCounts.push_back(TableCount);
		}
		D3D12_ROOT_SIGNATURE_DESC1 Desc{};
		Desc.NumParameters = static_cast<UINT>(Parameters.size());
		Desc.pParameters = Parameters.data();
		Desc.Flags = bLocal ? D3D12_ROOT_SIGNATURE_FLAG_LOCAL_ROOT_SIGNATURE
		                    : D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
		if (!bLocal && bDirectHeapIndexing)
		{
			Desc.Flags = static_cast<D3D12_ROOT_SIGNATURE_FLAGS>(Desc.Flags |
			    D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED |
			    D3D12_ROOT_SIGNATURE_FLAG_SAMPLER_HEAP_DIRECTLY_INDEXED);
		}
		D3D12_VERSIONED_ROOT_SIGNATURE_DESC Versioned{};
		Versioned.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
		Versioned.Desc_1_1 = Desc;
		ComPtr<ID3DBlob> Blob;
		ComPtr<ID3DBlob> Error;
		HRESULT Result = D3D12SerializeVersionedRootSignature(&Versioned, &Blob, &Error);
		if (FAILED(Result))
		{
			const char* Detail = Error ? static_cast<const char*>(Error->GetBufferPointer())
			                           : "Failed to serialize the D3D12 root signature.";
			return Fail<ComPtr<ID3D12RootSignature>>(D3D12Failure(Detail, Result));
		}
		ComPtr<ID3D12RootSignature> Root;
		ARDA_D3D12_TRY_RET(ComPtr<ID3D12RootSignature>,
		    mD3DDevice->CreateRootSignature(0, Blob->GetBufferPointer(), Blob->GetBufferSize(), IID_PPV_ARGS(&Root)),
		    "Failed to create the D3D12 root signature.");
		return {Root, {}};
	}

	TArdaRHIResult<eastl::shared_ptr<FArdaD3D12BindingSet>> FArdaD3D12ProviderDevice::CreateClearView(
	    ID3D12Resource* Resource,
	    const D3D12_UNORDERED_ACCESS_VIEW_DESC& View)
	{
		auto Set = eastl::make_shared<FArdaD3D12BindingSet>();
		Set->mAllocator = mDescriptorAllocator;
		auto Allocation = AllocateDescriptors(false, 1);
		if (!Allocation)
		{
			return {{}, eastl::move(Allocation.mStatus)};
		}
		Set->mAllocations.push_back(Allocation.mValue);
		D3D12_DESCRIPTOR_HEAP_DESC HeapDesc{};
		HeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		HeapDesc.NumDescriptors = 1;
		ARDA_D3D12_TRY_RET(eastl::shared_ptr<FArdaD3D12BindingSet>,
		    mD3DDevice->CreateDescriptorHeap(&HeapDesc, IID_PPV_ARGS(&Set->mClearCpuHeap)),
		    "Failed to create a CPU clear descriptor.");
		const auto Cpu = Set->mClearCpuHeap->GetCPUDescriptorHandleForHeapStart();
		mD3DDevice->CreateUnorderedAccessView(Resource, nullptr, &View, Cpu);
		mD3DDevice->CopyDescriptorsSimple(1, Allocation.mValue.mCpu, Cpu, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		return {eastl::move(Set), {}};
	}
}

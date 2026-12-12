#include "ArdaD3D12Internal.h"

namespace arda::d3d12_detail
{
	namespace
	{
		template <typename ArdaFlag, typename NativeFlag, size_t N>
		NativeFlag MapD3D12FlagBits(ArdaFlag Flags,
		    const std::pair<ArdaFlag, NativeFlag> (&Table)[N],
		    NativeFlag Base = static_cast<NativeFlag>(0)) noexcept
		{
			NativeFlag Result = Base;
			for (const auto& Entry : Table)
			{
				if (HasAnyFlags(Flags, Entry.first))
				{
					Result |= Entry.second;
				}
			}
			return Result;
		}
	}

	FArdaRHIStatus D3D12FailureWithInfo(ID3D12Device* Device, const char* Message, HRESULT Result)
	{
		auto Status = D3D12Failure(Message, Result);
		if (Device &&
		    (Result == DXGI_ERROR_DEVICE_REMOVED || Result == DXGI_ERROR_DEVICE_RESET ||
		        Result == DXGI_ERROR_DEVICE_HUNG))
		{
			const HRESULT RemovedReason = Device->GetDeviceRemovedReason();
			char Suffix[48]{};
			std::snprintf(Suffix,
			    sizeof(Suffix),
			    " (device removed reason 0x%08X)",
			    static_cast<unsigned>(RemovedReason));
			Status.mMessage += Suffix;
		}
		ComPtr<ID3D12InfoQueue> Queue;
		if (!Device || FAILED(Device->QueryInterface(IID_PPV_ARGS(&Queue))))
		{
			return Status;
		}
		const UINT64 Count = Queue->GetNumStoredMessagesAllowedByRetrievalFilter();
		if (!Count)
		{
			return Status;
		}
		SIZE_T Bytes = 0;
		Queue->GetMessage(Count - 1, nullptr, &Bytes);
		eastl::vector<uint8_t> Storage(Bytes);
		auto* NativeMessage = reinterpret_cast<D3D12_MESSAGE*>(Storage.data());
		if (Bytes && SUCCEEDED(Queue->GetMessage(Count - 1, NativeMessage, &Bytes)) && NativeMessage->pDescription)
		{
			Status.mMessage += ": ";
			Status.mMessage += NativeMessage->pDescription;
		}
		return Status;
	}

	DXGI_FORMAT ToDxgi(EArdaRHIFormat Format) noexcept
	{
		static constexpr std::pair<EArdaRHIFormat, DXGI_FORMAT> kFormats[] = {
		    {EArdaRHIFormat::R8UInt, DXGI_FORMAT_R8_UINT},
		    {EArdaRHIFormat::R8SInt, DXGI_FORMAT_R8_SINT},
		    {EArdaRHIFormat::R8UNorm, DXGI_FORMAT_R8_UNORM},
		    {EArdaRHIFormat::R8SNorm, DXGI_FORMAT_R8_SNORM},
		    {EArdaRHIFormat::RG8UInt, DXGI_FORMAT_R8G8_UINT},
		    {EArdaRHIFormat::RG8SInt, DXGI_FORMAT_R8G8_SINT},
		    {EArdaRHIFormat::RG8UNorm, DXGI_FORMAT_R8G8_UNORM},
		    {EArdaRHIFormat::RG8SNorm, DXGI_FORMAT_R8G8_SNORM},
		    {EArdaRHIFormat::R16UInt, DXGI_FORMAT_R16_UINT},
		    {EArdaRHIFormat::R16SInt, DXGI_FORMAT_R16_SINT},
		    {EArdaRHIFormat::R16UNorm, DXGI_FORMAT_R16_UNORM},
		    {EArdaRHIFormat::R16SNorm, DXGI_FORMAT_R16_SNORM},
		    {EArdaRHIFormat::R16Float, DXGI_FORMAT_R16_FLOAT},
		    {EArdaRHIFormat::RGBA8UInt, DXGI_FORMAT_R8G8B8A8_UINT},
		    {EArdaRHIFormat::RGBA8SInt, DXGI_FORMAT_R8G8B8A8_SINT},
		    {EArdaRHIFormat::RGBA8UNorm, DXGI_FORMAT_R8G8B8A8_UNORM},
		    {EArdaRHIFormat::RGBA8SNorm, DXGI_FORMAT_R8G8B8A8_SNORM},
		    {EArdaRHIFormat::BGRA8UNorm, DXGI_FORMAT_B8G8R8A8_UNORM},
		    {EArdaRHIFormat::SRGBA8UNorm, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB},
		    {EArdaRHIFormat::SBGRA8UNorm, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB},
		    {EArdaRHIFormat::R10G10B10A2UNorm, DXGI_FORMAT_R10G10B10A2_UNORM},
		    {EArdaRHIFormat::R11G11B10Float, DXGI_FORMAT_R11G11B10_FLOAT},
		    {EArdaRHIFormat::RG16UInt, DXGI_FORMAT_R16G16_UINT},
		    {EArdaRHIFormat::RG16SInt, DXGI_FORMAT_R16G16_SINT},
		    {EArdaRHIFormat::RG16UNorm, DXGI_FORMAT_R16G16_UNORM},
		    {EArdaRHIFormat::RG16SNorm, DXGI_FORMAT_R16G16_SNORM},
		    {EArdaRHIFormat::RG16Float, DXGI_FORMAT_R16G16_FLOAT},
		    {EArdaRHIFormat::R32UInt, DXGI_FORMAT_R32_UINT},
		    {EArdaRHIFormat::R32SInt, DXGI_FORMAT_R32_SINT},
		    {EArdaRHIFormat::R32Float, DXGI_FORMAT_R32_FLOAT},
		    {EArdaRHIFormat::RGBA16UInt, DXGI_FORMAT_R16G16B16A16_UINT},
		    {EArdaRHIFormat::RGBA16SInt, DXGI_FORMAT_R16G16B16A16_SINT},
		    {EArdaRHIFormat::RGBA16Float, DXGI_FORMAT_R16G16B16A16_FLOAT},
		    {EArdaRHIFormat::RGBA16UNorm, DXGI_FORMAT_R16G16B16A16_UNORM},
		    {EArdaRHIFormat::RGBA16SNorm, DXGI_FORMAT_R16G16B16A16_SNORM},
		    {EArdaRHIFormat::RG32UInt, DXGI_FORMAT_R32G32_UINT},
		    {EArdaRHIFormat::RG32SInt, DXGI_FORMAT_R32G32_SINT},
		    {EArdaRHIFormat::RG32Float, DXGI_FORMAT_R32G32_FLOAT},
		    {EArdaRHIFormat::RGB32UInt, DXGI_FORMAT_R32G32B32_UINT},
		    {EArdaRHIFormat::RGB32SInt, DXGI_FORMAT_R32G32B32_SINT},
		    {EArdaRHIFormat::RGB32Float, DXGI_FORMAT_R32G32B32_FLOAT},
		    {EArdaRHIFormat::RGBA32UInt, DXGI_FORMAT_R32G32B32A32_UINT},
		    {EArdaRHIFormat::RGBA32SInt, DXGI_FORMAT_R32G32B32A32_SINT},
		    {EArdaRHIFormat::RGBA32Float, DXGI_FORMAT_R32G32B32A32_FLOAT},
		    {EArdaRHIFormat::D16, DXGI_FORMAT_D16_UNORM},
		    {EArdaRHIFormat::D24S8, DXGI_FORMAT_D24_UNORM_S8_UINT},
		    {EArdaRHIFormat::D32, DXGI_FORMAT_D32_FLOAT},
		    {EArdaRHIFormat::D32S8, DXGI_FORMAT_D32_FLOAT_S8X24_UINT},
		    {EArdaRHIFormat::BC1UNorm, DXGI_FORMAT_BC1_UNORM},
		    {EArdaRHIFormat::BC1UNormSRGB, DXGI_FORMAT_BC1_UNORM_SRGB},
		    {EArdaRHIFormat::BC2UNorm, DXGI_FORMAT_BC2_UNORM},
		    {EArdaRHIFormat::BC2UNormSRGB, DXGI_FORMAT_BC2_UNORM_SRGB},
		    {EArdaRHIFormat::BC3UNorm, DXGI_FORMAT_BC3_UNORM},
		    {EArdaRHIFormat::BC3UNormSRGB, DXGI_FORMAT_BC3_UNORM_SRGB},
		    {EArdaRHIFormat::BC4UNorm, DXGI_FORMAT_BC4_UNORM},
		    {EArdaRHIFormat::BC4SNorm, DXGI_FORMAT_BC4_SNORM},
		    {EArdaRHIFormat::BC5UNorm, DXGI_FORMAT_BC5_UNORM},
		    {EArdaRHIFormat::BC5SNorm, DXGI_FORMAT_BC5_SNORM},
		    {EArdaRHIFormat::BC6HUFloat, DXGI_FORMAT_BC6H_UF16},
		    {EArdaRHIFormat::BC6HSFloat, DXGI_FORMAT_BC6H_SF16},
		    {EArdaRHIFormat::BC7UNorm, DXGI_FORMAT_BC7_UNORM},
		    {EArdaRHIFormat::BC7UNormSRGB, DXGI_FORMAT_BC7_UNORM_SRGB},
		};
		for (const auto& Entry : kFormats)
		{
			if (Entry.first == Format)
			{
				return Entry.second;
			}
		}
		return DXGI_FORMAT_UNKNOWN;
	}

	D3D12_RESOURCE_STATES ToD3D12State(EArdaRHIResourceState State) noexcept
	{
		if (State == EArdaRHIResourceState::Unknown || State == EArdaRHIResourceState::Common ||
		    State == EArdaRHIResourceState::Present)
		{
			return State == EArdaRHIResourceState::Present ? D3D12_RESOURCE_STATE_PRESENT : D3D12_RESOURCE_STATE_COMMON;
		}
		static constexpr std::pair<EArdaRHIResourceState, D3D12_RESOURCE_STATES> kStates[] = {
		    {EArdaRHIResourceState::ConstantBuffer | EArdaRHIResourceState::VertexBuffer,
		        D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER},
		    {EArdaRHIResourceState::IndexBuffer, D3D12_RESOURCE_STATE_INDEX_BUFFER},
		    {EArdaRHIResourceState::IndirectArgument, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT},
		    {EArdaRHIResourceState::PixelShaderResource, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE},
		    {EArdaRHIResourceState::NonPixelShaderResource | EArdaRHIResourceState::AccelStructBuildInput |
		            EArdaRHIResourceState::AccelStructBuildBlas,
		        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE},
		    {EArdaRHIResourceState::UnorderedAccess, D3D12_RESOURCE_STATE_UNORDERED_ACCESS},
		    {EArdaRHIResourceState::RenderTarget, D3D12_RESOURCE_STATE_RENDER_TARGET},
		    {EArdaRHIResourceState::DepthWrite, D3D12_RESOURCE_STATE_DEPTH_WRITE},
		    {EArdaRHIResourceState::DepthRead, D3D12_RESOURCE_STATE_DEPTH_READ},
		    {EArdaRHIResourceState::CopyDest | EArdaRHIResourceState::CpuRead, D3D12_RESOURCE_STATE_COPY_DEST},
		    {EArdaRHIResourceState::CopySource, D3D12_RESOURCE_STATE_COPY_SOURCE},
		    {EArdaRHIResourceState::ResolveDest, D3D12_RESOURCE_STATE_RESOLVE_DEST},
		    {EArdaRHIResourceState::ResolveSource, D3D12_RESOURCE_STATE_RESOLVE_SOURCE},
		    {EArdaRHIResourceState::ShadingRateSource, D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE},
		};
		return MapD3D12FlagBits(State, kStates, D3D12_RESOURCE_STATE_COMMON);
	}

	D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS ToD3D12BuildFlags(EArdaRHIAccelStructBuildFlags Flags) noexcept
	{
		static constexpr std::pair<EArdaRHIAccelStructBuildFlags, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS>
		    kTable[] = {
		        {EArdaRHIAccelStructBuildFlags::AllowUpdate,
		            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE},
		        {EArdaRHIAccelStructBuildFlags::AllowCompaction,
		            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION},
		        {EArdaRHIAccelStructBuildFlags::PreferFastTrace,
		            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE},
		        {EArdaRHIAccelStructBuildFlags::PreferFastBuild,
		            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD},
		        {EArdaRHIAccelStructBuildFlags::MinimizeMemory,
		            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_MINIMIZE_MEMORY},
		        {EArdaRHIAccelStructBuildFlags::PerformUpdate,
		            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE},
		    };
		return MapD3D12FlagBits(Flags, kTable, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_NONE);
	}

	D3D12_RAYTRACING_GEOMETRY_FLAGS ToD3D12GeometryFlags(EArdaRHIRayTracingGeometryFlags Flags) noexcept
	{
		static constexpr std::pair<EArdaRHIRayTracingGeometryFlags, D3D12_RAYTRACING_GEOMETRY_FLAGS> kTable[] = {
		    {EArdaRHIRayTracingGeometryFlags::Opaque, D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE},
		    {EArdaRHIRayTracingGeometryFlags::NoDuplicateAnyHitInvocation,
		        D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION},
		};
		return MapD3D12FlagBits(Flags, kTable, D3D12_RAYTRACING_GEOMETRY_FLAG_NONE);
	}

	TArdaRHIResult<ComPtr<ID3D12Resource>> CreateD3D12BufferResource(ID3D12Device* Device,
	    uint64_t Size,
	    D3D12_HEAP_TYPE HeapType,
	    D3D12_RESOURCE_STATES State,
	    D3D12_RESOURCE_FLAGS Flags)
	{
		D3D12_HEAP_PROPERTIES Heap{};
		Heap.Type = HeapType;
		Heap.CreationNodeMask = 1;
		Heap.VisibleNodeMask = 1;
		D3D12_RESOURCE_DESC Desc{};
		Desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		Desc.Width = eastl::max<uint64_t>(Size, 1);
		Desc.Height = 1;
		Desc.DepthOrArraySize = 1;
		Desc.MipLevels = 1;
		Desc.SampleDesc.Count = 1;
		Desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		Desc.Flags = Flags;
		ComPtr<ID3D12Resource> Resource;
		const HRESULT Result = Device->CreateCommittedResource(&Heap,
		    D3D12_HEAP_FLAG_NONE,
		    &Desc,
		    State,
		    nullptr,
		    IID_PPV_ARGS(&Resource));
		if (FAILED(Result))
		{
			return Fail<ComPtr<ID3D12Resource>>(D3D12Failure("Failed to allocate a D3D12 ray-tracing buffer.", Result));
		}
		return {eastl::move(Resource), {}};
	}

	D3D12_RESOURCE_DESC ToD3D12ResourceDesc(const FArdaRHITextureDesc& Desc) noexcept
	{
		D3D12_RESOURCE_DESC Resource{};
		Resource.Dimension = Desc.mDimension == EArdaRHITextureDimension::Texture3D
		    ? D3D12_RESOURCE_DIMENSION_TEXTURE3D
		    : (Desc.mDimension == EArdaRHITextureDimension::Texture1D ||
		                  Desc.mDimension == EArdaRHITextureDimension::Texture1DArray
		              ? D3D12_RESOURCE_DIMENSION_TEXTURE1D
		              : D3D12_RESOURCE_DIMENSION_TEXTURE2D);
		Resource.Width = Desc.mWidth;
		Resource.Height = Desc.mHeight;
		Resource.DepthOrArraySize = static_cast<UINT16>(
		    Resource.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? Desc.mDepth : Desc.mArraySize);
		Resource.MipLevels = static_cast<UINT16>(Desc.mMipLevels);
		Resource.Format = ToDxgi(Desc.mFormat);
		Resource.SampleDesc.Count = Desc.mSampleCount;
		Resource.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		if (HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::RenderTarget))
		{
			Resource.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::DepthStencil))
		{
			Resource.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
		}
		if (HasAnyFlags(Desc.mUsage, EArdaRHITextureUsage::UnorderedAccess) || Desc.mbExternalComputeInterop)
		{
			Resource.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		}
		return Resource;
	}

	D3D12_RESOURCE_DESC ToD3D12ResourceDesc(const FArdaRHIBufferDesc& Desc) noexcept
	{
		D3D12_RESOURCE_DESC Resource{};
		Resource.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		Resource.Width = Desc.mByteSize;
		Resource.Height = 1;
		Resource.DepthOrArraySize = 1;
		Resource.MipLevels = 1;
		Resource.SampleDesc.Count = 1;
		Resource.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		if (HasAnyFlags(Desc.mUsage, EArdaRHIBufferUsage::UnorderedAccess) || Desc.mbExternalComputeInterop)
		{
			Resource.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		}
		return Resource;
	}

	D3D12_BLEND ToD3D12Blend(EArdaRHIBlendFactor Value) noexcept
	{
		switch (Value)
		{
		case EArdaRHIBlendFactor::Zero:
			return D3D12_BLEND_ZERO;
		case EArdaRHIBlendFactor::One:
			return D3D12_BLEND_ONE;
		case EArdaRHIBlendFactor::SourceColor:
			return D3D12_BLEND_SRC_COLOR;
		case EArdaRHIBlendFactor::InverseSourceColor:
			return D3D12_BLEND_INV_SRC_COLOR;
		case EArdaRHIBlendFactor::SourceAlpha:
			return D3D12_BLEND_SRC_ALPHA;
		case EArdaRHIBlendFactor::InverseSourceAlpha:
			return D3D12_BLEND_INV_SRC_ALPHA;
		case EArdaRHIBlendFactor::DestinationAlpha:
			return D3D12_BLEND_DEST_ALPHA;
		case EArdaRHIBlendFactor::InverseDestinationAlpha:
			return D3D12_BLEND_INV_DEST_ALPHA;
		case EArdaRHIBlendFactor::DestinationColor:
			return D3D12_BLEND_DEST_COLOR;
		case EArdaRHIBlendFactor::InverseDestinationColor:
			return D3D12_BLEND_INV_DEST_COLOR;
		}
		return D3D12_BLEND_ONE;
	}

	D3D12_DESCRIPTOR_RANGE_TYPE ToRangeType(EArdaRHIBindingType Type) noexcept
	{
		switch (Type)
		{
		case EArdaRHIBindingType::TextureUAV:
		case EArdaRHIBindingType::TypedBufferUAV:
		case EArdaRHIBindingType::StructuredBufferUAV:
		case EArdaRHIBindingType::RawBufferUAV:
		case EArdaRHIBindingType::SamplerFeedbackTextureUAV:
			return D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
		case EArdaRHIBindingType::ConstantBuffer:
		case EArdaRHIBindingType::VolatileConstantBuffer:
			return D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
		case EArdaRHIBindingType::Sampler:
			return D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
		default:
			return D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
		}
	}

	D3D12_SHADER_VISIBILITY ToVisibility(EArdaRHIShaderStage Stage) noexcept
	{
		switch (Stage)
		{
		case EArdaRHIShaderStage::Vertex:
			return D3D12_SHADER_VISIBILITY_VERTEX;
		case EArdaRHIShaderStage::Hull:
			return D3D12_SHADER_VISIBILITY_HULL;
		case EArdaRHIShaderStage::Domain:
			return D3D12_SHADER_VISIBILITY_DOMAIN;
		case EArdaRHIShaderStage::Geometry:
			return D3D12_SHADER_VISIBILITY_GEOMETRY;
		case EArdaRHIShaderStage::Pixel:
			return D3D12_SHADER_VISIBILITY_PIXEL;
		case EArdaRHIShaderStage::Amplification:
			return D3D12_SHADER_VISIBILITY_AMPLIFICATION;
		case EArdaRHIShaderStage::Mesh:
			return D3D12_SHADER_VISIBILITY_MESH;
		default:
			return D3D12_SHADER_VISIBILITY_ALL;
		}
	}

	D3D12_BLEND_DESC ToD3D12BlendState(const FArdaRHIBlendState& State)
	{
		D3D12_BLEND_DESC Result{};
		Result.AlphaToCoverageEnable = State.mbAlphaToCoverage;
		Result.IndependentBlendEnable = TRUE;
		for (uint32_t Index = 0; Index < ArdaRHIMaxRenderTargets; ++Index)
		{
			const auto& Source = State.mTargets[Index];
			auto& Target = Result.RenderTarget[Index];
			Target.BlendEnable = Source.mbEnable;
			Target.LogicOpEnable = FALSE;
			Target.SrcBlend = ToD3D12Blend(Source.mSourceColor);
			Target.DestBlend = ToD3D12Blend(Source.mDestinationColor);
			Target.BlendOp = D3D12_BLEND_OP_ADD;
			Target.SrcBlendAlpha = ToD3D12Blend(Source.mSourceAlpha);
			Target.DestBlendAlpha = ToD3D12Blend(Source.mDestinationAlpha);
			Target.BlendOpAlpha = D3D12_BLEND_OP_ADD;
			Target.LogicOp = D3D12_LOGIC_OP_NOOP;
			Target.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
		}
		return Result;
	}

	D3D12_RASTERIZER_DESC ToD3D12RasterizerState(const FArdaRHIRasterState& State, uint32_t SampleCount)
	{
		D3D12_RASTERIZER_DESC Result{};
		Result.FillMode =
		    State.mFillMode == EArdaRHIFillMode::Wireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
		Result.CullMode = State.mCullMode == EArdaRHICullMode::Front ? D3D12_CULL_MODE_FRONT
		    : State.mCullMode == EArdaRHICullMode::None              ? D3D12_CULL_MODE_NONE
		                                                             : D3D12_CULL_MODE_BACK;
		Result.FrontCounterClockwise = State.mbFrontCounterClockwise;
		Result.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
		Result.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
		Result.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
		Result.DepthClipEnable = State.mbDepthClip;
		Result.MultisampleEnable = SampleCount > 1;
		Result.AntialiasedLineEnable = FALSE;
		Result.ForcedSampleCount = 0;
		Result.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
		return Result;
	}

	D3D12_DEPTH_STENCIL_DESC ToD3D12DepthStencilState(const FArdaRHIDepthStencilState& State)
	{
		D3D12_DEPTH_STENCIL_DESC Result{};
		Result.DepthEnable = State.mbDepthTest;
		Result.DepthWriteMask = State.mbDepthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
		Result.DepthFunc = ToD3D12Comparison(State.mDepthFunc);
		Result.StencilEnable = FALSE;
		Result.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
		Result.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
		return Result;
	}

	FArdaRHIFormatSupport FArdaD3D12ProviderDevice::QueryFormatSupport(EArdaRHIFormat Format) const noexcept
	{
		FArdaRHIFormatSupport Result;
		const DXGI_FORMAT NativeFormat = ToDxgi(Format);
		if (NativeFormat == DXGI_FORMAT_UNKNOWN)
		{
			return Result;
		}
		Result.mNativeFormat = NativeFormat;
		D3D12_FEATURE_DATA_FORMAT_SUPPORT Support{NativeFormat};
		if (FAILED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &Support, sizeof(Support))))
		{
			return Result;
		}
		Result.mbTexture1D = (Support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE1D) != 0;
		Result.mbTexture2D = (Support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) != 0;
		Result.mbTexture3D = (Support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE3D) != 0;
		Result.mbTextureCube = (Support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURECUBE) != 0;
		Result.mbShaderResource =
		    (Support.Support1 & (D3D12_FORMAT_SUPPORT1_SHADER_LOAD | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE)) != 0;
		Result.mbFilterable = (Support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) != 0;
		Result.mbStorage = (Support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) != 0;
		Result.mbStorageLoad = (Support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0;
		Result.mbStorageStore = (Support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0;
		Result.mbColorAttachment = (Support.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET) != 0;
		Result.mbDepthStencilAttachment = (Support.Support1 & D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL) != 0;
		Result.mbBlendable = (Support.Support1 & D3D12_FORMAT_SUPPORT1_BLENDABLE) != 0;
		Result.mbVertexBuffer = (Support.Support1 & D3D12_FORMAT_SUPPORT1_IA_VERTEX_BUFFER) != 0;
		Result.mbBufferShaderResource = (Support.Support1 & D3D12_FORMAT_SUPPORT1_BUFFER) && Result.mbShaderResource;
		Result.mbBufferStorage = (Support.Support1 & D3D12_FORMAT_SUPPORT1_BUFFER) && Result.mbStorage;
		for (UINT Samples = 1; Samples <= D3D12_MAX_MULTISAMPLE_SAMPLE_COUNT; Samples <<= 1)
		{
			D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS Quality{NativeFormat,
			    Samples,
			    D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE,
			    0};
			if (SUCCEEDED(mD3DDevice->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,
			        &Quality,
			        sizeof(Quality))) &&
			    Quality.NumQualityLevels)
			{
				Result.mSampleCounts |= Samples;
			}
		}
		return Result;
	}
}

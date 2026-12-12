#include "CUDA/ArdaCudaModule.h"
#include "CUDA/ArdaRHICuda.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Resources/ArdaCudaTextureBuffer.h"
#include "RHI/Scheduling/ArdaCudaGraph.h"
#include <EASTL/numeric_limits.h>
#include <mutex>

namespace arda
{
	FArdaCudaTensorTypeSupport GetArdaCudaTensorTypeSupport(const FArdaCudaCapabilities& Capabilities,
	    EArdaRHIDataType DataType) noexcept
	{
		FArdaCudaTensorTypeSupport Result;
		if (!Capabilities || !Capabilities.mComputeCapability || !GetArdaRHIDataTypeInfo(DataType).mByteSize)
		{
			return Result;
		}
		Result.mbStorage = true;
		Result.mbInstructionProfileKnown = true;
		const auto Architecture = Capabilities.mComputeCapability;
		// NVIDIA PTX ISA: half-precision add/mul/fma, cvt, dp4a, wmma.mma and mma.
		// https://docs.nvidia.com/cuda/parallel-thread-execution/
		// BF16 fma/conversion precede dedicated BF16 add/mul; integer WMMA precedes integer MMA.
		switch (DataType)
		{
		case EArdaRHIDataType::Float32:
			Result.mbFloat32Conversion = true;
			Result.mbScalarAddMultiply = true;
			Result.mbScalarFma = Architecture >= 20;
			break;
		case EArdaRHIDataType::Float16:
			Result.mbFloat32Conversion = true;
			Result.mbScalarAddMultiply = Architecture >= 53;
			Result.mbScalarFma = Architecture >= 53;
			Result.mbTensorCore = Architecture >= 70;
			break;
		case EArdaRHIDataType::BFloat16:
			Result.mbFloat32Conversion = Architecture >= 80;
			Result.mbScalarAddMultiply = Architecture >= 90;
			Result.mbScalarFma = Architecture >= 80;
			Result.mbTensorCore = Architecture >= 80;
			break;
		case EArdaRHIDataType::Float8E4M3FN:
		case EArdaRHIDataType::Float8E5M2:
			Result.mbFloat32Conversion = Architecture >= 89;
			Result.mbTensorCore = Architecture >= 89;
			break;
		case EArdaRHIDataType::Int8:
		case EArdaRHIDataType::UInt8:
			Result.mbFloat32Conversion = true;
			Result.mbPackedInt8DotProduct = Architecture >= 61;
			Result.mbTensorCore = Architecture >= 72;
			break;
		default:
			Result.mbInstructionProfileKnown = false;
			break;
		}
		return Result;
	}

	bool FArdaCudaArchitecture::Supports(uint32_t DeviceCapability) const noexcept
	{
		if (!mComputeCapability)
		{
			return false;
		}
		if (mbExact || mComputeCapability >= 100)
		{
			return mComputeCapability == DeviceCapability;
		}
		return mComputeCapability / 10 == DeviceCapability / 10 && mComputeCapability <= DeviceCapability;
	}

	FArdaRHIStatus ValidateArdaCudaTextureForCapabilities(const FArdaRHITextureDesc& Desc,
	    const FArdaCudaCapabilities& Capabilities)
	{
		if (!Desc.mbExternalComputeInterop)
		{
			return {};
		}
		if ((Desc.mDimension == EArdaRHITextureDimension::Texture1DArray ||
		        Desc.mDimension == EArdaRHITextureDimension::Texture2DArray) &&
		    !Capabilities.mbLayeredSurfaceAccess)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "Layered CUDA surfaces are not qualified in this execution mode.");
		}
		if (!Capabilities)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Capabilities.mUnavailableReason.c_str());
		}
		if (!Capabilities.mbSurfaceAccess)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Capabilities.mSurfaceUnavailableReason.c_str());
		}
		return ValidateArdaCudaTexture(Desc);
	}

	FArdaRHIStatus ValidateArdaCudaBufferForCapabilities(const FArdaRHIBufferDesc& Desc,
	    const FArdaCudaCapabilities& Capabilities)
	{
		if (!Desc.mbExternalComputeInterop)
		{
			return {};
		}
		return Capabilities
		    ? ValidateArdaCudaBuffer(Desc)
		    : FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Capabilities.mUnavailableReason.c_str());
	}

	FArdaRHIStatus ValidateArdaCudaBuffer(const FArdaRHIBufferDesc& D)
	{
		if (!D.mByteSize || D.mbVirtual || D.mbTiled || D.mMaxVersions || D.mCpuAccess != EArdaRHICpuAccess::None ||
		    HasAnyFlags(D.mUsage, EArdaRHIBufferUsage::AccelStructStorage))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "CUDA requires a nonempty dedicated device-local buffer; AS storage, versioned, placed and sparse buffers are unsupported.");
		}
		return {};
	}

	FArdaRHIStatus ValidateArdaCudaTexture(const FArdaRHITextureDesc& D)
	{
		if (D.mbVirtual || D.mbTiled || D.mSampleCount != 1 ||
		    (D.mDimension != EArdaRHITextureDimension::Texture1D &&
		        D.mDimension != EArdaRHITextureDimension::Texture1DArray &&
		        D.mDimension != EArdaRHITextureDimension::Texture2D &&
		        D.mDimension != EArdaRHITextureDimension::Texture2DArray &&
		        D.mDimension != EArdaRHITextureDimension::Texture3D) ||
		    HasAnyFlags(D.mUsage, EArdaRHITextureUsage::DepthStencil))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "CUDA surfaces require dedicated, non-MSAA, non-depth, non-cube textures.");
		}
		if (GetArdaCudaFormatInfo(D.mFormat).mChannels)
		{
			return {};
		}
		return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
		    "CUDA surfaces require uncompressed integer or floating-point R/RG/RGBA formats; color conversion is explicit.");
	}

	FArdaCudaFormatInfo GetArdaCudaFormatInfo(EArdaRHIFormat Format) noexcept
	{
		// This is the sole channel-layout table used by admission and native imports.
		// Normalized/packed/color formats need an explicit conversion operator.
		switch (Format)
		{
		case EArdaRHIFormat::R8UInt:
			return {EArdaCudaScalarType::UInt, 8, 1};
		case EArdaRHIFormat::R8SInt:
			return {EArdaCudaScalarType::SInt, 8, 1};
		case EArdaRHIFormat::RG8UInt:
			return {EArdaCudaScalarType::UInt, 8, 2};
		case EArdaRHIFormat::RG8SInt:
			return {EArdaCudaScalarType::SInt, 8, 2};
		case EArdaRHIFormat::RGBA8UInt:
			return {EArdaCudaScalarType::UInt, 8, 4};
		case EArdaRHIFormat::RGBA8SInt:
			return {EArdaCudaScalarType::SInt, 8, 4};
		case EArdaRHIFormat::R16UInt:
			return {EArdaCudaScalarType::UInt, 16, 1};
		case EArdaRHIFormat::R16SInt:
			return {EArdaCudaScalarType::SInt, 16, 1};
		case EArdaRHIFormat::R16Float:
			return {EArdaCudaScalarType::Float, 16, 1};
		case EArdaRHIFormat::RG16UInt:
			return {EArdaCudaScalarType::UInt, 16, 2};
		case EArdaRHIFormat::RG16SInt:
			return {EArdaCudaScalarType::SInt, 16, 2};
		case EArdaRHIFormat::RG16Float:
			return {EArdaCudaScalarType::Float, 16, 2};
		case EArdaRHIFormat::RGBA16UInt:
			return {EArdaCudaScalarType::UInt, 16, 4};
		case EArdaRHIFormat::RGBA16SInt:
			return {EArdaCudaScalarType::SInt, 16, 4};
		case EArdaRHIFormat::RGBA16Float:
			return {EArdaCudaScalarType::Float, 16, 4};
		case EArdaRHIFormat::R32UInt:
			return {EArdaCudaScalarType::UInt, 32, 1};
		case EArdaRHIFormat::R32SInt:
			return {EArdaCudaScalarType::SInt, 32, 1};
		case EArdaRHIFormat::R32Float:
			return {EArdaCudaScalarType::Float, 32, 1};
		case EArdaRHIFormat::RG32UInt:
			return {EArdaCudaScalarType::UInt, 32, 2};
		case EArdaRHIFormat::RG32SInt:
			return {EArdaCudaScalarType::SInt, 32, 2};
		case EArdaRHIFormat::RG32Float:
			return {EArdaCudaScalarType::Float, 32, 2};
		case EArdaRHIFormat::RGBA32UInt:
			return {EArdaCudaScalarType::UInt, 32, 4};
		case EArdaRHIFormat::RGBA32SInt:
			return {EArdaCudaScalarType::SInt, 32, 4};
		case EArdaRHIFormat::RGBA32Float:
			return {EArdaCudaScalarType::Float, 32, 4};
		default:
			return {};
		}
	}

	FArdaRHIStatus ValidateArdaCudaKernels(const eastl::vector<FArdaCudaKernel>& Kernels,
	    size_t BindingCount,
	    const FArdaCudaCapabilities& C)
	{
		if (!C)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, C.mUnavailableReason.c_str());
		}
		if (Kernels.size() != 1)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Each CUDA dispatch must contain exactly one kernel or external call.");
		}
		return ValidateArdaCudaKernelBatch(Kernels, BindingCount, C);
	}

	static FArdaRHIStatus ValidateCudaKernel(const FArdaCudaKernel& K,
	    size_t BindingCount,
	    const FArdaCudaCapabilities& C)
	{
		if (!K.mEntry)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "CUDA operation requires a compiled kernel entry.");
		}
		const auto Signature = K.mEntry->GetSignature();
		if (!Signature.mbSupported || !Signature.mType || Signature.mSize != K.mParameters.size() || !Signature.mSize ||
		    !Signature.mAlignment || (Signature.mAlignment & (Signature.mAlignment - 1)))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "CUDA parameter signature or size is invalid.");
		}
		const auto* Module = K.mEntry->GetModule();
		const auto* ModuleKernel = K.mEntry->GetModuleKernel();
		if (bool(Module) != bool(ModuleKernel))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "CUDA module entry has an incomplete artifact descriptor.");
		}
		if (ModuleKernel)
		{
			if (auto Status = ValidateArdaCudaModuleParameters(*ModuleKernel, K); !Status)
			{
				return Status;
			}
		}
		bool Supported = false;
		for (const auto& A : K.mEntry->GetBuildInfo().mArchitectures)
		{
			const bool bVirtualTarget = Module && Module->GetDesc().mFormat == EArdaCudaModuleFormat::Ptx && !A.mbExact;
			if (bVirtualTarget ? A.mComputeCapability <= C.mComputeCapability : A.Supports(C.mComputeCapability))
			{
				Supported = true;
				break;
			}
		}
		if (!Supported)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "No compiled kernel artifact supports this CUDA architecture.");
		}
		if (K.mSharedMemoryBytes > C.mMaxSharedMemoryBytes)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "CUDA shared-memory requirement is invalid.");
		}
		uint64_t Threads = 1;
		for (uint32_t Axis = 0; Axis < 3; ++Axis)
		{
			if (!K.mGridSize[Axis] || K.mGridSize[Axis] > C.mMaxGridSize[Axis] || !K.mBlockSize[Axis] ||
			    K.mBlockSize[Axis] > C.mMaxBlockSize[Axis])
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "CUDA launch dimensions exceed the device limits.");
			}

			// Check before multiplying, including capabilities supplied by custom providers.
			if (Threads > C.mMaxThreadsPerBlock / K.mBlockSize[Axis])
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "CUDA block has too many threads.");
			}
			Threads *= K.mBlockSize[Axis];
		}
		for (size_t I = 0; I < K.mPatches.size(); ++I)
		{
			const auto& P = K.mPatches[I];
			if (P.mBindingIndex >= BindingCount || P.mOffset > K.mParameters.size() ||
			    sizeof(uint64_t) > K.mParameters.size() - P.mOffset || !P.mAlignment ||
			    (P.mAlignment & (P.mAlignment - 1)))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "CUDA parameter resource patch is outside the argument or has invalid alignment.");
			}
			for (size_t J = 0; J < I; ++J)
			{
				if (P.mOffset < K.mPatches[J].mOffset + sizeof(uint64_t) &&
				    K.mPatches[J].mOffset < P.mOffset + sizeof(uint64_t))
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "CUDA resource patches overlap.");
				}
			}
		}
		return {};
	}

	FArdaRHIStatus ValidateArdaCudaKernelBatch(const eastl::vector<FArdaCudaKernel>& Kernels,
	    size_t BindingCount,
	    const FArdaCudaCapabilities& C)
	{
		if (!C)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, C.mUnavailableReason.c_str());
		}
		if (Kernels.empty())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "CUDA batch requires at least one operation.");
		}
		for (const auto& Kernel : Kernels)
		{
			if (auto Status = ValidateCudaKernel(Kernel, BindingCount, C); !Status)
			{
				return Status;
			}
		}
		return {};
	}

	FArdaCudaGraphCache::FArdaCudaGraphCache(EArdaCudaGraphMode Mode, uint32_t MaximumCachedVariants)
	    : mMode(Mode),
	      mMaximumCachedVariants(MaximumCachedVariants)
	{
	}

	FArdaCudaGraphCache::~FArdaCudaGraphCache() = default;

	EArdaCudaGraphMode FArdaCudaGraphCache::GetMode() const noexcept
	{
		return mMode;
	}

	uint32_t FArdaCudaGraphCache::GetMaximumCachedVariants() const noexcept
	{
		return mMaximumCachedVariants;
	}

	FArdaCudaGraphStats FArdaCudaGraphCache::GetStats() const
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		return mStats;
	}

	void FArdaCudaGraphCache::Reset()
	{
		eastl::shared_ptr<void> Retired;
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			Retired.swap(mNativeState);
			mStats.mCachedVariantCount = 0;
		}
	}

	TArdaRHIResult<FArdaCudaTextureBuffer> CreateArdaCudaTextureBuffer(IArdaRHIDevice& Device,
	    const FArdaRHITextureDesc& Texture,
	    const FArdaRHITextureSlice& Slice)
	{
		FArdaCudaTextureBuffer Result;
		if (auto Status = Validate(Texture); !Status)
		{
			return {{}, Status};
		}
		if (auto Status = ResolveArdaRHITextureCopyExtent(Texture, Slice, Texture, Slice, Result.mExtent); !Status)
		{
			return {{}, Status};
		}
		const auto Format = GetArdaCudaFormatInfo(Texture.mFormat);
		if (!Format.mChannels)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			        "CUDA texture buffers require an uncompressed CUDA-compatible color format.")};
		}
		const uint64_t RowBytes = uint64_t(Result.mExtent.mWidth) * Format.mChannels * Format.mBits / 8;
		const uint64_t RowPitch = (RowBytes + 255) & ~uint64_t(255);
		if (RowPitch > eastl::numeric_limits<uint32_t>::max())
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "CUDA texture row pitch overflows.")};
		}
		Result.mLayout.mRowPitch = static_cast<uint32_t>(RowPitch);
		Result.mSlicePitch = RowPitch * Result.mExtent.mHeight;
		if (Result.mSlicePitch > eastl::numeric_limits<uint64_t>::max() / Result.mExtent.mDepth)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "CUDA texture buffer size overflows.")};
		}
		FArdaRHIBufferDesc Buffer;
		Buffer.mByteSize = Result.mSlicePitch * Result.mExtent.mDepth;
		Buffer.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource;
		Buffer.mbExternalComputeInterop = true;
		Buffer.mDebugName = Texture.mDebugName + ".cuda-buffer";
		if (auto Status = ValidateArdaRHITextureBufferCopy(Texture, Slice, Buffer, Result.mLayout, Result.mExtent);
		    !Status)
		{
			return {{}, Status};
		}
		auto Storage = Device.CreateBuffer(Buffer);
		if (!Storage)
		{
			return {{}, Storage.mStatus};
		}
		Result.mBuffer = eastl::move(Storage.mValue);
		return {eastl::move(Result), {}};
	}
}

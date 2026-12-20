/** @file ArdaCudaRuntimeExtension.cpp
 * Dynamically loaded Compute Runtime Extension DLL for CUDA and CUDA-in-Graphics (CiG).
 *
 * Depends ONLY on pure C-ABI headers (ArdaComputeRuntimeExtensionAbi.h and
 * ArdaCudaHostInteropAbi.h) with zero static linkage to ArdaBackend, ArdaNativeCompute,
 * or EASTL.
 */
#include "CUDA/ArdaCudaHostInteropAbi.h"
#include "NativeCompute/ArdaComputeRuntimeExtensionAbi.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace arda
{
	namespace
	{
		struct FArdaCudaExtConfig
		{
			bool mbRequireCiG = false;
		};

		struct FArdaCudaExtDeviceContext
		{
			const FArdaCudaHostInteropApiV1* mCuda = nullptr;
			void* mGraphCache = nullptr;
		};

		struct FArdaCudaExtLoadedKernel
		{
			const FArdaCudaHostInteropApiV1* mCuda = nullptr;
			void* mKernelHandle = nullptr;
			size_t mParameterSize = 0;
			std::vector<FArdaCudaHostPatchV1> mPatches;
			std::vector<EArdaCudaHostArgKind> mBindingKinds;
		};

		struct FArdaCudaExtPreparedWork
		{
			const FArdaCudaHostInteropApiV1* mCuda = nullptr;
			void* mKernelHandle = nullptr;
			void* mGraphCache = nullptr;
			std::vector<FArdaCudaHostBindingV1> mBindings;
			std::vector<uint8_t> mParameters;
			std::vector<FArdaCudaHostPatchV1> mPatches;
			FArdaComputeExtLaunchV1 mLaunch;
		};

		void WriteCudaExtError(char* OutError, size_t Capacity, const char* Message) noexcept
		{
			if (OutError && Capacity)
			{
				std::snprintf(OutError, Capacity, "%s", Message ? Message : "");
			}
		}

		EArdaComputeExtStatus TranslateHostCode(int32_t Code) noexcept
		{
			switch (Code)
			{
			case 0:
				return EArdaComputeExtStatus::Ok;
			case 1:
				return EArdaComputeExtStatus::InvalidArgument;
			case 2:
				return EArdaComputeExtStatus::Unsupported;
			case 3:
				return EArdaComputeExtStatus::InvalidState;
			default:
				return EArdaComputeExtStatus::BackendFailure;
			}
		}

		const FArdaCudaHostInteropApiV1* QueryCudaHostInterop(const FArdaComputeRuntimeHostApiV1* HostApi,
		    char* OutError,
		    size_t OutErrorCapacity) noexcept
		{
			if (!HostApi || !HostApi->mQueryHostInterop)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Host runtime API does not expose interop lookup.");
				return nullptr;
			}
			const auto* Api =
			    static_cast<const FArdaCudaHostInteropApiV1*>(HostApi->mQueryHostInterop(ArdaCudaHostInteropServiceId));
			if (!Api || Api->mAbiVersion != ArdaCudaHostInteropAbiVersion ||
			    Api->mStructSize < sizeof(FArdaCudaHostInteropApiV1))
			{
				WriteCudaExtError(OutError,
				    OutErrorCapacity,
				    "CUDA host interop service (arda.interop.cuda.v1) is unavailable.");
				return nullptr;
			}
			return Api;
		}

		uint32_t ParsePtxTargetSm(const uint8_t* Bytes, size_t ByteSize) noexcept
		{
			if (!Bytes || ByteSize < 12)
			{
				return 50u;
			}
			const char* Text = reinterpret_cast<const char*>(Bytes);
			const char* End = Text + ByteSize;
			constexpr char Token[] = ".target sm_";
			constexpr size_t TokenLen = sizeof(Token) - 1;
			for (const char* Cursor = Text; Cursor + TokenLen < End; ++Cursor)
			{
				if (std::memcmp(Cursor, Token, TokenLen) == 0)
				{
					const char* Digits = Cursor + TokenLen;
					uint32_t Sm = 0;
					bool bFoundDigit = false;
					while (Digits < End && std::isdigit(static_cast<unsigned char>(*Digits)))
					{
						Sm = Sm * 10u + static_cast<uint32_t>(*Digits - '0');
						++Digits;
						bFoundDigit = true;
					}
					if (bFoundDigit && Sm >= 30u)
					{
						return Sm;
					}
				}
			}
			return 50u;
		}

		EArdaComputeExtStatus CudaProbeDevice(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    const void* HostDevice,
		    FArdaComputeRuntimeProbeResultV1* OutProbe,
		    void** OutDeviceContext,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostDevice || !OutProbe || !OutDeviceContext)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Invalid CUDA probe arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutProbe = {};
			*OutDeviceContext = nullptr;

			const auto* Cuda = QueryCudaHostInterop(HostApi, OutError, OutErrorCapacity);
			if (!Cuda)
			{
				return EArdaComputeExtStatus::Unsupported;
			}

			FArdaCudaHostCapabilitiesV1 Caps;
			Cuda->mGetCapabilities(HostDevice, &Caps);
			if (Caps.mLaunchMode == EArdaCudaHostLaunchMode::None)
			{
				WriteCudaExtError(OutError,
				    OutErrorCapacity,
				    Caps.mUnavailableReason[0] != '\0' ? Caps.mUnavailableReason : "CUDA interop is unavailable.");
				return EArdaComputeExtStatus::Unsupported;
			}

			const auto* Config = static_cast<const FArdaCudaExtConfig*>(UserData);
			const bool bIsCiG = Caps.mLaunchMode == EArdaCudaHostLaunchMode::D3D12CiG ||
			    Caps.mLaunchMode == EArdaCudaHostLaunchMode::VulkanCiG;
			if (Config && Config->mbRequireCiG && !bIsCiG)
			{
				WriteCudaExtError(OutError,
				    OutErrorCapacity,
				    "CUDA-in-Graphics (CiG) is unavailable on this device configuration.");
				return EArdaComputeExtStatus::Unsupported;
			}

			OutProbe->mExecutionMode = Caps.mLaunchMode == EArdaCudaHostLaunchMode::D3D12CiG
			    ? EArdaComputeExtExecutionMode::Direct
			    : EArdaComputeExtExecutionMode::ContextSwitching;
			OutProbe->mComputeArch = Caps.mComputeCapability;
			OutProbe->mMaxThreadsPerBlock = Caps.mMaxThreadsPerBlock;
			OutProbe->mMaxSharedMemoryBytes = Caps.mMaxSharedMemoryBytes;

			uint32_t FeatureCount = 0;
			const auto AddFeature = [&](const char* Name, uint64_t Value)
			{
				if (FeatureCount < 32u)
				{
					OutProbe->mFeatures[FeatureCount].mName = Name;
					OutProbe->mFeatures[FeatureCount].mValue = Value;
					++FeatureCount;
				}
			};
			AddFeature("native-compute.cuda", 1u);
			AddFeature("native-compute.cuda.compute-capability", Caps.mComputeCapability);
			AddFeature("native-compute.cuda.max-threads-per-block", Caps.mMaxThreadsPerBlock);
			AddFeature("native-compute.cuda.max-shared-memory-bytes", Caps.mMaxSharedMemoryBytes);
			AddFeature("native-compute.cuda.surfaces", Caps.mbSurfaceAccess);
			AddFeature("native-compute.cuda.layered-surfaces", Caps.mbLayeredSurfaceAccess);
			AddFeature("native-compute.cuda.cig", bIsCiG ? 1u : 0u);
			uint64_t LaunchModeMask = 0;
			if (Caps.mLaunchMode == EArdaCudaHostLaunchMode::D3D12CiG)
			{
				LaunchModeMask = 1u << 0;
			}
			else if (Caps.mLaunchMode == EArdaCudaHostLaunchMode::VulkanCiG)
			{
				LaunchModeMask = 1u << 1;
			}
			else
			{
				LaunchModeMask = 1u << 2;
			}
			AddFeature("native-compute.cuda.launch-modes", LaunchModeMask);
			OutProbe->mFeatureCount = FeatureCount;

			auto* DevCtx = new FArdaCudaExtDeviceContext();
			DevCtx->mCuda = Cuda;
			DevCtx->mGraphCache = Cuda->mCreateGraphCache ? Cuda->mCreateGraphCache() : nullptr;
			*OutDeviceContext = DevCtx;
			return EArdaComputeExtStatus::Ok;
		}

		void CudaDestroyDeviceContext(void*, void* DeviceContext)
		{
			auto* DevCtx = static_cast<FArdaCudaExtDeviceContext*>(DeviceContext);
			if (!DevCtx)
			{
				return;
			}
			if (DevCtx->mCuda && DevCtx->mCuda->mDestroyGraphCache && DevCtx->mGraphCache)
			{
				DevCtx->mCuda->mDestroyGraphCache(DevCtx->mGraphCache);
			}
			delete DevCtx;
		}

		void CudaConfigureBufferDesc(void*, uint32_t*, uint8_t* InOutExternalComputeInterop)
		{
			if (InOutExternalComputeInterop)
			{
				*InOutExternalComputeInterop = 1u;
			}
		}

		void CudaConfigureTextureDesc(void*, uint32_t*, uint8_t* InOutExternalComputeInterop)
		{
			if (InOutExternalComputeInterop)
			{
				*InOutExternalComputeInterop = 1u;
			}
		}

		uint32_t CudaGetRequiredState(void*, const FArdaComputeRuntimeSlotV1*)
		{
			return ArdaComputeExtStateUnorderedAccess;
		}

		EArdaComputeExtStatus CudaQueryHandoff(void*,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    const void* HostDevice,
		    void*,
		    const FArdaComputeRuntimeSlotV1* Slot,
		    const FArdaComputeRuntimeViewV1* View,
		    FArdaComputeRuntimeHandoffResultV1* OutHandoff,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostApi || !HostDevice || !Slot || !View || !OutHandoff)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Invalid CUDA QueryHandoff arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutHandoff = {};
			OutHandoff->mKind = EArdaComputeExtHandoff::Unsupported;
			OutHandoff->mRequiredRhiState = ArdaComputeExtStateUnorderedAccess;

			if (!View->mHostResource)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "CUDA resource view requires a valid RHI resource.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			const auto* Cuda = QueryCudaHostInterop(HostApi, OutError, OutErrorCapacity);
			if (!Cuda)
			{
				return EArdaComputeExtStatus::Unsupported;
			}

			FArdaComputeHostResourceDescV1 ResDesc;
			if (!HostApi->mGetResourceDesc(View->mHostResource, &ResDesc))
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Failed to inspect RHI resource descriptor.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			FArdaCudaHostResourceInfoV1 CudaInfo;
			Cuda->mGetResourceInfo(View->mHostResource, &CudaInfo);

			if (Slot->mKind == EArdaComputeExtResourceKind::Buffer)
			{
				if (ResDesc.mKind == EArdaComputeExtResourceKind::Buffer)
				{
					if (ResDesc.mCpuAccess == 0 && CudaInfo.mbSharingEnabled != 0 && CudaInfo.mbIsLinearBuffer != 0)
					{
						OutHandoff->mKind = EArdaComputeExtHandoff::Direct;
					}
					else
					{
						OutHandoff->mKind = EArdaComputeExtHandoff::ConversionRequired;
					}
					return EArdaComputeExtStatus::Ok;
				}
				if (ResDesc.mKind == EArdaComputeExtResourceKind::Texture)
				{
					if (ResDesc.mSampleCount == 1 && ResDesc.mArraySize == 1 && ResDesc.mbDepthFormat == 0 &&
					    ResDesc.mFormatPlaneCount == 1 && View->mMipLevel < ResDesc.mMipLevels)
					{
						OutHandoff->mKind = EArdaComputeExtHandoff::ConversionRequired;
					}
					else
					{
						OutHandoff->mKind = EArdaComputeExtHandoff::Unsupported;
					}
					return EArdaComputeExtStatus::Ok;
				}
				return EArdaComputeExtStatus::Ok;
			}

			if (Slot->mKind == EArdaComputeExtResourceKind::Texture)
			{
				if (ResDesc.mKind != EArdaComputeExtResourceKind::Texture)
				{
					return EArdaComputeExtStatus::Ok;
				}
				FArdaCudaHostCapabilitiesV1 Caps;
				Cuda->mGetCapabilities(HostDevice, &Caps);
				if (Caps.mbSurfaceAccess == 0)
				{
					return EArdaComputeExtStatus::Ok;
				}
				if (ResDesc.mArraySize > 1 && Caps.mbLayeredSurfaceAccess == 0)
				{
					return EArdaComputeExtStatus::Ok;
				}
				if (ResDesc.mSampleCount != 1 || ResDesc.mbDepthFormat != 0 || ResDesc.mFormatPlaneCount != 1 ||
				    View->mMipLevel >= ResDesc.mMipLevels)
				{
					return EArdaComputeExtStatus::Ok;
				}
				const uint32_t EffectiveFormat = Slot->mFormat != 0 ? Slot->mFormat : ResDesc.mFormat;
				if (Cuda->mGetFormatChannelCount(EffectiveFormat) == 0)
				{
					return EArdaComputeExtStatus::Ok;
				}
				const bool bFormatMatches = (Slot->mFormat == 0 || Slot->mFormat == ResDesc.mFormat);
				if (bFormatMatches && CudaInfo.mbSharingEnabled != 0 && CudaInfo.mbIsSurface != 0)
				{
					OutHandoff->mKind = EArdaComputeExtHandoff::Direct;
				}
				else
				{
					OutHandoff->mKind = EArdaComputeExtHandoff::ConversionRequired;
				}
				return EArdaComputeExtStatus::Ok;
			}

			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus CudaAllocateStagingResource(void*,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    void* HostDevice,
		    void*,
		    const FArdaComputeRuntimeSlotV1* NativeSlot,
		    const FArdaComputeRuntimeViewV1* GraphicsView,
		    void** OutHostResourceRef,
		    uint64_t* OutByteOffset,
		    uint64_t* OutByteSize,
		    uint32_t* OutMipLevel,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostApi || !HostDevice || !NativeSlot || !GraphicsView || !GraphicsView->mHostResource ||
			    !OutHostResourceRef)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Invalid CUDA staging allocation arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			FArdaComputeHostResourceDescV1 ResDesc;
			if (!HostApi->mGetResourceDesc(GraphicsView->mHostResource, &ResDesc))
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Failed to inspect graphics resource for CUDA staging.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			const uint32_t BufferUsage =
			    ArdaComputeExtBufferUsageShaderResource | ArdaComputeExtBufferUsageUnorderedAccess;

			if (NativeSlot->mKind == EArdaComputeExtResourceKind::Buffer)
			{
				uint64_t ResolvedSize = 0;
				EArdaComputeExtStatus Status = EArdaComputeExtStatus::Unsupported;
				if (ResDesc.mKind == EArdaComputeExtResourceKind::Buffer)
				{
					Status = HostApi->mCreateStagingBuffer(HostDevice,
					    GraphicsView->mHostResource,
					    GraphicsView->mByteOffset,
					    GraphicsView->mByteSize,
					    BufferUsage,
					    1u,
					    OutHostResourceRef,
					    &ResolvedSize,
					    OutError,
					    OutErrorCapacity);
				}
				else if (ResDesc.mKind == EArdaComputeExtResourceKind::Texture)
				{
					Status = HostApi->mCreateTextureStagingBuffer(HostDevice,
					    GraphicsView->mHostResource,
					    GraphicsView->mMipLevel,
					    BufferUsage,
					    1u,
					    OutHostResourceRef,
					    &ResolvedSize,
					    OutError,
					    OutErrorCapacity);
				}
				if (Status == EArdaComputeExtStatus::Ok)
				{
					if (OutByteOffset)
					{
						*OutByteOffset = 0;
					}
					if (OutByteSize)
					{
						*OutByteSize = ResolvedSize;
					}
					if (OutMipLevel)
					{
						*OutMipLevel = 0;
					}
				}
				return Status;
			}

			if (NativeSlot->mKind == EArdaComputeExtResourceKind::Texture &&
			    ResDesc.mKind == EArdaComputeExtResourceKind::Texture)
			{
				const uint32_t TextureUsage =
				    ArdaComputeExtTextureUsageShaderResource | ArdaComputeExtTextureUsageUnorderedAccess;
				const auto Status = HostApi->mCreateStagingTexture(HostDevice,
				    GraphicsView->mHostResource,
				    GraphicsView->mMipLevel,
				    NativeSlot->mFormat,
				    TextureUsage,
				    1u,
				    OutHostResourceRef,
				    OutError,
				    OutErrorCapacity);
				if (Status == EArdaComputeExtStatus::Ok && OutMipLevel)
				{
					*OutMipLevel = 0;
				}
				return Status;
			}

			WriteCudaExtError(OutError, OutErrorCapacity, "Unsupported CUDA staging resource kind combination.");
			return EArdaComputeExtStatus::Unsupported;
		}

		EArdaComputeExtStatus CudaLoadKernel(void*,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    const FArdaComputeRuntimeBinaryV1* Binary,
		    const FArdaComputeRuntimeKernelLayoutV1* Layout,
		    void** OutKernelHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!Binary || !Layout || !OutKernelHandle)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Invalid CUDA LoadKernel arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutKernelHandle = nullptr;

			const auto* Cuda = QueryCudaHostInterop(HostApi, OutError, OutErrorCapacity);
			if (!Cuda)
			{
				return EArdaComputeExtStatus::Unsupported;
			}

			if (!Binary->mFormat || !Binary->mEntryPoint || !*Binary->mEntryPoint || !Binary->mBytes ||
			    Binary->mByteSize == 0)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "CUDA kernel binary is missing bytecode or entry point.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			EArdaCudaHostModuleFormat Format = EArdaCudaHostModuleFormat::Ptx;
			if (std::strcmp(Binary->mFormat, "ptx") == 0)
			{
				Format = EArdaCudaHostModuleFormat::Ptx;
			}
			else if (std::strcmp(Binary->mFormat, "cubin") == 0)
			{
				Format = EArdaCudaHostModuleFormat::Cubin;
			}
			else
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "CUDA runtime accepts only 'ptx' or 'cubin' binaries.");
				return EArdaComputeExtStatus::Unsupported;
			}

			std::vector<FArdaCudaHostArgV1> HostArgs;
			std::vector<FArdaCudaHostPatchV1> Patches;
			std::vector<EArdaCudaHostArgKind> BindingKinds;
			HostArgs.reserve(Layout->mArgumentCount);

			for (uint32_t I = 0; I < Layout->mArgumentCount; ++I)
			{
				const auto& Src = Layout->mArguments[I];
				FArdaCudaHostArgV1 Arg;
				Arg.mOffset = Src.mOffset;
				Arg.mSize = Src.mSize;
				Arg.mAlignment = Src.mAlignment;
				if (Src.mKind == EArdaComputeExtArgKind::Buffer)
				{
					Arg.mKind = EArdaCudaHostArgKind::Buffer;
					FArdaCudaHostPatchV1 Patch;
					Patch.mBindingIndex = static_cast<uint32_t>(BindingKinds.size());
					Patch.mOffset = Src.mOffset;
					Patch.mAlignment = 1;
					Patches.push_back(Patch);
					BindingKinds.push_back(EArdaCudaHostArgKind::Buffer);
				}
				else if (Src.mKind == EArdaComputeExtArgKind::Surface)
				{
					Arg.mKind = EArdaCudaHostArgKind::Surface;
					FArdaCudaHostPatchV1 Patch;
					Patch.mBindingIndex = static_cast<uint32_t>(BindingKinds.size());
					Patch.mOffset = Src.mOffset;
					Patch.mAlignment = 1;
					Patches.push_back(Patch);
					BindingKinds.push_back(EArdaCudaHostArgKind::Surface);
				}
				else
				{
					Arg.mKind = EArdaCudaHostArgKind::Value;
				}
				HostArgs.push_back(Arg);
			}

			FArdaCudaHostArchV1 Arch;
			if (Binary->mTargetArch != 0)
			{
				Arch.mComputeCapability = Binary->mTargetArch;
				Arch.mbExact = Binary->mbExactArch != 0 ? 1u : 0u;
			}
			else
			{
				Arch.mComputeCapability =
				    Format == EArdaCudaHostModuleFormat::Ptx ? ParsePtxTargetSm(Binary->mBytes, Binary->mByteSize) : 50u;
				Arch.mbExact = 0u;
			}

			const char* Identity =
			    (Binary->mBinaryId && *Binary->mBinaryId) ? Binary->mBinaryId : Binary->mEntryPoint;

			void* ModuleKernelHandle = nullptr;
			const int32_t Code = Cuda->mCreateModuleKernel(Format,
			    Binary->mBytes,
			    Binary->mByteSize,
			    Identity,
			    Binary->mEntryPoint,
			    &Arch,
			    1u,
			    Layout->mParameterSize,
			    Layout->mParameterAlignment,
			    HostArgs.empty() ? nullptr : HostArgs.data(),
			    static_cast<uint32_t>(HostArgs.size()),
			    &ModuleKernelHandle,
			    OutError,
			    OutErrorCapacity);
			if (Code != 0)
			{
				return TranslateHostCode(Code);
			}

			auto* Loaded = new FArdaCudaExtLoadedKernel();
			Loaded->mCuda = Cuda;
			Loaded->mKernelHandle = ModuleKernelHandle;
			Loaded->mParameterSize = Layout->mParameterSize;
			Loaded->mPatches = std::move(Patches);
			Loaded->mBindingKinds = std::move(BindingKinds);
			*OutKernelHandle = Loaded;
			return EArdaComputeExtStatus::Ok;
		}

		void CudaDestroyKernel(void*, void* KernelHandle)
		{
			auto* Loaded = static_cast<FArdaCudaExtLoadedKernel*>(KernelHandle);
			if (!Loaded)
			{
				return;
			}
			if (Loaded->mCuda && Loaded->mCuda->mDestroyModuleKernel && Loaded->mKernelHandle)
			{
				Loaded->mCuda->mDestroyModuleKernel(Loaded->mKernelHandle);
			}
			delete Loaded;
		}

		EArdaComputeExtStatus CudaCheckSupport(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    const void* HostDevice,
		    void*,
		    EArdaComputeExtQueueType Queue,
		    const FArdaComputeRuntimeOperandInfoV1* Operand,
		    void* KernelHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostDevice || !Operand || !KernelHandle)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Invalid CUDA CheckSupport arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			if (Queue == EArdaComputeExtQueueType::Copy)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "CUDA runtime cannot execute on the Copy queue.");
				return EArdaComputeExtStatus::Unsupported;
			}

			const auto* Cuda = QueryCudaHostInterop(HostApi, OutError, OutErrorCapacity);
			if (!Cuda)
			{
				return EArdaComputeExtStatus::Unsupported;
			}

			FArdaCudaHostCapabilitiesV1 Caps;
			Cuda->mGetCapabilities(HostDevice, &Caps);
			if (Caps.mLaunchMode == EArdaCudaHostLaunchMode::None)
			{
				WriteCudaExtError(OutError,
				    OutErrorCapacity,
				    Caps.mUnavailableReason[0] != '\0' ? Caps.mUnavailableReason : "CUDA interop is unavailable.");
				return EArdaComputeExtStatus::Unsupported;
			}
			const auto* Config = static_cast<const FArdaCudaExtConfig*>(UserData);
			if (Config && Config->mbRequireCiG && Caps.mLaunchMode == EArdaCudaHostLaunchMode::ContextSwitch)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "CUDA-in-Graphics (CiG) is unavailable on this device.");
				return EArdaComputeExtStatus::Unsupported;
			}
			if (Caps.mLaunchMode == EArdaCudaHostLaunchMode::D3D12CiG && Queue != EArdaComputeExtQueueType::Graphics)
			{
				WriteCudaExtError(OutError,
				    OutErrorCapacity,
				    "D3D12 CUDA-in-Graphics requires the Graphics command queue.");
				return EArdaComputeExtStatus::Unsupported;
			}

			const auto* Loaded = static_cast<const FArdaCudaExtLoadedKernel*>(KernelHandle);
			if (Operand->mParameterSize != Loaded->mParameterSize)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "CUDA kernel parameter size does not match operand.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			if (Operand->mSlotCount < Loaded->mBindingKinds.size())
			{
				WriteCudaExtError(OutError,
				    OutErrorCapacity,
				    "Operand declares fewer resource slots than required by CUDA kernel patches.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			for (size_t I = 0; I < Loaded->mBindingKinds.size(); ++I)
			{
				const auto& Slot = Operand->mSlots[I];
				if (Loaded->mBindingKinds[I] == EArdaCudaHostArgKind::Buffer &&
				    Slot.mKind != EArdaComputeExtResourceKind::Buffer)
				{
					WriteCudaExtError(OutError, OutErrorCapacity, "CUDA buffer argument requires a Buffer slot.");
					return EArdaComputeExtStatus::InvalidArgument;
				}
				if (Loaded->mBindingKinds[I] == EArdaCudaHostArgKind::Surface)
				{
					if (Slot.mKind != EArdaComputeExtResourceKind::Texture)
					{
						WriteCudaExtError(OutError, OutErrorCapacity, "CUDA surface argument requires a Texture slot.");
						return EArdaComputeExtStatus::InvalidArgument;
					}
					if (Caps.mbSurfaceAccess == 0)
					{
						WriteCudaExtError(OutError,
						    OutErrorCapacity,
						    "CUDA surface interop is unavailable on this device.");
						return EArdaComputeExtStatus::Unsupported;
					}
				}
			}

			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus CudaPrepareWork(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    void* HostDevice,
		    void* DeviceContext,
		    EArdaComputeExtQueueType Queue,
		    const FArdaComputeRuntimeOperandInfoV1* Operand,
		    void* KernelHandle,
		    const FArdaComputeRuntimeViewV1* Views,
		    uint32_t ViewCount,
		    const uint8_t* Parameters,
		    size_t ParameterSize,
		    const FArdaComputeExtLaunchV1* Launch,
		    void** OutWorkHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostDevice || !Operand || !KernelHandle || !Launch || !OutWorkHandle)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Invalid CUDA PrepareWork arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutWorkHandle = nullptr;

			const auto Support = CudaCheckSupport(
			    UserData, HostApi, HostDevice, DeviceContext, Queue, Operand, KernelHandle, OutError, OutErrorCapacity);
			if (Support != EArdaComputeExtStatus::Ok)
			{
				return Support;
			}

			const auto* Loaded = static_cast<const FArdaCudaExtLoadedKernel*>(KernelHandle);
			const auto* DevCtx = static_cast<const FArdaCudaExtDeviceContext*>(DeviceContext);

			auto* Work = new FArdaCudaExtPreparedWork();
			Work->mCuda = Loaded->mCuda;
			Work->mKernelHandle = Loaded->mKernelHandle;
			Work->mGraphCache = DevCtx ? DevCtx->mGraphCache : nullptr;
			Work->mPatches = Loaded->mPatches;
			Work->mLaunch = *Launch;
			if (Parameters && ParameterSize > 0)
			{
				Work->mParameters.assign(Parameters, Parameters + ParameterSize);
			}

			Work->mBindings.reserve(ViewCount);
			for (uint32_t I = 0; I < ViewCount; ++I)
			{
				if (!Views || !Views[I].mHostResource)
				{
					delete Work;
					WriteCudaExtError(OutError, OutErrorCapacity, "CUDA binding view references a null resource.");
					return EArdaComputeExtStatus::InvalidArgument;
				}
				FArdaCudaHostBindingV1 Binding;
				Binding.mHostResource = Views[I].mHostResource;
				Binding.mAccess = I < Operand->mSlotCount ? static_cast<uint8_t>(Operand->mSlots[I].mAccess) : 0u;
				Binding.mMipLevel = Views[I].mMipLevel;
				Binding.mByteOffset = Views[I].mByteOffset;
				Binding.mByteSize = Views[I].mByteSize;
				Work->mBindings.push_back(Binding);
			}

			FArdaCudaHostLaunchV1 HostLaunch;
			HostLaunch.mKernelHandle = Work->mKernelHandle;
			HostLaunch.mBindings = Work->mBindings.empty() ? nullptr : Work->mBindings.data();
			HostLaunch.mBindingCount = static_cast<uint32_t>(Work->mBindings.size());
			for (int Axis = 0; Axis < 3; ++Axis)
			{
				HostLaunch.mGridSize[Axis] = Work->mLaunch.mGridSize[Axis];
				HostLaunch.mBlockSize[Axis] = Work->mLaunch.mBlockSize[Axis];
			}
			HostLaunch.mSharedMemoryBytes = Work->mLaunch.mSharedMemoryBytes;
			HostLaunch.mParameters = Work->mParameters.empty() ? nullptr : Work->mParameters.data();
			HostLaunch.mParameterSize = Work->mParameters.size();
			HostLaunch.mPatches = Work->mPatches.empty() ? nullptr : Work->mPatches.data();
			HostLaunch.mPatchCount = static_cast<uint32_t>(Work->mPatches.size());

			const int32_t ValidateCode =
			    Work->mCuda->mValidateLaunch(HostDevice, &HostLaunch, OutError, OutErrorCapacity);
			if (ValidateCode != 0)
			{
				delete Work;
				return TranslateHostCode(ValidateCode);
			}

			*OutWorkHandle = Work;
			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus CudaRecordBatch(void*,
		    const FArdaComputeRuntimeHostApiV1*,
		    void* HostCommandList,
		    void* const* WorkHandles,
		    uint32_t WorkCount,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostCommandList || !WorkHandles || WorkCount == 0)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Invalid CUDA batch recording arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			const auto* First = static_cast<const FArdaCudaExtPreparedWork*>(WorkHandles[0]);
			if (!First || !First->mCuda || !First->mCuda->mDispatchBatch)
			{
				WriteCudaExtError(OutError, OutErrorCapacity, "Invalid CUDA prepared work handle.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			std::vector<FArdaCudaHostLaunchV1> Launches;
			Launches.reserve(WorkCount);
			for (uint32_t I = 0; I < WorkCount; ++I)
			{
				const auto* Work = static_cast<const FArdaCudaExtPreparedWork*>(WorkHandles[I]);
				if (!Work)
				{
					WriteCudaExtError(OutError, OutErrorCapacity, "CUDA batch contains a null work handle.");
					return EArdaComputeExtStatus::InvalidArgument;
				}
				FArdaCudaHostLaunchV1 Launch;
				Launch.mKernelHandle = Work->mKernelHandle;
				Launch.mBindings = Work->mBindings.empty() ? nullptr : Work->mBindings.data();
				Launch.mBindingCount = static_cast<uint32_t>(Work->mBindings.size());
				for (int Axis = 0; Axis < 3; ++Axis)
				{
					Launch.mGridSize[Axis] = Work->mLaunch.mGridSize[Axis];
					Launch.mBlockSize[Axis] = Work->mLaunch.mBlockSize[Axis];
				}
				Launch.mSharedMemoryBytes = Work->mLaunch.mSharedMemoryBytes;
				Launch.mParameters = Work->mParameters.empty() ? nullptr : Work->mParameters.data();
				Launch.mParameterSize = Work->mParameters.size();
				Launch.mPatches = Work->mPatches.empty() ? nullptr : Work->mPatches.data();
				Launch.mPatchCount = static_cast<uint32_t>(Work->mPatches.size());
				Launches.push_back(Launch);
			}

			const int32_t Code = First->mCuda->mDispatchBatch(
			    HostCommandList, Launches.data(), static_cast<uint32_t>(Launches.size()), First->mGraphCache, OutError,
			    OutErrorCapacity);
			return TranslateHostCode(Code);
		}

		EArdaComputeExtStatus CudaRecordWork(void* UserData,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    void* HostCommandList,
		    void* WorkHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			return CudaRecordBatch(UserData, HostApi, HostCommandList, &WorkHandle, 1u, OutError, OutErrorCapacity);
		}

		void CudaDestroyWork(void*, void* WorkHandle)
		{
			delete static_cast<FArdaCudaExtPreparedWork*>(WorkHandle);
		}

		FArdaCudaExtConfig gCudaGeneralConfig{false};
		FArdaCudaExtConfig gCudaCiGConfig{true};

		const char* const gCudaGraphicsApis[] = {"*"};
		const char* const gCudaKernelFormats[] = {"ptx", "cubin"};
		const FArdaComputeRuntimeCategoryV1 gCudaCategories[] = {
		    {"cuda-linear-buffer", EArdaComputeExtResourceKind::Buffer, {}},
		    {"cuda-surface", EArdaComputeExtResourceKind::Texture, {}}};

		FArdaComputeRuntimeDescV1 MakeCudaRuntimeDesc(const char* RuntimeId,
		    const char* DisplayName,
		    const char* Description,
		    FArdaCudaExtConfig* Config)
		{
			FArdaComputeRuntimeDescV1 Desc;
			Desc.mRuntimeId = RuntimeId;
			Desc.mDisplayName = DisplayName;
			Desc.mDescription = Description;
			Desc.mGraphicsApis = gCudaGraphicsApis;
			Desc.mGraphicsApiCount = 1u;
			Desc.mKernelFormats = gCudaKernelFormats;
			Desc.mKernelFormatCount = 2u;
			Desc.mResourceCategories = gCudaCategories;
			Desc.mResourceCategoryCount = 2u;
			Desc.mUserData = Config;
			Desc.mProbeDevice = &CudaProbeDevice;
			Desc.mDestroyDeviceContext = &CudaDestroyDeviceContext;
			Desc.mConfigureBufferDesc = &CudaConfigureBufferDesc;
			Desc.mConfigureTextureDesc = &CudaConfigureTextureDesc;
			Desc.mGetRequiredState = &CudaGetRequiredState;
			Desc.mQueryHandoff = &CudaQueryHandoff;
			Desc.mAllocateStagingResource = &CudaAllocateStagingResource;
			Desc.mLoadKernel = &CudaLoadKernel;
			Desc.mDestroyKernel = &CudaDestroyKernel;
			Desc.mCheckSupport = &CudaCheckSupport;
			Desc.mPrepareWork = &CudaPrepareWork;
			Desc.mRecordWork = &CudaRecordWork;
			Desc.mRecordBatch = &CudaRecordBatch;
			Desc.mDestroyWork = &CudaDestroyWork;
			return Desc;
		}

		const FArdaComputeRuntimeDescV1 gCudaRuntimes[] = {
		    MakeCudaRuntimeDesc("cuda",
		        "NVIDIA CUDA Runtime",
		        "Executes PTX and cubin kernels via CUDA context-switching or CUDA-in-Graphics interop.",
		        &gCudaGeneralConfig),
		    MakeCudaRuntimeDesc("cuda-in-graphics",
		        "NVIDIA CUDA-in-Graphics (CiG)",
		        "Executes PTX and cubin kernels inline on the graphics command stream via CiG.",
		        &gCudaCiGConfig)};

		const FArdaComputeRuntimeExtensionDescriptorV1 gArdaCudaRuntimeExtensionDesc{
		    ArdaComputeRuntimeExtensionAbiVersion,
		    sizeof(FArdaComputeRuntimeExtensionDescriptorV1),
		    "arda.runtime.cuda",
		    "1.0.0",
		    gCudaRuntimes,
		    2u,
		    nullptr,
		    nullptr};
	}
}

ARDA_EXPORT_COMPUTE_RUNTIME_EXTENSION(arda::gArdaCudaRuntimeExtensionDesc)

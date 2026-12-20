/** @file ArdaNvapiRuntimeExtension.cpp
 * Dynamically loaded Compute Runtime Extension DLL for D3D12 NVAPI shader extensions.
 *
 * Registers its "nvapi.d3d12.shader-extension.v1" compute pipeline extension dynamically
 * through FArdaComputeRuntimeHostApiV1::mRegisterComputePipelineExtension during mInitialize
 * and removes it during mShutdown — zero static linkage to ArdaBackend or EASTL.
 */
#include "ArdaD3D12Nvapi.h"
#include "NativeCompute/ArdaComputeRuntimeExtensionAbi.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace arda
{
	namespace
	{
		struct FArdaNvapiExtLoadedKernel
		{
			std::vector<uint8_t> mDxil;
			std::string mEntryPoint;
			std::string mDebugName;
			std::vector<uint32_t> mExtensionArgs;
		};

		struct FArdaNvapiExtPreparedWork
		{
			const FArdaComputeRuntimeHostApiV1* mHostApi = nullptr;
			void* mDispatchState = nullptr;
			std::vector<uint8_t> mPushConstants;
			uint32_t mGroups[3] = {1, 1, 1};
		};

		void WriteNvapiError(char* OutError, size_t Capacity, const char* Message) noexcept
		{
			if (OutError && Capacity)
			{
				std::snprintf(OutError, Capacity, "%s", Message ? Message : "");
			}
		}

		uint32_t ReadDxilWord(const uint8_t* Data) noexcept
		{
			uint32_t Word = 0;
			std::memcpy(&Word, Data, sizeof(Word));
			return Word;
		}

		bool HasNvapiExtensionBinding(const uint8_t* Data, size_t Size, uint32_t Slot, uint32_t Space) noexcept
		{
			if (Size < 12)
			{
				return false;
			}
			const size_t RuntimeSize = ReadDxilWord(Data);
			if (RuntimeSize > Size - 12)
			{
				return false;
			}
			const uint32_t Count = ReadDxilWord(Data + 4 + RuntimeSize);
			const uint32_t Stride = ReadDxilWord(Data + 8 + RuntimeSize);
			const size_t Start = 12 + RuntimeSize;
			if (Stride < 16 || Count > (Size - Start) / Stride)
			{
				return false;
			}
			for (size_t Index = 0; Index < Count; ++Index)
			{
				const uint8_t* Binding = Data + Start + Index * Stride;
				constexpr uint32_t UavStructuredWithCounter = 9u;
				if (ReadDxilWord(Binding) == UavStructuredWithCounter && ReadDxilWord(Binding + 4) == Space &&
				    ReadDxilWord(Binding + 8) == Slot && ReadDxilWord(Binding + 12) == Slot)
				{
					return true;
				}
			}
			return false;
		}

		bool IsValidNvapiComputeDxil(const uint8_t* Bytes, size_t ByteSize, uint32_t Slot, uint32_t Space) noexcept
		{
			if (!Bytes || ByteSize < 32 || std::memcmp(Bytes, "DXBC", 4) != 0 || ReadDxilWord(Bytes + 24) != ByteSize)
			{
				return false;
			}
			const uint32_t PartCount = ReadDxilWord(Bytes + 28);
			if (PartCount > (ByteSize - 32) / 4)
			{
				return false;
			}
			bool bCompute = false;
			bool bExtensionUav = false;
			for (size_t Index = 0; Index < PartCount; ++Index)
			{
				const size_t Offset = ReadDxilWord(Bytes + 32 + Index * 4);
				if (Offset < 32 + static_cast<size_t>(PartCount) * 4 || Offset > ByteSize - 8)
				{
					return false;
				}
				const uint8_t* Part = Bytes + Offset;
				const size_t Size = ReadDxilWord(Part + 4);
				if (Size > ByteSize - Offset - 8)
				{
					return false;
				}
				if (std::memcmp(Part, "DXIL", 4) == 0 && Size >= 24)
				{
					bCompute = (ReadDxilWord(Part + 8) >> 16) == 5u && std::memcmp(Part + 16, "DXIL", 4) == 0;
				}
				if (std::memcmp(Part, "PSV0", 4) == 0)
				{
					bExtensionUav = HasNvapiExtensionBinding(Part + 8, Size, Slot, Space);
				}
			}
			return bCompute && bExtensionUav;
		}

		// ================================
		// Pipeline extension callbacks registered dynamically with D3D12
		// ================================

		uint8_t NvapiExtIsAvailable(void*)
		{
			return FArdaD3D12Nvapi::Get().IsAvailable() ? 1u : 0u;
		}

		EArdaComputeExtStatus NvapiExtCheck(void*,
		    void* NativeDevice,
		    const uint32_t* Args,
		    uint32_t ArgCount,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			const int Code = FArdaD3D12Nvapi::Get().CheckOpcodes(
			    static_cast<ID3D12Device*>(NativeDevice), Args, ArgCount, OutError, OutErrorCapacity);
			return static_cast<EArdaComputeExtStatus>(Code);
		}

		uint8_t NvapiExtGetHiddenUavSlot(void*,
		    const uint32_t* Args,
		    uint32_t ArgCount,
		    uint32_t* OutUavSlot,
		    uint32_t* OutRegisterSpace)
		{
			if (!Args || ArgCount < 2 || !OutUavSlot || !OutRegisterSpace)
			{
				return 0u;
			}
			*OutUavSlot = Args[0];
			*OutRegisterSpace = Args[1];
			return 1u;
		}

		EArdaComputeExtStatus NvapiExtCreateNativePipeline(void*,
		    void* NativeDevice,
		    const uint32_t* Args,
		    uint32_t ArgCount,
		    const void* NativeDesc,
		    void* OutNativePipeline,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			const int Code = FArdaD3D12Nvapi::Get().CreateComputePipeline(static_cast<ID3D12Device*>(NativeDevice),
			    Args,
			    ArgCount,
			    static_cast<const D3D12_COMPUTE_PIPELINE_STATE_DESC*>(NativeDesc),
			    static_cast<ID3D12PipelineState**>(OutNativePipeline),
			    OutError,
			    OutErrorCapacity);
			return static_cast<EArdaComputeExtStatus>(Code);
		}

		EArdaComputeExtStatus NvapiExtensionInitialize(const FArdaComputeRuntimeHostApiV1* HostApi,
		    void* OwnerToken,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostApi || !HostApi->mRegisterComputePipelineExtension)
			{
				WriteNvapiError(OutError, OutErrorCapacity, "Host runtime API cannot register compute pipeline extensions.");
				return EArdaComputeExtStatus::Unsupported;
			}
			FArdaComputePipelineExtensionAbiV1 Handler;
			Handler.mBackendName = "native-d3d12";
			Handler.mExtensionId = ArdaNvapiShaderExtensionId;
			Handler.mRequiredVendorId = ArdaNvapiNvidiaVendorId;
			Handler.mIsAvailable = &NvapiExtIsAvailable;
			Handler.mCheck = &NvapiExtCheck;
			Handler.mGetHiddenUavSlot = &NvapiExtGetHiddenUavSlot;
			Handler.mCreateNativePipeline = &NvapiExtCreateNativePipeline;
			return HostApi->mRegisterComputePipelineExtension(OwnerToken, &Handler, OutError, OutErrorCapacity);
		}

		void NvapiExtensionShutdown(const FArdaComputeRuntimeHostApiV1* HostApi, void* OwnerToken)
		{
			if (HostApi && HostApi->mUnregisterComputePipelineExtension)
			{
				HostApi->mUnregisterComputePipelineExtension(OwnerToken, "native-d3d12", ArdaNvapiShaderExtensionId);
			}
		}

		// ================================
		// Runtime Extension callbacks
		// ================================

		EArdaComputeExtStatus NvapiProbeDevice(void*,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    const void* HostDevice,
		    FArdaComputeRuntimeProbeResultV1* OutProbe,
		    void** OutDeviceContext,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostApi || !HostDevice || !OutProbe || !OutDeviceContext)
			{
				WriteNvapiError(OutError, OutErrorCapacity, "Invalid NVAPI probe arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutProbe = {};
			*OutDeviceContext = nullptr;

			const auto Status = HostApi->mCheckComputePipelineExtensionAvailability(
			    HostDevice, ArdaNvapiShaderExtensionId, OutError, OutErrorCapacity);
			if (Status != EArdaComputeExtStatus::Ok)
			{
				return Status;
			}

			OutProbe->mExecutionMode = EArdaComputeExtExecutionMode::Direct;
			OutProbe->mFeatures[0] = {"native-compute.nvapi", 1u};
			OutProbe->mFeatureCount = 1u;
			return EArdaComputeExtStatus::Ok;
		}

		void NvapiConfigureBufferDesc(void*, uint32_t* InOutBufferUsage, uint8_t*)
		{
			if (InOutBufferUsage)
			{
				*InOutBufferUsage |= ArdaComputeExtBufferUsageRaw | ArdaComputeExtBufferUsageShaderResource |
				    ArdaComputeExtBufferUsageUnorderedAccess;
			}
		}

		void NvapiConfigureTextureDesc(void*, uint32_t* InOutTextureUsage, uint8_t*)
		{
			if (InOutTextureUsage)
			{
				*InOutTextureUsage |= ArdaComputeExtTextureUsageShaderResource | ArdaComputeExtTextureUsageUnorderedAccess;
			}
		}

		uint32_t NvapiGetRequiredState(void*, const FArdaComputeRuntimeSlotV1* Slot)
		{
			if (Slot && Slot->mAccess == EArdaComputeExtAccess::Read)
			{
				return ArdaComputeExtStateNonPixelShaderResource;
			}
			return ArdaComputeExtStateUnorderedAccess;
		}

		EArdaComputeExtStatus NvapiQueryHandoff(void*,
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
				WriteNvapiError(OutError, OutErrorCapacity, "Invalid NVAPI QueryHandoff arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutHandoff = {};
			OutHandoff->mKind = EArdaComputeExtHandoff::Unsupported;
			OutHandoff->mRequiredRhiState = NvapiGetRequiredState(nullptr, Slot);

			if (!View->mHostResource)
			{
				WriteNvapiError(OutError, OutErrorCapacity, "NVAPI resource view requires a valid RHI resource.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			FArdaComputeHostResourceDescV1 ResDesc;
			if (!HostApi->mGetResourceDesc(View->mHostResource, &ResDesc))
			{
				WriteNvapiError(OutError, OutErrorCapacity, "Failed to inspect RHI resource descriptor.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			const bool bRead = (Slot->mAccess == EArdaComputeExtAccess::Read);

			if (Slot->mKind == EArdaComputeExtResourceKind::Buffer)
			{
				if (ResDesc.mKind != EArdaComputeExtResourceKind::Buffer)
				{
					return EArdaComputeExtStatus::Ok;
				}
				const uint64_t Offset = View->mByteOffset;
				const uint64_t ResolvedSize = (View->mByteSize == UINT64_MAX && Offset <= ResDesc.mByteSize)
				    ? (ResDesc.mByteSize - Offset)
				    : View->mByteSize;
				if (Offset > ResDesc.mByteSize || ResolvedSize == 0 || ResolvedSize > ResDesc.mByteSize - Offset)
				{
					WriteNvapiError(OutError, OutErrorCapacity, "NVAPI buffer view range is out of bounds.");
					return EArdaComputeExtStatus::InvalidArgument;
				}
				if (ResolvedSize % 4 != 0)
				{
					WriteNvapiError(OutError, OutErrorCapacity, "NVAPI raw buffer range size must be DWORD-aligned.");
					return EArdaComputeExtStatus::InvalidArgument;
				}

				FArdaComputeHostDeviceLimitsV1 Limits;
				HostApi->mGetDeviceLimits(HostDevice, &Limits);
				const uint64_t MinAlign =
				    Limits.mMinStorageBufferOffsetAlignment > 16u ? Limits.mMinStorageBufferOffsetAlignment : 16u;
				const uint32_t NeededUsage = ArdaComputeExtBufferUsageRaw |
				    (bRead ? ArdaComputeExtBufferUsageShaderResource : ArdaComputeExtBufferUsageUnorderedAccess);
				const bool bUsageOk = (ResDesc.mBufferUsage & NeededUsage) == NeededUsage;
				const bool bAlignOk = (Offset % MinAlign) == 0;
				const bool bRangeOk = (Limits.mMaxStorageBufferRange == 0 || ResolvedSize <= Limits.mMaxStorageBufferRange);

				if (ResDesc.mCpuAccess == 0 && bUsageOk && bAlignOk && bRangeOk)
				{
					OutHandoff->mKind = EArdaComputeExtHandoff::Direct;
				}
				else if (bRangeOk)
				{
					OutHandoff->mKind = EArdaComputeExtHandoff::ConversionRequired;
				}
				return EArdaComputeExtStatus::Ok;
			}

			if (Slot->mKind == EArdaComputeExtResourceKind::Texture)
			{
				if (ResDesc.mKind != EArdaComputeExtResourceKind::Texture)
				{
					return EArdaComputeExtStatus::Ok;
				}
				if (ResDesc.mSampleCount != 1 || ResDesc.mbDepthFormat != 0 || ResDesc.mFormatPlaneCount != 1 ||
				    View->mMipLevel >= ResDesc.mMipLevels)
				{
					return EArdaComputeExtStatus::Ok;
				}
				const uint32_t NeededUsage =
				    bRead ? ArdaComputeExtTextureUsageShaderResource : ArdaComputeExtTextureUsageUnorderedAccess;
				const bool bUsageOk = (ResDesc.mTextureUsage & NeededUsage) == NeededUsage;
				const bool bFormatOk = (Slot->mFormat == 0 || Slot->mFormat == ResDesc.mFormat);
				OutHandoff->mKind =
				    (bUsageOk && bFormatOk) ? EArdaComputeExtHandoff::Direct : EArdaComputeExtHandoff::ConversionRequired;
				return EArdaComputeExtStatus::Ok;
			}

			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus NvapiAllocateStagingResource(void*,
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
				WriteNvapiError(OutError, OutErrorCapacity, "Invalid NVAPI staging allocation arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			if (NativeSlot->mKind == EArdaComputeExtResourceKind::Buffer)
			{
				uint64_t ResolvedSize = 0;
				const uint32_t Usage = ArdaComputeExtBufferUsageRaw | ArdaComputeExtBufferUsageShaderResource |
				    ArdaComputeExtBufferUsageUnorderedAccess;
				const auto Status = HostApi->mCreateStagingBuffer(HostDevice,
				    GraphicsView->mHostResource,
				    GraphicsView->mByteOffset,
				    GraphicsView->mByteSize,
				    Usage,
				    0u,
				    OutHostResourceRef,
				    &ResolvedSize,
				    OutError,
				    OutErrorCapacity);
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

			if (NativeSlot->mKind == EArdaComputeExtResourceKind::Texture)
			{
				const uint32_t Usage =
				    ArdaComputeExtTextureUsageShaderResource | ArdaComputeExtTextureUsageUnorderedAccess;
				const auto Status = HostApi->mCreateStagingTexture(HostDevice,
				    GraphicsView->mHostResource,
				    GraphicsView->mMipLevel,
				    NativeSlot->mFormat,
				    Usage,
				    0u,
				    OutHostResourceRef,
				    OutError,
				    OutErrorCapacity);
				if (Status == EArdaComputeExtStatus::Ok && OutMipLevel)
				{
					*OutMipLevel = 0;
				}
				return Status;
			}

			WriteNvapiError(OutError, OutErrorCapacity, "Unsupported NVAPI staging resource kind.");
			return EArdaComputeExtStatus::Unsupported;
		}

		EArdaComputeExtStatus NvapiLoadKernel(void*,
		    const FArdaComputeRuntimeHostApiV1*,
		    const FArdaComputeRuntimeBinaryV1* Binary,
		    const FArdaComputeRuntimeKernelLayoutV1* Layout,
		    void** OutKernelHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!Binary || !Layout || !OutKernelHandle)
			{
				WriteNvapiError(OutError, OutErrorCapacity, "Invalid NVAPI LoadKernel arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutKernelHandle = nullptr;

			if (!Binary->mFormat || std::strcmp(Binary->mFormat, "nvapi-dxil") != 0)
			{
				WriteNvapiError(OutError, OutErrorCapacity, "NVAPI runtime requires 'nvapi-dxil' kernel binaries.");
				return EArdaComputeExtStatus::Unsupported;
			}
			if (!Binary->mAttributes || Binary->mAttributeCount < 3 || (Layout->mParameterSize % 4) != 0 ||
			    Layout->mParameterSize > 252)
			{
				WriteNvapiError(OutError,
				    OutErrorCapacity,
				    "NVAPI kernels require DWORD constants, an extension UAV slot/space, and at least one opcode.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			const uint32_t UavSlot = Binary->mAttributes[0];
			const uint32_t RegisterSpace = Binary->mAttributes[1];
			if (!IsValidNvapiComputeDxil(Binary->mBytes, Binary->mByteSize, UavSlot, RegisterSpace))
			{
				WriteNvapiError(OutError,
				    OutErrorCapacity,
				    "NVAPI DXIL binary is invalid or does not declare the expected extension UAV slot/space.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			auto* Loaded = new FArdaNvapiExtLoadedKernel();
			Loaded->mDxil.assign(Binary->mBytes, Binary->mBytes + Binary->mByteSize);
			Loaded->mEntryPoint = (Binary->mEntryPoint && *Binary->mEntryPoint) ? Binary->mEntryPoint : "main";
			Loaded->mDebugName = (Binary->mBinaryId && *Binary->mBinaryId) ? Binary->mBinaryId : "ArdaNvapiKernel";
			Loaded->mExtensionArgs.assign(Binary->mAttributes, Binary->mAttributes + Binary->mAttributeCount);
			*OutKernelHandle = Loaded;
			return EArdaComputeExtStatus::Ok;
		}

		void NvapiDestroyKernel(void*, void* KernelHandle)
		{
			delete static_cast<FArdaNvapiExtLoadedKernel*>(KernelHandle);
		}

		EArdaComputeExtStatus NvapiCheckSupport(void*,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    const void* HostDevice,
		    void*,
		    EArdaComputeExtQueueType Queue,
		    const FArdaComputeRuntimeOperandInfoV1* Operand,
		    void* KernelHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostApi || !HostDevice || !Operand || !KernelHandle)
			{
				WriteNvapiError(OutError, OutErrorCapacity, "Invalid NVAPI CheckSupport arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			if (Queue != EArdaComputeExtQueueType::Graphics && Queue != EArdaComputeExtQueueType::Compute)
			{
				WriteNvapiError(OutError, OutErrorCapacity, "NVAPI requires a D3D12 graphics or compute queue.");
				return EArdaComputeExtStatus::Unsupported;
			}
			if ((Operand->mParameterSize % 4) != 0 || Operand->mParameterSize > 252 ||
			    Operand->mSlotCount + (Operand->mParameterSize / 4) > 63)
			{
				WriteNvapiError(OutError,
				    OutErrorCapacity,
				    "NVAPI requires DWORD constants and resource count within the D3D12 root signature limit.");
				return EArdaComputeExtStatus::Unsupported;
			}
			for (uint32_t I = 0; I < Operand->mSlotCount; ++I)
			{
				if (Operand->mSlots[I].mKind != EArdaComputeExtResourceKind::Buffer &&
				    Operand->mSlots[I].mKind != EArdaComputeExtResourceKind::Texture)
				{
					WriteNvapiError(OutError, OutErrorCapacity, "NVAPI supports raw buffer and texture slots only.");
					return EArdaComputeExtStatus::Unsupported;
				}
			}
			const auto* Loaded = static_cast<const FArdaNvapiExtLoadedKernel*>(KernelHandle);
			return HostApi->mCheckComputePipelineExtension(HostDevice,
			    ArdaNvapiShaderExtensionId,
			    Loaded->mExtensionArgs.data(),
			    static_cast<uint32_t>(Loaded->mExtensionArgs.size()),
			    OutError,
			    OutErrorCapacity);
		}

		EArdaComputeExtStatus NvapiPrepareWork(void*,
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
			if (!HostApi || !HostDevice || !Operand || !KernelHandle || !Launch || !OutWorkHandle)
			{
				WriteNvapiError(OutError, OutErrorCapacity, "Invalid NVAPI PrepareWork arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutWorkHandle = nullptr;

			const auto Support = NvapiCheckSupport(
			    nullptr, HostApi, HostDevice, DeviceContext, Queue, Operand, KernelHandle, OutError, OutErrorCapacity);
			if (Support != EArdaComputeExtStatus::Ok)
			{
				return Support;
			}
			if (ViewCount != Operand->mSlotCount)
			{
				WriteNvapiError(OutError, OutErrorCapacity, "NVAPI resource view count does not match operand slots.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			const auto* Loaded = static_cast<const FArdaNvapiExtLoadedKernel*>(KernelHandle);
			void* DispatchState = nullptr;
			const auto BuildStatus = HostApi->mCreateComputeDispatchState(HostDevice,
			    Loaded->mDxil.data(),
			    Loaded->mDxil.size(),
			    Loaded->mEntryPoint.c_str(),
			    Loaded->mDebugName.c_str(),
			    Operand->mSlots,
			    Views,
			    ViewCount,
			    static_cast<uint32_t>(ParameterSize),
			    ArdaNvapiShaderExtensionId,
			    Loaded->mExtensionArgs.data(),
			    static_cast<uint32_t>(Loaded->mExtensionArgs.size()),
			    &DispatchState,
			    OutError,
			    OutErrorCapacity);
			if (BuildStatus != EArdaComputeExtStatus::Ok)
			{
				return BuildStatus;
			}

			auto* Work = new FArdaNvapiExtPreparedWork();
			Work->mHostApi = HostApi;
			Work->mDispatchState = DispatchState;
			if (Parameters && ParameterSize > 0)
			{
				Work->mPushConstants.assign(Parameters, Parameters + ParameterSize);
			}
			for (int Axis = 0; Axis < 3; ++Axis)
			{
				Work->mGroups[Axis] = Launch->mGridSize[Axis];
			}
			*OutWorkHandle = Work;
			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus NvapiRecordWork(void*,
		    const FArdaComputeRuntimeHostApiV1* HostApi,
		    void* HostCommandList,
		    void* WorkHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			const auto* Work = static_cast<const FArdaNvapiExtPreparedWork*>(WorkHandle);
			if (!HostApi || !HostCommandList || !Work || !Work->mDispatchState)
			{
				WriteNvapiError(OutError, OutErrorCapacity, "Invalid NVAPI work handle.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			return HostApi->mRecordComputeDispatch(HostCommandList,
			    Work->mDispatchState,
			    Work->mPushConstants.empty() ? nullptr : Work->mPushConstants.data(),
			    Work->mPushConstants.size(),
			    Work->mGroups[0],
			    Work->mGroups[1],
			    Work->mGroups[2],
			    OutError,
			    OutErrorCapacity);
		}

		void NvapiDestroyWork(void*, void* WorkHandle)
		{
			auto* Work = static_cast<FArdaNvapiExtPreparedWork*>(WorkHandle);
			if (!Work)
			{
				return;
			}
			if (Work->mHostApi && Work->mHostApi->mReleaseHostObject && Work->mDispatchState)
			{
				Work->mHostApi->mReleaseHostObject(Work->mDispatchState);
			}
			delete Work;
		}

		const char* const gNvapiGraphicsApis[] = {"*"};
		const char* const gNvapiKernelFormats[] = {"nvapi-dxil"};
		const FArdaComputeRuntimeCategoryV1 gNvapiCategories[] = {
		    {"nvapi-raw-buffer", EArdaComputeExtResourceKind::Buffer, {}},
		    {"nvapi-texture", EArdaComputeExtResourceKind::Texture, {}}};

		const FArdaComputeRuntimeDescV1 gNvapiRuntimes[] = {[]()
		    {
			    FArdaComputeRuntimeDescV1 Desc;
			    Desc.mRuntimeId = "nvapi";
			    Desc.mDisplayName = "NVIDIA NVAPI D3D12 Shader Extension Runtime";
			    Desc.mDescription = "Executes DXIL shaders using NVAPI vendor compute intrinsics on D3D12.";
			    Desc.mGraphicsApis = gNvapiGraphicsApis;
			    Desc.mGraphicsApiCount = 1u;
			    Desc.mKernelFormats = gNvapiKernelFormats;
			    Desc.mKernelFormatCount = 1u;
			    Desc.mResourceCategories = gNvapiCategories;
			    Desc.mResourceCategoryCount = 2u;
			    Desc.mProbeDevice = &NvapiProbeDevice;
			    Desc.mConfigureBufferDesc = &NvapiConfigureBufferDesc;
			    Desc.mConfigureTextureDesc = &NvapiConfigureTextureDesc;
			    Desc.mGetRequiredState = &NvapiGetRequiredState;
			    Desc.mQueryHandoff = &NvapiQueryHandoff;
			    Desc.mAllocateStagingResource = &NvapiAllocateStagingResource;
			    Desc.mLoadKernel = &NvapiLoadKernel;
			    Desc.mDestroyKernel = &NvapiDestroyKernel;
			    Desc.mCheckSupport = &NvapiCheckSupport;
			    Desc.mPrepareWork = &NvapiPrepareWork;
			    Desc.mRecordWork = &NvapiRecordWork;
			    Desc.mDestroyWork = &NvapiDestroyWork;
			    return Desc;
		    }()};

		const FArdaComputeRuntimeExtensionDescriptorV1 gArdaNvapiRuntimeExtensionDesc{
		    ArdaComputeRuntimeExtensionAbiVersion,
		    sizeof(FArdaComputeRuntimeExtensionDescriptorV1),
		    "arda.runtime.nvapi",
		    "1.0.0",
		    gNvapiRuntimes,
		    1u,
		    &NvapiExtensionInitialize,
		    &NvapiExtensionShutdown};
	}
}

ARDA_EXPORT_COMPUTE_RUNTIME_EXTENSION(arda::gArdaNvapiRuntimeExtensionDesc)

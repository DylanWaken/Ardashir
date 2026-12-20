#include "CUDA/ArdaCudaHostInteropAbi.h"
#include "CUDA/ArdaCudaExtensions.h"
#include "CUDA/ArdaCudaModule.h"
#include "CUDA/ArdaRHICuda.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Interop/ArdaHostInteropService.h"
#include "RHI/Scheduling/ArdaCudaGraph.h"
#include "RHI/Scheduling/ArdaRHICommandList.h"

#include <cstdio>
#include <cstring>
#include <mutex>

namespace arda
{
	namespace
	{
		void WriteHostError(char* OutError, size_t Capacity, const char* Message) noexcept
		{
			if (OutError && Capacity)
			{
				std::snprintf(OutError, Capacity, "%s", Message ? Message : "");
			}
		}

		int32_t TranslateStatus(const FArdaRHIStatus& Status, char* OutError, size_t Capacity) noexcept
		{
			if (Status)
			{
				return 0;
			}
			WriteHostError(OutError, Capacity, Status.mMessage.c_str());
			switch (Status.mCode)
			{
			case EArdaRHIResult::InvalidArgument:
				return 1;
			case EArdaRHIResult::Unsupported:
				return 2;
			case EArdaRHIResult::InvalidState:
				return 3;
			default:
				return 4;
			}
		}

		struct FArdaCudaHostKernelBox
		{
			eastl::shared_ptr<const IArdaCudaKernelEntry> mEntry;
		};

		struct FArdaCudaHostGraphCacheBox
		{
			eastl::shared_ptr<FArdaCudaGraphCache> mCache;
		};

		void HostGetCapabilities(const void* HostDevice, FArdaCudaHostCapabilitiesV1* OutCaps)
		{
			if (!OutCaps)
			{
				return;
			}
			*OutCaps = {};
			if (!HostDevice)
			{
				WriteHostError(OutCaps->mUnavailableReason, sizeof(OutCaps->mUnavailableReason), "Device is null.");
				return;
			}
			const auto Caps = GetArdaCudaCapabilities(*static_cast<const IArdaRHIDevice*>(HostDevice));
			switch (Caps.mLaunchMode)
			{
			case EArdaCudaLaunchMode::D3D12CiG:
				OutCaps->mLaunchMode = EArdaCudaHostLaunchMode::D3D12CiG;
				break;
			case EArdaCudaLaunchMode::VulkanCiG:
				OutCaps->mLaunchMode = EArdaCudaHostLaunchMode::VulkanCiG;
				break;
			case EArdaCudaLaunchMode::ContextSwitch:
				OutCaps->mLaunchMode = EArdaCudaHostLaunchMode::ContextSwitch;
				break;
			case EArdaCudaLaunchMode::None:
			default:
				OutCaps->mLaunchMode = EArdaCudaHostLaunchMode::None;
				break;
			}
			OutCaps->mComputeCapability = Caps.mComputeCapability;
			OutCaps->mMaxThreadsPerBlock = Caps.mMaxThreadsPerBlock;
			for (uint32_t Axis = 0; Axis < 3; ++Axis)
			{
				OutCaps->mMaxBlockSize[Axis] = Caps.mMaxBlockSize[Axis];
				OutCaps->mMaxGridSize[Axis] = Caps.mMaxGridSize[Axis];
			}
			OutCaps->mMaxSharedMemoryBytes = Caps.mMaxSharedMemoryBytes;
			OutCaps->mbSurfaceAccess = Caps.mbSurfaceAccess ? 1u : 0u;
			OutCaps->mbLayeredSurfaceAccess = Caps.mbLayeredSurfaceAccess ? 1u : 0u;
			WriteHostError(OutCaps->mUnavailableReason,
			    sizeof(OutCaps->mUnavailableReason),
			    Caps.mUnavailableReason.c_str());
		}

		void HostGetResourceInfo(const void* HostResource, FArdaCudaHostResourceInfoV1* OutInfo)
		{
			if (!OutInfo)
			{
				return;
			}
			*OutInfo = {};
			if (!HostResource)
			{
				return;
			}
			const auto Info = GetArdaCudaResourceInfo(*static_cast<const IArdaRHIResource*>(HostResource));
			OutInfo->mbSharingEnabled = Info.mbSharingEnabled ? 1u : 0u;
			OutInfo->mbIsSurface = Info.mSupportedRepresentation == EArdaCudaRepresentation::Surface ? 1u : 0u;
			OutInfo->mbIsLinearBuffer = Info.mSupportedRepresentation == EArdaCudaRepresentation::LinearBuffer ? 1u : 0u;
		}

		uint32_t HostGetFormatChannelCount(uint32_t RhiFormat)
		{
			return GetArdaCudaFormatInfo(static_cast<EArdaRHIFormat>(RhiFormat)).mChannels;
		}

		int32_t HostCreateModuleKernel(EArdaCudaHostModuleFormat Format,
		    const uint8_t* ImageBytes,
		    size_t ImageSize,
		    const char* BuildIdentity,
		    const char* EntryPoint,
		    const FArdaCudaHostArchV1* Archs,
		    uint32_t ArchCount,
		    size_t ParameterSize,
		    size_t ParameterAlignment,
		    const FArdaCudaHostArgV1* Args,
		    uint32_t ArgCount,
		    void** OutKernelHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!ImageBytes || !ImageSize || !BuildIdentity || !*BuildIdentity || !EntryPoint || !*EntryPoint ||
			    !Archs || !ArchCount || !Args || !ArgCount || !OutKernelHandle)
			{
				WriteHostError(OutError, OutErrorCapacity, "Invalid CUDA module kernel descriptor.");
				return 1;
			}
			*OutKernelHandle = nullptr;
			FArdaCudaModuleDesc ModDesc;
			ModDesc.mFormat =
			    Format == EArdaCudaHostModuleFormat::Ptx ? EArdaCudaModuleFormat::Ptx : EArdaCudaModuleFormat::Cubin;
			ModDesc.mImage.assign(ImageBytes, ImageBytes + ImageSize);
			ModDesc.mBuild.mIdentity = BuildIdentity;
			ModDesc.mBuild.mName = EntryPoint;
			ModDesc.mBuild.mArchitectures.reserve(ArchCount);
			for (uint32_t Index = 0; Index < ArchCount; ++Index)
			{
				ModDesc.mBuild.mArchitectures.push_back({Archs[Index].mComputeCapability, Archs[Index].mbExact != 0});
			}
			auto Module = CreateArdaCudaModule(eastl::move(ModDesc));
			if (!Module)
			{
				return TranslateStatus(Module.mStatus, OutError, OutErrorCapacity);
			}
			FArdaCudaModuleKernelDesc KernelDesc;
			KernelDesc.mEntryPoint = EntryPoint;
			KernelDesc.mParameterSize = ParameterSize;
			KernelDesc.mParameterAlignment = ParameterAlignment;
			KernelDesc.mArguments.reserve(ArgCount);
			for (uint32_t Index = 0; Index < ArgCount; ++Index)
			{
				EArdaCudaModuleArgumentKind Kind = EArdaCudaModuleArgumentKind::Value;
				if (Args[Index].mKind == EArdaCudaHostArgKind::Buffer)
				{
					Kind = EArdaCudaModuleArgumentKind::Buffer;
				}
				else if (Args[Index].mKind == EArdaCudaHostArgKind::Surface)
				{
					Kind = EArdaCudaModuleArgumentKind::Surface;
				}
				KernelDesc.mArguments.push_back({Args[Index].mOffset, Args[Index].mSize, Args[Index].mAlignment, Kind});
			}
			auto Entry = CreateArdaCudaModuleKernel(eastl::move(Module.mValue), eastl::move(KernelDesc));
			if (!Entry)
			{
				return TranslateStatus(Entry.mStatus, OutError, OutErrorCapacity);
			}
			auto* Box = new FArdaCudaHostKernelBox{eastl::move(Entry.mValue)};
			*OutKernelHandle = Box;
			return 0;
		}

		void HostDestroyModuleKernel(void* KernelHandle)
		{
			delete static_cast<FArdaCudaHostKernelBox*>(KernelHandle);
		}

		FArdaRHIStatus BuildCudaDispatch(const FArdaCudaHostLaunchV1& Launch,
		    FArdaCudaDispatch& OutDispatch,
		    const eastl::shared_ptr<FArdaCudaGraphBatch>& GraphBatch)
		{
			if (!Launch.mKernelHandle)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "CUDA launch has no kernel handle.");
			}
			const auto* Box = static_cast<const FArdaCudaHostKernelBox*>(Launch.mKernelHandle);
			OutDispatch = {};
			OutDispatch.mBindings.reserve(Launch.mBindingCount);
			for (uint32_t Index = 0; Index < Launch.mBindingCount; ++Index)
			{
				const auto& Src = Launch.mBindings[Index];
				if (!Src.mHostResource)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "CUDA binding references a null resource.");
				}
				FArdaCudaBinding Binding;
				Binding.mResource = FArdaRHIResourceRef(const_cast<IArdaRHIResource*>(
				    static_cast<const IArdaRHIResource*>(Src.mHostResource)));
				Binding.mAccess = static_cast<EArdaComputeAccess>(Src.mAccess);
				Binding.mBufferRange = {Src.mByteOffset, Src.mByteSize};
				Binding.mMipLevel = Src.mMipLevel;
				OutDispatch.mBindings.push_back(eastl::move(Binding));
			}
			FArdaCudaKernel Kernel;
			Kernel.mEntry = Box->mEntry;
			for (uint32_t Axis = 0; Axis < 3; ++Axis)
			{
				Kernel.mGridSize[Axis] = Launch.mGridSize[Axis];
				Kernel.mBlockSize[Axis] = Launch.mBlockSize[Axis];
			}
			Kernel.mSharedMemoryBytes = Launch.mSharedMemoryBytes;
			if (Launch.mParameters && Launch.mParameterSize)
			{
				Kernel.mParameters.assign(Launch.mParameters, Launch.mParameters + Launch.mParameterSize);
			}
			Kernel.mPatches.reserve(Launch.mPatchCount);
			for (uint32_t Index = 0; Index < Launch.mPatchCount; ++Index)
			{
				Kernel.mPatches.push_back(
				    {Launch.mPatches[Index].mBindingIndex, Launch.mPatches[Index].mOffset, Launch.mPatches[Index].mAlignment});
			}
			Kernel.mGraphBatch = GraphBatch;
			OutDispatch.mKernels.push_back(eastl::move(Kernel));
			return {};
		}

		int32_t HostValidateLaunch(const void* HostDevice,
		    const FArdaCudaHostLaunchV1* Launch,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostDevice || !Launch)
			{
				WriteHostError(OutError, OutErrorCapacity, "Invalid CUDA launch validation arguments.");
				return 1;
			}
			FArdaCudaDispatch Dispatch;
			if (auto Status = BuildCudaDispatch(*Launch, Dispatch, {}); !Status)
			{
				return TranslateStatus(Status, OutError, OutErrorCapacity);
			}
			const auto Caps = GetArdaCudaCapabilities(*static_cast<const IArdaRHIDevice*>(HostDevice));
			return TranslateStatus(ValidateArdaCudaKernels(Dispatch.mKernels, Dispatch.mBindings.size(), Caps),
			    OutError,
			    OutErrorCapacity);
		}

		void* HostCreateGraphCache()
		{
			return new FArdaCudaHostGraphCacheBox{eastl::make_shared<FArdaCudaGraphCache>()};
		}

		void HostDestroyGraphCache(void* GraphCacheHandle)
		{
			delete static_cast<FArdaCudaHostGraphCacheBox*>(GraphCacheHandle);
		}

		int32_t HostDispatchBatch(void* HostCommandList,
		    const FArdaCudaHostLaunchV1* Launches,
		    uint32_t LaunchCount,
		    void* GraphCacheHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!HostCommandList || !Launches || !LaunchCount)
			{
				WriteHostError(OutError, OutErrorCapacity, "Invalid CUDA batch dispatch arguments.");
				return 1;
			}
			auto& Commands = *static_cast<IArdaRHICommandList*>(HostCommandList);
			eastl::shared_ptr<FArdaCudaGraphBatch> Batch;
			if (GraphCacheHandle)
			{
				Batch = eastl::make_shared<FArdaCudaGraphBatch>();
				Batch->mCache = static_cast<FArdaCudaHostGraphCacheBox*>(GraphCacheHandle)->mCache;
			}
			eastl::vector<FArdaCudaDispatch> Dispatches;
			Dispatches.reserve(LaunchCount);
			for (uint32_t Index = 0; Index < LaunchCount; ++Index)
			{
				FArdaCudaDispatch Dispatch;
				if (auto Status = BuildCudaDispatch(Launches[Index], Dispatch, Batch); !Status)
				{
					return TranslateStatus(Status, OutError, OutErrorCapacity);
				}
				Dispatches.push_back(eastl::move(Dispatch));
			}
			const auto Status = Dispatches.size() == 1 ? DispatchArdaCuda(Commands, Dispatches.front())
			                                           : DispatchArdaCudaSequence(Commands, Dispatches);
			return TranslateStatus(Status, OutError, OutErrorCapacity);
		}

		const FArdaCudaHostInteropApiV1 gCudaHostInteropApi{ArdaCudaHostInteropAbiVersion,
		    sizeof(FArdaCudaHostInteropApiV1),
		    &HostGetCapabilities,
		    &HostGetResourceInfo,
		    &HostGetFormatChannelCount,
		    &HostCreateModuleKernel,
		    &HostDestroyModuleKernel,
		    &HostValidateLaunch,
		    &HostCreateGraphCache,
		    &HostDestroyGraphCache,
		    &HostDispatchBatch};
	}

	const FArdaCudaHostInteropApiV1* GetArdaCudaHostInteropApi() noexcept
	{
		return &gCudaHostInteropApi;
	}

	void EnsureArdaCudaHostInteropRegistered()
	{
		static std::once_flag Once;
		std::call_once(Once,
		    []()
		    {
			    (void)RegisterArdaHostInteropService(ArdaCudaHostInteropServiceId, &gCudaHostInteropApi);
		    });
	}
}

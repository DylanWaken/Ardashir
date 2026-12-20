#include "NativeCompute/ArdaComputePch.h"
#include "NativeCompute/ArdaComputeDynamicLibrary.h"
#include "NativeCompute/ArdaComputeStaging.h"

#include "RHI/Interop/ArdaHostInteropService.h"
#include "RHI/Pipelines/ArdaRHIComputePipeline.h"
#include "RHI/Scheduling/ArdaRHIResourceCopies.h"
#include "RHI/Shaders/ArdaRHIBindingLayout.h"
#include "RHI/Shaders/ArdaRHIBindingSet.h"
#include "RHI/Shaders/ArdaRHIShader.h"

#include <EASTL/algorithm.h>
#include <EASTL/sort.h>

#include <cstring>

namespace arda
{
	namespace
	{
		struct FArdaOwnedPipelineExtensionKey
		{
			eastl::string mBackendName;
			eastl::string mExtensionId;
		};

		struct FArdaRuntimeExtensionOwnerState
		{
			std::mutex mMutex;
			eastl::shared_ptr<const void> mLibraryLifetime;
			eastl::vector<FArdaOwnedPipelineExtensionKey> mPipelineExtensions;
		};

		enum class EArdaComputeHostObjectKind : uint8_t
		{
			ResourceRef = 0,
			ComputeDispatchState = 1
		};

		struct FArdaComputeDispatchState
		{
			FArdaRHIShaderRef mShader;
			FArdaRHIBindingLayoutRef mBindingLayout;
			FArdaRHIBindingSetRef mBindingSet;
			FArdaRHIComputePipelineRef mPipeline;
			uint32_t mPushConstantBytes = 0;
		};

		struct FArdaComputeHostObject
		{
			EArdaComputeHostObjectKind mKind = EArdaComputeHostObjectKind::ResourceRef;
			FArdaRHIResourceRef mResource;
			FArdaComputeDispatchState mDispatchState;
		};

		EArdaRHIResult ToArdaRHIResult(EArdaComputeExtStatus Status) noexcept
		{
			switch (Status)
			{
			case EArdaComputeExtStatus::Ok:
				return EArdaRHIResult::Success;
			case EArdaComputeExtStatus::InvalidArgument:
				return EArdaRHIResult::InvalidArgument;
			case EArdaComputeExtStatus::Unsupported:
				return EArdaRHIResult::Unsupported;
			case EArdaComputeExtStatus::InvalidState:
				return EArdaRHIResult::InvalidState;
			case EArdaComputeExtStatus::BackendFailure:
				return EArdaRHIResult::BackendFailure;
			}
			return EArdaRHIResult::BackendFailure;
		}

		EArdaComputeExtStatus FromArdaRHIResult(EArdaRHIResult Code) noexcept
		{
			switch (Code)
			{
			case EArdaRHIResult::Success:
				return EArdaComputeExtStatus::Ok;
			case EArdaRHIResult::InvalidArgument:
				return EArdaComputeExtStatus::InvalidArgument;
			case EArdaRHIResult::Unsupported:
				return EArdaComputeExtStatus::Unsupported;
			case EArdaRHIResult::InvalidState:
				return EArdaComputeExtStatus::InvalidState;
			default:
				return EArdaComputeExtStatus::BackendFailure;
			}
		}

		void WriteArdaExtError(char* OutError, size_t Capacity, const char* Message) noexcept
		{
			if (!OutError || Capacity == 0)
			{
				return;
			}
			if (!Message)
			{
				OutError[0] = '\0';
				return;
			}
			const size_t Length = std::strlen(Message);
			const size_t CopyLen = Length < (Capacity - 1) ? Length : (Capacity - 1);
			if (CopyLen > 0)
			{
				std::memcpy(OutError, Message, CopyLen);
			}
			OutError[CopyLen] = '\0';
		}

		FArdaRHIStatus MakeArdaExtStatus(EArdaComputeExtStatus Code,
		    const char* ErrorBuffer,
		    const char* FallbackMessage)
		{
			if (Code == EArdaComputeExtStatus::Ok)
			{
				return {};
			}
			const char* Msg = (ErrorBuffer && ErrorBuffer[0] != '\0') ? ErrorBuffer : FallbackMessage;
			return FArdaRHIStatus::Error(ToArdaRHIResult(Code), Msg ? Msg : "Runtime extension operation failed.");
		}

		EArdaRHIResourceType ToRhiResourceType(EArdaComputeExtResourceKind Kind) noexcept
		{
			switch (Kind)
			{
			case EArdaComputeExtResourceKind::Buffer:
				return EArdaRHIResourceType::Buffer;
			case EArdaComputeExtResourceKind::Texture:
				return EArdaRHIResourceType::Texture;
			case EArdaComputeExtResourceKind::Opaque:
			default:
				return EArdaRHIResourceType::Count;
			}
		}

		EArdaComputeExtResourceKind FromRhiResourceType(EArdaRHIResourceType Type) noexcept
		{
			switch (Type)
			{
			case EArdaRHIResourceType::Buffer:
				return EArdaComputeExtResourceKind::Buffer;
			case EArdaRHIResourceType::Texture:
				return EArdaComputeExtResourceKind::Texture;
			default:
				return EArdaComputeExtResourceKind::Opaque;
			}
		}

		EArdaComputeExtAccess FromComputeAccess(EArdaComputeAccess Access) noexcept
		{
			switch (Access)
			{
			case EArdaComputeAccess::Read:
				return EArdaComputeExtAccess::Read;
			case EArdaComputeAccess::Write:
				return EArdaComputeExtAccess::Write;
			case EArdaComputeAccess::ReadWrite:
				return EArdaComputeExtAccess::ReadWrite;
			}
			return EArdaComputeExtAccess::Read;
		}

		EArdaComputeExtQueueType FromRhiQueue(EArdaRHIQueueType Queue) noexcept
		{
			switch (Queue)
			{
			case EArdaRHIQueueType::Graphics:
				return EArdaComputeExtQueueType::Graphics;
			case EArdaRHIQueueType::Compute:
				return EArdaComputeExtQueueType::Compute;
			case EArdaRHIQueueType::Copy:
				return EArdaComputeExtQueueType::Copy;
			}
			return EArdaComputeExtQueueType::Graphics;
		}

		EArdaComputeExtArgKind FromArgKind(EArdaComputeArgumentKind Kind) noexcept
		{
			switch (Kind)
			{
			case EArdaComputeArgumentKind::Value:
				return EArdaComputeExtArgKind::Value;
			case EArdaComputeArgumentKind::Buffer:
				return EArdaComputeExtArgKind::Buffer;
			case EArdaComputeArgumentKind::Surface:
				return EArdaComputeExtArgKind::Surface;
			}
			return EArdaComputeExtArgKind::Value;
		}

		EArdaComputeExecutionMode ToExecutionMode(EArdaComputeExtExecutionMode Mode) noexcept
		{
			return Mode == EArdaComputeExtExecutionMode::ContextSwitching ? EArdaComputeExecutionMode::ContextSwitching
			                                                              : EArdaComputeExecutionMode::Direct;
		}

		EArdaComputeHandoff ToHandoff(EArdaComputeExtHandoff Kind) noexcept
		{
			switch (Kind)
			{
			case EArdaComputeExtHandoff::Direct:
				return EArdaComputeHandoff::Direct;
			case EArdaComputeExtHandoff::ConversionRequired:
				return EArdaComputeHandoff::ConversionRequired;
			case EArdaComputeExtHandoff::Unsupported:
			default:
				return EArdaComputeHandoff::Unsupported;
			}
		}

		FArdaComputeRuntimeSlotV1 ToAbiSlot(const FArdaComputeResourceSlot& Slot) noexcept
		{
			FArdaComputeRuntimeSlotV1 Out;
			Out.mName = Slot.mName.c_str();
			Out.mKind = FromRhiResourceType(Slot.mType);
			Out.mAccess = FromComputeAccess(Slot.mAccess);
			Out.mFormat = static_cast<uint32_t>(Slot.mFormat);
			Out.mCategory = Slot.mCategory.empty() ? nullptr : Slot.mCategory.c_str();
			return Out;
		}

		FArdaComputeRuntimeViewV1 ToAbiView(const FArdaComputeResourceView& View) noexcept
		{
			FArdaComputeRuntimeViewV1 Out;
			Out.mHostResource = View.mResource.Get();
			Out.mByteOffset = View.mBufferRange.mByteOffset;
			Out.mByteSize = View.mBufferRange.mByteSize;
			Out.mMipLevel = View.mMipLevel;
			Out.mNativeResource = View.mNativeResource.get();
			return Out;
		}

		// ================================
		// C-ABI compute pipeline extension adapter
		// ================================

		class FArdaAbiComputePipelineExtensionHandler final : public IArdaComputePipelineExtensionHandler
		{
		public:
			FArdaAbiComputePipelineExtensionHandler(const FArdaComputePipelineExtensionAbiV1& Abi,
			    eastl::shared_ptr<const void> LibraryLifetime)
			    : mBackendName(Abi.mBackendName ? Abi.mBackendName : "")
			    , mExtensionId(Abi.mExtensionId ? Abi.mExtensionId : "")
			    , mAbi(Abi)
			    , mLibraryLifetime(eastl::move(LibraryLifetime))
			{
			}

			const char* GetExtensionId() const noexcept override
			{
				return mExtensionId.c_str();
			}

			const char* GetBackendName() const noexcept override
			{
				return mBackendName.c_str();
			}

			uint32_t GetRequiredVendorId() const noexcept override
			{
				return mAbi.mRequiredVendorId;
			}

			bool IsAvailable() const noexcept override
			{
				return mAbi.mIsAvailable && mAbi.mIsAvailable(mAbi.mUserData) != 0;
			}

			FArdaRHIStatus Check(void* NativeDevice,
			    const FArdaRHIComputePipelineExtension& Extension) const override
			{
				if (!mAbi.mCheck)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					    "Compute pipeline extension check callback is missing.");
				}
				char ErrorBuf[512]{};
				const auto Status = mAbi.mCheck(mAbi.mUserData,
				    NativeDevice,
				    Extension.mArguments.empty() ? nullptr : Extension.mArguments.data(),
				    static_cast<uint32_t>(Extension.mArguments.size()),
				    ErrorBuf,
				    sizeof(ErrorBuf));
				return MakeArdaExtStatus(Status, ErrorBuf, "Compute pipeline extension check failed.");
			}

			bool GetHiddenBindingLayout(const FArdaRHIComputePipelineExtension& Extension,
			    FArdaRHIBindingLayoutDesc& OutDesc) const override
			{
				if (!mAbi.mGetHiddenUavSlot)
				{
					return false;
				}
				uint32_t UavSlot = 0;
				uint32_t RegisterSpace = 0;
				if (mAbi.mGetHiddenUavSlot(mAbi.mUserData,
				        Extension.mArguments.empty() ? nullptr : Extension.mArguments.data(),
				        static_cast<uint32_t>(Extension.mArguments.size()),
				        &UavSlot,
				        &RegisterSpace) == 0)
				{
					return false;
				}
				OutDesc = {};
				OutDesc.mVisibility = EArdaRHIShaderStage::Compute;
				OutDesc.mRegisterSpace = RegisterSpace;
				OutDesc.mItems.push_back({UavSlot, 1, EArdaRHIBindingType::StructuredBufferUAV});
				OutDesc.mDebugName = mExtensionId;
				return true;
			}

			FArdaRHIStatus CreateNativePipeline(void* NativeDevice,
			    const FArdaRHIComputePipelineExtension& Extension,
			    const void* NativeDesc,
			    void* OutNativePipeline) const override
			{
				if (!mAbi.mCreateNativePipeline)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					    "Compute pipeline extension native pipeline creation callback is missing.");
				}
				char ErrorBuf[512]{};
				const auto Status = mAbi.mCreateNativePipeline(mAbi.mUserData,
				    NativeDevice,
				    Extension.mArguments.empty() ? nullptr : Extension.mArguments.data(),
				    static_cast<uint32_t>(Extension.mArguments.size()),
				    NativeDesc,
				    OutNativePipeline,
				    ErrorBuf,
				    sizeof(ErrorBuf));
				return MakeArdaExtStatus(Status, ErrorBuf, "Compute pipeline extension creation failed.");
			}

		private:
			eastl::string mBackendName;
			eastl::string mExtensionId;
			FArdaComputePipelineExtensionAbiV1 mAbi;
			eastl::shared_ptr<const void> mLibraryLifetime;
		};

		// ================================
		// Host service table callbacks (pure C-ABI bridge)
		// ================================

		const char* HostGetBackendName(const void* HostDevice)
		{
			const auto* Device = static_cast<const IArdaRHIDevice*>(HostDevice);
			return Device ? Device->GetBackendName() : "";
		}

		const char* HostGetShaderBinaryFormat(const void* HostDevice)
		{
			const auto* Device = static_cast<const IArdaRHIDevice*>(HostDevice);
			return Device ? Device->GetShaderBinaryFormat() : "";
		}

		void HostGetDeviceLimits(const void* HostDevice, FArdaComputeHostDeviceLimitsV1* OutLimits)
		{
			if (!OutLimits)
			{
				return;
			}
			*OutLimits = {};
			const auto* Device = static_cast<const IArdaRHIDevice*>(HostDevice);
			if (!Device)
			{
				return;
			}
			const auto& Limits = Device->GetLimits();
			OutLimits->mMinStorageBufferOffsetAlignment = Limits.mMinStorageBufferOffsetAlignment;
			OutLimits->mMaxStorageBufferRange = Limits.mMaxStorageBufferRange;
		}

		const void* HostQueryHostInterop(const char* ServiceId)
		{
			return FindArdaHostInteropService(ServiceId);
		}

		EArdaComputeExtStatus HostCheckComputePipelineExtensionAvailability(const void* HostDevice,
		    const char* ExtensionId,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			const auto* Device = static_cast<const IArdaRHIDevice*>(HostDevice);
			if (!Device || !ExtensionId || !*ExtensionId)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, "Invalid device or extension ID.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			const auto Status = Device->CheckComputePipelineExtensionAvailability(ExtensionId);
			if (!Status)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, Status.mMessage.c_str());
			}
			return FromArdaRHIResult(Status.mCode);
		}

		EArdaComputeExtStatus HostCheckComputePipelineExtension(const void* HostDevice,
		    const char* ExtensionId,
		    const uint32_t* Args,
		    uint32_t ArgCount,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			const auto* Device = static_cast<const IArdaRHIDevice*>(HostDevice);
			if (!Device || !ExtensionId || !*ExtensionId)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, "Invalid device or extension ID.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			FArdaRHIComputePipelineExtension Ext;
			Ext.mId = ExtensionId;
			if (Args && ArgCount > 0)
			{
				Ext.mArguments.assign(Args, Args + ArgCount);
			}
			const auto Status = Device->CheckComputePipelineExtension(Ext);
			if (!Status)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, Status.mMessage.c_str());
			}
			return FromArdaRHIResult(Status.mCode);
		}

		struct FArdaSharedPipelineExtensionRecord
		{
			size_t mRefCount = 0;
			eastl::vector<eastl::shared_ptr<const void>> mLifetimes;
		};

		struct FArdaSharedPipelineExtensionTable
		{
			std::mutex mMutex;
			eastl::unordered_map<eastl::string, FArdaSharedPipelineExtensionRecord> mEntries;
		};

		FArdaSharedPipelineExtensionTable& GetSharedPipelineExtensionTable()
		{
			static auto* Table = new FArdaSharedPipelineExtensionTable();
			return *Table;
		}

		eastl::string MakePipelineExtensionKey(const char* BackendName, const char* ExtensionId)
		{
			eastl::string Key = BackendName ? BackendName : "";
			Key += "|";
			Key += ExtensionId ? ExtensionId : "";
			return Key;
		}

		void ReleaseSharedPipelineExtension(const char* BackendName, const char* ExtensionId)
		{
			if (!BackendName || !*BackendName || !ExtensionId || !*ExtensionId)
			{
				return;
			}
			const eastl::string Key = MakePipelineExtensionKey(BackendName, ExtensionId);
			bool bShouldUnregister = false;
			eastl::vector<eastl::shared_ptr<const void>> DroppedLifetimes;
			{
				auto& Table = GetSharedPipelineExtensionTable();
				std::lock_guard<std::mutex> Lock(Table.mMutex);
				const auto Found = Table.mEntries.find(Key);
				if (Found != Table.mEntries.end())
				{
					if (Found->second.mRefCount > 1)
					{
						--Found->second.mRefCount;
						if (!Found->second.mLifetimes.empty())
						{
							Found->second.mLifetimes.pop_back();
						}
					}
					else
					{
						DroppedLifetimes.swap(Found->second.mLifetimes);
						Table.mEntries.erase(Found);
						bShouldUnregister = true;
					}
				}
				else
				{
					bShouldUnregister = true;
				}
			}
			if (bShouldUnregister)
			{
				(void)UnregisterArdaComputePipelineExtension(BackendName, ExtensionId);
			}
		}

		EArdaComputeExtStatus HostRegisterComputePipelineExtension(void* OwnerToken,
		    const FArdaComputePipelineExtensionAbiV1* Handler,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			if (!Handler || !Handler->mBackendName || !*Handler->mBackendName || !Handler->mExtensionId ||
			    !*Handler->mExtensionId)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, "Invalid compute pipeline extension descriptor.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			auto* Owner = static_cast<FArdaRuntimeExtensionOwnerState*>(OwnerToken);
			eastl::shared_ptr<const void> Lifetime = Owner ? Owner->mLibraryLifetime : eastl::shared_ptr<const void>{};
			const eastl::string Key = MakePipelineExtensionKey(Handler->mBackendName, Handler->mExtensionId);

			{
				auto& Table = GetSharedPipelineExtensionTable();
				std::lock_guard<std::mutex> Lock(Table.mMutex);
				const auto Existing = Table.mEntries.find(Key);
				if (Existing != Table.mEntries.end())
				{
					++Existing->second.mRefCount;
					if (Lifetime)
					{
						Existing->second.mLifetimes.push_back(eastl::move(Lifetime));
					}
				}
				else
				{
					auto Wrapped = eastl::make_shared<FArdaAbiComputePipelineExtensionHandler>(*Handler, Lifetime);
					const auto Status = RegisterArdaComputePipelineExtension(eastl::move(Wrapped));
					if (!Status)
					{
						WriteArdaExtError(OutError, OutErrorCapacity, Status.mMessage.c_str());
						return FromArdaRHIResult(Status.mCode);
					}
					FArdaSharedPipelineExtensionRecord Record;
					Record.mRefCount = 1;
					if (Lifetime)
					{
						Record.mLifetimes.push_back(eastl::move(Lifetime));
					}
					Table.mEntries.emplace(Key, eastl::move(Record));
				}
			}
			if (Owner)
			{
				std::lock_guard<std::mutex> Lock(Owner->mMutex);
				Owner->mPipelineExtensions.push_back({Handler->mBackendName, Handler->mExtensionId});
			}
			return EArdaComputeExtStatus::Ok;
		}

		void HostUnregisterComputePipelineExtension(void* OwnerToken,
		    const char* BackendName,
		    const char* ExtensionId)
		{
			if (!BackendName || !*BackendName || !ExtensionId || !*ExtensionId)
			{
				return;
			}
			ReleaseSharedPipelineExtension(BackendName, ExtensionId);
			if (auto* Owner = static_cast<FArdaRuntimeExtensionOwnerState*>(OwnerToken))
			{
				std::lock_guard<std::mutex> Lock(Owner->mMutex);
				Owner->mPipelineExtensions.erase(
				    eastl::remove_if(Owner->mPipelineExtensions.begin(),
				        Owner->mPipelineExtensions.end(),
				        [BackendName, ExtensionId](const FArdaOwnedPipelineExtensionKey& Key)
				        {
					        return Key.mBackendName == BackendName && Key.mExtensionId == ExtensionId;
				        }),
				    Owner->mPipelineExtensions.end());
			}
		}

		uint8_t HostGetResourceDesc(const void* HostResource, FArdaComputeHostResourceDescV1* OutDesc)
		{
			if (!HostResource || !OutDesc)
			{
				return 0;
			}
			*OutDesc = {};
			const auto* Resource = static_cast<const IArdaRHIResource*>(HostResource);
			if (const auto* Buffer = Resource->AsBuffer())
			{
				const auto& Desc = Buffer->GetDesc();
				OutDesc->mKind = EArdaComputeExtResourceKind::Buffer;
				OutDesc->mbExternalComputeInterop = Desc.mbExternalComputeInterop ? 1u : 0u;
				OutDesc->mCpuAccess = static_cast<uint8_t>(Desc.mCpuAccess);
				OutDesc->mByteSize = Desc.mByteSize;
				OutDesc->mBufferUsage = static_cast<uint32_t>(Desc.mUsage);
				return 1;
			}
			if (const auto* Texture = Resource->AsTexture())
			{
				const auto& Desc = Texture->GetDesc();
				const auto& FormatInfo = GetArdaRHIFormatInfo(Desc.mFormat);
				OutDesc->mKind = EArdaComputeExtResourceKind::Texture;
				OutDesc->mbExternalComputeInterop = Desc.mbExternalComputeInterop ? 1u : 0u;
				OutDesc->mWidth = Desc.mWidth;
				OutDesc->mHeight = Desc.mHeight;
				OutDesc->mDepth = Desc.mDepth;
				OutDesc->mMipLevels = Desc.mMipLevels;
				OutDesc->mArraySize = Desc.mArraySize;
				OutDesc->mSampleCount = Desc.mSampleCount;
				OutDesc->mFormat = static_cast<uint32_t>(Desc.mFormat);
				OutDesc->mDimension = static_cast<uint32_t>(Desc.mDimension);
				OutDesc->mTextureUsage = static_cast<uint32_t>(Desc.mUsage);
				OutDesc->mbDepthFormat = FormatInfo.mbDepth ? 1u : 0u;
				OutDesc->mFormatPlaneCount = static_cast<uint8_t>(GetArdaRHIFormatPlaneCount(Desc.mFormat));
				return 1;
			}
			OutDesc->mKind = EArdaComputeExtResourceKind::Opaque;
			return 1;
		}

		EArdaComputeExtStatus HostCreateStagingBuffer(void* HostDevice,
		    const void* SourceBufferResource,
		    uint64_t SourceByteOffset,
		    uint64_t SourceByteSize,
		    uint32_t BufferUsage,
		    uint8_t bExternalComputeInterop,
		    void** OutHostResourceRef,
		    uint64_t* OutResolvedByteSize,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			auto* Device = static_cast<IArdaRHIDevice*>(HostDevice);
			const auto* Resource = static_cast<const IArdaRHIResource*>(SourceBufferResource);
			const auto* SrcBuf = Resource ? Resource->AsBuffer() : nullptr;
			if (!Device || !SrcBuf || !OutHostResourceRef)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, "Invalid staging buffer allocation arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutHostResourceRef = nullptr;
			const FArdaRHIBufferRange Requested{SourceByteOffset, SourceByteSize};
			const FArdaRHIBufferRange Resolved = Requested.Resolve(SrcBuf->GetDesc());
			if (Resolved.mByteSize == 0)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, "Resolved buffer staging range is empty.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = Resolved.mByteSize;
			Desc.mUsage = static_cast<EArdaRHIBufferUsage>(BufferUsage);
			Desc.mCpuAccess = EArdaRHICpuAccess::None;
			Desc.mInitialState = EArdaRHIResourceState::Common;
			Desc.mbExternalComputeInterop = bExternalComputeInterop != 0;
			Desc.mDebugName = "ArdaComputeStagingBuffer";

			auto BufferResult = Device->CreateBuffer(Desc);
			if (!BufferResult)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, BufferResult.mStatus.mMessage.c_str());
				return FromArdaRHIResult(BufferResult.mStatus.mCode);
			}
			auto* Obj = new FArdaComputeHostObject();
			Obj->mKind = EArdaComputeHostObjectKind::ResourceRef;
			Obj->mResource = eastl::move(BufferResult.mValue);
			*OutHostResourceRef = Obj;
			if (OutResolvedByteSize)
			{
				*OutResolvedByteSize = Resolved.mByteSize;
			}
			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus HostCreateTextureStagingBuffer(void* HostDevice,
		    const void* SourceTextureResource,
		    uint32_t MipLevel,
		    uint32_t BufferUsage,
		    uint8_t bExternalComputeInterop,
		    void** OutHostResourceRef,
		    uint64_t* OutResolvedByteSize,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			auto* Device = static_cast<IArdaRHIDevice*>(HostDevice);
			const auto* Resource = static_cast<const IArdaRHIResource*>(SourceTextureResource);
			const auto* SrcTex = Resource ? Resource->AsTexture() : nullptr;
			if (!Device || !SrcTex || !OutHostResourceRef)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, "Invalid texture staging buffer arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutHostResourceRef = nullptr;
			if (SrcTex->GetDesc().mArraySize > 1)
			{
				WriteArdaExtError(OutError, OutErrorCapacity,
				    "Linear texture staging buffer supports single-slice textures only.");
				return EArdaComputeExtStatus::Unsupported;
			}
			FArdaRHITextureSlice Slice;
			Slice.mMipLevel = MipLevel;
			auto Footprint = GetArdaRHITextureBufferFootprint(SrcTex->GetDesc(), Slice);
			if (!Footprint)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, Footprint.mStatus.mMessage.c_str());
				return FromArdaRHIResult(Footprint.mStatus.mCode);
			}
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = Footprint.mValue.mByteSize;
			Desc.mUsage = static_cast<EArdaRHIBufferUsage>(BufferUsage);
			Desc.mCpuAccess = EArdaRHICpuAccess::None;
			Desc.mInitialState = EArdaRHIResourceState::Common;
			Desc.mbExternalComputeInterop = bExternalComputeInterop != 0;
			Desc.mDebugName = "ArdaComputeTextureStagingBuffer";

			auto BufferResult = Device->CreateBuffer(Desc);
			if (!BufferResult)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, BufferResult.mStatus.mMessage.c_str());
				return FromArdaRHIResult(BufferResult.mStatus.mCode);
			}
			auto* Obj = new FArdaComputeHostObject();
			Obj->mKind = EArdaComputeHostObjectKind::ResourceRef;
			Obj->mResource = eastl::move(BufferResult.mValue);
			*OutHostResourceRef = Obj;
			if (OutResolvedByteSize)
			{
				*OutResolvedByteSize = Footprint.mValue.mByteSize;
			}
			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus HostCreateStagingTexture(void* HostDevice,
		    const void* SourceTextureResource,
		    uint32_t MipLevel,
		    uint32_t ExpectedFormat,
		    uint32_t TextureUsage,
		    uint8_t bExternalComputeInterop,
		    void** OutHostResourceRef,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			auto* Device = static_cast<IArdaRHIDevice*>(HostDevice);
			const auto* Resource = static_cast<const IArdaRHIResource*>(SourceTextureResource);
			const auto* SrcTex = Resource ? Resource->AsTexture() : nullptr;
			if (!Device || !SrcTex || !OutHostResourceRef)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, "Invalid staging texture allocation arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutHostResourceRef = nullptr;
			const auto& SrcDesc = SrcTex->GetDesc();
			if (MipLevel >= SrcDesc.mMipLevels)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, "Staging texture mip level is out of range.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			FArdaRHITextureDesc Desc;
			Desc.mWidth = GetArdaRHITextureMipExtent(SrcDesc.mWidth, MipLevel);
			Desc.mHeight = GetArdaRHITextureMipExtent(SrcDesc.mHeight, MipLevel);
			Desc.mDepth = SrcDesc.mDimension == EArdaRHITextureDimension::Texture3D
			    ? GetArdaRHITextureMipExtent(SrcDesc.mDepth, MipLevel)
			    : 1u;
			Desc.mArraySize = SrcDesc.mArraySize;
			Desc.mMipLevels = 1;
			Desc.mSampleCount = 1;
			Desc.mDimension = SrcDesc.mDimension;
			Desc.mFormat = ExpectedFormat != 0 ? static_cast<EArdaRHIFormat>(ExpectedFormat) : SrcDesc.mFormat;
			Desc.mUsage = static_cast<EArdaRHITextureUsage>(TextureUsage);
			Desc.mInitialState = EArdaRHIResourceState::Common;
			Desc.mbExternalComputeInterop = bExternalComputeInterop != 0;
			Desc.mDebugName = "ArdaComputeStagingTexture";

			auto TextureResult = Device->CreateTexture(Desc);
			if (!TextureResult)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, TextureResult.mStatus.mMessage.c_str());
				return FromArdaRHIResult(TextureResult.mStatus.mCode);
			}
			auto* Obj = new FArdaComputeHostObject();
			Obj->mKind = EArdaComputeHostObjectKind::ResourceRef;
			Obj->mResource = eastl::move(TextureResult.mValue);
			*OutHostResourceRef = Obj;
			return EArdaComputeExtStatus::Ok;
		}

		EArdaComputeExtStatus HostCreateComputeDispatchState(void* HostDevice,
		    const uint8_t* ShaderBytecode,
		    size_t ShaderBytecodeSize,
		    const char* EntryPoint,
		    const char* DebugName,
		    const FArdaComputeRuntimeSlotV1* Slots,
		    const FArdaComputeRuntimeViewV1* Views,
		    uint32_t SlotCount,
		    uint32_t PushConstantBytes,
		    const char* PipelineExtensionId,
		    const uint32_t* PipelineExtensionArgs,
		    uint32_t PipelineExtensionArgCount,
		    void** OutDispatchStateHandle,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			auto* Device = static_cast<IArdaRHIDevice*>(HostDevice);
			if (!Device || !ShaderBytecode || ShaderBytecodeSize == 0 || !OutDispatchStateHandle)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, "Invalid compute dispatch state arguments.");
				return EArdaComputeExtStatus::InvalidArgument;
			}
			*OutDispatchStateHandle = nullptr;

			FArdaRHIShaderDesc ShaderDesc;
			ShaderDesc.mStage = EArdaRHIShaderStage::Compute;
			ShaderDesc.mBytecode = ShaderBytecode;
			ShaderDesc.mBytecodeSize = ShaderBytecodeSize;
			ShaderDesc.mEntryPoint = (EntryPoint && *EntryPoint) ? EntryPoint : "main";
			ShaderDesc.mDebugName = (DebugName && *DebugName) ? DebugName : "ArdaRuntimeComputeShader";
			auto Shader = Device->CreateShader(ShaderDesc);
			if (!Shader)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, Shader.mStatus.mMessage.c_str());
				return FromArdaRHIResult(Shader.mStatus.mCode);
			}

			FArdaRHIBindingLayoutDesc LayoutDesc;
			LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
			LayoutDesc.mRegisterSpace = 0;
			LayoutDesc.mDebugName = ShaderDesc.mDebugName;

			FArdaRHIBindingSetDesc BindingSetDesc;
			BindingSetDesc.mDebugName = ShaderDesc.mDebugName;

			uint32_t NextSrvSlot = 0;
			uint32_t NextUavSlot = 0;
			for (uint32_t Index = 0; Index < SlotCount; ++Index)
			{
				if (!Slots || !Views || !Views[Index].mHostResource)
				{
					WriteArdaExtError(OutError, OutErrorCapacity, "Missing resource view for compute dispatch slot.");
					return EArdaComputeExtStatus::InvalidArgument;
				}
				const auto& Slot = Slots[Index];
				const auto& View = Views[Index];
				auto* Resource = const_cast<IArdaRHIResource*>(static_cast<const IArdaRHIResource*>(View.mHostResource));

				FArdaRHIBindingItem Item;
				Item.mResource = FArdaRHIResourceRef(Resource);

				if (Slot.mKind == EArdaComputeExtResourceKind::Buffer)
				{
					if (Slot.mAccess == EArdaComputeExtAccess::Read)
					{
						Item.mSlot = NextSrvSlot++;
						Item.mType = EArdaRHIBindingType::RawBufferSRV;
					}
					else
					{
						Item.mSlot = NextUavSlot++;
						Item.mType = EArdaRHIBindingType::RawBufferUAV;
					}
					Item.mView.mBufferRange.mByteOffset = View.mByteOffset;
					Item.mView.mBufferRange.mByteSize = View.mByteSize;
				}
				else if (Slot.mKind == EArdaComputeExtResourceKind::Texture)
				{
					if (Slot.mAccess == EArdaComputeExtAccess::Read)
					{
						Item.mSlot = NextSrvSlot++;
						Item.mType = EArdaRHIBindingType::TextureSRV;
					}
					else
					{
						Item.mSlot = NextUavSlot++;
						Item.mType = EArdaRHIBindingType::TextureUAV;
					}
					Item.mView.mFormat = static_cast<EArdaRHIFormat>(Slot.mFormat);
					Item.mView.mTextureRange = MakeArdaComputeMipRange(View.mMipLevel);
				}
				else
				{
					WriteArdaExtError(OutError, OutErrorCapacity,
					    "Opaque resources are unsupported in RHI compute dispatch states.");
					return EArdaComputeExtStatus::Unsupported;
				}

				LayoutDesc.mItems.push_back({Item.mSlot, 1, Item.mType});
				BindingSetDesc.mItems.push_back(eastl::move(Item));
			}

			if (PushConstantBytes > 0)
			{
				LayoutDesc.mItems.push_back({0, PushConstantBytes, EArdaRHIBindingType::PushConstants});
			}

			FArdaComputeDispatchState State;
			State.mShader = eastl::move(Shader.mValue);
			State.mPushConstantBytes = PushConstantBytes;

			FArdaRHIComputePipelineDesc PipelineDesc;
			PipelineDesc.mComputeShader = State.mShader;
			PipelineDesc.mDebugName = ShaderDesc.mDebugName;
			if (PipelineExtensionId && *PipelineExtensionId)
			{
				PipelineDesc.mExtension.mId = PipelineExtensionId;
				if (PipelineExtensionArgs && PipelineExtensionArgCount > 0)
				{
					PipelineDesc.mExtension.mArguments.assign(
					    PipelineExtensionArgs, PipelineExtensionArgs + PipelineExtensionArgCount);
				}
			}

			if (!LayoutDesc.mItems.empty())
			{
				auto Layout = Device->CreateBindingLayout(LayoutDesc);
				if (!Layout)
				{
					WriteArdaExtError(OutError, OutErrorCapacity, Layout.mStatus.mMessage.c_str());
					return FromArdaRHIResult(Layout.mStatus.mCode);
				}
				State.mBindingLayout = eastl::move(Layout.mValue);
				PipelineDesc.mBindingLayouts.push_back(State.mBindingLayout);

				if (!BindingSetDesc.mItems.empty())
				{
					BindingSetDesc.mLayout = State.mBindingLayout;
					auto Set = Device->CreateBindingSet(BindingSetDesc);
					if (!Set)
					{
						WriteArdaExtError(OutError, OutErrorCapacity, Set.mStatus.mMessage.c_str());
						return FromArdaRHIResult(Set.mStatus.mCode);
					}
					State.mBindingSet = eastl::move(Set.mValue);
				}
			}

			auto Pipeline = Device->CreateComputePipeline(PipelineDesc);
			if (!Pipeline)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, Pipeline.mStatus.mMessage.c_str());
				return FromArdaRHIResult(Pipeline.mStatus.mCode);
			}
			State.mPipeline = eastl::move(Pipeline.mValue);

			auto* Obj = new FArdaComputeHostObject();
			Obj->mKind = EArdaComputeHostObjectKind::ComputeDispatchState;
			Obj->mDispatchState = eastl::move(State);
			*OutDispatchStateHandle = Obj;
			return EArdaComputeExtStatus::Ok;
		}

		void HostReleaseObject(void* HostObjectHandle)
		{
			delete static_cast<FArdaComputeHostObject*>(HostObjectHandle);
		}

		const void* HostGetCommandListDevice(const void* HostCommandList)
		{
			const auto* Commands = static_cast<const IArdaRHICommandList*>(HostCommandList);
			return Commands ? Commands->GetDevice() : nullptr;
		}

		EArdaComputeExtQueueType HostGetCommandListQueue(const void* HostCommandList)
		{
			const auto* Commands = static_cast<const IArdaRHICommandList*>(HostCommandList);
			return Commands ? FromRhiQueue(Commands->GetQueueType()) : EArdaComputeExtQueueType::Graphics;
		}

		EArdaComputeExtStatus HostRecordComputeDispatch(void* HostCommandList,
		    void* DispatchStateHandle,
		    const uint8_t* PushConstants,
		    size_t PushConstantSize,
		    uint32_t GroupsX,
		    uint32_t GroupsY,
		    uint32_t GroupsZ,
		    char* OutError,
		    size_t OutErrorCapacity)
		{
			auto* Commands = static_cast<IArdaRHICommandList*>(HostCommandList);
			auto* Obj = static_cast<FArdaComputeHostObject*>(DispatchStateHandle);
			if (!Commands || !Obj || Obj->mKind != EArdaComputeHostObjectKind::ComputeDispatchState)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, "Invalid compute dispatch recording handle.");
				return EArdaComputeExtStatus::InvalidArgument;
			}

			FArdaRHIComputeState State;
			State.mPipeline = Obj->mDispatchState.mPipeline;
			if (Obj->mDispatchState.mBindingSet)
			{
				State.mBindings.push_back(Obj->mDispatchState.mBindingSet);
			}
			const auto BindStatus = Commands->SetComputeState(State);
			if (!BindStatus)
			{
				WriteArdaExtError(OutError, OutErrorCapacity, BindStatus.mMessage.c_str());
				return FromArdaRHIResult(BindStatus.mCode);
			}
			if (PushConstants && PushConstantSize > 0)
			{
				Commands->SetPushConstants(PushConstants, PushConstantSize);
			}
			Commands->Dispatch(GroupsX, GroupsY, GroupsZ);
			return EArdaComputeExtStatus::Ok;
		}

		const FArdaComputeRuntimeHostApiV1& GetArdaRuntimeHostApiV1() noexcept
		{
			static const FArdaComputeRuntimeHostApiV1 Api = []()
			{
				FArdaComputeRuntimeHostApiV1 Table;
				Table.mGetBackendName = &HostGetBackendName;
				Table.mGetShaderBinaryFormat = &HostGetShaderBinaryFormat;
				Table.mGetDeviceLimits = &HostGetDeviceLimits;
				Table.mQueryHostInterop = &HostQueryHostInterop;
				Table.mCheckComputePipelineExtensionAvailability = &HostCheckComputePipelineExtensionAvailability;
				Table.mCheckComputePipelineExtension = &HostCheckComputePipelineExtension;
				Table.mRegisterComputePipelineExtension = &HostRegisterComputePipelineExtension;
				Table.mUnregisterComputePipelineExtension = &HostUnregisterComputePipelineExtension;
				Table.mGetResourceDesc = &HostGetResourceDesc;
				Table.mCreateStagingBuffer = &HostCreateStagingBuffer;
				Table.mCreateTextureStagingBuffer = &HostCreateTextureStagingBuffer;
				Table.mCreateStagingTexture = &HostCreateStagingTexture;
				Table.mCreateComputeDispatchState = &HostCreateComputeDispatchState;
				Table.mReleaseHostObject = &HostReleaseObject;
				Table.mGetCommandListDevice = &HostGetCommandListDevice;
				Table.mGetCommandListQueue = &HostGetCommandListQueue;
				Table.mRecordComputeDispatch = &HostRecordComputeDispatch;
				return Table;
			}();
			return Api;
		}

		// ================================
		// Adapters wrapping C-ABI Runtime Extension objects
		// ================================

		class FArdaDynamicRuntimeDeviceContext final : public IArdaComputeRuntimeDeviceContext
		{
		public:
			FArdaDynamicRuntimeDeviceContext(void* Handle,
			    void* UserData,
			    void (*DestroyFn)(void*, void*),
			    eastl::shared_ptr<const void> LibraryLifetime)
			    : mHandle(Handle)
			    , mUserData(UserData)
			    , mDestroyFn(DestroyFn)
			    , mLibraryLifetime(eastl::move(LibraryLifetime))
			{
			}

			~FArdaDynamicRuntimeDeviceContext() override
			{
				if (mHandle && mDestroyFn)
				{
					mDestroyFn(mUserData, mHandle);
				}
			}

			void* GetHandle() const noexcept
			{
				return mHandle;
			}

		private:
			void* mHandle = nullptr;
			void* mUserData = nullptr;
			void (*mDestroyFn)(void*, void*) = nullptr;
			eastl::shared_ptr<const void> mLibraryLifetime;
		};

		class FArdaDynamicPreparedKernel final : public IArdaComputePreparedKernel
		{
		public:
			FArdaDynamicPreparedKernel(eastl::string RuntimeId,
			    eastl::string Format,
			    void* Handle,
			    void* UserData,
			    void (*DestroyFn)(void*, void*),
			    eastl::shared_ptr<const void> LibraryLifetime)
			    : mRuntimeId(eastl::move(RuntimeId))
			    , mFormat(eastl::move(Format))
			    , mHandle(Handle)
			    , mUserData(UserData)
			    , mDestroyFn(DestroyFn)
			    , mLibraryLifetime(eastl::move(LibraryLifetime))
			{
			}

			~FArdaDynamicPreparedKernel() override
			{
				if (mHandle && mDestroyFn)
				{
					mDestroyFn(mUserData, mHandle);
				}
			}

			const char* GetRuntimeId() const noexcept override
			{
				return mRuntimeId.c_str();
			}

			const char* GetFormat() const noexcept override
			{
				return mFormat.c_str();
			}

			void* GetHandle() const noexcept
			{
				return mHandle;
			}

		private:
			eastl::string mRuntimeId;
			eastl::string mFormat;
			void* mHandle = nullptr;
			void* mUserData = nullptr;
			void (*mDestroyFn)(void*, void*) = nullptr;
			eastl::shared_ptr<const void> mLibraryLifetime;
		};

		class FArdaDynamicComputeWork final : public IArdaComputeWork
		{
		public:
			FArdaDynamicComputeWork(const FArdaComputeRuntimeDescV1& Abi,
			    void* WorkHandle,
			    eastl::vector<FArdaRHIResourceRef> RetainedResources,
			    eastl::shared_ptr<const IArdaComputePreparedKernel> RetainedKernel,
			    eastl::shared_ptr<IArdaComputeRuntimeDeviceContext> RetainedDeviceContext,
			    eastl::shared_ptr<const void> LibraryLifetime)
			    : mAbi(Abi)
			    , mWorkHandle(WorkHandle)
			    , mRetainedResources(eastl::move(RetainedResources))
			    , mRetainedKernel(eastl::move(RetainedKernel))
			    , mRetainedDeviceContext(eastl::move(RetainedDeviceContext))
			    , mLibraryLifetime(eastl::move(LibraryLifetime))
			{
			}

			~FArdaDynamicComputeWork() override
			{
				if (mWorkHandle && mAbi.mDestroyWork)
				{
					mAbi.mDestroyWork(mAbi.mUserData, mWorkHandle);
				}
			}

			FArdaRHIStatus Record(IArdaRHICommandList& Commands) const override
			{
				if (!mAbi.mRecordWork)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					    "Runtime extension does not implement mRecordWork.");
				}
				char ErrorBuf[512]{};
				const auto Status = mAbi.mRecordWork(mAbi.mUserData,
				    &GetArdaRuntimeHostApiV1(),
				    &Commands,
				    mWorkHandle,
				    ErrorBuf,
				    sizeof(ErrorBuf));
				return MakeArdaExtStatus(Status, ErrorBuf, "Runtime extension failed to record compute work.");
			}

			void* GetWorkHandle() const noexcept
			{
				return mWorkHandle;
			}

			const FArdaComputeRuntimeDescV1* GetAbiPtr() const noexcept
			{
				return &mAbi;
			}

		private:
			FArdaComputeRuntimeDescV1 mAbi;
			void* mWorkHandle = nullptr;
			eastl::vector<FArdaRHIResourceRef> mRetainedResources;
			eastl::shared_ptr<const IArdaComputePreparedKernel> mRetainedKernel;
			eastl::shared_ptr<IArdaComputeRuntimeDeviceContext> mRetainedDeviceContext;
			eastl::shared_ptr<const void> mLibraryLifetime;
		};

		class FArdaDynamicComputeRuntime final : public IArdaComputeRuntimeExtension
		{
		public:
			FArdaDynamicComputeRuntime(FArdaComputeRuntimeDesc Desc,
			    const FArdaComputeRuntimeDescV1& Abi,
			    eastl::shared_ptr<const void> LibraryLifetime)
			    : mDesc(eastl::move(Desc))
			    , mAbi(Abi)
			    , mLibraryLifetime(eastl::move(LibraryLifetime))
			{
			}

			const FArdaComputeRuntimeDesc& GetDesc() const noexcept override
			{
				return mDesc;
			}

			TArdaRHIResult<FArdaComputeRuntimeSupport> ProbeDevice(const IArdaRHIDevice& Device) const override
			{
				if (!mAbi.mProbeDevice)
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					        "Runtime extension does not implement mProbeDevice.")};
				}
				FArdaComputeRuntimeProbeResultV1 Probe;
				void* DeviceContextHandle = nullptr;
				char ErrorBuf[512]{};
				const auto Status = mAbi.mProbeDevice(mAbi.mUserData,
				    &GetArdaRuntimeHostApiV1(),
				    &Device,
				    &Probe,
				    &DeviceContextHandle,
				    ErrorBuf,
				    sizeof(ErrorBuf));
				if (Status != EArdaComputeExtStatus::Ok)
				{
					if (DeviceContextHandle && mAbi.mDestroyDeviceContext)
					{
						mAbi.mDestroyDeviceContext(mAbi.mUserData, DeviceContextHandle);
					}
					return {{}, MakeArdaExtStatus(Status, ErrorBuf, "Runtime device probe failed.")};
				}

				FArdaComputeRuntimeSupport Support;
				Support.mMode = ToExecutionMode(Probe.mExecutionMode);
				Support.mComputeArch = Probe.mComputeArch;
				Support.mMaxThreadsPerBlock = Probe.mMaxThreadsPerBlock;
				Support.mMaxSharedMemoryBytes = Probe.mMaxSharedMemoryBytes;

				const uint32_t FeatureCount = Probe.mFeatureCount <= 32u ? Probe.mFeatureCount : 32u;
				for (uint32_t Index = 0; Index < FeatureCount; ++Index)
				{
					const char* Name = Probe.mFeatures[Index].mName;
					if (Name && IsArdaBackendFeatureName(Name))
					{
						Support.mFeatures.Add(Name, Probe.mFeatures[Index].mValue);
					}
				}
				if (DeviceContextHandle)
				{
					Support.mContext = eastl::make_shared<FArdaDynamicRuntimeDeviceContext>(
					    DeviceContextHandle, mAbi.mUserData, mAbi.mDestroyDeviceContext, mLibraryLifetime);
				}
				return {eastl::move(Support), {}};
			}

			void ConfigureBuffer(FArdaRHIBufferDesc& Desc) const override
			{
				if (!mAbi.mConfigureBufferDesc)
				{
					return;
				}
				uint32_t Usage = static_cast<uint32_t>(Desc.mUsage);
				uint8_t Interop = Desc.mbExternalComputeInterop ? 1u : 0u;
				mAbi.mConfigureBufferDesc(mAbi.mUserData, &Usage, &Interop);
				Desc.mUsage = static_cast<EArdaRHIBufferUsage>(Usage);
				Desc.mbExternalComputeInterop = Interop != 0;
			}

			void ConfigureTexture(FArdaRHITextureDesc& Desc) const override
			{
				if (!mAbi.mConfigureTextureDesc)
				{
					return;
				}
				uint32_t Usage = static_cast<uint32_t>(Desc.mUsage);
				uint8_t Interop = Desc.mbExternalComputeInterop ? 1u : 0u;
				mAbi.mConfigureTextureDesc(mAbi.mUserData, &Usage, &Interop);
				Desc.mUsage = static_cast<EArdaRHITextureUsage>(Usage);
				Desc.mbExternalComputeInterop = Interop != 0;
			}

			EArdaRHIResourceState GetRequiredState(const FArdaComputeResourceSlot& Slot) const override
			{
				if (!mAbi.mGetRequiredState)
				{
					return EArdaRHIResourceState::UnorderedAccess;
				}
				const FArdaComputeRuntimeSlotV1 AbiSlot = ToAbiSlot(Slot);
				const uint32_t State = mAbi.mGetRequiredState(mAbi.mUserData, &AbiSlot);
				return State != 0 ? static_cast<EArdaRHIResourceState>(State) : EArdaRHIResourceState::UnorderedAccess;
			}

			TArdaRHIResult<FArdaComputeResourceHandoff> QueryHandoff(const FArdaComputeContext& Context,
			    const FArdaComputeResourceSlot& Slot,
			    const FArdaComputeResourceView& View) const override
			{
				if (!mAbi.mQueryHandoff || !Context.mDevice)
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "QueryHandoff requires a valid device and runtime callback.")};
				}
				const FArdaComputeRuntimeSlotV1 AbiSlot = ToAbiSlot(Slot);
				const FArdaComputeRuntimeViewV1 AbiView = ToAbiView(View);
				FArdaComputeRuntimeHandoffResultV1 AbiHandoff;
				char ErrorBuf[512]{};
				const auto Status = mAbi.mQueryHandoff(mAbi.mUserData,
				    &GetArdaRuntimeHostApiV1(),
				    Context.mDevice.Get(),
				    nullptr,
				    &AbiSlot,
				    &AbiView,
				    &AbiHandoff,
				    ErrorBuf,
				    sizeof(ErrorBuf));
				if (Status != EArdaComputeExtStatus::Ok)
				{
					return {{}, MakeArdaExtStatus(Status, ErrorBuf, "Runtime QueryHandoff failed.")};
				}
				FArdaComputeResourceHandoff Result;
				Result.mKind = ToHandoff(AbiHandoff.mKind);
				Result.mRequiredState = AbiHandoff.mRequiredRhiState != 0
				    ? static_cast<EArdaRHIResourceState>(AbiHandoff.mRequiredRhiState)
				    : EArdaRHIResourceState::UnorderedAccess;
				return {Result, {}};
			}

			TArdaRHIResult<eastl::shared_ptr<const IArdaComputePreparedKernel>> LoadKernel(
			    const FArdaComputeKernelBinary& Binary,
			    const FArdaComputeKernelLayout& Layout) const override
			{
				if (!mAbi.mLoadKernel)
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					        "Runtime extension does not implement mLoadKernel.")};
				}

				FArdaComputeRuntimeBinaryV1 AbiBinary;
				AbiBinary.mBinaryId = Binary.mBinaryId.c_str();
				AbiBinary.mFormat = Binary.mFormat.c_str();
				AbiBinary.mEntryPoint = Binary.mEntryPoint.c_str();
				AbiBinary.mTargetArch = Binary.mTargetArch;
				AbiBinary.mbExactArch = Binary.mbExactArch ? 1u : 0u;
				AbiBinary.mBytes = Binary.mBytes.empty() ? nullptr : Binary.mBytes.data();
				AbiBinary.mByteSize = Binary.mBytes.size();
				AbiBinary.mAttributes = Binary.mAttributes.empty() ? nullptr : Binary.mAttributes.data();
				AbiBinary.mAttributeCount = static_cast<uint32_t>(Binary.mAttributes.size());

				eastl::vector<FArdaComputeRuntimeArgLayoutV1> AbiArgs;
				AbiArgs.reserve(Layout.mArguments.size());
				for (const auto& Arg : Layout.mArguments)
				{
					FArdaComputeRuntimeArgLayoutV1 AbiArg;
					AbiArg.mOffset = Arg.mOffset;
					AbiArg.mSize = Arg.mSize;
					AbiArg.mAlignment = Arg.mAlignment;
					AbiArg.mKind = FromArgKind(Arg.mKind);
					AbiArgs.push_back(AbiArg);
				}

				FArdaComputeRuntimeKernelLayoutV1 AbiLayout;
				AbiLayout.mParameterSize = Layout.mParameterSize;
				AbiLayout.mParameterAlignment = Layout.mParameterAlignment;
				AbiLayout.mArguments = AbiArgs.empty() ? nullptr : AbiArgs.data();
				AbiLayout.mArgumentCount = static_cast<uint32_t>(AbiArgs.size());

				void* KernelHandle = nullptr;
				char ErrorBuf[512]{};
				const auto Status = mAbi.mLoadKernel(mAbi.mUserData,
				    &GetArdaRuntimeHostApiV1(),
				    &AbiBinary,
				    &AbiLayout,
				    &KernelHandle,
				    ErrorBuf,
				    sizeof(ErrorBuf));
				if (Status != EArdaComputeExtStatus::Ok)
				{
					return {{}, MakeArdaExtStatus(Status, ErrorBuf, "Runtime failed to load kernel binary.")};
				}

				auto Prepared = eastl::make_shared<FArdaDynamicPreparedKernel>(
				    mDesc.mRuntimeId, Binary.mFormat, KernelHandle, mAbi.mUserData, mAbi.mDestroyKernel, mLibraryLifetime);
				return {eastl::move(Prepared), {}};
			}

			FArdaRHIStatus CheckSupport(const FArdaComputeContext& Context,
			    const FArdaComputeOperand& Operand,
			    const IArdaComputePreparedKernel& Kernel,
			    const eastl::shared_ptr<IArdaComputeRuntimeDeviceContext>& DeviceContext) const override
			{
				if (!mAbi.mCheckSupport || !Context.mDevice)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "CheckSupport requires a valid device and runtime callback.");
				}
				const auto* DynKernel = static_cast<const FArdaDynamicPreparedKernel*>(&Kernel);
				void* DevCtxHandle = DeviceContext
				    ? static_cast<const FArdaDynamicRuntimeDeviceContext*>(DeviceContext.get())->GetHandle()
				    : nullptr;

				const auto& Slots = Operand.mNativeResources.empty() ? Operand.mResources : Operand.mNativeResources;
				eastl::vector<FArdaComputeRuntimeSlotV1> AbiSlots;
				AbiSlots.reserve(Slots.size());
				for (const auto& Slot : Slots)
				{
					AbiSlots.push_back(ToAbiSlot(Slot));
				}

				FArdaComputeRuntimeOperandInfoV1 AbiOp;
				AbiOp.mOperandId = Operand.mId.c_str();
				AbiOp.mParameterSize = Operand.mParameterSize;
				AbiOp.mSlots = AbiSlots.empty() ? nullptr : AbiSlots.data();
				AbiOp.mSlotCount = static_cast<uint32_t>(AbiSlots.size());

				char ErrorBuf[512]{};
				const auto Status = mAbi.mCheckSupport(mAbi.mUserData,
				    &GetArdaRuntimeHostApiV1(),
				    Context.mDevice.Get(),
				    DevCtxHandle,
				    FromRhiQueue(Context.mQueue),
				    &AbiOp,
				    DynKernel->GetHandle(),
				    ErrorBuf,
				    sizeof(ErrorBuf));
				return MakeArdaExtStatus(Status, ErrorBuf, "Runtime does not support this operand/kernel.");
			}

			TArdaRHIResult<FArdaComputeWorkRef> Prepare(const FArdaComputeContext& Context,
			    const FArdaComputeOperand& Operand,
			    const IArdaComputePreparedKernel& Kernel,
			    const FArdaComputeInvocation& Invocation,
			    const FArdaComputeLaunch& Launch,
			    const eastl::shared_ptr<IArdaComputeRuntimeDeviceContext>& DeviceContext) const override
			{
				if (!mAbi.mPrepareWork || !Context.mDevice)
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "Prepare requires a valid device and runtime callback.")};
				}
				const auto* DynKernel = static_cast<const FArdaDynamicPreparedKernel*>(&Kernel);
				void* DevCtxHandle = DeviceContext
				    ? static_cast<const FArdaDynamicRuntimeDeviceContext*>(DeviceContext.get())->GetHandle()
				    : nullptr;

				const auto& Slots = Operand.mNativeResources.empty() ? Operand.mResources : Operand.mNativeResources;
				eastl::vector<FArdaComputeRuntimeSlotV1> AbiSlots;
				AbiSlots.reserve(Slots.size());
				for (const auto& Slot : Slots)
				{
					AbiSlots.push_back(ToAbiSlot(Slot));
				}

				eastl::vector<FArdaComputeRuntimeViewV1> AbiViews;
				eastl::vector<FArdaRHIResourceRef> RetainedResources;
				AbiViews.reserve(Invocation.mResources.size());
				RetainedResources.reserve(Invocation.mResources.size());
				for (const auto& View : Invocation.mResources)
				{
					AbiViews.push_back(ToAbiView(View));
					if (View.mResource)
					{
						RetainedResources.push_back(View.mResource);
					}
				}

				FArdaComputeRuntimeOperandInfoV1 AbiOp;
				AbiOp.mOperandId = Operand.mId.c_str();
				AbiOp.mParameterSize = Operand.mParameterSize;
				AbiOp.mSlots = AbiSlots.empty() ? nullptr : AbiSlots.data();
				AbiOp.mSlotCount = static_cast<uint32_t>(AbiSlots.size());

				FArdaComputeExtLaunchV1 AbiLaunch;
				for (int Axis = 0; Axis < 3; ++Axis)
				{
					AbiLaunch.mGridSize[Axis] = Launch.mGridSize[Axis];
					AbiLaunch.mBlockSize[Axis] = Launch.mBlockSize[Axis];
				}
				AbiLaunch.mSharedMemoryBytes = Launch.mSharedMemoryBytes;

				void* WorkHandle = nullptr;
				char ErrorBuf[512]{};
				const auto Status = mAbi.mPrepareWork(mAbi.mUserData,
				    &GetArdaRuntimeHostApiV1(),
				    Context.mDevice.Get(),
				    DevCtxHandle,
				    FromRhiQueue(Context.mQueue),
				    &AbiOp,
				    DynKernel->GetHandle(),
				    AbiViews.empty() ? nullptr : AbiViews.data(),
				    static_cast<uint32_t>(AbiViews.size()),
				    Invocation.mParameters.empty() ? nullptr : Invocation.mParameters.data(),
				    Invocation.mParameters.size(),
				    &AbiLaunch,
				    &WorkHandle,
				    ErrorBuf,
				    sizeof(ErrorBuf));
				if (Status != EArdaComputeExtStatus::Ok)
				{
					return {{}, MakeArdaExtStatus(Status, ErrorBuf, "Runtime failed to prepare compute work.")};
				}

				auto Work = eastl::make_shared<FArdaDynamicComputeWork>(mAbi,
				    WorkHandle,
				    eastl::move(RetainedResources),
				    eastl::shared_ptr<const IArdaComputePreparedKernel>{},
				    DeviceContext,
				    mLibraryLifetime);
				return {eastl::move(Work), {}};
			}

			FArdaRHIStatus RecordBatch(IArdaRHICommandList& Commands,
			    const eastl::vector<FArdaComputeWorkRef>& Work) const override
			{
				if (Work.empty())
				{
					return {};
				}
				if (!mAbi.mRecordBatch)
				{
					return IArdaComputeRuntimeExtension::RecordBatch(Commands, Work);
				}
				eastl::vector<void*> Handles;
				Handles.reserve(Work.size());
				for (const auto& Item : Work)
				{
					if (!Item)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "Batch contains a null compute work item.");
					}
					const auto* DynWork = static_cast<const FArdaDynamicComputeWork*>(Item.get());
					Handles.push_back(DynWork->GetWorkHandle());
				}
				char ErrorBuf[512]{};
				const auto Status = mAbi.mRecordBatch(mAbi.mUserData,
				    &GetArdaRuntimeHostApiV1(),
				    &Commands,
				    Handles.data(),
				    static_cast<uint32_t>(Handles.size()),
				    ErrorBuf,
				    sizeof(ErrorBuf));
				return MakeArdaExtStatus(Status, ErrorBuf, "Runtime failed to record compute batch.");
			}

			FArdaRHIStatus PrepareDefaultGraphicsToNative(const FArdaComputeConversionContext& Context,
			    FArdaComputeConversion& Conversion) const override
			{
				if (!mAbi.mAllocateStagingResource)
				{
					return PrepareArdaComputeDirectResources(Context, Conversion);
				}

				FArdaComputeStagingAllocatorFn Allocator = [this, &Context](
				    const FArdaComputeResourceSlot& NativeSlot,
				    const FArdaComputeResourceView& GraphicsView) -> TArdaRHIResult<FArdaComputeResourceView>
				{
					const FArdaComputeRuntimeSlotV1 AbiSlot = ToAbiSlot(NativeSlot);
					const FArdaComputeRuntimeViewV1 AbiView = ToAbiView(GraphicsView);
					void* HostObjHandle = nullptr;
					uint64_t OutOffset = 0;
					uint64_t OutSize = ArdaRHIWholeBuffer;
					uint32_t OutMip = 0;
					char ErrorBuf[512]{};

					const auto Status = mAbi.mAllocateStagingResource(mAbi.mUserData,
					    &GetArdaRuntimeHostApiV1(),
					    Context.mContext.mDevice.Get(),
					    nullptr,
					    &AbiSlot,
					    &AbiView,
					    &HostObjHandle,
					    &OutOffset,
					    &OutSize,
					    &OutMip,
					    ErrorBuf,
					    sizeof(ErrorBuf));
					if (Status != EArdaComputeExtStatus::Ok)
					{
						if (HostObjHandle)
						{
							HostReleaseObject(HostObjHandle);
						}
						return {{}, MakeArdaExtStatus(Status, ErrorBuf, "Runtime staging allocation failed.")};
					}
					if (!HostObjHandle)
					{
						return {{},
						    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
						        "Runtime staging allocator succeeded without returning a resource handle.")};
					}

					auto* HostObj = static_cast<FArdaComputeHostObject*>(HostObjHandle);
					FArdaComputeResourceView Staged;
					Staged.mResource = eastl::move(HostObj->mResource);
					Staged.mBufferRange.mByteOffset = OutOffset;
					Staged.mBufferRange.mByteSize = OutSize;
					Staged.mMipLevel = OutMip;
					delete HostObj;
					return {eastl::move(Staged), {}};
				};

				return PrepareArdaComputeStagedIngress(Context, Conversion, Allocator);
			}

			FArdaRHIStatus PrepareDefaultNativeToGraphics(const FArdaComputeConversionContext& Context,
			    FArdaComputeConversion& Conversion) const override
			{
				if (!mAbi.mAllocateStagingResource)
				{
					// PrepareArdaComputeDirectResources already populated mAfterNative.
					return {};
				}
				return PrepareArdaComputeStagedEgress(Context, Conversion);
			}

		private:
			FArdaComputeRuntimeDesc mDesc;
			FArdaComputeRuntimeDescV1 mAbi;
			eastl::shared_ptr<const void> mLibraryLifetime;
		};

		// ================================
		// Per-device runtime probe cache
		// ================================

		struct FArdaDeviceRuntimeProbeCache
		{
			std::mutex mMutex;
			uint64_t mInstanceId = 0;
			uint64_t mEpoch = 0;
			eastl::unordered_map<eastl::string, TArdaRHIResult<FArdaComputeRuntimeSupport>> mEntries;
		};

		std::atomic<uint64_t>& GetNextRuntimeRegistryInstanceId() noexcept
		{
			static std::atomic<uint64_t> Counter{1};
			return Counter;
		}

		bool IsBackendAcceptedByRuntime(const FArdaComputeRuntimeDesc& Desc, const char* BackendName) noexcept
		{
			if (Desc.mGraphicsApis.empty())
			{
				return true;
			}
			const char* EffectiveName = BackendName ? BackendName : "";
			for (const auto& Api : Desc.mGraphicsApis)
			{
				if (Api == "*" || Api == EffectiveName)
				{
					return true;
				}
			}
			return false;
		}

		// ================================
		// Feature contributor connecting Process Runtime Registry -> ArdaBackend
		// ================================

		class FArdaRuntimeRegistryFeatureContributor final : public IArdaRHIDeviceFeatureContributor
		{
		public:
			explicit FArdaRuntimeRegistryFeatureContributor(FArdaComputeRuntimeRegistry& Registry) noexcept
			    : mRegistry(Registry)
			{
			}

			uint64_t GetEpoch() const noexcept override
			{
				return mRegistry.GetMutationEpoch();
			}

			void PopulateDeviceFeatures(const IArdaRHIDevice& Device,
			    FArdaBackendFeatureList& OutFeatures) const override
			{
				mRegistry.PopulateDeviceFeatures(Device, OutFeatures);
			}

			void OnDeviceInitialized(const FArdaRHIDeviceRef& Device) const override
			{
				if (Device)
				{
					mRegistry.ProbeDeviceRuntimes(*Device);
				}
			}

		private:
			FArdaComputeRuntimeRegistry& mRegistry;
		};
	}

	// ================================
	// IArdaComputeRuntimeExtension default implementations
	// ================================

	FArdaRHIStatus IArdaComputeRuntimeExtension::RecordBatch(IArdaRHICommandList& Commands,
	    const eastl::vector<FArdaComputeWorkRef>& Work) const
	{
		for (const auto& Item : Work)
		{
			if (!Item)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Batch contains a null compute work item.");
			}
			if (const auto Status = Item->Record(Commands); !Status)
			{
				return Status;
			}
		}
		return {};
	}

	FArdaRHIStatus IArdaComputeRuntimeExtension::PrepareDefaultGraphicsToNative(
	    const FArdaComputeConversionContext& Context,
	    FArdaComputeConversion& Conversion) const
	{
		return PrepareArdaComputeDirectResources(Context, Conversion);
	}

	FArdaRHIStatus IArdaComputeRuntimeExtension::PrepareDefaultNativeToGraphics(
	    const FArdaComputeConversionContext&,
	    FArdaComputeConversion&) const
	{
		return {};
	}

	// ================================
	// FArdaComputeRuntimeRegistry implementation
	// ================================

	struct FArdaComputeRuntimeRegistry::FArdaLoadedRuntimeExtension
	{
		eastl::string mExtensionId;
		eastl::string mVersion;
		std::filesystem::path mLibraryPath;
		eastl::shared_ptr<const void> mLibraryLifetime;
		eastl::shared_ptr<FArdaRuntimeExtensionOwnerState> mOwnerState;
		eastl::vector<eastl::string> mRuntimeIds;
		void (*mShutdown)(const FArdaComputeRuntimeHostApiV1*, void*) = nullptr;
	};

	FArdaComputeRuntimeRegistry::FArdaComputeRuntimeRegistry()
	    : mInstanceId(GetNextRuntimeRegistryInstanceId().fetch_add(1, std::memory_order_relaxed))
	{
	}

	FArdaComputeRuntimeRegistry::~FArdaComputeRuntimeRegistry()
	{
		eastl::vector<eastl::string> LoadedIds = GetLoadedExtensionIds();
		for (const auto& ExtId : LoadedIds)
		{
			(void)UnloadRuntimeExtension(ExtId.c_str());
		}
	}

	namespace
	{
		FArdaRHIStatus ValidateRuntimeDesc(const FArdaComputeRuntimeDesc& Desc)
		{
			if (Desc.mRuntimeId.empty())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Runtime ID must not be empty.");
			}
			for (size_t I = 0; I < Desc.mResourceCategories.size(); ++I)
			{
				if (Desc.mResourceCategories[I].mName.empty())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Runtime resource category name must not be empty.");
				}
				for (size_t J = I + 1; J < Desc.mResourceCategories.size(); ++J)
				{
					if (Desc.mResourceCategories[I].mName == Desc.mResourceCategories[J].mName)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "Duplicate resource category name in runtime descriptor.");
					}
				}
			}
			return {};
		}

		TArdaRHIResult<FArdaComputeRuntimeDesc> ConvertAbiRuntimeDesc(const FArdaComputeRuntimeDescV1& Abi)
		{
			if (!Abi.mRuntimeId || !*Abi.mRuntimeId)
			{
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "C-ABI runtime ID is missing.")};
			}
			if (!Abi.mProbeDevice || !Abi.mQueryHandoff || !Abi.mLoadKernel || !Abi.mCheckSupport ||
			    !Abi.mPrepareWork || !Abi.mRecordWork)
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				        "C-ABI runtime descriptor is missing one or more required callbacks.")};
			}

			FArdaComputeRuntimeDesc Desc;
			Desc.mRuntimeId = Abi.mRuntimeId;
			if (Abi.mDisplayName)
			{
				Desc.mDisplayName = Abi.mDisplayName;
			}
			if (Abi.mDescription)
			{
				Desc.mDescription = Abi.mDescription;
			}
			if (Abi.mGraphicsApis && Abi.mGraphicsApiCount > 0)
			{
				for (uint32_t I = 0; I < Abi.mGraphicsApiCount; ++I)
				{
					if (Abi.mGraphicsApis[I] && *Abi.mGraphicsApis[I])
					{
						Desc.mGraphicsApis.push_back(Abi.mGraphicsApis[I]);
					}
				}
			}
			else
			{
				Desc.mGraphicsApis.push_back("*");
			}
			if (Abi.mKernelFormats && Abi.mKernelFormatCount > 0)
			{
				for (uint32_t I = 0; I < Abi.mKernelFormatCount; ++I)
				{
					if (Abi.mKernelFormats[I] && *Abi.mKernelFormats[I])
					{
						Desc.mKernelFormats.push_back(Abi.mKernelFormats[I]);
					}
				}
			}
			if (Abi.mResourceCategories && Abi.mResourceCategoryCount > 0)
			{
				for (uint32_t I = 0; I < Abi.mResourceCategoryCount; ++I)
				{
					if (!Abi.mResourceCategories[I].mName || !*Abi.mResourceCategories[I].mName)
					{
						return {{},
						    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						        "C-ABI runtime resource category name is empty.")};
					}
					Desc.mResourceCategories.push_back(
					    {Abi.mResourceCategories[I].mName, ToRhiResourceType(Abi.mResourceCategories[I].mKind)});
				}
			}
			if (const auto Status = ValidateRuntimeDesc(Desc); !Status)
			{
				return {{}, Status};
			}
			return {eastl::move(Desc), {}};
		}
	}

	TArdaRHIResult<eastl::string> FArdaComputeRuntimeRegistry::LoadRuntimeExtension(
	    const std::filesystem::path& LibraryPath)
	{
		auto Library = FArdaComputeDynamicLibrary::Load(LibraryPath);
		if (!Library)
		{
			return {{}, Library.mStatus};
		}

		auto* Entry = reinterpret_cast<FArdaGetComputeRuntimeExtensionV1Fn>(
		    Library.mValue->GetSymbol(ArdaComputeRuntimeExtensionExportName));
		if (!Entry)
		{
			eastl::string Message = "Library does not export '";
			Message += ArdaComputeRuntimeExtensionExportName;
			Message += "'.";
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
		}

		const FArdaComputeRuntimeExtensionDescriptorV1* Descriptor = Entry();
		if (!Descriptor)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "Runtime extension entry point returned null descriptor.")};
		}
		if (Descriptor->mAbiVersion != ArdaComputeRuntimeExtensionAbiVersion ||
		    Descriptor->mStructSize < sizeof(FArdaComputeRuntimeExtensionDescriptorV1))
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			        "Runtime extension ABI version or descriptor size mismatch.")};
		}
		if (!Descriptor->mExtensionId || !*Descriptor->mExtensionId)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Runtime extension ID must not be empty.")};
		}
		if (!Descriptor->mRuntimes || Descriptor->mRuntimeCount == 0)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "Runtime extension must export at least one runtime backend.")};
		}

		eastl::vector<eastl::pair<eastl::string, eastl::shared_ptr<const IArdaComputeRuntimeExtension>>> BuiltRuntimes;
		BuiltRuntimes.reserve(Descriptor->mRuntimeCount);
		for (uint32_t I = 0; I < Descriptor->mRuntimeCount; ++I)
		{
			auto Converted = ConvertAbiRuntimeDesc(Descriptor->mRuntimes[I]);
			if (!Converted)
			{
				return {{}, Converted.mStatus};
			}
			for (const auto& Prior : BuiltRuntimes)
			{
				if (Prior.first == Converted.mValue.mRuntimeId)
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "Duplicate runtime ID exported within the same Runtime Extension.")};
				}
			}
			eastl::string RuntimeId = Converted.mValue.mRuntimeId;
			auto Adapted = eastl::make_shared<FArdaDynamicComputeRuntime>(
			    eastl::move(Converted.mValue), Descriptor->mRuntimes[I], Library.mValue);
			BuiltRuntimes.push_back({eastl::move(RuntimeId), eastl::move(Adapted)});
		}

		const eastl::string ExtensionId = Descriptor->mExtensionId;
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			if (mExtensions.find(ExtensionId) != mExtensions.end())
			{
				eastl::string Message = "Runtime extension '";
				Message += ExtensionId;
				Message += "' is already loaded.";
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
			}
			for (const auto& EntryPair : BuiltRuntimes)
			{
				if (mRuntimes.find(EntryPair.first) != mRuntimes.end())
				{
					eastl::string Message = "Compute runtime '";
					Message += EntryPair.first;
					Message += "' is already registered.";
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
				}
			}
		}

		auto OwnerState = eastl::make_shared<FArdaRuntimeExtensionOwnerState>();
		OwnerState->mLibraryLifetime = Library.mValue;

		if (Descriptor->mInitialize)
		{
			char ErrorBuf[512]{};
			const auto InitStatus = Descriptor->mInitialize(
			    &GetArdaRuntimeHostApiV1(), OwnerState.get(), ErrorBuf, sizeof(ErrorBuf));
			if (InitStatus != EArdaComputeExtStatus::Ok)
			{
				// Clean up any partial pipeline extension registrations.
				eastl::vector<FArdaOwnedPipelineExtensionKey> Leftovers;
				{
					std::lock_guard<std::mutex> OwnerLock(OwnerState->mMutex);
					Leftovers.swap(OwnerState->mPipelineExtensions);
				}
				for (const auto& Key : Leftovers)
				{
					ReleaseSharedPipelineExtension(Key.mBackendName.c_str(), Key.mExtensionId.c_str());
				}
				return {{}, MakeArdaExtStatus(InitStatus, ErrorBuf, "Runtime extension mInitialize failed.")};
			}
		}

		auto Loaded = eastl::make_shared<FArdaLoadedRuntimeExtension>();
		Loaded->mExtensionId = ExtensionId;
		Loaded->mVersion = Descriptor->mExtensionVersion ? Descriptor->mExtensionVersion : "";
		Loaded->mLibraryPath = Library.mValue->GetPath();
		Loaded->mLibraryLifetime = Library.mValue;
		Loaded->mOwnerState = eastl::move(OwnerState);
		Loaded->mShutdown = Descriptor->mShutdown;

		{
			std::unique_lock<std::shared_mutex> WriteLock(mMutex);
			if (mExtensions.find(ExtensionId) != mExtensions.end())
			{
				WriteLock.unlock();
				if (Loaded->mShutdown)
				{
					Loaded->mShutdown(&GetArdaRuntimeHostApiV1(), Loaded->mOwnerState.get());
				}
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				        "Runtime extension was concurrently loaded.")};
			}
			for (const auto& EntryPair : BuiltRuntimes)
			{
				if (mRuntimes.find(EntryPair.first) != mRuntimes.end())
				{
					WriteLock.unlock();
					if (Loaded->mShutdown)
					{
						Loaded->mShutdown(&GetArdaRuntimeHostApiV1(), Loaded->mOwnerState.get());
					}
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "Compute runtime ID conflict during concurrent load.")};
				}
			}
			for (auto& EntryPair : BuiltRuntimes)
			{
				Loaded->mRuntimeIds.push_back(EntryPair.first);
				mRuntimes.emplace(EntryPair.first, FArdaRegisteredRuntime{eastl::move(EntryPair.second), ExtensionId});
			}
			mExtensions.emplace(ExtensionId, eastl::move(Loaded));
			mEpoch.fetch_add(1, std::memory_order_acq_rel);
		}

		return {ExtensionId, {}};
	}

	TArdaRHIResult<eastl::vector<eastl::string>> FArdaComputeRuntimeRegistry::LoadRuntimeExtensionsFromDirectory(
	    const std::filesystem::path& Directory)
	{
		if (Directory.empty())
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Extension directory path is empty.")};
		}
		std::error_code Ec;
		if (!std::filesystem::exists(Directory, Ec) || !std::filesystem::is_directory(Directory, Ec))
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "Runtime extension directory does not exist.")};
		}

		eastl::vector<eastl::string> LoadedIds;
		const auto Libraries = EnumerateArdaSharedLibraries(Directory);
		for (const auto& Path : Libraries)
		{
			auto Loaded = LoadRuntimeExtension(Path);
			if (Loaded)
			{
				LoadedIds.push_back(eastl::move(Loaded.mValue));
			}
		}
		return {eastl::move(LoadedIds), {}};
	}

	FArdaRHIStatus FArdaComputeRuntimeRegistry::RegisterRuntimeExtension(
	    const FArdaComputeRuntimeExtensionDescriptorV1* Descriptor)
	{
		if (!Descriptor)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Runtime extension descriptor must not be null.");
		}
		if (Descriptor->mAbiVersion != ArdaComputeRuntimeExtensionAbiVersion ||
		    Descriptor->mStructSize < sizeof(FArdaComputeRuntimeExtensionDescriptorV1))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "Runtime extension ABI version or descriptor size mismatch.");
		}
		if (!Descriptor->mExtensionId || !*Descriptor->mExtensionId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Runtime extension ID must not be empty.");
		}
		if (!Descriptor->mRuntimes || Descriptor->mRuntimeCount == 0)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Runtime extension must export at least one runtime backend.");
		}

		eastl::vector<eastl::pair<eastl::string, eastl::shared_ptr<const IArdaComputeRuntimeExtension>>> BuiltRuntimes;
		BuiltRuntimes.reserve(Descriptor->mRuntimeCount);
		for (uint32_t I = 0; I < Descriptor->mRuntimeCount; ++I)
		{
			auto Converted = ConvertAbiRuntimeDesc(Descriptor->mRuntimes[I]);
			if (!Converted)
			{
				return Converted.mStatus;
			}
			for (const auto& Prior : BuiltRuntimes)
			{
				if (Prior.first == Converted.mValue.mRuntimeId)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Duplicate runtime ID exported within the same Runtime Extension.");
				}
			}
			eastl::string RuntimeId = Converted.mValue.mRuntimeId;
			auto Adapted = eastl::make_shared<FArdaDynamicComputeRuntime>(
			    eastl::move(Converted.mValue), Descriptor->mRuntimes[I], eastl::shared_ptr<const void>{});
			BuiltRuntimes.push_back({eastl::move(RuntimeId), eastl::move(Adapted)});
		}

		const eastl::string ExtensionId = Descriptor->mExtensionId;
		auto OwnerState = eastl::make_shared<FArdaRuntimeExtensionOwnerState>();

		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			if (mExtensions.find(ExtensionId) != mExtensions.end())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Runtime extension ID is already registered.");
			}
			for (const auto& EntryPair : BuiltRuntimes)
			{
				if (mRuntimes.find(EntryPair.first) != mRuntimes.end())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Compute runtime ID is already registered.");
				}
			}
		}

		if (Descriptor->mInitialize)
		{
			char ErrorBuf[512]{};
			const auto InitStatus = Descriptor->mInitialize(
			    &GetArdaRuntimeHostApiV1(), OwnerState.get(), ErrorBuf, sizeof(ErrorBuf));
			if (InitStatus != EArdaComputeExtStatus::Ok)
			{
				eastl::vector<FArdaOwnedPipelineExtensionKey> Leftovers;
				{
					std::lock_guard<std::mutex> OwnerLock(OwnerState->mMutex);
					Leftovers.swap(OwnerState->mPipelineExtensions);
				}
				for (const auto& Key : Leftovers)
				{
					ReleaseSharedPipelineExtension(Key.mBackendName.c_str(), Key.mExtensionId.c_str());
				}
				return MakeArdaExtStatus(InitStatus, ErrorBuf, "Runtime extension mInitialize failed.");
			}
		}

		auto Loaded = eastl::make_shared<FArdaLoadedRuntimeExtension>();
		Loaded->mExtensionId = ExtensionId;
		Loaded->mVersion = Descriptor->mExtensionVersion ? Descriptor->mExtensionVersion : "";
		Loaded->mOwnerState = eastl::move(OwnerState);
		Loaded->mShutdown = Descriptor->mShutdown;

		{
			std::unique_lock<std::shared_mutex> WriteLock(mMutex);
			if (mExtensions.find(ExtensionId) != mExtensions.end())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Runtime extension ID is already registered.");
			}
			for (const auto& EntryPair : BuiltRuntimes)
			{
				if (mRuntimes.find(EntryPair.first) != mRuntimes.end())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Compute runtime ID is already registered.");
				}
			}
			for (auto& EntryPair : BuiltRuntimes)
			{
				Loaded->mRuntimeIds.push_back(EntryPair.first);
				mRuntimes.emplace(EntryPair.first, FArdaRegisteredRuntime{eastl::move(EntryPair.second), ExtensionId});
			}
			mExtensions.emplace(ExtensionId, eastl::move(Loaded));
			mEpoch.fetch_add(1, std::memory_order_acq_rel);
		}
		return {};
	}

	FArdaRHIStatus FArdaComputeRuntimeRegistry::RegisterRuntime(
	    eastl::shared_ptr<const IArdaComputeRuntimeExtension> Runtime)
	{
		if (!Runtime)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Runtime extension must not be null.");
		}
		const auto& Desc = Runtime->GetDesc();
		if (const auto Status = ValidateRuntimeDesc(Desc); !Status)
		{
			return Status;
		}
		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		if (mRuntimes.find(Desc.mRuntimeId) != mRuntimes.end())
		{
			eastl::string Message = "Compute runtime '";
			Message += Desc.mRuntimeId;
			Message += "' is already registered.";
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str());
		}
		mRuntimes.emplace(Desc.mRuntimeId, FArdaRegisteredRuntime{eastl::move(Runtime), {}});
		mEpoch.fetch_add(1, std::memory_order_acq_rel);
		return {};
	}

	FArdaRHIStatus FArdaComputeRuntimeRegistry::UnloadRuntimeExtension(const char* ExtensionId)
	{
		if (!ExtensionId || !*ExtensionId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Runtime extension ID must not be empty.");
		}

		eastl::shared_ptr<FArdaLoadedRuntimeExtension> Removed;
		{
			std::unique_lock<std::shared_mutex> WriteLock(mMutex);
			const auto Found = mExtensions.find(eastl::string(ExtensionId));
			if (Found == mExtensions.end())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Runtime extension is not loaded.");
			}
			Removed = eastl::move(Found->second);
			mExtensions.erase(Found);
			for (const auto& RuntimeId : Removed->mRuntimeIds)
			{
				mRuntimes.erase(RuntimeId);
			}
			mEpoch.fetch_add(1, std::memory_order_acq_rel);
		}

		if (Removed->mShutdown)
		{
			Removed->mShutdown(&GetArdaRuntimeHostApiV1(), Removed->mOwnerState.get());
		}

		if (Removed->mOwnerState)
		{
			eastl::vector<FArdaOwnedPipelineExtensionKey> Leftovers;
			{
				std::lock_guard<std::mutex> OwnerLock(Removed->mOwnerState->mMutex);
				Leftovers.swap(Removed->mOwnerState->mPipelineExtensions);
			}
			for (const auto& Key : Leftovers)
			{
				ReleaseSharedPipelineExtension(Key.mBackendName.c_str(), Key.mExtensionId.c_str());
			}
		}

		return {};
	}

	FArdaRHIStatus FArdaComputeRuntimeRegistry::UnregisterRuntime(const char* RuntimeId)
	{
		if (!RuntimeId || !*RuntimeId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Runtime ID must not be empty.");
		}
		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		const auto Found = mRuntimes.find(eastl::string(RuntimeId));
		if (Found == mRuntimes.end())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Compute runtime is not registered.");
		}
		if (!Found->second.mExtensionId.empty())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Runtime belongs to a loaded extension; unload the extension via UnloadRuntimeExtension.");
		}
		mRuntimes.erase(Found);
		mEpoch.fetch_add(1, std::memory_order_acq_rel);
		return {};
	}

	eastl::shared_ptr<const IArdaComputeRuntimeExtension> FArdaComputeRuntimeRegistry::FindRuntime(
	    const char* RuntimeId) const
	{
		if (!RuntimeId || !*RuntimeId)
		{
			return {};
		}
		std::shared_lock<std::shared_mutex> ReadLock(mMutex);
		const auto Found = mRuntimes.find(eastl::string(RuntimeId));
		return Found == mRuntimes.end() ? eastl::shared_ptr<const IArdaComputeRuntimeExtension>{} : Found->second.mRuntime;
	}

	eastl::vector<eastl::string> FArdaComputeRuntimeRegistry::GetRuntimeIds() const
	{
		eastl::vector<eastl::string> Result;
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			Result.reserve(mRuntimes.size());
			for (const auto& Pair : mRuntimes)
			{
				Result.push_back(Pair.first);
			}
		}
		eastl::sort(Result.begin(), Result.end());
		return Result;
	}

	eastl::vector<eastl::string> FArdaComputeRuntimeRegistry::GetLoadedExtensionIds() const
	{
		eastl::vector<eastl::string> Result;
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			Result.reserve(mExtensions.size());
			for (const auto& Pair : mExtensions)
			{
				Result.push_back(Pair.first);
			}
		}
		eastl::sort(Result.begin(), Result.end());
		return Result;
	}

	eastl::string FArdaComputeRuntimeRegistry::GetRuntimeExtensionId(const char* RuntimeId) const
	{
		if (!RuntimeId || !*RuntimeId)
		{
			return {};
		}
		std::shared_lock<std::shared_mutex> ReadLock(mMutex);
		const auto Found = mRuntimes.find(eastl::string(RuntimeId));
		return Found == mRuntimes.end() ? eastl::string{} : Found->second.mExtensionId;
	}

	TArdaRHIResult<FArdaComputeResourceCategoryDesc> FArdaComputeRuntimeRegistry::FindResourceCategory(
	    const char* RuntimeId,
	    const char* CategoryName) const
	{
		if (!RuntimeId || !*RuntimeId || !CategoryName || !*CategoryName)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Runtime ID and category name are required.")};
		}
		const auto Runtime = FindRuntime(RuntimeId);
		if (!Runtime)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Compute runtime is not registered.")};
		}
		for (const auto& Category : Runtime->GetDesc().mResourceCategories)
		{
			if (Category.mName == CategoryName)
			{
				return {Category, {}};
			}
		}
		return {{},
		    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
		        "Resource category is not advertised by this runtime.")};
	}

	TArdaRHIResult<FArdaComputeRuntimeSupport> FArdaComputeRuntimeRegistry::QueryRuntimeSupport(
	    const char* RuntimeId,
	    const IArdaRHIDevice& Device) const
	{
		if (!RuntimeId || !*RuntimeId)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Runtime ID must not be empty.")};
		}
		const auto Runtime = FindRuntime(RuntimeId);
		if (!Runtime)
		{
			eastl::string Message = "Compute runtime '";
			Message += RuntimeId;
			Message += "' is not loaded.";
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Message.c_str())};
		}
		if (!IsBackendAcceptedByRuntime(Runtime->GetDesc(), Device.GetBackendName()))
		{
			eastl::string Message = "Compute runtime '";
			Message += RuntimeId;
			Message += "' does not target graphics backend '";
			Message += Device.GetBackendName();
			Message += "'.";
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Message.c_str())};
		}

		const uint64_t CurrentEpoch = GetMutationEpoch();
		const void* CacheKey = static_cast<const void*>(this);
		auto Cache = eastl::static_pointer_cast<FArdaDeviceRuntimeProbeCache>(Device.GetDeviceAttachment(CacheKey));
		if (!Cache)
		{
			Cache = eastl::make_shared<FArdaDeviceRuntimeProbeCache>();
			Device.SetDeviceAttachment(CacheKey, Cache);
		}

		const eastl::string Key(RuntimeId);
		{
			std::lock_guard<std::mutex> CacheLock(Cache->mMutex);
			if (Cache->mInstanceId != mInstanceId || Cache->mEpoch != CurrentEpoch)
			{
				Cache->mEntries.clear();
				Cache->mInstanceId = mInstanceId;
				Cache->mEpoch = CurrentEpoch;
			}
			const auto Found = Cache->mEntries.find(Key);
			if (Found != Cache->mEntries.end())
			{
				return Found->second;
			}
		}

		auto Probed = Runtime->ProbeDevice(Device);
		{
			std::lock_guard<std::mutex> CacheLock(Cache->mMutex);
			if (Cache->mInstanceId != mInstanceId || Cache->mEpoch != CurrentEpoch)
			{
				Cache->mEntries.clear();
				Cache->mInstanceId = mInstanceId;
				Cache->mEpoch = CurrentEpoch;
			}
			const auto [It, Inserted] = Cache->mEntries.emplace(Key, Probed);
			if (!Inserted)
			{
				return It->second;
			}
		}
		return Probed;
	}

	TArdaRHIResult<FArdaComputeRuntimeSupport> FArdaComputeRuntimeRegistry::QueryRuntimeSupport(
	    const char* RuntimeId,
	    const FArdaRHIDeviceRef& Device) const
	{
		if (!Device)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Device must not be null.")};
		}
		return QueryRuntimeSupport(RuntimeId, *Device);
	}

	void FArdaComputeRuntimeRegistry::ProbeDeviceRuntimes(const IArdaRHIDevice& Device) const
	{
		const auto RuntimeIds = GetRuntimeIds();
		for (const auto& RuntimeId : RuntimeIds)
		{
			(void)QueryRuntimeSupport(RuntimeId.c_str(), Device);
		}
	}

	void FArdaComputeRuntimeRegistry::AddSearchDirectory(const std::filesystem::path& Directory)
	{
		if (Directory.empty())
		{
			return;
		}
		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		for (const auto& Existing : mSearchDirectories)
		{
			if (Existing == Directory)
			{
				return;
			}
		}
		mSearchDirectories.push_back(Directory);
	}

	void FArdaComputeRuntimeRegistry::DiscoverExtensions()
	{
		eastl::vector<std::filesystem::path> Directories;
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			Directories = mSearchDirectories;
		}
		for (const auto& Dir : Directories)
		{
			const auto Libraries = EnumerateArdaSharedLibraries(Dir);
			for (const auto& Path : Libraries)
			{
				(void)LoadRuntimeExtension(Path);
			}
		}
	}

	uint64_t FArdaComputeRuntimeRegistry::GetMutationEpoch() const noexcept
	{
		return mEpoch.load(std::memory_order_acquire);
	}

	void FArdaComputeRuntimeRegistry::PopulateDeviceFeatures(const IArdaRHIDevice& Device,
	    FArdaBackendFeatureList& OutFeatures) const
	{
		const auto RuntimeIds = GetRuntimeIds();
		for (const auto& RuntimeId : RuntimeIds)
		{
			const auto Support = QueryRuntimeSupport(RuntimeId.c_str(), Device);
			if (!Support)
			{
				continue;
			}
			for (const auto& Entry : Support.mValue.mFeatures.GetEntries())
			{
				OutFeatures.Add(Entry.first, Entry.second);
			}
		}
	}

	FArdaComputeRuntimeRegistry& GetArdaComputeRuntimeRegistry()
	{
		static FArdaComputeRuntimeRegistry& Instance = []() -> FArdaComputeRuntimeRegistry&
		{
			// Intentionally immortal for process lifetime so dynamic compute extension DLLs never
			// race other static registries during atexit teardown.
			auto* Registry = new FArdaComputeRuntimeRegistry();
			auto Contributor = eastl::make_shared<FArdaRuntimeRegistryFeatureContributor>(*Registry);
			(void)RegisterArdaRHIDeviceFeatureContributor(eastl::move(Contributor));

			const auto ExeDir = GetArdaExecutableDirectory();
			if (!ExeDir.empty())
			{
				Registry->AddSearchDirectory(ExeDir / "ComputeExtensions" / "Runtimes");
			}
			for (const auto& EnvDir : GetArdaExtensionEnvDirectories("ARDA_RUNTIME_EXTENSION_DIR"))
			{
				Registry->AddSearchDirectory(EnvDir);
			}
			Registry->DiscoverExtensions();
			return *Registry;
		}();
		return Instance;
	}
}

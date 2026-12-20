#include "NativeCompute/ArdaComputePch.h"
#include "NativeCompute/ArdaComputeStaging.h"

#include "RHI/Pipelines/ArdaRHIComputePipeline.h"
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
		bool IsPowerOfTwo(size_t Value) noexcept
		{
			return Value != 0 && (Value & (Value - 1)) == 0;
		}

		struct FArdaPlanLifetimeHolder
		{
			eastl::shared_ptr<const FArdaComputeKernelDesc> mKernelDesc;
			eastl::shared_ptr<const IArdaComputePreparedKernel> mPreparedKernel;
			eastl::shared_ptr<IArdaComputeRuntimeDeviceContext> mDeviceContext;
		};

		EArdaComputeExtResourceKind ToExtResourceKind(EArdaRHIResourceType Type) noexcept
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

		EArdaRHIBindingType ResolveShaderBindingType(const FArdaComputeResourceSlot& Slot,
		    const FArdaComputeKernelShaderFallbackDesc& Fallback,
		    size_t SlotIndex) noexcept
		{
			if (SlotIndex < Fallback.mBindingKinds.size())
			{
				switch (Fallback.mBindingKinds[SlotIndex])
				{
				case EArdaComputeKernelShaderBindingKind::RawBufferSRV:
					return EArdaRHIBindingType::RawBufferSRV;
				case EArdaComputeKernelShaderBindingKind::RawBufferUAV:
					return EArdaRHIBindingType::RawBufferUAV;
				case EArdaComputeKernelShaderBindingKind::TextureSRV:
					return EArdaRHIBindingType::TextureSRV;
				case EArdaComputeKernelShaderBindingKind::TextureUAV:
					return EArdaRHIBindingType::TextureUAV;
				case EArdaComputeKernelShaderBindingKind::StructuredBufferSRV:
					return EArdaRHIBindingType::StructuredBufferSRV;
				case EArdaComputeKernelShaderBindingKind::StructuredBufferUAV:
					return EArdaRHIBindingType::StructuredBufferUAV;
				}
			}
			if (Slot.mType == EArdaRHIResourceType::Texture)
			{
				return Slot.mAccess == EArdaComputeAccess::Read ? EArdaRHIBindingType::TextureSRV
				                                                : EArdaRHIBindingType::TextureUAV;
			}
			return Slot.mAccess == EArdaComputeAccess::Read ? EArdaRHIBindingType::RawBufferSRV
			                                                : EArdaRHIBindingType::RawBufferUAV;
		}

		TArdaRHIResult<EArdaComputePreference> ResolveEffectivePreference(EArdaComputePreference OperandPref,
		    EArdaComputePreference ContextPref)
		{
			if ((OperandPref == EArdaComputePreference::NativeOnly &&
			        ContextPref == EArdaComputePreference::ShaderOnly) ||
			    (OperandPref == EArdaComputePreference::ShaderOnly &&
			        ContextPref == EArdaComputePreference::NativeOnly))
			{
				return {EArdaComputePreference::PreferNative,
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "Conflicting native-only and shader-only execution preferences.")};
			}
			if (ContextPref == EArdaComputePreference::NativeOnly || OperandPref == EArdaComputePreference::NativeOnly)
			{
				return {EArdaComputePreference::NativeOnly, {}};
			}
			if (ContextPref == EArdaComputePreference::ShaderOnly || OperandPref == EArdaComputePreference::ShaderOnly)
			{
				return {EArdaComputePreference::ShaderOnly, {}};
			}
			if (ContextPref == EArdaComputePreference::PreferShader ||
			    OperandPref == EArdaComputePreference::PreferShader)
			{
				return {EArdaComputePreference::PreferShader, {}};
			}
			return {EArdaComputePreference::PreferNative, {}};
		}

		bool FormatMatchesDevice(const eastl::string& Filter, const char* DeviceFormat) noexcept
		{
			if (Filter.empty() || Filter == "*")
			{
				return true;
			}
			return DeviceFormat && Filter == DeviceFormat;
		}

		bool RuntimeAcceptsKernelFormat(const FArdaComputeRuntimeDesc& RuntimeDesc,
		    const eastl::string& Format) noexcept
		{
			if (RuntimeDesc.mKernelFormats.empty())
			{
				return true;
			}
			for (const auto& Accepted : RuntimeDesc.mKernelFormats)
			{
				if (Accepted == "*" || Accepted == Format)
				{
					return true;
				}
			}
			return false;
		}

		bool KernelSupportsRuntime(const FArdaComputeKernelDesc& Kernel, const eastl::string& RuntimeId) noexcept
		{
			if (!Kernel.mSupportedRuntimeIds.empty())
			{
				for (const auto& Supported : Kernel.mSupportedRuntimeIds)
				{
					if (Supported == "*" || Supported == RuntimeId)
					{
						return true;
					}
				}
				return false;
			}
			for (const auto& Bin : Kernel.mBinaries)
			{
				if (Bin.mRuntimeId == "*" || Bin.mRuntimeId == RuntimeId)
				{
					return true;
				}
			}
			return false;
		}

		eastl::vector<FArdaComputeKernelResourceInfoV1> BuildKernelResourceInfos(
		    const eastl::vector<FArdaComputeResourceSlot>& Slots,
		    const FArdaComputeInvocation& Invocation)
		{
			eastl::vector<FArdaComputeKernelResourceInfoV1> Infos;
			Infos.reserve(Invocation.mResources.size());
			for (size_t I = 0; I < Invocation.mResources.size(); ++I)
			{
				FArdaComputeKernelResourceInfoV1 Info;
				const auto& View = Invocation.mResources[I];
				if (I < Slots.size())
				{
					Info.mKind = ToExtResourceKind(Slots[I].mType);
				}
				if (View.mResource)
				{
					if (const auto* Buffer = View.mResource->AsBuffer())
					{
						const auto Range = View.mBufferRange.Resolve(Buffer->GetDesc());
						Info.mKind = EArdaComputeExtResourceKind::Buffer;
						Info.mByteSize = Range.mByteSize;
					}
					else if (const auto* Texture = View.mResource->AsTexture())
					{
						const auto& Desc = Texture->GetDesc();
						Info.mKind = EArdaComputeExtResourceKind::Texture;
						Info.mWidth = GetArdaRHITextureMipExtent(Desc.mWidth, View.mMipLevel);
						Info.mHeight = GetArdaRHITextureMipExtent(Desc.mHeight, View.mMipLevel);
						Info.mDepth = Desc.mDimension == EArdaRHITextureDimension::Texture3D
						    ? GetArdaRHITextureMipExtent(Desc.mDepth, View.mMipLevel)
						    : 1u;
						Info.mMipLevel = View.mMipLevel;
						Info.mFormat = static_cast<uint32_t>(Desc.mFormat);
						Info.mArraySize = Desc.mArraySize;
					}
				}
				Infos.push_back(Info);
			}
			return Infos;
		}

		FArdaComputeKernelSelectInputV1 BuildKernelSelectInput(const FArdaComputeContext& Context,
		    const eastl::string& RuntimeId,
		    const FArdaComputeRuntimeSupport& Support,
		    const eastl::vector<FArdaComputeKernelResourceInfoV1>& ResourceInfos,
		    const FArdaComputeInvocation* Invocation,
		    bool bProbeOnly) noexcept
		{
			FArdaComputeKernelSelectInputV1 Input;
			if (Context.mDevice)
			{
				Input.mDevice.mBackendName = Context.mDevice->GetBackendName();
				Input.mDevice.mShaderBinaryFormat = Context.mDevice->GetShaderBinaryFormat();
			}
			Input.mDevice.mRuntimeId = RuntimeId.c_str();
			Input.mDevice.mComputeArch = Support.mComputeArch;
			Input.mDevice.mMaxThreadsPerBlock = Support.mMaxThreadsPerBlock;
			Input.mDevice.mMaxSharedMemoryBytes = Support.mMaxSharedMemoryBytes;
			Input.mDevice.mQueueType = static_cast<uint32_t>(Context.mQueue);
			Input.mResources = ResourceInfos.empty() ? nullptr : ResourceInfos.data();
			Input.mResourceCount = static_cast<uint32_t>(ResourceInfos.size());
			Input.mbProbeOnly = bProbeOnly ? 1u : 0u;
			if (Invocation)
			{
				Input.mParameters = Invocation->mParameters.empty() ? nullptr : Invocation->mParameters.data();
				Input.mParameterSize = Invocation->mParameters.size();
				for (int Axis = 0; Axis < 3; ++Axis)
				{
					Input.mDefaultLaunch.mGridSize[Axis] = Invocation->mLaunch.mGridSize[Axis];
					Input.mDefaultLaunch.mBlockSize[Axis] = Invocation->mLaunch.mBlockSize[Axis];
				}
				Input.mDefaultLaunch.mSharedMemoryBytes = Invocation->mLaunch.mSharedMemoryBytes;
			}
			return Input;
		}

		TArdaRHIResult<FArdaComputeKernelSelection> SelectKernelVariant(const FArdaComputeKernelDesc& Kernel,
		    const IArdaComputeRuntimeExtension& Runtime,
		    const FArdaComputeRuntimeSupport& Support,
		    const FArdaComputeKernelSelectInputV1& Input)
		{
			if (Kernel.mBinaries.empty())
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "Kernel does not provide any native binary variants.")};
			}

			const auto& RuntimeDesc = Runtime.GetDesc();
			if (Kernel.mSelectKernel)
			{
				FArdaComputeKernelSelectionV1 AbiSelection;
				AbiSelection.mLaunch = Input.mDefaultLaunch;
				const auto Status = Kernel.mSelectKernel(&Input, &AbiSelection);
				if (Status != EArdaComputeExtStatus::Ok)
				{
					const char* Msg = AbiSelection.mErrorMessage[0] != '\0' ? AbiSelection.mErrorMessage
					                                                        : "Kernel variant selector rejected invocation.";
					const auto Code = Status == EArdaComputeExtStatus::InvalidArgument ? EArdaRHIResult::InvalidArgument
					                                                                   : EArdaRHIResult::Unsupported;
					return {{}, FArdaRHIStatus::Error(Code, Msg)};
				}
				if (AbiSelection.mBinaryIndex >= Kernel.mBinaries.size())
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "Kernel variant selector returned an out-of-range binary index.")};
				}
				const auto& Chosen = Kernel.mBinaries[AbiSelection.mBinaryIndex];
				if ((Chosen.mRuntimeId != "*" && Chosen.mRuntimeId != RuntimeDesc.mRuntimeId) ||
				    !RuntimeAcceptsKernelFormat(RuntimeDesc, Chosen.mFormat))
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					        "Selected kernel binary is incompatible with the target runtime.")};
				}

				FArdaComputeKernelSelection Selection;
				Selection.mBinaryIndex = AbiSelection.mBinaryIndex;
				for (int Axis = 0; Axis < 3; ++Axis)
				{
					Selection.mLaunch.mGridSize[Axis] = AbiSelection.mLaunch.mGridSize[Axis];
					Selection.mLaunch.mBlockSize[Axis] = AbiSelection.mLaunch.mBlockSize[Axis];
				}
				Selection.mLaunch.mSharedMemoryBytes = AbiSelection.mLaunch.mSharedMemoryBytes;
				return {Selection, {}};
			}

			// Default automatic multi-arch / runtime binary selection (zero boilerplate for humans).
			uint32_t BestIndex = UINT32_MAX;
			int BestScore = -1;
			uint32_t BestArch = 0;
			for (uint32_t I = 0; I < static_cast<uint32_t>(Kernel.mBinaries.size()); ++I)
			{
				const auto& Bin = Kernel.mBinaries[I];
				if (Bin.mRuntimeId != "*" && Bin.mRuntimeId != RuntimeDesc.mRuntimeId)
				{
					continue;
				}
				if (!RuntimeAcceptsKernelFormat(RuntimeDesc, Bin.mFormat))
				{
					continue;
				}
				int Score = 0;
				if (Bin.mTargetArch == 0)
				{
					Score = 1;
				}
				else if (Support.mComputeArch != 0 && Bin.mTargetArch == Support.mComputeArch)
				{
					Score = 3;
				}
				else if (!Bin.mbExactArch && (Support.mComputeArch == 0 || Bin.mTargetArch <= Support.mComputeArch))
				{
					Score = 2;
				}
				else
				{
					continue;
				}
				if (Score > BestScore || (Score == BestScore && Bin.mTargetArch > BestArch))
				{
					BestScore = Score;
					BestArch = Bin.mTargetArch;
					BestIndex = I;
				}
			}

			if (BestIndex == UINT32_MAX)
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "No kernel binary variant is compatible with this runtime and device architecture.")};
			}

			FArdaComputeKernelSelection Selection;
			Selection.mBinaryIndex = BestIndex;
			for (int Axis = 0; Axis < 3; ++Axis)
			{
				Selection.mLaunch.mGridSize[Axis] = Input.mDefaultLaunch.mGridSize[Axis];
				Selection.mLaunch.mBlockSize[Axis] = Input.mDefaultLaunch.mBlockSize[Axis];
			}
			Selection.mLaunch.mSharedMemoryBytes = Input.mDefaultLaunch.mSharedMemoryBytes;
			return {Selection, {}};
		}

		FArdaRHIStatus ValidateOperandAgainstKernel(const FArdaComputeOperand& Operand,
		    const FArdaComputeKernelDesc& Kernel)
		{
			if (!Operand.mExpectedKernelSignature.empty() && Operand.mExpectedKernelSignature != Kernel.mSignature)
			{
				eastl::string Message = "Kernel '";
				Message += Kernel.mKernelId;
				Message += "' signature '";
				Message += Kernel.mSignature;
				Message += "' does not match operand expectation '";
				Message += Operand.mExpectedKernelSignature;
				Message += "'.";
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str());
			}
			if (!Kernel.mResources.empty())
			{
				if (Operand.mResources.size() != Kernel.mResources.size())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Operand resource slot count does not match its required kernel.");
				}
				for (size_t I = 0; I < Operand.mResources.size(); ++I)
				{
					if (Operand.mResources[I].mType != Kernel.mResources[I].mType ||
					    Operand.mResources[I].mAccess != Kernel.mResources[I].mAccess)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "Operand resource slot type or access conflicts with its required kernel.");
					}
					if (Kernel.mResources[I].mFormat != EArdaRHIFormat::Unknown &&
					    Operand.mResources[I].mFormat != EArdaRHIFormat::Unknown &&
					    Operand.mResources[I].mFormat != Kernel.mResources[I].mFormat)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "Operand texture format conflicts with its required kernel.");
					}
				}
			}
			if (Kernel.mLayout.mParameterSize != 0 && Operand.mParameterSize != Kernel.mLayout.mParameterSize)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Operand parameter size does not match its required kernel ABI.");
			}
			return {};
		}

		eastl::vector<EArdaRHIResourceState> ResolveRequiredStatesForOperand(const FArdaComputeOperand& Operand,
		    const IArdaComputeRuntimeExtension* Runtime)
		{
			const size_t Count = Operand.mResources.size();
			eastl::vector<EArdaRHIResourceState> States;
			States.reserve(Count);
			for (size_t I = 0; I < Count; ++I)
			{
				if (I < Operand.mGraphicsStates.size() && Operand.mGraphicsStates[I] != EArdaRHIResourceState::Unknown)
				{
					States.push_back(Operand.mGraphicsStates[I]);
				}
				else if (Runtime)
				{
					const auto& Slot = I < Operand.mNativeResources.size() ? Operand.mNativeResources[I]
					                                                       : Operand.mResources[I];
					States.push_back(Runtime->GetRequiredState(Slot));
				}
				else
				{
					States.push_back(Operand.mResources[I].mAccess == EArdaComputeAccess::Read
					        ? EArdaRHIResourceState::NonPixelShaderResource
					        : EArdaRHIResourceState::UnorderedAccess);
				}
			}
			return States;
		}

		TArdaRHIResult<FArdaComputeWorkRef> PrepareKernelShaderFallbackWork(const FArdaComputeOperand& Operand,
		    const FArdaComputeKernelDesc& Kernel,
		    const FArdaComputeKernelShaderFallbackDesc& Fallback,
		    const FArdaComputeContext& Context,
		    const FArdaComputeInvocation& Invocation)
		{
			auto* Device = Context.mDevice.Get();
			if (!Device)
			{
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Device must not be null.")};
			}

			// Determine group counts and push constants.
			uint32_t Groups[3] = {Invocation.mLaunch.mGridSize[0],
			    Invocation.mLaunch.mGridSize[1],
			    Invocation.mLaunch.mGridSize[2]};
			eastl::vector<uint8_t> PushConstants = Invocation.mParameters;

			if (Fallback.mSelectDispatch)
			{
				const auto ResourceInfos = BuildKernelResourceInfos(Operand.mResources, Invocation);
				const FArdaComputeRuntimeSupport EmptySupport;
				const auto Input = BuildKernelSelectInput(
				    Context, eastl::string{}, EmptySupport, ResourceInfos, &Invocation, false);
				FArdaComputeKernelShaderDispatchV1 Dispatch;
				Dispatch.mGroupCount[0] = Groups[0];
				Dispatch.mGroupCount[1] = Groups[1];
				Dispatch.mGroupCount[2] = Groups[2];
				const auto Status = Fallback.mSelectDispatch(&Input, &Dispatch);
				if (Status != EArdaComputeExtStatus::Ok)
				{
					const char* Msg = Dispatch.mErrorMessage[0] != '\0' ? Dispatch.mErrorMessage
					                                                    : "Shader fallback dispatch selector failed.";
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Msg)};
				}
				Groups[0] = Dispatch.mGroupCount[0];
				Groups[1] = Dispatch.mGroupCount[1];
				Groups[2] = Dispatch.mGroupCount[2];
				PushConstants.assign(Dispatch.mConstants, Dispatch.mConstants + Dispatch.mConstantSize);
			}

			FArdaRHIShaderDesc ShaderDesc;
			ShaderDesc.mStage = EArdaRHIShaderStage::Compute;
			ShaderDesc.mBytecode = Fallback.mBytecode.data();
			ShaderDesc.mBytecodeSize = Fallback.mBytecode.size();
			ShaderDesc.mEntryPoint = Fallback.mEntryPoint;
			ShaderDesc.mDebugName = Fallback.mFallbackId.empty() ? Kernel.mKernelId : Fallback.mFallbackId;
			auto Shader = Device->CreateShader(ShaderDesc);
			if (!Shader)
			{
				return {{}, Shader.mStatus};
			}

			FArdaRHIBindingLayoutDesc LayoutDesc;
			LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
			LayoutDesc.mRegisterSpace = Fallback.mRegisterSpace;
			LayoutDesc.mDebugName = ShaderDesc.mDebugName;

			FArdaRHIBindingSetDesc SetDesc;
			SetDesc.mDebugName = ShaderDesc.mDebugName;

			uint32_t NextSrvSlot = 0;
			uint32_t NextUavSlot = 0;

			struct FArdaFallbackTransition
			{
				FArdaRHIResourceRef mResource;
				uint32_t mMipLevel = 0;
				EArdaRHIResourceState mShaderState = EArdaRHIResourceState::UnorderedAccess;
				EArdaRHIResourceState mGraphicsState = EArdaRHIResourceState::UnorderedAccess;
			};
			eastl::vector<FArdaFallbackTransition> Transitions;
			Transitions.reserve(Operand.mResources.size());

			for (size_t I = 0; I < Operand.mResources.size(); ++I)
			{
				const auto& Slot = Operand.mResources[I];
				const auto& View = Invocation.mResources[I];
				if (!View.mResource)
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "Portable shader fallback requires RHI resource views for every slot.")};
				}

				const EArdaRHIBindingType BindingType = ResolveShaderBindingType(Slot, Fallback, I);
				const bool bIsSrv = (BindingType == EArdaRHIBindingType::RawBufferSRV ||
				    BindingType == EArdaRHIBindingType::StructuredBufferSRV ||
				    BindingType == EArdaRHIBindingType::TextureSRV);

				uint32_t RegisterSlot = 0;
				if (I < Fallback.mBindingSlots.size())
				{
					RegisterSlot = Fallback.mBindingSlots[I];
				}
				else
				{
					RegisterSlot = bIsSrv ? NextSrvSlot++ : NextUavSlot++;
				}

				FArdaRHIBindingItem Item;
				Item.mSlot = RegisterSlot;
				Item.mType = BindingType;
				Item.mResource = View.mResource;
				if (Slot.mType == EArdaRHIResourceType::Buffer)
				{
					Item.mView.mBufferRange = View.mBufferRange;
				}
				else if (Slot.mType == EArdaRHIResourceType::Texture)
				{
					Item.mView.mFormat = Slot.mFormat;
					Item.mView.mTextureRange = MakeArdaComputeMipRange(View.mMipLevel);
				}

				LayoutDesc.mItems.push_back({RegisterSlot, 1, BindingType});
				SetDesc.mItems.push_back(eastl::move(Item));

				Transitions.push_back({View.mResource,
				    View.mMipLevel,
				    bIsSrv ? EArdaRHIResourceState::NonPixelShaderResource : EArdaRHIResourceState::UnorderedAccess,
				    ResolveArdaComputeGraphicsState(Operand.mGraphicsStates, I)});
			}

			if (!PushConstants.empty())
			{
				LayoutDesc.mItems.push_back({Fallback.mPushConstantSlot,
				    static_cast<uint32_t>(PushConstants.size()),
				    EArdaRHIBindingType::PushConstants});
			}

			FArdaRHIComputePipelineDesc PipelineDesc;
			PipelineDesc.mComputeShader = Shader.mValue;
			PipelineDesc.mDebugName = ShaderDesc.mDebugName;

			FArdaRHIBindingLayoutRef LayoutRef;
			FArdaRHIBindingSetRef SetRef;
			if (!LayoutDesc.mItems.empty())
			{
				auto Layout = Device->CreateBindingLayout(LayoutDesc);
				if (!Layout)
				{
					return {{}, Layout.mStatus};
				}
				LayoutRef = eastl::move(Layout.mValue);
				PipelineDesc.mBindingLayouts.push_back(LayoutRef);
				if (!SetDesc.mItems.empty())
				{
					SetDesc.mLayout = LayoutRef;
					auto Set = Device->CreateBindingSet(SetDesc);
					if (!Set)
					{
						return {{}, Set.mStatus};
					}
					SetRef = eastl::move(Set.mValue);
				}
			}

			auto Pipeline = Device->CreateComputePipeline(PipelineDesc);
			if (!Pipeline)
			{
				return {{}, Pipeline.mStatus};
			}

			FArdaRHIComputeState State;
			State.mPipeline = eastl::move(Pipeline.mValue);
			if (SetRef)
			{
				State.mBindings.push_back(eastl::move(SetRef));
			}

			auto Work = MakeArdaComputeWork(
			    [State = eastl::move(State),
			        PushConstants = eastl::move(PushConstants),
			        Transitions = eastl::move(Transitions),
			        GX = Groups[0],
			        GY = Groups[1],
			        GZ = Groups[2]](IArdaRHICommandList& Commands) -> FArdaRHIStatus
			    {
				    for (const auto& Tr : Transitions)
				    {
					    if (const auto Status = TransitionArdaComputeResource(
					            Commands, Tr.mResource.Get(), Tr.mMipLevel, Tr.mShaderState);
					        !Status)
					    {
						    return Status;
					    }
				    }
				    if (!Transitions.empty())
				    {
					    Commands.CommitBarriers();
				    }
				    if (const auto Status = Commands.SetComputeState(State); !Status)
				    {
					    return Status;
				    }
				    if (!PushConstants.empty())
				    {
					    Commands.SetPushConstants(PushConstants.data(), PushConstants.size());
				    }
				    Commands.Dispatch(GX, GY, GZ);
				    for (const auto& Tr : Transitions)
				    {
					    if (const auto Status = TransitionArdaComputeResource(
					            Commands, Tr.mResource.Get(), Tr.mMipLevel, Tr.mGraphicsState);
					        !Status)
					    {
						    return Status;
					    }
				    }
				    if (!Transitions.empty())
				    {
					    Commands.CommitBarriers();
				    }
				    return {};
			    });
			return {eastl::move(Work), {}};
		}
	}

	// ================================
	// Operand helper
	// ================================

	void UseArdaComputeDirectResources(FArdaComputeOperand& Operand)
	{
		Operand.mbUseRuntimeDefaultConversions = false;
		Operand.mGraphicsToNative = &PrepareArdaComputeDirectResources;
		Operand.mNativeToGraphics = {};
	}

	// ================================
	// FArdaComputePlan implementation
	// ================================

	FArdaRHIStatus FArdaComputePlan::Record(IArdaRHICommandList& Commands) const
	{
		return Commands.RecordNativeCompute(*this);
	}

	FArdaRHIStatus FArdaComputePlan::RecordOn(IArdaRHICommandList& Commands) const
	{
		if (!mWork)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Compute plan has no prepared work.");
		}
		if (mContext.mDevice && Commands.GetDevice() != mContext.mDevice.Get())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "Compute plan was prepared for a different RHI device.");
		}
		if (Commands.GetQueueType() != mContext.mQueue)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Compute plan was prepared for a different command queue type.");
		}

		for (const auto& Step : mBeforeNative)
		{
			if (Step)
			{
				if (const auto Status = Step->Record(Commands); !Status)
				{
					return Status;
				}
			}
		}
		if (const auto Status = mWork->Record(Commands); !Status)
		{
			return Status;
		}
		for (const auto& Step : mAfterNative)
		{
			if (Step)
			{
				if (const auto Status = Step->Record(Commands); !Status)
				{
					return Status;
				}
			}
		}
		return {};
	}

	// ================================
	// FArdaComputeSession implementation
	// ================================

	FArdaRHIStatus FArdaComputeSession::Append(FArdaComputePlan Plan, IArdaRHICommandList& Commands)
	{
		if (!Plan.mWork)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Cannot append an empty compute plan.");
		}
		if (Plan.mContext.mDevice && Commands.GetDevice() != Plan.mContext.mDevice.Get())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
			    "Compute plan was prepared for a different RHI device.");
		}
		if (Commands.GetQueueType() != Plan.mContext.mQueue)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Compute plan was prepared for a different command queue type.");
		}

		if (Plan.mRoute != EArdaComputeRoute::Native ||
		    Plan.mExecutionMode != EArdaComputeExecutionMode::ContextSwitching || !Plan.mRuntime)
		{
			if (const auto FlushStatus = Flush(Commands); !FlushStatus)
			{
				return FlushStatus;
			}
			return Plan.Record(Commands);
		}

		if (!mWork.empty() && (mCommands != &Commands || mRuntime.get() != Plan.mRuntime.get()))
		{
			if (const auto FlushStatus = Flush(*mCommands); !FlushStatus)
			{
				return FlushStatus;
			}
		}

		mCommands = &Commands;
		mRuntime = Plan.mRuntime;
		for (auto& Step : Plan.mBeforeNative)
		{
			if (Step)
			{
				mBeforeNative.push_back(eastl::move(Step));
			}
		}
		mWork.push_back(eastl::move(Plan.mWork));
		for (auto& Step : Plan.mAfterNative)
		{
			if (Step)
			{
				mAfterNative.push_back(eastl::move(Step));
			}
		}
		if (Plan.mExtensionLifetime)
		{
			mExtensionLifetimes.push_back(eastl::move(Plan.mExtensionLifetime));
		}
		return {};
	}

	FArdaRHIStatus FArdaComputeSession::Flush(IArdaRHICommandList& Commands)
	{
		if (mWork.empty())
		{
			return {};
		}
		if (mCommands && mCommands != &Commands)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Compute session must be flushed on the same command list it recorded into.");
		}

		auto Runtime = eastl::move(mRuntime);
		auto Before = eastl::move(mBeforeNative);
		auto Work = eastl::move(mWork);
		auto After = eastl::move(mAfterNative);
		auto Lifetimes = eastl::move(mExtensionLifetimes);
		mCommands = nullptr;

		struct FArdaBatchFlushCommand final : IArdaRHIComputeCommand
		{
			FArdaBatchFlushCommand(const eastl::shared_ptr<const IArdaComputeRuntimeExtension>& InRuntime,
			    const eastl::vector<FArdaComputeWorkRef>& InBefore,
			    const eastl::vector<FArdaComputeWorkRef>& InWork,
			    const eastl::vector<FArdaComputeWorkRef>& InAfter) noexcept
			    : mRuntime(InRuntime)
			    , mBefore(InBefore)
			    , mWork(InWork)
			    , mAfter(InAfter)
			{
			}

			const eastl::shared_ptr<const IArdaComputeRuntimeExtension>& mRuntime;
			const eastl::vector<FArdaComputeWorkRef>& mBefore;
			const eastl::vector<FArdaComputeWorkRef>& mWork;
			const eastl::vector<FArdaComputeWorkRef>& mAfter;

			FArdaRHIStatus RecordOn(IArdaRHICommandList& List) const override
			{
				for (const auto& Step : mBefore)
				{
					if (Step)
					{
						if (const auto Status = Step->Record(List); !Status)
						{
							return Status;
						}
					}
				}
				if (mRuntime)
				{
					if (const auto Status = mRuntime->RecordBatch(List, mWork); !Status)
					{
						return Status;
					}
				}
				for (const auto& Step : mAfter)
				{
					if (Step)
					{
						if (const auto Status = Step->Record(List); !Status)
						{
							return Status;
						}
					}
				}
				return {};
			}
		};

		const FArdaBatchFlushCommand BatchCommand{Runtime, Before, Work, After};
		return Commands.RecordNativeCompute(BatchCommand);
	}

	// ================================
	// FArdaNativeCompute implementation
	// ================================

	FArdaNativeCompute::FArdaNativeCompute()
	    : mOwnedRuntimes(eastl::make_unique<FArdaComputeRuntimeRegistry>())
	    , mOwnedKernels(eastl::make_unique<FArdaComputeKernelRegistry>())
	    , mRuntimeRegistry(mOwnedRuntimes.get())
	    , mKernelRegistry(mOwnedKernels.get())
	{
	}

	FArdaNativeCompute::FArdaNativeCompute(FArdaComputeRuntimeRegistry& RuntimeRegistry,
	    FArdaComputeKernelRegistry& KernelRegistry)
	    : mRuntimeRegistry(&RuntimeRegistry)
	    , mKernelRegistry(&KernelRegistry)
	{
	}

	FArdaNativeCompute::~FArdaNativeCompute() = default;

	FArdaRHIStatus FArdaNativeCompute::ValidateKernelLayout(const FArdaComputeKernelLayout& Layout,
	    size_t ParameterSize)
	{
		if (!IsPowerOfTwo(Layout.mParameterAlignment))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Kernel parameter alignment must be a power of two.");
		}
		if (ParameterSize == 0)
		{
			if (!Layout.mArguments.empty())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Zero-sized parameter buffer cannot declare ABI arguments.");
			}
			return {};
		}

		for (size_t I = 0; I < Layout.mArguments.size(); ++I)
		{
			const auto& Arg = Layout.mArguments[I];
			if (Arg.mSize == 0 || !IsPowerOfTwo(Arg.mAlignment))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Kernel ABI argument requires nonzero size and power-of-two alignment.");
			}
			if ((Arg.mOffset % Arg.mAlignment) != 0)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Kernel ABI argument offset is not aligned to its declared alignment.");
			}
			if (Arg.mOffset > ParameterSize || Arg.mSize > ParameterSize - Arg.mOffset)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Kernel ABI argument extends past the parameter buffer size.");
			}
			if ((Arg.mKind == EArdaComputeArgumentKind::Buffer || Arg.mKind == EArdaComputeArgumentKind::Surface) &&
			    Arg.mSize != sizeof(uint64_t))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Buffer and surface kernel ABI arguments must be 64-bit (8 bytes).");
			}
			for (size_t J = I + 1; J < Layout.mArguments.size(); ++J)
			{
				const auto& Other = Layout.mArguments[J];
				if (Arg.mOffset < Other.mOffset + Other.mSize && Other.mOffset < Arg.mOffset + Arg.mSize)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Kernel ABI arguments must not overlap.");
				}
			}
		}
		return {};
	}

	FArdaRHIStatus FArdaNativeCompute::ValidateOperand(const FArdaComputeOperand& Operand)
	{
		if (Operand.mId.empty())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Operand ID must not be empty.");
		}

		// Validate Single-Source-of-Truth runtime & kernel identifiers.
		if (Operand.mPreference == EArdaComputePreference::ShaderOnly)
		{
			if (Operand.mShaderFallbacks.empty() && Operand.mRequiredKernelId.empty())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "ShaderOnly operand must provide at least one shader fallback or kernel ID.");
			}
		}
		else
		{
			const bool bHasRuntime = !Operand.mRequiredRuntimeIds.empty();
			const bool bHasKernel = !Operand.mRequiredKernelId.empty();
			if (Operand.mPreference == EArdaComputePreference::PreferNative ||
			    Operand.mPreference == EArdaComputePreference::NativeOnly)
			{
				if (!bHasRuntime || !bHasKernel)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Native compute operand must explicitly declare both mRequiredRuntimeIds and mRequiredKernelId.");
				}
			}
			else if (bHasRuntime != bHasKernel)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Operand must specify both mRequiredRuntimeIds and mRequiredKernelId together.");
			}
			else if (!bHasRuntime && Operand.mShaderFallbacks.empty())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Operand must specify required runtime/kernel identifiers or at least one shader fallback.");
			}
		}

		for (size_t I = 0; I < Operand.mRequiredRuntimeIds.size(); ++I)
		{
			if (Operand.mRequiredRuntimeIds[I].empty())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Operand mRequiredRuntimeIds must not contain empty runtime IDs.");
			}
			for (size_t J = I + 1; J < Operand.mRequiredRuntimeIds.size(); ++J)
			{
				if (Operand.mRequiredRuntimeIds[I] == Operand.mRequiredRuntimeIds[J])
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Operand mRequiredRuntimeIds contains duplicate runtime ID.");
				}
			}
		}

		for (size_t I = 0; I < Operand.mResources.size(); ++I)
		{
			if (Operand.mResources[I].mName.empty())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Operand resource slot name must not be empty.");
			}
			for (size_t J = I + 1; J < Operand.mResources.size(); ++J)
			{
				if (Operand.mResources[I].mName == Operand.mResources[J].mName)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Operand declares duplicate resource slot names.");
				}
			}
		}

		if (!Operand.mNativeResources.empty())
		{
			if (Operand.mNativeResources.size() != Operand.mResources.size())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Operand mNativeResources count must match mResources count.");
			}
			for (size_t I = 0; I < Operand.mNativeResources.size(); ++I)
			{
				if (Operand.mNativeResources[I].mName.empty())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Operand native resource slot name must not be empty.");
				}
			}
		}

		if (!Operand.mGraphicsStates.empty() && Operand.mGraphicsStates.size() != Operand.mResources.size())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Operand mGraphicsStates count must match mResources count.");
		}

		if (!Operand.mLayout.mArguments.empty() || Operand.mLayout.mParameterSize != 0)
		{
			const size_t EffectiveParamSize =
			    Operand.mParameterSize != 0 ? Operand.mParameterSize : Operand.mLayout.mParameterSize;
			if (Operand.mParameterSize != 0 && Operand.mLayout.mParameterSize != 0 &&
			    Operand.mParameterSize != Operand.mLayout.mParameterSize)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Operand mParameterSize conflicts with mLayout.mParameterSize.");
			}
			if (const auto Status = ValidateKernelLayout(Operand.mLayout, EffectiveParamSize); !Status)
			{
				return Status;
			}
		}

		for (const auto& Fallback : Operand.mShaderFallbacks)
		{
			if ((Fallback.mRoute != EArdaComputeRoute::ComputeShader &&
			        Fallback.mRoute != EArdaComputeRoute::GraphicsShader) ||
			    !Fallback.mPrepare)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Shader fallback must specify ComputeShader/GraphicsShader route and a valid prepare callback.");
			}
		}

		return {};
	}

	FArdaRHIStatus FArdaNativeCompute::RegisterOperand(FArdaComputeOperand Operand)
	{
		if (Operand.mParameterSize == 0 && Operand.mLayout.mParameterSize != 0)
		{
			Operand.mParameterSize = Operand.mLayout.mParameterSize;
		}
		else if (Operand.mLayout.mParameterSize == 0 && Operand.mParameterSize != 0)
		{
			Operand.mLayout.mParameterSize = Operand.mParameterSize;
		}
		if (const auto Status = ValidateOperand(Operand); !Status)
		{
			return Status;
		}

		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		if (mOperands.find(Operand.mId) != mOperands.end())
		{
			eastl::string Message = "Operand '";
			Message += Operand.mId;
			Message += "' is already registered.";
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str());
		}
		auto Stored = eastl::make_shared<FArdaComputeOperand>(eastl::move(Operand));
		mOperands.emplace(Stored->mId, eastl::move(Stored));
		return {};
	}

	FArdaRHIStatus FArdaNativeCompute::RegisterOperandFromKernel(const char* KernelId,
	    eastl::vector<eastl::string> RequiredRuntimeIds,
	    eastl::string OperandId)
	{
		if (!KernelId || !*KernelId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel ID must not be empty.");
		}
		const auto Kernel = mKernelRegistry->FindKernel(KernelId);
		if (!Kernel)
		{
			eastl::string Message = "Kernel '";
			Message += KernelId;
			Message += "' is not loaded in FArdaComputeKernelRegistry.";
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Message.c_str());
		}
		return RegisterOperand(
		    FArdaComputeOperand::FromKernel(*Kernel, eastl::move(RequiredRuntimeIds), eastl::move(OperandId)));
	}

	FArdaRHIStatus FArdaNativeCompute::AttachOperandFallback(const char* OperandId,
	    FArdaComputeShaderFallback Fallback)
	{
		if (!OperandId || !*OperandId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Operand ID must not be empty.");
		}
		if ((Fallback.mRoute != EArdaComputeRoute::ComputeShader &&
		        Fallback.mRoute != EArdaComputeRoute::GraphicsShader) ||
		    !Fallback.mPrepare)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Shader fallback must specify ComputeShader/GraphicsShader route and a valid prepare callback.");
		}
		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		const auto Found = mOperands.find(eastl::string(OperandId));
		if (Found == mOperands.end())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Operand is not registered.");
		}
		auto Copy = eastl::make_shared<FArdaComputeOperand>(*Found->second);
		Copy->mShaderFallbacks.push_back(eastl::move(Fallback));
		Found->second = eastl::move(Copy);
		return {};
	}

	FArdaRHIStatus FArdaNativeCompute::UnregisterOperand(const char* OperandId)
	{
		if (!OperandId || !*OperandId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Operand ID must not be empty.");
		}
		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		const auto Found = mOperands.find(eastl::string(OperandId));
		if (Found == mOperands.end())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Operand is not registered.");
		}
		mOperands.erase(Found);
		return {};
	}

	eastl::shared_ptr<const FArdaComputeOperand> FArdaNativeCompute::FindOperand(const char* OperandId) const
	{
		if (!OperandId || !*OperandId)
		{
			return {};
		}
		std::shared_lock<std::shared_mutex> ReadLock(mMutex);
		const auto Found = mOperands.find(eastl::string(OperandId));
		return Found == mOperands.end() ? eastl::shared_ptr<const FArdaComputeOperand>{} : Found->second;
	}

	eastl::vector<eastl::shared_ptr<const FArdaComputeOperand>> FArdaNativeCompute::FindOperandsByFunctionality(
	    const char* FunctionalityTag) const
	{
		eastl::vector<eastl::shared_ptr<const FArdaComputeOperand>> Result;
		if (!FunctionalityTag || !*FunctionalityTag)
		{
			return Result;
		}
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			for (const auto& Pair : mOperands)
			{
				const auto& Tags = Pair.second->mFunctionalities;
				if (eastl::find(Tags.begin(), Tags.end(), eastl::string(FunctionalityTag)) != Tags.end())
				{
					Result.push_back(Pair.second);
				}
			}
		}
		eastl::sort(Result.begin(),
		    Result.end(),
		    [](const auto& A, const auto& B)
		    {
			    return A->mId < B->mId;
		    });
		return Result;
	}

	eastl::vector<eastl::string> FArdaNativeCompute::GetOperandIds() const
	{
		eastl::vector<eastl::string> Result;
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			Result.reserve(mOperands.size());
			for (const auto& Pair : mOperands)
			{
				Result.push_back(Pair.first);
			}
		}
		eastl::sort(Result.begin(), Result.end());
		return Result;
	}

	namespace
	{
		struct FArdaResolvedNativeRoute
		{
			eastl::string mRuntimeId;
			eastl::shared_ptr<const IArdaComputeRuntimeExtension> mRuntime;
			FArdaComputeRuntimeSupport mSupport;
			eastl::shared_ptr<const FArdaComputeKernelDesc> mKernel;
			FArdaComputeKernelSelection mSelection;
			eastl::shared_ptr<const IArdaComputePreparedKernel> mPreparedKernel;
		};

		struct FArdaResolvedShaderRoute
		{
			EArdaComputeRoute mRoute = EArdaComputeRoute::ComputeShader;
			eastl::string mFallbackId;
			const FArdaComputeShaderFallback* mOperandFallback = nullptr;
			eastl::shared_ptr<const FArdaComputeKernelDesc> mKernelDesc;
			const FArdaComputeKernelShaderFallbackDesc* mKernelFallback = nullptr;
		};
	}

	FArdaRHIStatus FArdaNativeCompute::CheckSupport(const char* OperandId,
	    const FArdaComputeContext& Context,
	    const FArdaComputeRouteCheck& CheckRoute) const
	{
		const auto Operand = FindOperand(OperandId);
		if (!Operand)
		{
			eastl::string Message = "Operand '";
			Message += OperandId ? OperandId : "";
			Message += "' is not registered.";
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str());
		}
		return CheckSupport(*Operand, Context, CheckRoute);
	}

	FArdaRHIStatus FArdaNativeCompute::CheckSupport(const FArdaComputeOperand& Operand,
	    const FArdaComputeContext& Context,
	    const FArdaComputeRouteCheck& CheckRoute) const
	{
		return QueryExecutionMode(Operand, Context, nullptr, CheckRoute).mStatus;
	}

	TArdaRHIResult<EArdaComputeExecutionMode> FArdaNativeCompute::QueryExecutionMode(const char* OperandId,
	    const FArdaComputeContext& Context,
	    eastl::string* OutRuntimeId,
	    const FArdaComputeRouteCheck& CheckRoute) const
	{
		const auto Operand = FindOperand(OperandId);
		if (!Operand)
		{
			eastl::string Message = "Operand '";
			Message += OperandId ? OperandId : "";
			Message += "' is not registered.";
			return {EArdaComputeExecutionMode::Direct,
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
		}
		return QueryExecutionMode(*Operand, Context, OutRuntimeId, CheckRoute);
	}

	TArdaRHIResult<EArdaComputeExecutionMode> FArdaNativeCompute::QueryExecutionMode(const FArdaComputeOperand& Operand,
	    const FArdaComputeContext& Context,
	    eastl::string* OutRuntimeId,
	    const FArdaComputeRouteCheck& CheckRoute) const
	{
		if (OutRuntimeId)
		{
			OutRuntimeId->clear();
		}
		if (!Context.mDevice)
		{
			return {EArdaComputeExecutionMode::Direct,
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Compute context requires a valid device.")};
		}
		if (const auto Status = ValidateOperand(Operand); !Status)
		{
			return {EArdaComputeExecutionMode::Direct, Status};
		}

		const auto PrefResult = ResolveEffectivePreference(Operand.mPreference, Context.mPreference);
		if (!PrefResult)
		{
			return {EArdaComputeExecutionMode::Direct, PrefResult.mStatus};
		}
		const EArdaComputePreference EffectivePref = PrefResult.mValue;

		const auto TryNative = [&]() -> TArdaRHIResult<FArdaResolvedNativeRoute>
		{
			if (Operand.mRequiredRuntimeIds.empty() || Operand.mRequiredKernelId.empty())
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "Operand does not declare native runtime/kernel requirements.")};
			}
			if (Operand.mbRequiresRegisteredConversions && !HasArdaComputeResourceConversions(Operand))
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "Operand requires explicit graphics<->native resource conversions.")};
			}

			const auto Kernel = mKernelRegistry->FindKernel(Operand.mRequiredKernelId.c_str());
			if (!Kernel)
			{
				eastl::string Message = "Required kernel '";
				Message += Operand.mRequiredKernelId;
				Message += "' is not loaded in FArdaComputeKernelRegistry.";
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Message.c_str())};
			}
			if (const auto Compat = ValidateOperandAgainstKernel(Operand, *Kernel); !Compat)
			{
				return {{}, Compat};
			}

			eastl::string LastError = "No required compute runtime extension is supported on this device.";
			EArdaRHIResult LastCode = EArdaRHIResult::Unsupported;

			for (const auto& CandidateId : Operand.mRequiredRuntimeIds)
			{
				if (!Context.mRequiredRuntimeId.empty() && CandidateId != Context.mRequiredRuntimeId)
				{
					continue;
				}
				if (!Context.mAllowedRuntimeIds.empty() &&
				    eastl::find(Context.mAllowedRuntimeIds.begin(), Context.mAllowedRuntimeIds.end(), CandidateId) ==
				        Context.mAllowedRuntimeIds.end())
				{
					continue;
				}
				if (!KernelSupportsRuntime(*Kernel, CandidateId))
				{
					LastError = "Kernel does not support required runtime '";
					LastError += CandidateId;
					LastError += "'.";
					continue;
				}

				const auto Runtime = mRuntimeRegistry->FindRuntime(CandidateId.c_str());
				if (!Runtime)
				{
					LastError = "Required compute runtime '";
					LastError += CandidateId;
					LastError += "' is not loaded.";
					continue;
				}

				auto Support = mRuntimeRegistry->QueryRuntimeSupport(CandidateId.c_str(), *Context.mDevice);
				if (!Support)
				{
					LastError = Support.mStatus.mMessage;
					LastCode = Support.mStatus.mCode;
					continue;
				}

				eastl::vector<FArdaComputeKernelResourceInfoV1> EmptyResources;
				const auto SelectInput =
				    BuildKernelSelectInput(Context, CandidateId, Support.mValue, EmptyResources, nullptr, true);
				auto Selection = SelectKernelVariant(*Kernel, *Runtime, Support.mValue, SelectInput);
				if (!Selection)
				{
					LastError = Selection.mStatus.mMessage;
					LastCode = Selection.mStatus.mCode;
					continue;
				}

				const auto& Binary = Kernel->mBinaries[Selection.mValue.mBinaryIndex];
				const auto& Layout = Kernel->mLayout.mArguments.empty() && !Operand.mLayout.mArguments.empty()
				    ? Operand.mLayout
				    : Kernel->mLayout;

				eastl::shared_ptr<const IArdaComputePreparedKernel> PreparedKernel;
				{
					const uint64_t RtEpoch = mRuntimeRegistry->GetMutationEpoch();
					const uint64_t KnEpoch = mKernelRegistry->GetMutationEpoch();
					eastl::string CacheKey = CandidateId;
					CacheKey += "|";
					CacheKey += Kernel->mKernelId;
					CacheKey += "|";
					CacheKey += Binary.mBinaryId;

					std::lock_guard<std::mutex> CacheLock(mPreparedKernelMutex);
					if (mPreparedKernelRuntimeEpoch != RtEpoch || mPreparedKernelExtensionEpoch != KnEpoch)
					{
						mPreparedKernelCache.clear();
						mPreparedKernelRuntimeEpoch = RtEpoch;
						mPreparedKernelExtensionEpoch = KnEpoch;
					}
					const auto Found = mPreparedKernelCache.find(CacheKey);
					if (Found != mPreparedKernelCache.end())
					{
						PreparedKernel = Found->second;
					}
					else
					{
						auto Loaded = Runtime->LoadKernel(Binary, Layout);
						if (!Loaded)
						{
							LastError = Loaded.mStatus.mMessage;
							LastCode = Loaded.mStatus.mCode;
							continue;
						}
						PreparedKernel = Loaded.mValue;
						mPreparedKernelCache.emplace(eastl::move(CacheKey), PreparedKernel);
					}
				}

				const auto SupportStatus = Runtime->CheckSupport(Context, Operand, *PreparedKernel, Support.mValue.mContext);
				if (!SupportStatus)
				{
					LastError = SupportStatus.mMessage;
					LastCode = SupportStatus.mCode;
					continue;
				}

				if (CheckRoute)
				{
					const auto States = ResolveRequiredStatesForOperand(Operand, Runtime.get());
					const auto RouteStatus = CheckRoute(EArdaComputeRoute::Native, CandidateId.c_str(), States);
					if (!RouteStatus)
					{
						LastError = RouteStatus.mMessage;
						LastCode = RouteStatus.mCode;
						continue;
					}
				}

				FArdaResolvedNativeRoute Resolved;
				Resolved.mRuntimeId = CandidateId;
				Resolved.mRuntime = Runtime;
				Resolved.mSupport = eastl::move(Support.mValue);
				Resolved.mKernel = Kernel;
				Resolved.mSelection = Selection.mValue;
				Resolved.mPreparedKernel = eastl::move(PreparedKernel);
				return {eastl::move(Resolved), {}};
			}

			return {{}, FArdaRHIStatus::Error(LastCode, LastError.c_str())};
		};

		const auto TryShader = [&]() -> TArdaRHIResult<FArdaResolvedShaderRoute>
		{
			const char* DeviceShaderFormat = Context.mDevice->GetShaderBinaryFormat();
			eastl::string LastError = "No compatible portable shader fallback is available.";

			for (const auto& Fb : Operand.mShaderFallbacks)
			{
				if (!FormatMatchesDevice(Fb.mShaderFormat, DeviceShaderFormat))
				{
					continue;
				}
				if (Fb.mRoute == EArdaComputeRoute::GraphicsShader && Context.mQueue != EArdaRHIQueueType::Graphics)
				{
					LastError = "Graphics shader fallback requires the Graphics queue.";
					continue;
				}
				if (Fb.mRoute == EArdaComputeRoute::ComputeShader && Context.mQueue == EArdaRHIQueueType::Copy)
				{
					LastError = "Compute shader fallback cannot run on the Copy queue.";
					continue;
				}
				if (CheckRoute)
				{
					const auto States = ResolveRequiredStatesForOperand(Operand, nullptr);
					const auto RouteStatus = CheckRoute(Fb.mRoute, nullptr, States);
					if (!RouteStatus)
					{
						LastError = RouteStatus.mMessage;
						continue;
					}
				}
				FArdaResolvedShaderRoute Resolved;
				Resolved.mRoute = Fb.mRoute;
				Resolved.mFallbackId = Fb.mFallbackId;
				Resolved.mOperandFallback = &Fb;
				return {eastl::move(Resolved), {}};
			}

			if (!Operand.mRequiredKernelId.empty())
			{
				const auto Kernel = mKernelRegistry->FindKernel(Operand.mRequiredKernelId.c_str());
				if (Kernel && ValidateOperandAgainstKernel(Operand, *Kernel))
				{
					const auto DeviceFeatures = Context.mDevice->GetFeatures();
					for (const auto& Fb : Kernel->mShaderFallbacks)
					{
						if (!FormatMatchesDevice(Fb.mShaderFormat, DeviceShaderFormat))
						{
							continue;
						}
						if (Context.mQueue == EArdaRHIQueueType::Copy)
						{
							LastError = "Compute shader fallback cannot run on the Copy queue.";
							continue;
						}
						bool bFeaturesOk = true;
						for (const auto& Req : Fb.mRequiredFeatures)
						{
							if (!DeviceFeatures || !DeviceFeatures->Supports(Req.c_str()))
							{
								bFeaturesOk = false;
								break;
							}
						}
						if (!bFeaturesOk)
						{
							LastError = "Device lacks required features for kernel shader fallback.";
							continue;
						}
						if (CheckRoute)
						{
							const auto States = ResolveRequiredStatesForOperand(Operand, nullptr);
							const auto RouteStatus = CheckRoute(EArdaComputeRoute::ComputeShader, nullptr, States);
							if (!RouteStatus)
							{
								LastError = RouteStatus.mMessage;
								continue;
							}
						}
						FArdaResolvedShaderRoute Resolved;
						Resolved.mRoute = EArdaComputeRoute::ComputeShader;
						Resolved.mFallbackId = Fb.mFallbackId;
						Resolved.mKernelDesc = Kernel;
						Resolved.mKernelFallback = &Fb;
						return {eastl::move(Resolved), {}};
					}
				}
			}

			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, LastError.c_str())};
		};

		if (EffectivePref == EArdaComputePreference::ShaderOnly)
		{
			auto Shader = TryShader();
			return {EArdaComputeExecutionMode::Direct, Shader.mStatus};
		}
		if (EffectivePref == EArdaComputePreference::NativeOnly)
		{
			auto Native = TryNative();
			if (!Native)
			{
				return {EArdaComputeExecutionMode::Direct, Native.mStatus};
			}
			if (OutRuntimeId)
			{
				*OutRuntimeId = Native.mValue.mRuntimeId;
			}
			return {Native.mValue.mSupport.mMode, {}};
		}
		if (EffectivePref == EArdaComputePreference::PreferShader)
		{
			if (auto Shader = TryShader(); Shader)
			{
				return {EArdaComputeExecutionMode::Direct, {}};
			}
			auto Native = TryNative();
			if (!Native)
			{
				return {EArdaComputeExecutionMode::Direct, Native.mStatus};
			}
			if (OutRuntimeId)
			{
				*OutRuntimeId = Native.mValue.mRuntimeId;
			}
			return {Native.mValue.mSupport.mMode, {}};
		}

		// PreferNative
		auto Native = TryNative();
		if (Native)
		{
			if (OutRuntimeId)
			{
				*OutRuntimeId = Native.mValue.mRuntimeId;
			}
			return {Native.mValue.mSupport.mMode, {}};
		}
		auto Shader = TryShader();
		if (Shader)
		{
			return {EArdaComputeExecutionMode::Direct, {}};
		}
		return {EArdaComputeExecutionMode::Direct, Native.mStatus};
	}

	TArdaRHIResult<FArdaComputePlan> FArdaNativeCompute::Prepare(const char* OperandId,
	    const FArdaComputeContext& Context,
	    const FArdaComputeInvocation& Invocation,
	    const FArdaComputeRouteCheck& CheckRoute) const
	{
		const auto Operand = FindOperand(OperandId);
		if (!Operand)
		{
			eastl::string Message = "Operand '";
			Message += OperandId ? OperandId : "";
			Message += "' is not registered.";
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
		}
		return Prepare(*Operand, Context, Invocation, CheckRoute);
	}

	TArdaRHIResult<FArdaComputePlan> FArdaNativeCompute::Prepare(const FArdaComputeOperand& Operand,
	    const FArdaComputeContext& Context,
	    const FArdaComputeInvocation& Invocation,
	    const FArdaComputeRouteCheck& CheckRoute) const
	{
		if (!Context.mDevice)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Compute context requires a valid device.")};
		}
		if (const auto Status = ValidateOperand(Operand); !Status)
		{
			return {{}, Status};
		}
		if (Invocation.mResources.size() != Operand.mResources.size())
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "Invocation resource count does not match operand slot count.")};
		}
		if (Operand.mParameterSize != 0 && Invocation.mParameters.size() != Operand.mParameterSize)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "Invocation parameter byte size does not match operand parameter size.")};
		}
		if (Operand.mValidate)
		{
			if (const auto Status = Operand.mValidate(Invocation); !Status)
			{
				return {{}, Status};
			}
		}

		const auto PrefResult = ResolveEffectivePreference(Operand.mPreference, Context.mPreference);
		if (!PrefResult)
		{
			return {{}, PrefResult.mStatus};
		}
		const EArdaComputePreference EffectivePref = PrefResult.mValue;

		const auto PrepareNative = [&]() -> TArdaRHIResult<FArdaComputePlan>
		{
			if (Operand.mRequiredRuntimeIds.empty() || Operand.mRequiredKernelId.empty())
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "Operand does not declare native runtime/kernel requirements.")};
			}
			if (Operand.mbRequiresRegisteredConversions && !HasArdaComputeResourceConversions(Operand))
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				        "Operand requires explicit graphics<->native resource conversions.")};
			}

			const auto Kernel = mKernelRegistry->FindKernel(Operand.mRequiredKernelId.c_str());
			if (!Kernel)
			{
				eastl::string Message = "Required kernel '";
				Message += Operand.mRequiredKernelId;
				Message += "' is not loaded in FArdaComputeKernelRegistry.";
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Message.c_str())};
			}
			if (const auto Compat = ValidateOperandAgainstKernel(Operand, *Kernel); !Compat)
			{
				return {{}, Compat};
			}

			const auto ResourceInfos = BuildKernelResourceInfos(Operand.mResources, Invocation);
			if (Kernel->mValidateInvocation)
			{
				const FArdaComputeRuntimeSupport EmptySupport;
				const auto ValidateInput =
				    BuildKernelSelectInput(Context, eastl::string{}, EmptySupport, ResourceInfos, &Invocation, false);
				char ErrorBuf[512]{};
				const auto ValidStatus = Kernel->mValidateInvocation(&ValidateInput, ErrorBuf, sizeof(ErrorBuf));
				if (ValidStatus != EArdaComputeExtStatus::Ok)
				{
					const char* Msg = ErrorBuf[0] != '\0' ? ErrorBuf : "Kernel rejected invocation arguments.";
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Msg)};
				}
			}

			eastl::string LastError = "No required compute runtime extension is supported on this device.";
			EArdaRHIResult LastCode = EArdaRHIResult::Unsupported;

			for (const auto& CandidateId : Operand.mRequiredRuntimeIds)
			{
				if (!Context.mRequiredRuntimeId.empty() && CandidateId != Context.mRequiredRuntimeId)
				{
					continue;
				}
				if (!Context.mAllowedRuntimeIds.empty() &&
				    eastl::find(Context.mAllowedRuntimeIds.begin(), Context.mAllowedRuntimeIds.end(), CandidateId) ==
				        Context.mAllowedRuntimeIds.end())
				{
					continue;
				}
				if (!KernelSupportsRuntime(*Kernel, CandidateId))
				{
					LastError = "Kernel does not support required runtime '";
					LastError += CandidateId;
					LastError += "'.";
					continue;
				}

				const auto Runtime = mRuntimeRegistry->FindRuntime(CandidateId.c_str());
				if (!Runtime)
				{
					LastError = "Required compute runtime '";
					LastError += CandidateId;
					LastError += "' is not loaded.";
					continue;
				}

				auto Support = mRuntimeRegistry->QueryRuntimeSupport(CandidateId.c_str(), *Context.mDevice);
				if (!Support)
				{
					LastError = Support.mStatus.mMessage;
					LastCode = Support.mStatus.mCode;
					continue;
				}

				const auto SelectInput =
				    BuildKernelSelectInput(Context, CandidateId, Support.mValue, ResourceInfos, &Invocation, false);
				auto Selection = SelectKernelVariant(*Kernel, *Runtime, Support.mValue, SelectInput);
				if (!Selection)
				{
					LastError = Selection.mStatus.mMessage;
					LastCode = Selection.mStatus.mCode;
					continue;
				}

				const auto& Binary = Kernel->mBinaries[Selection.mValue.mBinaryIndex];
				const auto& Layout = Kernel->mLayout.mArguments.empty() && !Operand.mLayout.mArguments.empty()
				    ? Operand.mLayout
				    : Kernel->mLayout;

				eastl::shared_ptr<const IArdaComputePreparedKernel> PreparedKernel;
				{
					const uint64_t RtEpoch = mRuntimeRegistry->GetMutationEpoch();
					const uint64_t KnEpoch = mKernelRegistry->GetMutationEpoch();
					eastl::string CacheKey = CandidateId;
					CacheKey += "|";
					CacheKey += Kernel->mKernelId;
					CacheKey += "|";
					CacheKey += Binary.mBinaryId;

					std::lock_guard<std::mutex> CacheLock(mPreparedKernelMutex);
					if (mPreparedKernelRuntimeEpoch != RtEpoch || mPreparedKernelExtensionEpoch != KnEpoch)
					{
						mPreparedKernelCache.clear();
						mPreparedKernelRuntimeEpoch = RtEpoch;
						mPreparedKernelExtensionEpoch = KnEpoch;
					}
					const auto Found = mPreparedKernelCache.find(CacheKey);
					if (Found != mPreparedKernelCache.end())
					{
						PreparedKernel = Found->second;
					}
					else
					{
						auto Loaded = Runtime->LoadKernel(Binary, Layout);
						if (!Loaded)
						{
							LastError = Loaded.mStatus.mMessage;
							LastCode = Loaded.mStatus.mCode;
							continue;
						}
						PreparedKernel = Loaded.mValue;
						mPreparedKernelCache.emplace(eastl::move(CacheKey), PreparedKernel);
					}
				}

				const auto SupportStatus = Runtime->CheckSupport(Context, Operand, *PreparedKernel, Support.mValue.mContext);
				if (!SupportStatus)
				{
					LastError = SupportStatus.mMessage;
					LastCode = SupportStatus.mCode;
					continue;
				}

				if (CheckRoute)
				{
					const auto States = ResolveRequiredStatesForOperand(Operand, Runtime.get());
					const auto RouteStatus = CheckRoute(EArdaComputeRoute::Native, CandidateId.c_str(), States);
					if (!RouteStatus)
					{
						LastError = RouteStatus.mMessage;
						LastCode = RouteStatus.mCode;
						continue;
					}
				}

				// Resource handoff / conversion ingress.
				const auto& NativeSlots = Operand.mNativeResources.empty() ? Operand.mResources : Operand.mNativeResources;
				FArdaComputeConversionContext ConvCtx{Context, *Runtime, Operand.mResources, NativeSlots, Invocation};
				FArdaComputeConversion Conversion;
				Conversion.mNative = Invocation;
				Conversion.mGraphicsStates = Operand.mGraphicsStates;

				FArdaRHIStatus IngressStatus;
				if (HasArdaComputeResourceConversions(Operand))
				{
					if (Operand.mGraphicsToNative)
					{
						IngressStatus = Operand.mGraphicsToNative(ConvCtx, Conversion);
					}
				}
				else if (Operand.mbUseRuntimeDefaultConversions)
				{
					IngressStatus = Runtime->PrepareDefaultGraphicsToNative(ConvCtx, Conversion);
				}
				else
				{
					IngressStatus = PrepareArdaComputeDirectResources(ConvCtx, Conversion);
				}

				if (!IngressStatus)
				{
					LastError = IngressStatus.mMessage;
					LastCode = IngressStatus.mCode;
					if (IngressStatus.mCode == EArdaRHIResult::InvalidArgument)
					{
						return {{}, IngressStatus};
					}
					continue;
				}

				auto PreparedWork = Runtime->Prepare(Context,
				    Operand,
				    *PreparedKernel,
				    Conversion.mNative,
				    Selection.mValue.mLaunch,
				    Support.mValue.mContext);
				if (!PreparedWork)
				{
					LastError = PreparedWork.mStatus.mMessage;
					LastCode = PreparedWork.mStatus.mCode;
					if (PreparedWork.mStatus.mCode == EArdaRHIResult::InvalidArgument)
					{
						return {{}, PreparedWork.mStatus};
					}
					continue;
				}

				// Resource conversion egress.
				FArdaRHIStatus EgressStatus;
				if (HasArdaComputeResourceConversions(Operand))
				{
					if (Operand.mNativeToGraphics)
					{
						EgressStatus = Operand.mNativeToGraphics(ConvCtx, Conversion);
					}
				}
				else if (Operand.mbUseRuntimeDefaultConversions)
				{
					EgressStatus = Runtime->PrepareDefaultNativeToGraphics(ConvCtx, Conversion);
				}
				if (!EgressStatus)
				{
					return {{}, EgressStatus};
				}

				auto Holder = eastl::make_shared<FArdaPlanLifetimeHolder>();
				Holder->mKernelDesc = Kernel;
				Holder->mPreparedKernel = PreparedKernel;
				Holder->mDeviceContext = Support.mValue.mContext;

				FArdaComputePlan Plan;
				Plan.mContext = Context;
				Plan.mRoute = EArdaComputeRoute::Native;
				Plan.mExecutionMode = Support.mValue.mMode;
				Plan.mRuntimeId = CandidateId;
				Plan.mKernelId = Kernel->mKernelId;
				Plan.mSelectedBinaryId = Binary.mBinaryId;
				Plan.mRuntime = Runtime;
				Plan.mBeforeNative = eastl::move(Conversion.mBeforeNative);
				Plan.mWork = eastl::move(PreparedWork.mValue);
				Plan.mAfterNative = eastl::move(Conversion.mAfterNative);
				Plan.mExtensionLifetime = eastl::move(Holder);
				return {eastl::move(Plan), {}};
			}

			return {{}, FArdaRHIStatus::Error(LastCode, LastError.c_str())};
		};

		const auto PrepareShader = [&]() -> TArdaRHIResult<FArdaComputePlan>
		{
			const char* DeviceShaderFormat = Context.mDevice->GetShaderBinaryFormat();
			eastl::string LastError = "No compatible portable shader fallback is available.";
			EArdaRHIResult LastCode = EArdaRHIResult::Unsupported;

			for (const auto& Fb : Operand.mShaderFallbacks)
			{
				if (!FormatMatchesDevice(Fb.mShaderFormat, DeviceShaderFormat))
				{
					continue;
				}
				if (Fb.mRoute == EArdaComputeRoute::GraphicsShader && Context.mQueue != EArdaRHIQueueType::Graphics)
				{
					LastError = "Graphics shader fallback requires the Graphics queue.";
					continue;
				}
				if (Fb.mRoute == EArdaComputeRoute::ComputeShader && Context.mQueue == EArdaRHIQueueType::Copy)
				{
					LastError = "Compute shader fallback cannot run on the Copy queue.";
					continue;
				}
				if (CheckRoute)
				{
					const auto States = ResolveRequiredStatesForOperand(Operand, nullptr);
					const auto RouteStatus = CheckRoute(Fb.mRoute, nullptr, States);
					if (!RouteStatus)
					{
						LastError = RouteStatus.mMessage;
						LastCode = RouteStatus.mCode;
						continue;
					}
				}
				auto Work = Fb.mPrepare(Context, Invocation);
				if (!Work)
				{
					LastError = Work.mStatus.mMessage;
					LastCode = Work.mStatus.mCode;
					continue;
				}
				FArdaComputePlan Plan;
				Plan.mContext = Context;
				Plan.mRoute = Fb.mRoute;
				Plan.mExecutionMode = EArdaComputeExecutionMode::Direct;
				Plan.mKernelId = Operand.mRequiredKernelId;
				Plan.mSelectedBinaryId = Fb.mFallbackId;
				Plan.mWork = eastl::move(Work.mValue);
				return {eastl::move(Plan), {}};
			}

			if (!Operand.mRequiredKernelId.empty())
			{
				const auto Kernel = mKernelRegistry->FindKernel(Operand.mRequiredKernelId.c_str());
				if (Kernel && ValidateOperandAgainstKernel(Operand, *Kernel))
				{
					const auto DeviceFeatures = Context.mDevice->GetFeatures();
					for (const auto& Fb : Kernel->mShaderFallbacks)
					{
						if (!FormatMatchesDevice(Fb.mShaderFormat, DeviceShaderFormat))
						{
							continue;
						}
						if (Context.mQueue == EArdaRHIQueueType::Copy)
						{
							LastError = "Compute shader fallback cannot run on the Copy queue.";
							continue;
						}
						bool bFeaturesOk = true;
						for (const auto& Req : Fb.mRequiredFeatures)
						{
							if (!DeviceFeatures || !DeviceFeatures->Supports(Req.c_str()))
							{
								bFeaturesOk = false;
								break;
							}
						}
						if (!bFeaturesOk)
						{
							LastError = "Device lacks required features for kernel shader fallback.";
							continue;
						}
						if (CheckRoute)
						{
							const auto States = ResolveRequiredStatesForOperand(Operand, nullptr);
							const auto RouteStatus = CheckRoute(EArdaComputeRoute::ComputeShader, nullptr, States);
							if (!RouteStatus)
							{
								LastError = RouteStatus.mMessage;
								LastCode = RouteStatus.mCode;
								continue;
							}
						}
						auto Work = PrepareKernelShaderFallbackWork(Operand, *Kernel, Fb, Context, Invocation);
						if (!Work)
						{
							LastError = Work.mStatus.mMessage;
							LastCode = Work.mStatus.mCode;
							continue;
						}
						FArdaComputePlan Plan;
						Plan.mContext = Context;
						Plan.mRoute = EArdaComputeRoute::ComputeShader;
						Plan.mExecutionMode = EArdaComputeExecutionMode::Direct;
						Plan.mKernelId = Kernel->mKernelId;
						Plan.mSelectedBinaryId = Fb.mFallbackId;
						Plan.mWork = eastl::move(Work.mValue);
						Plan.mExtensionLifetime = Kernel->mLibraryLifetime;
						return {eastl::move(Plan), {}};
					}
				}
			}

			return {{}, FArdaRHIStatus::Error(LastCode, LastError.c_str())};
		};

		if (EffectivePref == EArdaComputePreference::ShaderOnly)
		{
			return PrepareShader();
		}
		if (EffectivePref == EArdaComputePreference::NativeOnly)
		{
			return PrepareNative();
		}
		if (EffectivePref == EArdaComputePreference::PreferShader)
		{
			if (auto Shader = PrepareShader(); Shader)
			{
				return Shader;
			}
			return PrepareNative();
		}

		// PreferNative
		auto Native = PrepareNative();
		if (Native)
		{
			return Native;
		}
		if (Native.mStatus.mCode == EArdaRHIResult::InvalidArgument)
		{
			return Native;
		}
		auto Shader = PrepareShader();
		if (Shader)
		{
			return Shader;
		}
		return Native;
	}

	FArdaRHIStatus FArdaNativeCompute::Record(const char* OperandId,
	    IArdaRHICommandList& Commands,
	    const FArdaComputeInvocation& Invocation,
	    EArdaComputePreference Preference) const
	{
		IArdaRHIDevice* Device = Commands.GetDevice();
		if (!Device)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Command list is not bound to an RHI device.");
		}
		const auto Context =
		    FArdaComputeContext::ForDevice(FArdaRHIDeviceRef(Device), Commands.GetQueueType()).WithPreference(Preference);
		auto Plan = Prepare(OperandId, Context, Invocation);
		if (!Plan)
		{
			return Plan.mStatus;
		}
		return Plan.mValue.Record(Commands);
	}

	FArdaNativeCompute& GetArdaNativeCompute()
	{
		static FArdaNativeCompute Instance(GetArdaComputeRuntimeRegistry(), GetArdaComputeKernelRegistry());
		return Instance;
	}
}

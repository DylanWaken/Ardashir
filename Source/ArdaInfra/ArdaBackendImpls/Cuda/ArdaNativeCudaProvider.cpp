#include "CUDA/ArdaNativeCudaProvider.h"
#include "../ArdaNativeResourceCopies.h"

#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Resources/ArdaCudaTextureBuffer.h"
#include <cstring>

namespace arda
{
	namespace
	{
		using FArdaCudaModeCheck = FArdaRHIStatus (*)(EArdaCudaLaunchMode Mode);
		constexpr char CudaLinkedFormat[] = "cuda-linked";

		struct FArdaCudaWorkPlan
		{
			FArdaRHIDeviceRef mDevice;
			EArdaRHIQueueType mQueue = EArdaRHIQueueType::Graphics;
			FArdaCudaDispatch mDispatch;
			eastl::shared_ptr<FArdaCudaGraphCache> mGraphCache;
		};

		FArdaRHIStatus Invalid(const char* Message)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message);
		}

		FArdaRHIStatus Unsupported(const char* Message)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Message);
		}

		FArdaRHIStatus CheckCudaInGraphicsMode(EArdaCudaLaunchMode Mode)
		{
			if (Mode != EArdaCudaLaunchMode::D3D12CiG && Mode != EArdaCudaLaunchMode::VulkanCiG)
			{
				return Unsupported("CUDA in Graphics requires a qualified CiG context for this graphics device.");
			}
			return {};
		}

		FArdaRHIStatus CheckCudaQueue(EArdaCudaLaunchMode Mode, EArdaRHIQueueType Queue)
		{
			if (Queue != EArdaRHIQueueType::Graphics &&
			    (Queue != EArdaRHIQueueType::Compute || Mode == EArdaCudaLaunchMode::D3D12CiG))
			{
				return Unsupported("This CUDA execution mode does not support the selected command queue.");
			}
			return {};
		}

		FArdaRHIStatus CheckCudaAbi(const FArdaNativeOperandDesc& Operand, const FArdaNativeCudaSourceDesc& Source)
		{
			const auto* Schema = Source.mEntry ? Source.mEntry->GetModuleKernel() : nullptr;
			const auto Signature = Source.mEntry ? Source.mEntry->GetSignature() : FArdaCudaKernelSignature{};
			const size_t Size = Schema ? Schema->mParameterSize : Signature.mSize;
			const size_t Alignment = Schema ? Schema->mParameterAlignment : Signature.mAlignment;
			if (!Size || Size != Operand.mParameterSize || !Alignment || (Alignment & (Alignment - 1)) ||
			    (!Schema && (!Signature.mbSupported || !Signature.mType)))
			{
				return Invalid("CUDA source ABI does not match the operand's parameter storage.");
			}

			for (const auto& Patch : Source.mPatches)
			{
				if (Patch.mBindingIndex >= Operand.mResources.size() || Patch.mOffset > Size ||
				    sizeof(uint64_t) > Size - Patch.mOffset || !Patch.mAlignment ||
				    (Patch.mAlignment & (Patch.mAlignment - 1)))
				{
					return Invalid("The CUDA resource patch is outside the source ABI or has invalid alignment.");
				}
				if (!Schema)
				{
					continue;
				}
				const auto Kind = Operand.mResources[Patch.mBindingIndex].mType == EArdaRHIResourceType::Buffer
				    ? EArdaCudaModuleArgumentKind::Buffer
				    : EArdaCudaModuleArgumentKind::Surface;
				for (const auto& Argument : Schema->mArguments)
				{
					if (Argument.mOffset == Patch.mOffset && Argument.mKind != Kind)
					{
						return Invalid("CUDA module argument kind does not match its resource slot.");
					}
				}
			}
			if (Schema)
			{
				FArdaCudaKernel Kernel;
				Kernel.mPatches = Source.mPatches;
				return ValidateArdaCudaModuleParameters(*Schema, Kernel);
			}
			return {};
		}

		class FArdaNativeCudaSource final : public IArdaNativeKernelSource
		{
		public:
			FArdaNativeCudaSource(FArdaNativeCudaSourceDesc Desc, const char* Format)
			    : mDesc(eastl::move(Desc)),
			      mFormat(Format)
			{
			}

			const char* GetProviderId() const noexcept override
			{
				return ArdaNativeCudaProviderId;
			}

			const char* GetFormat() const noexcept override
			{
				return mFormat;
			}

			TArdaRHIResult<eastl::shared_ptr<const IArdaCudaKernelEntry>> ResolveEntry() const
			{
				if (!mDesc.mEntry)
				{
					return {{}, Unsupported("CUDA source does not contain a precompiled module kernel entry.")};
				}
				return {mDesc.mEntry, {}};
			}

			const FArdaNativeCudaSourceDesc mDesc;

		private:
			const char* const mFormat;
		};

		class FArdaNativeCudaWork final : public IArdaNativePreparedWork
		{
		public:
			explicit FArdaNativeCudaWork(eastl::shared_ptr<const FArdaCudaWorkPlan> Plan)
			    : mPlan(eastl::move(Plan))
			{
			}

			FArdaRHIStatus CheckCommandList(const IArdaRHICommandList& Commands) const
			{
				if (Commands.GetDevice() != mPlan->mDevice.Get())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice,
					    "CUDA work belongs to a different device.");
				}
				if (Commands.GetQueueType() != mPlan->mQueue)
				{
					return Invalid("CUDA work was prepared for a different command queue.");
				}
				return {};
			}

			FArdaRHIStatus Record(IArdaRHICommandList& Commands) const override
			{
				auto Status = CheckCommandList(Commands);
				return Status ? DispatchArdaCuda(Commands, mPlan->mDispatch) : Status;
			}

			const eastl::shared_ptr<const FArdaCudaWorkPlan> mPlan;
		};

		class FArdaNativeCudaDeviceContext final : public IArdaNativeDeviceContext
		{
		public:
			FArdaNativeCudaDeviceContext(const IArdaNativeComputeProvider& Provider,
			    const IArdaRHIDevice& Device,
			    FArdaCudaCapabilities Capabilities)
			    : mProvider(&Provider),
			      mDevice(&Device),
			      mCapabilities(eastl::move(Capabilities)),
			      mGraphCache(eastl::make_shared<FArdaCudaGraphCache>())
			{
			}

			const IArdaNativeComputeProvider* const mProvider;
			const IArdaRHIDevice* const mDevice;
			const FArdaCudaCapabilities mCapabilities;
			const eastl::shared_ptr<FArdaCudaGraphCache> mGraphCache;
		};

		class FArdaNativeCudaProvider final : public IArdaNativeComputeProvider
		{
		public:
			FArdaNativeCudaProvider(const char* Id,
			    eastl::vector<eastl::string> GraphicsApis,
			    FArdaCudaModeCheck CheckMode)
			    : mCheckMode(CheckMode)
			{
				mDesc.mId = Id;
				mDesc.mResourceCategories = {{ArdaNativeCudaBufferCategory, EArdaRHIResourceType::Buffer},
				    {ArdaNativeCudaSurfaceCategory, EArdaRHIResourceType::Texture}};
				mDesc.mGraphicsApis = eastl::move(GraphicsApis);
				mDesc.mSourceFormats = {CudaLinkedFormat, "ptx", "cubin"};
			}

			const FArdaNativeProviderDesc& GetDesc() const noexcept override
			{
				return mDesc;
			}

			TArdaRHIResult<FArdaNativeProviderSupport> ProbeDevice(const IArdaRHIDevice& Device) const override
			{
				auto Capabilities = GetArdaCudaCapabilities(Device);
				if (auto Status = CheckDeviceMode(Device, Capabilities); !Status)
				{
					return {{}, eastl::move(Status)};
				}
				// Vulkan joins the CUDA stream to an external compute queue, but still submits
				// Vulkan and CUDA segments separately. D3D12 CiG captures on the graphics queue.
				const auto Mode = Capabilities.mLaunchMode == EArdaCudaLaunchMode::D3D12CiG
				    ? EArdaNativeExecutionMode::Direct
				    : EArdaNativeExecutionMode::ContextSwitching;
				FArdaNativeProviderSupport Support;
				Support.mMode = Mode;
				Support.mComputeArch = Capabilities.mComputeCapability;
				Support.mMaxThreadsPerBlock = Capabilities.mMaxThreadsPerBlock;
				Support.mMaxSharedMemoryBytes = Capabilities.mMaxSharedMemoryBytes;
				Support.mFeatures.Add("native-compute.cuda", 1);
				Support.mFeatures.Add("native-compute.cuda.compute-capability", Capabilities.mComputeCapability);
				Support.mFeatures.Add("native-compute.cuda.max-threads-per-block", Capabilities.mMaxThreadsPerBlock);
				Support.mFeatures.Add("native-compute.cuda.max-shared-memory-bytes",
				    Capabilities.mMaxSharedMemoryBytes);
				Support.mFeatures.Add("native-compute.cuda.surfaces", Capabilities.mbSurfaceAccess ? 1 : 0);
				Support.mFeatures.Add("native-compute.cuda.layered-surfaces",
				    Capabilities.mbLayeredSurfaceAccess ? 1 : 0);
				Support.mFeatures.Add("native-compute.cuda.launch-modes",
				    uint64_t{1} << static_cast<uint32_t>(Capabilities.mLaunchMode));
				if (mDesc.mId == ArdaNativeCudaInGraphicsProviderId)
				{
					Support.mFeatures.Add("native-compute.cuda.cig", 1);
				}
				Support.mContext =
				    eastl::make_shared<FArdaNativeCudaDeviceContext>(*this, Device, eastl::move(Capabilities));
				return {eastl::move(Support), {}};
			}

			void ConfigureBuffer(FArdaRHIBufferDesc& Desc) const override
			{
				Desc.mbExternalComputeInterop = true;
			}

			void ConfigureTexture(FArdaRHITextureDesc& Desc) const override
			{
				Desc.mbExternalComputeInterop = true;
			}

			TArdaRHIResult<eastl::shared_ptr<const IArdaNativeKernelSource>> LoadKernel(
			    const FArdaNativeKernelBinary& Binary,
			    const FArdaNativeKernelLayout& Layout) const override
			{
				if (Binary.mFormat != "ptx" && Binary.mFormat != "cubin")
				{
					return {{},
					    Unsupported("CUDA native compute provider requires precompiled PTX or cubin payloads.")};
				}
				if (Binary.mBytes.empty())
				{
					return {{}, Invalid("The CUDA kernel payload is empty.")};
				}

				FArdaNativeCudaSourceDesc Desc;
				Desc.mModuleKernel.mEntryPoint = Binary.mEntryPoint;
				Desc.mModuleKernel.mParameterSize = Layout.mParameterSize;
				Desc.mModuleKernel.mParameterAlignment = Layout.mParameterAlignment;
				uint32_t Binding = 0;
				for (const auto& Argument : Layout.mArguments)
				{
					EArdaCudaModuleArgumentKind Kind;
					switch (Argument.mKind)
					{
					case EArdaNativeArgumentKind::Value:
						Kind = EArdaCudaModuleArgumentKind::Value;
						break;
					case EArdaNativeArgumentKind::Buffer:
						Kind = EArdaCudaModuleArgumentKind::Buffer;
						break;
					case EArdaNativeArgumentKind::Surface:
						Kind = EArdaCudaModuleArgumentKind::Surface;
						break;
					default:
						return {{}, Invalid("Unknown CUDA kernel argument kind.")};
					}
					Desc.mModuleKernel.mArguments.push_back(
					    {Argument.mOffset, Argument.mSize, Argument.mAlignment, Kind});
					if (Kind != EArdaCudaModuleArgumentKind::Value)
					{
						// The ABI alignment describes the pointer's storage, independent of its pointee.
						Desc.mPatches.push_back({Binding++, Argument.mOffset, 1});
					}
				}

				Desc.mModule.mFormat =
				    Binary.mFormat == "ptx" ? EArdaCudaModuleFormat::Ptx : EArdaCudaModuleFormat::Cubin;
				Desc.mModule.mImage = Binary.mBytes;
				Desc.mModule.mBuild.mIdentity = "ArdaNativeComputePlugin";
				for (const uint32_t Target : Binary.mAttributes)
				{
					Desc.mModule.mBuild.mArchitectures.push_back({Target >> 1, bool(Target & 1)});
				}
				return CreateArdaNativeCudaSource(eastl::move(Desc));
			}

			FArdaRHIStatus CheckSupport(const FArdaNativeComputeContext& Context,
			    const FArdaNativeOperandDesc& Operand,
			    const IArdaNativeKernelSource& Source) const override
			{
				const auto* CudaSource = dynamic_cast<const FArdaNativeCudaSource*>(&Source);
				if (!Context.mDevice)
				{
					return Invalid("CUDA support queries require a device.");
				}
				if (!CudaSource)
				{
					return Unsupported(
					    "The CUDA provider needs source metadata created by CreateArdaNativeCudaSource.");
				}
				auto Support = GetExecutionCapabilities(Context);
				if (!Support)
				{
					return eastl::move(Support.mStatus);
				}
				const auto& Capabilities = Support.mValue;
				for (const auto& Slot : Operand.mResources)
				{
					if (Slot.mType == EArdaRHIResourceType::Buffer)
					{
						continue;
					}
					if (Slot.mType != EArdaRHIResourceType::Texture)
					{
						return Unsupported("CUDA supports buffer and surface slots.");
					}
					if (!Capabilities.mbSurfaceAccess)
					{
						return Unsupported(Capabilities.mSurfaceUnavailableReason.c_str());
					}
					if (Slot.mFormat != EArdaRHIFormat::Unknown && !GetArdaCudaFormatInfo(Slot.mFormat).mChannels)
					{
						return Unsupported("The declared texture format cannot supply a CUDA surface.");
					}
				}

				const auto& Desc = CudaSource->mDesc;
				if (auto Status = CheckCudaAbi(Operand, Desc); !Status)
				{
					return Status;
				}
				if (Desc.mEntry)
				{
					const auto* Module = Desc.mEntry->GetModule();
					const auto& Archs = Desc.mEntry->GetBuildInfo().mArchitectures;
					if (Archs.empty())
					{
						return {};
					}
					for (const auto& Target : Archs)
					{
						const bool bVirtual =
						    Module && Module->GetDesc().mFormat == EArdaCudaModuleFormat::Ptx && !Target.mbExact;
						if (bVirtual ? Target.mComputeCapability <= Capabilities.mComputeCapability
						             : Target.Supports(Capabilities.mComputeCapability))
						{
							return {};
						}
					}
					return Unsupported("No compiled kernel artifact supports this CUDA architecture.");
				}
				return Unsupported("CUDA source requires a precompiled module entry.");
			}

			EArdaRHIResourceState GetRequiredState(const FArdaNativeResourceSlot&) const override
			{
				return EArdaRHIResourceState::UnorderedAccess;
			}

			TArdaRHIResult<FArdaNativeResourceHandoff> QueryHandoff(const FArdaNativeComputeContext& Context,
			    const FArdaNativeResourceSlot& Slot,
			    const FArdaNativeResourceView& View) const override
			{
				if (!Context.mDevice || !View.mResource || View.mResource->GetResourceType() != Slot.mType)
				{
					return {{}, Invalid("CUDA handoff requires a device and a resource of the declared type.")};
				}
				auto Support = GetExecutionCapabilities(Context);
				if (!Support)
				{
					return {{}, eastl::move(Support.mStatus)};
				}
				const auto& Capabilities = Support.mValue;

				const auto Info = GetArdaCudaResourceInfo(*View.mResource);
				if (const auto* Buffer = View.mResource ? View.mResource->AsBuffer() : nullptr)
				{
					const auto& Desc = Buffer->GetDesc();
					const auto& Range = View.mBufferRange;
					if (Range.mByteOffset >= Desc.mByteSize ||
					    (Range.mByteSize != ArdaRHIWholeBuffer &&
					        (!Range.mByteSize || Range.mByteSize > Desc.mByteSize - Range.mByteOffset)))
					{
						return {{}, Invalid("CUDA buffer byte range is out of bounds.")};
					}
					const bool bDirect =
					    Info.mbSharingEnabled && Info.mSupportedRepresentation == EArdaCudaRepresentation::LinearBuffer;
					return {{bDirect ? EArdaNativeHandoff::Direct : EArdaNativeHandoff::ConversionRequired,
					            GetRequiredState(Slot)},
					    {}};
				}
				if (const auto* Texture = View.mResource ? View.mResource->AsTexture() : nullptr)
				{
					const auto& Desc = Texture->GetDesc();
					if (View.mMipLevel >= Desc.mMipLevels)
					{
						return {{}, Invalid("CUDA surface mip is out of bounds.")};
					}
					if (!Capabilities.mbSurfaceAccess)
					{
						return {{}, Unsupported(Capabilities.mSurfaceUnavailableReason.c_str())};
					}
					if (!Capabilities.mbLayeredSurfaceAccess &&
					    (Desc.mDimension == EArdaRHITextureDimension::Texture1DArray ||
					        Desc.mDimension == EArdaRHITextureDimension::Texture2DArray))
					{
						return {{}, Unsupported("Layered CUDA surfaces are unavailable on this device.")};
					}
					const bool bDirect = Info.mbSharingEnabled &&
					    Info.mSupportedRepresentation == EArdaCudaRepresentation::Surface &&
					    (Slot.mFormat == EArdaRHIFormat::Unknown || Slot.mFormat == Desc.mFormat);
					return {{bDirect ? EArdaNativeHandoff::Direct : EArdaNativeHandoff::ConversionRequired,
					            GetRequiredState(Slot)},
					    {}};
				}
				return {{}, Unsupported("CUDA handoff requires a buffer or surface.")};
			}

			TArdaRHIResult<FArdaNativeWorkRef> Prepare(const FArdaNativeComputeContext& Context,
			    const FArdaNativeOperandDesc& Operand,
			    const IArdaNativeKernelSource& Source,
			    const FArdaNativeInvocation& Invocation,
			    const FArdaNativeLaunch& Launch) const override
			{
				const auto* CudaSource = dynamic_cast<const FArdaNativeCudaSource*>(&Source);
				if (!CudaSource || !Context.mDevice || Operand.mResources.size() != Invocation.mResources.size())
				{
					return {{},
					    Invalid("CUDA preparation requires a CUDA source, a device, and matching resource slots.")};
				}
				auto Support = GetExecutionCapabilities(Context);
				if (!Support)
				{
					return {{}, eastl::move(Support.mStatus)};
				}
				const auto& Capabilities = Support.mValue;
				auto Plan = eastl::make_shared<FArdaCudaWorkPlan>();
				Plan->mDevice = Context.mDevice;
				Plan->mQueue = Context.mQueue;
				if (const auto* Snapshot =
				        dynamic_cast<const FArdaNativeCudaDeviceContext*>(Context.mProviderContext.get());
				    Snapshot && Snapshot->mProvider == this && Snapshot->mDevice == Context.mDevice.Get())
				{
					Plan->mGraphCache = Snapshot->mGraphCache;
				}
				auto& Dispatch = Plan->mDispatch;
				Dispatch.mBindings.reserve(Invocation.mResources.size());
				for (size_t Index = 0; Index < Invocation.mResources.size(); ++Index)
				{
					const auto& View = Invocation.mResources[Index];
					const auto& Slot = Operand.mResources[Index];
					// The registry has already qualified this view with QueryHandoff.
					Dispatch.mBindings.push_back({View.mResource, Slot.mAccess, View.mBufferRange, View.mMipLevel});
				}

				auto Entry = CudaSource->ResolveEntry();
				if (!Entry)
				{
					return {{}, eastl::move(Entry.mStatus)};
				}
				auto& Kernel = Dispatch.mKernels.emplace_back();
				Kernel.mEntry = eastl::move(Entry.mValue);
				Kernel.mParameters = Invocation.mParameters;
				Kernel.mPatches = CudaSource->mDesc.mPatches;
				for (size_t Axis = 0; Axis < 3; ++Axis)
				{
					Kernel.mGridSize[Axis] = Launch.mGridSize[Axis];
					Kernel.mBlockSize[Axis] = Launch.mBlockSize[Axis];
				}
				Kernel.mSharedMemoryBytes = Launch.mSharedMemoryBytes;
				if (auto Status = ValidateArdaCudaKernels(Dispatch.mKernels, Dispatch.mBindings.size(), Capabilities);
				    !Status)
				{
					return {{}, eastl::move(Status)};
				}

				for (const auto& Patch : Kernel.mPatches)
				{
					const auto& Slot = Operand.mResources[Patch.mBindingIndex];
					const auto& Binding = Dispatch.mBindings[Patch.mBindingIndex];
					if (Slot.mType == EArdaRHIResourceType::Buffer &&
					    Binding.mBufferRange.mByteOffset % Patch.mAlignment)
					{
						return {{}, Invalid("CUDA buffer byte offset does not satisfy its argument alignment.")};
					}
				}
				return {eastl::make_shared<FArdaNativeCudaWork>(eastl::move(Plan)), {}};
			}

			FArdaRHIStatus PrepareDefaultGraphicsToNative(const FArdaNativeConversionContext& Context,
			    FArdaNativeConversion& Conversion) const override
			{
				return PrepareArdaCudaGraphicsToNative(Context, Conversion);
			}

			FArdaRHIStatus PrepareDefaultNativeToGraphics(const FArdaNativeConversionContext& Context,
			    FArdaNativeConversion& Conversion) const override
			{
				return PrepareArdaCudaNativeToGraphics(Context, Conversion);
			}

			FArdaRHIStatus RecordBatch(IArdaRHICommandList& Commands,
			    const eastl::vector<FArdaNativeWorkRef>& Works) const override
			{
				eastl::vector<FArdaCudaDispatch> Dispatches;
				Dispatches.reserve(Works.size());
				eastl::shared_ptr<FArdaCudaGraphCache> GraphCache;
				for (const auto& Work : Works)
				{
					const auto* CudaWork = dynamic_cast<const FArdaNativeCudaWork*>(Work.get());
					if (!CudaWork)
					{
						return Invalid("CUDA batches require work prepared by a CUDA provider.");
					}
					if (auto Status = CudaWork->CheckCommandList(Commands); !Status)
					{
						return Status;
					}
					if (!GraphCache && CudaWork->mPlan->mGraphCache)
					{
						GraphCache = CudaWork->mPlan->mGraphCache;
					}
					Dispatches.push_back(CudaWork->mPlan->mDispatch);
				}
				if (GraphCache && !Dispatches.empty())
				{
					auto Batch = eastl::make_shared<FArdaCudaGraphBatch>();
					Batch->mCache = eastl::move(GraphCache);
					for (auto& Dispatch : Dispatches)
					{
						for (const auto& Binding : Dispatch.mBindings)
						{
							Batch->mResources.push_back(Binding.mResource);
						}
						Dispatch.mKernels.front().mGraphBatch = Batch;
					}
				}
				return DispatchArdaCudaSequence(Commands, Dispatches);
			}

		private:
			TArdaRHIResult<FArdaCudaCapabilities> GetExecutionCapabilities(
			    const FArdaNativeComputeContext& Context) const
			{
				if (const auto* Snapshot =
				        dynamic_cast<const FArdaNativeCudaDeviceContext*>(Context.mProviderContext.get());
				    Snapshot && Snapshot->mProvider == this && Snapshot->mDevice == Context.mDevice.Get())
				{
					return {Snapshot->mCapabilities,
					    CheckCudaQueue(Snapshot->mCapabilities.mLaunchMode, Context.mQueue)};
				}
				auto Capabilities = GetArdaCudaCapabilities(*Context.mDevice);
				if (auto Status = CheckDeviceMode(*Context.mDevice, Capabilities); !Status)
				{
					return {{}, eastl::move(Status)};
				}
				auto Status = CheckCudaQueue(Capabilities.mLaunchMode, Context.mQueue);
				return {eastl::move(Capabilities), eastl::move(Status)};
			}

			FArdaRHIStatus CheckDeviceMode(const IArdaRHIDevice&, const FArdaCudaCapabilities& Capabilities) const
			{
				if (!Capabilities)
				{
					return Unsupported(Capabilities.mUnavailableReason.c_str());
				}
				return mCheckMode ? mCheckMode(Capabilities.mLaunchMode) : FArdaRHIStatus{};
			}

			FArdaNativeProviderDesc mDesc;
			FArdaCudaModeCheck mCheckMode;
		};

		TArdaRHIResult<FArdaNativeResourceView> AllocateCudaStage(IArdaRHIDevice& Device,
		    const FArdaNativeResourceSlot& Slot,
		    const FArdaNativeResourceView& Graphics)
		{
			using namespace native_provider_detail;
			if (Slot.mType == EArdaRHIResourceType::Texture)
			{
				return CreateStagingTexture(Device,
				    Graphics,
				    Slot,
				    EArdaRHITextureUsage::ShaderResource | EArdaRHITextureUsage::UnorderedAccess,
				    true);
			}
			if (Slot.mType != EArdaRHIResourceType::Buffer)
			{
				return {{}, UnsupportedCopy("CUDA stages a linear buffer or a surface.")};
			}
			if (const auto* Texture = Graphics.mResource ? Graphics.mResource->AsTexture() : nullptr)
			{
				if (Texture->GetDesc().mArraySize != 1)
				{
					return {{}, UnsupportedCopy("One pitched CUDA buffer represents one texture mip or 3D region.")};
				}
				auto Buffer = CreateArdaCudaTextureBuffer(Device, Texture->GetDesc(), TextureSlice(Graphics));
				if (!Buffer)
				{
					return {{}, eastl::move(Buffer.mStatus)};
				}
				const auto Bytes = Buffer.mValue.mBuffer->GetDesc().mByteSize;
				return {{eastl::move(Buffer.mValue.mBuffer), {0, Bytes}}, {}};
			}
			return CreateStagingBuffer(Device,
			    Graphics,
			    EArdaRHIBufferUsage::ShaderResource | EArdaRHIBufferUsage::UnorderedAccess,
			    true);
		}

		FArdaRHIStatus CheckCudaConversionProvider(const FArdaNativeConversionContext& Context)
		{
			const auto& Id = Context.mProvider.GetDesc().mId;
			return Id == ArdaNativeCudaProviderId || Id == ArdaNativeCudaInGraphicsProviderId
			    ? FArdaRHIStatus{}
			    : Unsupported("CUDA conversion helpers require a CUDA or CiG provider.");
		}
	}

	FArdaRHIStatus PrepareArdaCudaGraphicsToNative(const FArdaNativeConversionContext& Context,
	    FArdaNativeConversion& Conversion)
	{
		auto Status = CheckCudaConversionProvider(Context);
		return Status ? native_provider_detail::StageGraphicsToNative(Context, Conversion, &AllocateCudaStage) : Status;
	}

	FArdaRHIStatus PrepareArdaCudaNativeToGraphics(const FArdaNativeConversionContext& Context,
	    FArdaNativeConversion& Conversion)
	{
		auto Status = CheckCudaConversionProvider(Context);
		return Status ? native_provider_detail::StageNativeToGraphics(Context, Conversion) : Status;
	}

	void UseArdaNativeCudaResources(FArdaNativeOperand& Operand)
	{
		Operand.mGraphicsToNative = PrepareArdaCudaGraphicsToNative;
		Operand.mNativeToGraphics = PrepareArdaCudaNativeToGraphics;
	}

	eastl::shared_ptr<const IArdaNativeComputeProvider> CreateArdaNativeCudaProvider(
	    eastl::vector<eastl::string> GraphicsApis)
	{
		if (GraphicsApis.empty())
		{
			GraphicsApis = {"*"};
		}
		return eastl::make_shared<FArdaNativeCudaProvider>(ArdaNativeCudaProviderId,
		    eastl::move(GraphicsApis),
		    nullptr);
	}

	eastl::shared_ptr<const IArdaNativeComputeProvider> CreateArdaNativeCudaInGraphicsProvider()
	{
		return eastl::make_shared<FArdaNativeCudaProvider>(ArdaNativeCudaInGraphicsProviderId,
		    eastl::vector<eastl::string>{"*"},
		    CheckCudaInGraphicsMode);
	}

	namespace
	{
		EArdaNativePluginStatus SelectTransferPluginKernel(const FArdaNativePluginSelectInputV1* Input,
		    FArdaNativePluginSelectionV1* OutSelection)
		{
			if (!Input || !OutSelection)
			{
				return EArdaNativePluginStatus::InvalidArgument;
			}
			OutSelection->mBinaryIndex = 0;
			OutSelection->mLaunch = Input->mDefaultLaunch;
			return EArdaNativePluginStatus::Ok;
		}
	}

	FArdaRHIStatus RegisterArdaCudaNativeComputeProvider(FArdaNativeComputeRegistry& Registry)
	{
		static constexpr uint8_t TransferKernels[] = {
#include "ArdaModelTransferLibrary.inl"
		};
		static const auto Assets = LoadArdaNativeKernelLibrary(TransferKernels, sizeof(TransferKernels));
		if (!Assets)
		{
			return Assets;
		}
		static const auto Provider = CreateArdaNativeCudaProvider({"*"});
		if (auto Status = Registry.RegisterProvider(Provider); !Status)
		{
			return Status;
		}

		static const auto FillBinary =
		    FindArdaNativeKernelBinary({"arda-model-transfers-v1", "cuda", "fill", "fill-v1"});
		static const auto CopyBinary =
		    FindArdaNativeKernelBinary({"arda-model-transfers-v1", "cuda", "copy", "copy-v1"});
		if (!FillBinary)
		{
			return FillBinary.mStatus;
		}
		if (!CopyBinary)
		{
			return CopyBinary.mStatus;
		}

		static const char* const Providers[] = {ArdaNativeCudaInGraphicsProviderId, ArdaNativeCudaProviderId};
		static const char* const FillFunctionalities[] = {"buffer-fill", "memory-transfer"};
		static const char* const CopyFunctionalities[] = {"buffer-copy", "memory-transfer"};

		static const FArdaNativePluginSlotDescV1 FillSlots[] = {
		    {"Destination", EArdaNativePluginResourceKind::Buffer, EArdaNativePluginAccess::Write, 0, nullptr}};
		static const FArdaNativePluginArgLayoutV1 FillArgs[] = {{0, 8, 8, EArdaNativePluginArgKind::Buffer},
		    {8, 8, 8, EArdaNativePluginArgKind::Value},
		    {16, 4, 4, EArdaNativePluginArgKind::Value}};
		static const FArdaNativePluginBinaryDescV1 FillBinaries[] = {{"fill.ptx",
		    "*",
		    FillBinary.mValue->mFormat.c_str(),
		    50,
		    0,
		    FillBinary.mValue->mEntryPoint.c_str(),
		    FillBinary.mValue->mBytes.data(),
		    FillBinary.mValue->mBytes.size(),
		    FillBinary.mValue->mAttributes.data(),
		    static_cast<uint32_t>(FillBinary.mValue->mAttributes.size())}};

		static const FArdaNativePluginSlotDescV1 CopySlots[] = {
		    {"Source", EArdaNativePluginResourceKind::Buffer, EArdaNativePluginAccess::Read, 0, nullptr},
		    {"Destination", EArdaNativePluginResourceKind::Buffer, EArdaNativePluginAccess::Write, 0, nullptr}};
		static const FArdaNativePluginArgLayoutV1 CopyArgs[] = {{0, 8, 8, EArdaNativePluginArgKind::Buffer},
		    {8, 8, 8, EArdaNativePluginArgKind::Buffer},
		    {16, 8, 8, EArdaNativePluginArgKind::Value}};
		static const FArdaNativePluginBinaryDescV1 CopyBinaries[] = {{"copy.ptx",
		    "*",
		    CopyBinary.mValue->mFormat.c_str(),
		    50,
		    0,
		    CopyBinary.mValue->mEntryPoint.c_str(),
		    CopyBinary.mValue->mBytes.data(),
		    CopyBinary.mValue->mBytes.size(),
		    CopyBinary.mValue->mAttributes.data(),
		    static_cast<uint32_t>(CopyBinary.mValue->mAttributes.size())}};

		static const FArdaNativePluginOperatorDescV1 Operators[] = {{"arda.runtime.fill.v1",
		                                                                "CUDA Runtime Fill",
		                                                                "Fill a linear GPU buffer with a 32-bit word.",
		                                                                "fill-v1",
		                                                                FillFunctionalities,
		                                                                2,
		                                                                24,
		                                                                8,
		                                                                FillSlots,
		                                                                1,
		                                                                FillArgs,
		                                                                3,
		                                                                nullptr,
		                                                                0,
		                                                                nullptr,
		                                                                0,
		                                                                nullptr,
		                                                                0,
		                                                                0,
		                                                                Providers,
		                                                                2,
		                                                                FillBinaries,
		                                                                1,
		                                                                SelectTransferPluginKernel,
		                                                                nullptr,
		                                                                0,
		                                                                nullptr},
		    {"arda.runtime.copy.v1",
		        "CUDA Runtime Copy",
		        "Copy a linear GPU buffer region.",
		        "copy-v1",
		        CopyFunctionalities,
		        2,
		        24,
		        8,
		        CopySlots,
		        2,
		        CopyArgs,
		        3,
		        nullptr,
		        0,
		        nullptr,
		        0,
		        nullptr,
		        0,
		        0,
		        Providers,
		        2,
		        CopyBinaries,
		        1,
		        SelectTransferPluginKernel,
		        nullptr,
		        0,
		        nullptr}};

		static const FArdaNativeComputePluginDescriptorV1 Plugin{ARDA_NATIVE_COMPUTE_PLUGIN_ABI_VERSION,
		    sizeof(FArdaNativeComputePluginDescriptorV1),
		    "arda.builtin.cuda-transfers",
		    "1.0.0",
		    Operators,
		    2,
		    nullptr};
		return Registry.RegisterPlugin(&Plugin);
	}

	FArdaRHIStatus RegisterArdaCiGNativeComputeProvider(FArdaNativeComputeRegistry& Registry)
	{
		static const auto Provider = CreateArdaNativeCudaInGraphicsProvider();
		return Registry.RegisterProvider(Provider);
	}

	TArdaRHIResult<eastl::shared_ptr<const IArdaNativeKernelSource>> CreateArdaNativeCudaSource(
	    FArdaNativeCudaSourceDesc Desc)
	{
		const bool bModule = !Desc.mModule.mImage.empty();
		if (int(bool(Desc.mEntry)) + int(bModule) != 1)
		{
			return {{}, Invalid("CUDA source requires exactly one precompiled module image or linked entry.")};
		}

		const char* Format = CudaLinkedFormat;
		if (bModule)
		{
			auto Module = CreateArdaCudaModule(eastl::move(Desc.mModule));
			if (!Module)
			{
				return {{}, eastl::move(Module.mStatus)};
			}
			auto Entry = CreateArdaCudaModuleKernel(eastl::move(Module.mValue), eastl::move(Desc.mModuleKernel));
			if (!Entry)
			{
				return {{}, eastl::move(Entry.mStatus)};
			}
			Desc.mEntry = eastl::move(Entry.mValue);
		}
		if (const auto* Module = Desc.mEntry ? Desc.mEntry->GetModule() : nullptr)
		{
			Format = Module->GetDesc().mFormat == EArdaCudaModuleFormat::Ptx ? "ptx" : "cubin";
		}
		return {eastl::make_shared<FArdaNativeCudaSource>(eastl::move(Desc), Format), {}};
	}
}

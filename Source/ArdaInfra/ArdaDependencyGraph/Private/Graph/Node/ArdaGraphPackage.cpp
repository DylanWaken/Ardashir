#include "Graph/Node/ArdaGraphPackage.h"

#include "FileOperations/ArdaFileOperations.h"
#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/Node/ArdaGraphArchive.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Graph/Node/ArdaRuntimeNodeDefinition.h"
#include "NativeCompute/ArdaNativeCompute.h"
#include <EASTL/algorithm.h>
#include <EASTL/unordered_map.h>
#include <EASTL/unordered_set.h>
#include <cstring>
#include <mutex>

namespace arda
{
	namespace
	{
		FArdaRHIStatus PackageInvalid(const char* Message)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message);
		}

		struct FArdaPackageBuffer
		{
			eastl::string mName;
			uint64_t mByteSize = 0;
			eastl::vector<uint8_t> mInitializer;
		};

		struct FArdaPackageArgument
		{
			uint32_t mBuffer = UINT32_MAX;
			uint64_t mOffset = 0;
			uint64_t mSize = 0;
			eastl::vector<uint8_t> mValue;
		};

		struct FArdaPackageCommand
		{
			uint8_t mKind = 0;
			uint32_t mKernel = 0;
			FArdaRuntimeNodeParameters mParameters;
			eastl::vector<FArdaPackageArgument> mArguments;
			uint32_t mSource = 0;
			uint32_t mDestination = 0;
			uint64_t mSourceOffset = 0;
			uint64_t mDestinationOffset = 0;
			uint64_t mByteSize = 0;
			eastl::vector<uint8_t> mPattern;
		};

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaPackageFillParameters)
			ARDA_NODE_PARAMETER(FArdaGraphBuffer, mDestination)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mByteOffset, 0)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mByteSize, 0)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mPattern, 0)
		ARDA_END_NODE_PARAMETER_STRUCT()

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaPackageCopyParameters)
			ARDA_NODE_PARAMETER(FArdaGraphBuffer, mSource)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mSourceOffset, 0)
			ARDA_NODE_PARAMETER(FArdaGraphBuffer, mDestination)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mDestinationOffset, 0)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(uint64_t, mByteSize, 0)
		ARDA_END_NODE_PARAMETER_STRUCT()

		void EnsurePackageTransferOperands()
		{
			static std::once_flag Registered;
			std::call_once(Registered,
			    []()
			    {
				    auto& Registry = GetArdaNativeComputeRegistry();
				    FArdaNativeShaderFallback FillFallback;
				    FillFallback.mRoute = EArdaNativeComputeRoute::ComputeShader;
				    FillFallback.mPrepare =
				        [](const FArdaNativeComputeContext&,
				            const FArdaNativeInvocation& Invocation) -> TArdaRHIResult<FArdaNativeWorkRef>
				    {
					    auto* Dst = Invocation.mResources[0].mResource ? Invocation.mResources[0].mResource->AsBuffer()
					                                                   : nullptr;
					    if (!Dst || Invocation.mParameters.size() != 24)
					    {
						    return {{},
						        PackageInvalid("Package fill fallback requires a valid buffer and parameters.")};
					    }
					    uint64_t Count = 0;
					    uint32_t Pattern = 0;
					    std::memcpy(&Count, Invocation.mParameters.data() + 8, sizeof(Count));
					    std::memcpy(&Pattern, Invocation.mParameters.data() + 16, sizeof(Pattern));
					    const auto Range = Invocation.mResources[0].mBufferRange.Resolve(Dst->GetDesc());
					    const uint64_t Offset = Range.mByteOffset;
					    FArdaRHIBufferRef DstRef(Dst);
					    return {MakeArdaNativeWork(
					                [DstRef, Offset, Count, Pattern](IArdaRHICommandList& Commands) -> FArdaRHIStatus
					                {
						                if (!Count)
						                {
							                return {};
						                }
						                if (auto Status =
						                        Commands.SetBufferState(*DstRef, EArdaRHIResourceState::CopyDest);
						                    !Status)
						                {
							                return Status;
						                }
						                constexpr uint64_t ChunkCap = 65536;
						                const uint64_t ChunkSize = eastl::min(Count, ChunkCap);
						                eastl::vector<uint8_t> Chunk(static_cast<size_t>(ChunkSize));
						                for (uint64_t I = 0; I < ChunkSize; ++I)
						                {
							                Chunk[static_cast<size_t>(I)] =
							                    static_cast<uint8_t>(Pattern >> ((I & 3u) * 8u));
						                }
						                uint64_t Written = 0;
						                while (Written < Count)
						                {
							                const uint64_t Step = eastl::min(ChunkSize, Count - Written);
							                if (auto Status = Commands.WriteBuffer(*DstRef,
							                        Chunk.data(),
							                        static_cast<size_t>(Step),
							                        Offset + Written);
							                    !Status)
							                {
								                return Status;
							                }
							                Written += Step;
						                }
						                return Commands.SetBufferState(*DstRef, EArdaRHIResourceState::UnorderedAccess);
					                }),
					        {}};
				    };
				    if (Registry.FindOperand("arda.runtime.fill.v1"))
				    {
					    (void)Registry.AttachOperandFallback("arda.runtime.fill.v1",
					        "fill-v1",
					        eastl::move(FillFallback));
				    }
				    else
				    {
					    FArdaNativeOperand Op;
					    Op.mId = "arda.runtime.fill.v1";
					    Op.mSignature = "fill-v1";
					    Op.mParameterSize = 24;
					    Op.mResources = {{"Destination", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Write}};
					    UseArdaNativeDirectResources(Op);
					    Op.mFallback = eastl::move(FillFallback);
					    (void)Registry.RegisterOperand(eastl::move(Op));
				    }

				    FArdaNativeShaderFallback CopyFallback;
				    CopyFallback.mRoute = EArdaNativeComputeRoute::ComputeShader;
				    CopyFallback.mPrepare =
				        [](const FArdaNativeComputeContext& Context,
				            const FArdaNativeInvocation& Invocation) -> TArdaRHIResult<FArdaNativeWorkRef>
				    {
					    auto* Src = Invocation.mResources[0].mResource ? Invocation.mResources[0].mResource->AsBuffer()
					                                                   : nullptr;
					    auto* Dst = Invocation.mResources[1].mResource ? Invocation.mResources[1].mResource->AsBuffer()
					                                                   : nullptr;
					    if (!Src || !Dst || !Context.mDevice || Invocation.mParameters.size() != 24)
					    {
						    return {{},
						        PackageInvalid(
						            "Package copy fallback requires valid buffers, device, and parameters.")};
					    }
					    uint64_t Count = 0;
					    std::memcpy(&Count, Invocation.mParameters.data() + 16, sizeof(Count));
					    const auto SrcRange = Invocation.mResources[0].mBufferRange.Resolve(Src->GetDesc());
					    const auto DstRange = Invocation.mResources[1].mBufferRange.Resolve(Dst->GetDesc());
					    FArdaRHIBufferDesc ScratchDesc;
					    ScratchDesc.mByteSize = eastl::max<uint64_t>(Count, 4);
					    ScratchDesc.mUsage = EArdaRHIBufferUsage::None;
					    ScratchDesc.mInitialState = EArdaRHIResourceState::CopyDest;
					    ScratchDesc.mDebugName = "arda.package.copy-scratch";
					    auto Scratch = Context.mDevice->CreateBuffer(ScratchDesc);
					    if (!Scratch)
					    {
						    return {{}, eastl::move(Scratch.mStatus)};
					    }
					    FArdaRHIBufferRef SrcRef(Src);
					    FArdaRHIBufferRef DstRef(Dst);
					    return {
					        MakeArdaNativeWork(
					            [SrcRef,
					                DstRef,
					                ScratchBuf = eastl::move(Scratch.mValue),
					                SrcOffset = SrcRange.mByteOffset,
					                DstOffset = DstRange.mByteOffset,
					                Count](IArdaRHICommandList& Commands) -> FArdaRHIStatus
					            {
						            if (!Count)
						            {
							            return {};
						            }
						            if (auto Status =
						                    Commands.SetBufferState(*SrcRef, EArdaRHIResourceState::CopySource);
						                !Status)
						            {
							            return Status;
						            }
						            if (auto Status = Commands.CopyBuffer(*ScratchBuf, 0, *SrcRef, SrcOffset, Count);
						                !Status)
						            {
							            return Status;
						            }
						            if (auto Status =
						                    Commands.SetBufferState(*ScratchBuf, EArdaRHIResourceState::CopySource);
						                !Status)
						            {
							            return Status;
						            }
						            if (auto Status = Commands.SetBufferState(*DstRef, EArdaRHIResourceState::CopyDest);
						                !Status)
						            {
							            return Status;
						            }
						            if (auto Status = Commands.CopyBuffer(*DstRef, DstOffset, *ScratchBuf, 0, Count);
						                !Status)
						            {
							            return Status;
						            }
						            if (SrcRef.Get() != DstRef.Get())
						            {
							            if (auto Status = Commands.SetBufferState(*SrcRef,
							                    EArdaRHIResourceState::UnorderedAccess);
							                !Status)
							            {
								            return Status;
							            }
						            }
						            return Commands.SetBufferState(*DstRef, EArdaRHIResourceState::UnorderedAccess);
					            }),
					        {}};
				    };
				    if (Registry.FindOperand("arda.runtime.copy.v1"))
				    {
					    (void)Registry.AttachOperandFallback("arda.runtime.copy.v1",
					        "copy-v1",
					        eastl::move(CopyFallback));
				    }
				    else
				    {
					    FArdaNativeOperand Op;
					    Op.mId = "arda.runtime.copy.v1";
					    Op.mSignature = "copy-v1";
					    Op.mParameterSize = 24;
					    Op.mResources = {{"Source", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read},
					        {"Destination", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Write}};
					    UseArdaNativeDirectResources(Op);
					    Op.mFallback = eastl::move(CopyFallback);
					    (void)Registry.RegisterOperand(eastl::move(Op));
				    }
			    });
		}

		class FArdaPackageFillNode final
		    : public TArdaNodeDefinition<FArdaPackageFillNode, FArdaPackageFillParameters, EArdaNodeType::Native>
		{
		public:
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"arda.runtime.fill.v1", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState&)
			{
				FArdaDependencyNodeDesc Desc;
				FArdaDependencyAccess Access;
				Access.mResource = Parameters.mDestination.GetHandle();
				Access.mAccess = EArdaDependencyAccess::Write;
				Access.mState = EArdaRHIResourceState::UnorderedAccess;
				Access.mBufferRange = {Parameters.mByteOffset, Parameters.mByteSize};
				Desc.mAccesses.push_back(Access);
				return Desc;
			}

			static TArdaRHIResult<EArdaNativeExecutionMode> SelectNativeExecutionMode(
			    const FArdaNativeComputeContext& Context,
			    eastl::string& OutProviderId)
			{
				EnsurePackageTransferOperands();
				return GetArdaNativeComputeRegistry().QueryExecutionMode("arda.runtime.fill.v1",
				    Context,
				    &OutProviderId);
			}

			static TArdaRHIResult<FArdaNativeComputePlan> PrepareNative(FArdaDependencyExecutionContext& Context,
			    const FArdaParameters& Parameters,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				EnsurePackageTransferOperands();
				auto Buffer = Context.GetBuffer(Parameters.mDestination);
				if (!Buffer)
				{
					return {{}, PackageInvalid("Package fill destination buffer is missing.")};
				}
				FArdaNativeInvocation Invocation;
				Invocation.mResources = {{Buffer, {Parameters.mByteOffset, Parameters.mByteSize}}};
				Invocation.mParameters.assign(24, 0);
				std::memcpy(Invocation.mParameters.data() + 8, &Parameters.mByteSize, sizeof(Parameters.mByteSize));
				std::memcpy(Invocation.mParameters.data() + 16, &Parameters.mPattern, sizeof(Parameters.mPattern));
				Invocation.mLaunch.mGridSize[0] = uint32_t((Parameters.mByteSize - 1) / 256 + 1);
				Invocation.mLaunch.mBlockSize[0] = 256;
				return Context.PrepareNativeCompute(GetArdaNativeComputeRegistry(),
				    "arda.runtime.fill.v1",
				    Invocation,
				    EArdaNativeComputePreference::PreferNative);
			}
		};

		class FArdaPackageCopyNode final
		    : public TArdaNodeDefinition<FArdaPackageCopyNode, FArdaPackageCopyParameters, EArdaNodeType::Native>
		{
		public:
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"arda.runtime.copy.v1", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState&)
			{
				FArdaDependencyNodeDesc Desc;
				FArdaDependencyAccess Read;
				Read.mResource = Parameters.mSource.GetHandle();
				Read.mAccess = EArdaDependencyAccess::Read;
				Read.mState = EArdaRHIResourceState::UnorderedAccess;
				Read.mBufferRange = {Parameters.mSourceOffset, Parameters.mByteSize};
				FArdaDependencyAccess Write;
				Write.mResource = Parameters.mDestination.GetHandle();
				Write.mAccess = EArdaDependencyAccess::Write;
				Write.mState = EArdaRHIResourceState::UnorderedAccess;
				Write.mBufferRange = {Parameters.mDestinationOffset, Parameters.mByteSize};
				Desc.mAccesses.push_back(Read);
				Desc.mAccesses.push_back(Write);
				return Desc;
			}

			static TArdaRHIResult<EArdaNativeExecutionMode> SelectNativeExecutionMode(
			    const FArdaNativeComputeContext& Context,
			    eastl::string& OutProviderId)
			{
				EnsurePackageTransferOperands();
				return GetArdaNativeComputeRegistry().QueryExecutionMode("arda.runtime.copy.v1",
				    Context,
				    &OutProviderId);
			}

			static TArdaRHIResult<FArdaNativeComputePlan> PrepareNative(FArdaDependencyExecutionContext& Context,
			    const FArdaParameters& Parameters,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				EnsurePackageTransferOperands();
				auto Src = Context.GetBuffer(Parameters.mSource);
				auto Dst = Context.GetBuffer(Parameters.mDestination);
				if (!Src || !Dst)
				{
					return {{}, PackageInvalid("Package copy source or destination buffer is missing.")};
				}
				FArdaNativeInvocation Invocation;
				Invocation.mResources = {{Src, {Parameters.mSourceOffset, Parameters.mByteSize}},
				    {Dst, {Parameters.mDestinationOffset, Parameters.mByteSize}}};
				Invocation.mParameters.assign(24, 0);
				std::memcpy(Invocation.mParameters.data() + 16, &Parameters.mByteSize, sizeof(Parameters.mByteSize));
				Invocation.mLaunch.mGridSize[0] = uint32_t((Parameters.mByteSize - 1) / 256 + 1);
				Invocation.mLaunch.mBlockSize[0] = 256;
				return Context.PrepareNativeCompute(GetArdaNativeComputeRegistry(),
				    "arda.runtime.copy.v1",
				    Invocation,
				    EArdaNativeComputePreference::PreferNative);
			}
		};

		const FArdaPackageFillNode PackageFillNode;
		const FArdaPackageCopyNode PackageCopyNode;
	}

	struct FArdaGraphPackage::FArdaImpl
	{
		eastl::string mName;
		eastl::vector<FArdaPackageBuffer> mBuffers;
		eastl::vector<FArdaGraphPackageTensor> mTensors;
		eastl::vector<FArdaGraphPackageStateSlot> mStateSlots;
		eastl::vector<FArdaRuntimeNodeDesc> mKernels;
		eastl::vector<eastl::shared_ptr<const FArdaDependencyNodeExecutable>> mDefinitions;
		eastl::vector<FArdaPackageCommand> mCommands;

		bool HasRange(uint32_t Buffer, uint64_t Offset, uint64_t Size) const
		{
			return Buffer < mBuffers.size() && Size && Offset <= mBuffers[Buffer].mByteSize &&
			    Size <= mBuffers[Buffer].mByteSize - Offset;
		}

		FArdaRHIStatus Validate() const
		{
			if (mName.empty() || mBuffers.empty() || mCommands.empty())
			{
				return PackageInvalid("A compiled package requires a name, storage and an execution program.");
			}
			eastl::unordered_set<eastl::string> Names;
			for (const auto& Buffer : mBuffers)
			{
				if (Buffer.mName.empty() || !Names.insert(Buffer.mName).second || !Buffer.mByteSize ||
				    Buffer.mInitializer.size() > Buffer.mByteSize)
				{
					return PackageInvalid("Package buffer names, capacities or initializers are invalid.");
				}
			}
			Names.clear();
			eastl::unordered_set<uint32_t> StateBuffers;
			for (const auto& Slot : mStateSlots)
			{
				if (Slot.mName.empty() || !Names.insert(Slot.mName).second || Slot.mBuffer >= mBuffers.size() ||
				    !StateBuffers.insert(Slot.mBuffer).second || !mBuffers[Slot.mBuffer].mInitializer.empty())
				{
					return PackageInvalid("Model state slots require unique names and separate uninitialized storage.");
				}
				const auto Contiguous = MakeArdaContiguousTensorDesc(Slot.mDesc.mDataType, Slot.mDesc.mDimensions);
				const auto Range = GetArdaRHITensorByteRange(Slot.mDesc);
				if (!Contiguous || Slot.mDesc != Contiguous.mValue || !Range || !Range.mValue.mByteSize ||
				    Range.mValue.mByteSize != mBuffers[Slot.mBuffer].mByteSize)
				{
					return PackageInvalid(
					    "Model state slots require dense contiguous tensors spanning their entire buffer.");
				}
			}
			const auto IsImmutable = [&](uint32_t Buffer)
			{
				return !mBuffers[Buffer].mInitializer.empty() || StateBuffers.find(Buffer) != StateBuffers.end();
			};
			Names.clear();
			for (const auto& Tensor : mTensors)
			{
				if (Tensor.mName.empty() || !Names.insert(Tensor.mName).second || Tensor.mRole > 3 ||
				    Tensor.mBuffer >= mBuffers.size())
				{
					return PackageInvalid("Package tensor interface is invalid.");
				}
				if (auto Status = ValidateArdaRHITensorDesc(Tensor.mDesc,
				        mBuffers[Tensor.mBuffer].mByteSize,
				        bool(Tensor.mRole & 2));
				    !Status)
				{
					return Status;
				}
				if (Tensor.mRole && IsImmutable(Tensor.mBuffer))
				{
					return PackageInvalid("Checkpoint storage cannot also be a mutable package interface.");
				}
			}
			for (const auto& Command : mCommands)
			{
				if (Command.mKind == 0)
				{
					if (Command.mKernel >= mKernels.size() ||
					    Command.mArguments.size() != mKernels[Command.mKernel].mArguments.size())
					{
						return PackageInvalid("Package dispatch references an invalid kernel or argument list.");
					}
					for (size_t Axis = 0; Axis < 3; ++Axis)
					{
						if (!Command.mParameters.mGrid[Axis] || !Command.mParameters.mBlock[Axis])
						{
							return PackageInvalid("Package dispatch has invalid launch dimensions.");
						}
					}
					for (size_t Index = 0; Index < Command.mArguments.size(); ++Index)
					{
						const auto& Argument = Command.mArguments[Index];
						const auto& Kernel = mKernels[Command.mKernel];
						const auto& Schema = Kernel.mArguments[Index];
						const auto& Abi = Kernel.mLayout.mArguments[Index];
						if (Schema.mResourceType == EArdaRHIResourceType::Buffer ||
						    (Schema.mResourceType == EArdaRHIResourceType::Count &&
						        Abi.mKind == EArdaNativeArgumentKind::Buffer))
						{
							if (!HasRange(Argument.mBuffer, Argument.mOffset, Argument.mSize) ||
							    !Argument.mValue.empty())
							{
								return PackageInvalid("Package kernel buffer range is invalid.");
							}
							if (Schema.mAccess != EArdaComputeAccess::Read && IsImmutable(Argument.mBuffer))
							{
								return PackageInvalid("Package kernels cannot overwrite checkpoint storage.");
							}
						}
						else if (Abi.mKind != EArdaNativeArgumentKind::Value || Argument.mBuffer != UINT32_MAX ||
						    Argument.mOffset || Argument.mSize || Argument.mValue.size() != Abi.mSize)
						{
							return PackageInvalid("Package scalar argument has an incompatible ABI representation.");
						}
					}
				}
				else
				{
					if (!HasRange(Command.mDestination, Command.mDestinationOffset, Command.mByteSize) ||
					    IsImmutable(Command.mDestination) || Command.mByteSize > uint64_t(UINT32_MAX) * 256)
					{
						return PackageInvalid("Package transfer destination is invalid or immutable.");
					}
					if (Command.mKind == 1)
					{
						if (Command.mPattern.size() != 1 && Command.mPattern.size() != 2 &&
						    Command.mPattern.size() != 4)
						{
							return PackageInvalid("Package fill pattern or extent is unsupported.");
						}
					}
					else if (Command.mKind != 2 ||
					    !HasRange(Command.mSource, Command.mSourceOffset, Command.mByteSize) ||
					    (Command.mSource == Command.mDestination &&
					        Command.mSourceOffset < Command.mDestinationOffset + Command.mByteSize &&
					        Command.mDestinationOffset < Command.mSourceOffset + Command.mByteSize))
					{
						return PackageInvalid("Package copy requires nonoverlapping valid buffer ranges.");
					}
				}
			}
			return {};
		}
	};

	const FArdaGraphTensor* FArdaGraphPackageInvocation::Find(const eastl::string& Name) const
	{
		const auto Found = eastl::find_if(mBindings.begin(),
		    mBindings.end(),
		    [&](const auto& Binding)
		    {
			    return Binding.mName == Name;
		    });
		return Found == mBindings.end() ? nullptr : &Found->mTensor;
	}

	FArdaGraphPackage::FArdaGraphPackage(eastl::shared_ptr<const FArdaImpl> Impl)
	    : mImpl(eastl::move(Impl))
	{
	}

	const eastl::string& FArdaGraphPackage::GetName() const noexcept
	{
		return mImpl->mName;
	}

	const eastl::vector<FArdaGraphPackageTensor>& FArdaGraphPackage::GetTensors() const noexcept
	{
		return mImpl->mTensors;
	}

	const eastl::vector<FArdaGraphPackageStateSlot>& FArdaGraphPackage::GetStateSlots() const noexcept
	{
		return mImpl->mStateSlots;
	}

	bool FArdaGraphPackage::HasStateDict() const noexcept
	{
		return eastl::all_of(mImpl->mStateSlots.begin(),
		    mImpl->mStateSlots.end(),
		    [&](const auto& Slot)
		    {
			    return mImpl->mBuffers[Slot.mBuffer].mInitializer.size() == Slot.mStorageByteSize;
		    });
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaGraphPackage>> FArdaGraphPackage::Deserialize(
	    const eastl::string& Bytes)
	{
		FArdaGraphArchiveReader Archive(Bytes);
		eastl::string Magic;
		Archive.ReadBytes(Magic, 8);
		uint32_t Version = 0;
		Archive.Read(Version);
		if (Magic != eastl::string("ARDAGPU\0", 8) || Version != 3)
		{
			return {{}, PackageInvalid("Unsupported compiled graph package format.")};
		}
		auto Impl = eastl::make_shared<FArdaImpl>();
		Archive.Read(Impl->mName);
		const auto BufferCount = Archive.ReadCount();
		for (size_t Index = 0; Index < BufferCount && Archive.GetStatus(); ++Index)
		{
			FArdaPackageBuffer Buffer;
			Archive.Fields(Buffer.mName, Buffer.mByteSize, Buffer.mInitializer);
			Impl->mBuffers.push_back(eastl::move(Buffer));
		}
		const auto TensorCount = Archive.ReadCount();
		for (size_t Index = 0; Index < TensorCount && Archive.GetStatus(); ++Index)
		{
			FArdaGraphPackageTensor Tensor;
			Archive.Fields(Tensor.mName,
			    Tensor.mBuffer,
			    Tensor.mRole,
			    Tensor.mDesc.mDataType,
			    Tensor.mDesc.mDimensions,
			    Tensor.mDesc.mStrides,
			    Tensor.mDesc.mByteOffset);
			Impl->mTensors.push_back(eastl::move(Tensor));
		}

		const auto KernelCount = Archive.ReadCount();
		for (size_t Index = 0; Index < KernelCount && Archive.GetStatus(); ++Index)
		{
			eastl::string Definition;
			Archive.Read(Definition);
			FArdaGraphArchiveReader Format(Definition);
			const auto DefinitionVersion = Format.ReadInteger(4);
			if (DefinitionVersion < 2 || DefinitionVersion > 4)
			{
				return {{}, PackageInvalid("Package kernels require a portable kernel reference.")};
			}
			auto Decoded = FArdaRuntimeNodeDefinition::Deserialize(Definition);
			if (!Decoded)
			{
				return {{}, Decoded.mStatus};
			}
			Impl->mKernels.push_back(eastl::move(Decoded.mValue));
		}
		const auto CommandCount = Archive.ReadCount();
		for (size_t Index = 0; Index < CommandCount && Archive.GetStatus(); ++Index)
		{
			FArdaPackageCommand Command;
			Archive.Read(Command.mKind);
			if (Command.mKind == 0)
			{
				Archive.Fields(Command.mKernel,
				    Command.mParameters.mGrid,
				    Command.mParameters.mBlock,
				    Command.mParameters.mSharedMemoryBytes);
				const auto ArgumentCount = Archive.ReadCount();
				for (size_t ArgumentIndex = 0; ArgumentIndex < ArgumentCount && Archive.GetStatus(); ++ArgumentIndex)
				{
					FArdaPackageArgument Argument;
					Archive.Fields(Argument.mBuffer, Argument.mOffset, Argument.mSize, Argument.mValue);
					Command.mArguments.push_back(eastl::move(Argument));
				}
			}
			else if (Command.mKind == 1)
			{
				Archive.Fields(Command.mDestination, Command.mDestinationOffset, Command.mByteSize, Command.mPattern);
			}
			else if (Command.mKind == 2)
			{
				Archive.Fields(Command.mSource,
				    Command.mSourceOffset,
				    Command.mDestination,
				    Command.mDestinationOffset,
				    Command.mByteSize);
			}
			else
			{
				return {{}, PackageInvalid("Package contains an unsupported host command.")};
			}
			Impl->mCommands.push_back(eastl::move(Command));
		}
		if (Version >= 2)
		{
			const auto SlotCount = Archive.ReadCount();
			for (size_t Index = 0; Index < SlotCount && Archive.GetStatus(); ++Index)
			{
				FArdaGraphPackageStateSlot Slot;
				Archive.Fields(Slot.mName,
				    Slot.mBuffer,
				    Slot.mDesc.mDataType,
				    Slot.mDesc.mDimensions,
				    Slot.mDesc.mStrides,
				    Slot.mDesc.mByteOffset);
				Impl->mStateSlots.push_back(eastl::move(Slot));
			}
		}
		if (auto Status = Archive.Finish(); !Status)
		{
			return {{}, eastl::move(Status)};
		}
		if (auto Status = Impl->Validate(); !Status)
		{
			return {{}, eastl::move(Status)};
		}
		for (auto& Tensor : Impl->mTensors)
		{
			Tensor.mStorageByteSize = Impl->mBuffers[Tensor.mBuffer].mByteSize;
		}
		for (auto& Slot : Impl->mStateSlots)
		{
			Slot.mStorageByteSize = Impl->mBuffers[Slot.mBuffer].mByteSize;
		}
		EnsurePackageTransferOperands();
		auto Definitions = Impl->mKernels;
		if (auto Status = FArdaRuntimeNodeDefinition::Register(Definitions); !Status)
		{
			return {{}, eastl::move(Status)};
		}
		for (size_t Index = 0; Index < Definitions.size(); ++Index)
		{
			const auto Definition = FArdaNodeRegistry::Get().Find(Definitions[Index].mName);
			const auto Expected = FArdaRuntimeNodeDefinition::Serialize(Definitions[Index]);
			if (!Definition || !Expected || Definition->mPortableDefinition != Expected.mValue)
			{
				return {{}, PackageInvalid("Package registry changed while retaining its immutable definitions.")};
			}
			Impl->mDefinitions.push_back(Definition);
		}
		// Validation descriptors are no longer needed once immutable executable definitions are retained.
		Impl->mKernels.clear();
		Impl->mKernels.shrink_to_fit();
		return {eastl::shared_ptr<const FArdaGraphPackage>(new FArdaGraphPackage(eastl::move(Impl))), {}};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaGraphPackage>> FArdaGraphPackage::Load(
	    const std::filesystem::path& Path)
	{
		eastl::string Data;
		if (fileops::ReadBinaryFile(Path, Data, FArdaGraphArchiveWriter::mMaximumBytes) !=
		    fileops::EArdaFileReadResult::Success)
		{
			return {{}, PackageInvalid("Package file is unreadable or exceeds the archive size limit.")};
		}
		AddArdaNativeKernelDirectory(std::filesystem::absolute(Path).parent_path());
		return Deserialize(Data);
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaGraphPackage>> FArdaGraphPackage::DeserializeStateDict(
	    const eastl::string& Bytes) const
	{
		FArdaGraphArchiveReader Archive(Bytes);
		eastl::string Magic;
		Archive.ReadBytes(Magic, 8);
		uint32_t Version = 0;
		Archive.Read(Version);
		if (Magic != eastl::string("ARDASTAT", 8) || Version != 1)
		{
			return {{}, PackageInvalid("Unsupported model state dictionary format.")};
		}
		const auto Count = Archive.ReadCount();
		if (Count != mImpl->mStateSlots.size())
		{
			return {{}, PackageInvalid("State dictionary keys must match every model state slot exactly.")};
		}
		eastl::unordered_map<eastl::string, size_t> SlotIndices;
		for (size_t Index = 0; Index < mImpl->mStateSlots.size(); ++Index)
		{
			SlotIndices.emplace(mImpl->mStateSlots[Index].mName, Index);
		}
		eastl::vector<eastl::vector<uint8_t>> State(Count);
		eastl::unordered_set<eastl::string> Seen;
		for (size_t Index = 0; Index < Count && Archive.GetStatus(); ++Index)
		{
			eastl::string Name;
			EArdaRHIDataType DataType = EArdaRHIDataType::Unknown;
			eastl::vector<uint64_t> Dimensions;
			eastl::vector<uint8_t> Data;
			Archive.Fields(Name, DataType, Dimensions, Data);
			if (!Archive.GetStatus())
			{
				return {{}, Archive.GetStatus()};
			}
			const auto Found = SlotIndices.find(Name);
			if (Found == SlotIndices.end() || !Seen.insert(Name).second)
			{
				return {{}, PackageInvalid("State dictionary contains an unknown or duplicate key.")};
			}
			const auto& Slot = mImpl->mStateSlots[Found->second];
			if (DataType != Slot.mDesc.mDataType || Dimensions != Slot.mDesc.mDimensions ||
			    Data.size() != Slot.mStorageByteSize)
			{
				return {{},
				    PackageInvalid(
				        "State dictionary tensor dtype, dimensions or byte count does not match the model.")};
			}
			State[Found->second] = eastl::move(Data);
		}
		if (auto Status = Archive.Finish(); !Status)
		{
			return {{}, eastl::move(Status)};
		}
		// Publish only after the whole checkpoint validates. Existing packages and graph initializers
		// keep their previous bytes, including when callers replace the result in their own handle.
		auto Impl = eastl::make_shared<FArdaImpl>(*mImpl);
		for (size_t Index = 0; Index < State.size(); ++Index)
		{
			Impl->mBuffers[Impl->mStateSlots[Index].mBuffer].mInitializer = eastl::move(State[Index]);
		}
		return {eastl::shared_ptr<const FArdaGraphPackage>(new FArdaGraphPackage(eastl::move(Impl))), {}};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaGraphPackage>> FArdaGraphPackage::LoadStateDict(
	    const std::filesystem::path& Path) const
	{
		eastl::string Data;
		if (fileops::ReadBinaryFile(Path, Data, FArdaGraphArchiveWriter::mMaximumBytes) !=
		    fileops::EArdaFileReadResult::Success)
		{
			return {{}, PackageInvalid("State dict file is unreadable or exceeds the archive size limit.")};
		}
		return DeserializeStateDict(Data);
	}

	TArdaRHIResult<FArdaGraphPackageInvocation> FArdaGraphPackage::Invoke(FArdaGraphEdit& Edit,
	    const eastl::vector<FArdaGraphPackageBinding>& Bindings,
	    eastl::string Name) const
	{
		const auto Fail = [&](FArdaRHIStatus Status) -> TArdaRHIResult<FArdaGraphPackageInvocation>
		{
			Edit.ReportError(Status);
			return {{}, eastl::move(Status)};
		};
		if (!Edit.CanRecord())
		{
			return {{}, Edit.GetStatus()};
		}
		if (!HasStateDict())
		{
			return Fail(
			    PackageInvalid("Model state is not loaded; call LoadStateDict before invoking this descriptor."));
		}
		Name = Name.empty() ? Edit.MakeName(mImpl->mName) : eastl::move(Name);
		eastl::vector<FArdaGraphBuffer> Buffers(mImpl->mBuffers.size());
		eastl::vector<uint64_t> BaseOffsets(Buffers.size(), 0);
		eastl::unordered_set<eastl::string> BoundNames;
		for (const auto& Binding : Bindings)
		{
			const auto Found = eastl::find_if(mImpl->mTensors.begin(),
			    mImpl->mTensors.end(),
			    [&](const auto& Tensor)
			    {
				    return Tensor.mName == Binding.mName && Tensor.mRole;
			    });
			if (Found == mImpl->mTensors.end() || !BoundNames.insert(Binding.mName).second ||
			    !Binding.mTensor.mBuffer || Binding.mTensor.mDesc.mDataType != Found->mDesc.mDataType ||
			    Binding.mTensor.mDesc.mDimensions != Found->mDesc.mDimensions ||
			    Binding.mTensor.mDesc.mStrides != Found->mDesc.mStrides ||
			    Binding.mTensor.mDesc.mByteOffset < Found->mDesc.mByteOffset)
			{
				return Fail(PackageInvalid("Package tensor binding has an unknown name or incompatible shape/layout."));
			}
			const auto Buffer = Found->mBuffer;
			const auto Offset = Binding.mTensor.mDesc.mByteOffset - Found->mDesc.mByteOffset;
			const auto* Resource = Edit.GetGraph().FindResource(Binding.mTensor.mBuffer.GetHandle());
			if (!Resource || Resource->mbTexture || Offset > Resource->mBuffer.mByteSize ||
			    mImpl->mBuffers[Buffer].mByteSize > Resource->mBuffer.mByteSize - Offset ||
			    (Buffers[Buffer] &&
			        (Buffers[Buffer].GetHandle() != Binding.mTensor.mBuffer.GetHandle() ||
			            BaseOffsets[Buffer] != Offset)))
			{
				return Fail(PackageInvalid("Package tensor binding has insufficient or inconsistent backing storage."));
			}
			if (auto Status = ValidateArdaRHITensorDesc(Binding.mTensor.mDesc,
			        Resource->mBuffer.mByteSize,
			        bool(Found->mRole & 2));
			    !Status)
			{
				return Fail(eastl::move(Status));
			}
			for (size_t Other = 0; Other < Buffers.size(); ++Other)
			{
				if (Other != Buffer && Buffers[Other] &&
				    Buffers[Other].GetHandle() == Binding.mTensor.mBuffer.GetHandle() &&
				    Offset < BaseOffsets[Other] + mImpl->mBuffers[Other].mByteSize &&
				    BaseOffsets[Other] < Offset + mImpl->mBuffers[Buffer].mByteSize)
				{
					return Fail(PackageInvalid("Distinct package buffers require nonoverlapping bound storage."));
				}
			}
			Buffers[Buffer] = Binding.mTensor.mBuffer;
			BaseOffsets[Buffer] = Offset;
		}
		for (const auto& Tensor : mImpl->mTensors)
		{
			if ((Tensor.mRole & 1) && BoundNames.find(Tensor.mName) == BoundNames.end())
			{
				return Fail(PackageInvalid("Package invocation is missing a required input tensor."));
			}
		}
		for (size_t Index = 0; Index < Buffers.size(); ++Index)
		{
			if (!Buffers[Index])
			{
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = mImpl->mBuffers[Index].mByteSize;
				Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource;
				Buffers[Index] = mImpl->mBuffers[Index].mInitializer.empty()
				    ? AllocateBuffer(Edit, Desc, Name + "/" + mImpl->mBuffers[Index].mName)
				    : AllocateInitializedBuffer(Edit,
				          Desc,
				          mImpl->mBuffers[Index].mInitializer,
				          Name + "/" + mImpl->mBuffers[Index].mName);
			}
		}
		FArdaGraphOperation Previous;
		for (size_t Index = 0; Index < mImpl->mCommands.size() && Edit.GetStatus(); ++Index)
		{
			const auto& Command = mImpl->mCommands[Index];
			FArdaGraphOperation Operation;
			const auto OperationName = Name + "/command" + eastl::to_string(Index);
			if (Command.mKind == 0)
			{
				auto Parameters = Command.mParameters;
				for (const auto& Argument : Command.mArguments)
				{
					FArdaRuntimeNodeArgument Value;
					Value.mValue = Argument.mValue;
					if (Argument.mBuffer != UINT32_MAX)
					{
						Value.mBuffer = Buffers[Argument.mBuffer];
						Value.mRange = {BaseOffsets[Argument.mBuffer] + Argument.mOffset, Argument.mSize};
					}
					Parameters.mArguments.push_back(eastl::move(Value));
				}
				Operation = Edit.Invoke(mImpl->mDefinitions[Command.mKernel], eastl::move(Parameters), OperationName);
			}
			else if (Command.mKind == 1)
			{
				uint32_t Pattern = 0;
				for (uint32_t Byte = 0; Byte < 4; ++Byte)
				{
					Pattern |= uint32_t(Command.mPattern[Byte % Command.mPattern.size()]) << (Byte * 8);
				}
				FArdaPackageFillParameters Parameters;
				Parameters.mDestination = Buffers[Command.mDestination];
				Parameters.mByteOffset = BaseOffsets[Command.mDestination] + Command.mDestinationOffset;
				Parameters.mByteSize = Command.mByteSize;
				Parameters.mPattern = Pattern;
				Operation = FArdaPackageFillNode::Invoke(Edit, eastl::move(Parameters), OperationName);
			}
			else if (Buffers[Command.mSource].GetHandle() != Buffers[Command.mDestination].GetHandle())
			{
				FArdaMemoryCopyBufferParameters Parameters;
				Parameters.mSource = Buffers[Command.mSource].GetHandle();
				Parameters.mDestination = Buffers[Command.mDestination].GetHandle();
				Parameters.mSourceOffset = BaseOffsets[Command.mSource] + Command.mSourceOffset;
				Parameters.mDestinationOffset = BaseOffsets[Command.mDestination] + Command.mDestinationOffset;
				Parameters.mByteSize = Command.mByteSize;
				Operation = CopyBuffer(Edit, eastl::move(Parameters), OperationName);
			}
			else
			{
				FArdaPackageCopyParameters Parameters;
				Parameters.mSource = Buffers[Command.mSource];
				Parameters.mSourceOffset = BaseOffsets[Command.mSource] + Command.mSourceOffset;
				Parameters.mDestination = Buffers[Command.mDestination];
				Parameters.mDestinationOffset = BaseOffsets[Command.mDestination] + Command.mDestinationOffset;
				Parameters.mByteSize = Command.mByteSize;
				Operation = FArdaPackageCopyNode::Invoke(Edit, eastl::move(Parameters), OperationName);
			}
			if (Previous && Operation)
			{
				Edit.Order(Previous, Operation);
			}
			Previous = Operation;
		}
		if (!Edit.GetStatus())
		{
			return {{}, Edit.GetStatus()};
		}
		FArdaGraphPackageInvocation Result;
		for (const auto& Tensor : mImpl->mTensors)
		{
			if (Tensor.mRole)
			{
				auto Desc = Tensor.mDesc;
				Desc.mByteOffset += BaseOffsets[Tensor.mBuffer];
				Result.mBindings.push_back({Tensor.mName, {Buffers[Tensor.mBuffer], eastl::move(Desc)}});
			}
		}
		return {eastl::move(Result), {}};
	}
}

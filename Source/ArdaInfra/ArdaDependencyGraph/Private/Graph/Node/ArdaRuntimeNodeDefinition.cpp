#include "Graph/Node/ArdaRuntimeNodeDefinition.h"

#include "Graph/Node/ArdaDependencyKey.h"
#include "Inductor/Runtime/ArdaDependencyExecutionContext.h"
#include "Inductor/Runtime/ArdaInductorRuntime.h"
#include "NativeCompute/ArdaNativeCompute.h"
#include <EASTL/algorithm.h>
#include <EASTL/unordered_set.h>
#include <cstring>

namespace arda
{
	namespace
	{
		constexpr uint32_t ArdaRuntimeNodeArchiveVersion = 6u;

		FArdaRHIStatus RuntimeInvalid(const char* Message)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message);
		}

		bool IsIdentifier(const eastl::string& Value)
		{
			return !Value.empty() && Value.find('\0') == eastl::string::npos;
		}

		bool IsAlignment(size_t Value)
		{
			return Value && (Value & (Value - 1)) == 0;
		}

		EArdaComputeArgumentKind GetGraphicsBindingKind(const FArdaRuntimeNodeDesc& Desc, size_t Index)
		{
			switch (Desc.mArguments[Index].mResourceType)
			{
			case EArdaRHIResourceType::Buffer:
				return EArdaComputeArgumentKind::Buffer;
			case EArdaRHIResourceType::Texture:
				return EArdaComputeArgumentKind::Surface;
			default:
				return Desc.mLayout.mArguments[Index].mKind;
			}
		}

		bool UsesDirectKernelBinding(const FArdaRuntimeNodeDesc& Desc) noexcept
		{
			return Desc.mOperandId.empty() && Desc.mRequiredFunctionality.empty() && !Desc.mRequiredKernelId.empty();
		}

		bool MatchesRuntimeOperandContract(const FArdaRuntimeNodeDesc& Desc, const FArdaComputeOperand& Operand)
		{
			if (!Desc.mExpectedSignature.empty() && !Operand.mExpectedKernelSignature.empty() &&
			    Operand.mExpectedKernelSignature != Desc.mExpectedSignature)
			{
				return false;
			}
			if (Operand.mParameterSize != Desc.mLayout.mParameterSize)
			{
				return false;
			}
			size_t SlotIndex = 0;
			for (size_t Index = 0; Index < Desc.mArguments.size(); ++Index)
			{
				const auto Kind = GetGraphicsBindingKind(Desc, Index);
				if (Kind == EArdaComputeArgumentKind::Value)
				{
					continue;
				}
				if (SlotIndex >= Operand.mResources.size())
				{
					return false;
				}
				const auto& Arg = Desc.mArguments[Index];
				const auto& Slot = Operand.mResources[SlotIndex++];
				const auto ExpectedType =
				    Kind == EArdaComputeArgumentKind::Buffer ? EArdaRHIResourceType::Buffer : EArdaRHIResourceType::Texture;
				if (Slot.mType != ExpectedType || Slot.mAccess != Arg.mAccess ||
				    (Arg.mFormat != EArdaRHIFormat::Unknown && Slot.mFormat != EArdaRHIFormat::Unknown &&
				        Slot.mFormat != Arg.mFormat))
				{
					return false;
				}
			}
			return SlotIndex == Operand.mResources.size();
		}

		FArdaComputeContext ApplyRuntimeSelection(const FArdaRuntimeNodeDesc& Desc, const FArdaComputeContext& Base)
		{
			FArdaComputeContext Selection = Base;
			Selection.mPreference = Desc.mPreference;
			Selection.mRequiredRuntimeId = Desc.mRequiredRuntimeId;
			Selection.mAllowedRuntimeIds = Desc.mAllowedRuntimeIds;
			return Selection;
		}

		FArdaComputeRouteCheck MakeRuntimeRouteCheck(const FArdaRuntimeNodeDesc& Desc)
		{
			return [&Desc](EArdaComputeRoute Route,
			           const char*,
			           const eastl::vector<EArdaRHIResourceState>& RequiredStates)
			{
				size_t ResourceIndex = 0;
				for (size_t Index = 0; Index < Desc.mArguments.size(); ++Index)
				{
					if (Desc.mLayout.mArguments[Index].mKind == EArdaComputeArgumentKind::Value)
					{
						continue;
					}
					const auto& Argument = Desc.mArguments[Index];
					const auto State =
					    RequiredStates.empty() ? EArdaRHIResourceState::Unknown : RequiredStates[ResourceIndex];
					if (!AllowsArdaInductorNativeResourceState(Route, Argument.mAccess, Argument.mState, State))
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
						    ("Runtime operand resource '" + Argument.mName +
						        "' has an incompatible state for this route.")
						        .c_str());
					}
					++ResourceIndex;
				}
				return FArdaRHIStatus{};
			};
		}

		FArdaComputeOperand BuildDirectKernelOperand(const FArdaRuntimeNodeDesc& Desc)
		{
			FArdaComputeOperand Operand(Desc.mName);
			Operand.mRequiredRuntimeIds = Desc.mRequiredRuntimeIds;
			Operand.mRequiredKernelId = Desc.mRequiredKernelId;
			Operand.mExpectedKernelSignature = Desc.mExpectedSignature;
			Operand.mPreference = Desc.mPreference;
			Operand.mParameterSize = Desc.mLayout.mParameterSize;
			Operand.mLayout = Desc.mLayout;
			Operand.mbRequiresRegisteredConversions = Desc.mbRequiresRegisteredConversions;

			bool bNeedsNativeSlots = false;
			for (size_t Index = 0; Index < Desc.mArguments.size(); ++Index)
			{
				const auto GraphicsKind = GetGraphicsBindingKind(Desc, Index);
				const auto NativeKind = Desc.mLayout.mArguments[Index].mKind;
				if (GraphicsKind == EArdaComputeArgumentKind::Value)
				{
					continue;
				}
				const auto& Argument = Desc.mArguments[Index];
				const auto GraphicsType = GraphicsKind == EArdaComputeArgumentKind::Buffer
				    ? EArdaRHIResourceType::Buffer
				    : EArdaRHIResourceType::Texture;
				const auto NativeType = NativeKind == EArdaComputeArgumentKind::Buffer ? EArdaRHIResourceType::Buffer
				                                                                       : EArdaRHIResourceType::Texture;
				Operand.mResources.push_back(
				    {Argument.mName, GraphicsType, Argument.mAccess, Argument.mFormat, {}});
				Operand.mGraphicsStates.push_back(Argument.mState);
				if (GraphicsType != NativeType)
				{
					bNeedsNativeSlots = true;
				}
			}

			if (bNeedsNativeSlots)
			{
				for (size_t Index = 0; Index < Desc.mArguments.size(); ++Index)
				{
					const auto NativeKind = Desc.mLayout.mArguments[Index].mKind;
					if (NativeKind == EArdaComputeArgumentKind::Value)
					{
						continue;
					}
					const auto& Argument = Desc.mArguments[Index];
					const auto NativeType = NativeKind == EArdaComputeArgumentKind::Buffer
					    ? EArdaRHIResourceType::Buffer
					    : EArdaRHIResourceType::Texture;
					Operand.mNativeResources.push_back(
					    {Argument.mName,
					        NativeType,
					        Argument.mAccess,
					        NativeType == EArdaRHIResourceType::Texture ? Argument.mFormat : EArdaRHIFormat::Unknown,
					        {}});
				}
				Operand.mbUseRuntimeDefaultConversions = true;
			}
			else if (!Desc.mbRequiresRegisteredConversions)
			{
				UseArdaComputeDirectResources(Operand);
			}
			return Operand;
		}

		struct FArdaResolvedRuntimeOperand
		{
			eastl::string mOperandId;
			eastl::string mRuntimeId;
			EArdaComputeExecutionMode mMode = EArdaComputeExecutionMode::Direct;
		};

		TArdaRHIResult<FArdaResolvedRuntimeOperand> DiscoverRuntimeOperand(const FArdaRuntimeNodeDesc& Desc,
		    const FArdaComputeContext& BaseContext,
		    const FArdaComputeRouteCheck& CheckRoute)
		{
			const auto& Global = GetArdaNativeCompute();
			const auto Selection = ApplyRuntimeSelection(Desc, BaseContext);
			if (!Desc.mOperandId.empty())
			{
				const auto Operand = Global.FindOperand(Desc.mOperandId.c_str());
				if (!Operand)
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
					        ("Required compute operand '" + Desc.mOperandId + "' is not registered.").c_str())};
				}
				if (!MatchesRuntimeOperandContract(Desc, *Operand))
				{
					return {{},
					    RuntimeInvalid(("Registered operand '" + Desc.mOperandId +
					        "' does not match the node's declared resource/parameter contract.")
					            .c_str())};
				}
				eastl::string RuntimeId;
				auto Mode = Global.QueryExecutionMode(Operand->mId.c_str(), Selection, &RuntimeId, CheckRoute);
				if (!Mode)
				{
					return {{}, eastl::move(Mode.mStatus)};
				}
				return {{Operand->mId, eastl::move(RuntimeId), Mode.mValue}, {}};
			}

			const auto Candidates = Global.FindOperandsByFunctionality(Desc.mRequiredFunctionality.c_str());
			FArdaRHIStatus LastError = FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    ("No registered compute operand provides functionality '" + Desc.mRequiredFunctionality +
			        "' matching this node's contract.")
			        .c_str());
			bool bFoundContractMatch = false;
			for (const auto& Candidate : Candidates)
			{
				if (!Candidate || !MatchesRuntimeOperandContract(Desc, *Candidate))
				{
					continue;
				}
				bFoundContractMatch = true;
				eastl::string RuntimeId;
				auto Mode = Global.QueryExecutionMode(Candidate->mId.c_str(), Selection, &RuntimeId, CheckRoute);
				if (Mode)
				{
					return {{Candidate->mId, eastl::move(RuntimeId), Mode.mValue}, {}};
				}
				LastError = eastl::move(Mode.mStatus);
			}
			if (bFoundContractMatch)
			{
				LastError.mMessage = "No supported operand for functionality '" + Desc.mRequiredFunctionality +
				    "': " + LastError.mMessage;
			}
			return {{}, eastl::move(LastError)};
		}

		FArdaRHIStatus ValidateRuntimeDefinition(const FArdaRuntimeNodeDesc& Desc)
		{
			const bool bDirectKernel = UsesDirectKernelBinding(Desc);
			const bool bHasOperandTarget = !Desc.mOperandId.empty() || !Desc.mRequiredFunctionality.empty();
			if (!IsIdentifier(Desc.mName) || !Desc.mVersion || (!bHasOperandTarget && !bDirectKernel))
			{
				return RuntimeInvalid(
				    "A runtime node requires a name, positive version, and either an operand ID, functionality tag, or required kernel+runtime IDs.");
			}
			if (bDirectKernel)
			{
				if (!IsIdentifier(Desc.mRequiredKernelId) || Desc.mRequiredRuntimeIds.empty())
				{
					return RuntimeInvalid(
					    "Direct-kernel runtime nodes must declare both mRequiredKernelId and at least one mRequiredRuntimeIds entry.");
				}
				for (const auto& RuntimeId : Desc.mRequiredRuntimeIds)
				{
					if (!IsIdentifier(RuntimeId))
					{
						return RuntimeInvalid("Runtime node mRequiredRuntimeIds must contain nonempty identifiers.");
					}
				}
			}
			if ((!Desc.mOperandId.empty() && !IsIdentifier(Desc.mOperandId)) ||
			    (!Desc.mRequiredFunctionality.empty() && !IsIdentifier(Desc.mRequiredFunctionality)) ||
			    (!Desc.mExpectedSignature.empty() && !IsIdentifier(Desc.mExpectedSignature)))
			{
				return RuntimeInvalid("Runtime operand discovery metadata contains invalid identifiers.");
			}
			if (Desc.mPreference > EArdaComputePreference::ShaderOnly ||
			    (!Desc.mRequiredRuntimeId.empty() && !IsIdentifier(Desc.mRequiredRuntimeId)))
			{
				return RuntimeInvalid("Runtime operand route preference or required runtime ID is invalid.");
			}
			for (const auto& RuntimeId : Desc.mAllowedRuntimeIds)
			{
				if (!IsIdentifier(RuntimeId))
				{
					return RuntimeInvalid("Runtime allowed runtime IDs must be nonempty identifiers.");
				}
			}
			const auto& Layout = Desc.mLayout;
			if (!IsAlignment(Layout.mParameterAlignment) || Layout.mArguments.size() != Desc.mArguments.size())
			{
				return RuntimeInvalid("Runtime argument layout and graph binding schema do not match.");
			}
			eastl::unordered_set<eastl::string> Names;
			size_t End = 0;
			for (size_t Index = 0; Index < Desc.mArguments.size(); ++Index)
			{
				const auto& Argument = Desc.mArguments[Index];
				const auto& Abi = Layout.mArguments[Index];
				if (!IsIdentifier(Argument.mName) || !Names.insert(Argument.mName).second ||
				    Argument.mAccess > EArdaComputeAccess::ReadWrite || Abi.mKind > EArdaComputeArgumentKind::Surface ||
				    (Argument.mResourceType != EArdaRHIResourceType::Count &&
				        (Abi.mKind == EArdaComputeArgumentKind::Value ||
				            (Argument.mResourceType != EArdaRHIResourceType::Buffer &&
				                Argument.mResourceType != EArdaRHIResourceType::Texture))) ||
				    (Argument.mFormat != EArdaRHIFormat::Unknown &&
				        (GetGraphicsBindingKind(Desc, Index) != EArdaComputeArgumentKind::Surface ||
				            !IsArdaRHIFormatKnown(Argument.mFormat))) ||
				    !Abi.mSize || !IsAlignment(Abi.mAlignment) || Abi.mAlignment > Layout.mParameterAlignment ||
				    Abi.mOffset % Abi.mAlignment || Abi.mOffset < End || Abi.mOffset > Layout.mParameterSize ||
				    Abi.mSize > Layout.mParameterSize - Abi.mOffset)
				{
					return RuntimeInvalid("Runtime parameters require unique names and a valid packed layout.");
				}
				End = Abi.mOffset + Abi.mSize;
			}
			return {};
		}

		FArdaRHIStatus ValidateRuntimeParameters(const FArdaRuntimeNodeDesc& Desc,
		    const FArdaRuntimeNodeParameters& Parameters)
		{
			if (Parameters.mArguments.size() != Desc.mArguments.size())
			{
				return RuntimeInvalid("Runtime argument count does not match its definition.");
			}
			for (size_t Axis = 0; Axis < 3; ++Axis)
			{
				if (!Parameters.mGrid[Axis] || !Parameters.mBlock[Axis])
				{
					return RuntimeInvalid("Runtime launch dimensions must be nonzero.");
				}
			}
			for (size_t Index = 0; Index < Parameters.mArguments.size(); ++Index)
			{
				const auto& Argument = Parameters.mArguments[Index];
				const auto& Abi = Desc.mLayout.mArguments[Index];
				const bool bHasBufferRange =
				    Argument.mRange.mByteOffset || Argument.mRange.mByteSize != ArdaRHIWholeBuffer;
				switch (GetGraphicsBindingKind(Desc, Index))
				{
				case EArdaComputeArgumentKind::Buffer:
					if (!Argument.mBuffer || Argument.mSurface || Argument.mMipLevel || !Argument.mValue.empty() ||
					    !Argument.mRange.mByteSize)
					{
						return RuntimeInvalid("A runtime buffer parameter needs a nonempty declared buffer range.");
					}
					break;
				case EArdaComputeArgumentKind::Surface:
					if (!Argument.mSurface || Argument.mBuffer || bHasBufferRange || !Argument.mValue.empty())
					{
						return RuntimeInvalid("A runtime surface parameter needs a declared texture mip.");
					}
					break;
				case EArdaComputeArgumentKind::Value:
					if (Argument.mBuffer || Argument.mSurface || Argument.mMipLevel ||
					    Argument.mValue.size() != Abi.mSize || bHasBufferRange)
					{
						return RuntimeInvalid("A runtime scalar needs exact ABI bytes and no resource reference.");
					}
					break;
				}
			}
			return {};
		}

		template <class ArchiveType, class ArgumentType>
		void RuntimeArgumentFields(ArchiveType& Archive, EArdaComputeArgumentKind Kind, ArgumentType& Argument)
		{
			if (Kind == EArdaComputeArgumentKind::Surface)
			{
				Archive.Fields(Argument.mSurface, Argument.mMipLevel);
			}
			else
			{
				Archive.Fields(Argument.mBuffer, Argument.mRange, Argument.mValue);
			}
		}

		void WriteRuntimeParameters(FArdaGraphArchiveWriter& Archive,
		    const FArdaRuntimeNodeDesc& Desc,
		    const FArdaRuntimeNodeParameters& Parameters)
		{
			Archive.Fields(Parameters.mGrid, Parameters.mBlock, Parameters.mSharedMemoryBytes);
			Archive.WriteInteger(Parameters.mArguments.size(), 8);
			for (size_t Index = 0; Index < Parameters.mArguments.size(); ++Index)
			{
				RuntimeArgumentFields(Archive, GetGraphicsBindingKind(Desc, Index), Parameters.mArguments[Index]);
			}
		}

		void ReadRuntimeParameters(FArdaGraphArchiveReader& Archive,
		    const FArdaRuntimeNodeDesc& Desc,
		    FArdaRuntimeNodeParameters& Parameters)
		{
			Archive.Fields(Parameters.mGrid, Parameters.mBlock, Parameters.mSharedMemoryBytes);
			const auto Count = Archive.ReadCount();
			if (Count != Desc.mArguments.size())
			{
				Archive.Fail("Runtime argument count does not match its definition.");
				return;
			}
			Parameters.mArguments.resize(Count);
			for (size_t Index = 0; Index < Count && Archive.GetStatus(); ++Index)
			{
				RuntimeArgumentFields(Archive, GetGraphicsBindingKind(Desc, Index), Parameters.mArguments[Index]);
			}
		}
	}

	TArdaRHIResult<eastl::string> FArdaRuntimeNodeDefinition::Serialize(const FArdaRuntimeNodeDesc& Desc)
	{
		if (const auto Status = ValidateRuntimeDefinition(Desc); !Status)
		{
			return {{}, Status};
		}
		FArdaGraphArchiveWriter Archive;
		Archive.Fields(ArdaRuntimeNodeArchiveVersion,
		    Desc.mName,
		    Desc.mVersion,
		    Desc.mOperandId,
		    Desc.mRequiredFunctionality,
		    Desc.mRequiredRuntimeIds,
		    Desc.mRequiredKernelId,
		    Desc.mExpectedSignature,
		    Desc.mPreference,
		    Desc.mRequiredRuntimeId,
		    Desc.mAllowedRuntimeIds,
		    Desc.mbRequiresRegisteredConversions,
		    uint32_t(Desc.mLayout.mParameterSize),
		    uint32_t(Desc.mLayout.mParameterAlignment));
		Archive.WriteInteger(Desc.mArguments.size(), 8);
		for (size_t Index = 0; Index < Desc.mArguments.size(); ++Index)
		{
			const auto& Argument = Desc.mArguments[Index];
			const auto& Abi = Desc.mLayout.mArguments[Index];
			const uint8_t Binding = Argument.mResourceType == EArdaRHIResourceType::Buffer ? 1u
			    : Argument.mResourceType == EArdaRHIResourceType::Texture                  ? 2u
			                                                                               : 0u;
			Archive.Fields(Argument.mName,
			    Argument.mAccess,
			    Argument.mState,
			    Binding,
			    Argument.mFormat,
			    Abi.mKind,
			    uint32_t(Abi.mOffset),
			    uint32_t(Abi.mSize),
			    uint32_t(Abi.mAlignment));
		}
		return {Archive.GetData(), Archive.GetStatus()};
	}

	TArdaRHIResult<FArdaRuntimeNodeDesc> FArdaRuntimeNodeDefinition::Deserialize(const eastl::string& Bytes)
	{
		FArdaGraphArchiveReader Archive(Bytes);
		FArdaRuntimeNodeDesc Desc;
		uint32_t Version = 0;
		uint32_t ParamSize = 0;
		uint32_t ParamAlign = 1;
		Archive.Fields(Version, Desc.mName, Desc.mVersion);
		if (Version != ArdaRuntimeNodeArchiveVersion)
		{
			return {{}, RuntimeInvalid("Unsupported portable runtime definition version.")};
		}
		Archive.Fields(Desc.mOperandId,
		    Desc.mRequiredFunctionality,
		    Desc.mRequiredRuntimeIds,
		    Desc.mRequiredKernelId,
		    Desc.mExpectedSignature,
		    Desc.mPreference,
		    Desc.mRequiredRuntimeId,
		    Desc.mAllowedRuntimeIds,
		    Desc.mbRequiresRegisteredConversions,
		    ParamSize,
		    ParamAlign);
		Desc.mLayout.mParameterSize = ParamSize;
		Desc.mLayout.mParameterAlignment = ParamAlign;

		const auto Count = Archive.ReadCount();
		for (size_t Index = 0; Index < Count && Archive.GetStatus(); ++Index)
		{
			FArdaRuntimeNodeArgumentDesc Argument;
			uint8_t Binding = 0;
			EArdaComputeArgumentKind Kind{};
			uint32_t Offset = 0;
			uint32_t Size = 0;
			uint32_t Alignment = 0;
			Archive.Fields(Argument.mName,
			    Argument.mAccess,
			    Argument.mState,
			    Binding,
			    Argument.mFormat,
			    Kind,
			    Offset,
			    Size,
			    Alignment);
			if (Binding > 2)
			{
				return {{}, RuntimeInvalid("Runtime argument has an unknown graphics binding kind.")};
			}
			Argument.mResourceType = Binding == 1 ? EArdaRHIResourceType::Buffer
			    : Binding == 2                    ? EArdaRHIResourceType::Texture
			                                      : EArdaRHIResourceType::Count;
			const eastl::string ArgName = Argument.mName;
			Desc.mArguments.push_back(eastl::move(Argument));
			Desc.mLayout.mArguments.push_back({ArgName, Offset, Size, Alignment, Kind});
		}
		if (auto Status = Archive.Finish(); !Status)
		{
			return {{}, eastl::move(Status)};
		}
		const auto Status = ValidateRuntimeDefinition(Desc);
		return {eastl::move(Desc), Status};
	}

	TArdaRHIResult<eastl::shared_ptr<const FArdaDependencyNodeExecutable>> FArdaRuntimeNodeDefinition::Create(
	    const FArdaRuntimeNodeDesc& Description)
	{
		const auto Portable = Serialize(Description);
		if (!Portable)
		{
			return {{}, Portable.mStatus};
		}
		const auto Desc = eastl::make_shared<const FArdaRuntimeNodeDesc>(Description);
		const bool bDirectKernel = UsesDirectKernelBinding(*Desc);
		const auto DirectOperand =
		    bDirectKernel ? eastl::make_shared<const FArdaComputeOperand>(BuildDirectKernelOperand(*Desc))
		                  : eastl::shared_ptr<const FArdaComputeOperand>{};

		auto Definition = eastl::shared_ptr<FArdaDependencyNodeExecutable>(new FArdaDependencyNodeExecutable());
		Definition->mName = Desc->mName;
		Definition->mVersion = Desc->mVersion;
		Definition->mPortableDefinition = Portable.mValue;
		Definition->mKind = EArdaDependencyNodeKind::Native;
		Definition->mbConfigureDirectRuntimeResources = !Desc->mbRequiresRegisteredConversions;

		Definition->mSelectNativeExecutionMode =
		    [Desc, DirectOperand, bDirectKernel](const FArdaComputeContext& Context,
		        eastl::string& RuntimeId) -> TArdaRHIResult<EArdaComputeExecutionMode>
		{
			const auto CheckRoute = MakeRuntimeRouteCheck(*Desc);
			if (bDirectKernel)
			{
				return GetArdaNativeCompute().QueryExecutionMode(*DirectOperand,
				    ApplyRuntimeSelection(*Desc, Context),
				    &RuntimeId,
				    CheckRoute);
			}
			auto Resolved = DiscoverRuntimeOperand(*Desc, Context, CheckRoute);
			if (!Resolved)
			{
				return {EArdaComputeExecutionMode::Direct, eastl::move(Resolved.mStatus)};
			}
			RuntimeId = eastl::move(Resolved.mValue.mRuntimeId);
			return {Resolved.mValue.mMode, {}};
		};

		Definition->mParameterType = &ArdaDependencyParameterType<FArdaRuntimeNodeParameters>;
		Definition->mPreparedParameterType = Definition->mParameterType;
		Definition->mSerializeParameters = [Desc](const void* Value, FArdaGraphArchiveWriter& Archive)
		{
			WriteRuntimeParameters(Archive, *Desc, *static_cast<const FArdaRuntimeNodeParameters*>(Value));
			return Archive.GetStatus();
		};
		Definition->mDeserializeParameters =
		    [Desc](FArdaGraphArchiveReader& Archive) -> TArdaRHIResult<eastl::shared_ptr<const void>>
		{
			auto Parameters = eastl::make_shared<FArdaRuntimeNodeParameters>();
			ReadRuntimeParameters(Archive, *Desc, *Parameters);
			auto Status = Archive.GetStatus() ? ValidateRuntimeParameters(*Desc, *Parameters) : Archive.GetStatus();
			return {eastl::move(Parameters), eastl::move(Status)};
		};
		Definition->mGetRequirements = [](const void*)
		{
			return FArdaDependencyNodeRequirements{};
		};
		Definition->mAddIntrinsicRequirements = [](FArdaDependencyNodeRequirements&)
		{
		};
		Definition->mResolveResources =
		    [Desc](FArdaDependencyResourceContext& Context,
		        eastl::shared_ptr<const void> Value) -> TArdaRHIResult<eastl::shared_ptr<const void>>
		{
			auto Parameters = eastl::make_shared<FArdaRuntimeNodeParameters>(
			    *eastl::static_pointer_cast<const FArdaRuntimeNodeParameters>(Value));
			if (auto Status = ValidateRuntimeParameters(*Desc, *Parameters); !Status)
			{
				return {{}, eastl::move(Status)};
			}
			for (size_t Index = 0; Index < Parameters->mArguments.size(); ++Index)
			{
				auto& Argument = Parameters->mArguments[Index];
				if (Argument.mSurface)
				{
					const auto* Resource = Context.Find(Argument.mSurface.GetHandle());
					if (!Resource || !Resource->mbTexture || Argument.mMipLevel >= Resource->mTexture.mMipLevels)
					{
						return {{}, RuntimeInvalid("Runtime argument references an invalid graph texture mip.")};
					}
					if (Desc->mArguments[Index].mAccess != EArdaComputeAccess::Read)
					{
						if (auto Status =
						        Context.Texture(Argument.mSurface, Desc->mArguments[Index].mName, Resource->mTexture);
						    !Status)
						{
							return {{}, eastl::move(Status)};
						}
					}
					continue;
				}
				if (!Argument.mBuffer)
				{
					continue;
				}
				const auto* Resource = Context.Find(Argument.mBuffer.GetHandle());
				if (!Resource || Resource->mbTexture ||
				    Resource->mExternalKind == EArdaGraphExternalResourceKind::AccelerationStructure ||
				    Argument.mRange.mByteOffset >= Resource->mBuffer.mByteSize)
				{
					return {{}, RuntimeInvalid("Runtime argument references an invalid graph buffer range.")};
				}
				const auto Available = Resource->mBuffer.mByteSize - Argument.mRange.mByteOffset;
				if (Argument.mRange.mByteSize == ArdaRHIWholeBuffer)
				{
					Argument.mRange.mByteSize = Available;
				}
				if (Argument.mRange.mByteSize > Available)
				{
					return {{}, RuntimeInvalid("Runtime argument exceeds its backing buffer.")};
				}
				if (Desc->mArguments[Index].mAccess != EArdaComputeAccess::Read)
				{
					if (auto Status =
					        Context.Buffer(Argument.mBuffer, Desc->mArguments[Index].mName, Resource->mBuffer);
					    !Status)
					{
						return {{}, eastl::move(Status)};
					}
				}
			}
			return {eastl::move(Parameters), {}};
		};
		Definition->mCanonicalKey = [Name = Desc->mName, Version = Desc->mVersion](const void* Value)
		{
			const auto& Parameters = *static_cast<const FArdaRuntimeNodeParameters*>(Value);
			FArdaDependencyKeyBuilder Key;
			Key.String(Name)
			    .Value(Version)
			    .Value(uint64_t(Parameters.mArguments.size()))
			    .Value(Parameters.mSharedMemoryBytes);
			for (size_t Axis = 0; Axis < 3; ++Axis)
			{
				Key.Value(Parameters.mGrid[Axis]).Value(Parameters.mBlock[Axis]);
			}
			for (const auto& Argument : Parameters.mArguments)
			{
				Key.Resource(Argument.mBuffer.GetHandle())
				    .BufferRange(Argument.mRange)
				    .Bytes(Argument.mValue.data(), Argument.mValue.size());
				if (Argument.mSurface)
				{
					Key.Resource(Argument.mSurface.GetHandle()).Value(Argument.mMipLevel);
				}
			}
			return Key.Build();
		};
		Definition->mPrepareDeclaration =
		    [Desc](FArdaRHIDeviceRef,
		        eastl::shared_ptr<const void> Value) -> TArdaRHIResult<eastl::shared_ptr<const void>>
		{
			const auto Status =
			    ValidateRuntimeParameters(*Desc, *eastl::static_pointer_cast<const FArdaRuntimeNodeParameters>(Value));
			return {eastl::move(Value), Status};
		};
		Definition->mPrepare = Definition->mPrepareDeclaration;
		Definition->mDescribe = [Desc](const void* Value) -> TArdaRHIResult<FArdaDependencyNodeDesc>
		{
			const auto& Parameters = *static_cast<const FArdaRuntimeNodeParameters*>(Value);
			FArdaDependencyNodeDesc Result;
			if (auto Status = ValidateRuntimeParameters(*Desc, Parameters); !Status)
			{
				return {{}, eastl::move(Status)};
			}
			for (size_t Index = 0; Index < Parameters.mArguments.size(); ++Index)
			{
				const auto& Argument = Parameters.mArguments[Index];
				if (Argument.mBuffer)
				{
					Result.mAccesses.push_back({Argument.mBuffer.GetHandle(),
					    static_cast<EArdaDependencyAccess>(Desc->mArguments[Index].mAccess),
					    Desc->mArguments[Index].mState,
					    Argument.mRange,
					    {}});
				}
				else if (Argument.mSurface)
				{
					Result.mAccesses.push_back({Argument.mSurface.GetHandle(),
					    static_cast<EArdaDependencyAccess>(Desc->mArguments[Index].mAccess),
					    Desc->mArguments[Index].mState,
					    {},
					    {Argument.mMipLevel, 1}});
				}
			}
			return {eastl::move(Result), {}};
		};
		Definition->mPrepareNative = [Desc, DirectOperand, bDirectKernel](FArdaDependencyExecutionContext& Context,
		                                 const void* Value) -> TArdaRHIResult<FArdaComputePlan>
		{
			const auto& Parameters = *static_cast<const FArdaRuntimeNodeParameters*>(Value);
			FArdaComputeInvocation Invocation;
			Invocation.mParameters.resize(Desc->mLayout.mParameterSize, 0);
			Invocation.mLaunch.mSharedMemoryBytes = Parameters.mSharedMemoryBytes;
			for (size_t Axis = 0; Axis < 3; ++Axis)
			{
				Invocation.mLaunch.mGridSize[Axis] = Parameters.mGrid[Axis];
				Invocation.mLaunch.mBlockSize[Axis] = Parameters.mBlock[Axis];
			}
			for (size_t Index = 0; Index < Parameters.mArguments.size(); ++Index)
			{
				const auto& Argument = Parameters.mArguments[Index];
				const auto& Abi = Desc->mLayout.mArguments[Index];
				switch (GetGraphicsBindingKind(*Desc, Index))
				{
				case EArdaComputeArgumentKind::Buffer:
				{
					const auto Buffer = Context.GetBuffer(Argument.mBuffer.GetHandle());
					if (!Buffer)
					{
						return {{}, RuntimeInvalid("Runtime kernel cannot resolve a declared buffer.")};
					}
					Invocation.mResources.push_back({Buffer, Argument.mRange});
					break;
				}
				case EArdaComputeArgumentKind::Surface:
				{
					const auto Surface = Context.GetTexture(Argument.mSurface.GetHandle());
					if (!Surface)
					{
						return {{}, RuntimeInvalid("Runtime kernel cannot resolve a declared texture.")};
					}
					Invocation.mResources.push_back({Surface, {}, Argument.mMipLevel});
					break;
				}
				case EArdaComputeArgumentKind::Value:
					std::memcpy(Invocation.mParameters.data() + Abi.mOffset,
					    Argument.mValue.data(),
					    Argument.mValue.size());
					break;
				}
			}
			FArdaComputeContext Selection;
			Selection.mDevice = Context.GetDevice();
			Selection.mQueue = Context.GetCommands().GetQueueType();
			Selection = ApplyRuntimeSelection(*Desc, Selection);
			if (bDirectKernel)
			{
				return Context.PrepareNativeCompute(
				    GetArdaNativeCompute(), *DirectOperand, Invocation, eastl::move(Selection));
			}
			auto Resolved = DiscoverRuntimeOperand(*Desc, Selection, MakeRuntimeRouteCheck(*Desc));
			if (!Resolved)
			{
				return {{}, eastl::move(Resolved.mStatus)};
			}
			return Context.PrepareNativeCompute(GetArdaNativeCompute(),
			    Resolved.mValue.mOperandId.c_str(),
			    Invocation,
			    eastl::move(Selection));
		};
		return {eastl::move(Definition), {}};
	}

	FArdaRHIStatus FArdaRuntimeNodeDefinition::Register(const FArdaRuntimeNodeDesc& Description)
	{
		const auto Definition = Create(Description);
		return Definition ? FArdaNodeRegistry::Get().RegisterPortableDefinitions({Definition.mValue})
		                  : Definition.mStatus;
	}

	FArdaRHIStatus FArdaRuntimeNodeDefinition::Register(const eastl::vector<FArdaRuntimeNodeDesc>& Descriptions)
	{
		eastl::vector<eastl::shared_ptr<const FArdaDependencyNodeExecutable>> Definitions;
		for (const auto& Description : Descriptions)
		{
			auto Definition = Create(Description);
			if (!Definition)
			{
				return Definition.mStatus;
			}
			Definitions.push_back(eastl::move(Definition.mValue));
		}
		return FArdaNodeRegistry::Get().RegisterPortableDefinitions(Definitions);
	}

	FArdaGraphOperation FArdaRuntimeNodeDefinition::Invoke(FArdaGraphEdit& Edit,
	    const eastl::string& Definition,
	    FArdaRuntimeNodeParameters Parameters,
	    eastl::string Name)
	{
		return Edit.Invoke(Definition, eastl::move(Parameters), eastl::move(Name));
	}
}

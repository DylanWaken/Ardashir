#include "NativeCompute/ArdaComputePch.h"
#include "NativeCompute/ArdaComputeDynamicLibrary.h"

#include <EASTL/algorithm.h>
#include <EASTL/sort.h>

#include <cstring>

namespace arda
{
	namespace
	{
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

		EArdaComputeAccess ToComputeAccess(EArdaComputeExtAccess Access) noexcept
		{
			switch (Access)
			{
			case EArdaComputeExtAccess::Read:
				return EArdaComputeAccess::Read;
			case EArdaComputeExtAccess::Write:
				return EArdaComputeAccess::Write;
			case EArdaComputeExtAccess::ReadWrite:
				return EArdaComputeAccess::ReadWrite;
			}
			return EArdaComputeAccess::Read;
		}

		EArdaComputeArgumentKind ToArgKind(EArdaComputeExtArgKind Kind) noexcept
		{
			switch (Kind)
			{
			case EArdaComputeExtArgKind::Value:
				return EArdaComputeArgumentKind::Value;
			case EArdaComputeExtArgKind::Buffer:
				return EArdaComputeArgumentKind::Buffer;
			case EArdaComputeExtArgKind::Surface:
				return EArdaComputeArgumentKind::Surface;
			}
			return EArdaComputeArgumentKind::Value;
		}

		FArdaRHIStatus ValidateKernelSlots(const eastl::vector<FArdaComputeResourceSlot>& Slots, const char* Label)
		{
			for (size_t I = 0; I < Slots.size(); ++I)
			{
				if (Slots[I].mName.empty())
				{
					eastl::string Message = Label;
					Message += " slot name must not be empty.";
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str());
				}
				for (size_t J = I + 1; J < Slots.size(); ++J)
				{
					if (Slots[I].mName == Slots[J].mName)
					{
						eastl::string Message = Label;
						Message += " contains duplicate slot name '";
						Message += Slots[I].mName;
						Message += "'.";
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str());
					}
				}
			}
			return {};
		}

		FArdaRHIStatus ValidateKernelDesc(const FArdaComputeKernelDesc& Kernel)
		{
			if (Kernel.mKernelId.empty())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel ID must not be empty.");
			}
			if (const auto Status = ValidateKernelSlots(Kernel.mResources, "Kernel graphics resources"); !Status)
			{
				return Status;
			}
			if (!Kernel.mNativeResources.empty())
			{
				if (Kernel.mNativeResources.size() != Kernel.mResources.size())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Kernel native resource slot count must match graphics resource slot count.");
				}
				if (const auto Status = ValidateKernelSlots(Kernel.mNativeResources, "Kernel native resources"); !Status)
				{
					return Status;
				}
			}
			if (!Kernel.mGraphicsStates.empty() && Kernel.mGraphicsStates.size() != Kernel.mResources.size())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Kernel graphics state count must match resource slot count.");
			}
			if (const auto Status = FArdaNativeCompute::ValidateKernelLayout(Kernel.mLayout, Kernel.mLayout.mParameterSize);
			    !Status)
			{
				return Status;
			}
			if (Kernel.mBinaries.empty() && Kernel.mShaderFallbacks.empty())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Kernel must declare at least one native binary or portable shader fallback.");
			}

			for (size_t I = 0; I < Kernel.mBinaries.size(); ++I)
			{
				const auto& Bin = Kernel.mBinaries[I];
				if (Bin.mBinaryId.empty() || Bin.mFormat.empty() || Bin.mEntryPoint.empty() || Bin.mBytes.empty())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Kernel binary requires non-empty binary ID, format, entry point, and bytecode.");
				}
				for (size_t J = I + 1; J < Kernel.mBinaries.size(); ++J)
				{
					if (Bin.mBinaryId == Kernel.mBinaries[J].mBinaryId)
					{
						return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
						    "Kernel contains duplicate binary ID.");
					}
				}
			}

			for (const auto& Fallback : Kernel.mShaderFallbacks)
			{
				if (Fallback.mShaderFormat.empty() || Fallback.mEntryPoint.empty() || Fallback.mBytecode.empty())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Kernel shader fallback requires non-empty format, entry point, and bytecode.");
				}
				if (!Fallback.mBindingSlots.empty() && Fallback.mBindingSlots.size() != Kernel.mResources.size())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Kernel shader fallback binding slot count must match resource slot count.");
				}
				if (!Fallback.mBindingKinds.empty() && Fallback.mBindingKinds.size() != Kernel.mResources.size())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Kernel shader fallback binding kind count must match resource slot count.");
				}
			}

			return {};
		}

		TArdaRHIResult<FArdaComputeKernelDesc> ConvertAbiKernelDesc(const FArdaComputeKernelDescV1& Abi,
		    const eastl::string& ExtensionId,
		    eastl::shared_ptr<const void> LibraryLifetime)
		{
			if (!Abi.mKernelId || !*Abi.mKernelId)
			{
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "C-ABI kernel ID is empty.")};
			}

			FArdaComputeKernelDesc Out;
			Out.mKernelId = Abi.mKernelId;
			Out.mExtensionId = ExtensionId;
			if (Abi.mDisplayName)
			{
				Out.mDisplayName = Abi.mDisplayName;
			}
			if (Abi.mDescription)
			{
				Out.mDescription = Abi.mDescription;
			}
			if (Abi.mSignature)
			{
				Out.mSignature = Abi.mSignature;
			}
			if (Abi.mFunctionalities && Abi.mFunctionalityCount > 0)
			{
				Out.mFunctionalities.reserve(Abi.mFunctionalityCount);
				for (uint32_t I = 0; I < Abi.mFunctionalityCount; ++I)
				{
					if (Abi.mFunctionalities[I] && *Abi.mFunctionalities[I])
					{
						Out.mFunctionalities.push_back(Abi.mFunctionalities[I]);
					}
				}
			}

			if (Abi.mSlots && Abi.mSlotCount > 0)
			{
				Out.mResources.reserve(Abi.mSlotCount);
				for (uint32_t I = 0; I < Abi.mSlotCount; ++I)
				{
					const auto& Src = Abi.mSlots[I];
					FArdaComputeResourceSlot Slot;
					Slot.mName = Src.mName ? Src.mName : "";
					Slot.mType = ToRhiResourceType(Src.mKind);
					Slot.mAccess = ToComputeAccess(Src.mAccess);
					Slot.mFormat = static_cast<EArdaRHIFormat>(Src.mFormat);
					if (Src.mCategory)
					{
						Slot.mCategory = Src.mCategory;
					}
					Out.mResources.push_back(eastl::move(Slot));
				}
			}

			if (Abi.mNativeSlots && Abi.mNativeSlotCount > 0)
			{
				Out.mNativeResources.reserve(Abi.mNativeSlotCount);
				for (uint32_t I = 0; I < Abi.mNativeSlotCount; ++I)
				{
					const auto& Src = Abi.mNativeSlots[I];
					FArdaComputeResourceSlot Slot;
					Slot.mName = Src.mName ? Src.mName : "";
					Slot.mType = ToRhiResourceType(Src.mKind);
					Slot.mAccess = ToComputeAccess(Src.mAccess);
					Slot.mFormat = static_cast<EArdaRHIFormat>(Src.mFormat);
					if (Src.mCategory)
					{
						Slot.mCategory = Src.mCategory;
					}
					Out.mNativeResources.push_back(eastl::move(Slot));
				}
			}
			else if (Abi.mNativeResourceCategories && Abi.mNativeResourceCategoryCount > 0)
			{
				if (Abi.mNativeResourceCategoryCount != Out.mResources.size())
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "C-ABI native resource category count must match slot count.")};
				}
				Out.mNativeResources = Out.mResources;
				for (uint32_t I = 0; I < Abi.mNativeResourceCategoryCount; ++I)
				{
					if (Abi.mNativeResourceCategories[I] && *Abi.mNativeResourceCategories[I])
					{
						Out.mNativeResources[I].mCategory = Abi.mNativeResourceCategories[I];
					}
				}
			}

			if (Abi.mGraphicsStates && Abi.mGraphicsStateCount > 0)
			{
				Out.mGraphicsStates.reserve(Abi.mGraphicsStateCount);
				for (uint32_t I = 0; I < Abi.mGraphicsStateCount; ++I)
				{
					Out.mGraphicsStates.push_back(static_cast<EArdaRHIResourceState>(Abi.mGraphicsStates[I]));
				}
			}

			Out.mLayout.mParameterSize = Abi.mParameterSize;
			Out.mLayout.mParameterAlignment = Abi.mParameterAlignment ? Abi.mParameterAlignment : 1u;
			if (Abi.mArgLayouts && Abi.mArgLayoutCount > 0)
			{
				Out.mLayout.mArguments.reserve(Abi.mArgLayoutCount);
				for (uint32_t I = 0; I < Abi.mArgLayoutCount; ++I)
				{
					const auto& Src = Abi.mArgLayouts[I];
					FArdaComputeArgumentLayout Arg;
					if (Src.mName)
					{
						Arg.mName = Src.mName;
					}
					Arg.mOffset = Src.mOffset;
					Arg.mSize = Src.mSize;
					Arg.mAlignment = Src.mAlignment;
					Arg.mKind = ToArgKind(Src.mKind);
					Out.mLayout.mArguments.push_back(eastl::move(Arg));
				}
			}

			Out.mbUseRuntimeDefaultConversions = Abi.mbUseRuntimeDefaultConversions != 0;

			if (Abi.mSupportedRuntimeIds && Abi.mSupportedRuntimeIdCount > 0)
			{
				Out.mSupportedRuntimeIds.reserve(Abi.mSupportedRuntimeIdCount);
				for (uint32_t I = 0; I < Abi.mSupportedRuntimeIdCount; ++I)
				{
					if (Abi.mSupportedRuntimeIds[I] && *Abi.mSupportedRuntimeIds[I])
					{
						Out.mSupportedRuntimeIds.push_back(Abi.mSupportedRuntimeIds[I]);
					}
				}
			}

			if (Abi.mBinaries && Abi.mBinaryCount > 0)
			{
				Out.mBinaries.reserve(Abi.mBinaryCount);
				for (uint32_t I = 0; I < Abi.mBinaryCount; ++I)
				{
					const auto& Src = Abi.mBinaries[I];
					FArdaComputeKernelBinary Bin;
					Bin.mBinaryId = Src.mBinaryId ? Src.mBinaryId : "";
					Bin.mRuntimeId = (Src.mRuntimeId && *Src.mRuntimeId) ? Src.mRuntimeId : "*";
					Bin.mFormat = Src.mFormat ? Src.mFormat : "";
					Bin.mEntryPoint = Src.mEntryPoint ? Src.mEntryPoint : "";
					Bin.mTargetArch = Src.mTargetArch;
					Bin.mbExactArch = Src.mbExactArch != 0;
					if (Src.mAttributes && Src.mAttributeCount > 0)
					{
						Bin.mAttributes.assign(Src.mAttributes, Src.mAttributes + Src.mAttributeCount);
					}
					if (Src.mBytes && Src.mByteSize > 0)
					{
						Bin.mBytes.assign(Src.mBytes, Src.mBytes + Src.mByteSize);
					}
					Out.mBinaries.push_back(eastl::move(Bin));
				}
			}

			if (Abi.mShaderFallbacks && Abi.mShaderFallbackCount > 0)
			{
				Out.mShaderFallbacks.reserve(Abi.mShaderFallbackCount);
				for (uint32_t I = 0; I < Abi.mShaderFallbackCount; ++I)
				{
					const auto& Src = Abi.mShaderFallbacks[I];
					FArdaComputeKernelShaderFallbackDesc Fb;
					Fb.mFallbackId = Src.mFallbackId ? Src.mFallbackId : "";
					Fb.mShaderFormat = Src.mShaderFormat ? Src.mShaderFormat : "";
					Fb.mEntryPoint = (Src.mEntryPoint && *Src.mEntryPoint) ? Src.mEntryPoint : "main";
					if (Src.mBytecode && Src.mBytecodeSize > 0)
					{
						Fb.mBytecode.assign(Src.mBytecode, Src.mBytecode + Src.mBytecodeSize);
					}
					if (Src.mBindingSlots && Src.mBindingSlotCount > 0)
					{
						Fb.mBindingSlots.assign(Src.mBindingSlots, Src.mBindingSlots + Src.mBindingSlotCount);
					}
					if (Src.mBindingKinds && Src.mBindingKindCount > 0)
					{
						Fb.mBindingKinds.assign(Src.mBindingKinds, Src.mBindingKinds + Src.mBindingKindCount);
					}
					Fb.mPushConstantSlot = Src.mPushConstantSlot;
					Fb.mRegisterSpace = Src.mRegisterSpace;
					if (Src.mRequiredFeatures && Src.mRequiredFeatureCount > 0)
					{
						for (uint32_t F = 0; F < Src.mRequiredFeatureCount; ++F)
						{
							if (Src.mRequiredFeatures[F] && *Src.mRequiredFeatures[F])
							{
								Fb.mRequiredFeatures.push_back(Src.mRequiredFeatures[F]);
							}
						}
					}
					Fb.mSelectDispatch = Src.mSelectDispatch;
					Out.mShaderFallbacks.push_back(eastl::move(Fb));
				}
			}

			Out.mSelectKernel = Abi.mSelectKernel;
			Out.mValidateInvocation = Abi.mValidateInvocation;
			Out.mLibraryLifetime = eastl::move(LibraryLifetime);

			if (const auto Status = ValidateKernelDesc(Out); !Status)
			{
				return {{}, Status};
			}
			return {eastl::move(Out), {}};
		}
	}

	// ================================
	// FArdaComputeKernelRegistry implementation
	// ================================

	struct FArdaComputeKernelRegistry::FArdaLoadedKernelExtension
	{
		eastl::string mExtensionId;
		eastl::string mVersion;
		std::filesystem::path mLibraryPath;
		eastl::shared_ptr<const void> mLibraryLifetime;
		eastl::vector<eastl::string> mKernelIds;
		void (*mShutdown)() = nullptr;
	};

	FArdaComputeKernelRegistry::FArdaComputeKernelRegistry() = default;

	FArdaComputeKernelRegistry::~FArdaComputeKernelRegistry()
	{
		eastl::vector<eastl::string> LoadedIds = GetLoadedExtensionIds();
		for (const auto& ExtId : LoadedIds)
		{
			(void)UnloadKernelExtension(ExtId.c_str());
		}
	}

	TArdaRHIResult<eastl::string> FArdaComputeKernelRegistry::LoadKernelExtension(
	    const std::filesystem::path& LibraryPath)
	{
		auto Library = FArdaComputeDynamicLibrary::Load(LibraryPath);
		if (!Library)
		{
			return {{}, Library.mStatus};
		}

		auto* Entry = reinterpret_cast<FArdaGetComputeKernelExtensionV1Fn>(
		    Library.mValue->GetSymbol(ArdaComputeKernelExtensionExportName));
		if (!Entry)
		{
			eastl::string Message = "Library does not export '";
			Message += ArdaComputeKernelExtensionExportName;
			Message += "'.";
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
		}

		const FArdaComputeKernelExtensionDescriptorV1* Descriptor = Entry();
		if (!Descriptor)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "Kernel extension entry point returned null descriptor.")};
		}
		if (Descriptor->mAbiVersion != ArdaComputeKernelExtensionAbiVersion ||
		    Descriptor->mStructSize < sizeof(FArdaComputeKernelExtensionDescriptorV1))
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			        "Kernel extension ABI version or descriptor size mismatch.")};
		}
		if (!Descriptor->mExtensionId || !*Descriptor->mExtensionId)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel extension ID must not be empty.")};
		}
		if (!Descriptor->mKernels || Descriptor->mKernelCount == 0)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "Kernel extension must export at least one kernel.")};
		}

		const eastl::string ExtensionId = Descriptor->mExtensionId;
		eastl::vector<eastl::shared_ptr<const FArdaComputeKernelDesc>> BuiltKernels;
		BuiltKernels.reserve(Descriptor->mKernelCount);

		for (uint32_t I = 0; I < Descriptor->mKernelCount; ++I)
		{
			auto Converted = ConvertAbiKernelDesc(Descriptor->mKernels[I], ExtensionId, Library.mValue);
			if (!Converted)
			{
				return {{}, Converted.mStatus};
			}
			for (const auto& Prior : BuiltKernels)
			{
				if (Prior->mKernelId == Converted.mValue.mKernelId)
				{
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "Duplicate kernel ID exported within the same Kernel Extension.")};
				}
			}
			BuiltKernels.push_back(eastl::make_shared<FArdaComputeKernelDesc>(eastl::move(Converted.mValue)));
		}

		auto Loaded = eastl::make_shared<FArdaLoadedKernelExtension>();
		Loaded->mExtensionId = ExtensionId;
		Loaded->mVersion = Descriptor->mExtensionVersion ? Descriptor->mExtensionVersion : "";
		Loaded->mLibraryPath = Library.mValue->GetPath();
		Loaded->mLibraryLifetime = Library.mValue;
		Loaded->mShutdown = Descriptor->mShutdown;

		{
			std::unique_lock<std::shared_mutex> WriteLock(mMutex);
			if (mExtensions.find(ExtensionId) != mExtensions.end())
			{
				eastl::string Message = "Kernel extension '";
				Message += ExtensionId;
				Message += "' is already loaded.";
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
			}
			for (const auto& Kernel : BuiltKernels)
			{
				if (mKernels.find(Kernel->mKernelId) != mKernels.end())
				{
					eastl::string Message = "Kernel '";
					Message += Kernel->mKernelId;
					Message += "' is already registered.";
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
				}
			}
			for (auto& Kernel : BuiltKernels)
			{
				Loaded->mKernelIds.push_back(Kernel->mKernelId);
				mKernels.emplace(Kernel->mKernelId, eastl::move(Kernel));
			}
			mExtensions.emplace(ExtensionId, eastl::move(Loaded));
			mEpoch.fetch_add(1, std::memory_order_acq_rel);
		}

		return {ExtensionId, {}};
	}

	TArdaRHIResult<eastl::vector<eastl::string>> FArdaComputeKernelRegistry::LoadKernelExtensionsFromDirectory(
	    const std::filesystem::path& Directory)
	{
		if (Directory.empty())
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel extension directory is empty.")};
		}
		std::error_code Ec;
		if (!std::filesystem::exists(Directory, Ec) || !std::filesystem::is_directory(Directory, Ec))
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "Kernel extension directory does not exist.")};
		}

		eastl::vector<eastl::string> LoadedIds;
		const auto Libraries = EnumerateArdaSharedLibraries(Directory);
		for (const auto& Path : Libraries)
		{
			auto Loaded = LoadKernelExtension(Path);
			if (Loaded)
			{
				LoadedIds.push_back(eastl::move(Loaded.mValue));
			}
		}
		return {eastl::move(LoadedIds), {}};
	}

	FArdaRHIStatus FArdaComputeKernelRegistry::RegisterKernelExtension(
	    const FArdaComputeKernelExtensionDescriptorV1* Descriptor)
	{
		if (!Descriptor)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Kernel extension descriptor must not be null.");
		}
		if (Descriptor->mAbiVersion != ArdaComputeKernelExtensionAbiVersion ||
		    Descriptor->mStructSize < sizeof(FArdaComputeKernelExtensionDescriptorV1))
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "Kernel extension ABI version or descriptor size mismatch.");
		}
		if (!Descriptor->mExtensionId || !*Descriptor->mExtensionId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel extension ID must not be empty.");
		}
		if (!Descriptor->mKernels || Descriptor->mKernelCount == 0)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Kernel extension must export at least one kernel.");
		}

		const eastl::string ExtensionId = Descriptor->mExtensionId;
		eastl::vector<eastl::shared_ptr<const FArdaComputeKernelDesc>> BuiltKernels;
		BuiltKernels.reserve(Descriptor->mKernelCount);
		for (uint32_t I = 0; I < Descriptor->mKernelCount; ++I)
		{
			auto Converted =
			    ConvertAbiKernelDesc(Descriptor->mKernels[I], ExtensionId, eastl::shared_ptr<const void>{});
			if (!Converted)
			{
				return Converted.mStatus;
			}
			for (const auto& Prior : BuiltKernels)
			{
				if (Prior->mKernelId == Converted.mValue.mKernelId)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Duplicate kernel ID exported within the same Kernel Extension.");
				}
			}
			BuiltKernels.push_back(eastl::make_shared<FArdaComputeKernelDesc>(eastl::move(Converted.mValue)));
		}

		auto Loaded = eastl::make_shared<FArdaLoadedKernelExtension>();
		Loaded->mExtensionId = ExtensionId;
		Loaded->mVersion = Descriptor->mExtensionVersion ? Descriptor->mExtensionVersion : "";
		Loaded->mShutdown = Descriptor->mShutdown;

		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		if (mExtensions.find(ExtensionId) != mExtensions.end())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel extension is already registered.");
		}
		for (const auto& Kernel : BuiltKernels)
		{
			if (mKernels.find(Kernel->mKernelId) != mKernels.end())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel ID is already registered.");
			}
		}
		for (auto& Kernel : BuiltKernels)
		{
			Loaded->mKernelIds.push_back(Kernel->mKernelId);
			mKernels.emplace(Kernel->mKernelId, eastl::move(Kernel));
		}
		mExtensions.emplace(ExtensionId, eastl::move(Loaded));
		mEpoch.fetch_add(1, std::memory_order_acq_rel);
		return {};
	}

	FArdaRHIStatus FArdaComputeKernelRegistry::RegisterKernel(FArdaComputeKernelDesc Kernel)
	{
		Kernel.mExtensionId.clear();
		if (const auto Status = ValidateKernelDesc(Kernel); !Status)
		{
			return Status;
		}
		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		if (mKernels.find(Kernel.mKernelId) != mKernels.end())
		{
			eastl::string Message = "Kernel '";
			Message += Kernel.mKernelId;
			Message += "' is already registered.";
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str());
		}
		auto Stored = eastl::make_shared<FArdaComputeKernelDesc>(eastl::move(Kernel));
		mKernels.emplace(Stored->mKernelId, eastl::move(Stored));
		mEpoch.fetch_add(1, std::memory_order_acq_rel);
		return {};
	}

	FArdaRHIStatus FArdaComputeKernelRegistry::UnloadKernelExtension(const char* ExtensionId)
	{
		if (!ExtensionId || !*ExtensionId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel extension ID must not be empty.");
		}
		eastl::shared_ptr<FArdaLoadedKernelExtension> Removed;
		{
			std::unique_lock<std::shared_mutex> WriteLock(mMutex);
			const auto Found = mExtensions.find(eastl::string(ExtensionId));
			if (Found == mExtensions.end())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel extension is not loaded.");
			}
			Removed = eastl::move(Found->second);
			mExtensions.erase(Found);
			for (const auto& KernelId : Removed->mKernelIds)
			{
				mKernels.erase(KernelId);
			}
			mEpoch.fetch_add(1, std::memory_order_acq_rel);
		}
		if (Removed->mShutdown)
		{
			Removed->mShutdown();
		}
		return {};
	}

	FArdaRHIStatus FArdaComputeKernelRegistry::UnregisterKernel(const char* KernelId)
	{
		if (!KernelId || !*KernelId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel ID must not be empty.");
		}
		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		const auto Found = mKernels.find(eastl::string(KernelId));
		if (Found == mKernels.end())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Kernel is not registered.");
		}
		if (!Found->second->mExtensionId.empty())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Kernel belongs to a loaded extension; unload the extension via UnloadKernelExtension.");
		}
		mKernels.erase(Found);
		mEpoch.fetch_add(1, std::memory_order_acq_rel);
		return {};
	}

	eastl::shared_ptr<const FArdaComputeKernelDesc> FArdaComputeKernelRegistry::FindKernel(const char* KernelId) const
	{
		if (!KernelId || !*KernelId)
		{
			return {};
		}
		std::shared_lock<std::shared_mutex> ReadLock(mMutex);
		const auto Found = mKernels.find(eastl::string(KernelId));
		return Found == mKernels.end() ? eastl::shared_ptr<const FArdaComputeKernelDesc>{} : Found->second;
	}

	eastl::vector<eastl::shared_ptr<const FArdaComputeKernelDesc>> FArdaComputeKernelRegistry::FindKernelsByFunctionality(
	    const char* FunctionalityTag) const
	{
		eastl::vector<eastl::shared_ptr<const FArdaComputeKernelDesc>> Result;
		if (!FunctionalityTag || !*FunctionalityTag)
		{
			return Result;
		}
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			for (const auto& Pair : mKernels)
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
			    return A->mKernelId < B->mKernelId;
		    });
		return Result;
	}

	eastl::vector<eastl::shared_ptr<const FArdaComputeKernelDesc>> FArdaComputeKernelRegistry::FindKernelsForRuntime(
	    const char* RuntimeId) const
	{
		eastl::vector<eastl::shared_ptr<const FArdaComputeKernelDesc>> Result;
		if (!RuntimeId || !*RuntimeId)
		{
			return Result;
		}
		const eastl::string Target(RuntimeId);
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			for (const auto& Pair : mKernels)
			{
				const auto& Kernel = *Pair.second;
				bool bMatch = false;
				for (const auto& Id : Kernel.mSupportedRuntimeIds)
				{
					if (Id == Target || Id == "*")
					{
						bMatch = true;
						break;
					}
				}
				if (!bMatch)
				{
					for (const auto& Bin : Kernel.mBinaries)
					{
						if (Bin.mRuntimeId == Target || Bin.mRuntimeId == "*")
						{
							bMatch = true;
							break;
						}
					}
				}
				if (bMatch)
				{
					Result.push_back(Pair.second);
				}
			}
		}
		eastl::sort(Result.begin(),
		    Result.end(),
		    [](const auto& A, const auto& B)
		    {
			    return A->mKernelId < B->mKernelId;
		    });
		return Result;
	}

	eastl::vector<eastl::string> FArdaComputeKernelRegistry::GetKernelIds() const
	{
		eastl::vector<eastl::string> Result;
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			Result.reserve(mKernels.size());
			for (const auto& Pair : mKernels)
			{
				Result.push_back(Pair.first);
			}
		}
		eastl::sort(Result.begin(), Result.end());
		return Result;
	}

	eastl::vector<eastl::string> FArdaComputeKernelRegistry::GetLoadedExtensionIds() const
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

	void FArdaComputeKernelRegistry::AddSearchDirectory(const std::filesystem::path& Directory)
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

	void FArdaComputeKernelRegistry::DiscoverExtensions()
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
				(void)LoadKernelExtension(Path);
			}
		}
	}

	uint64_t FArdaComputeKernelRegistry::GetMutationEpoch() const noexcept
	{
		return mEpoch.load(std::memory_order_acquire);
	}

	FArdaComputeKernelRegistry& GetArdaComputeKernelRegistry()
	{
		static FArdaComputeKernelRegistry& Instance = []() -> FArdaComputeKernelRegistry&
		{
			// Intentionally immortal for process lifetime to avoid atexit DLL unload order races.
			auto* Registry = new FArdaComputeKernelRegistry();
			const auto ExeDir = GetArdaExecutableDirectory();
			if (!ExeDir.empty())
			{
				Registry->AddSearchDirectory(ExeDir / "ComputeExtensions" / "Kernels");
			}
			for (const auto& EnvDir : GetArdaExtensionEnvDirectories("ARDA_KERNEL_EXTENSION_DIR"))
			{
				Registry->AddSearchDirectory(EnvDir);
			}
			Registry->DiscoverExtensions();
			return *Registry;
		}();
		return Instance;
	}
}

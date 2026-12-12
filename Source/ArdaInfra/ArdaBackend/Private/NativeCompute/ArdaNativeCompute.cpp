#include "ArdaBackend.h"
#include "NativeCompute/ArdaNativeCompute.h"
#include "RHI/Config/ArdaRHIValidation.h"
#include <EASTL/algorithm.h>
#include <EASTL/sort.h>
#include <EASTL/unordered_set.h>
#include <cstring>
#include <exception>
#include <mutex>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#else
#include <dlfcn.h>
#endif

namespace arda
{
#define ARDA_LINKED_NATIVE_COMPUTE_PROVIDER(Function) FArdaRHIStatus Function(FArdaNativeComputeRegistry&);
#include "ArdaLinkedNativeComputeProviders.inl"
#undef ARDA_LINKED_NATIVE_COMPUTE_PROVIDER

	struct FArdaNativeDeviceProviders
	{
		struct FArdaEntry
		{
			eastl::shared_ptr<const IArdaNativeComputeProvider> mProvider;
			eastl::shared_ptr<std::atomic<bool>> mActive;
			std::once_flag mProbed;
			TArdaRHIResult<FArdaNativeProviderSupport> mSupport;
		};

		uint64_t mSweepEpoch = 0;
		uint64_t mFeatureEpoch = 0;
		FArdaBackendFeatureListRef mBaseFeatures;
		FArdaBackendFeatureListRef mMergedFeatures;
		eastl::unordered_map<uint64_t, eastl::shared_ptr<FArdaEntry>> mEntries;
	};

	namespace
	{
		static_assert(static_cast<uint32_t>(EArdaNativePluginResourceState::Common) ==
		        static_cast<uint32_t>(EArdaRHIResourceState::Common),
		    "Plugin ABI Common state must match EArdaRHIResourceState::Common.");
		static_assert(static_cast<uint32_t>(EArdaNativePluginResourceState::UnorderedAccess) ==
		        static_cast<uint32_t>(EArdaRHIResourceState::UnorderedAccess),
		    "Plugin ABI UnorderedAccess state must match EArdaRHIResourceState::UnorderedAccess.");
		static_assert(static_cast<uint32_t>(EArdaNativePluginResourceState::NonPixelShaderResource) ==
		        static_cast<uint32_t>(EArdaRHIResourceState::NonPixelShaderResource),
		    "Plugin ABI NonPixelShaderResource state must match EArdaRHIResourceState::NonPixelShaderResource.");

		using detail::Invalid;
		using detail::Unsupported;

		std::atomic<uint64_t> gNextNativeProviderToken{1};
		std::atomic<uint64_t> gNativeProviderMutationEpoch{1};

		void CloseDynamicLibrary(void* Handle) noexcept
		{
			if (!Handle)
			{
				return;
			}
#if defined(_WIN32)
			FreeLibrary(static_cast<HMODULE>(Handle));
#else
			dlclose(Handle);
#endif
		}

		void SweepInactiveDeviceProviders(FArdaNativeDeviceProviders& Cache, uint64_t Epoch)
		{
			if (Cache.mSweepEpoch == Epoch)
			{
				return;
			}
			for (auto It = Cache.mEntries.begin(); It != Cache.mEntries.end();)
			{
				if (!It->second || !It->second->mActive || !It->second->mActive->load(std::memory_order_acquire))
				{
					It = Cache.mEntries.erase(It);
				}
				else
				{
					++It;
				}
			}
			Cache.mSweepEpoch = Epoch;
		}

		bool HasNames(const eastl::vector<eastl::string>& Names)
		{
			eastl::unordered_set<eastl::string> Seen;
			return !Names.empty() &&
			    eastl::all_of(Names.begin(),
			        Names.end(),
			        [&](const auto& Name)
			        {
				        return !Name.empty() && Seen.insert(Name).second;
			        });
		}

		bool SameOperandContract(const FArdaNativeOperand& A, const FArdaNativeOperand& B)
		{
			if (A.mSignature != B.mSignature || A.mParameterSize != B.mParameterSize ||
			    A.mResources.size() != B.mResources.size())
			{
				return false;
			}
			for (size_t I = 0; I < A.mResources.size(); ++I)
			{
				const auto& First = A.mResources[I];
				const auto& Second = B.mResources[I];
				if (First.mName != Second.mName || First.mType != Second.mType || First.mAccess != Second.mAccess ||
				    First.mFormat != Second.mFormat)
				{
					return false;
				}
			}
			return true;
		}

		bool ValidateKernelLayout(const FArdaNativeKernelLayout& Layout, size_t ParameterSize)
		{
			const auto Aligned = [](size_t Value)
			{
				return Value && !(Value & (Value - 1));
			};
			if (Layout.mParameterSize != ParameterSize || !Aligned(Layout.mParameterAlignment))
			{
				return false;
			}
			size_t End = 0;
			for (const auto& Arg : Layout.mArguments)
			{
				if (Arg.mKind > EArdaNativeArgumentKind::Surface || !Arg.mSize || !Aligned(Arg.mAlignment) ||
				    Arg.mAlignment > Layout.mParameterAlignment || Arg.mOffset % Arg.mAlignment || Arg.mOffset < End ||
				    Arg.mOffset > Layout.mParameterSize || Arg.mSize > Layout.mParameterSize - Arg.mOffset)
				{
					return false;
				}
				End = Arg.mOffset + Arg.mSize;
			}
			return true;
		}

		FArdaRHIStatus ValidateInvocation(const FArdaNativeOperand& Operand,
		    const FArdaNativeInvocation& Invocation,
		    const char* NativeProvider = nullptr)
		{
			if (Invocation.mResources.size() != Operand.mResources.size() ||
			    Invocation.mParameters.size() != Operand.mParameterSize)
			{
				return Invalid("The resource count or parameter byte count differs from the registered operand.");
			}
			for (size_t I = 0; I < Operand.mResources.size(); ++I)
			{
				const auto& Slot = Operand.mResources[I];
				const auto& View = Invocation.mResources[I];
				if (NativeProvider && Slot.mType == EArdaRHIResourceType::Count)
				{
					const auto& Resource = View.mNativeResource;
					if (!Resource || !Resource->GetProviderId() || !Resource->GetCategoryId() ||
					    std::strcmp(NativeProvider, Resource->GetProviderId()) ||
					    Slot.mCategory != Resource->GetCategoryId())
					{
						return Invalid("Converted native resource does not match its provider and category.");
					}
					continue;
				}
				if (!View.mResource || Slot.mType != View.mResource->GetResourceType())
				{
					return {EArdaRHIResult::InvalidArgument, Slot.mName + ": missing resource or incorrect kind."};
				}
				if (Slot.mType == EArdaRHIResourceType::Buffer)
				{
					const auto* Buffer = View.mResource ? View.mResource->AsBuffer() : nullptr;
					const auto& Range = View.mBufferRange;
					if (!Buffer || Range.mByteOffset >= Buffer->GetDesc().mByteSize || !Range.mByteSize ||
					    (Range.mByteSize != ArdaRHIWholeBuffer &&
					        Range.mByteSize > Buffer->GetDesc().mByteSize - Range.mByteOffset))
					{
						return {EArdaRHIResult::InvalidArgument, Slot.mName + ": buffer range is out of bounds."};
					}
				}
				if (Slot.mType == EArdaRHIResourceType::Texture)
				{
					const auto* Texture = View.mResource ? View.mResource->AsTexture() : nullptr;
					if (!Texture || View.mMipLevel >= Texture->GetDesc().mMipLevels ||
					    (Slot.mFormat != EArdaRHIFormat::Unknown && Slot.mFormat != Texture->GetDesc().mFormat))
					{
						return {EArdaRHIResult::InvalidArgument,
						    Slot.mName + ": texture format or mip does not match the slot."};
					}
				}
			}
			return !NativeProvider && Operand.mValidate ? Operand.mValidate(Invocation) : FArdaRHIStatus{};
		}

		FArdaNativePluginLaunchV1 ToPluginLaunch(const FArdaNativeLaunch& Launch) noexcept
		{
			FArdaNativePluginLaunchV1 Out;
			for (size_t Axis = 0; Axis < 3; ++Axis)
			{
				Out.mGridSize[Axis] = Launch.mGridSize[Axis];
				Out.mBlockSize[Axis] = Launch.mBlockSize[Axis];
			}
			Out.mSharedMemoryBytes = Launch.mSharedMemoryBytes;
			return Out;
		}

		FArdaNativeLaunch FromPluginLaunch(const FArdaNativePluginLaunchV1& Launch) noexcept
		{
			FArdaNativeLaunch Out;
			for (size_t Axis = 0; Axis < 3; ++Axis)
			{
				Out.mGridSize[Axis] = Launch.mGridSize[Axis];
				Out.mBlockSize[Axis] = Launch.mBlockSize[Axis];
			}
			Out.mSharedMemoryBytes = Launch.mSharedMemoryBytes;
			return Out;
		}

		eastl::vector<FArdaNativePluginResourceDimsV1> BuildPluginResourceDims(const FArdaNativeOperand& Operand,
		    const FArdaNativeInvocation& Invocation)
		{
			eastl::vector<FArdaNativePluginResourceDimsV1> Dims;
			Dims.reserve(Invocation.mResources.size());
			for (size_t I = 0; I < Invocation.mResources.size(); ++I)
			{
				FArdaNativePluginResourceDimsV1 Entry;
				const auto& Slot = Operand.mResources[I];
				const auto& View = Invocation.mResources[I];
				if (Slot.mType == EArdaRHIResourceType::Buffer)
				{
					Entry.mKind = EArdaNativePluginResourceKind::Buffer;
					if (const auto* Buffer = View.mResource ? View.mResource->AsBuffer() : nullptr)
					{
						Entry.mByteSize = View.mBufferRange.Resolve(Buffer->GetDesc()).mByteSize;
						Entry.mFormat = static_cast<uint32_t>(Buffer->GetDesc().mFormat);
					}
				}
				else if (Slot.mType == EArdaRHIResourceType::Texture)
				{
					Entry.mKind = EArdaNativePluginResourceKind::Texture;
					if (const auto* Texture = View.mResource ? View.mResource->AsTexture() : nullptr)
					{
						const auto& Desc = Texture->GetDesc();
						Entry.mWidth = GetArdaRHITextureMipExtent(Desc.mWidth, View.mMipLevel);
						Entry.mHeight = GetArdaRHITextureMipExtent(Desc.mHeight, View.mMipLevel);
						Entry.mDepth = GetArdaRHITextureMipExtent(Desc.mDepth, View.mMipLevel);
						Entry.mArraySize = Desc.mArraySize;
						Entry.mMipLevel = View.mMipLevel;
						Entry.mFormat = static_cast<uint32_t>(Desc.mFormat);
					}
				}
				else
				{
					Entry.mKind = EArdaNativePluginResourceKind::Opaque;
				}
				Dims.push_back(Entry);
			}
			return Dims;
		}

		struct FArdaResolvedPluginSelection
		{
			eastl::shared_ptr<const IArdaNativeKernelSource> mSource;
			eastl::string mBinaryId;
			FArdaNativeLaunch mLaunch;
		};

		class FArdaInternalPluginBinding : public IArdaNativePluginBinding
		{
		public:
			[[nodiscard]] virtual const eastl::vector<FArdaNativeResourceSlot>& GetNativeResources() const noexcept = 0;
			[[nodiscard]] virtual const eastl::vector<EArdaRHIResourceState>& GetGraphicsStates() const noexcept = 0;

			[[nodiscard]] virtual TArdaRHIResult<FArdaResolvedPluginSelection> SelectAndResolve(
			    const eastl::shared_ptr<const IArdaNativeComputeProvider>& Provider,
			    const FArdaNativeProviderSupport& Support,
			    const FArdaNativeComputeContext& Context,
			    const FArdaNativeOperand& Operand,
			    const FArdaNativeInvocation* Invocation) const = 0;

			[[nodiscard]] virtual eastl::shared_ptr<const IArdaNativePluginBinding> CloneWithSlotMetadata(
			    eastl::vector<FArdaNativeResourceSlot> NativeResources,
			    eastl::vector<EArdaRHIResourceState> GraphicsStates) const = 0;
		};

		struct FArdaPluginBinaryRecord
		{
			eastl::string mBinaryId;
			eastl::string mProviderId;
			uint32_t mTargetArch = 0;
			bool mbExactArch = false;
			FArdaNativeKernelBinary mBinary;
		};

		class FArdaExternalPluginBinding final : public FArdaInternalPluginBinding
		{
		public:
			eastl::string mPluginId;
			eastl::vector<eastl::string> mSupportedProviders;
			FArdaNativeKernelLayout mLayout;
			eastl::vector<FArdaNativeResourceSlot> mNativeResources;
			eastl::vector<EArdaRHIResourceState> mGraphicsStates;
			eastl::vector<FArdaPluginBinaryRecord> mBinaries;
			FArdaNativePluginSelectFnV1 mSelectKernel = nullptr;
			FArdaNativePluginValidateFnV1 mValidateInvocation = nullptr;

			const char* GetPluginId() const noexcept override
			{
				return mPluginId.c_str();
			}

			const eastl::vector<eastl::string>& GetSupportedProviders() const noexcept override
			{
				return mSupportedProviders;
			}

			const eastl::vector<FArdaNativeResourceSlot>& GetNativeResources() const noexcept override
			{
				return mNativeResources;
			}

			const eastl::vector<EArdaRHIResourceState>& GetGraphicsStates() const noexcept override
			{
				return mGraphicsStates;
			}

			TArdaRHIResult<FArdaResolvedPluginSelection> SelectAndResolve(
			    const eastl::shared_ptr<const IArdaNativeComputeProvider>& Provider,
			    const FArdaNativeProviderSupport& Support,
			    const FArdaNativeComputeContext& Context,
			    const FArdaNativeOperand& Operand,
			    const FArdaNativeInvocation* Invocation) const override
			{
				const auto& ProviderDesc = Provider->GetDesc();
				FArdaNativePluginSelectInputV1 Input;
				Input.mDevice.mProviderId = ProviderDesc.mId.c_str();
				Input.mDevice.mGraphicsBackend = Context.mDevice->GetBackendName();
				Input.mDevice.mComputeArch = Support.mComputeArch;
				Input.mDevice.mMaxThreadsPerBlock = Support.mMaxThreadsPerBlock;
				Input.mDevice.mMaxSharedMemoryBytes = Support.mMaxSharedMemoryBytes;
				Input.mDevice.mQueueType = static_cast<uint32_t>(Context.mQueue);
				Input.mbProbeOnly = Invocation ? 0 : 1;

				eastl::vector<FArdaNativePluginResourceDimsV1> Dims;
				if (Invocation)
				{
					Dims = BuildPluginResourceDims(Operand, *Invocation);
					Input.mResources = Dims.data();
					Input.mResourceCount = static_cast<uint32_t>(Dims.size());
					Input.mParameters = Invocation->mParameters.data();
					Input.mParameterSize = Invocation->mParameters.size();
					Input.mDefaultLaunch = ToPluginLaunch(Invocation->mLaunch);

					if (mValidateInvocation && !Operand.mValidate)
					{
						char ErrorBuffer[256] = {};
						const auto Valid = mValidateInvocation(&Input, ErrorBuffer, sizeof(ErrorBuffer));
						if (Valid != EArdaNativePluginStatus::Ok)
						{
							const char* Msg = ErrorBuffer[0] ? ErrorBuffer : "Plugin rejected invocation arguments.";
							return {{},
							    FArdaRHIStatus::Error(Valid == EArdaNativePluginStatus::Unsupported
							            ? EArdaRHIResult::Unsupported
							            : (Valid == EArdaNativePluginStatus::BackendFailure
							                      ? EArdaRHIResult::BackendFailure
							                      : EArdaRHIResult::InvalidArgument),
							        Msg)};
						}
					}
				}

				FArdaNativePluginSelectionV1 Selection;
				Selection.mLaunch = Input.mDefaultLaunch;
				const auto SelectStatus = mSelectKernel(&Input, &Selection);
				if (SelectStatus != EArdaNativePluginStatus::Ok)
				{
					const char* Msg = Selection.mErrorMessage[0]
					    ? Selection.mErrorMessage
					    : "Plugin found no compatible kernel binary for this platform or input dimensions.";
					return {{},
					    FArdaRHIStatus::Error(SelectStatus == EArdaNativePluginStatus::Unsupported
					            ? EArdaRHIResult::Unsupported
					            : (SelectStatus == EArdaNativePluginStatus::BackendFailure
					                      ? EArdaRHIResult::BackendFailure
					                      : EArdaRHIResult::InvalidArgument),
					        Msg)};
				}
				if (Selection.mBinaryIndex >= mBinaries.size())
				{
					return {{}, Invalid("Plugin selector returned an out-of-range binary index.")};
				}

				const auto& Record = mBinaries[Selection.mBinaryIndex];
				if (!Record.mProviderId.empty() && Record.mProviderId != "*" &&
				    Record.mProviderId != ProviderDesc.mId &&
				    eastl::find(ProviderDesc.mSourceFormats.begin(),
				        ProviderDesc.mSourceFormats.end(),
				        Record.mBinary.mFormat) == ProviderDesc.mSourceFormats.end())
				{
					return {{}, Unsupported("Selected plugin binary is incompatible with this native provider.")};
				}
				if (Record.mbExactArch && Record.mTargetArch != 0 && Support.mComputeArch != 0 &&
				    Record.mTargetArch != Support.mComputeArch)
				{
					return {{}, Unsupported("Selected plugin binary requires a different target architecture.")};
				}

				auto Loaded = ResolveCachedBinary(Provider, Selection.mBinaryIndex);
				if (!Loaded)
				{
					return {{}, eastl::move(Loaded.mStatus)};
				}
				FArdaResolvedPluginSelection Result;
				Result.mSource = eastl::move(Loaded.mValue);
				Result.mBinaryId = Record.mBinaryId;
				Result.mLaunch = FromPluginLaunch(Selection.mLaunch);
				return {eastl::move(Result), {}};
			}

			eastl::shared_ptr<const IArdaNativePluginBinding> CloneWithSlotMetadata(
			    eastl::vector<FArdaNativeResourceSlot> NativeResources,
			    eastl::vector<EArdaRHIResourceState> GraphicsStates) const override
			{
				auto Copy = eastl::make_shared<FArdaExternalPluginBinding>();
				Copy->mPluginId = mPluginId;
				Copy->mSupportedProviders = mSupportedProviders;
				Copy->mLayout = mLayout;
				Copy->mNativeResources = eastl::move(NativeResources);
				Copy->mGraphicsStates = eastl::move(GraphicsStates);
				Copy->mBinaries = mBinaries;
				Copy->mSelectKernel = mSelectKernel;
				Copy->mValidateInvocation = mValidateInvocation;
				return Copy;
			}

		private:
			TArdaRHIResult<eastl::shared_ptr<const IArdaNativeKernelSource>> ResolveCachedBinary(
			    const eastl::shared_ptr<const IArdaNativeComputeProvider>& Provider,
			    uint32_t BinaryIndex) const
			{
				std::lock_guard Lock(mCacheMutex);
				for (const auto& Entry : mCache)
				{
					if (Entry.mBinaryIndex == BinaryIndex && Entry.mProvider.lock() == Provider && Entry.mSource)
					{
						return {Entry.mSource, {}};
					}
				}
				auto Loaded = Provider->LoadKernel(mBinaries[BinaryIndex].mBinary, mLayout);
				if (!Loaded && Loaded.mStatus.mCode == EArdaRHIResult::InvalidArgument)
				{
					Loaded.mStatus.mCode = EArdaRHIResult::BackendFailure;
				}
				if (Loaded && !Loaded.mValue)
				{
					return {{}, Invalid("Provider returned an empty kernel.")};
				}
				if (Loaded)
				{
					mCache.push_back({BinaryIndex, Provider, Loaded.mValue});
				}
				return Loaded;
			}

			struct FArdaBinaryCacheEntry
			{
				uint32_t mBinaryIndex = 0;
				eastl::weak_ptr<const IArdaNativeComputeProvider> mProvider;
				eastl::shared_ptr<const IArdaNativeKernelSource> mSource;
			};

			mutable std::mutex mCacheMutex;
			mutable eastl::vector<FArdaBinaryCacheEntry> mCache;
		};

		class FArdaPackagedKernelBinding final : public FArdaInternalPluginBinding
		{
		public:
			FArdaPackagedKernelBinding(FArdaNativeKernelKey Key,
			    FArdaNativeKernelLayout Layout,
			    eastl::vector<FArdaNativeResourceSlot> NativeResources = {},
			    eastl::vector<EArdaRHIResourceState> GraphicsStates = {})
			    : mKey(eastl::move(Key)),
			      mLayout(eastl::move(Layout)),
			      mSupportedProviders({mKey.mProvider}),
			      mNativeResources(eastl::move(NativeResources)),
			      mGraphicsStates(eastl::move(GraphicsStates))
			{
			}

			const char* GetPluginId() const noexcept override
			{
				return mKey.mLibrary.c_str();
			}

			const eastl::vector<eastl::string>& GetSupportedProviders() const noexcept override
			{
				return mSupportedProviders;
			}

			const eastl::vector<FArdaNativeResourceSlot>& GetNativeResources() const noexcept override
			{
				return mNativeResources;
			}

			const eastl::vector<EArdaRHIResourceState>& GetGraphicsStates() const noexcept override
			{
				return mGraphicsStates;
			}

			TArdaRHIResult<FArdaResolvedPluginSelection> SelectAndResolve(
			    const eastl::shared_ptr<const IArdaNativeComputeProvider>& Provider,
			    const FArdaNativeProviderSupport&,
			    const FArdaNativeComputeContext&,
			    const FArdaNativeOperand&,
			    const FArdaNativeInvocation* Invocation) const override
			{
				auto Loaded = Resolve(Provider);
				if (!Loaded)
				{
					return {{}, eastl::move(Loaded.mStatus)};
				}
				FArdaResolvedPluginSelection Result;
				Result.mSource = eastl::move(Loaded.mValue);
				Result.mBinaryId = mKey.mName;
				if (Invocation)
				{
					Result.mLaunch = Invocation->mLaunch;
				}
				return {eastl::move(Result), {}};
			}

			eastl::shared_ptr<const IArdaNativePluginBinding> CloneWithSlotMetadata(
			    eastl::vector<FArdaNativeResourceSlot> NativeResources,
			    eastl::vector<EArdaRHIResourceState> GraphicsStates) const override
			{
				return eastl::make_shared<FArdaPackagedKernelBinding>(mKey,
				    mLayout,
				    eastl::move(NativeResources),
				    eastl::move(GraphicsStates));
			}

		private:
			TArdaRHIResult<eastl::shared_ptr<const IArdaNativeKernelSource>> Resolve(
			    const eastl::shared_ptr<const IArdaNativeComputeProvider>& Provider) const
			{
				std::lock_guard Lock(mMutex);
				if (mProvider.lock() == Provider && mSource)
				{
					return {mSource, {}};
				}
				auto Binary = FindArdaNativeKernelBinary(mKey);
				if (!Binary)
				{
					if (Binary.mStatus.mCode == EArdaRHIResult::InvalidArgument)
					{
						Binary.mStatus.mCode = EArdaRHIResult::BackendFailure;
					}
					return {{}, eastl::move(Binary.mStatus)};
				}
				auto Loaded = Provider->LoadKernel(*Binary.mValue, mLayout);
				if (!Loaded && Loaded.mStatus.mCode == EArdaRHIResult::InvalidArgument)
				{
					Loaded.mStatus.mCode = EArdaRHIResult::BackendFailure;
				}
				if (Loaded && !Loaded.mValue)
				{
					return {{}, Invalid("Provider returned an empty kernel.")};
				}
				if (Loaded)
				{
					mProvider = Provider;
					mSource = Loaded.mValue;
				}
				return Loaded;
			}

			FArdaNativeKernelKey mKey;
			FArdaNativeKernelLayout mLayout;
			eastl::vector<eastl::string> mSupportedProviders;
			eastl::vector<FArdaNativeResourceSlot> mNativeResources;
			eastl::vector<EArdaRHIResourceState> mGraphicsStates;
			mutable std::mutex mMutex;
			mutable eastl::weak_ptr<const IArdaNativeComputeProvider> mProvider;
			mutable eastl::shared_ptr<const IArdaNativeKernelSource> mSource;
		};

		struct FArdaDirectResourceConversion
		{
			FArdaRHIStatus operator()(const FArdaNativeConversionContext&, FArdaNativeConversion&) const
			{
				return {};
			}
		};

		struct FArdaProviderDefaultGraphicsToNative
		{
			FArdaRHIStatus operator()(const FArdaNativeConversionContext& Context,
			    FArdaNativeConversion& Conversion) const
			{
				return Context.mProvider.PrepareDefaultGraphicsToNative(Context, Conversion);
			}
		};

		struct FArdaProviderDefaultNativeToGraphics
		{
			FArdaRHIStatus operator()(const FArdaNativeConversionContext& Context,
			    FArdaNativeConversion& Conversion) const
			{
				return Context.mProvider.PrepareDefaultNativeToGraphics(Context, Conversion);
			}
		};

		void RestoreConversions(FArdaNativeOperand& Local, const FArdaNativeOperand& Registered)
		{
			if (Registered.mGraphicsToNative && !HasArdaNativeResourceConversions(Local))
			{
				Local.mGraphicsToNative = Registered.mGraphicsToNative;
				Local.mNativeToGraphics = Registered.mNativeToGraphics;
				Local.mbDirectConversion = Registered.mbDirectConversion;
			}
			const auto* LocalBinding = dynamic_cast<const FArdaInternalPluginBinding*>(Local.mPluginBinding.get());
			const auto* RegBinding = dynamic_cast<const FArdaInternalPluginBinding*>(Registered.mPluginBinding.get());
			if (LocalBinding && RegBinding &&
			    (!RegBinding->GetNativeResources().empty() || !RegBinding->GetGraphicsStates().empty()))
			{
				Local.mPluginBinding = LocalBinding->CloneWithSlotMetadata(RegBinding->GetNativeResources(),
				    RegBinding->GetGraphicsStates());
			}
		}

		FArdaRHIStatus RecordBoundary(const eastl::vector<FArdaNativeWorkRef>& Work, IArdaRHICommandList& Commands)
		{
			for (const auto& Item : Work)
			{
				if (auto Status = Item->Record(Commands); !Status)
				{
					return Status;
				}
			}
			return {};
		}

		TArdaRHIResult<FArdaNativeWorkRef> TryPluginProvider(
		    const eastl::shared_ptr<const IArdaNativeComputeProvider>& Provider,
		    const FArdaNativeProviderSupport& Support,
		    const FArdaNativeComputeContext& Context,
		    const FArdaNativeOperand& Operand,
		    const FArdaInternalPluginBinding& Binding,
		    const FArdaNativeInvocation* Invocation,
		    const FArdaNativeRouteCheck& CheckRoute,
		    FArdaNativeConversion& Conversion,
		    eastl::string& OutBinaryId)
		try
		{
			auto Selected = Binding.SelectAndResolve(Provider, Support, Context, Operand, Invocation);
			if (!Selected)
			{
				return {{}, eastl::move(Selected.mStatus)};
			}
			auto Source = eastl::move(Selected.mValue.mSource);
			OutBinaryId = eastl::move(Selected.mValue.mBinaryId);

			const auto& Desc = Provider->GetDesc();
			if (eastl::find(Desc.mSourceFormats.begin(), Desc.mSourceFormats.end(), Source->GetFormat()) ==
			    Desc.mSourceFormats.end())
			{
				return {{}, Unsupported("Provider cannot load this source format.")};
			}
			if (!Operand.mGraphicsToNative || !Operand.mNativeToGraphics ||
			    (Operand.mbRequiresRegisteredConversions && !HasArdaNativeResourceConversions(Operand)))
			{
				return {{}, Unsupported("The registered operand's resource conversions are unavailable.")};
			}
			const auto& NativeResources = Binding.GetNativeResources();
			FArdaNativeOperand NativeContract;
			if (!NativeResources.empty())
			{
				NativeContract = Operand;
				NativeContract.mResources = NativeResources;
			}
			const auto& NativeOperand = NativeResources.empty() ? Operand : NativeContract;
			for (const auto& Slot : NativeOperand.mResources)
			{
				if (!Slot.mCategory.empty() &&
				    !eastl::any_of(Desc.mResourceCategories.begin(),
				        Desc.mResourceCategories.end(),
				        [&](const auto& Category)
				        {
					        return Category.mId == Slot.mCategory && Category.mType == Slot.mType;
				        }))
				{
					return {{}, Unsupported("Provider does not support the requested native resource category.")};
				}
			}
			if (auto Status = Provider->CheckSupport(Context, NativeOperand, *Source); !Status)
			{
				return {{}, eastl::move(Status)};
			}
			Conversion.mGraphicsStates = Binding.GetGraphicsStates();
			if (Conversion.mGraphicsStates.empty())
			{
				for (const auto& Slot : NativeOperand.mResources)
				{
					Conversion.mGraphicsStates.push_back(Provider->GetRequiredState(Slot));
				}
			}
			if (!Invocation)
			{
				return {{},
				    CheckRoute ? CheckRoute(EArdaNativeComputeRoute::Native, Source.get(), Conversion.mGraphicsStates)
				               : FArdaRHIStatus{}};
			}

			const FArdaNativeConversionContext Boundary{Context,
			    *Provider,
			    Operand.mResources,
			    NativeOperand.mResources,
			    *Invocation};
			Conversion.mNative = *Invocation;
			Conversion.mNative.mLaunch = Selected.mValue.mLaunch;
			if (auto Status = Operand.mGraphicsToNative(Boundary, Conversion); !Status)
			{
				return {{}, eastl::move(Status)};
			}
			if (auto Status = ValidateInvocation(NativeOperand, Conversion.mNative, Desc.mId.c_str()); !Status)
			{
				return {{}, eastl::move(Status)};
			}
			if (Conversion.mGraphicsStates.size() != Operand.mResources.size())
			{
				return {{}, Invalid("A conversion must declare one graphics boundary state per resource.")};
			}
			bool NeedsStateRestore = false;
			for (size_t I = 0; I < NativeOperand.mResources.size(); ++I)
			{
				const auto& Slot = NativeOperand.mResources[I];
				const auto& View = Conversion.mNative.mResources[I];
				auto Handoff = Provider->QueryHandoff(Context, Slot, View);
				if (!Handoff)
				{
					return {{}, eastl::move(Handoff.mStatus)};
				}
				if (Handoff.mValue.mKind != EArdaNativeHandoff::Direct)
				{
					return {{},
					    {EArdaRHIResult::Unsupported,
					        Slot.mName + ": converted view cannot be bound by this provider."}};
				}
				if (Conversion.mGraphicsStates[I] == EArdaRHIResourceState::Unknown)
				{
					Conversion.mGraphicsStates[I] = Handoff.mValue.mRequiredState;
				}
				if (Handoff.mValue.mRequiredState == EArdaRHIResourceState::Unknown ||
				    Conversion.mGraphicsStates[I] == EArdaRHIResourceState::Unknown)
				{
					return {{}, Invalid("A native handoff requires an explicit graphics state.")};
				}
				if (View.mResource == Invocation->mResources[I].mResource &&
				    Conversion.mGraphicsStates[I] != Handoff.mValue.mRequiredState)
				{
					NeedsStateRestore = true;
				}
			}
			if (CheckRoute)
			{
				if (auto Status = CheckRoute(EArdaNativeComputeRoute::Native, Source.get(), Conversion.mGraphicsStates);
				    !Status)
				{
					return {{}, eastl::move(Status)};
				}
			}
			auto Prepared =
			    Provider->Prepare(Context, NativeOperand, *Source, Conversion.mNative, Conversion.mNative.mLaunch);
			if (!Prepared || !Prepared.mValue)
			{
				return Prepared;
			}
			if (auto Status = Operand.mNativeToGraphics(Boundary, Conversion); !Status)
			{
				return {{}, eastl::move(Status)};
			}
			if (NeedsStateRestore && (Conversion.mBeforeNative.empty() || Conversion.mAfterNative.empty()))
			{
				return {{},
				    Unsupported(
				        "A direct binding with different graphics and native states needs both boundary transitions.")};
			}
			if (eastl::find(Conversion.mBeforeNative.begin(), Conversion.mBeforeNative.end(), nullptr) !=
			        Conversion.mBeforeNative.end() ||
			    eastl::find(Conversion.mAfterNative.begin(), Conversion.mAfterNative.end(), nullptr) !=
			        Conversion.mAfterNative.end())
			{
				return {{}, Invalid("A resource conversion returned empty recording work.")};
			}
			return Prepared;
		}
		catch (const std::exception& Error)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what())};
		}
		catch (...)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Native plugin preparation threw an exception.")};
		}

		eastl::string ResolveDeviceShaderFormat(const IArdaRHIDevice& Device)
		{
			if (const char* Direct = Device.GetShaderBinaryFormat(); Direct && *Direct)
			{
				return Direct;
			}
			FArdaShaderTarget Target;
			if (const char* Backend = Device.GetBackendName();
			    Backend && *Backend && ResolveShaderTarget(Backend, Target))
			{
				switch (Target.mBinaryFormat)
				{
				case EArdaShaderBinaryFormat::Dxil:
					return "dxil";
				case EArdaShaderBinaryFormat::Spirv:
					return "spirv";
				case EArdaShaderBinaryFormat::BackendDefined:
				default:
					return Target.mBackendName;
				}
			}
			return {};
		}

		FArdaRHIStatus CheckFallback(const FArdaNativeShaderFallback& Fallback,
		    const FArdaNativeComputeContext& Context)
		{
			if (Fallback.mRoute == EArdaNativeComputeRoute::GraphicsShader &&
			    Context.mQueue != EArdaRHIQueueType::Graphics)
			{
				return Unsupported("The graphics shader fallback needs a graphics command list.");
			}
			if (!Fallback.mShaderFormat.empty() && Fallback.mShaderFormat != "*")
			{
				const auto DeviceFormat = ResolveDeviceShaderFormat(*Context.mDevice);
				if (DeviceFormat.empty() || DeviceFormat != Fallback.mShaderFormat)
				{
					return Unsupported("Shader fallback targets a different graphics shader bytecode format.");
				}
			}
			return Context.mDevice->RequireFeatures(Fallback.mRequiredFeatures);
		}

		class FArdaCallbackWork final : public IArdaNativePreparedWork
		{
		public:
			explicit FArdaCallbackWork(eastl::function<FArdaRHIStatus(IArdaRHICommandList&)> Callback)
			    : mCallback(eastl::move(Callback))
			{
			}

			FArdaRHIStatus Record(IArdaRHICommandList& Commands) const override
			{
				return mCallback(Commands);
			}

		private:
			eastl::function<FArdaRHIStatus(IArdaRHICommandList&)> mCallback;
		};

		EArdaRHIBindingType ResolvePluginShaderBindingType(const FArdaNativeResourceSlot& Slot,
		    const FArdaNativeResourceView& View,
		    EArdaNativePluginShaderBindingKind Kind)
		{
			switch (Kind)
			{
			case EArdaNativePluginShaderBindingKind::RawBufferSRV:
				return EArdaRHIBindingType::RawBufferSRV;
			case EArdaNativePluginShaderBindingKind::RawBufferUAV:
				return EArdaRHIBindingType::RawBufferUAV;
			case EArdaNativePluginShaderBindingKind::StructuredBufferSRV:
				return EArdaRHIBindingType::StructuredBufferSRV;
			case EArdaNativePluginShaderBindingKind::StructuredBufferUAV:
				return EArdaRHIBindingType::StructuredBufferUAV;
			case EArdaNativePluginShaderBindingKind::TextureSRV:
				return EArdaRHIBindingType::TextureSRV;
			case EArdaNativePluginShaderBindingKind::TextureUAV:
				return EArdaRHIBindingType::TextureUAV;
			case EArdaNativePluginShaderBindingKind::Auto:
			default:
				break;
			}
			const bool bRead = Slot.mAccess == EArdaComputeAccess::Read;
			if (Slot.mType == EArdaRHIResourceType::Buffer)
			{
				if (const auto* Buffer = View.mResource ? View.mResource->AsBuffer() : nullptr)
				{
					const auto Usage = Buffer->GetDesc().mUsage;
					if (HasAnyFlags(Usage, EArdaRHIBufferUsage::Structured) &&
					    !HasAnyFlags(Usage, EArdaRHIBufferUsage::Raw))
					{
						return bRead ? EArdaRHIBindingType::StructuredBufferSRV
						             : EArdaRHIBindingType::StructuredBufferUAV;
					}
				}
				return bRead ? EArdaRHIBindingType::RawBufferSRV : EArdaRHIBindingType::RawBufferUAV;
			}
			return bRead ? EArdaRHIBindingType::TextureSRV : EArdaRHIBindingType::TextureUAV;
		}

		struct FArdaPluginShaderFallbackPayload
		{
			eastl::string mOperatorId;
			eastl::string mFallbackId;
			eastl::string mEntryPoint;
			eastl::vector<uint8_t> mBytes;
			eastl::vector<FArdaNativeResourceSlot> mSlots;
			eastl::vector<uint32_t> mBindingSlots;
			eastl::vector<EArdaNativePluginShaderBindingKind> mBindingKinds;
			uint32_t mParameterBindingSlot = 0;
			bool mbUseConstantBuffer = false;
			FArdaNativePluginShaderDispatchFnV1 mSelectDispatch = nullptr;
		};

		TArdaRHIResult<FArdaNativeShaderFallback> BuildPluginShaderFallback(const char* PluginId,
		    const FArdaNativeOperand& Operand,
		    const FArdaNativePluginShaderFallbackV1& Desc)
		{
			if (!Desc.mFallbackId || !*Desc.mFallbackId || !Desc.mShaderFormat || !*Desc.mShaderFormat ||
			    !Desc.mEntryPoint || !*Desc.mEntryPoint || !Desc.mBytes || !Desc.mByteSize)
			{
				return {{},
				    Invalid(
				        "Plugin compute shader fallback requires an ID, shader format, entry point, and bytecode.")};
			}
			if (Desc.mBindingSlotCount && (Desc.mBindingSlotCount != Operand.mResources.size() || !Desc.mBindingSlots))
			{
				return {{}, Invalid("Plugin shader fallback binding slots must match the operand resource count.")};
			}
			if (Desc.mBindingKindCount && (Desc.mBindingKindCount != Operand.mResources.size() || !Desc.mBindingKinds))
			{
				return {{}, Invalid("Plugin shader fallback binding kinds must match the operand resource count.")};
			}
			if (Desc.mRequiredFeatureCount && !Desc.mRequiredFeatures)
			{
				return {{}, Invalid("Plugin shader fallback declared required features without a feature list.")};
			}

			FArdaNativeShaderFallback Fallback;
			Fallback.mRoute = EArdaNativeComputeRoute::ComputeShader;
			Fallback.mShaderFormat = Desc.mShaderFormat;
			Fallback.mPluginId = PluginId;
			for (uint32_t I = 0; I < Desc.mRequiredFeatureCount; ++I)
			{
				const char* FeatureName = Desc.mRequiredFeatures[I];
				if (!FeatureName || !IsArdaBackendFeatureName(FeatureName))
				{
					return {{}, Invalid("Plugin shader fallback declared an invalid Arda feature requirement.")};
				}
				Fallback.mRequiredFeatures.Require(FeatureName);
			}

			auto Payload = eastl::make_shared<FArdaPluginShaderFallbackPayload>();
			Payload->mOperatorId = Operand.mId;
			Payload->mFallbackId = Desc.mFallbackId;
			Payload->mEntryPoint = Desc.mEntryPoint;
			Payload->mBytes.assign(Desc.mBytes, Desc.mBytes + Desc.mByteSize);
			Payload->mSlots = Operand.mResources;
			Payload->mBindingSlots.reserve(Operand.mResources.size());
			Payload->mBindingKinds.reserve(Operand.mResources.size());
			for (uint32_t I = 0; I < Operand.mResources.size(); ++I)
			{
				Payload->mBindingSlots.push_back(Desc.mBindingSlotCount ? Desc.mBindingSlots[I] : I);
				if (Desc.mBindingKindCount)
				{
					if (static_cast<uint8_t>(Desc.mBindingKinds[I]) >
					    static_cast<uint8_t>(EArdaNativePluginShaderBindingKind::TextureUAV))
					{
						return {{}, Invalid("Plugin shader fallback has an invalid binding kind.")};
					}
					Payload->mBindingKinds.push_back(Desc.mBindingKinds[I]);
				}
				else
				{
					Payload->mBindingKinds.push_back(EArdaNativePluginShaderBindingKind::Auto);
				}
			}
			Payload->mParameterBindingSlot = Desc.mParameterBindingSlot;
			Payload->mbUseConstantBuffer = Desc.mbUseConstantBuffer != 0;
			Payload->mSelectDispatch = Desc.mSelectDispatch;

			Fallback.mPrepare = [Payload = eastl::move(Payload)](const FArdaNativeComputeContext& Context,
			                        const FArdaNativeInvocation& Invocation) -> TArdaRHIResult<FArdaNativeWorkRef>
			{
				uint32_t GroupCount[3] = {Invocation.mLaunch.mGridSize[0],
				    Invocation.mLaunch.mGridSize[1],
				    Invocation.mLaunch.mGridSize[2]};
				eastl::vector<uint8_t> Constants = Invocation.mParameters;

				if (Payload->mSelectDispatch)
				{
					FArdaNativeOperand Contract;
					Contract.mResources = Payload->mSlots;
					const auto Dims = BuildPluginResourceDims(Contract, Invocation);
					FArdaNativePluginSelectInputV1 Input;
					Input.mDevice.mProviderId = "graphics-shader";
					Input.mDevice.mGraphicsBackend = Context.mDevice->GetBackendName();
					Input.mDevice.mQueueType = static_cast<uint32_t>(Context.mQueue);
					Input.mResources = Dims.data();
					Input.mResourceCount = static_cast<uint32_t>(Dims.size());
					Input.mParameters = Invocation.mParameters.data();
					Input.mParameterSize = Invocation.mParameters.size();
					Input.mDefaultLaunch = ToPluginLaunch(Invocation.mLaunch);
					Input.mbProbeOnly = 0;

					FArdaNativePluginShaderDispatchV1 Dispatch;
					for (size_t Axis = 0; Axis < 3; ++Axis)
					{
						Dispatch.mGroupCount[Axis] = GroupCount[Axis];
					}
					const auto Status = Payload->mSelectDispatch(&Input, &Dispatch);
					if (Status != EArdaNativePluginStatus::Ok)
					{
						const char* Msg = Dispatch.mErrorMessage[0]
						    ? Dispatch.mErrorMessage
						    : "Plugin compute shader fallback rejected this invocation.";
						return {{},
						    FArdaRHIStatus::Error(Status == EArdaNativePluginStatus::Unsupported
						            ? EArdaRHIResult::Unsupported
						            : (Status == EArdaNativePluginStatus::BackendFailure
						                      ? EArdaRHIResult::BackendFailure
						                      : EArdaRHIResult::InvalidArgument),
						        Msg)};
					}
					if (Dispatch.mConstantSize > sizeof(Dispatch.mConstants))
					{
						return {{}, Invalid("Plugin compute shader fallback returned an oversized constant block.")};
					}
					for (size_t Axis = 0; Axis < 3; ++Axis)
					{
						GroupCount[Axis] = Dispatch.mGroupCount[Axis];
					}
					if (Dispatch.mConstantSize > 0)
					{
						Constants.assign(Dispatch.mConstants, Dispatch.mConstants + Dispatch.mConstantSize);
					}
				}
				if (!GroupCount[0] || !GroupCount[1] || !GroupCount[2])
				{
					return {{}, Invalid("Plugin compute shader fallback dispatch dimensions must be nonzero.")};
				}

				FArdaRHIShaderDesc ShaderDesc;
				ShaderDesc.mStage = EArdaRHIShaderStage::Compute;
				ShaderDesc.mBytecode = Payload->mBytes.data();
				ShaderDesc.mBytecodeSize = Payload->mBytes.size();
				ShaderDesc.mEntryPoint = Payload->mEntryPoint;
				ShaderDesc.mDebugName = Payload->mOperatorId + "." + Payload->mFallbackId;
				auto Shader = Context.mDevice->CreateShader(ShaderDesc);
				if (!Shader)
				{
					return {{}, eastl::move(Shader.mStatus)};
				}

				FArdaRHIBindingLayoutDesc LayoutDesc;
				LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
				FArdaRHIBindingSetDesc Bindings;
				for (uint32_t I = 0; I < Payload->mSlots.size(); ++I)
				{
					const auto& Slot = Payload->mSlots[I];
					const auto& View = Invocation.mResources[I];
					const auto Type = ResolvePluginShaderBindingType(Slot, View, Payload->mBindingKinds[I]);
					const uint32_t BindingSlot = Payload->mBindingSlots[I];
					LayoutDesc.mItems.push_back({BindingSlot, 1, Type});
					FArdaRHIBindingItem Item;
					Item.mSlot = BindingSlot;
					Item.mType = Type;
					Item.mResource = View.mResource;
					Item.mView.mBufferRange = View.mBufferRange;
					Item.mView.mTextureRange.mBaseMipLevel = View.mMipLevel;
					Item.mView.mTextureRange.mMipLevelCount = 1;
					Bindings.mItems.push_back(eastl::move(Item));
				}

				FArdaRHIBufferRef ConstantBuffer;
				if (!Constants.empty())
				{
					if (Payload->mbUseConstantBuffer)
					{
						FArdaRHIBufferDesc BufferDesc;
						BufferDesc.mByteSize = (Constants.size() + 255u) & ~size_t{255u};
						BufferDesc.mUsage = EArdaRHIBufferUsage::Constant;
						BufferDesc.mDebugName = Payload->mOperatorId + ".Constants";
						auto Created = Context.mDevice->CreateBuffer(BufferDesc);
						if (!Created)
						{
							return {{}, eastl::move(Created.mStatus)};
						}
						ConstantBuffer = eastl::move(Created.mValue);
						LayoutDesc.mItems.push_back(
						    {Payload->mParameterBindingSlot, 1, EArdaRHIBindingType::ConstantBuffer});
						FArdaRHIBindingItem Item;
						Item.mSlot = Payload->mParameterBindingSlot;
						Item.mType = EArdaRHIBindingType::ConstantBuffer;
						Item.mResource = ConstantBuffer;
						Item.mView.mBufferRange = {0, BufferDesc.mByteSize};
						Bindings.mItems.push_back(eastl::move(Item));
					}
					else
					{
						LayoutDesc.mItems.push_back({Payload->mParameterBindingSlot,
						    static_cast<uint32_t>(Constants.size()),
						    EArdaRHIBindingType::PushConstants});
					}
				}

				FArdaRHIComputePipelineDesc PipelineDesc;
				PipelineDesc.mComputeShader = eastl::move(Shader.mValue);
				PipelineDesc.mDebugName = ShaderDesc.mDebugName;
				FArdaRHIComputeState State;
				if (!LayoutDesc.mItems.empty())
				{
					auto Layout = Context.mDevice->CreateBindingLayout(LayoutDesc);
					if (!Layout)
					{
						return {{}, eastl::move(Layout.mStatus)};
					}
					Bindings.mLayout = Layout.mValue;
					auto Set = Context.mDevice->CreateBindingSet(Bindings);
					if (!Set)
					{
						return {{}, eastl::move(Set.mStatus)};
					}
					PipelineDesc.mBindingLayouts.push_back(eastl::move(Layout.mValue));
					State.mBindings.push_back(eastl::move(Set.mValue));
				}
				auto Pipeline = Context.mDevice->CreateComputePipeline(PipelineDesc);
				if (!Pipeline)
				{
					return {{}, eastl::move(Pipeline.mStatus)};
				}
				State.mPipeline = eastl::move(Pipeline.mValue);

				const uint32_t Gx = GroupCount[0];
				const uint32_t Gy = GroupCount[1];
				const uint32_t Gz = GroupCount[2];
				return {
				    MakeArdaNativeWork(
				        [State = eastl::move(State),
				            ConstantBuffer = eastl::move(ConstantBuffer),
				            Constants = eastl::move(Constants),
				            Gx,
				            Gy,
				            Gz](IArdaRHICommandList& Commands)
				        {
					        if (ConstantBuffer && !Constants.empty())
					        {
						        if (auto Status =
						                Commands.WriteBuffer(*ConstantBuffer, Constants.data(), Constants.size(), 0);
						            !Status)
						        {
							        return Status;
						        }
					        }
					        if (auto Status = Commands.SetComputeState(State); !Status)
					        {
						        return Status;
					        }
					        if (!ConstantBuffer && !Constants.empty())
					        {
						        Commands.SetPushConstants(Constants.data(), Constants.size());
					        }
					        Commands.Dispatch(Gx, Gy, Gz);
					        return FArdaRHIStatus{};
				        }),
				    {}};
			};

			return {eastl::move(Fallback), {}};
		}

		TArdaRHIResult<FArdaNativeOperand> BuildPluginOperand(const char* PluginId,
		    const FArdaNativePluginOperatorDescV1& Desc)
		{
			const bool bHasNative = Desc.mBinaryCount > 0;
			const bool bHasShaderFallbacks = Desc.mShaderFallbackCount > 0;
			if (!Desc.mOperatorId || !*Desc.mOperatorId || !Desc.mSignature || !*Desc.mSignature ||
			    (!bHasNative && !bHasShaderFallbacks))
			{
				return {{},
				    Invalid(
				        "Plugin operator requires an ID, signature, and at least one native binary or compute shader fallback.")};
			}
			if (bHasNative &&
			    (!Desc.mSelectKernel || !Desc.mSupportedProviders || !Desc.mSupportedProviderCount || !Desc.mBinaries))
			{
				return {{},
				    Invalid(
				        "Plugin operator with native binaries requires supported providers, binaries, and a selector callback.")};
			}
			if (bHasShaderFallbacks && !Desc.mShaderFallbacks)
			{
				return {{}, Invalid("Plugin operator declared shader fallbacks without a fallback table.")};
			}
			if (Desc.mFunctionalityCount && !Desc.mFunctionalities)
			{
				return {{}, Invalid("Plugin operator declared functionalities without a tag table.")};
			}
			if (Desc.mSlotCount && !Desc.mSlots)
			{
				return {{}, Invalid("Plugin operator declared slots without a slot table.")};
			}
			if (Desc.mArgLayoutCount && !Desc.mArgLayouts)
			{
				return {{}, Invalid("Plugin operator declared argument layouts without a layout table.")};
			}
			if (Desc.mGraphicsStateCount && (Desc.mGraphicsStateCount != Desc.mSlotCount || !Desc.mGraphicsStates))
			{
				return {{}, Invalid("Plugin operator graphics states must match the resource slot count.")};
			}
			if (Desc.mNativeCategoryCount && (Desc.mNativeCategoryCount != Desc.mSlotCount || !Desc.mNativeCategories))
			{
				return {{}, Invalid("Plugin operator native categories must match the resource slot count.")};
			}
			if (Desc.mNativeSlotCount && (Desc.mNativeSlotCount != Desc.mSlotCount || !Desc.mNativeSlots))
			{
				return {{}, Invalid("Plugin operator native slots must match the resource slot count.")};
			}

			FArdaNativeOperand Operand;
			Operand.mId = Desc.mOperatorId;
			Operand.mDisplayName = (Desc.mDisplayName && *Desc.mDisplayName) ? Desc.mDisplayName : Desc.mOperatorId;
			if (Desc.mDescription && *Desc.mDescription)
			{
				Operand.mDescription = Desc.mDescription;
			}
			Operand.mSignature = Desc.mSignature;
			Operand.mParameterSize = Desc.mParameterSize;

			eastl::unordered_set<eastl::string> SeenFunctionalities;
			Operand.mFunctionalities.reserve(Desc.mFunctionalityCount);
			for (uint32_t I = 0; I < Desc.mFunctionalityCount; ++I)
			{
				const char* Tag = Desc.mFunctionalities[I];
				if (!Tag || !*Tag || !SeenFunctionalities.insert(Tag).second)
				{
					return {{}, Invalid("Plugin operator functionalities must be unique nonempty tags.")};
				}
				Operand.mFunctionalities.emplace_back(Tag);
			}

			eastl::unordered_set<eastl::string> SlotNames;
			Operand.mResources.reserve(Desc.mSlotCount);
			for (uint32_t I = 0; I < Desc.mSlotCount; ++I)
			{
				const auto& Slot = Desc.mSlots[I];
				if (!Slot.mName || !*Slot.mName || !SlotNames.insert(Slot.mName).second)
				{
					return {{}, Invalid("Plugin operator slots require unique nonempty names.")};
				}
				FArdaNativeResourceSlot Converted;
				Converted.mName = Slot.mName;
				switch (Slot.mKind)
				{
				case EArdaNativePluginResourceKind::Buffer:
					Converted.mType = EArdaRHIResourceType::Buffer;
					break;
				case EArdaNativePluginResourceKind::Texture:
					Converted.mType = EArdaRHIResourceType::Texture;
					break;
				default:
					return {{}, Invalid("Plugin operator graphics slots must be Buffer or Texture.")};
				}
				if (static_cast<uint8_t>(Slot.mAccess) > static_cast<uint8_t>(EArdaComputeAccess::ReadWrite))
				{
					return {{}, Invalid("Plugin operator slot has an invalid access mode.")};
				}
				Converted.mAccess = static_cast<EArdaComputeAccess>(Slot.mAccess);
				if (Slot.mFormat >= static_cast<uint32_t>(EArdaRHIFormat::Count))
				{
					return {{}, Invalid("Plugin operator slot has an invalid texture format.")};
				}
				Converted.mFormat = static_cast<EArdaRHIFormat>(Slot.mFormat);
				if (Converted.mFormat != EArdaRHIFormat::Unknown && Converted.mType != EArdaRHIResourceType::Texture)
				{
					return {{}, Invalid("Only texture slots may declare an explicit format.")};
				}
				if (Slot.mCategory && *Slot.mCategory)
				{
					Converted.mCategory = Slot.mCategory;
				}
				Operand.mResources.push_back(eastl::move(Converted));
			}

			if (Desc.mValidateInvocation)
			{
				const auto Slots = Operand.mResources;
				const auto ValidateFn = Desc.mValidateInvocation;
				Operand.mValidate = [Slots, ValidateFn](const FArdaNativeInvocation& Invocation) -> FArdaRHIStatus
				{
					FArdaNativeOperand Contract;
					Contract.mResources = Slots;
					const auto Dims = BuildPluginResourceDims(Contract, Invocation);
					FArdaNativePluginSelectInputV1 Input;
					Input.mResources = Dims.data();
					Input.mResourceCount = static_cast<uint32_t>(Dims.size());
					Input.mParameters = Invocation.mParameters.data();
					Input.mParameterSize = Invocation.mParameters.size();
					Input.mDefaultLaunch = ToPluginLaunch(Invocation.mLaunch);
					Input.mbProbeOnly = 0;
					char ErrorBuffer[256] = {};
					const auto Valid = ValidateFn(&Input, ErrorBuffer, sizeof(ErrorBuffer));
					if (Valid == EArdaNativePluginStatus::Ok)
					{
						return {};
					}
					const char* Msg = ErrorBuffer[0] ? ErrorBuffer : "Plugin rejected invocation arguments.";
					return FArdaRHIStatus::Error(Valid == EArdaNativePluginStatus::Unsupported
					        ? EArdaRHIResult::Unsupported
					        : (Valid == EArdaNativePluginStatus::BackendFailure ? EArdaRHIResult::BackendFailure
					                                                            : EArdaRHIResult::InvalidArgument),
					    Msg);
				};
			}

			if (bHasNative)
			{
				if (Desc.mbUseProviderConversions)
				{
					Operand.mGraphicsToNative = FArdaProviderDefaultGraphicsToNative{};
					Operand.mNativeToGraphics = FArdaProviderDefaultNativeToGraphics{};
					Operand.mbDirectConversion = false;
				}
				else
				{
					UseArdaNativeDirectResources(Operand);
				}

				auto Binding = eastl::make_shared<FArdaExternalPluginBinding>();
				Binding->mPluginId = PluginId;
				Binding->mSelectKernel = Desc.mSelectKernel;
				Binding->mValidateInvocation = Desc.mValidateInvocation;
				Binding->mLayout.mParameterSize = Desc.mParameterSize;
				Binding->mLayout.mParameterAlignment = Desc.mParameterAlignment ? Desc.mParameterAlignment : 1;
				Binding->mLayout.mArguments.reserve(Desc.mArgLayoutCount);
				for (uint32_t I = 0; I < Desc.mArgLayoutCount; ++I)
				{
					const auto& Arg = Desc.mArgLayouts[I];
					if (static_cast<uint8_t>(Arg.mKind) > static_cast<uint8_t>(EArdaNativeArgumentKind::Surface))
					{
						return {{}, Invalid("Plugin operator argument layout has an invalid kind.")};
					}
					Binding->mLayout.mArguments.push_back(
					    {Arg.mOffset, Arg.mSize, Arg.mAlignment, static_cast<EArdaNativeArgumentKind>(Arg.mKind)});
				}
				if (!ValidateKernelLayout(Binding->mLayout, Operand.mParameterSize))
				{
					return {{}, Invalid("Plugin operator parameter layout is invalid.")};
				}

				eastl::unordered_set<eastl::string> SeenProviders;
				Binding->mSupportedProviders.reserve(Desc.mSupportedProviderCount);
				for (uint32_t I = 0; I < Desc.mSupportedProviderCount; ++I)
				{
					const char* ProviderId = Desc.mSupportedProviders[I];
					if (!ProviderId || !*ProviderId || !SeenProviders.insert(ProviderId).second)
					{
						return {{}, Invalid("Plugin operator supported providers must be unique nonempty IDs.")};
					}
					Binding->mSupportedProviders.emplace_back(ProviderId);
				}

				if (Desc.mGraphicsStateCount)
				{
					Binding->mGraphicsStates.reserve(Desc.mGraphicsStateCount);
					for (uint32_t I = 0; I < Desc.mGraphicsStateCount; ++I)
					{
						Binding->mGraphicsStates.push_back(static_cast<EArdaRHIResourceState>(Desc.mGraphicsStates[I]));
					}
				}
				if (Desc.mNativeSlotCount)
				{
					Binding->mNativeResources.reserve(Desc.mNativeSlotCount);
					for (uint32_t I = 0; I < Desc.mNativeSlotCount; ++I)
					{
						const auto& Slot = Desc.mNativeSlots[I];
						if (!Slot.mName || !*Slot.mName)
						{
							return {{}, Invalid("Plugin operator native slots require nonempty names.")};
						}
						FArdaNativeResourceSlot Converted;
						Converted.mName = Slot.mName;
						switch (Slot.mKind)
						{
						case EArdaNativePluginResourceKind::Buffer:
							Converted.mType = EArdaRHIResourceType::Buffer;
							break;
						case EArdaNativePluginResourceKind::Texture:
							Converted.mType = EArdaRHIResourceType::Texture;
							break;
						case EArdaNativePluginResourceKind::Opaque:
							Converted.mType = EArdaRHIResourceType::Count;
							break;
						default:
							return {{}, Invalid("Plugin operator native slot has an invalid resource kind.")};
						}
						if (static_cast<uint8_t>(Slot.mAccess) > static_cast<uint8_t>(EArdaComputeAccess::ReadWrite) ||
						    Slot.mFormat >= static_cast<uint32_t>(EArdaRHIFormat::Count))
						{
							return {{}, Invalid("Plugin operator native slot has an invalid access mode or format.")};
						}
						Converted.mAccess = static_cast<EArdaComputeAccess>(Slot.mAccess);
						Converted.mFormat = static_cast<EArdaRHIFormat>(Slot.mFormat);
						if (Slot.mCategory && *Slot.mCategory)
						{
							Converted.mCategory = Slot.mCategory;
						}
						Binding->mNativeResources.push_back(eastl::move(Converted));
					}
				}
				else if (Desc.mNativeCategoryCount)
				{
					Binding->mNativeResources = Operand.mResources;
					for (uint32_t I = 0; I < Desc.mNativeCategoryCount; ++I)
					{
						if (Desc.mNativeCategories[I] && *Desc.mNativeCategories[I])
						{
							Binding->mNativeResources[I].mCategory = Desc.mNativeCategories[I];
						}
					}
				}

				eastl::unordered_set<eastl::string> SeenBinaries;
				Binding->mBinaries.reserve(Desc.mBinaryCount);
				for (uint32_t I = 0; I < Desc.mBinaryCount; ++I)
				{
					const auto& Bin = Desc.mBinaries[I];
					if (!Bin.mBinaryId || !*Bin.mBinaryId || !SeenBinaries.insert(Bin.mBinaryId).second ||
					    !Bin.mProviderId || !*Bin.mProviderId || !Bin.mFormat || !*Bin.mFormat || !Bin.mEntryPoint ||
					    !*Bin.mEntryPoint || !Bin.mBytes || !Bin.mByteSize)
					{
						return {{},
						    Invalid(
						        "Each plugin binary requires a unique ID, provider ID, format, entry point, and non-empty bytes.")};
					}
					if (Bin.mAttributeCount && !Bin.mAttributes)
					{
						return {{}, Invalid("Plugin binary declared attributes without an attribute array.")};
					}
					FArdaPluginBinaryRecord Record;
					Record.mBinaryId = Bin.mBinaryId;
					Record.mProviderId = Bin.mProviderId;
					Record.mTargetArch = Bin.mTargetArch;
					Record.mbExactArch = Bin.mbExactArch != 0;
					Record.mBinary.mFormat = Bin.mFormat;
					Record.mBinary.mEntryPoint = Bin.mEntryPoint;
					Record.mBinary.mBytes.assign(Bin.mBytes, Bin.mBytes + Bin.mByteSize);
					if (Bin.mAttributeCount)
					{
						Record.mBinary.mAttributes.assign(Bin.mAttributes, Bin.mAttributes + Bin.mAttributeCount);
					}
					else if (Bin.mTargetArch != 0)
					{
						Record.mBinary.mAttributes.push_back((Bin.mTargetArch << 1) | (Bin.mbExactArch ? 1u : 0u));
					}
					Binding->mBinaries.push_back(eastl::move(Record));
				}

				Operand.mPluginBinding = eastl::move(Binding);
			}

			if (bHasShaderFallbacks)
			{
				eastl::unordered_set<eastl::string> SeenFallbacks;
				Operand.mShaderFallbacks.reserve(Desc.mShaderFallbackCount);
				for (uint32_t I = 0; I < Desc.mShaderFallbackCount; ++I)
				{
					const auto& FallbackDesc = Desc.mShaderFallbacks[I];
					if (!FallbackDesc.mFallbackId || !*FallbackDesc.mFallbackId ||
					    !SeenFallbacks.insert(FallbackDesc.mFallbackId).second)
					{
						return {{}, Invalid("Plugin shader fallbacks require unique nonempty IDs.")};
					}
					auto BuiltFallback = BuildPluginShaderFallback(PluginId, Operand, FallbackDesc);
					if (!BuiltFallback)
					{
						return {{}, eastl::move(BuiltFallback.mStatus)};
					}
					Operand.mShaderFallbacks.push_back(eastl::move(BuiltFallback.mValue));
				}
			}

			return {eastl::move(Operand), {}};
		}
	}

	void UseArdaNativeDirectResources(FArdaNativeOperand& Operand)
	{
		Operand.mGraphicsToNative = FArdaDirectResourceConversion{};
		Operand.mNativeToGraphics = FArdaDirectResourceConversion{};
		Operand.mbDirectConversion = true;
	}

	bool HasArdaNativeResourceConversions(const FArdaNativeOperand& Operand)
	{
		return Operand.mGraphicsToNative && Operand.mNativeToGraphics && !Operand.mbDirectConversion;
	}

	FArdaNativeWorkRef MakeArdaNativeWork(eastl::function<FArdaRHIStatus(IArdaRHICommandList&)> Record)
	{
		return Record ? eastl::make_shared<FArdaCallbackWork>(eastl::move(Record)) : FArdaNativeWorkRef{};
	}

	FArdaNativeComputeRegistry::~FArdaNativeComputeRegistry()
	{
		eastl::vector<FArdaLoadedPlugin> PluginsToClose;
		{
			std::unique_lock Lock(mMutex);
			if (!mProviders.empty())
			{
				for (const auto& Entry : mProviders)
				{
					if (Entry.second.mActive)
					{
						Entry.second.mActive->store(false, std::memory_order_release);
					}
				}
				gNativeProviderMutationEpoch.fetch_add(1, std::memory_order_acq_rel);
			}
			for (auto& Entry : mPlugins)
			{
				PluginsToClose.push_back(eastl::move(Entry.second));
			}
			mPlugins.clear();
			mOperands.clear();
		}
		for (auto& Plugin : PluginsToClose)
		{
			if (Plugin.mOnUnload)
			{
				Plugin.mOnUnload();
			}
			CloseDynamicLibrary(Plugin.mLibraryHandle);
		}
	}

	FArdaRHIStatus FArdaNativeComputeRegistry::RegisterProvider(
	    eastl::shared_ptr<const IArdaNativeComputeProvider> Provider)
	{
		if (!Provider)
		{
			return Invalid("RegisterProvider requires a provider.");
		}
		const auto& Desc = Provider->GetDesc();
		if (Desc.mInterfaceVersion != ArdaNativeComputeProviderInterfaceVersion)
		{
			return Invalid("Unsupported native provider interface version.");
		}
		if (Desc.mId.empty() || !HasNames(Desc.mGraphicsApis) || !HasNames(Desc.mSourceFormats))
		{
			return Invalid("A provider needs an ID, graphics APIs and source formats with distinct, nonempty names.");
		}
		eastl::unordered_set<eastl::string> Categories;
		for (const auto& Category : Desc.mResourceCategories)
		{
			if (Category.mId.empty() || !Categories.insert(Category.mId).second ||
			    Category.mType > EArdaRHIResourceType::Count)
			{
				return Invalid(
				    "A provider's native resource categories must have unique names and valid resource kinds.");
			}
		}
		FArdaProviderRegistration Registration{eastl::move(Provider),
		    eastl::make_shared<std::atomic<bool>>(true),
		    gNextNativeProviderToken.fetch_add(1, std::memory_order_relaxed)};
		std::unique_lock Lock(mMutex);
		if (!mProviders.emplace(Desc.mId, eastl::move(Registration)).second)
		{
			return Invalid("Duplicate native provider ID.");
		}
		gNativeProviderMutationEpoch.fetch_add(1, std::memory_order_acq_rel);
		return {};
	}

	FArdaRHIStatus FArdaNativeComputeRegistry::UnregisterProvider(const char* ProviderId)
	{
		if (!ProviderId || !*ProviderId)
		{
			return Invalid("UnregisterProvider requires a provider ID.");
		}
		std::unique_lock Lock(mMutex);
		const auto Found = mProviders.find(ProviderId);
		if (Found == mProviders.end())
		{
			return Invalid("Unknown native provider ID.");
		}
		if (Found->second.mActive)
		{
			Found->second.mActive->store(false, std::memory_order_release);
		}
		mProviders.erase(Found);
		gNativeProviderMutationEpoch.fetch_add(1, std::memory_order_acq_rel);
		return {};
	}

	FArdaRHIStatus FArdaNativeComputeRegistry::RegisterOperand(FArdaNativeOperand Operand)
	{
		if (Operand.mId.empty() ||
		    (!Operand.mPluginBinding && Operand.mShaderFallbacks.empty() && !Operand.mFallback.mPrepare))
		{
			return Invalid("An operand needs an ID and either an admitted plugin binding or a shader fallback.");
		}
		if (Operand.mPluginBinding && !dynamic_cast<const FArdaInternalPluginBinding*>(Operand.mPluginBinding.get()))
		{
			return Invalid(
			    "Native compute kernels must be admitted through LoadPlugin, RegisterPlugin, or packaged libraries.");
		}
		if (bool(Operand.mGraphicsToNative) != bool(Operand.mNativeToGraphics) ||
		    (Operand.mPluginBinding && !Operand.mGraphicsToNative &&
		        !(mbUseGlobalProviders && Operand.mbRequiresRegisteredConversions)))
		{
			return Invalid("A native operand must define both graphics-to-native and native-to-graphics conversions.");
		}
		if (Operand.mFallback.mPrepare && Operand.mFallback.mRoute != EArdaNativeComputeRoute::ComputeShader &&
		    Operand.mFallback.mRoute != EArdaNativeComputeRoute::GraphicsShader)
		{
			return Invalid("A fallback must specify a compute or graphics shader.");
		}
		for (const auto& Fallback : Operand.mShaderFallbacks)
		{
			if (!Fallback.mPrepare ||
			    (Fallback.mRoute != EArdaNativeComputeRoute::ComputeShader &&
			        Fallback.mRoute != EArdaNativeComputeRoute::GraphicsShader))
			{
				return Invalid("A shader fallback requires a compute or graphics route and preparation callback.");
			}
		}
		eastl::unordered_set<eastl::string> Names;
		for (const auto& Slot : Operand.mResources)
		{
			if (Slot.mName.empty() || !Names.insert(Slot.mName).second || Slot.mType >= EArdaRHIResourceType::Count ||
			    Slot.mAccess > EArdaComputeAccess::ReadWrite || Slot.mFormat >= EArdaRHIFormat::Count ||
			    (Slot.mFormat != EArdaRHIFormat::Unknown && Slot.mType != EArdaRHIResourceType::Texture))
			{
				return Invalid("Invalid or duplicate native resource slot.");
			}
		}
		auto Published = eastl::make_shared<const FArdaNativeOperand>(eastl::move(Operand));
		std::unique_lock Lock(mMutex);
		return mOperands.emplace(Published->mId, Published).second ? FArdaRHIStatus{}
		                                                           : Invalid("Duplicate native operand ID.");
	}

	FArdaRHIStatus FArdaNativeComputeRegistry::UnregisterOperand(const char* OperandId)
	{
		if (!OperandId || !*OperandId)
		{
			return Invalid("UnregisterOperand requires an operand ID.");
		}
		std::unique_lock Lock(mMutex);
		const auto Found = mOperands.find(OperandId);
		if (Found == mOperands.end())
		{
			return Invalid("Unknown native operand ID.");
		}
		mOperands.erase(Found);
		return {};
	}

	FArdaRHIStatus FArdaNativeComputeRegistry::AdmitPluginLocked(const FArdaNativeComputePluginDescriptorV1* Descriptor,
	    void* LibraryHandle,
	    eastl::string* OutPluginId)
	{
		if (!Descriptor)
		{
			return Invalid("Plugin descriptor is null.");
		}
		if (Descriptor->mAbiVersion != ARDA_NATIVE_COMPUTE_PLUGIN_ABI_VERSION)
		{
			return Invalid("Unsupported native compute plugin ABI version.");
		}
		if (Descriptor->mStructSize != sizeof(FArdaNativeComputePluginDescriptorV1))
		{
			return Invalid("Native compute plugin descriptor size mismatch.");
		}
		if (!Descriptor->mPluginId || !*Descriptor->mPluginId || !Descriptor->mPluginVersion ||
		    !*Descriptor->mPluginVersion || !Descriptor->mOperators || !Descriptor->mOperatorCount)
		{
			return Invalid("Plugin descriptor requires an ID, version, and at least one operator.");
		}
		if (mPlugins.count(Descriptor->mPluginId))
		{
			return Invalid("Duplicate native compute plugin ID.");
		}

		eastl::vector<FArdaNativeOperand> StagedOperands;
		StagedOperands.reserve(Descriptor->mOperatorCount);
		eastl::unordered_set<eastl::string> SeenOps;
		for (uint32_t I = 0; I < Descriptor->mOperatorCount; ++I)
		{
			auto Built = BuildPluginOperand(Descriptor->mPluginId, Descriptor->mOperators[I]);
			if (!Built)
			{
				return eastl::move(Built.mStatus);
			}
			if (!SeenOps.insert(Built.mValue.mId).second)
			{
				return Invalid("Plugin descriptor contains duplicate operator IDs.");
			}
			if (const auto Existing = mOperands.find(Built.mValue.mId); Existing != mOperands.end())
			{
				if (Built.mValue.mPluginBinding && Existing->second->mPluginBinding)
				{
					return Invalid("An operator with this ID already has an admitted native plugin binding.");
				}
				if (!SameOperandContract(*Existing->second, Built.mValue))
				{
					return Invalid("Plugin operator contract disagrees with the existing registered shader fallback.");
				}
			}
			StagedOperands.push_back(eastl::move(Built.mValue));
		}

		FArdaLoadedPlugin Plugin;
		Plugin.mPluginId = Descriptor->mPluginId;
		Plugin.mVersion = Descriptor->mPluginVersion;
		Plugin.mLibraryHandle = LibraryHandle;
		Plugin.mOnUnload = Descriptor->mOnUnload;
		Plugin.mOperatorIds.reserve(StagedOperands.size());

		for (auto& Op : StagedOperands)
		{
			Plugin.mOperatorIds.push_back(Op.mId);
			if (const auto Existing = mOperands.find(Op.mId); Existing != mOperands.end())
			{
				auto Merged = eastl::make_shared<FArdaNativeOperand>(*Existing->second);
				if (Op.mPluginBinding)
				{
					Merged->mPluginBinding = eastl::move(Op.mPluginBinding);
					if (!Merged->mGraphicsToNative && !Merged->mNativeToGraphics)
					{
						Merged->mGraphicsToNative = eastl::move(Op.mGraphicsToNative);
						Merged->mNativeToGraphics = eastl::move(Op.mNativeToGraphics);
						Merged->mbDirectConversion = Op.mbDirectConversion;
					}
				}
				if (Merged->mDisplayName.empty())
				{
					Merged->mDisplayName = eastl::move(Op.mDisplayName);
				}
				if (Merged->mDescription.empty())
				{
					Merged->mDescription = eastl::move(Op.mDescription);
				}
				for (const auto& Tag : Op.mFunctionalities)
				{
					if (!Merged->HasFunctionality(Tag.c_str()))
					{
						Merged->mFunctionalities.push_back(Tag);
					}
				}
				for (auto& Fallback : Op.mShaderFallbacks)
				{
					Merged->mShaderFallbacks.push_back(eastl::move(Fallback));
				}
				if (!Merged->mValidate && Op.mValidate)
				{
					Merged->mValidate = eastl::move(Op.mValidate);
				}
				Existing->second = eastl::move(Merged);
			}
			else
			{
				auto Published = eastl::make_shared<const FArdaNativeOperand>(eastl::move(Op));
				mOperands.emplace(Published->mId, eastl::move(Published));
			}
		}

		if (OutPluginId)
		{
			*OutPluginId = Plugin.mPluginId;
		}
		mPlugins.emplace(Plugin.mPluginId, eastl::move(Plugin));
		return {};
	}

	TArdaRHIResult<eastl::string> FArdaNativeComputeRegistry::LoadPlugin(const std::filesystem::path& LibraryPath)
	{
		if (LibraryPath.empty())
		{
			return {{}, Invalid("LoadPlugin requires a plugin binary path.")};
		}
		void* Handle = nullptr;
		FArdaGetNativeComputePluginV1Fn EntryPoint = nullptr;
#if defined(_WIN32)
		HMODULE Module = LoadLibraryW(LibraryPath.c_str());
		if (!Module)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			        "Failed to load native compute plugin dynamic library.")};
		}
		Handle = static_cast<void*>(Module);
		EntryPoint = reinterpret_cast<FArdaGetNativeComputePluginV1Fn>(
		    GetProcAddress(Module, ARDA_NATIVE_COMPUTE_PLUGIN_ENTRYPOINT));
#else
		Handle = dlopen(LibraryPath.c_str(), RTLD_NOW | RTLD_LOCAL);
		if (!Handle)
		{
			const char* Err = dlerror();
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			        Err ? Err : "Failed to load native compute plugin shared library.")};
		}
		EntryPoint =
		    reinterpret_cast<FArdaGetNativeComputePluginV1Fn>(dlsym(Handle, ARDA_NATIVE_COMPUTE_PLUGIN_ENTRYPOINT));
#endif
		if (!EntryPoint)
		{
			CloseDynamicLibrary(Handle);
			return {{},
			    Invalid("Native compute plugin binary does not export " ARDA_NATIVE_COMPUTE_PLUGIN_ENTRYPOINT ".")};
		}

		const FArdaNativeComputePluginDescriptorV1* Descriptor = nullptr;
		try
		{
			Descriptor = EntryPoint();
		}
		catch (...)
		{
			CloseDynamicLibrary(Handle);
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Plugin entry point threw an exception.")};
		}

		eastl::string PluginId;
		FArdaRHIStatus Status;
		{
			std::unique_lock Lock(mMutex);
			Status = AdmitPluginLocked(Descriptor, Handle, &PluginId);
		}
		if (!Status)
		{
			CloseDynamicLibrary(Handle);
			return {{}, eastl::move(Status)};
		}
		return {eastl::move(PluginId), {}};
	}

	FArdaRHIStatus FArdaNativeComputeRegistry::RegisterPlugin(const FArdaNativeComputePluginDescriptorV1* Descriptor)
	{
		std::unique_lock Lock(mMutex);
		return AdmitPluginLocked(Descriptor, nullptr, nullptr);
	}

	FArdaRHIStatus FArdaNativeComputeRegistry::UnloadPlugin(const char* PluginId)
	{
		if (!PluginId || !*PluginId)
		{
			return Invalid("UnloadPlugin requires a plugin ID.");
		}
		FArdaLoadedPlugin Removed;
		{
			std::unique_lock Lock(mMutex);
			const auto Found = mPlugins.find(PluginId);
			if (Found == mPlugins.end())
			{
				return Invalid("Unknown native compute plugin ID.");
			}
			Removed = eastl::move(Found->second);
			mPlugins.erase(Found);
			for (const auto& OpId : Removed.mOperatorIds)
			{
				const auto OpIt = mOperands.find(OpId);
				if (OpIt == mOperands.end())
				{
					continue;
				}
				const auto& Op = *OpIt->second;
				auto Stripped = eastl::make_shared<FArdaNativeOperand>(Op);
				if (Stripped->mPluginBinding && Stripped->mPluginBinding->GetPluginId() &&
				    std::strcmp(Stripped->mPluginBinding->GetPluginId(), PluginId) == 0)
				{
					Stripped->mPluginBinding.reset();
				}
				Stripped->mShaderFallbacks.erase(eastl::remove_if(Stripped->mShaderFallbacks.begin(),
				                                     Stripped->mShaderFallbacks.end(),
				                                     [&](const FArdaNativeShaderFallback& Fallback)
				                                     {
					                                     return Fallback.mPluginId == PluginId;
				                                     }),
				    Stripped->mShaderFallbacks.end());
				if (Stripped->mFallback.mPluginId == PluginId)
				{
					Stripped->mFallback = {};
				}
				if (Stripped->HasNativePlugin() || Stripped->HasShaderFallback())
				{
					OpIt->second = eastl::move(Stripped);
				}
				else
				{
					mOperands.erase(OpIt);
				}
			}
		}
		if (Removed.mOnUnload)
		{
			Removed.mOnUnload();
		}
		CloseDynamicLibrary(Removed.mLibraryHandle);
		return {};
	}

	eastl::vector<eastl::string> FArdaNativeComputeRegistry::GetPluginIds() const
	{
		eastl::vector<eastl::string> Names;
		std::shared_lock Lock(mMutex);
		Names.reserve(mPlugins.size());
		for (const auto& Entry : mPlugins)
		{
			Names.push_back(Entry.first);
		}
		eastl::sort(Names.begin(), Names.end());
		return Names;
	}

	FArdaRHIStatus FArdaNativeComputeRegistry::AttachOperandFallback(const char* OperandId,
	    const char* Signature,
	    FArdaNativeShaderFallback Fallback)
	{
		if (!OperandId || !*OperandId || !Fallback.mPrepare ||
		    (Fallback.mRoute != EArdaNativeComputeRoute::ComputeShader &&
		        Fallback.mRoute != EArdaNativeComputeRoute::GraphicsShader))
		{
			return Invalid("Attaching a shader fallback requires a valid operand ID, shader route, and callback.");
		}
		std::unique_lock Lock(mMutex);
		const auto Found = mOperands.find(OperandId);
		if (Found == mOperands.end())
		{
			return Invalid("Unknown native operand ID.");
		}
		const auto& Current = *Found->second;
		if (Signature && *Signature && !Current.mSignature.empty() && Current.mSignature != Signature)
		{
			return Invalid("Shader fallback signature does not match the registered operand.");
		}
		auto Updated = eastl::make_shared<FArdaNativeOperand>(Current);
		Updated->mShaderFallbacks.push_back(eastl::move(Fallback));
		Found->second = eastl::move(Updated);
		return {};
	}

	FArdaRHIStatus FArdaNativeComputeRegistry::AttachOperandConversions(const char* OperandId,
	    const char* Signature,
	    FArdaNativeGraphicsToNative GraphicsToNative,
	    FArdaNativeNativeToGraphics NativeToGraphics)
	{
		if (!OperandId || !*OperandId || !GraphicsToNative || !NativeToGraphics)
		{
			return Invalid("Attaching conversions requires an operand ID and both conversion hooks.");
		}
		std::unique_lock Lock(mMutex);
		const auto Found = mOperands.find(OperandId);
		if (Found == mOperands.end())
		{
			return Invalid("Unknown native operand ID.");
		}
		const auto& Current = *Found->second;
		if (Signature && *Signature && !Current.mSignature.empty() && Current.mSignature != Signature)
		{
			return Invalid("Conversion signature does not match the registered operand.");
		}
		auto Updated = eastl::make_shared<FArdaNativeOperand>(Current);
		Updated->mGraphicsToNative = eastl::move(GraphicsToNative);
		Updated->mNativeToGraphics = eastl::move(NativeToGraphics);
		Updated->mbDirectConversion = false;
		Found->second = eastl::move(Updated);
		return {};
	}

	eastl::shared_ptr<const FArdaNativeOperand> FArdaNativeComputeRegistry::FindOperand(const char* Id) const
	{
		std::shared_lock Lock(mMutex);
		const auto Found = mOperands.find(Id ? Id : "");
		return Found == mOperands.end() ? nullptr : Found->second;
	}

	eastl::vector<eastl::string> FArdaNativeComputeRegistry::GetOperandIds() const
	{
		auto Names =
		    mbUseGlobalProviders ? GetArdaNativeComputeRegistry().GetOperandIds() : eastl::vector<eastl::string>{};
		std::shared_lock Lock(mMutex);
		for (const auto& Entry : mOperands)
		{
			if (eastl::find(Names.begin(), Names.end(), Entry.first) == Names.end())
			{
				Names.push_back(Entry.first);
			}
		}
		eastl::sort(Names.begin(), Names.end());
		return Names;
	}

	eastl::vector<eastl::shared_ptr<const FArdaNativeOperand>> FArdaNativeComputeRegistry::FindOperandsByFunctionality(
	    const char* Functionality) const
	{
		if (!Functionality || !*Functionality)
		{
			return {};
		}
		eastl::unordered_map<eastl::string, eastl::shared_ptr<const FArdaNativeOperand>> Matches;
		if (mbUseGlobalProviders)
		{
			for (auto& Op : GetArdaNativeComputeRegistry().FindOperandsByFunctionality(Functionality))
			{
				Matches.emplace(Op->mId, eastl::move(Op));
			}
		}
		{
			std::shared_lock Lock(mMutex);
			for (const auto& Entry : mOperands)
			{
				if (Entry.second && Entry.second->HasFunctionality(Functionality))
				{
					Matches.insert_or_assign(Entry.first, Entry.second);
				}
			}
		}
		eastl::vector<eastl::shared_ptr<const FArdaNativeOperand>> Result;
		Result.reserve(Matches.size());
		for (auto& Entry : Matches)
		{
			Result.push_back(eastl::move(Entry.second));
		}
		eastl::sort(Result.begin(),
		    Result.end(),
		    [](const auto& A, const auto& B)
		    {
			    return A->mId < B->mId;
		    });
		return Result;
	}

	FArdaNativeComputeRegistry::FArdaProviderRegistration FArdaNativeComputeRegistry::FindProviderRegistration(
	    const char* Id) const
	{
		std::shared_lock Lock(mMutex);
		const auto Found = mProviders.find(Id ? Id : "");
		if (Found != mProviders.end())
		{
			return Found->second;
		}
		Lock.unlock();
		return mbUseGlobalProviders ? GetArdaNativeComputeRegistry().FindProviderRegistration(Id)
		                            : FArdaProviderRegistration{};
	}

	eastl::vector<FArdaNativeComputeRegistry::FArdaProviderRegistration> FArdaNativeComputeRegistry::
	    SnapshotProviderRegistrations() const
	{
		eastl::vector<FArdaProviderRegistration> Snapshot;
		std::shared_lock Lock(mMutex);
		Snapshot.reserve(mProviders.size());
		for (const auto& Entry : mProviders)
		{
			Snapshot.push_back(Entry.second);
		}
		return Snapshot;
	}

	eastl::shared_ptr<const IArdaNativeComputeProvider> FArdaNativeComputeRegistry::FindProvider(const char* Id) const
	{
		return FindProviderRegistration(Id).mProvider;
	}

	TArdaRHIResult<FArdaNativeResourceCategory> FArdaNativeComputeRegistry::FindResourceCategory(const char* ProviderId,
	    const char* CategoryId) const
	{
		if (const auto Provider = FindProvider(ProviderId); Provider && CategoryId)
		{
			for (const auto& Category : Provider->GetDesc().mResourceCategories)
			{
				if (Category.mId == CategoryId)
				{
					return {Category, {}};
				}
			}
		}
		return {{}, Unsupported("Native resource category is not registered by this provider.")};
	}

	FArdaRHIStatus FArdaNativeComputeRegistry::CheckSupport(const char* Id,
	    const FArdaNativeComputeContext& Context) const
	{
		return Resolve(Id, Context, nullptr, {}).mStatus;
	}

	TArdaRHIResult<FArdaNativeComputePlan> FArdaNativeComputeRegistry::Prepare(const char* Id,
	    const FArdaNativeComputeContext& Context,
	    const FArdaNativeInvocation& Invocation,
	    const FArdaNativeRouteCheck& CheckRoute) const
	{
		return Resolve(Id, Context, &Invocation, CheckRoute);
	}

	TArdaRHIResult<FArdaNativeComputePlan> FArdaNativeComputeRegistry::Resolve(const char* Id,
	    const FArdaNativeComputeContext& Context,
	    const FArdaNativeInvocation* Invocation,
	    const FArdaNativeRouteCheck& CheckRoute) const
	try
	{
		auto Operand = FindOperand(Id);
		if (!Operand || !Context.mDevice || Context.mPreference > EArdaNativeComputePreference::ShaderOnly)
		{
			return {{}, Invalid("Select a registered native operand, a device and a valid route preference.")};
		}
		if (mbUseGlobalProviders && Operand->mbRequiresRegisteredConversions &&
		    !HasArdaNativeResourceConversions(*Operand))
		{
			auto Shared = GetArdaNativeComputeRegistry().FindOperand(Id);
			if (Shared && SameOperandContract(*Shared, *Operand) && HasArdaNativeResourceConversions(*Shared))
			{
				auto Restored = eastl::make_shared<FArdaNativeOperand>(*Operand);
				RestoreConversions(*Restored, *Shared);
				Operand = eastl::move(Restored);
			}
		}
		if (Context.mQueue != EArdaRHIQueueType::Compute && Context.mQueue != EArdaRHIQueueType::Graphics)
		{
			return {{}, Unsupported("Native compute requires a compute or graphics command list.")};
		}
		if (!Context.mDevice->IsQueueSupported(Context.mQueue))
		{
			return {{}, Unsupported("Device does not expose the requested queue.")};
		}
		if (Invocation)
		{
			if (auto Status = ValidateInvocation(*Operand, *Invocation); !Status)
			{
				return {{}, eastl::move(Status)};
			}
		}

		FArdaNativeComputePlan Plan;
		Plan.mContext = Context;
		FArdaRHIStatus Failures{EArdaRHIResult::Unsupported, Operand->mId + ": no eligible implementation."};

		const auto* Binding = dynamic_cast<const FArdaInternalPluginBinding*>(Operand->mPluginBinding.get());
		if (Binding && Context.mPreference != EArdaNativeComputePreference::ShaderOnly)
		{
			for (const auto& ProviderId : Binding->GetSupportedProviders())
			{
				const auto& Allowed = Context.mAllowedProviderIds;
				if ((!Context.mRequiredProviderId.empty() && Context.mRequiredProviderId != ProviderId) ||
				    (!Allowed.empty() && eastl::find(Allowed.begin(), Allowed.end(), ProviderId) == Allowed.end()))
				{
					continue;
				}
				auto Registration = FindProviderRegistration(ProviderId.c_str());
				auto Support = ProbeProvider(Registration, *Context.mDevice);
				auto Selection = Context;
				Selection.mProviderContext = Support.mValue.mContext;
				FArdaNativeConversion Conversion;
				eastl::string BinaryId;
				auto Result = Support ? TryPluginProvider(Registration.mProvider,
				                            Support.mValue,
				                            Selection,
				                            *Operand,
				                            *Binding,
				                            Invocation,
				                            CheckRoute,
				                            Conversion,
				                            BinaryId)
				                      : TArdaRHIResult<FArdaNativeWorkRef>{{}, Support.mStatus};
				if (Result)
				{
					if (Invocation && !Result.mValue)
					{
						return {{}, Invalid("Provider returned success without prepared work.")};
					}
					Plan.mWork = eastl::move(Result.mValue);
					Plan.mBeforeNative = eastl::move(Conversion.mBeforeNative);
					Plan.mAfterNative = eastl::move(Conversion.mAfterNative);
					Plan.mSelectedBinaryId = eastl::move(BinaryId);
					Plan.mMode = Support.mValue.mMode;
					Plan.mProviderId = ProviderId;
					Plan.mProvider = eastl::move(Registration.mProvider);
					Plan.mContext.mProviderContext = eastl::move(Selection.mProviderContext);
					return {eastl::move(Plan), {}};
				}
				if (Result.mStatus.mCode != EArdaRHIResult::Unsupported &&
				    Result.mStatus.mCode != EArdaRHIResult::BackendFailure)
				{
					return {{}, eastl::move(Result.mStatus)};
				}
				if (Result.mStatus.mCode == EArdaRHIResult::BackendFailure)
				{
					Failures.mCode = Result.mStatus.mCode;
				}
				Failures.mMessage += " [" + ProviderId + "]: " + Result.mStatus.mMessage;
			}
		}

		auto FallbackOperand = Operand;
		if (mbUseGlobalProviders && !Operand->mSignature.empty() && !Operand->mFallback.mPrepare &&
		    Operand->mShaderFallbacks.empty() && Context.mPreference != EArdaNativeComputePreference::NativeOnly)
		{
			auto Shared = GetArdaNativeComputeRegistry().FindOperand(Id);
			if (Shared && SameOperandContract(*Shared, *Operand))
			{
				if (Invocation && Shared->mValidate)
				{
					if (auto Status = Shared->mValidate(*Invocation); !Status)
					{
						return {{}, eastl::move(Status)};
					}
				}
				FallbackOperand = eastl::move(Shared);
			}
		}
		for (size_t Index = 0; Context.mPreference != EArdaNativeComputePreference::NativeOnly &&
		    Index <= FallbackOperand->mShaderFallbacks.size();
		    ++Index)
		{
			const auto& Fallback = Index < FallbackOperand->mShaderFallbacks.size()
			    ? FallbackOperand->mShaderFallbacks[Index]
			    : FallbackOperand->mFallback;
			if (!Fallback.mPrepare)
			{
				continue;
			}
			auto Status = CheckFallback(Fallback, Context);
			if (Status && CheckRoute)
			{
				Status = CheckRoute(Fallback.mRoute, nullptr, {});
			}
			if (Status && Invocation)
			{
				auto Result = Fallback.mPrepare(Context, *Invocation);
				Status = eastl::move(Result.mStatus);
				Plan.mWork = eastl::move(Result.mValue);
				if (Status && !Plan.mWork)
				{
					return {{}, Invalid("Shader fallback returned success without prepared work.")};
				}
			}
			if (Status)
			{
				Plan.mRoute = Fallback.mRoute;
				return {eastl::move(Plan), {}};
			}
			if (Status.mCode != EArdaRHIResult::Unsupported && Status.mCode != EArdaRHIResult::BackendFailure)
			{
				return {{}, eastl::move(Status)};
			}
			Failures.mMessage += " Shader fallback: " + Status.mMessage;
		}
		return {{}, eastl::move(Failures)};
	}
	catch (const std::exception& Error)
	{
		return {{}, FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what())};
	}
	catch (...)
	{
		return {{},
		    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Native operand preparation threw an exception.")};
	}

	FArdaRHIStatus FArdaNativeComputePlan::RecordOn(IArdaRHICommandList& Commands) const
	try
	{
		if (!mWork)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Prepare a native compute plan before recording.");
		}
		if (Commands.GetDevice() != mContext.mDevice.Get())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::WrongDevice, "Command list belongs to another device.");
		}
		if (Commands.GetQueueType() != mContext.mQueue)
		{
			return Invalid("Command list queue differs from the prepared queue.");
		}
		if (auto Status = RecordBoundary(mBeforeNative, Commands); !Status)
		{
			return Status;
		}
		if (auto Status = mWork->Record(Commands); !Status)
		{
			return Status;
		}
		return RecordBoundary(mAfterNative, Commands);
	}
	catch (const std::exception& Error)
	{
		return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what());
	}
	catch (...)
	{
		return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Native compute recording threw an exception.");
	}

	TArdaRHIResult<EArdaNativeExecutionMode> FArdaNativeComputeRegistry::QueryExecutionMode(const char* Id,
	    const FArdaNativeComputeContext& Context,
	    eastl::string* OutProviderId,
	    const FArdaNativeRouteCheck& CheckRoute) const
	{
		auto Plan = Resolve(Id, Context, nullptr, CheckRoute);
		if (OutProviderId)
		{
			*OutProviderId = Plan.mValue.GetProviderId();
		}
		return {Plan.mValue.GetExecutionMode(), eastl::move(Plan.mStatus)};
	}

	TArdaRHIResult<FArdaNativeProviderSupport> FArdaNativeComputeRegistry::QueryProviderSupport(const char* Id,
	    const FArdaNativeComputeContext& Context) const
	{
		if (!Context.mDevice)
		{
			return {{}, Invalid("Provider probing requires a device.")};
		}
		return ProbeProvider(FindProviderRegistration(Id), *Context.mDevice);
	}

	TArdaRHIResult<FArdaNativeProviderSupport> FArdaNativeComputeRegistry::QueryProviderSupport(const char* Id,
	    const IArdaRHIDevice& Device) const
	{
		return ProbeProvider(FindProviderRegistration(Id), Device);
	}

	TArdaRHIResult<FArdaNativeProviderSupport> FArdaNativeComputeRegistry::ProbeProvider(
	    const FArdaProviderRegistration& Registration,
	    const IArdaRHIDevice& Device) const
	{
		const auto& Provider = Registration.mProvider;
		if (!Provider || !Registration.mActive || !Registration.mActive->load(std::memory_order_acquire))
		{
			return {{}, Unsupported("Native compute provider is not registered.")};
		}
		const uint64_t Epoch = gNativeProviderMutationEpoch.load(std::memory_order_acquire);
		eastl::shared_ptr<FArdaNativeDeviceProviders::FArdaEntry> Entry;
		{
			std::lock_guard Lock(Device.mNativeProviderMutex);
			if (!Device.mNativeProviders)
			{
				Device.mNativeProviders = eastl::make_shared<FArdaNativeDeviceProviders>();
				Device.mNativeProviders->mSweepEpoch = Epoch;
			}
			else
			{
				SweepInactiveDeviceProviders(*Device.mNativeProviders, Epoch);
			}
			auto& Slot = Device.mNativeProviders->mEntries[Registration.mToken];
			if (!Slot)
			{
				Slot = eastl::make_shared<FArdaNativeDeviceProviders::FArdaEntry>();
				Slot->mProvider = Provider;
				Slot->mActive = Registration.mActive;
			}
			Entry = Slot;
		}
		std::call_once(Entry->mProbed,
		    [&]
		    {
			    try
			    {
				    const auto& Apis = Provider->GetDesc().mGraphicsApis;
				    if (eastl::find(Apis.begin(), Apis.end(), "*") == Apis.end() &&
				        eastl::find(Apis.begin(), Apis.end(), Device.GetBackendName()) == Apis.end())
				    {
					    Entry->mSupport.mStatus = Unsupported("Provider does not support this graphics API.");
					    return;
				    }
				    Entry->mSupport = Provider->ProbeDevice(Device);
				    if (!Entry->mSupport)
				    {
					    Entry->mSupport.mStatus.mCode = EArdaRHIResult::Unsupported;
				    }
				    else if (Entry->mSupport.mValue.mMode > EArdaNativeExecutionMode::ContextSwitching)
				    {
					    Entry->mSupport.mStatus = Unsupported("Provider returned an unknown execution mode.");
				    }
			    }
			    catch (...)
			    {
				    Entry->mSupport.mStatus = Unsupported("Provider initialization failed on this device.");
			    }
		    });
		return Entry->mSupport;
	}

	FArdaBackendFeatureListRef IArdaRHIDevice::ResolveDeviceFeatures(FArdaBackendFeatureListRef BaseFeatures) const
	{
		if (!BaseFeatures)
		{
			return BaseFeatures;
		}
		static thread_local bool sResolving = false;
		if (sResolving)
		{
			return BaseFeatures;
		}
		const uint64_t Epoch = gNativeProviderMutationEpoch.load(std::memory_order_acquire);
		{
			std::lock_guard Lock(mNativeProviderMutex);
			if (mNativeProviders)
			{
				SweepInactiveDeviceProviders(*mNativeProviders, Epoch);
				if (mNativeProviders->mFeatureEpoch == Epoch && mNativeProviders->mBaseFeatures == BaseFeatures &&
				    mNativeProviders->mMergedFeatures)
				{
					return mNativeProviders->mMergedFeatures;
				}
			}
		}

		struct FArdaResolveGuard
		{
			bool& mFlag;

			explicit FArdaResolveGuard(bool& Flag)
			    : mFlag(Flag)
			{
				mFlag = true;
			}

			~FArdaResolveGuard()
			{
				mFlag = false;
			}
		} Guard(sResolving);

		const auto& Registry = GetArdaNativeComputeRegistry();
		const auto Providers = Registry.SnapshotProviderRegistrations();
		eastl::shared_ptr<FArdaBackendFeatureList> Merged;
		for (const auto& Registration : Providers)
		{
			const auto Support = Registry.ProbeProvider(Registration, *this);
			if (!Support || Support.mValue.mFeatures.GetEntries().empty())
			{
				continue;
			}
			if (!Merged)
			{
				Merged = eastl::make_shared<FArdaBackendFeatureList>(*BaseFeatures);
			}
			for (const auto& Entry : Support.mValue.mFeatures.GetEntries())
			{
				Merged->Add(Entry.first, Entry.second);
			}
		}
		FArdaBackendFeatureListRef Resolved =
		    Merged ? eastl::static_pointer_cast<const FArdaBackendFeatureList>(Merged) : BaseFeatures;
		if (gNativeProviderMutationEpoch.load(std::memory_order_acquire) == Epoch)
		{
			std::lock_guard Lock(mNativeProviderMutex);
			if (!mNativeProviders)
			{
				mNativeProviders = eastl::make_shared<FArdaNativeDeviceProviders>();
				mNativeProviders->mSweepEpoch = Epoch;
			}
			mNativeProviders->mFeatureEpoch = Epoch;
			mNativeProviders->mBaseFeatures = BaseFeatures;
			mNativeProviders->mMergedFeatures = Resolved;
		}
		return Resolved;
	}

	eastl::vector<eastl::string> FArdaNativeComputeRegistry::GetProviderIds() const
	{
		auto Names =
		    mbUseGlobalProviders ? GetArdaNativeComputeRegistry().GetProviderIds() : eastl::vector<eastl::string>{};
		std::shared_lock Lock(mMutex);
		for (const auto& Entry : mProviders)
		{
			if (eastl::find(Names.begin(), Names.end(), Entry.first) == Names.end())
			{
				Names.push_back(Entry.first);
			}
		}
		eastl::sort(Names.begin(), Names.end());
		return Names;
	}

	void FArdaNativeComputeRegistry::ProbeDeviceProviders(const FArdaRHIDeviceRef& Device) const
	{
		for (const auto& Id : GetProviderIds())
		{
			(void)QueryProviderSupport(Id.c_str(), {Device});
		}
	}

	FArdaRHIStatus RegisterLinkedArdaNativeComputeProviders(FArdaNativeComputeRegistry& Registry)
	{
		FArdaNativeComputeRegistry Staged;
#define ARDA_LINKED_NATIVE_COMPUTE_PROVIDER(Function)                                                                  \
	if (auto Status = Function(Staged); !Status)                                                                       \
		return Status;
#include "ArdaLinkedNativeComputeProviders.inl"
#undef ARDA_LINKED_NATIVE_COMPUTE_PROVIDER
		std::unique_lock Lock(Registry.mMutex);
		for (const auto& Entry : Staged.mProviders)
		{
			if (Registry.mProviders.count(Entry.first))
			{
				return Invalid("Duplicate linked native compute provider.");
			}
		}
		for (const auto& Entry : Staged.mOperands)
		{
			if (Registry.mOperands.count(Entry.first))
			{
				return Invalid("Duplicate linked native operand.");
			}
		}
		for (const auto& Entry : Staged.mPlugins)
		{
			if (Registry.mPlugins.count(Entry.first))
			{
				return Invalid("Duplicate linked native compute plugin.");
			}
		}
		for (auto& Entry : Staged.mProviders)
		{
			Registry.mProviders.emplace(Entry.first, eastl::move(Entry.second));
		}
		Staged.mProviders.clear();
		for (auto& Entry : Staged.mPlugins)
		{
			Registry.mPlugins.emplace(Entry.first, eastl::move(Entry.second));
		}
		Staged.mPlugins.clear();
		Registry.mOperands.insert(Staged.mOperands.begin(), Staged.mOperands.end());
		Staged.mOperands.clear();
		gNativeProviderMutationEpoch.fetch_add(1, std::memory_order_acq_rel);
		return {};
	}

	namespace
	{
		std::atomic<bool> gLinkedRegistryReady{false};

		struct FArdaLinkedComputeRegistry
		{
			FArdaNativeComputeRegistry mRegistry;
			FArdaRHIStatus mStatus;

			FArdaLinkedComputeRegistry()
			    : mStatus(RegisterLinkedArdaNativeComputeProviders(mRegistry))
			{
				gLinkedRegistryReady.store(true, std::memory_order_release);
			}
		};

		FArdaLinkedComputeRegistry& LinkedRegistry()
		{
			static FArdaLinkedComputeRegistry Instance;
			return Instance;
		}
	}

	FArdaNativeComputeRegistry& GetArdaNativeComputeRegistry()
	{
		return LinkedRegistry().mRegistry;
	}

	FArdaRHIStatus GetArdaNativeComputeModuleStatus()
	{
		return LinkedRegistry().mStatus;
	}

	TArdaRHIResult<FArdaNativeOperand> MakeArdaPackagedNativeOperand(const FArdaNativeKernelKey& Key,
	    const FArdaNativeKernelLayout& Layout,
	    FArdaNativeOperand Operand)
	{
		if (!IsValidArdaNativeKernelKey(Key) || Operand.mId.empty() ||
		    (!Operand.mSignature.empty() && Operand.mSignature != Key.mSignature) ||
		    !ValidateKernelLayout(Layout, Operand.mParameterSize))
		{
			return {{}, Invalid("Packaged native operand key or parameter schema is invalid.")};
		}
		Operand.mSignature = Key.mSignature;
		Operand.mPluginBinding = eastl::make_shared<FArdaPackagedKernelBinding>(Key, Layout);
		if (gLinkedRegistryReady.load(std::memory_order_acquire))
		{
			if (auto Shared = GetArdaNativeComputeRegistry().FindOperand(Operand.mId.c_str());
			    Shared && Shared->mSignature == Key.mSignature)
			{
				if (!SameOperandContract(*Shared, Operand))
				{
					return {{},
					    Invalid("Registered operand signature has a different resource or parameter contract.")};
				}
				if (!Operand.mFallback.mPrepare && Operand.mShaderFallbacks.empty())
				{
					Operand.mFallback = Shared->mFallback;
					Operand.mShaderFallbacks = Shared->mShaderFallbacks;
				}
				if (!Operand.mValidate)
				{
					Operand.mValidate = Shared->mValidate;
				}
				RestoreConversions(Operand, *Shared);
			}
		}
		return {eastl::move(Operand), {}};
	}

	FArdaRHIStatus FArdaNativeComputeSession::Append(FArdaNativeComputePlan Plan, IArdaRHICommandList& Commands)
	{
		if (mCommands && mCommands != &Commands)
		{
			return Invalid("Finish the native session on its original command list.");
		}
		if (!Plan.mWork || Commands.GetDevice() != Plan.mContext.mDevice.Get() ||
		    Commands.GetQueueType() != Plan.mContext.mQueue)
		{
			return Invalid("Native plan and recording command list do not match.");
		}
		if (Plan.mMode == EArdaNativeExecutionMode::Direct || Plan.mProvider != mProvider ||
		    !Plan.mBeforeNative.empty())
		{
			if (auto Status = Flush(Commands); !Status)
			{
				return Status;
			}
		}
		if (Plan.mMode == EArdaNativeExecutionMode::Direct)
		{
			return Plan.Record(Commands);
		}
		mCommands = &Commands;
		mProvider = eastl::move(Plan.mProvider);
		if (mWork.empty())
		{
			mBeforeNative = eastl::move(Plan.mBeforeNative);
		}
		mWork.push_back(eastl::move(Plan.mWork));
		if (Plan.mAfterNative.empty())
		{
			return {};
		}
		mAfterNative = eastl::move(Plan.mAfterNative);
		return Flush(Commands);
	}

	FArdaRHIStatus FArdaNativeComputeSession::Flush(IArdaRHICommandList& Commands)
	{
		if (!mProvider)
		{
			return {};
		}
		if (mCommands != &Commands)
		{
			return Invalid("Finish the native session on its original command list.");
		}
		auto Provider = eastl::move(mProvider);
		auto Work = eastl::move(mWork);
		auto Before = eastl::move(mBeforeNative);
		auto After = eastl::move(mAfterNative);
		mCommands = nullptr;

		struct FArdaBatchCommand final : IArdaRHIComputeCommand
		{
			const IArdaNativeComputeProvider& mProvider;
			const eastl::vector<FArdaNativeWorkRef>& mWork;
			const eastl::vector<FArdaNativeWorkRef>& mBefore;
			const eastl::vector<FArdaNativeWorkRef>& mAfter;

			FArdaBatchCommand(const IArdaNativeComputeProvider& Provider,
			    const eastl::vector<FArdaNativeWorkRef>& Work,
			    const eastl::vector<FArdaNativeWorkRef>& Before,
			    const eastl::vector<FArdaNativeWorkRef>& After)
			    : mProvider(Provider),
			      mWork(Work),
			      mBefore(Before),
			      mAfter(After)
			{
			}

			FArdaRHIStatus RecordOn(IArdaRHICommandList& List) const override
			{
				try
				{
					if (auto Status = RecordBoundary(mBefore, List); !Status)
					{
						return Status;
					}
					if (auto Status = mProvider.RecordBatch(List, mWork); !Status)
					{
						return Status;
					}
					return RecordBoundary(mAfter, List);
				}
				catch (...)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Native session recording failed.");
				}
			}
		};

		try
		{
			return Commands.RecordNativeCompute(FArdaBatchCommand(*Provider, Work, Before, After));
		}
		catch (...)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Native session recording failed.");
		}
	}
}

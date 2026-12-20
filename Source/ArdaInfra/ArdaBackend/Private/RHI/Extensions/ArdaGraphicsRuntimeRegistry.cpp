#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"
#include "RHI/Extensions/ArdaGraphicsDynamicLibrary.h"
#include "ArdaBackend.h"
#include "RHI/Interop/ArdaHostInteropService.h"
#include "RHI/Pipelines/ArdaRHIComputePipeline.h"

#include <EASTL/algorithm.h>
#include <EASTL/sort.h>

#include <mutex>

namespace arda
{
	namespace
	{
		struct FArdaOwnedHostInteropKey
		{
			eastl::string mServiceId;
			const void* mServiceTable = nullptr;
		};

		struct FArdaGraphicsExtensionOwnerState
		{
			std::mutex mMutex;
			eastl::shared_ptr<const void> mLibraryLifetime;
			eastl::vector<FArdaOwnedHostInteropKey> mHostInteropServices;
		};

		struct FArdaPinnedGraphicsRuntime
		{
			// Destroy mRuntime before mLibraryLifetime so extension destructors run while the DLL is mapped.
			eastl::shared_ptr<const void> mLibraryLifetime;
			eastl::shared_ptr<IArdaGraphicsRuntimeExtension> mRuntime;
		};

		struct FArdaSharedHostInteropEntry
		{
			void* mOwnerToken = nullptr;
			const void* mServiceTable = nullptr;
			eastl::shared_ptr<const void> mLibraryLifetime;
		};

		struct FArdaSharedHostInteropSlot
		{
			const void* mActiveTable = nullptr;
			eastl::vector<FArdaSharedHostInteropEntry> mOwners;
		};

		struct FArdaSharedHostInteropTable
		{
			std::mutex mMutex;
			eastl::unordered_map<eastl::string, FArdaSharedHostInteropSlot> mSlots;
		};

		FArdaSharedHostInteropTable& GetSharedHostInteropTable()
		{
			static auto* Table = new FArdaSharedHostInteropTable();
			return *Table;
		}

		FArdaRHIStatus AcquireSharedHostInteropService(void* OwnerToken,
		    const char* ServiceId,
		    const void* ServiceTable)
		{
			if (!ServiceId || !*ServiceId || !ServiceTable)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Host interop service registration requires a nonempty ID and non-null table.");
			}
			auto* Owner = static_cast<FArdaGraphicsExtensionOwnerState*>(OwnerToken);
			eastl::shared_ptr<const void> Lifetime = Owner ? Owner->mLibraryLifetime : eastl::shared_ptr<const void>{};
			const eastl::string Key(ServiceId);

			{
				auto& Table = GetSharedHostInteropTable();
				std::lock_guard<std::mutex> Lock(Table.mMutex);
				auto& Slot = Table.mSlots[Key];
				if (Slot.mOwners.empty())
				{
					const auto Status = RegisterArdaHostInteropService(ServiceId, ServiceTable);
					if (!Status)
					{
						Table.mSlots.erase(Key);
						return Status;
					}
					Slot.mActiveTable = ServiceTable;
				}
				Slot.mOwners.push_back({OwnerToken, ServiceTable, eastl::move(Lifetime)});
			}

			if (Owner)
			{
				std::lock_guard<std::mutex> Lock(Owner->mMutex);
				Owner->mHostInteropServices.push_back({Key, ServiceTable});
			}
			return {};
		}

		void ReleaseSharedHostInteropService(void* OwnerToken,
		    const char* ServiceId,
		    const void* ServiceTable)
		{
			if (!ServiceId || !*ServiceId)
			{
				return;
			}
			const eastl::string Key(ServiceId);
			eastl::shared_ptr<const void> DroppedLifetime;

			{
				auto& Table = GetSharedHostInteropTable();
				std::lock_guard<std::mutex> Lock(Table.mMutex);
				const auto Found = Table.mSlots.find(Key);
				if (Found != Table.mSlots.end())
				{
					auto& Owners = Found->second.mOwners;
					for (auto It = Owners.begin(); It != Owners.end(); ++It)
					{
						if (It->mOwnerToken == OwnerToken &&
						    (!ServiceTable || It->mServiceTable == ServiceTable))
						{
							const void* RemovedTable = It->mServiceTable;
							DroppedLifetime = eastl::move(It->mLibraryLifetime);
							Owners.erase(It);

							if (Found->second.mActiveTable == RemovedTable)
							{
								(void)UnregisterArdaHostInteropService(ServiceId, RemovedTable);
								if (!Owners.empty())
								{
									const void* Replacement = Owners.front().mServiceTable;
									(void)RegisterArdaHostInteropService(ServiceId, Replacement);
									Found->second.mActiveTable = Replacement;
								}
								else
								{
									Found->second.mActiveTable = nullptr;
								}
							}
							break;
						}
					}
					if (Owners.empty())
					{
						Table.mSlots.erase(Found);
					}
				}
			}

			if (auto* Owner = static_cast<FArdaGraphicsExtensionOwnerState*>(OwnerToken))
			{
				std::lock_guard<std::mutex> Lock(Owner->mMutex);
				for (auto It = Owner->mHostInteropServices.begin(); It != Owner->mHostInteropServices.end(); ++It)
				{
					if (It->mServiceId == Key && (!ServiceTable || It->mServiceTable == ServiceTable))
					{
						Owner->mHostInteropServices.erase(It);
						break;
					}
				}
			}
		}

		FArdaRHIStatus HostRegisterInteropService(void* OwnerToken,
		    const char* ServiceId,
		    const void* ServiceTable)
		{
			return AcquireSharedHostInteropService(OwnerToken, ServiceId, ServiceTable);
		}

		void HostUnregisterInteropService(void* OwnerToken,
		    const char* ServiceId,
		    const void* ServiceTable)
		{
			ReleaseSharedHostInteropService(OwnerToken, ServiceId, ServiceTable);
		}

		const void* HostFindInteropService(const char* ServiceId)
		{
			return FindArdaHostInteropService(ServiceId);
		}

		eastl::shared_ptr<const IArdaComputePipelineExtensionHandler> HostFindComputePipelineExtension(
		    const char* BackendName,
		    const char* ExtensionId)
		{
			return FindArdaComputePipelineExtension(BackendName, ExtensionId);
		}

		const IArdaExternalResourceProvider* HostGetExternalResourceProvider(const char* Name)
		{
			return GetExternalResourceProvider(Name);
		}

		const FArdaGraphicsRuntimeHostApiV1& GetGraphicsRuntimeHostApiV1() noexcept
		{
			static const FArdaGraphicsRuntimeHostApiV1 Api{ArdaGraphicsRuntimeExtensionAbiVersion,
			    sizeof(FArdaGraphicsRuntimeHostApiV1),
			    &HostRegisterInteropService,
			    &HostUnregisterInteropService,
			    &HostFindInteropService,
			    &HostFindComputePipelineExtension,
			    &HostGetExternalResourceProvider};
			return Api;
		}

		FArdaRHIStatus ValidateGraphicsRuntimeDesc(const FArdaGraphicsRuntimeDesc& Desc)
		{
			if (Desc.mRhiInterfaceVersion != ArdaGraphicsRuntimeRhiInterfaceVersion)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "Graphics runtime RHI interface version mismatch.");
			}
			if (Desc.mRuntimeId.empty())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Graphics runtime ID must not be empty.");
			}
			if (Desc.mShaderArtifactExtension.empty() || Desc.mShaderArtifactExtension.front() != '.')
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Graphics runtime shader artifact extension must start with '.'.");
			}
			return {};
		}

		void CleanupOwnerHostInteropServices(FArdaGraphicsExtensionOwnerState& Owner)
		{
			eastl::vector<FArdaOwnedHostInteropKey> Leftovers;
			{
				std::lock_guard<std::mutex> Lock(Owner.mMutex);
				Leftovers = Owner.mHostInteropServices;
			}
			for (const auto& Key : Leftovers)
			{
				ReleaseSharedHostInteropService(&Owner, Key.mServiceId.c_str(), Key.mServiceTable);
			}
		}

		eastl::shared_ptr<IArdaGraphicsRuntimeExtension> PinGraphicsRuntime(
		    eastl::shared_ptr<const void> LibraryLifetime,
		    eastl::shared_ptr<IArdaGraphicsRuntimeExtension> RawRuntime)
		{
			if (!LibraryLifetime || !RawRuntime)
			{
				return RawRuntime;
			}
			auto Holder = eastl::make_shared<FArdaPinnedGraphicsRuntime>();
			Holder->mLibraryLifetime = eastl::move(LibraryLifetime);
			Holder->mRuntime = eastl::move(RawRuntime);
			return eastl::shared_ptr<IArdaGraphicsRuntimeExtension>(Holder, Holder->mRuntime.get());
		}

		FArdaRHIStatus ValidateExtensionDescriptor(const FArdaGraphicsRuntimeExtensionDescriptorV1* Descriptor)
		{
			if (!Descriptor)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Graphics runtime extension descriptor must not be null.");
			}
			if (Descriptor->mAbiVersion != ArdaGraphicsRuntimeExtensionAbiVersion ||
			    Descriptor->mStructSize < sizeof(FArdaGraphicsRuntimeExtensionDescriptorV1))
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "Graphics runtime extension ABI version or descriptor size mismatch.");
			}
			if (Descriptor->mRhiInterfaceVersion != ArdaGraphicsRuntimeRhiInterfaceVersion)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "Graphics runtime extension RHI interface version mismatch.");
			}
			if (!Descriptor->mExtensionId || !*Descriptor->mExtensionId)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Graphics runtime extension ID must not be empty.");
			}
			if (!Descriptor->mCreateRuntimes)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Graphics runtime extension is missing mCreateRuntimes factory.");
			}
			return {};
		}
	}

	struct FArdaGraphicsRuntimeRegistry::FArdaLoadedGraphicsExtension
	{
		// Destroy owner state before mLibraryLifetime so extension callbacks complete while the DLL stays mapped.
		eastl::shared_ptr<const void> mLibraryLifetime;
		eastl::shared_ptr<FArdaGraphicsExtensionOwnerState> mOwnerState;
		eastl::string mExtensionId;
		eastl::string mVersion;
		std::filesystem::path mLibraryPath;
		eastl::vector<eastl::string> mRuntimeIds;
		void (*mShutdown)(const FArdaGraphicsRuntimeHostApiV1*, void*) = nullptr;
	};

	FArdaGraphicsRuntimeRegistry::FArdaGraphicsRuntimeRegistry() = default;

	FArdaGraphicsRuntimeRegistry::~FArdaGraphicsRuntimeRegistry()
	{
		const auto LoadedIds = GetLoadedExtensionIds();
		for (const auto& ExtId : LoadedIds)
		{
			(void)UnloadRuntimeExtension(ExtId.c_str());
		}
	}

	TArdaRHIResult<eastl::string> FArdaGraphicsRuntimeRegistry::LoadRuntimeExtension(
	    const std::filesystem::path& LibraryPath)
	{
		auto Library = FArdaGraphicsDynamicLibrary::Load(LibraryPath);
		if (!Library)
		{
			return {{}, Library.mStatus};
		}

		auto* Entry = reinterpret_cast<FArdaGetGraphicsRuntimeExtensionV1Fn>(
		    Library.mValue->GetSymbol(ArdaGraphicsRuntimeExtensionExportName));
		if (!Entry)
		{
			eastl::string Message = "Library does not export '";
			Message += ArdaGraphicsRuntimeExtensionExportName;
			Message += "'.";
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
		}

		const FArdaGraphicsRuntimeExtensionDescriptorV1* Descriptor = Entry();
		if (const auto Status = ValidateExtensionDescriptor(Descriptor); !Status)
		{
			return {{}, Status};
		}

		const eastl::string ExtensionId = Descriptor->mExtensionId;
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			if (mExtensions.find(ExtensionId) != mExtensions.end())
			{
				eastl::string Message = "Graphics runtime extension '";
				Message += ExtensionId;
				Message += "' is already loaded.";
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
			}
		}

		auto OwnerState = eastl::make_shared<FArdaGraphicsExtensionOwnerState>();
		OwnerState->mLibraryLifetime = Library.mValue;

		if (Descriptor->mInitialize)
		{
			const auto InitStatus = Descriptor->mInitialize(&GetGraphicsRuntimeHostApiV1(), OwnerState.get());
			if (!InitStatus)
			{
				CleanupOwnerHostInteropServices(*OwnerState);
				return {{}, InitStatus};
			}
		}

		eastl::vector<eastl::shared_ptr<IArdaGraphicsRuntimeExtension>> RawRuntimes;
		const auto CreateStatus = Descriptor->mCreateRuntimes(&GetGraphicsRuntimeHostApiV1(),
		    OwnerState.get(),
		    RawRuntimes);
		if (!CreateStatus || RawRuntimes.empty())
		{
			RawRuntimes.clear();
			if (Descriptor->mShutdown)
			{
				Descriptor->mShutdown(&GetGraphicsRuntimeHostApiV1(), OwnerState.get());
			}
			CleanupOwnerHostInteropServices(*OwnerState);
			return {{},
			    !CreateStatus
			        ? CreateStatus
			        : FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			              "Graphics runtime extension exported no runtime backends.")};
		}

		eastl::vector<FArdaRegisteredGraphicsRuntime> Built;
		Built.reserve(RawRuntimes.size());
		for (auto& Raw : RawRuntimes)
		{
			if (!Raw)
			{
				Built.clear();
				RawRuntimes.clear();
				if (Descriptor->mShutdown)
				{
					Descriptor->mShutdown(&GetGraphicsRuntimeHostApiV1(), OwnerState.get());
				}
				CleanupOwnerHostInteropServices(*OwnerState);
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				        "Graphics runtime extension returned a null runtime instance.")};
			}
			const auto Desc = Raw->GetDesc();
			if (const auto DescStatus = ValidateGraphicsRuntimeDesc(Desc); !DescStatus)
			{
				Built.clear();
				RawRuntimes.clear();
				if (Descriptor->mShutdown)
				{
					Descriptor->mShutdown(&GetGraphicsRuntimeHostApiV1(), OwnerState.get());
				}
				CleanupOwnerHostInteropServices(*OwnerState);
				return {{}, DescStatus};
			}
			for (const auto& Prior : Built)
			{
				if (Prior.mDesc.mRuntimeId == Desc.mRuntimeId)
				{
					Built.clear();
					RawRuntimes.clear();
					if (Descriptor->mShutdown)
					{
						Descriptor->mShutdown(&GetGraphicsRuntimeHostApiV1(), OwnerState.get());
					}
					CleanupOwnerHostInteropServices(*OwnerState);
					return {{},
					    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					        "Duplicate runtime ID exported within the same Graphics Runtime Extension.")};
				}
			}
			FArdaRegisteredGraphicsRuntime EntryRecord;
			EntryRecord.mDesc = Desc;
			EntryRecord.mLibraryLifetime = Library.mValue;
			EntryRecord.mRuntime = PinGraphicsRuntime(Library.mValue, eastl::move(Raw));
			EntryRecord.mExtensionId = ExtensionId;
			Built.push_back(eastl::move(EntryRecord));
		}
		RawRuntimes.clear();

		auto Loaded = eastl::make_shared<FArdaLoadedGraphicsExtension>();
		Loaded->mLibraryLifetime = Library.mValue;
		Loaded->mOwnerState = eastl::move(OwnerState);
		Loaded->mExtensionId = ExtensionId;
		Loaded->mVersion = Descriptor->mExtensionVersion ? Descriptor->mExtensionVersion : "";
		Loaded->mLibraryPath = Library.mValue->GetPath();
		Loaded->mShutdown = Descriptor->mShutdown;

		{
			std::unique_lock<std::shared_mutex> WriteLock(mMutex);
			if (mExtensions.find(ExtensionId) != mExtensions.end())
			{
				WriteLock.unlock();
				Built.clear();
				if (Loaded->mShutdown)
				{
					Loaded->mShutdown(&GetGraphicsRuntimeHostApiV1(), Loaded->mOwnerState.get());
				}
				CleanupOwnerHostInteropServices(*Loaded->mOwnerState);
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				        "Graphics runtime extension was concurrently loaded.")};
			}
			for (const auto& EntryRecord : Built)
			{
				if (mRuntimes.find(EntryRecord.mDesc.mRuntimeId) != mRuntimes.end())
				{
					eastl::string Message = "Graphics runtime '";
					Message += EntryRecord.mDesc.mRuntimeId;
					Message += "' is already registered.";
					WriteLock.unlock();
					Built.clear();
					if (Loaded->mShutdown)
					{
						Loaded->mShutdown(&GetGraphicsRuntimeHostApiV1(), Loaded->mOwnerState.get());
					}
					CleanupOwnerHostInteropServices(*Loaded->mOwnerState);
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str())};
				}
			}
			for (auto& EntryRecord : Built)
			{
				const eastl::string RuntimeId = EntryRecord.mDesc.mRuntimeId;
				Loaded->mRuntimeIds.push_back(RuntimeId);
				mRuntimes.emplace(RuntimeId, eastl::move(EntryRecord));
			}
			mExtensions.emplace(ExtensionId, eastl::move(Loaded));
			mEpoch.fetch_add(1, std::memory_order_acq_rel);
		}

		return {ExtensionId, {}};
	}

	TArdaRHIResult<eastl::vector<eastl::string>> FArdaGraphicsRuntimeRegistry::LoadRuntimeExtensionsFromDirectory(
	    const std::filesystem::path& Directory)
	{
		if (Directory.empty())
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "Graphics runtime extension directory path is empty.")};
		}
		std::error_code Ec;
		if (!std::filesystem::exists(Directory, Ec) || !std::filesystem::is_directory(Directory, Ec))
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "Graphics runtime extension directory does not exist.")};
		}

		eastl::vector<eastl::string> LoadedIds;
		const auto Libraries = EnumerateArdaGraphicsSharedLibraries(Directory);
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

	FArdaRHIStatus FArdaGraphicsRuntimeRegistry::RegisterRuntimeExtension(
	    const FArdaGraphicsRuntimeExtensionDescriptorV1* Descriptor)
	{
		if (const auto Status = ValidateExtensionDescriptor(Descriptor); !Status)
		{
			return Status;
		}

		const eastl::string ExtensionId = Descriptor->mExtensionId;
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			if (mExtensions.find(ExtensionId) != mExtensions.end())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Graphics runtime extension ID is already registered.");
			}
		}

		auto OwnerState = eastl::make_shared<FArdaGraphicsExtensionOwnerState>();
		if (Descriptor->mInitialize)
		{
			const auto InitStatus = Descriptor->mInitialize(&GetGraphicsRuntimeHostApiV1(), OwnerState.get());
			if (!InitStatus)
			{
				CleanupOwnerHostInteropServices(*OwnerState);
				return InitStatus;
			}
		}

		eastl::vector<eastl::shared_ptr<IArdaGraphicsRuntimeExtension>> RawRuntimes;
		const auto CreateStatus = Descriptor->mCreateRuntimes(&GetGraphicsRuntimeHostApiV1(),
		    OwnerState.get(),
		    RawRuntimes);
		if (!CreateStatus || RawRuntimes.empty())
		{
			RawRuntimes.clear();
			if (Descriptor->mShutdown)
			{
				Descriptor->mShutdown(&GetGraphicsRuntimeHostApiV1(), OwnerState.get());
			}
			CleanupOwnerHostInteropServices(*OwnerState);
			return !CreateStatus
			    ? CreateStatus
			    : FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			          "Graphics runtime extension exported no runtime backends.");
		}

		eastl::vector<FArdaRegisteredGraphicsRuntime> Built;
		Built.reserve(RawRuntimes.size());
		for (auto& Raw : RawRuntimes)
		{
			if (!Raw)
			{
				Built.clear();
				RawRuntimes.clear();
				if (Descriptor->mShutdown)
				{
					Descriptor->mShutdown(&GetGraphicsRuntimeHostApiV1(), OwnerState.get());
				}
				CleanupOwnerHostInteropServices(*OwnerState);
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Graphics runtime extension returned a null runtime instance.");
			}
			const auto Desc = Raw->GetDesc();
			if (const auto DescStatus = ValidateGraphicsRuntimeDesc(Desc); !DescStatus)
			{
				Built.clear();
				RawRuntimes.clear();
				if (Descriptor->mShutdown)
				{
					Descriptor->mShutdown(&GetGraphicsRuntimeHostApiV1(), OwnerState.get());
				}
				CleanupOwnerHostInteropServices(*OwnerState);
				return DescStatus;
			}
			for (const auto& Prior : Built)
			{
				if (Prior.mDesc.mRuntimeId == Desc.mRuntimeId)
				{
					Built.clear();
					RawRuntimes.clear();
					if (Descriptor->mShutdown)
					{
						Descriptor->mShutdown(&GetGraphicsRuntimeHostApiV1(), OwnerState.get());
					}
					CleanupOwnerHostInteropServices(*OwnerState);
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Duplicate runtime ID exported within the same Graphics Runtime Extension.");
				}
			}
			FArdaRegisteredGraphicsRuntime EntryRecord;
			EntryRecord.mDesc = Desc;
			EntryRecord.mRuntime = eastl::move(Raw);
			EntryRecord.mExtensionId = ExtensionId;
			Built.push_back(eastl::move(EntryRecord));
		}
		RawRuntimes.clear();

		auto Loaded = eastl::make_shared<FArdaLoadedGraphicsExtension>();
		Loaded->mOwnerState = eastl::move(OwnerState);
		Loaded->mExtensionId = ExtensionId;
		Loaded->mVersion = Descriptor->mExtensionVersion ? Descriptor->mExtensionVersion : "";
		Loaded->mShutdown = Descriptor->mShutdown;

		{
			std::unique_lock<std::shared_mutex> WriteLock(mMutex);
			if (mExtensions.find(ExtensionId) != mExtensions.end())
			{
				WriteLock.unlock();
				Built.clear();
				if (Loaded->mShutdown)
				{
					Loaded->mShutdown(&GetGraphicsRuntimeHostApiV1(), Loaded->mOwnerState.get());
				}
				CleanupOwnerHostInteropServices(*Loaded->mOwnerState);
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Graphics runtime extension ID is already registered.");
			}
			for (const auto& EntryRecord : Built)
			{
				if (mRuntimes.find(EntryRecord.mDesc.mRuntimeId) != mRuntimes.end())
				{
					WriteLock.unlock();
					Built.clear();
					if (Loaded->mShutdown)
					{
						Loaded->mShutdown(&GetGraphicsRuntimeHostApiV1(), Loaded->mOwnerState.get());
					}
					CleanupOwnerHostInteropServices(*Loaded->mOwnerState);
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Graphics runtime ID is already registered.");
				}
			}
			for (auto& EntryRecord : Built)
			{
				const eastl::string RuntimeId = EntryRecord.mDesc.mRuntimeId;
				Loaded->mRuntimeIds.push_back(RuntimeId);
				mRuntimes.emplace(RuntimeId, eastl::move(EntryRecord));
			}
			mExtensions.emplace(ExtensionId, eastl::move(Loaded));
			mEpoch.fetch_add(1, std::memory_order_acq_rel);
		}
		return {};
	}

	FArdaRHIStatus FArdaGraphicsRuntimeRegistry::RegisterRuntime(
	    eastl::shared_ptr<IArdaGraphicsRuntimeExtension> Runtime)
	{
		if (!Runtime)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Graphics runtime extension must not be null.");
		}
		const auto Desc = Runtime->GetDesc();
		if (const auto Status = ValidateGraphicsRuntimeDesc(Desc); !Status)
		{
			return Status;
		}

		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		const auto Existing = mRuntimes.find(Desc.mRuntimeId);
		if (Existing != mRuntimes.end())
		{
			if (Existing->second.mRuntime.get() == Runtime.get())
			{
				return {};
			}
			eastl::string Message = "Graphics runtime '";
			Message += Desc.mRuntimeId;
			Message += "' is already registered.";
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Message.c_str());
		}

		FArdaRegisteredGraphicsRuntime Record;
		Record.mDesc = Desc;
		Record.mRuntime = eastl::move(Runtime);
		mRuntimes.emplace(Desc.mRuntimeId, eastl::move(Record));
		mEpoch.fetch_add(1, std::memory_order_acq_rel);
		return {};
	}

	FArdaRHIStatus FArdaGraphicsRuntimeRegistry::UnloadRuntimeExtension(const char* ExtensionId)
	{
		if (!ExtensionId || !*ExtensionId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Graphics runtime extension ID must not be empty.");
		}

		eastl::shared_ptr<FArdaLoadedGraphicsExtension> Removed;
		eastl::vector<FArdaRegisteredGraphicsRuntime> RemovedRuntimes;
		{
			std::unique_lock<std::shared_mutex> WriteLock(mMutex);
			const auto Found = mExtensions.find(eastl::string(ExtensionId));
			if (Found == mExtensions.end())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "Graphics runtime extension is not loaded.");
			}
			Removed = eastl::move(Found->second);
			mExtensions.erase(Found);
			RemovedRuntimes.reserve(Removed->mRuntimeIds.size());
			for (const auto& RuntimeId : Removed->mRuntimeIds)
			{
				const auto RuntimeIt = mRuntimes.find(RuntimeId);
				if (RuntimeIt != mRuntimes.end())
				{
					RemovedRuntimes.push_back(eastl::move(RuntimeIt->second));
					mRuntimes.erase(RuntimeIt);
				}
			}
			mEpoch.fetch_add(1, std::memory_order_acq_rel);
		}

		// Destroy extension-owned runtime objects while the DLL is still initialized.
		RemovedRuntimes.clear();

		if (Removed->mShutdown)
		{
			Removed->mShutdown(&GetGraphicsRuntimeHostApiV1(), Removed->mOwnerState.get());
		}
		if (Removed->mOwnerState)
		{
			CleanupOwnerHostInteropServices(*Removed->mOwnerState);
		}
		return {};
	}

	FArdaRHIStatus FArdaGraphicsRuntimeRegistry::UnregisterRuntime(const char* RuntimeId)
	{
		if (!RuntimeId || !*RuntimeId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Graphics runtime ID must not be empty.");
		}
		std::unique_lock<std::shared_mutex> WriteLock(mMutex);
		const auto Found = mRuntimes.find(eastl::string(RuntimeId));
		if (Found == mRuntimes.end())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Graphics runtime is not registered.");
		}
		if (!Found->second.mExtensionId.empty())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "Graphics runtime belongs to a loaded extension; unload via UnloadRuntimeExtension.");
		}
		mRuntimes.erase(Found);
		mEpoch.fetch_add(1, std::memory_order_acq_rel);
		return {};
	}

	eastl::shared_ptr<IArdaGraphicsRuntimeExtension> FArdaGraphicsRuntimeRegistry::FindRuntime(
	    const char* RuntimeId) const
	{
		if (!RuntimeId || !*RuntimeId)
		{
			return {};
		}
		std::shared_lock<std::shared_mutex> ReadLock(mMutex);
		const auto Found = mRuntimes.find(eastl::string(RuntimeId));
		return Found == mRuntimes.end() ? eastl::shared_ptr<IArdaGraphicsRuntimeExtension>{} : Found->second.mRuntime;
	}

	eastl::shared_ptr<IArdaGraphicsRuntimeExtension> FArdaGraphicsRuntimeRegistry::FindDefaultRuntime() const
	{
		std::shared_lock<std::shared_mutex> ReadLock(mMutex);
		const FArdaRegisteredGraphicsRuntime* Best = nullptr;
		for (const auto& Pair : mRuntimes)
		{
			const auto& Entry = Pair.second;
			if (!Best || Entry.mDesc.mPriority > Best->mDesc.mPriority ||
			    (Entry.mDesc.mPriority == Best->mDesc.mPriority &&
			        Entry.mDesc.mRuntimeId < Best->mDesc.mRuntimeId))
			{
				Best = &Entry;
			}
		}
		return Best ? Best->mRuntime : eastl::shared_ptr<IArdaGraphicsRuntimeExtension>{};
	}

	bool FArdaGraphicsRuntimeRegistry::FindRuntimeDesc(const char* RuntimeId, FArdaGraphicsRuntimeDesc& OutDesc) const
	{
		OutDesc = {};
		if (!RuntimeId || !*RuntimeId)
		{
			return false;
		}
		std::shared_lock<std::shared_mutex> ReadLock(mMutex);
		const auto Found = mRuntimes.find(eastl::string(RuntimeId));
		if (Found == mRuntimes.end())
		{
			return false;
		}
		OutDesc = Found->second.mDesc;
		return true;
	}

	bool FArdaGraphicsRuntimeRegistry::FindDefaultRuntimeDesc(FArdaGraphicsRuntimeDesc& OutDesc) const
	{
		OutDesc = {};
		std::shared_lock<std::shared_mutex> ReadLock(mMutex);
		const FArdaRegisteredGraphicsRuntime* Best = nullptr;
		for (const auto& Pair : mRuntimes)
		{
			const auto& Entry = Pair.second;
			if (!Best || Entry.mDesc.mPriority > Best->mDesc.mPriority ||
			    (Entry.mDesc.mPriority == Best->mDesc.mPriority &&
			        Entry.mDesc.mRuntimeId < Best->mDesc.mRuntimeId))
			{
				Best = &Entry;
			}
		}
		if (!Best)
		{
			return false;
		}
		OutDesc = Best->mDesc;
		return true;
	}

	eastl::vector<eastl::string> FArdaGraphicsRuntimeRegistry::GetRuntimeIds() const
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

	eastl::vector<FArdaGraphicsRuntimeDesc> FArdaGraphicsRuntimeRegistry::GetRuntimeDescs() const
	{
		eastl::vector<FArdaGraphicsRuntimeDesc> Result;
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			Result.reserve(mRuntimes.size());
			for (const auto& Pair : mRuntimes)
			{
				Result.push_back(Pair.second.mDesc);
			}
		}
		eastl::sort(Result.begin(),
		    Result.end(),
		    [](const FArdaGraphicsRuntimeDesc& A, const FArdaGraphicsRuntimeDesc& B)
		    {
			    return A.mRuntimeId < B.mRuntimeId;
		    });
		return Result;
	}

	eastl::vector<eastl::string> FArdaGraphicsRuntimeRegistry::GetLoadedExtensionIds() const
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

	eastl::string FArdaGraphicsRuntimeRegistry::GetRuntimeExtensionId(const char* RuntimeId) const
	{
		if (!RuntimeId || !*RuntimeId)
		{
			return {};
		}
		std::shared_lock<std::shared_mutex> ReadLock(mMutex);
		const auto Found = mRuntimes.find(eastl::string(RuntimeId));
		return Found == mRuntimes.end() ? eastl::string{} : Found->second.mExtensionId;
	}

	eastl::shared_ptr<const void> FArdaGraphicsRuntimeRegistry::RetainRuntimeLifetime(const char* RuntimeId) const
	{
		if (!RuntimeId || !*RuntimeId)
		{
			return {};
		}
		std::shared_lock<std::shared_mutex> ReadLock(mMutex);
		const auto Found = mRuntimes.find(eastl::string(RuntimeId));
		return Found == mRuntimes.end() ? eastl::shared_ptr<const void>{} : Found->second.mLibraryLifetime;
	}

	void FArdaGraphicsRuntimeRegistry::AddSearchDirectory(const std::filesystem::path& Directory)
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

	void FArdaGraphicsRuntimeRegistry::DiscoverExtensions()
	{
		eastl::vector<std::filesystem::path> Directories;
		{
			std::shared_lock<std::shared_mutex> ReadLock(mMutex);
			Directories = mSearchDirectories;
		}
		for (const auto& Dir : Directories)
		{
			const auto Libraries = EnumerateArdaGraphicsSharedLibraries(Dir);
			for (const auto& Path : Libraries)
			{
				(void)LoadRuntimeExtension(Path);
			}
		}
	}

	uint64_t FArdaGraphicsRuntimeRegistry::GetMutationEpoch() const noexcept
	{
		return mEpoch.load(std::memory_order_acquire);
	}

	FArdaGraphicsRuntimeRegistry& GetArdaGraphicsRuntimeRegistry()
	{
		static FArdaGraphicsRuntimeRegistry& Instance = []() -> FArdaGraphicsRuntimeRegistry&
		{
			// Intentionally immortal for process lifetime so dynamic graphics extension DLLs never
			// unload during atexit while other static globals or compute registries are tearing down.
			auto* Registry = new FArdaGraphicsRuntimeRegistry();
			const auto ExeDir = GetArdaGraphicsExecutableDirectory();
			if (!ExeDir.empty())
			{
				Registry->AddSearchDirectory(ExeDir / "GraphicsExtensions" / "Runtimes");
			}
			for (const auto& EnvDir : GetArdaGraphicsExtensionEnvDirectories("ARDA_GRAPHICS_RUNTIME_EXTENSION_DIR"))
			{
				Registry->AddSearchDirectory(EnvDir);
			}
			Registry->DiscoverExtensions();
			return *Registry;
		}();
		return Instance;
	}
}

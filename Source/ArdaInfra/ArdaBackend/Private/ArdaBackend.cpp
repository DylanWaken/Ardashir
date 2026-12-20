#include "ArdaBackend.h"
#include "RHI/Config/ArdaDefaultMessageCallback.h"
#include "RHI/Device/ArdaRHIDevicePrivate.h"
#include "RHI/Shaders/ArdaShaderDirectoriesPrivate.h"

#include <EASTL/algorithm.h>
#include <exception>
#include <mutex>

namespace arda
{
	namespace
	{
		struct FArdaOwnedBackendDevice
		{
			// Members are destroyed in reverse order: release the RHI facade, then its device context,
			// and finally any dynamically loaded graphics runtime library lifetime token.
			eastl::shared_ptr<const void> mLibraryLifetime;
			eastl::unique_ptr<IArdaGraphicsRuntimeDeviceContext> mContext;
			FArdaBackendDeviceReg mPublic;
		};

		struct FArdaBackendState
		{
			std::mutex mLifecycleMutex;
			FArdaBackendConfiguration mConfiguration;
			FArdaDefaultMessageCallback mDefaultMessageCallback;
			IArdaExternalDeviceProvider* mExternalDeviceProvider = nullptr;
			eastl::string mError;
			EArdaInitializeResult mInitializeResult = EArdaInitializeResult::Unavailable;

			// Device snapshots must remain available inside provider callbacks.
			std::mutex mRegistryMutex;
			eastl::shared_ptr<IArdaGraphicsRuntimeExtension> mActiveRuntime;
			eastl::vector<FArdaOwnedBackendDevice> mDevices;
			FArdaResourceProviderRegistry mResourceProviders;
		};

		FArdaBackendState& BackendState()
		{
			static FArdaBackendState State;
			return State;
		}

		eastl::shared_ptr<IArdaGraphicsRuntimeExtension> ResolveGraphicsRuntime(const char* RuntimeId)
		{
			auto& Registry = GetArdaGraphicsRuntimeRegistry();
			return (RuntimeId && *RuntimeId) ? Registry.FindRuntime(RuntimeId) : Registry.FindDefaultRuntime();
		}

		const char* RequestedRuntimeId(const FArdaBackendState& State, FArdaBackendConfiguration& Configuration)
		{
			if (!Configuration.mBackendName.empty())
			{
				return Configuration.mBackendName.c_str();
			}
			if (Configuration.mDeviceSource == EArdaDeviceSource::ExternalProvider && State.mExternalDeviceProvider)
			{
				const char* Name = State.mExternalDeviceProvider->GetBackendName();
				if (Name && *Name)
				{
					Configuration.mBackendName = Name;
					return Configuration.mBackendName.c_str();
				}
			}
			return nullptr;
		}

		bool CopyShaderTarget(const FArdaGraphicsRuntimeDesc& Desc, FArdaShaderTarget& OutTarget) noexcept
		{
			OutTarget = {};
			OutTarget.mBackendName = Desc.mRuntimeId;
			OutTarget.mBinaryFormat = Desc.mShaderBinaryFormat;
			OutTarget.mArtifactExtension = Desc.mShaderArtifactExtension;
			OutTarget.mCompilerIdentity = Desc.mShaderCompilerIdentity;
			return static_cast<bool>(OutTarget);
		}

		bool ResolveConfiguration(FArdaBackendState& State,
		    FArdaBackendConfiguration& Configuration,
		    IArdaGraphicsRuntimeExtension* Runtime,
		    bool bValidateRuntimeProvider)
		{
			if (!Runtime)
			{
				State.mError = Configuration.mBackendName.empty()
				    ? "No graphics runtime extension is loaded or registered."
				    : "The configured graphics runtime extension is not loaded or registered.";
				return false;
			}
			const FArdaGraphicsRuntimeDesc& RuntimeDesc = Runtime->GetDesc();
			Configuration.mBackendName = RuntimeDesc.mRuntimeId;
			const bool bExternal = Configuration.mDeviceSource == EArdaDeviceSource::ExternalProvider;
			if ((bExternal && !RuntimeDesc.mbSupportsExternalDevice) ||
			    (!bExternal && !RuntimeDesc.mbSupportsOwnedDevice))
			{
				State.mError = bExternal ? "The configured graphics runtime cannot adopt external devices."
				                         : "The configured graphics runtime cannot create an owned device.";
				return false;
			}
			// Validate selection shape before shader compilation or native device creation.
			const size_t DeviceCount = Configuration.mAdapters.empty() ? 1 : Configuration.mAdapters.size();
			if (Configuration.mDefaultDeviceIndex >= DeviceCount)
			{
				State.mError = "The default device index is outside the configured adapter list.";
				return false;
			}
			if (bExternal && !Configuration.mAdapters.empty())
			{
				State.mError = "ExternalProvider uses the host-selected device; the adapter list must be empty.";
				return false;
			}
			for (const auto& Adapter : Configuration.mAdapters)
			{
				if (Adapter.mBackendName != Configuration.mBackendName || Adapter.mValue.empty())
				{
					State.mError = "Each adapter must have a non-empty identity from the configured backend.";
					return false;
				}
			}

			if (Configuration.mShaderCompilationMode != EArdaShaderCompilationMode::LoadOnly &&
			    Configuration.mShaderCacheDirectory.empty())
			{
				State.mError = "The shader cache directory must not be empty.";
				return false;
			}
			for (const auto& Feature : Configuration.mRequiredFeatures.GetEntries())
			{
				if (!Feature.IsValid())
				{
					State.mError = eastl::string("Invalid Arda feature requirement: ") + Feature.mName;
					return false;
				}
			}
			std::error_code Error;
			if (!Configuration.mShaderCacheDirectory.empty())
			{
				Configuration.mShaderCacheDirectory =
				    std::filesystem::absolute(Configuration.mShaderCacheDirectory, Error).lexically_normal();
				if (Error || Configuration.mShaderCacheDirectory.empty())
				{
					State.mError = "The shader cache directory could not be resolved to an absolute path.";
					return false;
				}
			}
			if (!Configuration.mPipelineCacheDirectory.empty())
			{
				Error.clear();
				Configuration.mPipelineCacheDirectory =
				    std::filesystem::absolute(Configuration.mPipelineCacheDirectory, Error).lexically_normal();
				if (Error || Configuration.mPipelineCacheDirectory.empty())
				{
					State.mError = "The pipeline cache directory could not be resolved to an absolute path.";
					return false;
				}
				Error.clear();
				const bool Exists = std::filesystem::exists(Configuration.mPipelineCacheDirectory, Error);
				if (Error || (Exists && !std::filesystem::is_directory(Configuration.mPipelineCacheDirectory, Error)) ||
				    Error)
				{
					State.mError = "The pipeline cache path cannot be inspected or is not a directory.";
					return false;
				}
			}
			if (bValidateRuntimeProvider && Configuration.mDeviceSource == EArdaDeviceSource::ExternalProvider)
			{
				if (!State.mExternalDeviceProvider)
				{
					State.mError =
					    "ExternalProvider device source requires a registered provider before startup shader compilation.";
					return false;
				}
				const char* ProviderBackendName = State.mExternalDeviceProvider->GetBackendName();
				if (!ProviderBackendName || !ProviderBackendName[0])
				{
					State.mError = "The external device provider must identify an exact registered backend module.";
					return false;
				}
				if (Configuration.mBackendName != ProviderBackendName)
				{
					State.mError = "The external device provider requires a different backend module.";
					return false;
				}
			}
			return true;
		}

		bool ConfigureLocked(FArdaBackendState& State, FArdaBackendConfiguration Configuration)
		{
			if (!State.mDevices.empty())
			{
				State.mError = "The backend cannot be reconfigured after initialization.";
				return false;
			}

			if (Configuration.mNativeInteropMode > EArdaNativeInteropMode::ContextSwitch)
			{
				State.mError = "Invalid native interop execution mode.";
				return false;
			}

			auto Runtime = ResolveGraphicsRuntime(RequestedRuntimeId(State, Configuration));
			if (!ResolveConfiguration(State, Configuration, Runtime.get(), false))
			{
				return false;
			}
			State.mConfiguration = eastl::move(Configuration);
			State.mError.clear();
			return true;
		}

		bool FreezeAndValidateShaderSources(FArdaBackendState& State)
		{
			const FArdaShaderDirectoryStatus DirectoryStatus = arda::ScanAndFreezeShaderSourceDirectoriesForBackend();
			if (!DirectoryStatus)
			{
				State.mError = eastl::string("Shader source directory registry failed: ") + DirectoryStatus.mMessage;
				return false;
			}
			const FArdaShaderRegistrationStatus RegistrationStatus = FArdaShaderTypeRegistration::CommitAll();
			if (!RegistrationStatus)
			{
				State.mError = eastl::string("Global shader registration failed: ") + RegistrationStatus.mMessage;
				return false;
			}
			return true;
		}

		bool EnsureStartupShaders(FArdaBackendState& State, const FArdaBackendConfiguration& Configuration)
		{
			if (Configuration.mShaderCompilationMode != EArdaShaderCompilationMode::Startup)
			{
				return true;
			}
			const FArdaShaderCompileResult Result = EnsureRegisteredShaderArtifacts(Configuration.mShaderCacheDirectory,
			    Configuration.mBackendName.c_str());
			if (Result)
			{
				return true;
			}
			State.mError = "Startup shader compilation failed";
			if (!Result.mDiagnostics.empty())
			{
				State.mError += ": ";
				State.mError += Result.mDiagnostics.front().mMessage;
			}
			return false;
		}

		EArdaInitializeResult CreateConfiguredDevices(FArdaBackendState& State,
		    const FArdaBackendConfiguration& Configuration,
		    IArdaGraphicsRuntimeExtension& Runtime,
		    IArdaWindowSurface* WindowSurface,
		    eastl::vector<FArdaOwnedBackendDevice>& Devices)
		{
			// Publish only after every requested device succeeds. Local ownership rolls back
			// earlier devices if a later adapter, feature requirement, or provider fails.
			const size_t DeviceCount = Configuration.mAdapters.empty() ? 1 : Configuration.mAdapters.size();
			const FArdaAdapterId Automatic;
			const IArdaExternalDeviceProvider* ExternalProvider =
			    Configuration.mDeviceSource == EArdaDeviceSource::ExternalProvider ? State.mExternalDeviceProvider
			                                                                       : nullptr;
			const auto LibraryLifetime =
			    GetArdaGraphicsRuntimeRegistry().RetainRuntimeLifetime(Configuration.mBackendName.c_str());
			Devices.reserve(DeviceCount);
			for (size_t Index = 0; Index < DeviceCount; ++Index)
			{
				const auto& Adapter = Configuration.mAdapters.empty() ? Automatic : Configuration.mAdapters[Index];
				auto Result = Runtime.CreateDevice(Configuration,
				    Adapter,
				    Index == Configuration.mDefaultDeviceIndex ? WindowSurface : nullptr,
				    ExternalProvider);
				if (!Result)
				{
					State.mError = Result.mError.empty() ? "The selected graphics runtime failed to create a device."
					                                     : eastl::move(Result.mError);
					return Result.mResult == EArdaInitializeResult::Success ? EArdaInitializeResult::Failure
					                                                        : Result.mResult;
				}

				// Enforce explicit selection even for custom providers: silently choosing a
				// different GPU would violate the caller's memory and feature assumptions.
				if (Result.mAdapter.mId.mBackendName != Configuration.mBackendName ||
				    Result.mAdapter.mId.mValue.empty() ||
				    (!Adapter.mValue.empty() && !(Result.mAdapter.mId == Adapter)))
				{
					State.mError = "The graphics runtime did not return the requested adapter identity.";
					return EArdaInitializeResult::Failure;
				}
				FArdaOwnedBackendDevice Device;
				Device.mLibraryLifetime = LibraryLifetime;
				Device.mContext = eastl::move(Result.mContext);
				Device.mPublic.mAdapter = eastl::move(Result.mAdapter);
				eastl::string ShaderBinaryFormat;
				const auto& RuntimeDesc = Runtime.GetDesc();
				switch (RuntimeDesc.mShaderBinaryFormat)
				{
				case EArdaShaderBinaryFormat::Dxil:
					ShaderBinaryFormat = "dxil";
					break;
				case EArdaShaderBinaryFormat::Spirv:
					ShaderBinaryFormat = "spirv";
					break;
				case EArdaShaderBinaryFormat::BackendDefined:
				default:
					ShaderBinaryFormat = RuntimeDesc.mRuntimeId;
					break;
				}
				Device.mPublic.mDevice = CreateArdaRHIDevice(eastl::move(Result.mDevice),
				    Configuration.mBackendName,
				    eastl::move(ShaderBinaryFormat),
				    LibraryLifetime);
				if (!Device.mPublic.mDevice)
				{
					State.mError = "The graphics runtime returned an invalid RHI device.";
					return EArdaInitializeResult::Failure;
				}
				NotifyArdaRHIDeviceInitialized(Device.mPublic.mDevice);
				Device.mPublic.mFeatures = Device.mPublic.mDevice->GetFeatures();
				if (auto Report = Configuration.EvaluateDevice(*Device.mPublic.mFeatures); !Report.IsSupported())
				{
					State.mError = Report.ToStatus().mMessage;
					return EArdaInitializeResult::Unavailable;
				}
				Devices.push_back(eastl::move(Device));
			}
			return EArdaInitializeResult::Success;
		}

		struct FArdaShaderDirectoryUse
		{
			bool mbInitialized = false;

			~FArdaShaderDirectoryUse()
			{
				CompleteShaderDirectoryRegistryUse(mbInitialized);
			}
		};

		EArdaInitializeResult InitializeLocked(FArdaBackendState& State,
		    IArdaWindowSurface* Surface,
		    uint32_t Width,
		    uint32_t Height,
		    eastl::unique_ptr<IArdaSwapChain>* OutSwapChain)
		try
		{
			auto Configuration = State.mConfiguration;
			auto Runtime = ResolveGraphicsRuntime(RequestedRuntimeId(State, Configuration));
			if (!ResolveConfiguration(State, Configuration, Runtime.get(), true))
			{
				return EArdaInitializeResult::Failure;
			}
			State.mConfiguration = Configuration;
			if (!Configuration.mMessageCallback)
			{
				Configuration.mMessageCallback = &State.mDefaultMessageCallback;
			}
			const auto DirectoryStatus = BeginShaderDirectoryRegistryUse();
			if (!DirectoryStatus)
			{
				State.mError =
				    eastl::string("Shader source directory registry is unavailable: ") + DirectoryStatus.mMessage;
				return EArdaInitializeResult::Failure;
			}
			FArdaShaderDirectoryUse DirectoryUse;
			if (!FreezeAndValidateShaderSources(State) || !EnsureStartupShaders(State, Configuration))
			{
				return EArdaInitializeResult::Failure;
			}
			eastl::vector<FArdaOwnedBackendDevice> Devices;
			auto Result = CreateConfiguredDevices(State, Configuration, *Runtime, Surface, Devices);
			if (Result != EArdaInitializeResult::Success)
			{
				return Result;
			}
			if (OutSwapChain)
			{
				auto& Device = Devices[Configuration.mDefaultDeviceIndex];
				auto SwapChain = Device.mContext->CreateSwapChain(Width, Height, Device.mPublic.mDevice);
				if (!SwapChain)
				{
					State.mError = eastl::move(SwapChain.mError);
					return EArdaInitializeResult::Failure;
				}
				*OutSwapChain = eastl::move(SwapChain.mSwapChain);
			}
			{
				std::lock_guard<std::mutex> Lock(State.mRegistryMutex);
				State.mDevices.swap(Devices);
				State.mActiveRuntime = eastl::move(Runtime);
			}
			State.mError.clear();
			DirectoryUse.mbInitialized = true;
			return EArdaInitializeResult::Success;
		}
		catch (const std::exception& Error)
		{
			State.mError = Error.what();
			return EArdaInitializeResult::Failure;
		}
		catch (...)
		{
			State.mError = "Backend initialization threw an exception.";
			return EArdaInitializeResult::Failure;
		}

	}

	bool ConfigureBackend(const FArdaBackendConfiguration& Configuration)
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		return ConfigureLocked(State, Configuration);
	}

	bool ConfigureBackend(const char* BackendName)
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		if (!BackendName || !*BackendName)
		{
			State.mError = "Backend module name must be non-empty.";
			return false;
		}
		auto Configuration = State.mConfiguration;
		Configuration.mBackendName = BackendName;
		return ConfigureLocked(State, eastl::move(Configuration));
	}

	const FArdaBackendConfiguration& GetBackendConfiguration() noexcept
	{
		return BackendState().mConfiguration;
	}

	bool InitializeBackend()
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		State.mInitializeResult =
		    State.mDevices.empty() ? InitializeLocked(State, nullptr, 0, 0, nullptr) : EArdaInitializeResult::Success;
		return State.mInitializeResult == EArdaInitializeResult::Success;
	}

	EArdaInitializeResult GetBackendInitializeResult() noexcept
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		return State.mInitializeResult;
	}

	EArdaInitializeResult InitializeBackendForPresentation(IArdaWindowSurface& WindowSurface,
	    uint32_t Width,
	    uint32_t Height,
	    eastl::unique_ptr<IArdaSwapChain>& OutSwapChain)
	{
		// On success the previous caller-owned chain retires after releasing the lifecycle lock.
		eastl::unique_ptr<IArdaSwapChain> SwapChain;
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		if (!State.mDevices.empty() || !Width || !Height)
		{
			State.mError = !State.mDevices.empty() ? "The backend is already initialized."
			                                       : "Presentation dimensions must be non-zero.";
			return EArdaInitializeResult::Failure;
		}
		const auto Result = InitializeLocked(State, &WindowSurface, Width, Height, &SwapChain);
		if (Result == EArdaInitializeResult::Success)
		{
			SwapChain.swap(OutSwapChain);
		}
		return Result;
	}

	void ShutdownBackend() noexcept
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		for (auto& Device : State.mDevices)
		{
			Device.mPublic.mDevice->FlushAndDisablePipelineCachePersistence();
		}
		eastl::vector<FArdaOwnedBackendDevice> Devices;
		eastl::shared_ptr<IArdaGraphicsRuntimeExtension> ActiveRuntime;
		{
			std::lock_guard<std::mutex> RegistryLock(State.mRegistryMutex);
			Devices.swap(State.mDevices);
			ActiveRuntime.swap(State.mActiveRuntime);
		}
		// Retire devices before dropping the active graphics runtime reference.
		Devices.clear();
		ActiveRuntime.reset();
		ReleaseShaderDirectoryRegistryAfterShutdown();
	}

	bool IsBackendInitialized() noexcept
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mRegistryMutex);
		return !State.mDevices.empty();
	}

	FArdaRHIDeviceRef GetDevice() noexcept
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mRegistryMutex);
		return State.mDevices.empty() ? FArdaRHIDeviceRef{}
		                              : State.mDevices[State.mConfiguration.mDefaultDeviceIndex].mPublic.mDevice;
	}

	FArdaRHIDeviceRef GetDevice(uint32_t DeviceIndex) noexcept
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mRegistryMutex);
		return DeviceIndex < State.mDevices.size() ? State.mDevices[DeviceIndex].mPublic.mDevice : FArdaRHIDeviceRef{};
	}

	FArdaBackendFeatureListRef GetBackendFeatures() noexcept
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mRegistryMutex);
		return State.mDevices.empty() ? nullptr
		                              : State.mDevices[State.mConfiguration.mDefaultDeviceIndex].mPublic.mFeatures;
	}

	FArdaBackendFeatureListRef GetBackendFeatures(uint32_t DeviceIndex) noexcept
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mRegistryMutex);
		return DeviceIndex < State.mDevices.size() ? State.mDevices[DeviceIndex].mPublic.mFeatures : nullptr;
	}

	eastl::vector<FArdaBackendDeviceReg> GetDevices()
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mRegistryMutex);
		eastl::vector<FArdaBackendDeviceReg> Devices;
		Devices.reserve(State.mDevices.size());
		for (const auto& Device : State.mDevices)
		{
			Devices.push_back(Device.mPublic);
		}
		return Devices;
	}

	bool SetDefaultDevice(uint32_t DeviceIndex)
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> LifecycleLock(State.mLifecycleMutex);
		std::lock_guard<std::mutex> Lock(State.mRegistryMutex);
		if (DeviceIndex >= State.mDevices.size())
		{
			State.mError = "The default device index must name an initialized device.";
			return false;
		}
		State.mConfiguration.mDefaultDeviceIndex = DeviceIndex;
		State.mError.clear();
		return true;
	}

	TArdaRHIResult<eastl::vector<FArdaAdapterInfo>> EnumerateAdapters(const char* BackendName)
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		const char* Name = BackendName ? BackendName : State.mConfiguration.mBackendName.c_str();
		auto Runtime = ResolveGraphicsRuntime(*Name ? Name : nullptr);
		if (!Runtime)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			        "The requested graphics runtime extension is not registered.")};
		}
		return Runtime->EnumerateAdapters();
	}

	eastl::string GetBackendError()
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		return State.mError;
	}

	const char* GetBackendModuleName() noexcept
	{
		return "ArdaBackend";
	}

	bool ResolveShaderTarget(const char* BackendName, FArdaShaderTarget& OutTarget) noexcept
	{
		OutTarget = {};
		FArdaGraphicsRuntimeDesc Desc;
		return GetArdaGraphicsRuntimeRegistry().FindRuntimeDesc(BackendName, Desc) && CopyShaderTarget(Desc, OutTarget);
	}

	bool ResolveDefaultShaderTarget(FArdaShaderTarget& OutTarget) noexcept
	{
		OutTarget = {};
		FArdaGraphicsRuntimeDesc Desc;
		return GetArdaGraphicsRuntimeRegistry().FindDefaultRuntimeDesc(Desc) && CopyShaderTarget(Desc, OutTarget);
	}

	eastl::shared_ptr<IArdaGraphicsRuntimeExtension> GetActiveGraphicsRuntime() noexcept
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mRegistryMutex);
		return State.mActiveRuntime;
	}

	FArdaResourceProviderRegistry& GetResourceProviderRegistry()
	{
		return BackendState().mResourceProviders;
	}

	bool RegisterExternalDeviceProvider(IArdaExternalDeviceProvider& Provider)
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		if (!State.mDevices.empty())
		{
			State.mError = "External device provider registration cannot change while initialized.";
			return false;
		}
		if (State.mExternalDeviceProvider && State.mExternalDeviceProvider != &Provider)
		{
			State.mError = "A different external device provider is already registered.";
			return false;
		}
		State.mExternalDeviceProvider = &Provider;
		State.mError.clear();
		return true;
	}

	bool UnregisterExternalDeviceProvider(IArdaExternalDeviceProvider& Provider)
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		if (!State.mDevices.empty())
		{
			State.mError = "External device provider registration cannot change while initialized.";
			return false;
		}
		if (State.mExternalDeviceProvider && State.mExternalDeviceProvider != &Provider)
		{
			State.mError = "The specified external device provider is not registered.";
			return false;
		}
		State.mExternalDeviceProvider = nullptr;
		State.mError.clear();
		return true;
	}

	const IArdaExternalDeviceProvider* GetExternalDeviceProvider() noexcept
	{
		auto& State = BackendState();
		std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
		return State.mExternalDeviceProvider;
	}

	namespace
	{
		const char* UpdateResourceProvider(FArdaResourceProviderRegistry& Registry,
		    IArdaExternalResourceProvider& Provider,
		    bool bRegister)
		{
			const char* Name = Provider.GetName();
			if (!Name || !*Name)
			{
				return "External resource provider name must be non-empty.";
			}
			std::lock_guard<std::mutex> Lock(Registry.mMutex);
			for (auto It = Registry.mEntries.begin(); It != Registry.mEntries.end(); ++It)
			{
				if (It->mName != Name)
				{
					continue;
				}
				if (It->mProvider != &Provider)
				{
					return bRegister ? "An external resource provider with that name is already registered."
					                 : "The named external resource provider is a different object.";
				}
				if (!bRegister)
				{
					Registry.mEntries.erase(It);
				}
				return nullptr;
			}
			if (bRegister)
			{
				Registry.mEntries.push_back({Name, &Provider});
			}
			return nullptr;
		}

		bool UpdateExternalResourceProvider(IArdaExternalResourceProvider& Provider, bool bRegister)
		{
			auto& State = BackendState();
			const char* Error = UpdateResourceProvider(State.mResourceProviders, Provider, bRegister);
			// A host resolver may query the backend. Release its registry lock before taking the lifecycle lock.
			std::lock_guard<std::mutex> Lock(State.mLifecycleMutex);
			State.mError = Error ? Error : "";
			return Error == nullptr;
		}
	}

	bool RegisterExternalResourceProvider(IArdaExternalResourceProvider& Provider)
	{
		return UpdateExternalResourceProvider(Provider, true);
	}

	bool UnregisterExternalResourceProvider(IArdaExternalResourceProvider& Provider)
	{
		return UpdateExternalResourceProvider(Provider, false);
	}

	const IArdaExternalResourceProvider* GetExternalResourceProvider(const char* Name) noexcept
	{
		if (!Name || !Name[0])
		{
			return nullptr;
		}
		auto& Registry = GetResourceProviderRegistry();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		for (const auto& Entry : Registry.mEntries)
		{
			if (Entry.mName == Name)
			{
				return Entry.mProvider;
			}
		}
		return nullptr;
	}

}

#include "RHI/Interop/ArdaHostInteropService.h"

#include <EASTL/string.h>
#include <EASTL/unordered_map.h>
#include <mutex>

namespace arda
{
	namespace
	{
		struct FArdaHostInteropServiceRegistry
		{
			std::mutex mMutex;
			eastl::unordered_map<eastl::string, const void*> mServices;
		};

		FArdaHostInteropServiceRegistry& GetHostInteropServiceRegistry()
		{
			static auto* Instance = new FArdaHostInteropServiceRegistry();
			return *Instance;
		}
	}

	FArdaRHIStatus RegisterArdaHostInteropService(const char* ServiceId, const void* ServiceTable)
	{
		if (!ServiceId || !*ServiceId || !ServiceTable)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Host interop service registration requires a nonempty ID and non-null service table.");
		}
		auto& Registry = GetHostInteropServiceRegistry();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		const eastl::string Key(ServiceId);
		const auto Existing = Registry.mServices.find(Key);
		if (Existing != Registry.mServices.end())
		{
			if (Existing->second == ServiceTable)
			{
				return {};
			}
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "A different host interop service table is already registered for this ID.");
		}
		Registry.mServices.emplace(Key, ServiceTable);
		return {};
	}

	FArdaRHIStatus UnregisterArdaHostInteropService(const char* ServiceId, const void* ServiceTable)
	{
		if (!ServiceId || !*ServiceId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Host interop service unregistration requires a nonempty ID.");
		}
		auto& Registry = GetHostInteropServiceRegistry();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		const auto Existing = Registry.mServices.find(eastl::string(ServiceId));
		if (Existing == Registry.mServices.end())
		{
			return {};
		}
		if (ServiceTable && Existing->second != ServiceTable)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Host interop service table does not match the registered instance.");
		}
		Registry.mServices.erase(Existing);
		return {};
	}

	const void* FindArdaHostInteropService(const char* ServiceId) noexcept
	{
		if (!ServiceId || !*ServiceId)
		{
			return nullptr;
		}
		auto& Registry = GetHostInteropServiceRegistry();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		const auto Existing = Registry.mServices.find(eastl::string(ServiceId));
		return Existing == Registry.mServices.end() ? nullptr : Existing->second;
	}
}

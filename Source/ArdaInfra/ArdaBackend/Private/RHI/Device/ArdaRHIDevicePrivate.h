#pragma once

#include "RHI/Extensions/ArdaGraphicsRuntimeDevice.h"

#include <EASTL/string.h>
#include <EASTL/vector.h>
#include <mutex>

namespace arda
{
	class IArdaExternalResourceProvider;

	struct FArdaResourceProviderEntry
	{
		eastl::string mName;
		IArdaExternalResourceProvider* mProvider = nullptr;
	};

	struct FArdaResourceProviderRegistry
	{
		std::mutex mMutex;
		eastl::vector<FArdaResourceProviderEntry> mEntries;
	};

	FArdaResourceProviderRegistry& GetResourceProviderRegistry();

	/** Constructs ArdaBackend's RHI facade around one Graphics Runtime Extension device. */
	[[nodiscard]] FArdaRHIDeviceRef CreateArdaRHIDevice(eastl::shared_ptr<IArdaGraphicsRuntimeDevice> Device,
	    eastl::string BackendName = {},
	    eastl::string ShaderBinaryFormat = {},
	    eastl::shared_ptr<const void> LibraryLifetime = {});
}

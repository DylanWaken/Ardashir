/** @file ArdaHostInteropService.h
 * Process-wide registry for versioned C-ABI host interop service tables.
 * Allows dynamically loaded runtime extensions (such as CUDA, ROCm, or CoreML)
 * to query low-level graphics-backend interop entry points without static linkage.
 */
#pragma once

#include "RHI/Config/ArdaRHIStatus.h"

namespace arda
{
	/**
	 * Registers a versioned, process-lifetime C-ABI interop service table under ServiceId.
	 * Re-registering the exact same pointer for ServiceId is idempotent.
	 * @param ServiceId Stable nonempty service identifier (for example "arda.interop.cuda.v1").
	 * @param ServiceTable Non-null pointer to an immutable C-ABI function table.
	 * @return Success or InvalidArgument on null arguments or a conflicting table.
	 */
	[[nodiscard]] FArdaRHIStatus RegisterArdaHostInteropService(const char* ServiceId, const void* ServiceTable);

	/**
	 * Unregisters a previously registered host interop service table.
	 * @param ServiceId Stable service identifier.
	 * @param ServiceTable Exact pointer originally passed to RegisterArdaHostInteropService.
	 * @return Success when absent or removed; InvalidArgument on mismatch.
	 */
	[[nodiscard]] FArdaRHIStatus UnregisterArdaHostInteropService(const char* ServiceId, const void* ServiceTable);

	/**
	 * Looks up a registered host interop service table by ID.
	 * @param ServiceId Stable service identifier.
	 * @return Borrowed pointer to the service table, or nullptr if unavailable.
	 */
	[[nodiscard]] const void* FindArdaHostInteropService(const char* ServiceId) noexcept;
}

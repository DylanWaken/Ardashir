/** @file ArdaRHINativeResourceTypes.h
 * Declares NativeResourceTypes definitions for the RHI interop module.
 */

#pragma once

#include <cstdint>

namespace arda
{
	// ================================
	// Native resource ownership
	// ================================

	/** Controls whether an imported native resource remains caller-owned. */
	enum class EArdaRHINativeOwnership : uint8_t
	{
		Borrowed,
		Transferred
	};
}

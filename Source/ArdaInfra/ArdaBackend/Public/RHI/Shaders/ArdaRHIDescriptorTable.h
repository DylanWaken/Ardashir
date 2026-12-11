/** @file ArdaRHIDescriptorTable.h
 * Declares DescriptorTable definitions for the RHI shaders module.
 */

#pragma once

#include "RHI/Shaders/ArdaRHIBindingSet.h"

#include <cstdint>

namespace arda
{
	// ================================
	// Descriptor tables
	// ================================

	/**
     * Mutable bounded descriptor table. Each native table version retains its
     * written resources through all command-list uses of that version.
     */
	class IArdaRHIDescriptorTable : public virtual IArdaRHIBindingSet
	{
	public:
		[[nodiscard]] virtual uint32_t GetCapacity() const noexcept = 0;

		[[nodiscard]] virtual uint32_t GetFirstDescriptorIndexInHeap() const noexcept = 0;
	};
}

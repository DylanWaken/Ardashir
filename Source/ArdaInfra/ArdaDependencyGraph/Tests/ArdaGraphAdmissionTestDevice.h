#pragma once

#include "ArdaTestFakes.h"
#include "../../ArdaBackend/Private/RHI/Device/ArdaRHIDevicePrivate.h"

namespace arda::requirements_tests
{
	/** Admission uses a real facade and capability snapshots; every native operation is counted and rejected. */
	class FArdaAdmissionProvider final : public FArdaStubProviderDevice
	{
	public:
		uint32_t mWaits = 0, mBufferQueries = 0;

		static FArdaRHIStatus Unexpected()
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Admission must not perform native GPU work.");
		}

		FArdaRHIStatus OnUnhandledCall() override
		{
			++mNativeAttempts;
			return Unexpected();
		}

		TArdaRHIResult<FArdaRHIMemoryRequirements> QueryBufferMemoryRequirements(
		    const FArdaRHIBufferDesc& Desc) override
		{
			++mBufferQueries;
			return {{Desc.mByteSize, 1, 1}, {}};
		}

		FArdaRHIStatus WaitForIdle() override
		{
			++mWaits;
			return {};
		}

		FArdaRHIStatus WaitForSubmission(uint64_t) override
		{
			++mWaits;
			return Unexpected();
		}
	};
}

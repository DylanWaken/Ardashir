/** @file ArdaRHIStatus.h
 * Declares Status definitions for the RHI config module.
 */

#pragma once

#include <EASTL/string.h>
#include <cstdint>

namespace arda
{
	// ================================
	// Result codes and status
	// ================================

	/** Enumerates result values. */
	enum class EArdaRHIResult : uint8_t
	{
		Success,
		InvalidArgument,
		Unsupported,
		BackendFailure,
		InvalidState,
		WrongDevice
	};

	/** Describes status. */
	struct FArdaRHIStatus
	{
		/** Stores the code. */
		EArdaRHIResult mCode = EArdaRHIResult::Success;
		/** Stores the message. */
		eastl::string mMessage;

		[[nodiscard]] bool IsSuccess() const noexcept
		{
			return mCode == EArdaRHIResult::Success;
		}

		/**
         * Converts the status to a success flag.
         * @return True when the reference or result is valid; otherwise false.
         */
		[[nodiscard]] explicit operator bool() const noexcept
		{
			return IsSuccess();
		}

		static FArdaRHIStatus Success()
		{
			return {};
		}

		static FArdaRHIStatus Error(EArdaRHIResult Code, const char* Message)
		{
			return {Code, Message ? Message : ""};
		}

		/** Marks an RHI operation as explicitly unimplemented by a runtime extension. */
		[[nodiscard]] static FArdaRHIStatus Unimplemented(const char* OperationName = nullptr)
		{
			if (OperationName && *OperationName)
			{
				eastl::string Message = OperationName;
				Message += " is unimplemented by this runtime extension.";
				return {EArdaRHIResult::Unsupported, eastl::move(Message)};
			}
			return {EArdaRHIResult::Unsupported, "Operation is unimplemented by this runtime extension."};
		}
	};

	// ================================
	// Results with a return value
	// ================================

	/** Describes result. */
	template <typename T>
	struct TArdaRHIResult
	{
		/** Stores the value. */
		T mValue{};
		/** Stores the status. */
		FArdaRHIStatus mStatus;

		/**
         * Converts the result to a success flag.
         * @return True when the reference or result is valid; otherwise false.
         */
		[[nodiscard]] explicit operator bool() const noexcept
		{
			return mStatus.IsSuccess();
		}
	};

	/** Helper returning an unimplemented TArdaRHIResult<T> for optional RHI extension operations. */
	template <typename T>
	[[nodiscard]] inline TArdaRHIResult<T> MakeArdaRHIUnimplemented(const char* OperationName = nullptr)
	{
		return {{}, FArdaRHIStatus::Unimplemented(OperationName)};
	}
}

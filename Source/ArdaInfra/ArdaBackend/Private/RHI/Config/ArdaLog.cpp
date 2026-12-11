#include "RHI/Config/ArdaBackendCorePch.h"
#include "RHI/Config/ArdaDefaultMessageCallback.h"
#include "RHI/Config/ArdaLog.h"
#include "RHI/Config/ArdaStringFormat.h"
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace arda
{
	namespace
	{
		void DefaultLogOutput(const FArdaLogRecord& Record, void*) noexcept
		{
			std::fprintf(stderr,
			    "[%s][%s] %s\n",
			    Record.mCategory ? Record.mCategory : "",
			    ToString(Record.mVerbosity),
			    Record.mMessage ? Record.mMessage : "");
		}

		struct FArdaLogContext
		{
			std::mutex mMutex;
			FArdaLogOutput mOutput = &DefaultLogOutput;
			void* mUserData = nullptr;
		};

		FArdaLogContext& GetLogState()
		{
			static FArdaLogContext State;
			return State;
		}

		void DispatchLogRecord(const FArdaLogRecord& Record) noexcept
		{
			FArdaLogOutput output = nullptr;
			void* userData = nullptr;
			{
				auto& state = GetLogState();
				std::lock_guard<std::mutex> lock(state.mMutex);
				output = state.mOutput;
				userData = state.mUserData;
			}

			output(Record, userData);
		}

	}

	FArdaLogCategory::FArdaLogCategory(const char* name, EArdaLogVerbosity minimumVerbosity) noexcept
	    : mName(name ? name : ""),
	      mMinimumVerbosity(minimumVerbosity)
	{
	}

	const char* FArdaLogCategory::GetName() const noexcept
	{
		return mName;
	}

	void FArdaLogCategory::SetMinimumVerbosity(EArdaLogVerbosity verbosity) noexcept
	{
		mMinimumVerbosity.store(verbosity, eastl::memory_order_relaxed);
	}

	EArdaLogVerbosity FArdaLogCategory::GetMinimumVerbosity() const noexcept
	{
		return mMinimumVerbosity.load(eastl::memory_order_relaxed);
	}

	bool FArdaLogCategory::IsEnabled(EArdaLogVerbosity verbosity) const noexcept
	{
		const auto minimumVerbosity = GetMinimumVerbosity();
		return verbosity != EArdaLogVerbosity::Off && minimumVerbosity != EArdaLogVerbosity::Off &&
		    static_cast<std::uint8_t>(verbosity) >= static_cast<std::uint8_t>(minimumVerbosity);
	}

	void SetLogOutput(FArdaLogOutput output, void* userData) noexcept
	{
		auto& state = GetLogState();
		std::lock_guard<std::mutex> lock(state.mMutex);
		state.mOutput = output ? output : &DefaultLogOutput;
		state.mUserData = output ? userData : nullptr;
	}

	void ResetLogOutput() noexcept
	{
		SetLogOutput(nullptr);
	}

	const char* ToString(EArdaLogVerbosity verbosity) noexcept
	{
		switch (verbosity)
		{
		case EArdaLogVerbosity::VeryVerbose:
			return "VeryVerbose";
		case EArdaLogVerbosity::Verbose:
			return "Verbose";
		case EArdaLogVerbosity::Log:
			return "Log";
		case EArdaLogVerbosity::Display:
			return "Display";
		case EArdaLogVerbosity::Warning:
			return "Warning";
		case EArdaLogVerbosity::Error:
			return "Error";
		case EArdaLogVerbosity::Fatal:
			return "Fatal";
		case EArdaLogVerbosity::Off:
			return "Off";
		}
		return "Unknown";
	}

	void Logf(const FArdaLogCategory& category,
	    EArdaLogVerbosity verbosity,
	    const char* file,
	    std::uint32_t line,
	    const char* function,
	    const char* format,
	    ...) noexcept
	{
		if (!category.IsEnabled(verbosity))
		{
			return;
		}

		std::va_list arguments;
		va_start(arguments, format);
		const eastl::string message = FormatArdaMessage(format, arguments, "Log message formatting failed.");
		va_end(arguments);

		const FArdaLogRecord record{category.GetName(),
		    verbosity,
		    message.c_str(),
		    file ? file : "",
		    line,
		    function ? function : ""};
		DispatchLogRecord(record);
	}

	ARDA_DEFINE_LOG_CATEGORY_NAMED(LogArdaBackend, "ArdaBackend", Log);

	void FArdaDefaultMessageCallback::Message(EArdaDiagnosticSeverity severity, const char* messageText)
	{
		const auto Verbosity = severity == EArdaDiagnosticSeverity::Warning ? EArdaLogVerbosity::Warning
		    : severity == EArdaDiagnosticSeverity::Error                    ? EArdaLogVerbosity::Error
		    : severity == EArdaDiagnosticSeverity::Fatal                    ? EArdaLogVerbosity::Fatal
		                                                                    : EArdaLogVerbosity::Log;
		Logf(LogArdaBackend,
		    Verbosity,
		    __FILE__,
		    static_cast<std::uint32_t>(__LINE__),
		    __func__,
		    "%s",
		    messageText ? messageText : "");
	}
}

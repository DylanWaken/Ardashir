#pragma once

#include "ArdaTrace.h"

namespace arda
{
	/** RAII CPU profiler scope that streams begin/end events into Unreal UTrace EventBatchV3. */
	class FArdaScopeTimer final
	{
	public:
		/** Begins a timed CPU scope if capture and the CPU channel are active. */
		explicit FArdaScopeTimer(const FArdaTraceName& Name) noexcept
		    : mbRecording(
		          IsTraceCaptureActive() && (GetTraceChannels() & EArdaTraceChannel::Cpu) != EArdaTraceChannel::None)
		{
			if (mbRecording)
			{
				BeginTraceScope(Name.GetId());
			}
		}

		/** Ends the timed CPU scope on the calling thread. */
		~FArdaScopeTimer() noexcept
		{
			if (mbRecording)
			{
				EndTraceScope();
			}
		}

		FArdaScopeTimer(const FArdaScopeTimer&) = delete;
		FArdaScopeTimer& operator=(const FArdaScopeTimer&) = delete;
		FArdaScopeTimer(FArdaScopeTimer&&) = delete;
		FArdaScopeTimer& operator=(FArdaScopeTimer&&) = delete;

	private:
		bool mbRecording;
	};
}

#if ARDASHIR_ENABLE_TRACE
/** Times the enclosing scope using its function name. */
#define ARDA_SCOPE_TIMER()                                                                                             \
	::arda::FArdaScopeTimer ARDA_PRIVATE_JOIN_TRACE_NAMES(ArdaScopeTimer, __LINE__)(                                   \
	    [](const char* FunctionName) -> const ::arda::FArdaTraceName&                                                  \
	    {                                                                                                              \
		    static const ::arda::FArdaTraceName Name(FunctionName);                                                    \
		    return Name;                                                                                               \
	    }(__func__))

/** Times the enclosing scope using a stable string label. */
#define ARDA_NAMED_SCOPE_TIMER(ScopeName)                                                                              \
	::arda::FArdaScopeTimer ARDA_PRIVATE_JOIN_TRACE_NAMES(ArdaScopeTimer, __LINE__)(                                   \
	    [](const char* Label) -> const ::arda::FArdaTraceName&                                                         \
	    {                                                                                                              \
		    static const ::arda::FArdaTraceName TraceName(Label);                                                      \
		    return TraceName;                                                                                          \
	    }(ScopeName))
#else
#define ARDA_SCOPE_TIMER() ((void)0)
#define ARDA_NAMED_SCOPE_TIMER(Name) ((void)0)
#endif

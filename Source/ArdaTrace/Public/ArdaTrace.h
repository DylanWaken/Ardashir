#pragma once

#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <cstdint>
#include <filesystem>

namespace arda
{
	/** Bitmask of Unreal UTrace-compatible capture channels. */
	enum class EArdaTraceChannel : std::uint32_t
	{
		None = 0u,
		Cpu = 1u << 0,
		Counters = 1u << 1,
		Bookmarks = 1u << 2,
		Frame = 1u << 3,
		All = Cpu | Counters | Bookmarks | Frame
	};

	[[nodiscard]] constexpr EArdaTraceChannel operator|(EArdaTraceChannel Left, EArdaTraceChannel Right) noexcept
	{
		return static_cast<EArdaTraceChannel>(static_cast<std::uint32_t>(Left) | static_cast<std::uint32_t>(Right));
	}

	[[nodiscard]] constexpr EArdaTraceChannel operator&(EArdaTraceChannel Left, EArdaTraceChannel Right) noexcept
	{
		return static_cast<EArdaTraceChannel>(static_cast<std::uint32_t>(Left) & static_cast<std::uint32_t>(Right));
	}

	/** Frame lane matching Unreal Insights Misc::BeginFrame / EndFrame. */
	enum class EArdaTraceFrameType : std::uint8_t
	{
		Game = 0,
		Rendering = 1
	};

	/** Registers a stable trace label once and reuses its numeric identifier. */
	class FArdaTraceName final
	{
	public:
		/** Registers a null-terminated label valid for process lifetime. */
		explicit FArdaTraceName(const char* Name);

		/** Returns the process-wide identifier assigned to the label. */
		[[nodiscard]] std::uint32_t GetId() const noexcept;

	private:
		std::uint32_t mId;
	};

	/** Pluggable sink receiving trace scopes, counters, bookmarks, and frame markers. */
	class IArdaTraceSink
	{
	public:
		virtual ~IArdaTraceSink() = default;

		/** Stable identifier used for registration and unregistration. */
		[[nodiscard]] virtual const char* GetSinkId() const noexcept = 0;

		virtual void OnThreadName(std::uint32_t ThreadId, const char* ThreadName)
		{
			(void)ThreadId;
			(void)ThreadName;
		}

		virtual void OnBeginScope(std::uint32_t ThreadId,
		    std::uint32_t NameId,
		    const char* Name,
		    std::uint64_t TimestampNs)
		{
			(void)ThreadId;
			(void)NameId;
			(void)Name;
			(void)TimestampNs;
		}

		virtual void OnEndScope(std::uint32_t ThreadId, std::uint64_t TimestampNs)
		{
			(void)ThreadId;
			(void)TimestampNs;
		}

		virtual void OnCounter(std::uint32_t ThreadId,
		    std::uint32_t NameId,
		    const char* Name,
		    double Value,
		    std::uint64_t TimestampNs)
		{
			(void)ThreadId;
			(void)NameId;
			(void)Name;
			(void)Value;
			(void)TimestampNs;
		}

		virtual void OnMarker(std::uint32_t ThreadId, std::uint32_t NameId, const char* Name, std::uint64_t TimestampNs)
		{
			(void)ThreadId;
			(void)NameId;
			(void)Name;
			(void)TimestampNs;
		}

		virtual void OnFrameBegin(std::uint32_t ThreadId, EArdaTraceFrameType FrameType, std::uint64_t TimestampNs)
		{
			(void)ThreadId;
			(void)FrameType;
			(void)TimestampNs;
		}

		virtual void OnFrameEnd(std::uint32_t ThreadId, EArdaTraceFrameType FrameType, std::uint64_t TimestampNs)
		{
			(void)ThreadId;
			(void)FrameType;
			(void)TimestampNs;
		}
	};

	/** Registers a pluggable trace sink; replaces any existing sink with the same identifier. */
	[[nodiscard]] bool RegisterTraceSink(eastl::shared_ptr<IArdaTraceSink> Sink);

	/** Unregisters a previously registered trace sink by identifier. */
	bool UnregisterTraceSink(const char* SinkId);

	/** Starts writing an Unreal Insights-compatible .utrace file (Transport 4, Protocol 7). */
	[[nodiscard]] bool StartTraceCapture(const std::filesystem::path& FilePath,
	    EArdaTraceChannel Channels = EArdaTraceChannel::All);

	/** Flushes all thread buffers, emits a transport sync packet, and closes the .utrace capture. */
	[[nodiscard]] bool StopTraceCapture();

	/** Returns whether a trace capture is currently active. */
	[[nodiscard]] bool IsTraceCaptureActive() noexcept;

	/** Returns whether a file capture is active or at least one trace sink is registered. */
	[[nodiscard]] bool IsTraceActive() noexcept;

	/** Enables or disables trace channels at runtime. */
	void SetTraceChannels(EArdaTraceChannel Channels) noexcept;

	/** Returns the currently enabled trace channels. */
	[[nodiscard]] EArdaTraceChannel GetTraceChannels() noexcept;

	/** Returns the most recent trace recorder error. */
	[[nodiscard]] eastl::string GetTraceError();

	/** Assigns a display name ($Trace::ThreadInfo) to the calling thread. */
	void SetCurrentTraceThreadName(const char* ThreadName);

	/** Begins a CPU profiler scope (CpuProfiler::EventBatchV3) on the calling thread. */
	void BeginTraceScope(std::uint32_t NameId) noexcept;

	/** Ends the innermost CPU profiler scope on the calling thread. */
	void EndTraceScope() noexcept;

	/** Records a floating-point counter sample (Counters::SetValueFloat). */
	void RecordTraceCounter(const FArdaTraceName& Name, double Value) noexcept;

	/** Records an instantaneous bookmark (Misc::Bookmark). */
	void RecordTraceMarker(const FArdaTraceName& Name) noexcept;

	/** Records a frame start (Misc::BeginFrame). */
	void RecordTraceFrameBegin(EArdaTraceFrameType FrameType = EArdaTraceFrameType::Game) noexcept;

	/** Records a frame end (Misc::EndFrame). */
	void RecordTraceFrameEnd(EArdaTraceFrameType FrameType = EArdaTraceFrameType::Game) noexcept;

	/** Returns a monotonic steady-clock timestamp in nanoseconds. */
	[[nodiscard]] std::uint64_t GetTraceTimestampNanoseconds() noexcept;
}

#if !defined(ARDASHIR_ENABLE_TRACE)
#define ARDASHIR_ENABLE_TRACE 1
#endif

#if ARDASHIR_ENABLE_TRACE
#define ARDA_PRIVATE_JOIN_TRACE_NAMES_INNER(Prefix, Suffix) Prefix##Suffix
#define ARDA_PRIVATE_JOIN_TRACE_NAMES(Prefix, Suffix) ARDA_PRIVATE_JOIN_TRACE_NAMES_INNER(Prefix, Suffix)

/** Records a numeric counter sample under a stable string label. */
#define ARDA_TRACE_COUNTER(Name, Value)                                                                                \
	do                                                                                                                 \
	{                                                                                                                  \
		static const ::arda::FArdaTraceName ARDA_PRIVATE_JOIN_TRACE_NAMES(ArdaTraceCounterName, __LINE__)(Name);       \
		::arda::RecordTraceCounter(ARDA_PRIVATE_JOIN_TRACE_NAMES(ArdaTraceCounterName, __LINE__),                      \
		    static_cast<double>(Value));                                                                               \
	} while (false)

/** Records an instantaneous bookmark under a stable string label. */
#define ARDA_TRACE_MARKER(Name)                                                                                        \
	do                                                                                                                 \
	{                                                                                                                  \
		static const ::arda::FArdaTraceName ARDA_PRIVATE_JOIN_TRACE_NAMES(ArdaTraceMarkerName, __LINE__)(Name);        \
		::arda::RecordTraceMarker(ARDA_PRIVATE_JOIN_TRACE_NAMES(ArdaTraceMarkerName, __LINE__));                       \
	} while (false)

/** Records a frame begin/end marker matching Unreal Insights frame lanes. */
#define ARDA_TRACE_FRAME_BEGIN(FrameType) ::arda::RecordTraceFrameBegin(FrameType)
#define ARDA_TRACE_FRAME_END(FrameType) ::arda::RecordTraceFrameEnd(FrameType)
#else
#define ARDA_TRACE_COUNTER(Name, Value) ((void)0)
#define ARDA_TRACE_MARKER(Name) ((void)0)
#define ARDA_TRACE_FRAME_BEGIN(FrameType) ((void)0)
#define ARDA_TRACE_FRAME_END(FrameType) ((void)0)
#endif

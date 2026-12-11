#pragma once

#include "ArdaTrace.h"

#include <EASTL/string.h>
#include <EASTL/unordered_map.h>
#include <EASTL/vector.h>
#include <cstdint>
#include <filesystem>

namespace arda
{
	/** Describes one completed CPU scope decoded from CpuProfiler::EventBatchV3. */
	struct FArdaTraceScope
	{
		std::uint64_t mScopeId = 0;
		std::uint64_t mParentScopeId = 0;
		std::uint32_t mThreadId = 0;
		std::uint32_t mNameId = 0;
		std::uint64_t mStartNanoseconds = 0;
		std::uint64_t mEndNanoseconds = 0;
	};

	/** Describes one numeric counter sample decoded from Counters::SetValueFloat. */
	struct FArdaTraceCounter
	{
		std::uint32_t mThreadId = 0;
		std::uint32_t mNameId = 0;
		std::uint64_t mTimestampNanoseconds = 0;
		double mValue = 0.0;
	};

	/** Describes one instantaneous bookmark decoded from Misc::Bookmark. */
	struct FArdaTraceMarker
	{
		std::uint32_t mThreadId = 0;
		std::uint32_t mNameId = 0;
		std::uint64_t mTimestampNanoseconds = 0;
	};

	/** Describes one frame interval decoded from Misc::BeginFrame / EndFrame. */
	struct FArdaTraceFrame
	{
		EArdaTraceFrameType mFrameType = EArdaTraceFrameType::Game;
		std::uint64_t mStartNanoseconds = 0;
		std::uint64_t mEndNanoseconds = 0;
	};

	/** Decoded contents of an Unreal UTrace (.utrace) capture. */
	struct FArdaTraceSession
	{
		std::uint8_t mTransportVersion = 0;
		std::uint8_t mProtocolVersion = 0;
		std::uint64_t mOriginNanoseconds = 0;
		std::uint64_t mCycleFrequency = 0;
		eastl::unordered_map<std::uint32_t, eastl::string> mNames;
		eastl::unordered_map<std::uint32_t, eastl::string> mThreads;
		eastl::vector<FArdaTraceScope> mScopes;
		eastl::vector<FArdaTraceCounter> mCounters;
		eastl::vector<FArdaTraceMarker> mMarkers;
		eastl::vector<FArdaTraceFrame> mFrames;
	};

	/** Reads and validates an Unreal Insights-compatible .utrace capture. */
	[[nodiscard]] bool ReadTraceCapture(const std::filesystem::path& FilePath,
	    FArdaTraceSession& OutSession,
	    eastl::string& OutError);
}

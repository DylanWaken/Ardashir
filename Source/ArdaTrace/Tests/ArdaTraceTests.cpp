#include "ArdaScopeTimer.h"
#include "ArdaTrace.h"
#include "ArdaTraceReader.h"

#include <gtest/gtest.h>

#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/vector.h>
#include <filesystem>
#include <fstream>
#include <thread>

namespace
{
	std::filesystem::path MakeCapturePath(const char* FileName)
	{
		return std::filesystem::temp_directory_path() / FileName;
	}
}

TEST(ArdaTrace, RecordsUTraceScopesCountersBookmarksAndFrames)
{
	using namespace arda;

	const std::filesystem::path CapturePath = MakeCapturePath("ArdaTraceRoundTrip.utrace");
	ASSERT_TRUE(StartTraceCapture(CapturePath)) << GetTraceError().c_str();
	SetCurrentTraceThreadName("Test Thread");
	ARDA_TRACE_FRAME_BEGIN(EArdaTraceFrameType::Game);
	{
		ARDA_NAMED_SCOPE_TIMER("Rendering");
		ARDA_TRACE_COUNTER("Visible Objects", 42);
		{
			ARDA_NAMED_SCOPE_TIMER("Raytracer");
			ARDA_TRACE_MARKER("Dispatch");
		}
	}
	ARDA_TRACE_FRAME_END(EArdaTraceFrameType::Game);
	ASSERT_TRUE(StopTraceCapture()) << GetTraceError().c_str();

	FArdaTraceSession Session;
	eastl::string Error;
	ASSERT_TRUE(ReadTraceCapture(CapturePath, Session, Error)) << Error.c_str();
	EXPECT_EQ(Session.mTransportVersion, 4u);
	EXPECT_EQ(Session.mProtocolVersion, 7u);
	EXPECT_EQ(Session.mCycleFrequency, 1000000000ull);
	ASSERT_EQ(Session.mScopes.size(), 2u);
	ASSERT_EQ(Session.mCounters.size(), 1u);
	ASSERT_EQ(Session.mMarkers.size(), 1u);
	ASSERT_EQ(Session.mFrames.size(), 1u);
	EXPECT_STREQ(Session.mThreads.at(Session.mScopes.front().mThreadId).c_str(), "Test Thread");

	const FArdaTraceScope* RenderingScope = nullptr;
	const FArdaTraceScope* RaytracerScope = nullptr;
	for (const FArdaTraceScope& Scope : Session.mScopes)
	{
		const eastl::string& Name = Session.mNames.at(Scope.mNameId);
		if (Name == "Rendering")
		{
			RenderingScope = &Scope;
		}
		else if (Name == "Raytracer")
		{
			RaytracerScope = &Scope;
		}
	}

	ASSERT_NE(RenderingScope, nullptr);
	ASSERT_NE(RaytracerScope, nullptr);
	EXPECT_EQ(RenderingScope->mParentScopeId, 0u);
	EXPECT_EQ(RaytracerScope->mParentScopeId, RenderingScope->mScopeId);
	EXPECT_GE(RenderingScope->mEndNanoseconds, RenderingScope->mStartNanoseconds);
	EXPECT_STREQ(Session.mNames.at(Session.mCounters.front().mNameId).c_str(), "Visible Objects");
	EXPECT_DOUBLE_EQ(Session.mCounters.front().mValue, 42.0);
	EXPECT_STREQ(Session.mNames.at(Session.mMarkers.front().mNameId).c_str(), "Dispatch");
	EXPECT_GE(Session.mFrames.front().mEndNanoseconds, Session.mFrames.front().mStartNanoseconds);

	std::filesystem::remove(CapturePath);
}

TEST(ArdaTrace, RejectsTruncatedCapture)
{
	using namespace arda;

	const std::filesystem::path CapturePath = MakeCapturePath("ArdaTraceTruncated.utrace");
	{
		std::ofstream Stream(CapturePath, std::ios::binary | std::ios::trunc);
		Stream.write("2CRT", 4);
	}

	FArdaTraceSession Session;
	eastl::string Error;
	EXPECT_FALSE(ReadTraceCapture(CapturePath, Session, Error));
	EXPECT_FALSE(Error.empty());
	std::filesystem::remove(CapturePath);
}

TEST(ArdaTrace, StreamsCpuBatchesFromIndependentThreads)
{
	using namespace arda;

	const std::filesystem::path CapturePath = MakeCapturePath("ArdaTraceThreads.utrace");
	ASSERT_TRUE(StartTraceCapture(CapturePath)) << GetTraceError().c_str();

	const auto RecordScopes = [](const char* ThreadName)
	{
		SetCurrentTraceThreadName(ThreadName);
		static const FArdaTraceName ScopeName("Worker Scope");
		for (int ScopeIndex = 0; ScopeIndex < 1100; ++ScopeIndex)
		{
			FArdaScopeTimer ScopeTimer(ScopeName);
		}
	};

	std::thread FirstThread(RecordScopes, "Worker A");
	std::thread SecondThread(RecordScopes, "Worker B");
	FirstThread.join();
	SecondThread.join();
	ASSERT_TRUE(StopTraceCapture()) << GetTraceError().c_str();

	FArdaTraceSession Session;
	eastl::string Error;
	ASSERT_TRUE(ReadTraceCapture(CapturePath, Session, Error)) << Error.c_str();
	EXPECT_EQ(Session.mScopes.size(), 2200u);

	bool bFoundWorkerA = false;
	bool bFoundWorkerB = false;
	for (const auto& [ThreadId, ThreadName] : Session.mThreads)
	{
		(void)ThreadId;
		bFoundWorkerA = bFoundWorkerA || ThreadName == "Worker A";
		bFoundWorkerB = bFoundWorkerB || ThreadName == "Worker B";
	}
	EXPECT_TRUE(bFoundWorkerA);
	EXPECT_TRUE(bFoundWorkerB);
	std::filesystem::remove(CapturePath);
}

TEST(ArdaTrace, DispatchesEventsToPluggableTraceSinkWithoutFileCapture)
{
	using namespace arda;

	class FArdaTestTraceSink final : public IArdaTraceSink
	{
	public:
		const char* GetSinkId() const noexcept override
		{
			return "test.trace.sink";
		}

		void OnThreadName(std::uint32_t, const char* ThreadName) override
		{
			mThreadName = ThreadName ? ThreadName : "";
		}

		void OnBeginScope(std::uint32_t, std::uint32_t, const char* Name, std::uint64_t) override
		{
			mScopes.push_back(Name ? Name : "");
		}

		void OnEndScope(std::uint32_t, std::uint64_t) override
		{
			++mScopeEndCount;
		}

		void OnCounter(std::uint32_t, std::uint32_t, const char* Name, double Value, std::uint64_t) override
		{
			mCounterName = Name ? Name : "";
			mCounterValue = Value;
		}

		void OnMarker(std::uint32_t, std::uint32_t, const char* Name, std::uint64_t) override
		{
			mMarkerName = Name ? Name : "";
		}

		void OnFrameBegin(std::uint32_t, EArdaTraceFrameType, std::uint64_t) override
		{
			++mFrameBegins;
		}

		void OnFrameEnd(std::uint32_t, EArdaTraceFrameType, std::uint64_t) override
		{
			++mFrameEnds;
		}

		eastl::string mThreadName;
		eastl::vector<eastl::string> mScopes;
		std::uint32_t mScopeEndCount = 0;
		eastl::string mCounterName;
		double mCounterValue = 0.0;
		eastl::string mMarkerName;
		std::uint32_t mFrameBegins = 0;
		std::uint32_t mFrameEnds = 0;
	};

	auto Sink = eastl::make_shared<FArdaTestTraceSink>();
	EXPECT_FALSE(IsTraceActive());
	ASSERT_TRUE(RegisterTraceSink(Sink));
	EXPECT_TRUE(IsTraceActive());
	EXPECT_FALSE(IsTraceCaptureActive());

	SetCurrentTraceThreadName("Sink Thread");
	ARDA_TRACE_FRAME_BEGIN(EArdaTraceFrameType::Rendering);
	{
		ARDA_NAMED_SCOPE_TIMER("Sink Scope");
		ARDA_TRACE_COUNTER("Sink Metric", 13.5);
		ARDA_TRACE_MARKER("Sink Bookmark");
	}
	ARDA_TRACE_FRAME_END(EArdaTraceFrameType::Rendering);

	EXPECT_TRUE(UnregisterTraceSink("test.trace.sink"));
	EXPECT_FALSE(UnregisterTraceSink("test.trace.sink"));
	EXPECT_FALSE(IsTraceActive());

	EXPECT_STREQ(Sink->mThreadName.c_str(), "Sink Thread");
	ASSERT_EQ(Sink->mScopes.size(), 1u);
	EXPECT_STREQ(Sink->mScopes.front().c_str(), "Sink Scope");
	EXPECT_EQ(Sink->mScopeEndCount, 1u);
	EXPECT_STREQ(Sink->mCounterName.c_str(), "Sink Metric");
	EXPECT_DOUBLE_EQ(Sink->mCounterValue, 13.5);
	EXPECT_STREQ(Sink->mMarkerName.c_str(), "Sink Bookmark");
	EXPECT_EQ(Sink->mFrameBegins, 1u);
	EXPECT_EQ(Sink->mFrameEnds, 1u);
}

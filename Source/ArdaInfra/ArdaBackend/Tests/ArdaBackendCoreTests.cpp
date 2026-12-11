#include "ArdaBackend.h"
#include "FileOperations/ArdaFileOperations.h"
#include "RHI/Resources/ArdaRHISubresources.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <EASTL/string.h>
#include <string>
#include <vector>

namespace
{
	namespace fs = std::filesystem;
	namespace fileops = arda::fileops;

	ARDA_DEFINE_LOG_CATEGORY_NAMED(LogTest, "TestScope", VeryVerbose);

	struct FArdaCapturedLog
	{
		int mCount = 0;
		char mCategory[64] = {};
		arda::EArdaLogVerbosity mVerbosity = arda::EArdaLogVerbosity::Off;
		char mMessage[256] = {};
		char mFile[256] = {};
		uint32_t mLine = 0;
		char mFunction[128] = {};
	};

	void CopyText(char* Destination, size_t Capacity, const char* Source) noexcept
	{
		std::snprintf(Destination, Capacity, "%s", Source ? Source : "");
	}

	void CaptureLog(const arda::FArdaLogRecord& Record, void* UserData) noexcept
	{
		auto& Capture = *static_cast<FArdaCapturedLog*>(UserData);
		++Capture.mCount;
		CopyText(Capture.mCategory, sizeof(Capture.mCategory), Record.mCategory);
		Capture.mVerbosity = Record.mVerbosity;
		CopyText(Capture.mMessage, sizeof(Capture.mMessage), Record.mMessage);
		CopyText(Capture.mFile, sizeof(Capture.mFile), Record.mFile);
		Capture.mLine = Record.mLine;
		CopyText(Capture.mFunction, sizeof(Capture.mFunction), Record.mFunction);
	}

	class FArdaLogTest : public testing::Test
	{
	protected:
		void SetUp() override
		{
			arda::SetLogOutput(&CaptureLog, &mCapture);
		}

		void TearDown() override
		{
			arda::ResetLogOutput();
		}

		FArdaCapturedLog mCapture;
	};

	class FArdaFileOperations : public testing::Test
	{
	protected:
		void SetUp() override
		{
			mRoot = fileops::TemporaryPath(fs::temp_directory_path() / "ArdaFileOperations", "tests");
			ASSERT_TRUE(fs::create_directory(mRoot));
		}

		void TearDown() override
		{
			std::error_code Error;
			fs::remove_all(mRoot, Error);
		}

		size_t CountEntries() const
		{
			size_t Count = 0;
			for (const auto& Entry : fs::directory_iterator(mRoot))
			{
				(void)Entry;
				++Count;
			}
			return Count;
		}

		fs::path mRoot;
	};
}

// --- Assertions ---

TEST(ArdaAssert, EnsureAndVerifyHandleValidAndLogOnlyPaths)
{
	arda::SetEnsureBehavior(arda::EArdaEnsureBehavior::Log);
	EXPECT_FALSE(ARDA_ENSURE(false));
	EXPECT_TRUE(ARDA_ENSURE(true));
	EXPECT_FALSE(ARDA_ENSURE_MSGF(false, "Ensure message %d", 7));
	EXPECT_TRUE(ARDA_VERIFY(true));
	EXPECT_TRUE(ARDA_VERIFYF(true, "Ignored %d", 1));
}

#if GTEST_HAS_DEATH_TEST
TEST(ArdaAssertDeathTest, CheckAndVerifyTerminateWithMessage)
{
	EXPECT_DEATH(ARDA_CHECK(false), "Assertion failed: false");
	EXPECT_DEATH(ARDA_CHECKF(false, "Bad value %d", 13), "Bad value 13");
	EXPECT_DEATH(ARDA_CHECK_MSG("Unconditional failure %d", 19), "Unconditional failure 19");
	EXPECT_DEATH((void)ARDA_VERIFY(false), "Assertion failed: false");
}
#endif

// --- Logging ---

TEST_F(FArdaLogTest, EmitsFormattedRecordsAndHandlesNullFormat)
{
	ARDA_LOG(LogTest, Warning, "Resource %s has %d users", "SceneColor", 3);
	EXPECT_EQ(mCapture.mCount, 1);
	EXPECT_STREQ(mCapture.mCategory, "TestScope");
	EXPECT_EQ(mCapture.mVerbosity, arda::EArdaLogVerbosity::Warning);
	EXPECT_STREQ(mCapture.mMessage, "Resource SceneColor has 3 users");
	EXPECT_NE(std::strstr(mCapture.mFile, "ArdaBackendCoreTests.cpp"), nullptr);
	EXPECT_GT(mCapture.mLine, 0u);
	EXPECT_NE(mCapture.mFunction[0], '\0');

	arda::Logf(LogTest, arda::EArdaLogVerbosity::Log, __FILE__, static_cast<uint32_t>(__LINE__), __func__, nullptr);
	ASSERT_EQ(mCapture.mCount, 2);
	EXPECT_STREQ(mCapture.mMessage, "");
}

TEST_F(FArdaLogTest, FiltersWithoutEvaluatingArgumentsAndExposesVerbosityNames)
{
	using namespace arda;
	FArdaLogCategory Category("FilteredScope", EArdaLogVerbosity::Warning);
	int Value = 0;
	ARDA_LOG(Category, Verbose, "Value %d", ++Value);
	EXPECT_EQ(Value, 0);
	EXPECT_EQ(mCapture.mCount, 0);

	Category.SetMinimumVerbosity(EArdaLogVerbosity::Verbose);
	ARDA_LOG(Category, Verbose, "Value %d", ++Value);
	EXPECT_EQ(Value, 1);
	EXPECT_EQ(mCapture.mCount, 1);
	EXPECT_STREQ(mCapture.mMessage, "Value 1");

	Category.SetMinimumVerbosity(EArdaLogVerbosity::Off);
	ARDA_LOG(Category, Fatal, "Hidden");
	EXPECT_EQ(mCapture.mCount, 1);

	const std::pair<EArdaLogVerbosity, const char*> Names[] = {
	    {EArdaLogVerbosity::VeryVerbose, "VeryVerbose"},
	    {EArdaLogVerbosity::Verbose, "Verbose"},
	    {EArdaLogVerbosity::Log, "Log"},
	    {EArdaLogVerbosity::Display, "Display"},
	    {EArdaLogVerbosity::Warning, "Warning"},
	    {EArdaLogVerbosity::Error, "Error"},
	    {EArdaLogVerbosity::Fatal, "Fatal"},
	    {EArdaLogVerbosity::Off, "Off"},
	};
	for (const auto& [Level, Expected] : Names)
	{
		EXPECT_STREQ(ToString(Level), Expected);
	}
}

TEST(ArdaLog, ResetRestoresDefaultStderrOutput)
{
	arda::ResetLogOutput();
	testing::internal::CaptureStderr();
	ARDA_LOG(LogTest, Display, "Default output");
	const std::string Captured = testing::internal::GetCapturedStderr();
	EXPECT_NE(Captured.find("[TestScope][Display] Default output"), std::string::npos);
}

// --- File Operations ---

TEST_F(FArdaFileOperations, ReadsBinaryEmptyAndMissingFiles)
{
	const eastl::string Binary("a\0b\xff", 4);
	const auto Path = mRoot / "binary";
	ASSERT_TRUE(fileops::AtomicWrite(Path, Binary));
	eastl::string Limited;
	ASSERT_EQ(fileops::ReadBinaryFile(Path, Limited, Binary.size()), fileops::EArdaFileReadResult::Success);
	EXPECT_EQ(Limited, Binary);
	EXPECT_EQ(fileops::ReadBinaryFile(Path, Limited, Binary.size() - 1), fileops::EArdaFileReadResult::ReadFailed);
	EXPECT_TRUE(Limited.empty());

	eastl::vector<uint8_t> Bytes;
	ASSERT_EQ(fileops::ReadBinaryFile(Path, Bytes), fileops::EArdaFileReadResult::Success);
	ASSERT_EQ(Bytes.size(), Binary.size());
	EXPECT_EQ(eastl::string(reinterpret_cast<const char*>(Bytes.data()), Bytes.size()), Binary);
	EXPECT_EQ(fileops::ReadText(Path), Binary);
	EXPECT_TRUE(fileops::IsRegularNonEmpty(Path));

	ASSERT_TRUE(fileops::AtomicWrite(Path, ""));
	EXPECT_EQ(fileops::ReadBinaryFile(Path, Bytes), fileops::EArdaFileReadResult::Success);
	EXPECT_TRUE(Bytes.empty());
	EXPECT_FALSE(fileops::IsRegularNonEmpty(Path));
	Bytes.push_back(42);
	EXPECT_EQ(fileops::ReadBinaryFile(mRoot / "missing", Bytes), fileops::EArdaFileReadResult::OpenFailed);
	EXPECT_TRUE(Bytes.empty());
}

TEST_F(FArdaFileOperations, ContainmentAtomicWriteAndTransactions)
{
	EXPECT_TRUE(fileops::IsPathContainedBy(mRoot / "nested/file", mRoot));
	EXPECT_FALSE(fileops::IsPathContainedBy(mRoot, mRoot));
	EXPECT_TRUE(fileops::IsPathContainedBy(mRoot, mRoot, true));
	EXPECT_FALSE(fileops::IsPathContainedBy(fs::path(mRoot.string() + "-sibling") / "file", mRoot));
	EXPECT_TRUE(fileops::IsDirectChildPath(mRoot, mRoot / "nested/../file"));
	EXPECT_FALSE(fileops::IsDirectChildPath(mRoot, mRoot / "../outside"));
	EXPECT_FALSE(fileops::IsDirectChildPath(mRoot, mRoot / "nested/file"));

	const auto Path = mRoot / "artifact";
	ASSERT_TRUE(fileops::AtomicWrite(Path, "old"));
	ASSERT_TRUE(fileops::AtomicWrite(Path, "replacement"));
	EXPECT_EQ(fileops::ReadText(Path), "replacement");
	const auto Dir = mRoot / "directory";
	ASSERT_TRUE(fs::create_directory(Dir));
	EXPECT_FALSE(fileops::AtomicWrite(Dir, "cannot replace a directory"));
	EXPECT_TRUE(fs::is_directory(Dir));
	EXPECT_EQ(CountEntries(), 2u);

	const auto First = mRoot / "first";
	const auto Second = mRoot / "second";
	const auto StagedFirst = mRoot / "staged-first";
	const auto StagedSecond = mRoot / "staged-second";
	ASSERT_TRUE(fileops::AtomicWrite(First, "first original"));
	ASSERT_TRUE(fileops::AtomicWrite(Second, "second original"));
	ASSERT_TRUE(fileops::AtomicWrite(StagedFirst, "one"));
	EXPECT_FALSE(fileops::PublishFilesTransaction({{StagedFirst, First}, {mRoot / "missing-stage", Second}}));
	EXPECT_EQ(fileops::ReadText(First), "first original");
	EXPECT_EQ(fileops::ReadText(Second), "second original");

	ASSERT_TRUE(fileops::AtomicWrite(StagedFirst, "one"));
	ASSERT_TRUE(fileops::AtomicWrite(StagedSecond, "two"));
	ASSERT_TRUE(fileops::PublishFilesTransaction({{StagedFirst, First}, {StagedSecond, Second}}));
	EXPECT_EQ(fileops::ReadText(First), "one");
	EXPECT_EQ(fileops::ReadText(Second), "two");
	EXPECT_EQ(CountEntries(), 4u);
}

TEST_F(FArdaFileOperations, TemporaryNamesAreUniqueScopedAndPreserveUnicode)
{
	const auto First = fileops::TemporaryPath(mRoot / "artifact", "test");
	const auto Second = fileops::TemporaryPath(mRoot / "artifact", "test");
	EXPECT_NE(First, Second);
	EXPECT_EQ(First.parent_path(), mRoot);
	{
		const fileops::FArdaTemporaryFiles Cleanup{{First, Second}};
		ASSERT_TRUE(fileops::AtomicWrite(First, "one"));
		ASSERT_TRUE(fileops::AtomicWrite(Second, "two"));
	}
	EXPECT_FALSE(fs::exists(First));
	EXPECT_FALSE(fs::exists(Second));

	const auto UnicodePath = mRoot / fs::u8path(u8"artifact-\u6e32\u67d3");
	const auto Temp = fileops::TemporaryPath(UnicodePath, "unicode");
	EXPECT_EQ(Temp.native().substr(0, UnicodePath.native().size()), UnicodePath.native());
	ASSERT_TRUE(fileops::AtomicWrite(UnicodePath, "unicode path"));
	EXPECT_EQ(fileops::ReadText(UnicodePath), "unicode path");
}

// --- Subresources ---

TEST(ArdaSubresources, VisitsResolvedPartialRangeAndSkipsEmptyAxes)
{
	arda::FArdaRHITextureDesc Desc;
	Desc.mMipLevels = 5;
	Desc.mArraySize = 4;
	Desc.mFormat = arda::EArdaRHIFormat::D24S8;
	const arda::FArdaRHITextureSubresourceRange Requested{3, 10, 2, 10, 0, 10};
	std::vector<std::array<uint32_t, 3>> Actual;
	for (const auto [Mip, Slice, Plane] : arda::FArdaTextureSubresources(Requested.Resolve(Desc)))
	{
		Actual.push_back({Mip, Slice, Plane});
	}
	const std::vector<std::array<uint32_t, 3>>
	    Expected{{3, 2, 0}, {4, 2, 0}, {3, 3, 0}, {4, 3, 0}, {3, 2, 1}, {4, 2, 1}, {3, 3, 1}, {4, 3, 1}};
	EXPECT_EQ(Actual, Expected);

	for (const arda::FArdaRHITextureSubresourceRange Empty : {arda::FArdaRHITextureSubresourceRange{2, 0, 1, 2, 0, 2},
	         arda::FArdaRHITextureSubresourceRange{2, 2, 1, 0, 0, 2},
	         arda::FArdaRHITextureSubresourceRange{2, 2, 1, 2, 0, 0}})
	{
		for (const auto Subresource : arda::FArdaTextureSubresources(Empty))
		{
			(void)Subresource;
			FAIL() << "An empty texture range must not be visited.";
		}
	}
}

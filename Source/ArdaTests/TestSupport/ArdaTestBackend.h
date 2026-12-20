/** @file ArdaTestBackend.h
 * GoogleTest initialization policy shared by backend, compute, and RDG GPU fixtures.
 * Skip only native validation unavailability; preserve all other assertion failures.
 */
#pragma once
#include "ArdaTestValidation.h"
#include "ArdaBackend.h"
#include <gtest/gtest.h>
#include <atomic>
#include <cstdio>
#include <EASTL/functional.h>
#include <vector>

namespace arda
{
	/** Records native validation errors without turning expected facade status failures into test failures.
	 * Keep this callback alive until all devices and backend instances using it have shut down.
	 */
	class FArdaTestDiagnosticCallback final : public IArdaDiagnosticCallback
	{
	public:
		void Message(EArdaDiagnosticSeverity Severity, const char* Text) override
		{
			if (Severity >= EArdaDiagnosticSeverity::Warning)
			{
				std::fprintf(stderr, "Native GPU diagnostic: %s\n", Text ? Text : "");
			}

			// Native validation can arrive from GPU completion threads; assert the count after retirement.
			if (Severity == EArdaDiagnosticSeverity::Error || Severity == EArdaDiagnosticSeverity::Fatal)
			{
				mErrorCount.fetch_add(1, std::memory_order_relaxed);
			}
		}

		[[nodiscard]] uint32_t GetErrorCount() const noexcept
		{
			return mErrorCount.load(std::memory_order_relaxed);
		}

		void Reset() noexcept
		{
			mErrorCount.store(0, std::memory_order_relaxed);
		}

	private:
		std::atomic<uint32_t> mErrorCount{0};
	};

	/** Diagnostic callback that also captures message text for substring assertions. */
	class FArdaCapturingDiagnosticCallback final : public IArdaDiagnosticCallback
	{
	public:
		void Message(EArdaDiagnosticSeverity Severity, const char* Text) override
		{
			if (Severity == EArdaDiagnosticSeverity::Error || Severity == EArdaDiagnosticSeverity::Fatal)
			{
				mErrorCount.fetch_add(1, std::memory_order_relaxed);
			}
			mMessages.emplace_back(Text ? Text : "");
		}

		[[nodiscard]] bool Contains(const char* Needle) const
		{
			for (const std::string& Msg : mMessages)
			{
				if (Msg.find(Needle) != std::string::npos)
				{
					return true;
				}
			}
			return false;
		}

		[[nodiscard]] uint32_t GetErrorCount() const noexcept
		{
			return mErrorCount.load(std::memory_order_relaxed);
		}

		void Clear()
		{
			mMessages.clear();
			mErrorCount.store(0, std::memory_order_relaxed);
		}

	private:
		std::vector<std::string> mMessages;
		std::atomic<uint32_t> mErrorCount{0};
	};

	/** Built native backend names available to the current test target. */
	[[nodiscard]] inline std::vector<const char*> ArdaNativeBackendNames()
	{
		std::vector<const char*> Names;
#if defined(_WIN32) && defined(ARDA_TEST_NATIVE_D3D12)
		Names.push_back("native-d3d12");
#endif
#if defined(ARDA_TEST_NATIVE_VULKAN)
		Names.push_back("native-vulkan");
#endif
		return Names;
	}
}

// Like ASSERT_TRUE, this returns from the surrounding test/fixture/helper. Only
// missing validation is a skip; shader, device and other initialization bugs fail.
#define ARDA_REQUIRE_BACKEND()                                                                                         \
	GTEST_AMBIGUOUS_ELSE_BLOCKER_                                                                                      \
	if (const bool ArdaInitialized = ::arda::InitializeBackend(); !ArdaInitialized &&                                  \
	    ::arda::ArdaTestValidationEnabled &&                                                                           \
	    ::arda::GetBackendInitializeResult() == ::arda::EArdaInitializeResult::ValidationUnavailable)                  \
		GTEST_SKIP() << ::arda::GetBackendError().c_str();                                                             \
	else                                                                                                               \
		ASSERT_TRUE(ArdaInitialized) << ::arda::GetBackendError().c_str()

#if defined(_WIN32) && defined(ARDA_TEST_NATIVE_D3D12) && defined(ARDA_TEST_NATIVE_VULKAN)
#define ARDA_INSTANTIATE_NATIVE_BACKENDS(Prefix, Fixture)                                                              \
	INSTANTIATE_TEST_SUITE_P(Prefix, Fixture, ::testing::Values("native-d3d12", "native-vulkan"))
#elif defined(_WIN32) && defined(ARDA_TEST_NATIVE_D3D12)
#define ARDA_INSTANTIATE_NATIVE_BACKENDS(Prefix, Fixture)                                                              \
	INSTANTIATE_TEST_SUITE_P(Prefix, Fixture, ::testing::Values("native-d3d12"))
#elif defined(ARDA_TEST_NATIVE_VULKAN)
#define ARDA_INSTANTIATE_NATIVE_BACKENDS(Prefix, Fixture)                                                              \
	INSTANTIATE_TEST_SUITE_P(Prefix, Fixture, ::testing::Values("native-vulkan"))
#else
#define ARDA_INSTANTIATE_NATIVE_BACKENDS(Prefix, Fixture) GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(Fixture)
#endif

namespace arda
{
	/** RAII native backend session for standalone TEST() cases and helper functions. */
	class FArdaTestBackendScope final
	{
	public:
		explicit FArdaTestBackendScope(bool bCheckDiagnostics = true) noexcept
		    : mbCheckDiagnostics(bCheckDiagnostics)
		{
		}

		~FArdaTestBackendScope()
		{
			Shutdown();
		}

		FArdaTestBackendScope(const FArdaTestBackendScope&) = delete;
		FArdaTestBackendScope& operator=(const FArdaTestBackendScope&) = delete;

		[[nodiscard]] bool Init(const char* BackendName,
		    eastl::function<void(FArdaBackendConfiguration&)> Configure = {})
		{
			InitImpl(BackendName, eastl::move(Configure));
			return static_cast<bool>(mDevice);
		}

		void Shutdown()
		{
			const bool bMissingValidation = testing::Test::IsSkipped() && ArdaTestValidationEnabled &&
			    GetBackendInitializeResult() == EArdaInitializeResult::ValidationUnavailable;
			if (mDevice)
			{
				EXPECT_TRUE(mDevice->WaitForIdle());
				mDevice->RunGarbageCollection();
				mDevice.Reset();
			}
			ShutdownBackend();
			// Configuration borrows mDiagnostics; clear it before this scope destroys it.
			static_cast<void>(ConfigureBackend(MakeArdaTestBackendConfiguration()));
			if (mbCheckDiagnostics && !bMissingValidation)
			{
				EXPECT_EQ(mDiagnostics.GetErrorCount(), 0u);
			}
			mDiagnostics.Reset();
		}

		FArdaTestDiagnosticCallback mDiagnostics;
		FArdaRHIDeviceRef mDevice;
		bool mbCheckDiagnostics = true;

	private:
		void InitImpl(const char* BackendName, eastl::function<void(FArdaBackendConfiguration&)> Configure)
		{
			ShutdownBackend();
			if (BackendName && !GetArdaGraphicsRuntimeRegistry().FindRuntime(BackendName))
			{
				GTEST_SKIP() << "Backend not built: " << BackendName;
			}
			auto Configuration = MakeArdaTestBackendConfiguration();
			if (BackendName)
			{
				Configuration.mBackendName = BackendName;
			}
			Configuration.mMessageCallback = &mDiagnostics;
			if (Configure)
			{
				Configure(Configuration);
			}
			ASSERT_TRUE(ConfigureBackend(Configuration)) << GetBackendError().c_str();
			ARDA_REQUIRE_BACKEND() << GetBackendError().c_str();
			mDevice = GetDevice();
			ASSERT_TRUE(mDevice);
		}
	};

	/** Shared lifecycle for native backend fixtures; override ConfigureTestBackend for custom options. */
	class FArdaTestBackendFixture : public testing::TestWithParam<const char*>
	{
	protected:
		virtual void ConfigureTestBackend(FArdaBackendConfiguration&)
		{
		}

		void SetUp() override
		{
			ShutdownBackend();
			if (!GetArdaGraphicsRuntimeRegistry().FindRuntime(GetParam()))
			{
				GTEST_SKIP() << "Backend not built";
			}
			auto Configuration = MakeArdaTestBackendConfiguration();
			Configuration.mBackendName = GetParam();
			Configuration.mMessageCallback = &mDiagnostics;
			ConfigureTestBackend(Configuration);
			ASSERT_TRUE(ConfigureBackend(Configuration)) << GetBackendError().c_str();
			ARDA_REQUIRE_BACKEND() << GetBackendError().c_str();
			mDevice = GetDevice();
			ASSERT_TRUE(mDevice);
		}

		void TearDown() override
		{
			const bool bMissingValidation = testing::Test::IsSkipped() && ArdaTestValidationEnabled &&
			    GetBackendInitializeResult() == EArdaInitializeResult::ValidationUnavailable;
			if (mDevice)
			{
				EXPECT_TRUE(mDevice->WaitForIdle());
				mDevice->RunGarbageCollection();
				mDevice.Reset();
			}
			// Keep the diagnostic callback alive through native device shutdown.
			ShutdownBackend();
			static_cast<void>(ConfigureBackend(MakeArdaTestBackendConfiguration()));
			if (!bMissingValidation)
			{
				EXPECT_EQ(mDiagnostics.GetErrorCount(), 0u);
			}
		}

		FArdaTestDiagnosticCallback mDiagnostics;
		FArdaRHIDeviceRef mDevice;
	};

	/** Native backend fixture configured for CUDA context-switch interop; skips if CUDA is unavailable. */
	class FArdaTestCudaBackendFixture : public FArdaTestBackendFixture
	{
	protected:
		void ConfigureTestBackend(FArdaBackendConfiguration& Configuration) override
		{
			Configuration.mNativeInteropMode = EArdaNativeInteropMode::ContextSwitch;
		}

		void SetUp() override
		{
			FArdaTestBackendFixture::SetUp();
			if (mDevice && !mDevice->GetFeatures()->Supports("native-compute.cuda"))
			{
				GTEST_SKIP() << "CUDA native compute provider is unavailable on this device.";
			}
		}
	};
}

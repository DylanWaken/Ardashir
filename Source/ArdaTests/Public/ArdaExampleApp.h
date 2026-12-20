#pragma once

#include "ArdaBackend.h"
#include "RHI/Config/ArdaLog.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"
#include "RHI/Scheduling/ArdaSwapChain.h"
#include "RHI/Shaders/ArdaShaderCompiler.h"
#include "RHI/Shaders/ArdaShaderDirectories.h"

#include <EASTL/numeric_limits.h>
#include <EASTL/string.h>
#include <EASTL/string_view.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/vector.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace arda
{
	inline constexpr int ArdaExampleSkippedExitCode = 77;

	enum class EArdaExampleArgResult : uint8_t
	{
		NotMatched,
		Matched,
		Error
	};

	struct FArdaExampleCommonOptions
	{
		eastl::string mBackendName;
		uint32_t mFrameLimit = 0;
		uint32_t mWindowWidth = 1280;
		uint32_t mWindowHeight = 720;
		bool mbHidden = false;
		bool mbValidation = false;
		bool mbFullscreen = false;
		bool mbHelp = false;
		EArdaShaderCompilationMode mShaderMode = EArdaShaderCompilationMode::OnDemand;
		std::filesystem::path mShaderCacheDirectory;
		std::filesystem::path mShaderSourceDirectory;
	};

	struct FArdaExampleOptionPolicy
	{
		bool mbValidationBuildEnabled = true;
		bool mbAllowHelp = false;
		bool mbAllowSize = false;
		bool mbAllowFullscreen = false;
		bool mbAllowShaderOptions = false;
	};

	/** Thread-safe diagnostic sink shared by interactive and verification examples. */
	class FArdaExampleDiagnosticCallback final : public IArdaDiagnosticCallback
	{
	public:
		explicit FArdaExampleDiagnosticCallback(const FArdaLogCategory* LogCategory = nullptr) noexcept
		    : mLogCategory(LogCategory)
		{
		}

		void Message(EArdaDiagnosticSeverity Severity, const char* MessageText) override
		{
			const char* Text = MessageText ? MessageText : "";
			if (Severity == EArdaDiagnosticSeverity::Error || Severity == EArdaDiagnosticSeverity::Fatal)
			{
				++mErrorCount;
			}
			if (mLogCategory)
			{
				switch (Severity)
				{
				case EArdaDiagnosticSeverity::Warning:
					ARDA_LOG(*mLogCategory, Warning, "%s", Text);
					break;
				case EArdaDiagnosticSeverity::Error:
					ARDA_LOG(*mLogCategory, Error, "%s", Text);
					break;
				case EArdaDiagnosticSeverity::Fatal:
					ARDA_LOG(*mLogCategory, Fatal, "%s", Text);
					break;
				default:
					ARDA_LOG(*mLogCategory, Log, "%s", Text);
					break;
				}
			}
			else if (Severity >= EArdaDiagnosticSeverity::Warning)
			{
				std::fprintf(stderr, "%s\n", Text);
			}
		}

		[[nodiscard]] uint32_t GetErrorCount() const noexcept
		{
			return mErrorCount.load();
		}

	private:
		const FArdaLogCategory* mLogCategory = nullptr;
		std::atomic<uint32_t> mErrorCount{0};
	};

	/** Retires swap-chain work before destroying the swap chain and shutting down the backend. */
	class FArdaExampleBackendGuard final
	{
	public:
		eastl::unique_ptr<IArdaSwapChain> mSwapChain;

		FArdaExampleBackendGuard() = default;
		FArdaExampleBackendGuard(const FArdaExampleBackendGuard&) = delete;
		FArdaExampleBackendGuard& operator=(const FArdaExampleBackendGuard&) = delete;

		~FArdaExampleBackendGuard()
		{
			if (mSwapChain)
			{
				mSwapChain->WaitForIdle();
				mSwapChain.reset();
			}
			if (IsBackendInitialized())
			{
				ShutdownBackend();
			}
		}
	};

	inline bool ParseArdaExampleUInt(const char* Text, uint32_t Minimum, uint32_t Maximum, uint32_t& OutValue)
	{
		if (!Text || Text[0] == '\0' || Text[0] == '-')
		{
			return false;
		}
		char* End = nullptr;
		const unsigned long Parsed = std::strtoul(Text, &End, 10);
		if (!End || *End != '\0' || Parsed < Minimum || Parsed > Maximum)
		{
			return false;
		}
		OutValue = static_cast<uint32_t>(Parsed);
		return true;
	}

	inline EArdaExampleArgResult TryParseArdaExampleCommonOption(int ArgumentCount,
	    char** Arguments,
	    int& Index,
	    FArdaExampleCommonOptions& Options,
	    const FArdaExampleOptionPolicy& Policy,
	    eastl::string& OutError)
	{
		const eastl::string_view Argument(Arguments[Index]);
		if (Argument == "--hidden")
		{
			Options.mbHidden = true;
			return EArdaExampleArgResult::Matched;
		}
		if (Policy.mbAllowHelp && (Argument == "--help" || Argument == "-h"))
		{
			Options.mbHelp = true;
			return EArdaExampleArgResult::Matched;
		}
		if (Argument == "--validation")
		{
			if (!Policy.mbValidationBuildEnabled)
			{
				OutError = "GPU validation was disabled at build time (ARDASHIR_ENABLE_GPU_VALIDATION=OFF).";
				return EArdaExampleArgResult::Error;
			}
			Options.mbValidation = true;
			return EArdaExampleArgResult::Matched;
		}
		if (Policy.mbAllowFullscreen && Argument == "--fullscreen")
		{
			Options.mbFullscreen = true;
			return EArdaExampleArgResult::Matched;
		}
		if (Argument == "--backend")
		{
			if (Index + 1 >= ArgumentCount)
			{
				OutError = "--backend requires d3d12 or vulkan.";
				return EArdaExampleArgResult::Error;
			}
			const eastl::string_view Value(Arguments[++Index]);
			if (Value == "d3d12")
			{
				Options.mBackendName = "native-d3d12";
			}
			else if (Value == "vulkan")
			{
				Options.mBackendName = "native-vulkan";
			}
			else
			{
				OutError = "Unknown backend. Use d3d12 or vulkan.";
				return EArdaExampleArgResult::Error;
			}
			return EArdaExampleArgResult::Matched;
		}
		if (Argument == "--frames")
		{
			if (Index + 1 >= ArgumentCount ||
			    !ParseArdaExampleUInt(Arguments[++Index],
			        0,
			        eastl::numeric_limits<uint32_t>::max(),
			        Options.mFrameLimit))
			{
				OutError = "--frames requires a non-negative integer.";
				return EArdaExampleArgResult::Error;
			}
			return EArdaExampleArgResult::Matched;
		}
		if (Policy.mbAllowSize && (Argument == "--width" || Argument == "--height"))
		{
			uint32_t& Dimension = Argument == "--width" ? Options.mWindowWidth : Options.mWindowHeight;
			if (Index + 1 >= ArgumentCount ||
			    !ParseArdaExampleUInt(Arguments[++Index], 1, eastl::numeric_limits<uint32_t>::max(), Dimension))
			{
				OutError = "--width and --height require positive integers.";
				return EArdaExampleArgResult::Error;
			}
			return EArdaExampleArgResult::Matched;
		}
		if (Policy.mbAllowShaderOptions && Argument == "--shader-mode")
		{
			if (Index + 1 >= ArgumentCount)
			{
				OutError = "--shader-mode requires startup, ondemand, or load-only.";
				return EArdaExampleArgResult::Error;
			}
			const eastl::string_view Mode(Arguments[++Index]);
			if (Mode == "startup")
			{
				Options.mShaderMode = EArdaShaderCompilationMode::Startup;
			}
			else if (Mode == "ondemand")
			{
				Options.mShaderMode = EArdaShaderCompilationMode::OnDemand;
			}
			else if (Mode == "load-only")
			{
				Options.mShaderMode = EArdaShaderCompilationMode::LoadOnly;
			}
			else
			{
				OutError = "Unknown shader mode. Use startup, ondemand, or load-only.";
				return EArdaExampleArgResult::Error;
			}
			return EArdaExampleArgResult::Matched;
		}
		if (Policy.mbAllowShaderOptions && (Argument == "--shader-cache" || Argument == "--shader-source"))
		{
			if (Index + 1 >= ArgumentCount)
			{
				OutError = "Shader path options require a directory.";
				return EArdaExampleArgResult::Error;
			}
			std::filesystem::path& Path =
			    Argument == "--shader-cache" ? Options.mShaderCacheDirectory : Options.mShaderSourceDirectory;
			Path = Arguments[++Index];
			if (Path.empty())
			{
				OutError = "Shader path options require a directory.";
				return EArdaExampleArgResult::Error;
			}
			return EArdaExampleArgResult::Matched;
		}
		return EArdaExampleArgResult::NotMatched;
	}

	inline bool ValidateArdaExampleCommonOptions(const FArdaExampleCommonOptions& Options, eastl::string& OutError)
	{
		if (Options.mbHidden && Options.mbFullscreen)
		{
			OutError = "--hidden and --fullscreen cannot be combined.";
			return false;
		}
		return true;
	}

	inline int GetArdaExampleInitExitCode(EArdaInitializeResult Result) noexcept
	{
		if (Result == EArdaInitializeResult::Success)
		{
			return EXIT_SUCCESS;
		}
		return Result == EArdaInitializeResult::Unavailable || Result == EArdaInitializeResult::ValidationUnavailable
		    ? ArdaExampleSkippedExitCode
		    : EXIT_FAILURE;
	}

	inline int CookArdaExampleRegisteredShaders(const std::filesystem::path& OutputDirectory,
	    const FArdaLogCategory& LogCategory)
	{
		const FArdaShaderDirectoryStatus ScanStatus = ScanAndFreezeShaderSourceDirectories();
		if (!ScanStatus)
		{
			ARDA_LOG(LogCategory, Error, "Shader source scan failed: %s", ScanStatus.mMessage.c_str());
			return EXIT_FAILURE;
		}

		eastl::vector<eastl::string> Backends;
		for (const FArdaGraphicsRuntimeDesc& Runtime : GetArdaGraphicsRuntimeRegistry().GetRuntimeDescs())
		{
			if (!Runtime.mShaderArtifactExtension.empty())
			{
				Backends.push_back(Runtime.mRuntimeId);
			}
		}
		const FArdaShaderCompileResult Result = CompileRegisteredShaderArtifacts(OutputDirectory, Backends);
		for (const FArdaShaderCompileDiagnostic& Diagnostic : Result.mDiagnostics)
		{
			const std::string SourcePath = Diagnostic.mSourcePath.string();
			const std::string OutputPath = Diagnostic.mOutputPath.string();
			ARDA_LOG(LogCategory,
			    Error,
			    "Shader cook diagnostic: shader=%s backend=%s permutation=%u source=%s output=%s message=%s",
			    Diagnostic.mShaderType.c_str(),
			    Diagnostic.mBackendName.c_str(),
			    Diagnostic.mPermutationId,
			    SourcePath.c_str(),
			    OutputPath.c_str(),
			    Diagnostic.mMessage.c_str());
		}

		const std::filesystem::path ManifestPath = OutputDirectory / "ArdaShaderManifest.json";
		ARDA_LOG(LogCategory,
		    Log,
		    "Shader cook: compiled=%u cache=%u skipped=%u manifest=%s",
		    Result.mJobsCompiled,
		    Result.mCacheHits,
		    Result.mJobsSkipped,
		    ManifestPath.string().c_str());
		return Result ? EXIT_SUCCESS : EXIT_FAILURE;
	}
}

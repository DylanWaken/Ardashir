#include "ArdaTestValidation.h"
#include "ArdaARDGExamplePch.h"

#include "ArdaARDGExampleConfig.h"
#include "ArdaExampleApp.h"
#include "ArdaExampleGlfwWindow.h"
#include "ArdaExampleShaders.h"
#include "ArdaTerrainRenderer.h"

#include <cstdio>

ARDA_DEFINE_LOG_CATEGORY_NAMED(LogARDGExample, "ARDGExample", Log);

namespace arda
{
	namespace
	{
		struct FArdaOptions
		{
			FArdaExampleCommonOptions mCommon;
			bool mbVerify = false;
			std::filesystem::path mShaderCookOutputDirectory;
		};

		bool ParseOptions(int ArgumentCount, char** Arguments, FArdaOptions& Options, eastl::string& Error)
		{
			constexpr FArdaExampleOptionPolicy Policy{ArdaTestValidationEnabled, true, true, true, true};
			for (int Index = 1; Index < ArgumentCount; ++Index)
			{
				const auto CommonResult =
				    TryParseArdaExampleCommonOption(ArgumentCount, Arguments, Index, Options.mCommon, Policy, Error);
				if (CommonResult == EArdaExampleArgResult::Matched)
				{
					continue;
				}
				if (CommonResult == EArdaExampleArgResult::Error)
				{
					return false;
				}
				const eastl::string_view Argument(Arguments[Index]);
				if (Argument == "--verify")
				{
					Options.mbVerify = true;
				}
				else if (Argument == "--arda-cook-shaders" && Index + 1 < ArgumentCount)
				{
					Options.mShaderCookOutputDirectory = Arguments[++Index];
					if (Options.mShaderCookOutputDirectory.empty())
					{
						Error = "--arda-cook-shaders requires an output directory.";
						return false;
					}
				}
				else
				{
					Error = "Unknown or incomplete command-line option.";
					return false;
				}
			}
			return ValidateArdaExampleCommonOptions(Options.mCommon, Error);
		}

		int Run(int ArgumentCount, char** Arguments)
		{
			FArdaOptions Options;
			eastl::string Error;
			if (!ParseOptions(ArgumentCount, Arguments, Options, Error))
			{
				ARDA_LOG(LogARDGExample, Error, "%s", Error.c_str());
				return EXIT_FAILURE;
			}
			if (Options.mCommon.mbHelp)
			{
				std::printf(
				    "ARDGExample [--backend d3d12|vulkan] [--frames N --hidden|--fullscreen]\n"
				    "  [--width N --height N] [--verify] [--validation]\n"
				    "  [--shader-mode startup|ondemand|load-only] [--shader-cache DIR] [--shader-source DIR]\n"
				    "  [--arda-cook-shaders DIR]\n"
				    "--verify checks terrain geometry, generated heights and rendered contour colors without native validation layers.\n"
				    "--validation explicitly enables native GPU validation and requires its debug layers.\n");
				return EXIT_SUCCESS;
			}

			const std::filesystem::path ExecutableDirectory = std::filesystem::absolute(Arguments[0]).parent_path();
			if (Options.mCommon.mShaderCacheDirectory.empty())
			{
				Options.mCommon.mShaderCacheDirectory = ExecutableDirectory / ".arda-cache" / "shaders";
			}
			if (Options.mCommon.mShaderSourceDirectory.empty())
			{
				Options.mCommon.mShaderSourceDirectory = GArdaARDGShaderSourceDirectory;
			}
			if (const auto Status =
			        AddShaderSourceDirectoryMapping("/ArdaTests/ARDGExample", Options.mCommon.mShaderSourceDirectory);
			    !Status)
			{
				ARDA_LOG(LogARDGExample, Error, "%s", Status.mMessage.c_str());
				return EXIT_FAILURE;
			}
			if (!Options.mShaderCookOutputDirectory.empty())
			{
				return CookArdaExampleRegisteredShaders(Options.mShaderCookOutputDirectory, LogARDGExample);
			}

			FArdaExampleDiagnosticCallback Diagnostics(&LogARDGExample);
			FArdaBackendConfiguration Configuration;
			Configuration.mBackendName = Options.mCommon.mBackendName;
			Configuration.mbEnableValidation = Options.mCommon.mbValidation;
			Configuration.mMessageCallback = &Diagnostics;
			Configuration.mShaderCompilationMode = Options.mCommon.mShaderMode;
			Configuration.mShaderCacheDirectory = Options.mCommon.mShaderCacheDirectory;

			ConfigureArdaExampleShaderCompiler();
			if (!ConfigureBackend(Configuration))
			{
				ARDA_LOG(LogARDGExample, Error, "%s", GetBackendError().c_str());
				return EXIT_FAILURE;
			}

			FArdaExampleGlfwWindow Window;
			if (!Window.Create("Ardashir - Render Graph Terrain",
			        Options.mCommon.mWindowWidth,
			        Options.mCommon.mWindowHeight,
			        !Options.mCommon.mbHidden,
			        Options.mCommon.mbFullscreen))
			{
				ARDA_LOG(LogARDGExample, Error, "%s", Window.GetError().c_str());
				return Options.mCommon.mbHidden ? ArdaExampleSkippedExitCode : EXIT_FAILURE;
			}

			{
				FArdaExampleBackendGuard Backend;
				const auto Result =
				    InitializeBackendForPresentation(Window, Window.GetWidth(), Window.GetHeight(), Backend.mSwapChain);
				if (Result != EArdaInitializeResult::Success)
				{
					ARDA_LOG(LogARDGExample, Error, "%s", GetBackendError().c_str());
					return GetArdaExampleInitExitCode(Result);
				}

				FArdaTerrainRenderer Renderer;
				if (!Renderer.Initialize(GetDevice(), Backend.mSwapChain->GetFormat(), Options.mbVerify))
				{
					ARDA_LOG(LogARDGExample, Error, "%s", Renderer.GetError().c_str());
					return EXIT_FAILURE;
				}

				if (!RunArdaExampleGlfwLoop(
				        Window,
				        *Backend.mSwapChain,
				        Options.mCommon.mFrameLimit,
				        [&](const FArdaCameraInput& Input, float DeltaSeconds)
				        {
					        Renderer.UpdateCamera(Input.mForward,
					            Input.mRight,
					            Input.mLookX,
					            Input.mLookY,
					            DeltaSeconds);
				        },
				        [&]()
				        {
					        Renderer.ReleaseFrameGraphs();
				        },
				        [&](IArdaSwapChain& SwapChain, eastl::string& OutError)
				        {
					        if (!Renderer.RenderFrame(SwapChain))
					        {
						        OutError = Renderer.GetError();
						        return false;
					        }
					        return true;
				        },
				        Error))
				{
					ARDA_LOG(LogARDGExample, Error, "%s", Error.c_str());
					return EXIT_FAILURE;
				}
			}
			return Diagnostics.GetErrorCount() == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
		}
	}
}

int main(int ArgumentCount, char** Arguments)
{
	return arda::Run(ArgumentCount, Arguments);
}

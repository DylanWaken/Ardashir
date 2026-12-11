#include "ArdaTestValidation.h"
#include "ArdaRHITestPch.h"

#include "ArdaExampleApp.h"
#include "ArdaExampleGlfwWindow.h"
#include "ArdaExamplePaths.h"
#include "ArdaExampleShaders.h"
#include "ArdaTriangleRenderer.h"

#include <cstdlib>

ARDA_DEFINE_LOG_CATEGORY_NAMED(LogRHITest, "RHITest", Log);

namespace arda
{
	namespace
	{
		bool ParseOptions(int ArgumentCount, char** Arguments, FArdaExampleCommonOptions& Options, eastl::string& Error)
		{
			constexpr FArdaExampleOptionPolicy Policy{ArdaTestValidationEnabled, false, false, false, false};
			for (int Index = 1; Index < ArgumentCount; ++Index)
			{
				const auto CommonResult =
				    TryParseArdaExampleCommonOption(ArgumentCount, Arguments, Index, Options, Policy, Error);
				if (CommonResult == EArdaExampleArgResult::Matched)
				{
					continue;
				}
				if (CommonResult == EArdaExampleArgResult::Error)
				{
					return false;
				}
				Error = "Unknown or incomplete command-line option.";
				return false;
			}
			return true;
		}

		int Run(int ArgumentCount, char** Arguments)
		{
			FArdaExampleCommonOptions Options;
			eastl::string Error;
			if (!ParseOptions(ArgumentCount, Arguments, Options, Error))
			{
				ARDA_LOG(LogRHITest, Error, "%s", Error.c_str());
				return EXIT_FAILURE;
			}

			FArdaExampleGlfwWindow Window;
			if (!Window.Create("Ardashir - RHI Triangle", 1280, 720, !Options.mbHidden, false, false))
			{
				ARDA_LOG(LogRHITest, Error, "%s", Window.GetError().c_str());
				return Options.mbHidden ? ArdaExampleSkippedExitCode : EXIT_FAILURE;
			}

			FArdaExampleDiagnosticCallback Diagnostics(&LogRHITest);
			FArdaBackendConfiguration Configuration;
			Configuration.mBackendName = Options.mBackendName;
			Configuration.mbEnableValidation = Options.mbValidation;
			Configuration.mMessageCallback = &Diagnostics;
			Configuration.mShaderCacheDirectory = GetArdaExampleDirectory() / ".arda-cache" / "shaders";

			ConfigureArdaExampleShaderCompiler();
			if (!ConfigureBackend(Configuration))
			{
				ARDA_LOG(LogRHITest, Error, "%s", GetBackendError().c_str());
				return Options.mBackendName == "native-d3d12" ? ArdaExampleSkippedExitCode : EXIT_FAILURE;
			}

			{
				FArdaExampleBackendGuard Backend;
				const auto Result =
				    InitializeBackendForPresentation(Window, Window.GetWidth(), Window.GetHeight(), Backend.mSwapChain);
				if (Result != EArdaInitializeResult::Success)
				{
					ARDA_LOG(LogRHITest, Error, "%s", GetBackendError().c_str());
					return GetArdaExampleInitExitCode(Result);
				}

				FArdaTriangleRenderer Renderer;
				if (!Renderer.Initialize(GetDevice(), Backend.mSwapChain->GetFormat()))
				{
					ARDA_LOG(LogRHITest, Error, "%s", Renderer.GetError().c_str());
					return EXIT_FAILURE;
				}

				if (!RunArdaExampleGlfwLoop(
				        Window,
				        *Backend.mSwapChain,
				        Options.mFrameLimit,
				        [](const FArdaCameraInput&, float)
				        {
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
					ARDA_LOG(LogRHITest, Error, "%s", Error.c_str());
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

#include "ArdaTestValidation.h"
#include "ArdaCornellBoxPch.h"

#include "ArdaCornellBoxConfig.h"
#include "ArdaCornellBoxRenderer.h"
#include "ArdaExampleApp.h"
#include "ArdaExampleGlfwWindow.h"
#include "ArdaExampleShaders.h"

#include <limits>

ARDA_DEFINE_LOG_CATEGORY_NAMED(LogCornellBox, "CornellBox", Log);

namespace arda
{
	namespace
	{
		struct FArdaOptions
		{
			FArdaExampleCommonOptions mCommon;
			FArdaCornellBoxSettings mRenderer;

			FArdaOptions()
			{
#if defined(ARDA_CORNELL_REQUIRE_DENOISING)
				mCommon.mWindowWidth = 256;
				mCommon.mWindowHeight = 256;
#endif
			}
		};

		bool ParseOptions(int ArgumentCount, char** Arguments, FArdaOptions& Options, eastl::string& Error)
		{
			constexpr FArdaExampleOptionPolicy Policy{ArdaTestValidationEnabled, false, true, true, true};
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
				if (Argument == "--no-compaction")
				{
					Options.mRenderer.mbCompactStaticBlas = false;
				}
				else if ((Argument == "--denoise-package" || Argument == "--denoise-state-dict" ||
				             Argument == "--denoise-dump") &&
				    Index + 1 < ArgumentCount)
				{
					auto& Path = Argument == "--denoise-package" ? Options.mRenderer.mDenoisingPackage
					    : Argument == "--denoise-state-dict"     ? Options.mRenderer.mDenoisingStateDict
					                                             : Options.mRenderer.mDenoisingDumpPrefix;
					Path = Arguments[++Index];
					if (Path.empty())
					{
						Error = "Denoising path options require a nonempty value.";
						return false;
					}
				}
				else if ((Argument == "--spp" || Argument == "--samples-per-dispatch" || Argument == "--max-samples" ||
				             Argument == "--max-bounces" || Argument == "--seed") &&
				    Index + 1 < ArgumentCount)
				{
					uint32_t* Destination = &Options.mRenderer.mSeed;
					uint32_t Minimum = 0;
					uint32_t Maximum = std::numeric_limits<uint32_t>::max();
					if (Argument == "--spp" || Argument == "--samples-per-dispatch")
					{
						Destination = &Options.mRenderer.mSamplesPerDispatch;
						Minimum = 1;
						Maximum = 64;
					}
					else if (Argument == "--max-samples")
					{
						Destination = &Options.mRenderer.mMaxSamples;
						Minimum = 1;
					}
					else if (Argument == "--max-bounces")
					{
						Destination = &Options.mRenderer.mMaxBounces;
						Minimum = 1;
						Maximum = 32;
					}
					if (!ParseArdaExampleUInt(Arguments[++Index], Minimum, Maximum, *Destination))
					{
						Error = "A numeric CornellBox option is out of range.";
						return false;
					}
				}
				else if (Argument == "--exposure" && Index + 1 < ArgumentCount)
				{
					char* End = nullptr;
					const float Value = std::strtof(Arguments[++Index], &End);
					if (!End || *End != '\0' || !std::isfinite(Value) || Value <= 0.0f)
					{
						Error = "--exposure requires a positive finite number.";
						return false;
					}
					Options.mRenderer.mExposure = Value;
				}
				else
				{
					Error = "Unknown or incomplete CornellBox command-line option.";
					return false;
				}
			}
			if (!ValidateArdaExampleCommonOptions(Options.mCommon, Error))
			{
				return false;
			}
#if defined(ARDA_CORNELL_REQUIRE_DENOISING)
			if (Options.mRenderer.mDenoisingPackage.empty())
			{
				Error =
				    "CornellDenoising requires --denoise-package pointing to an exported .ardagpu model descriptor.";
				return false;
			}
#endif
			if (!Options.mRenderer.mDenoisingDumpPrefix.empty() && Options.mRenderer.mDenoisingPackage.empty())
			{
				Error = "--denoise-dump requires --denoise-package.";
				return false;
			}
			if (!Options.mRenderer.mDenoisingStateDict.empty() && Options.mRenderer.mDenoisingPackage.empty())
			{
				Error = "--denoise-state-dict requires --denoise-package.";
				return false;
			}
			return true;
		}

		int Run(int ArgumentCount, char** Arguments)
		{
			FArdaOptions Options;
			eastl::string Error;
			if (!ParseOptions(ArgumentCount, Arguments, Options, Error))
			{
				ARDA_LOG(LogCornellBox, Error, "%s", Error.c_str());
				return EXIT_FAILURE;
			}

			const std::filesystem::path ExecutableDirectory = std::filesystem::absolute(Arguments[0]).parent_path();
			if (Options.mCommon.mShaderCacheDirectory.empty())
			{
				Options.mCommon.mShaderCacheDirectory = ExecutableDirectory / ".arda-cache" / "shaders";
			}
			if (Options.mCommon.mShaderSourceDirectory.empty())
			{
				Options.mCommon.mShaderSourceDirectory = GArdaCornellBoxShaderSourceDirectory;
			}
			if (const auto Status =
			        AddShaderSourceDirectoryMapping("/ArdaTests/CornellBox", Options.mCommon.mShaderSourceDirectory);
			    !Status)
			{
				ARDA_LOG(LogCornellBox, Error, "%s", Status.mMessage.c_str());
				return EXIT_FAILURE;
			}

			FArdaExampleDiagnosticCallback Diagnostics(&LogCornellBox);
			FArdaBackendConfiguration Configuration;
			Configuration.mBackendName = Options.mCommon.mBackendName;
			Configuration.mbEnableValidation = Options.mCommon.mbValidation;
			Configuration.mMessageCallback = &Diagnostics;
			Configuration.mShaderCompilationMode = Options.mCommon.mShaderMode;
			Configuration.mShaderCacheDirectory = Options.mCommon.mShaderCacheDirectory;
			Configuration.mRequiredFeatures = {{ArdaBackendFeature::HardwareRayTracing},
			    {ArdaBackendFeature::RayTracingPipeline},
			    {ArdaBackendFeature::AccelerationStructure}};
			if (!Options.mRenderer.mDenoisingPackage.empty())
			{
				Configuration.mNativeInteropMode = EArdaNativeInteropMode::ContextSwitch;
			}

			ConfigureArdaExampleShaderCompiler();
			if (!ConfigureBackend(Configuration))
			{
				ARDA_LOG(LogCornellBox, Error, "%s", GetBackendError().c_str());
				return EXIT_FAILURE;
			}

			FArdaExampleGlfwWindow Window;
			if (!Window.Create("Ardashir - RDG Cornell Box Path Tracer",
			        Options.mCommon.mWindowWidth,
			        Options.mCommon.mWindowHeight,
			        !Options.mCommon.mbHidden,
			        Options.mCommon.mbFullscreen))
			{
				ARDA_LOG(LogCornellBox, Error, "%s", Window.GetError().c_str());
				return Options.mCommon.mbHidden ? ArdaExampleSkippedExitCode : EXIT_FAILURE;
			}

			{
				FArdaExampleBackendGuard Backend;
				const auto InitializeResult =
				    InitializeBackendForPresentation(Window, Window.GetWidth(), Window.GetHeight(), Backend.mSwapChain);
				if (InitializeResult != EArdaInitializeResult::Success)
				{
					ARDA_LOG(LogCornellBox, Error, "%s", GetBackendError().c_str());
					return GetArdaExampleInitExitCode(InitializeResult);
				}

				FArdaCornellBoxRenderer Renderer;
				if (!Renderer.Initialize(GetDevice(), Backend.mSwapChain->GetFormat(), Options.mRenderer))
				{
					ARDA_LOG(LogCornellBox, Error, "%s", Renderer.GetError().c_str());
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
					        Renderer.NotifyResize();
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
					ARDA_LOG(LogCornellBox, Error, "%s", Error.c_str());
					return EXIT_FAILURE;
				}

				if (!Renderer.SaveDenoisingImages())
				{
					ARDA_LOG(LogCornellBox, Error, "%s", Renderer.GetError().c_str());
					return EXIT_FAILURE;
				}
				ARDA_LOG(LogCornellBox,
				    Log,
				    "CornellBox completed with %u accumulated samples per pixel.",
				    Renderer.GetAccumulatedSamples());
			}
			return Diagnostics.GetErrorCount() == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
		}
	}
}

int main(int ArgumentCount, char** Arguments)
{
	return arda::Run(ArgumentCount, Arguments);
}

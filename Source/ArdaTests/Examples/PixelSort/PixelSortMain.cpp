#include "ArdaTestValidation.h"
// Pixel Sort reading guide:
//   CMakeLists.txt           -> build native CUDA entries and deploy HLSL assets
//   Public/Nodes and Private/Nodes  -> parameter schema, registration hook, launch policy
//   Private/Nodes/ArdaPixelSortKernels.cu      -> typed compiled variants and the radix algorithm
//   PixelSortRenderer.cpp   -> graph resources, node attachment and submission
//   PixelSortWindow.h/.cpp   -> minimal Win32 surface adapter and resize events
// This file connects those pieces, selects the backend/mode, and owns their lifetime.
#include "PixelSortWindow.h"
#include "PixelSortRenderer.h"
#include "Nodes/ArdaPixelSortOperand.h"
#include "ArdaExampleApp.h"
#include "ArdaExamplePaths.h"
#include "ArdaExampleShaders.h"
#include <objbase.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace arda
{
	namespace
	{
		// Default to an animated portrait window. --frames bounds a test run;
		// --time fixes the noise field for reproducible captures. Neither affects
		// which CUDA images are available: that was decided during the CMake build.
		struct FArdaOptions
		{
			FArdaExampleCommonOptions mCommon;
			EArdaNativeInteropMode mMode = EArdaNativeInteropMode::Automatic;
			uint32_t mChannel = 0, mThreshold = 48;
			float mTime = 0;
			bool mbVerify = false, mbResizeTest = false, mbFixedTime = false, mbRequireCuda = false;
			std::filesystem::path mCapture;
			std::filesystem::path mPluginPath;

			FArdaOptions()
			{
				mCommon.mBackendName = "native-d3d12";
				mCommon.mWindowWidth = 960;
				mCommon.mWindowHeight = 1200;
			}
		};

		uint32_t ParsePixelSortUInt(const char* Text)
		{
			uint32_t Value = 0;
			if (!ParseArdaExampleUInt(Text, 0, eastl::numeric_limits<uint32_t>::max(), Value))
			{
				throw std::runtime_error("Expected a nonnegative integer.");
			}
			return Value;
		}

		int Run(int Count, char** Args)
		{
			FArdaOptions O;
			constexpr FArdaExampleOptionPolicy Policy{ArdaTestValidationEnabled, true, true, false, false};
			eastl::string ParseError;
			for (int I = 1; I < Count; ++I)
			{
				const auto CommonResult =
				    TryParseArdaExampleCommonOption(Count, Args, I, O.mCommon, Policy, ParseError);
				if (CommonResult == EArdaExampleArgResult::Matched)
				{
					continue;
				}
				if (CommonResult == EArdaExampleArgResult::Error)
				{
					throw std::runtime_error(ParseError.c_str());
				}
				const std::string A = Args[I];
				const auto Next = [&]() -> std::string
				{
					if (++I >= Count)
					{
						throw std::runtime_error("Missing argument for " + A);
					}
					return Args[I];
				};
				if (A == "--verify")
				{
					O.mbVerify = true;
				}
				else if (A == "--resize-test")
				{
					O.mbResizeTest = true;
				}
				else if (A == "--channel")
				{
					O.mChannel = ParsePixelSortUInt(Next().c_str());
				}
				else if (A == "--threshold")
				{
					O.mThreshold = ParsePixelSortUInt(Next().c_str());
				}
				else if (A == "--time")
				{
					const auto Text = Next();
					size_t End = 0;
					O.mTime = std::stof(Text, &End);
					if (End != Text.size())
					{
						throw std::runtime_error("Expected a finite time in seconds.");
					}
					O.mbFixedTime = true;
				}
				else if (A == "--capture")
				{
					O.mCapture = Next();
				}
				else if (A == "--plugin")
				{
					O.mPluginPath = Next();
				}
				else if (A == "--require-cuda")
				{
					O.mbRequireCuda = true;
				}
				else if (A == "--cuda-mode")
				{
					const auto V = Next();
					if (V == "auto")
					{
						O.mMode = EArdaNativeInteropMode::Automatic;
					}
					else if (V == "context")
					{
						O.mMode = EArdaNativeInteropMode::ContextSwitch;
					}
					else if (V == "graphics")
					{
						O.mMode = EArdaNativeInteropMode::InlineGraphics;
					}
					else
					{
						throw std::runtime_error("CUDA mode must be auto, context or graphics.");
					}
				}
				else
				{
					throw std::runtime_error("Unknown option: " + A);
				}
			}
			if (O.mCommon.mbHelp)
			{
				std::puts(
				    "PixelSort [--backend d3d12|vulkan] [--plugin path/to/ArdaPixelSortPlugin.dll]\n"
				    "          [--cuda-mode auto|context|graphics] [--require-cuda] [--width N --height N]\n"
				    "  [--frames N --hidden --verify --resize-test --validation] [--channel 0|1|2 --threshold 0..255] [--time T --capture image.png]\n"
				    "--verify compares pixels with the CPU reference without native validation layers.\n"
				    "--validation explicitly enables native GPU validation and requires its debug layers.\n"
				    "C: RGB sort key, Space: pause, Tab: original, Up/Down: dark-run threshold, Esc: close. Resize to change direction.");
				return 0;
			}
			if (!O.mCommon.mWindowWidth || !O.mCommon.mWindowHeight || O.mCommon.mWindowWidth > 8192 ||
			    O.mCommon.mWindowHeight > 8192 || O.mChannel > 2 || O.mThreshold > 255 || !std::isfinite(O.mTime))
			{
				throw std::runtime_error("Use dimensions 1..8192, channel 0..2 and threshold 0..255.");
			}
			if (O.mbResizeTest && !O.mCommon.mFrameLimit)
			{
				O.mCommon.mFrameLimit = 6;
			}

			FArdaPixelSortWindow Window;
			Window.Create(O.mCommon.mWindowWidth, O.mCommon.mWindowHeight, O.mCommon.mbHidden);
			Window.mChannel = O.mChannel;
			Window.mThreshold = O.mThreshold;
			FArdaExampleDiagnosticCallback Diagnostics;

			// Configure before creating the device. Automatic mode asks the backend
			// for its qualified choice; context requests ordinary CUDA, graphics
			// requires CUDA-in-graphics. Application recording is identical for both.
			FArdaBackendConfiguration Config;
			Config.mBackendName = O.mCommon.mBackendName;
			Config.mNativeInteropMode = O.mMode;
			Config.mbEnableValidation = O.mCommon.mbValidation;
			Config.mMessageCallback = &Diagnostics;

			// Configure development policy once; node-owned shader maps use the common compiler and cache.
			const auto ExampleDirectory = GetArdaExampleDirectory();
			Config.mShaderCompilationMode = EArdaShaderCompilationMode::OnDemand;
			Config.mShaderCacheDirectory = ExampleDirectory / ".arda-cache/PixelSort";
			ConfigureArdaExampleShaderCompiler(ExampleDirectory / "ShaderCompiler/dxc.exe");

			if (!ConfigureBackend(Config))
			{
				throw std::runtime_error(GetBackendError().c_str());
			}
			{
				FArdaExampleBackendGuard Backend;

				// IArdaWindowSurface supplies an HWND or creates a VkSurfaceKHR. The
				// backend creates the presentation device/swap chain and establishes
				// CUDA interop for that graphics adapter; the app does not pick a
				// separate CUDA device or import native graphics memory itself.
				const auto Init =
				    InitializeBackendForPresentation(Window, Window.mWidth, Window.mHeight, Backend.mSwapChain);
				if (Init != EArdaInitializeResult::Success)
				{
					std::fprintf(stderr, "%s\n", GetBackendError().c_str());
					return GetArdaExampleInitExitCode(Init);
				}
				const auto Device = GetDevice();
				if (!O.mPluginPath.empty())
				{
					if (auto Status = LoadPixelSortPlugin(O.mPluginPath); !Status)
					{
						throw std::runtime_error(Status.mMessage.c_str());
					}
				}
				else if (const auto DefaultPlugin = ExampleDirectory / "ArdaPixelSortPlugin.dll";
				    std::filesystem::exists(DefaultPlugin))
				{
					if (auto Status = LoadPixelSortPlugin(DefaultPlugin); !Status)
					{
						throw std::runtime_error(Status.mMessage.c_str());
					}
				}
				const auto NativeSort = CheckPixelSortNativeSupport(Device.Get());
				if (!NativeSort &&
				    (NativeSort.mCode != EArdaRHIResult::Unsupported || O.mbRequireCuda ||
				        O.mMode != EArdaNativeInteropMode::Automatic))
				{
					std::fprintf(stderr, "%s\n", NativeSort.mMessage.c_str());
					return NativeSort.mCode == EArdaRHIResult::Unsupported ? ArdaExampleSkippedExitCode : 1;
				}

				FArdaPixelSortRenderer Renderer(Device);
				const char* Mode = "compute shader";
				eastl::string ProviderName;
				if (NativeSort)
				{
					const auto Execution = GetArdaNativeComputeRegistry().QueryExecutionMode(ArdaPixelSortOperandId,
					    {Device, EArdaRHIQueueType::Graphics, EArdaNativeComputePreference::NativeOnly},
					    &ProviderName);
					const uint64_t ComputeArch =
					    Device->GetFeatures()->GetValueOr("native-compute.cuda.compute-capability", 0);
					Mode = !ProviderName.empty() ? ProviderName.c_str() : "native plugin";
					std::printf("PixelSort: %s, %s (%s), arch %llu\n",
					    O.mCommon.mBackendName.c_str(),
					    Mode,
					    Execution && Execution.mValue == EArdaNativeExecutionMode::Direct ? "direct" : "context-switch",
					    static_cast<unsigned long long>(ComputeArch));
				}
				else
				{
					std::printf("PixelSort: %s, compute shader\n", O.mCommon.mBackendName.c_str());
				}
				auto Previous = std::chrono::steady_clock::now();
				float Time = O.mTime;
				uint32_t Frame = 0;
				while (Window.Pump())
				{
					if (O.mbResizeTest)
					{
						// Exercise real window/swap-chain resizes, both orientations,
						// all RGB keys, dark thresholds, partial tiles and multi-tile lines.
						// --verify checks the resulting pixels against the CPU oracle.
						constexpr uint32_t Sizes[][2] =
						    {{321, 197}, {197, 321}, {257, 193}, {193, 257}, {1537, 197}, {197, 1537}};
						Window.Resize(Sizes[Frame % 6][0], Sizes[Frame % 6][1]);
						if (!Window.Pump())
						{
							break;
						}
						Window.mChannel = Frame % 3;
						Window.mThreshold = (Frame % 3) * 48;
					}
					const bool Resized = Window.ConsumeResize();

					// Minimize produces a zero client extent. Suspend drawing until a
					// message arrives; reset the clock so restore does not jump in time.
					if (!Window.mWidth || !Window.mHeight)
					{
						WaitMessage();
						Previous = std::chrono::steady_clock::now();
						continue;
					}

					// Resize presentation resources here, outside the window callback.
					// Renderer.Render then attaches nodes to a fresh persistent graph, and
					// SelectKernel sees the new extent on the next dispatch. Kernel
					// registration/native compilation are not repeated when resizing.
					if (Resized)
					{
						Renderer.ReleaseFrameGraphs();
						if (!Backend.mSwapChain->Resize(Window.mWidth, Window.mHeight))
						{
							throw std::runtime_error(Backend.mSwapChain->GetError().c_str());
						}
					}
					const auto Now = std::chrono::steady_clock::now();

					// Floating-point elapsed seconds drive continuous motion in NoiseCS;
					// animation speed is independent of how many frames were rendered.
					if (!Window.mbPaused && !O.mbFixedTime)
					{
						Time += std::chrono::duration<float>(Now - Previous).count();
					}
					Previous = Now;
					char Title[256];
					const bool Vertical = Window.mHeight > Window.mWidth;
					std::snprintf(Title,
					    sizeof(Title),
					    "Pixel Sort | %s | %c channel | %s / %u threads | C: channel  Space: pause  Tab: original  Up/Down: threshold %u",
					    Mode,
					    "RGB"[Window.mChannel],
					    Vertical ? "Vertical" : "Horizontal",
					    NativeSort && Vertical ? ArdaPixelSortColumnThreads : ArdaPixelSortRowThreads,
					    Window.mThreshold);
					Window.SetTitle(Title);

					// Capture once: the last bounded frame, or the first interactive
					// frame. Tab changes presentation only; sorting continues every frame.
					const bool Last = O.mCommon.mFrameLimit ? Frame + 1 == O.mCommon.mFrameLimit : Frame == 0;
					Renderer.Render(*Backend.mSwapChain,
					    Time,
					    Window.mChannel,
					    Window.mThreshold,
					    Window.mbOriginal,
					    O.mbVerify,
					    Last ? O.mCapture : std::filesystem::path{});
					if (Diagnostics.GetErrorCount())
					{
						throw std::runtime_error("Native graphics validation reported errors.");
					}
					++Frame;
					if (O.mCommon.mFrameLimit && Frame >= O.mCommon.mFrameLimit)
					{
						break;
					}
				}

				// A bounded verification run must execute its entire frame and resize matrix.
				if (O.mCommon.mFrameLimit && Frame != O.mCommon.mFrameLimit)
				{
					throw std::runtime_error("PixelSort closed before completing the requested frames.");
				}
			}

			// Include deferred execution and resource-retirement diagnostics in the result.
			if (Diagnostics.GetErrorCount())
			{
				throw std::runtime_error("Native graphics validation reported errors during shutdown.");
			}
			return 0;
		}
	}
}

int main(int Count, char** Args)
{
	// WIC PNG encoding uses COM. Keep it initialized through all renderer work,
	// then balance successful initialization after Run's owned resources unwind.
	const auto Com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	int Result = 1;
	try
	{
		Result = arda::Run(Count, Args);
	}
	catch (const std::exception& Error)
	{
		std::fprintf(stderr, "PixelSort: %s\n", Error.what());
	}
	if (SUCCEEDED(Com))
	{
		CoUninitialize();
	}
	return Result;
}

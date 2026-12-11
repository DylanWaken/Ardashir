#pragma once

#include "ArdaMath.h"
#include "RHI/Scheduling/ArdaSwapChain.h"

#include <EASTL/algorithm.h>
#include <EASTL/string.h>

#include <chrono>
#include <cmath>
#include <cstdint>

struct GLFWwindow;

namespace arda
{
	struct FArdaCameraInput
	{
		float mForward = 0.0f;
		float mRight = 0.0f;
		float mLookX = 0.0f;
		float mLookY = 0.0f;
	};

	struct FArdaExampleFreeCamera
	{
		FArdaVector3f mPosition{};
		float mYaw = 0.0f;
		float mPitch = 0.0f;

		[[nodiscard]] FArdaVector3f GetForwardVector() const noexcept
		{
			const float CosPitch = std::cos(mPitch);
			return {std::cos(mYaw) * CosPitch, std::sin(mYaw) * CosPitch, std::sin(mPitch)};
		}

		bool Update(float Forward,
		    float Right,
		    float LookX,
		    float LookY,
		    float DeltaSeconds,
		    float LookSensitivity = 0.0025f,
		    float MoveSpeed = 1.1f,
		    float PitchLimit = 1.50f) noexcept
		{
			const bool bMoved =
			    std::abs(Forward) > 0.0f || std::abs(Right) > 0.0f || std::abs(LookX) > 0.0f || std::abs(LookY) > 0.0f;
			if (!bMoved)
			{
				return false;
			}
			mYaw += LookX * LookSensitivity;
			mPitch = eastl::clamp(mPitch - LookY * LookSensitivity, -PitchLimit, PitchLimit);
			const FArdaVector3f ForwardVector = GetForwardVector();
			const FArdaVector3f RightVector = {-std::sin(mYaw), std::cos(mYaw), 0.0f};
			const float InputLength = FArdaVector2f(Forward, Right).norm();
			if (InputLength > 1.0f)
			{
				Forward /= InputLength;
				Right /= InputLength;
			}
			const float Distance = MoveSpeed * eastl::min(DeltaSeconds, 0.1f);
			mPosition += (ForwardVector * Forward + RightVector * Right) * Distance;
			return true;
		}
	};

	class FArdaExampleGlfwWindow final : public IArdaWindowSurface
	{
	public:
		~FArdaExampleGlfwWindow();

		bool Create(const char* Title,
		    uint32_t Width,
		    uint32_t Height,
		    bool bVisible,
		    bool bFullscreen = false,
		    bool bEnableCameraInput = true);
		bool PumpMessages();
		void Close();
		bool ConsumeResize(uint32_t& Width, uint32_t& Height);
		[[nodiscard]] FArdaCameraInput ConsumeCameraInput();

		[[nodiscard]] GLFWwindow* GetHandle() const noexcept
		{
			return mWindow;
		}

		[[nodiscard]] uint32_t GetWidth() const noexcept
		{
			return mWidth;
		}

		[[nodiscard]] uint32_t GetHeight() const noexcept
		{
			return mHeight;
		}

		[[nodiscard]] const eastl::string& GetError() const noexcept
		{
			return mError;
		}

		[[nodiscard]] FArdaNativeObject GetD3D12WindowHandle() const noexcept override;
		[[nodiscard]] eastl::vector<const char*> GetVulkanInstanceExtensions() const override;
		[[nodiscard]] FArdaNativeObject CreateVulkanSurface(FArdaNativeObject VulkanInstance,
		    eastl::string& OutError) override;

	private:
		static void FramebufferSizeCallback(GLFWwindow* Window, int Width, int Height);
		static void CursorPositionCallback(GLFWwindow* Window, double X, double Y);
		static void MouseButtonCallback(GLFWwindow* Window, int Button, int Action, int Modifiers);
		static void WindowFocusCallback(GLFWwindow* Window, int Focused);
		void SetCursorCaptured(bool bCaptured);

		GLFWwindow* mWindow = nullptr;
		uint32_t mWidth = 0;
		uint32_t mHeight = 0;
		double mLastCursorX = 0.0;
		double mLastCursorY = 0.0;
		double mMouseDeltaX = 0.0;
		double mMouseDeltaY = 0.0;
		bool mbResizePending = false;
		bool mbHasCursorPosition = false;
		bool mbEnableCameraInput = false;
		bool mbCanCaptureCursor = false;
		bool mbCursorCaptured = false;
		bool mbShiftWasDown = false;
		bool mbGlfwInitialized = false;
		eastl::string mError;
	};

	template <class FnUpdate, class FnResize, class FnRender>
	bool RunArdaExampleGlfwLoop(FArdaExampleGlfwWindow& Window,
	    IArdaSwapChain& SwapChain,
	    uint32_t FrameLimit,
	    FnUpdate&& OnUpdate,
	    FnResize&& OnResize,
	    FnRender&& OnRender,
	    eastl::string& OutError)
	{
		uint32_t RenderedFrames = 0;
		auto PreviousFrameTime = std::chrono::steady_clock::now();
		while (Window.PumpMessages())
		{
			const auto FrameTime = std::chrono::steady_clock::now();
			const float DeltaSeconds = std::chrono::duration<float>(FrameTime - PreviousFrameTime).count();
			PreviousFrameTime = FrameTime;
			OnUpdate(Window.ConsumeCameraInput(), DeltaSeconds);

			uint32_t Width = 0;
			uint32_t Height = 0;
			if (Window.ConsumeResize(Width, Height))
			{
				OnResize();
				if (!SwapChain.Resize(Width, Height))
				{
					OutError = SwapChain.GetError();
					return false;
				}
			}
			if (!OnRender(SwapChain, OutError))
			{
				return false;
			}
			++RenderedFrames;
			if (FrameLimit > 0 && RenderedFrames >= FrameLimit)
			{
				break;
			}
		}
		return true;
	}
}

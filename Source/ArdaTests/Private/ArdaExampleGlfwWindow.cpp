#include "ArdaExampleGlfwWindow.h"
#include "RHI/Config/ArdaLog.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

#if defined(ARDA_TEST_WITH_VULKAN)
#include <vulkan/vulkan.h>
#endif
#include <GLFW/glfw3.h>
#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

#include <cstdio>

ARDA_DEFINE_LOG_CATEGORY_NAMED(LogArdaExampleWindow, "ArdaExampleWindow", Log);

namespace arda
{
	FArdaExampleGlfwWindow::~FArdaExampleGlfwWindow()
	{
		if (mWindow)
		{
			glfwDestroyWindow(mWindow);
		}
		if (mbGlfwInitialized)
		{
			glfwTerminate();
		}
	}

	bool FArdaExampleGlfwWindow::Create(const char* Title,
	    uint32_t Width,
	    uint32_t Height,
	    bool bVisible,
	    bool bFullscreen,
	    bool bEnableCameraInput)
	{
		glfwSetErrorCallback(
		    [](int, const char* Description)
		    {
			    ARDA_LOG(LogArdaExampleWindow, Error, "%s", Description ? Description : "");
		    });

		if (!glfwInit())
		{
			mError = "GLFW initialization failed. A desktop display server may be unavailable.";
			return false;
		}
		mbGlfwInitialized = true;
		mbEnableCameraInput = bEnableCameraInput;

		glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
		glfwWindowHint(GLFW_VISIBLE, bVisible ? GLFW_TRUE : GLFW_FALSE);
		int FullscreenX = 0;
		int FullscreenY = 0;
		if (bFullscreen)
		{
			GLFWmonitor* Monitor = glfwGetPrimaryMonitor();
			const GLFWvidmode* VideoMode = Monitor ? glfwGetVideoMode(Monitor) : nullptr;
			if (!VideoMode)
			{
				mError = "GLFW could not query the primary monitor for fullscreen mode.";
				return false;
			}
			glfwGetMonitorPos(Monitor, &FullscreenX, &FullscreenY);
			Width = static_cast<uint32_t>(VideoMode->width);
			Height = static_cast<uint32_t>(VideoMode->height);
			glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
			glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
			glfwWindowHint(GLFW_AUTO_ICONIFY, GLFW_FALSE);
		}

		mWindow = glfwCreateWindow(static_cast<int>(Width), static_cast<int>(Height), Title, nullptr, nullptr);
		if (!mWindow)
		{
			mError = "GLFW window creation failed.";
			return false;
		}
		if (bFullscreen)
		{
			glfwSetWindowPos(mWindow, FullscreenX, FullscreenY);
		}

		glfwSetWindowUserPointer(mWindow, this);
		glfwSetFramebufferSizeCallback(mWindow, FramebufferSizeCallback);
		if (mbEnableCameraInput)
		{
			glfwSetCursorPosCallback(mWindow, CursorPositionCallback);
			glfwSetMouseButtonCallback(mWindow, MouseButtonCallback);
			glfwSetWindowFocusCallback(mWindow, WindowFocusCallback);
			mbCanCaptureCursor = bVisible;
			SetCursorCaptured(bVisible);
		}

		int FramebufferWidth = 0;
		int FramebufferHeight = 0;
		glfwGetFramebufferSize(mWindow, &FramebufferWidth, &FramebufferHeight);
		mWidth = static_cast<uint32_t>(eastl::max(FramebufferWidth, 1));
		mHeight = static_cast<uint32_t>(eastl::max(FramebufferHeight, 1));
		return true;
	}

	bool FArdaExampleGlfwWindow::PumpMessages()
	{
		glfwPollEvents();
		if (mWindow && mbEnableCameraInput)
		{
			if (mbCanCaptureCursor)
			{
				const bool bShiftDown = glfwGetKey(mWindow, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
				    glfwGetKey(mWindow, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS;
				if (bShiftDown && !mbShiftWasDown)
				{
					SetCursorCaptured(false);
				}
				mbShiftWasDown = bShiftDown;
			}
			if (glfwGetKey(mWindow, GLFW_KEY_ESCAPE) == GLFW_PRESS)
			{
				glfwSetWindowShouldClose(mWindow, GLFW_TRUE);
			}
		}
		return mWindow && !glfwWindowShouldClose(mWindow);
	}

	void FArdaExampleGlfwWindow::Close()
	{
		if (mWindow)
		{
			glfwSetWindowShouldClose(mWindow, GLFW_TRUE);
		}
	}

	void FArdaExampleGlfwWindow::SetCursorCaptured(bool bCaptured)
	{
		if (!mWindow || mbCursorCaptured == bCaptured)
		{
			return;
		}
		if (bCaptured)
		{
			glfwSetInputMode(mWindow, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
			if (glfwRawMouseMotionSupported())
			{
				glfwSetInputMode(mWindow, GLFW_RAW_MOUSE_MOTION, GLFW_TRUE);
			}
		}
		else
		{
			if (glfwRawMouseMotionSupported())
			{
				glfwSetInputMode(mWindow, GLFW_RAW_MOUSE_MOTION, GLFW_FALSE);
			}
			glfwSetInputMode(mWindow, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
		}
		mbCursorCaptured = bCaptured;
		mbHasCursorPosition = false;
		mMouseDeltaX = 0.0;
		mMouseDeltaY = 0.0;
	}

	FArdaCameraInput FArdaExampleGlfwWindow::ConsumeCameraInput()
	{
		FArdaCameraInput Input;
		if (!mWindow || !mbEnableCameraInput)
		{
			return Input;
		}
		Input.mForward = (glfwGetKey(mWindow, GLFW_KEY_W) == GLFW_PRESS ? 1.0f : 0.0f) -
		    (glfwGetKey(mWindow, GLFW_KEY_S) == GLFW_PRESS ? 1.0f : 0.0f);
		Input.mRight = (glfwGetKey(mWindow, GLFW_KEY_D) == GLFW_PRESS ? 1.0f : 0.0f) -
		    (glfwGetKey(mWindow, GLFW_KEY_A) == GLFW_PRESS ? 1.0f : 0.0f);
		Input.mLookX = static_cast<float>(mMouseDeltaX);
		Input.mLookY = static_cast<float>(mMouseDeltaY);
		mMouseDeltaX = 0.0;
		mMouseDeltaY = 0.0;
		return Input;
	}

	bool FArdaExampleGlfwWindow::ConsumeResize(uint32_t& Width, uint32_t& Height)
	{
		if (!mbResizePending)
		{
			return false;
		}
		mbResizePending = false;
		Width = mWidth;
		Height = mHeight;
		return true;
	}

	FArdaNativeObject FArdaExampleGlfwWindow::GetD3D12WindowHandle() const noexcept
	{
#if defined(_WIN32)
		return FArdaNativeObject(mWindow ? glfwGetWin32Window(mWindow) : nullptr);
#else
		return FArdaNativeObject(nullptr);
#endif
	}

	eastl::vector<const char*> FArdaExampleGlfwWindow::GetVulkanInstanceExtensions() const
	{
#if defined(ARDA_TEST_WITH_VULKAN)
		uint32_t ExtensionCount = 0;
		const char** Extensions = glfwGetRequiredInstanceExtensions(&ExtensionCount);
		return Extensions && ExtensionCount ? eastl::vector<const char*>(Extensions, Extensions + ExtensionCount)
		                                    : eastl::vector<const char*>();
#else
		return {};
#endif
	}

	FArdaNativeObject FArdaExampleGlfwWindow::CreateVulkanSurface(FArdaNativeObject VulkanInstance,
	    eastl::string& OutError)
	{
#if defined(ARDA_TEST_WITH_VULKAN)
		OutError.clear();
		const VkInstance Instance = VulkanInstance.As<VkInstance>();
		if (!mWindow || Instance == VK_NULL_HANDLE)
		{
			OutError = "GLFW received an invalid window or Vulkan instance.";
			return FArdaNativeObject(nullptr);
		}
		VkSurfaceKHR Surface = VK_NULL_HANDLE;
		const VkResult Result = glfwCreateWindowSurface(Instance, mWindow, nullptr, &Surface);
		if (Result != VK_SUCCESS)
		{
			const char* GlfwError = nullptr;
			glfwGetError(&GlfwError);
			char ResultText[32];
			std::snprintf(ResultText, sizeof(ResultText), "%d", static_cast<int>(Result));
			OutError = "glfwCreateWindowSurface failed with VkResult ";
			OutError += ResultText;
			if (GlfwError && GlfwError[0] != '\0')
			{
				OutError += ": ";
				OutError += GlfwError;
			}
			return FArdaNativeObject(nullptr);
		}
#if VK_USE_64_BIT_PTR_DEFINES
		return FArdaNativeObject(Surface);
#else
		return FArdaNativeObject(static_cast<uintptr_t>(Surface));
#endif
#else
		static_cast<void>(VulkanInstance);
		OutError = "The Vulkan backend module is not linked.";
		return FArdaNativeObject(nullptr);
#endif
	}

	void FArdaExampleGlfwWindow::FramebufferSizeCallback(GLFWwindow* Window, int Width, int Height)
	{
		auto* Self = static_cast<FArdaExampleGlfwWindow*>(glfwGetWindowUserPointer(Window));
		if (Self && Width > 0 && Height > 0)
		{
			Self->mWidth = static_cast<uint32_t>(Width);
			Self->mHeight = static_cast<uint32_t>(Height);
			Self->mbResizePending = true;
		}
	}

	void FArdaExampleGlfwWindow::CursorPositionCallback(GLFWwindow* Window, double X, double Y)
	{
		auto* Self = static_cast<FArdaExampleGlfwWindow*>(glfwGetWindowUserPointer(Window));
		if (!Self)
		{
			return;
		}
		if (Self->mbCursorCaptured && Self->mbHasCursorPosition)
		{
			Self->mMouseDeltaX += X - Self->mLastCursorX;
			Self->mMouseDeltaY += Y - Self->mLastCursorY;
		}
		Self->mLastCursorX = X;
		Self->mLastCursorY = Y;
		Self->mbHasCursorPosition = true;
	}

	void FArdaExampleGlfwWindow::MouseButtonCallback(GLFWwindow* Window, int Button, int Action, int)
	{
		auto* Self = static_cast<FArdaExampleGlfwWindow*>(glfwGetWindowUserPointer(Window));
		if (Self && Self->mbCanCaptureCursor && !Self->mbCursorCaptured && Button == GLFW_MOUSE_BUTTON_LEFT &&
		    Action == GLFW_PRESS)
		{
			Self->SetCursorCaptured(true);
		}
	}

	void FArdaExampleGlfwWindow::WindowFocusCallback(GLFWwindow* Window, int Focused)
	{
		auto* Self = static_cast<FArdaExampleGlfwWindow*>(glfwGetWindowUserPointer(Window));
		if (Self && Focused == GLFW_TRUE)
		{
			Self->mbHasCursorPosition = false;
		}
	}
}

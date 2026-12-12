#include "PixelSortWindow.h"
#include <algorithm>
#include <stdexcept>

namespace arda
{
	FArdaPixelSortWindow::~FArdaPixelSortWindow()
	{
		// Main's owner ordering has already destroyed the swap chain/Vulkan surface.
		if (mWindow)
		{
			DestroyWindow(mWindow);
		}
	}

	void FArdaPixelSortWindow::Create(uint32_t Width, uint32_t Height, bool Hidden)
	{
		// Work in client-area pixels for swap-chain extents and kernel selection.
		// Account for borders so the requested image size is not the outer window size.
		SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
		WNDCLASSW Class{};
		Class.lpfnWndProc = Procedure;
		Class.hInstance = GetModuleHandleW(nullptr);
		Class.lpszClassName = L"ArdaPixelSort";
		Class.hCursor = LoadCursor(nullptr, IDC_ARROW);
		if (!RegisterClassW(&Class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
		{
			throw std::runtime_error("RegisterClass failed.");
		}
		RECT Bounds{0, 0, LONG(Width), LONG(Height)};
		AdjustWindowRect(&Bounds, WS_OVERLAPPEDWINDOW, FALSE);
		mWindow = CreateWindowExW(0,
		    Class.lpszClassName,
		    L"Pixel Sort",
		    WS_OVERLAPPEDWINDOW,
		    CW_USEDEFAULT,
		    CW_USEDEFAULT,
		    Bounds.right - Bounds.left,
		    Bounds.bottom - Bounds.top,
		    nullptr,
		    nullptr,
		    Class.hInstance,
		    this);
		if (!mWindow)
		{
			throw std::runtime_error("CreateWindow failed.");
		}
		if (!Hidden)
		{
			ShowWindow(mWindow, SW_SHOW);
		}
		RECT Client{};
		GetClientRect(mWindow, &Client);
		mWidth = Client.right;
		mHeight = Client.bottom;
		mbResize = false;
	}

	bool FArdaPixelSortWindow::Pump()
	{
		// Drain events without blocking normal animation. Main uses WaitMessage
		// only when minimized; a hidden test window still pumps and renders frames.
		MSG Message;
		while (PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
		{
			if (Message.message == WM_QUIT)
			{
				return false;
			}
			TranslateMessage(&Message);
			DispatchMessageW(&Message);
		}
		return !mbClosed;
	}

	bool FArdaPixelSortWindow::ConsumeResize()
	{
		const bool Changed = mbResize;
		mbResize = false;
		return Changed;
	}

	void FArdaPixelSortWindow::Resize(uint32_t Width, uint32_t Height)
	{
		// Used by --resize-test to trigger the same WM_SIZE path as an interactive
		// resize. This changes the native window; main handles GPU resizing later.
		RECT Bounds{0, 0, LONG(Width), LONG(Height)};
		AdjustWindowRect(&Bounds, WS_OVERLAPPEDWINDOW, FALSE);
		if (!SetWindowPos(mWindow,
		        nullptr,
		        0,
		        0,
		        Bounds.right - Bounds.left,
		        Bounds.bottom - Bounds.top,
		        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE))
		{
			throw std::runtime_error("Window resize failed.");
		}
	}

	void FArdaPixelSortWindow::SetTitle(const char* Title)
	{
		SetWindowTextA(mWindow, Title);
	}

	LRESULT CALLBACK FArdaPixelSortWindow::Procedure(HWND Window, UINT Message, WPARAM W, LPARAM L)
	{
		auto* Self = reinterpret_cast<FArdaPixelSortWindow*>(GetWindowLongPtrW(Window, GWLP_USERDATA));
		if (Message == WM_NCCREATE)
		{
			// Connect Win32's callback to the C++ instance passed to CreateWindowEx.
			Self = static_cast<FArdaPixelSortWindow*>(reinterpret_cast<CREATESTRUCTW*>(L)->lpCreateParams);
			SetWindowLongPtrW(Window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(Self));
		}
		if (!Self)
		{
			return DefWindowProcW(Window, Message, W, L);
		}

		// Defer DestroyWindow until GPU/surface teardown has completed in main.
		if (Message == WM_CLOSE)
		{
			Self->mbClosed = true;
			return 0;
		}

		// Record size only. Do not wait for the GPU or recreate textures here;
		// callbacks may run during other native window operations.
		if (Message == WM_SIZE)
		{
			Self->mWidth = LOWORD(L);
			Self->mHeight = HIWORD(L);
			Self->mbResize = true;
			return 0;
		}
		if (Message == WM_KEYDOWN)
		{
			if (W == VK_ESCAPE)
			{
				Self->mbClosed = true;
			}
			if (W == VK_UP)
			{
				Self->mThreshold = std::min(255u, Self->mThreshold + 8);
			}
			if (W == VK_DOWN)
			{
				Self->mThreshold = Self->mThreshold > 8 ? Self->mThreshold - 8 : 0;
			}
			if (!(L & (1ll << 30)))
			{
				// Toggle controls once per press; arrows above deliberately repeat.
				if (W == 'C')
				{
					Self->mChannel = (Self->mChannel + 1) % 3;
				}
				if (W == VK_SPACE)
				{
					Self->mbPaused = !Self->mbPaused;
				}
				if (W == VK_TAB)
				{
					Self->mbOriginal = !Self->mbOriginal;
				}
			}
			return 0;
		}
		return DefWindowProcW(Window, Message, W, L);
	}

	FArdaNativeWindowDesc FArdaPixelSortWindow::GetNativeWindowDesc() const noexcept
	{
		return {EArdaNativeWindowType::Win32, FArdaNativeObject(mWindow), FArdaNativeObject(GetModuleHandleW(nullptr))};
	}
}

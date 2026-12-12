/** @file ArdaSwapChain.h
 *  @brief Declares window-surface integration and presentation swap chains.
 */
#pragma once

#include "RHI/Config/ArdaBackendConfiguration.h"
#include "RHI/Interop/ArdaNativeObject.h"
#include "RHI/Resources/ArdaRHIFramebuffer.h"

#include <cstdint>
#include <EASTL/unique_ptr.h>
#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/vector.h>

namespace arda
{
	// ================================
	// Presentation hooks and window surfaces
	// ================================

	/** Application callback that can replace or augment native presentation. */
	class IArdaCustomPresent
	{
	public:
		virtual ~IArdaCustomPresent() = default;
		virtual void OnBackBufferResize(uint32_t Width, uint32_t Height) = 0;
		[[nodiscard]] virtual bool NeedsNativePresent() const noexcept = 0;

		/** Returns true when custom presentation succeeded. */
		[[nodiscard]] virtual bool Present(FArdaNativeObject BackBuffer, uint32_t Width, uint32_t Height) = 0;
		virtual void PostPresent() = 0;
	};

	/** Platform window system kind exposed to presentation backends. */
	enum class EArdaNativeWindowType : uint8_t
	{
		Unknown,
		Win32,
		Xlib,
		Xcb,
		Wayland,
		MetalLayer,
		Custom
	};

	/** Platform-neutral native window handles encoded as opaque FArdaNativeObject values. */
	struct FArdaNativeWindowDesc
	{
		/** Windowing system that produced mWindow and mDisplay. */
		EArdaNativeWindowType mType = EArdaNativeWindowType::Unknown;
		/** Native window handle (for example HWND, Window, wl_surface*, or CAMetalLayer*). */
		FArdaNativeObject mWindow;
		/** Optional display or module handle (for example HINSTANCE, Display*, or wl_display*). */
		FArdaNativeObject mDisplay;
	};

	/**
     * Bridges a platform window system to any presentation backend without exposing graphics API types.
     * Native platform handles are encoded in FArdaNativeWindowDesc.
     */
	class IArdaWindowSurface
	{
	public:
		/** Destroys the window-surface adapter. */
		virtual ~IArdaWindowSurface() = default;

		/** @return Platform-neutral native window handles for backend swap-chain creation. */
		[[nodiscard]] virtual FArdaNativeWindowDesc GetNativeWindowDesc() const noexcept = 0;

		/**
         * Optional extension point for custom platform surface integration.
         * @param ExtensionId Null-terminated extension contract identifier.
         * @return Extension interface pointer, or nullptr when unsupported.
         */
		[[nodiscard]] virtual const void* QuerySurfaceExtension(const char* ExtensionId) const noexcept
		{
			(void)ExtensionId;
			return nullptr;
		}
	};

	// ================================
	// Swap chain lifecycle
	// ================================

	/** Manages presentation images and submission for a native swap chain. */
	class IArdaSwapChain
	{
	public:
		/** Destroys the swap chain and its presentation resources. */
		virtual ~IArdaSwapChain() = default;

		/**
         * Resizes presentation resources.
         * @param Width New presentation width in pixels.
         * @param Height New presentation height in pixels.
         * @return True when the resources were resized successfully.
         */
		[[nodiscard]] virtual bool Resize(uint32_t Width, uint32_t Height) = 0;

		/**
         * Acquires the framebuffer for the next frame.
         * @param OutFramebuffer Receives the acquired framebuffer.
         * @return True when a frame was acquired successfully.
         */
		[[nodiscard]] virtual bool AcquireFrame(arda::FArdaRHIFramebufferRef& OutFramebuffer) = 0;

		/** Transitions the acquired frame for queue submission. */
		virtual void PrepareSubmit() = 0;

		/** @return True when the submitted frame was presented successfully. */
		[[nodiscard]] virtual bool Present() = 0;

		/** Installs or clears a custom-present callback. */
		virtual void SetCustomPresent(eastl::shared_ptr<IArdaCustomPresent>)
		{
		}

		/** Returns the currently installed custom-present callback. */
		[[nodiscard]] virtual eastl::shared_ptr<IArdaCustomPresent> GetCustomPresent() const
		{
			return {};
		}

		/** Blocks until pending swap-chain operations have completed. */
		virtual void WaitForIdle() noexcept = 0;

		/** @return The pixel format used by presentation images. */
		[[nodiscard]] virtual arda::EArdaRHIFormat GetFormat() const noexcept = 0;

		/** @return The current presentation width in pixels. */
		[[nodiscard]] virtual uint32_t GetWidth() const noexcept = 0;

		/** @return The current presentation height in pixels. */
		[[nodiscard]] virtual uint32_t GetHeight() const noexcept = 0;

		/** @return The most recent swap-chain error message. */
		[[nodiscard]] virtual const eastl::string& GetError() const noexcept = 0;
	};
}

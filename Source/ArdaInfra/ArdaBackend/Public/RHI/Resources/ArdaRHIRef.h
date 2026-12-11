/** @file ArdaRHIRef.h
 * Defines the intrusive smart-reference type used to retain RHI objects.
 */

#pragma once
#include <EASTL/type_traits.h>
#include <EASTL/utility.h>

#include "RHI/Resources/ArdaRHIFwd.h"

#include <cstddef>

namespace arda
{
	// ================================
	// Intrusive RHI references
	// ================================

	/** Intrusive smart reference that retains RHI objects through AddRef and Release. */
	template <typename T>
	class TArdaRHIRef
	{
	public:
		// ================================
		// Construction and destruction
		// ================================

		/** Constructs an empty or retained RHI object reference. */
		constexpr TArdaRHIRef() noexcept = default;

		/** Constructs an empty or retained RHI object reference. */
		constexpr TArdaRHIRef(std::nullptr_t) noexcept
		{
		}

		explicit TArdaRHIRef(T* Pointer) noexcept
		    : mPointer(Pointer)
		{
			AddRef();
		}

		TArdaRHIRef(const TArdaRHIRef& Other) noexcept
		    : mPointer(Other.mPointer)
		{
			AddRef();
		}

		template <typename U, typename = eastl::enable_if_t<eastl::is_convertible_v<U*, T*>>>
		TArdaRHIRef(const TArdaRHIRef<U>& Other) noexcept
		    : mPointer(Other.Get())
		{
			AddRef();
		}

		TArdaRHIRef(TArdaRHIRef&& Other) noexcept
		    : mPointer(Other.Detach())
		{
		}

		template <typename U, typename = eastl::enable_if_t<eastl::is_convertible_v<U*, T*>>>
		TArdaRHIRef(TArdaRHIRef<U>&& Other) noexcept
		    : mPointer(Other.Detach())
		{
		}

		/** Releases the retained RHI object. */
		~TArdaRHIRef()
		{
			Release();
		}

		// ================================
		// Assignment
		// ================================

		TArdaRHIRef& operator=(const TArdaRHIRef& Other) noexcept
		{
			TArdaRHIRef Copy(Other);
			Swap(Copy);
			return *this;
		}

		TArdaRHIRef& operator=(TArdaRHIRef&& Other) noexcept
		{
			TArdaRHIRef Moved(eastl::move(Other));
			Swap(Moved);
			return *this;
		}

		TArdaRHIRef& operator=(std::nullptr_t) noexcept
		{
			Reset();
			return *this;
		}

		// ================================
		// Pointer access
		// ================================

		[[nodiscard]] T* Get() const noexcept
		{
			return mPointer;
		}

		[[nodiscard]] T* operator->() const noexcept
		{
			return mPointer;
		}

		[[nodiscard]] T& operator*() const noexcept
		{
			return *mPointer;
		}

		/**
         * Tests whether this reference holds an object.
         * @return True when the reference or result is valid; otherwise false.
         */
		[[nodiscard]] explicit operator bool() const noexcept
		{
			return mPointer != nullptr;
		}

		// ================================
		// Ownership changes
		// ================================

		void Reset(T* Pointer = nullptr) noexcept
		{
			TArdaRHIRef Replacement(Pointer);
			Swap(Replacement);
		}

		[[nodiscard]] T* Detach() noexcept
		{
			T* Result = mPointer;
			mPointer = nullptr;
			return Result;
		}

		void Swap(TArdaRHIRef& Other) noexcept
		{
			eastl::swap(mPointer, Other.mPointer);
		}

		// ================================
		// Reference comparison
		// ================================

		friend bool operator==(const TArdaRHIRef& A, const TArdaRHIRef& B) noexcept
		{
			return A.mPointer == B.mPointer;
		}

		friend bool operator!=(const TArdaRHIRef& A, const TArdaRHIRef& B) noexcept
		{
			return !(A == B);
		}

	private:
		// ================================
		// Reference counting
		// ================================

		/** Performs the add operation. */
		void AddRef() noexcept
		{
			if (mPointer)
			{
				mPointer->AddRef();
			}
		}

		/** Performs the release operation. */
		void Release() noexcept
		{
			if (mPointer)
			{
				mPointer->Release();
			}
		}

		/** Stores the pointer. */
		T* mPointer = nullptr;
	};
}

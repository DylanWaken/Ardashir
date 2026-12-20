#pragma once

#include "ArdaGpuTimestamp.h"
#include "RHI/Config/ArdaAssert.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeDevice.h"
#include "RHI/Resources/ArdaRHISubresources.h"
#include "RHI/Scheduling/ArdaSwapChain.h"

#include <EASTL/algorithm.h>
#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/vector.h>

#include <cstdint>
#include <mutex>

namespace arda::backend_detail
{
	template <typename T>
	[[nodiscard]] T* As(const FArdaProviderObjectRef& Object) noexcept
	{
		ARDA_CHECK(Object != nullptr);
		return static_cast<T*>(Object.get());
	}

	template <typename T>
	[[nodiscard]] T* AsOrNull(const FArdaProviderObjectRef& Object) noexcept
	{
		return static_cast<T*>(Object.get());
	}

	template <typename T>
	[[nodiscard]] TArdaRHIResult<T> Fail(FArdaRHIStatus Status)
	{
		return {{}, eastl::move(Status)};
	}

	[[nodiscard]] constexpr bool IsBufferBindingType(EArdaRHIBindingType Type) noexcept
	{
		switch (Type)
		{
		case EArdaRHIBindingType::TypedBufferSRV:
		case EArdaRHIBindingType::TypedBufferUAV:
		case EArdaRHIBindingType::StructuredBufferSRV:
		case EArdaRHIBindingType::StructuredBufferUAV:
		case EArdaRHIBindingType::RawBufferSRV:
		case EArdaRHIBindingType::RawBufferUAV:
		case EArdaRHIBindingType::ConstantBuffer:
		case EArdaRHIBindingType::VolatileConstantBuffer:
			return true;
		default:
			return false;
		}
	}

	[[nodiscard]] constexpr bool IsTextureBindingType(EArdaRHIBindingType Type) noexcept
	{
		return Type == EArdaRHIBindingType::TextureSRV || Type == EArdaRHIBindingType::TextureUAV;
	}

	constexpr uint64_t ArdaQueueSubmissionShift = 60;
	constexpr uint64_t ArdaQueueSubmissionValueMask = (uint64_t{1} << ArdaQueueSubmissionShift) - 1;

	[[nodiscard]] constexpr uint64_t EncodeQueueSubmission(EArdaRHIQueueType Queue, uint64_t Value) noexcept
	{
		return (static_cast<uint64_t>(GetArdaRHIQueueIndex(Queue)) << ArdaQueueSubmissionShift) |
		    (Value & ArdaQueueSubmissionValueMask);
	}

	[[nodiscard]] constexpr uint32_t DecodeQueueSubmissionQueue(uint64_t Token) noexcept
	{
		return static_cast<uint32_t>(Token >> ArdaQueueSubmissionShift);
	}

	[[nodiscard]] constexpr uint64_t DecodeQueueSubmissionValue(uint64_t Token) noexcept
	{
		return Token & ArdaQueueSubmissionValueMask;
	}

	[[nodiscard]] inline size_t TextureSubresourceIndex(const FArdaRHITextureDesc& Desc,
	    uint32_t MipLevel,
	    uint32_t ArraySlice,
	    uint32_t Plane) noexcept
	{
		return static_cast<size_t>(Plane) * Desc.mMipLevels * Desc.mArraySize +
		    static_cast<size_t>(ArraySlice) * Desc.mMipLevels + MipLevel;
	}

	[[nodiscard]] inline size_t TextureSubresourceCount(const FArdaRHITextureDesc& Desc) noexcept
	{
		return static_cast<size_t>(Desc.mMipLevels) * Desc.mArraySize * GetArdaRHIFormatPlaneCount(Desc.mFormat);
	}

	inline void AppendDiagnosticMarker(eastl::vector<eastl::string>& Markers,
	    bool& bTruncated,
	    const char* Name,
	    size_t MaxLength = 1024)
	{
		if (!Name)
		{
			return;
		}
		size_t Length = 0;
		while (Length < MaxLength && Name[Length])
		{
			++Length;
		}
		bTruncated |= Length == MaxLength;
		if (Markers.size() == ArdaRHIMaxDiagnosticEntries)
		{
			Markers.erase(Markers.begin());
			bTruncated = true;
		}
		Markers.emplace_back(Name, Length);
	}

	struct FArdaAccelStructTracking
	{
		EArdaRHIResourceState mState = EArdaRHIResourceState::AccelStructRead;
		EArdaRHIAccelStructBuildState mBuildState = EArdaRHIAccelStructBuildState::Unbuilt;
		// State-only command lists must not republish an earlier lifecycle snapshot.
		bool mbLifecycleWritten = false;
	};

	template <typename TMap, typename TResource>
	[[nodiscard]] FArdaAccelStructTracking ReadTrackedAccelStructState(const TMap& Map, TResource* Resource)
	{
		if (const auto Existing = Map.find(Resource); Existing != Map.end())
		{
			return Existing->second;
		}
		std::lock_guard<std::mutex> Lock(Resource->mStateMutex);
		return {Resource->mAbstractState, Resource->mBuildState, false};
	}

	class FArdaFreeListAllocator
	{
	public:
		struct FArdaRange
		{
			uint32_t mOffset = 0;
			uint32_t mCount = 0;
		};

		void Reset(uint32_t Capacity)
		{
			mFreeRanges.clear();
			mActiveCount = 0;
			if (Capacity > 0)
			{
				mFreeRanges.push_back({0, Capacity});
			}
		}

		[[nodiscard]] bool Allocate(uint32_t Count, uint32_t& OutOffset)
		{
			if (!Count)
			{
				return false;
			}
			for (auto It = mFreeRanges.begin(); It != mFreeRanges.end(); ++It)
			{
				if (It->mCount < Count)
				{
					continue;
				}
				OutOffset = It->mOffset;
				It->mOffset += Count;
				It->mCount -= Count;
				if (!It->mCount)
				{
					mFreeRanges.erase(It);
				}
				mActiveCount += Count;
				return true;
			}
			return false;
		}

		void Free(uint32_t Offset, uint32_t Count) noexcept
		{
			if (!Count)
			{
				return;
			}
			const FArdaRange Released{Offset, Count};
			auto Position = eastl::lower_bound(mFreeRanges.begin(),
			    mFreeRanges.end(),
			    Released,
			    [](const FArdaRange& Left, const FArdaRange& Right)
			    {
				    return Left.mOffset < Right.mOffset;
			    });
			Position = mFreeRanges.insert(Position, Released);
			if (Position != mFreeRanges.begin())
			{
				auto Previous = Position - 1;
				if (Previous->mOffset + Previous->mCount == Position->mOffset)
				{
					Previous->mCount += Position->mCount;
					mFreeRanges.erase(Position);
					Position = Previous;
				}
			}
			const auto Next = Position + 1;
			if (Next != mFreeRanges.end() && Position->mOffset + Position->mCount == Next->mOffset)
			{
				Position->mCount += Next->mCount;
				mFreeRanges.erase(Next);
			}
			mActiveCount = Count <= mActiveCount ? mActiveCount - Count : 0;
		}

		[[nodiscard]] size_t GetActiveCount() const noexcept
		{
			return mActiveCount;
		}

	private:
		eastl::vector<FArdaRange> mFreeRanges;
		size_t mActiveCount = 0;
	};

	enum class EArdaTimerQueryState : uint8_t
	{
		Idle,
		Recording,
		Recorded,
		Submitted,
		Complete
	};

	template <typename Derived>
	class TArdaTimerQueryBase : public IArdaProviderObject
	{
	public:
		template <typename... Args>
		[[nodiscard]] FArdaRHIStatus Begin(const void* RecordingOwner, Args&&... Extra)
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			if (mState != EArdaTimerQueryState::Idle)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "The GPU timer query must be reset before reuse.");
			}
			if (auto Status = static_cast<Derived*>(this)->RecordBeginLocked(eastl::forward<Args>(Extra)...); !Status)
			{
				return Status;
			}
			mRecordingOwner = RecordingOwner;
			mState = EArdaTimerQueryState::Recording;
			return {};
		}

		template <typename... Args>
		[[nodiscard]] FArdaRHIStatus End(const void* RecordingOwner, Args&&... Extra)
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			if (mState != EArdaTimerQueryState::Recording || mRecordingOwner != RecordingOwner)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "The GPU timer query was not begun on this command list.");
			}
			static_cast<Derived*>(this)->RecordEndLocked(eastl::forward<Args>(Extra)...);
			mState = EArdaTimerQueryState::Recorded;
			return {};
		}

		[[nodiscard]] bool IsReadyForSubmission(const void* RecordingOwner) const
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			return mState == EArdaTimerQueryState::Recorded && mRecordingOwner == RecordingOwner;
		}

		template <typename... Args>
		void MarkSubmitted(const void* RecordingOwner, uint64_t Value, Args&&... Extra)
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			if (mState != EArdaTimerQueryState::Recorded || mRecordingOwner != RecordingOwner)
			{
				return;
			}
			mRecordingOwner = nullptr;
			mCompletionValue = Value;
			static_cast<Derived*>(this)->OnSubmittedLocked(eastl::forward<Args>(Extra)...);
			mState = EArdaTimerQueryState::Submitted;
		}

		void CancelRecording(const void* RecordingOwner)
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			if (mRecordingOwner == RecordingOwner &&
			    (mState == EArdaTimerQueryState::Recording || mState == EArdaTimerQueryState::Recorded))
			{
				mRecordingOwner = nullptr;
				mState = EArdaTimerQueryState::Idle;
			}
		}

		[[nodiscard]] TArdaRHIResult<bool> Poll()
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			return static_cast<Derived*>(this)->PollLocked();
		}

		[[nodiscard]] TArdaRHIResult<float> GetSeconds()
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			const auto Complete = static_cast<Derived*>(this)->PollLocked();
			if (!Complete)
			{
				return {0.f, Complete.mStatus};
			}
			if (!Complete.mValue)
			{
				return {0.f,
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "The GPU timer query has not completed.")};
			}
			return static_cast<Derived*>(this)->ReadSecondsLocked();
		}

		[[nodiscard]] FArdaRHIStatus Reset()
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			const auto Complete = static_cast<Derived*>(this)->PollLocked();
			if (!Complete)
			{
				return Complete.mStatus;
			}
			if (mState == EArdaTimerQueryState::Recording || mState == EArdaTimerQueryState::Recorded ||
			    mState == EArdaTimerQueryState::Submitted)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "The GPU timer query is still in use.");
			}
			mRecordingOwner = nullptr;
			mCompletionValue = 0;
			mSeconds = 0.f;
			static_cast<Derived*>(this)->OnResetLocked();
			mState = EArdaTimerQueryState::Idle;
			return {};
		}

	protected:
		mutable std::mutex mMutex;
		const void* mRecordingOwner = nullptr;
		uint64_t mCompletionValue = 0;
		float mSeconds = 0.f;
		EArdaTimerQueryState mState = EArdaTimerQueryState::Idle;
	};

	enum class EArdaCustomPresentOutcome : uint8_t
	{
		ContinueNative,
		Handled,
		Failed
	};

	class FArdaSwapChainBase : public IArdaSwapChain
	{
	public:
		FArdaSwapChainBase(eastl::shared_ptr<IArdaGraphicsRuntimeDevice> ProviderDevice,
		    FArdaRHIDeviceRef ArdaDevice,
		    uint32_t Width,
		    uint32_t Height,
		    EArdaRHIFormat Format = EArdaRHIFormat::BGRA8UNorm)
		    : mProviderDevice(eastl::move(ProviderDevice)),
		      mArdaDevice(eastl::move(ArdaDevice)),
		      mFormat(Format),
		      mWidth(Width),
		      mHeight(Height)
		{
		}

		void PrepareSubmit() override
		{
		}

		void SetCustomPresent(eastl::shared_ptr<IArdaCustomPresent> Present) override
		{
			mCustomPresent = eastl::move(Present);
			if (mCustomPresent)
			{
				mCustomPresent->OnBackBufferResize(mWidth, mHeight);
			}
		}

		eastl::shared_ptr<IArdaCustomPresent> GetCustomPresent() const override
		{
			return mCustomPresent;
		}

		void WaitForIdle() noexcept override
		{
			if (mProviderDevice)
			{
				(void)mProviderDevice->WaitForIdle();
			}
		}

		EArdaRHIFormat GetFormat() const noexcept override
		{
			return mFormat;
		}

		uint32_t GetWidth() const noexcept override
		{
			return mWidth;
		}

		uint32_t GetHeight() const noexcept override
		{
			return mHeight;
		}

		const eastl::string& GetError() const noexcept override
		{
			return mError;
		}

	protected:
		void NotifyCustomPresentResize()
		{
			if (mCustomPresent)
			{
				mCustomPresent->OnBackBufferResize(mWidth, mHeight);
			}
		}

		EArdaCustomPresentOutcome RunCustomPresent(const FArdaRHITextureRef& Texture, const char* FailMessage)
		{
			if (!mCustomPresent)
			{
				return EArdaCustomPresentOutcome::ContinueNative;
			}
			const auto Identity =
			    FArdaNativeObject(reinterpret_cast<uintptr_t>(Texture ? Texture->GetPhysicalIdentity() : nullptr));
			if (!mCustomPresent->Present(Identity, mWidth, mHeight))
			{
				mError = FailMessage;
				return EArdaCustomPresentOutcome::Failed;
			}
			if (!mCustomPresent->NeedsNativePresent())
			{
				mCustomPresent->PostPresent();
				mError.clear();
				return EArdaCustomPresentOutcome::Handled;
			}
			return EArdaCustomPresentOutcome::ContinueNative;
		}

		void PostCustomPresent()
		{
			if (mCustomPresent)
			{
				mCustomPresent->PostPresent();
			}
		}

		bool ImportSwapChainImage(uintptr_t NativeHandle,
		    const char* NativeTypeName,
		    EArdaRHIResourceState InitialState,
		    const char* DebugName,
		    FArdaRHITextureRef& OutTexture,
		    FArdaRHIFramebufferRef& OutFramebuffer)
		{
			FArdaRHINativeTextureImportDesc Import;
			Import.mNativeObject = NativeHandle;
			Import.mNativeTypeName = NativeTypeName ? NativeTypeName : "";
			Import.mOwnership = EArdaRHINativeOwnership::Borrowed;
			Import.mInitialState = InitialState;
			Import.mTexture.mWidth = mWidth;
			Import.mTexture.mHeight = mHeight;
			Import.mTexture.mFormat = mFormat;
			Import.mTexture.mUsage = EArdaRHITextureUsage::RenderTarget;
			Import.mTexture.mInitialState = InitialState;
			Import.mTexture.mbKeepInitialState = true;
			Import.mTexture.mDebugName = DebugName;
			auto Texture = mArdaDevice->ImportNativeTexture(Import);
			if (!Texture)
			{
				mError = Texture.mStatus.mMessage;
				return false;
			}
			FArdaRHIFramebufferDesc FramebufferDesc;
			FramebufferDesc.mColorAttachments.push_back({Texture.mValue, {}});
			auto Framebuffer = mArdaDevice->CreateFramebuffer(FramebufferDesc);
			if (!Framebuffer)
			{
				mError = Framebuffer.mStatus.mMessage;
				return false;
			}
			OutTexture = eastl::move(Texture.mValue);
			OutFramebuffer = eastl::move(Framebuffer.mValue);
			return true;
		}

		eastl::shared_ptr<IArdaGraphicsRuntimeDevice> mProviderDevice;
		FArdaRHIDeviceRef mArdaDevice;
		EArdaRHIFormat mFormat = EArdaRHIFormat::BGRA8UNorm;
		uint32_t mWidth = 0;
		uint32_t mHeight = 0;
		eastl::shared_ptr<IArdaCustomPresent> mCustomPresent;
		eastl::string mError;
	};
}

/** @file ArdaComputeOperand.h
 * Single Source of Truth Operand contract binding required Runtime Extension ID(s),
 * required Kernel ID, resource slots, parameter ABI layout, and optional fallbacks.
 */
#pragma once

#include "NativeCompute/ArdaComputeKernelExtension.h"
#include "NativeCompute/ArdaComputeTypes.h"

#include <EASTL/string.h>
#include <EASTL/utility.h>
#include <EASTL/vector.h>

#include <initializer_list>

namespace arda
{
	/**
	 * Single Source of Truth description of an executable compute operand.
	 *
	 * Every operand explicitly declares:
	 *  - mRequiredRuntimeIds: ordered Runtime Extension ID(s) that may execute this operand
	 *    (for example {"cuda-in-graphics", "cuda"} or {"nvapi"}).
	 *  - mRequiredKernelId: exact kernel identifier in FArdaComputeKernelRegistry.
	 *  - mResources / mLayout / mGraphicsStates: canonical resource and ABI contract.
	 *  - mShaderFallbacks: optional portable RHI fallbacks when native execution is unavailable.
	 *
	 * Supports both plain field assignment and a concise fluent builder syntax.
	 */
	struct FArdaComputeOperand
	{
		/** Unique stable operand identifier (for example "PixelSort.Radix", "Example.CiG.Fill"). */
		eastl::string mId;
		/** Optional human-readable display name. */
		eastl::string mDisplayName;
		/** Optional short description. */
		eastl::string mDescription;
		/** Discovery tags describing what this operand does (e.g. "buffer-fill", "pixel-sort"). */
		eastl::vector<eastl::string> mFunctionalities;

		/**
		 * Required Runtime Extension identifier(s) in priority order
		 * (for example {"cuda-in-graphics", "cuda"} or {"nvapi"}).
		 * Mandatory whenever native execution can be selected (mPreference != ShaderOnly).
		 */
		eastl::vector<eastl::string> mRequiredRuntimeIds;

		/**
		 * Required Kernel identifier resolved dynamically from FArdaComputeKernelRegistry.
		 * Mandatory whenever native execution can be selected (mPreference != ShaderOnly).
		 */
		eastl::string mRequiredKernelId;

		/** Optional ABI signature verified against the loaded kernel's mSignature. */
		eastl::string mExpectedKernelSignature;

		/** Default native vs portable shader routing preference for this operand. */
		EArdaComputePreference mPreference = EArdaComputePreference::PreferNative;

		/** Graphics-domain resource slots in binding order. */
		eastl::vector<FArdaComputeResourceSlot> mResources;
		/** Optional native-domain resource slots when converting types (empty means match mResources). */
		eastl::vector<FArdaComputeResourceSlot> mNativeResources;
		/** Optional expected graphics RHI states per resource slot (defaults to UnorderedAccess). */
		eastl::vector<EArdaRHIResourceState> mGraphicsStates;

		/** Packed parameter byte size (kept in sync with mLayout.mParameterSize). */
		size_t mParameterSize = 0;
		/** Packed parameter ABI layout (required when invoking via RDG or runtime-patched kernels). */
		FArdaComputeKernelLayout mLayout;

		/** Allow the selected Runtime Extension's default staging when custom converters are omitted. */
		bool mbUseRuntimeDefaultConversions = true;
		/** Require explicit custom mGraphicsToNative/mNativeToGraphics converters for native dispatch. */
		bool mbRequiresRegisteredConversions = false;

		/** Optional host-side invocation validator. */
		FArdaComputeInvocationValidator mValidate;
		/** Optional custom graphics->native resource converter. */
		FArdaComputeResourceConversionFn mGraphicsToNative;
		/** Optional custom native->graphics resource converter. */
		FArdaComputeResourceConversionFn mNativeToGraphics;

		/** Unified list of host-registered portable shader fallbacks (tried in order). */
		eastl::vector<FArdaComputeShaderFallback> mShaderFallbacks;

		FArdaComputeOperand() = default;

		/** Constructs an operand with its stable identifier for fluent chaining. */
		explicit FArdaComputeOperand(eastl::string Id)
		    : mId(eastl::move(Id))
		{
		}

		/**
		 * Builds a complete, ready-to-register operand directly from a loaded kernel descriptor
		 * with explicit required Runtime Extension ID(s).
		 */
		[[nodiscard]] static FArdaComputeOperand FromKernel(const FArdaComputeKernelDesc& Kernel,
		    eastl::vector<eastl::string> RequiredRuntimeIds = {},
		    eastl::string OperandId = {})
		{
			FArdaComputeOperand Op;
			Op.mId = OperandId.empty() ? Kernel.mKernelId : eastl::move(OperandId);
			Op.mDisplayName = Kernel.mDisplayName;
			Op.mDescription = Kernel.mDescription;
			Op.mFunctionalities = Kernel.mFunctionalities;
			Op.mRequiredRuntimeIds =
			    RequiredRuntimeIds.empty() ? Kernel.mSupportedRuntimeIds : eastl::move(RequiredRuntimeIds);
			Op.mRequiredKernelId = Kernel.mKernelId;
			Op.mExpectedKernelSignature = Kernel.mSignature;
			Op.mResources = Kernel.mResources;
			Op.mNativeResources = Kernel.mNativeResources;
			Op.mGraphicsStates = Kernel.mGraphicsStates;
			Op.mLayout = Kernel.mLayout;
			Op.mParameterSize = Kernel.mLayout.mParameterSize;
			Op.mbUseRuntimeDefaultConversions = Kernel.mbUseRuntimeDefaultConversions;
			return Op;
		}

		/** Requires a single Runtime Extension ID (replaces any prior list). */
		FArdaComputeOperand& RequireRuntime(eastl::string RuntimeId)
		{
			mRequiredRuntimeIds.clear();
			mRequiredRuntimeIds.push_back(eastl::move(RuntimeId));
			return *this;
		}

		/** Requires one of the listed Runtime Extension IDs in priority order. */
		FArdaComputeOperand& RequireRuntimes(std::initializer_list<const char*> RuntimeIds)
		{
			mRequiredRuntimeIds.clear();
			for (const char* Id : RuntimeIds)
			{
				if (Id)
				{
					mRequiredRuntimeIds.push_back(Id);
				}
			}
			return *this;
		}

		/** Requires one of the listed Runtime Extension IDs in priority order. */
		FArdaComputeOperand& RequireRuntimes(eastl::vector<eastl::string> RuntimeIds)
		{
			mRequiredRuntimeIds = eastl::move(RuntimeIds);
			return *this;
		}

		/** Declares the required Kernel ID and optional ABI signature. */
		FArdaComputeOperand& RequireKernel(eastl::string KernelId, eastl::string ExpectedSignature = {})
		{
			mRequiredKernelId = eastl::move(KernelId);
			mExpectedKernelSignature = eastl::move(ExpectedSignature);
			return *this;
		}

		/** Sets default route preference (PreferNative, NativeOnly, PreferShader, ShaderOnly). */
		FArdaComputeOperand& WithPreference(EArdaComputePreference Preference) noexcept
		{
			mPreference = Preference;
			return *this;
		}

		/** Sets display name and optional description. */
		FArdaComputeOperand& WithMetadata(eastl::string DisplayName, eastl::string Description = {})
		{
			mDisplayName = eastl::move(DisplayName);
			mDescription = eastl::move(Description);
			return *this;
		}

		/** Adds one or more functionality discovery tags. */
		FArdaComputeOperand& WithFunctionalities(std::initializer_list<const char*> Tags)
		{
			for (const char* Tag : Tags)
			{
				if (Tag)
				{
					mFunctionalities.push_back(Tag);
				}
			}
			return *this;
		}

		/** Adds a graphics-domain buffer resource slot. */
		FArdaComputeOperand& AddBuffer(eastl::string Name,
		    EArdaComputeAccess Access,
		    EArdaRHIResourceState State = EArdaRHIResourceState::UnorderedAccess,
		    eastl::string Category = {})
		{
			mResources.push_back(
			    {eastl::move(Name), EArdaRHIResourceType::Buffer, Access, EArdaRHIFormat::Unknown, eastl::move(Category)});
			mGraphicsStates.push_back(State);
			return *this;
		}

		/** Adds a graphics-domain texture resource slot. */
		FArdaComputeOperand& AddTexture(eastl::string Name,
		    EArdaComputeAccess Access,
		    EArdaRHIFormat Format = EArdaRHIFormat::Unknown,
		    EArdaRHIResourceState State = EArdaRHIResourceState::UnorderedAccess,
		    eastl::string Category = {})
		{
			mResources.push_back({eastl::move(Name), EArdaRHIResourceType::Texture, Access, Format, eastl::move(Category)});
			mGraphicsStates.push_back(State);
			return *this;
		}

		/** Adds a buffer slot AND its matching 64-bit pointer argument in mLayout. */
		FArdaComputeOperand& AddBufferArg(eastl::string Name,
		    EArdaComputeAccess Access,
		    size_t Offset,
		    EArdaRHIResourceState State = EArdaRHIResourceState::UnorderedAccess,
		    eastl::string Category = {})
		{
			mLayout.mArguments.push_back({Name, Offset, sizeof(uint64_t), alignof(uint64_t), EArdaComputeArgumentKind::Buffer});
			return AddBuffer(eastl::move(Name), Access, State, eastl::move(Category));
		}

		/** Adds a texture slot AND its matching 64-bit surface argument in mLayout. */
		FArdaComputeOperand& AddSurfaceArg(eastl::string Name,
		    EArdaComputeAccess Access,
		    size_t Offset,
		    EArdaRHIFormat Format = EArdaRHIFormat::Unknown,
		    EArdaRHIResourceState State = EArdaRHIResourceState::UnorderedAccess,
		    eastl::string Category = {})
		{
			mLayout.mArguments.push_back(
			    {Name, Offset, sizeof(uint64_t), alignof(uint64_t), EArdaComputeArgumentKind::Surface});
			return AddTexture(eastl::move(Name), Access, Format, State, eastl::move(Category));
		}

		/** Adds a scalar parameter entry in mLayout. */
		FArdaComputeOperand& AddScalarArg(eastl::string Name, size_t Offset, size_t Size, size_t Alignment)
		{
			mLayout.mArguments.push_back({eastl::move(Name), Offset, Size, Alignment, EArdaComputeArgumentKind::Value});
			return *this;
		}

		/** Sets packed parameter size (and layout size/alignment). */
		FArdaComputeOperand& SetParameterLayout(size_t ByteSize, size_t Alignment = 8) noexcept
		{
			mParameterSize = ByteSize;
			mLayout.mParameterSize = ByteSize;
			mLayout.mParameterAlignment = Alignment;
			return *this;
		}

		/** Attaches a host-side invocation validator. */
		FArdaComputeOperand& WithValidator(FArdaComputeInvocationValidator Validator)
		{
			mValidate = eastl::move(Validator);
			return *this;
		}

		/** Attaches custom graphics<->native resource conversion hooks. */
		FArdaComputeOperand& WithConversions(FArdaComputeResourceConversionFn GraphicsToNative,
		    FArdaComputeResourceConversionFn NativeToGraphics)
		{
			mGraphicsToNative = eastl::move(GraphicsToNative);
			mNativeToGraphics = eastl::move(NativeToGraphics);
			return *this;
		}

		/** Appends a portable shader fallback. */
		FArdaComputeOperand& WithShaderFallback(EArdaComputeRoute Route,
		    eastl::function<TArdaRHIResult<FArdaComputeWorkRef>(const FArdaComputeContext&,
		        const FArdaComputeInvocation&)> Prepare,
		    eastl::string ShaderFormat = {},
		    eastl::string FallbackId = {})
		{
			mShaderFallbacks.push_back({Route, eastl::move(Prepare), eastl::move(ShaderFormat), eastl::move(FallbackId)});
			return *this;
		}

		/** Returns true when this operand requires native Runtime/Kernel execution. */
		[[nodiscard]] bool NeedsNativeKernel() const noexcept
		{
			return mPreference != EArdaComputePreference::ShaderOnly &&
			    (!mRequiredKernelId.empty() || !mRequiredRuntimeIds.empty());
		}
	};

	/** Returns true when Operand specifies custom graphics<->native conversion callbacks. */
	[[nodiscard]] inline bool HasArdaComputeResourceConversions(const FArdaComputeOperand& Operand) noexcept
	{
		return static_cast<bool>(Operand.mGraphicsToNative) || static_cast<bool>(Operand.mNativeToGraphics);
	}

	/** Configures Operand to require direct resource handoff (no staging copies). */
	void UseArdaComputeDirectResources(FArdaComputeOperand& Operand);
}

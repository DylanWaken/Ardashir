/** @file ArdaComputeTypes.h
 * Core value types, launch descriptors, resource slots, invocations, and fluent helpers
 * shared across Runtime Extensions, Kernel Extensions, and Operands.
 */
#pragma once

#include "RHI/Config/ArdaRHIStatus.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Resources/ArdaComputeAccess.h"
#include "RHI/Resources/ArdaRHIBuffer.h"
#include "RHI/Resources/ArdaRHIFormat.h"
#include "RHI/Resources/ArdaRHIResource.h"
#include "RHI/Resources/ArdaRHITexture.h"
#include "RHI/Scheduling/ArdaRHICommandList.h"
#include "RHI/Scheduling/ArdaRHIQueueTypes.h"

#include <EASTL/array.h>
#include <EASTL/functional.h>
#include <EASTL/shared_ptr.h>
#include <EASTL/string.h>
#include <EASTL/type_traits.h>
#include <EASTL/utility.h>
#include <EASTL/vector.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace arda
{
	class IArdaComputeRuntimeExtension;

	// ================================
	// Well-known built-in runtime IDs and resource categories
	// ================================

	/** Runtime Extension ID for general CUDA compute execution (context-switch or CiG). */
	inline constexpr char ArdaComputeRuntimeCudaId[] = "cuda";
	/** Runtime Extension ID requiring inline CUDA-in-Graphics execution. */
	inline constexpr char ArdaComputeRuntimeCudaInGraphicsId[] = "cuda-in-graphics";
	/** Runtime Extension ID for D3D12 NVAPI shader extension compute execution. */
	inline constexpr char ArdaComputeRuntimeNvapiId[] = "nvapi";

	/** Well-known native resource categories advertised by built-in runtime extensions. */
	inline constexpr char ArdaComputeCategoryCudaBuffer[] = "cuda-linear-buffer";
	inline constexpr char ArdaComputeCategoryCudaSurface[] = "cuda-surface";
	inline constexpr char ArdaComputeCategoryNvapiBuffer[] = "nvapi-raw-buffer";
	inline constexpr char ArdaComputeCategoryNvapiTexture[] = "nvapi-texture";

	// ================================
	// Execution routing and handoff enums
	// ================================

	/** How a Runtime Extension records native work onto a graphics command list. */
	enum class EArdaComputeExecutionMode : uint8_t
	{
		/** Native commands encode directly into the active graphics command list (e.g. CiG, NVAPI). */
		Direct = 0,
		/** Native commands execute on a separate compute context synchronized via cross-API handoff. */
		ContextSwitching = 1
	};

	/** Resolved execution route selected for an operand invocation. */
	enum class EArdaComputeRoute : uint8_t
	{
		/** Dispatched through a dynamically loaded Runtime Extension and Kernel Extension. */
		Native = 0,
		/** Dispatched through a portable compute shader fallback. */
		ComputeShader = 1,
		/** Dispatched through a portable graphics shader fallback. */
		GraphicsShader = 2
	};

	/** Caller policy governing native runtime vs portable shader fallback selection. */
	enum class EArdaComputePreference : uint8_t
	{
		/** Prefer the operand's native Runtime + Kernel Extension; fall back to shader if unavailable. */
		PreferNative = 0,
		/** Require the operand's native Runtime + Kernel Extension; fail if unavailable. */
		NativeOnly = 1,
		/** Prefer a portable shader fallback; use native runtime only if no shader fallback exists. */
		PreferShader = 2,
		/** Use only a portable shader fallback; never select a native runtime extension. */
		ShaderOnly = 3
	};

	/** Whether a graphics RHI resource can be consumed directly by a Runtime Extension. */
	enum class EArdaComputeHandoff : uint8_t
	{
		/** The Runtime Extension can consume the graphics resource in place after a state transition. */
		Direct = 0,
		/** The resource must be staged or converted before and/or after native execution. */
		ConversionRequired = 1,
		/** The Runtime Extension cannot consume this resource representation. */
		Unsupported = 2
	};

	/** Semantic kind of one packed kernel ABI argument. */
	enum class EArdaComputeArgumentKind : uint8_t
	{
		/** Plain scalar bytes copied directly into the kernel parameter buffer. */
		Value = 0,
		/** 64-bit buffer device address patched by the Runtime Extension from a resource slot. */
		Buffer = 1,
		/** 64-bit surface/texture handle patched by the Runtime Extension from a resource slot. */
		Surface = 2
	};

	// ================================
	// Parameter ABI layout and launch geometry
	// ================================

	/** One field in a kernel's packed parameter ABI. */
	struct FArdaComputeArgumentLayout
	{
		/** Stable human-readable parameter name (optional for anonymous raw layouts). */
		eastl::string mName;
		/** Byte offset within the packed parameter buffer. */
		size_t mOffset = 0;
		/** Byte size of the argument (must be 8 for Buffer/Surface handles). */
		size_t mSize = 0;
		/** Power-of-two byte alignment. */
		size_t mAlignment = 1;
		/** Whether this argument carries scalar bytes or a runtime-patched resource handle. */
		EArdaComputeArgumentKind mKind = EArdaComputeArgumentKind::Value;
	};

	/** Packed parameter buffer layout shared between an Operand, Kernel Extension, and Runtime Extension. */
	struct FArdaComputeKernelLayout
	{
		/** Total byte size of the packed parameter buffer (0 when no parameters are used). */
		size_t mParameterSize = 0;
		/** Power-of-two alignment of the parameter buffer. */
		size_t mParameterAlignment = 1;
		/** Ordered non-overlapping argument descriptors in ABI order. */
		eastl::vector<FArdaComputeArgumentLayout> mArguments;
	};

	/** Thread-grid launch geometry for a compute invocation. */
	struct FArdaComputeLaunch
	{
		/** Number of thread blocks / workgroups in X, Y, Z. */
		uint32_t mGridSize[3] = {1, 1, 1};
		/** Number of threads per block in X, Y, Z (set {1,1,1} for shaders with fixed numthreads). */
		uint32_t mBlockSize[3] = {1, 1, 1};
		/** Dynamic shared memory bytes requested per block. */
		uint32_t mSharedMemoryBytes = 0;
	};

	// ================================
	// Resource slots, categories, views, and invocations
	// ================================

	/** One named native resource representation category advertised by a Runtime Extension. */
	struct FArdaComputeResourceCategoryDesc
	{
		/** Runtime-scoped category name (for example "cuda-linear-buffer" or "cuda-surface"). */
		eastl::string mName;
		/** Backing RHI resource kind, or EArdaRHIResourceType::Count for an opaque runtime resource. */
		EArdaRHIResourceType mType = EArdaRHIResourceType::Count;
	};

	/** One typed resource binding slot in an Operand or Kernel schema. */
	struct FArdaComputeResourceSlot
	{
		/** Unique human-readable slot name within the operand. */
		eastl::string mName;
		/** Buffer, Texture, or Count (opaque runtime-managed resource). */
		EArdaRHIResourceType mType = EArdaRHIResourceType::Buffer;
		/** Read, Write, or ReadWrite access contract. */
		EArdaComputeAccess mAccess = EArdaComputeAccess::Read;
		/** Required texture format, or Unknown when unconstrained / buffer slot. */
		EArdaRHIFormat mFormat = EArdaRHIFormat::Unknown;
		/** Optional runtime-specific resource category (for example "cuda-surface"). */
		eastl::string mCategory;
	};

	/** One bound GPU resource view passed at invocation time. */
	struct FArdaComputeResourceView
	{
		/** Retained RHI buffer or texture (null only when mNativeResource carries an opaque object). */
		FArdaRHIResourceRef mResource;
		/** Byte sub-range for buffer bindings. */
		FArdaRHIBufferRange mBufferRange;
		/** Mip level for texture/surface bindings. */
		uint32_t mMipLevel = 0;
		/** Optional opaque runtime-owned resource when binding a non-RHI native representation. */
		eastl::shared_ptr<void> mNativeResource;
	};

	/**
	 * Concrete per-dispatch inputs for invoking an Operand.
	 * Supports both direct field initialization and concise fluent builders.
	 */
	struct FArdaComputeInvocation
	{
		/** Bound resource views in operand slot declaration order. */
		eastl::vector<FArdaComputeResourceView> mResources;
		/** Packed parameter bytes (resource slots may be zeroed; the runtime patches device handles). */
		eastl::vector<uint8_t> mParameters;
		/** Default launch geometry (kernel selection may refine this for the active device). */
		FArdaComputeLaunch mLaunch;

		/** Starts an empty fluent invocation builder. */
		[[nodiscard]] static FArdaComputeInvocation Create()
		{
			return {};
		}

		/** Appends a buffer resource view. */
		FArdaComputeInvocation& BindBuffer(FArdaRHIBufferRef Buffer, FArdaRHIBufferRange Range = {})
		{
			FArdaComputeResourceView View;
			View.mResource = eastl::move(Buffer);
			View.mBufferRange = Range;
			mResources.push_back(eastl::move(View));
			return *this;
		}

		/** Appends a texture resource view. */
		FArdaComputeInvocation& BindTexture(FArdaRHITextureRef Texture, uint32_t MipLevel = 0)
		{
			FArdaComputeResourceView View;
			View.mResource = eastl::move(Texture);
			View.mMipLevel = MipLevel;
			mResources.push_back(eastl::move(View));
			return *this;
		}

		/** Appends a pre-built resource view. */
		FArdaComputeInvocation& BindView(FArdaComputeResourceView View)
		{
			mResources.push_back(eastl::move(View));
			return *this;
		}

		/** Copies a trivially copyable parameter struct into mParameters. */
		template <typename TParameters>
		FArdaComputeInvocation& SetParameters(const TParameters& Value)
		{
			static_assert(eastl::is_trivially_copyable_v<TParameters>,
			    "Compute invocation parameters must be trivially copyable.");
			mParameters.resize(sizeof(TParameters));
			std::memcpy(mParameters.data(), &Value, sizeof(TParameters));
			return *this;
		}

		/** Copies raw parameter bytes into mParameters. */
		FArdaComputeInvocation& SetParameterBytes(const void* Data, size_t Size)
		{
			mParameters.resize(Size);
			if (Data && Size)
			{
				std::memcpy(mParameters.data(), Data, Size);
			}
			return *this;
		}

		/** Sets dispatch grid dimensions (blocks/workgroups). */
		FArdaComputeInvocation& SetGrid(uint32_t X, uint32_t Y = 1, uint32_t Z = 1) noexcept
		{
			mLaunch.mGridSize[0] = X;
			mLaunch.mGridSize[1] = Y;
			mLaunch.mGridSize[2] = Z;
			return *this;
		}

		/** Sets block/workgroup thread dimensions. */
		FArdaComputeInvocation& SetBlock(uint32_t X, uint32_t Y = 1, uint32_t Z = 1) noexcept
		{
			mLaunch.mBlockSize[0] = X;
			mLaunch.mBlockSize[1] = Y;
			mLaunch.mBlockSize[2] = Z;
			return *this;
		}

		/** Sets dynamic shared memory bytes per block. */
		FArdaComputeInvocation& SetSharedMemory(uint32_t Bytes) noexcept
		{
			mLaunch.mSharedMemoryBytes = Bytes;
			return *this;
		}
	};

	// ================================
	// Device/queue selection context
	// ================================

	/**
	 * Target device, queue, and routing preferences for checking or preparing an Operand.
	 * Use FArdaComputeContext::ForDevice(Device) for concise call-site construction.
	 */
	struct FArdaComputeContext
	{
		/** Target RHI device. */
		FArdaRHIDeviceRef mDevice;
		/** Target RHI command queue. */
		EArdaRHIQueueType mQueue = EArdaRHIQueueType::Graphics;
		/** Native vs shader fallback preference (may further constrain the operand's default). */
		EArdaComputePreference mPreference = EArdaComputePreference::PreferNative;
		/** Optional single runtime ID override (must also satisfy the operand's required runtimes). */
		eastl::string mRequiredRuntimeId;
		/** Optional whitelist restricting which of the operand's required runtimes may be chosen. */
		eastl::vector<eastl::string> mAllowedRuntimeIds;

		/** Builds a context targeting Device on the specified queue. */
		[[nodiscard]] static FArdaComputeContext ForDevice(FArdaRHIDeviceRef Device,
		    EArdaRHIQueueType Queue = EArdaRHIQueueType::Graphics)
		{
			FArdaComputeContext Ctx;
			Ctx.mDevice = eastl::move(Device);
			Ctx.mQueue = Queue;
			return Ctx;
		}

		/** Returns a copy targeting the specified command queue. */
		[[nodiscard]] FArdaComputeContext OnQueue(EArdaRHIQueueType Queue) const
		{
			FArdaComputeContext Copy = *this;
			Copy.mQueue = Queue;
			return Copy;
		}

		/** Returns a copy with the specified route preference. */
		[[nodiscard]] FArdaComputeContext WithPreference(EArdaComputePreference Preference) const
		{
			FArdaComputeContext Copy = *this;
			Copy.mPreference = Preference;
			return Copy;
		}

		/** Returns a copy with EArdaComputePreference::NativeOnly. */
		[[nodiscard]] FArdaComputeContext NativeOnly() const
		{
			return WithPreference(EArdaComputePreference::NativeOnly);
		}

		/** Returns a copy with EArdaComputePreference::ShaderOnly. */
		[[nodiscard]] FArdaComputeContext ShaderOnly() const
		{
			return WithPreference(EArdaComputePreference::ShaderOnly);
		}

		/** Returns a copy constrained to a specific Runtime Extension ID. */
		[[nodiscard]] FArdaComputeContext RequireRuntime(eastl::string RuntimeId) const
		{
			FArdaComputeContext Copy = *this;
			Copy.mRequiredRuntimeId = eastl::move(RuntimeId);
			return Copy;
		}
	};

	// ================================
	// Prepared work, handoffs, conversions, and fallbacks
	// ================================

	/** Handoff verdict returned by a Runtime Extension for one bound resource view. */
	struct FArdaComputeResourceHandoff
	{
		/** Whether the resource can be consumed directly or needs staging/conversion. */
		EArdaComputeHandoff mKind = EArdaComputeHandoff::Unsupported;
		/** RHI resource state expected on entry to the Runtime Extension. */
		EArdaRHIResourceState mRequiredState = EArdaRHIResourceState::UnorderedAccess;
	};

	/** Immutable prepared GPU command unit recorded into an open RHI command list. */
	class IArdaComputeWork
	{
	public:
		virtual ~IArdaComputeWork() = default;

		/** Encodes this prepared work unit onto Commands. */
		[[nodiscard]] virtual FArdaRHIStatus Record(IArdaRHICommandList& Commands) const = 0;
	};

	/** Shared reference to an immutable prepared compute work unit. */
	using FArdaComputeWorkRef = eastl::shared_ptr<const IArdaComputeWork>;

	/** Wraps any callable `FArdaRHIStatus(IArdaRHICommandList&)` as an immutable FArdaComputeWorkRef. */
	template <typename TFunction>
	[[nodiscard]] FArdaComputeWorkRef MakeArdaComputeWork(TFunction&& Function)
	{
		class FArdaLambdaComputeWork final : public IArdaComputeWork
		{
		public:
			explicit FArdaLambdaComputeWork(TFunction&& InFunction)
			    : mFunction(eastl::forward<TFunction>(InFunction))
			{
			}

			FArdaRHIStatus Record(IArdaRHICommandList& Commands) const override
			{
				return mFunction(Commands);
			}

		private:
			eastl::decay_t<TFunction> mFunction;
		};

		return eastl::make_shared<FArdaLambdaComputeWork>(eastl::forward<TFunction>(Function));
	}

	/** Context passed to graphics<->native resource conversion hooks. */
	struct FArdaComputeConversionContext
	{
		/** Active device/queue context. */
		const FArdaComputeContext& mContext;
		/** Selected Runtime Extension handling native execution. */
		const IArdaComputeRuntimeExtension& mRuntime;
		/** Graphics-domain resource slots declared by the operand. */
		const eastl::vector<FArdaComputeResourceSlot>& mGraphicsSlots;
		/** Native-domain resource slots expected by the kernel/runtime. */
		const eastl::vector<FArdaComputeResourceSlot>& mNativeSlots;
		/** Original caller-supplied graphics-domain invocation. */
		const FArdaComputeInvocation& mGraphics;
	};

	/** Ingress and egress conversion work produced around a native compute dispatch. */
	struct FArdaComputeConversion
	{
		/** Invocation carrying native-compatible resource views passed to the Runtime Extension. */
		FArdaComputeInvocation mNative;
		/** Declared graphics states restored after native execution. */
		eastl::vector<EArdaRHIResourceState> mGraphicsStates;
		/** Transition/copy work recorded immediately before native execution. */
		eastl::vector<FArdaComputeWorkRef> mBeforeNative;
		/** Transition/copy-back work recorded immediately after native execution. */
		eastl::vector<FArdaComputeWorkRef> mAfterNative;
	};

	/** Resource conversion callback preparing ingress or egress work around native execution. */
	using FArdaComputeResourceConversionFn =
	    eastl::function<FArdaRHIStatus(const FArdaComputeConversionContext&, FArdaComputeConversion&)>;

	/** Optional invocation validation predicate executed before preparing work. */
	using FArdaComputeInvocationValidator = eastl::function<FArdaRHIStatus(const FArdaComputeInvocation&)>;

	/** Optional route compatibility hook (used by RDG to validate declared resource states). */
	using FArdaComputeRouteCheck = eastl::function<FArdaRHIStatus(EArdaComputeRoute Route,
	    const char* RuntimeId,
	    const eastl::vector<EArdaRHIResourceState>& RequiredStates)>;

	/** Portable shader fallback attached to an Operand or Kernel Extension. */
	struct FArdaComputeShaderFallback
	{
		/** Shader domain (ComputeShader or GraphicsShader). */
		EArdaComputeRoute mRoute = EArdaComputeRoute::ComputeShader;
		/** Callback preparing portable RHI work for this invocation. */
		eastl::function<TArdaRHIResult<FArdaComputeWorkRef>(const FArdaComputeContext&, const FArdaComputeInvocation&)>
		    mPrepare;
		/** Optional shader binary format filter ("spirv", "dxil", or empty/"*" for any backend). */
		eastl::string mShaderFormat;
		/** Optional human-readable fallback identifier for diagnostics. */
		eastl::string mFallbackId;
	};

	/** Immutable precompiled kernel binary payload passed from Kernel Registry to Runtime Extension. */
	struct FArdaComputeKernelBinary
	{
		/** Stable identifier within the kernel (for example "fill.ptx" or "radix.sm89.cubin"). */
		eastl::string mBinaryId;
		/** Target Runtime Extension ID, or "*" if compatible with any runtime supporting mFormat. */
		eastl::string mRuntimeId;
		/** Binary format consumed by the Runtime Extension (for example "ptx", "cubin", "nvapi-dxil", "hsaco"). */
		eastl::string mFormat;
		/** Kernel entry point symbol name. */
		eastl::string mEntryPoint;
		/** Target architecture number (e.g. SM 89), or 0 when architecture-independent. */
		uint32_t mTargetArch = 0;
		/** True if the binary requires an exact architecture match. */
		bool mbExactArch = false;
		/** Optional runtime-defined uint32 attributes (e.g. NVAPI slot/space/opcodes or CUDA target flags). */
		eastl::vector<uint32_t> mAttributes;
		/** Owned immutable binary payload bytes. */
		eastl::vector<uint8_t> mBytes;
	};
}

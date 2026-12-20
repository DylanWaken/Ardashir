/** Portable compute node definitions bound to dynamic Runtime and Kernel Extensions. */
#pragma once

#include "Graph/Node/ArdaGraphArchive.h"
#include "Graph/Node/ArdaGraphEdit.h"
#include "NativeCompute/ArdaNativeCompute.h"
#include <EASTL/array.h>
#include <EASTL/type_traits.h>
#include <cstring>

namespace arda
{
	/** Graph binding schema for one argument in a runtime node's packed kernel layout. */
	struct FArdaRuntimeNodeArgumentDesc
	{
		/** Stable parameter name, unique within this definition. */
		eastl::string mName;
		/** Resource access used by dependency analysis and execution. */
		EArdaComputeAccess mAccess = EArdaComputeAccess::Read;
		/** Resource state required by the operand's graph bindings. */
		EArdaRHIResourceState mState = EArdaRHIResourceState::UnorderedAccess;
		/** Override the graphics binding kind when converting to a different kernel argument kind. */
		EArdaRHIResourceType mResourceType = EArdaRHIResourceType::Count;
		/** Required graphics texture format, or Unknown for an unconstrained view. */
		EArdaRHIFormat mFormat = EArdaRHIFormat::Unknown;
	};

	/**
	 * Immutable data-authored native compute node definition.
	 *
	 * Targets either:
	 *  - a registered FArdaComputeOperand via mOperandId or mRequiredFunctionality, OR
	 *  - a dynamic Kernel Extension directly via mRequiredRuntimeIds + mRequiredKernelId.
	 */
	struct FArdaRuntimeNodeDesc
	{
		/** Registry identity. Reusing a name requires identical definition metadata. */
		eastl::string mName;
		/** Positive implementation version. */
		uint32_t mVersion = 1;
		/** Registered FArdaComputeOperand ID in GetArdaNativeCompute(). */
		eastl::string mOperandId;
		/** Functionality tag used to discover a compatible registered operand when mOperandId is empty. */
		eastl::string mRequiredFunctionality;
		/** Required Runtime Extension ID(s) when binding directly to mRequiredKernelId. */
		eastl::vector<eastl::string> mRequiredRuntimeIds;
		/** Required Kernel ID in FArdaComputeKernelRegistry when binding directly to a kernel. */
		eastl::string mRequiredKernelId;
		/** Optional ABI signature constraint verified against the operand or kernel. */
		eastl::string mExpectedSignature;
		/** Route preference for native vs portable shader fallback execution. */
		EArdaComputePreference mPreference = EArdaComputePreference::PreferNative;
		/** Optional single Runtime Extension ID filter. */
		eastl::string mRequiredRuntimeId;
		/** Optional whitelist of allowed Runtime Extension IDs. */
		eastl::vector<eastl::string> mAllowedRuntimeIds;
		/** Packed parameter ABI shared by the runtime extension and graph. */
		FArdaComputeKernelLayout mLayout;
		/** Graph bindings in ABI order. */
		eastl::vector<FArdaRuntimeNodeArgumentDesc> mArguments;
		/** Native dispatch requires custom graphics<->native resource converters on the target operand. */
		bool mbRequiresRegisteredConversions = false;

		/** Builds a complete runtime node descriptor directly from a loaded Kernel Extension descriptor. */
		[[nodiscard]] static FArdaRuntimeNodeDesc FromKernel(eastl::string NodeName,
		    const FArdaComputeKernelDesc& Kernel,
		    eastl::vector<eastl::string> RequiredRuntimeIds = {},
		    uint32_t Version = 1)
		{
			FArdaRuntimeNodeDesc Desc;
			Desc.mName = eastl::move(NodeName);
			Desc.mVersion = Version;
			Desc.mRequiredRuntimeIds =
			    RequiredRuntimeIds.empty() ? Kernel.mSupportedRuntimeIds : eastl::move(RequiredRuntimeIds);
			Desc.mRequiredKernelId = Kernel.mKernelId;
			Desc.mExpectedSignature = Kernel.mSignature;
			Desc.mLayout = Kernel.mLayout;
			Desc.mArguments.reserve(Kernel.mLayout.mArguments.size());

			size_t SlotIndex = 0;
			for (size_t I = 0; I < Kernel.mLayout.mArguments.size(); ++I)
			{
				const auto& Abi = Kernel.mLayout.mArguments[I];
				FArdaRuntimeNodeArgumentDesc Arg;
				Arg.mName = Abi.mName.empty() ? ("arg_" + eastl::to_string(I)) : Abi.mName;
				if (Abi.mKind != EArdaComputeArgumentKind::Value && SlotIndex < Kernel.mResources.size())
				{
					const auto& Slot = Kernel.mResources[SlotIndex];
					if (!Slot.mName.empty())
					{
						Arg.mName = Slot.mName;
					}
					Arg.mAccess = Slot.mAccess;
					Arg.mFormat = Slot.mFormat;
					if (SlotIndex < Kernel.mGraphicsStates.size() &&
					    Kernel.mGraphicsStates[SlotIndex] != EArdaRHIResourceState::Unknown)
					{
						Arg.mState = Kernel.mGraphicsStates[SlotIndex];
					}
					const auto NativeType = Abi.mKind == EArdaComputeArgumentKind::Buffer
					    ? EArdaRHIResourceType::Buffer
					    : EArdaRHIResourceType::Texture;
					if (Slot.mType != NativeType)
					{
						Arg.mResourceType = Slot.mType;
					}
					++SlotIndex;
				}
				Desc.mArguments.push_back(eastl::move(Arg));
			}
			return Desc;
		}
	};

	/** A graph buffer range, texture mip, or owned scalar representation, according to the schema. */
	struct FArdaRuntimeNodeArgument
	{
		/** Logical storage for a buffer argument; empty for scalar values. */
		FArdaGraphBuffer mBuffer;
		/** Accessible byte range; its offset is incorporated into the kernel address. */
		FArdaRHIBufferRange mRange;
		/** Exact little-endian scalar bytes; empty for buffer arguments. */
		eastl::vector<uint8_t> mValue;
		/** Logical texture storage for a surface argument. */
		FArdaGraphTexture mSurface;
		/** Mip exposed by a surface argument. */
		uint32_t mMipLevel = 0;
	};

	/** Frozen per-invocation parameters for any runtime definition. */
	struct FArdaRuntimeNodeParameters
	{
		/** Arguments in the definition's declared ABI order. */
		eastl::vector<FArdaRuntimeNodeArgument> mArguments;
		/** Work-group counts. */
		eastl::array<uint32_t, 3> mGrid = {1, 1, 1};
		/** Threads per work group. */
		eastl::array<uint32_t, 3> mBlock = {1, 1, 1};
		/** Dynamic shared-memory bytes per work group. */
		uint32_t mSharedMemoryBytes = 0;

		/** Starts an empty fluent runtime node parameter builder. */
		[[nodiscard]] static FArdaRuntimeNodeParameters Create()
		{
			return {};
		}

		/** Appends a buffer argument. */
		FArdaRuntimeNodeParameters& AddBuffer(FArdaGraphBuffer Buffer, FArdaRHIBufferRange Range = {})
		{
			FArdaRuntimeNodeArgument Arg;
			Arg.mBuffer = Buffer;
			Arg.mRange = Range;
			mArguments.push_back(eastl::move(Arg));
			return *this;
		}

		/** Appends a texture/surface argument. */
		FArdaRuntimeNodeParameters& AddSurface(FArdaGraphTexture Texture, uint32_t MipLevel = 0)
		{
			FArdaRuntimeNodeArgument Arg;
			Arg.mSurface = Texture;
			Arg.mMipLevel = MipLevel;
			mArguments.push_back(eastl::move(Arg));
			return *this;
		}

		/** Appends a trivially copyable scalar value argument. */
		template <typename TScalar>
		FArdaRuntimeNodeParameters& AddScalar(const TScalar& Value)
		{
			static_assert(eastl::is_trivially_copyable_v<TScalar>, "Scalar argument must be trivially copyable.");
			FArdaRuntimeNodeArgument Arg;
			Arg.mValue.resize(sizeof(TScalar));
			std::memcpy(Arg.mValue.data(), &Value, sizeof(TScalar));
			mArguments.push_back(eastl::move(Arg));
			return *this;
		}

		/** Sets dispatch grid dimensions. */
		FArdaRuntimeNodeParameters& SetGrid(uint32_t X, uint32_t Y = 1, uint32_t Z = 1) noexcept
		{
			mGrid = {X, Y, Z};
			return *this;
		}

		/** Sets dispatch block dimensions. */
		FArdaRuntimeNodeParameters& SetBlock(uint32_t X, uint32_t Y = 1, uint32_t Z = 1) noexcept
		{
			mBlock = {X, Y, Z};
			return *this;
		}

		/** Sets dynamic shared memory bytes per block. */
		FArdaRuntimeNodeParameters& SetSharedMemory(uint32_t Bytes) noexcept
		{
			mSharedMemoryBytes = Bytes;
			return *this;
		}
	};

	/** Data-authored counterpart of TArdaNodeDefinition, using the common registry and graph executor. */
	class FArdaRuntimeNodeDefinition final
	{
	public:
		/** Validate and idempotently register a complete definition without touching a GPU. */
		[[nodiscard]] static FArdaRHIStatus Register(const FArdaRuntimeNodeDesc& Description);
		/** Validate and publish a library atomically; a conflicting definition publishes none of the library. */
		[[nodiscard]] static FArdaRHIStatus Register(const eastl::vector<FArdaRuntimeNodeDesc>& Descriptions);
		/** Record through the ordinary edit invocation path, retaining an immutable parameter snapshot. */
		[[nodiscard]] static FArdaGraphOperation Invoke(FArdaGraphEdit& Edit,
		    const eastl::string& Definition,
		    FArdaRuntimeNodeParameters Parameters,
		    eastl::string Name = {});
		/** Encode a definition independently of any graph or GPU. */
		[[nodiscard]] static TArdaRHIResult<eastl::string> Serialize(const FArdaRuntimeNodeDesc& Description);
		/** Decode and validate a portable definition without registering it. */
		[[nodiscard]] static TArdaRHIResult<FArdaRuntimeNodeDesc> Deserialize(const eastl::string& Bytes);

	private:
		friend class FArdaGraphSerialization;
		/** Construct the common immutable contract; archives publish all definitions only after validation. */
		static TArdaRHIResult<eastl::shared_ptr<const FArdaDependencyNodeExecutable>> Create(
		    const FArdaRuntimeNodeDesc& Description);
	};
}

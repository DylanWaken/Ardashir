#pragma once

#include "NativeCompute/ArdaNativeCompute.h"
#include "NativeCompute/ArdaNativeKernelLibrary.h"
#include "CUDA/ArdaCudaModule.h"

namespace arda
{
	/** Provider identity used when constraining execution to a CUDA batch. */
	inline constexpr char ArdaNativeCudaProviderId[] = "cuda";
	/** Requires CUDA in Graphics for the active graphics API. */
	inline constexpr char ArdaNativeCudaInGraphicsProviderId[] = "cuda-in-graphics";
	inline constexpr char ArdaNativeCudaBufferCategory[] = "cuda-linear-buffer";
	inline constexpr char ArdaNativeCudaSurfaceCategory[] = "cuda-surface";

	/** Prepare direct, CUDA-shared, or pitched-linear native views and ingress copy work. */
	[[nodiscard]] FArdaRHIStatus PrepareArdaCudaGraphicsToNative(const FArdaNativeConversionContext& Context,
	    FArdaNativeConversion& Conversion);
	/** Prepare copy-back work and restore the declared graphics states. */
	[[nodiscard]] FArdaRHIStatus PrepareArdaCudaNativeToGraphics(const FArdaNativeConversionContext& Context,
	    FArdaNativeConversion& Conversion);

	/** Bind existing CUDA views or stage graphics resources through copy commands.
	 * A texture slot can select a native buffer slot to use a pitched linear CUDA view.
	 * Supply the kernel's row and slice pitch from GetArdaRHITextureBufferFootprint().
	 */
	void UseArdaNativeCudaResources(FArdaNativeOperand& Operand);

	/** Precompiled external CUDA binary (PTX or cubin) and ABI schema loaded by the CUDA provider. */
	struct FArdaNativeCudaSourceDesc
	{
		/** Linked or pre-resolved binary entry with target architecture metadata. */
		eastl::shared_ptr<const IArdaCudaKernelEntry> mEntry;
		/** Owned PTX or cubin binary image and target metadata. */
		FArdaCudaModuleDesc mModule;
		/** ABI for the binary module image. */
		FArdaCudaModuleKernelDesc mModuleKernel;
		/** Maps neutral resource slots to CUDA parameter locations. */
		eastl::vector<FArdaCudaParameterPatch> mPatches;
	};

	/**
	 * Construct a CUDA provider for the named graphics modules.
	 * @param GraphicsApis Exact registered backend names, or empty for wildcard "*" (any CUDA-capable device).
	 * @return Provider for devices with CUDA capabilities and CUDA command recording.
	 */
	[[nodiscard]] eastl::shared_ptr<const IArdaNativeComputeProvider> CreateArdaNativeCudaProvider(
	    eastl::vector<eastl::string> GraphicsApis = {});

	/**
	 * Require CUDA in Graphics on a qualified device. A context-switch-only device is ineligible.
	 */
	[[nodiscard]] eastl::shared_ptr<const IArdaNativeComputeProvider> CreateArdaNativeCudaInGraphicsProvider();

	/**
	 * Register the linked CUDA implementation for any graphics backend with qualified CUDA support.
	 * External plugins supply precompiled "ptx" or "cubin" binaries. Attributes encode each target
	 * as (compute capability << 1) | exact. Buffer and surface arguments map to resource slots in argument order.
	 */
	[[nodiscard]] FArdaRHIStatus RegisterArdaCudaNativeComputeProvider(FArdaNativeComputeRegistry& Registry);
	/** Register the linked implementation that requires CUDA in Graphics. */
	[[nodiscard]] FArdaRHIStatus RegisterArdaCiGNativeComputeProvider(FArdaNativeComputeRegistry& Registry);

	/**
	 * Validate one precompiled CUDA binary descriptor and keep ownership of the source.
	 * @param Desc Exactly one precompiled module image or linked entry, plus its patches.
	 * @return Source for a native plugin binary or failure status.
	 * @errors InvalidArgument for missing/duplicate source choices or malformed CUDA argument metadata.
	 */
	[[nodiscard]] TArdaRHIResult<eastl::shared_ptr<const IArdaNativeKernelSource>> CreateArdaNativeCudaSource(
	    FArdaNativeCudaSourceDesc Desc);
}

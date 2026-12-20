/** @file ArdaTransferKernelExtension.cpp
 * Dynamically loaded Kernel Extension DLL providing built-in device transfer operators:
 *  - "arda.transfer.fill.v1": fills a linear buffer with a repeating 32-bit byte pattern
 *  - "arda.transfer.copy.v1": copies raw bytes between two linear buffers
 *
 * Depends ONLY on pure C-ABI headers (zero linkage to ArdaBackend, ArdaNativeCompute, or EASTL).
 */
#include "NativeCompute/ArdaComputeKernelExtensionAbi.h"

#include "ArdaPackageCopyPtx.inl"
#include "ArdaPackageFillPtx.inl"

namespace arda
{
	namespace
	{
		const char* const gTransferRuntimes[] = {"cuda-in-graphics", "cuda"};

		// ================================
		// arda.transfer.fill.v1
		// ================================

		const char* const gFillFunctionalities[] = {"transfer", "buffer-fill"};
		const FArdaComputeKernelSlotDescV1 gFillSlots[] = {
		    {"Output", EArdaComputeExtResourceKind::Buffer, EArdaComputeExtAccess::Write, {}, 0u, nullptr}};
		const FArdaComputeKernelArgLayoutV1 gFillArgs[] = {
		    {"Output", 0u, 8u, 8u, EArdaComputeExtArgKind::Buffer, {}},
		    {"Count", 8u, 8u, 8u, EArdaComputeExtArgKind::Value, {}},
		    {"Pattern", 16u, 4u, 4u, EArdaComputeExtArgKind::Value, {}}};
		const uint32_t gFillGraphicsStates[] = {ArdaComputeExtStateUnorderedAccess};
		const char* const gFillNativeCategories[] = {"cuda-linear-buffer"};
		const FArdaComputeKernelBinaryDescV1 gFillBinaries[] = {{"ArdaPackageFill.ptx",
		    "*",
		    "ptx",
		    50u,
		    0u,
		    "ArdaPackageFill",
		    gArdaPackageFillPtx,
		    gArdaPackageFillPtxSize,
		    nullptr,
		    0u,
		    0u}};

		// ================================
		// arda.transfer.copy.v1
		// ================================

		const char* const gCopyFunctionalities[] = {"transfer", "buffer-copy"};
		const FArdaComputeKernelSlotDescV1 gCopySlots[] = {
		    {"Source", EArdaComputeExtResourceKind::Buffer, EArdaComputeExtAccess::Read, {}, 0u, nullptr},
		    {"Destination", EArdaComputeExtResourceKind::Buffer, EArdaComputeExtAccess::Write, {}, 0u, nullptr}};
		const FArdaComputeKernelArgLayoutV1 gCopyArgs[] = {
		    {"Source", 0u, 8u, 8u, EArdaComputeExtArgKind::Buffer, {}},
		    {"Destination", 8u, 8u, 8u, EArdaComputeExtArgKind::Buffer, {}},
		    {"Count", 16u, 8u, 8u, EArdaComputeExtArgKind::Value, {}}};
		const uint32_t gCopyGraphicsStates[] = {ArdaComputeExtStateUnorderedAccess, ArdaComputeExtStateUnorderedAccess};
		const char* const gCopyNativeCategories[] = {"cuda-linear-buffer", "cuda-linear-buffer"};
		const FArdaComputeKernelBinaryDescV1 gCopyBinaries[] = {{"ArdaPackageCopy.ptx",
		    "*",
		    "ptx",
		    50u,
		    0u,
		    "ArdaPackageCopy",
		    gArdaPackageCopyPtx,
		    gArdaPackageCopyPtxSize,
		    nullptr,
		    0u,
		    0u}};

		FArdaComputeKernelDescV1 MakeFillKernelDesc()
		{
			FArdaComputeKernelDescV1 Desc;
			Desc.mKernelId = "arda.transfer.fill.v1";
			Desc.mDisplayName = "Arda Buffer Pattern Fill";
			Desc.mDescription = "Fills a GPU buffer range with a repeating 32-bit pattern.";
			Desc.mSignature = "arda.transfer.fill.v1";
			Desc.mFunctionalities = gFillFunctionalities;
			Desc.mFunctionalityCount = 2u;
			Desc.mParameterSize = 24u;
			Desc.mParameterAlignment = 8u;
			Desc.mSlots = gFillSlots;
			Desc.mSlotCount = 1u;
			Desc.mArgLayouts = gFillArgs;
			Desc.mArgLayoutCount = 3u;
			Desc.mGraphicsStates = gFillGraphicsStates;
			Desc.mGraphicsStateCount = 1u;
			Desc.mNativeResourceCategories = gFillNativeCategories;
			Desc.mNativeResourceCategoryCount = 1u;
			Desc.mbUseRuntimeDefaultConversions = 1u;
			Desc.mSupportedRuntimeIds = gTransferRuntimes;
			Desc.mSupportedRuntimeIdCount = 2u;
			Desc.mBinaries = gFillBinaries;
			Desc.mBinaryCount = 1u;
			return Desc;
		}

		FArdaComputeKernelDescV1 MakeCopyKernelDesc()
		{
			FArdaComputeKernelDescV1 Desc;
			Desc.mKernelId = "arda.transfer.copy.v1";
			Desc.mDisplayName = "Arda Buffer Copy";
			Desc.mDescription = "Copies raw bytes between GPU buffer ranges.";
			Desc.mSignature = "arda.transfer.copy.v1";
			Desc.mFunctionalities = gCopyFunctionalities;
			Desc.mFunctionalityCount = 2u;
			Desc.mParameterSize = 24u;
			Desc.mParameterAlignment = 8u;
			Desc.mSlots = gCopySlots;
			Desc.mSlotCount = 2u;
			Desc.mArgLayouts = gCopyArgs;
			Desc.mArgLayoutCount = 3u;
			Desc.mGraphicsStates = gCopyGraphicsStates;
			Desc.mGraphicsStateCount = 2u;
			Desc.mNativeResourceCategories = gCopyNativeCategories;
			Desc.mNativeResourceCategoryCount = 2u;
			Desc.mbUseRuntimeDefaultConversions = 1u;
			Desc.mSupportedRuntimeIds = gTransferRuntimes;
			Desc.mSupportedRuntimeIdCount = 2u;
			Desc.mBinaries = gCopyBinaries;
			Desc.mBinaryCount = 1u;
			return Desc;
		}

		const FArdaComputeKernelDescV1 gTransferKernels[] = {MakeFillKernelDesc(), MakeCopyKernelDesc()};

		const FArdaComputeKernelExtensionDescriptorV1 gArdaTransferKernelExtensionDesc{
		    ArdaComputeKernelExtensionAbiVersion,
		    sizeof(FArdaComputeKernelExtensionDescriptorV1),
		    "arda.kernels.transfers",
		    "1.0.0",
		    gTransferKernels,
		    2u,
		    nullptr};
	}
}

ARDA_EXPORT_COMPUTE_KERNEL_EXTENSION(arda::gArdaTransferKernelExtensionDesc)

#include "CUDA/ArdaCudaExtensions.h"
#include "CUDA/ArdaCudaModule.h"
#include "CUDA/ArdaCudaProviderCommands.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Scheduling/ArdaRHICommandList.h"
#include <EASTL/algorithm.h>

namespace arda
{
	namespace
	{
		FArdaRHIStatus Invalid(const char* Reason)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, Reason);
		}

		FArdaRHIStatus Unsupported(const char* Reason)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, Reason);
		}

		FArdaRHIStatus RecordCudaBatch(IArdaRHICommandList& Commands,
		    const eastl::vector<FArdaCudaBinding>& Resources,
		    const eastl::vector<FArdaCudaKernel>& Kernels)
		{
			const EArdaRHIQueueType Queue = Commands.GetQueueType();
			if (Queue == EArdaRHIQueueType::Copy)
			{
				return Invalid("CUDA kernels cannot be recorded on a copy command list.");
			}
			if (!Commands.IsOpen())
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "CUDA requires an open command list.");
			}
			const IArdaRHIDevice* Device = Commands.GetDevice();
			if (!Device)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Command list has no owning device.");
			}
			const auto Capabilities = GetArdaCudaCapabilities(*Device);
			if (Capabilities.mLaunchMode == EArdaCudaLaunchMode::D3D12CiG && Queue != EArdaRHIQueueType::Graphics)
			{
				return Unsupported("D3D12 CiG requires its graphics context queue.");
			}
			if (!Capabilities)
			{
				return Unsupported("CUDA recording is unavailable.");
			}
			auto* CudaCommands =
			    QueryArdaExtension<IArdaCudaCommandListExtension>(Commands, ArdaCudaCommandListExtensionId);
			if (!CudaCommands)
			{
				return Unsupported("Native CUDA recording is unavailable on this command list.");
			}
			if (Kernels.empty())
			{
				return {};
			}

			eastl::vector<FArdaProviderCudaBinding> Bindings;
			Bindings.reserve(Resources.size());
			for (const auto& B : Resources)
			{
				if (!B.mResource)
				{
					return Invalid("CUDA binding has no resource.");
				}
				if (B.mAccess > EArdaComputeAccess::ReadWrite)
				{
					return Invalid("Invalid CUDA resource access.");
				}
				if (!GetArdaCudaResourceInfo(*B.mResource).mbSharingEnabled)
				{
					return Unsupported(
					    "Resource was not created for CUDA access; acceleration structures have no generic CUDA representation.");
				}
				auto Retained = Commands.RetainProviderResource(B.mResource);
				if (!Retained)
				{
					return Retained.mStatus;
				}
				FArdaProviderCudaBinding Native;
				Native.mAccess = B.mAccess;
				if (const auto* Buffer = B.mResource->AsBuffer())
				{
					const auto& Desc = Buffer->GetDesc();
					const auto& R = B.mBufferRange;
					if (R.mByteOffset >= Desc.mByteSize ||
					    (R.mByteSize != ArdaRHIWholeBuffer &&
					        (!R.mByteSize || R.mByteSize > Desc.mByteSize - R.mByteOffset)))
					{
						return Invalid("CUDA buffer range is out of bounds.");
					}
					Native.mObject = eastl::move(Retained.mValue);
					Native.mBufferRange = R.Resolve(Desc);
				}
				else if (const auto* Texture = B.mResource->AsTexture())
				{
					if (B.mMipLevel >= Texture->GetDesc().mMipLevels)
					{
						return Invalid("CUDA texture mip is out of bounds.");
					}
					Native.mType = EArdaComputeBindingType::Surface;
					Native.mObject = eastl::move(Retained.mValue);
					Native.mMipLevel = B.mMipLevel;
				}
				else
				{
					return Unsupported("CUDA accepts buffer or surface bindings only.");
				}
				Bindings.push_back(eastl::move(Native));
			}

			for (const auto& Kernel : Kernels)
			{
				const auto* Schema = Kernel.mEntry ? Kernel.mEntry->GetModuleKernel() : nullptr;
				if (!Schema)
				{
					continue;
				}
				for (const auto& Patch : Kernel.mPatches)
				{
					for (const auto& Argument : Schema->mArguments)
					{
						if (Argument.mOffset == Patch.mOffset)
						{
							const auto Expected = Argument.mKind == EArdaCudaModuleArgumentKind::Buffer
							    ? EArdaComputeBindingType::Buffer
							    : EArdaComputeBindingType::Surface;
							if (Bindings[Patch.mBindingIndex].mType != Expected)
							{
								return Invalid("CUDA module resource kind does not match its declared argument ABI.");
							}
						}
					}
				}
			}

			// Both launch modes participate in ordinary graphics state tracking. Native
			// recording emits the CUDA-specific barriers in addition to these transitions.
			for (const auto& B : Resources)
			{
				FArdaRHIStatus Status;
				if (auto* Buffer = B.mResource->AsBuffer())
				{
					Status = Commands.SetBufferState(*Buffer, EArdaRHIResourceState::UnorderedAccess);
				}
				else if (auto* Texture = B.mResource->AsTexture())
				{
					FArdaRHITextureSubresourceRange Range;
					Range.mBaseMipLevel = B.mMipLevel;
					Range.mMipLevelCount = 1;
					Status = Commands.SetTextureState(*Texture, Range, EArdaRHIResourceState::UnorderedAccess);
				}
				if (!Status)
				{
					return Status;
				}
			}
			if (Kernels.front().mGraphBatch)
			{
				auto Batch = eastl::make_shared<FArdaCudaGraphBatch>();
				Batch->mCache = Kernels.front().mGraphBatch->mCache;
				for (const auto& Resource : Resources)
				{
					Batch->mResources.push_back(Resource.mResource);
				}
				auto NativeKernels = Kernels;
				for (auto& Kernel : NativeKernels)
				{
					if (Kernel.mGraphBatch != Kernels.front().mGraphBatch)
					{
						return Invalid("CUDA Graph metadata must identify one common sequence batch.");
					}
					Kernel.mGraphBatch = Batch;
				}
				return CudaCommands->DispatchCuda(Bindings, NativeKernels);
			}
			return CudaCommands->DispatchCuda(Bindings, Kernels);
		}
	}

	FArdaCudaCapabilities GetArdaCudaCapabilities(const IArdaRHIDevice& Device)
	{
		const auto* Extension = QueryArdaExtension<IArdaCudaDeviceExtension>(Device, ArdaCudaDeviceExtensionId);
		return Extension ? Extension->GetCudaCapabilities() : FArdaCudaCapabilities{};
	}

	FArdaCudaResourceInfo GetArdaCudaResourceInfo(const IArdaRHIResource& Resource) noexcept
	{
		const auto* Extension = QueryArdaExtension<IArdaCudaResourceExtension>(Resource, ArdaCudaResourceExtensionId);
		return Extension ? Extension->GetCudaResourceInfo() : FArdaCudaResourceInfo{};
	}

	FArdaRHIStatus DispatchArdaCuda(IArdaRHICommandList& Commands, const FArdaCudaDispatch& Dispatch)
	{
		const IArdaRHIDevice* Device = Commands.GetDevice();
		if (!Device)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Command list has no owning device.");
		}
		if (auto Status =
		        ValidateArdaCudaKernels(Dispatch.mKernels, Dispatch.mBindings.size(), GetArdaCudaCapabilities(*Device));
		    !Status)
		{
			return Status;
		}
		return RecordCudaBatch(Commands, Dispatch.mBindings, Dispatch.mKernels);
	}

	FArdaRHIStatus DispatchArdaCudaSequence(IArdaRHICommandList& Commands,
	    const eastl::vector<FArdaCudaDispatch>& Dispatches)
	{
		const IArdaRHIDevice* Device = Commands.GetDevice();
		if (!Device)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Command list has no owning device.");
		}
		eastl::vector<FArdaCudaBinding> Bindings;
		eastl::vector<FArdaCudaKernel> Kernels;
		const auto Capabilities = GetArdaCudaCapabilities(*Device);
		for (const auto& Dispatch : Dispatches)
		{
			if (auto Status = ValidateArdaCudaKernels(Dispatch.mKernels, Dispatch.mBindings.size(), Capabilities);
			    !Status)
			{
				return Status;
			}
			eastl::vector<uint32_t> Indices;
			for (const auto& Binding : Dispatch.mBindings)
			{
				auto Found = eastl::find_if(Bindings.begin(),
				    Bindings.end(),
				    [&](const auto& Existing)
				    {
					    return Existing.mResource == Binding.mResource && Existing.mMipLevel == Binding.mMipLevel &&
					        Existing.mBufferRange.mByteOffset == Binding.mBufferRange.mByteOffset &&
					        Existing.mBufferRange.mByteSize == Binding.mBufferRange.mByteSize;
				    });
				if (Binding.mAccess > EArdaComputeAccess::ReadWrite)
				{
					return Invalid("Invalid CUDA resource access.");
				}
				if (Found == Bindings.end())
				{
					if (Bindings.size() >= UINT32_MAX)
					{
						return Invalid("CUDA sequence has too many resource views.");
					}
					Indices.push_back(static_cast<uint32_t>(Bindings.size()));
					Bindings.push_back(Binding);
				}
				else
				{
					Indices.push_back(static_cast<uint32_t>(Found - Bindings.begin()));
					if (Found->mAccess != Binding.mAccess)
					{
						Found->mAccess = EArdaComputeAccess::ReadWrite;
					}
				}
			}
			auto Kernel = Dispatch.mKernels.front();
			for (auto& Patch : Kernel.mPatches)
			{
				Patch.mBindingIndex = Indices[Patch.mBindingIndex];
			}
			Kernels.push_back(eastl::move(Kernel));
		}
		return RecordCudaBatch(Commands, Bindings, Kernels);
	}
}

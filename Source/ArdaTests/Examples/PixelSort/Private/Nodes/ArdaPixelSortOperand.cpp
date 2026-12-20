#include "ArdaPixelSortNodeInternal.h"
#include "NativeCompute/ArdaNativeCompute.h"
#include "RHI/Pipelines/ArdaRHIComputePipeline.h"
#include "RHI/Scheduling/ArdaRHICommandList.h"

#include <cstddef>
#include <cstring>

namespace arda
{
	namespace
	{
		constexpr char PixelSortSignature[] = "rgba8-radix-v1";

		ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaPixelSortFallbackParameters)
			ARDA_SHADER_TEXTURE_UAV_ACCESS(mInput, 1, 0, EArdaRHIShaderStage::Compute, EArdaShaderResourceAccess::Read)
			ARDA_SHADER_TEXTURE_UAV_ACCESS(mOutput,
			    2,
			    0,
			    EArdaRHIShaderStage::Compute,
			    EArdaShaderResourceAccess::Write)
			ARDA_SHADER_PUSH_CONSTANTS(FArdaPixelSortShaderConstants, mConstants, 1, 0, EArdaRHIShaderStage::Compute)
		ARDA_END_SHADER_PARAMETER_STRUCT()

		class FArdaPixelSortFallbackShader final : public FArdaGlobalShader
		{
		public:
			using FArdaParameters = FArdaPixelSortFallbackParameters;
			ARDA_DECLARE_GLOBAL_SHADER(FArdaPixelSortFallbackShader);
		};

		ARDA_IMPLEMENT_GLOBAL_SHADER(FArdaPixelSortFallbackShader,
		    GetPixelSortShaderSource(),
		    "PixelSortFallback",
		    "SortCS",
		    EArdaRHIShaderStage::Compute)

		FArdaPixelSortShaderConstants ReadPixelSortParameters(const FArdaComputeInvocation& Invocation)
		{
			FArdaPixelSortKernelParameters Parameters{};
			std::memcpy(&Parameters, Invocation.mParameters.data(), sizeof(Parameters));
			return Parameters.mConstants;
		}

		FArdaRHIStatus ValidatePixelSortInvocation(const FArdaComputeInvocation& Invocation)
		{
			const auto P = ReadPixelSortParameters(Invocation);
			if (!P.mWidth || !P.mHeight || P.mChannel > 2 || P.mThreshold > 255 ||
			    Invocation.mResources[0].mResource == Invocation.mResources[1].mResource)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				    "PixelSort needs distinct textures, nonempty dimensions and a valid RGB channel and threshold.");
			}
			for (const auto& View : Invocation.mResources)
			{
				const auto& Desc = View.mResource->AsTexture()->GetDesc();
				if (Desc.mWidth != P.mWidth || Desc.mHeight != P.mHeight || Desc.mMipLevels != 1 ||
				    Desc.mDimension != EArdaRHITextureDimension::Texture2D || Desc.mArraySize != 1 ||
				    Desc.mSampleCount != 1)
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "PixelSort dimensions must match a single-sample 2D texture with one mip and layer.");
				}
			}
			return {};
		}

		FArdaComputeLaunch PixelSortLaunch(const FArdaPixelSortShaderConstants& P)
		{
			const bool bVertical = P.mHeight > P.mWidth;
			const uint32_t Threads = bVertical ? ArdaPixelSortColumnThreads : ArdaPixelSortRowThreads;
			const uint32_t Tile = Threads * ArdaPixelSortItemsPerThread;
			const uint32_t Length = bVertical ? P.mHeight : P.mWidth;
			FArdaComputeLaunch Launch;
			Launch.mGridSize[0] = 1 + (Length - 1) / Tile;
			Launch.mGridSize[1] = bVertical ? P.mWidth : P.mHeight;
			Launch.mBlockSize[0] = Threads;
			return Launch;
		}

		TArdaRHIResult<FArdaComputeWorkRef> PreparePixelSortShader(const FArdaComputeContext& Context,
		    const FArdaComputeInvocation& Invocation)
		{
			const auto& Device = Context.mDevice;
			FArdaGlobalShaderMap Shaders;
			if (!Shaders.Initialize(Device))
			{
				return {{}, PixelSortShaderError(Shaders)};
			}
			const auto* Shader = Shaders.Find(FArdaPixelSortFallbackShader::GetStaticType());
			if (!Shader)
			{
				return {{}, PixelSortShaderError(Shaders)};
			}
			FArdaRHIComputePipelineDesc Desc;
			Desc.mComputeShader = Shader->GetShader();
			Desc.mBindingLayouts = Shader->GetBindingLayouts();
			Desc.mDebugName = "PixelSort shader fallback";
			auto Pipeline = Device->CreateComputePipeline(Desc);
			if (!Pipeline)
			{
				return {{}, eastl::move(Pipeline.mStatus)};
			}
			FArdaRHIBindingSetDesc Bindings;
			Bindings.mLayout = Pipeline.mValue->GetDesc().mBindingLayouts.front();
			Bindings.mItems = {{1, 0, EArdaRHIBindingType::TextureUAV, Invocation.mResources[0].mResource},
			    {2, 0, EArdaRHIBindingType::TextureUAV, Invocation.mResources[1].mResource}};
			auto Set = Context.mDevice->CreateBindingSet(Bindings);
			if (!Set)
			{
				return {{}, eastl::move(Set.mStatus)};
			}
			const auto Constants = ReadPixelSortParameters(Invocation);
			const auto Launch = PixelSortLaunch(Constants);
			FArdaRHIComputeState State{eastl::move(Pipeline.mValue), {eastl::move(Set.mValue)}};
			return {MakeArdaComputeWork(
			            [State = eastl::move(State), Constants, Launch](IArdaRHICommandList& Commands)
			            {
				            if (auto Status = Commands.SetComputeState(State); !Status)
				            {
					            return Status;
				            }
				            Commands.SetPushConstants(&Constants, sizeof(Constants));
				            Commands.Dispatch(Launch.mGridSize[0], Launch.mGridSize[1], 1);
				            return FArdaRHIStatus{};
			            }),
			    {}};
		}

		FArdaRHIStatus RegisterPixelSortOperand()
		{
			constexpr size_t ScalarStart = offsetof(FArdaPixelSortKernelParameters, mConstants);
			auto Operand =
			    FArdaComputeOperand(ArdaPixelSortOperandId)
			        .RequireRuntimes({ArdaComputeRuntimeCudaInGraphicsId, ArdaComputeRuntimeCudaId})
			        .RequireKernel(ArdaPixelSortOperandId, PixelSortSignature)
			        .WithMetadata("Pixel Sort",
			            "Stable per-tile radix sort of bright pixel runs along rows or columns.")
			        .WithFunctionalities({"pixel-sort", "image-filter"})
			        .AddSurfaceArg("Input",
			            EArdaComputeAccess::Read,
			            offsetof(FArdaPixelSortKernelParameters, mInput),
			            EArdaRHIFormat::RGBA8UInt,
			            EArdaRHIResourceState::UnorderedAccess,
			            ArdaComputeCategoryCudaSurface)
			        .AddSurfaceArg("Output",
			            EArdaComputeAccess::Write,
			            offsetof(FArdaPixelSortKernelParameters, mOutput),
			            EArdaRHIFormat::RGBA8UInt,
			            EArdaRHIResourceState::UnorderedAccess,
			            ArdaComputeCategoryCudaSurface)
			        .AddScalarArg("Width", ScalarStart + offsetof(FArdaPixelSortShaderConstants, mWidth), 4, 4)
			        .AddScalarArg("Height", ScalarStart + offsetof(FArdaPixelSortShaderConstants, mHeight), 4, 4)
			        .AddScalarArg("Channel", ScalarStart + offsetof(FArdaPixelSortShaderConstants, mChannel), 4, 4)
			        .AddScalarArg("Threshold", ScalarStart + offsetof(FArdaPixelSortShaderConstants, mThreshold), 4, 4)
			        .SetParameterLayout(sizeof(FArdaPixelSortKernelParameters),
			            alignof(FArdaPixelSortKernelParameters))
			        .WithValidator(ValidatePixelSortInvocation)
			        .WithShaderFallback(EArdaComputeRoute::ComputeShader, PreparePixelSortShader, {}, "pixelsort.hlsl");
			return GetArdaNativeCompute().RegisterOperand(eastl::move(Operand));
		}
	}

	FArdaRHIStatus EnsurePixelSortOperandRegistered()
	{
		static const auto Status = RegisterPixelSortOperand();
		return Status;
	}

	FArdaRHIStatus LoadPixelSortPlugin(const std::filesystem::path& KernelExtensionPath)
	{
		if (auto Status = EnsurePixelSortOperandRegistered(); !Status)
		{
			return Status;
		}
		return GetArdaNativeCompute().LoadKernel(KernelExtensionPath).mStatus;
	}

	FArdaRHIStatus CheckPixelSortNativeSupport(const IArdaRHIDevice* Device)
	{
		if (auto Status = EnsurePixelSortOperandRegistered(); !Status)
		{
			return Status;
		}
		return GetArdaNativeCompute().CheckSupport(ArdaPixelSortOperandId,
		    FArdaComputeContext::ForDevice(FArdaRHIDeviceRef(const_cast<IArdaRHIDevice*>(Device)))
		        .WithPreference(EArdaComputePreference::NativeOnly));
	}

	FArdaComputeInvocation MakePixelSortInvocation(FArdaRHITextureRef Input,
	    FArdaRHITextureRef Output,
	    FArdaPixelSortShaderConstants Constants)
	{
		return FArdaComputeInvocation::Create()
		    .BindTexture(eastl::move(Input), 0)
		    .BindTexture(eastl::move(Output), 0)
		    .SetParameters(FArdaPixelSortKernelParameters{0, 0, Constants});
	}
}

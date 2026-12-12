#include "RHI/Config/ArdaRHIValidation.h"
#include "RHI/Pipelines/ArdaPipelineStateInitializer.h"
#include "RHI/Pipelines/ArdaRHIComputePipeline.h"
#include "RHI/Pipelines/ArdaRHIFixedFunctionStates.h"
#include "RHI/Pipelines/ArdaRHIGraphicsPipeline.h"
#include "RHI/Pipelines/ArdaRHIMeshletPipeline.h"
#include "RHI/Pipelines/ArdaRHIPipelineHash.h"
#include "RHI/Pipelines/ArdaRHIRayTracingPipeline.h"
#include "RHI/Pipelines/ArdaRHIWorkGraphPipeline.h"
#include "RHI/Resources/ArdaHash.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"
#include <EASTL/algorithm.h>
#include <EASTL/unordered_map.h>
#include <mutex>

namespace arda
{
	namespace
	{
		struct FArdaComputePipelineExtensionRegistry
		{
			std::mutex mMutex;
			eastl::unordered_map<eastl::string, eastl::shared_ptr<const IArdaComputePipelineExtensionHandler>>
			    mHandlers;
		};

		FArdaComputePipelineExtensionRegistry& ComputeExtensionRegistry()
		{
			static FArdaComputePipelineExtensionRegistry Instance;
			return Instance;
		}

		eastl::string MakeComputeExtensionKey(const char* BackendName, const char* ExtensionId)
		{
			return eastl::string(BackendName ? BackendName : "") + "|" + (ExtensionId ? ExtensionId : "");
		}

		bool HasValidOptionalStage(const FArdaRHIShaderRef& Shader, EArdaRHIShaderStage Expected) noexcept
		{
			return !Shader || Shader->GetStage() == Expected;
		}

		void AddUniqueShaderLayouts(eastl::vector<FArdaRHIBindingLayoutRef>& Destination,
		    const FArdaGlobalShaderInstance* Shader)
		{
			if (!Shader)
			{
				return;
			}
			for (const auto& Layout : Shader->GetBindingLayouts())
			{
				if (eastl::find(Destination.begin(), Destination.end(), Layout) == Destination.end())
				{
					Destination.push_back(Layout);
				}
			}
		}
	}

	size_t HashValue(const FArdaRHIRasterState& V) noexcept
	{
		size_t H = 0;
		ArdaHashCombine(H, static_cast<uint8_t>(V.mFillMode));
		ArdaHashCombine(H, static_cast<uint8_t>(V.mCullMode));
		ArdaHashCombine(H, V.mbFrontCounterClockwise);
		ArdaHashCombine(H, V.mbDepthClip);
		ArdaHashCombine(H, V.mbScissor);
		return H;
	}

	size_t HashValue(const FArdaRHIDepthStencilState& V) noexcept
	{
		size_t H = 0;
		ArdaHashCombine(H, V.mbDepthTest);
		ArdaHashCombine(H, V.mbDepthWrite);
		ArdaHashCombine(H, static_cast<uint8_t>(V.mDepthFunc));
		return H;
	}

	size_t HashValue(const FArdaRHIBlendTargetState& V) noexcept
	{
		size_t H = 0;
		ArdaHashCombine(H, V.mbEnable);
		ArdaHashCombine(H, static_cast<uint8_t>(V.mSourceColor));
		ArdaHashCombine(H, static_cast<uint8_t>(V.mDestinationColor));
		ArdaHashCombine(H, static_cast<uint8_t>(V.mSourceAlpha));
		ArdaHashCombine(H, static_cast<uint8_t>(V.mDestinationAlpha));
		return H;
	}

	size_t HashValue(const FArdaRHIBlendState& V) noexcept
	{
		size_t H = 0;
		ArdaHashCombine(H, V.mbAlphaToCoverage);
		for (const auto& Target : V.mTargets)
		{
			ArdaHashCombine(H, HashValue(Target));
		}
		return H;
	}

	size_t HashValue(const FArdaRHIComputePipelineDesc& V) noexcept
	{
		return HashPipelineDesc(V);
	}

	size_t HashValue(const FArdaRHIGraphicsPipelineDesc& V) noexcept
	{
		return HashPipelineDesc(V);
	}

	size_t HashValue(const FArdaRHIMeshletPipelineDesc& V) noexcept
	{
		return HashPipelineDesc(V);
	}

	size_t HashValue(const FArdaRHIRayTracingPipelineShaderDesc& V) noexcept
	{
		return HashPipelineDesc(V);
	}

	size_t HashValue(const FArdaRHIRayTracingHitGroupDesc& V) noexcept
	{
		return HashPipelineDesc(V);
	}

	size_t HashValue(const FArdaRHIRayTracingPipelineDesc& V) noexcept
	{
		return HashPipelineDesc(V);
	}

	size_t HashValue(const FArdaRHIWorkGraphPipelineDesc& V) noexcept
	{
		return HashPipelineDesc(V);
	}

	FArdaRHIStatus Validate(const FArdaRHIComputePipelineDesc& V)
	{
		if (V.mExtension.mId.empty() && !V.mExtension.mArguments.empty())
		{
			return detail::Invalid("Compute pipeline extension arguments require an extension ID.");
		}
		if (!V.mComputeShader || V.mComputeShader->GetStage() != EArdaRHIShaderStage::Compute)
		{
			return detail::Invalid("Compute pipeline requires a compute shader.");
		}
		return {};
	}

	FArdaRHIStatus Validate(const FArdaRHIGraphicsPipelineDesc& V)
	{
		if (!V.mVertexShader || V.mVertexShader->GetStage() != EArdaRHIShaderStage::Vertex)
		{
			return detail::Invalid("Graphics pipeline requires a vertex shader.");
		}
		if (!HasValidOptionalStage(V.mHullShader, EArdaRHIShaderStage::Hull) ||
		    !HasValidOptionalStage(V.mDomainShader, EArdaRHIShaderStage::Domain) ||
		    !HasValidOptionalStage(V.mGeometryShader, EArdaRHIShaderStage::Geometry) ||
		    !HasValidOptionalStage(V.mPixelShader, EArdaRHIShaderStage::Pixel))
		{
			return detail::Invalid("Graphics pipeline shader has the wrong stage.");
		}
		if (V.mSampleCount == 0 || V.mColorFormats.size() > ArdaRHIMaxRenderTargets)
		{
			return detail::Invalid("Graphics pipeline sample count and attachment formats are invalid.");
		}
		if (V.mTopology == EArdaRHIPrimitiveTopology::PatchList && V.mPatchControlPoints == 0)
		{
			return detail::Invalid("Patch-list pipelines require control points.");
		}
		return {};
	}

	FArdaRHIStatus Validate(const FArdaRHIMeshletPipelineDesc& V)
	{
		if (!V.mMeshShader || V.mMeshShader->GetStage() != EArdaRHIShaderStage::Mesh)
		{
			return detail::Invalid("Meshlet pipeline requires a mesh shader.");
		}
		if (!HasValidOptionalStage(V.mAmplificationShader, EArdaRHIShaderStage::Amplification) ||
		    !HasValidOptionalStage(V.mPixelShader, EArdaRHIShaderStage::Pixel))
		{
			return detail::Invalid("Meshlet pipeline shader has the wrong stage.");
		}
		if (V.mSampleCount == 0 || V.mColorFormats.size() > ArdaRHIMaxRenderTargets)
		{
			return detail::Invalid("Meshlet pipeline sample count and attachment formats are invalid.");
		}
		return {};
	}

	FArdaRHIStatus Validate(const FArdaRHIRayTracingPipelineDesc& V)
	{
		if (V.mShaders.empty() || V.mMaxRecursionDepth == 0)
		{
			return detail::Invalid("Ray-tracing pipelines require shaders and non-zero recursion depth.");
		}
		for (const auto& S : V.mShaders)
		{
			if (S.mExportName.empty() || !S.mShader ||
			    !HasAnyFlags(EArdaRHIShaderStage::AllRayTracing, S.mShader->GetStage()))
			{
				return detail::Invalid("Ray-tracing pipeline shader exports require a name and ray-tracing shader.");
			}
		}
		for (const auto& H : V.mHitGroups)
		{
			if (H.mExportName.empty() || (!H.mClosestHitShader && !H.mAnyHitShader && !H.mIntersectionShader))
			{
				return detail::Invalid("Ray-tracing hit groups require a name and at least one shader.");
			}
			if (H.mbProceduralPrimitive && !H.mIntersectionShader)
			{
				return detail::Invalid("Procedural ray-tracing hit groups require an intersection shader.");
			}
		}
		return {};
	}

	FArdaComputePipelineStateInitializer FArdaComputePipelineStateInitializer::FromGlobalShader(
	    const FArdaGlobalShaderInstance& Shader,
	    const char* DebugName)
	{
		FArdaComputePipelineStateInitializer Result;
		Result.mDesc.mComputeShader = Shader.GetShader();
		Result.mDesc.mBindingLayouts = Shader.GetBindingLayouts();
		Result.mDesc.mDebugName = DebugName ? DebugName : Shader.GetType().GetName();
		return Result;
	}

	FArdaGraphicsPipelineStateInitializer FArdaGraphicsPipelineStateInitializer::FromGlobalShaders(
	    const FArdaGlobalShaderInstance& VertexShader,
	    const FArdaGlobalShaderInstance* PixelShader,
	    const FArdaRHIInputLayoutRef& InputLayout,
	    const FArdaRHIGraphicsPipelineDesc& FixedState)
	{
		return FromGlobalShaders(VertexShader, nullptr, nullptr, nullptr, PixelShader, InputLayout, FixedState);
	}

	FArdaGraphicsPipelineStateInitializer FArdaGraphicsPipelineStateInitializer::FromGlobalShaders(
	    const FArdaGlobalShaderInstance& VertexShader,
	    const FArdaGlobalShaderInstance* HullShader,
	    const FArdaGlobalShaderInstance* DomainShader,
	    const FArdaGlobalShaderInstance* GeometryShader,
	    const FArdaGlobalShaderInstance* PixelShader,
	    const FArdaRHIInputLayoutRef& InputLayout,
	    const FArdaRHIGraphicsPipelineDesc& FixedState)
	{
		FArdaGraphicsPipelineStateInitializer Result;
		Result.mDesc = FixedState;
		Result.mDesc.mInputLayout = InputLayout;
		Result.mDesc.mVertexShader = VertexShader.GetShader();
		Result.mDesc.mHullShader = HullShader ? HullShader->GetShader() : FArdaRHIShaderRef{};
		Result.mDesc.mDomainShader = DomainShader ? DomainShader->GetShader() : FArdaRHIShaderRef{};
		Result.mDesc.mGeometryShader = GeometryShader ? GeometryShader->GetShader() : FArdaRHIShaderRef{};
		Result.mDesc.mPixelShader = PixelShader ? PixelShader->GetShader() : FArdaRHIShaderRef{};
		Result.mDesc.mBindingLayouts = VertexShader.GetBindingLayouts();
		for (const FArdaGlobalShaderInstance* Extra : {HullShader, DomainShader, GeometryShader, PixelShader})
		{
			AddUniqueShaderLayouts(Result.mDesc.mBindingLayouts, Extra);
		}
		return Result;
	}

	FArdaMeshletPipelineStateInitializer FArdaMeshletPipelineStateInitializer::FromGlobalShaders(
	    const FArdaGlobalShaderInstance& MeshShader,
	    const FArdaGlobalShaderInstance* AmplificationShader,
	    const FArdaGlobalShaderInstance* PixelShader,
	    const FArdaRHIMeshletPipelineDesc& FixedState)
	{
		FArdaMeshletPipelineStateInitializer Result;
		Result.mDesc = FixedState;
		Result.mDesc.mAmplificationShader =
		    AmplificationShader ? AmplificationShader->GetShader() : FArdaRHIShaderRef{};
		Result.mDesc.mMeshShader = MeshShader.GetShader();
		Result.mDesc.mPixelShader = PixelShader ? PixelShader->GetShader() : FArdaRHIShaderRef{};
		Result.mDesc.mBindingLayouts = MeshShader.GetBindingLayouts();
		AddUniqueShaderLayouts(Result.mDesc.mBindingLayouts, AmplificationShader);
		AddUniqueShaderLayouts(Result.mDesc.mBindingLayouts, PixelShader);
		return Result;
	}

	FArdaRHIStatus RegisterArdaComputePipelineExtension(
	    eastl::shared_ptr<const IArdaComputePipelineExtensionHandler> Handler)
	{
		if (!Handler || !Handler->GetBackendName() || !*Handler->GetBackendName() || !Handler->GetExtensionId() ||
		    !*Handler->GetExtensionId())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Compute pipeline extension registration requires a valid handler with backend name and extension ID.");
		}
		const auto Key = MakeComputeExtensionKey(Handler->GetBackendName(), Handler->GetExtensionId());
		auto& Registry = ComputeExtensionRegistry();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		const auto Existing = Registry.mHandlers.find(Key);
		if (Existing != Registry.mHandlers.end())
		{
			if (Existing->second == Handler)
			{
				return {};
			}
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Duplicate compute pipeline extension handler for this backend and extension ID.");
		}
		Registry.mHandlers.emplace(Key, eastl::move(Handler));
		return {};
	}

	FArdaRHIStatus UnregisterArdaComputePipelineExtension(const char* BackendName, const char* ExtensionId)
	{
		if (!BackendName || !*BackendName || !ExtensionId || !*ExtensionId)
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "UnregisterArdaComputePipelineExtension requires a backend name and extension ID.");
		}
		const auto Key = MakeComputeExtensionKey(BackendName, ExtensionId);
		auto& Registry = ComputeExtensionRegistry();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		const auto Existing = Registry.mHandlers.find(Key);
		if (Existing == Registry.mHandlers.end())
		{
			return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Unknown compute pipeline extension handler.");
		}
		Registry.mHandlers.erase(Existing);
		return {};
	}

	eastl::shared_ptr<const IArdaComputePipelineExtensionHandler> FindArdaComputePipelineExtension(
	    const char* BackendName,
	    const char* ExtensionId)
	{
		if (!BackendName || !*BackendName || !ExtensionId || !*ExtensionId)
		{
			return {};
		}
		const auto Key = MakeComputeExtensionKey(BackendName, ExtensionId);
		auto& Registry = ComputeExtensionRegistry();
		std::lock_guard<std::mutex> Lock(Registry.mMutex);
		const auto Existing = Registry.mHandlers.find(Key);
		return Existing == Registry.mHandlers.end() ? nullptr : Existing->second;
	}
}

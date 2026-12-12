#include "ArdaD3D12Internal.h"

namespace arda::d3d12_detail
{
	void FArdaD3D12ProviderDevice::InitializePipelineCache()
	{
		if (mPipelineCacheDirectory.empty())
		{
			return;
		}
		ComPtr<ID3D12Device1> Device1;
		if (FAILED(mD3DDevice.As(&Device1)))
		{
			return;
		}

		const eastl::string BackendName = "native-d3d12";
		const auto Path = MakeArdaPipelineCachePath(mPipelineCacheDirectory, BackendName);
		std::error_code Error;
		const bool bExists = std::filesystem::exists(Path, Error);
		const bool bValid = bExists && ReadArdaPipelineCacheBlob(Path, BackendName, mPipelineCacheSource);
		HRESULT Result = Device1->CreatePipelineLibrary(
		    bValid && !mPipelineCacheSource.empty() ? mPipelineCacheSource.data() : nullptr,
		    bValid ? mPipelineCacheSource.size() : 0,
		    IID_PPV_ARGS(&mPipelineLibrary));
		if (FAILED(Result) && bValid)
		{
			LogArdaPipelineCacheMessage(mDiagnosticCallback,
			    EArdaDiagnosticSeverity::Warning,
			    "D3D12 rejected persistent pipeline library data; using an empty library.");
			mPipelineCacheSource.clear();
			Result = Device1->CreatePipelineLibrary(nullptr, 0, IID_PPV_ARGS(&mPipelineLibrary));
		}
		else if (bExists && !bValid)
		{
			LogArdaPipelineCacheMessage(mDiagnosticCallback,
			    EArdaDiagnosticSeverity::Warning,
			    "Ignoring a corrupt, truncated, or wrong-backend pipeline cache blob.");
		}
		if (FAILED(Result))
		{
			mPipelineLibrary.Reset();
			LogArdaPipelineCacheMessage(mDiagnosticCallback,
			    EArdaDiagnosticSeverity::Warning,
			    "ID3D12PipelineLibrary is unavailable for this device.");
		}
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateShader(const FArdaRHIShaderDesc& Desc)
	{
		auto Shader = eastl::make_shared<FArdaD3D12Shader>();
		const auto* Begin = static_cast<const uint8_t*>(Desc.mBytecode);
		Shader->mBytecode.assign(Begin, Begin + Desc.mBytecodeSize);
		Shader->mStage = Desc.mStage;
		return {Shader, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateFramebuffer(
	    const FArdaProviderFramebufferCreateInfo& Info)
	{
		auto Framebuffer = eastl::make_shared<FArdaD3D12Framebuffer>();
		const auto ResolveView = [&](const FArdaProviderFramebufferTarget& Target,
		                             bool bDepth) -> TArdaRHIResult<D3D12_CPU_DESCRIPTOR_HANDLE>
		{
			auto* Texture = As<FArdaD3D12Texture>(Target.mTexture);
			FArdaRHIFramebufferAttachment Attachment;
			if (auto Status =
			        ResolveArdaRHIFramebufferAttachment(Texture->mDesc, Target.mTarget.mAttachment, bDepth, Attachment);
			    !Status)
			{
				return Fail<D3D12_CPU_DESCRIPTOR_HANDLE>(eastl::move(Status));
			}
			const auto Support = QueryFormatSupport(Attachment.mFormat);
			if (bDepth && Attachment.mSubresources.mPlaneCount != GetArdaRHIFormatPlaneCount(Attachment.mFormat))
			{
				return Fail<D3D12_CPU_DESCRIPTOR_HANDLE>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "D3D12 depth-stencil attachment views require all format planes."));
			}
			if (bDepth ? !Support.mbDepthStencilAttachment : !Support.mbColorAttachment)
			{
				return Fail<D3D12_CPU_DESCRIPTOR_HANDLE>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "The native format cannot be used in this D3D12 framebuffer attachment slot."));
			}
			return GetAttachmentView(*Texture,
			    Attachment.mSubresources,
			    bDepth,
			    Attachment.mFormat,
			    Attachment.mbReadOnly);
		};
		for (const auto& Target : Info.mColors)
		{
			const auto View = ResolveView(Target, false);
			if (!View)
			{
				return Fail<FArdaProviderObjectRef>(View.mStatus);
			}
			Framebuffer->mRtvs.push_back(View.mValue);
			Framebuffer->mRetainedTextures.push_back(Target.mTexture);
		}
		if (Info.mDepth.mTexture)
		{
			const auto View = ResolveView(Info.mDepth, true);
			if (!View)
			{
				return Fail<FArdaProviderObjectRef>(View.mStatus);
			}
			Framebuffer->mDsv = View.mValue;
			Framebuffer->mbHasDepth = true;
			Framebuffer->mRetainedTextures.push_back(Info.mDepth.mTexture);
		}
		return {Framebuffer, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateGraphicsPipeline(
	    const FArdaProviderGraphicsPipelineCreateInfo& Info)
	{
		auto Pipeline = eastl::make_shared<FArdaD3D12Pipeline>();
		auto Root =
		    CreateRootSignature(Info.mBindingLayouts, Pipeline->mLayoutItemCounts, Pipeline->mPushConstantRoots);
		if (!Root)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Root.mStatus));
		}
		Pipeline->mRootSignature = eastl::move(Root.mValue);

		const auto Bytecode = [](const FArdaProviderObjectRef& Object)
		{
			D3D12_SHADER_BYTECODE Result{};
			if (auto* Shader = AsOrNull<FArdaD3D12Shader>(Object))
			{
				Result.pShaderBytecode = Shader->mBytecode.data();
				Result.BytecodeLength = Shader->mBytecode.size();
			}
			return Result;
		};
		eastl::vector<D3D12_INPUT_ELEMENT_DESC> InputElements;
		if (Info.mInputLayout)
		{
			InputElements.reserve(Info.mInputLayout->mAttributes.size());
			for (const auto& Attribute : Info.mInputLayout->mAttributes)
			{
				for (uint32_t Element = 0; Element < eastl::max(1u, Attribute.mArraySize); ++Element)
				{
					D3D12_INPUT_ELEMENT_DESC Native{};
					Native.SemanticName = Attribute.mSemanticName.c_str();
					Native.SemanticIndex = Element;
					Native.Format = ToDxgi(Attribute.mFormat);
					Native.InputSlot = Attribute.mBufferIndex;
					Native.AlignedByteOffset =
					    Attribute.mOffset + Element * GetArdaRHIFormatElementSize(Attribute.mFormat);
					Native.InputSlotClass = Attribute.mbInstanced ? D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA
					                                              : D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
					Native.InstanceDataStepRate = Attribute.mbInstanced ? 1u : 0u;
					InputElements.push_back(Native);
				}
			}
		}

		D3D12_GRAPHICS_PIPELINE_STATE_DESC Desc{};
		Desc.pRootSignature = Pipeline->mRootSignature.Get();
		Desc.VS = Bytecode(Info.mVertexShader);
		Desc.HS = Bytecode(Info.mHullShader);
		Desc.DS = Bytecode(Info.mDomainShader);
		Desc.GS = Bytecode(Info.mGeometryShader);
		Desc.PS = Bytecode(Info.mPixelShader);
		Desc.BlendState = ToD3D12BlendState(Info.mDesc.mBlendState);
		Desc.SampleMask = UINT_MAX;
		Desc.RasterizerState = ToD3D12RasterizerState(Info.mDesc.mRasterState, Info.mDesc.mSampleCount);
		Desc.DepthStencilState = ToD3D12DepthStencilState(Info.mDesc.mDepthStencilState);
		Desc.InputLayout = {InputElements.data(), static_cast<UINT>(InputElements.size())};
		switch (Info.mDesc.mTopology)
		{
		case EArdaRHIPrimitiveTopology::PointList:
			Desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
			Pipeline->mTopology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
			break;
		case EArdaRHIPrimitiveTopology::LineList:
			Desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
			Pipeline->mTopology = D3D_PRIMITIVE_TOPOLOGY_LINELIST;
			break;
		case EArdaRHIPrimitiveTopology::LineStrip:
			Desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
			Pipeline->mTopology = D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
			break;
		case EArdaRHIPrimitiveTopology::TriangleStrip:
			Desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			Pipeline->mTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
			break;
		case EArdaRHIPrimitiveTopology::PatchList:
			Desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
			Pipeline->mTopology = static_cast<D3D12_PRIMITIVE_TOPOLOGY>(
			    D3D_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + eastl::max(1u, Info.mDesc.mPatchControlPoints) - 1u);
			break;
		default:
			Desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			Pipeline->mTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
			break;
		}
		Desc.NumRenderTargets = static_cast<UINT>(Info.mDesc.mColorFormats.size());
		for (uint32_t Index = 0; Index < Desc.NumRenderTargets; ++Index)
		{
			Desc.RTVFormats[Index] = ToDxgi(Info.mDesc.mColorFormats[Index]);
		}
		Desc.DSVFormat = ToDxgi(Info.mDesc.mDepthFormat);
		Desc.SampleDesc.Count = Info.mDesc.mSampleCount;
		Desc.SampleDesc.Quality = 0;
		Desc.NodeMask = 0;
		Desc.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    LoadOrCreateCachedPipeline(
		        Info.mDesc.mPersistentCacheKey,
		        L"Graphics-",
		        "LoadGraphicsPipeline accepted a cached D3D12 PSO.",
		        [&](const wchar_t* Name)
		        {
			        return mPipelineLibrary->LoadGraphicsPipeline(Name, &Desc, IID_PPV_ARGS(&Pipeline->mPipeline));
		        },
		        [&]()
		        {
			        return mD3DDevice->CreateGraphicsPipelineState(&Desc, IID_PPV_ARGS(&Pipeline->mPipeline));
		        },
		        Pipeline->mPipeline),
		    "Failed to create a D3D12 graphics pipeline.");
		return {Pipeline, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateComputePipeline(
	    const FArdaProviderComputePipelineCreateInfo& Info)
	{
		auto* Shader = As<FArdaD3D12Shader>(Info.mComputeShader);
		auto Pipeline = eastl::make_shared<FArdaD3D12Pipeline>();
		eastl::vector<FArdaProviderObjectRef> ExtendedLayouts;
		const auto& Extension = Info.mDesc.mExtension;
		eastl::shared_ptr<const IArdaComputePipelineExtensionHandler> ExtensionHandler;
		if (!Extension.mId.empty())
		{
			if (auto Status = CheckComputePipelineExtension(Extension); !Status)
			{
				return Fail<FArdaProviderObjectRef>(eastl::move(Status));
			}
			ExtensionHandler = FindArdaComputePipelineExtension("native-d3d12", Extension.mId.c_str());
			if (!ExtensionHandler)
			{
				return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
				    "Compute pipeline extension handler is not registered."));
			}
			FArdaRHIBindingLayoutDesc HiddenDesc;
			if (ExtensionHandler->GetHiddenBindingLayout(Extension, HiddenDesc))
			{
				auto HiddenLayout = eastl::make_shared<FArdaD3D12BindingLayout>();
				HiddenLayout->mDesc = eastl::move(HiddenDesc);
				auto HiddenBinding = CreateBindingSet({}, HiddenLayout, {});
				if (!HiddenBinding)
				{
					return HiddenBinding;
				}
				Pipeline->mExtensionBinding = eastl::static_pointer_cast<FArdaD3D12BindingSet>(HiddenBinding.mValue);
				ExtendedLayouts = Info.mBindingLayouts;
				ExtendedLayouts.push_back(eastl::move(HiddenLayout));
			}
		}
		auto Root = CreateRootSignature(ExtendedLayouts.empty() ? Info.mBindingLayouts : ExtendedLayouts,
		    Pipeline->mLayoutItemCounts,
		    Pipeline->mPushConstantRoots);
		if (!Root)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Root.mStatus));
		}
		Pipeline->mRootSignature = eastl::move(Root.mValue);
		D3D12_COMPUTE_PIPELINE_STATE_DESC Desc{};
		Desc.pRootSignature = Pipeline->mRootSignature.Get();
		Desc.CS = {Shader->mBytecode.data(), Shader->mBytecode.size()};
		if (ExtensionHandler)
		{
			auto Status = ExtensionHandler->CreateNativePipeline(mD3DDevice.Get(),
			    Extension,
			    &Desc,
			    Pipeline->mPipeline.GetAddressOf());
			return Status ? FArdaProviderObjectResult{Pipeline, {}} : Fail<FArdaProviderObjectRef>(eastl::move(Status));
		}
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    LoadOrCreateCachedPipeline(
		        Info.mDesc.mPersistentCacheKey,
		        L"Compute-",
		        "LoadComputePipeline accepted a cached D3D12 PSO.",
		        [&](const wchar_t* Name)
		        {
			        return mPipelineLibrary->LoadComputePipeline(Name, &Desc, IID_PPV_ARGS(&Pipeline->mPipeline));
		        },
		        [&]()
		        {
			        return mD3DDevice->CreateComputePipelineState(&Desc, IID_PPV_ARGS(&Pipeline->mPipeline));
		        },
		        Pipeline->mPipeline),
		    "Failed to create a D3D12 compute pipeline.");
		return {Pipeline, {}};
	}

	FArdaProviderObjectResult FArdaD3D12ProviderDevice::CreateMeshletPipeline(
	    const FArdaProviderMeshletPipelineCreateInfo& Info)
	{
		if (mCapabilities.mMeshShaderTier == EArdaRHIMeshShaderTier::None)
		{
			return Fail<FArdaProviderObjectRef>(FArdaRHIStatus::Error(EArdaRHIResult::Unsupported,
			    "D3D12 mesh shaders are unsupported by this device."));
		}
		auto* Mesh = As<FArdaD3D12Shader>(Info.mMeshShader);
		auto* Amplification = AsOrNull<FArdaD3D12Shader>(Info.mAmplificationShader);
		auto* Pixel = AsOrNull<FArdaD3D12Shader>(Info.mPixelShader);

		ComPtr<ID3D12Device2> Device2;
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    mD3DDevice.As(&Device2),
		    "The D3D12 device cannot create pipeline-state streams.");

		auto Pipeline = eastl::make_shared<FArdaD3D12Pipeline>();
		auto Root =
		    CreateRootSignature(Info.mBindingLayouts, Pipeline->mLayoutItemCounts, Pipeline->mPushConstantRoots);
		if (!Root)
		{
			return Fail<FArdaProviderObjectRef>(eastl::move(Root.mStatus));
		}
		Pipeline->mRootSignature = eastl::move(Root.mValue);

		const auto Bytecode = [](const FArdaD3D12Shader* Shader)
		{
			return Shader ? D3D12_SHADER_BYTECODE{Shader->mBytecode.data(), Shader->mBytecode.size()}
			              : D3D12_SHADER_BYTECODE{};
		};
		FArdaMeshPipelineStream Stream{};
		Stream.mRoot.mValue = Pipeline->mRootSignature.Get();
		Stream.mAmplificationShader.mValue = Bytecode(Amplification);
		Stream.mMeshShader.mValue = Bytecode(Mesh);
		Stream.mPixelShader.mValue = Bytecode(Pixel);
		Stream.mBlend.mValue = ToD3D12BlendState(Info.mDesc.mBlendState);
		Stream.mSampleMask.mValue = UINT_MAX;
		Stream.mRasterizer.mValue = ToD3D12RasterizerState(Info.mDesc.mRasterState, Info.mDesc.mSampleCount);
		Stream.mDepthStencil.mValue = ToD3D12DepthStencilState(Info.mDesc.mDepthStencilState);
		switch (Info.mDesc.mTopology)
		{
		case EArdaRHIPrimitiveTopology::PointList:
			Stream.mTopology.mValue = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
			Pipeline->mTopology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
			break;
		case EArdaRHIPrimitiveTopology::LineList:
		case EArdaRHIPrimitiveTopology::LineStrip:
			Stream.mTopology.mValue = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
			Pipeline->mTopology = D3D_PRIMITIVE_TOPOLOGY_LINELIST;
			break;
		default:
			Stream.mTopology.mValue = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			Pipeline->mTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
			break;
		}
		Stream.mRenderTargets.mValue.NumRenderTargets = static_cast<UINT>(Info.mDesc.mColorFormats.size());
		for (uint32_t Index = 0; Index < Stream.mRenderTargets.mValue.NumRenderTargets; ++Index)
		{
			Stream.mRenderTargets.mValue.RTFormats[Index] = ToDxgi(Info.mDesc.mColorFormats[Index]);
		}
		Stream.mDepthFormat.mValue = ToDxgi(Info.mDesc.mDepthFormat);
		Stream.mSampleDesc.mValue.Count = Info.mDesc.mSampleCount;
		Stream.mSampleDesc.mValue.Quality = 0;

		const D3D12_PIPELINE_STATE_STREAM_DESC Desc{sizeof(Stream), &Stream};
		ARDA_D3D12_TRY_RET(FArdaProviderObjectRef,
		    LoadOrCreateCachedPipeline(
		        Info.mDesc.mPersistentCacheKey,
		        L"Meshlet-",
		        "LoadPipeline accepted a cached D3D12 meshlet PSO.",
		        [&](const wchar_t* Name)
		        {
			        ComPtr<ID3D12PipelineLibrary1> PipelineLibrary1;
			        const HRESULT Cast = mPipelineLibrary.As(&PipelineLibrary1);
			        return SUCCEEDED(Cast)
			            ? PipelineLibrary1->LoadPipeline(Name, &Desc, IID_PPV_ARGS(&Pipeline->mPipeline))
			            : Cast;
		        },
		        [&]()
		        {
			        return Device2->CreatePipelineState(&Desc, IID_PPV_ARGS(&Pipeline->mPipeline));
		        },
		        Pipeline->mPipeline),
		    "Failed to create a D3D12 mesh pipeline.");
		return {Pipeline, {}};
	}

	void FArdaD3D12ProviderDevice::FlushPipelineCache() noexcept
	{
		std::lock_guard<std::mutex> Lock(mPipelineCacheMutex);
		if (!mPipelineLibrary)
		{
			return;
		}
		if (mbPipelineCacheDirty)
		{
			const SIZE_T Size = mPipelineLibrary->GetSerializedSize();
			if (Size <= ArdaProviderPipelineCacheMaxPayloadSize)
			{
				eastl::vector<uint8_t> Payload(Size);
				if (SUCCEEDED(mPipelineLibrary->Serialize(Payload.data(), Payload.size())) &&
				    !WriteArdaPipelineCacheBlob(MakeArdaPipelineCachePath(mPipelineCacheDirectory, "native-d3d12"),
				        "native-d3d12",
				        Payload.data(),
				        Payload.size()))
				{
					LogArdaPipelineCacheMessage(mDiagnosticCallback,
					    EArdaDiagnosticSeverity::Warning,
					    "Failed to atomically save the D3D12 pipeline library.");
				}
			}
		}
		mPipelineLibrary.Reset();
		mPipelineCacheSource.clear();
		mbPipelineCacheDirty = false;
		mPipelineCacheDirectory.clear();
		mDiagnosticCallback = nullptr;
		mCapabilities.mbPipelineCachePersistence = false;
	}
}

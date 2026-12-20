#include "ArdaBackend.h"
#include "ArdaDependencyGraph.h"
#include "ArdaTestBackend.h"
#include "Graph/DefaultNodes/ArdaDependencyGraphNodes.h"
#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "Graph/Node/ArdaGraphEdit.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"
#include "RHI/Shaders/ArdaShaderCompiler.h"

#include <gtest/gtest.h>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>

namespace arda::inductor_gpu_tests
{
	using namespace arda;

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaCompiledComputeBindings)
		ARDA_SHADER_BUFFER_UAV(mFirst, 2, 3, EArdaRHIShaderStage::Compute)
		ARDA_SHADER_BUFFER_UAV(mSecond, 5, 0, EArdaRHIShaderStage::Compute)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaMultiWriterReadWriteBindings)
		ARDA_SHADER_BUFFER_UAV_ACCESS(mResource,
		    2,
		    3,
		    EArdaRHIShaderStage::Compute,
		    EArdaShaderResourceAccess::ReadWrite)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	struct FArdaBindlessPush
	{
		uint32_t mIndex = 0, mValue = 0;
	};
	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaBindlessShaderParameters)
		ARDA_SHADER_PUSH_CONSTANTS(FArdaBindlessPush, mSelection, 0, 1, EArdaRHIShaderStage::Compute)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaLocalRayParameters)
		ARDA_SHADER_BUFFER_UAV(mOutput, 0, 4, EArdaRHIShaderStage::RayGeneration)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaEmptyConformanceShaderParameters)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	struct FArdaInductorPipelineTrace
	{
		eastl::vector<FArdaRHIComputePipelineRef> mPipelines;
		eastl::vector<uint64_t> mKeys;
		eastl::vector<eastl::vector<FArdaRHIBindingSetRef>> mBindings;
	};

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaInductorAutoComputeParameters)
		ARDA_NODE_SHADER_BUFFER(mFirst, FArdaCompiledComputeBindings, mFirst)
		ARDA_NODE_SHADER_BUFFER(mSecond, FArdaCompiledComputeBindings, mSecond)
		ARDA_NODE_PARAMETER(FArdaRHIShaderRef, mShader)
		ARDA_NODE_PARAMETER(eastl::vector<FArdaRHIBindingLayoutRef>, mLayouts)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCount, 16)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<FArdaInductorPipelineTrace>, mTrace)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaAutoComputeTestNode
	    : TArdaNodeDefinition<FArdaAutoComputeTestNode, FArdaInductorAutoComputeParameters, EArdaNodeType::Compute>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.inductor.auto-compute-pipeline", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			FArdaDependencyKeyBuilder Key;
			Key.Resource(P.mFirst)
			    .Resource(P.mSecond)
			    .Value(P.mShader ? P.mShader->GetPersistentCacheHash() : 0)
			    .Value(P.mCount)
			    .Value(reinterpret_cast<uintptr_t>(P.mTrace.get()))
			    .Value(P.mLayouts.size());
			for (const auto& Layout : P.mLayouts)
			{
				Key.Value(Layout ? HashValue(Layout->GetDesc()) : 0);
			}
			return Key.Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			if (P.mShader)
			{
				FArdaInductorPipelineContribution Contribution;
				Contribution.mShader = P.mShader;
				Contribution.mBindingLayouts = P.mLayouts;
				Desc.mPipelineStages.push_back(eastl::move(Contribution));
			}
			Desc.mPipelines.push_back({"default", 0, EArdaPipelineStateKind::Compute});
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			const auto* Pipeline = Context.GetPipeline();
			if (!Pipeline || !Pipeline->mCompute)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "The compiler did not resolve the compute pipeline slot.");
			}
			P.mTrace->mPipelines.push_back(Pipeline->mCompute);
			P.mTrace->mKeys.push_back(Pipeline->mStableKey);
			P.mTrace->mBindings.push_back(Context.GetBindings());
			if (auto S = Context.SetComputeState(); !S)
			{
				return S;
			}
			Context.GetCommands().Dispatch(P.mCount, 1, 1);
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaAutoComputeTestNode, RunAutoCompute);
	ARDA_DEFINE_GRAPH_NODE(FArdaAutoComputeTestNode, RunAutoCompute);

	struct FArdaInductorFrameTrace
	{
		eastl::vector<uint32_t> mSlots;
		eastl::vector<const void*> mBuffers;
		eastl::vector<eastl::shared_ptr<eastl::vector<uint8_t>>> mOutputs;
	};

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaInductorFrameParameters)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mResource)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<FArdaInductorFrameTrace>, mTrace)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaFrameWriteNode
	    : TArdaNodeDefinition<FArdaFrameWriteNode, FArdaInductorFrameParameters, EArdaNodeType::Compute>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.inductor.frame-write", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			return FArdaDependencyKeyBuilder{}
			    .Resource(P.mResource)
			    .Value(reinterpret_cast<uintptr_t>(P.mTrace.get()))
			    .Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mAccesses.push_back(
			    {P.mResource, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess});
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& C,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			const auto Buffer = C.GetBuffer(P.mResource);
			P.mTrace->mSlots.push_back(C.GetFrameIndex());
			P.mTrace->mBuffers.push_back(Buffer.Get());
			return C.GetCommands().ClearBufferUInt(*Buffer, static_cast<uint32_t>(C.GetFrameSequence()));
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaFrameWriteNode, WriteFrame);
	ARDA_DEFINE_GRAPH_NODE(FArdaFrameWriteNode, WriteFrame);

	struct FArdaFrameReadNode
	    : TArdaNodeDefinition<FArdaFrameReadNode, FArdaInductorFrameParameters, EArdaNodeType::Copy>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.inductor.frame-read", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			return FArdaFrameWriteNode::GetCanonicalKey(P);
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mbSideEffect = true;
			Desc.mAccesses.push_back({P.mResource, EArdaDependencyAccess::Read, EArdaRHIResourceState::CopySource});
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& C,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return C.ReadbackBuffer(P.mResource, P.mTrace->mOutputs[C.GetFrameSequence() - 1]);
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaFrameReadNode, ReadFrame);
	ARDA_DEFINE_GRAPH_NODE(FArdaFrameReadNode, ReadFrame);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaMultiWriterReadWriteParameters)
		ARDA_NODE_SHADER_BUFFER(mResource, FArdaMultiWriterReadWriteBindings, mResource)
		ARDA_NODE_PARAMETER(FArdaRHIShaderRef, mShader)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mWordCount, 16)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaMultiWriterReadWriteNode : TArdaNodeDefinition<FArdaMultiWriterReadWriteNode,
	                                           FArdaMultiWriterReadWriteParameters,
	                                           EArdaNodeType::Compute>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.inductor.multi-writer-read-write", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			return FArdaDependencyKeyBuilder{}
			    .Resource(P.mResource)
			    .Value(P.mShader ? P.mShader->GetPersistentCacheHash() : 0)
			    .Value(P.mWordCount)
			    .Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mPipelineStages.push_back({P.mShader});
			Desc.mPipelines.push_back({"default", 0, EArdaPipelineStateKind::Compute});
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			if (const auto Status = Context.SetComputeState(); !Status)
			{
				return Status;
			}
			Context.GetCommands().Dispatch(P.mWordCount, 1, 1);
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaMultiWriterReadWriteNode, UpdateMultiWriter);
	ARDA_DEFINE_GRAPH_NODE(FArdaMultiWriterReadWriteNode, UpdateMultiWriter);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaInductorImageAliasParameters)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mTexture)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mBuffer)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mValue, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaImageAliasClearNode
	    : TArdaNodeDefinition<FArdaImageAliasClearNode, FArdaInductorImageAliasParameters, EArdaNodeType::Compute>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.inductor.alias-image-clear", 1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mAccesses.push_back(
			    {P.mTexture, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess});
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& C,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return C.GetCommands().ClearTextureUInt(*C.GetTexture(P.mTexture), {}, P.mValue);
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaImageAliasClearNode, ClearAliasImage);
	ARDA_DEFINE_GRAPH_NODE(FArdaImageAliasClearNode, ClearAliasImage);

	struct FArdaImageAliasCopyNode
	    : TArdaNodeDefinition<FArdaImageAliasCopyNode, FArdaInductorImageAliasParameters, EArdaNodeType::Copy>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.inductor.alias-image-copy", 1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mAccesses.push_back({P.mTexture, EArdaDependencyAccess::Read, EArdaRHIResourceState::CopySource});
			Desc.mAccesses.push_back({P.mBuffer, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest});
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& C,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return C.GetCommands().CopyTextureToBuffer(*C.GetBuffer(P.mBuffer),
			    {0, 1024},
			    *C.GetTexture(P.mTexture),
			    {});
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaImageAliasCopyNode, CopyAliasImage);
	ARDA_DEFINE_GRAPH_NODE(FArdaImageAliasCopyNode, CopyAliasImage);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaInductorFailureParameters)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mOutput)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mUndeclared)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbFail, false)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaFailureRecordingNode
	    : TArdaNodeDefinition<FArdaFailureRecordingNode, FArdaInductorFailureParameters, EArdaNodeType::Compute>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.inductor.failure", 1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc D;
			D.mAccesses.push_back({P.mOutput, EArdaDependencyAccess::Write, EArdaRHIResourceState::UnorderedAccess});
			return D;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& C,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			if (P.mUndeclared)
			{
				EXPECT_FALSE(C.GetBuffer(P.mUndeclared));
				return {};
			}
			auto Status = C.GetCommands().ClearBufferUInt(*C.GetBuffer(P.mOutput), 91);
			if (!Status)
			{
				return Status;
			}
			return P.mbFail ? FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "injected record failure") : Status;
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaFailureRecordingNode, RecordFailure);
	ARDA_DEFINE_GRAPH_NODE(FArdaFailureRecordingNode, RecordFailure);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaBindlessTestParameters)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mOutput)
		ARDA_NODE_PARAMETER(FArdaRHIShaderRef, mShader)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mIndex, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mOffset, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(bool, mbDuplicate, false)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<eastl::vector<FArdaRHIDescriptorTableRef>>, mTables)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaBindlessTestNode
	    : TArdaNodeDefinition<FArdaBindlessTestNode, FArdaBindlessTestParameters, EArdaNodeType::Compute>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.automatic-bindless", 1};
		}

		static FArdaRHIStatus DeclareResources(FArdaDependencyResourceContext& C, FArdaParameters& P)
		{
			FArdaRHIBufferDesc D;
			D.mByteSize = 64;
			D.mStructureStride = 4;
			D.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess;
			return C.Buffer(P.mOutput, "Output", D);
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			return FArdaDependencyKeyBuilder{}
			    .Resource(P.mOutput)
			    .Value(P.mShader ? P.mShader->GetPersistentCacheHash() : 0)
			    .Value(P.mIndex)
			    .Value(P.mOffset)
			    .Value(P.mbDuplicate)
			    .Value(reinterpret_cast<uintptr_t>(P.mTables.get()))
			    .Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc D;
			D.mPipelineStages.push_back({P.mShader});
			D.mPipelines.push_back({"default", 0, EArdaPipelineStateKind::Compute});
			FArdaDependencyShaderValue Value;
			Value.mMember = "mSelection";
			const FArdaBindlessPush Push{UINT32_MAX, 100u * (P.mIndex + 1)};
			Value.mBytes.resize(sizeof(Push));
			std::memcpy(Value.mBytes.data(), &Push, sizeof(Push));
			Value.mDescriptorIndices.push_back(
			    {"partitions", 0, P.mIndex, EArdaRHIBindingType::StructuredBufferUAV, 0});
			D.BindShader<FArdaBindlessShaderParameters>({}, "default", {Value});
			FArdaDependencyBindlessTable T;
			T.mName = "partitions";
			T.mCapacity = 2;
			T.mLayout.mMaxCapacity = 2;
			T.mLayout.mVisibility = EArdaRHIShaderStage::Compute;
			T.mLayout.mRegisterSpaces = {{0, 2, EArdaRHIBindingType::StructuredBufferUAV}};
			FArdaDependencyBindlessEntry E;
			E.mType = EArdaRHIBindingType::StructuredBufferUAV;
			E.mArrayElement = P.mIndex;
			E.mResource = P.mOutput;
			E.mAccess = EArdaDependencyAccess::Write;
			E.mView.mBufferRange = {P.mOffset, 32};
			T.mEntries.push_back(E);
			if (P.mbDuplicate)
			{
				T.mEntries.push_back(E);
			}
			D.mBindlessTables.push_back(eastl::move(T));
			return D;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& C,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			const auto& T = C.GetDescriptorTable("partitions");
			if (!T || T->GetCapacity() != 2 || T->GetDesc().mItems.size() != 1 || C.GetBindings().size() != 2)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
				    "Automatic bindless table was not prepared.");
			}
			{
				static std::mutex Mutex;
				std::lock_guard<std::mutex> Lock(Mutex);
				P.mTables->push_back(T);
			}
			if (auto S = C.SetComputeState(); !S)
			{
				return S;
			}
			C.GetCommands().Dispatch(8, 1, 1);
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaBindlessTestNode, DispatchBindless);
	ARDA_DEFINE_GRAPH_NODE(FArdaBindlessTestNode, DispatchBindless);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaRayMissParameters)
		ARDA_NODE_PARAMETER(FArdaRHIShaderRef, mShader)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaRayMissNode : TArdaNodeDefinition<FArdaRayMissNode, FArdaRayMissParameters, EArdaNodeType::RayMiss>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.automatic-ray-miss", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			return FArdaDependencyKeyBuilder().Value(P.mShader->GetPersistentCacheHash()).Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mPipelineStages = {{P.mShader, {}, "miss"}};
			return Desc;
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaRayMissNode, RayTableMiss);
	ARDA_DEFINE_GRAPH_NODE(FArdaRayMissNode, RayTableMiss);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTableTestParameters)
		ARDA_NODE_PARAMETER(FArdaRHIShaderRef, mRaygen)
		ARDA_NODE_STAGE_INPUTS(FArdaGraphRayShader, mShaders)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mCase, 0)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<eastl::vector<FArdaRHIShaderTableRef>>, mTrace)
		ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mOutput)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaRayTableTestNode
	    : TArdaNodeDefinition<FArdaRayTableTestNode, FArdaTableTestParameters, EArdaNodeType::RayGeneration>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.automatic-ray-table", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			return FArdaDependencyKeyBuilder{}
			    .Value(P.mRaygen->GetPersistentCacheHash())
			    .Value(P.mCase)
			    .Resource(P.mOutput)
			    .Value(reinterpret_cast<uintptr_t>(P.mTrace.get()))
			    .Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters& P, const FArdaState&)
		{
			FArdaDependencyNodeDesc N;
			N.mbSideEffect = true;
			N.mPipelineStages = {{P.mRaygen, {}, "raygen"}};
			auto Config = eastl::make_shared<FArdaInductorPipelineConfiguration>();
			Config->mKind = EArdaPipelineStateKind::RayTracing;
			Config->mRayTracing.mDesc.mMaxPayloadSize = 4;
			N.mPipelines = {{"default", 0, EArdaPipelineStateKind::RayTracing, {}, Config}};
			if (P.mCase)
			{
				FArdaDependencyShaderTable T;
				T.mRecords = {{EArdaRHIShaderTableRecordType::RayGeneration, 0, "raygen"},
				    {EArdaRHIShaderTableRecordType::Miss, 0, "miss"}};
				if (P.mCase == 2)
				{
					T.mRecords[1].mExportName = "missing";
				}
				if (P.mCase == 3)
				{
					T.mRecords[1].mExportName = "raygen";
				}
				if (P.mCase == 4)
				{
					T.mRecords[1].mRecordIndex = 1;
				}
				if (P.mCase == 5)
				{
					T.mRecords.push_back(T.mRecords[1]);
				}
				if (P.mCase == 6)
				{
					auto& Local = T.mRecords[0].mLocalBindings;
					Local.mMetadata = &FArdaLocalRayParameters::GetStaticMetadata();
					Local.mResources = {{"mOutput", P.mOutput}};
				}
				N.mShaderTables.push_back(eastl::move(T));
			}
			return N;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& C,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			if (!C.GetShaderTable() || C.GetShaderTable()->GetEntryCount() != 2)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Expected two prepared ray records.");
			}
			P.mTrace->push_back(C.GetShaderTable());
			if (auto S = C.SetRayTracingState(); !S)
			{
				return S;
			}
			return C.GetCommands().DispatchRays(1, 1, 1);
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaRayTableTestNode, TraceRayTable);
	ARDA_DEFINE_GRAPH_NODE(FArdaRayTableTestNode, TraceRayTable);

	class FArdaInductorGpu : public FArdaTestBackendFixture
	{
	protected:
		void ConfigureTestBackend(FArdaBackendConfiguration& Configuration) override
		{
			Configuration.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
		}

		FArdaRHIShaderRef CreateConformanceShader(const char* Entry = "RegisteredCS",
		    EArdaRHIShaderStage Stage = EArdaRHIShaderStage::Compute,
		    const char* File = "ArdaGraphConformance.hlsl")
		{
			const auto Path = (std::filesystem::path(ARDA_RDG_TEST_SHADER_SOURCE_DIR) / File).string();
			FArdaShaderType::FArdaParameterMetadataFunction Metadata = []
			{
				return &FArdaEmptyConformanceShaderParameters::GetStaticMetadata();
			};
			if (std::strcmp(Entry, "RegisteredCS") == 0)
			{
				Metadata = []
				{
					return &FArdaCompiledComputeBindings::GetStaticMetadata();
				};
			}
			else if (std::strcmp(Entry, "MultiWriterReadWriteCS") == 0)
			{
				Metadata = []
				{
					return &FArdaMultiWriterReadWriteBindings::GetStaticMetadata();
				};
			}
			else if (std::strcmp(Entry, "BindlessCS") == 0)
			{
				Metadata = []
				{
					return &FArdaBindlessShaderParameters::GetStaticMetadata();
				};
			}
			else if (std::strcmp(Entry, "LocalRaygen") == 0)
			{
				Metadata = []
				{
					return &FArdaLocalRayParameters::GetStaticMetadata();
				};
			}
			FArdaShaderTypeRegistration Registration(Entry, Path.c_str(), Entry, Entry, Stage, Metadata);
			const auto Previous = GetShaderCompilerConfiguration();
			auto Configuration = Previous;
			Configuration.mbCompileMissingArtifacts = true;
			Configuration.mbCompileOutdatedArtifacts = true;
			ConfigureShaderCompiler(Configuration);
			const auto Compiled = EnsureRegisteredShaderArtifact(Registration.GetType(),
			    GetParam(),
			    0,
			    std::filesystem::path(ARDA_BACKEND_TEST_SHADER_DIR));
			ConfigureShaderCompiler(Previous);
			if (!Compiled || Compiled.mJobs.empty())
			{
				ADD_FAILURE() << (Compiled.mDiagnostics.empty() ? "No shader compilation job"
				                                                : Compiled.mDiagnostics.front().mMessage.c_str());
				return {};
			}
			std::ifstream Input(Compiled.mJobs.front().mOutputPath, std::ios::binary | std::ios::ate);
			if (!Input)
			{
				return {};
			}
			eastl::vector<uint8_t> Bytecode(static_cast<size_t>(Input.tellg()));
			Input.seekg(0);
			Input.read(reinterpret_cast<char*>(Bytecode.data()), Bytecode.size());
			FArdaRHIShaderDesc Desc;
			Desc.mStage = Stage;
			Desc.mEntryPoint = Entry;
			Desc.mBytecode = Bytecode.data();
			Desc.mBytecodeSize = Bytecode.size();
			Desc.mParameterMetadata = Metadata();
			auto Shader = mDevice->CreateShader(Desc);
			EXPECT_TRUE(Shader) << Shader.mStatus.mMessage.c_str();
			return Shader.mValue;
		}
	};

	TEST_P(FArdaInductorGpu, ComputePipelineReuseAndMissingShaderRejection)
	{
		const auto Shader = CreateConformanceShader();
		ASSERT_TRUE(Shader);
		uint32_t DirectSubmittedLists = 0;
		for (const bool bExplicitLayouts : {false, true})
		{
			SCOPED_TRACE(bExplicitLayouts ? "explicit layouts" : "schema-derived layouts");
			FArdaInductorAutoComputeParameters Parameters;
			Parameters.mShader = Shader;
			if (bExplicitLayouts)
			{
				for (uint32_t Space : {3u, 0u})
				{
					FArdaRHIBindingLayoutDesc Desc;
					Desc.mVisibility = EArdaRHIShaderStage::Compute;
					Desc.mRegisterSpace = Space;
					Desc.mbRegisterSpaceIsDescriptorSet = true;
					Desc.mItems.push_back({Space == 3 ? 2u : 5u, 1, EArdaRHIBindingType::StructuredBufferUAV});
					auto Created = mDevice->CreateBindingLayout(Desc);
					ASSERT_TRUE(Created);
					Parameters.mLayouts.push_back(eastl::move(Created.mValue));
				}
			}
			Parameters.mTrace = eastl::make_shared<FArdaInductorPipelineTrace>();
			auto FirstBytes = eastl::make_shared<eastl::vector<uint8_t>>();
			auto SecondBytes = eastl::make_shared<eastl::vector<uint8_t>>();
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mFramesInFlight = 1;
			Options.mbEnableAsyncCompute = false;
			Options.mbEnableCopyQueue = false;
			ASSERT_TRUE(Edit.SetOptions(Options));
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = Parameters.mCount * 4;
			Desc.mStructureStride = 4;
			Desc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess;
			const auto First = AllocateBuffer(Edit, Desc, "First compute output");
			const auto Second = AllocateBuffer(Edit, Desc, "Second compute output");
			ASSERT_TRUE(First && Second);
			Parameters.mFirst = First;
			Parameters.mSecond = Second;
			ASSERT_TRUE(ReadbackBuffer(Edit, {Edit.UseBuffer(First), FirstBytes}, "Read first"));
			ASSERT_TRUE(ReadbackBuffer(Edit, {Edit.UseBuffer(Second), SecondBytes}, "Read second"));
			const auto Produce = RunAutoCompute(Edit, Parameters, "Run inferred compute");
			ASSERT_TRUE(Produce);
			const auto Before = Graph.GetPipelineCacheStats();
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			uint64_t Revision = Graph.GetCompileResult().mRevision;
			EXPECT_GT(Revision, 0u);
			const auto CompiledCache = Graph.GetPipelineCacheStats();
			EXPECT_EQ(CompiledCache.mComputeEntries, Before.mComputeEntries);
			EXPECT_EQ(CompiledCache.mMisses, Before.mMisses);
			EXPECT_EQ(CompiledCache.mHits, Before.mHits);
			EXPECT_EQ(CompiledCache.mCreateFailures, 0u);
			EXPECT_TRUE(Parameters.mTrace->mPipelines.empty());
			ASSERT_EQ(Graph.GetCompileResult().mExecutionOrder.size(), 3u);
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder.front(), Produce.GetHandle());
			for (uint32_t Frame = 0; Frame < 4; ++Frame)
			{
				if (Frame == 3)
				{
					ASSERT_TRUE(Graph.Compile(true));
					EXPECT_GT(Graph.GetCompileResult().mRevision, Revision);
					Revision = Graph.GetCompileResult().mRevision;
					const auto RecompiledCache = Graph.GetPipelineCacheStats();
					EXPECT_EQ(RecompiledCache.mComputeEntries, CompiledCache.mComputeEntries + 1);
					EXPECT_EQ(RecompiledCache.mMisses, CompiledCache.mMisses + 1);
					EXPECT_EQ(RecompiledCache.mHits, CompiledCache.mHits);
				}
				FirstBytes->assign(Desc.mByteSize, 0xff);
				SecondBytes->assign(Desc.mByteSize, 0xff);
				const auto Execution = Graph.Execute();
				ASSERT_TRUE(Execution.mStatus && mDevice->WaitForIdle());
				EXPECT_EQ(Execution.mStateConformanceFailureCount, 0u);
				if (!bExplicitLayouts && Frame == 0)
				{
					DirectSubmittedLists = Execution.mSubmittedCommandListCount;
					EXPECT_GT(DirectSubmittedLists, 0u);
				}
				if (bExplicitLayouts)
				{
					EXPECT_EQ(Execution.mSubmittedCommandListCount, DirectSubmittedLists);
				}
				EXPECT_EQ(Graph.GetCompileResult().mRevision, Revision);
				ASSERT_EQ(Parameters.mTrace->mPipelines.size(), Frame + 1);
				EXPECT_EQ(Parameters.mTrace->mPipelines.back(), Parameters.mTrace->mPipelines.front());
				EXPECT_EQ(Parameters.mTrace->mKeys.back(), Parameters.mTrace->mKeys.front());
				ASSERT_EQ(Parameters.mTrace->mBindings.back().size(), 2u);
				if (Frame < 3)
				{
					EXPECT_EQ(Parameters.mTrace->mBindings.back(), Parameters.mTrace->mBindings.front());
				}
				const auto FrameCache = Graph.GetPipelineCacheStats();
				EXPECT_EQ(FrameCache.mComputeEntries, CompiledCache.mComputeEntries + 1);
				EXPECT_EQ(FrameCache.mMisses, CompiledCache.mMisses + 1);
				EXPECT_EQ(FrameCache.mHits, CompiledCache.mHits + (Frame == 3 ? 1u : 0u));
				EXPECT_EQ(FrameCache.mCreateFailures, 0u);
				ASSERT_EQ(FirstBytes->size(), Desc.mByteSize);
				ASSERT_EQ(SecondBytes->size(), Desc.mByteSize);
				for (uint32_t Index = 0; Index < Parameters.mCount; ++Index)
				{
					uint32_t A = 0, B = 0;
					std::memcpy(&A, FirstBytes->data() + Index * 4, 4);
					std::memcpy(&B, SecondBytes->data() + Index * 4, 4);
					EXPECT_EQ(A, 0xA2DA0000u + Index);
					EXPECT_EQ(B, (0xA2DA0000u + Index) ^ 0x12345678u);
				}
			}
		}

		// Compute shader cannot be borrowed through order or resource edges.
		for (const bool ExplicitOrder : {false, true})
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 64;
			Desc.mStructureStride = 4;
			FArdaInductorAutoComputeParameters P;
			P.mFirst = AllocateBuffer(Edit, Desc);
			P.mSecond = AllocateBuffer(Edit, Desc);
			P.mShader = Shader;
			P.mTrace = eastl::make_shared<FArdaInductorPipelineTrace>();
			const auto Producer = RunAutoCompute(Edit, P, "shader owner");
			P.mShader.Reset();
			const auto Missing = RunAutoCompute(Edit, P, "missing shader");
			ASSERT_TRUE(Producer && Missing);
			if (ExplicitOrder)
			{
				ASSERT_TRUE(Edit.Order(Producer, Missing));
			}
			Edit.Keep(P.mFirst);
			Edit.Keep(P.mSecond);
			ASSERT_TRUE(Edit.Commit());
			EXPECT_FALSE(Graph.Compile());
			EXPECT_TRUE(P.mTrace->mPipelines.empty());
		}
	}

	TEST_P(FArdaInductorGpu, FrameSlotsPlacedImageAliasingAndImportedTextureState)
	{
		struct FArdaUnregister
		{
			~FArdaUnregister()
			{
				(void)FArdaNodeRegistry::Get().Unregister("test.inductor.frame-read");
				(void)FArdaNodeRegistry::Get().Unregister("test.inductor.frame-write");
				(void)FArdaNodeRegistry::Get().Unregister("test.inductor.alias-image-copy");
				(void)FArdaNodeRegistry::Get().Unregister("test.inductor.alias-image-clear");
			}
		} Unregister;

		// Three frame slots preserve readbacks, tickets, and timing across recycling and recompile.
		for (const bool Persistent : {false, true})
		{
			SCOPED_TRACE(Persistent);
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mFramesInFlight = 3;
			Options.mbEnableGpuTiming = true;
			ASSERT_TRUE(Edit.SetOptions(Options));
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 64;
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			const auto Resource = AllocateBuffer(Edit,
			    Desc,
			    "frame storage",
			    Persistent ? EArdaGraphResourceLifetime::Persistent : EArdaGraphResourceLifetime::Transient);
			ASSERT_TRUE(Resource);
			auto Trace = eastl::make_shared<FArdaInductorFrameTrace>();
			for (uint32_t I = 0; I < 4; ++I)
			{
				Trace->mOutputs.push_back(eastl::make_shared<eastl::vector<uint8_t>>());
			}
			ASSERT_TRUE(WriteFrame(Edit, {Resource.GetHandle(), Trace}, "frame writer"));
			ASSERT_TRUE(ReadFrame(Edit, {Resource.GetHandle(), Trace}, "frame reader"));
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			const auto Revision = Graph.GetCompileResult().mRevision;
			eastl::vector<FArdaDependencyFrameTicket> Tickets;
			for (uint32_t I = 0; I < 3; ++I)
			{
				auto Submitted = Graph.Submit();
				ASSERT_TRUE(Submitted);
				Tickets.push_back(Submitted.mValue);
				EXPECT_TRUE(Trace->mOutputs[I]->empty());
				EXPECT_TRUE(Graph.IsComplete(Tickets.back()).mStatus);
			}
			EXPECT_EQ(Trace->mSlots, (eastl::vector<uint32_t>{0, 1, 2}));
			EXPECT_EQ(Trace->mBuffers[0] == Trace->mBuffers[1], Persistent);
			EXPECT_EQ(Trace->mBuffers[1] == Trace->mBuffers[2], Persistent);
			auto Recycled = Graph.Submit();
			ASSERT_TRUE(Recycled);
			Tickets.push_back(Recycled.mValue);
			ASSERT_EQ(Trace->mSlots.back(), 0u);
			EXPECT_EQ(Trace->mBuffers.back(), Trace->mBuffers.front());
			EXPECT_EQ(Graph.GetCompileResult().mRevision, Revision);
			for (uint32_t I = 0; I < Tickets.size(); ++I)
			{
				const auto Completed = Graph.Wait(Tickets[I]);
				ASSERT_TRUE(Completed.mStatus);
				EXPECT_EQ(Completed.mStateConformanceFailureCount, 0u);
				ASSERT_EQ(Trace->mOutputs[I]->size(), 64u);
				for (uint32_t Offset = 0; Offset < 64; Offset += 4)
				{
					uint32_t Value = 0;
					std::memcpy(&Value, Trace->mOutputs[I]->data() + Offset, 4);
					EXPECT_EQ(Value, I + 1);
				}
			}
			const auto Profile = Graph.GetTimingProfile();
			ASSERT_FALSE(Profile.empty());
			EXPECT_EQ(Profile.front().mSampleCount, 4u);
			EXPECT_GT(Profile.front().mGpuSeconds, 0.0);
			Graph.CollectTelemetry();
			EXPECT_FALSE(Graph.GetTimingProfile().empty());
			Trace->mOutputs.push_back(eastl::make_shared<eastl::vector<uint8_t>>());
			ASSERT_TRUE(Graph.Execute().mStatus);
			ASSERT_EQ(Trace->mOutputs.back()->size(), 64u);
			uint32_t NextValue = 0;
			std::memcpy(&NextValue, Trace->mOutputs.back()->data(), 4);
			EXPECT_EQ(NextValue, 5u);
			ASSERT_TRUE(Graph.Compile(true));
			EXPECT_TRUE(Graph.GetTimingProfile().empty());
			EXPECT_TRUE(Graph.Wait(Tickets.front()).mStatus);
			EXPECT_TRUE(Graph.IsComplete(Tickets.front()).mValue);
		}

		// Overlapping placed images reactivate across queues and repeated frames.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mObjective = EArdaInductorObjective::Memory;
			Options.mFramesInFlight = 2;
			ASSERT_TRUE(Edit.SetOptions(Options));
			FArdaRHITextureDesc TextureDesc;
			TextureDesc.mWidth = TextureDesc.mHeight = 256;
			TextureDesc.mFormat = EArdaRHIFormat::R32UInt;
			TextureDesc.mUsage = EArdaRHITextureUsage::UnorderedAccess;
			FArdaRHIBufferDesc BufferDesc;
			BufferDesc.mByteSize = 256 * 1024;
			eastl::array<eastl::shared_ptr<eastl::vector<uint8_t>>, 2> Outputs;
			FArdaGraphOperation PreviousCopy;
			for (uint32_t I = 0; I < 2; ++I)
			{
				const eastl::string Suffix = std::to_string(I).c_str();
				const auto Texture = AllocateTexture(Edit, TextureDesc, "image " + Suffix);
				const auto Buffer = AllocateBuffer(Edit, BufferDesc, "capture " + Suffix);
				ASSERT_TRUE(Texture && Buffer);
				const FArdaInductorImageAliasParameters P{Texture.GetHandle(), Buffer.GetHandle(), 100 + I};
				const auto Writer = ClearAliasImage(Edit, P, "clear image " + Suffix);
				const auto Copied = CopyAliasImage(Edit, P, "capture image " + Suffix);
				ASSERT_TRUE(Writer && Copied);
				if (PreviousCopy)
				{
					ASSERT_TRUE(Edit.Order(PreviousCopy, Writer));
				}
				PreviousCopy = Copied;
				Outputs[I] = eastl::make_shared<eastl::vector<uint8_t>>();
				ASSERT_TRUE(ReadbackBuffer(Edit, {Edit.UseBuffer(Buffer), Outputs[I]}, "read image " + Suffix));
			}
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			for (uint32_t Frame = 0; Frame < 4; ++Frame)
			{
				const auto Completed = Graph.Execute();
				ASSERT_TRUE(Completed.mStatus);
				EXPECT_EQ(Completed.mStateConformanceFailureCount, 0u);
				EXPECT_GE(Completed.mAliasingBarrierCount, 2u);
				EXPECT_TRUE(eastl::any_of(Completed.mStateConformanceRecords.begin(),
				    Completed.mStateConformanceRecords.end(),
				    [](const auto& Record)
				    {
					    return Record.mPassName.find("Activate image ") == 0;
				    }));
				for (uint32_t I = 0; I < Outputs.size(); ++I)
				{
					ASSERT_EQ(Outputs[I]->size(), BufferDesc.mByteSize);
					for (uint32_t Offset = 0; Offset < BufferDesc.mByteSize; Offset += 4)
					{
						uint32_t Value = 0;
						std::memcpy(&Value, Outputs[I]->data() + Offset, 4);
						if (Value != 100 + I)
						{
							ADD_FAILURE() << "Image " << I << " differs at byte " << Offset << ": " << Value;
							break;
						}
					}
				}
			}
		}

		// Preserves current imported texture state and ignores unused uninitialized imports.
		{
			FArdaRHITextureDesc TextureDesc;
			TextureDesc.mWidth = TextureDesc.mHeight = 4;
			TextureDesc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			TextureDesc.mUsage = EArdaRHITextureUsage::ShaderResource;
			auto Unused = mDevice->CreateTexture(TextureDesc);
			TextureDesc.mInitialState = EArdaRHIResourceState::Common;
			auto Used = mDevice->CreateTexture(TextureDesc);
			ASSERT_TRUE(Unused && Used);
			auto Setup = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
			ASSERT_TRUE(Setup && Setup.mValue->Open() &&
			    Setup.mValue->SetTextureState(*Used.mValue, {}, EArdaRHIResourceState::CopySource));
			Setup.mValue->CommitBarriers();
			ASSERT_TRUE(Setup.mValue->Close() && mDevice->ExecuteCommandList(Setup.mValue) && mDevice->WaitForIdle());
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(BindTexture(Edit, Unused.mValue, "unused uninitialized"));
			auto Texture = BindTexture(Edit, Used.mValue, "current state differs from creation");
			FArdaRHIBufferDesc BufferDesc;
			BufferDesc.mByteSize = 1024;
			auto Buffer = AllocateBuffer(Edit, BufferDesc, "pitched upload");
			ASSERT_TRUE(Texture && Buffer);
			FArdaMemoryUploadBufferParameters Upload;
			Upload.mDestination = Buffer.GetHandle();
			Upload.mBytes.resize(1024, 0x7F);
			ASSERT_TRUE(UploadBuffer(Edit, Upload, "upload") &&
			    BufferToTexture(Edit, {Texture.GetHandle(), {}, Buffer.GetHandle(), {0, 256}}, "copy"));
			Edit.Keep(Texture.GetHandle());
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			for (uint32_t Frame = 0; Frame < 3; ++Frame)
			{
				const auto Executed = Graph.Execute();
				ASSERT_TRUE(Executed.mStatus && mDevice->WaitForIdle());
				EXPECT_EQ(Executed.mStateConformanceFailureCount, 0u);
				auto Query = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
				ASSERT_TRUE(Query);
				const auto Snapshot = Query.mValue->QueryTextureState(*Used.mValue, {});
				ASSERT_TRUE(Snapshot);
				EXPECT_TRUE(Snapshot.mValue.IsConsistent());
				EXPECT_EQ(Snapshot.mValue.mFacadeState, EArdaRHIResourceState::CopySource);
			}
		}
	}

	TEST_P(FArdaInductorGpu, MultiWriterPartialOverwriteReadWriteAndConsecutiveUavBarriers)
	{
		const auto Shader = CreateConformanceShader("MultiWriterReadWriteCS");
		ASSERT_TRUE(Shader);

		// Partial overwrite and read-modify-write preserve earlier reader across frames and queues.
		for (const bool bComputeRW : {false, true})
		{
			constexpr uint32_t WordCount = 16;
			const uint32_t FirstValue = bComputeRW ? 0x22da00u : 0x1100u;
			for (const bool bAsyncQueues : {false, true})
			{
				SCOPED_TRACE(bComputeRW ? "compute-rw" : "upload-overwrite");
				SCOPED_TRACE(bAsyncQueues);
				FArdaDependencyGraph Graph(mDevice);
				FArdaGraphEdit Edit(Graph);
				FArdaInductorOptions Options;
				Options.mFramesInFlight = 2;
				Options.mbEnableAsyncCompute = bAsyncQueues;
				Options.mbEnableCopyQueue = bAsyncQueues;
				ASSERT_TRUE(Edit.SetOptions(Options));
				FArdaRHIBufferDesc Desc;
				Desc.mByteSize = WordCount * sizeof(uint32_t);
				Desc.mStructureStride = bComputeRW ? sizeof(uint32_t) : 0;
				Desc.mUsage = bComputeRW ? (EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess)
				                         : EArdaRHIBufferUsage::UnorderedAccess;
				const auto Resource = AllocateBuffer(Edit, Desc, "multi-writer");
				ASSERT_TRUE(Resource);
				auto BeforeBytes = eastl::make_shared<eastl::vector<uint8_t>>();
				auto AfterBytes = eastl::make_shared<eastl::vector<uint8_t>>();
				const auto FirstWrite = ClearBuffer(Edit, {Edit.UseBuffer(Resource), FirstValue}, "A first write");
				const auto FirstRead = ReadbackBuffer(Edit, {Edit.UseBuffer(Resource), BeforeBytes}, "B read first");
				FArdaGraphOperation SecondWrite;
				if (bComputeRW)
				{
					SecondWrite = UpdateMultiWriter(Edit, {Resource, Shader, WordCount}, "C read-modify-write");
				}
				else
				{
					FArdaMemoryUploadBufferParameters Overwrite;
					Overwrite.mDestination = Resource.GetHandle();
					Overwrite.mDestinationOffset = Desc.mByteSize / 2;
					Overwrite.mBytes.resize(Desc.mByteSize / 2);
					for (uint32_t Index = 0; Index < WordCount / 2; ++Index)
					{
						const uint32_t Value = 0xcc00u + Index;
						std::memcpy(Overwrite.mBytes.data() + Index * sizeof(Value), &Value, sizeof(Value));
					}
					SecondWrite = UploadBuffer(Edit, Overwrite, "C overwrite upper half");
				}
				const auto SecondRead = ReadbackBuffer(Edit, {Edit.UseBuffer(Resource), AfterBytes}, "D read final");
				ASSERT_TRUE(FirstWrite && FirstRead && SecondWrite && SecondRead && Edit.Commit() && Graph.Compile());
				EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder,
				    (eastl::vector<FArdaGraphNodeHandle>{FirstWrite.GetHandle(),
				        FirstRead.GetHandle(),
				        SecondWrite.GetHandle(),
				        SecondRead.GetHandle()}));
				for (uint32_t Frame = 0; Frame < 5; ++Frame)
				{
					BeforeBytes->assign(Desc.mByteSize, 0xff);
					AfterBytes->assign(Desc.mByteSize, 0xff);
					const auto Executed = Graph.Execute();
					ASSERT_TRUE(Executed.mStatus);
					EXPECT_EQ(Executed.mStateConformanceFailureCount, 0u);
					ASSERT_EQ(BeforeBytes->size(), Desc.mByteSize);
					ASSERT_EQ(AfterBytes->size(), Desc.mByteSize);
					for (uint32_t Index = 0; Index < WordCount; ++Index)
					{
						uint32_t Before = 0, After = 0;
						std::memcpy(&Before, BeforeBytes->data() + Index * sizeof(Before), sizeof(Before));
						std::memcpy(&After, AfterBytes->data() + Index * sizeof(After), sizeof(After));
						EXPECT_EQ(Before, FirstValue);
						const uint32_t Expected = bComputeRW
						    ? (FirstValue + 17u + Index)
						    : (Index < WordCount / 2 ? FirstValue : 0xcc00u + Index - WordCount / 2);
						EXPECT_EQ(After, Expected);
					}
				}
			}
		}

		// Consecutive same-queue UAV writes emit UAV barrier and preserve read-modify-write contents.
		{
			constexpr uint32_t WordCount = 4096;
			constexpr uint32_t FirstValue = 0x35ad00u;
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Options;
			Options.mFramesInFlight = 2;
			Options.mbEnableAsyncCompute = false;
			Options.mbEnableCopyQueue = false;
			ASSERT_TRUE(Edit.SetOptions(Options));
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = WordCount * sizeof(uint32_t);
			Desc.mStructureStride = sizeof(uint32_t);
			Desc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess;
			const auto Resource = AllocateBuffer(Edit, Desc, "consecutive UAV storage");
			ASSERT_TRUE(Resource);
			auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
			const auto FirstWrite = ClearBuffer(Edit, {Edit.UseBuffer(Resource), FirstValue}, "A first UAV write");
			const auto Update = UpdateMultiWriter(Edit, {Resource, Shader, WordCount}, "C UAV read-modify-write");
			const auto Read = ReadbackBuffer(Edit, {Edit.UseBuffer(Resource), Bytes}, "D read final contents");
			ASSERT_TRUE(FirstWrite && Update && Read && Edit.Commit() && Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder,
			    (eastl::vector<FArdaGraphNodeHandle>{FirstWrite.GetHandle(), Update.GetHandle(), Read.GetHandle()}));
			for (uint32_t Frame = 0; Frame < 5; ++Frame)
			{
				Bytes->assign(Desc.mByteSize, 0xff);
				const auto Executed = Graph.Execute();
				ASSERT_TRUE(Executed.mStatus);
				EXPECT_EQ(Executed.mStateConformanceFailureCount, 0u);
				for (const auto Checkpoint : {EArdaGraphStateCheckpoint::BeforeTransition,
				         EArdaGraphStateCheckpoint::AfterTransition,
				         EArdaGraphStateCheckpoint::AfterPass})
				{
					EXPECT_TRUE(eastl::any_of(Executed.mStateConformanceRecords.begin(),
					    Executed.mStateConformanceRecords.end(),
					    [&](const auto& Record)
					    {
						    return Record.mPassName == "C UAV read-modify-write" && Record.mCheckpoint == Checkpoint &&
						        Record.mExpectedState == EArdaRHIResourceState::UnorderedAccess &&
						        Record.IsConsistent();
					    }));
				}
				ASSERT_EQ(Bytes->size(), Desc.mByteSize);
				for (uint32_t Index = 0; Index < WordCount; ++Index)
				{
					uint32_t Value = 0;
					std::memcpy(&Value, Bytes->data() + Index * sizeof(Value), sizeof(Value));
					ASSERT_EQ(Value, FirstValue + 17u + Index);
				}
			}
		}
	}

	TEST_P(FArdaInductorGpu, RecordingFailureAndUndeclaredAccessPreventSubmissionAndPermitRepair)
	{
		struct FArdaUnregister
		{
			~FArdaUnregister()
			{
				(void)FArdaNodeRegistry::Get().Unregister("test.inductor.failure");
			}
		} Unregister;

		for (const bool Undeclared : {false, true})
		{
			SCOPED_TRACE(Undeclared);
			FArdaDependencyGraph G(mDevice);
			FArdaGraphEdit Edit(G);
			FArdaRHIBufferDesc D;
			D.mByteSize = 64;
			D.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			const auto Output = AllocateBuffer(Edit, D, "output").GetHandle();
			const auto Hidden = AllocateBuffer(Edit, D, "hidden").GetHandle();
			ASSERT_TRUE(RecordFailure(Edit,
			    {Output, Undeclared ? Hidden : FArdaDependencyResourceHandle{}, !Undeclared},
			    "writer"));
			auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
			ASSERT_TRUE(ReadbackBuffer(Edit, {Edit.UseBuffer(Output), Bytes}, "read"));
			ASSERT_TRUE(Edit.Commit() && G.Compile());
			const auto Failed = G.Execute();
			EXPECT_FALSE(Failed.mStatus);
			EXPECT_EQ(Failed.mSubmittedCommandListCount, 0u);
			EXPECT_TRUE(Bytes->empty());

			FArdaGraphEdit Repair(G);
			const auto RepairedOutput = AllocateBuffer(Repair, D, "output");
			ASSERT_TRUE(RecordFailure(Repair, {RepairedOutput, {}, false}, "writer"));
			ASSERT_TRUE(ReadbackBuffer(Repair, {Repair.UseBuffer(RepairedOutput), Bytes}, "read"));
			ASSERT_TRUE(Repair.Commit() && G.Compile());
			const auto Repaired = G.Execute();
			ASSERT_TRUE(Repaired.mStatus);
			EXPECT_EQ(Repaired.mStateConformanceFailureCount, 0u);
			ASSERT_EQ(Bytes->size(), 64u);
			for (size_t Offset = 0; Offset < Bytes->size(); Offset += 4)
			{
				uint32_t Value = 0;
				std::memcpy(&Value, Bytes->data() + Offset, 4);
				EXPECT_EQ(Value, 91u);
			}
		}
	}

	TEST_P(FArdaInductorGpu, AutomaticBindlessPartitionsAndPushParametersReplayWithoutRebinding)
	{
		FArdaDependencyGraph G(mDevice);
		FArdaGraphEdit Edit(G);
		FArdaInductorOptions O;
		O.mFramesInFlight = 1;
		O.mbEnableAsyncCompute = false;
		O.mbEnableCopyQueue = false;
		ASSERT_TRUE(Edit.SetOptions(O));
		FArdaBindlessTestParameters P;
		P.mShader = CreateConformanceShader("BindlessCS");
		ASSERT_TRUE(P.mShader);
		P.mTables = eastl::make_shared<eastl::vector<FArdaRHIDescriptorTableRef>>();
		const auto A = DispatchBindless(Edit, P, "lower");
		ASSERT_TRUE(A) << Edit.GetStatus().mMessage.c_str();
		P.mOutput = A.GetBuffer("Output");
		P.mIndex = 1;
		P.mOffset = 32;
		const auto B = DispatchBindless(Edit, P, "upper");
		ASSERT_TRUE(B);
		auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
		ASSERT_TRUE(ReadbackBuffer(Edit, {Edit.UseBuffer(P.mOutput), Bytes}, "read all"));
		const auto Before = G.GetPipelineCacheStats();
		ASSERT_TRUE(Edit.Commit() && G.Compile());
		EXPECT_FALSE(G.GetTopology().IsReachable(A.GetHandle(), B.GetHandle()));
		EXPECT_FALSE(G.GetTopology().IsReachable(B.GetHandle(), A.GetHandle()));
		const auto CompiledCache = G.GetPipelineCacheStats();
		EXPECT_EQ(CompiledCache.mComputeEntries, Before.mComputeEntries);
		EXPECT_EQ(CompiledCache.mMisses, Before.mMisses);
		EXPECT_EQ(CompiledCache.mHits, Before.mHits);
		EXPECT_TRUE(P.mTables->empty());
		for (uint32_t Frame = 0; Frame < 3; ++Frame)
		{
			const auto E = G.Execute();
			ASSERT_TRUE(E.mStatus && mDevice->WaitForIdle());
			EXPECT_EQ(E.mStateConformanceFailureCount, 0u);
			const auto FrameCache = G.GetPipelineCacheStats();
			EXPECT_EQ(FrameCache.mComputeEntries, CompiledCache.mComputeEntries + 1);
			EXPECT_EQ(FrameCache.mMisses, CompiledCache.mMisses + 1);
			EXPECT_EQ(FrameCache.mHits, CompiledCache.mHits + 1);
			EXPECT_EQ(FrameCache.mCreateFailures, 0u);
			ASSERT_EQ(P.mTables->size(), (Frame + 1) * 2u);
			ASSERT_EQ(Bytes->size(), 64u);
			for (uint32_t I = 0; I < 16; ++I)
			{
				uint32_t V;
				std::memcpy(&V, Bytes->data() + I * 4, 4);
				EXPECT_EQ(V, (I < 8 ? 100u : 200u) + I % 8);
			}
		}
		EXPECT_EQ(eastl::count(P.mTables->begin(), P.mTables->end(), (*P.mTables)[0]), 3);
		EXPECT_EQ(eastl::count(P.mTables->begin(), P.mTables->end(), (*P.mTables)[1]), 3);
		EXPECT_NE((*P.mTables)[0], (*P.mTables)[1]);

		const auto PreparedCache = G.GetPipelineCacheStats();
		FArdaGraphEdit AliasEdit(G);
		ASSERT_TRUE(AliasEdit.SetOptions(O));
		P.mOutput = {};
		P.mIndex = 0;
		P.mOffset = 0;
		const auto NextA = DispatchBindless(AliasEdit, P, "lower");
		ASSERT_TRUE(NextA);
		P.mOutput = NextA.GetBuffer("Output");
		P.mIndex = 1;
		P.mOffset = 32;
		ASSERT_TRUE(DispatchBindless(AliasEdit, P, "upper"));
		const auto NextRead = ReadbackBuffer(AliasEdit, {AliasEdit.UseBuffer(P.mOutput), Bytes}, "read all");
		P.mOffset = 0;
		const auto Alias = DispatchBindless(AliasEdit, P, "overlapping alias");
		auto FinalBytes = eastl::make_shared<eastl::vector<uint8_t>>();
		const auto FinalRead =
		    ReadbackBuffer(AliasEdit, {AliasEdit.UseBuffer(P.mOutput), FinalBytes}, "read overwritten");
		ASSERT_TRUE(NextRead && Alias && FinalRead && AliasEdit.Commit() && G.Compile());
		EXPECT_EQ(P.mTables->size(), 6u);
		EXPECT_TRUE(G.GetTopology().FindEdge(NextA.GetHandle(), Alias.GetHandle()));
		EXPECT_TRUE(G.GetTopology().FindEdge(NextRead.GetHandle(), Alias.GetHandle()));
		EXPECT_TRUE(G.GetTopology().FindEdge(Alias.GetHandle(), FinalRead.GetHandle()));
		EXPECT_FALSE(G.GetTopology().FindEdge(NextA.GetHandle(), FinalRead.GetHandle()));
		for (uint32_t Frame = 0; Frame < 3; ++Frame)
		{
			Bytes->assign(64, 0xff);
			FinalBytes->assign(64, 0xff);
			const auto Executed = G.Execute();
			ASSERT_TRUE(Executed.mStatus);
			EXPECT_EQ(Executed.mStateConformanceFailureCount, 0u);
			const auto FrameCache = G.GetPipelineCacheStats();
			EXPECT_EQ(FrameCache.mComputeEntries, PreparedCache.mComputeEntries);
			EXPECT_EQ(FrameCache.mMisses, PreparedCache.mMisses);
			EXPECT_EQ(FrameCache.mHits, PreparedCache.mHits + 3);
			EXPECT_EQ(FrameCache.mCreateFailures, 0u);
			EXPECT_EQ(P.mTables->size(), 6u + (Frame + 1) * 3u);
			for (uint32_t Index = 0; Index < 16; ++Index)
			{
				uint32_t BeforeV = 0, AfterV = 0;
				std::memcpy(&BeforeV, Bytes->data() + Index * 4, 4);
				std::memcpy(&AfterV, FinalBytes->data() + Index * 4, 4);
				EXPECT_EQ(BeforeV, (Index < 8 ? 100u : 200u) + Index % 8);
				EXPECT_EQ(AfterV, 200u + Index % 8);
			}
		}
		FArdaGraphEdit InvalidEdit(G);
		P.mOutput = {};
		P.mbDuplicate = true;
		EXPECT_FALSE(DispatchBindless(InvalidEdit, P, "duplicate index"));
		ASSERT_TRUE(InvalidEdit.Cancel());
	}

	TEST_P(FArdaInductorGpu, ShaderTablesPrepareReplayAndRejectInvalidExportRecords)
	{
		const auto Raygen =
		    CreateConformanceShader("EmptyRaygen", EArdaRHIShaderStage::RayGeneration, "ArdaGraphTables.hlsl");
		const auto Miss = CreateConformanceShader("EmptyMiss", EArdaRHIShaderStage::Miss, "ArdaGraphTables.hlsl");
		ASSERT_TRUE(Raygen && Miss);
		for (uint32_t Case = 0; Case < 7; ++Case)
		{
			SCOPED_TRACE(Case);
			FArdaDependencyGraph G(mDevice);
			FArdaGraphEdit Edit(G);
			const auto MissStage = RayTableMiss(Edit, {Miss});
			ASSERT_TRUE(MissStage);
			FArdaTableTestParameters P{Raygen,
			    {MissStage},
			    Case,
			    eastl::make_shared<eastl::vector<FArdaRHIShaderTableRef>>()};
			auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
			if (Case == 6)
			{
				P.mRaygen =
				    CreateConformanceShader("LocalRaygen", EArdaRHIShaderStage::RayGeneration, "ArdaGraphTables.hlsl");
				ASSERT_TRUE(P.mRaygen);
				FArdaRHIBufferDesc B;
				B.mByteSize = B.mStructureStride = 4;
				B.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess;
				const auto Output = AllocateBuffer(Edit, B, "local-output");
				ASSERT_TRUE(Output);
				P.mOutput = Output.GetHandle();
				ASSERT_TRUE(ReadbackBuffer(Edit, {Edit.UseBuffer(P.mOutput), Bytes}, "read-local"));
			}
			ASSERT_TRUE(TraceRayTable(Edit, P, "trace"));
			const auto Before = G.GetPipelineCacheStats();
			ASSERT_TRUE(Edit.Commit());
			const auto Compiled = G.Compile();
			const auto CompiledCache = G.GetPipelineCacheStats();
			EXPECT_EQ(CompiledCache.mRayTracingEntries, Before.mRayTracingEntries);
			EXPECT_EQ(CompiledCache.mMisses, Before.mMisses);
			EXPECT_EQ(CompiledCache.mHits, Before.mHits);
			EXPECT_EQ(CompiledCache.mCreateFailures, 0u);
			EXPECT_TRUE(P.mTrace->empty());
			ASSERT_TRUE(Compiled) << Compiled.mMessage.c_str();
			if (Case == 6 && std::string(GetParam()) == "native-vulkan")
			{
				const auto Submitted = G.Submit();
				ASSERT_FALSE(Submitted);
				EXPECT_EQ(Submitted.mStatus.mCode, EArdaRHIResult::Unsupported);
				EXPECT_FALSE(Submitted.mValue);
				EXPECT_TRUE(P.mTrace->empty());
				continue;
			}
			if (Case >= 2 && Case <= 5)
			{
				const auto Revision = G.GetCompileResult().mRevision;
				for (uint32_t Attempt = 0; Attempt < 2; ++Attempt)
				{
					const auto Submitted = G.Submit();
					ASSERT_FALSE(Submitted);
					EXPECT_FALSE(Submitted.mValue);
					EXPECT_EQ(Submitted.mStatus.mCode, EArdaRHIResult::InvalidArgument);
					EXPECT_TRUE(P.mTrace->empty());
					EXPECT_EQ(G.GetCompileResult().mRevision, Revision);
					const auto FailedCache = G.GetPipelineCacheStats();
					EXPECT_EQ(FailedCache.mRayTracingEntries, CompiledCache.mRayTracingEntries + 1);
					EXPECT_EQ(FailedCache.mMisses, CompiledCache.mMisses + 1);
					EXPECT_EQ(FailedCache.mHits, CompiledCache.mHits + Attempt);
					EXPECT_EQ(FailedCache.mCreateFailures, 0u);
				}
				continue;
			}
			for (uint32_t Frame = 0; Frame < 3; ++Frame)
			{
				const auto E = G.Execute();
				ASSERT_TRUE(E.mStatus && mDevice->WaitForIdle());
				ASSERT_EQ(P.mTrace->size(), Frame + 1);
				EXPECT_EQ(P.mTrace->back(), P.mTrace->front());
				const auto FrameCache = G.GetPipelineCacheStats();
				EXPECT_EQ(FrameCache.mRayTracingEntries, CompiledCache.mRayTracingEntries + 1);
				EXPECT_EQ(FrameCache.mMisses, CompiledCache.mMisses + 1);
				EXPECT_EQ(FrameCache.mHits, CompiledCache.mHits);
				EXPECT_EQ(FrameCache.mCreateFailures, 0u);
				if (Case == 6)
				{
					ASSERT_EQ(Bytes->size(), sizeof(uint32_t));
					uint32_t Value = 0;
					std::memcpy(&Value, Bytes->data(), sizeof(Value));
					EXPECT_EQ(Value, 123u);
				}
			}
		}
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaInductorGpu);
}

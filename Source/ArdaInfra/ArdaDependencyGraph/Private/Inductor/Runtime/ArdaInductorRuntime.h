#pragma once

#include "Graph/Node/ArdaDependencyGraph.h"
#include "Graph/Resources/ArdaGraphicsState.h"
#include "Inductor/Compiler/ArdaInductorCommandProgram.h"
#include "Inductor/Compiler/ArdaMemoryPlanner.h"
#include "Inductor/Rules/ArdaInductorPipeline.h"
#include "Inductor/Runtime/ArdaDependencyFrame.h"
#include "Inductor/Runtime/ArdaDependencyGraphExecution.h"
#include "Inductor/Runtime/ArdaInductorTiming.h"
#include "NativeCompute/ArdaNativeOperand.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Scheduling/ArdaRHICommandList.h"

#include <EASTL/shared_ptr.h>
#include <EASTL/unordered_map.h>
#include <EASTL/unordered_set.h>
#include <atomic>
#include <future>
#include <mutex>

namespace arda
{
	inline FArdaRHIStatus MakeArdaInductorRuntimeError(const char* Message)
	{
		return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, Message);
	}

	class FArdaInductorTimingAccumulator
	{
	public:
		void Configure(double Alpha, uint32_t HistoryCapacity);
		void Add(const eastl::string& Name,
		    double Seconds,
		    const eastl::vector<FArdaGraphNodeHandle>& Nodes = {},
		    uint64_t Sequence = 0,
		    EArdaRHIQueueType Queue = EArdaRHIQueueType::Graphics,
		    uint64_t Epoch = UINT64_MAX);
		eastl::vector<FArdaInductorTimingSample> Snapshot() const;
		eastl::vector<FArdaInductorNodeTiming> History() const;
		uint64_t GetEpoch() const;
		void Clear();

	private:
		mutable std::mutex mMutex;
		eastl::unordered_map<eastl::string, FArdaInductorTimingSample> mSamples;
		eastl::vector<FArdaInductorNodeTiming> mHistory;
		double mAlpha = 0.2;
		uint32_t mHistoryCapacity = 4096;
		uint32_t mHistoryCursor = 0;
		uint64_t mEpoch = 0;
	};

	struct FArdaInductorFrameTimer
	{
		eastl::string mName;
		FArdaRHITimerQueryRef mQuery;
		eastl::vector<FArdaGraphNodeHandle> mNodes;
		EArdaRHIQueueType mQueue = EArdaRHIQueueType::Graphics;
	};

	/** The native callback is the sole promise owner after registration. Discarding
	 * an unsubmitted list breaks that promise and cancels its wait automatically.
	 * Frame retirement publishes bytes to caller destinations in pass order.
	 */
	class FArdaInductorReadbackCompletions
	{
	public:
		[[nodiscard]] FArdaRHIDeviceToHostCopyCallback Register(eastl::shared_ptr<eastl::vector<uint8_t>> Destination,
		    uint32_t PassIndex);
		void SetSubmissions(const eastl::vector<uint64_t>& Submissions, const FArdaRHIDeviceRef& Device);
		[[nodiscard]] FArdaRHIStatus Drain(FArdaRHIStatus SubmissionStatus);
		[[nodiscard]] bool IsReady();

	private:
		struct FArdaPending
		{
			std::future<FArdaRHIBufferReadbackResult> mFuture;
			eastl::shared_ptr<eastl::vector<uint8_t>> mDestination;
			uint32_t mPassIndex = 0;
			uint64_t mSubmission = 0;
		};

		FArdaRHIDeviceRef mDevice;
		eastl::vector<FArdaPending> mPending;
	};

	/** Completion ownership is independent of a reusable frame slot and survives edits. */
	struct FArdaDependencyFrameTicket::FArdaState
	{
		FArdaRHIDeviceRef mDevice;
		uint64_t mGraphIdentity = 0;
		uint64_t mSequence = 0;
		FArdaGraphExecutionResult mExecution;
		FArdaRHIStatus mRetirementStatus;
		eastl::vector<FArdaRHIGpuFenceRef> mRecoveryFences;
		eastl::vector<FArdaInductorFrameTimer> mTimers;
		bool mbSampleTiming = false;
		uint64_t mTimingEpoch = 0;
		eastl::shared_ptr<FArdaInductorTimingAccumulator> mTiming;
		FArdaInductorReadbackCompletions mReadbackCompletions;
		std::mutex mMutex;
		bool mbComplete = false;
	};

	/** Native objects resolved together for one node, indexed by authored slot/name. */
	struct FArdaInductorNodeBindings
	{
		eastl::unordered_map<eastl::string, FArdaInductorResolvedPipeline> mPipelines;
		FArdaRHIFramebufferRef mFramebuffer;
		eastl::unordered_map<eastl::string, eastl::vector<FArdaRHIBindingSetRef>> mBindings;
		eastl::unordered_map<eastl::string, FArdaRHIDescriptorTableRef> mDescriptorTables;
		eastl::unordered_map<eastl::string, FArdaRHIShaderTableRef> mShaderTables;
		eastl::unordered_map<eastl::string, eastl::vector<uint8_t>> mShaderParameters;
	};

	/** One independently reusable physical pool and cached native lowering. */
	struct FArdaInductorFrame
	{
		/** Compiler instancing candidate group for each eligible draw. */
		eastl::unordered_map<uint32_t, uint32_t> mInstancingGroups;
		std::atomic<uint32_t> mRecordedGraphicsDrawCount{0}, mMergedGraphicsDrawCount{0};
		FArdaMemoryResources mMemory;
		eastl::unique_ptr<FArdaInductorCommandProgram> mLowered;
		eastl::vector<FArdaInductorBuffer*> mBuffers;
		eastl::vector<FArdaInductorTexture*> mTextures;
		eastl::vector<FArdaInductorAccelerationStructure*> mAccelerationStructures;
		eastl::unordered_map<uint32_t, FArdaInductorNodeBindings> mNodeBindings;
		eastl::shared_ptr<FArdaDependencyFrameTicket::FArdaState> mActive;
		/** At most one outstanding timing generation; busy queries skip subsequent instrumentation. */
		eastl::shared_ptr<FArdaDependencyFrameTicket::FArdaState> mTimingState;
		eastl::vector<FArdaInductorFrameTimer> mTimers;
		uint32_t mIndex = 0;
	};

	/** Owned compiler input without any execution result; prevents result/runtime ownership cycles. */
	struct FArdaInductorCompiledGraph
	{
		eastl::shared_ptr<const FArdaDependencyGraph::FArdaImpl> mGraph;
	};

	struct FArdaInductorGraphBinding
	{
		FArdaDependencyGraph::FArdaImpl* mGraph = nullptr;
	};

	/** Device-bound slots and scheduling state, separate from semantic topology. */
	struct FArdaInductorRuntime
	{
		eastl::vector<eastl::unique_ptr<FArdaInductorFrame>> mFrames;
		eastl::shared_ptr<FArdaDependencyFrameTicket::FArdaState> mPrevious;
		uint32_t mNextSlot = 0;
		bool mbHasSharedResources = false;
		eastl::shared_ptr<FArdaInductorGraphBinding> mBinding;
		~FArdaInductorRuntime();
		static FArdaRHIStatus Prepare(FArdaDependencyGraph::FArdaImpl& Graph, const FArdaMemoryPlan& Plan);
		static void CollectTelemetry(FArdaDependencyGraph::FArdaImpl& Graph);
		static void CollectStateTelemetry(FArdaDependencyFrameTicket::FArdaState& State);
		static TArdaRHIResult<FArdaDependencyFrameTicket> Submit(FArdaDependencyGraph::FArdaImpl& Graph,
		    const FArdaGraphExecuteOptions& Options);
		static FArdaGraphExecutionResult Wait(FArdaDependencyGraph::FArdaImpl& Graph,
		    const FArdaDependencyFrameTicket& Ticket);
		static TArdaRHIResult<bool> IsComplete(FArdaDependencyGraph::FArdaImpl& Graph,
		    const FArdaDependencyFrameTicket& Ticket);
		/** Ticket-owned completion after the facade snapshots identity under its revision lock. */
		static FArdaGraphExecutionResult Wait(uint64_t GraphIdentity, const FArdaDependencyFrameTicket& Ticket);
		static TArdaRHIResult<bool> IsComplete(uint64_t GraphIdentity, const FArdaDependencyFrameTicket& Ticket);
		FArdaRHIStatus WaitAll();
		static FArdaGraphExecutionResult WaitState(FArdaDependencyFrameTicket::FArdaState& State);

	private:
		static FArdaRHIStatus MaterializePlan(FArdaDependencyGraph::FArdaImpl& Graph);
		static FArdaRHIStatus LowerFrame(FArdaDependencyGraph::FArdaImpl& Graph,
		    FArdaInductorRuntime& Runtime,
		    const FArdaMemoryPlan& Plan,
		    FArdaInductorFrame* Frame,
		    const eastl::unordered_set<uint32_t>& SkippedNodes);
		static FArdaInductorRecordFunction MakeNodeRecorder(const eastl::vector<FArdaGraphNodeHandle>& Nodes,
		    FArdaRHITimerQueryRef Timer,
		    eastl::shared_ptr<FArdaInductorGraphBinding> Binding,
		    FArdaInductorFrame* FramePtr);
	};

	/** Device ownership and mutable execution products belong to a compilation, never its authored topology. */
	struct FArdaInductorExecutionState
	{
		/** Mutable execution instances can be owned by one graph/executor only. */
		std::atomic<bool> mbExecutorClaimed{false};
		eastl::vector<FArdaRHIBindingLayoutRef> mAutomaticLayouts;
		FArdaRHIDeviceRef mDevice;
		uint64_t mNextFrameSequence = 1;
		eastl::vector<FArdaRHIBufferRef> mPersistentBuffers;
		eastl::vector<FArdaRHITextureRef> mPersistentTextures;
		eastl::shared_ptr<FArdaInductorTimingAccumulator> mTiming =
		    eastl::make_shared<FArdaInductorTimingAccumulator>();
		eastl::unique_ptr<FArdaInductorRuntime> mRuntime;
		eastl::shared_ptr<FArdaPipelineStateCache> mPipelineCache;
	};

	FArdaRHIStatus PrepareArdaShaderBindings(const FArdaDependencyGraph::FArdaImpl& Graph, FArdaInductorFrame& Frame);

	/** Records fresh native commands for a previously retired persistent frame slot. */
	class FArdaInductorCommandExecutor final
	{
	public:
		static const FArdaGraphExecutionResult& Submit(FArdaInductorCommandProgram& Program,
		    const FArdaGraphExecuteOptions& Options);
	};

	/** Merge only identical native geometry/state and adjacent nonempty instance ranges. */
	bool TryMergeArdaGraphicsInstances(FArdaGraphicsWork& Accumulated, const FArdaGraphicsWork& Next) noexcept;

	/** One node-declared access resolved to its current frame's retained allocation. */
	struct FArdaInductorNativeResourceAccess
	{
		FArdaRHIResourceRef mResource;
		FArdaDependencyAccess mAccess;
	};

	enum class EArdaInductorNativeBindingDomain : uint8_t
	{
		Any,
		ExternalCompute,
		ComputeShader,
		GraphicsShader
	};

	[[nodiscard]] EArdaInductorNativeBindingDomain GetArdaInductorNativeBindingDomain(EArdaNativeComputeRoute Route);
	[[nodiscard]] bool AllowsArdaInductorNativeResourceState(EArdaNativeComputeRoute Route,
	    EArdaComputeAccess Access,
	    EArdaRHIResourceState Declared,
	    EArdaRHIResourceState Required);
	[[nodiscard]] FArdaRHIStatus ValidateArdaInductorNativeBindings(const FArdaNativeOperand& Operand,
	    const FArdaNativeInvocation& Invocation,
	    const eastl::vector<FArdaInductorNativeResourceAccess>& Declared,
	    EArdaInductorNativeBindingDomain Domain,
	    const eastl::vector<EArdaRHIResourceState>& RequiredStates = {});
}

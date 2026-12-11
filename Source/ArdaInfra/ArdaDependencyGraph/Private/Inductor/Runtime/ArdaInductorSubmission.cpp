#include "Inductor/Compiler/ArdaInductorPch.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Graph/Node/ArdaGraphRecordingScope.h"
#include "Graph/Node/ArdaGraphRevisionState.h"
#include "Inductor/Compiler/ArdaInductorCommandProgram.h"
#include "Inductor/Rules/ArdaInductorResourceStates.h"
#include "Inductor/Runtime/ArdaDependencyExecutionContext.h"
#include "Inductor/Runtime/ArdaGraphExecutor.h"

#include <EASTL/algorithm.h>
#include <EASTL/sort.h>
#include <EASTL/unordered_set.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace arda
{
	namespace
	{
		TArdaRHIResult<bool> PollStateSubmissions(FArdaDependencyFrameTicket::FArdaState& State)
		{
			for (const auto Instance : State.mExecution.mLastSubmittedInstances)
			{
				if (!Instance)
				{
					continue;
				}
				const auto Ready = State.mDevice->PollSubmission(Instance);
				if (!Ready || !Ready.mValue)
				{
					return Ready;
				}
			}
			for (const auto& Fence : State.mRecoveryFences)
			{
				const auto Ready = State.mDevice->PollGpuFence(Fence);
				if (!Ready || !Ready.mValue)
				{
					return Ready;
				}
			}
			return {true, {}};
		}

		auto OrderedStates(FArdaDependencyGraph::FArdaImpl& Graph)
		{
			eastl::vector<eastl::shared_ptr<FArdaDependencyFrameTicket::FArdaState>> States;
			if (Graph.mCompile.mExecution->mRuntime)
			{
				for (const auto& Frame : Graph.mCompile.mExecution->mRuntime->mFrames)
				{
					if (Frame->mActive)
					{
						States.push_back(Frame->mActive);
					}
					if (Frame->mTimingState && Frame->mTimingState != Frame->mActive)
					{
						States.push_back(Frame->mTimingState);
					}
				}
			}
			eastl::sort(States.begin(),
			    States.end(),
			    [](const auto& A, const auto& B)
			    {
				    return A->mSequence < B->mSequence;
			    });
			return States;
		}
	}

	FArdaRHIDeviceToHostCopyCallback FArdaInductorReadbackCompletions::Register(
	    eastl::shared_ptr<eastl::vector<uint8_t>> Destination,
	    uint32_t PassIndex)
	{
		auto Promise = eastl::make_shared<std::promise<FArdaRHIBufferReadbackResult>>();
		FArdaPending Pending{Promise->get_future(), eastl::move(Destination), PassIndex};
		mPending.push_back(eastl::move(Pending));
		return [Promise = eastl::move(Promise)](FArdaRHIBufferReadbackResult Result)
		{
			Promise->set_value(eastl::move(Result));
		};
	}

	void FArdaInductorReadbackCompletions::SetSubmissions(const eastl::vector<uint64_t>& Submissions,
	    const FArdaRHIDeviceRef& Device)
	{
		if (!mPending.empty())
		{
			mDevice = Device;
			for (auto& Readback : mPending)
			{
				if (Readback.mPassIndex < Submissions.size())
				{
					Readback.mSubmission = Submissions[Readback.mPassIndex];
				}
			}
		}
	}

	FArdaRHIStatus FArdaInductorReadbackCompletions::Drain(FArdaRHIStatus SubmissionStatus)
	{
		auto Pending = eastl::move(mPending);
		std::stable_sort(Pending.begin(),
		    Pending.end(),
		    [](const auto& A, const auto& B)
		    {
			    return A.mPassIndex < B.mPassIndex;
		    });
		eastl::vector<FArdaRHIBufferReadbackResult> Results;
		Results.reserve(Pending.size());
		for (auto& Completion : Pending)
		{
			FArdaRHIBufferReadbackResult Result;
			try
			{
				if (Completion.mSubmission &&
				    Completion.mFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
				{
					(void)mDevice->WaitForSubmission(Completion.mSubmission);
				}
				Result = Completion.mFuture.get();
			}
			catch (const std::future_error&)
			{
				Result.mStatus = MakeArdaInductorRuntimeError(
				    "Readback completion was discarded before its command list completed.");
			}
			if (SubmissionStatus && !Result)
			{
				SubmissionStatus = Result.mStatus;
			}
			Results.push_back(eastl::move(Result));
		}
		for (size_t Index = 0; Index < Pending.size(); ++Index)
		{
			if (!Pending[Index].mDestination)
			{
				continue;
			}
			if (SubmissionStatus)
			{
				*Pending[Index].mDestination = eastl::move(Results[Index].mValue);
			}
			else
			{
				Pending[Index].mDestination->clear();
			}
		}
		return SubmissionStatus;
	}

	bool FArdaInductorReadbackCompletions::IsReady()
	{
		return eastl::all_of(mPending.begin(),
		    mPending.end(),
		    [this](auto& Completion)
		    {
			    if (Completion.mSubmission)
			    {
				    (void)mDevice->PollSubmission(Completion.mSubmission);
			    }
			    return Completion.mFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
		    });
	}

	void FArdaInductorTimingAccumulator::Configure(double Alpha, uint32_t HistoryCapacity)
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		mAlpha = Alpha;
		mHistoryCapacity = HistoryCapacity;
		mHistory.clear();
		mHistoryCursor = 0;
	}

	void FArdaInductorTimingAccumulator::Add(const eastl::string& Name,
	    double Seconds,
	    const eastl::vector<FArdaGraphNodeHandle>& Nodes,
	    uint64_t Sequence,
	    EArdaRHIQueueType Queue,
	    uint64_t Epoch)
	{
		if (!std::isfinite(Seconds) || Seconds < 0)
		{
			return;
		}
		eastl::string Key = Nodes.empty() ? "name:" : "nodes:";
		if (Nodes.empty())
		{
			Key += Name;
		}
		for (const auto Node : Nodes)
		{
			for (uint64_t V : {Node.GetGraphIdentity(), uint64_t(Node.GetIndex()), uint64_t(Node.GetGeneration())})
			{
				Key.append(reinterpret_cast<const char*>(&V), sizeof(V));
			}
		}
		std::lock_guard<std::mutex> Lock(mMutex);
		if (Epoch != UINT64_MAX && Epoch != mEpoch)
		{
			return;
		}
		auto& Sample = mSamples[Key];
		const bool LatestFrame =
		    !Sample.mSampleCount || Sequence > Sample.mLastFrameSequence || (!Sequence && !Sample.mLastFrameSequence);
		Sample.mNodeName = Name;
		Sample.mNodes = Nodes;
		Sample.mGpuSeconds =
		    Sample.mSampleCount ? Sample.mGpuSeconds + mAlpha * (Seconds - Sample.mGpuSeconds) : Seconds;
		Sample.mMinGpuSeconds = Sample.mSampleCount ? eastl::min(Sample.mMinGpuSeconds, Seconds) : Seconds;
		Sample.mMaxGpuSeconds = eastl::max(Sample.mMaxGpuSeconds, Seconds);
		if (LatestFrame)
		{
			Sample.mLastGpuSeconds = Seconds;
			Sample.mLastFrameSequence = Sequence;
			Sample.mQueue = Queue;
		}
		if (Sample.mSampleCount != UINT32_MAX)
		{
			++Sample.mSampleCount;
		}
		if (mHistoryCapacity && Nodes.size() == 1)
		{
			FArdaInductorNodeTiming Record{Nodes.front(), Name, Sequence, Seconds, Queue};
			if (mHistory.size() < mHistoryCapacity)
			{
				mHistory.push_back(eastl::move(Record));
			}
			else
			{
				mHistory[mHistoryCursor] = eastl::move(Record);
				mHistoryCursor = (mHistoryCursor + 1) % mHistoryCapacity;
			}
		}
	}

	eastl::vector<FArdaInductorTimingSample> FArdaInductorTimingAccumulator::Snapshot() const
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		eastl::vector<FArdaInductorTimingSample> Result;
		for (const auto& Pair : mSamples)
		{
			Result.push_back(Pair.second);
		}
		eastl::sort(Result.begin(),
		    Result.end(),
		    [](const auto& A, const auto& B)
		    {
			    return A.mNodeName != B.mNodeName ? A.mNodeName < B.mNodeName : A.mNodes < B.mNodes;
		    });
		return Result;
	}

	eastl::vector<FArdaInductorNodeTiming> FArdaInductorTimingAccumulator::History() const
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		auto Result = mHistory;
		eastl::sort(Result.begin(),
		    Result.end(),
		    [](const auto& A, const auto& B)
		    {
			    return A.mFrameSequence != B.mFrameSequence ? A.mFrameSequence < B.mFrameSequence : A.mNode < B.mNode;
		    });
		return Result;
	}

	uint64_t FArdaInductorTimingAccumulator::GetEpoch() const
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		return mEpoch;
	}

	void FArdaInductorTimingAccumulator::Clear()
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		mSamples.clear();
		mHistory.clear();
		mHistoryCursor = 0;
		++mEpoch;
	}

	void FArdaInductorRuntime::CollectStateTelemetry(FArdaDependencyFrameTicket::FArdaState& State)
	{
		if (!State.mbSampleTiming || !State.mTiming || !State.mExecution.mStatus)
		{
			return;
		}
		const auto ReadySubmissions = PollStateSubmissions(State);
		if (!ReadySubmissions || !ReadySubmissions.mValue)
		{
			return;
		}
		for (auto I = State.mTimers.begin(); I != State.mTimers.end();)
		{
			const auto Ready = State.mDevice->PollTimerQuery(I->mQuery);
			if (Ready && !Ready.mValue)
			{
				++I;
				continue;
			}
			if (Ready)
			{
				const auto Seconds = State.mDevice->GetTimerQuerySeconds(I->mQuery);
				if (Seconds)
				{
					State.mTiming
					    ->Add(I->mName, Seconds.mValue, I->mNodes, State.mSequence, I->mQueue, State.mTimingEpoch);
				}
			}
			I = State.mTimers.erase(I);
		}
	}

	void FArdaInductorRuntime::CollectTelemetry(FArdaDependencyGraph::FArdaImpl& Graph)
	{
		if (!Graph.mOptions.mbEnableGpuTiming || Graph.mbEditing || Graph.mbExecuting)
		{
			return;
		}
		for (const auto& State : OrderedStates(Graph))
		{
			std::unique_lock<std::mutex> Lock(State->mMutex, std::try_to_lock);
			if (Lock.owns_lock())
			{
				CollectStateTelemetry(*State);
			}
		}
	}

	FArdaGraphExecutionResult FArdaInductorRuntime::WaitState(FArdaDependencyFrameTicket::FArdaState& State)
	{
		std::lock_guard<std::mutex> Lock(State.mMutex);
		if (State.mbComplete)
		{
			return State.mExecution;
		}
		for (const auto Instance : State.mExecution.mLastSubmittedInstances)
		{
			if (!Instance)
			{
				continue;
			}
			const auto Status = State.mDevice->WaitForSubmission(Instance);
			if (!Status && State.mRetirementStatus)
			{
				State.mRetirementStatus = Status;
			}
		}
		for (const auto& Fence : State.mRecoveryFences)
		{
			const auto Status = State.mDevice->WaitGpuFence(Fence);
			if (!Status && State.mRetirementStatus)
			{
				State.mRetirementStatus = Status;
			}
		}
		if (State.mExecution.mStatus && !State.mRetirementStatus)
		{
			State.mExecution.mStatus = State.mRetirementStatus;
		}
		CollectStateTelemetry(State);

		// Only the native completion callback owns each pending promise. Unsubmitted
		// command lists were destroyed before Submit returned, so their waits cancel.
		State.mExecution.mStatus = State.mReadbackCompletions.Drain(State.mExecution.mStatus);
		if (!State.mExecution.mStatus)
		{
			State.mTimers.clear();
		}
		State.mRecoveryFences.clear();
		State.mbComplete = true;
		return State.mExecution;
	}

	FArdaInductorRuntime::~FArdaInductorRuntime()
	{
		(void)WaitAll();
	}

	FArdaRHIStatus FArdaInductorRuntime::WaitAll()
	{
		FArdaRHIStatus Status;
		eastl::vector<eastl::shared_ptr<FArdaDependencyFrameTicket::FArdaState>> Pending;
		for (const auto& Frame : mFrames)
		{
			if (Frame->mActive)
			{
				Pending.push_back(Frame->mActive);
			}
		}
		// Pool wraparound changes slot order. Automatic retirement still publishes
		// pending readbacks in frame order when several frames share a destination.
		eastl::sort(Pending.begin(),
		    Pending.end(),
		    [](const auto& A, const auto& B)
		    {
			    return A->mSequence < B->mSequence;
		    });
		for (const auto& State : Pending)
		{
			(void)WaitState(*State);
			// A recording/readback error must not prevent editing to repair the graph.
			if (Status && !State->mRetirementStatus)
			{
				Status = State->mRetirementStatus;
			}
		}
		return Status;
	}

	TArdaRHIResult<FArdaDependencyFrameTicket> FArdaInductorRuntime::Submit(FArdaDependencyGraph::FArdaImpl& Graph,
	    const FArdaGraphExecuteOptions& Options)
	{
		if (Graph.mbEditing || Graph.mbExecuting)
		{
			return {{}, MakeArdaInductorRuntimeError("Submit requires a successfully compiled graph outside an edit.")};
		}
		if (!Graph.mCompile.mExecution->mRuntime && Graph.mCompile.mMemoryPlan)
		{
			if (auto Status = MaterializePlan(Graph); !Status)
			{
				return {{}, Status};
			}
		}
		if (!Graph.mCompile.mExecution->mRuntime || Graph.mCompile.mExecution->mRuntime->mFrames.empty())
		{
			return {{}, MakeArdaInductorRuntimeError("Submit requires a successfully compiled graph outside an edit.")};
		}

		CollectTelemetry(Graph);

		struct FArdaExecutionGuard
		{
			bool& mExecuting;

			explicit FArdaExecutionGuard(bool& Executing)
			    : mExecuting(Executing)
			{
				mExecuting = true;
			}

			~FArdaExecutionGuard()
			{
				mExecuting = false;
			}
		} Guard(Graph.mbExecuting);

		auto& Runtime = *Graph.mCompile.mExecution->mRuntime;
		auto& Frame = *Runtime.mFrames[Runtime.mNextSlot];
		if (Frame.mActive)
		{
			const auto Previous = WaitState(*Frame.mActive);
			if (!Previous.mStatus)
			{
				return {{}, Previous.mStatus};
			}
		}
		if (Runtime.mPrevious && !Runtime.mPrevious->mExecution.mStatus)
		{
			return {{}, MakeArdaInductorRuntimeError("Repair or recompile the graph after a failed frame submission.")};
		}
		auto State = eastl::make_shared<FArdaDependencyFrameTicket::FArdaState>();
		State->mDevice = Graph.mCompile.mExecution->mDevice;
		State->mGraphIdentity = Graph.mIdentity;
		State->mSequence = Graph.mCompile.mExecution->mNextFrameSequence++;
		State->mTiming = Graph.mCompile.mExecution->mTiming;
		State->mbSampleTiming =
		    Graph.mOptions.mbEnableGpuTiming && (State->mSequence - 1) % Graph.mOptions.mGpuTimingSampleInterval == 0;
		if (State->mbSampleTiming && Frame.mTimingState)
		{
			std::unique_lock<std::mutex> Lock(Frame.mTimingState->mMutex, std::try_to_lock);
			State->mbSampleTiming = Lock.owns_lock() && Frame.mTimingState->mTimers.empty();
		}
		State->mTimingEpoch = State->mbSampleTiming ? Graph.mCompile.mExecution->mTiming->GetEpoch() : 0;
		if (State->mbSampleTiming)
		{
			State->mTimers = Frame.mTimers;
			Frame.mTimingState = State;
		}
		Frame.mRecordedGraphicsDrawCount = 0;
		Frame.mMergedGraphicsDrawCount = 0;
		Frame.mActive = State;
		FArdaDependencyFrameTicket Ticket;
		Ticket.mState = State;
		uint32_t InterFrameWaits = 0;
		try
		{
			for (const auto& Timer : State->mTimers)
			{
				if (!Graph.mCompile.mExecution->mDevice->ResetTimerQuery(Timer.mQuery))
				{
					State->mbSampleTiming = false;
					break;
				}
			}
			if (!State->mbSampleTiming)
			{
				State->mTimers.clear();
			}
			// A shared object's entry/exit state also carries ownership. Even shared
			// reads are serialized conservatively across frames when queues can differ.
			if (State->mExecution.mStatus && Runtime.mbHasSharedResources && Runtime.mPrevious)
			{
				eastl::array<bool, ArdaRHIQueueTypeCount> UsedQueues{};
				UsedQueues[GetArdaRHIQueueIndex(EArdaRHIQueueType::Graphics)] = true;
				for (const auto Queue : Graph.mCompile.mQueues)
				{
					UsedQueues[GetArdaRHIQueueIndex(Queue)] = true;
				}
				for (uint32_t Consumer = 0; Consumer < UsedQueues.size() && State->mExecution.mStatus; ++Consumer)
				{
					if (!UsedQueues[Consumer])
					{
						continue;
					}
					for (uint32_t Producer = 0; Producer < ArdaRHIQueueTypeCount; ++Producer)
					{
						const auto Instance = Runtime.mPrevious->mExecution.mLastSubmittedInstances[Producer];
						if (!Instance || Producer == Consumer)
						{
							continue;
						}
						State->mExecution.mStatus =
						    Graph.mCompile.mExecution->mDevice->QueueWait(static_cast<EArdaRHIQueueType>(Consumer),
						        static_cast<EArdaRHIQueueType>(Producer),
						        Instance);
						if (!State->mExecution.mStatus)
						{
							break;
						}
						++InterFrameWaits;
					}
				}
			}
			if (State->mExecution.mStatus)
			{
				State->mExecution = FArdaInductorCommandExecutor::Submit(*Frame.mLowered, Options);
			}
		}
		catch (const std::exception& Error)
		{
			State->mExecution = Frame.mLowered->mImpl->mExecutionResult;
			State->mExecution.mStatus = FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Error.what());
		}
		catch (...)
		{
			State->mExecution = Frame.mLowered->mImpl->mExecutionResult;
			State->mExecution.mStatus = FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
			    "Graph recording or submission threw an exception.");
		}
		State->mReadbackCompletions.SetSubmissions(Frame.mLowered->mImpl->mPassSubmissions, State->mDevice);
		State->mExecution.mQueueWaitCount += InterFrameWaits;
		State->mExecution.mRecordedGraphicsDrawCount = Frame.mRecordedGraphicsDrawCount.load();
		State->mExecution.mMergedGraphicsDrawCount = Frame.mMergedGraphicsDrawCount.load();
		// If a provider throws after accepting work without returning a token, mark
		// only that queue's current tail. Never turn graph retirement into device idle.
		if (Frame.mLowered->mImpl->mSubmittingQueue >= 0)
		{
			auto Fence = Graph.mCompile.mExecution->mDevice->CreateGpuFence();
			if (Fence)
			{
				const auto Status = Graph.mCompile.mExecution->mDevice->SignalGpuFence(Fence.mValue,
				    static_cast<EArdaRHIQueueType>(Frame.mLowered->mImpl->mSubmittingQueue));
				if (Status)
				{
					State->mRecoveryFences.push_back(eastl::move(Fence.mValue));
				}
				else
				{
					State->mRetirementStatus = Status;
				}
			}
			else
			{
				State->mRetirementStatus = Fence.mStatus;
			}
		}
		Runtime.mPrevious = State;
		Runtime.mNextSlot = (Runtime.mNextSlot + 1) % Runtime.mFrames.size();
		return {eastl::move(Ticket), State->mExecution.mStatus};
	}

	FArdaGraphExecutionResult FArdaInductorRuntime::Wait(FArdaDependencyGraph::FArdaImpl& Graph,
	    const FArdaDependencyFrameTicket& Ticket)
	{
		if (Graph.mbExecuting)
		{
			FArdaGraphExecutionResult Result;
			Result.mStatus =
			    MakeArdaInductorRuntimeError("Wait requires this graph's frame ticket outside a callback.");
			return Result;
		}
		return Wait(Graph.mIdentity, Ticket);
	}

	FArdaGraphExecutionResult FArdaInductorRuntime::Wait(uint64_t GraphIdentity,
	    const FArdaDependencyFrameTicket& Ticket)
	{
		if (!Ticket.mState || Ticket.mState->mGraphIdentity != GraphIdentity)
		{
			FArdaGraphExecutionResult Result;
			Result.mStatus =
			    MakeArdaInductorRuntimeError("Wait requires this graph's frame ticket outside a callback.");
			return Result;
		}
		return WaitState(*Ticket.mState);
	}

	TArdaRHIResult<bool> FArdaInductorRuntime::IsComplete(FArdaDependencyGraph::FArdaImpl& Graph,
	    const FArdaDependencyFrameTicket& Ticket)
	{
		if (Graph.mbExecuting)
		{
			return {false,
			    MakeArdaInductorRuntimeError("IsComplete requires this graph's frame ticket outside a callback.")};
		}
		return IsComplete(Graph.mIdentity, Ticket);
	}

	TArdaRHIResult<bool> FArdaInductorRuntime::IsComplete(uint64_t GraphIdentity,
	    const FArdaDependencyFrameTicket& Ticket)
	{
		if (!Ticket.mState || Ticket.mState->mGraphIdentity != GraphIdentity)
		{
			return {false,
			    MakeArdaInductorRuntimeError("IsComplete requires this graph's frame ticket outside a callback.")};
		}

		auto& State = *Ticket.mState;
		std::unique_lock<std::mutex> Lock(State.mMutex, std::try_to_lock);
		if (!Lock.owns_lock())
		{
			return {false, {}};
		}
		if (State.mbComplete)
		{
			return {true, {}};
		}
		if (const auto Ready = PollStateSubmissions(State); !Ready || !Ready.mValue)
		{
			return Ready;
		}
		return {State.mReadbackCompletions.IsReady(), {}};
	}

	TArdaRHIResult<FArdaDependencyFrameTicket> FArdaDependencyGraph::Submit(const FArdaGraphExecuteOptions& Options)
	{
		if (auto Status = CheckArdaGraphRecordingReentry(mRevisions.get()); !Status)
		{
			return {{}, Status};
		}
		std::lock_guard<std::recursive_mutex> Lock(mRevisions->mMutex);
		auto& State = *mRevisions;
		if (mImpl->mbEditing || State.mActiveEdits != 0)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Submit requires closed edits.")};
		}
		if (mImpl->mbCompiling || mImpl->mbPreprocessing || mImpl->mbExecuting)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Submit requires an unlocked execution stage.")};
		}
		if (State.mbBuilding || State.mPersistent != mImpl || !mImpl->mCompile.mRevision)
		{
			return {{},
			    FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			        "Submit requires the compiled construction; pending edits need another Compile call.")};
		}
		FArdaGraphRecordingScope RecordingScope(mRevisions.get(), State.Snapshot());
		State.mbLocked = false;
		auto Result = FArdaInductorRuntime::Submit(*mImpl, Options);
		State.mNextFrameSequence = eastl::max(State.mNextFrameSequence, mImpl->mCompile.mExecution->mNextFrameSequence);
		return Result;
	}

	FArdaGraphExecutionResult FArdaDependencyGraph::Execute(const FArdaGraphExecuteOptions& Options)
	{
		std::lock_guard<std::recursive_mutex> Lock(mRevisions->mMutex);
		const auto Submitted = Submit(Options);
		if (!Submitted.mValue)
		{
			FArdaGraphExecutionResult Result;
			Result.mStatus = Submitted.mStatus;
			return Result;
		}
		return Wait(Submitted.mValue);
	}

	FArdaGraphExecutionResult FArdaDependencyGraph::Wait(const FArdaDependencyFrameTicket& Ticket)
	{
		if (auto Status = CheckArdaGraphRecordingReentry(mRevisions.get()); !Status)
		{
			FArdaGraphExecutionResult Result;
			Result.mStatus = Status;
			return Result;
		}
		uint64_t Identity;
		{
			std::lock_guard<std::recursive_mutex> Lock(mRevisions->mMutex);
			Identity = mImpl->mIdentity;
		}
		return FArdaInductorRuntime::Wait(Identity, Ticket);
	}

	TArdaRHIResult<bool> FArdaDependencyGraph::IsComplete(const FArdaDependencyFrameTicket& Ticket) const
	{
		if (auto Status = CheckArdaGraphRecordingReentry(mRevisions.get()); !Status)
		{
			return {false, Status};
		}
		uint64_t Identity;
		{
			std::unique_lock<std::recursive_mutex> Lock(mRevisions->mMutex, std::try_to_lock);
			if (!Lock.owns_lock())
			{
				return {false, {}};
			}
			Identity = mImpl->mIdentity;
		}
		return FArdaInductorRuntime::IsComplete(Identity, Ticket);
	}

	eastl::vector<FArdaInductorTimingSample> FArdaDependencyGraph::GetTimingProfile() const
	{
		FArdaInductorRuntime::CollectTelemetry(*mImpl);
		return mImpl->mCompile.mExecution->mTiming->Snapshot();
	}

	eastl::vector<FArdaInductorNodeTiming> FArdaDependencyGraph::GetTimingHistory() const
	{
		FArdaInductorRuntime::CollectTelemetry(*mImpl);
		return mImpl->mCompile.mExecution->mTiming->History();
	}

	void FArdaDependencyGraph::CollectTelemetry()
	{
		FArdaInductorRuntime::CollectTelemetry(*mImpl);
	}

	void FArdaDependencyGraph::ClearTimingProfile()
	{
		mImpl->mCompile.mExecution->mTiming->Clear();
	}

	FArdaGraphExecutor::FArdaGraphExecutor(FArdaInductorCompileResult Result)
	{
		if (!Result.mStatus || !Result.mRevision || !Result.mGraph || !Result.mGraph->mGraph || !Result.mExecution)
		{
			mStatus = FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
			    "Executor requires a successful standalone compilation result.");
			return;
		}
		if (Result.mExecution->mbExecutorClaimed.exchange(true))
		{
			mStatus = FArdaRHIStatus::Error(EArdaRHIResult::InvalidState,
			    "A compile result already belongs to an executor; compile again for an independent execution.");
			return;
		}
		mGraph = eastl::make_unique<FArdaDependencyGraph>();
		mGraph->mImpl = CloneArdaGraphConstruction(*Result.mGraph->mGraph);
		mGraph->mImpl->mCompile = eastl::move(Result);
		mGraph->mImpl->mbUsingCompiledDescriptions = true;
		mGraph->mImpl->mbEditing = false;
		mGraph->mRevisions->mPersistent = mGraph->mImpl;
		mGraph->mRevisions->mPersistentRevision = mGraph->mImpl->mCompile.mRevision;
		mGraph->mRevisions->mbBuilding = false;
	}

	FArdaGraphExecutor::~FArdaGraphExecutor() = default;

	const FArdaRHIStatus& FArdaGraphExecutor::GetStatus() const noexcept
	{
		return mStatus;
	}

	TArdaRHIResult<FArdaDependencyFrameTicket> FArdaGraphExecutor::Submit(const FArdaGraphExecuteOptions& Options)
	{
		return mStatus ? mGraph->Submit(Options) : TArdaRHIResult<FArdaDependencyFrameTicket>{{}, mStatus};
	}

	FArdaGraphExecutionResult FArdaGraphExecutor::Wait(const FArdaDependencyFrameTicket& Ticket)
	{
		if (mStatus)
		{
			return mGraph->Wait(Ticket);
		}
		FArdaGraphExecutionResult Result;
		Result.mStatus = mStatus;
		return Result;
	}

	TArdaRHIResult<bool> FArdaGraphExecutor::IsComplete(const FArdaDependencyFrameTicket& Ticket) const
	{
		return mStatus ? mGraph->IsComplete(Ticket) : TArdaRHIResult<bool>{false, mStatus};
	}

	FArdaGraphExecutionResult FArdaGraphExecutor::Execute(const FArdaGraphExecuteOptions& Options)
	{
		if (mStatus)
		{
			return mGraph->Execute(Options);
		}
		FArdaGraphExecutionResult Result;
		Result.mStatus = mStatus;
		return Result;
	}
}

#include "ArdaTestFakes.h"
#include "ArdaDependencyGraph.h"
#include "Graph/DefaultNodes/ArdaDependencyGraphNodes.h"
#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/Node/ArdaDependencyGraphImpl.h"
#include "Graph/Node/ArdaGraphEdit.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Inductor/Compiler/ArdaInductorCommandProgram.h"
#include "Inductor/Compiler/ArdaInductorCompilerInternal.h"
#include "Inductor/Preprocess/ArdaGraphPreprocessRule.h"
#include "Inductor/Runtime/ArdaInductorRuntime.h"
#include "../../ArdaBackend/Private/RHI/Device/ArdaRHIDevicePrivate.h"

#include <gtest/gtest.h>
#include <chrono>
#include <cstring>
#include <future>
#include <stdexcept>
#include <thread>

namespace arda::inductor_failure_lifecycle_tests
{
	using namespace arda;

	struct FArdaRecordingFailure
	{
		eastl::string mOperation;
		uint32_t mFailureCount = 0;
		uint32_t mTimerBeginAttempts = 0;
		uint32_t mWriteBufferAttempts = 0;

		FArdaRHIStatus Check(const char* Operation)
		{
			if (std::strcmp(Operation, "WriteBuffer") == 0)
			{
				++mWriteBufferAttempts;
			}
			if (mOperation == Operation && mFailureCount == 0)
			{
				++mFailureCount;
				return FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure,
				    "Injected native command recording failure.");
			}
			return {};
		}
	};

	class FArdaStubTimer final : public FArdaStubProviderObject
	{
	public:
		enum class EArdaState
		{
			Idle,
			Recording,
			Recorded,
			Complete
		};
		EArdaState mState = EArdaState::Idle;
		const void* mOwner = nullptr;
		float mSeconds = 0.001f;
	};

	class FArdaRecordingCommandList final : public FArdaStubProviderCommandList
	{
	public:
		explicit FArdaRecordingCommandList(FArdaRecordingFailure& Failure)
		    : mFailure(Failure)
		{
		}

		~FArdaRecordingCommandList() override
		{
			for (const auto& Timer : mTimers)
			{
				if (Timer->mOwner == this)
				{
					Timer->mOwner = nullptr;
					Timer->mState = FArdaStubTimer::EArdaState::Idle;
				}
			}
		}

		FArdaRHIStatus OnStatusCommand(const char* Method) override
		{
			return mFailure.Check(Method);
		}

		FArdaRHIStatus BeginTimerQuery(const FArdaProviderObjectRef& Object) override
		{
			++mFailure.mTimerBeginAttempts;
			if (auto Status = mFailure.Check("BeginTimerQuery"); !Status)
			{
				return Status;
			}
			auto Timer = eastl::static_pointer_cast<FArdaStubTimer>(Object);
			if (Timer->mState != FArdaStubTimer::EArdaState::Idle)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Timer is not idle.");
			}
			Timer->mOwner = this;
			Timer->mState = FArdaStubTimer::EArdaState::Recording;
			mTimers.push_back(eastl::move(Timer));
			return {};
		}

		FArdaRHIStatus EndTimerQuery(const FArdaProviderObjectRef& Object) override
		{
			if (auto Status = mFailure.Check("EndTimerQuery"); !Status)
			{
				return Status;
			}
			static_cast<FArdaStubTimer*>(Object.get())->mState = FArdaStubTimer::EArdaState::Recorded;
			return {};
		}

		TArdaRHIResult<FArdaRHINativeResourceState> QueryTextureState(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&,
		    const FArdaRHITextureSubresourceRange&) const override
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "State validation disabled.")};
		}

		TArdaRHIResult<FArdaRHINativeResourceState> QueryBufferState(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc&) const override
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "State validation disabled.")};
		}

	private:
		FArdaRecordingFailure& mFailure;
		eastl::vector<eastl::shared_ptr<FArdaStubTimer>> mTimers;
	};

	/** Unified CPU provider stub supporting lifecycle, retry, timer, and recording-failure injection. */
	class FArdaFailureLifecycleProvider final : public FArdaStubProviderDevice
	{
	public:
		FArdaRecordingFailure mFailure;
		bool mbFailAllocation = false;
		bool mbThrowAllocation = false;
		bool mbPollReady = true;
		bool mbSupportCommandList = true;
		bool mbTrackTimerState = true;
		float mNextTimerSeconds = 0.001f;
		uint32_t mAllocationAttempts = 0;
		uint32_t mTimerQueryAttempts = 0;
		uint32_t mTimerReadCount = 0;
		uint32_t mSubmissionPollCount = 0;
		uint32_t mCommandListAttempts = 0;
		uint32_t mIdleWaitCount = 0;
		uint32_t mSubmissionCount = 0;
		uint32_t mWaitCount = 0;
		uint32_t mIdleTimerPolls = 0;
		eastl::vector<uint64_t> mWaitedSubmissions;
		eastl::vector<eastl::shared_ptr<FArdaStubTimer>> mTimers;
		std::promise<void>* mWaitStarted = nullptr;
		std::shared_future<void> mWaitGate;

		FArdaFailureLifecycleProvider()
		{
			mCapabilities.mRayTracing.mbAccelerationStructures = true;
		}

		EArdaRHINativeResourceType GetTextureImportType() const noexcept override
		{
			return EArdaRHINativeResourceType::BackendDefined;
		}

		EArdaRHINativeResourceType GetBufferImportType() const noexcept override
		{
			return EArdaRHINativeResourceType::BackendDefined;
		}

		FArdaProviderObjectResult CreateTexture(const FArdaRHITextureDesc&) override
		{
			return {eastl::make_shared<FArdaStubProviderObject>(), {}};
		}

		FArdaProviderObjectResult CreateBuffer(const FArdaRHIBufferDesc&) override
		{
			++mAllocationAttempts;
			if (mbThrowAllocation)
			{
				throw 1;
			}
			if (mbFailAllocation)
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Injected buffer allocation failure.")};
			}
			return {eastl::make_shared<FArdaStubProviderObject>(), {}};
		}

		FArdaProviderObjectResult CreateTimerQuery() override
		{
			++mTimerQueryAttempts;
			auto Timer = eastl::make_shared<FArdaStubTimer>();
			Timer->mSeconds = mNextTimerSeconds;
			Timer->mState = mbTrackTimerState ? FArdaStubTimer::EArdaState::Idle : FArdaStubTimer::EArdaState::Complete;
			mTimers.push_back(Timer);
			return {eastl::move(Timer), {}};
		}

		TArdaRHIResult<bool> PollTimerQuery(const FArdaProviderObjectRef& Object) override
		{
			if (!mbTrackTimerState)
			{
				return {true, {}};
			}
			auto* Timer = static_cast<FArdaStubTimer*>(Object.get());
			if (Timer->mState == FArdaStubTimer::EArdaState::Idle)
			{
				++mIdleTimerPolls;
			}
			return {Timer->mState == FArdaStubTimer::EArdaState::Complete, {}};
		}

		TArdaRHIResult<float> GetTimerQuerySeconds(const FArdaProviderObjectRef& Object) override
		{
			const auto* Timer = dynamic_cast<FArdaStubTimer*>(Object.get());
			if (!Timer)
			{
				return {{}, OnUnhandledCall()};
			}
			if (mbTrackTimerState && Timer->mState != FArdaStubTimer::EArdaState::Complete)
			{
				return {0.0f, FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Timer is not complete.")};
			}
			++mTimerReadCount;
			return {Timer->mSeconds, {}};
		}

		FArdaRHIStatus ResetTimerQuery(const FArdaProviderObjectRef& Object) override
		{
			auto* Timer = static_cast<FArdaStubTimer*>(Object.get());
			if (mbTrackTimerState && Timer->mState != FArdaStubTimer::EArdaState::Idle &&
			    Timer->mState != FArdaStubTimer::EArdaState::Complete)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Timer remains in use.");
			}
			Timer->mState = FArdaStubTimer::EArdaState::Idle;
			return {};
		}

		TArdaRHIResult<FArdaRHIAccelStructMemoryRequirements> GetAccelStructBuildMemoryRequirements(
		    const FArdaRHIAccelStructDesc&,
		    const eastl::vector<FArdaProviderRayTracingGeometry>&) override
		{
			return {{256, 256, 0, 256, 256}, {}};
		}

		FArdaProviderObjectResult CreateAccelStruct(const FArdaRHIAccelStructDesc&,
		    const FArdaRHIAccelStructMemoryRequirements&) override
		{
			return {eastl::make_shared<FArdaStubProviderObject>(), {}};
		}

		uint64_t GetAccelStructDeviceAddress(const FArdaProviderObjectRef&) const noexcept override
		{
			return 256;
		}

		TArdaRHIResult<FArdaRHIMemoryRequirements> QueryBufferMemoryRequirements(const FArdaRHIBufferDesc&) override
		{
			return {{256, 256, 1}, {}};
		}

		TArdaRHIResult<FArdaRHIMemoryRequirements> GetBufferMemoryRequirements(const FArdaProviderObjectRef&,
		    const FArdaRHIBufferDesc& Desc) override
		{
			return QueryBufferMemoryRequirements(Desc);
		}

		TArdaRHIResult<FArdaRHIMemoryRequirements> GetTextureMemoryRequirements(const FArdaProviderObjectRef&,
		    const FArdaRHITextureDesc&) override
		{
			return {{256, 256, 1}, {}};
		}

		TArdaRHIResult<eastl::unique_ptr<IArdaProviderCommandList>> CreateCommandList(EArdaRHIQueueType, bool) override
		{
			++mCommandListAttempts;
			if (!mbSupportCommandList)
			{
				return {{}, OnUnhandledCall()};
			}
			return {eastl::make_unique<FArdaRecordingCommandList>(mFailure), {}};
		}

		TArdaRHIResult<uint64_t> ExecuteCommandList(IArdaProviderCommandList&, EArdaRHIQueueType) override
		{
			if (auto Status = mFailure.Check("ExecuteCommandList"); !Status)
			{
				return {{}, Status};
			}
			for (const auto& Timer : mTimers)
			{
				if (Timer->mState == FArdaStubTimer::EArdaState::Recorded)
				{
					Timer->mState = FArdaStubTimer::EArdaState::Complete;
					Timer->mOwner = nullptr;
				}
			}
			return {++mSubmissionCount, {}};
		}

		FArdaRHIStatus WaitForIdle() override
		{
			++mIdleWaitCount;
			return {};
		}

		FArdaRHIStatus WaitForSubmission(uint64_t Submission) override
		{
			++mWaitCount;
			mWaitedSubmissions.push_back(Submission);
			if (mWaitStarted)
			{
				mWaitStarted->set_value();
			}
			if (mWaitGate.valid())
			{
				mWaitGate.wait();
			}
			return mFailure.Check("WaitForSubmission");
		}

		TArdaRHIResult<bool> PollSubmission(uint64_t) override
		{
			++mSubmissionPollCount;
			return {mbPollReady, {}};
		}
	};

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaCallbackRecordParameters)
		ARDA_NODE_PARAMETER(eastl::shared_ptr<std::function<void()>>, mCallback)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaCallbackRecordNode
	    : TArdaNodeDefinition<FArdaCallbackRecordNode, FArdaCallbackRecordParameters, EArdaNodeType::Graphics>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.failure.callback-record", 1};
		}

		static eastl::string GetCanonicalKey(const FArdaParameters& P)
		{
			return FArdaDependencyKeyBuilder{}.Value(reinterpret_cast<uintptr_t>(P.mCallback.get())).Build();
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mbSideEffect = true;
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
		    const FArdaParameters& P,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			(*P.mCallback)();
			return {};
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaCallbackRecordNode, RecordCallbackBody);
	ARDA_DEFINE_GRAPH_NODE(FArdaCallbackRecordNode, RecordCallbackBody);

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaInitializerReadParameters)
		ARDA_NODE_BUFFER(mInput, EArdaDependencyAccess::Read, EArdaRHIResourceState::CopySource)
	ARDA_END_NODE_PARAMETER_STRUCT()

	struct FArdaInitializerReadNode
	    : TArdaNodeDefinition<FArdaInitializerReadNode, FArdaInitializerReadParameters, EArdaNodeType::Graphics>
	{
		static FArdaDependencyNodeMetadata GetMetadata()
		{
			return {"test.initializer.read", 1};
		}

		static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
		{
			FArdaDependencyNodeDesc Desc;
			Desc.mbSideEffect = true;
			return Desc;
		}

		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState&,
		    FArdaInstanceState&)
		{
			return Context.GetBuffer(Parameters.mInput)
			    ? FArdaRHIStatus{}
			    : FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Initializer buffer was not prepared.");
		}
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaInitializerReadNode, ReadInitializedFixtureBuffer);
	ARDA_DEFINE_GRAPH_NODE(FArdaInitializerReadNode, ReadInitializedFixtureBuffer);

	class FArdaSubmitDuringPreprocessRule final : public FArdaGraphPreprocessRule
	{
	public:
		FArdaSubmitDuringPreprocessRule(FArdaDependencyGraph& Source, eastl::vector<FArdaRHIStatus>& Results)
		    : mSource(Source),
		      mResults(Results)
		{
		}

		const char* GetName() const noexcept override
		{
			return "SubmitDuringPreprocess";
		}

		FArdaRHIStatus Apply(FArdaInductorGraph&) const override
		{
			mResults.push_back(mSource.Submit().mStatus);
			return {};
		}

	private:
		FArdaDependencyGraph& mSource;
		eastl::vector<FArdaRHIStatus>& mResults;
	};

	class FArdaSubmitDuringCompileRule final : public FArdaGraphCompileRule
	{
	public:
		FArdaSubmitDuringCompileRule(FArdaDependencyGraph& Source, eastl::vector<FArdaRHIStatus>& Results)
		    : mSource(Source),
		      mResults(Results)
		{
		}

		const char* GetName() const noexcept override
		{
			return "SubmitDuringCompile";
		}

		FArdaRHIStatus Apply(const FArdaInductorGraph&, FArdaInductorCompileResult&) const override
		{
			mResults.push_back(mSource.Submit().mStatus);
			return {};
		}

	private:
		FArdaDependencyGraph& mSource;
		eastl::vector<FArdaRHIStatus>& mResults;
	};

	FArdaRHIStatus ConfigureTimedGraph(FArdaDependencyGraph& Graph,
	    eastl::shared_ptr<uint32_t> BodyCount,
	    const char* NodeName)
	{
		FArdaGraphEdit Edit(Graph);
		FArdaInductorOptions Options;
		Options.mbEnableGpuTiming = true;
		if (auto Status = Edit.SetOptions(Options); !Status)
		{
			return Status;
		}
		auto Callback = eastl::make_shared<std::function<void()>>(
		    [BodyCount]
		    {
			    ++*BodyCount;
		    });
		auto Node = RecordCallbackBody(Edit, FArdaCallbackRecordParameters{eastl::move(Callback)}, NodeName);
		const auto Unregistered = FArdaNodeRegistry::Get().Unregister(FArdaCallbackRecordNode::GetMetadata().mName);
		if (!Node)
		{
			return Edit.GetStatus();
		}
		if (!Unregistered)
		{
			return Unregistered;
		}
		if (auto Status = Edit.Commit(); !Status)
		{
			return Status;
		}
		return Graph.Compile();
	}

	FArdaRHIStatus QueueInitializedFixtureGraph(FArdaDependencyGraph& Graph, uint8_t Value)
	{
		FArdaGraphEdit Edit(Graph);
		FArdaInductorOptions Options;
		Options.mFramesInFlight = 2;
		if (auto Status = Edit.SetOptions(Options); !Status)
		{
			return Status;
		}
		FArdaRHIBufferDesc Desc;
		Desc.mByteSize = 16;
		const auto Buffer = AllocateInitializedBuffer(Edit, Desc, eastl::vector<uint8_t>(16, Value), "data");
		ReadInitializedFixtureBuffer(Edit, FArdaInitializerReadParameters{Buffer}, "consume");
		return Edit.Commit();
	}

	void ExpectRecordingFailure(const FArdaGraphExecutionResult& Result,
	    const FArdaFailureLifecycleProvider& Provider,
	    uint32_t BodyCount)
	{
		EXPECT_EQ(Result.mStatus.mCode, EArdaRHIResult::BackendFailure);
		EXPECT_STREQ(Result.mStatus.mMessage.c_str(), "Injected native command recording failure.");
		EXPECT_EQ(Provider.mFailure.mFailureCount, 1u);
		EXPECT_EQ(BodyCount, 0u);
		EXPECT_EQ(Provider.mSubmissionCount, 0u);
		EXPECT_EQ(Result.mSubmittedCommandListCount, 0u);
		for (const uint64_t Instance : Result.mLastSubmittedInstances)
		{
			EXPECT_EQ(Instance, 0u);
		}
	}

	TEST(ArdaInductorLifecycle, FailedConstructionAndMaterializationRetryPreservePlan)
	{
		// Discarding a failed edit preserves the unmaterialized compiled plan.
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			Provider->mbSupportCommandList = false;
			FArdaDependencyGraph Graph(CreateArdaRHIDevice(Provider));
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 256;
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			FArdaGraphEdit Edit(Graph);
			const auto Original = AllocateBuffer(Edit, Desc, "original");
			ASSERT_TRUE(Original);
			const auto Writer =
			    ClearBuffer(Edit, FArdaMemoryClearBufferParameters{Edit.UseBuffer(Original), 7}, "original writer");
			ASSERT_TRUE(Writer);
			Edit.Keep(Original.GetHandle());
			ASSERT_TRUE(Edit.Commit());
			const auto Initial = Graph.Compile();
			ASSERT_TRUE(Initial) << Initial.mMessage.c_str();
			ASSERT_EQ(Provider->mAllocationAttempts, 0u);
			const auto Revision = Graph.GetCompileResult().mRevision;
			const auto OriginalOrder = Graph.GetCompileResult().mExecutionOrder;

			Provider->mbFailAllocation = true;
			EXPECT_EQ(Graph.Submit().mStatus.mCode, EArdaRHIResult::BackendFailure);
			FArdaGraphEdit InvalidEdit(Graph);
			const auto Abandoned = AllocateBuffer(InvalidEdit, Desc, "abandoned");
			const auto OtherBuffer = AllocateBuffer(InvalidEdit, Desc, "other");
			ASSERT_TRUE(Abandoned && OtherBuffer);
			InvalidEdit.Keep(Abandoned);
			InvalidEdit.Keep(OtherBuffer);
			const auto First = ClearBuffer(InvalidEdit,
			    FArdaMemoryClearBufferParameters{InvalidEdit.UseBuffer(Abandoned), 7},
			    "first writer");
			const auto Other = ClearBuffer(InvalidEdit,
			    FArdaMemoryClearBufferParameters{InvalidEdit.UseBuffer(OtherBuffer), 0},
			    "other writer");
			ASSERT_TRUE(First && Other);
			ASSERT_TRUE(InvalidEdit.Order(First, Other));
			ASSERT_TRUE(InvalidEdit.Order(Other, First));
			ASSERT_TRUE(InvalidEdit.Commit());
			ASSERT_FALSE(Graph.Compile());
			const auto Restored = Graph.DiscardPendingEdits();
			ASSERT_TRUE(Restored) << Restored.mMessage.c_str();
			EXPECT_FALSE(Graph.IsEditing());
			EXPECT_EQ(Graph.FindResource(Abandoned.GetHandle()), nullptr);
			EXPECT_NE(Graph.FindResource(Original.GetHandle()), nullptr);
			EXPECT_EQ(Graph.FindNode("original writer"), Writer.GetHandle());
			EXPECT_EQ(Graph.GetCompileResult().mRevision, Revision);
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder, OriginalOrder);
			EXPECT_EQ(Provider->mAllocationAttempts, 1u);
			EXPECT_EQ(Provider->mCommandListAttempts, 0u);
			EXPECT_FALSE(InvalidEdit.Cancel());
			FArdaGraphEdit CanceledEdit(Graph);
			ASSERT_TRUE(CanceledEdit.Cancel());
			EXPECT_EQ(Provider->mAllocationAttempts, 1u);
			EXPECT_EQ(Graph.Submit().mStatus.mCode, EArdaRHIResult::BackendFailure);
			EXPECT_EQ(Provider->mAllocationAttempts, 2u);
		}

		// Both failing and throwing materialization retain the plan for retry.
		for (const bool Throw : {false, true})
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			Provider->mbSupportCommandList = false;
			FArdaDependencyGraph Graph(CreateArdaRHIDevice(Provider));
			FArdaGraphEdit Edit(Graph);
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 256;
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			const auto Buffer = AllocateBuffer(Edit, Desc, "retry");
			ASSERT_TRUE(Buffer);
			ASSERT_TRUE(ClearBuffer(Edit, {Buffer, 7}, "clear"));
			Edit.Keep(Buffer.GetHandle());
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			const auto Revision = Graph.GetCompileResult().mRevision;
			EXPECT_EQ(Provider->mAllocationAttempts, 0u);
			Provider->mbFailAllocation = !Throw;
			Provider->mbThrowAllocation = Throw;
			for (uint32_t Attempt = 1; Attempt <= 2; ++Attempt)
			{
				EXPECT_EQ(Graph.Execute().mStatus.mCode, EArdaRHIResult::BackendFailure);
				EXPECT_EQ(Provider->mAllocationAttempts, Attempt);
				EXPECT_EQ(Provider->mCommandListAttempts, 0u);
				EXPECT_EQ(Graph.GetCompileResult().mRevision, Revision);
			}
			Provider->mbFailAllocation = Provider->mbThrowAllocation = false;
			EXPECT_EQ(Graph.Execute().mStatus.mCode, EArdaRHIResult::Unsupported);
			EXPECT_EQ(Provider->mAllocationAttempts, 3u);
			EXPECT_GT(Provider->mCommandListAttempts, 0u);
		}
	}

	TEST(ArdaInductorLifecycle, FrameRetirementIsolationRepairAndWraparoundOrder)
	{
		// Single frame waits only its own submissions and keeps its receipt idempotently.
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			FArdaDependencyFrameTicket::FArdaState State;
			State.mDevice = CreateArdaRHIDevice(Provider);
			State.mExecution.mLastSubmittedInstances = {13, 27, 0};
			auto Output = eastl::make_shared<eastl::vector<uint8_t>>();
			State.mReadbackCompletions.Register(Output, 1)({{4, 2}, {}});
			ASSERT_TRUE(FArdaInductorRuntime::WaitState(State).mStatus);
			EXPECT_EQ(Provider->mWaitedSubmissions, (eastl::vector<uint64_t>{13, 27}));
			EXPECT_EQ(*Output, (eastl::vector<uint8_t>{4, 2}));
			ASSERT_TRUE(FArdaInductorRuntime::WaitState(State).mStatus);
			EXPECT_EQ(Provider->mWaitedSubmissions.size(), 2u);
			EXPECT_EQ(Provider->mIdleWaitCount, 0u);
		}

		// Independent frames do not publish each other's readbacks.
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			auto Device = CreateArdaRHIDevice(Provider);
			FArdaDependencyFrameTicket::FArdaState First, Second;
			First.mDevice = Second.mDevice = Device;
			First.mExecution.mLastSubmittedInstances = {11, 0, 0};
			Second.mExecution.mLastSubmittedInstances = {22, 0, 0};
			auto FirstOutput = eastl::make_shared<eastl::vector<uint8_t>>();
			auto SecondOutput = eastl::make_shared<eastl::vector<uint8_t>>();
			First.mReadbackCompletions.Register(FirstOutput, 1)({{1}, {}});
			auto SecondCallback = Second.mReadbackCompletions.Register(SecondOutput, 1);
			ASSERT_TRUE(FArdaInductorRuntime::WaitState(First).mStatus);
			EXPECT_EQ(*FirstOutput, (eastl::vector<uint8_t>{1}));
			EXPECT_TRUE(SecondOutput->empty());
			EXPECT_FALSE(Second.mReadbackCompletions.IsReady());
			EXPECT_EQ(Provider->mWaitedSubmissions, (eastl::vector<uint64_t>{11}));
			SecondCallback({{2}, {}});
			ASSERT_TRUE(FArdaInductorRuntime::WaitState(Second).mStatus);
			EXPECT_EQ(*SecondOutput, (eastl::vector<uint8_t>{2}));
			EXPECT_EQ(Provider->mIdleWaitCount, 0u);
		}

		// Failed frame retires for repair without device idle.
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			auto Device = CreateArdaRHIDevice(Provider);
			{
				FArdaInductorRuntime Runtime;
				auto Frame = eastl::make_unique<FArdaInductorFrame>();
				Frame->mActive = eastl::make_shared<FArdaDependencyFrameTicket::FArdaState>();
				Frame->mActive->mDevice = Device;
				Frame->mActive->mExecution.mLastSubmittedInstances = {31, 0, 0};
				Frame->mActive->mExecution.mStatus =
				    FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Stub provider operation unsupported.");
				Runtime.mFrames.push_back(eastl::move(Frame));
				ASSERT_TRUE(Runtime.WaitAll());
				EXPECT_FALSE(Runtime.mFrames.front()->mActive->mExecution.mStatus);
			}
			EXPECT_EQ(Provider->mWaitedSubmissions, (eastl::vector<uint64_t>{31}));
			EXPECT_EQ(Provider->mIdleWaitCount, 0u);
		}

		// Automatic retirement publishes in frame order after slot wraparound.
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			auto Device = CreateArdaRHIDevice(Provider);
			auto Output = eastl::make_shared<eastl::vector<uint8_t>>();
			FArdaInductorRuntime Runtime;
			for (const uint64_t Sequence : {4, 2, 3})
			{
				auto Frame = eastl::make_unique<FArdaInductorFrame>();
				Frame->mActive = eastl::make_shared<FArdaDependencyFrameTicket::FArdaState>();
				Frame->mActive->mDevice = Device;
				Frame->mActive->mSequence = Sequence;
				Frame->mActive->mExecution.mLastSubmittedInstances = {Sequence, 0, 0};
				Frame->mActive->mReadbackCompletions.Register(Output, 1)({{static_cast<uint8_t>(Sequence)}, {}});
				Runtime.mFrames.push_back(eastl::move(Frame));
			}
			ASSERT_TRUE(Runtime.WaitAll());
			EXPECT_EQ(Provider->mWaitedSubmissions, (eastl::vector<uint64_t>{2, 3, 4}));
			EXPECT_EQ(*Output, (eastl::vector<uint8_t>{4}));
			EXPECT_EQ(Provider->mIdleWaitCount, 0u);
		}
	}

	TEST(ArdaInductorLifecycle, WaitingCompletedFramesOutOfOrderKeepsEveryTimingSampleExactlyOnce)
	{
		auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
		Provider->mbTrackTimerState = false;
		auto Device = CreateArdaRHIDevice(Provider);
		auto Profile = eastl::make_shared<FArdaInductorTimingAccumulator>();
		Profile->Configure(.5, 2);
		const FArdaGraphNodeHandle Node(1, 1, 123);
		const eastl::array<EArdaRHIQueueType, 4> Queues = {EArdaRHIQueueType::Compute,
		    EArdaRHIQueueType::Copy,
		    EArdaRHIQueueType::Graphics,
		    EArdaRHIQueueType::Compute};
		eastl::vector<eastl::unique_ptr<FArdaDependencyFrameTicket::FArdaState>> Frames;
		for (uint32_t I = 0; I < Queues.size(); ++I)
		{
			Provider->mNextTimerSeconds = float(1 + 2 * I);
			const auto Timer = Device->CreateTimerQuery();
			ASSERT_TRUE(Timer);
			auto Frame = eastl::make_unique<FArdaDependencyFrameTicket::FArdaState>();
			Frame->mDevice = Device;
			Frame->mSequence = I + 1;
			Frame->mTiming = Profile;
			Frame->mTimingEpoch = Profile->GetEpoch();
			Frame->mbSampleTiming = true;
			Frame->mExecution.mLastSubmittedInstances[GetArdaRHIQueueIndex(Queues[I])] = 11 + I;
			Frame->mTimers.push_back({"node", Timer.mValue, {Node}, Queues[I]});
			Frames.push_back(eastl::move(Frame));
		}
		ASSERT_TRUE(FArdaInductorRuntime::WaitState(*Frames[1]).mStatus);
		ASSERT_TRUE(FArdaInductorRuntime::WaitState(*Frames[0]).mStatus);
		auto Samples = Profile->Snapshot();
		ASSERT_EQ(Samples.size(), 1u);
		EXPECT_EQ(Samples[0].mSampleCount, 2u);
		EXPECT_DOUBLE_EQ(Samples[0].mGpuSeconds, 2);
		EXPECT_DOUBLE_EQ(Samples[0].mMinGpuSeconds, 1);
		EXPECT_DOUBLE_EQ(Samples[0].mMaxGpuSeconds, 3);
		EXPECT_DOUBLE_EQ(Samples[0].mLastGpuSeconds, 3);
		EXPECT_EQ(Samples[0].mLastFrameSequence, 2u);
		EXPECT_EQ(Samples[0].mQueue, EArdaRHIQueueType::Copy);
		auto History = Profile->History();
		ASSERT_EQ(History.size(), 2u);
		EXPECT_EQ(History[0].mFrameSequence, 1u);
		EXPECT_EQ(History[1].mFrameSequence, 2u);
		EXPECT_TRUE(Frames[0]->mTimers.empty());
		EXPECT_TRUE(Frames[1]->mTimers.empty());
		ASSERT_TRUE(FArdaInductorRuntime::WaitState(*Frames[1]).mStatus);
		ASSERT_TRUE(FArdaInductorRuntime::WaitState(*Frames[0]).mStatus);
		EXPECT_EQ(Provider->mTimerReadCount, 2u);
		EXPECT_EQ(Profile->Snapshot()[0].mSampleCount, 2u);
		ASSERT_TRUE(FArdaInductorRuntime::WaitState(*Frames[2]).mStatus);
		Samples = Profile->Snapshot();
		EXPECT_EQ(Samples[0].mSampleCount, 3u);
		EXPECT_DOUBLE_EQ(Samples[0].mGpuSeconds, 3.5);
		EXPECT_DOUBLE_EQ(Samples[0].mLastGpuSeconds, 5);
		EXPECT_EQ(Samples[0].mLastFrameSequence, 3u);
		EXPECT_EQ(Samples[0].mQueue, EArdaRHIQueueType::Graphics);
		History = Profile->History();
		ASSERT_EQ(History.size(), 2u);
		EXPECT_EQ(History[0].mFrameSequence, 1u);
		EXPECT_EQ(History[1].mFrameSequence, 3u);
		Profile->Clear();
		ASSERT_TRUE(FArdaInductorRuntime::WaitState(*Frames[3]).mStatus);
		EXPECT_EQ(Provider->mTimerReadCount, 4u);
		EXPECT_TRUE(Profile->Snapshot().empty());
		EXPECT_TRUE(Profile->History().empty());
		EXPECT_EQ(Provider->mWaitedSubmissions, (eastl::vector<uint64_t>{12, 11, 13, 14}));
		EXPECT_EQ(Provider->mIdleWaitCount, 0u);
	}

	TEST(ArdaInductorLifecycle, PollingAFrameDoesNotBlockBehindItsPendingGpuWait)
	{
		using namespace std::chrono_literals;
		auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
		Provider->mbSupportCommandList = false;
		FArdaDependencyGraph::FArdaImpl Graph;
		Graph.mIdentity = 91;
		Graph.mCompile.mExecution->mDevice = CreateArdaRHIDevice(Provider);
		Graph.mCompile.mExecution->mRuntime = eastl::make_unique<FArdaInductorRuntime>();
		auto Frame = eastl::make_unique<FArdaInductorFrame>();
		Frame->mLowered = eastl::make_unique<FArdaInductorCommandProgram>(Graph.mCompile.mExecution->mDevice);
		(void)Frame->mLowered->Finalize();
		Graph.mCompile.mExecution->mRuntime->mFrames.push_back(eastl::move(Frame));
		const auto Submitted = FArdaInductorRuntime::Submit(Graph, {});
		ASSERT_TRUE(Submitted.mValue);
		auto& Active = *Graph.mCompile.mExecution->mRuntime->mFrames.front()->mActive;
		Active.mExecution.mStatus = {};
		Active.mExecution.mLastSubmittedInstances = {17, 0, 0};
		std::promise<void> Started, Complete;
		auto StartedFuture = Started.get_future();
		Provider->mWaitStarted = &Started;
		Provider->mWaitGate = Complete.get_future().share();
		auto Waiter = std::async(std::launch::async,
		    [&]
		    {
			    return FArdaInductorRuntime::Wait(Graph, Submitted.mValue);
		    });
		EXPECT_EQ(StartedFuture.wait_for(1s), std::future_status::ready);
		auto Poll = std::async(std::launch::async,
		    [&]
		    {
			    return FArdaInductorRuntime::IsComplete(Graph, Submitted.mValue);
		    });
		const auto PolledBeforeCompletion = Poll.wait_for(100ms);
		Complete.set_value();
		const auto Polled = Poll.get();
		EXPECT_EQ(PolledBeforeCompletion, std::future_status::ready);
		EXPECT_TRUE(Polled.mStatus);
		EXPECT_FALSE(Polled.mValue);
		EXPECT_TRUE(Waiter.get().mStatus);
		Provider->mWaitStarted = nullptr;
		EXPECT_TRUE(FArdaInductorRuntime::IsComplete(Graph, Submitted.mValue).mValue);
		EXPECT_EQ(Provider->mIdleWaitCount, 0u);
	}

	TEST(ArdaInductorCommandFailure, TimerBeginAndEndFailuresRecoverCleanly)
	{
		// BeginTimerQuery failure drops sample and allows later frames to record timing.
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			Provider->mFailure.mOperation = "BeginTimerQuery";
			Provider->mCapabilities.mQueues.mGraphicsTimestampValidBits = 64;
			FArdaDependencyGraph Graph(CreateArdaRHIDevice(Provider));
			auto BodyCount = eastl::make_shared<uint32_t>(0);
			ASSERT_TRUE(ConfigureTimedGraph(Graph, BodyCount, "test.timer.begin-failure"));
			FArdaGraphExecuteOptions Options;
			for (uint32_t Frame = 0; Frame != 3; ++Frame)
			{
				auto Submitted = Graph.Submit(Options);
				ASSERT_TRUE(Submitted) << Submitted.mStatus.mMessage.c_str();
				const auto WaitCount = Provider->mWaitCount;
				Graph.CollectTelemetry();
				const auto Profile = Graph.GetTimingProfile();
				EXPECT_EQ(Provider->mWaitCount, WaitCount);
				EXPECT_EQ(Profile.size(), Frame ? 1u : 0u);
				if (!Profile.empty())
				{
					EXPECT_EQ(Profile.front().mSampleCount, Frame);
				}
			}
			EXPECT_EQ(*BodyCount, 3u);
			EXPECT_EQ(Provider->mFailure.mTimerBeginAttempts, 3u);
			EXPECT_EQ(Provider->mFailure.mFailureCount, 1u);
			EXPECT_EQ(Provider->mIdleTimerPolls, 0u);
		}

		// EndTimerQuery failure rejects unsafe recording and recovers after recompile.
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			Provider->mFailure.mOperation = "EndTimerQuery";
			Provider->mCapabilities.mQueues.mGraphicsTimestampValidBits = 64;
			FArdaDependencyGraph Graph(CreateArdaRHIDevice(Provider));
			auto BodyCount = eastl::make_shared<uint32_t>(0);
			ASSERT_TRUE(ConfigureTimedGraph(Graph, BodyCount, "test.timer.end-failure"));
			FArdaGraphExecuteOptions Options;
			const auto Failed = Graph.Execute(Options);
			EXPECT_EQ(Failed.mStatus.mCode, EArdaRHIResult::BackendFailure);
			EXPECT_STREQ(Failed.mStatus.mMessage.c_str(), "Injected native command recording failure.");
			EXPECT_EQ(Provider->mSubmissionCount, 0u);
			EXPECT_EQ(*BodyCount, 1u);
			EXPECT_TRUE(Graph.GetTimingProfile().empty());
			ASSERT_TRUE(Graph.Compile(true));
			const auto Recovered = Graph.Execute(Options);
			ASSERT_TRUE(Recovered.mStatus) << Recovered.mStatus.mMessage.c_str();
			const auto Profile = Graph.GetTimingProfile();
			ASSERT_EQ(Profile.size(), 1u);
			EXPECT_EQ(Profile.front().mSampleCount, 1u);
			EXPECT_EQ(*BodyCount, 2u);
			EXPECT_EQ(Provider->mFailure.mFailureCount, 1u);
			EXPECT_EQ(Provider->mIdleTimerPolls, 0u);
		}
	}

	TEST(ArdaInductorCommandFailure, BufferTextureAndAccelStructBarrierFailuresStopRecording)
	{
		for (const char* Operation : {"BeginTrackingBufferState", "SetUAVBarriersForBuffer", "SetBufferState"})
		{
			SCOPED_TRACE(Operation);
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			Provider->mFailure.mOperation = Operation;
			auto Device = CreateArdaRHIDevice(Provider);
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 256;
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			auto Native = Device->CreateBuffer(Desc);
			ASSERT_TRUE(Native) << Native.mStatus.mMessage.c_str();
			FArdaInductorCommandProgram Program(Device);
			auto* Buffer = Program.BindBuffer(Native.mValue, EArdaRHIResourceState::Common, "buffer");
			FArdaInductorCommandAccesses Accesses;
			Accesses.mBuffers.push_back({Buffer->GetHandle(), {}, EArdaRHIResourceState::UnorderedAccess, true});
			uint32_t BodyCount = 0;
			Program.AppendCommand("buffer writer",
			    EArdaRHIQueueType::Graphics,
			    eastl::move(Accesses),
			    [&](FArdaInductorPassContext&)
			    {
				    ++BodyCount;
			    });
			Program.Finalize();
			FArdaGraphExecuteOptions Options;
			Options.mbValidateResourceStates = false;
			ExpectRecordingFailure(FArdaInductorCommandExecutor::Submit(Program, Options), *Provider, BodyCount);
		}

		for (const char* Operation : {"BeginTrackingTextureState", "SetUAVBarriersForTexture", "SetTextureState"})
		{
			SCOPED_TRACE(Operation);
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			Provider->mFailure.mOperation = Operation;
			auto Device = CreateArdaRHIDevice(Provider);
			FArdaRHITextureDesc Desc;
			Desc.mWidth = Desc.mHeight = 4;
			Desc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			Desc.mUsage = EArdaRHITextureUsage::UnorderedAccess;
			auto Native = Device->CreateTexture(Desc);
			ASSERT_TRUE(Native) << Native.mStatus.mMessage.c_str();
			FArdaInductorCommandProgram Program(Device);
			auto* Texture = Program.BindTexture(Native.mValue, EArdaRHIResourceState::Common, "texture");
			FArdaInductorCommandAccesses Accesses;
			Accesses.mTextures.push_back({Texture->GetHandle(), {}, EArdaRHIResourceState::UnorderedAccess, true});
			uint32_t BodyCount = 0;
			Program.AppendCommand("texture writer",
			    EArdaRHIQueueType::Graphics,
			    eastl::move(Accesses),
			    [&](FArdaInductorPassContext&)
			    {
				    ++BodyCount;
			    });
			Program.Finalize();
			FArdaGraphExecuteOptions Options;
			Options.mbValidateResourceStates = false;
			ExpectRecordingFailure(FArdaInductorCommandExecutor::Submit(Program, Options), *Provider, BodyCount);
		}

		for (const bool Validate : {false, true})
		{
			SCOPED_TRACE(Validate);
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			Provider->mFailure.mOperation = "SetAccelStructState";
			auto Device = CreateArdaRHIDevice(Provider);
			FArdaRHIAccelStructDesc Desc;
			Desc.mbTopLevel = true;
			Desc.mTopLevelMaxInstances = 1;
			auto Native = Device->CreateAccelStruct(Desc);
			ASSERT_TRUE(Native) << Native.mStatus.mMessage.c_str();
			FArdaInductorCommandProgram Program(Device);
			auto* AccelStruct =
			    Program.BindAccelerationStructure(Native.mValue, EArdaRHIResourceState::AccelStructRead, "AS");
			FArdaInductorCommandAccesses Accesses;
			Accesses.mAccelerationStructures.push_back(
			    {AccelStruct->GetHandle(), EArdaRHIResourceState::AccelStructWrite, true});
			uint32_t BodyCount = 0;
			Program.AppendCommand("AS build",
			    EArdaRHIQueueType::Graphics,
			    eastl::move(Accesses),
			    [&](FArdaInductorPassContext&)
			    {
				    ++BodyCount;
			    });
			Program.Finalize();
			FArdaGraphExecuteOptions Options;
			Options.mbValidateResourceStates = Validate;
			ExpectRecordingFailure(FArdaInductorCommandExecutor::Submit(Program, Options), *Provider, BodyCount);
		}
	}

	TEST(ArdaGraphReentry, RuleAndRecordingReentryRejectMutationAndPermitInspection)
	{
		// Submit from preprocess or compile rule is rejected before dispatch.
		for (const bool bPreprocess : {true, false})
		{
			SCOPED_TRACE(bPreprocess);
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			FArdaDependencyGraph Graph(CreateArdaRHIDevice(Provider));
			eastl::vector<FArdaRHIStatus> Results;
			FArdaInductorOptions Options;
			if (bPreprocess)
			{
				Options.mRules.mPreprocessRules.push_back(
				    MakeArdaGraphRule<FArdaSubmitDuringPreprocessRule>(Graph, Results));
			}
			else
			{
				Options.mRules.mCompileRules.push_back(MakeArdaGraphRule<FArdaSubmitDuringCompileRule>(Graph, Results));
			}
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(Edit.SetOptions(Options));
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 16;
			auto Buffer = AllocateBuffer(Edit, Desc);
			Upload(Edit, Buffer, eastl::vector<uint8_t>(16, 7));
			Edit.Keep(Buffer);
			ASSERT_TRUE(Edit.Commit());
			if (bPreprocess)
			{
				const auto Preprocessed = Graph.Preprocess();
				ASSERT_TRUE(Preprocessed) << Preprocessed.mStatus.mMessage.c_str();
			}
			else
			{
				const auto Compiled = Graph.Compile();
				ASSERT_TRUE(Compiled) << Compiled.mMessage.c_str();
			}
			ASSERT_EQ(Results.size(), 1u);
			EXPECT_EQ(Results.front().mCode, EArdaRHIResult::InvalidState);
			EXPECT_EQ(Provider->mSubmissionCount, 0u);
		}

		// Recording callbacks reject same-graph mutation and allow stable inspection and other graphs.
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			auto Device = CreateArdaRHIDevice(Provider);
			FArdaDependencyGraph Graph(Device);
			FArdaDependencyGraph Independent(Device);
			const auto Caller = std::this_thread::get_id();
			uint32_t CallbackCount = 0;
			FArdaGraphRevisionStats Before;
			auto Callback = eastl::make_shared<std::function<void()>>(
			    [&]
			    {
				    ++CallbackCount;
				    EXPECT_EQ(std::this_thread::get_id(), Caller);
				    FArdaGraphEdit Reentered(Graph);
				    EXPECT_EQ(Reentered.GetStatus().mCode, EArdaRHIResult::InvalidState);
				    EXPECT_FALSE(Reentered.IsOpen());
				    EXPECT_EQ(Graph.Compile().mCode, EArdaRHIResult::InvalidState);
				    EXPECT_EQ(Graph.Preprocess().mStatus.mCode, EArdaRHIResult::InvalidState);
				    EXPECT_EQ(FArdaInductor::Compile(Graph).mStatus.mCode, EArdaRHIResult::InvalidState);
				    EXPECT_EQ(Graph.DiscardPendingEdits().mCode, EArdaRHIResult::InvalidState);
				    EXPECT_EQ(Graph.InvalidatePersistentCache().mCode, EArdaRHIResult::InvalidState);
				    EXPECT_EQ(Graph.SetRevisionCacheCapacity(2).mCode, EArdaRHIResult::InvalidState);
				    EXPECT_EQ(Graph.DeclareExternalValue<uint32_t>("reentrant", "u32").mCode,
				        EArdaRHIResult::InvalidState);
				    EXPECT_EQ(Graph.Serialize().mStatus.mCode, EArdaRHIResult::InvalidState);
				    EXPECT_FALSE(Graph.IsEditing());
				    const auto During = Graph.GetRevisionStats();
				    EXPECT_EQ(During.mCompileCount, Before.mCompileCount);
				    EXPECT_EQ(During.mPersistentRevision, Before.mPersistentRevision);
				    EXPECT_EQ(During.mConstructionHash, Before.mConstructionHash);
				    EXPECT_EQ(During.mbEditQueueLocked, Before.mbEditQueueLocked);
				    EXPECT_FALSE(Independent.IsEditing());
				    EXPECT_TRUE(QueueInitializedFixtureGraph(Independent, 3));
				    EXPECT_TRUE(Independent.Compile());
			    });
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(RecordCallbackBody(Edit, FArdaCallbackRecordParameters{Callback}, "reentry"));
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			Before = Graph.GetRevisionStats();
			FArdaGraphExecuteOptions Options;
			Options.mbValidateResourceStates = false;
			const auto Result = Graph.Execute(Options);
			ASSERT_TRUE(Result.mStatus) << Result.mStatus.mMessage.c_str();
			EXPECT_EQ(CallbackCount, 1u);
			FArdaGraphEdit After(Graph);
			EXPECT_TRUE(After.GetStatus());
			EXPECT_TRUE(After.Cancel());
		}
	}

	TEST(ArdaRHIBufferCopies, ProgressDeliversCallbacksOnceAllowsReentryAndSurvivesThrows)
	{
		// Caller progress delivers each callback once and permits reentrant polling.
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			auto Device = CreateArdaRHIDevice(Provider);
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = sizeof(uint32_t);
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			auto Buffer = Device->CreateBuffer(Desc);
			ASSERT_TRUE(Buffer);
			auto Upload = [&](auto Progress)
			{
				auto CommandList = Device->CreateCommandList(EArdaRHIQueueType::Graphics);
				ASSERT_TRUE(CommandList);
				ASSERT_TRUE(CommandList.mValue->Open());
				uint64_t Token = 0;
				uint32_t Calls = 0;
				const uint32_t Value = 7;
				ASSERT_TRUE(CommandList.mValue->CopyBufferHostToDeviceAsync(*Buffer.mValue,
				    &Value,
				    sizeof(Value),
				    [&](FArdaRHIStatus Status)
				    {
					    EXPECT_TRUE(Status);
					    ++Calls;
					    EXPECT_TRUE(Device->PollSubmission(Token));
				    }));
				ASSERT_TRUE(CommandList.mValue->Close());
				const auto Submitted = Device->ExecuteCommandList(CommandList.mValue);
				ASSERT_TRUE(Submitted);
				Token = Submitted.mValue;
				EXPECT_EQ(Calls, 0u);
				Progress(Token);
				EXPECT_EQ(Calls, 1u);
				ASSERT_TRUE(Device->WaitForSubmission(Token));
				EXPECT_EQ(Calls, 1u);
			};
			Upload(
			    [&](uint64_t Token)
			    {
				    EXPECT_TRUE(Device->PollSubmission(Token));
			    });
			Upload(
			    [&](uint64_t)
			    {
				    Device->RunGarbageCollection();
			    });
			Upload(
			    [&](uint64_t)
			    {
				    EXPECT_TRUE(Device->WaitForIdle());
			    });
		}

		// Copy failure reaches every callback even when an earlier callback throws.
		for (const char* Operation : {"ExecuteCommandList", "WaitForSubmission"})
		{
			SCOPED_TRACE(Operation);
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			Provider->mFailure.mOperation = Operation;
			auto Device = CreateArdaRHIDevice(Provider);
			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 16;
			Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
			auto Buffer = Device->CreateBuffer(Desc);
			ASSERT_TRUE(Buffer) << Buffer.mStatus.mMessage.c_str();
			auto CommandList = Device->CreateCommandList(EArdaRHIQueueType::Graphics);
			ASSERT_TRUE(CommandList);
			ASSERT_TRUE(CommandList.mValue->Open());
			const uint32_t Value = 7;
			uint32_t Calls = 0;
			FArdaRHIStatus Completion;
			ASSERT_TRUE(CommandList.mValue->CopyBufferHostToDeviceAsync(*Buffer.mValue,
			    &Value,
			    sizeof(Value),
			    [&](FArdaRHIStatus Status)
			    {
				    EXPECT_EQ(Status.mCode, EArdaRHIResult::BackendFailure);
				    ++Calls;
				    throw std::runtime_error("first completion failed");
			    }));
			ASSERT_TRUE(CommandList.mValue->CopyBufferHostToDeviceAsync(
			    *Buffer.mValue,
			    &Value,
			    sizeof(Value),
			    [&](FArdaRHIStatus Status)
			    {
				    ++Calls;
				    Completion = Status;
			    },
			    sizeof(Value)));
			ASSERT_TRUE(CommandList.mValue->Close());
			const auto Submitted = Device->ExecuteCommandList(CommandList.mValue);
			EXPECT_EQ(static_cast<bool>(Submitted), std::strcmp(Operation, "WaitForSubmission") == 0);
			if (Submitted)
			{
				EXPECT_EQ(Calls, 0u);
				EXPECT_FALSE(Device->WaitForSubmission(Submitted.mValue));
			}
			EXPECT_EQ(Completion.mCode, EArdaRHIResult::BackendFailure);
			EXPECT_EQ(Calls, 2u);
		}
	}

	TEST(ArdaGraphBufferInitializer, ColdPreparationUploadsOnceAndRetriesWithFreshStorageOnFailure)
	{
		// Uploads once across frames and equivalent revisions, and re-uploads on value change.
		{
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			FArdaDependencyGraph Graph(CreateArdaRHIDevice(Provider));
			ASSERT_TRUE(QueueInitializedFixtureGraph(Graph, 7));
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Provider->mFailure.mWriteBufferAttempts, 0u);
			FArdaGraphExecuteOptions Options;
			Options.mbValidateResourceStates = false;
			for (uint32_t Frame = 0; Frame < 4; ++Frame)
			{
				ASSERT_TRUE(Graph.Execute(Options).mStatus);
			}
			EXPECT_EQ(Provider->mFailure.mWriteBufferAttempts, 1u);
			const auto Revision = Graph.GetCompileResult().mRevision;
			ASSERT_TRUE(QueueInitializedFixtureGraph(Graph, 7));
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mRevision, Revision);
			ASSERT_TRUE(Graph.Execute(Options).mStatus);
			EXPECT_EQ(Provider->mFailure.mWriteBufferAttempts, 1u);

			ASSERT_TRUE(QueueInitializedFixtureGraph(Graph, 9));
			ASSERT_TRUE(Graph.Compile());
			EXPECT_NE(Graph.GetCompileResult().mRevision, Revision);
			ASSERT_TRUE(Graph.Execute(Options).mStatus);
			EXPECT_EQ(Provider->mFailure.mWriteBufferAttempts, 2u);
		}

		// Failed cold initialization stays unpublished and retries with fresh storage.
		for (const char* Operation : {"WriteBuffer", "SetBufferState", "ExecuteCommandList", "WaitForSubmission"})
		{
			SCOPED_TRACE(Operation);
			auto Provider = eastl::make_shared<FArdaFailureLifecycleProvider>();
			Provider->mFailure.mOperation = Operation;
			FArdaDependencyGraph Graph(CreateArdaRHIDevice(Provider));
			ASSERT_TRUE(QueueInitializedFixtureGraph(Graph, 5));
			ASSERT_TRUE(Graph.Compile());
			FArdaGraphExecuteOptions Options;
			Options.mbValidateResourceStates = false;
			const auto Failed = Graph.Execute(Options);
			EXPECT_FALSE(Failed.mStatus);
			EXPECT_EQ(Provider->mFailure.mFailureCount, 1u);
			EXPECT_EQ(Failed.mSubmittedCommandListCount, 0u);
			const auto Recovered = Graph.Execute(Options);
			ASSERT_TRUE(Recovered.mStatus) << Recovered.mStatus.mMessage.c_str();
			EXPECT_EQ(Provider->mFailure.mWriteBufferAttempts, 2u);
			ASSERT_TRUE(Graph.Execute(Options).mStatus);
			EXPECT_EQ(Provider->mFailure.mWriteBufferAttempts, 2u);
		}
	}
}

#pragma once
#include "RHI/Config/ArdaAssert.h"
#include "RHI/Device/ArdaRHIDevice.h"
#include "RHI/Resources/ArdaRHIBuffer.h"
#include "Inductor/Runtime/ArdaDependencyGraphExecution.h"
#include <EASTL/algorithm.h>
#include <EASTL/functional.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/unordered_map.h>
#include <EASTL/unordered_set.h>
#include <EASTL/utility.h>
#include <mutex>

namespace arda
{
	/** Typed indices into an immutable native command program. */
	template <class Tag>
	class TArdaInductorIndex
	{
	public:
		static constexpr uint32_t InvalidIndex = UINT32_MAX;
		TArdaInductorIndex() = default;

		explicit TArdaInductorIndex(uint32_t Index)
		    : mIndex(Index)
		{
		}

		uint32_t GetIndex() const
		{
			return mIndex;
		}

		bool IsValid() const
		{
			return mIndex != InvalidIndex;
		}

		explicit operator bool() const
		{
			return IsValid();
		}

		friend bool operator==(TArdaInductorIndex A, TArdaInductorIndex B)
		{
			return A.mIndex == B.mIndex;
		}

		friend bool operator!=(TArdaInductorIndex A, TArdaInductorIndex B)
		{
			return !(A == B);
		}

		friend bool operator<(TArdaInductorIndex A, TArdaInductorIndex B)
		{
			return A.mIndex < B.mIndex;
		}

	private:
		uint32_t mIndex = InvalidIndex;
	};
	struct FArdaInductorCommandTag;
	using FArdaInductorCommandHandle = TArdaInductorIndex<FArdaInductorCommandTag>;
	struct FArdaInductorTextureTag;
	using FArdaInductorTextureHandle = TArdaInductorIndex<FArdaInductorTextureTag>;
	struct FArdaInductorBufferTag;
	using FArdaInductorBufferHandle = TArdaInductorIndex<FArdaInductorBufferTag>;
	struct FArdaInductorAccelerationStructureTag;
	using FArdaInductorAccelerationStructureHandle = TArdaInductorIndex<FArdaInductorAccelerationStructureTag>;

	/** Pool objects are already materialized; this record stores only entry/exit state and diagnostics. */
	template <class Handle, class ResourceRef>
	class TArdaInductorResource final
	{
	public:
		TArdaInductorResource(Handle Identity, ResourceRef Resource, EArdaRHIResourceState State, eastl::string Name)
		    : mHandle(Identity),
		      mResource(eastl::move(Resource)),
		      mName(eastl::move(Name)),
		      mState(State)
		{
		}

		Handle GetHandle() const
		{
			return mHandle;
		}

		const auto& GetDesc() const
		{
			return mResource->GetDesc();
		}

		const ResourceRef& GetResource() const
		{
			return mResource;
		}

		const eastl::string& GetName() const
		{
			return mName;
		}

		EArdaRHIResourceState GetInitialState() const
		{
			return mState;
		}

		EArdaRHIResourceState GetFinalState() const
		{
			return mState;
		}

		FArdaInductorCommandHandle GetFirstUse() const
		{
			return mFirstUse;
		}

		void MarkUsed(FArdaInductorCommandHandle Command)
		{
			if (!mFirstUse)
			{
				mFirstUse = Command;
			}
		}

	private:
		Handle mHandle;
		ResourceRef mResource;
		eastl::string mName;
		EArdaRHIResourceState mState;
		FArdaInductorCommandHandle mFirstUse;
	};

	using FArdaInductorTexture = TArdaInductorResource<FArdaInductorTextureHandle, FArdaRHITextureRef>;
	using FArdaInductorBuffer = TArdaInductorResource<FArdaInductorBufferHandle, FArdaRHIBufferRef>;
	using FArdaInductorAccelerationStructure =
	    TArdaInductorResource<FArdaInductorAccelerationStructureHandle, FArdaRHIAccelStructRef>;

	/** Records one texture-state requirement contributed by a pass. */
	struct FArdaInductorTextureAccess
	{
		/** The logical texture whose state is required. */
		FArdaInductorTextureHandle mTexture;

		/** The affected texture subresources. */
		arda::FArdaRHITextureSubresourceRange mSubresources;

		/** The RHI state required while the pass executes. */
		arda::EArdaRHIResourceState mState = arda::EArdaRHIResourceState::Unknown;

		/** Whether the state permits the pass to modify the resource. */
		bool mbWrite = false;
	};

	/** Records one buffer-state requirement contributed by a pass. */
	struct FArdaInductorBufferAccess
	{
		/** The logical buffer whose state is required. */
		FArdaInductorBufferHandle mBuffer;

		/** The affected byte range. */
		arda::FArdaRHIBufferRange mRange;

		/** The RHI state required while the pass executes. */
		arda::EArdaRHIResourceState mState = arda::EArdaRHIResourceState::Unknown;

		/** Whether the state permits the pass to modify the resource. */
		bool mbWrite = false;
	};

	struct FArdaInductorAccelerationStructureAccess
	{
		FArdaInductorAccelerationStructureHandle mAccelStruct;
		arda::EArdaRHIResourceState mState = arda::EArdaRHIResourceState::Unknown;
		bool mbWrite = false;
	};

	/** Describes one compiled texture transition before a pass executes. */
	struct FArdaInductorTextureTransition
	{
		/** The logical texture being transitioned. */
		FArdaInductorTextureHandle mTexture;

		/** The texture subresources covered by the transition. */
		arda::FArdaRHITextureSubresourceRange mSubresources;

		/** The state known before the transition. */
		arda::EArdaRHIResourceState mStateBefore = arda::EArdaRHIResourceState::Unknown;

		/** The state required after the transition. */
		arda::EArdaRHIResourceState mStateAfter = arda::EArdaRHIResourceState::Unknown;

		/** Whether equal UAV states still require an ordering barrier. */
		bool mbUAVBarrier = false;
	};

	/** Describes one compiled whole-buffer transition before a pass executes. */
	struct FArdaInductorBufferTransition
	{
		/** The logical buffer being transitioned. */
		FArdaInductorBufferHandle mBuffer;

		/** The state known before the transition. */
		arda::EArdaRHIResourceState mStateBefore = arda::EArdaRHIResourceState::Unknown;

		/** The state required after the transition. */
		arda::EArdaRHIResourceState mStateAfter = arda::EArdaRHIResourceState::Unknown;

		/** Whether equal UAV states still require an ordering barrier. */
		bool mbUAVBarrier = false;
	};

	struct FArdaInductorAccelerationStructureTransition
	{
		FArdaInductorAccelerationStructureHandle mAccelStruct;
		arda::EArdaRHIResourceState mStateBefore = arda::EArdaRHIResourceState::Unknown;
		arda::EArdaRHIResourceState mStateAfter = arda::EArdaRHIResourceState::Unknown;
	};

	struct FArdaInductorCommandState
	{
		eastl::vector<FArdaInductorCommandHandle> mProducers;
		eastl::vector<FArdaInductorTextureAccess> mTextureStates;
		eastl::vector<FArdaInductorBufferAccess> mBufferStates;
		eastl::vector<FArdaInductorAccelerationStructureAccess> mAccelStructStates;
		eastl::vector<FArdaInductorTextureTransition> mTextureTransitions;
		eastl::vector<FArdaInductorBufferTransition> mBufferTransitions;
		eastl::vector<FArdaInductorAccelerationStructureTransition> mAccelStructTransitions;
		EArdaRHIQueueType mQueue = EArdaRHIQueueType::Graphics;
		bool mbSentinel = false;
	};

	struct FArdaInductorCommandAccesses
	{
		eastl::vector<FArdaInductorTextureAccess> mTextures;
		eastl::vector<FArdaInductorBufferAccess> mBuffers;
		eastl::vector<FArdaInductorAccelerationStructureAccess> mAccelerationStructures;
	};
	class FArdaInductorCommandProgram;

	class FArdaInductorPassContext final
	{
	public:
		FArdaInductorPassContext(FArdaInductorCommandProgram& Program,
		    FArdaInductorCommandHandle Command,
		    IArdaRHICommandList& Commands,
		    EArdaRHIQueueType Queue);
		~FArdaInductorPassContext() noexcept;
		FArdaInductorPassContext(const FArdaInductorPassContext&) = delete;
		FArdaInductorPassContext& operator=(const FArdaInductorPassContext&) = delete;

		FArdaInductorCommandHandle GetPass() const
		{
			return mPass;
		}

		IArdaRHITexture* GetTexture(FArdaInductorTexture* Texture) const;
		IArdaRHIBuffer* GetBuffer(FArdaInductorBuffer* Buffer) const;
		IArdaRHIAccelStruct* GetAccelStruct(FArdaInductorAccelerationStructure* Structure) const;

		void ReportStatus(FArdaRHIStatus Status)
		{
			if (mStatus && !Status)
			{
				mStatus = eastl::move(Status);
			}
		}

		const FArdaRHIStatus& GetStatus() const
		{
			return mStatus;
		}

		IArdaRHICommandList& mUnsafeRawCommandList;
		EArdaRHIQueueType mQueue;

	private:
		FArdaRHIStatus mStatus;
		FArdaInductorCommandProgram& mGraph;
		FArdaInductorCommandHandle mPass;
	};

	using FArdaInductorRecordFunction = eastl::function<void(FArdaInductorPassContext&)>;

	class FArdaInductorCommand final
	{
	public:
		FArdaInductorCommand(FArdaInductorCommandHandle Handle,
		    eastl::string Name,
		    EArdaRHIQueueType Queue,
		    FArdaInductorRecordFunction Record = {},
		    bool AtSubmit = false)
		    : mHandle(Handle),
		      mName(eastl::move(Name)),
		      mRecord(eastl::move(Record)),
		      mbRecordAtSubmit(AtSubmit)
		{
			mState.mQueue = Queue;
		}

		FArdaInductorCommandHandle GetHandle() const
		{
			return mHandle;
		}

		const eastl::string& GetName() const
		{
			return mName;
		}

		FArdaInductorCommandState& GetState()
		{
			return mState;
		}

		const FArdaInductorCommandState& GetState() const
		{
			return mState;
		}

		void Execute(FArdaInductorPassContext& Context)
		{
			if (mRecord)
			{
				mRecord(Context);
			}
		}

		bool mbRecordAtSubmit = false;

	private:
		FArdaInductorCommandHandle mHandle;
		eastl::string mName;
		FArdaInductorRecordFunction mRecord;
		FArdaInductorCommandState mState;
	};

	struct FArdaInductorCommandPlan
	{
		FArdaInductorCommandHandle mPrologue, mEpilogue;
		eastl::vector<FArdaInductorCommandHandle> mExecutionOrder;
		eastl::vector<FArdaGraphQueueDependency> mQueueDependencies;
	};

	/** Internal output of ArdaInductor: no authoring, resource allocation, culling or schedule selection. */
	class FArdaInductorCommandProgram final
	{
	public:
		struct FArdaImpl;
		explicit FArdaInductorCommandProgram(FArdaRHIDeviceRef Device);
		~FArdaInductorCommandProgram();
		FArdaInductorTexture* BindTexture(FArdaRHITextureRef Resource,
		    EArdaRHIResourceState EntryState,
		    eastl::string Name);
		FArdaInductorBuffer* BindBuffer(FArdaRHIBufferRef Resource,
		    EArdaRHIResourceState EntryState,
		    eastl::string Name);
		FArdaInductorAccelerationStructure* BindAccelerationStructure(FArdaRHIAccelStructRef Resource,
		    EArdaRHIResourceState EntryState,
		    eastl::string Name);
		FArdaInductorCommandHandle AppendCommand(eastl::string Name,
		    EArdaRHIQueueType Queue,
		    FArdaInductorCommandAccesses Accesses,
		    FArdaInductorRecordFunction Record,
		    bool AtSubmit = false);
		void AddDependency(FArdaInductorCommandHandle Producer, FArdaInductorCommandHandle Consumer);
		const FArdaInductorCommandPlan& Finalize();
		/** Read-only native lowering evidence for diagnostics and CPU verification. */
		const FArdaInductorCommand& GetCommand(FArdaInductorCommandHandle Command) const;

	private:
		friend struct FArdaInductorRuntime;
		friend class FArdaInductorCommandExecutor;
		friend class FArdaInductorPassContext;
		void BeginPassAccess(FArdaInductorCommandHandle Command);
		void EndPassAccess(FArdaInductorCommandHandle Command) noexcept;
		IArdaRHITexture* ResolveTextureForPass(FArdaInductorCommandHandle Command, FArdaInductorTexture* Texture) const;
		IArdaRHIBuffer* ResolveBufferForPass(FArdaInductorCommandHandle Command, FArdaInductorBuffer* Buffer) const;
		IArdaRHIAccelStruct* ResolveAccelStructForPass(FArdaInductorCommandHandle Command,
		    FArdaInductorAccelerationStructure* Structure) const;
		eastl::unique_ptr<FArdaImpl> mImpl;
	};

	/** Stable storage for materialized resources and emitted commands. */
	template <class T, class H>
	class TArdaInductorRecordStore
	{
	public:
		template <class... A>
		H Append(A&&... Args)
		{
			if (mStorage.size() >= UINT32_MAX)
			{
				ARDA_CHECK_MSG("Inductor native program exceeds its index domain.");
			}
			H Handle(static_cast<uint32_t>(mStorage.size()));
			mStorage.push_back(eastl::make_unique<T>(Handle, eastl::forward<A>(Args)...));
			return Handle;
		}

		T* TryGet(H Handle) const
		{
			return Handle && Handle.GetIndex() < mStorage.size() ? mStorage[Handle.GetIndex()].get() : nullptr;
		}

		T& Get(H Handle) const
		{
			auto* R = TryGet(Handle);
			if (!R)
			{
				ARDA_CHECK_MSG("Invalid Inductor native record index.");
			}
			return *R;
		}

		const eastl::vector<eastl::unique_ptr<T>>& GetEntries() const
		{
			return mStorage;
		}

		size_t GetCount() const
		{
			return mStorage.size();
		}

	private:
		eastl::vector<eastl::unique_ptr<T>> mStorage;
	};

	struct FArdaInductorCommandProgram::FArdaImpl final
	{
		explicit FArdaImpl(FArdaRHIDeviceRef Device)
		    : mDevice(eastl::move(Device))
		{
		}

		FArdaRHIDeviceRef mDevice;
		TArdaInductorRecordStore<FArdaInductorCommand, FArdaInductorCommandHandle> mPasses;
		TArdaInductorRecordStore<FArdaInductorTexture, FArdaInductorTextureHandle> mTextures;
		TArdaInductorRecordStore<FArdaInductorBuffer, FArdaInductorBufferHandle> mBuffers;
		TArdaInductorRecordStore<FArdaInductorAccelerationStructure, FArdaInductorAccelerationStructureHandle>
		    mAccelStructs;
		eastl::unordered_map<const void*, FArdaInductorTexture*> mImportedTextures;
		eastl::unordered_map<const void*, FArdaInductorBuffer*> mImportedBuffers;
		eastl::unordered_map<const void*, FArdaInductorAccelerationStructure*> mImportedAccelStructs;
		FArdaInductorCommandPlan mPlan;
		FArdaGraphExecutionResult mExecutionResult;
		/** Native tokens indexed by pass for queue waits and per-frame readback completion. */
		eastl::vector<uint64_t> mPassSubmissions;

		struct FArdaReusableAliasActivation
		{
			FArdaInductorCommandHandle mConsumer;
			EArdaGraphResourceType mType;
			uint32_t mResourceIndex;
		};

		eastl::vector<FArdaReusableAliasActivation> mReusableAliasActivations;
		int32_t mSubmittingQueue = -1;
		std::mutex mPassAccessMutex;
		eastl::unordered_set<uint32_t> mActivePassAccess;
		bool mbCompiled = false, mbExecutionStarted = false, mbExecuted = false, mbFailed = false;
	};
}

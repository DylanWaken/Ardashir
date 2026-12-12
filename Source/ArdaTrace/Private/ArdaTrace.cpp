#include "ArdaTracePch.h"

#include "ArdaTrace.h"
#include "ArdaTraceFormat.h"

#include <cstdio>
#include <cstring>

namespace arda
{
	namespace
	{
		constexpr std::size_t CpuBatchFlushThreshold = 240;

		struct FArdaUTraceFieldDesc
		{
			std::uint16_t mOffset;
			std::uint16_t mSize;
			EArdaUTraceFieldType mType;
			const char* mName;
		};

		struct FArdaThreadBuffer
		{
			std::uint32_t mThreadId = 0;
			std::uint64_t mGeneration = 0;
			std::uint64_t mLastCycle = 0;
			std::uint32_t mScopeDepth = 0;
			eastl::string mName;
			eastl::vector<std::uint8_t> mCpuBatch;
		};

		struct FArdaTraceState
		{
			std::mutex mMutex;
			std::ofstream mStream;
			eastl::atomic<bool> mbActive{false};
			eastl::atomic<std::uint32_t> mSinkCount{0};
			eastl::atomic<std::uint32_t> mChannels{static_cast<std::uint32_t>(EArdaTraceChannel::All)};
			eastl::atomic<std::uint64_t> mGeneration{0};
			eastl::atomic<std::uint32_t> mNextThreadId{static_cast<std::uint32_t>(EArdaUTraceTid::Bias)};
			eastl::unordered_map<eastl::string, std::uint32_t> mNameIds;
			eastl::vector<eastl::string> mNamesById;
			eastl::vector<eastl::shared_ptr<FArdaThreadBuffer>> mThreadBuffers;
			eastl::vector<eastl::shared_ptr<IArdaTraceSink>> mSinks;
			eastl::string mError;
		};

		FArdaTraceState& GetState()
		{
			static FArdaTraceState State;
			return State;
		}

		template <typename T>
		void AppendPod(eastl::vector<std::uint8_t>& Buffer, const T& Value)
		{
			const auto* Bytes = reinterpret_cast<const std::uint8_t*>(&Value);
			Buffer.insert(Buffer.end(), Bytes, Bytes + sizeof(T));
		}

		void AppendBytes(eastl::vector<std::uint8_t>& Buffer, const void* Data, std::size_t Size)
		{
			const auto* Bytes = static_cast<const std::uint8_t*>(Data);
			Buffer.insert(Buffer.end(), Bytes, Bytes + Size);
		}

		void WritePacketLocked(std::ofstream& Stream, std::uint16_t ThreadId, const void* Data, std::size_t Size)
		{
			const auto* Cursor = static_cast<const std::uint8_t*>(Data);
			constexpr std::size_t MaxPayload = 65535u - sizeof(FArdaUTraceTidPacketHeader);
			if (Size == 0)
			{
				const FArdaUTraceTidPacketHeader Header{sizeof(FArdaUTraceTidPacketHeader), ThreadId};
				Stream.write(reinterpret_cast<const char*>(&Header), sizeof(Header));
				return;
			}
			while (Size > 0)
			{
				const std::size_t Chunk = Size < MaxPayload ? Size : MaxPayload;
				const FArdaUTraceTidPacketHeader Header{
				    static_cast<std::uint16_t>(Chunk + sizeof(FArdaUTraceTidPacketHeader)),
				    ThreadId};
				Stream.write(reinterpret_cast<const char*>(&Header), sizeof(Header));
				Stream.write(reinterpret_cast<const char*>(Cursor), static_cast<std::streamsize>(Chunk));
				Cursor += Chunk;
				Size -= Chunk;
			}
		}

		void AppendNewEvent(eastl::vector<std::uint8_t>& Out,
		    EArdaUTraceEventUid Uid,
		    std::uint8_t Flags,
		    const char* Logger,
		    const char* Event,
		    std::initializer_list<FArdaUTraceFieldDesc> Fields)
		{
			const std::size_t LoggerLen = std::strlen(Logger);
			const std::size_t EventLen = std::strlen(Event);
			std::size_t NamesSize = LoggerLen + EventLen;
			for (const auto& Field : Fields)
			{
				NamesSize += std::strlen(Field.mName);
			}
			std::size_t PayloadSize =
			    sizeof(FArdaUTraceNewEventHeader) + Fields.size() * sizeof(FArdaUTraceNewEventField) + NamesSize;
			const std::size_t PaddedSize = (PayloadSize + 1u) & ~std::size_t(1u);

			const FArdaUTraceImportantHeader Envelope{static_cast<std::uint16_t>(EArdaUTraceKnownUid::NewEvent),
			    static_cast<std::uint16_t>(PaddedSize)};
			AppendPod(Out, Envelope);

			const FArdaUTraceNewEventHeader Desc{static_cast<std::uint16_t>(Uid),
			    static_cast<std::uint8_t>(Fields.size()),
			    Flags,
			    static_cast<std::uint8_t>(LoggerLen),
			    static_cast<std::uint8_t>(EventLen)};
			AppendPod(Out, Desc);

			for (const auto& Field : Fields)
			{
				const FArdaUTraceNewEventField WireField{0,
				    0,
				    Field.mOffset,
				    Field.mSize,
				    static_cast<std::uint8_t>(Field.mType),
				    static_cast<std::uint8_t>(std::strlen(Field.mName))};
				AppendPod(Out, WireField);
			}
			AppendBytes(Out, Logger, LoggerLen);
			AppendBytes(Out, Event, EventLen);
			for (const auto& Field : Fields)
			{
				AppendBytes(Out, Field.mName, std::strlen(Field.mName));
			}
			if (PaddedSize > PayloadSize)
			{
				Out.push_back(0);
			}
		}

		void AppendAuxField(eastl::vector<std::uint8_t>& Out,
		    std::uint32_t FieldIndex,
		    const void* Data,
		    std::size_t Size,
		    bool bImportant)
		{
			if (Size == 0)
			{
				return;
			}
			const auto* Cursor = static_cast<const std::uint8_t*>(Data);
			const std::uint32_t AuxUidByte = bImportant
			    ? static_cast<std::uint32_t>(EArdaUTraceKnownUid::AuxData)
			    : (static_cast<std::uint32_t>(EArdaUTraceKnownUid::AuxData) << 1);
			while (Size > 0)
			{
				const std::uint32_t Chunk =
				    static_cast<std::uint32_t>(Size < ArdaUTraceAuxMaxChunk ? Size : ArdaUTraceAuxMaxChunk);
				const std::uint32_t Pack =
				    (Chunk << ArdaUTraceAuxSizeShift) | (FieldIndex << ArdaUTraceAuxFieldShift) | AuxUidByte;
				AppendPod(Out, Pack);
				AppendBytes(Out, Cursor, Chunk);
				Cursor += Chunk;
				Size -= Chunk;
			}
		}

		void WriteImportantEventLocked(std::ofstream& Stream,
		    EArdaUTraceEventUid Uid,
		    const eastl::vector<std::uint8_t>& BodyWithAux)
		{
			eastl::vector<std::uint8_t> Record;
			Record.reserve(sizeof(FArdaUTraceImportantHeader) + BodyWithAux.size() + 1);
			const FArdaUTraceImportantHeader Header{static_cast<std::uint16_t>(Uid),
			    static_cast<std::uint16_t>(BodyWithAux.size() + 1)};
			AppendPod(Record, Header);
			AppendBytes(Record, BodyWithAux.data(), BodyWithAux.size());
			Record.push_back(static_cast<std::uint8_t>(EArdaUTraceKnownUid::AuxDataTerminal));
			WritePacketLocked(Stream,
			    static_cast<std::uint16_t>(EArdaUTraceTid::Importants),
			    Record.data(),
			    Record.size());
		}

		void WriteNormalEventLocked(std::ofstream& Stream,
		    std::uint16_t ThreadId,
		    EArdaUTraceEventUid Uid,
		    const eastl::vector<std::uint8_t>& FixedData,
		    const eastl::vector<std::uint8_t>* AuxData = nullptr)
		{
			eastl::vector<std::uint8_t> Record;
			Record.reserve(1 + FixedData.size() + (AuxData ? AuxData->size() + 1 : 0));
			Record.push_back(static_cast<std::uint8_t>(static_cast<std::uint16_t>(Uid) << 1));
			AppendBytes(Record, FixedData.data(), FixedData.size());
			if (AuxData)
			{
				AppendBytes(Record, AuxData->data(), AuxData->size());
				Record.push_back(
				    static_cast<std::uint8_t>(static_cast<std::uint16_t>(EArdaUTraceKnownUid::AuxDataTerminal) << 1));
			}
			WritePacketLocked(Stream, ThreadId, Record.data(), Record.size());
		}

		void WriteSchemasLocked(std::ofstream& Stream)
		{
			constexpr std::uint8_t NoSync = static_cast<std::uint8_t>(EArdaUTraceEventFlags::NoSync);
			constexpr std::uint8_t NoSyncAux = NoSync | static_cast<std::uint8_t>(EArdaUTraceEventFlags::MaybeHasAux);
			constexpr std::uint8_t ImpNoSyncAux =
			    NoSyncAux | static_cast<std::uint8_t>(EArdaUTraceEventFlags::Important);
			using EArdaFieldType = EArdaUTraceFieldType;

			eastl::vector<std::uint8_t> Defs;
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::NewTrace,
			    NoSync,
			    "$Trace",
			    "NewTrace",
			    {{0, 8, EArdaFieldType::Uint64, "StartCycle"},
			        {8, 8, EArdaFieldType::Uint64, "CycleFrequency"},
			        {16, 2, EArdaFieldType::Uint16, "Endian"},
			        {18, 1, EArdaFieldType::Uint8, "PointerSize"},
			        {19, 8, EArdaFieldType::Float64, "StartDateTime"}});
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::ThreadInfo,
			    ImpNoSyncAux,
			    "$Trace",
			    "ThreadInfo",
			    {{0, 4, EArdaFieldType::Uint32, "ThreadId"},
			        {4, 4, EArdaFieldType::Uint32, "SystemId"},
			        {8, 4, EArdaFieldType::Int32, "SortHint"},
			        {0, 0, EArdaFieldType::AnsiString, "Name"}});
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::CpuEventSpec,
			    ImpNoSyncAux,
			    "CpuProfiler",
			    "EventSpec",
			    {{0, 4, EArdaFieldType::Uint32, "Id"}, {0, 0, EArdaFieldType::AnsiString, "Name"}});
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::CpuEventBatchV3,
			    NoSyncAux,
			    "CpuProfiler",
			    "EventBatchV3",
			    {{0, 0, EArdaFieldType::Uint8Array, "Data"}});
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::CpuEndThread,
			    NoSync,
			    "CpuProfiler",
			    "EndThread",
			    {{0, 8, EArdaFieldType::Uint64, "Cycle"}});
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::CounterSpec,
			    ImpNoSyncAux,
			    "Counters",
			    "Spec",
			    {{0, 2, EArdaFieldType::Uint16, "Id"},
			        {2, 1, EArdaFieldType::Uint8, "Type"},
			        {3, 1, EArdaFieldType::Uint8, "DisplayHint"},
			        {0, 0, EArdaFieldType::AnsiString, "Name"}});
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::CounterSetValueFloat,
			    NoSync,
			    "Counters",
			    "SetValueFloat",
			    {{0, 8, EArdaFieldType::Uint64, "Cycle"},
			        {8, 8, EArdaFieldType::Float64, "Value"},
			        {16, 2, EArdaFieldType::Uint16, "CounterId"}});
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::BookmarkSpec,
			    ImpNoSyncAux,
			    "Misc",
			    "BookmarkSpec",
			    {{0, 8, EArdaFieldType::Pointer, "BookmarkPoint"},
			        {8, 4, EArdaFieldType::Int32, "Line"},
			        {0, 0, EArdaFieldType::WideString, "FormatString"},
			        {0, 0, EArdaFieldType::AnsiString, "FileName"}});
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::Bookmark,
			    NoSyncAux,
			    "Misc",
			    "Bookmark",
			    {{0, 8, EArdaFieldType::Uint64, "Cycle"},
			        {8, 8, EArdaFieldType::Pointer, "BookmarkPoint"},
			        {0, 0, EArdaFieldType::Uint8Array, "FormatArgs"},
			        {16, 4, EArdaFieldType::Uint32, "CallstackId"}});
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::BeginFrame,
			    NoSync,
			    "Misc",
			    "BeginFrame",
			    {{0, 8, EArdaFieldType::Uint64, "Cycle"}, {8, 1, EArdaFieldType::Uint8, "FrameType"}});
			AppendNewEvent(Defs,
			    EArdaUTraceEventUid::EndFrame,
			    NoSync,
			    "Misc",
			    "EndFrame",
			    {{0, 8, EArdaFieldType::Uint64, "Cycle"}, {8, 1, EArdaFieldType::Uint8, "FrameType"}});

			WritePacketLocked(Stream, static_cast<std::uint16_t>(EArdaUTraceTid::Events), Defs.data(), Defs.size());
		}

		void WriteNameSpecsLocked(std::ofstream& Stream, std::uint32_t NameId, const eastl::string& Name)
		{
			// Emit CPU EventSpec, Counter Spec, and BookmarkSpec for this registered label.
			{
				eastl::vector<std::uint8_t> Body;
				AppendPod(Body, NameId);
				AppendAuxField(Body, 1, Name.data(), Name.size(), true);
				WriteImportantEventLocked(Stream, EArdaUTraceEventUid::CpuEventSpec, Body);
			}
			if (NameId <= 0xffffu)
			{
				eastl::vector<std::uint8_t> Body;
				const std::uint16_t CounterId = static_cast<std::uint16_t>(NameId);
				const std::uint8_t FloatType = 1; // TraceCounterType_Float
				const std::uint8_t DisplayNone = 0;
				AppendPod(Body, CounterId);
				AppendPod(Body, FloatType);
				AppendPod(Body, DisplayNone);
				AppendAuxField(Body, 3, Name.data(), Name.size(), true);
				WriteImportantEventLocked(Stream, EArdaUTraceEventUid::CounterSpec, Body);
			}
			{
				eastl::vector<std::uint8_t> Body;
				const std::uint64_t BookmarkPoint = NameId;
				const std::int32_t Line = 0;
				AppendPod(Body, BookmarkPoint);
				AppendPod(Body, Line);
				eastl::vector<std::uint16_t> WideName(Name.size());
				for (std::size_t I = 0; I < Name.size(); ++I)
				{
					WideName[I] = static_cast<unsigned char>(Name[I]);
				}
				AppendAuxField(Body, 2, WideName.data(), WideName.size() * sizeof(std::uint16_t), true);
				WriteImportantEventLocked(Stream, EArdaUTraceEventUid::BookmarkSpec, Body);
			}
		}

		void WriteThreadInfoLocked(std::ofstream& Stream, std::uint32_t ThreadId, const eastl::string& Name)
		{
			eastl::vector<std::uint8_t> Body;
			const std::int32_t SortHint = static_cast<std::int32_t>(ThreadId);
			AppendPod(Body, ThreadId);
			AppendPod(Body, ThreadId);
			AppendPod(Body, SortHint);
			AppendAuxField(Body, 3, Name.data(), Name.size(), true);
			WriteImportantEventLocked(Stream, EArdaUTraceEventUid::ThreadInfo, Body);
		}

		eastl::shared_ptr<FArdaThreadBuffer> GetThreadBuffer()
		{
			thread_local eastl::shared_ptr<FArdaThreadBuffer> ThreadBuffer;
			if (!ThreadBuffer)
			{
				auto& State = GetState();
				ThreadBuffer = eastl::make_shared<FArdaThreadBuffer>();
				ThreadBuffer->mThreadId = State.mNextThreadId.fetch_add(1, eastl::memory_order_relaxed);
				char Name[32];
				std::snprintf(Name, sizeof(Name), "Thread %u", ThreadBuffer->mThreadId);
				ThreadBuffer->mName = Name;
				ThreadBuffer->mCpuBatch.reserve(256);
			}
			return ThreadBuffer;
		}

		bool PrepareThreadBuffer(const eastl::shared_ptr<FArdaThreadBuffer>& Buffer, std::uint64_t Generation)
		{
			if (Buffer->mGeneration == Generation)
			{
				return true;
			}
			Buffer->mCpuBatch.clear();
			Buffer->mLastCycle = 0;
			Buffer->mScopeDepth = 0;
			Buffer->mGeneration = Generation;

			auto& State = GetState();
			std::lock_guard<std::mutex> Lock(State.mMutex);
			if (!State.mbActive.load(eastl::memory_order_relaxed) ||
			    State.mGeneration.load(eastl::memory_order_relaxed) != Generation)
			{
				return false;
			}
			State.mThreadBuffers.push_back(Buffer);
			WriteThreadInfoLocked(State.mStream, Buffer->mThreadId, Buffer->mName);
			return static_cast<bool>(State.mStream);
		}

		void FlushCpuBatchLocked(FArdaTraceState& State, FArdaThreadBuffer& Buffer)
		{
			if (Buffer.mCpuBatch.empty())
			{
				return;
			}
			eastl::vector<std::uint8_t> EmptyFixed;
			eastl::vector<std::uint8_t> Aux;
			AppendAuxField(Aux, 0, Buffer.mCpuBatch.data(), Buffer.mCpuBatch.size(), false);
			WriteNormalEventLocked(State.mStream,
			    static_cast<std::uint16_t>(Buffer.mThreadId),
			    EArdaUTraceEventUid::CpuEventBatchV3,
			    EmptyFixed,
			    &Aux);
			if (!State.mStream)
			{
				State.mError = "Failed while writing UTrace CPU batch.";
				State.mbActive.store(false, eastl::memory_order_release);
			}
			Buffer.mCpuBatch.clear();
		}

		std::uint32_t RegisterName(const char* Name)
		{
			auto& State = GetState();
			const eastl::string Label = Name ? Name : "<unnamed>";
			std::lock_guard<std::mutex> Lock(State.mMutex);
			const auto Found = State.mNameIds.find(Label);
			if (Found != State.mNameIds.end())
			{
				return Found->second;
			}
			const std::uint32_t Id = static_cast<std::uint32_t>(State.mNamesById.size()) + 1u;
			State.mNamesById.push_back(Label);
			State.mNameIds.emplace(Label, Id);
			if (State.mbActive.load(eastl::memory_order_relaxed))
			{
				WriteNameSpecsLocked(State.mStream, Id, Label);
			}
			return Id;
		}

		void SnapshotSinksAndName(FArdaTraceState& State,
		    std::uint32_t NameId,
		    eastl::vector<eastl::shared_ptr<IArdaTraceSink>>& OutSinks,
		    eastl::string* OutName = nullptr)
		{
			std::lock_guard<std::mutex> Lock(State.mMutex);
			OutSinks = State.mSinks;
			if (OutName)
			{
				if (NameId > 0 && NameId <= State.mNamesById.size())
				{
					*OutName = State.mNamesById[NameId - 1u];
				}
				else
				{
					*OutName = "<unnamed>";
				}
			}
		}
	}

	bool RegisterTraceSink(eastl::shared_ptr<IArdaTraceSink> Sink)
	{
		if (!Sink || !Sink->GetSinkId() || Sink->GetSinkId()[0] == '\0')
		{
			return false;
		}
		auto& State = GetState();
		std::lock_guard<std::mutex> Lock(State.mMutex);
		const char* SinkId = Sink->GetSinkId();
		for (auto& Existing : State.mSinks)
		{
			if (Existing && Existing->GetSinkId() && std::strcmp(Existing->GetSinkId(), SinkId) == 0)
			{
				Existing = eastl::move(Sink);
				State.mSinkCount.store(static_cast<std::uint32_t>(State.mSinks.size()), eastl::memory_order_release);
				return true;
			}
		}
		State.mSinks.push_back(eastl::move(Sink));
		State.mSinkCount.store(static_cast<std::uint32_t>(State.mSinks.size()), eastl::memory_order_release);
		return true;
	}

	bool UnregisterTraceSink(const char* SinkId)
	{
		if (!SinkId || SinkId[0] == '\0')
		{
			return false;
		}
		auto& State = GetState();
		std::lock_guard<std::mutex> Lock(State.mMutex);
		for (auto It = State.mSinks.begin(); It != State.mSinks.end(); ++It)
		{
			if (*It && (*It)->GetSinkId() && std::strcmp((*It)->GetSinkId(), SinkId) == 0)
			{
				State.mSinks.erase(It);
				State.mSinkCount.store(static_cast<std::uint32_t>(State.mSinks.size()), eastl::memory_order_release);
				return true;
			}
		}
		return false;
	}

	FArdaTraceName::FArdaTraceName(const char* Name)
	    : mId(RegisterName(Name))
	{
	}

	std::uint32_t FArdaTraceName::GetId() const noexcept
	{
		return mId;
	}

	bool StartTraceCapture(const std::filesystem::path& FilePath, EArdaTraceChannel Channels)
	{
		auto& State = GetState();
		std::lock_guard<std::mutex> Lock(State.mMutex);
		if (State.mbActive.load(eastl::memory_order_relaxed))
		{
			State.mError = "A trace capture is already active.";
			return false;
		}

		State.mStream.close();
		State.mStream.clear();
		State.mStream.open(FilePath, std::ios::binary | std::ios::trunc);
		if (!State.mStream)
		{
			State.mError = "Could not open the UTrace capture file.";
			return false;
		}

		State.mError.clear();
		State.mChannels.store(static_cast<std::uint32_t>(Channels), eastl::memory_order_relaxed);
		const std::uint64_t Generation = State.mGeneration.fetch_add(1, eastl::memory_order_relaxed) + 1u;
		const std::uint64_t OriginNs = GetTraceTimestampNanoseconds();

		FArdaUTraceHandshake Handshake;
		std::memcpy(Handshake.mSessionGuid, &OriginNs, sizeof(OriginNs));
		std::memcpy(Handshake.mTraceGuid, &Generation, sizeof(Generation));
		State.mStream.write(reinterpret_cast<const char*>(&Handshake), sizeof(Handshake));

		WriteSchemasLocked(State.mStream);

		// Emit $Trace::NewTrace first on PseudoImportants before any thread packets.
		eastl::vector<std::uint8_t> NewTrace;
		const std::uint8_t PointerSize = static_cast<std::uint8_t>(sizeof(void*));
		const double StartDateTime = 0.0;
		AppendPod(NewTrace, OriginNs);
		AppendPod(NewTrace, ArdaUTraceCycleFrequency);
		AppendPod(NewTrace, ArdaUTraceEndianMarker);
		AppendPod(NewTrace, PointerSize);
		AppendPod(NewTrace, StartDateTime);
		WriteNormalEventLocked(State.mStream,
		    static_cast<std::uint16_t>(EArdaUTraceTid::PseudoImportants),
		    EArdaUTraceEventUid::NewTrace,
		    NewTrace);

		for (std::uint32_t Index = 0; Index < State.mNamesById.size(); ++Index)
		{
			WriteNameSpecsLocked(State.mStream, Index + 1u, State.mNamesById[Index]);
		}

		if (!State.mStream)
		{
			State.mError = "Could not write the UTrace capture header.";
			State.mStream.close();
			return false;
		}

		State.mbActive.store(true, eastl::memory_order_release);
		return true;
	}

	bool StopTraceCapture()
	{
		auto& State = GetState();
		std::lock_guard<std::mutex> Lock(State.mMutex);
		const bool bWasActive = State.mbActive.exchange(false, eastl::memory_order_acq_rel);
		if (!bWasActive && !State.mStream.is_open())
		{
			if (State.mError.empty())
			{
				State.mError = "No trace capture is active.";
			}
			return false;
		}

		const std::uint64_t Generation = State.mGeneration.load(eastl::memory_order_relaxed);
		const std::uint64_t EndCycle = GetTraceTimestampNanoseconds();
		for (const auto& Buffer : State.mThreadBuffers)
		{
			if (Buffer->mGeneration != Generation)
			{
				continue;
			}
			FlushCpuBatchLocked(State, *Buffer);
			eastl::vector<std::uint8_t> EndFixed;
			AppendPod(EndFixed, EndCycle);
			WriteNormalEventLocked(State.mStream,
			    static_cast<std::uint16_t>(Buffer->mThreadId),
			    EArdaUTraceEventUid::CpuEndThread,
			    EndFixed);
		}
		State.mThreadBuffers.clear();

		WritePacketLocked(State.mStream, static_cast<std::uint16_t>(EArdaUTraceTid::Sync), nullptr, 0);
		State.mStream.flush();
		const bool bSucceeded = static_cast<bool>(State.mStream);
		State.mStream.close();
		if (!bSucceeded && State.mError.empty())
		{
			State.mError = "Failed while finalizing the UTrace capture.";
		}
		return bSucceeded;
	}

	bool IsTraceCaptureActive() noexcept
	{
		return GetState().mbActive.load(eastl::memory_order_acquire);
	}

	bool IsTraceActive() noexcept
	{
		const auto& State = GetState();
		return State.mbActive.load(eastl::memory_order_acquire) ||
		    State.mSinkCount.load(eastl::memory_order_acquire) != 0u;
	}

	void SetTraceChannels(EArdaTraceChannel Channels) noexcept
	{
		GetState().mChannels.store(static_cast<std::uint32_t>(Channels), eastl::memory_order_relaxed);
	}

	EArdaTraceChannel GetTraceChannels() noexcept
	{
		return static_cast<EArdaTraceChannel>(GetState().mChannels.load(eastl::memory_order_relaxed));
	}

	eastl::string GetTraceError()
	{
		auto& State = GetState();
		std::lock_guard<std::mutex> Lock(State.mMutex);
		return State.mError;
	}

	void SetCurrentTraceThreadName(const char* ThreadName)
	{
		const auto Buffer = GetThreadBuffer();
		Buffer->mName = ThreadName ? ThreadName : "<unnamed thread>";

		auto& State = GetState();
		if (State.mbActive.load(eastl::memory_order_acquire))
		{
			const std::uint64_t Generation = State.mGeneration.load(eastl::memory_order_acquire);
			if (PrepareThreadBuffer(Buffer, Generation))
			{
				std::lock_guard<std::mutex> Lock(State.mMutex);
				if (State.mbActive.load(eastl::memory_order_relaxed))
				{
					WriteThreadInfoLocked(State.mStream, Buffer->mThreadId, Buffer->mName);
				}
			}
		}
		if (State.mSinkCount.load(eastl::memory_order_acquire) != 0u)
		{
			eastl::vector<eastl::shared_ptr<IArdaTraceSink>> Sinks;
			SnapshotSinksAndName(State, 0, Sinks);
			for (const auto& Sink : Sinks)
			{
				if (Sink)
				{
					Sink->OnThreadName(Buffer->mThreadId, Buffer->mName.c_str());
				}
			}
		}
	}

	void BeginTraceScope(std::uint32_t NameId) noexcept
	try
	{
		auto& State = GetState();
		const bool bCapture = State.mbActive.load(eastl::memory_order_acquire);
		const bool bHasSinks = State.mSinkCount.load(eastl::memory_order_acquire) != 0u;
		if ((!bCapture && !bHasSinks) || (GetTraceChannels() & EArdaTraceChannel::Cpu) == EArdaTraceChannel::None)
		{
			return;
		}
		const auto Buffer = GetThreadBuffer();
		const std::uint64_t Cycle = GetTraceTimestampNanoseconds();
		if (bCapture)
		{
			const std::uint64_t Generation = State.mGeneration.load(eastl::memory_order_acquire);
			if (PrepareThreadBuffer(Buffer, Generation))
			{
				const std::uint64_t Delta = Cycle >= Buffer->mLastCycle ? (Cycle - Buffer->mLastCycle) : 0;
				Buffer->mLastCycle = Cycle;
				++Buffer->mScopeDepth;

				EncodeUTrace7Bit((Delta << 2) | 1ull, Buffer->mCpuBatch);
				EncodeUTrace7Bit(static_cast<std::uint64_t>(NameId) << 1, Buffer->mCpuBatch);
				if (Buffer->mCpuBatch.size() >= CpuBatchFlushThreshold)
				{
					std::lock_guard<std::mutex> Lock(State.mMutex);
					if (State.mbActive.load(eastl::memory_order_relaxed) &&
					    State.mGeneration.load(eastl::memory_order_relaxed) == Buffer->mGeneration)
					{
						FlushCpuBatchLocked(State, *Buffer);
					}
				}
			}
		}
		if (bHasSinks)
		{
			eastl::vector<eastl::shared_ptr<IArdaTraceSink>> Sinks;
			eastl::string Name;
			SnapshotSinksAndName(State, NameId, Sinks, &Name);
			for (const auto& Sink : Sinks)
			{
				if (Sink)
				{
					Sink->OnBeginScope(Buffer->mThreadId, NameId, Name.c_str(), Cycle);
				}
			}
		}
	}
	catch (...)
	{
	}

	void EndTraceScope() noexcept
	try
	{
		auto& State = GetState();
		const bool bCapture = State.mbActive.load(eastl::memory_order_acquire);
		const bool bHasSinks = State.mSinkCount.load(eastl::memory_order_acquire) != 0u;
		if (!bCapture && !bHasSinks)
		{
			return;
		}
		const auto Buffer = GetThreadBuffer();
		const std::uint64_t Cycle = GetTraceTimestampNanoseconds();
		if (bCapture)
		{
			const std::uint64_t Generation = State.mGeneration.load(eastl::memory_order_acquire);
			if (Buffer->mGeneration == Generation)
			{
				const std::uint64_t Delta = Cycle >= Buffer->mLastCycle ? (Cycle - Buffer->mLastCycle) : 0;
				Buffer->mLastCycle = Cycle;
				if (Buffer->mScopeDepth > 0)
				{
					--Buffer->mScopeDepth;
				}
				EncodeUTrace7Bit(Delta << 2, Buffer->mCpuBatch);
				if (Buffer->mScopeDepth == 0 || Buffer->mCpuBatch.size() >= CpuBatchFlushThreshold)
				{
					std::lock_guard<std::mutex> Lock(State.mMutex);
					if (State.mbActive.load(eastl::memory_order_relaxed) &&
					    State.mGeneration.load(eastl::memory_order_relaxed) == Buffer->mGeneration)
					{
						FlushCpuBatchLocked(State, *Buffer);
					}
				}
			}
		}
		if (bHasSinks)
		{
			eastl::vector<eastl::shared_ptr<IArdaTraceSink>> Sinks;
			SnapshotSinksAndName(State, 0, Sinks);
			for (const auto& Sink : Sinks)
			{
				if (Sink)
				{
					Sink->OnEndScope(Buffer->mThreadId, Cycle);
				}
			}
		}
	}
	catch (...)
	{
	}

	void RecordTraceCounter(const FArdaTraceName& Name, double Value) noexcept
	try
	{
		auto& State = GetState();
		const bool bCapture = State.mbActive.load(eastl::memory_order_acquire);
		const bool bHasSinks = State.mSinkCount.load(eastl::memory_order_acquire) != 0u;
		if ((!bCapture && !bHasSinks) || (GetTraceChannels() & EArdaTraceChannel::Counters) == EArdaTraceChannel::None)
		{
			return;
		}
		const auto Buffer = GetThreadBuffer();
		const std::uint64_t Cycle = GetTraceTimestampNanoseconds();
		if (bCapture)
		{
			const std::uint64_t Generation = State.mGeneration.load(eastl::memory_order_acquire);
			if (PrepareThreadBuffer(Buffer, Generation))
			{
				eastl::vector<std::uint8_t> Fixed;
				const std::uint16_t CounterId = static_cast<std::uint16_t>(Name.GetId());
				AppendPod(Fixed, Cycle);
				AppendPod(Fixed, Value);
				AppendPod(Fixed, CounterId);
				std::lock_guard<std::mutex> Lock(State.mMutex);
				if (State.mbActive.load(eastl::memory_order_relaxed) &&
				    State.mGeneration.load(eastl::memory_order_relaxed) == Generation)
				{
					WriteNormalEventLocked(State.mStream,
					    static_cast<std::uint16_t>(Buffer->mThreadId),
					    EArdaUTraceEventUid::CounterSetValueFloat,
					    Fixed);
				}
			}
		}
		if (bHasSinks)
		{
			eastl::vector<eastl::shared_ptr<IArdaTraceSink>> Sinks;
			eastl::string Label;
			SnapshotSinksAndName(State, Name.GetId(), Sinks, &Label);
			for (const auto& Sink : Sinks)
			{
				if (Sink)
				{
					Sink->OnCounter(Buffer->mThreadId, Name.GetId(), Label.c_str(), Value, Cycle);
				}
			}
		}
	}
	catch (...)
	{
	}

	void RecordTraceMarker(const FArdaTraceName& Name) noexcept
	try
	{
		auto& State = GetState();
		const bool bCapture = State.mbActive.load(eastl::memory_order_acquire);
		const bool bHasSinks = State.mSinkCount.load(eastl::memory_order_acquire) != 0u;
		if ((!bCapture && !bHasSinks) || (GetTraceChannels() & EArdaTraceChannel::Bookmarks) == EArdaTraceChannel::None)
		{
			return;
		}
		const auto Buffer = GetThreadBuffer();
		const std::uint64_t Cycle = GetTraceTimestampNanoseconds();
		if (bCapture)
		{
			const std::uint64_t Generation = State.mGeneration.load(eastl::memory_order_acquire);
			if (PrepareThreadBuffer(Buffer, Generation))
			{
				eastl::vector<std::uint8_t> Fixed;
				const std::uint64_t Point = Name.GetId();
				const std::uint32_t CallstackId = 0;
				AppendPod(Fixed, Cycle);
				AppendPod(Fixed, Point);
				AppendPod(Fixed, CallstackId);
				const eastl::vector<std::uint8_t> EmptyAux;
				std::lock_guard<std::mutex> Lock(State.mMutex);
				if (State.mbActive.load(eastl::memory_order_relaxed) &&
				    State.mGeneration.load(eastl::memory_order_relaxed) == Generation)
				{
					WriteNormalEventLocked(State.mStream,
					    static_cast<std::uint16_t>(Buffer->mThreadId),
					    EArdaUTraceEventUid::Bookmark,
					    Fixed,
					    &EmptyAux);
				}
			}
		}
		if (bHasSinks)
		{
			eastl::vector<eastl::shared_ptr<IArdaTraceSink>> Sinks;
			eastl::string Label;
			SnapshotSinksAndName(State, Name.GetId(), Sinks, &Label);
			for (const auto& Sink : Sinks)
			{
				if (Sink)
				{
					Sink->OnMarker(Buffer->mThreadId, Name.GetId(), Label.c_str(), Cycle);
				}
			}
		}
	}
	catch (...)
	{
	}

	void RecordTraceFrameBegin(EArdaTraceFrameType FrameType) noexcept
	try
	{
		auto& State = GetState();
		const bool bCapture = State.mbActive.load(eastl::memory_order_acquire);
		const bool bHasSinks = State.mSinkCount.load(eastl::memory_order_acquire) != 0u;
		if ((!bCapture && !bHasSinks) || (GetTraceChannels() & EArdaTraceChannel::Frame) == EArdaTraceChannel::None)
		{
			return;
		}
		const auto Buffer = GetThreadBuffer();
		const std::uint64_t Cycle = GetTraceTimestampNanoseconds();
		if (bCapture)
		{
			const std::uint64_t Generation = State.mGeneration.load(eastl::memory_order_acquire);
			if (PrepareThreadBuffer(Buffer, Generation))
			{
				eastl::vector<std::uint8_t> Fixed;
				const std::uint8_t RawType = static_cast<std::uint8_t>(FrameType);
				AppendPod(Fixed, Cycle);
				AppendPod(Fixed, RawType);
				std::lock_guard<std::mutex> Lock(State.mMutex);
				if (State.mbActive.load(eastl::memory_order_relaxed) &&
				    State.mGeneration.load(eastl::memory_order_relaxed) == Generation)
				{
					WriteNormalEventLocked(State.mStream,
					    static_cast<std::uint16_t>(Buffer->mThreadId),
					    EArdaUTraceEventUid::BeginFrame,
					    Fixed);
				}
			}
		}
		if (bHasSinks)
		{
			eastl::vector<eastl::shared_ptr<IArdaTraceSink>> Sinks;
			SnapshotSinksAndName(State, 0, Sinks);
			for (const auto& Sink : Sinks)
			{
				if (Sink)
				{
					Sink->OnFrameBegin(Buffer->mThreadId, FrameType, Cycle);
				}
			}
		}
	}
	catch (...)
	{
	}

	void RecordTraceFrameEnd(EArdaTraceFrameType FrameType) noexcept
	try
	{
		auto& State = GetState();
		const bool bCapture = State.mbActive.load(eastl::memory_order_acquire);
		const bool bHasSinks = State.mSinkCount.load(eastl::memory_order_acquire) != 0u;
		if ((!bCapture && !bHasSinks) || (GetTraceChannels() & EArdaTraceChannel::Frame) == EArdaTraceChannel::None)
		{
			return;
		}
		const auto Buffer = GetThreadBuffer();
		const std::uint64_t Cycle = GetTraceTimestampNanoseconds();
		if (bCapture)
		{
			const std::uint64_t Generation = State.mGeneration.load(eastl::memory_order_acquire);
			if (PrepareThreadBuffer(Buffer, Generation))
			{
				eastl::vector<std::uint8_t> Fixed;
				const std::uint8_t RawType = static_cast<std::uint8_t>(FrameType);
				AppendPod(Fixed, Cycle);
				AppendPod(Fixed, RawType);
				std::lock_guard<std::mutex> Lock(State.mMutex);
				if (State.mbActive.load(eastl::memory_order_relaxed) &&
				    State.mGeneration.load(eastl::memory_order_relaxed) == Generation)
				{
					WriteNormalEventLocked(State.mStream,
					    static_cast<std::uint16_t>(Buffer->mThreadId),
					    EArdaUTraceEventUid::EndFrame,
					    Fixed);
				}
			}
		}
		if (bHasSinks)
		{
			eastl::vector<eastl::shared_ptr<IArdaTraceSink>> Sinks;
			SnapshotSinksAndName(State, 0, Sinks);
			for (const auto& Sink : Sinks)
			{
				if (Sink)
				{
					Sink->OnFrameEnd(Buffer->mThreadId, FrameType, Cycle);
				}
			}
		}
	}
	catch (...)
	{
	}

	std::uint64_t GetTraceTimestampNanoseconds() noexcept
	{
		const auto Timestamp = std::chrono::steady_clock::now().time_since_epoch();
		return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Timestamp).count());
	}
}

#include "ArdaTracePch.h"

#include "ArdaTraceFormat.h"
#include "ArdaTraceReader.h"

#include <cstring>

namespace arda
{
	namespace
	{
		template <typename T>
		bool ReadPod(const std::uint8_t*& Cursor, const std::uint8_t* End, T& OutValue)
		{
			if (static_cast<std::size_t>(End - Cursor) < sizeof(T))
			{
				return false;
			}
			std::memcpy(&OutValue, Cursor, sizeof(T));
			Cursor += sizeof(T);
			return true;
		}

		bool ReadAuxFields(const std::uint8_t*& Cursor,
		    const std::uint8_t* End,
		    bool bImportant,
		    eastl::unordered_map<std::uint32_t, eastl::vector<std::uint8_t>>& OutFields)
		{
			const std::uint8_t AuxUid = bImportant
			    ? static_cast<std::uint8_t>(EArdaUTraceKnownUid::AuxData)
			    : static_cast<std::uint8_t>(static_cast<std::uint8_t>(EArdaUTraceKnownUid::AuxData) << 1);
			const std::uint8_t TermUid = bImportant
			    ? static_cast<std::uint8_t>(EArdaUTraceKnownUid::AuxDataTerminal)
			    : static_cast<std::uint8_t>(static_cast<std::uint8_t>(EArdaUTraceKnownUid::AuxDataTerminal) << 1);
			while (Cursor < End)
			{
				if (*Cursor == TermUid)
				{
					++Cursor;
					return true;
				}
				if (*Cursor != AuxUid)
				{
					return false;
				}
				std::uint32_t Pack = 0;
				if (!ReadPod(Cursor, End, Pack))
				{
					return false;
				}
				const std::uint32_t FieldIndex = (Pack >> ArdaUTraceAuxFieldShift) & 0x1fu;
				const std::uint32_t Size = Pack >> ArdaUTraceAuxSizeShift;
				if (static_cast<std::size_t>(End - Cursor) < Size)
				{
					return false;
				}
				auto& Dest = OutFields[FieldIndex];
				Dest.insert(Dest.end(), Cursor, Cursor + Size);
				Cursor += Size;
			}
			return false;
		}

		struct FArdaDecodedScopeFrame
		{
			std::uint64_t mScopeId = 0;
			std::uint64_t mParentScopeId = 0;
			std::uint32_t mNameId = 0;
			std::uint64_t mStartNs = 0;
		};

		struct FArdaThreadDecodeState
		{
			std::uint64_t mLastCycle = 0;
			eastl::vector<FArdaDecodedScopeFrame> mStack;
		};
	}

	bool ReadTraceCapture(const std::filesystem::path& FilePath, FArdaTraceSession& OutSession, eastl::string& OutError)
	{
		OutSession = {};
		OutError.clear();

		std::ifstream Stream(FilePath, std::ios::binary | std::ios::ate);
		if (!Stream)
		{
			OutError = "Could not open UTrace capture file.";
			return false;
		}
		const std::streamoff FileSize = Stream.tellg();
		if (FileSize < static_cast<std::streamoff>(sizeof(FArdaUTraceHandshake)))
		{
			OutError = "Truncated UTrace capture header.";
			return false;
		}
		Stream.seekg(0, std::ios::beg);
		eastl::vector<std::uint8_t> Bytes(static_cast<std::size_t>(FileSize));
		if (!Stream.read(reinterpret_cast<char*>(Bytes.data()), FileSize))
		{
			OutError = "Could not read UTrace capture file.";
			return false;
		}

		const std::uint8_t* Cursor = Bytes.data();
		const std::uint8_t* End = Bytes.data() + Bytes.size();

		std::uint32_t Magic = 0;
		std::uint16_t MetadataSize = 0;
		if (!ReadPod(Cursor, End, Magic) || Magic != ArdaUTraceMagic || !ReadPod(Cursor, End, MetadataSize) ||
		    static_cast<std::size_t>(End - Cursor) < static_cast<std::size_t>(MetadataSize) + 2u)
		{
			OutError = "Invalid UTrace handshake header.";
			return false;
		}
		Cursor += MetadataSize;

		FArdaTraceSession Session;
		if (!ReadPod(Cursor, End, Session.mTransportVersion) || !ReadPod(Cursor, End, Session.mProtocolVersion) ||
		    Session.mTransportVersion != ArdaUTraceTransportVersion ||
		    Session.mProtocolVersion != ArdaUTraceProtocolVersion)
		{
			OutError = "Unsupported UTrace transport or protocol version.";
			return false;
		}

		eastl::unordered_map<std::uint16_t, eastl::vector<std::uint8_t>> Streams;
		bool bSawSync = false;
		while (Cursor < End)
		{
			FArdaUTraceTidPacketHeader Packet;
			if (!ReadPod(Cursor, End, Packet) || Packet.mPacketSize < sizeof(Packet) ||
			    (Packet.mThreadId & 0x8000u) != 0)
			{
				OutError = "Corrupt UTrace packet header.";
				return false;
			}
			const std::size_t PayloadSize = Packet.mPacketSize - sizeof(Packet);
			if (static_cast<std::size_t>(End - Cursor) < PayloadSize)
			{
				OutError = "Truncated UTrace packet payload.";
				return false;
			}
			if (Packet.mThreadId == static_cast<std::uint16_t>(EArdaUTraceTid::Sync))
			{
				bSawSync = true;
			}
			else
			{
				auto& Buf = Streams[Packet.mThreadId];
				Buf.insert(Buf.end(), Cursor, Cursor + PayloadSize);
			}
			Cursor += PayloadSize;
		}
		if (!bSawSync)
		{
			OutError = "UTrace capture ended without a sync packet.";
			return false;
		}

		// Parse Events (0) to validate schemas.
		if (const auto It = Streams.find(static_cast<std::uint16_t>(EArdaUTraceTid::Events)); It != Streams.end())
		{
			const std::uint8_t* P = It->second.data();
			const std::uint8_t* E = P + It->second.size();
			while (P < E)
			{
				FArdaUTraceImportantHeader Env;
				if (!ReadPod(P, E, Env) || Env.mUid != static_cast<std::uint16_t>(EArdaUTraceKnownUid::NewEvent) ||
				    static_cast<std::size_t>(E - P) < Env.mSize)
				{
					OutError = "Corrupt UTrace NewEvent record.";
					return false;
				}
				P += Env.mSize;
			}
		}

		// Parse Importants (1): ThreadInfo, EventSpec, CounterSpec, BookmarkSpec.
		if (const auto It = Streams.find(static_cast<std::uint16_t>(EArdaUTraceTid::Importants)); It != Streams.end())
		{
			const std::uint8_t* P = It->second.data();
			const std::uint8_t* E = P + It->second.size();
			while (P < E)
			{
				FArdaUTraceImportantHeader Env;
				if (!ReadPod(P, E, Env) || static_cast<std::size_t>(E - P) < Env.mSize)
				{
					OutError = "Corrupt UTrace Important event.";
					return false;
				}
				const std::uint8_t* Rec = P;
				const std::uint8_t* RecEnd = P + Env.mSize;
				P = RecEnd;
				eastl::unordered_map<std::uint32_t, eastl::vector<std::uint8_t>> Aux;
				switch (static_cast<EArdaUTraceEventUid>(Env.mUid))
				{
				case EArdaUTraceEventUid::ThreadInfo:
				{
					std::uint32_t ThreadId = 0, SystemId = 0;
					std::int32_t SortHint = 0;
					if (!ReadPod(Rec, RecEnd, ThreadId) || !ReadPod(Rec, RecEnd, SystemId) ||
					    !ReadPod(Rec, RecEnd, SortHint) || !ReadAuxFields(Rec, RecEnd, true, Aux))
					{
						OutError = "Corrupt UTrace ThreadInfo event.";
						return false;
					}
					const auto& RawName = Aux[3];
					Session.mThreads[ThreadId] =
					    eastl::string(reinterpret_cast<const char*>(RawName.data()), RawName.size());
					break;
				}
				case EArdaUTraceEventUid::CpuEventSpec:
				{
					std::uint32_t Id = 0;
					if (!ReadPod(Rec, RecEnd, Id) || !ReadAuxFields(Rec, RecEnd, true, Aux))
					{
						OutError = "Corrupt UTrace EventSpec event.";
						return false;
					}
					const auto& RawName = Aux[1];
					Session.mNames[Id] = eastl::string(reinterpret_cast<const char*>(RawName.data()), RawName.size());
					break;
				}
				case EArdaUTraceEventUid::CounterSpec:
				case EArdaUTraceEventUid::BookmarkSpec:
					break;
				default:
					break;
				}
			}
		}

		// Parse PseudoImportants (NewTrace).
		if (const auto It = Streams.find(static_cast<std::uint16_t>(EArdaUTraceTid::PseudoImportants));
		    It != Streams.end())
		{
			const std::uint8_t* P = It->second.data();
			const std::uint8_t* E = P + It->second.size();
			while (P < E)
			{
				const std::uint8_t RawUid = (*P++) >> 1;
				if (static_cast<EArdaUTraceEventUid>(RawUid) == EArdaUTraceEventUid::NewTrace)
				{
					std::uint16_t Endian = 0;
					std::uint8_t PtrSize = 0;
					double StartDateTime = 0.0;
					if (!ReadPod(P, E, Session.mOriginNanoseconds) || !ReadPod(P, E, Session.mCycleFrequency) ||
					    !ReadPod(P, E, Endian) || Endian != ArdaUTraceEndianMarker || !ReadPod(P, E, PtrSize) ||
					    !ReadPod(P, E, StartDateTime))
					{
						OutError = "Corrupt UTrace NewTrace event.";
						return false;
					}
				}
			}
		}

		// Parse per-thread event streams.
		std::uint64_t NextScopeId = 1;
		eastl::unordered_map<std::uint8_t, std::uint64_t> OpenFrames;
		for (const auto& [ThreadId, Data] : Streams)
		{
			if (ThreadId < static_cast<std::uint16_t>(EArdaUTraceTid::Bias) ||
			    ThreadId >= static_cast<std::uint16_t>(EArdaUTraceTid::End))
			{
				continue;
			}
			FArdaThreadDecodeState ThreadState;
			const std::uint8_t* P = Data.data();
			const std::uint8_t* E = P + Data.size();
			while (P < E)
			{
				const std::uint8_t RawUid = (*P++) >> 1;
				switch (static_cast<EArdaUTraceEventUid>(RawUid))
				{
				case EArdaUTraceEventUid::CpuEventBatchV3:
				{
					eastl::unordered_map<std::uint32_t, eastl::vector<std::uint8_t>> Aux;
					if (!ReadAuxFields(P, E, false, Aux))
					{
						OutError = "Corrupt UTrace CpuEventBatchV3 payload.";
						return false;
					}
					const auto& Batch = Aux[0];
					const std::uint8_t* B = Batch.data();
					const std::uint8_t* BEnd = B + Batch.size();
					while (B < BEnd)
					{
						std::uint64_t CycleAndType = 0;
						if (!DecodeUTrace7Bit(B, BEnd, CycleAndType))
						{
							OutError = "Corrupt UTrace 7-bit CPU timestamp.";
							return false;
						}
						ThreadState.mLastCycle += (CycleAndType >> 2);
						const std::uint64_t EventKind = CycleAndType & 3ull;
						if (EventKind == 1ull)
						{
							std::uint64_t EncodedSpec = 0;
							if (!DecodeUTrace7Bit(B, BEnd, EncodedSpec))
							{
								OutError = "Corrupt UTrace 7-bit CPU spec ID.";
								return false;
							}
							const std::uint64_t ParentId =
							    ThreadState.mStack.empty() ? 0u : ThreadState.mStack.back().mScopeId;
							ThreadState.mStack.push_back({NextScopeId++,
							    ParentId,
							    static_cast<std::uint32_t>(EncodedSpec >> 1),
							    ThreadState.mLastCycle});
						}
						else if (EventKind == 0ull)
						{
							if (ThreadState.mStack.empty())
							{
								OutError = "Unmatched CPU scope end in UTrace stream.";
								return false;
							}
							const auto Frame = ThreadState.mStack.back();
							ThreadState.mStack.pop_back();
							Session.mScopes.push_back({Frame.mScopeId,
							    Frame.mParentScopeId,
							    ThreadId,
							    Frame.mNameId,
							    Frame.mStartNs,
							    ThreadState.mLastCycle});
						}
					}
					break;
				}
				case EArdaUTraceEventUid::CpuEndThread:
				{
					std::uint64_t EndCycle = 0;
					if (!ReadPod(P, E, EndCycle))
					{
						OutError = "Corrupt UTrace EndThread event.";
						return false;
					}
					break;
				}
				case EArdaUTraceEventUid::CounterSetValueFloat:
				{
					std::uint64_t Cycle = 0;
					double Value = 0.0;
					std::uint16_t CounterId = 0;
					if (!ReadPod(P, E, Cycle) || !ReadPod(P, E, Value) || !ReadPod(P, E, CounterId))
					{
						OutError = "Corrupt UTrace CounterSetValueFloat event.";
						return false;
					}
					Session.mCounters.push_back({ThreadId, CounterId, Cycle, Value});
					break;
				}
				case EArdaUTraceEventUid::Bookmark:
				{
					std::uint64_t Cycle = 0, Point = 0;
					std::uint32_t CallstackId = 0;
					eastl::unordered_map<std::uint32_t, eastl::vector<std::uint8_t>> Aux;
					if (!ReadPod(P, E, Cycle) || !ReadPod(P, E, Point) || !ReadPod(P, E, CallstackId) ||
					    !ReadAuxFields(P, E, false, Aux))
					{
						OutError = "Corrupt UTrace Bookmark event.";
						return false;
					}
					Session.mMarkers.push_back({ThreadId, static_cast<std::uint32_t>(Point), Cycle});
					break;
				}
				case EArdaUTraceEventUid::BeginFrame:
				{
					std::uint64_t Cycle = 0;
					std::uint8_t FrameType = 0;
					if (!ReadPod(P, E, Cycle) || !ReadPod(P, E, FrameType))
					{
						OutError = "Corrupt UTrace BeginFrame event.";
						return false;
					}
					OpenFrames[FrameType] = Cycle;
					break;
				}
				case EArdaUTraceEventUid::EndFrame:
				{
					std::uint64_t Cycle = 0;
					std::uint8_t FrameType = 0;
					if (!ReadPod(P, E, Cycle) || !ReadPod(P, E, FrameType))
					{
						OutError = "Corrupt UTrace EndFrame event.";
						return false;
					}
					const auto OpenIt = OpenFrames.find(FrameType);
					if (OpenIt != OpenFrames.end())
					{
						Session.mFrames.push_back({static_cast<EArdaTraceFrameType>(FrameType), OpenIt->second, Cycle});
						OpenFrames.erase(OpenIt);
					}
					break;
				}
				default:
					OutError = "Unknown UTrace event UID.";
					return false;
				}
			}
		}

		OutSession = eastl::move(Session);
		return true;
	}
}

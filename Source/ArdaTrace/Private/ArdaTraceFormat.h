#pragma once

#include <cstdint>

namespace arda
{
	// Unreal Insights UTrace wire constants (Transport 4 = TidPacketSync, Protocol 7).
	inline constexpr std::uint32_t ArdaUTraceMagic = 0x54524332u; // "2CRT" little-endian
	inline constexpr std::uint8_t ArdaUTraceTransportVersion = 4; // ETransport::TidPacketSync
	inline constexpr std::uint8_t ArdaUTraceProtocolVersion = 7;  // Protocol7
	inline constexpr std::uint16_t ArdaUTraceEndianMarker = 0x524du;
	inline constexpr std::uint64_t ArdaUTraceCycleFrequency = 1000000000ull; // nanoseconds

	enum class EArdaUTraceTid : std::uint16_t
	{
		Events = 0,
		Importants = 1,
		Bias = 2,
		End = 0x3ff0,
		PseudoImportants = 0x3ffe,
		Sync = 0x3fff
	};

	enum class EArdaUTraceKnownUid : std::uint16_t
	{
		NewEvent = 0,
		AuxData = 1,
		AuxDataTerminal = 3,
		User = 16
	};

	enum class EArdaUTraceEventUid : std::uint16_t
	{
		NewTrace = 16,
		ThreadInfo = 17,
		CpuEventSpec = 18,
		CpuEventBatchV3 = 19,
		CpuEndThread = 20,
		CounterSpec = 21,
		CounterSetValueFloat = 22,
		BookmarkSpec = 23,
		Bookmark = 24,
		BeginFrame = 25,
		EndFrame = 26
	};

	enum class EArdaUTraceEventFlags : std::uint8_t
	{
		None = 0,
		Important = 1u << 0,
		MaybeHasAux = 1u << 1,
		NoSync = 1u << 2
	};

	enum class EArdaUTraceFieldType : std::uint8_t
	{
		Int32 = 0022,      // Pod | Integer | Signed | 32
		Uint8 = 0000,      // Pod | Integer | 8
		Uint16 = 0001,     // Pod | Integer | 16
		Uint32 = 0002,     // Pod | Integer | 32
		Uint64 = 0003,     // Pod | Integer | 64
		Pointer = 0003,    // Pod | Integer | 64
		Float64 = 0103,    // Pod | Float   | 64
		AnsiString = 0210, // String | Integer | Array | 8
		WideString = 0211, // String | Integer | Array | 16
		Uint8Array = 0200  // Array | Integer | 8
	};

	inline constexpr std::uint32_t ArdaUTraceAuxFieldShift = 8u;
	inline constexpr std::uint32_t ArdaUTraceAuxSizeShift = 13u;
	inline constexpr std::uint32_t ArdaUTraceAuxMaxChunk = (1u << 19) - 1u;

#pragma pack(push, 1)

	struct FArdaUTraceHandshake
	{
		std::uint32_t mMagic = ArdaUTraceMagic;
		std::uint16_t mMetadataSize = 40;
		std::uint16_t mControlPortHeader = static_cast<std::uint16_t>(2u | (0u << 8));
		std::uint16_t mControlPort = 0;
		std::uint16_t mSessionGuidHeader = static_cast<std::uint16_t>(16u | (1u << 8));
		std::uint8_t mSessionGuid[16]{};
		std::uint16_t mTraceGuidHeader = static_cast<std::uint16_t>(16u | (2u << 8));
		std::uint8_t mTraceGuid[16]{};
		std::uint8_t mTransportVersion = ArdaUTraceTransportVersion;
		std::uint8_t mProtocolVersion = ArdaUTraceProtocolVersion;
	};

	struct FArdaUTraceTidPacketHeader
	{
		std::uint16_t mPacketSize = 0;
		std::uint16_t mThreadId = 0;
	};

	struct FArdaUTraceImportantHeader
	{
		std::uint16_t mUid = 0;
		std::uint16_t mSize = 0;
	};

	struct FArdaUTraceNewEventField
	{
		std::uint8_t mFieldFamily = 0; // Regular
		std::uint8_t mUnused = 0;
		std::uint16_t mOffset = 0;
		std::uint16_t mSize = 0;
		std::uint8_t mTypeInfo = 0;
		std::uint8_t mNameSize = 0;
	};

	struct FArdaUTraceNewEventHeader
	{
		std::uint16_t mEventUid = 0;
		std::uint8_t mFieldCount = 0;
		std::uint8_t mFlags = 0;
		std::uint8_t mLoggerNameSize = 0;
		std::uint8_t mEventNameSize = 0;
	};

#pragma pack(pop)

	static_assert(sizeof(FArdaUTraceHandshake) == 48);
	static_assert(sizeof(FArdaUTraceTidPacketHeader) == 4);
	static_assert(sizeof(FArdaUTraceImportantHeader) == 4);
	static_assert(sizeof(FArdaUTraceNewEventField) == 8);
	static_assert(sizeof(FArdaUTraceNewEventHeader) == 6);

	inline void EncodeUTrace7Bit(std::uint64_t Value, eastl::vector<std::uint8_t>& OutBuffer)
	{
		do
		{
			std::uint8_t Byte = static_cast<std::uint8_t>(Value & 0x7full);
			Value >>= 7;
			if (Value != 0)
			{
				Byte |= 0x80u;
			}
			OutBuffer.push_back(Byte);
		} while (Value != 0);
	}

	inline bool DecodeUTrace7Bit(const std::uint8_t*& Cursor, const std::uint8_t* End, std::uint64_t& OutValue)
	{
		std::uint64_t Value = 0;
		unsigned Shift = 0;
		while (Cursor < End)
		{
			const std::uint8_t Byte = *Cursor++;
			Value |= static_cast<std::uint64_t>(Byte & 0x7fu) << Shift;
			if ((Byte & 0x80u) == 0)
			{
				OutValue = Value;
				return true;
			}
			Shift += 7;
			if (Shift >= 64)
			{
				return false;
			}
		}
		return false;
	}
}

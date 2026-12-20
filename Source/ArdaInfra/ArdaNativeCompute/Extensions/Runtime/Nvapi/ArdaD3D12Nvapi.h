/** @file ArdaD3D12Nvapi.h
 * Standalone dynamic loader for NVIDIA NVAPI D3D12 shader extension entry points.
 * Public driver ABI from NVIDIA/nvapi (MIT license in ThirdParty/NVAPI/LICENSE).
 * Zero dependency on ArdaBackend or EASTL.
 */
#pragma once

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d12.h>
#include <windows.h>

#include <climits>
#include <cstdint>
#include <cstdio>

namespace arda
{
	inline constexpr char ArdaNvapiShaderExtensionId[] = "nvapi.d3d12.shader-extension.v1";
	inline constexpr uint32_t ArdaNvapiNvidiaVendorId = 0x10deu;

	/** Dynamically loads nvapi64.dll and exposes D3D12 shader extension opcode check & PSO creation. */
	class FArdaD3D12Nvapi final
	{
	public:
		static const FArdaD3D12Nvapi& Get()
		{
			static const FArdaD3D12Nvapi Api;
			return Api;
		}

		[[nodiscard]] bool IsAvailable() const noexcept
		{
			return mbReady;
		}

		[[nodiscard]] int CheckOpcodes(ID3D12Device* Device,
		    const uint32_t* Args,
		    uint32_t ArgCount,
		    char* OutError,
		    size_t OutErrorCapacity) const noexcept
		{
			if (!mbReady || !Device)
			{
				WriteError(OutError, OutErrorCapacity, "The D3D12 driver does not expose NVAPI shader extensions.");
				return 2; // Unsupported
			}
			if (!Args || ArgCount < 3 || Args[0] == UINT_MAX ||
			    Args[1] >= D3D12_DRIVER_RESERVED_REGISTER_SPACE_VALUES_START)
			{
				WriteError(OutError,
				    OutErrorCapacity,
				    "NVAPI requires a valid extension UAV register, register space, and at least one opcode.");
				return 1; // InvalidArgument
			}
			for (uint32_t Index = 2; Index < ArgCount; ++Index)
			{
				bool bSupported = false;
				if (mCheckOpcode(Device, Args[Index], &bSupported) != 0 || !bSupported)
				{
					WriteError(OutError,
					    OutErrorCapacity,
					    "The selected D3D12 device does not support a required NVAPI shader opcode.");
					return 2; // Unsupported
				}
			}
			return 0; // Ok
		}

		[[nodiscard]] int CreateComputePipeline(ID3D12Device* Device,
		    const uint32_t* Args,
		    uint32_t ArgCount,
		    const D3D12_COMPUTE_PIPELINE_STATE_DESC* Desc,
		    ID3D12PipelineState** OutPipeline,
		    char* OutError,
		    size_t OutErrorCapacity) const noexcept
		{
			if (!mbReady || !Device || !Desc || !OutPipeline || !Args || ArgCount < 2)
			{
				WriteError(OutError, OutErrorCapacity, "Invalid NVAPI compute pipeline creation arguments.");
				return 1;
			}
			const FArdaNvapiShaderSlot Slot{{static_cast<uint32_t>(sizeof(FArdaNvapiPsoExtension)) | (1u << 16), 5u},
			    static_cast<uint32_t>(sizeof(FArdaNvapiShaderSlot)) | (1u << 16),
			    Args[0],
			    Args[1]};
			const FArdaNvapiPsoExtension* Extensions[] = {&Slot.mBase};
			const int Status = mCreatePipeline(Device, Desc, 1u, Extensions, OutPipeline);
			if (Status != 0 || !*OutPipeline)
			{
				if (OutError && OutErrorCapacity)
				{
					std::snprintf(OutError,
					    OutErrorCapacity,
					    "NvAPI_D3D12_CreateComputePipelineState failed (NVAPI status %d).",
					    Status);
				}
				return 4; // BackendFailure
			}
			return 0; // Ok
		}

	private:
		struct FArdaNvapiPsoExtension
		{
			uint32_t mVersion;
			uint32_t mType;
		};

		struct FArdaNvapiShaderSlot
		{
			FArdaNvapiPsoExtension mBase;
			uint32_t mVersion;
			uint32_t mUavSlot;
			uint32_t mSpace;
		};

		static_assert(sizeof(FArdaNvapiShaderSlot) == 20, "NVAPI shader extension slot struct size must be 20 bytes.");

		using FArdaNvapiInitialize = int(__cdecl*)();
		using FArdaNvapiCheckOpcode = int(__cdecl*)(ID3D12Device*, uint32_t, bool*);
		using FArdaNvapiCreatePipeline = int(__cdecl*)(ID3D12Device*,
		    const D3D12_COMPUTE_PIPELINE_STATE_DESC*,
		    uint32_t,
		    const FArdaNvapiPsoExtension**,
		    ID3D12PipelineState**);

		static void WriteError(char* OutError, size_t Capacity, const char* Message) noexcept
		{
			if (OutError && Capacity)
			{
				std::snprintf(OutError, Capacity, "%s", Message ? Message : "");
			}
		}

		FArdaD3D12Nvapi()
		{
			mLibrary = LoadLibraryExW(
			    sizeof(void*) == 8 ? L"nvapi64.dll" : L"nvapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
			if (!mLibrary)
			{
				return;
			}
			using FArdaNvapiQuery = void*(__cdecl*)(uint32_t);
			const auto Query = reinterpret_cast<FArdaNvapiQuery>(GetProcAddress(mLibrary, "nvapi_QueryInterface"));
			if (!Query)
			{
				return;
			}
			const auto Initialize = reinterpret_cast<FArdaNvapiInitialize>(Query(0x0150e828u));
			mUnload = reinterpret_cast<FArdaNvapiInitialize>(Query(0xd22bdd7eu));
			mCheckOpcode = reinterpret_cast<FArdaNvapiCheckOpcode>(Query(0x3dfacec8u));
			mCreatePipeline = reinterpret_cast<FArdaNvapiCreatePipeline>(Query(0x2762deacu));
			mbReady = Initialize && mUnload && mCheckOpcode && mCreatePipeline && Initialize() == 0;
		}

		~FArdaD3D12Nvapi()
		{
			if (mLibrary && (!mbReady || mUnload() == 0))
			{
				FreeLibrary(mLibrary);
			}
		}

		HMODULE mLibrary = nullptr;
		FArdaNvapiInitialize mUnload = nullptr;
		FArdaNvapiCheckOpcode mCheckOpcode = nullptr;
		FArdaNvapiCreatePipeline mCreatePipeline = nullptr;
		bool mbReady = false;
	};
}
#endif

/** @file ArdaTestRhiHelpers.h
 * Concise RHI command submission, buffer/texture readback, and shader artifact helpers for GPU tests.
 */
#pragma once

#include "ArdaBackend.h"
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace arda::test_helpers
{
	/** RAII unique temporary directory under system temp; cleaned up automatically on scope exit. */
	class FArdaTempTestDir final
	{
	public:
		explicit FArdaTempTestDir(const char* Prefix)
		{
			static std::atomic<uint64_t> Counter{0};
			const auto Stamp = std::chrono::steady_clock::now().time_since_epoch().count();
			mPath = std::filesystem::temp_directory_path() /
			    (std::string(Prefix) + "-" + std::to_string(Stamp) + "-" + std::to_string(++Counter));
			std::error_code Ec;
			std::filesystem::remove_all(mPath, Ec);
		}

		~FArdaTempTestDir()
		{
			std::error_code Ec;
			std::filesystem::remove_all(mPath, Ec);
		}

		FArdaTempTestDir(const FArdaTempTestDir&) = delete;
		FArdaTempTestDir& operator=(const FArdaTempTestDir&) = delete;

		std::filesystem::path mPath;
	};

	[[nodiscard]] inline FArdaRHIBufferDesc MakeBufferDesc(uint64_t ByteSize,
	    EArdaRHIBufferUsage Usage,
	    uint32_t Stride = 0,
	    const char* Name = "")
	{
		FArdaRHIBufferDesc Desc;
		Desc.mByteSize = ByteSize;
		Desc.mStructureStride = Stride;
		Desc.mUsage = Usage;
		Desc.mDebugName = Name;
		return Desc;
	}

	[[nodiscard]] inline FArdaRHITextureDesc MakeTextureDesc(uint32_t Width,
	    uint32_t Height,
	    EArdaRHIFormat Format,
	    EArdaRHITextureUsage Usage,
	    const char* Name = "",
	    uint32_t MipLevels = 1)
	{
		FArdaRHITextureDesc Desc;
		Desc.mWidth = Width;
		Desc.mHeight = Height;
		Desc.mMipLevels = MipLevels;
		Desc.mFormat = Format;
		Desc.mUsage = Usage;
		Desc.mDebugName = Name;
		return Desc;
	}

	[[nodiscard]] inline TArdaRHIResult<FArdaRHIBindingLayoutRef> MakeSingleBindingLayout(IArdaRHIDevice& Device,
	    EArdaRHIShaderStage Visibility,
	    EArdaRHIBindingType Type,
	    uint32_t Slot = 0,
	    uint32_t Space = 0)
	{
		FArdaRHIBindingLayoutDesc Desc;
		Desc.mVisibility = Visibility;
		Desc.mRegisterSpace = Space;
		Desc.mItems.push_back({Slot, 1, Type});
		return Device.CreateBindingLayout(Desc);
	}

	[[nodiscard]] inline TArdaRHIResult<FArdaRHIBindingSetRef> MakeSingleBindingSet(IArdaRHIDevice& Device,
	    const FArdaRHIBindingLayoutRef& Layout,
	    EArdaRHIBindingType Type,
	    IArdaRHIResource* Resource,
	    uint32_t Slot = 0)
	{
		FArdaRHIBindingSetDesc Desc;
		Desc.mLayout = Layout;
		Desc.mItems.push_back({Slot, 0, Type, FArdaRHIResourceRef(Resource), {}});
		return Device.CreateBindingSet(Desc);
	}

	[[nodiscard]] inline TArdaRHIResult<FArdaRHIComputePipelineRef> MakeComputePipeline(IArdaRHIDevice& Device,
	    const FArdaRHIShaderRef& Shader,
	    eastl::vector<FArdaRHIBindingLayoutRef> Layouts = {})
	{
		FArdaRHIComputePipelineDesc Desc;
		Desc.mComputeShader = Shader;
		Desc.mBindingLayouts = eastl::move(Layouts);
		return Device.CreateComputePipeline(Desc);
	}

	/** Records commands with Fn(IArdaRHICommandList&), closes, executes, and waits for completion. */
	template <typename TFn>
	inline FArdaRHIStatus SubmitAndWait(IArdaRHIDevice& Device,
	    TFn&& RecordFn,
	    EArdaRHIQueueType Queue = EArdaRHIQueueType::Graphics)
	{
		auto ListRes = Device.CreateCommandList(Queue, false);
		if (!ListRes)
		{
			return ListRes.mStatus;
		}
		auto& Cmd = *ListRes.mValue;
		if (const auto Status = Cmd.Open(); !Status)
		{
			return Status;
		}
		if constexpr (std::is_same_v<decltype(RecordFn(Cmd)), FArdaRHIStatus>)
		{
			if (const auto Status = RecordFn(Cmd); !Status)
			{
				return Status;
			}
		}
		else
		{
			RecordFn(Cmd);
		}
		if (const auto Status = Cmd.Close(); !Status)
		{
			return Status;
		}
		const auto Sub = Device.ExecuteCommandList(ListRes.mValue);
		if (!Sub)
		{
			return Sub.mStatus;
		}
		return Device.WaitForSubmission(Sub.mValue);
	}

	/** Copies a GPU buffer range to host memory and returns N elements of T. */
	template <typename T>
	inline TArdaRHIResult<std::vector<T>> ReadbackBuffer(IArdaRHIDevice& Device,
	    IArdaRHIBuffer& Source,
	    size_t Count,
	    uint64_t SourceOffset = 0,
	    EArdaRHIQueueType Queue = EArdaRHIQueueType::Graphics)
	{
		const size_t ByteSize = Count * sizeof(T);
		eastl::vector<uint8_t> Bytes;
		const auto Status = SubmitAndWait(
		    Device,
		    [&](IArdaRHICommandList& Cmd)
		    {
			    return Cmd.CopyBufferDeviceToHost(Source, Bytes, SourceOffset, ByteSize);
		    },
		    Queue);
		if (!Status)
		{
			return {{}, Status};
		}
		if (Bytes.size() < ByteSize)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Short buffer readback.")};
		}
		std::vector<T> Out(Count);
		if (ByteSize > 0)
		{
			std::memcpy(Out.data(), Bytes.data(), ByteSize);
		}
		return {std::move(Out), {}};
	}

	/** Loads a compiled shader binary from ShaderDir/<Artifact><BackendExt> and creates a shader. */
	inline TArdaRHIResult<FArdaRHIShaderRef> LoadShaderArtifact(IArdaRHIDevice& Device,
	    const char* ShaderDir,
	    const char* BackendName,
	    const char* Artifact,
	    const char* EntryPoint,
	    EArdaRHIShaderStage Stage,
	    const FArdaShaderParameterMetadata* Metadata = nullptr)
	{
		const std::string Path = std::string(ShaderDir) + "/" + Artifact + GetShaderArtifactExtension(BackendName);
		std::ifstream Stream(Path, std::ios::binary | std::ios::ate);
		if (!Stream)
		{
			return {{}, FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "Shader artifact missing.")};
		}
		const auto Size = Stream.tellg();
		std::vector<uint8_t> Bytecode(static_cast<size_t>(Size));
		Stream.seekg(0);
		Stream.read(reinterpret_cast<char*>(Bytecode.data()), static_cast<std::streamsize>(Bytecode.size()));
		FArdaRHIShaderDesc Desc;
		Desc.mStage = Stage;
		Desc.mBytecode = Bytecode.data();
		Desc.mBytecodeSize = Bytecode.size();
		Desc.mEntryPoint = EntryPoint;
		Desc.mDebugName = Artifact;
		Desc.mParameterMetadata = Metadata;
		return Device.CreateShader(Desc);
	}
}

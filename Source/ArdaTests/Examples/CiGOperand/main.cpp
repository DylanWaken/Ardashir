#include "ArdaBackend.h"
#include "Graph/DefaultNodes/ArdaGraphOperations.h"
#include "Graph/Node/ArdaDependencyGraph.h"
#include "Graph/Node/ArdaRuntimeNodeDefinition.h"
#include "NativeCompute/ArdaNativeCompute.h"
#include "RHI/Scheduling/ArdaRHICommandList.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace
{
	using namespace arda;

	constexpr char OperandId[] = "Example.CiG.Fill";
	constexpr uint32_t WordCount = 8;
	constexpr uint32_t ByteCount = WordCount * sizeof(uint32_t);

	// The Runtime Extension patches the device pointer; the caller supplies only mBase.
	struct alignas(8) FArdaFillParameters
	{
		uint64_t mOutput = 0;
		uint32_t mBase = 0;
		uint32_t mPadding = 0;
	};

	void Check(const FArdaRHIStatus& Status)
	{
		if (!Status)
		{
			throw std::runtime_error(Status.mMessage.c_str());
		}
	}

	template <typename T>
	T Require(TArdaRHIResult<T> Result)
	{
		Check(Result.mStatus);
		return eastl::move(Result.mValue);
	}

	FArdaRHIBufferDesc OutputDescription()
	{
		FArdaRHIBufferDesc Desc;
		Desc.mByteSize = ByteCount;
		Desc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::ShaderResource;
		return Desc;
	}

	void LoadAndRegisterFill(const std::filesystem::path& KernelExtensionPath)
	{
		auto& Compute = GetArdaNativeCompute();

		// Dynamically load the external Kernel Extension DLL.
		// Built-in Runtime Extensions (ArdaCudaRuntimeExtension) are auto-discovered from
		// <exe_dir>/ComputeExtensions/Runtimes/.
		const auto Loaded = Require(Compute.LoadKernel(KernelExtensionPath));
		std::printf("Loaded dynamic Kernel Extension: %s\n", Loaded.c_str());

		// Register the Single-Source-of-Truth Operand directly from the loaded kernel,
		// binding required Runtime Extension IDs ("cuda-in-graphics", "cuda") and kernel ID.
		Check(Compute.RegisterOperandFromKernel(OperandId,
		    {ArdaComputeRuntimeCudaInGraphicsId, ArdaComputeRuntimeCudaId}));

		// Discover the operand by functionality tag.
		const auto Discovered = Compute.FindOperandsByFunctionality("example-cig-fill");
		if (Discovered.empty() || Discovered.front()->mId != OperandId)
		{
			throw std::runtime_error(
			    "Expected Example.CiG.Fill operand to advertise functionality tag example-cig-fill.");
		}

		// Publish a graph node definition referencing the registered operand.
		const auto Kernel = Compute.Kernels().FindKernel(OperandId);
		auto Node = FArdaRuntimeNodeDesc::FromKernel(OperandId, *Kernel);
		Node.mOperandId = OperandId;
		Node.mRequiredKernelId.clear();
		Node.mRequiredRuntimeIds.clear();
		Check(FArdaRuntimeNodeDefinition::Register(Node));
	}

	eastl::vector<uint8_t> FillDirect(const FArdaRHIDeviceRef& Device, uint32_t Base)
	{
		auto Output = Require(Device->CreateBuffer(OutputDescription()));
		const auto Invocation = FArdaComputeInvocation::Create()
		                            .BindBuffer(Output, {0, ByteCount})
		                            .SetParameters(FArdaFillParameters{0, Base, 0})
		                            .SetBlock(WordCount);

		auto Commands = Require(Device->CreateCommandList(EArdaRHIQueueType::Graphics));
		eastl::vector<uint8_t> Bytes;
		Check(Commands->Open());
		Check(Commands->SetBufferState(*Output, EArdaRHIResourceState::UnorderedAccess));
		Commands->CommitBarriers();
		Check(GetArdaNativeCompute().Record(OperandId, *Commands, Invocation, EArdaComputePreference::NativeOnly));
		Check(Commands->CopyBufferDeviceToHost(*Output, Bytes));
		Check(Commands->Close());
		Check(Device->ExecuteCommandList(Commands).mStatus);
		Check(Device->WaitForIdle());
		return Bytes;
	}

	eastl::vector<uint8_t> FillGraph(const FArdaRHIDeviceRef& Device, uint32_t Base)
	{
		FArdaDependencyGraph Graph(Device);
		eastl::shared_ptr<eastl::vector<uint8_t>> Bytes;
		{
			FArdaGraphEdit Edit(Graph);
			const auto Output = AllocateBuffer(Edit, OutputDescription(), "Output");
			auto Args = FArdaRuntimeNodeParameters::Create()
			                .AddBuffer(Output, {0, ByteCount})
			                .AddScalar(Base)
			                .SetBlock(WordCount);
			(void)FArdaRuntimeNodeDefinition::Invoke(Edit, OperandId, eastl::move(Args), "Fill");
			Bytes = Readback(Edit, Output);
			Check(Edit.Commit());
		}
		Check(Graph.Compile());
		Check(Graph.Execute().mStatus);
		return eastl::move(*Bytes);
	}

	void Verify(const char* Path, const eastl::vector<uint8_t>& Bytes, uint32_t Base)
	{
		if (Bytes.size() != ByteCount)
		{
			throw std::runtime_error("Fill returned an unexpected readback size.");
		}
		std::printf("%s", Path);
		for (uint32_t Index = 0; Index < WordCount; ++Index)
		{
			uint32_t Word;
			std::memcpy(&Word, Bytes.data() + Index * sizeof(Word), sizeof(Word));
			if (Word != Base + Index)
			{
				throw std::runtime_error("Fill returned an unexpected word.");
			}
			std::printf(" %u", Word);
		}
		std::puts("");
	}
}

int main(int argc, char** argv)
{
	using namespace arda;
	FArdaBackendConfiguration Config;
	if (argc > 1)
	{
		Config.mBackendName = argv[1];
	}
	const std::filesystem::path KernelExtensionPath =
	    argc > 2 ? std::filesystem::path(argv[2]) : std::filesystem::path(ARDA_CIG_KERNEL_EXTENSION_PATH);
	Config.mNativeInteropMode = EArdaNativeInteropMode::InlineGraphics;
	Config.mbEnableValidation = false;
	if (!ConfigureBackend(Config) || !InitializeBackend())
	{
		std::fprintf(stderr, "%s\n", GetBackendError().c_str());
		return 1;
	}
	try
	{
		LoadAndRegisterFill(KernelExtensionPath);
		const auto Device = GetDevice();
		Verify("Direct", FillDirect(Device, 40), 40);
		Verify("Graph ", FillGraph(Device, 100), 100);
	}
	catch (const std::exception& Error)
	{
		std::fprintf(stderr, "%s\n", Error.what());
		ShutdownBackend();
		return 1;
	}
	ShutdownBackend();
	return 0;
}

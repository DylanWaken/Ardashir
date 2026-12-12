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

	// The provider patches the device address. The caller supplies only Base.
	struct alignas(8) FArdaFillParameters
	{
		uint64_t mOutput;
		uint32_t mBase;
		uint32_t mPadding;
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

	void LoadAndRegisterFill(const std::filesystem::path& PluginPath)
	{
		auto Loaded = Require(GetArdaNativeComputeRegistry().LoadPlugin(PluginPath));
		std::printf("Loaded external native compute plugin: %s\n", Loaded.c_str());

		// Discover the admitted operand by functionality tag to verify plugin metadata.
		const auto Discovered = GetArdaNativeComputeRegistry().FindOperandsByFunctionality("example-cig-fill");
		if (Discovered.empty() || Discovered.front()->mId != OperandId)
		{
			throw std::runtime_error(
			    "Expected external plugin to register Example.CiG.Fill with tag example-cig-fill.");
		}

		// Publish a graph node definition that saves and discovers the operand by ID.
		FArdaRuntimeNodeDesc Node;
		Node.mName = OperandId;
		Node.mOperandId = OperandId;
		Node.mExpectedSignature = "fill-u32-v1";
		Node.mLayout = {sizeof(FArdaFillParameters),
		    alignof(FArdaFillParameters),
		    {{offsetof(FArdaFillParameters, mOutput),
		         sizeof(uint64_t),
		         alignof(uint64_t),
		         EArdaNativeArgumentKind::Buffer},
		        {offsetof(FArdaFillParameters, mBase),
		            sizeof(uint32_t),
		            alignof(uint32_t),
		            EArdaNativeArgumentKind::Value}}};
		Node.mArguments = {{"Output", EArdaComputeAccess::Write}, {"Base", EArdaComputeAccess::Read}};
		Check(FArdaRuntimeNodeDefinition::Register(Node));
	}

	eastl::vector<uint8_t> FillDirect(const FArdaRHIDeviceRef& Device, uint32_t Base)
	{
		auto Output = Require(Device->CreateBuffer(OutputDescription()));
		FArdaNativeInvocation Call;
		Call.mResources = {{Output, {0, ByteCount}}};
		Call.mLaunch.mBlockSize[0] = WordCount;
		const FArdaFillParameters Parameters{0, Base, 0};
		Call.mParameters.resize(sizeof(Parameters));
		std::memcpy(Call.mParameters.data(), &Parameters, sizeof(Parameters));

		const FArdaNativeComputeContext Context{Device,
		    EArdaRHIQueueType::Graphics,
		    EArdaNativeComputePreference::NativeOnly};
		auto Plan = Require(GetArdaNativeComputeRegistry().Prepare(OperandId, Context, Call));
		auto Commands = Require(Device->CreateCommandList(Context.mQueue));
		eastl::vector<uint8_t> Bytes;
		Check(Commands->Open());
		Check(Commands->SetBufferState(*Output, EArdaRHIResourceState::UnorderedAccess));
		Commands->CommitBarriers();
		Check(Plan.Record(*Commands));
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
			FArdaRuntimeNodeParameters Args;
			Args.mBlock[0] = WordCount;
			Args.mArguments.resize(2);
			Args.mArguments[0].mBuffer = Output;
			Args.mArguments[0].mRange = {0, ByteCount};
			Args.mArguments[1].mValue.resize(sizeof(Base));
			std::memcpy(Args.mArguments[1].mValue.data(), &Base, sizeof(Base));
			(void)FArdaRuntimeNodeDefinition::Invoke(Edit, OperandId, eastl::move(Args), "Fill");
			Bytes = Readback(Edit, Output); // Its dependency keeps Fill live.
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
	const std::filesystem::path PluginPath =
	    argc > 2 ? std::filesystem::path(argv[2]) : std::filesystem::path(ARDA_CIG_PLUGIN_PATH);
	Config.mNativeInteropMode = EArdaNativeInteropMode::InlineGraphics;
	Config.mbEnableValidation = false;
	if (!ConfigureBackend(Config) || !InitializeBackend())
	{
		std::fprintf(stderr, "%s\n", GetBackendError().c_str());
		return 1;
	}
	try
	{
		LoadAndRegisterFill(PluginPath);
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

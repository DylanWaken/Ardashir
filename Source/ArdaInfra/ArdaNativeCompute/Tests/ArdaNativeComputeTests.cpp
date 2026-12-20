#include "NativeCompute/ArdaNativeCompute.h"
#include "ArdaTestBackend.h"

#include <EASTL/algorithm.h>
#include <gtest/gtest.h>

#include <cstring>

namespace arda
{
	namespace
	{
		class FArdaMockPreparedKernel final : public IArdaComputePreparedKernel
		{
		public:
			FArdaMockPreparedKernel(eastl::string RuntimeId, eastl::string Format)
			    : mRuntimeId(eastl::move(RuntimeId))
			    , mFormat(eastl::move(Format))
			{
			}

			const char* GetRuntimeId() const noexcept override
			{
				return mRuntimeId.c_str();
			}

			const char* GetFormat() const noexcept override
			{
				return mFormat.c_str();
			}

		private:
			eastl::string mRuntimeId;
			eastl::string mFormat;
		};

		class FArdaMockRuntime final : public IArdaComputeRuntimeExtension
		{
		public:
			FArdaComputeRuntimeDesc mDesc{"mock-runtime",
			    "Mock Runtime",
			    "In-process mock runtime for unit testing.",
			    {"*"},
			    {"mock-bin"},
			    {{"linear", EArdaRHIResourceType::Buffer}}};
			mutable unsigned mProbeCount = 0;
			mutable eastl::vector<size_t> mBatchSizes;
			FArdaComputeRuntimeSupport mSupport;
			FArdaRHIStatus mProbeStatus;
			eastl::function<void()> mOnRecord;
			FArdaRHIStatus mPrepareStatus;
			FArdaRHIStatus mRecordStatus;
			bool mbDirectBufferHandoff = false;

			const FArdaComputeRuntimeDesc& GetDesc() const noexcept override
			{
				return mDesc;
			}

			TArdaRHIResult<FArdaComputeRuntimeSupport> ProbeDevice(const IArdaRHIDevice&) const override
			{
				++mProbeCount;
				return {mSupport, mProbeStatus};
			}

			TArdaRHIResult<FArdaComputeResourceHandoff> QueryHandoff(const FArdaComputeContext&,
			    const FArdaComputeResourceSlot& Slot,
			    const FArdaComputeResourceView& View) const override
			{
				if (Slot.mType == EArdaRHIResourceType::Count && View.mNativeResource)
				{
					return {{EArdaComputeHandoff::Direct, EArdaRHIResourceState::Common}, {}};
				}
				if (mbDirectBufferHandoff && Slot.mType == EArdaRHIResourceType::Buffer)
				{
					return {{EArdaComputeHandoff::Direct, EArdaRHIResourceState::UnorderedAccess}, {}};
				}
				return {{EArdaComputeHandoff::ConversionRequired, EArdaRHIResourceState::UnorderedAccess}, {}};
			}

			TArdaRHIResult<eastl::shared_ptr<const IArdaComputePreparedKernel>> LoadKernel(
			    const FArdaComputeKernelBinary& Binary,
			    const FArdaComputeKernelLayout&) const override
			{
				if (eastl::find(mDesc.mKernelFormats.begin(), mDesc.mKernelFormats.end(), Binary.mFormat) ==
				    mDesc.mKernelFormats.end())
				{
					return {{}, FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Unsupported mock binary format.")};
				}
				return {eastl::make_shared<FArdaMockPreparedKernel>(mDesc.mRuntimeId, Binary.mFormat), {}};
			}

			FArdaRHIStatus CheckSupport(const FArdaComputeContext&,
			    const FArdaComputeOperand&,
			    const IArdaComputePreparedKernel&,
			    const eastl::shared_ptr<IArdaComputeRuntimeDeviceContext>&) const override
			{
				return {};
			}

			TArdaRHIResult<FArdaComputeWorkRef> Prepare(const FArdaComputeContext&,
			    const FArdaComputeOperand&,
			    const IArdaComputePreparedKernel&,
			    const FArdaComputeInvocation&,
			    const FArdaComputeLaunch&,
			    const eastl::shared_ptr<IArdaComputeRuntimeDeviceContext>&) const override
			{
				if (!mPrepareStatus)
				{
					return {{}, mPrepareStatus};
				}
				return {MakeArdaComputeWork(
				            [Status = mRecordStatus, OnRecord = mOnRecord](IArdaRHICommandList&)
				            {
					            if (OnRecord)
					            {
						            OnRecord();
					            }
					            return Status;
				            }),
				    {}};
			}

			FArdaRHIStatus RecordBatch(IArdaRHICommandList& Commands,
			    const eastl::vector<FArdaComputeWorkRef>& Work) const override
			{
				mBatchSizes.push_back(Work.size());
				for (const auto& Item : Work)
				{
					if (const auto Status = Item->Record(Commands); !Status)
					{
						return Status;
					}
				}
				return {};
			}
		};

		FArdaComputeShaderFallback MakeNoopFallback(EArdaComputeRoute Route = EArdaComputeRoute::ComputeShader)
		{
			FArdaComputeShaderFallback Fallback;
			Fallback.mRoute = Route;
			Fallback.mFallbackId = Route == EArdaComputeRoute::GraphicsShader ? "noop.graphics" : "noop.compute";
			Fallback.mPrepare = [](const FArdaComputeContext&,
			                        const FArdaComputeInvocation&) -> TArdaRHIResult<FArdaComputeWorkRef>
			{
				return {MakeArdaComputeWork(
				            [](IArdaRHICommandList&)
				            {
					            return FArdaRHIStatus{};
				            }),
				    {}};
			};
			return Fallback;
		}

		FArdaComputeKernelDesc MakeMockKernel(eastl::string KernelId = "mock.kernel.fill",
		    eastl::vector<eastl::string> SupportedRuntimes = {"mock-runtime"})
		{
			FArdaComputeKernelDesc Kernel;
			Kernel.mKernelId = eastl::move(KernelId);
			Kernel.mDisplayName = "Mock Kernel";
			Kernel.mSignature = "mock-v1";
			Kernel.mFunctionalities = {"mock-fill", "test-op"};
			Kernel.mSupportedRuntimeIds = eastl::move(SupportedRuntimes);
			Kernel.mBinaries = {{"baseline", "*", "mock-bin", "Baseline", 80u, false, {}, {'B', 'A', 'S', 'E'}},
			    {"fast", "*", "mock-bin", "Fast", 89u, false, {}, {'F', 'A', 'S', 'T'}}};
			return Kernel;
		}
	}

	TEST(ArdaNativeComputeRegistries, SeparatedRegistriesAbiChecksAndSingleSourceOfTruthOperand)
	{
		// Runtime Extension Registry: categories, collisions, and C-ABI rejection.
		{
			FArdaComputeRuntimeRegistry Runtimes;
			auto Runtime = eastl::make_shared<FArdaMockRuntime>();
			Runtime->mDesc.mResourceCategories.push_back(Runtime->mDesc.mResourceCategories.front());
			EXPECT_FALSE(Runtimes.RegisterRuntime(Runtime));
			Runtime->mDesc.mResourceCategories.pop_back();
			ASSERT_TRUE(Runtimes.RegisterRuntime(Runtime));
			EXPECT_FALSE(Runtimes.RegisterRuntime(eastl::make_shared<FArdaMockRuntime>()));
			EXPECT_EQ(Runtimes.FindRuntime("mock-runtime"), Runtime);

			auto Category = Runtimes.FindResourceCategory("mock-runtime", "linear");
			ASSERT_TRUE(Category);
			EXPECT_EQ(Category.mValue.mType, EArdaRHIResourceType::Buffer);
			EXPECT_FALSE(Runtimes.FindResourceCategory("absent", "linear"));

			// Rejects bad ABI runtime descriptors and nonexistent libraries.
			EXPECT_FALSE(Runtimes.RegisterRuntimeExtension(nullptr));
			FArdaComputeRuntimeExtensionDescriptorV1 BadVersion;
			BadVersion.mAbiVersion = ArdaComputeRuntimeExtensionAbiVersion + 99u;
			EXPECT_FALSE(Runtimes.RegisterRuntimeExtension(&BadVersion));
			FArdaComputeRuntimeExtensionDescriptorV1 BadSize;
			BadSize.mStructSize = 1u;
			EXPECT_FALSE(Runtimes.RegisterRuntimeExtension(&BadSize));
			EXPECT_FALSE(Runtimes.LoadRuntimeExtension("nonexistent_arda_runtime_ext.dll"));
		}

		// Kernel Extension Registry: ABI rejection, registration, discovery, and unload.
		{
			FArdaComputeKernelRegistry Kernels;
			EXPECT_FALSE(Kernels.RegisterKernelExtension(nullptr));
			FArdaComputeKernelExtensionDescriptorV1 BadVersion;
			BadVersion.mAbiVersion = ArdaComputeKernelExtensionAbiVersion + 99u;
			EXPECT_FALSE(Kernels.RegisterKernelExtension(&BadVersion));
			FArdaComputeKernelExtensionDescriptorV1 BadSize;
			BadSize.mStructSize = 1u;
			EXPECT_FALSE(Kernels.RegisterKernelExtension(&BadSize));
			EXPECT_FALSE(Kernels.LoadKernelExtension("nonexistent_arda_kernel_ext.dll"));

			auto Kernel = MakeMockKernel("mock.kernel.a");
			ASSERT_TRUE(Kernels.RegisterKernel(Kernel));
			EXPECT_FALSE(Kernels.RegisterKernel(Kernel));
			const auto Found = Kernels.FindKernel("mock.kernel.a");
			ASSERT_TRUE(Found);
			EXPECT_EQ(Found->mSignature, "mock-v1");
			const auto ByTag = Kernels.FindKernelsByFunctionality("mock-fill");
			ASSERT_EQ(ByTag.size(), 1u);
			EXPECT_EQ(ByTag.front()->mKernelId, "mock.kernel.a");
			ASSERT_TRUE(Kernels.UnregisterKernel("mock.kernel.a"));
			EXPECT_EQ(Kernels.FindKernel("mock.kernel.a"), nullptr);
		}

		// Single Source of Truth Operand validation: explicit required runtime + kernel IDs.
		{
			FArdaNativeCompute Compute;
			EXPECT_FALSE(Compute.RegisterOperand(FArdaComputeOperand{}));

			// Missing required runtime ID -> rejected!
			auto MissingRuntime = FArdaComputeOperand("op.missing.runtime").RequireKernel("mock.kernel.fill");
			EXPECT_EQ(Compute.RegisterOperand(MissingRuntime).mCode, EArdaRHIResult::InvalidArgument);

			// Missing required kernel ID -> rejected!
			auto MissingKernel = FArdaComputeOperand("op.missing.kernel").RequireRuntime("mock-runtime");
			EXPECT_EQ(Compute.RegisterOperand(MissingKernel).mCode, EArdaRHIResult::InvalidArgument);

			// Shader-only operand without native runtime/kernel IDs -> valid when fallback present!
			auto ShaderOnly = FArdaComputeOperand("op.shader.only")
			                      .WithPreference(EArdaComputePreference::ShaderOnly);
			ShaderOnly.mShaderFallbacks.push_back(MakeNoopFallback());
			ASSERT_TRUE(Compute.RegisterOperand(eastl::move(ShaderOnly)));

			// Fluent Single-Source-of-Truth operand with required runtime + kernel + layout -> valid!
			auto ValidOp = FArdaComputeOperand("op.fluent.fill")
			                   .RequireRuntimes({"cuda-in-graphics", "cuda"})
			                   .RequireKernel("mock.kernel.fill", "mock-v1")
			                   .WithMetadata("Fluent Fill", "Ergonomic single-source-of-truth operand.")
			                   .WithFunctionalities({"fill", "demo"})
			                   .AddBufferArg("Output", EArdaComputeAccess::Write, 0)
			                   .AddScalarArg("Base", 8, 4, 4)
			                   .SetParameterLayout(16, 8);
			ASSERT_TRUE(Compute.RegisterOperand(ValidOp));
			EXPECT_FALSE(Compute.RegisterOperand(ValidOp));

			const auto Found = Compute.FindOperand("op.fluent.fill");
			ASSERT_TRUE(Found);
			EXPECT_EQ(Found->mRequiredRuntimeIds, (eastl::vector<eastl::string>{"cuda-in-graphics", "cuda"}));
			EXPECT_EQ(Found->mRequiredKernelId, "mock.kernel.fill");
			EXPECT_EQ(Found->mResources.size(), 1u);
			EXPECT_EQ(Found->mLayout.mArguments.size(), 2u);
			EXPECT_EQ(Found->mParameterSize, 16u);
			EXPECT_EQ(Compute.FindOperandsByFunctionality("fill").size(), 1u);
		}
	}

	class FArdaNativeComputeDevice : public FArdaTestBackendFixture
	{
	};

	TEST_P(FArdaNativeComputeDevice, DynamicRuntimeAndKernelExtensionDllsMultiArchAndSession)
	{
		FArdaNativeCompute Compute;

		// Dynamically load separate Runtime Extension DLL and Kernel Extension DLL at runtime.
		auto LoadedRuntimeExt = Compute.LoadRuntime(ARDA_TEST_RUNTIME_EXTENSION_PATH);
		ASSERT_TRUE(LoadedRuntimeExt) << LoadedRuntimeExt.mStatus.mMessage.c_str();
		EXPECT_EQ(LoadedRuntimeExt.mValue, "arda.test.runtime");
		EXPECT_TRUE(Compute.Runtimes().FindRuntime("test-runtime-direct") != nullptr);
		EXPECT_TRUE(Compute.Runtimes().FindRuntime("test-runtime-batched") != nullptr);

		auto LoadedKernelExt = Compute.LoadKernel(ARDA_TEST_KERNEL_EXTENSION_PATH);
		ASSERT_TRUE(LoadedKernelExt) << LoadedKernelExt.mStatus.mMessage.c_str();
		EXPECT_EQ(LoadedKernelExt.mValue, "arda.test.kernels");
		EXPECT_TRUE(Compute.Kernels().FindKernel("test.synthetic.multiarch") != nullptr);
		EXPECT_TRUE(Compute.Kernels().FindKernel("test.synthetic.custom_select") != nullptr);

		// One-line ergonomic operand registration directly from a dynamically loaded kernel.
		ASSERT_TRUE(Compute.RegisterOperandFromKernel("test.synthetic.multiarch"));
		ASSERT_TRUE(Compute.RegisterOperandFromKernel("test.synthetic.custom_select"));

		FArdaRHIBufferDesc BufDesc;
		BufDesc.mByteSize = 256;
		BufDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess;
		auto Buffer = mDevice->CreateBuffer(BufDesc);
		ASSERT_TRUE(Buffer);

		// Automatic multi-arch selection (NO mSelectKernel callback needed on test.synthetic.multiarch):
		// test-runtime-direct reports arch 89 -> selects synth.sm89.bin (Direct mode).
		const auto Inv = FArdaComputeInvocation::Create().BindBuffer(Buffer.mValue).SetGrid(1).SetBlock(32);
		const auto DirectCtx = FArdaComputeContext::ForDevice(mDevice).WithPreference(EArdaComputePreference::NativeOnly);
		auto DirectPlan = Compute.Prepare("test.synthetic.multiarch", DirectCtx, Inv);
		ASSERT_TRUE(DirectPlan) << DirectPlan.mStatus.mMessage.c_str();
		EXPECT_EQ(DirectPlan.mValue.GetRuntimeId(), "test-runtime-direct");
		EXPECT_EQ(DirectPlan.mValue.GetKernelId(), "test.synthetic.multiarch");
		EXPECT_EQ(DirectPlan.mValue.GetSelectedBinaryId(), "synth.sm89.bin");
		EXPECT_EQ(DirectPlan.mValue.GetExecutionMode(), EArdaComputeExecutionMode::Direct);

		// Selecting test-runtime-batched (arch 80) -> automatically selects synth.sm80.bin (ContextSwitching).
		const auto BatchedCtx = DirectCtx.RequireRuntime("test-runtime-batched");
		auto BatchedPlan = Compute.Prepare("test.synthetic.multiarch", BatchedCtx, Inv);
		ASSERT_TRUE(BatchedPlan) << BatchedPlan.mStatus.mMessage.c_str();
		EXPECT_EQ(BatchedPlan.mValue.GetRuntimeId(), "test-runtime-batched");
		EXPECT_EQ(BatchedPlan.mValue.GetSelectedBinaryId(), "synth.sm80.bin");
		EXPECT_EQ(BatchedPlan.mValue.GetExecutionMode(), EArdaComputeExecutionMode::ContextSwitching);

		// Custom invocation validator + selector callback on test.synthetic.custom_select.
		const uint32_t ZeroTag = 0;
		const uint32_t ValidTag = 42;
		auto BadCustomInv = FArdaComputeInvocation::Create().BindBuffer(Buffer.mValue).SetParameters(ZeroTag);
		EXPECT_EQ(Compute.Prepare("test.synthetic.custom_select", DirectCtx, BadCustomInv).mStatus.mCode,
		    EArdaRHIResult::InvalidArgument);

		auto GoodCustomInv = FArdaComputeInvocation::Create().BindBuffer(Buffer.mValue).SetParameters(ValidTag);
		auto CustomPlan = Compute.Prepare("test.synthetic.custom_select", DirectCtx, GoodCustomInv);
		ASSERT_TRUE(CustomPlan) << CustomPlan.mStatus.mMessage.c_str();
		EXPECT_EQ(CustomPlan.mValue.GetSelectedBinaryId(), "synth.sm89.bin");

		// Recording onto a closed command list returns InvalidState; open list records & batches cleanly.
		auto Commands = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
		ASSERT_TRUE(Commands);
		EXPECT_EQ(DirectPlan.mValue.Record(*Commands.mValue).mCode, EArdaRHIResult::InvalidState);

		ASSERT_TRUE(Commands.mValue->Open());
		FArdaComputeSession Session;
		ASSERT_TRUE(Session.Append(eastl::move(DirectPlan.mValue), *Commands.mValue));
		ASSERT_TRUE(Session.Append(eastl::move(BatchedPlan.mValue), *Commands.mValue));
		auto SecondBatched = Compute.Prepare("test.synthetic.multiarch", BatchedCtx, Inv);
		ASSERT_TRUE(SecondBatched);
		ASSERT_TRUE(Session.Append(eastl::move(SecondBatched.mValue), *Commands.mValue));
		ASSERT_TRUE(Session.Flush(*Commands.mValue));
		// Ergonomic one-liner Record() directly onto an open command list.
		ASSERT_TRUE(Compute.Record("test.synthetic.multiarch", *Commands.mValue, Inv, EArdaComputePreference::NativeOnly));
		ASSERT_TRUE(Commands.mValue->Close());

		// Dynamic unloading detaches both extensions cleanly.
		ASSERT_TRUE(Compute.UnloadKernel("arda.test.kernels"));
		EXPECT_EQ(Compute.Kernels().FindKernel("test.synthetic.multiarch"), nullptr);
		EXPECT_EQ(Compute.CheckSupport("test.synthetic.multiarch", DirectCtx).mCode, EArdaRHIResult::Unsupported);

		ASSERT_TRUE(Compute.UnloadRuntime("arda.test.runtime"));
		EXPECT_EQ(Compute.Runtimes().FindRuntime("test-runtime-direct"), nullptr);
		EXPECT_EQ(Compute.Runtimes().FindRuntime("test-runtime-batched"), nullptr);
	}

	TEST_P(FArdaNativeComputeDevice, RuntimeFilteringFallbacksProbingConversionsAndDynamicFeatures)
	{
		// Runtime priority filtering (mRequiredRuntimeIds order vs mAllowedRuntimeIds / mRequiredRuntimeId).
		{
			FArdaNativeCompute Compute;
			auto First = eastl::make_shared<FArdaMockRuntime>();
			First->mDesc.mRuntimeId = "runtime-a";
			auto Second = eastl::make_shared<FArdaMockRuntime>();
			Second->mDesc.mRuntimeId = "runtime-b";
			ASSERT_TRUE(Compute.Runtimes().RegisterRuntime(First) && Compute.Runtimes().RegisterRuntime(Second));
			ASSERT_TRUE(Compute.Kernels().RegisterKernel(MakeMockKernel("mock.multi", {"runtime-b", "runtime-a"})));
			ASSERT_TRUE(Compute.RegisterOperand(FArdaComputeOperand("op.multi")
			                                        .RequireRuntimes({"runtime-b", "runtime-a"})
			                                        .RequireKernel("mock.multi")));

			auto Ctx = FArdaComputeContext::ForDevice(mDevice).WithPreference(EArdaComputePreference::NativeOnly);
			Ctx.mAllowedRuntimeIds = {"runtime-a", "runtime-b"};
			EXPECT_EQ(Compute.Prepare("op.multi", Ctx, {}).mValue.GetRuntimeId(), "runtime-b");
			Ctx.mAllowedRuntimeIds = {"runtime-a"};
			EXPECT_EQ(Compute.Prepare("op.multi", Ctx, {}).mValue.GetRuntimeId(), "runtime-a");
			Ctx.mRequiredRuntimeId = "runtime-b";
			EXPECT_EQ(Compute.CheckSupport("op.multi", Ctx).mCode, EArdaRHIResult::Unsupported);
			Ctx.mAllowedRuntimeIds.clear();
			EXPECT_EQ(Compute.Prepare("op.multi", Ctx, {}).mValue.GetRuntimeId(), "runtime-b");
		}

		// Record failure propagates through command list so Close() also fails.
		{
			FArdaNativeCompute Compute;
			auto Runtime = eastl::make_shared<FArdaMockRuntime>();
			Runtime->mRecordStatus = FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Mock record error.");
			ASSERT_TRUE(Compute.Runtimes().RegisterRuntime(Runtime));
			ASSERT_TRUE(Compute.Kernels().RegisterKernel(MakeMockKernel("mock.fail")));
			ASSERT_TRUE(Compute.RegisterOperandFromKernel("mock.fail"));

			auto Plan = Compute.Prepare("mock.fail", mDevice, {}, EArdaComputePreference::NativeOnly);
			ASSERT_TRUE(Plan);
			auto Commands = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
			ASSERT_TRUE(Commands && Commands.mValue->Open());
			EXPECT_EQ(Plan.mValue.Record(*Commands.mValue).mCode, EArdaRHIResult::BackendFailure);
			EXPECT_FALSE(Commands.mValue->Close());
		}

		// Portable shader fallback handles missing runtime, prepare failure, range validation, and queue eligibility.
		{
			FArdaNativeCompute Compute;
			ASSERT_TRUE(Compute.Kernels().RegisterKernel(MakeMockKernel("mock.fb")));
			auto Op = FArdaComputeOperand("op.fb")
			              .RequireRuntime("mock-runtime")
			              .RequireKernel("mock.fb");
			Op.mShaderFallbacks.push_back(MakeNoopFallback());
			ASSERT_TRUE(Compute.RegisterOperand(eastl::move(Op)));

			auto Ctx = FArdaComputeContext::ForDevice(mDevice);
			ASSERT_TRUE(Compute.CheckSupport("op.fb", Ctx));
			EXPECT_EQ(Compute.Prepare("op.fb", Ctx, {}).mValue.GetRoute(), EArdaComputeRoute::ComputeShader);

			auto Broken = eastl::make_shared<FArdaMockRuntime>();
			Broken->mPrepareStatus = FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, "Prepare failed.");
			ASSERT_TRUE(Compute.Runtimes().RegisterRuntime(Broken));
			EXPECT_EQ(Compute.Prepare("op.fb", Ctx, {}).mValue.GetRoute(), EArdaComputeRoute::ComputeShader);
			Ctx.mPreference = EArdaComputePreference::NativeOnly;
			EXPECT_EQ(Compute.Prepare("op.fb", Ctx, {}).mStatus.mCode, EArdaRHIResult::BackendFailure);

			// Queue eligibility for GraphicsShader vs ComputeShader fallbacks.
			FArdaNativeCompute FallbackOnly;
			auto MultiFb = FArdaComputeOperand("op.multi.fb").WithPreference(EArdaComputePreference::ShaderOnly);
			MultiFb.mShaderFallbacks = {MakeNoopFallback(EArdaComputeRoute::GraphicsShader),
			    MakeNoopFallback(EArdaComputeRoute::ComputeShader)};
			ASSERT_TRUE(FallbackOnly.RegisterOperand(eastl::move(MultiFb)));
			auto FbCtx = FArdaComputeContext::ForDevice(mDevice);
			EXPECT_EQ(FallbackOnly.Prepare("op.multi.fb", FbCtx, {}).mValue.GetRoute(),
			    EArdaComputeRoute::GraphicsShader);
			if (mDevice->GetFeatures()->Supports("queue.compute"))
			{
				FbCtx.mQueue = EArdaRHIQueueType::Compute;
				EXPECT_EQ(FallbackOnly.Prepare("op.multi.fb", FbCtx, {}).mValue.GetRoute(),
				    EArdaComputeRoute::ComputeShader);
			}
		}

		// Opaque native resource conversion, before/after conversion ordering, and session batch boundaries.
		{
			struct FArdaMockNativeTile
			{
				uint32_t mTileId = 1;
			};

			FArdaNativeCompute Compute;
			eastl::vector<int> Order;
			auto Runtime = eastl::make_shared<FArdaMockRuntime>();
			Runtime->mDesc.mResourceCategories = {{"tile", EArdaRHIResourceType::Count}};
			Runtime->mSupport.mMode = EArdaComputeExecutionMode::ContextSwitching;
			Runtime->mOnRecord = [&]()
			{
				Order.push_back(2);
			};
			ASSERT_TRUE(Compute.Runtimes().RegisterRuntime(Runtime));

			auto Kernel = MakeMockKernel("mock.conv");
			Kernel.mResources = {{"Input", EArdaRHIResourceType::Buffer, EArdaComputeAccess::Read, EArdaRHIFormat::Unknown, {}}};
			Kernel.mNativeResources = {{"Input", EArdaRHIResourceType::Count, EArdaComputeAccess::Read, EArdaRHIFormat::Unknown, "tile"}};
			Kernel.mGraphicsStates = {EArdaRHIResourceState::Common};
			ASSERT_TRUE(Compute.Kernels().RegisterKernel(Kernel));

			auto Mark = [&](int Value)
			{
				return MakeArdaComputeWork(
				    [&, Value](IArdaRHICommandList&)
				    {
					    Order.push_back(Value);
					    return FArdaRHIStatus{};
				    });
			};

			auto Op = FArdaComputeOperand::FromKernel(Kernel);
			Op.mGraphicsToNative = [&](const FArdaComputeConversionContext&, FArdaComputeConversion& Conversion)
			{
				auto& View = Conversion.mNative.mResources.front();
				View.mResource.Reset();
				View.mNativeResource = eastl::make_shared<FArdaMockNativeTile>();
				Conversion.mBeforeNative.push_back(Mark(1));
				return FArdaRHIStatus{};
			};
			Op.mNativeToGraphics = [&](const FArdaComputeConversionContext&, FArdaComputeConversion& Conversion)
			{
				Conversion.mAfterNative.push_back(Mark(3));
				return FArdaRHIStatus{};
			};
			Op.mShaderFallbacks.push_back(MakeNoopFallback());
			EXPECT_TRUE(HasArdaComputeResourceConversions(Op));
			ASSERT_TRUE(Compute.RegisterOperand(eastl::move(Op)));

			FArdaRHIBufferDesc Desc;
			Desc.mByteSize = 16;
			Desc.mUsage = EArdaRHIBufferUsage::ShaderResource;
			auto Buffer = mDevice->CreateBuffer(Desc);
			ASSERT_TRUE(Buffer);

			const auto Inv = FArdaComputeInvocation::Create().BindBuffer(Buffer.mValue);
			auto Ctx = FArdaComputeContext::ForDevice(mDevice);
			auto Plan1 = Compute.Prepare("mock.conv", Ctx, Inv);
			auto Plan2 = Compute.Prepare("mock.conv", Ctx, Inv);
			ASSERT_TRUE(Plan1 && Plan2);
			EXPECT_EQ(Plan1.mValue.GetExecutionMode(), EArdaComputeExecutionMode::ContextSwitching);
			EXPECT_TRUE(Order.empty());

			auto Commands = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
			auto Other = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
			ASSERT_TRUE(Commands && Other && Commands.mValue->Open());

			FArdaComputeSession Session;
			ASSERT_TRUE(Session.Append(eastl::move(Plan1.mValue), *Commands.mValue));
			EXPECT_FALSE(Session.Flush(*Other.mValue));
			ASSERT_TRUE(Session.Append(eastl::move(Plan2.mValue), *Commands.mValue));
			EXPECT_TRUE(Runtime->mBatchSizes.empty());

			// Shader fallback flushes pending native batch first.
			auto ShaderPlan = Compute.Prepare("mock.conv", Ctx.WithPreference(EArdaComputePreference::ShaderOnly), Inv);
			ASSERT_TRUE(ShaderPlan);
			ASSERT_TRUE(Session.Append(eastl::move(ShaderPlan.mValue), *Commands.mValue));
			EXPECT_EQ(Runtime->mBatchSizes, (eastl::vector<size_t>{2}));
			EXPECT_EQ(Order, (eastl::vector<int>{1, 1, 2, 2, 3, 3}));
			ASSERT_TRUE(Commands.mValue->Close());
		}

		// Failed probe, dynamic UnregisterRuntime cache invalidation, and dynamic device feature publication.
		{
			FArdaNativeCompute Compute;
			auto Disabled = eastl::make_shared<FArdaMockRuntime>();
			Disabled->mProbeStatus = FArdaRHIStatus::Error(EArdaRHIResult::Unsupported, "Driver absent.");
			ASSERT_TRUE(Compute.Runtimes().RegisterRuntime(Disabled));
			ASSERT_TRUE(Compute.Kernels().RegisterKernel(MakeMockKernel("mock.probe")));
			ASSERT_TRUE(Compute.RegisterOperandFromKernel("mock.probe"));

			auto Ctx = FArdaComputeContext::ForDevice(mDevice).WithPreference(EArdaComputePreference::NativeOnly);
			EXPECT_FALSE(Compute.Runtimes().QueryRuntimeSupport("mock-runtime", Ctx));
			EXPECT_EQ(Disabled->mProbeCount, 1u);
			EXPECT_EQ(Compute.CheckSupport("mock.probe", Ctx).mCode, EArdaRHIResult::Unsupported);

			ASSERT_TRUE(Compute.Runtimes().UnregisterRuntime("mock-runtime"));
			auto Replacement = eastl::make_shared<FArdaMockRuntime>();
			Replacement->mSupport.mMode = EArdaComputeExecutionMode::ContextSwitching;
			Replacement->mSupport.mComputeArch = 120u;
			ASSERT_TRUE(Compute.Runtimes().RegisterRuntime(Replacement));

			eastl::string Selected;
			const auto Mode = Compute.QueryExecutionMode("mock.probe", Ctx, &Selected);
			ASSERT_TRUE(Mode);
			EXPECT_EQ(Mode.mValue, EArdaComputeExecutionMode::ContextSwitching);
			EXPECT_EQ(Selected, "mock-runtime");
			EXPECT_EQ(Replacement->mProbeCount, 1u);

			// Global Runtime Registry dynamically publishes features into Device->GetFeatures().
			auto FeatureRuntime = eastl::make_shared<FArdaMockRuntime>();
			FeatureRuntime->mDesc.mRuntimeId = "dynamic.feature.test";
			FeatureRuntime->mSupport.mFeatures.Add("native-compute.dynamic-test", 42u);
			ASSERT_TRUE(GetArdaComputeRuntimeRegistry().RegisterRuntime(FeatureRuntime));
			EXPECT_EQ(mDevice->GetFeatures()->GetValueOr("native-compute.dynamic-test", 0u), 42u);
			ASSERT_TRUE(GetArdaComputeRuntimeRegistry().UnregisterRuntime("dynamic.feature.test"));
			EXPECT_EQ(mDevice->GetFeatures()->Find("native-compute.dynamic-test"), nullptr);
		}
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaNativeComputeDevice);
}

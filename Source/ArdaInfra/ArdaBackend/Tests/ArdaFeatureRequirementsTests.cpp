#include "RHI/Config/ArdaRHICapabilities.h"

#include <gtest/gtest.h>

namespace
{
	using namespace arda;

	struct FArdaBooleanRequirementCase
	{
		const char* mName;
		const char* mRequirement;
		bool& (*mCapability)(FArdaRHICapabilities&);
	};

	struct FArdaLimitRequirementCase
	{
		const char* mName;
		const char* mRequirement;
		uint32_t& (*mCapability)(FArdaRHICapabilities&);
	};

#define ARDA_BOOL_CAP(Name, Feat, Field)                                                                               \
	{Name,                                                                                                             \
	    Feat,                                                                                                          \
	    [](FArdaRHICapabilities& C) -> bool&                                                                           \
	    {                                                                                                              \
		    return C.Field;                                                                                            \
	    }}
#define ARDA_LIMIT_CAP(Name, Feat, Field)                                                                              \
	{Name,                                                                                                             \
	    Feat,                                                                                                          \
	    [](FArdaRHICapabilities& C) -> uint32_t&                                                                       \
	    {                                                                                                              \
		    return C.Field;                                                                                            \
	    }}

	const FArdaBooleanRequirementCase BooleanRequirements[] = {
	    ARDA_BOOL_CAP("IndirectFirstInstance", "command.indirect-first-instance", mbIndirectFirstInstance),
	    ARDA_BOOL_CAP("InlineRayQueries", "ray-tracing.inline-query", mRayTracing.mbInlineRayQueries),
	    ARDA_BOOL_CAP("BottomLevelAS", "ray-tracing.bottom-level-acceleration-structure", mRayTracing.mbBottomLevel),
	    ARDA_BOOL_CAP("TopLevelAS", "ray-tracing.top-level-acceleration-structure", mRayTracing.mbTopLevel),
	    ARDA_BOOL_CAP("IndirectTopLevelBuild",
	        "ray-tracing.indirect-top-level-build",
	        mRayTracing.mbIndirectTopLevelBuild),
	    ARDA_BOOL_CAP("PersistentShaderTables",
	        "ray-tracing.persistent-shader-tables",
	        mRayTracing.mbPersistentShaderTables),
	    ARDA_BOOL_CAP("Bindless", "descriptor.bindless", mDescriptors.mbBindless),
	    ARDA_BOOL_CAP("RuntimeDescriptorArrays", "descriptor.runtime-arrays", mDescriptors.mbRuntimeDescriptorArrays),
	    ARDA_BOOL_CAP("PartiallyBoundDescriptors", "descriptor.partially-bound", mDescriptors.mbPartiallyBound),
	    ARDA_BOOL_CAP("UpdateUnusedWhilePending",
	        "descriptor.update-unused-while-pending",
	        mDescriptors.mbUpdateUnusedWhilePending),
	    ARDA_BOOL_CAP("VariableDescriptorCount", "descriptor.variable-count", mDescriptors.mbVariableDescriptorCount),
	    ARDA_BOOL_CAP("DirectSamplerHeapIndexing",
	        "descriptor.direct-sampler-heap-indexing",
	        mDescriptors.mbDirectSamplerHeapIndexing),
	    ARDA_BOOL_CAP("DescriptorBuffer", "descriptor.buffer", mDescriptors.mbDescriptorBuffer),
	    ARDA_BOOL_CAP("DescriptorHeap", "descriptor.heap", mDescriptors.mbDescriptorHeap),
	    ARDA_BOOL_CAP("GraphicsQueue", "queue.graphics", mQueues.mbGraphics),
	    ARDA_BOOL_CAP("ComputeQueue", "queue.compute", mQueues.mbCompute),
	    ARDA_BOOL_CAP("CopyQueue", "queue.copy", mQueues.mbCopy),
	    ARDA_BOOL_CAP("TimelineSynchronization",
	        "synchronization.timeline-semaphore",
	        mQueues.mbTimelineSynchronization),
	    ARDA_BOOL_CAP("QueueFamilyOwnershipTransfer",
	        "queue.family-ownership-transfer",
	        mQueues.mbQueueFamilyOwnershipTransfer),
	    ARDA_BOOL_CAP("SparseBindingQueue", "queue.sparse-binding", mQueues.mbSparseBindingQueue),
	    ARDA_BOOL_CAP("ReservedBuffers", "resource.reserved-buffer", mResidency.mbReservedBuffers),
	    ARDA_BOOL_CAP("ReservedTexture2D", "resource.reserved-texture-2d", mResidency.mbReservedTexture2D),
	    ARDA_BOOL_CAP("ReservedTexture3D", "resource.reserved-texture-3d", mResidency.mbReservedTexture3D),
	    ARDA_BOOL_CAP("AliasedMappings", "resource.aliased-sparse-mapping", mResidency.mbAliasedMappings),
	    ARDA_BOOL_CAP("BudgetReservation", "memory.budget-reservation", mResidency.mbBudgetReservation),
	    ARDA_BOOL_CAP("GeometryShaders", "shader.geometry", mbGeometryShaders),
	    ARDA_BOOL_CAP("TessellationShaders", "shader.tessellation", mbTessellationShaders),
	    ARDA_BOOL_CAP("VertexShaderStoresAndAtomics",
	        "shader.vertex-stores-and-atomics",
	        mbVertexShaderStoresAndAtomics),
	    ARDA_BOOL_CAP("FragmentShaderStoresAndAtomics",
	        "shader.fragment-stores-and-atomics",
	        mbFragmentShaderStoresAndAtomics),
	    ARDA_BOOL_CAP("ConservativeRasterization", "rendering.conservative-rasterization", mbConservativeRasterization),
	    ARDA_BOOL_CAP("VariableRateShading", "rendering.variable-rate-shading", mbVariableRateShading),
	    ARDA_BOOL_CAP("VirtualResources", "resource.virtual", mbVirtualResources),
	    ARDA_BOOL_CAP("Heaps", "memory.explicit-heap", mbHeaps),
	    ARDA_BOOL_CAP("StagingTextures", "texture.staging", mbStagingTextures),
	    ARDA_BOOL_CAP("TextureCopies", "texture.copy", mbTextureCopies),
	    ARDA_BOOL_CAP("TextureResolve", "texture.resolve", mbTextureResolve),
	    ARDA_BOOL_CAP("ExplicitTransitions", "synchronization.explicit-transition", mbExplicitTransitions),
	    ARDA_BOOL_CAP("SplitTransitions", "synchronization.split-transition", mbSplitTransitions),
	    ARDA_BOOL_CAP("IndirectCommands", "command.indirect", mbIndirectCommands),
	    ARDA_BOOL_CAP("AliasingBarriers", "synchronization.aliasing-barrier", mbAliasingBarriers),
	    ARDA_BOOL_CAP("Queries", "query.gpu", mbQueries),
	    ARDA_BOOL_CAP("PipelineCachePersistence", "pipeline.cache-persistence", mbPipelineCachePersistence),
	    ARDA_BOOL_CAP("SubgroupOperations", "shader.wave-operations", mMachineLearning.mbSubgroupOperations),
	    ARDA_BOOL_CAP("BufferDeviceAddress", "resource.buffer-device-address", mMachineLearning.mbBufferDeviceAddress)};

	const FArdaLimitRequirementCase LimitRequirements[] = {
	    ARDA_LIMIT_CAP("ResourceDescriptors", "descriptor.resource-capacity", mDescriptors.mMaxResourceDescriptors),
	    ARDA_LIMIT_CAP("SamplerDescriptors", "descriptor.sampler-capacity", mDescriptors.mMaxSamplerDescriptors),
	    ARDA_LIMIT_CAP("RayRecursionDepth", "ray-tracing.recursion-depth", mRayTracing.mMaxRecursionDepth),
	    ARDA_LIMIT_CAP("RayPayloadSize", "ray-tracing.max-payload-bytes", mRayTracing.mMaxRayPayloadSize),
	    ARDA_LIMIT_CAP("RayDispatchInvocations",
	        "ray-tracing.max-dispatch-invocations",
	        mRayTracing.mMaxRayDispatchInvocations),
	    ARDA_LIMIT_CAP("GraphicsTimestampValidBits",
	        "queue.graphics.timestamp-bits",
	        mQueues.mGraphicsTimestampValidBits),
	    ARDA_LIMIT_CAP("ComputeTimestampValidBits", "queue.compute.timestamp-bits", mQueues.mComputeTimestampValidBits),
	    ARDA_LIMIT_CAP("CopyTimestampValidBits", "queue.copy.timestamp-bits", mQueues.mCopyTimestampValidBits)};

#undef ARDA_BOOL_CAP
#undef ARDA_LIMIT_CAP

	TEST(ArdaFeatureRequirements, ConstraintsSnapshotsNamesAndEmptyAdmission)
	{
		// Intersecting bounds and required bits
		FArdaRHIFeatureRequirements Reqs{{"example.mask", 3, 1, 15}, {"shader.float64"}};
		Reqs.Require("example.mask", 5, 4, 12);
		ASSERT_EQ(Reqs.GetEntries().size(), 2u);
		const auto* Mask = Reqs.Find("example.mask");
		ASSERT_NE(Mask, nullptr);
		EXPECT_EQ(Mask->mMinimumValue, 5u);
		EXPECT_EQ(Mask->mRequiredBits, 5u);
		EXPECT_EQ(Mask->mMaximumValue, 12u);

		FArdaRHICapabilities Dev;
		auto Features = eastl::make_shared<FArdaBackendFeatureList>();
		Features->Add("example.mask", 5);
		Features->Add("shader.float64", 1);
		Features->Add("ray-tracing.pipeline", 1);
		Features->Add("example.driver-ability", 1);
		Dev.mRayTracing.mbPipelineShaders = false;
		Dev.PublishBackendFeatures(Features);
		Features->Add("example.driver-ability", 0); // Published snapshot is independent of builder
		EXPECT_TRUE(Dev.Evaluate(Reqs).IsSupported());
		EXPECT_FALSE(Dev.mBackendFeatures->Supports("ray-tracing.pipeline"));
		EXPECT_FALSE(Dev.Evaluate({{"ray-tracing.pipeline"}}).IsSupported());
		EXPECT_TRUE(Dev.Evaluate({{"example.driver-ability"}}).IsSupported());
		Reqs.Require("example.mask", 13);
		EXPECT_FALSE(Dev.Evaluate(Reqs).IsSupported());

		// Flag bounds & canonical names
		FArdaBackendFeatureRequirement FlagMask{"example.mask", 7, 8, 8};
		EXPECT_TRUE(FlagMask.IsValid());
		FlagMask.mMaximumValue = 7;
		EXPECT_FALSE(FlagMask.IsValid());
		FlagMask.mMaximumValue = UINT64_MAX;
		FlagMask.mRequiredBits = uint64_t{1} << 63;
		EXPECT_TRUE(FlagMask.IsValid());
		FlagMask.mMaximumValue = FlagMask.mRequiredBits - 1;
		EXPECT_FALSE(FlagMask.IsValid());

		FArdaBackendFeatureList List;
		for (const char* Bad : {"", "shader", ".shader", "shader.", "shader..mesh", "Shader.mesh", "VK_KHR_ray_query"})
		{
			EXPECT_THROW(List.Add(Bad, 1), std::invalid_argument) << Bad;
		}
		EXPECT_NO_THROW(List.Add("shader.float16", 0));
		EXPECT_NO_THROW(List.Add("format.rgba8-unorm.sampled", 1));

		// Empty requirements admit unqualified provider
		FArdaRHICapabilities Unqualified;
		Unqualified.mQueues.mbGraphics = false;
		const auto EmptyRep = Unqualified.Evaluate({});
		EXPECT_TRUE(EmptyRep.IsSupported() && EmptyRep.ToStatus() && EmptyRep.mMissingAbilities.empty());
	}

	TEST(ArdaFeatureRequirements, BooleanLimitsMissingReportAndTimestampGating)
	{
		for (const auto& Case : BooleanRequirements)
		{
			SCOPED_TRACE(Case.mName);
			FArdaRHIFeatureRequirements Reqs;
			Reqs.Require(Case.mRequirement);
			FArdaRHICapabilities Caps;
			Case.mCapability(Caps) = false;
			const auto Missing = Caps.Evaluate(Reqs);
			EXPECT_FALSE(Missing.IsSupported());
			EXPECT_EQ(Missing.mMissingAbilities.size(), 1u);
			EXPECT_EQ(Missing.ToStatus().mCode, EArdaRHIResult::Unsupported);
			Case.mCapability(Caps) = true;
			EXPECT_TRUE(Caps.Evaluate(Reqs).IsSupported());
		}

		for (const auto& Case : LimitRequirements)
		{
			SCOPED_TRACE(Case.mName);
			FArdaRHIFeatureRequirements Reqs;
			Reqs.Require(Case.mRequirement, 16);
			FArdaRHICapabilities Caps;
			Caps.mQueues.mbGraphics = Caps.mQueues.mbCompute = Caps.mQueues.mbCopy = true;
			EXPECT_FALSE(Caps.Evaluate(Reqs).IsSupported());
			Case.mCapability(Caps) = 15;
			EXPECT_FALSE(Caps.Evaluate(Reqs).IsSupported());
			Case.mCapability(Caps) = 16;
			EXPECT_TRUE(Caps.Evaluate(Reqs).IsSupported());
			Case.mCapability(Caps) = 32;
			EXPECT_TRUE(Caps.Evaluate(Reqs).IsSupported());
		}

		// Reports all missing operation & capacity requirements together
		FArdaRHIFeatureRequirements Combined;
		Combined.Require("texture.copy");
		Combined.Require("descriptor.direct-sampler-heap-indexing");
		Combined.Require("descriptor.resource-capacity", 4096);
		Combined.Require("ray-tracing.max-payload-bytes", 64);
		FArdaRHICapabilities Caps;
		const auto Rep = Caps.Evaluate(Combined);
		ASSERT_EQ(Rep.mMissingAbilities.size(), 4u);
		const auto Status = Rep.ToStatus();
		EXPECT_EQ(Status.mCode, EArdaRHIResult::Unsupported);
		for (const char* Label : {"texture.copy",
		         "descriptor.direct-sampler-heap-indexing",
		         "descriptor.resource-capacity",
		         "ray-tracing.max-payload-bytes"})
		{
			EXPECT_NE(Status.mMessage.find(Label), eastl::string::npos);
		}
		Caps.mbTextureCopies = Caps.mDescriptors.mbDirectSamplerHeapIndexing = true;
		Caps.mDescriptors.mMaxResourceDescriptors = 4096;
		Caps.mRayTracing.mMaxRayPayloadSize = 64;
		EXPECT_TRUE(Caps.Evaluate(Combined).IsSupported());

		// Timestamp widths do not admit unavailable queues
		FArdaRHIFeatureRequirements TsReq;
		TsReq.Require("queue.copy.timestamp-bits", 32);
		FArdaRHICapabilities TsCaps;
		TsCaps.mQueues.mCopyTimestampValidBits = 64;
		EXPECT_FALSE(TsCaps.Evaluate(TsReq).IsSupported());
		TsCaps.mQueues.mbCopy = true;
		EXPECT_TRUE(TsCaps.Evaluate(TsReq).IsSupported());
	}

	TEST(ArdaFeatureRequirements, MinimumTiersMeshSemanticsAndSubgroupIntervals)
	{
		FArdaRHIFeatureRequirements TierReqs;
		TierReqs.Require("ray-tracing.tier", static_cast<uint64_t>(EArdaRHIRayTracingTier::HardwareInlineQueries));
		TierReqs.Require("shader.mesh-tier", 2);
		TierReqs.Require("work-graph.tier", static_cast<uint64_t>(EArdaRHIWorkGraphTier::MeshNodes));
		TierReqs.Require("sampler.feedback-tier",
		    static_cast<uint64_t>(EArdaRHISamplerFeedbackTier::UnrestrictedAddressingAndViews));

		FArdaRHICapabilities Caps;
		EXPECT_EQ(Caps.Evaluate(TierReqs).mMissingAbilities.size(), 4u);
		Caps.mRayTracing.mbInfrastructure = Caps.mRayTracing.mbHardwareAccelerated =
		    Caps.mRayTracing.mbAccelerationStructures = true;
		Caps.mMeshShaderTier = EArdaRHIMeshShaderTier::MeshAndAmplificationShaders;
		Caps.mWorkGraphTier = EArdaRHIWorkGraphTier::ComputeNodes;
		Caps.mSamplerFeedbackTier = EArdaRHISamplerFeedbackTier::RestrictedAddressingAndViews;
		EXPECT_EQ(Caps.Evaluate(TierReqs).mMissingAbilities.size(), 3u);
		Caps.mRayTracing.mbInlineRayQueries = true;
		Caps.mWorkGraphTier = EArdaRHIWorkGraphTier::MeshNodes;
		Caps.mSamplerFeedbackTier = EArdaRHISamplerFeedbackTier::UnrestrictedAddressingAndViews;
		EXPECT_TRUE(Caps.Evaluate(TierReqs).IsSupported());

		// Mesh-only does not satisfy amplification tier despite numeric enum value
		static_assert(static_cast<uint8_t>(EArdaRHIMeshShaderTier::MeshAndAmplificationShaders) == 1);
		static_assert(static_cast<uint8_t>(EArdaRHIMeshShaderTier::MeshShadersOnly) == 2);
		FArdaRHICapabilities MeshCaps;
		MeshCaps.mMeshShaderTier = EArdaRHIMeshShaderTier::MeshShadersOnly;
		EXPECT_TRUE(MeshCaps.Evaluate({{"shader.mesh"}}).IsSupported());
		EXPECT_FALSE(MeshCaps.Evaluate({{"shader.mesh-tier", 2}}).IsSupported());
		EXPECT_TRUE(MeshCaps.Evaluate({{"shader.mesh-tier", 1}}).IsSupported());
		MeshCaps.mMeshShaderTier = EArdaRHIMeshShaderTier::MeshAndAmplificationShaders;
		EXPECT_TRUE(MeshCaps.Evaluate({{"shader.mesh-tier", 2}}).IsSupported());
		EXPECT_FALSE(MeshCaps.Evaluate({{"shader.mesh-tier", 255}}).IsSupported());

		// Subgroup intervals & open bounds
		FArdaRHIFeatureRequirements SgReqs;
		SgReqs.Require("shader.subgroup-min-size", 32);
		SgReqs.Require("shader.subgroup-max-size", 1, 0, 64);
		FArdaRHICapabilities SgCaps;
		auto& ML = SgCaps.mMachineLearning;
		EXPECT_FALSE(SgCaps.Evaluate(SgReqs).IsSupported());
		ML.mbSubgroupOperations = true;
		ML.mSubgroupMinSize = 32;
		EXPECT_FALSE(SgCaps.Evaluate(SgReqs).IsSupported());
		ML.mSubgroupMaxSize = 64;
		EXPECT_TRUE(SgCaps.Evaluate(SgReqs).IsSupported());
		ML.mSubgroupMinSize = 16;
		EXPECT_FALSE(SgCaps.Evaluate(SgReqs).IsSupported());
		ML.mSubgroupMinSize = 32;
		ML.mSubgroupMaxSize = 128;
		EXPECT_FALSE(SgCaps.Evaluate(SgReqs).IsSupported());

		ML.mSubgroupMaxSize = 64;
		EXPECT_TRUE(SgCaps.Evaluate({{"shader.subgroup-min-size", 16}}).IsSupported());
		EXPECT_TRUE(SgCaps.Evaluate({{"shader.subgroup-max-size", 1, 0, 128}}).IsSupported());
		SgReqs.Require("shader.subgroup-max-size", 1, 0, 32);
		EXPECT_FALSE(SgCaps.Evaluate(SgReqs).IsSupported());
		ML.mSubgroupMaxSize = 32;
		EXPECT_TRUE(SgCaps.Evaluate(SgReqs).IsSupported());
		ML.mSubgroupMinSize = 64;
		EXPECT_FALSE(SgCaps.Evaluate({{"shader.subgroup-max-size", 1, 0, 32}}).IsSupported());
		ML.mbSubgroupOperations = false;
		EXPECT_FALSE(SgCaps.Evaluate(SgReqs).IsSupported());
	}
}

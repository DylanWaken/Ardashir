#include "Graph/Node/ArdaGraphDescriptionArchive.h"

namespace arda
{
	void FArdaGraphArchiveWriter::WriteInteger(uint64_t Value, size_t Bytes)
	{
		if (Bytes > 8)
		{
			Fail("Archive integer width is invalid.");
			return;
		}
		for (size_t Index = 0; Index < Bytes; ++Index)
		{
			const char Byte = static_cast<char>(Value >> (Index * 8));
			WriteBytes(&Byte, 1);
		}
	}

	void FArdaGraphArchiveWriter::WriteBytes(const char* Data, size_t Count)
	{
		if (!mStatus || !Count)
		{
			return;
		}
		if (Count > mMaximumBytes - mData.size())
		{
			Fail("Graph archive exceeds the size limit.");
			return;
		}
		mData.append(Data, Count);
	}

	void FArdaGraphArchiveWriter::Fail(const char* Message, EArdaRHIResult Code)
	{
		if (mStatus)
		{
			mStatus = FArdaRHIStatus::Error(Code, Message);
		}
	}

	const FArdaRHIStatus& FArdaGraphArchiveWriter::GetStatus() const noexcept
	{
		return mStatus;
	}

	const eastl::string& FArdaGraphArchiveWriter::GetData() const noexcept
	{
		return mData;
	}

	FArdaGraphArchiveReader::FArdaGraphArchiveReader(const eastl::string& Data)
	    : mData(Data)
	{
		if (Data.size() > FArdaGraphArchiveWriter::mMaximumBytes)
		{
			Fail("Graph archive exceeds the size limit.");
		}
	}

	uint64_t FArdaGraphArchiveReader::ReadInteger(size_t Bytes)
	{
		if (!mStatus)
		{
			return 0;
		}
		if (Bytes > 8 || Bytes > mData.size() - mPosition)
		{
			Fail("Graph archive is truncated or has an invalid integer width.");
			return 0;
		}
		uint64_t Value = 0;
		for (size_t Index = 0; Index < Bytes; ++Index)
		{
			Value |= uint64_t(static_cast<uint8_t>(mData[mPosition++])) << (Index * 8);
		}
		return Value;
	}

	void FArdaGraphArchiveReader::ReadBytes(eastl::string& Value, size_t Count)
	{
		if (!mStatus)
		{
			return;
		}
		if (Count > mData.size() - mPosition)
		{
			Fail("Graph archive contains a truncated string.");
			return;
		}
		Value.assign(mData.data() + mPosition, Count);
		mPosition += Count;
	}

	size_t FArdaGraphArchiveReader::ReadCount()
	{
		const auto Count = ReadInteger(8);
		if (Count > 1024 * 1024)
		{
			Fail("Graph archive collection exceeds the element limit.");
			return 0;
		}
		return static_cast<size_t>(Count);
	}

	FArdaDependencyResourceHandle FArdaGraphArchiveReader::ReadResource()
	{
		const auto Index = ReadInteger(4);
		if (Index == UINT32_MAX || !mStatus)
		{
			return {};
		}
		if (!mResources || Index >= mResources->size())
		{
			Fail("Graph archive references an unknown resource.");
			return {};
		}
		const auto Resource = (*mResources)[static_cast<size_t>(Index)];
		if (mResourceReferences)
		{
			mResourceReferences->push_back(Resource);
		}
		return Resource;
	}

	FArdaGraphNodeHandle FArdaGraphArchiveReader::ReadNode()
	{
		const auto Index = ReadInteger(4);
		if (Index == UINT32_MAX || !mStatus)
		{
			return {};
		}
		if (!mNodes || Index >= mNodes->size())
		{
			Fail("Graph archive references an unknown or forward stage node.");
			return {};
		}
		return (*mNodes)[static_cast<size_t>(Index)];
	}

	void FArdaGraphArchiveReader::Fail(const char* Message, EArdaRHIResult Code)
	{
		if (mStatus)
		{
			mStatus = FArdaRHIStatus::Error(Code, Message);
		}
	}

	const FArdaRHIStatus& FArdaGraphArchiveReader::GetStatus() const noexcept
	{
		return mStatus;
	}

	FArdaRHIStatus FArdaGraphArchiveReader::Finish() const
	{
		return !mStatus || mPosition == mData.size()
		    ? mStatus
		    : FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument, "Graph archive contains trailing bytes.");
	}

	namespace
	{
		template <class Archive, class Value>
		void VisitFields(Archive& A, Value& V)
		{
			using FArdaRaw = eastl::remove_cv_t<Value>;
			if constexpr (eastl::is_same_v<FArdaRaw, FArdaRHIBufferDesc>)
			{
				BufferDescriptorFields(A, V);
			}
			else if constexpr (eastl::is_same_v<FArdaRaw, FArdaRHITextureDesc>)
			{
				TextureDescriptorFields(A, V);
			}
			else if constexpr (eastl::is_same_v<FArdaRaw, FArdaRHIBufferRange>)
			{
				A.Fields(V.mByteOffset, V.mByteSize);
			}
			else if constexpr (eastl::is_same_v<FArdaRaw, FArdaRHITextureSubresourceRange>)
			{
				A.Fields(V.mBaseMipLevel,
				    V.mMipLevelCount,
				    V.mBaseArraySlice,
				    V.mArraySliceCount,
				    V.mBasePlane,
				    V.mPlaneCount);
			}
			else if constexpr (eastl::is_same_v<FArdaRaw, FArdaRHIViewDesc>)
			{
				A.Fields(V.mFormat, V.mDimension, V.mBufferRange, V.mTextureRange);
			}
			else if constexpr (eastl::is_same_v<FArdaRaw, FArdaRHIColor>)
			{
				A.Fields(V.mR, V.mG, V.mB, V.mA);
			}
			else if constexpr (eastl::is_same_v<FArdaRaw, FArdaRHITextureSlice>)
			{
				A.Fields(V.mX, V.mY, V.mZ, V.mWidth, V.mHeight, V.mDepth, V.mMipLevel, V.mArraySlice, V.mPlane);
			}
			else if constexpr (eastl::is_same_v<FArdaRaw, FArdaRHITextureBufferLayout>)
			{
				A.Fields(V.mByteOffset, V.mRowPitch);
			}
			else if constexpr (eastl::is_same_v<FArdaRaw, FArdaRHIRayTracingGeometryDesc>)
			{
				A.Fields(V.mType,
				    V.mFlags,
				    V.mIndexFormat,
				    V.mVertexFormat,
				    V.mIndexOffset,
				    V.mVertexOrAABBOffset,
				    V.mIndexCount,
				    V.mVertexOrAABBCount,
				    V.mStride,
				    V.mOpacityMicromapIndexOffset,
				    V.mOpacityMicromapIndexFormat);
			}
		}
	}

#define ARDA_DEFINE_GRAPH_FIELD_CODEC(Type)                                                                            \
	void TArdaGraphCodec<Type>::Write(FArdaGraphArchiveWriter& Archive, const Type& Value)                             \
	{                                                                                                                  \
		VisitFields(Archive, Value);                                                                                   \
	}                                                                                                                  \
	void TArdaGraphCodec<Type>::Read(FArdaGraphArchiveReader& Archive, Type& Value)                                    \
	{                                                                                                                  \
		VisitFields(Archive, Value);                                                                                   \
	}

	ARDA_DEFINE_GRAPH_FIELD_CODEC(FArdaRHIBufferDesc)
	ARDA_DEFINE_GRAPH_FIELD_CODEC(FArdaRHITextureDesc)
	ARDA_DEFINE_GRAPH_FIELD_CODEC(FArdaRHIBufferRange)
	ARDA_DEFINE_GRAPH_FIELD_CODEC(FArdaRHITextureSubresourceRange)
	ARDA_DEFINE_GRAPH_FIELD_CODEC(FArdaRHIViewDesc)
	ARDA_DEFINE_GRAPH_FIELD_CODEC(FArdaRHIColor)
	ARDA_DEFINE_GRAPH_FIELD_CODEC(FArdaRHITextureSlice)
	ARDA_DEFINE_GRAPH_FIELD_CODEC(FArdaRHITextureBufferLayout)
#undef ARDA_DEFINE_GRAPH_FIELD_CODEC

	void TArdaGraphCodec<FArdaRHIAccelStructDesc>::Write(FArdaGraphArchiveWriter& Archive,
	    const FArdaRHIAccelStructDesc& Value)
	{
		Archive.Fields(uint64_t(Value.mTopLevelMaxInstances),
		    Value.mBuildFlags,
		    Value.mbTrackLiveness,
		    Value.mbAllowUnsafeLivenessOptOut,
		    Value.mbTopLevel,
		    Value.mbVirtual,
		    Value.mResultSizeOverride,
		    Value.mDebugName);
		Archive.WriteInteger(Value.mBottomLevelGeometries.size(), 8);
		for (const auto& Geometry : Value.mBottomLevelGeometries)
		{
			if (Geometry.mIndexBuffer || Geometry.mVertexOrAABBBuffer || Geometry.mOpacityMicromap ||
			    Geometry.mOpacityMicromapIndexBuffer)
			{
				Archive.Fail("Acceleration-structure shape cannot contain native geometry bindings.",
				    EArdaRHIResult::Unsupported);
				return;
			}
			VisitFields(Archive, Geometry);
			Archive.WriteInteger(Geometry.mOpacityMicromapUsageCounts.size(), 8);
			for (const auto& Usage : Geometry.mOpacityMicromapUsageCounts)
			{
				Archive.Fields(Usage.mCount, Usage.mSubdivisionLevel, Usage.mFormat);
			}
		}
	}

	void TArdaGraphCodec<FArdaRHIAccelStructDesc>::Read(FArdaGraphArchiveReader& Archive,
	    FArdaRHIAccelStructDesc& Value)
	{
		uint64_t MaxInstances = 0;
		Archive.Fields(MaxInstances,
		    Value.mBuildFlags,
		    Value.mbTrackLiveness,
		    Value.mbAllowUnsafeLivenessOptOut,
		    Value.mbTopLevel,
		    Value.mbVirtual,
		    Value.mResultSizeOverride,
		    Value.mDebugName);
		if (MaxInstances > SIZE_MAX)
		{
			Archive.Fail("Acceleration-structure capacity exceeds this platform's size limit.");
			return;
		}
		Value.mTopLevelMaxInstances = static_cast<size_t>(MaxInstances);
		Value.mBottomLevelGeometries.clear();
		const auto Count = Archive.ReadCount();
		for (size_t Index = 0; Index < Count && Archive.GetStatus(); ++Index)
		{
			FArdaRHIRayTracingGeometryDesc Geometry;
			VisitFields(Archive, Geometry);
			const auto UsageCount = Archive.ReadCount();
			for (size_t UsageIndex = 0; UsageIndex < UsageCount && Archive.GetStatus(); ++UsageIndex)
			{
				FArdaRHIOpacityMicromapUsageCount Usage;
				Archive.Fields(Usage.mCount, Usage.mSubdivisionLevel, Usage.mFormat);
				Geometry.mOpacityMicromapUsageCounts.push_back(Usage);
			}
			Value.mBottomLevelGeometries.push_back(eastl::move(Geometry));
		}
	}

	namespace
	{
		template <class Archive, class Values, class Visit>
		void VisitValues(Archive& A, Values& Items, Visit Function)
		{
			if constexpr (eastl::is_same_v<Archive, FArdaGraphArchiveWriter>)
			{
				if (Items.size() > 1024 * 1024)
				{
					A.Fail("Graph archive collection exceeds the element limit.");
					return;
				}
				A.WriteInteger(Items.size(), 8);
				for (auto& Item : Items)
				{
					if (!A.GetStatus())
					{
						break;
					}
					Function(Item);
				}
			}
			else
			{
				const auto Count = A.ReadCount();
				for (size_t Index = 0; Index < Count && A.GetStatus(); ++Index)
				{
					if (Index == Items.size())
					{
						Items.emplace_back();
					}
					Function(Items[Index]);
				}
				if (Count < Items.size())
				{
					Items.resize(Count);
				}
			}
		}

		template <class Archive, class Origin>
		void DeclarationFields(Archive& A, Origin& D)
		{
			if constexpr (eastl::is_same_v<Archive, FArdaGraphArchiveWriter>)
			{
				if (D.mNode && !A.mNodeIndex)
				{
					A.Fail("Declaration provenance requires a graph archive context.");
					return;
				}
				A.Write(D.mNode ? A.mNodeIndex(D.mNode) : UINT32_MAX);
			}
			else
			{
				D.mNode = A.ReadNode();
			}
			A.Fields(D.mIndex, D.mParentIndex);
		}

		template <class Archive, class Binding>
		void ShaderBindings(Archive& A, Binding& B)
		{
			A.Fields(B.mPipelineSlot);
			DeclarationFields(A, B.mDeclaration);
			VisitValues(A,
			    B.mResources,
			    [&](auto& R)
			    {
				    A.Fields(R.mMember, R.mResource, R.mArrayElement, R.mAccess, R.mView);
			    });
			VisitValues(A,
			    B.mValues,
			    [&](auto& V)
			    {
				    A.Fields(V.mMember, V.mBytes);
				    VisitValues(A,
				        V.mDescriptorIndices,
				        [&](auto& I)
				        {
					        A.Fields(I.mTable, I.mSlot, I.mArrayElement, I.mType, I.mByteOffset, I.mbAbsoluteHeapIndex);
				        });
			    });
		}

		template <class Archive, class Description>
		void RasterPipelineFields(Archive& A, Description& D)
		{
			A.Fields(D.mTopology,
			    D.mBlendState.mbAlphaToCoverage,
			    D.mRasterState.mFillMode,
			    D.mRasterState.mCullMode,
			    D.mRasterState.mbFrontCounterClockwise,
			    D.mRasterState.mbDepthClip,
			    D.mRasterState.mbScissor,
			    D.mDepthStencilState.mbDepthTest,
			    D.mDepthStencilState.mbDepthWrite,
			    D.mDepthStencilState.mDepthFunc,
			    D.mColorFormats,
			    D.mDepthFormat,
			    D.mSampleCount,
			    D.mPersistentCacheKey,
			    D.mDebugName);
			for (auto& Target : D.mBlendState.mTargets)
			{
				A.Fields(Target.mbEnable,
				    Target.mSourceColor,
				    Target.mDestinationColor,
				    Target.mSourceAlpha,
				    Target.mDestinationAlpha);
			}
		}

		template <class Archive, class Configuration>
		void PipelineFields(Archive& A, Configuration& C)
		{
			A.Fields(C.mKind);
			switch (C.mKind)
			{
			case EArdaPipelineStateKind::Compute:
				A.Fields(C.mCompute.mDesc.mPersistentCacheKey, C.mCompute.mDesc.mDebugName);
				break;
			case EArdaPipelineStateKind::Graphics:
				RasterPipelineFields(A, C.mGraphics.mDesc);
				A.Fields(C.mGraphics.mDesc.mPatchControlPoints);
				break;
			case EArdaPipelineStateKind::Meshlet:
				RasterPipelineFields(A, C.mMeshlet.mDesc);
				break;
			case EArdaPipelineStateKind::RayTracing:
			{
				auto& D = C.mRayTracing.mDesc;
				A.Fields(D.mMaxPayloadSize,
				    D.mMaxAttributeSize,
				    D.mMaxRecursionDepth,
				    D.mbAllowOpacityMicromaps,
				    D.mPersistentCacheKey,
				    D.mDebugName);
				VisitValues(A,
				    D.mShaders,
				    [&](auto& S)
				    {
					    A.Fields(S.mExportName);
				    });
				VisitValues(A,
				    D.mHitGroups,
				    [&](auto& G)
				    {
					    A.Fields(G.mExportName, G.mbProceduralPrimitive);
				    });
				break;
			}
			case EArdaPipelineStateKind::WorkGraph:
			{
				auto& D = C.mWorkGraph.mDesc;
				A.Fields(D.mProgramName, D.mEntryPoint, D.mMaxInputRecords, D.mPersistentCacheKey, D.mDebugName);
				break;
			}
			default:
				A.Fail("Archived pipeline configuration has an invalid family.");
				break;
			}
		}

		template <class Archive, class Configuration>
		void PipelineConfiguration(Archive& A, Configuration& C)
		{
			bool bPresent = bool(C);
			A.Fields(bPresent);
			if constexpr (eastl::is_same_v<Archive, FArdaGraphArchiveWriter>)
			{
				if (bPresent)
				{
					PipelineFields(A, *C);
				}
			}
			else
			{
				if (!bPresent)
				{
					C.reset();
					return;
				}
				auto Value = C ? eastl::make_shared<FArdaInductorPipelineConfiguration>(*C)
				               : eastl::make_shared<FArdaInductorPipelineConfiguration>();
				PipelineFields(A, *Value);
				C = eastl::move(Value);
			}
		}

		void FeatureFields(FArdaGraphArchiveWriter& A, const FArdaRHIFeatureRequirements& R)
		{
			VisitValues(A,
			    R.GetEntries(),
			    [&](const auto& Value)
			    {
				    if (!Value.IsValid())
				    {
					    A.Fail("Archived feature requirement has an invalid name or impossible bounds.");
					    return;
				    }
				    A.Fields(Value.mName, Value.mMinimumValue, Value.mRequiredBits, Value.mMaximumValue);
			    });
		}

		void FeatureFields(FArdaGraphArchiveReader& A, FArdaRHIFeatureRequirements& R)
		{
			R = FArdaRHIFeatureRequirements{};
			const auto Count = A.ReadCount();
			for (size_t Index = 0; Index < Count && A.GetStatus(); ++Index)
			{
				FArdaBackendFeatureRequirement Value;
				A.Fields(Value.mName, Value.mMinimumValue, Value.mRequiredBits, Value.mMaximumValue);
				if (!A.GetStatus())
				{
					return;
				}
				if (!Value.IsValid())
				{
					A.Fail("Archived feature requirement has an invalid name or impossible bounds.");
					return;
				}
				if (R.Contains(Value.mName.c_str()))
				{
					A.Fail("Archived feature name is repeated.");
					return;
				}
				R.Require(Value.mName.c_str(), Value.mMinimumValue, Value.mRequiredBits, Value.mMaximumValue);
			}
		}

		template <class Archive, class Requirements>
		void RequirementFields(Archive& A, Requirements& R)
		{
			FeatureFields(A, R.mFeatures);
			A.Fields(R.mbRequireCuda,
			    R.mbRequireCudaSurfaces,
			    R.mbRequireCudaLayeredSurfaces,
			    R.mMinCudaComputeCapability,
			    R.mMinCudaThreadsPerBlock,
			    R.mMinCudaSharedMemoryBytes,
			    R.mAllowedCudaLaunchModes);
			VisitValues(A,
			    R.mEnvironment,
			    [&](auto& E)
			    {
				    A.Fields(E.mName);
			    });
		}

		template <class Archive, class Description>
		void DescriptionFields(Archive& A, Description& D)
		{
			A.Fields(D.mGraphicsStage,
			    D.mGraphicsInput,
			    D.mbAutomaticRasterFamily,
			    D.mRayStage,
			    D.mRayInputs,
			    D.mColorTargets,
			    D.mDepthTarget,
			    D.mEstimatedCost,
			    D.mWorkspaceBytes,
			    D.mTransientWorkspaceBytes,
			    D.mbSideEffect,
			    D.mbPipelineStageOnly);
			VisitValues(A,
			    D.mAccesses,
			    [&](auto& X)
			    {
				    A.Fields(X.mResource, X.mAccess, X.mState, X.mBufferRange, X.mTextureRange);
				    if (!X.mResource || X.mAccess > EArdaDependencyAccess::AutoDeduction)
				    {
					    A.Fail("Archived node access is invalid.");
				    }
			    });
			VisitValues(A,
			    D.mShaderBindings,
			    [&](auto& B)
			    {
				    ShaderBindings(A, B);
			    });
			VisitValues(A,
			    D.mBindlessTables,
			    [&](auto& T)
			    {
				    DeclarationFields(A, T.mDeclaration);
				    A.Fields(T.mName,
				        T.mPipelineSlot,
				        T.mCapacity,
				        T.mLayout.mVisibility,
				        T.mLayout.mFirstSlot,
				        T.mLayout.mRegisterSpace,
				        T.mLayout.mMaxCapacity,
				        T.mLayout.mbUnbounded,
				        T.mLayout.mbUpdateAfterBind,
				        T.mLayout.mbVariableDescriptorCount,
				        T.mLayout.mbDirectHeapIndexing,
				        T.mLayout.mbDescriptorBuffer,
				        T.mLayout.mLayoutType,
				        T.mLayout.mDebugName);
				    VisitValues(A,
				        T.mLayout.mRegisterSpaces,
				        [&](auto& B)
				        {
					        A.Fields(B.mSlot, B.mArraySize, B.mType);
				        });
				    VisitValues(A,
				        T.mEntries,
				        [&](auto& E)
				        {
					        A.Fields(E.mSlot, E.mArrayElement, E.mType, E.mResource, E.mView, E.mAccess);
				        });
			    });
			VisitValues(A,
			    D.mShaderTables,
			    [&](auto& T)
			    {
				    DeclarationFields(A, T.mDeclaration);
				    A.Fields(T.mPipelineSlot);
				    VisitValues(A,
				        T.mRecords,
				        [&](auto& R)
				        {
					        A.Fields(R.mType,
					            R.mRecordIndex,
					            R.mExportName,
					            R.mLocalArguments,
					            R.mUserData,
					            R.mGeometry,
					            R.mGeometrySegment);
					        ShaderBindings(A, R.mLocalBindings);
				        });
			    });
			VisitValues(A,
			    D.mPipelineStages,
			    [&](auto& S)
			    {
				    DeclarationFields(A, S.mDeclaration);
				    A.Fields(S.mGroup, S.mExportName, S.mHitGroupName);
				    PipelineConfiguration(A, S.mConfiguration);
			    });
			VisitValues(A,
			    D.mPipelines,
			    [&](auto& P)
			    {
				    DeclarationFields(A, P.mDeclaration);
				    A.Fields(P.mSlot, P.mKind, P.mGroup);
				    PipelineConfiguration(A, P.mConfiguration);
			    });
			RequirementFields(A, D.mRequirements);
			if (!D.mEstimatedCost || D.mGraphicsStage > EArdaGraphicsStage::Mesh)
			{
				A.Fail("Archived node description is invalid.");
			}
		}
	}

	void WriteArdaGraphDescription(FArdaGraphArchiveWriter& Archive, const FArdaDependencyNodeDesc& Description)
	{
		DescriptionFields(Archive, Description);
	}

	void ReadArdaGraphDescription(FArdaGraphArchiveReader& Archive, FArdaDependencyNodeDesc& Description)
	{
		DescriptionFields(Archive, Description);
		Description.mbArchivedShaderAccesses = true;
	}

	void WriteArdaGraphRequirements(FArdaGraphArchiveWriter& Archive,
	    const FArdaDependencyNodeRequirements& Requirements)
	{
		RequirementFields(Archive, Requirements);
	}

	void ReadArdaGraphRequirements(FArdaGraphArchiveReader& Archive, FArdaDependencyNodeRequirements& Requirements)
	{
		RequirementFields(Archive, Requirements);
	}
}

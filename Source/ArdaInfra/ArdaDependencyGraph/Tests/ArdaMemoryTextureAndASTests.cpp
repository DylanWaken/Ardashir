#include "ArdaBackend.h"
#include "ArdaGraphTestHelpers.h"
#include "ArdaTestBackend.h"
#include "ArdaTestRhiHelpers.h"
#include "Graph/DefaultNodes/ArdaMemoryAccelerationStructureNodes.h"
#include "Graph/DefaultNodes/ArdaMemoryNodes.h"
#include "Graph/DefaultNodes/ArdaMemoryTextureNodes.h"
#include "Graph/Node/ArdaNodeDefinition.h"
#include "Inductor/Compiler/ArdaMemoryPlanner.h"
#include "RHI/Shaders/ArdaShaderCompiler.h"

#include <gtest/gtest.h>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>

namespace arda::memory_texture_as_tests
{
	using namespace arda;
	using namespace arda::graph_test_helpers;

	namespace
	{
		FArdaRHITextureDesc MakeTextureDesc(uint32_t Width = 7, uint32_t Height = 3)
		{
			return MakeGraphTextureDesc(Width, Height);
		}

		FArdaGraphTexture MakeTestTexture(FArdaGraphEdit& Edit,
		    const char* Name,
		    const FArdaRHITextureDesc& Desc = MakeTextureDesc())
		{
			return AllocTestTexture(Edit, Name, Desc);
		}

		FArdaRHIBufferRef MakeFakeASInput(const void* Identity, bool bKnownAlloc)
		{
			return MakeFakeTestBuffer(256, EArdaRHIBufferUsage::AccelStructBuildInput, Identity, bKnownAlloc);
		}

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTransferWriteParameters)
			ARDA_NODE_TEXTURE(mResource, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaTransferWriteNode
		    : TArdaNodeDefinition<FArdaTransferWriteNode, FArdaTransferWriteParameters, EArdaNodeType::Graphics>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.transfer.produce", 1};
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return {};
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaTransferWriteNode, WriteTransferTexture);
		ARDA_DEFINE_GRAPH_NODE(FArdaTransferWriteNode, WriteTransferTexture);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaMemoryFailureParameters)
		ARDA_END_NODE_PARAMETER_STRUCT()

		struct FArdaMemoryFailureNode final
		    : TArdaNodeDefinition<FArdaMemoryFailureNode, FArdaMemoryFailureParameters, EArdaNodeType::Graphics>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {"test.memory.recording-failure", 1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaParameters&, const FArdaState&)
			{
				FArdaDependencyNodeDesc Desc;
				Desc.mbSideEffect = true;
				return Desc;
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaParameters&,
			    const FArdaState&,
			    FArdaInstanceState&)
			{
				return FArdaRHIStatus::Error(EArdaRHIResult::InvalidState, "injected Memory recording failure");
			}
		};

		ARDA_DECLARE_GRAPH_NODE(FArdaMemoryFailureNode, FailMemoryRecording);
		ARDA_DEFINE_GRAPH_NODE(FArdaMemoryFailureNode, FailMemoryRecording);

		ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaASParameters)
			ARDA_NODE_PARAMETER(FArdaDependencyResourceHandle, mResource)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(EArdaDependencyAccess, mAccess, EArdaDependencyAccess::Read)
			ARDA_NODE_PARAMETER_WITH_DEFAULT(EArdaRHIResourceState, mState, EArdaRHIResourceState::AccelStructRead)
			ARDA_NODE_PARAMETER(FArdaRHIBufferRange, mRange)
		ARDA_END_NODE_PARAMETER_STRUCT()

		template <EArdaNodeType Type>
		struct TArdaASTestNode : TArdaNodeDefinition<TArdaASTestNode<Type>, FArdaASParameters, Type>
		{
			static FArdaDependencyNodeMetadata GetMetadata()
			{
				return {Type == EArdaNodeType::Compute    ? "test.as.compute"
				        : Type == EArdaNodeType::Graphics ? "test.as.graphics"
				                                          : "test.as.copy",
				    1};
			}

			static FArdaDependencyNodeDesc Describe(const FArdaASParameters& P, const FArdaEmptyDependencyNodeState&)
			{
				FArdaDependencyNodeDesc Desc;
				Desc.mbSideEffect = true;
				Desc.mEstimatedCost = 10;
				if (P.mResource)
				{
					Desc.mAccesses.push_back({P.mResource, P.mAccess, P.mState, P.mRange});
				}
				return Desc;
			}

			static FArdaRHIStatus Record(FArdaDependencyExecutionContext&,
			    const FArdaASParameters&,
			    const FArdaEmptyDependencyNodeState&,
			    FArdaEmptyDependencyNodeState&)
			{
				return {};
			}
		};

		using FArdaASComputeNode = TArdaASTestNode<EArdaNodeType::Compute>;
		using FArdaASGraphicsNode = TArdaASTestNode<EArdaNodeType::Graphics>;
		using FArdaASCopyNode = TArdaASTestNode<EArdaNodeType::Copy>;
		ARDA_DECLARE_GRAPH_NODE(FArdaASComputeNode, ASCompute);
		ARDA_DEFINE_GRAPH_NODE(FArdaASComputeNode, ASCompute);
		ARDA_DECLARE_GRAPH_NODE(FArdaASGraphicsNode, ASGraphics);
		ARDA_DEFINE_GRAPH_NODE(FArdaASGraphicsNode, ASGraphics);
		ARDA_DECLARE_GRAPH_NODE(FArdaASCopyNode, ASCopy);
		ARDA_DEFINE_GRAPH_NODE(FArdaASCopyNode, ASCopy);
	}

	// ================================
	// Texture transfer & memory-texture CPU contract tests
	// ================================

	TEST(ArdaGraphTextureTransfer, SchemaPartialUploadsPitchedRowsVolumesAndValidation)
	{
		// Directions reject each other's parameter schemas.
		ASSERT_TRUE(FArdaGraphTextureToBufferNode::Register());
		ASSERT_TRUE(FArdaGraphBufferToTextureNode::Register());
		const auto DlDef = FArdaNodeRegistry::Get().Find(FArdaGraphTextureToBufferNode::GetMetadata().mName);
		const auto UlDef = FArdaNodeRegistry::Get().Find(FArdaGraphBufferToTextureNode::GetMetadata().mName);
		EXPECT_NE(DlDef->mParameterType, UlDef->mParameterType);
		{
			FArdaDependencyGraph Graph, Other;
			FArdaGraphEdit Edit(Graph), OtherEdit(Other);
			FArdaRHITextureDesc T;
			T.mWidth = T.mHeight = 4;
			T.mFormat = EArdaRHIFormat::R32UInt;
			FArdaRHIBufferDesc B;
			B.mByteSize = 1024;
			const auto Tex = AllocateTexture(Edit, T, "tex").GetHandle();
			const auto ForeignTex = AllocateTexture(OtherEdit, T, "ftex").GetHandle();
			const auto Buf = AllocateBuffer(Edit, B, "buf").GetHandle();
			const auto ForeignBuf = AllocateBuffer(OtherEdit, B, "fbuf").GetHandle();
			ASSERT_TRUE(Edit.Commit());
			const FArdaGraphTextureToBufferParameters Dl{Tex, {}, Buf, {0, 256}};
			const FArdaGraphBufferToTextureParameters Ul{Tex, {}, Buf, {0, 256}};
			{
				FArdaGraphEdit W(Graph);
				EXPECT_FALSE(W.Invoke(DlDef->mName, Ul, "wrong dl"));
				EXPECT_EQ(W.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
			}
			{
				FArdaGraphEdit W(Graph);
				EXPECT_FALSE(W.Invoke(UlDef->mName, Dl, "wrong ul"));
				EXPECT_EQ(W.GetStatus().mCode, EArdaRHIResult::InvalidArgument);
			}
			ExpectRejectedOp(Graph,
			    TextureToBuffer,
			    FArdaGraphTextureToBufferParameters{ForeignTex, {}, Buf, {0, 256}},
			    "ft");
			ExpectRejectedOp(Graph,
			    BufferToTexture,
			    FArdaGraphBufferToTextureParameters{Tex, {}, ForeignBuf, {0, 256}},
			    "fb");
			ExpectRejectedOp(Graph, TextureToBuffer, FArdaGraphTextureToBufferParameters{{}, {}, Buf, {0, 256}}, "nt");
			ExpectRejectedOp(Graph, BufferToTexture, FArdaGraphBufferToTextureParameters{Tex, {}, {}, {0, 256}}, "nb");
			ExpectRejectedOp(Graph,
			    TextureToBuffer,
			    FArdaGraphTextureToBufferParameters{Tex, {}, Buf, {0, 4}},
			    "pitch");
			ExpectRejectedOp(Graph,
			    BufferToTexture,
			    FArdaGraphBufferToTextureParameters{Tex, {}, Buf, {512, 256}},
			    "ovf");
			FArdaRHITextureSlice BadExtent;
			BadExtent.mWidth = 5;
			ExpectRejectedOp(Graph,
			    BufferToTexture,
			    FArdaGraphBufferToTextureParameters{Tex, BadExtent, Buf, {0, 256}},
			    "ext");
			FArdaGraphEdit Ops(Graph);
			EXPECT_TRUE(TextureToBuffer(Ops, Dl, "dl"));
			EXPECT_TRUE(BufferToTexture(Ops, Ul, "ul"));
			ASSERT_TRUE(Ops.Cancel());
			EXPECT_FALSE(TextureToBuffer(Ops, Dl, "closed"));
		}

		// Partial 3D uploads require initialized texture contents (imported or whole write).
		for (const bool bImported : {false, true})
		{
			for (uint32_t Region = 0; Region < 8; ++Region)
			{
				FArdaDependencyGraph Graph;
				FArdaGraphEdit Edit(Graph);
				FArdaRHITextureDesc T;
				T.mDimension = EArdaRHITextureDimension::Texture3D;
				T.mWidth = T.mHeight = T.mDepth = 4;
				T.mFormat = EArdaRHIFormat::R32UInt;
				if (bImported)
				{
					T.mUsage = EArdaRHITextureUsage::ShaderResource;
				}
				const auto Tex = bImported ? BindTexture(Edit, FArdaRHITextureRef(new FArdaFakeTexture(T)), "tex")
				                           : AllocateTexture(Edit, T, "tex");
				FArdaRHITextureSlice Slice;
				if (Region == 1)
				{
					Slice.mWidth = Slice.mHeight = Slice.mDepth = 4;
				}
				else if (Region == 2)
				{
					Slice.mWidth = 1;
				}
				else if (Region == 3)
				{
					Slice.mHeight = 1;
				}
				else if (Region == 4)
				{
					Slice.mDepth = 1;
				}
				else if (Region == 5)
				{
					Slice.mX = 1;
				}
				else if (Region == 6)
				{
					Slice.mY = 1;
				}
				else if (Region == 7)
				{
					Slice.mZ = 1;
				}
				FArdaRHIBufferDesc B;
				B.mByteSize = 4096;
				const auto Src = AllocateBuffer(Edit, B, "src");
				const auto Dst = AllocateBuffer(Edit, B, "dst");
				ASSERT_TRUE(UploadBuffer(Edit, {Src.GetHandle(), eastl::vector<uint8_t>(4096, 0x7F)}, "up"));
				FArdaGraphBufferToTextureParameters Params{Tex, Slice, Src, {0, 256}};
				Params.mbWholeSubresource = true;
				const auto Copy = BufferToTexture(Edit, Params, "copy");
				ASSERT_TRUE(TextureToBuffer(Edit, {Tex, {}, Dst.GetHandle(), {0, 256}}, "read"));
				Edit.Keep(Dst.GetHandle());
				const bool bWhole = Region < 2;
				EXPECT_EQ(Graph.GetNodeDescription(Copy.GetHandle()).mAccesses.front().mAccess,
				    bWhole ? EArdaDependencyAccess::Write : EArdaDependencyAccess::ReadWrite);
				ASSERT_TRUE(Edit.Commit());
				EXPECT_EQ(bool(Graph.Compile()), bImported || bWhole);
			}
		}

		// Pitched mip/array roundtrip tracks exact row ranges, culls dead copies, rejects reading padding, and handles 3D volumes.
		{
			FArdaDependencyGraph G;
			FArdaGraphEdit Edit(G);
			FArdaRHITextureDesc T;
			T.mWidth = 13;
			T.mHeight = 7;
			T.mMipLevels = T.mArraySize = 2;
			T.mDimension = EArdaRHITextureDimension::Texture2DArray;
			T.mFormat = EArdaRHIFormat::R32UInt;
			const auto Source = AllocateTexture(Edit, T, "src");
			const auto Producer = WriteTransferTexture(Edit, {Edit.UseTexture(Source)}, "prod");
			FArdaRHIBufferDesc B;
			B.mByteSize = 2048;
			const auto Mid = AllocateBuffer(Edit, B, "mid");
			const auto Unused = AllocateBuffer(Edit, B, "unused");
			FArdaRHITextureSlice Slice;
			Slice.mMipLevel = Slice.mArraySlice = 1;
			const FArdaRHITextureBufferLayout Layout{512, 256};
			const auto Dl = TextureToBuffer(Edit, {Source.GetHandle(), Slice, Mid.GetHandle(), Layout}, "dl");
			const auto Dead = TextureToBuffer(Edit, {Source.GetHandle(), Slice, Unused.GetHandle(), Layout}, "dead");
			T.mWidth = 6;
			T.mHeight = 3;
			T.mMipLevels = T.mArraySize = 1;
			T.mDimension = EArdaRHITextureDimension::Texture2D;
			const auto Out = AllocateTexture(Edit, T, "out");
			const auto Ul = BufferToTexture(Edit, {Out.GetHandle(), {}, Mid.GetHandle(), Layout}, "ul");
			Edit.Keep(Out.GetHandle());
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(G.Compile());
			EXPECT_EQ(G.GetCompileResult().mExecutionOrder,
			    (eastl::vector<FArdaGraphNodeHandle>{Producer.GetHandle(), Dl.GetHandle(), Ul.GetHandle()}));
			EXPECT_EQ(G.GetCompileResult().mCulledNodes, (eastl::vector<FArdaGraphNodeHandle>{Dead.GetHandle()}));
			const auto& A = G.GetNodeDescription(Dl.GetHandle()).mAccesses;
			const auto& U = G.GetNodeDescription(Ul.GetHandle()).mAccesses;
			ASSERT_EQ(A.size(), 4u);
			EXPECT_EQ(A[0].mTextureRange, (FArdaRHITextureSubresourceRange{1, 1, 1, 1, 0, 1}));
			for (size_t Row = 0; Row < 3; ++Row)
			{
				EXPECT_EQ(A[Row + 1].mBufferRange, (FArdaRHIBufferRange{512 + Row * 256, 24}));
				EXPECT_EQ(U[Row + 1].mBufferRange, (FArdaRHIBufferRange{512 + Row * 256, 24}));
			}

			// Padding cannot be read as produced texels.
			FArdaDependencyGraph PadG;
			FArdaGraphEdit PadE(PadG);
			FArdaRHITextureDesc PT;
			PT.mWidth = PT.mHeight = 4;
			PT.mFormat = EArdaRHIFormat::R32UInt;
			const auto PTex = AllocateTexture(PadE, PT, "t").GetHandle();
			WriteTransferTexture(PadE, {PadE.UseTexture(PTex)}, "p");
			FArdaRHIBufferDesc PB;
			PB.mByteSize = 1024;
			const auto PBuf = AllocateBuffer(PadE, PB, "b").GetHandle();
			ASSERT_TRUE(TextureToBuffer(PadE, {PTex, {}, PBuf, {0, 256}}, "d"));
			ASSERT_TRUE(
			    ReadbackBuffer(PadE, {PadE.UseBuffer(PBuf), eastl::make_shared<eastl::vector<uint8_t>>()}, "r"));
			ASSERT_TRUE(PadE.Commit());
			EXPECT_FALSE(PadG.Compile());

			// Padded 3D volume declares only copied rows.
			FArdaDependencyGraph VolG;
			FArdaGraphEdit VolE(VolG);
			FArdaRHITextureDesc VT;
			VT.mWidth = 255;
			VT.mHeight = VT.mDepth = 64;
			VT.mDimension = EArdaRHITextureDimension::Texture3D;
			VT.mFormat = EArdaRHIFormat::R32UInt;
			const auto VSrc = AllocateTexture(VolE, VT, "s").GetHandle();
			const auto VOut = AllocateTexture(VolE, VT, "o").GetHandle();
			WriteTransferTexture(VolE, {VolE.UseTexture(VSrc)}, "p");
			constexpr uint64_t Rows = 64 * 64;
			FArdaRHIBufferDesc VB;
			VB.mByteSize = 1024 * Rows;
			const auto VBuf = AllocateBuffer(VolE, VB, "b").GetHandle();
			const auto VDl = TextureToBuffer(VolE, {VSrc, {}, VBuf, {0, 1024}}, "d");
			ASSERT_TRUE(BufferToTexture(VolE, {VOut, {}, VBuf, {0, 1024}}, "u"));
			VolE.Keep(VOut);
			ASSERT_TRUE(VolE.Commit());
			ASSERT_TRUE(VolG.Compile());
			const auto& VA = VolG.GetNodeDescription(VDl.GetHandle()).mAccesses;
			ASSERT_EQ(VA.size(), Rows + 1);
			EXPECT_EQ(VA.back().mBufferRange, (FArdaRHIBufferRange{1024 * (Rows - 1), 1020}));
		}
	}

	TEST(ArdaMemoryTextures, ValidatesHandlesSlicesFormatsDimensionClassesFootprintsAndClearRanges)
	{
		// Invalid handles (null/stale/foreign/buffer) & packed size / slice bounds.
		{
			FArdaDependencyGraph Graph, Other;
			FArdaGraphEdit Abandoned(Graph);
			const auto Stale = MakeTestTexture(Abandoned, "stale");
			ASSERT_TRUE(Abandoned.Cancel());
			FArdaGraphEdit Edit(Graph), OtherEdit(Other);
			auto Desc = MakeTextureDesc();
			Desc.mMipLevels = 2;
			const auto Valid = MakeTestTexture(Edit, "valid", Desc);
			const auto Foreign = MakeTestTexture(OtherEdit, "foreign");
			FArdaRHIBufferDesc B;
			B.mByteSize = 256;
			const auto Buf = AllocateBuffer(Edit, B, "buf");
			auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
			ASSERT_TRUE(Edit.Commit());
			for (const auto Bad :
			    {FArdaDependencyResourceHandle{}, Stale.GetHandle(), Foreign.GetHandle(), Buf.GetHandle()})
			{
				ExpectRejectedOp(Graph,
				    UploadTexture,
				    FArdaMemoryUploadTextureParameters{Bad, MakePatternBytes(84)},
				    "u");
				ExpectRejectedOp(Graph, ReadbackTexture, FArdaMemoryReadbackTextureParameters{Bad, Bytes}, "r");
				ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{Bad, Valid}, "cs");
				ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{Valid, Bad}, "cd");
				ExpectRejectedOp(Graph, ClearTexture, FArdaMemoryClearTextureParameters{Bad}, "cl");
			}
			ExpectRejectedOp(Graph, UploadTexture, FArdaMemoryUploadTextureParameters{Valid, {}}, "empty");
			ExpectRejectedOp(Graph,
			    UploadTexture,
			    FArdaMemoryUploadTextureParameters{Valid, MakePatternBytes(83)},
			    "short");
			ExpectRejectedOp(Graph,
			    UploadTexture,
			    FArdaMemoryUploadTextureParameters{Valid, MakePatternBytes(85)},
			    "long");
			ExpectRejectedOp(Graph, ReadbackTexture, FArdaMemoryReadbackTextureParameters{Valid, {}}, "null");
			for (uint32_t Case = 0; Case < 8; ++Case)
			{
				FArdaRHITextureSlice S;
				switch (Case)
				{
				case 0:
					S.mX = Desc.mWidth;
					break;
				case 1:
					S.mY = Desc.mHeight;
					break;
				case 2:
					S.mWidth = 0;
					break;
				case 3:
					S.mX = 2;
					S.mWidth = 6;
					break;
				case 4:
					S.mMipLevel = Desc.mMipLevels;
					break;
				case 5:
					S.mArraySlice = 1;
					break;
				case 6:
					S.mPlane = 1;
					break;
				case 7:
					S.mX = std::numeric_limits<uint32_t>::max();
					S.mWidth = 2;
					break;
				}
				ExpectRejectedOp(Graph,
				    UploadTexture,
				    FArdaMemoryUploadTextureParameters{Valid, MakePatternBytes(84), S},
				    "su");
				ExpectRejectedOp(Graph, ReadbackTexture, FArdaMemoryReadbackTextureParameters{Valid, Bytes, S}, "sr");
			}
			FArdaRHITextureSlice Mip;
			Mip.mMipLevel = 1;
			FArdaGraphEdit Ops(Graph);
			ASSERT_TRUE(UploadTexture(Ops, {Valid, MakePatternBytes(12), Mip}, "mip"));
			ASSERT_TRUE(Ops.Commit());
			ExpectRejectedOp(Graph,
			    UploadTexture,
			    FArdaMemoryUploadTextureParameters{Valid, eastl::vector<uint8_t>(12, 0), Mip},
			    "mip");
			ASSERT_TRUE(OtherEdit.Cancel());
		}

		// Depth, MSAA, and compressed host transfers rejected; Copy format/extent/dimension class checks.
		{
			FArdaDependencyGraph Graph;
			auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
			for (uint32_t Case = 0; Case < 3; ++Case)
			{
				auto Desc = MakeTextureDesc(4, 4);
				if (Case == 0)
				{
					Desc.mFormat = EArdaRHIFormat::D32;
					Desc.mUsage = EArdaRHITextureUsage::DepthStencil;
				}
				else if (Case == 1)
				{
					Desc.mSampleCount = 4;
					Desc.mDimension = EArdaRHITextureDimension::Texture2DMS;
				}
				else
				{
					Desc.mFormat = EArdaRHIFormat::BC1UNorm;
				}
				FArdaGraphEdit Edit(Graph);
				const auto Tex = MakeTestTexture(Edit, ("u" + std::to_string(Case)).c_str(), Desc);
				ASSERT_TRUE(Edit.Commit());
				ExpectRejectedOp(Graph,
				    UploadTexture,
				    FArdaMemoryUploadTextureParameters{Tex, MakePatternBytes(64)},
				    "u");
				ExpectRejectedOp(Graph, ReadbackTexture, FArdaMemoryReadbackTextureParameters{Tex, Bytes}, "r");
			}
		}
		{
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			auto Desc = MakeTextureDesc(8, 4);
			Desc.mDimension = EArdaRHITextureDimension::Texture2DArray;
			Desc.mArraySize = 2;
			const auto Src = MakeTestTexture(Edit, "src", Desc);
			const auto Dst = MakeTestTexture(Edit, "dst", Desc);
			Desc.mFormat = EArdaRHIFormat::R32Float;
			const auto DiffFmt = MakeTestTexture(Edit, "fmt", Desc);
			auto D1 = MakeTextureDesc(8, 1);
			const auto T2D = MakeTestTexture(Edit, "2d", D1);
			D1.mDimension = EArdaRHITextureDimension::Texture1D;
			const auto T1D = MakeTestTexture(Edit, "1d", D1);
			D1.mDimension = EArdaRHITextureDimension::Texture3D;
			const auto T3D = MakeTestTexture(Edit, "3d", D1);
			ASSERT_TRUE(Edit.Commit());
			ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{Src, Src}, "self");
			ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{Src, DiffFmt}, "fmt");
			FArdaRHITextureSlice Reg, Small, Past;
			Reg.mWidth = Reg.mHeight = 2;
			Small = Reg;
			Small.mWidth = 1;
			Past = Reg;
			Past.mX = 7;
			ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{Src, Dst, Reg, Small}, "ext");
			ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{Src, Dst, Past, Reg}, "so");
			ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{Src, Dst, Reg, Past}, "do");
			ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{T1D, T2D}, "12");
			ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{T2D, T1D}, "21");
			ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{T2D, T3D}, "23");
			ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{T3D, T2D}, "32");
			ExpectRejectedOp(Graph, CopyTexture, FArdaMemoryCopyTextureParameters{T1D, T3D}, "13");
			FArdaRHITextureSlice Layer;
			Layer.mArraySlice = 1;
			FArdaGraphEdit Ops(Graph);
			const auto Copy = CopyTexture(Ops, {Src, Src, {}, Layer}, "layers");
			ASSERT_TRUE(Copy);
			EXPECT_NE(CopyTexture(Ops, {Src, Src, {}, Layer}).GetHandle(), Copy.GetHandle());
			ASSERT_TRUE(Ops.Cancel());
		}

		// Footprints (2D, RGB32F 3-component alignment, 3D volume) & ClearTexture validation.
		{
			auto Desc = MakeTextureDesc(13, 7);
			Desc.mUsage = EArdaRHITextureUsage::None;
			const auto Color = GetArdaRHITextureBufferFootprint(Desc, {});
			ASSERT_TRUE(Color);
			EXPECT_EQ(Color.mValue.mLayout.mRowPitch, 256u);
			EXPECT_EQ(Color.mValue.mRowBytes, 52u);
			EXPECT_EQ(Color.mValue.mByteSize, 1588u);
			Desc.mFormat = EArdaRHIFormat::RGB32Float;
			const auto Rgb = GetArdaRHITextureBufferFootprint(Desc, {});
			ASSERT_TRUE(Rgb);
			EXPECT_EQ(Rgb.mValue.mLayout.mRowPitch, 768u);
			EXPECT_EQ(Rgb.mValue.mByteSize, 4764u);
			Desc.mFormat = EArdaRHIFormat::RGBA8UNorm;
			Desc.mDimension = EArdaRHITextureDimension::Texture3D;
			Desc.mDepth = 3;
			const auto Vol = GetArdaRHITextureBufferFootprint(Desc, {});
			ASSERT_TRUE(Vol);
			EXPECT_EQ(Vol.mValue.mRowCount, 21u);
			EXPECT_EQ(Vol.mValue.mByteSize, 5172u);

			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			auto C = MakeTextureDesc(8, 4);
			C.mUsage = EArdaRHITextureUsage::ShaderResource;
			const auto NoRt = MakeTestTexture(Edit, "nort", C);
			C.mUsage = EArdaRHITextureUsage::RenderTarget;
			C.mFormat = EArdaRHIFormat::RGBA8UInt;
			const auto IntTex = MakeTestTexture(Edit, "int", C);
			C.mFormat = EArdaRHIFormat::RGBA8UNorm;
			C.mDimension = EArdaRHITextureDimension::Texture2DArray;
			C.mArraySize = C.mMipLevels = 2;
			const auto Target = MakeTestTexture(Edit, "target", C);
			ASSERT_TRUE(Edit.Commit());
			ExpectRejectedOp(Graph, ClearTexture, FArdaMemoryClearTextureParameters{NoRt}, "nort");
			ExpectRejectedOp(Graph, ClearTexture, FArdaMemoryClearTextureParameters{IntTex}, "int");
			for (uint32_t Case = 0; Case < 7; ++Case)
			{
				FArdaRHITextureSubresourceRange R;
				switch (Case)
				{
				case 0:
					R.mMipLevelCount = 0;
					break;
				case 1:
					R.mArraySliceCount = 0;
					break;
				case 2:
					R.mBaseMipLevel = 2;
					break;
				case 3:
					R.mBaseArraySlice = 2;
					break;
				case 4:
					R.mBaseMipLevel = 1;
					R.mMipLevelCount = 2;
					break;
				case 5:
					R.mBaseArraySlice = 1;
					R.mArraySliceCount = 2;
					break;
				case 6:
					R.mBasePlane = 1;
					break;
				}
				ExpectRejectedOp(Graph, ClearTexture, FArdaMemoryClearTextureParameters{Target, {}, R}, "rng");
			}
			FArdaGraphEdit Ops(Graph);
			ASSERT_TRUE(ClearTexture(Ops, {Target, {1, 0, 0, 1}}, "ok"));
			ASSERT_TRUE(Ops.Cancel());
		}
	}

	// ================================
	// Acceleration structure graph & memory-planner CPU tests
	// ================================

	TEST(ArdaDependencyGraphAccelerationStructure, ImportsOrderingRebuildsValidationAndMemoryPlanning)
	{
		// Imports retain storage, reject null & duplicate physical handles, and count external bytes.
		{
			int Id = 0;
			const auto First = MakeFakeTestAS(&Id);
			const auto Alias = MakeFakeTestAS(&Id);
			FArdaDependencyGraph Graph;
			{
				FArdaGraphEdit E(Graph);
				EXPECT_FALSE(BindAccelerationStructure(E, {}, "null"));
				EXPECT_FALSE(E.Commit());
			}
			{
				FArdaGraphEdit E(Graph);
				const auto Imp = BindAccelerationStructure(E, First, "BLAS");
				ASSERT_TRUE(Imp);
				EXPECT_EQ(Graph.FindResource(Imp.GetHandle())->mExternalAccelerationStructure, First);
				ASSERT_TRUE(E.Commit());
			}
			{
				FArdaGraphEdit E(Graph);
				EXPECT_FALSE(BindAccelerationStructure(E, Alias, "alias"));
				EXPECT_FALSE(E.Commit());
			}
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mAllocatedBytes, 131072u);
		}

		// Automatic build->reader ordering, graphics queue ownership, and repeated rebuild hazard tracking.
		for (const bool bReadWrite : {false, true})
		{
			int Id = 0;
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Res = BindAccelerationStructure(Edit, MakeFakeTestAS(&Id), "BLAS");
			FArdaInductorOptions Opts;
			Opts.mMinimumAsyncChain = Opts.mMinimumAsyncSlack = 1;
			ASSERT_TRUE(Edit.SetOptions(Opts));
			const FArdaASParameters Read{Res.GetHandle(),
			    EArdaDependencyAccess::Read,
			    EArdaRHIResourceState::AccelStructRead};
			const FArdaASParameters Write{Res.GetHandle(),
			    EArdaDependencyAccess::Write,
			    EArdaRHIResourceState::AccelStructWrite};
			const FArdaASParameters Update{Res.GetHandle(),
			    bReadWrite ? EArdaDependencyAccess::ReadWrite : EArdaDependencyAccess::Write,
			    EArdaRHIResourceState::AccelStructWrite};
			const auto Initial = ASCompute(Edit, Read, "initial");
			const auto First = ASCompute(Edit, Write, "first");
			const auto Before = ASCompute(Edit, Read, "before");
			const auto Second = ASCompute(Edit, Update, "second");
			const auto After = ASCompute(Edit, Read, "after");
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mExecutionOrder,
			    (eastl::vector<FArdaGraphNodeHandle>{Initial.GetHandle(),
			        First.GetHandle(),
			        Before.GetHandle(),
			        Second.GetHandle(),
			        After.GetHandle()}));
			EXPECT_FALSE(Graph.GetTopology().FindEdge(First.GetHandle(), After.GetHandle()));
			const auto Rebuild = Graph.GetTopology().FindEdge(First.GetHandle(), Second.GetHandle());
			ASSERT_TRUE(Rebuild);
			EXPECT_TRUE(Graph.GetTopology().TryGetEdge(Rebuild)->mPayload.mbHazard);
			EXPECT_EQ(Graph.GetTopology().TryGetEdge(Rebuild)->mPayload.mbResource, bReadWrite);
			for (const auto Q : Graph.GetCompileResult().mQueues)
			{
				EXPECT_EQ(Q, EArdaRHIQueueType::Graphics);
			}
		}

		// Rejects buffer ranges, non-AS states, and copy queues.
		for (uint32_t Case = 0; Case < 3; ++Case)
		{
			int Id = 0;
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			const auto Res = BindAccelerationStructure(Edit, MakeFakeTestAS(&Id), "BLAS");
			FArdaASParameters P{Res.GetHandle()};
			if (Case == 0)
			{
				P.mRange.mByteSize = 256;
			}
			else if (Case == 1)
			{
				P.mState = EArdaRHIResourceState::ShaderResource;
			}
			ASSERT_TRUE(Case == 2 ? ASCopy(Edit, P, "bad") : ASCompute(Edit, P, "bad"));
			ASSERT_TRUE(Edit.Commit());
			EXPECT_FALSE(Graph.Compile());
		}

		// Memory planner: shared frame pools, deduplicated retained geometry, and unknown-size hard cap rejection.
		{
			int AsId = 0, BufId = 0;
			FArdaMemoryRequest Req;
			Req.mKind = EArdaMemoryKind::AccelerationStructure;
			Req.mExternalAccelerationStructure = MakeFakeTestAS(&AsId);
			Req.mRequirements = {65536, 256, 1};
			FArdaMemoryOptions Opts;
			Opts.mFrameCount = 3;
			Opts.mBudgetBytes = 131072;
			auto Plan = PlanArdaMemory({Req}, Opts);
			ASSERT_TRUE(Plan);
			EXPECT_EQ(Plan.mValue.mExternalBytes, 131072u);
			EXPECT_EQ(Plan.mValue.mOwnedBytes, 0u);
			--Opts.mBudgetBytes;
			EXPECT_FALSE(PlanArdaMemory({Req}, Opts));

			const auto KnownIn = MakeFakeASInput(&BufId, true);
			Req.mExternalAccelerationStructure = MakeFakeTestAS(&AsId, KnownIn);
			Opts.mBudgetBytes = 196608;
			Plan = PlanArdaMemory({Req}, Opts);
			ASSERT_TRUE(Plan);
			EXPECT_EQ(Plan.mValue.mExternalBytes, 196608u);
			FArdaMemoryRequest BufReq;
			BufReq.mIdentifier = 1;
			BufReq.mExternalBuffer = KnownIn;
			BufReq.mBufferDesc = KnownIn->GetDesc();
			BufReq.mRequirements = {65536, 256, 1};
			EXPECT_EQ(PlanArdaMemory({Req, BufReq}, Opts).mValue.mExternalBytes, 196608u);

			const auto UnknownIn = MakeFakeASInput(&BufId, false);
			const auto UnknownAs = MakeFakeTestAS(&AsId, UnknownIn);
			Req.mExternalAccelerationStructure = UnknownAs;
			Opts.mBudgetBytes = 1ull << 30;
			EXPECT_EQ(PlanArdaMemory({Req}, Opts).mStatus.mCode, EArdaRHIResult::Unsupported);
			Opts.mBudgetBytes = UINT64_MAX;
			EXPECT_TRUE(PlanArdaMemory({Req}, Opts));
			FArdaDependencyGraph Graph;
			FArdaGraphEdit Edit(Graph);
			ASSERT_TRUE(BindAccelerationStructure(Edit, UnknownAs, "AS"));
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mAllocatedBytes, 131072u + 256u);
		}
	}

	// ================================
	// GPU texture memory & failure-recovery tests
	// ================================

	class FArdaMemoryTexturesGpu : public FArdaTestBackendFixture
	{
	};

	TEST_P(FArdaMemoryTexturesGpu, RoundTripsShapesPartialsClearsSelfLayerConstantsAndFailureRecovery)
	{
		// All 6 texture shapes (2D, mip, 2DArray, 3D, 1D, Cube) roundtrip and publish only on Wait().
		for (uint32_t Shape = 0; Shape < 6; ++Shape)
		{
			SCOPED_TRACE(Shape);
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			FArdaInductorOptions Opts;
			Opts.mFramesInFlight = 2;
			ASSERT_TRUE(Edit.SetOptions(Opts));
			auto Desc = MakeTextureDesc();
			FArdaRHITextureSlice Slice;
			size_t ByteCount = 7 * 3 * 4;
			if (Shape == 1)
			{
				Desc.mMipLevels = 2;
				Slice.mMipLevel = 1;
				ByteCount = 12;
			}
			else if (Shape == 2)
			{
				Desc.mDimension = EArdaRHITextureDimension::Texture2DArray;
				Desc.mArraySize = 3;
				Slice.mArraySlice = 2;
			}
			else if (Shape == 3)
			{
				Desc.mDimension = EArdaRHITextureDimension::Texture3D;
				Desc.mDepth = 3;
				ByteCount *= 3;
			}
			else if (Shape == 4)
			{
				Desc.mDimension = EArdaRHITextureDimension::Texture1D;
				Desc.mWidth = 13;
				Desc.mHeight = 1;
				Desc.mFormat = EArdaRHIFormat::R8UNorm;
				ByteCount = 13;
			}
			else if (Shape == 5)
			{
				Desc.mDimension = EArdaRHITextureDimension::TextureCube;
				Desc.mWidth = Desc.mHeight = 3;
				Desc.mArraySize = 6;
				Slice.mArraySlice = 5;
				ByteCount = 36;
			}
			const auto Src = MakeTestTexture(Edit, "src", Desc);
			const auto Dst = MakeTestTexture(Edit, "dst", Desc);
			const auto Expected = MakePatternBytes(ByteCount);
			FArdaMemoryUploadTextureParameters UpParams{Src, Expected, Slice};
			ASSERT_TRUE(UploadTexture(Edit, UpParams, "up"));
			UpParams.mBytes.assign(ByteCount, 255);
			ASSERT_TRUE(CopyTexture(Edit, {Src, Dst, Slice, Slice}, "cp"));
			auto Bytes = eastl::make_shared<eastl::vector<uint8_t>>();
			ASSERT_TRUE(ReadbackTexture(Edit, {Dst, Bytes, Slice}, "rb"));
			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			EXPECT_EQ(Graph.GetCompileResult().mWorkspaceResourceIds.size(), 2u);
			for (uint32_t Frame = 0; Frame < 2; ++Frame)
			{
				*Bytes = {254};
				const auto Sub = Graph.Submit();
				ASSERT_TRUE(Sub);
				ASSERT_TRUE(mDevice->WaitForIdle());
				EXPECT_EQ(*Bytes, (eastl::vector<uint8_t>{254}));
				ASSERT_TRUE(Graph.Wait(Sub.mValue).mStatus);
				EXPECT_EQ(*Bytes, Expected);
			}
		}

		// Partial uploads/copies, selective subresource clear, same-texture layer copy, and constant buffer copy.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);

			// Partial texture patch
			const auto PDest = MakeTestTexture(Edit, "pdest", MakeTextureDesc(7, 5));
			const auto PSrc = MakeTestTexture(Edit, "psrc", MakeTextureDesc(3, 3));
			ASSERT_TRUE(UploadTexture(Edit, {PDest, eastl::vector<uint8_t>(7 * 5 * 4, 17)}, "pinit"));
			const auto PSrcBytes = MakePatternBytes(3 * 3 * 4);
			ASSERT_TRUE(UploadTexture(Edit, {PSrc, PSrcBytes}, "psrc_up"));
			FArdaRHITextureSlice UpSlice;
			UpSlice.mX = UpSlice.mY = 1;
			UpSlice.mWidth = UpSlice.mHeight = 2;
			const auto PatchBytes = MakePatternBytes(16);
			ASSERT_TRUE(UploadTexture(Edit, {PDest, PatchBytes, UpSlice}, "ppatch"));
			FArdaRHITextureSlice DstSlice = UpSlice;
			DstSlice.mX = 4;
			DstSlice.mY = 3;
			ASSERT_TRUE(CopyTexture(Edit, {PSrc, PDest, UpSlice, DstSlice}, "pcopy"));
			auto FullBytes = eastl::make_shared<eastl::vector<uint8_t>>();
			auto RegionBytes = eastl::make_shared<eastl::vector<uint8_t>>();
			ASSERT_TRUE(ReadbackTexture(Edit, {PDest, FullBytes}, "pfull"));
			ASSERT_TRUE(ReadbackTexture(Edit, {PDest, RegionBytes, DstSlice}, "preg"));

			// Selective mip/array clear
			auto ClearDesc = MakeTextureDesc(8, 4);
			ClearDesc.mUsage = EArdaRHITextureUsage::RenderTarget;
			ClearDesc.mDimension = EArdaRHITextureDimension::Texture2DArray;
			ClearDesc.mMipLevels = ClearDesc.mArraySize = 2;
			const auto ClearTex = MakeTestTexture(Edit, "ctex", ClearDesc);
			ASSERT_TRUE(ClearTexture(Edit, {ClearTex, {1, 0, 0, 1}}, "cred"));
			ASSERT_TRUE(ClearTexture(Edit, {ClearTex, {0, 1, 0, 1}, {1, 1, 1, 1, 0, 1}}, "cgreen"));
			eastl::vector<eastl::shared_ptr<eastl::vector<uint8_t>>> ClearOuts;
			for (uint32_t L = 0; L < 2; ++L)
			{
				for (uint32_t M = 0; M < 2; ++M)
				{
					FArdaRHITextureSlice S;
					S.mArraySlice = L;
					S.mMipLevel = M;
					auto B = eastl::make_shared<eastl::vector<uint8_t>>();
					ASSERT_TRUE(ReadbackTexture(Edit, {ClearTex, B, S}, ("cr" + std::to_string(L * 2 + M)).c_str()));
					ClearOuts.push_back(B);
				}
			}

			// Array layer-to-layer copy & constant buffer roundtrip
			auto ArrDesc = MakeTextureDesc();
			ArrDesc.mDimension = EArdaRHITextureDimension::Texture2DArray;
			ArrDesc.mArraySize = 2;
			const auto ArrTex = MakeTestTexture(Edit, "arr", ArrDesc);
			const auto ArrExpected = MakePatternBytes(84);
			ASSERT_TRUE(UploadTexture(Edit, {ArrTex, ArrExpected}, "arr_up"));
			FArdaRHITextureSlice L1;
			L1.mArraySlice = 1;
			ASSERT_TRUE(CopyTexture(Edit, {ArrTex, ArrTex, {}, L1}, "arr_cp"));
			auto ArrOut = eastl::make_shared<eastl::vector<uint8_t>>();
			ASSERT_TRUE(ReadbackTexture(Edit, {ArrTex, ArrOut, L1}, "arr_rb"));

			FArdaRHIBufferDesc CbDesc;
			CbDesc.mByteSize = 256;
			CbDesc.mUsage = EArdaRHIBufferUsage::Constant;
			const auto CbSrc = AllocateBuffer(Edit, CbDesc, "cbs");
			const auto CbDst = AllocateBuffer(Edit, CbDesc, "cbd");
			const auto CbExpected = MakePatternBytes(256);
			ASSERT_TRUE(UploadBuffer(Edit, {CbSrc.GetHandle(), CbExpected}, "cbu"));
			ASSERT_TRUE(CopyBuffer(Edit, {CbSrc.GetHandle(), CbDst.GetHandle()}, "cbc"));
			auto CbOut = eastl::make_shared<eastl::vector<uint8_t>>();
			ASSERT_TRUE(ReadbackBuffer(Edit, {CbDst.GetHandle(), CbOut}, "cbr"));

			ASSERT_TRUE(Edit.Commit());
			ASSERT_TRUE(Graph.Compile());
			eastl::vector<uint8_t> ExpectedFull(7 * 5 * 4, 17), ExpectedReg;
			for (uint32_t Y = 0; Y < 2; ++Y)
			{
				for (uint32_t X = 0; X < 2; ++X)
				{
					for (uint32_t C = 0; C < 4; ++C)
					{
						ExpectedFull[((Y + 1) * 7 + X + 1) * 4 + C] = PatchBytes[(Y * 2 + X) * 4 + C];
						const auto B = PSrcBytes[((Y + 1) * 3 + X + 1) * 4 + C];
						ExpectedFull[((Y + 3) * 7 + X + 4) * 4 + C] = B;
						ExpectedReg.push_back(B);
					}
				}
			}
			for (uint32_t Frame = 0; Frame < 2; ++Frame)
			{
				ASSERT_TRUE(Graph.Execute().mStatus);
				EXPECT_EQ(*FullBytes, ExpectedFull);
				EXPECT_EQ(*RegionBytes, ExpectedReg);
				EXPECT_EQ(*ArrOut, ArrExpected);
				EXPECT_EQ(*CbOut, CbExpected);
				for (size_t I = 0; I < 4; ++I)
				{
					ASSERT_EQ(ClearOuts[I]->size(), I % 2 == 0 ? 128u : 32u);
					for (size_t B = 0; B < ClearOuts[I]->size(); B += 4)
					{
						EXPECT_EQ((*ClearOuts[I])[B], I == 3 ? 0 : 255);
						EXPECT_EQ((*ClearOuts[I])[B + 1], I == 3 ? 255 : 0);
					}
				}
			}
		}

		// Failed recording clears both texture & buffer readbacks and permits clean rebuild + rerun.
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaInductorOptions Opts;
			Opts.mbEnableCopyQueue = false;
			const auto TexExp = MakePatternBytes(84);
			const auto BufExp = MakePatternBytes(32);
			auto TexBytes = eastl::make_shared<eastl::vector<uint8_t>>();
			auto BufBytes = eastl::make_shared<eastl::vector<uint8_t>>();
			{
				FArdaGraphEdit Edit(Graph);
				ASSERT_TRUE(Edit.SetOptions(Opts));
				const auto Tex = MakeTestTexture(Edit, "tex");
				ASSERT_TRUE(UploadTexture(Edit, {Tex, TexExp}, "ut"));
				const auto Buf = UploadBuffer(Edit, {{}, BufExp}, "ub").GetBuffer();
				const auto Tr = ReadbackTexture(Edit, {Tex, TexBytes}, "rt");
				const auto Br = ReadbackBuffer(Edit, {Buf, BufBytes}, "rb");
				const auto Fail = FailMemoryRecording(Edit, {}, "fail");
				ASSERT_TRUE(Edit.Order(Tr, Fail));
				ASSERT_TRUE(Edit.Order(Br, Fail));
				ASSERT_TRUE(Edit.Commit());
			}
			ASSERT_TRUE(Graph.Compile());
			*TexBytes = {253};
			*BufBytes = {254};
			const auto Failed = Graph.Execute();
			EXPECT_FALSE(Failed.mStatus);
			EXPECT_EQ(Failed.mSubmittedCommandListCount, 0u);
			EXPECT_TRUE(TexBytes->empty());
			EXPECT_TRUE(BufBytes->empty());
			{
				FArdaGraphEdit Edit(Graph);
				ASSERT_TRUE(Edit.SetOptions(Opts));
				const auto Tex = MakeTestTexture(Edit, "tex");
				ASSERT_TRUE(UploadTexture(Edit, {Tex, TexExp}, "ut"));
				const auto Buf = UploadBuffer(Edit, {{}, BufExp}, "ub").GetBuffer();
				ASSERT_TRUE(ReadbackTexture(Edit, {Tex, TexBytes}, "rt"));
				ASSERT_TRUE(ReadbackBuffer(Edit, {Buf, BufBytes}, "rb"));
				ASSERT_TRUE(Edit.Commit());
			}
			ASSERT_TRUE(Graph.Compile());
			ASSERT_TRUE(Graph.Execute().mStatus);
			EXPECT_EQ(*TexBytes, TexExp);
			EXPECT_EQ(*BufBytes, BufExp);
		}
	}

	// ================================
	// GPU acceleration-structure clone & compaction tests
	// ================================

	class FArdaMemoryAccelerationStructuresGpu : public FArdaTestBackendFixture
	{
	protected:
		void SetUp() override
		{
			FArdaTestBackendFixture::SetUp();
			if (!mDevice)
			{
				return;
			}
			const auto Features = mDevice->GetFeatures();
			if (!Features->Supports("ray-tracing.acceleration-structure") ||
			    !Features->Supports("ray-tracing.bottom-level-acceleration-structure") ||
			    !Features->Supports("ray-tracing.top-level-acceleration-structure") ||
			    !Features->Supports("ray-tracing.acceleration-structure-compaction"))
			{
				GTEST_SKIP() << "Native BLAS/TLAS compaction unavailable";
			}
			FArdaRHIBufferDesc Verts;
			Verts.mByteSize = sizeof(mVertices);
			Verts.mUsage = EArdaRHIBufferUsage::Vertex | EArdaRHIBufferUsage::AccelStructBuildInput;
			Verts.mCpuAccess = EArdaRHICpuAccess::Write;
			Verts.mInitialState = EArdaRHIResourceState::AccelStructBuildInput;
			const auto Buf = mDevice->CreateBuffer(Verts);
			ASSERT_TRUE(Buf);
			mVertexBuffer = Buf.mValue;
			FArdaRHIRayTracingGeometryDesc Geom;
			Geom.mType = EArdaRHIRayTracingGeometryType::Triangles;
			Geom.mFlags = EArdaRHIRayTracingGeometryFlags::Opaque;
			Geom.mVertexOrAABBBuffer = mVertexBuffer;
			Geom.mVertexFormat = EArdaRHIFormat::RGB32Float;
			Geom.mVertexOrAABBCount = 3;
			Geom.mStride = sizeof(float) * 3;
			mBlasDesc.mBottomLevelGeometries = {Geom};
			mBlasDesc.mBuildFlags = EArdaRHIAccelStructBuildFlags::AllowCompaction |
			    EArdaRHIAccelStructBuildFlags::AllowUpdate | EArdaRHIAccelStructBuildFlags::PreferFastTrace;
			mTlasDesc.mbTopLevel = true;
			mTlasDesc.mTopLevelMaxInstances = 1;
			mTlasDesc.mBuildFlags = mBlasDesc.mBuildFlags;
		}

		void TearDown() override
		{
			mBlasDesc.mBottomLevelGeometries.clear();
			mVertexBuffer.Reset();
			FArdaTestBackendFixture::TearDown();
		}

		FArdaRHIAccelStructRef CreateAS(const FArdaRHIAccelStructDesc& Desc)
		{
			const auto Res = mDevice->CreateAccelStruct(Desc);
			EXPECT_TRUE(Res) << Res.mStatus.mMessage.c_str();
			return Res.mValue;
		}

		void BuildAS(const FArdaRHIAccelStructRef& Blas, const FArdaRHIAccelStructRef& Tlas = {})
		{
			ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
			    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
			    {
				    if (auto S = Cmd.WriteBuffer(*mVertexBuffer, mVertices, sizeof(mVertices)); !S)
				    {
					    return S;
				    }
				    if (auto S = Cmd.BuildBottomLevelAccelStruct(*Blas,
				            mBlasDesc.mBottomLevelGeometries,
				            mBlasDesc.mBuildFlags);
				        !S)
				    {
					    return S;
				    }
				    if (Tlas)
				    {
					    FArdaRHIRayTracingInstanceDesc Inst;
					    Inst.mBottomLevelAccelStruct = Blas;
					    return Cmd.BuildTopLevelAccelStruct(*Tlas, {Inst}, mTlasDesc.mBuildFlags);
				    }
				    return {};
			    }));
		}

		void BuildTlas(const FArdaRHIAccelStructRef& Tlas, const FArdaRHIAccelStructRef& Blas)
		{
			ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
			    [&](IArdaRHICommandList& Cmd)
			    {
				    FArdaRHIRayTracingInstanceDesc Inst;
				    Inst.mBottomLevelAccelStruct = Blas;
				    return Cmd.BuildTopLevelAccelStruct(*Tlas, {Inst}, mTlasDesc.mBuildFlags);
			    }));
		}

		void TraceTlas(const FArdaRHIAccelStructRef& Tlas)
		{
			static const std::string Source =
			    (std::filesystem::path(ARDA_BACKEND_TEST_SHADER_SOURCE_DIR) / "ArdaComputeConformance.hlsl").string();
			static FArdaShaderTypeRegistration Reg("ArdaMemoryInlineRayQuery",
			    Source.c_str(),
			    "ArdaMemoryInlineRayQuery",
			    "InlineRayQueryCS",
			    EArdaRHIShaderStage::Compute,
			    nullptr);
			ASSERT_TRUE(FArdaShaderTypeRegistration::CommitAll());
			const auto Prev = GetShaderCompilerConfiguration();
			auto Cfg = Prev;
			Cfg.mbCompileMissingArtifacts = Cfg.mbCompileOutdatedArtifacts = true;
			Cfg.mCommonArguments = {"-T", "cs_6_6", "-HV", "2021", "-enable-16bit-types"};
			ConfigureShaderCompiler(Cfg);
			const auto Compiled =
			    EnsureRegisteredShaderArtifact(Reg.GetType(), GetParam(), 0, ARDA_BACKEND_TEST_SHADER_DIR);
			ConfigureShaderCompiler(Prev);
			ASSERT_TRUE(Compiled);

			const auto Shader = test_helpers::LoadShaderArtifact(*mDevice,
			    ARDA_BACKEND_TEST_SHADER_DIR,
			    GetParam(),
			    "ArdaMemoryInlineRayQuery",
			    "InlineRayQueryCS",
			    EArdaRHIShaderStage::Compute);
			ASSERT_TRUE(Shader);
			FArdaRHIBindingLayoutDesc LayoutDesc;
			LayoutDesc.mVisibility = EArdaRHIShaderStage::Compute;
			LayoutDesc.mItems = {{0, 1, EArdaRHIBindingType::RayTracingAccelStruct},
			    {0, 1, EArdaRHIBindingType::StructuredBufferUAV}};
			const auto Layout = mDevice->CreateBindingLayout(LayoutDesc);
			FArdaRHIBufferDesc OutDesc;
			OutDesc.mByteSize = sizeof(uint32_t) * 2;
			OutDesc.mStructureStride = sizeof(uint32_t);
			OutDesc.mUsage = EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess;
			const auto Out = mDevice->CreateBuffer(OutDesc);
			FArdaRHIBindingSetDesc SetDesc;
			SetDesc.mLayout = Layout.mValue;
			SetDesc.mItems = {{0, 0, EArdaRHIBindingType::RayTracingAccelStruct, FArdaRHIResourceRef(Tlas.Get()), {}},
			    {0, 0, EArdaRHIBindingType::StructuredBufferUAV, FArdaRHIResourceRef(Out.mValue.Get()), {}}};
			const auto Set = mDevice->CreateBindingSet(SetDesc);
			FArdaRHIComputePipelineDesc PipeDesc;
			PipeDesc.mComputeShader = Shader.mValue;
			PipeDesc.mBindingLayouts = {Layout.mValue};
			const auto Pipe = mDevice->CreateComputePipeline(PipeDesc);
			ASSERT_TRUE(Layout && Out && Set && Pipe);

			eastl::vector<uint8_t> Readback;
			ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
			    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
			    {
				    if (auto S = Cmd.SetAccelStructState(*Tlas, EArdaRHIResourceState::AccelStructRead); !S)
				    {
					    return S;
				    }
				    if (auto S = Cmd.SetBufferState(*Out.mValue, EArdaRHIResourceState::UnorderedAccess); !S)
				    {
					    return S;
				    }
				    FArdaRHIComputeState State;
				    State.mPipeline = Pipe.mValue;
				    State.mBindings = {Set.mValue};
				    if (auto S = Cmd.SetComputeState(State); !S)
				    {
					    return S;
				    }
				    Cmd.Dispatch(2, 1, 1);
				    return Cmd.CopyBufferDeviceToHost(*Out.mValue, Readback);
			    }));
			ASSERT_EQ(Readback.size(), sizeof(uint32_t) * 2);
			uint32_t Actual[2]{};
			std::memcpy(Actual, Readback.data(), sizeof(Actual));
			EXPECT_EQ(Actual[0], 0xC105E57u);
			EXPECT_EQ(Actual[1], 0xB055u);
		}

		FArdaRHIBufferRef mVertexBuffer;
		FArdaRHIAccelStructDesc mBlasDesc, mTlasDesc;
		const float mVertices[9] = {-1.f, -1.f, 0.f, 0.f, 1.f, 0.f, 1.f, -1.f, 0.f};
	};

	TEST_P(FArdaMemoryAccelerationStructuresGpu, ClonesCompactsTracesAndHandlesUpdatedAndDiscardedState)
	{
		// Inline-query clone & compaction roundtrip for both BLAS and TLAS.
		if (mDevice->GetFeatures()->Supports("ray-tracing.inline-query"))
		{
			const auto Blas = CreateAS(mBlasDesc);
			const auto Clone1 = CreateAS(mBlasDesc);
			const auto Clone2 = CreateAS(mBlasDesc);
			const auto Tlas = CreateAS(mTlasDesc);
			const auto TlasClone = CreateAS(mTlasDesc);
			ASSERT_TRUE(Blas && Clone1 && Clone2 && Tlas && TlasClone);
			BuildAS(Blas);

			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const auto S = BindAccelerationStructure(Edit, Blas, "src");
			const auto C1 = BindAccelerationStructure(Edit, Clone1, "c1");
			const auto C2 = BindAccelerationStructure(Edit, Clone2, "c2");
			const auto Op1 = CopyAccelerationStructure(Edit, {S, C1}, "cp1");
			const auto Op2 = CopyAccelerationStructure(Edit, {C1, C2}, "cp2");
			Edit.Keep(C2.GetHandle());
			ASSERT_TRUE(Edit.Commit() && Graph.Compile());
			EXPECT_TRUE(Graph.GetTopology().IsReachable(Op1.GetHandle(), Op2.GetHandle()));
			ASSERT_TRUE(Graph.Execute().mStatus);
			EXPECT_EQ(Clone2->GetBuildState(), EArdaRHIAccelStructBuildState::Built);

			BuildTlas(Tlas, Clone2);
			{
				FArdaDependencyGraph TG(mDevice);
				FArdaGraphEdit TE(TG);
				const auto TS = BindAccelerationStructure(TE, Tlas, "tlas");
				const auto TD = BindAccelerationStructure(TE, TlasClone, "tlas_c");
				ASSERT_TRUE(CopyAccelerationStructure(TE, {TS, TD}, "cp_tlas"));
				TE.Keep(TD.GetHandle());
				ASSERT_TRUE(TE.Commit() && TG.Compile() && TG.Execute().mStatus);
				TraceTlas(TlasClone);
			}

			// Compaction + clone of compacted BLAS and TLAS.
			BuildAS(Blas, Tlas);
			for (const auto& Src : {Blas, Tlas})
			{
				const auto Size = mDevice->GetAccelStructCompactedSize(Src);
				ASSERT_TRUE(Size);
				auto Desc = Src->GetDesc();
				Desc.mResultSizeOverride = Size.mValue;
				const auto Compact = CreateAS(Desc);
				const auto CompactClone = CreateAS(Desc);
				FArdaDependencyGraph CG(mDevice);
				FArdaGraphEdit CE(CG);
				const auto I = BindAccelerationStructure(CE, Src, "i");
				const auto P = BindAccelerationStructure(CE, Compact, "p");
				const auto Q = BindAccelerationStructure(CE, CompactClone, "q");
				ASSERT_TRUE(CompactAccelerationStructure(CE, {I, P}, "compact"));
				ASSERT_TRUE(CopyAccelerationStructure(CE, {P, Q}, "clone"));
				CE.Keep(Q.GetHandle());
				ASSERT_TRUE(CE.Commit() && CG.Compile() && CG.Execute().mStatus);
				EXPECT_TRUE(Compact->IsCompacted());
				EXPECT_TRUE(CompactClone->IsCompacted());
				EXPECT_LE(mDevice->GetAccelStructCompactedSize(CompactClone).mValue, Size.mValue);
				if (Desc.mbTopLevel)
				{
					TraceTlas(CompactClone);
				}
				else
				{
					const auto Scene = CreateAS(mTlasDesc);
					BuildTlas(Scene, CompactClone);
					TraceTlas(Scene);
				}
			}
		}

		// Same-command-list update + clone, and discarded command list does not commit build state.
		{
			const auto Src = CreateAS(mBlasDesc);
			const auto Dst = CreateAS(mBlasDesc);
			BuildAS(Src);
			{
				const auto Discarded = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
				ASSERT_TRUE(Discarded && Discarded.mValue->Open());
				ASSERT_TRUE(Discarded.mValue->CopyAccelStruct(*Dst, *Src));
				ASSERT_TRUE(Discarded.mValue->Close());
			}
			EXPECT_EQ(Dst->GetBuildState(), EArdaRHIAccelStructBuildState::Unbuilt);
			EXPECT_EQ(mDevice->GetAccelStructCompactedSize(Dst).mStatus.mCode, EArdaRHIResult::InvalidState);

			ASSERT_TRUE(test_helpers::SubmitAndWait(*mDevice,
			    [&](IArdaRHICommandList& Cmd) -> FArdaRHIStatus
			    {
				    if (auto S = Cmd.BuildBottomLevelAccelStruct(*Src,
				            mBlasDesc.mBottomLevelGeometries,
				            mBlasDesc.mBuildFlags | EArdaRHIAccelStructBuildFlags::PerformUpdate);
				        !S)
				    {
					    return S;
				    }
				    if (auto S = Cmd.CopyAccelStruct(*Dst, *Src); !S)
				    {
					    return S;
				    }
				    const auto Snap = Cmd.QueryAccelStructState(*Dst);
				    EXPECT_TRUE(Snap && Snap.mValue.IsConsistent());
				    return {};
			    }));
			EXPECT_EQ(Dst->GetBuildState(), EArdaRHIAccelStructBuildState::Updated);
			EXPECT_EQ(mDevice->GetAccelStructCompactedSize(Src).mValue,
			    mDevice->GetAccelStructCompactedSize(Dst).mValue);
		}
	}

	TEST_P(FArdaMemoryAccelerationStructuresGpu, RejectsInvalidKindsFlagsUnbuiltUndersizedAndCopyQueueClones)
	{
		const auto Blas = CreateAS(mBlasDesc);
		const auto OtherBlas = CreateAS(mBlasDesc);
		const auto Tlas = CreateAS(mTlasDesc);
		auto OtherFlags = mBlasDesc;
		OtherFlags.mBuildFlags = EArdaRHIAccelStructBuildFlags::PreferFastTrace;
		const auto Incompat = CreateAS(OtherFlags);
		auto SmallDesc = mBlasDesc;
		SmallDesc.mResultSizeOverride = 1;
		const auto Small = CreateAS(SmallDesc);

		// Graph facade rejections (empty, wrong kind, self, mismatched flags, missing compact size, unbuilt compact).
		{
			FArdaDependencyGraph Graph(mDevice);
			FArdaGraphEdit Edit(Graph);
			const auto S = BindAccelerationStructure(Edit, Blas, "BLAS");
			const auto D = BindAccelerationStructure(Edit, OtherBlas, "other");
			const auto T = BindAccelerationStructure(Edit, Tlas, "TLAS");
			const auto F = BindAccelerationStructure(Edit, Incompat, "flags");
			const auto Sm = BindAccelerationStructure(Edit, Small, "small");
			FArdaRHIBufferDesc B;
			B.mByteSize = 64;
			const auto Buf = AllocateBuffer(Edit, B, "buf").GetHandle();
			ASSERT_TRUE(Edit.Commit());

			ExpectRejectedOp(Graph, CopyAccelerationStructure, FArdaMemoryCopyAccelerationStructureParameters{}, "e");
			{
				FArdaGraphEdit E(Graph);
				EXPECT_FALSE(E.UseAccelerationStructure(Buf));
			}
			ExpectRejectedOp(Graph,
			    CopyAccelerationStructure,
			    FArdaMemoryCopyAccelerationStructureParameters{S, S},
			    "s");
			ExpectRejectedOp(Graph,
			    CopyAccelerationStructure,
			    FArdaMemoryCopyAccelerationStructureParameters{S, T},
			    "k");
			ExpectRejectedOp(Graph,
			    CopyAccelerationStructure,
			    FArdaMemoryCopyAccelerationStructureParameters{S, F},
			    "f");
			ExpectRejectedOp(Graph,
			    CompactAccelerationStructure,
			    FArdaMemoryCompactAccelerationStructureParameters{S, D},
			    "nc");
			ExpectRejectedOp(Graph,
			    CompactAccelerationStructure,
			    FArdaMemoryCompactAccelerationStructureParameters{S, Sm},
			    "ub");
		}

		// Command-list rejections (unbuilt, self, undersized, copy queue) & undersized runtime compaction failure.
		const auto Cmd = mDevice->CreateCommandList(EArdaRHIQueueType::Graphics);
		ASSERT_TRUE(Cmd && Cmd.mValue->Open());
		EXPECT_EQ(Cmd.mValue->CopyAccelStruct(*OtherBlas, *Blas).mCode, EArdaRHIResult::InvalidState);
		EXPECT_EQ(Cmd.mValue->CopyAccelStruct(*Blas, *Blas).mCode, EArdaRHIResult::InvalidArgument);
		ASSERT_TRUE(Cmd.mValue->Close());

		BuildAS(Blas);
		ASSERT_TRUE(Cmd.mValue->Open());
		EXPECT_EQ(Cmd.mValue->CopyAccelStruct(*Small, *Blas).mCode, EArdaRHIResult::InvalidArgument);
		ASSERT_TRUE(Cmd.mValue->Close());
		const auto CopyCmd = mDevice->CreateCommandList(EArdaRHIQueueType::Copy);
		ASSERT_TRUE(CopyCmd && CopyCmd.mValue->Open());
		EXPECT_EQ(CopyCmd.mValue->CopyAccelStruct(*OtherBlas, *Blas).mCode, EArdaRHIResult::InvalidArgument);
		ASSERT_TRUE(CopyCmd.mValue->Close());

		FArdaDependencyGraph Graph(mDevice);
		FArdaGraphEdit Edit(Graph);
		const auto S = BindAccelerationStructure(Edit, Blas, "built");
		const auto Sm = BindAccelerationStructure(Edit, Small, "small");
		ASSERT_TRUE(CompactAccelerationStructure(Edit, {S, Sm}, "undersized"));
		Edit.Keep(Sm.GetHandle());
		ASSERT_TRUE(Edit.Commit() && Graph.Compile());
		EXPECT_EQ(Graph.Execute().mStatus.mCode, EArdaRHIResult::InvalidArgument);
		EXPECT_EQ(Small->GetBuildState(), EArdaRHIAccelStructBuildState::Unbuilt);
	}

	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaMemoryTexturesGpu);
	ARDA_INSTANTIATE_NATIVE_BACKENDS(Native, FArdaMemoryAccelerationStructuresGpu);
}

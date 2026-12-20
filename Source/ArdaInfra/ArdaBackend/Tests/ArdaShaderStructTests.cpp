#include "ArdaTestBackend.h"
#include "ArdaTestRhiHelpers.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"
#include "RHI/Shaders/ArdaShaderCompiler.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <Windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#endif

namespace
{
	using namespace arda;
	using namespace arda::test_helpers;
	using FArdaStage = EArdaRHIShaderStage;

	bool ResolveLinkedTestShaderTarget(FArdaShaderTarget& OutTarget)
	{
		if (ResolveDefaultShaderTarget(OutTarget))
		{
			return true;
		}
		const auto Runtimes = GetArdaGraphicsRuntimeRegistry().GetRuntimeDescs();
		return !Runtimes.empty() && ResolveShaderTarget(Runtimes.front().mRuntimeId.c_str(), OutTarget);
	}

	std::vector<std::string> GetProcessArguments()
	{
		std::vector<std::string> Result;
#if defined(_WIN32)
		int Count = 0;
		wchar_t** Arguments = CommandLineToArgvW(GetCommandLineW(), &Count);
		if (Arguments)
		{
			for (int I = 0; I < Count; ++I)
			{
				Result.push_back(std::filesystem::path(Arguments[I]).string());
			}
			LocalFree(Arguments);
		}
#elif defined(__linux__)
		std::ifstream Stream("/proc/self/cmdline", std::ios::binary);
		std::string Arg;
		while (std::getline(Stream, Arg, '\0'))
		{
			Result.push_back(Arg);
		}
#endif
		return Result;
	}

	std::filesystem::path GetTestExecutablePath()
	{
#if defined(_WIN32)
		std::wstring Buffer(32768, L'\0');
		Buffer.resize(GetModuleFileNameW(nullptr, Buffer.data(), static_cast<DWORD>(Buffer.size())));
		return Buffer;
#elif defined(__linux__)
		std::vector<char> Buffer(32768);
		const ssize_t Len = readlink("/proc/self/exe", Buffer.data(), Buffer.size());
		return Len > 0 ? std::filesystem::path(std::string(Buffer.data(), Len)) : std::filesystem::path{};
#else
		return {};
#endif
	}

	struct FArdaFakeDxcWorkerBootstrap
	{
		FArdaFakeDxcWorkerBootstrap()
		{
			const auto Args = GetProcessArguments();
			const auto OutArg = std::find(Args.begin(), Args.end(), "-Fo");
			if (OutArg == Args.end() || std::next(OutArg) == Args.end())
			{
				return;
			}
			std::ofstream Out(std::filesystem::path(*std::next(OutArg)), std::ios::binary | std::ios::trunc);
			Out << "fake-dxc-bytecode\n";
			for (const std::string& A : Args)
			{
				Out << '"' << A << "\" ";
			}
			Out.close();
			std::_Exit(Out ? 0 : 1);
		}
	};

	const FArdaFakeDxcWorkerBootstrap GFakeDxcWorkerBootstrap;

	ARDA_SHADER_PERMUTATION_BOOL(FArdaUseFeature, "USE_FEATURE");
	ARDA_SHADER_PERMUTATION_INT(FArdaQualityLevel, "QUALITY_LEVEL", 3);

	struct FArdaPermutationShaderPolicy
	{
		using FArdaPermutationDomain = TArdaShaderPermutationDomain<FArdaUseFeature, FArdaQualityLevel>;

		static bool ShouldCompilePermutation(const FArdaShaderPermutationParameters& P)
		{
			return (P.mPermutationId % 2u) == 0;
		}

		static void ModifyCompilationEnvironment(const FArdaShaderPermutationParameters& P,
		    FArdaShaderCompileEnvironment& Env)
		{
			Env.SetDefine("BINARY_IS_SPIRV", P.mBinaryFormat == EArdaShaderBinaryFormat::Spirv);
			Env.SetDefine("CUSTOM_VALUE", uint64_t{17});
		}
	};

	class FArdaMacroStyleShader
	{
		ARDA_DECLARE_GLOBAL_SHADER(FArdaMacroStyleShader);
		using FArdaPermutationDomain = TArdaShaderPermutationDomain<FArdaUseFeature>;

		static bool ShouldCompilePermutation(const FArdaShaderPermutationParameters&)
		{
			return true;
		}

		static void ModifyCompilationEnvironment(const FArdaShaderPermutationParameters&,
		    FArdaShaderCompileEnvironment& E)
		{
			E.SetDefine("MACRO_STYLE_HOOK", true);
		}
	};

	struct FArdaWrongHookSignatureShader
	{
		using FArdaPermutationDomain = TArdaShaderPermutationDomain<FArdaUseFeature>;

		static void ShouldCompilePermutation(const FArdaShaderPermutationParameters&)
		{
		}
	};

	static_assert(TArdaShaderPermutationTraits<FArdaMacroStyleShader>::PermutationCount == 2);
	static_assert(TArdaHasShouldCompilePermutation<FArdaMacroStyleShader>::value);
	static_assert(TArdaHasModifyCompilationEnvironment<FArdaMacroStyleShader>::value);
	static_assert(TArdaHasNamedShouldCompilePermutation<FArdaWrongHookSignatureShader>::value);
	static_assert(!TArdaHasShouldCompilePermutation<FArdaWrongHookSignatureShader>::value);

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaNestedValues)
		ARDA_SHADER_PARAMETER_VALUE(uint32_t, mMode)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaMetadataParameters)
		ARDA_SHADER_PARAMETER_STRUCT(FArdaNestedValues, mValues)
		ARDA_SHADER_TEXTURE_SRV_ARRAY(mTextures, 2, 0, 2, FArdaStage::Compute)
		ARDA_SHADER_BUFFER_UAV(mOutput, 0, 0, FArdaStage::Compute)
		ARDA_SHADER_SAMPLER(mSampler, 0, 0, FArdaStage::Compute)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaDirectParameters)
		ARDA_SHADER_BUFFER_UAV_ARRAY(mOutputs, 2, 3, 2, FArdaStage::Compute)
		ARDA_SHADER_BUFFER_UAV(mOtherOutput, 0, 0, FArdaStage::Compute)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaNestedResources)
		ARDA_SHADER_TEXTURE_SRV(mNestedTexture, 4, 2, FArdaStage::Pixel)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaNestedResourceRoot)
		ARDA_SHADER_PARAMETER_VALUE(uint32_t, mPrefix)
		ARDA_SHADER_PARAMETER_STRUCT(FArdaNestedResources, mResources)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	struct FArdaPushPayload
	{
		uint32_t mFirst = 0;
		uint32_t mSecond = 0;
	};

	ARDA_BEGIN_SHADER_PARAMETER_STRUCT(FArdaPushParameters)
		ARDA_SHADER_PARAMETER_VALUE(uint32_t, mPrefix)
		ARDA_SHADER_PUSH_CONSTANTS(FArdaPushPayload, mPush, 0, 0, FArdaStage::Compute)
	ARDA_END_SHADER_PARAMETER_STRUCT()

	const FArdaShaderParameterMetadata* DirectMetadata()
	{
		return &FArdaDirectParameters::GetStaticMetadata();
	}

	struct FArdaShaderCompilerConfigurationGuard
	{
		~FArdaShaderCompilerConfigurationGuard()
		{
			ResetShaderCompilerConfiguration();
		}
	};

	std::string ReadTestFile(const std::filesystem::path& Path)
	{
		std::ifstream Stream(Path, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(Stream), {});
	}

	void WriteTextFile(const std::filesystem::path& Path, const char* Text, bool bAppend = false)
	{
		std::ofstream Stream(Path, bAppend ? (std::ios::binary | std::ios::app) : (std::ios::binary | std::ios::trunc));
		Stream << Text;
	}

	FArdaShaderParameterMember MakeParamMember(const char* Name,
	    EArdaShaderParameterKind Kind,
	    EArdaRHIBindingType Binding,
	    uint32_t Slot,
	    size_t Offset,
	    size_t Size,
	    EArdaRHIShaderStage Visibility = FArdaStage::Compute,
	    uint32_t ArrayCount = 1)
	{
		return {Name, Kind, Binding, Slot, 0, ArrayCount, Offset, Size, Size, Visibility, nullptr};
	}
}

TEST(ArdaShaderStructs, PermutationDomainsHooksAndRegistrationValidation)
{
	using FArdaDomain = FArdaPermutationShaderPolicy::FArdaPermutationDomain;
	static_assert(FArdaDomain::PermutationCount == 6);
	for (uint32_t Id = 0; Id < FArdaDomain::PermutationCount; ++Id)
	{
		const FArdaDomain Value(Id);
		ASSERT_TRUE(Value.IsValid());
		EXPECT_EQ(Value.ToId(), Id);
		EXPECT_EQ(Value.Get<FArdaUseFeature>(), (Id % 2u) != 0);
		EXPECT_EQ(Value.Get<FArdaQualityLevel>(), Id / 2u);
		FArdaShaderCompileEnvironment Env;
		ASSERT_TRUE(Value.ModifyCompilationEnvironment(Env));
		ASSERT_EQ(Env.GetDefines().size(), 2u);
		EXPECT_EQ(Env.GetDefines()[0].mName, "QUALITY_LEVEL");
		EXPECT_EQ(Env.GetDefines()[1].mName, "USE_FEATURE");
	}
	FArdaDomain Mutable;
	EXPECT_TRUE(Mutable.Set<FArdaQualityLevel>(2) && Mutable.Set<FArdaUseFeature>(true));
	EXPECT_EQ(Mutable.ToId(), 5u);
	EXPECT_FALSE(Mutable.Set<FArdaQualityLevel>(3) || FArdaDomain(6).IsValid());

	FArdaShaderCompileEnvironment Env;
	EXPECT_TRUE(Env.SetDefine("Z_LAST", uint64_t{9}) && Env.SetDefine("A_FIRST", true) &&
	    Env.SetDefine("Z_LAST", uint64_t{11}));
	EXPECT_FALSE(Env.SetDefine("", true));
	ASSERT_EQ(Env.GetDefines().size(), 2u);
	EXPECT_EQ(Env.GetDefines()[0].mName, "A_FIRST");
	EXPECT_EQ(Env.GetDefines()[1].mValue, "11");

	// Macro-style hooks declared after ARDA_DECLARE_GLOBAL_SHADER.
	FArdaShaderCompileEnvironment HookEnv;
	FArdaShaderPermutationParameters HookParams{nullptr, 1, "test-module", EArdaShaderBinaryFormat::Spirv};
	EXPECT_TRUE(ShouldCompileShaderPermutation<FArdaMacroStyleShader>(HookParams));
	BuildShaderCompilationEnvironment<FArdaMacroStyleShader>(HookParams, HookEnv);
	ASSERT_EQ(HookEnv.GetDefines().size(), 2u);
	EXPECT_EQ(HookEnv.GetDefines()[0].mName, "MACRO_STYLE_HOOK");

	// Permutation policy registration, stem generation, and environment building.
	FArdaShaderTypeRegistration::ResetForTests();
	{
		FArdaShaderTypeRegistration Reg("PermutationPolicy",
		    "PermutationSource",
		    "PermutationArtifact",
		    "Main",
		    FArdaStage::Compute,
		    nullptr,
		    TArdaShaderPermutationTraits<FArdaPermutationShaderPolicy>::PermutationCount,
		    &ShouldCompileShaderPermutation<FArdaPermutationShaderPolicy>,
		    &BuildShaderCompilationEnvironment<FArdaPermutationShaderPolicy>);
		ASSERT_TRUE(FArdaShaderTypeRegistration::CommitAll());
		const FArdaShaderType& Type = Reg.GetType();
		FArdaShaderTarget Dxil{"test-dxil", EArdaShaderBinaryFormat::Dxil, ".dxil"};
		FArdaShaderTarget Spirv{"test-spirv", EArdaShaderBinaryFormat::Spirv, ".spv"};
		EXPECT_EQ(Type.GetPermutationCount(), 6u);
		EXPECT_TRUE(Type.ShouldCompilePermutation(Dxil, 0));
		EXPECT_FALSE(Type.ShouldCompilePermutation(Dxil, 1) || Type.ShouldCompilePermutation(Dxil, 6));
		EXPECT_EQ(Type.GetPermutationArtifactStem(0), "PermutationArtifact_P0");
		EXPECT_EQ(Type.GetPermutationArtifactStem(5), "PermutationArtifact_P5");
		EXPECT_TRUE(Type.GetPermutationArtifactStem(6).empty());
		const auto Built = Type.BuildCompilationEnvironment(Spirv, 4);
		ASSERT_EQ(Built.GetDefines().size(), 4u);
		EXPECT_EQ(Built.GetDefines()[0].mValue, "1");
		EXPECT_EQ(Built.GetDefines()[2].mValue, "2");
	}

	// Deterministic ordering, lookup, and temporary registration destruction.
	FArdaShaderTypeRegistration::ResetForTests();
	{
		FArdaShaderTypeRegistration Second("ZSecond", "Source", "Second", "Main", FArdaStage::Compute, nullptr);
		FArdaShaderTypeRegistration First("AFirst", "Source", "First", "Main", FArdaStage::Compute, nullptr);
		ASSERT_TRUE(FArdaShaderTypeRegistration::CommitAll());
		const auto Types = FArdaShaderTypeRegistration::Enumerate();
		ASSERT_EQ(Types.size(), 2u);
		EXPECT_STREQ(Types[0]->GetName(), "AFirst");
		EXPECT_STREQ(Types[1]->GetName(), "ZSecond");
		{
			FArdaShaderTypeRegistration Temp("Temp", "Source", "Temp", "Main", FArdaStage::Compute, nullptr);
			ASSERT_TRUE(FArdaShaderTypeRegistration::CommitAll());
			EXPECT_NE(FArdaShaderTypeRegistration::Find("Temp"), nullptr);
		}
		EXPECT_EQ(FArdaShaderTypeRegistration::Enumerate().size(), 2u);
		EXPECT_EQ(FArdaShaderTypeRegistration::Find("Temp"), nullptr);
	}

	// Invalid permutations, stem collisions, duplicate names/identities, and unsafe stems.
	FArdaShaderTypeRegistration::ResetForTests();
	{
		FArdaShaderTypeRegistration Bad("ZeroPerm", "S", "A", "M", FArdaStage::Compute, nullptr, 0);
		EXPECT_EQ(FArdaShaderTypeRegistration::CommitAll().mCode, EArdaShaderRegistrationError::InvalidPermutation);
	}
	{
		FArdaShaderTypeRegistration Bad("NoCb", "S", "A", "M", FArdaStage::Compute, nullptr, 2);
		EXPECT_EQ(FArdaShaderTypeRegistration::CommitAll().mCode, EArdaShaderRegistrationError::InvalidPermutation);
	}
	{
		FArdaShaderTypeRegistration V("Variant",
		    "SA",
		    "Shared",
		    "M",
		    FArdaStage::Compute,
		    nullptr,
		    6,
		    &ShouldCompileShaderPermutation<FArdaPermutationShaderPolicy>,
		    &BuildShaderCompilationEnvironment<FArdaPermutationShaderPolicy>);
		FArdaShaderTypeRegistration C("CollidingBase", "SB", "Shared_P2", "M", FArdaStage::Compute, nullptr);
		EXPECT_EQ(FArdaShaderTypeRegistration::CommitAll().mCode, EArdaShaderRegistrationError::ArtifactStemCollision);
	}
	for (const char* Stem :
	    {"", ".hidden", "../escape", "folder/name", "folder\\name", "drive:name", "two..dots", "-leading-dash"})
	{
		FArdaShaderTypeRegistration::ResetForTests();
		FArdaShaderTypeRegistration Bad("UnsafeStem", "S", Stem, "M", FArdaStage::Compute, nullptr);
		EXPECT_EQ(FArdaShaderTypeRegistration::CommitAll().mCode, EArdaShaderRegistrationError::InvalidType) << Stem;
	}
	{
		FArdaShaderTypeRegistration::ResetForTests();
		FArdaShaderTypeRegistration U("Upper", "SA", "PortableArtifact", "M", FArdaStage::Compute, nullptr);
		FArdaShaderTypeRegistration L("Lower", "SB", "portableartifact", "M", FArdaStage::Compute, nullptr);
		EXPECT_EQ(FArdaShaderTypeRegistration::CommitAll().mCode, EArdaShaderRegistrationError::ArtifactStemCollision);
	}
	{
		FArdaShaderTypeRegistration::ResetForTests();
		FArdaShaderTypeRegistration A("Dup", "S", "One", "M", FArdaStage::Compute, nullptr);
		FArdaShaderTypeRegistration B("Dup", "S", "Two", "M", FArdaStage::Compute, nullptr);
		EXPECT_EQ(FArdaShaderTypeRegistration::CommitAll().mCode, EArdaShaderRegistrationError::DuplicateTypeName);
	}
	{
		FArdaShaderTypeRegistration::ResetForTests();
		FArdaShaderTypeRegistration A("First", "S", "Same", "M", FArdaStage::Compute, nullptr);
		FArdaShaderTypeRegistration B("Second", "S", "Same", "M", FArdaStage::Compute, nullptr);
		EXPECT_EQ(FArdaShaderTypeRegistration::CommitAll().mCode, EArdaShaderRegistrationError::DuplicateIdentity);
	}
}

TEST(ArdaShaderStructs, ParameterMetadataValidationFlatteningAndPushConstants)
{
	// Layout generation and nested struct flattening.
	const auto& Meta = FArdaMetadataParameters::GetStaticMetadata();
	ASSERT_TRUE(Meta.GetStatus());
	EXPECT_NE(Meta.GetLayoutHash(), 0u);
	ASSERT_NE(Meta.FindMember("mTextures"), nullptr);
	EXPECT_EQ(Meta.FindMember("mTextures")->mArrayCount, 2u);
	eastl::vector<FArdaRHIBindingLayoutDesc> Layouts;
	ASSERT_TRUE(Meta.BuildBindingLayoutDescs(Layouts) && Layouts.size() == 1u && Layouts[0].mItems.size() == 3u);
	EXPECT_EQ(Layouts[0].mItems[0].mSlot, 2u);
	EXPECT_EQ(Layouts[0].mItems[1].mType, EArdaRHIBindingType::StructuredBufferUAV);

	const auto& Nested = FArdaNestedResourceRoot::GetStaticMetadata();
	size_t NestedOffset = 0;
	const auto* NestedTex = Nested.FindFlattenedMember("mResources.mNestedTexture", &NestedOffset);
	ASSERT_NE(NestedTex, nullptr);
	EXPECT_EQ(NestedTex->mSlot, 4u);
	EXPECT_EQ(NestedOffset,
	    offsetof(FArdaNestedResourceRoot, mResources) + offsetof(FArdaNestedResources, mNestedTexture));
	eastl::vector<FArdaFlattenedShaderParameterMember> Flattened;
	Nested.GetFlattenedMembers(Flattened);
	ASSERT_EQ(Flattened.size(), 2u);
	EXPECT_EQ(Flattened[1].mPath, "mResources.mNestedTexture");

	// Concrete push-constant byte resolution.
	FArdaPushParameters PushParams;
	PushParams.mPush = {23, 42};
	eastl::vector<FArdaRHIBindingLayoutDesc> PushLayouts;
	ASSERT_TRUE(FArdaPushParameters::GetStaticMetadata().BuildBindingLayoutDescs(PushLayouts));
	const void* PushData = nullptr;
	size_t PushSize = 0;
	ASSERT_TRUE(
	    FArdaPushParameters::GetStaticMetadata().GetPushConstantData(&PushParams, PushLayouts[0], PushData, PushSize));
	EXPECT_EQ(PushData, &PushParams.mPush);
	EXPECT_EQ(PushSize, sizeof(FArdaPushPayload));

	// Invalid/nested member rejection.
	FArdaShaderParameterMember M;
	M.mSize = M.mElementStride = sizeof(uint32_t);
	FArdaShaderParameterMetadata Unnamed("Unnamed", sizeof(uint32_t), alignof(uint32_t), {M});
	EXPECT_EQ(Unnamed.GetStatus().mCode, EArdaShaderStructError::InvalidMember);
	M.mName = "Nested";
	M.mKind = EArdaShaderParameterKind::NestedStruct;
	EXPECT_EQ(FArdaShaderParameterMetadata("Missing", sizeof(uint32_t), alignof(uint32_t), {M}).GetStatus().mCode,
	    EArdaShaderStructError::InvalidMember);
	M.mNestedMetadata = &Unnamed;
	EXPECT_EQ(FArdaShaderParameterMetadata("Invalid", sizeof(uint32_t), alignof(uint32_t), {M}).GetStatus().mCode,
	    EArdaShaderStructError::InvalidMember);
	FArdaShaderParameterMetadata EmptyNested("EmptyNested", 16, alignof(uint32_t), {});
	M.mNestedMetadata = &EmptyNested;
	M.mSize = M.mElementStride = 16;
	FArdaShaderParameterMetadata Oob("Oob", sizeof(uint32_t), alignof(uint32_t), {M});
	EXPECT_EQ(Oob.GetStatus().mCode, EArdaShaderStructError::InvalidMember);
	Oob.GetFlattenedMembers(Flattened);
	EXPECT_TRUE(Flattened.empty());

	// Resource array bounds & overflow validation.
	constexpr size_t RefSz = sizeof(FArdaRHITextureRef);
	FArdaShaderParameterMember Arr = MakeParamMember("Textures",
	    EArdaShaderParameterKind::TextureSRV,
	    EArdaRHIBindingType::TextureSRV,
	    0,
	    0,
	    RefSz,
	    FArdaStage::Compute,
	    2);
	const auto ArrCode = [&]
	{
		return FArdaShaderParameterMetadata("Arr", Arr.mSize, alignof(FArdaRHITextureRef), {Arr}).GetStatus().mCode;
	};
	EXPECT_EQ(ArrCode(), EArdaShaderStructError::MalformedArray);
	Arr.mSize = 2 * RefSz;
	EXPECT_EQ(ArrCode(), EArdaShaderStructError::None);
	Arr.mElementStride = RefSz - 1;
	EXPECT_EQ(ArrCode(), EArdaShaderStructError::MalformedArray);
	Arr.mElementStride = RefSz + 1;
	Arr.mSize = Arr.mElementStride + RefSz;
	EXPECT_EQ(ArrCode(), EArdaShaderStructError::MalformedArray);
	Arr.mArrayCount = 3;
	Arr.mElementStride = SIZE_MAX / 2 + 1;
	Arr.mSize = SIZE_MAX;
	EXPECT_EQ(ArrCode(), EArdaShaderStructError::MalformedArray);
	Arr.mArrayCount = 2;
	Arr.mElementStride = 2 * RefSz;
	Arr.mSize = Arr.mElementStride + RefSz;
	EXPECT_EQ(ArrCode(), EArdaShaderStructError::None);

	// Register conflicts, visibility, and push-constant validation.
	EXPECT_EQ(
	    FArdaShaderParameterMetadata("Dup",
	        64,
	        alignof(void*),
	        {MakeParamMember("A", EArdaShaderParameterKind::TextureSRV, EArdaRHIBindingType::TextureSRV, 0, 0, RefSz),
	            MakeParamMember("B",
	                EArdaShaderParameterKind::BufferSRV,
	                EArdaRHIBindingType::StructuredBufferSRV,
	                0,
	                RefSz,
	                RefSz)})
	        .GetStatus()
	        .mCode,
	    EArdaShaderStructError::DuplicateRegister);
	FArdaShaderParameterMetadata Disjoint("Disjoint",
	    64,
	    alignof(void*),
	    {MakeParamMember("VT",
	         EArdaShaderParameterKind::TextureSRV,
	         EArdaRHIBindingType::TextureSRV,
	         0,
	         0,
	         RefSz,
	         FArdaStage::Vertex),
	        MakeParamMember("PT",
	            EArdaShaderParameterKind::TextureSRV,
	            EArdaRHIBindingType::TextureSRV,
	            0,
	            RefSz,
	            RefSz,
	            FArdaStage::Pixel),
	        MakeParamMember("CB",
	            EArdaShaderParameterKind::ConstantBuffer,
	            EArdaRHIBindingType::ConstantBuffer,
	            0,
	            32,
	            RefSz),
	        MakeParamMember("PC",
	            EArdaShaderParameterKind::PushConstants,
	            EArdaRHIBindingType::PushConstants,
	            0,
	            48,
	            8)});
	EXPECT_TRUE(Disjoint.GetStatus() && Disjoint.BuildBindingLayoutDescs(Layouts));
	EXPECT_EQ(FArdaShaderParameterMetadata("Overlap",
	              32,
	              alignof(void*),
	              {MakeParamMember("VT",
	                   EArdaShaderParameterKind::TextureSRV,
	                   EArdaRHIBindingType::TextureSRV,
	                   0,
	                   0,
	                   RefSz,
	                   FArdaStage::Vertex),
	                  MakeParamMember("ST",
	                      EArdaShaderParameterKind::TextureSRV,
	                      EArdaRHIBindingType::TextureSRV,
	                      0,
	                      RefSz,
	                      RefSz,
	                      FArdaStage::Vertex | FArdaStage::Pixel)})
	              .GetStatus()
	              .mCode,
	    EArdaShaderStructError::DuplicateRegister);
	EXPECT_EQ(FArdaShaderParameterMetadata("Invis",
	              16,
	              alignof(void*),
	              {MakeParamMember("T",
	                  EArdaShaderParameterKind::TextureSRV,
	                  EArdaRHIBindingType::TextureSRV,
	                  0,
	                  0,
	                  RefSz,
	                  FArdaStage::None)})
	              .GetStatus()
	              .mCode,
	    EArdaShaderStructError::IncompatibleVisibility);
	EXPECT_EQ(FArdaShaderParameterMetadata("ZeroArr",
	              16,
	              alignof(void*),
	              {MakeParamMember("A",
	                  EArdaShaderParameterKind::TextureSRV,
	                  EArdaRHIBindingType::TextureSRV,
	                  0,
	                  0,
	                  RefSz,
	                  FArdaStage::Compute,
	                  0)})
	              .GetStatus()
	              .mCode,
	    EArdaShaderStructError::MalformedArray);
	EXPECT_EQ(FArdaShaderParameterMetadata("UnalignedPush",
	              8,
	              alignof(uint32_t),
	              {MakeParamMember("P",
	                  EArdaShaderParameterKind::PushConstants,
	                  EArdaRHIBindingType::PushConstants,
	                  0,
	                  0,
	                  6)})
	              .GetStatus()
	              .mCode,
	    EArdaShaderStructError::MalformedPushConstants);
	FArdaShaderParameterMetadata MultiPush("MultiPush",
	    16,
	    alignof(uint32_t),
	    {MakeParamMember("P0", EArdaShaderParameterKind::PushConstants, EArdaRHIBindingType::PushConstants, 0, 0, 8),
	        MakeParamMember("P1",
	            EArdaShaderParameterKind::PushConstants,
	            EArdaRHIBindingType::PushConstants,
	            1,
	            8,
	            8)});
	ASSERT_TRUE(MultiPush.GetStatus());
	EXPECT_EQ(MultiPush.BuildBindingLayoutDescs(PushLayouts).mCode, EArdaShaderStructError::MalformedPushConstants);

	// Extension lookup and missing bytecode error.
	auto& GraphicsRegistry = GetArdaGraphicsRuntimeRegistry();
	EXPECT_STREQ(GetShaderArtifactExtension("native-d3d12"), GraphicsRegistry.FindRuntime("native-d3d12") ? ".dxil" : "");
	EXPECT_STREQ(GetShaderArtifactExtension("native-vulkan"), GraphicsRegistry.FindRuntime("native-vulkan") ? ".spv" : "");
	const auto Missing = LoadShaderBytecode(std::filesystem::path(ARDA_BACKEND_TEST_SHADER_DIR) / "does-not-exist.spv");
	EXPECT_FALSE(Missing);
	EXPECT_EQ(Missing.mDiagnostic.mCode, EArdaGlobalShaderMapError::BytecodeMissing);
}

TEST(ArdaShaderStructs, BuildsCooksInvalidatesAndRollsBackShaderJobs)
{
	FArdaShaderCompilerConfigurationGuard CompilerGuard;
	ResetShaderCompilerConfiguration();
	auto FakeCfg = GetShaderCompilerConfiguration();
	FakeCfg.mbCompileMissingArtifacts = FakeCfg.mbCompileOutdatedArtifacts = true;
	FakeCfg.mCompilerExecutable = GetTestExecutablePath();
	ASSERT_FALSE(FakeCfg.mCompilerExecutable.empty());
	ConfigureShaderCompiler(FakeCfg);
	FArdaShaderTypeRegistration::ResetForTests();

	FArdaTempTestDir TempDir("ArdaShaderCompilerTest");
	const auto& Dir = TempDir.mPath;
	const auto Source = Dir / "CompilerTest.hlsl";
	const auto Include = Dir / "CompilerShared.hlsli";
	const auto AngleInclude = Dir / "AngleShared.hlsli";
	const auto MacroInclude = Dir / "MacroShared.hlsli";
	const auto Output = Dir / "Cooked";
	std::error_code Ec;
	ASSERT_TRUE(std::filesystem::create_directories(Dir, Ec));
	WriteTextFile(Include, "#define INCLUDED_VALUE 3\n");
	WriteTextFile(AngleInclude, "#define ANGLE_VALUE 5\n");
	WriteTextFile(MacroInclude, "#define MACRO_VALUE 7\n");
	WriteTextFile(Source,
	    "#include \"CompilerShared.hlsli\"\n#include <AngleShared.hlsli>\n"
	    "#define SELECTED_INCLUDE \"MacroShared.hlsli\"\n#include SELECTED_INCLUDE\n"
	    "RWByteAddressBuffer Out : register(u0);\n"
	    "[numthreads(1,1,1)] void Main(uint3 id : SV_DispatchThreadID)"
	    "{ Out.Store(0, CUSTOM_VALUE + QUALITY_LEVEL + USE_FEATURE); }\n");

	eastl::vector<eastl::string> Backends;
	auto& GraphicsRegistry = GetArdaGraphicsRuntimeRegistry();
	const bool bHasD3D12 = GraphicsRegistry.FindRuntime("native-d3d12") != nullptr;
	const bool bHasVulkan = GraphicsRegistry.FindRuntime("native-vulkan") != nullptr;
	if (bHasD3D12)
	{
		Backends.push_back("native-d3d12");
	}
	if (bHasVulkan)
	{
		Backends.push_back("native-vulkan");
	}
	ASSERT_FALSE(Backends.empty());
	const char* PrimaryBackend = Backends.front().c_str();
	const std::string PrimaryFile =
	    std::string("CompilerPolicyArtifact_P0") + GetShaderArtifactExtension(PrimaryBackend);
	const size_t ExpectedJobs = Backends.size() * 3u;

	{
		const std::string SourceName = Source.string();
		FArdaShaderTypeRegistration Reg("CompilerPolicy",
		    SourceName.c_str(),
		    "CompilerPolicyArtifact",
		    "Main",
		    FArdaStage::Compute,
		    nullptr,
		    TArdaShaderPermutationTraits<FArdaPermutationShaderPolicy>::PermutationCount,
		    &ShouldCompileShaderPermutation<FArdaPermutationShaderPolicy>,
		    &BuildShaderCompilationEnvironment<FArdaPermutationShaderPolicy>);

		const auto Jobs0 = BuildRegisteredShaderCompileJobs(Output, Backends);
		ASSERT_TRUE(Jobs0 && Jobs0.mJobs.size() == ExpectedJobs);
		EXPECT_EQ(Jobs0.mJobsSkipped, ExpectedJobs);
		EXPECT_EQ(Jobs0.mJobs[0].mProfile, "cs_6_0");
		EXPECT_EQ(Jobs0.mJobs[0].mOutputPath.filename(), std::filesystem::path(PrimaryFile));
		if (bHasVulkan)
		{
			const auto VkIt = std::find_if(Jobs0.mJobs.begin(),
			    Jobs0.mJobs.end(),
			    [](const FArdaShaderCompileJob& J)
			    {
				    return J.mTarget.mBackendName == "native-vulkan";
			    });
			ASSERT_NE(VkIt, Jobs0.mJobs.end());
			EXPECT_NE(std::find(VkIt->mArguments.begin(), VkIt->mArguments.end(), eastl::string("-spirv")),
			    VkIt->mArguments.end());
			EXPECT_NE(std::find(VkIt->mArguments.begin(),
			              VkIt->mArguments.end(),
			              eastl::string("-fspv-target-env=vulkan1.3")),
			    VkIt->mArguments.end());
			bool bFoundShift = false;
			for (size_t I = 0; I + 2 < VkIt->mArguments.size(); ++I)
			{
				bFoundShift |= (VkIt->mArguments[I] == "-fvk-u-shift" && VkIt->mArguments[I + 1] == "384" &&
				    VkIt->mArguments[I + 2] == "3");
			}
			EXPECT_TRUE(bFoundShift);
		}

		// Deterministic keys across output dirs, invalidated by quote/angle/macro/external includes.
		const auto OtherDirJobs = BuildRegisteredShaderCompileJobs(Dir / "OtherCooked", Backends);
		ASSERT_TRUE(OtherDirJobs);
		EXPECT_EQ(Jobs0.mJobs[0].mInputKey, OtherDirJobs.mJobs[0].mInputKey);

		uint64_t PrevKey = Jobs0.mJobs[0].mInputKey;
		for (const auto& IncPath : {AngleInclude, MacroInclude, Include})
		{
			WriteTextFile(IncPath, "// invalidate\n", true);
			const auto Updated = BuildRegisteredShaderCompileJobs(Output, Backends);
			ASSERT_TRUE(Updated);
			EXPECT_NE(Updated.mJobs[0].mInputKey, PrevKey);
			PrevKey = Updated.mJobs[0].mInputKey;
		}
		{
			FArdaTempTestDir ExtDir("ArdaShaderExtInc");
			ASSERT_TRUE(std::filesystem::create_directories(ExtDir.mPath, Ec));
			const auto ExtInc = ExtDir.mPath / "External.hlsli";
			WriteTextFile(ExtInc, "#define EXT 1\n");
			auto IncCfg = FakeCfg;
			IncCfg.mCommonArguments.push_back("-I");
			IncCfg.mCommonArguments.push_back(ExtDir.mPath.string().c_str());
			ConfigureShaderCompiler(IncCfg);
			const auto Ext0 = BuildRegisteredShaderCompileJobs(Output, Backends);
			WriteTextFile(ExtInc, "// changed\n", true);
			const auto Ext1 = BuildRegisteredShaderCompileJobs(Output, Backends);
			ASSERT_TRUE(Ext0 && Ext1);
			EXPECT_NE(Ext1.mJobs[0].mInputKey, Ext0.mJobs[0].mInputKey);
			ConfigureShaderCompiler(FakeCfg);
		}

		// Cook, cache hits, sidecar removal, empty artifact rebuild, stale policy, and rollback.
		auto Cook = CompileRegisteredShaderArtifacts(Output, Backends);
		ASSERT_TRUE(Cook);
		EXPECT_EQ(Cook.mJobsCompiled, ExpectedJobs);
		const auto Artifact = Output / PrimaryFile;
		const auto Sidecar = std::filesystem::path(Artifact.string() + ".arda-key");
		const auto Manifest = Output / "ArdaShaderManifest.json";
		EXPECT_NE(ReadTestFile(Artifact).find("\"-T\" \"cs_6_0\""), std::string::npos);
		ASSERT_TRUE(std::filesystem::is_regular_file(Sidecar) && !ReadTestFile(Manifest).empty());

		const auto Cached = EnsureRegisteredShaderArtifact(Reg.GetType(), PrimaryBackend, 0, Output);
		ASSERT_TRUE(Cached);
		EXPECT_EQ(Cached.mCacheHits, 1u);
		EXPECT_EQ(Cached.mJobsCompiled, 0u);
		const auto Bulk = EnsureRegisteredShaderArtifacts(Output, PrimaryBackend);
		ASSERT_TRUE(Bulk);
		EXPECT_EQ(Bulk.mCacheHits, 3u);
		EXPECT_EQ(Bulk.mJobsSkipped, 3u);

		ASSERT_TRUE(std::filesystem::remove(Sidecar, Ec));
		EXPECT_EQ(EnsureRegisteredShaderArtifact(Reg.GetType(), PrimaryBackend, 0, Output).mCacheHits, 1u);
		ASSERT_TRUE(CompileRegisteredShaderArtifacts(Output, Backends));
		WriteTextFile(Artifact, "");
		EXPECT_EQ(EnsureRegisteredShaderArtifact(Reg.GetType(), PrimaryBackend, 0, Output).mJobsCompiled, 1u);

		WriteTextFile(Source, "\n// stale\n", true);
		auto StaleCfg = FakeCfg;
		StaleCfg.mbCompileOutdatedArtifacts = false;
		ConfigureShaderCompiler(StaleCfg);
		const auto StaleRes = EnsureRegisteredShaderArtifact(Reg.GetType(), PrimaryBackend, 0, Output);
		ASSERT_FALSE(StaleRes);
		EXPECT_EQ(StaleRes.mDiagnostics.front().mCode, EArdaShaderCompileError::ArtifactOutdated);
		StaleCfg.mbCompileMissingArtifacts = false;
		ConfigureShaderCompiler(StaleCfg);
		EXPECT_EQ(EnsureRegisteredShaderArtifact(Reg.GetType(), PrimaryBackend, 0, Output).mCacheHits, 1u);
		ConfigureShaderCompiler(FakeCfg);
		EXPECT_EQ(EnsureRegisteredShaderArtifact(Reg.GetType(), PrimaryBackend, 0, Output).mJobsCompiled, 1u);
		ASSERT_TRUE(CompileRegisteredShaderArtifacts(Output, PrimaryBackend));

		// Rollback when manifest target is obstructed by a directory (or locked sidecar on Win32).
		const std::string ArtSnap = ReadTestFile(Artifact);
		const std::string SideSnap = ReadTestFile(Sidecar);
		const std::string ManSnap = ReadTestFile(Manifest);
		ASSERT_TRUE(std::filesystem::remove(Manifest, Ec) && std::filesystem::create_directory(Manifest, Ec));
		WriteTextFile(Manifest / "Keep.txt", "Keep");
		const auto Blocked = CompileRegisteredShaderArtifacts(Output, Backends);
		ASSERT_FALSE(Blocked);
		EXPECT_EQ(Blocked.mDiagnostics.front().mCode, EArdaShaderCompileError::CacheWriteFailed);
		EXPECT_EQ(ReadTestFile(Artifact), ArtSnap);
		EXPECT_EQ(ReadTestFile(Sidecar), SideSnap);
		EXPECT_EQ(ReadTestFile(Manifest / "Keep.txt"), "Keep");
		ASSERT_TRUE(std::filesystem::remove(Manifest / "Keep.txt", Ec) && std::filesystem::remove(Manifest, Ec));
		WriteTextFile(Manifest, ManSnap.c_str());

		WriteTextFile(Source, "\n// stale 2\n", true);
#if defined(_WIN32)
		const HANDLE Lock =
		    CreateFileW(Sidecar.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
		ASSERT_NE(Lock, INVALID_HANDLE_VALUE);
		const auto LockedRes = EnsureRegisteredShaderArtifact(Reg.GetType(), PrimaryBackend, 0, Output);
		CloseHandle(Lock);
		ASSERT_FALSE(LockedRes);
		EXPECT_EQ(LockedRes.mDiagnostics.front().mCode, EArdaShaderCompileError::CacheWriteFailed);
		EXPECT_EQ(ReadTestFile(Artifact), ArtSnap);
#endif
		auto BadExeCfg = FakeCfg;
		BadExeCfg.mCompilerExecutable = Source;
		ConfigureShaderCompiler(BadExeCfg);
		EXPECT_FALSE(EnsureRegisteredShaderArtifact(Reg.GetType(), PrimaryBackend, 0, Output));
		EXPECT_EQ(ReadTestFile(Artifact), ArtSnap);
		ConfigureShaderCompiler(FakeCfg);
		WriteTextFile(Source, "\n#include \"MissingLocalInclude.hlsli\"\n", true);
		const auto MissingInc = BuildRegisteredShaderCompileJobs(Output, Backends);
		ASSERT_FALSE(MissingInc);
		EXPECT_EQ(MissingInc.mDiagnostics.front().mCode, EArdaShaderCompileError::SourceResolutionFailed);
	}

	// Jobs own their type descriptor after registration destruction.
	FArdaShaderTypeRegistration::ResetForTests();
	FArdaShaderCompileJob OwnedJob;
	const auto SmallSrc = Dir / "Owned.hlsl";
	WriteTextFile(SmallSrc, "[numthreads(1,1,1)] void Main() {}\n");
	{
		const std::string SmallName = SmallSrc.string();
		FArdaShaderTypeRegistration TempReg("OwnedJobType",
		    SmallName.c_str(),
		    "OwnedJobArtifact",
		    "Main",
		    FArdaStage::Compute,
		    nullptr);
		const auto Built =
		    BuildRegisteredShaderCompileJobs(Dir / "OwnedOut", eastl::vector<eastl::string>{PrimaryBackend});
		ASSERT_TRUE(Built && Built.mJobs.size() == 1u);
		OwnedJob = Built.mJobs.front();
	}
	EXPECT_STREQ(OwnedJob.mType.GetName(), "OwnedJobType");
	EXPECT_EQ(FArdaShaderTypeRegistration::Find("OwnedJobType"), nullptr);
}

TEST(ArdaShaderStructs, StartupModeGlobalMapPermutationsOnDemandAndDirectBindings)
{
	FArdaShaderTarget Target;
	ASSERT_TRUE(ResolveLinkedTestShaderTarget(Target));
	FArdaShaderCompilerConfigurationGuard CompilerGuard;
	FArdaTempTestDir TempDir("ArdaShaderMapTest");
	std::error_code Ec;
	ASSERT_TRUE(std::filesystem::create_directories(TempDir.mPath, Ec));
	const std::string Ext = Target.mArtifactExtension.c_str();

	// Startup mode caches once, reuses on second init, and propagates compiler failures before device creation.
	{
		ShutdownBackend();
		FArdaShaderTypeRegistration::ResetForTests();
		const auto Src = TempDir.mPath / "Startup.hlsl";
		const auto Cache = TempDir.mPath / "StartupCache";
		WriteTextFile(Src, "[numthreads(1,1,1)] void Main() {}\n");
		FArdaShaderCompilerConfiguration CompCfg;
		CompCfg.mbCompileMissingArtifacts = CompCfg.mbCompileOutdatedArtifacts = true;
		CompCfg.mCompilerExecutable = GetTestExecutablePath();
		ConfigureShaderCompiler(CompCfg);
		const std::string SrcStr = Src.string();
		FArdaShaderTypeRegistration Reg("StartupCacheShader",
		    SrcStr.c_str(),
		    "StartupCacheArtifact",
		    "Main",
		    FArdaStage::Compute,
		    nullptr);
		auto Cfg = MakeArdaTestBackendConfiguration();
		Cfg.mBackendName = Target.mBackendName;
		Cfg.mbEnableValidation = false;
		Cfg.mShaderCompilationMode = EArdaShaderCompilationMode::Startup;
		Cfg.mShaderCacheDirectory = Cache;
		ASSERT_TRUE(ConfigureBackend(Cfg));
		const bool bInit0 = InitializeBackend();
		const auto Art = Cache / ("StartupCacheArtifact" + Ext);
		ASSERT_TRUE(
		    std::filesystem::is_regular_file(Art) && std::filesystem::is_regular_file(Art.string() + ".arda-key"));
		const auto FirstWrite = std::filesystem::last_write_time(Art);
		if (bInit0)
		{
			ShutdownBackend();
		}
		ASSERT_TRUE(ConfigureBackend(Cfg));
		const bool bInit1 = InitializeBackend();
		EXPECT_EQ(std::filesystem::last_write_time(Art), FirstWrite);
		if (bInit1)
		{
			ShutdownBackend();
		}

		// Compiler failure propagates before creating device.
		CompCfg.mCompilerExecutable = Src;
		ConfigureShaderCompiler(CompCfg);
		Cfg.mShaderCacheDirectory = TempDir.mPath / "FailCache";
		ASSERT_TRUE(ConfigureBackend(Cfg));
		EXPECT_FALSE(InitializeBackend());
		EXPECT_EQ(GetDevice(), nullptr);
		EXPECT_NE(GetBackendError().find("Startup shader compilation failed"), eastl::string::npos);
	}

	// GlobalShaderMap: permutations, OnDemand deferral/override/concurrency, idempotency, and direct bindings.
	auto NoCompileCfg = GetShaderCompilerConfiguration();
	NoCompileCfg.mbCompileMissingArtifacts = NoCompileCfg.mbCompileOutdatedArtifacts = false;
	ConfigureShaderCompiler(NoCompileCfg);
	const auto ConfiguredCache = TempDir.mPath / "Configured";
	const auto OverrideCache = TempDir.mPath / "Override";
	const auto PermDir = TempDir.mPath / "Perms";
	const auto DirectDir = TempDir.mPath / "Direct";
	ASSERT_TRUE(std::filesystem::create_directories(OverrideCache, Ec) &&
	    std::filesystem::create_directories(PermDir, Ec) && std::filesystem::create_directories(DirectDir, Ec));

	FArdaTestBackendScope Scope(false);
	if (!Scope.Init(Target.mBackendName.c_str(),
	        [&](FArdaBackendConfiguration& C)
	        {
		        C.mbEnableValidation = false;
		        C.mShaderCompilationMode = EArdaShaderCompilationMode::OnDemand;
		        C.mShaderCacheDirectory = ConfiguredCache;
	        }))
	{
		return;
	}
	const auto BinSrc = std::filesystem::path(ARDA_BACKEND_TEST_SHADER_DIR) / ("ArdaShaderStructTest" + Ext);

	// 1. Permutation map indexes only compiled permutations.
	{
		FArdaShaderTypeRegistration::ResetForTests();
		FArdaShaderTypeRegistration Reg("PermMap",
		    "ArdaShaderStructTest",
		    "PermMapArt",
		    "ShaderStructTestCS",
		    FArdaStage::Compute,
		    nullptr,
		    TArdaShaderPermutationTraits<FArdaPermutationShaderPolicy>::PermutationCount,
		    &ShouldCompileShaderPermutation<FArdaPermutationShaderPolicy>,
		    &BuildShaderCompilationEnvironment<FArdaPermutationShaderPolicy>);
		for (uint32_t Id : {0u, 2u, 4u})
		{
			ASSERT_TRUE(std::filesystem::copy_file(BinSrc,
			    PermDir / ("PermMapArt_P" + std::to_string(Id) + Ext),
			    std::filesystem::copy_options::overwrite_existing,
			    Ec));
		}
		FArdaGlobalShaderMap Map;
		ASSERT_TRUE(Map.Initialize(Scope.mDevice, PermDir));
		EXPECT_NE(Map.Find(Reg.GetType(), 0), nullptr);
		EXPECT_EQ(Map.Find(Reg.GetType(), 1), nullptr);
		EXPECT_NE(Map.Find("PermMap", 2), nullptr);
		EXPECT_EQ(Map.Find(Reg.GetType(), 4)->GetPermutationId(), 4u);
	}

	// 2. OnDemand defers missing artifacts and safely handles concurrent lookup in override cache.
	{
		FArdaShaderTypeRegistration::ResetForTests();
		FArdaShaderTypeRegistration Reg("OnDemandShader",
		    "Unused.hlsl",
		    "OnDemandArt",
		    "ShaderStructTestCS",
		    FArdaStage::Compute,
		    nullptr);
		ASSERT_TRUE(std::filesystem::copy_file(BinSrc,
		    OverrideCache / ("OnDemandArt" + Ext),
		    std::filesystem::copy_options::overwrite_existing,
		    Ec));
		FArdaGlobalShaderMap ConfiguredMap, OverrideMap;
		ASSERT_TRUE(ConfiguredMap.Initialize(Scope.mDevice));
		EXPECT_EQ(ConfiguredMap.Find(Reg.GetType()), nullptr);
		EXPECT_EQ(ConfiguredMap.GetDiagnostics().back().mCode, EArdaGlobalShaderMapError::BytecodeMissing);
		ASSERT_TRUE(std::filesystem::create_directories(ConfiguredCache, Ec) &&
		    std::filesystem::copy_file(BinSrc,
		        ConfiguredCache / ("OnDemandArt" + Ext),
		        std::filesystem::copy_options::overwrite_existing,
		        Ec));
		EXPECT_NE(ConfiguredMap.Find(Reg.GetType()), nullptr);

		ASSERT_TRUE(OverrideMap.Initialize(Scope.mDevice, OverrideCache));
		std::vector<const FArdaGlobalShaderInstance*> Results(8);
		std::vector<std::thread> Finders;
		for (size_t I = 0; I < Results.size(); ++I)
		{
			Finders.emplace_back(
			    [&, I]
			    {
				    Results[I] = OverrideMap.Find(Reg.GetType());
			    });
		}
		for (auto& T : Finders)
		{
			T.join();
		}
		ASSERT_NE(Results[0], nullptr);
		for (const auto* R : Results)
		{
			EXPECT_EQ(R, Results[0]);
		}
	}

	// 3. Idempotent reload, ResetRequired diagnostic, and direct binding set generation.
	{
		FArdaShaderTypeRegistration::ResetForTests();
		FArdaShaderTypeRegistration Reg("ShaderStructTest",
		    "ArdaShaderStructTest",
		    "ArdaShaderStructTest",
		    "ShaderStructTestCS",
		    FArdaStage::Compute,
		    &DirectMetadata);
		FArdaShaderTypeRegistration NoParams("NoParamShader",
		    "NoParam",
		    "ArdaShaderStructTestNoParams",
		    "ShaderStructTestCS",
		    FArdaStage::Compute,
		    nullptr);
		EXPECT_NE(Reg.GetType().GetIdentityHash(), NoParams.GetType().GetIdentityHash());
		for (const char* Stem : {"ArdaShaderStructTest", "ArdaShaderStructTestNoParams"})
		{
			ASSERT_TRUE(std::filesystem::copy_file(BinSrc,
			    DirectDir / (std::string(Stem) + Ext),
			    std::filesystem::copy_options::overwrite_existing,
			    Ec));
		}
		FArdaGlobalShaderMap Map;
		ASSERT_TRUE(Map.Initialize(Scope.mDevice, DirectDir));
		const auto* First = Map.Find(Reg.GetType());
		ASSERT_NE(First, nullptr);
		ASSERT_EQ(First->GetBindingLayouts().size(), 2u);
		EXPECT_TRUE(Map.Find(NoParams.GetType())->GetBindingLayouts().empty());
		ASSERT_TRUE(Map.Initialize(Scope.mDevice, DirectDir));
		EXPECT_EQ(Map.Find(Reg.GetType()), First);
		EXPECT_FALSE(Map.Initialize(Scope.mDevice, DirectDir / "other"));
		EXPECT_EQ(Map.GetDiagnostics().back().mCode, EArdaGlobalShaderMapError::ResetRequired);

		const FArdaRHIBindingLayoutRef* Space3Layout = nullptr;
		for (const auto& L : First->GetBindingLayouts())
		{
			if (L->GetDesc().mRegisterSpace == 3)
			{
				Space3Layout = &L;
			}
		}
		ASSERT_NE(Space3Layout, nullptr);
		auto Buffer = Scope.mDevice->CreateBuffer(MakeBufferDesc(sizeof(uint32_t),
		    EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess,
		    sizeof(uint32_t)));
		ASSERT_TRUE(Buffer);
		FArdaDirectParameters Params;
		FArdaRHIBindingSetDesc SetDesc;
		EXPECT_FALSE(FArdaDirectParameters::GetStaticMetadata().BuildBindingSetDesc(&Params, *Space3Layout, SetDesc));
		Params.mOutputs[0] = Params.mOutputs[1] = Buffer.mValue;
		ASSERT_TRUE(FArdaDirectParameters::GetStaticMetadata().BuildBindingSetDesc(&Params, *Space3Layout, SetDesc));
		ASSERT_EQ(SetDesc.mItems.size(), 2u);
		FArdaRHIBindingSetRef BindingSet;
		EXPECT_TRUE(FArdaDirectParameters::GetStaticMetadata().CreateBindingSet(*Scope.mDevice,
		    &Params,
		    *Space3Layout,
		    BindingSet));
		EXPECT_TRUE(BindingSet);

		eastl::vector<FArdaRHIBindingLayoutDesc> PushDescs;
		ASSERT_TRUE(FArdaPushParameters::GetStaticMetadata().BuildBindingLayoutDescs(PushDescs));
		auto PushLayout = Scope.mDevice->CreateBindingLayout(PushDescs[0]);
		ASSERT_TRUE(PushLayout);
		FArdaPushParameters PushParams;
		FArdaRHIBindingSetDesc PushSetDesc;
		ASSERT_TRUE(
		    FArdaPushParameters::GetStaticMetadata().BuildBindingSetDesc(&PushParams, PushLayout.mValue, PushSetDesc));
		ASSERT_EQ(PushSetDesc.mItems.size(), 1u);
		EXPECT_EQ(PushSetDesc.mItems[0].mView.mBufferRange.mByteSize, sizeof(FArdaPushPayload));
	}
}

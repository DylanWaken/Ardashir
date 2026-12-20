#include "ArdaTestRhiHelpers.h"
#include "ArdaTestValidation.h"
#include "ArdaBackend.h"
#include "RHI/Extensions/ArdaGraphicsRuntimeExtension.h"
#include "RHI/Shaders/ArdaGlobalShaderMap.h"
#include "RHI/Shaders/ArdaShaderDirectoriesPrivate.h"

#include <gtest/gtest.h>
#include <fstream>

#ifndef ARDA_BACKEND_TEST_SHADER_DIR
#define ARDA_BACKEND_TEST_SHADER_DIR "."
#endif

namespace
{
	namespace fs = std::filesystem;
	using namespace arda;

	class FArdaTemporaryShaderTree
	{
	public:
		explicit FArdaTemporaryShaderTree(const char* Label)
		    : mDir((std::string("ArdaShaderDirectories-") + Label).c_str())
		{
			fs::create_directories(mDir.mPath);
		}

		fs::path Write(const fs::path& Relative, const char* Contents = "// shader")
		{
			const fs::path Path = mDir.mPath / Relative;
			fs::create_directories(Path.parent_path());
			std::ofstream Stream(Path, std::ios::binary);
			Stream << Contents;
			return fs::canonical(Path);
		}

		fs::path Directory(const fs::path& Relative)
		{
			const fs::path Path = mDir.mPath / Relative;
			fs::create_directories(Path);
			return fs::canonical(Path);
		}

		const fs::path& Root() const
		{
			return mDir.mPath;
		}

	private:
		test_helpers::FArdaTempTestDir mDir;
	};

	class FArdaShaderDirectories : public testing::Test
	{
	protected:
		void ResetDirectories()
		{
			ShutdownBackend();
			(void)UnfreezeShaderSourceDirectories();
			ASSERT_TRUE(ClearShaderSourceDirectories());
			FArdaShaderTypeRegistration::ResetForTests();
			const auto Runtimes = GetArdaGraphicsRuntimeRegistry().GetRuntimeDescs();
			if (!Runtimes.empty())
			{
				ASSERT_TRUE(ConfigureBackend(Runtimes.front().mRuntimeId.c_str()));
			}
		}

		void SetUp() override
		{
			ResetDirectories();
		}

		void TearDown() override
		{
			ResetDirectories();
		}
	};
}

TEST_F(FArdaShaderDirectories, ScansOverlaysMappingsIdempotencyAndCollisions)
{
	// Deterministic overlay scan + resolve.
	{
		FArdaTemporaryShaderTree First("overlay-a"), Second("overlay-b");
		const fs::path Alpha = First.Write("Compute/Alpha.hlsl");
		First.Write("Ignored.txt");
		const fs::path Beta = Second.Write("Compute/Beta.ush");
		ASSERT_TRUE(AddShaderSourceDirectory(Second.Root(), "/") && AddShaderSourceDirectory(First.Root()) &&
		    ScanAndFreezeShaderSourceDirectories());
		const auto Files = EnumerateShaderSourceFiles();
		ASSERT_EQ(Files.size(), 2u);
		EXPECT_EQ(Files[0].mVirtualPath, "/Compute/Alpha.hlsl");
		EXPECT_EQ(Files[0].mPhysicalPath, Alpha);
		EXPECT_EQ(Files[1].mVirtualPath, "/Compute/Beta.ush");
		EXPECT_EQ(Files[1].mPhysicalPath, Beta);
		fs::path Resolved;
		ASSERT_TRUE(ResolveVirtualShaderSource("/Compute/Beta.ush", Resolved));
		EXPECT_EQ(Resolved, Beta);
	}

	// Overlay collision reports both physical files and stays unfrozen.
	ResetDirectories();
	{
		FArdaTemporaryShaderTree First("collision-a"), Second("collision-b");
		const fs::path P0 = First.Write("Compute/Sort.hlsl"), P1 = Second.Write("Compute/Sort.hlsl");
		ASSERT_TRUE(AddShaderSourceDirectory(First.Root()) && AddShaderSourceDirectory(Second.Root()));
		const auto Status = ScanAndFreezeShaderSourceDirectories();
		ASSERT_EQ(Status.mCode, EArdaShaderDirectoryError::DuplicateVirtualPath);
		EXPECT_EQ(Status.mVirtualPath, "/Compute/Sort.hlsl");
		ASSERT_EQ(Status.mPhysicalPaths.size(), 2u);
		EXPECT_NE(Status.mMessage.find(P0.string().c_str()), eastl::string::npos);
		EXPECT_NE(Status.mMessage.find(P1.string().c_str()), eastl::string::npos);
		EXPECT_FALSE(AreShaderSourceDirectoriesFrozen());
		EXPECT_TRUE(EnumerateShaderSourceFiles().empty());
	}

	// Exclusive roots, idempotency, and ambiguous physical registration.
	ResetDirectories();
	{
		FArdaTemporaryShaderTree First("map-a"), Second("map-b"), Overlay("idem-o");
		ASSERT_TRUE(AddShaderSourceDirectoryMapping("/Project", First.Root()));
		ASSERT_TRUE(AddShaderSourceDirectoryMapping("/Project", First.Root()));
		EXPECT_EQ(AddShaderSourceDirectoryMapping("/Project", Second.Root()).mCode,
		    EArdaShaderDirectoryError::DuplicateMappingRoot);
		ASSERT_TRUE(AddShaderSourceDirectory(Overlay.Root(), "/Shared"));
		ASSERT_TRUE(AddShaderSourceDirectory(Overlay.Root(), "/Shared"));
		EXPECT_EQ(EnumerateShaderSourceDirectories().size(), 2u);
		const auto Amb = AddShaderSourceDirectory(Overlay.Root(), "/Second");
		EXPECT_EQ(Amb.mCode, EArdaShaderDirectoryError::AmbiguousPhysicalFile);
		EXPECT_EQ(Amb.mPhysicalDirectories.size(), 2u);
	}

	// Nested exclusive mappings use deepest root, reject mismatch, and still collide with overlays.
	ResetDirectories();
	{
		FArdaTemporaryShaderTree Parent("nested-p");
		const fs::path Owned = Parent.Write("Nested/Owned.hlsl", "// deepest");
		Parent.Write("Root.hlsl");
		const fs::path Child = Parent.Directory("Nested");
		ASSERT_TRUE(AddShaderSourceDirectoryMapping("/", Parent.Root()));
		EXPECT_EQ(AddShaderSourceDirectoryMapping("/VirtualChild", Parent.Directory("PhysicalChild")).mCode,
		    EArdaShaderDirectoryError::AmbiguousPhysicalFile);
		ASSERT_TRUE(AddShaderSourceDirectoryMapping("/Nested", Child) && ScanAndFreezeShaderSourceDirectories());
		fs::path Resolved;
		ASSERT_TRUE(ResolveVirtualShaderSource("/Nested/Owned.hlsl", Resolved));
		EXPECT_EQ(Resolved, Owned);
		EXPECT_EQ(EnumerateShaderSourceFiles().size(), 2u);
	}

	ResetDirectories();
	{
		FArdaTemporaryShaderTree Overlay("nested-ov"), Exclusive("nested-ex");
		Overlay.Write("Nested/Shared.hlsl");
		Exclusive.Write("Shared.hlsl");
		ASSERT_TRUE(
		    AddShaderSourceDirectory(Overlay.Root()) && AddShaderSourceDirectoryMapping("/Nested", Exclusive.Root()));
		EXPECT_EQ(ScanAndFreezeShaderSourceDirectories().mCode, EArdaShaderDirectoryError::DuplicateVirtualPath);
	}

	// Portable case-only collision.
	ResetDirectories();
	{
		FArdaTemporaryShaderTree First("case-a"), Second("case-b");
		First.Write("Compute/Sort.hlsl");
		Second.Write("compute/sort.HLSL");
		ASSERT_TRUE(AddShaderSourceDirectory(First.Root()) && AddShaderSourceDirectory(Second.Root()));
		EXPECT_EQ(ScanAndFreezeShaderSourceDirectories().mCode, EArdaShaderDirectoryError::DuplicateVirtualPath);
	}
}

TEST_F(FArdaShaderDirectories, ValidatesPathsExtensionsRegistryGuardAndLifecycle)
{
	// Registry use guard rejects every mutation until released.
	{
		FArdaTemporaryShaderTree Tree("guard");
		ASSERT_TRUE(BeginShaderDirectoryRegistryUse());
		EXPECT_EQ(AddShaderSourceDirectory(Tree.Root()).mCode, EArdaShaderDirectoryError::RegistryInUse);
		EXPECT_EQ(ScanAndFreezeShaderSourceDirectories().mCode, EArdaShaderDirectoryError::RegistryInUse);
		EXPECT_EQ(UnfreezeShaderSourceDirectories().mCode, EArdaShaderDirectoryError::RegistryInUse);
		EXPECT_EQ(ClearShaderSourceDirectories().mCode, EArdaShaderDirectoryError::RegistryInUse);
		CompleteShaderDirectoryRegistryUse(false);
		EXPECT_TRUE(AddShaderSourceDirectory(Tree.Root()));
	}

	// Invalid virtual paths, extensions, and non-portable filenames.
	ResetDirectories();
	{
		FArdaTemporaryShaderTree Tree("validation");
		Tree.Write("Accepted.hlsli");
		Tree.Write("Ignored.bin");
		for (const char* Bad : {"Relative", "/Bad\\Root", "/Bad/../Root", "/Bad Root"})
		{
			EXPECT_EQ(AddShaderSourceDirectory(Tree.Root(), Bad).mCode, EArdaShaderDirectoryError::InvalidVirtualPath);
		}
		ASSERT_TRUE(AddShaderSourceDirectory(Tree.Root()) && ScanAndFreezeShaderSourceDirectories());
		EXPECT_EQ(EnumerateShaderSourceFiles().size(), 1u);
		fs::path Resolved;
		EXPECT_EQ(ResolveVirtualShaderSource("/Ignored.bin", Resolved).mCode,
		    EArdaShaderDirectoryError::UnsupportedExtension);
		EXPECT_EQ(ResolveVirtualShaderSource("/../Accepted.hlsli", Resolved).mCode,
		    EArdaShaderDirectoryError::InvalidVirtualPath);
	}

	ResetDirectories();
	{
		FArdaTemporaryShaderTree Tree("non-portable");
		Tree.Write("Bad Name.hlsl");
		ASSERT_TRUE(AddShaderSourceDirectory(Tree.Root()));
		EXPECT_EQ(ScanAndFreezeShaderSourceDirectories().mCode, EArdaShaderDirectoryError::InvalidVirtualPath);
	}

	// Freeze / unfreeze / clear lifecycle.
	ResetDirectories();
	{
		FArdaTemporaryShaderTree First("freeze-a"), Second("freeze-b");
		First.Write("First.usf");
		ASSERT_TRUE(AddShaderSourceDirectory(First.Root()) && ScanAndFreezeShaderSourceDirectories());
		EXPECT_EQ(AddShaderSourceDirectory(Second.Root()).mCode, EArdaShaderDirectoryError::Frozen);
		EXPECT_EQ(ClearShaderSourceDirectories().mCode, EArdaShaderDirectoryError::Frozen);
		ASSERT_TRUE(UnfreezeShaderSourceDirectories());
		EXPECT_FALSE(AreShaderSourceDirectoriesFrozen());
		EXPECT_EQ(EnumerateShaderSourceDirectories().size(), 1u);
		EXPECT_TRUE(EnumerateShaderSourceFiles().empty());
		ASSERT_TRUE(ClearShaderSourceDirectories());
		EXPECT_TRUE(EnumerateShaderSourceDirectories().empty());
	}
}

TEST_F(FArdaShaderDirectories, RejectsEscapingFileSymlinkAndIgnoresDirectorySymlink)
{
	std::error_code Error;
	{
		FArdaTemporaryShaderTree Reg("file-link-root"), Ext("file-link-ext");
		const fs::path Target = Ext.Write("External.hlsl");
		fs::create_symlink(Target, Reg.Root() / "Linked.hlsl", Error);
		if (Error)
		{
			GTEST_SKIP() << "Symlink creation unavailable: " << Error.message();
		}
		ASSERT_TRUE(AddShaderSourceDirectory(Reg.Root()));
		EXPECT_EQ(ScanAndFreezeShaderSourceDirectories().mCode, EArdaShaderDirectoryError::EscapesPhysicalDirectory);
	}
	ResetDirectories();
	{
		FArdaTemporaryShaderTree Reg("dir-link-root"), Ext("dir-link-ext");
		Reg.Write("Visible.hlsl");
		Ext.Write("Hidden.hlsl");
		fs::create_directory_symlink(Ext.Root(), Reg.Root() / "Linked", Error);
		if (Error)
		{
			GTEST_SKIP() << "Directory symlink creation unavailable: " << Error.message();
		}
		ASSERT_TRUE(AddShaderSourceDirectory(Reg.Root()) && ScanAndFreezeShaderSourceDirectories());
		const auto Files = EnumerateShaderSourceFiles();
		ASSERT_EQ(Files.size(), 1u);
		EXPECT_EQ(Files[0].mVirtualPath, "/Visible.hlsl");
	}
}

TEST_F(FArdaShaderDirectories, IntegratesWithBackendInitShaderTypesAndGlobalShaderMap)
{
	// Collision fails before device creation.
	{
		FArdaTemporaryShaderTree First("bc-a"), Second("bc-b");
		First.Write("Compute/Sort.hlsl");
		Second.Write("Compute/Sort.hlsl");
		ASSERT_TRUE(AddShaderSourceDirectory(First.Root()) && AddShaderSourceDirectory(Second.Root()));
		EXPECT_FALSE(InitializeBackend());
		EXPECT_EQ(GetDevice(), nullptr);
		EXPECT_NE(GetBackendError().find("Duplicate virtual shader source"), eastl::string::npos);
		EXPECT_FALSE(AreShaderSourceDirectoriesFrozen());
	}

	// Missing virtual shader rolls back freeze during init, and commit before freeze is actionable.
	ResetDirectories();
	{
		FArdaTemporaryShaderTree Tree("commit-rb");
		Tree.Write("Present.hlsl");
		ASSERT_TRUE(AddShaderSourceDirectory(Tree.Root(), "/Types"));
		{
			FArdaShaderTypeRegistration Missing("InitMissingVirtual",
			    "/Types/Missing.hlsl",
			    "InitMissingVirtual",
			    "Main",
			    EArdaRHIShaderStage::Compute,
			    nullptr);
			EXPECT_FALSE(InitializeBackend());
			EXPECT_EQ(GetDevice(), nullptr);
			EXPECT_FALSE(AreShaderSourceDirectoriesFrozen());
			EXPECT_TRUE(EnumerateShaderSourceFiles().empty());
			EXPECT_EQ(EnumerateShaderSourceDirectories().size(), 1u);
		}
		{
			FArdaShaderTypeRegistration Present("NotFrozenVirtual",
			    "/Types/Present.hlsl",
			    "NotFrozenVirtual",
			    "Main",
			    EArdaRHIShaderStage::Compute,
			    nullptr);
			const auto NotFrozen = FArdaShaderTypeRegistration::CommitAll();
			EXPECT_EQ(NotFrozen.mCode, EArdaShaderRegistrationError::DirectoryRegistryNotFrozen);
			EXPECT_NE(NotFrozen.mMessage.find("scanned and frozen"), eastl::string::npos);
			ASSERT_TRUE(ScanAndFreezeShaderSourceDirectories());
			EXPECT_TRUE(FArdaShaderTypeRegistration::CommitAll());
			FArdaShaderTypeRegistration Missing("VirtualMissing",
			    "/Types/Missing.hlsl",
			    "VirtualMissing",
			    "Main",
			    EArdaRHIShaderStage::Compute,
			    nullptr);
			const auto MissStatus = FArdaShaderTypeRegistration::CommitAll();
			EXPECT_EQ(MissStatus.mCode, EArdaShaderRegistrationError::MissingVirtualSource);
			EXPECT_NE(MissStatus.mMessage.find("VirtualMissing"), eastl::string::npos);
			EXPECT_NE(MissStatus.mMessage.find("/Types/Missing.hlsl"), eastl::string::npos);
		}
	}

	// Artifact diagnostic reports both virtual & physical source and locks directory mutations while initialized.
	ResetDirectories();
	{
		FArdaTemporaryShaderTree Tree("map-diag");
		const fs::path Source = Tree.Write("Diagnostic.hlsl");
		ASSERT_TRUE(AddShaderSourceDirectory(Tree.Root(), "/Diagnostics"));
		FArdaShaderTypeRegistration Reg("VirtualDiagnostic",
		    "/Diagnostics/Diagnostic.hlsl",
		    "DefinitelyMissingVirtualDiagnosticArtifact",
		    "Main",
		    EArdaRHIShaderStage::Compute,
		    nullptr);
		auto Cfg = MakeArdaTestBackendConfiguration();
		Cfg.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
		ASSERT_TRUE(ConfigureBackend(Cfg));
		if (!InitializeBackend())
		{
			GTEST_SKIP() << GetBackendError().c_str();
		}
		EXPECT_EQ(AddShaderSourceDirectory(Tree.Root(), "/Other").mCode, EArdaShaderDirectoryError::BackendInitialized);
		EXPECT_EQ(UnfreezeShaderSourceDirectories().mCode, EArdaShaderDirectoryError::BackendInitialized);
		EXPECT_EQ(ClearShaderSourceDirectories().mCode, EArdaShaderDirectoryError::BackendInitialized);
		FArdaGlobalShaderMap Map;
		EXPECT_FALSE(Map.Initialize(GetDevice(), fs::path(ARDA_BACKEND_TEST_SHADER_DIR)));
		const auto Diags = Map.GetDiagnostics();
		ASSERT_FALSE(Diags.empty());
		EXPECT_EQ(Diags.back().mCode, EArdaGlobalShaderMapError::BytecodeMissing);
		EXPECT_EQ(Diags.back().mVirtualSource, "/Diagnostics/Diagnostic.hlsl");
		EXPECT_EQ(Diags.back().mPhysicalSource, Source.string().c_str());
	}
}

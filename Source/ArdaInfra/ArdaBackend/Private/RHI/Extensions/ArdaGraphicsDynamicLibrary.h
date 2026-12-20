/** @file ArdaGraphicsDynamicLibrary.h
 * Cross-platform dynamic shared-library loader and directory discovery utilities
 * for Graphics Runtime Extensions (Vulkan, Direct3D 12, Metal, WebGPU, etc.).
 */
#pragma once

#include "RHI/Config/ArdaRHIStatus.h"

#include <EASTL/algorithm.h>
#include <EASTL/shared_ptr.h>
#include <EASTL/sort.h>
#include <EASTL/string.h>
#include <EASTL/vector.h>

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif
#endif

namespace arda
{
	/** RAII wrapper around a dynamically loaded Graphics Runtime Extension shared library (.dll / .so / .dylib). */
	class FArdaGraphicsDynamicLibrary final
	{
	public:
		FArdaGraphicsDynamicLibrary() = default;

		FArdaGraphicsDynamicLibrary(void* Handle, std::filesystem::path Path) noexcept
		    : mHandle(Handle)
		    , mPath(eastl::move(Path))
		{
		}

		~FArdaGraphicsDynamicLibrary()
		{
			Close();
		}

		FArdaGraphicsDynamicLibrary(const FArdaGraphicsDynamicLibrary&) = delete;
		FArdaGraphicsDynamicLibrary& operator=(const FArdaGraphicsDynamicLibrary&) = delete;

		FArdaGraphicsDynamicLibrary(FArdaGraphicsDynamicLibrary&& Other) noexcept
		    : mHandle(Other.mHandle)
		    , mPath(eastl::move(Other.mPath))
		{
			Other.mHandle = nullptr;
		}

		FArdaGraphicsDynamicLibrary& operator=(FArdaGraphicsDynamicLibrary&& Other) noexcept
		{
			if (this != &Other)
			{
				Close();
				mHandle = Other.mHandle;
				mPath = eastl::move(Other.mPath);
				Other.mHandle = nullptr;
			}
			return *this;
		}

		/** Loads the shared library at LibraryPath using native OS dynamic linking. */
		[[nodiscard]] static TArdaRHIResult<eastl::shared_ptr<FArdaGraphicsDynamicLibrary>> Load(
		    const std::filesystem::path& LibraryPath)
		{
			if (LibraryPath.empty())
			{
				return {{},
				    FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
				        "Graphics runtime extension shared-library path must not be empty.")};
			}

			std::error_code FsError;
			std::filesystem::path ResolvedPath = std::filesystem::absolute(LibraryPath, FsError);
			if (FsError)
			{
				ResolvedPath = LibraryPath;
			}

#if defined(_WIN32)
			HMODULE Handle = LoadLibraryExW(ResolvedPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
			if (!Handle)
			{
				Handle = LoadLibraryW(ResolvedPath.c_str());
			}
			if (!Handle)
			{
				const DWORD ErrorCode = GetLastError();
				const std::string PathUtf8 = ResolvedPath.string();
				eastl::string Message = "Failed to load dynamic graphics runtime extension library '";
				Message += PathUtf8.c_str();
				Message += "' (Win32 error ";
				Message += eastl::to_string(static_cast<uint64_t>(ErrorCode));
				Message += ").";
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Message.c_str())};
			}
			return {eastl::make_shared<FArdaGraphicsDynamicLibrary>(static_cast<void*>(Handle),
			            eastl::move(ResolvedPath)),
			    {}};
#else
			const std::string PathUtf8 = ResolvedPath.string();
			void* Handle = dlopen(PathUtf8.c_str(), RTLD_NOW | RTLD_LOCAL);
			if (!Handle)
			{
				const char* DlError = dlerror();
				eastl::string Message = "Failed to load dynamic graphics runtime extension library '";
				Message += PathUtf8.c_str();
				Message += "'";
				if (DlError && *DlError)
				{
					Message += ": ";
					Message += DlError;
				}
				return {{}, FArdaRHIStatus::Error(EArdaRHIResult::BackendFailure, Message.c_str())};
			}
			return {eastl::make_shared<FArdaGraphicsDynamicLibrary>(Handle, eastl::move(ResolvedPath)), {}};
#endif
		}

		/** Resolves an exported C symbol from this library, or returns nullptr if absent. */
		[[nodiscard]] void* GetSymbol(const char* SymbolName) const noexcept
		{
			if (!mHandle || !SymbolName || !*SymbolName)
			{
				return nullptr;
			}
#if defined(_WIN32)
			return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(mHandle), SymbolName));
#else
			return dlsym(mHandle, SymbolName);
#endif
		}

		/** Returns the resolved path of the loaded library. */
		[[nodiscard]] const std::filesystem::path& GetPath() const noexcept
		{
			return mPath;
		}

	private:
		void Close() noexcept
		{
			if (!mHandle)
			{
				return;
			}
#if defined(_WIN32)
			FreeLibrary(static_cast<HMODULE>(mHandle));
#else
			dlclose(mHandle);
#endif
			mHandle = nullptr;
		}

		void* mHandle = nullptr;
		std::filesystem::path mPath;
	};

	/** Returns the directory containing the running executable, or empty on failure. */
	[[nodiscard]] inline std::filesystem::path GetArdaGraphicsExecutableDirectory()
	{
#if defined(_WIN32)
		eastl::vector<wchar_t> Buffer(1024, L'\0');
		for (;;)
		{
			const DWORD Length = GetModuleFileNameW(nullptr, Buffer.data(), static_cast<DWORD>(Buffer.size()));
			if (Length == 0)
			{
				return {};
			}
			if (Length < Buffer.size() - 1)
			{
				return std::filesystem::path(Buffer.data()).parent_path();
			}
			Buffer.resize(Buffer.size() * 2, L'\0');
		}
#elif defined(__APPLE__)
		uint32_t Size = 0;
		_NSGetExecutablePath(nullptr, &Size);
		if (Size == 0)
		{
			return {};
		}
		eastl::vector<char> Buffer(Size + 1, '\0');
		if (_NSGetExecutablePath(Buffer.data(), &Size) != 0)
		{
			return {};
		}
		std::error_code Ec;
		return std::filesystem::weakly_canonical(std::filesystem::path(Buffer.data()), Ec).parent_path();
#else
		eastl::vector<char> Buffer(4096, '\0');
		const ssize_t Length = readlink("/proc/self/exe", Buffer.data(), Buffer.size() - 1);
		if (Length <= 0)
		{
			return {};
		}
		Buffer[static_cast<size_t>(Length)] = '\0';
		return std::filesystem::path(Buffer.data()).parent_path();
#endif
	}

	/** Returns true when Path carries the platform's native shared-library extension. */
	[[nodiscard]] inline bool IsArdaGraphicsSharedLibraryPath(const std::filesystem::path& Path)
	{
		std::string Ext = Path.extension().string();
		for (char& Ch : Ext)
		{
			Ch = static_cast<char>(std::tolower(static_cast<unsigned char>(Ch)));
		}
#if defined(_WIN32)
		return Ext == ".dll";
#elif defined(__APPLE__)
		return Ext == ".dylib";
#else
		return Ext == ".so";
#endif
	}

	/** Lists all native shared libraries directly inside Directory in deterministic sorted order. */
	[[nodiscard]] inline eastl::vector<std::filesystem::path> EnumerateArdaGraphicsSharedLibraries(
	    const std::filesystem::path& Directory)
	{
		eastl::vector<std::filesystem::path> Libraries;
		if (Directory.empty())
		{
			return Libraries;
		}
		std::error_code Ec;
		if (!std::filesystem::exists(Directory, Ec) || !std::filesystem::is_directory(Directory, Ec))
		{
			return Libraries;
		}
		for (const auto& Entry : std::filesystem::directory_iterator(Directory, Ec))
		{
			if (Ec)
			{
				break;
			}
			std::error_code FileEc;
			if (!Entry.is_regular_file(FileEc) || FileEc)
			{
				continue;
			}
			if (IsArdaGraphicsSharedLibraryPath(Entry.path()))
			{
				Libraries.push_back(Entry.path());
			}
		}
		eastl::sort(Libraries.begin(),
		    Libraries.end(),
		    [](const std::filesystem::path& A, const std::filesystem::path& B)
		    {
			    return A.filename().string() < B.filename().string();
		    });
		return Libraries;
	}

	/** Parses a path-list environment variable (delimited by ';' on Windows or ':' on POSIX). */
	[[nodiscard]] inline eastl::vector<std::filesystem::path> GetArdaGraphicsExtensionEnvDirectories(
	    const char* EnvName)
	{
		eastl::vector<std::filesystem::path> Directories;
		if (!EnvName || !*EnvName)
		{
			return Directories;
		}

		std::string Value;
#if defined(_MSC_VER)
		char* RawValue = nullptr;
		size_t Length = 0;
		if (_dupenv_s(&RawValue, &Length, EnvName) == 0 && RawValue)
		{
			Value.assign(RawValue);
			std::free(RawValue);
		}
#else
		if (const char* RawValue = std::getenv(EnvName))
		{
			Value.assign(RawValue);
		}
#endif
		if (Value.empty())
		{
			return Directories;
		}

#if defined(_WIN32)
		constexpr char Delimiter = ';';
#else
		constexpr char Delimiter = ':';
#endif
		size_t Start = 0;
		while (Start <= Value.size())
		{
			const size_t End = Value.find(Delimiter, Start);
			const std::string Segment =
			    (End == std::string::npos) ? Value.substr(Start) : Value.substr(Start, End - Start);
			if (!Segment.empty())
			{
				Directories.push_back(std::filesystem::path(Segment));
			}
			if (End == std::string::npos)
			{
				break;
			}
			Start = End + 1;
		}
		return Directories;
	}
}

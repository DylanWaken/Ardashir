/** @file ArdaShaderType.h
 *  @brief Declares global shader types and their registration macros.
 */
#pragma once
#include <EASTL/shared_ptr.h>
#include <EASTL/type_traits.h>

#include "RHI/Shaders/ArdaShaderCompilerTypes.h"
#include "RHI/Shaders/ArdaShaderParameters.h"

#include <EASTL/string.h>
#include <EASTL/vector.h>
#include <cstdint>

namespace arda
{
	// ================================
	// Global shader base and registration diagnostics
	// ================================

	/** Base class for globally registered shader declarations. */
	class FArdaGlobalShader
	{
	public:
		/** Destroys a global shader declaration. */
		virtual ~FArdaGlobalShader() = default;
	};

	/** Identifies the result of validating and registering shader types. */
	enum class EArdaShaderRegistrationError : uint8_t
	{
		/** Registration succeeded. */
		None,
		/** A shader identity field is missing or invalid. */
		InvalidType,
		/** Two shader types use the same registered name. */
		DuplicateTypeName,
		/** Two shader types have the same complete source identity. */
		DuplicateIdentity,
		/** A permutation count or callback is invalid. */
		InvalidPermutation,
		/** Generated artifact stems overlap across permutation registrations. */
		ArtifactStemCollision,
		/** Shader parameter metadata is invalid. */
		InvalidParameterMetadata,
		/** A registered virtual shader source does not exist. */
		MissingVirtualSource,
		/** Virtual shader directories have not been frozen. */
		DirectoryRegistryNotFrozen,
		/** Virtual shader directory validation failed. */
		DirectoryRegistryFailure,
		/** The registry changed repeatedly while validation was in progress. */
		RegistryMutation
	};

	/** Reports the outcome and diagnostic text of shader registration. */
	struct FArdaShaderRegistrationStatus
	{
		/** Registration result code. */
		EArdaShaderRegistrationError mCode = EArdaShaderRegistrationError::None;
		/** Human-readable registration diagnostic. */
		eastl::string mMessage;

		/** @return True when registration succeeded. */
		[[nodiscard]] explicit operator bool() const noexcept
		{
			return mCode == EArdaShaderRegistrationError::None;
		}
	};

	// ================================
	// Shader type metadata
	// ================================

	/** Stores immutable identity and parameter metadata for a shader type. */
	class FArdaShaderType final
	{
	public:
		/** Function that returns a shader class's static parameter metadata. */
		using FArdaParameterMetadataFunction = const FArdaShaderParameterMetadata* (*)();

		/** Function that decides whether one permutation should be compiled. */
		using FArdaShouldCompilePermutationFunction = bool (*)(const FArdaShaderPermutationParameters&);

		/** Function that adds permutation and shader-class compilation definitions. */
		using FArdaModifyCompilationEnvironmentFunction = void (*)(const FArdaShaderPermutationParameters&,
		    FArdaShaderCompileEnvironment&);

		/** @return The registered shader class name. */
		[[nodiscard]] const char* GetName() const noexcept
		{
			return mName.c_str();
		}

		/** @return The logical source stem used for identity and diagnostics. */
		[[nodiscard]] const char* GetSourceStem() const noexcept
		{
			return mSourceStem.c_str();
		}

		/** @return The artifact filename stem used by the bytecode loader. */
		[[nodiscard]] const char* GetOutputStem() const noexcept
		{
			return mOutputStem.c_str();
		}

		/** @return The shader entry-point name. */
		[[nodiscard]] const char* GetEntryPoint() const noexcept
		{
			return mEntryPoint.c_str();
		}

		/** @return The RHI stage implemented by the shader. */
		[[nodiscard]] arda::EArdaRHIShaderStage GetStage() const noexcept
		{
			return mStage;
		}

		/** @return Parameter metadata, or null for a parameterless shader. */
		[[nodiscard]] const FArdaShaderParameterMetadata* GetParameterMetadata() const;

		/** @return Stable hash of the shader type's source identity. */
		[[nodiscard]] uint64_t GetIdentityHash() const noexcept
		{
			return mIdentityHash;
		}

		// ================================
		// Shader permutation settings
		// ================================

		/** @return Number of encoded permutations declared by the shader class. */
		[[nodiscard]] uint32_t GetPermutationCount() const noexcept
		{
			return mPermutationCount;
		}

		/** Evaluates compile policy for an exact backend-module target. */
		[[nodiscard]] bool ShouldCompilePermutation(const FArdaShaderTarget& Target, uint32_t PermutationId) const;

		/** Builds definitions for an exact backend-module target. */
		[[nodiscard]] FArdaShaderCompileEnvironment BuildCompilationEnvironment(const FArdaShaderTarget& Target,
		    uint32_t PermutationId) const;

		/**
         * Produces the artifact stem for one permutation.
         * @param PermutationId Encoded permutation identifier.
         * @return Base stem for a single permutation, otherwise base stem plus _P and the ID.
         */
		[[nodiscard]] eastl::string GetPermutationArtifactStem(uint32_t PermutationId) const;

	private:
		friend class FArdaShaderTypeRegistration;
		/** Registered shader class name. */
		eastl::string mName;
		/** Logical source stem used for identity and diagnostics. */
		eastl::string mSourceStem;
		/** Artifact filename stem used by the bytecode loader. */
		eastl::string mOutputStem;
		/** Shader entry-point name. */
		eastl::string mEntryPoint;
		/** RHI shader stage. */
		arda::EArdaRHIShaderStage mStage = arda::EArdaRHIShaderStage::None;
		/** Optional static parameter-metadata accessor. */
		FArdaParameterMetadataFunction mParameterMetadataFunction = nullptr;
		/** Number of encoded shader permutations. */
		uint32_t mPermutationCount = 1;
		/** Callback implementing optional compile filtering. */
		FArdaShouldCompilePermutationFunction mShouldCompilePermutationFunction = nullptr;
		/** Callback implementing dimension and class compilation definitions. */
		FArdaModifyCompilationEnvironmentFunction mModifyCompilationEnvironmentFunction = nullptr;
		/** Whether a multi-permutation registration supplied both callbacks. */
		bool mbPermutationCallbacksValid = true;
		/** Stable hash of the shader type's source identity. */
		uint64_t mIdentityHash = 0;
	};

	// ================================
	// Global shader registration
	// ================================

	/** Deferred registration node; construction only appends to a pending list. */
	class FArdaShaderTypeRegistration final
	{
	public:
		/**
         * Appends a shader type to the pending registration list.
         * @param Name Registered shader class name.
         * @param SourceStem Logical source stem.
         * @param OutputStem Compiled artifact filename stem.
         * @param EntryPoint Shader entry-point name.
         * @param Stage RHI shader stage.
         * @param ParameterMetadataFunction Optional parameter-metadata accessor.
         * @param PermutationCount Number of encoded permutations.
         * @param ShouldCompilePermutationFunction Optional compile-policy callback.
         * @param ModifyCompilationEnvironmentFunction Optional definition callback.
         */
		FArdaShaderTypeRegistration(const char* Name,
		    const char* SourceStem,
		    const char* OutputStem,
		    const char* EntryPoint,
		    arda::EArdaRHIShaderStage Stage,
		    FArdaShaderType::FArdaParameterMetadataFunction ParameterMetadataFunction,
		    uint32_t PermutationCount = 1,
		    FArdaShaderType::FArdaShouldCompilePermutationFunction ShouldCompilePermutationFunction = nullptr,
		    FArdaShaderType::FArdaModifyCompilationEnvironmentFunction ModifyCompilationEnvironmentFunction = nullptr);

		/** Removes this node from the registration lists. */
		~FArdaShaderTypeRegistration();

		/** Shader registration nodes cannot be copied. */
		FArdaShaderTypeRegistration(const FArdaShaderTypeRegistration&) = delete;

		/** Shader registration nodes cannot be copy-assigned. */
		FArdaShaderTypeRegistration& operator=(const FArdaShaderTypeRegistration&) = delete;

		/** @return The shader type owned by this registration node. */
		[[nodiscard]] const FArdaShaderType& GetType() const noexcept
		{
			return *mType;
		}

		// ================================
		// Registry publication and lookup
		// ================================

		/** @return Status from validating and publishing every pending shader type. */
		[[nodiscard]] static FArdaShaderRegistrationStatus CommitAll();

		/**
         * Finds a committed shader type by name.
         * @param Name Registered shader class name.
         * @return The matching shader type, or null.
         */
		[[nodiscard]] static const FArdaShaderType* Find(const eastl::string& Name);

		/** @return All committed shader types in deterministic order. */
		[[nodiscard]] static eastl::vector<const FArdaShaderType*> Enumerate();

		/** @return Owned snapshots of all committed shader descriptors. */
		[[nodiscard]] static eastl::vector<FArdaShaderType> EnumerateSnapshots();

		/** Test-only registry reset; static nodes become pending again. */
		static void ResetForTests();

	private:
		/** Shader type populated and published by this registration node. */
		eastl::shared_ptr<FArdaShaderType> mType;
	};

	// ================================
	// Permutation traits and compilation hooks
	// ================================

	template <typename ShaderClass, typename = void>
	struct TArdaShaderPermutationTraits
	{
		static constexpr uint32_t PermutationCount = 1;

		static void AddDefines(uint32_t, FArdaShaderCompileEnvironment&)
		{
		}
	};

	template <typename ShaderClass>
	struct TArdaShaderPermutationTraits<ShaderClass, eastl::void_t<typename ShaderClass::FArdaPermutationDomain>>
	{
		using FArdaDomain = typename ShaderClass::FArdaPermutationDomain;
		static constexpr uint32_t PermutationCount = FArdaDomain::PermutationCount;

		static void AddDefines(uint32_t PermutationId, FArdaShaderCompileEnvironment& Environment)
		{
			FArdaDomain(PermutationId).ModifyCompilationEnvironment(Environment);
		}
	};

	template <typename ShaderClass, typename = void>
	struct TArdaHasShouldCompilePermutation : eastl::false_type
	{
	};

	template <typename ShaderClass>
	struct TArdaHasShouldCompilePermutation<ShaderClass,
	    eastl::void_t<decltype(&ShaderClass::ShouldCompilePermutation)>>
	    : eastl::bool_constant<eastl::is_same_v<decltype(&ShaderClass::ShouldCompilePermutation),
	          bool (*)(const FArdaShaderPermutationParameters&)>>
	{
	};

	template <typename ShaderClass, typename = void>
	struct TArdaHasNamedShouldCompilePermutation : eastl::false_type
	{
	};

	template <typename ShaderClass>
	struct TArdaHasNamedShouldCompilePermutation<ShaderClass,
	    eastl::void_t<decltype(&ShaderClass::ShouldCompilePermutation)>> : eastl::true_type
	{
	};

	template <typename ShaderClass, typename = void>
	struct TArdaHasModifyCompilationEnvironment : eastl::false_type
	{
	};

	template <typename ShaderClass>
	struct TArdaHasModifyCompilationEnvironment<ShaderClass,
	    eastl::void_t<decltype(&ShaderClass::ModifyCompilationEnvironment)>>
	    : eastl::bool_constant<eastl::is_same_v<decltype(&ShaderClass::ModifyCompilationEnvironment),
	          void (*)(const FArdaShaderPermutationParameters&, FArdaShaderCompileEnvironment&)>>
	{
	};

	template <typename ShaderClass, typename = void>
	struct TArdaHasNamedModifyCompilationEnvironment : eastl::false_type
	{
	};

	template <typename ShaderClass>
	struct TArdaHasNamedModifyCompilationEnvironment<ShaderClass,
	    eastl::void_t<decltype(&ShaderClass::ModifyCompilationEnvironment)>> : eastl::true_type
	{
	};

	template <typename ShaderClass>
	[[nodiscard]] bool ShouldCompileShaderPermutation(const FArdaShaderPermutationParameters& Parameters)
	{
		static_assert(!TArdaHasNamedShouldCompilePermutation<ShaderClass>::value ||
		        TArdaHasShouldCompilePermutation<ShaderClass>::value,
		    "ShouldCompilePermutation must be static bool(const FArdaShaderPermutationParameters&).");
		if (Parameters.mPermutationId >= TArdaShaderPermutationTraits<ShaderClass>::PermutationCount)
		{
			return false;
		}
		if constexpr (TArdaHasShouldCompilePermutation<ShaderClass>::value)
		{
			return ShaderClass::ShouldCompilePermutation(Parameters);
		}
		return true;
	}

	template <typename ShaderClass>
	void BuildShaderCompilationEnvironment(const FArdaShaderPermutationParameters& Parameters,
	    FArdaShaderCompileEnvironment& Environment)
	{
		static_assert(!TArdaHasNamedModifyCompilationEnvironment<ShaderClass>::value ||
		        TArdaHasModifyCompilationEnvironment<ShaderClass>::value,
		    "ModifyCompilationEnvironment must be static void(const FArdaShaderPermutationParameters&, FArdaShaderCompileEnvironment&).");
		TArdaShaderPermutationTraits<ShaderClass>::AddDefines(Parameters.mPermutationId, Environment);
		if constexpr (TArdaHasModifyCompilationEnvironment<ShaderClass>::value)
		{
			ShaderClass::ModifyCompilationEnvironment(Parameters, Environment);
		}
	}

}

// ================================
// Global shader registration macros
// ================================

/**
 * Declares the static type API and registration node for a global shader class.
 * @param ShaderClass Global shader class being declared.
 */
#define ARDA_DECLARE_GLOBAL_SHADER(ShaderClass)                                                                        \
                                                                                                                       \
public:                                                                                                                \
	/** @return The registered static shader type. */                                                                  \
	static const ::arda::FArdaShaderType& GetStaticType();                                                             \
                                                                                                                       \
private:                                                                                                               \
	/** Registration node that owns the class's static shader type. */                                                 \
	static ::arda::FArdaShaderTypeRegistration sArdaShaderRegistration;                                                \
                                                                                                                       \
public:

/**
 * Defines registration for a global shader class with parameter metadata.
 * @param ShaderClass Global shader class being registered.
 * @param SourceStem Logical source stem.
 * @param OutputStem Compiled artifact filename stem.
 * @param EntryPoint Shader entry-point name.
 * @param Stage RHI shader stage.
 */
#define ARDA_IMPLEMENT_GLOBAL_SHADER(ShaderClass, SourceStem, OutputStem, EntryPoint, Stage)                           \
	/** Defines the shader class's static registration node. */                                                        \
	::arda::FArdaShaderTypeRegistration ShaderClass::sArdaShaderRegistration(                                          \
	    #ShaderClass,                                                                                                  \
	    SourceStem,                                                                                                    \
	    OutputStem,                                                                                                    \
	    EntryPoint,                                                                                                    \
	    Stage,                                                                                                         \
	    []() -> const ::arda::FArdaShaderParameterMetadata*                                                            \
	    {                                                                                                              \
		    return &ShaderClass::FArdaParameters::GetStaticMetadata();                                                 \
	    },                                                                                                             \
	    ::arda::TArdaShaderPermutationTraits<ShaderClass>::PermutationCount,                                           \
	    &::arda::ShouldCompileShaderPermutation<ShaderClass>,                                                          \
	    &::arda::BuildShaderCompilationEnvironment<ShaderClass>);                                                      \
	/** @return The registered static shader type. */                                                                  \
	const ::arda::FArdaShaderType& ShaderClass::GetStaticType()                                                        \
	{                                                                                                                  \
		return sArdaShaderRegistration.GetType();                                                                      \
	}

/**
 * Defines registration for a parameterless global shader class.
 * @param ShaderClass Global shader class being registered.
 * @param SourceStem Logical source stem.
 * @param OutputStem Compiled artifact filename stem.
 * @param EntryPoint Shader entry-point name.
 * @param Stage RHI shader stage.
 */
#define ARDA_IMPLEMENT_GLOBAL_SHADER_WITHOUT_PARAMETERS(ShaderClass, SourceStem, OutputStem, EntryPoint, Stage)        \
	/** Defines the shader class's static registration node. */                                                        \
	::arda::FArdaShaderTypeRegistration ShaderClass::sArdaShaderRegistration(#ShaderClass,                             \
	    SourceStem,                                                                                                    \
	    OutputStem,                                                                                                    \
	    EntryPoint,                                                                                                    \
	    Stage,                                                                                                         \
	    nullptr,                                                                                                       \
	    ::arda::TArdaShaderPermutationTraits<ShaderClass>::PermutationCount,                                           \
	    &::arda::ShouldCompileShaderPermutation<ShaderClass>,                                                          \
	    &::arda::BuildShaderCompilationEnvironment<ShaderClass>);                                                      \
	/** @return The registered static shader type. */                                                                  \
	const ::arda::FArdaShaderType& ShaderClass::GetStaticType()                                                        \
	{                                                                                                                  \
		return sArdaShaderRegistration.GetType();                                                                      \
	}

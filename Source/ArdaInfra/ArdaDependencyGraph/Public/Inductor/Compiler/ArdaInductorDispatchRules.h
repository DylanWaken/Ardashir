#pragma once
#include "Inductor/Compiler/ArdaGraphCompileRule.h"

namespace arda
{
	/** Seed the compilation result with a topological node order. */
	class FArdaFlattenGraphRule final : public TArdaGraphCompileRule<FArdaFlattenGraphRule>
	{
	public:
		static const char* GetRuleName() noexcept
		{
			return "FArdaFlattenGraphRule";
		}

		FArdaRHIStatus Compile(const FArdaInductorGraph& Graph, FArdaInductorCompileResult& Result) const;
	};

	/** Flatten native queue work into dispatches. */
	class FArdaFlattenDispatchesRule final : public TArdaGraphCompileRule<FArdaFlattenDispatchesRule>
	{
	public:
		static const char* GetRuleName() noexcept
		{
			return "FArdaFlattenDispatchesRule";
		}

		FArdaRHIStatus Compile(const FArdaInductorGraph& Graph, FArdaInductorCompileResult& Result) const;
	};

	/** Derive dispatch dependencies and cross-domain fence edges from graph and memory dependencies. */
	class FArdaResolveFencesRule final : public TArdaGraphCompileRule<FArdaResolveFencesRule>
	{
	public:
		static const char* GetRuleName() noexcept
		{
			return "FArdaResolveFencesRule";
		}

		FArdaRHIStatus Compile(const FArdaInductorGraph& Graph, FArdaInductorCompileResult& Result) const;
	};
}

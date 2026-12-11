#pragma once
#include "Inductor/Compiler/ArdaGraphCompileRule.h"

namespace arda
{
	/** Validate shader and pipeline patterns for the nodes retained in the result. */
	class FArdaInferPipelinesRule final : public TArdaGraphCompileRule<FArdaInferPipelinesRule>
	{
	public:
		static const char* GetRuleName() noexcept
		{
			return "FArdaInferPipelinesRule";
		}

		FArdaRHIStatus Compile(const FArdaInductorGraph& Graph, FArdaInductorCompileResult& Result) const;
	};
}

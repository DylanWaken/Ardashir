#include "Inductor/Config/ArdaInductorRuleSet.h"
#include "Inductor/Rules/ArdaInductorRules.h"
#include "Inductor/Rules/ArdaInductorGraphInternal.h"

namespace arda
{
	namespace
	{
		template <class... ExpectedRules, class RuleList>
		bool MatchesRuleTypes(const RuleList& List)
		{
			if (List.size() != sizeof...(ExpectedRules))
			{
				return false;
			}
			size_t Index = 0;
			return ((dynamic_cast<const ExpectedRules*>(List[Index++].get()) != nullptr) && ...);
		}
	}

	namespace inductor_detail
	{
		bool HasDefaultPreprocessRules(const FArdaInductorRuleSet& Rules)
		{
			return MatchesRuleTypes<FArdaExpandSubgraphsRule,
			    FArdaAssembleGraphicsStagesRule,
			    FArdaAssembleRayTracingStagesRule,
			    FArdaDeduceResourceUsageRule,
			    FArdaValidateResourceAccessesRule,
			    FArdaResolveDependenciesRule,
			    FArdaValidateAcyclicRule,
			    FArdaCullUnreachableRule>(Rules.mPreprocessRules);
		}

		bool HasDefaultCompileRules(const FArdaInductorRuleSet& Rules)
		{
			return MatchesRuleTypes<FArdaFlattenGraphRule,
			    FArdaCheckRequiredFeaturesRule,
			    FArdaInferPipelinesRule,
			    FArdaSearchOrderRule,
			    FArdaPlanMemoryRule,
			    FArdaAssignQueuesRule,
			    FArdaBatchPipelinesRule,
			    FArdaMergeDrawInstancesRule,
			    FArdaFlattenDispatchesRule,
			    FArdaResolveFencesRule>(Rules.mCompileRules);
		}
	}

	FArdaInductorRuleSet::FArdaInductorRuleSet()
	{
		// Immutable defaults share identity across independently constructed option values.
		static const eastl::vector<eastl::shared_ptr<const FArdaGraphPreprocessRule>> Preprocess = {
		    MakeArdaGraphRule<FArdaExpandSubgraphsRule>(),
		    MakeArdaGraphRule<FArdaAssembleGraphicsStagesRule>(),
		    MakeArdaGraphRule<FArdaAssembleRayTracingStagesRule>(),
		    MakeArdaGraphRule<FArdaDeduceResourceUsageRule>(),
		    MakeArdaGraphRule<FArdaValidateResourceAccessesRule>(),
		    MakeArdaGraphRule<FArdaResolveDependenciesRule>(),
		    MakeArdaGraphRule<FArdaValidateAcyclicRule>(),
		    MakeArdaGraphRule<FArdaCullUnreachableRule>()};
		static const eastl::vector<eastl::shared_ptr<const FArdaGraphCompileRule>> Compile = {
		    MakeArdaGraphRule<FArdaFlattenGraphRule>(),
		    MakeArdaGraphRule<FArdaCheckRequiredFeaturesRule>(),
		    MakeArdaGraphRule<FArdaInferPipelinesRule>(),
		    MakeArdaGraphRule<FArdaSearchOrderRule>(),
		    MakeArdaGraphRule<FArdaPlanMemoryRule>(),
		    MakeArdaGraphRule<FArdaAssignQueuesRule>(),
		    MakeArdaGraphRule<FArdaBatchPipelinesRule>(),
		    MakeArdaGraphRule<FArdaMergeDrawInstancesRule>(),
		    MakeArdaGraphRule<FArdaFlattenDispatchesRule>(),
		    MakeArdaGraphRule<FArdaResolveFencesRule>()};
		mPreprocessRules = Preprocess;
		mCompileRules = Compile;
	}

	FArdaRHIStatus ValidateArdaInductorRules(const FArdaInductorRuleSet& Rules)
	{
		const auto Validate = [](const auto& List) -> FArdaRHIStatus
		{
			for (const auto& Rule : List)
			{
				if (!Rule || !Rule->GetName() || !*Rule->GetName())
				{
					return FArdaRHIStatus::Error(EArdaRHIResult::InvalidArgument,
					    "Rule lists require non-null named instances.");
				}
			}
			return {};
		};
		if (auto S = Validate(Rules.mPreprocessRules); !S)
		{
			return S;
		}
		return Validate(Rules.mCompileRules);
	}
}

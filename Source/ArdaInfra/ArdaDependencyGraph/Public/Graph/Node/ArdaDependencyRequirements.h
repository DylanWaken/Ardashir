#pragma once
#include "RHI/Config/ArdaRHICapabilities.h"
#include <EASTL/functional.h>

namespace arda
{
	class IArdaRHIDevice;
	enum class EArdaDependencyNodeKind : uint8_t;
	enum class EArdaGraphicsStage : uint8_t;
	enum class EArdaRHIShaderStage : uint16_t;

	/** Named read-only admission predicate for library/driver constraints absent from portable capabilities.
	 * Must not allocate GPU resources, submit work, mutate external state or retain the borrowed device.
	 */
	struct FArdaDependencyEnvironmentRequirement
	{
		/** Nonempty library/driver constraint name included in admission diagnostics. */
		eastl::string mName;
		/** Required predicate on the current device. Success admits this condition; failure text is retained. */
		eastl::function<FArdaRHIStatus(const IArdaRHIDevice&)> mCheck;
	};

	/** Explicit node admission contract, evaluated against an authoring device when one is present.
	 * Offline graphs retain valid requirements for target-device compilation; unavailable capabilities
	 * are never treated as an execution admission verdict.
	 * All fields are conjunctive. Requirement selection may depend on immutable public parameters.
	 */
	struct FArdaDependencyNodeRequirements
	{
		/** Structured portable backend and native-compute features and limits (for example "native-compute.cuda"). */
		FArdaRHIFeatureRequirements mFeatures;
		/** Compute Runtime Extension IDs (for example "cuda", "cuda-in-graphics", "nvapi") that must be supported. */
		eastl::vector<eastl::string> mRequiredComputeRuntimes;
		/** Additional named constraints, all of which must succeed; evaluated on every attachment. */
		eastl::vector<FArdaDependencyEnvironmentRequirement> mEnvironment;

		/** Validate declaration shape without querying a device or invoking environment predicates. */
		[[nodiscard]] FArdaRHIStatus Validate() const;

		/** Read-only admission, without GPU work or waits.
		 * Returns Unsupported with all missing backend/provider abilities and named environment failures.
		 * Malformed feature requirements, provider names, or predicates return InvalidArgument.
		 * A throwing environment predicate returns BackendFailure with its diagnostic name.
		 * A null device is useful only for requirements which do not request environment capabilities.
		 */
		[[nodiscard]] FArdaRHIStatus Check(const IArdaRHIDevice* Device) const;
	};

	/** Adds requirements intrinsic to the selected execution domain and typed shader stage.
	 * Native compute/copy work may use the graphics queue, so this does not require independent queues.
	 * A selected compute alternative must pass Compute rather than the original Native domain.
	 */
	void AddArdaNodeIntrinsicRequirements(FArdaDependencyNodeRequirements& Requirements,
	    EArdaDependencyNodeKind Kind,
	    EArdaGraphicsStage GraphicsStage,
	    EArdaRHIShaderStage RayStage);
}

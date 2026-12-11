/** Collected execution durations and GPU timing diagnostics. */
#pragma once

#include "ArdaGraph.h"
#include "RHI/Config/ArdaRHIStatus.h"
#include "RHI/Scheduling/ArdaRHIQueueTypes.h"
#include <EASTL/string.h>
#include <EASTL/vector.h>

namespace arda
{
	/** Measured node or native pipeline-batch statistics. Every collected execution contributes once,
	 * including late frame receipts. Multi-node durations are aggregate measurements, not per-node timings.
	 */
	struct FArdaInductorTimingSample
	{
		eastl::string mNodeName;
		/** Stable identities; display names are never used as batch or node keys. */
		eastl::vector<FArdaGraphNodeHandle> mNodes;
		/** EMA in collection order, which can differ from frame submission order. */
		double mGpuSeconds = 0;
		uint32_t mSampleCount = 0;
		/** Duration from the highest collected frame sequence; late receipts do not replace it. */
		double mLastGpuSeconds = 0;
		double mMinGpuSeconds = 0;
		double mMaxGpuSeconds = 0;
		/** Highest collected frame sequence, rather than the most recently collected receipt. */
		uint64_t mLastFrameSequence = 0;
		/** Queue used by the frame described by mLastFrameSequence and mLastGpuSeconds. */
		EArdaRHIQueueType mQueue = EArdaRHIQueueType::Graphics;
	};

	/** One completed sampled node execution; durations exclude CPU recording and submission. */
	struct FArdaInductorNodeTiming
	{
		FArdaGraphNodeHandle mNode;
		eastl::string mNodeName;
		uint64_t mFrameSequence = 0;
		double mGpuSeconds = 0;
		EArdaRHIQueueType mQueue = EArdaRHIQueueType::Graphics;
	};
}

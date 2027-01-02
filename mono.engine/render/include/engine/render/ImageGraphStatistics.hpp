#pragma once

// The renderer's image graph counters, as a host reads them.
//
// Its own header because Studio's frame graph panel holds these by value and
// `ImageGraphBinding.hpp` brings the image graph document with it.
// `ImageGraphBinding.hpp` includes this.
//
// @tier L12 · client

#include <cstdint>

namespace engine::render {

	// Cumulative traffic and the latest completed GPU evaluation measurement.
	struct ImageGraphStatistics {
		// Submitted evaluations and unchanged calls since renderer initialization.
		uint64_t Evaluations = 0;
		// Evaluations that reused unchanged resident output.
		uint64_t CacheHits = 0;
		// Actual recorded compute work and successfully submitted command buffers.
		uint64_t ComputeDispatches = 0;
		// Those of them that drew several nodes with a shader of their own.
		uint64_t FusedDispatches = 0;
		// Successfully submitted buffers used for graph evaluation.
		uint64_t CommandBuffers = 0;
		// Logical graph texture allocations, publications and current residency.
		uint64_t AllocatedBytes = 0;
		// Logical bytes copied while publishing graph output.
		uint64_t CopiedBytes = 0;
		// Logical bytes currently resident for graph textures.
		uint64_t ResidentBytes = 0;
		// Sequence of the latest completed nonblocking device measurement.
		uint64_t GpuTimingSequence = 0;
		// Latest changed evaluation recording cost and completed device duration.
		double CpuRecordingMicroseconds = 0;
		// Device duration from the latest completed evaluation measurement.
		double GpuMicroseconds = 0;
		// Device timestamp support, independent of whether a result has completed.
		bool HasGpuTimings = false;
	};
}

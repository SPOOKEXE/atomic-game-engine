#pragma once

// How this module hands walks over the bodies, and the parallel builds of
// `spatial::HashGrid`, to the job pool. Private to this module.

#include <engine/parallel/Jobs.hpp>
#include <engine/spatial/HashGrid.hpp>

#include <cstddef>

namespace engine::physics {

	// Rows per worker for a walk that places each moving collider and measures its
	// box. The pool runs a walk of fewer than `Jobs::MINIMUM_GRAINS` ranges inline,
	// so a world of a few thousand bodies takes the short one or gets no worker.
	// `INTEGRATE_GRAIN` is measured for a lighter row and lies between the two.
	constexpr size_t BodyRowGrain(size_t rows) {
		return rows < 1024 * parallel::Jobs::MINIMUM_GRAINS ? 256 : 1024;
	}

	inline void DispatchGridRanges(
		void *, size_t count, spatial::HashGrid::RangeDispatcher::Body body, void *bodyContext
	) {
		parallel::Jobs::For(
			count, 1, [body, bodyContext](size_t begin, size_t end) { body(bodyContext, begin, end); }, 1
		);
	}

	inline const spatial::HashGrid::RangeDispatcher GRID_DISPATCHER{nullptr, &DispatchGridRanges};
}

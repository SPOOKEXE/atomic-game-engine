#pragma once

#include <engine/core/DeltaProfile.hpp>

#include <cstddef>

namespace alpha {
	inline void Upload(size_t all, size_t rows) {
		// arch-waiver delta-name: the caller gathers the changed rows only
		ENGINE_DELTA_ROWS("alpha.rows.upload", rows, rows);
		ENGINE_DELTA_ROWS("alpha.rows.compare", all, rows);
	}
}

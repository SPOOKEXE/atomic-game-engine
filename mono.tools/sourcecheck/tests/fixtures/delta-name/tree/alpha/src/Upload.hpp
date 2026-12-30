#pragma once

#include <engine/core/DeltaProfile.hpp>

#include <cstddef>

namespace alpha {
	inline void Upload(size_t rows) {
		ENGINE_DELTA_ROWS("alpha.rows.upload", rows, rows);
	}
}

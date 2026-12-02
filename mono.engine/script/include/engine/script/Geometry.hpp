#pragma once

// The `Triangle` script global's math lives in `core/Geometry.hpp`; this name
// keeps the bindings' spelling.
//
// @tier L9 · shared

#include <engine/core/Geometry.hpp>

namespace engine::script {
	namespace geometry = core::geometry;
}

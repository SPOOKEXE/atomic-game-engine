#pragma once

// `ScatterService`: stacks of biomes as tables, for scripts that make, mix and ask them. The
// stack itself is text in a Material's texture `scatter`; see `scene/materials/ScatterStyle.hpp`.
//
// @tier L9 · shared

namespace engine::script {
	struct ServiceSurface;

	const ServiceSurface &ScatterServiceSurface();
}

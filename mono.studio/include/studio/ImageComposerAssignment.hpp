#pragma once

#include <engine/core/Name.hpp>

namespace studio {
	// One image property to point at a composer result. A static result is a
	// baked `.atex` written straight into the slot; a dynamic one is a published
	// live graph output, served through a new ImageGraph controller.
	struct ImageComposerAssignment {
		// Image property on every selected instance, such as `NormalMap`.
		engine::core::Name Property;
		// Texture asset name (static) or `.aimagegraph` asset name (dynamic).
		engine::core::Name Graph;
		// Graph output; unused for a static texture.
		engine::core::Name Output;
		// True for a baked texture, false for a live graph.
		bool Static = false;
	};
}

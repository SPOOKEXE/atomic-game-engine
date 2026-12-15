#pragma once

#include <engine/core/Name.hpp>

namespace studio {
	// One image property to point at a composer result. A static result is a
	// baked `.atex` written straight into the slot; a dynamic one is a published
	// live graph output, served through a new ImageGraph controller.
	struct ImageComposerAssignment {
		// Image property of every selected instance, such as `Image`. A map such as
		// `NormalMap` goes to the Material a selected part wears.
		engine::core::Name Property{};
		// Value written as is (static: a texture or an `imagegraph://` reference),
		// or the `.aimagegraph` asset name a new controller serves (dynamic).
		engine::core::Name Graph;
		// Graph output; unused for a static texture.
		engine::core::Name Output{};
		// True to write Graph straight into the slot, false for a live graph controller.
		bool Static = false;
	};
}

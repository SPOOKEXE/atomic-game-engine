#pragma once

// `Fur`: a `Material` whose shader is `engine.Fur` and whose strand style has a typed property for
// every number, for scripts and for the Properties panel.
//
// It holds the same `MaterialRef` as any `Material` and nothing more. A style property reads and
// writes the one line of text in the texture `strand`, so a coat made with
// `SetMaterialTexture("strand", ...)`, with Studio's Strand Editor or with these properties is one
// and the same, and only that text is saved and sent.
//
// A part wears a `Fur` as it wears any `Material`: by `MaterialInstance`, or as its child. One under
// a `Model` is worn by everything in that model which wears no `Material` of its own, see
// `MaterialOf`.
//
// @tier L7 · shared

#include <engine/ecs/ClassId.hpp>

namespace engine::scene {
	struct MaterialLayout;

	// The shader every `Fur` starts with.
	inline constexpr const char *FUR_SHADER = "engine.Fur";

	// What `engine.Fur` declares.
	const MaterialLayout &FurLayout();

	// The `Fur` class id, registering it on the first call.
	ecs::ClassId FurClass();
}

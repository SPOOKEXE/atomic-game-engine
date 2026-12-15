#pragma once

// Which material an instance wears, as a component.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>

#include <cstdint>

namespace engine::scene {

	// Which material an instance names.
	//
	// **The second field arrived with something that resolves it**, which is the
	// rule the first one's comment used to state alone: `Asset` was one field on
	// purpose because "a reference nothing resolves" is half a feature. `Shader`
	// is here because `render::ShaderLibrary` compiles what it names and
	// `ResolveMaterials` carries it onto the part in the same pass as the maps.
	//
	// **On the `Material` instance and not on the part**, which is what makes
	// this an object an author adds rather than a property every drawable
	// carries. `Materials.hpp` carries the argument in full, including why
	// `SurfaceAppearance` is still the field the draw path reads.
	//
	// @since v0.10
	struct MaterialRef {
		// The material asset's name - what a publisher called the `.amat`.
		//
		// A name, for `Visual::Mesh`'s reason: the reference has to survive a
		// save file and a wire. **An invalid one is `Material = None`**: an
		// instance somebody added and has not chosen a material for, which
		// resolves to no texture and draws `render::DefaultTexture`. That is the
		// default a fresh `Material` starts at, deliberately - the enum this
		// replaces defaulted to `Plastic`, a value the renderer could not act on,
		// and a default that means "nothing yet" is the honest one.
		core::Name Asset;

		// Which shader draws the parts wearing this material, or invalid for
		// the engine's own.
		//
		// **A name and not an entity handle, even though it usually names a
		// `ShaderScript` in this very world.** Rule 4: a handle is meaningless
		// in the world a save file is loaded into, and the same name also has to
		// be able to mean a shader this engine ships and no world contains. One
		// spelling covers both, and `render::ShaderLibrary` is the one place
		// that decides which it found.
		//
		// **On the material rather than on the part**, which is what makes it a
		// decision an author makes once for everything wearing it - the reason
		// `Material` is an instance at all. A part with no `Material` child is
		// never visited by the resolve pass and draws with the engine's shader.
		//
		// **Defaulted rather than left to the aggregate**, matching
		// `Visual::Shader` one struct up and for the plainer reason too: every
		// construction site names the members before it and stops, and
		// `-Wmissing-field-initializers` is fatal under the `ci` preset.
		//
		// @since v0.15
		core::Name Shader = {};

		// Switches of that shader to turn on, joined by commas; see
		// `MaterialLayers.hpp`.
		core::Name Keywords = {};

		// Values the shader declares, set for the part wearing this material.
		// They override the asset's and the part's own `MaterialParameters` and
		// textures override them, float by float.
		core::Name MaterialTexture0 = {};
		core::Name MaterialTexture1 = {};
		float Parameters[16] = {};
		uint16_t ParameterMask = 0;
	};
}

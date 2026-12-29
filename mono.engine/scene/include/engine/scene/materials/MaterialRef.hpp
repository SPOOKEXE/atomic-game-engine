#pragma once

// What a `Material` instance holds, and which one a part is bound to.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>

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
		// `Material` is an instance at all. A part wearing no `Material` draws
		// with the engine's shader.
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

		// The instance's own maps, channels and factors, each over the asset's
		// when it differs from the default here. An empty `ColourMap` with no
		// asset leaves a mesh its own textures.
		//@{
		core::Name ColourMap = {};
		core::Name NormalMap = {};
		core::Name RoughnessMap = {};
		core::Name OcclusionMap = {};
		core::Name HeightMap = {};
		core::Name MetalnessMap = {};
		core::Name EmissiveMap = {};
		core::Name PackedPbrMap = {};
		uint8_t RoughnessChannel = 255;
		uint8_t OcclusionChannel = 255;
		uint8_t HeightChannel = 255;
		uint8_t MetalnessChannel = 255;
		float SpecularFactor = 1.0f;
		float TransmissionFactor = 0.0f;
		float IndexOfRefraction = 1.5f;
		float Thickness = 0.0f;
		// Light scattered under the surface, see `docs/engine/LIGHT_SCATTERING.md`. `ScatterMap`
		// holds in red what `Sparkle` and in green what `Scattering` is multiplied with, and
		// `SparkleGrains` is how many grains lie across one copy of the maps.
		//@{
		core::Name ScatterMap = {};
		float Scattering = 0.0f;
		float Sparkle = 0.0f;
		float SparkleGrains = 512.0f;
		//@}
		//@}
	};

	// The `Material` a part was pointed at with `MaterialInstance`, which wins
	// over a `Material` child. Only a part that was pointed at one has the row,
	// so many parts share one Material without holding a copy of it.
	struct MaterialBinding {
		// Null, dead or not a `Material` reads as no binding.
		ecs::Entity Material = ecs::NULL_ENTITY;
	};
}

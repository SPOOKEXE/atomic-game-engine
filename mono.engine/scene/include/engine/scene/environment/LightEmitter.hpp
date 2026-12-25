#pragma once

// A glowing field of light around its parent, kept apart from any lens.
//
// A `LightEmitter` sits under a part or an attachment the way a
// `ParticleEmitter` or a `PointLight` does: its parent says where it is, and its
// shape is read off the parent's box. It is resolved into the same bounded
// presentation snapshot as a `ShaderLens`, under the built-in `light-field`
// program, so the renderer draws it as an additive HDR glow after every lens has
// warped the scene. A lens therefore bends what is behind it and never glows,
// and a glow can sit on anything without a lens.
//
// The renderer also collects each field as one shadow-casting point light at
// its centre (`render::CollectLights`), so a glow lights surfaces, fog volumes,
// clouds and particles and casts shadows. It is one light, not a set of them:
// the scene light budget is 16 for the whole view, and a field competes for it
// by distance like any `PointLight`.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct ShaderLensState;

	// Where in the parent's shape the field is brightest. Stored as the ordinal,
	// so members may be appended and never reordered.
	enum class LightEmitterShapeStyle : uint8_t {
		// Brightest at the centre, fading out to `Range`. A plain glow.
		Volume = 0,

		// Brightest on the sphere inscribed in the parent's box, fading out to
		// `Range` and dark inside it. A photon ring or a halo round a planet.
		Surface = 1,
	};

	// The authored light field. Widest-first with the flags last and named
	// padding, so the generated snapshot form holds no uninitialised bytes.
	struct LightEmitter {
		// The glow's colour, multiplied by `Brightness`.
		core::Color3 Colour{1.0f, 1.0f, 1.0f};

		// HDR intensity of the glow at its brightest point.
		float Brightness = 1.0f;

		// How far from the centre the field reaches, in metres. It is raised to
		// the surface radius when a `Surface` field would otherwise end inside it.
		float Range = 16.0f;

		// Where the field is brightest.
		LightEmitterShapeStyle ShapeStyle = LightEmitterShapeStyle::Volume;

		// Whether it is drawn.
		bool Enabled = true;

		// Explicit padding retained for the authored component layout.
		uint8_t Reserved[2] = {};
	};

	// The built-in lens program a resolved light field names.
	const core::Name &LightFieldShader();

	// Resolves one light field into a presentation lens record, at the place its
	// parent is drawn at in this picture. The record's
	// `InnerRadius` is the surface radius (zero for `Volume`), `Strength` is the
	// brightness and `Colour` the tint.
	//
	// @param store   The world the emitter lives in.
	// @param entity  The emitter instance.
	// @param emitter Its authored field.
	// @param out     Filled when the field can be drawn.
	// @return `false` when it is disabled, dark, has no reach, has no placed parent
	//         or carries `OutsideWorld`.
	bool ResolveLightEmitter(
		const ecs::Store &store, ecs::Entity entity, const LightEmitter &emitter, ShaderLensState &out
	);
}

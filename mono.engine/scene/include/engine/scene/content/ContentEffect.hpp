#pragma once

// An image grade, and for physical particles a shader, on render content that
// is not a surface camera.
//
// `SurfaceCamera::Effect` grades the image a pane shows. `ContentEffect` puts
// the same closed list (`SurfaceEffect`: night vision, thermal, CCTV, swirl)
// on the content itself, so one emitter, one cloud layer or every part wearing
// one `Material` draws thermal while the rest of the frame does not:
//
//   Material                 parts wearing it (through `SurfaceAppearance`)
//   ParticleEmitter          its billboards
//   PhysicalParticleField    its spheres, which also take `Shader`
//   GpuParticleField         its field particles
//   CloudCompute and below   the cloud layer, `WeatherCompute` included
//
// `Shader` names a `ShaderScript` or a built-in surface shader, resolved like
// `MaterialRef::Shader`. Only `PhysicalParticleField` exposes it: its particles
// are drawn as part rows, so an authored surface reaches them with no new
// binding contract. The other content keeps its own fragment programs.
//
// An optional column: content with no row draws ungraded.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Enums.hpp>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The grade and shader one piece of content asks for.
	//
	// @since v0.26
	struct ContentEffect {
		// Surface shader for content drawn as part rows; invalid for the engine's.
		core::Name Shader = {};
		// The grade applied to this content's final colour.
		SurfaceEffect Effect = SurfaceEffect::None;
		// Explicit padding, for the reason `Components.hpp` opens with.
		uint8_t Reserved[3] = {};
	};

	// The grade `entity` asks for, or `None` without a `ContentEffect`.
	SurfaceEffect ContentEffectOf(const ecs::Store &store, ecs::Entity entity);

	// The shader `entity` asks for, or invalid without a `ContentEffect`.
	core::Name ContentShaderOf(const ecs::Store &store, ecs::Entity entity);

	// The `Effect` property over `ContentEffect`. Reading content with no row
	// gives `None`; writing adds the row.
	ecs::PropertyDescriptor ContentEffectProperty();

	// The `Shader` property over `ContentEffect`, with the same absent-row rule.
	ecs::PropertyDescriptor ContentShaderProperty();
}

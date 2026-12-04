#pragma once

// An image grade and a shader on render content that is not a surface camera.
//
// `SurfaceCamera::Effect` grades the image a pane shows. `ContentEffect` puts
// the same closed list (`SurfaceEffect`: night vision, thermal, CCTV, swirl)
// on the content itself, so one emitter, one cloud layer or every part wearing
// one `Material` draws thermal while the rest of the frame does not:
//
//   Material                 parts wearing it (through `SurfaceAppearance`)
//   ParticleEmitter          its billboards
//   PhysicalParticleField    its spheres
//   GpuParticleField         its field particles
//   CloudCompute and below   the cloud layer, `WeatherCompute` included, and
//                            the precipitation it drops
//   Beam, Trail              their ribbons
//
// `Shader` (a physical field's) and `ContentShader` (the rest) name a
// `ShaderScript` or built-in, resolved like
// `MaterialRef::Shader`, on everything above but `Material`, beams and trails:
//
//   PhysicalParticleField    a surface shader: its spheres are part rows
//   ParticleEmitter, GpuParticleField, clouds
//                            a `Content` hook, `vec4 Content(ContentInput i)`,
//                            compiled into the engine's own particle, field
//                            and cloud programs (see `content-hook.glsl`)
//
// An optional column: content with no row draws ungraded.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Enums.hpp>

#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The grade and shader one piece of content asks for.
	//
	// @since v0.26
	struct ContentEffect {
		// A surface shader for physical particles, a `Content` hook for other
		// content; invalid for the engine's.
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

	// A shader property over `ContentEffect`, with the same absent-row rule:
	// `Shader` on a physical particle field, `ContentShader` on emitters,
	// fields and clouds, where `CloudCompute.Shader` is already the preset.
	ecs::PropertyDescriptor ContentShaderProperty(std::string_view name = "Shader");
}

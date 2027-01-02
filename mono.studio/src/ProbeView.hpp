#pragma once

// Which baked probes a viewport shows: the box of each, and for the renderer what stands in it.

#include <engine/ecs/Entity.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/scene/environment/ReflectionProbe.hpp>

#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {
	struct ProbeView {
		std::vector<engine::scene::LightProbeState> Lights;
		std::vector<engine::scene::ReflectionProbeState> Reflections;

		// Fills both with the probes of a world, or with those selected alone, and adds the edges of
		// their boxes to `lines`. One that is off or not baked is among them.
		void Build(
			const engine::ecs::Store &store,
			bool all,
			std::span<const engine::ecs::Entity> selected,
			std::vector<engine::render::AdornmentLine> &lines
		);
	};
}

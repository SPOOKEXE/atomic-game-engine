#pragma once

// The wind an author sets for a whole world, through `Workspace.GlobalWind` and
// `Workspace.WindScale`.
//
// Presentation state, as all of `Atmosphere.hpp` is: plants, an authored `Vertex` and the
// ripples on water take it. The height of simulated waves, cloth, particles and the drift of
// clouds have settings of their own and do not.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>

#include <type_traits>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// A resource. A world without one has the defaults, which leave the wind as it is.
	//
	// @since v0.28
	struct GlobalWind {
		static constexpr float MAXIMUM_SPEED = 100.0f;
		static constexpr float MAXIMUM_SCALE = 10.0f;

		// Metres a second. Zero leaves the wind to the weather or the clouds.
		core::Vector3 Velocity;
		// How much of the wind is felt: 0 is calm.
		float Scale = 1.0f;

		bool operator==(const GlobalWind &) const = default;
	};

	// One file and one wire format: four floats without padding.
	static_assert(sizeof(GlobalWind) == 16 && std::is_trivially_copyable_v<GlobalWind>);

	// The world's own, or the defaults. A value no property would take, from a file or a peer,
	// is the default.
	[[nodiscard]] GlobalWind GlobalWindOf(const ecs::Store &store);

	// Whether both properties would take what `wind` holds.
	[[nodiscard]] bool IsSoundWind(const GlobalWind &wind);

	// What plants and water feel where the weather, or the clouds, blow with `blowing`.
	[[nodiscard]] core::Vector3 FeltWind(const GlobalWind &wind, const core::Vector3 &blowing);

	// Append-only, with the other scene components.
	void RegisterGlobalWindComponent();

	// Declares `GlobalWind` and `WindScale` on `workspace`.
	void RegisterWindWorkspaceProperties(ecs::ClassId workspace);
}

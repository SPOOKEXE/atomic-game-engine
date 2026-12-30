#pragma once

// The wind an author sets for a whole world, through `Workspace.GlobalWind` and
// `Workspace.WindFromWeather`.
//
// Presentation state, as all of `Atmosphere.hpp` is: plants, an authored `Vertex` and the
// ripples on water take it. The height of simulated waves, cloth, particles and the drift of
// clouds have settings of their own and do not.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>

#include <cstdint>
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

		// Metres a second.
		core::Vector3 Velocity;
		// What a `Velocity` of zero means: 1 leaves the wind to the weather or the clouds, 0 is a
		// calm. A whole word, so that the row has no padding and any bytes of a peer can be read.
		uint32_t FromWeather = 1;

		bool operator==(const GlobalWind &) const = default;
	};

	// One file and one wire format: three floats and a word without padding.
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

	// Declares `GlobalWind` and `WindFromWeather` on `workspace`.
	void RegisterWindWorkspaceProperties(ecs::ClassId workspace);
}

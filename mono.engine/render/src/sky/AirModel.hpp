#pragma once

// The round body under an eye and the air round it, as the rows that `engine-place.glsl` and
// `engine-air.glsl` read.
//
// One place fills them, `PlaceRowsOf`, once for each view. A pass has them in the `Beams` block or
// has room for them in its own. Nothing here names a device type.
//
// @tier L8 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/planets/Planets.hpp>

#include <glm/glm.hpp>

#include <array>
#include <cstddef>

namespace engine::scene {
	class RoundGround;
}

namespace engine::render {
	struct BeamUniforms;

	// The air of one body, in metres and shares of each metre. The numbers of the Earth are those of
	// Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique", 2020.
	struct AirNumbers {
		// Of its zero height.
		double Radius = 6'371'000.0;
		// Where it ends. Zero is a body without air.
		double Top = 0.0;
		// In how many metres each part thins out to a third: gas, haze, and the two whose difference
		// is ozone.
		glm::dvec4 Thins{8'000.0, 1'200.0, 15'000.0, 9'000.0};
		// What a metre at the zero height scatters and takes away. Gas scatters all that it takes.
		//@{
		glm::dvec3 Gas{0.0};
		glm::dvec3 Haze{0.0};
		glm::dvec3 HazeTakes{0.0};
		glm::dvec3 Ozone{0.0};
		//@}
		// How much of the light in haze goes on ahead, 0 to 1.
		double Ahead = 0.8;
		// The share of light that its ground gives back.
		glm::dvec3 Ground{0.3};

		bool operator==(const AirNumbers &) const = default;
	};

	// The air round a planet, by its `HasAir` and what the world's `Atmosphere` says of it.
	AirNumbers AirNumbersOf(const scene::Environment &environment, const scene::TerrainPlanet &planet);

	inline constexpr size_t AIR_SUNS = 12, AIR_FLOORS = 3;

	// What needs sums over the whole sky.
	struct AirTables {
		// Light scattered more than once, for one of sunlight: by the height, and then by the sun.
		std::array<glm::dvec3, AIR_SUNS * AIR_FLOORS> Echo{};
		// The light of the sky on level ground by the sun, for one of sunlight.
		std::array<glm::dvec3, AIR_SUNS> Sky{};
	};
	// A few milliseconds of work for numbers that were not asked for lately. From any thread.
	AirTables AirTablesOf(const AirNumbers &air);

	// How far the sun stands over the horizon in one of the tables' rows, as the difference of sines.
	double AirSunOfRow(size_t row);

	// What is left of sunlight at a height, by the cosine of the sun with up. As `SunThroughAir`.
	glm::dvec3 SunThroughAir(const AirNumbers &air, double altitude, double level);

	// The rows as the shaders number them: see the names in the two files.
	struct PlaceRows {
		std::array<glm::vec4, 12> Head{};
		std::array<glm::vec4, 48> Table{};

		// The way up at the eye.
		glm::vec3 Up() const {
			return Head[0].w > 0.0f ? glm::vec3(Head[0]) : glm::vec3{0.0f, 1.0f, 0.0f};
		}
		// What of the light of the sun and of the sky is there at the eye, one in a flat world: for
		// particles, fog and water, which are all lit alike.
		//@{
		const glm::vec4 &SunHere() const {
			return Head[10];
		}
		const glm::vec4 &SkyHere() const {
			return Head[11];
		}
		//@}
		// Whatever is drawn with these adds the air before itself. The pass of the sky does that for
		// all that is drawn before it.
		PlaceRows WithAirBefore() const;
	};
	// For a view from `eye`. A flat world has +Y up, and all else zero.
	//
	// @param ground What is drawn of the bodies, or null. A way past its horizon meets no stand-in
	//   for ground until it is as low as that ground goes.
	PlaceRows PlaceRowsOf(
		const scene::WorldLighting &lighting,
		const core::Vector3 &eye,
		const scene::RoundGround *ground = nullptr
	);

	// Lays them into the block of the sun's wide maps, which every lit pass binds.
	void PutPlace(BeamUniforms &beams, const PlaceRows &rows);

	// `lighting` as it is at the eye of `rows`, for what is lit alike all over a view.
	scene::WorldLighting LightingHere(scene::WorldLighting lighting, const PlaceRows &rows);
}

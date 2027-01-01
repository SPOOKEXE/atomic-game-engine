#pragma once

// The seas, lakes and rivers of a world's round bodies at one moment.
//
// A planet with `HasSea` has a sea, and every hollow of its map that holds a lake is full to
// its rim, without anybody asking. An `Ocean` in the world says how the seas look and how
// their waves run, and a `Terrain` says it of the lakes and rivers. One that is a child of a
// planet speaks for that planet alone.
//
// The rivers are those of the land, `scene::PlanetRivers`: water runs in every bed the ground
// has, with the current of its map. A river carries what floats on it and has no waves of the wind. Where
// it gets to still water neither its height nor its current nor the waves have a step, `RoundMouths`.
//
// Up differs from place to place, so the water at a place is given as flat water in a frame of
// its own there (`LevelAt`), and whatever knows flat water works in that frame.
//
// **Waves have no seam round the ball.** Each wave runs from one point of the ball to the
// one opposite, and its phase is the way it has come along the ground. So its crests lie as
// far apart everywhere as on a flat sea, and only at those two points, which are others for
// every wave, does it fade out. `RoundWavesAt` in `engine-water-round.glsl` is its twin.
//
// @tier L9 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/water/WaterField.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

namespace engine::water {
	class RoundMouths;

	// How the seas, or the lakes and rivers, of some bodies look and move.
	struct RoundDress {
		// The `WaterBody` that says so, or the planet itself where none does.
		ecs::Entity Body;
		// arch-waiver ecs-copy: taken again each time the water is compiled.
		scene::WaterBody Settings;
		scene::WaterWaves Waving;
		// Of a flat sea whose zero is the point of the ball straight up from its middle. The
		// phase of each wave leaves out where that is.
		WaveSet Waves;
	};

	// One wave seen from a place on the ball.
	struct RoundWave {
		// The way it runs there over X and Z of the level frame, times the cosine of `Sine`'s
		// angle, and the sine of the angle it has come from halfway between its two points.
		//@{
		float AxisX = 0.0f, AxisZ = 0.0f;
		float Sine = 0.0f;
		//@}
		// Radians at the place now, from -pi to pi.
		float Phase = 0.0f;
	};

	// Water of a round body as flat water, in a frame where the place asked about is zero.
	struct LevelWater {
		// One body of the shape `Ocean`, or none where the ground is dry.
		WaterField Field;
		// From that frame to the world's.
		core::CFrame Frame;
		// Metres that the place lies over the zero height of the body.
		double Altitude = 0.0;
		// Which of `RoundWater::Dresses` the water there wears, where `Field` has any.
		size_t Dress = 0;
	};

	// All water of the round bodies of a world, and what each kind of it looks like.
	struct RoundWater {
		// The water of one body.
		struct Ball {
			// From the origin of the world, as a `Transform` is.
			scene::PlanetPlace Middle{};
			double Radius = 0.0;
			// Metres over the zero height.
			double Sea = 0.0;
			bool HasSea = false;
			// Its land, or null while the world has no smooth ground. Then all of it is deep.
			std::shared_ptr<const scene::PlanetGround> Land;
			// Where its rivers come to still water, or null where none does.
			std::shared_ptr<const RoundMouths> Mouths;
			// In `Dresses`.
			size_t SeaDress = 0, LakeDress = 0;
			// No water of it is over this many metres, waves included.
			double Highest = 0.0;

			// The lake over a place whose ground is at `bed`, or one with a share of zero. One that
			// is lower than the sea is a bay of it.
			[[nodiscard]] scene::PlanetLake LakeOver(const scene::PlanetPlace &up, double bed) const;
		};
		// In the order of `scene::PlanetsOf`.
		std::vector<Ball> Balls;
		std::vector<RoundDress> Dresses;
		// The planets left out because their land was still on its way.
		// arch-waiver ecs-copy: whom to ask after until the land is here, for this water is made again then.
		std::vector<scene::TerrainPlanet> Awaited;

		// The body whose zero height is nearest to a place. There is one.
		[[nodiscard]] const Ball &Nearest(const core::Vector3 &place) const;

		// The water over and under a place.
		// @threadsafe
		[[nodiscard]] LevelWater LevelAt(const core::Vector3 &place) const;

		// The water at a place, with its heights over the zero height of the body and all ways in
		// the world's axes.
		// @threadsafe
		[[nodiscard]] std::optional<WaterSample> At(const core::Vector3 &place) const;

		// The same with its heights over the place, along the way up there.
		// @threadsafe
		[[nodiscard]] std::optional<WaterSample> Over(const core::Vector3 &place) const;

		// Whether water may reach what is `reach` metres round a place. Never wrong when it says no.
		[[nodiscard]] bool Reaches(const core::Vector3 &place, float reach) const;

		// Null when `body` speaks for no water here.
		[[nodiscard]] const RoundDress *Of(ecs::Entity body) const;
	};

	// The frame at a place whose Y is `up`, turned from the world's axes by the shortest way.
	[[nodiscard]] core::CFrame LevelFrame(const core::Vector3 &place, const scene::PlanetPlace &up);

	// How far the way a wave starts in, `Wave::DirectionX` and `DirectionZ`, is raised out of the plane
	// of the equator, as the sine of the angle. Were none of them raised, they would all run along the
	// equator where they get to it, and the sea there would be one of straight furrows.
	//
	// @param index Of the wave in its set.
	[[nodiscard]] double RoundWaveRise(int32_t index);

	// How a wave looks from a place, in a frame there.
	//
	// @param wave   Of `RoundDress::Waves`.
	// @param radius Of the ball the waves run on, in metres.
	// @param up     Of length one.
	// @param frame  Only how it is turned counts.
	// @param rise   From `RoundWaveRise`.
	[[nodiscard]] RoundWave RoundWaveAt(
		const Wave &wave,
		double radius,
		const scene::PlanetPlace &up,
		const core::CFrame &frame,
		double rise = 0.0
	);

	// The share of its height a wave has that far from one of its two points, by the cosine that
	// `RoundWave` tells of. The shader has the same curve.
	[[nodiscard]] float RoundWaveShare(float waveNumber, double radius, double cosine);

	// The waves of a ball round a place, as those of flat water in a frame there. They are right to
	// a hundredth of a radian for as far as a boat is long.
	[[nodiscard]] WaveSet RoundWavesAt(
		const WaveSet &waves, double radius, const scene::PlanetPlace &up, const core::CFrame &frame
	);

	// Whether any body of a world may have water of its own.
	[[nodiscard]] bool HasRoundWater(ecs::Store &store);

	// Prepares it at `seconds`, or null in a world without round bodies.
	[[nodiscard]] std::shared_ptr<const RoundWater> CompileRoundWater(ecs::Store &store, double seconds);
}

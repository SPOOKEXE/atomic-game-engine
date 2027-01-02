#pragma once

// The rivers of a round body near one place, laid out as those of flat water, for whoever draws
// them: the water at a place itself is `RoundWater::At`.
//
// A place on such water is told by metres along the ground from the middle of the window, over X
// and Z, and by its height over the zero height of the body. So a river falls there as much as it
// does on the ball, and `RiverChannels` cuts it as it cuts any other.
//
// @tier L9 · shared

#include <engine/scene/planets/Planets.hpp>
#include <engine/water/RiverChannels.hpp>
#include <engine/water/RoundWater.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace engine::water {
	// How much of the rivers a window has.
	enum class RiverDetail : uint8_t {
		// Cross-sections of all of them, for water to be drawn by.
		Channels,
		// Where they run and no more, through the narrow arms of lakes too, for a picture of a wide piece of
		// the ground.
		Lines,
	};

	// The rivers round one place of a body, and the frame they are laid out in.
	struct RiverWindow {
		// The way out through its middle, and what its X and Z go along there.
		//@{
		scene::PlanetPlace Up{0.0, 1.0, 0.0};
		scene::PlanetPlace AxisX{1.0, 0.0, 0.0}, AxisZ{0.0, 0.0, 1.0};
		//@}
		double Radius = 1.0;
		// Where its middle lies in the pattern of ripples and foam, in metres over X and Z.
		std::array<double, 2> Pattern{};
		// Metres from the middle that every river is known to.
		double Reach = 0.0;
		// Null where none runs, and for `RiverDetail::Lines`.
		std::shared_ptr<const RiverChannels> Channels;
		// Of `RiverDetail::Lines`: the points in the middle of the rivers, a stretch after the other.
		//@{
		std::vector<ChannelPoint> Points;
		std::vector<RiverStretch> Stretches;
		//@}

		// Metres over X and Z along the ground to a place, and the way back.
		//@{
		[[nodiscard]] std::array<double, 2> To(const scene::PlanetPlace &way) const;
		[[nodiscard]] scene::PlanetPlace WayAt(double x, double z) const;
		//@}
	};

	// How much earth a river carries, as `ChannelPoint::Silt`: a cold steep brook next to none, and a wide
	// slow river in warm wet land all it can.
	//
	// @param width       Metres across it.
	// @param slope       Metres it falls for each metre along it.
	// @param temperature Mean degrees Celsius there.
	// @param moisture    0 a desert to 1 a rain forest.
	[[nodiscard]] float RiverSiltOf(float width, float slope, float temperature, float moisture);

	// The same at both ends of a course of `scene::PlanetRivers`, and what lies between goes from one to the
	// other by the way along it. So every window says the same of it.
	//
	// @param node One that has a `Next`.
	// @threadsafe
	[[nodiscard]] std::array<double, 2> RiverSiltFrom(const RoundWater::Ball &ball, uint32_t node);

	// So close to the level of still water a river is a part of that.
	inline constexpr double RIVER_STILL = 0.02;
	// So far over it a river hides it. In between the two are the same water, see `RoundMouths`.
	inline constexpr double RIVER_HIDES = 0.12;
	// How much of a river is seen so many metres over still water, 0 to 1. `RiverOverStill` of
	// `water-round.glsl`.
	[[nodiscard]] float RiverShown(float over);
	// So many parts are laid of the way between two points of a river.
	inline constexpr uint32_t RIVER_PARTS = 4;
	// How much of what is round a place has to be a lake for its water to cover the middle of a river.
	inline constexpr float RIVER_IN_LAKE = 0.3f;
	// Metres that a river at some place lies over the still water there, below zero under it, and no more
	// than one either way.
	//
	// @param level  Metres of its water over the zero height.
	// @param inLake As `RIVER_IN_LAKE`.
	// @threadsafe
	[[nodiscard]] double
	RiverOver(const RoundWater::Ball &ball, const scene::PlanetPlace &way, double level, float inLake);

	// Lays out the rivers within `reach` metres of a place. Where one runs through still water it is
	// left out, and it goes under that a little way in.
	//
	// It asks every river of the ball and takes some milliseconds: a task for a worker.
	//
	// @param reach  At most a tenth of the radius counts, and a quarter for `RiverDetail::Lines`.
	// @param before The window the eye leaves for this one. The pattern on the water goes on from there.
	// @threadsafe
	[[nodiscard]] RiverWindow LayRivers(
		const RoundWater::Ball &ball,
		const scene::PlanetPlace &up,
		double reach,
		RiverDetail detail = RiverDetail::Channels,
		const RiverWindow *before = nullptr
	);
}

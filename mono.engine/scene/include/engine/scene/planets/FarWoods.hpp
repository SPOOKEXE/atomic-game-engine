#pragma once

// The woods and the low plants of a round body as one mass, for whoever draws them from too far away for
// plants.
//
// How much of a place lies under crowns follows from its climate, by the biomes that plants are
// placed by, so a small table over the climate says it. Whether a very place is in a wood or in
// the open is `WoodedAt`. `terrain-woods.glsl` has the same function, so a rim that is seen
// from space is the rim one walks through.
//
// @tier L7 · shared

#include <engine/scene/planets/Planets.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace engine::scene {
	// Whole metres that a layer's seed moves the pattern of its copses by, along each axis.
	using WoodShift = std::array<int32_t, 3>;
	WoodShift WoodShiftOf(uint64_t seed);

	// How much of the whole wood stands at a very place: 1 inside, 0 in the open, and less than one
	// along a rim some 30 m wide, where its trees thin out. The same bits on every machine.
	//
	// Copses are some 60 to 100 m apart. Whole tracts of 2 to 16 km have more or fewer of them, and
	// what is mostly wood has its glades in some of those, so that a forest has a shape from space.
	//
	// @param part What share of the land there lies under forests and copses, on average.
	// @param foot Metres from the middle of the body, at its zero height.
	// @threadsafe
	float WoodedAt(float part, const PlanetPlace &foot, const WoodShift &shift);

	// How thick trees stand at a very place where they have room, by how thick they do on average: from
	// next to none to twice as thick, in groups some 100 m apart. A closed wood has no room for any.
	//
	// @param cover The share of the ground under crowns where the wood of the place is whole.
	// @param foot  As `WoodedAt` has it.
	// @threadsafe
	float GroupedAt(float cover, const PlanetPlace &foot, const WoodShift &shift);

	// The share of a full stand that shrubs of open land come to at a very place: all of them in a thicket
	// some 50 m wide and none between two. Over a wide land it is `THICKETS`.
	//
	// @param foot As `WoodedAt` has it.
	// @threadsafe
	float ThicketAt(const PlanetPlace &foot, const WoodShift &shift);
	inline constexpr float THICKETS = 0.5f;

	// Where a very place is among the groves of a wood, from 0 to 1, each stretch of that on as much land as
	// any other as long. Trees of a kind stand together by it, in groves 100 to 200 m wide.
	//
	// @param foot As `WoodedAt` has it.
	// @threadsafe
	float GroveAt(const PlanetPlace &foot, const WoodShift &shift);
	// Think of the trees of a place in a row, kind after kind, that runs from 0 to 1. This is how much of a
	// grove are those from one point of the row to another. Over a wide land it is what lies between.
	//
	// @param grove As `GroveAt` gives it.
	// @threadsafe
	float GroveShare(float grove, float from, float to);
	// How much of that row one grove holds, and how much of the grove are trees from anywhere in the row.
	inline constexpr float GROVE_WIDE = 0.25f, GROVE_STRAYS = 0.08f;

	// The wood of each climate, on each planet.
	struct FarWoods {
		// Texels along the degrees, the moisture and the metres over the sea.
		static constexpr uint32_t WARMTHS = 64, DAMPS = 32, WATERS = 8;
		static constexpr size_t PAGE = size_t{WARMTHS} * DAMPS * WATERS;
		// How many stretches of the row of its trees, as `GroveShare` has it, have a colour of their own.
		static constexpr uint32_t KINDS = 6;
		static constexpr uint32_t PAGES = 9 + KINDS;
		// Degrees from level on which few kinds of trees still stand. Those have a page of their own.
		static constexpr float STEEP = 40.0f;
		// What the ends of the table stand for. Moisture goes from 0 to 1.
		//@{
		static constexpr float COLDEST = -20.0f, WARMEST = 44.0f;
		static constexpr float HIGHEST = 98.0f;
		//@}
		// Metres that 255 stands for.
		//@{
		static constexpr float TALLEST = 80.0f, WIDEST = 32.0f;
		static constexpr float SHRUB_TALLEST = 5.0f, SHRUB_WIDEST = 8.0f, GRASS_TALLEST = 2.0f;
		//@}

		// Metres from the eye at which the last tree stands.
		float From = 0.0f;
		// The same for ground cover and for shrubs, of which the smallest end sooner.
		float GrassTo = 0.0f, ShrubsTo = 0.0f;
		// How much of the woods the layer grows: its `Density`, up to all of them.
		float Stands = 1.0f;
		// How much its crowns keep the light from themselves: its `CrownShade`.
		float Shade = 0.0f;
		WoodShift Shift{};
		// How many tables stand one after the other in `Pages`: one for each body of the ground in its order,
		// or a single one where all of them grow the same.
		uint32_t Planets = 1;
		// `PAGES` for each table, warmth after warmth:
		// 1. the shares under crowns in a wood and in the open, the part that is wood, the metres
		//    of a tree by `TALLEST`;
		// 2. the square root of the crowns' linear colour, the metres of a crown by `WIDEST`;
		// 3. to 8. the same colour of each of the `KINDS`, and how much of their crowns are cones;
		// 9. of shrubs in the open the share of the ground inside their outlines, the metres of one by
		//    `SHRUB_TALLEST` and across by `SHRUB_WIDEST`, and how much of an outline leaves fill;
		// 10. the square root of their linear colour, and the share of the ground that the leaves of
		//    ground cover hide;
		// 11. the square root of that of the darker shrubs, and how much of the outlines are theirs;
		// 12. the square root of that of ground cover, and its metres by `GRASS_TALLEST`;
		// 13. how much of it is desert, how much is hot coast, whose beaches are bare in stretches, how much
		//    of the outlines of its shrubs gather in bushes, and how much of all its crowns are cones;
		// 14. as in 3., of those trees alone that stand on land `STEEP` degrees steep;
		// 15. as in 10. and 12. the colour of the ground cover at the very edge of the water, and the share
		// of
		//    the ground that it hides.
		std::shared_ptr<const std::vector<std::array<uint8_t, 4>>> Pages;
		// Of all of that. Never zero.
		uint64_t Signature = 0;
	};
	// Ground so near that plants of the layer belong there, and they have not come yet.
	struct BareSquare {
		// Metres from the world's zero.
		PlanetPlace Middle{};
		// Metres from there to a side.
		float Half = 0.0f;
		// How much of the ground cover and of the shrubs is missing. It falls to zero over the ticks after
		// they came.
		//@{
		float Grass = 0.0f, Shrubs = 0.0f;
		//@}

		bool operator==(const BareSquare &) const = default;
	};

	// Ground whose plants somebody took away, and which is wide enough to be seen from past the last tree.
	struct ClearedPlace {
		// Metres from the world's zero.
		PlanetPlace Middle{};
		float Radius = 0.0f;

		bool operator==(const ClearedPlace &) const = default;
	};

	// The resource. Empty where no plants reach far, or the ground is flat.
	struct FarWoodsShown {
		std::shared_ptr<const FarWoods> Woods;
		// Null while nothing is missing.
		std::shared_ptr<const std::vector<BareSquare>> Bare;
		// Null where nothing so wide was cleared.
		std::shared_ptr<const std::vector<ClearedPlace>> Cleared;
	};
}

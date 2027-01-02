#pragma once

// Ground made of a signed distance: hills from the world's height function,
// caves, cliffs and arches where somebody dug or built.
//
// `Workspace.Terrain` keeps the recipe it always had. Its `Smooth` switch turns
// the same recipe from grid chunks into a field that brushes and scripts edit
// in place, that collides as it looks, and that a renderer draws to the horizon
// at falling detail.
//
// What was edited lives in `TerrainRegion` instances under the Terrain, 32
// voxels a side, which save and replicate like any instance, so a stroke sends
// the regions it touched and nothing else. Everything drawn or collided is built
// from them and the recipe on each machine.
//
// `TerrainLayer` instances say what covers the ground: a colour each, and the
// slopes and heights it covers.
//
// A `TerrainPlanet` under the Terrain makes the ground round. A world has flat ground or
// planets and never both, so with one the recipe, its islands, rivers, roads and pads are
// left out. Brushes, rays and collision work on every side of a planet as they do on a hill.
//
// Water can be painted beside the ground, with the same brushes and in regions of its
// own. It stays where it was put, and where ground and water share a place the ground hides it.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/TerrainIsles.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	class BlockGround;

	// On the Terrain instance: how its ground is meshed when it is smooth.
	struct SmoothTerrain {
		// Metres between two samples of the field. Edits are stored at it, so a
		// change of it stretches them.
		float VoxelSize = 1.0f;
		// Metres from the eye the ground is drawn.
		float Horizon = 4096.0f;
		// How many of its own widths away a chunk is drawn at full detail. More is
		// finer and slower.
		float Detail = 3.0f;
		// Square kilometres of land that make a stream when their rain comes together,
		// or zero for no rivers. Only islands have them: see `RegisterTerrainGenerator`.
		float RiverCatchment = 0.0f;
		// Off is the grid of `Terrain`.
		bool Smooth = false;
		// Explicit padding.
		std::array<uint8_t, 3> Reserved{};
	};
	inline constexpr float MINIMUM_VOXEL_SIZE = 0.125f;
	inline constexpr float MAXIMUM_VOXEL_SIZE = 64.0f;
	inline constexpr float MAXIMUM_TERRAIN_HORIZON = 500'000.0f;
	// The most a `RiverCatchment` may be, and the least that is not zero: under it there
	// are more streams than land between them. `Island`, whose valleys are wider, has no more
	// of them under 0.25.
	inline constexpr float MINIMUM_RIVER_CATCHMENT = 0.02f;
	inline constexpr float MAXIMUM_RIVER_CATCHMENT = 1000.0f;

	// Bricks along one side of a region.
	inline constexpr int32_t TERRAIN_REGION = 2;
	inline constexpr size_t TERRAIN_REGION_BRICKS = 8;

	// The edited bricks of one cube of the world, 32 voxels a side.
	struct TerrainRegion {
		// In regions from the world's zero.
		int32_t X = 0, Y = 0, Z = 0;
		// x fastest, then y, then z. Null is untouched ground.
		std::array<std::shared_ptr<const TerrainBrick>, TERRAIN_REGION_BRICKS> Bricks;
		// Of each brick, zero for a null one.
		std::array<uint64_t, TERRAIN_REGION_BRICKS> Signatures{};
		// A signature of the bricks and the place. Never zero once written.
		uint64_t Key = 0;
		// All of it in the form `ReadTerrainRegion` gives, where that is known: it came that way,
		// and is sent, saved and put away again without being packed twice. Null after an edit.
		std::shared_ptr<const std::vector<std::byte>> Packed;
		TerrainMatter Matter = TerrainMatter::Ground;
		// Explicit padding.
		std::array<uint8_t, 7> Reserved{};
	};

	// The most layers one world's ground has, and so the most a brush can paint.
	inline constexpr size_t MAXIMUM_TERRAIN_LAYERS = 16;

	// One thing the ground is made of, a child of the Terrain. Layers lie over
	// each other in the order of `Index`, each where the slope and the height are
	// in its range.
	struct TerrainLayer {
		// A published material whose maps cover it, or none for a plain colour. The
		// colour multiplies them, and the roughness is for one without such a map.
		core::Name Material = {};
		// Metres one copy of the maps covers.
		float TileSize = 4.0f;
		core::Color3 Colour{1.0f, 1.0f, 1.0f};
		float Roughness = 0.9f;
		// Degrees from level.
		//@{
		float MinimumSlope = 0.0f;
		float MaximumSlope = 90.0f;
		//@}
		// Metres above the world's zero, or above a round body's zero height.
		//@{
		float MinimumHeight = -1.0e6f;
		float MaximumHeight = 1.0e6f;
		//@}
		// How wide the edges of those ranges are: degrees and metres.
		//@{
		float SlopeBlend = 6.0f;
		float HeightBlend = 6.0f;
		//@}
		// Metres from the eye at which it starts to show, for what stands on the
		// ground near by and is only a colour far off, such as a forest.
		float From = 0.0f;
		// Metres between the crowns of the wood that a layer with `From` stands
		// for, or zero for an even cover.
		float CrownSize = 0.0f;
		// Metres from the edge of a river or a pond of the ground that it covers, with the
		// bed, or zero for one that lies everywhere. Not for one with a `From`.
		float NearWater = 0.0f;
		// The share of the ground in its ranges that it covers, in patches about `PatchSize`
		// metres across, which is taken to the nearest power of two.
		//@{
		float Cover = 1.0f;
		float PatchSize = 32.0f;
		//@}
		// How much of the light from above the crowns over a place have to stop for it to lie
		// there, or zero for one that asks for no trees. Of plants with a `CrownShade`, as far
		// as their map goes. Rays know of no crowns, so to them it lies nowhere.
		float UnderTrees = 0.0f;
		// Grass past the last real plant: slices of the ground itself, each with the tufts
		// that reach so high. How many metres it stands, zero for none, how far from the eye
		// it is whole, which it grows to over the two fifths before that, and how many metres
		// lie between its tufts. Its blades have the ground's colour times `TurfColour`. Not
		// for a layer with a `From`.
		//@{
		float TurfHeight = 0.0f;
		float TurfFrom = 60.0f;
		float TurfSize = 0.6f;
		core::Color3 TurfColour{1.0f, 1.0f, 1.0f};
		//@}
		// The climate it likes on a round body, as `PlanetClimate` has it: mean degrees Celsius,
		// moisture and how hard the rock is, and how wide the ends of the first two are. The ends
		// of the rock are a fifth wide. Flat ground has no climate, so there these say nothing.
		//@{
		float MinimumTemperature = -1000.0f;
		float MaximumTemperature = 1000.0f;
		float TemperatureBlend = 6.0f;
		float MinimumMoisture = 0.0f;
		float MaximumMoisture = 1.0f;
		float MoistureBlend = 0.15f;
		float MinimumRock = 0.0f;
		float MaximumRock = 1.0f;
		//@}
		// Which layer it is, which is what a painted corner stores.
		uint8_t Index = 0;
		// Off leaves the layer to brushes and scripts.
		bool Grows = true;
		// Explicit padding.
		std::array<uint8_t, 2> Reserved{};

		bool operator==(const TerrainLayer &) const = default;
	};

	// The ground of a world at one moment. A worker keeps it and reads it while
	// the world goes on changing.
	struct TerrainSnapshot {
		std::shared_ptr<const TerrainVolume> Volume;
		TerrainHeightFunction Height = nullptr;
		// The land in place of what `Height` says, for the generator `Isles`, or null.
		std::shared_ptr<const TerrainIsles> Isles;
		// Cut into the ground `Height` makes. Null without any.
		std::shared_ptr<const RiverNetwork> Rivers;
		// The roads and pads worked into both. Null without any.
		std::shared_ptr<const TerrainWorks> Works;
		// The planets in place of all of the above, or null. Then `Height` is null as well.
		std::shared_ptr<const RoundGround> Round;
		// The planets that have no ground yet, because their maps are on their way, or null.
		// `Round` is without them, and null when there are no others.
		std::shared_ptr<const PlanetSet> Awaited;
		// The cubes the land is made of, or null for ground that is not: see `BlockGround.hpp`. Then
		// `Volume` is their edits, `VoxelSize` the width of one, and `Field` the height of the
		// column a corner is in.
		std::shared_ptr<const BlockGround> Blocks;
		uint64_t Seed = 0;
		float VerticalExtent = 0.0f;
		float VoxelSize = 1.0f;
		// A signature of the recipe, without the edits. Never zero.
		uint64_t Recipe = 0;
		// The same without roads and pads.
		uint64_t Land = 0;
		// Whether islands or rivers for newer settings are still being worked out. Until they are
		// there the ground is the one before, or none at all, so a bed never opens in
		// ground somebody has seen without it.
		bool Growing = false;

		// The land as it was generated, without rivers and edits, in metres. Not where
		// `Height` is null.
		float LandAt(double x, double z) const;
		// A signature of what the recipe makes in a box along the ground, in metres. Never
		// zero. A road elsewhere does not change it, so what is kept of a place by it is
		// not made again for one.
		uint64_t RecipeOver(const std::array<double, 2> &low, const std::array<double, 2> &high) const;
		// Reads this object, which must stay where it is.
		TerrainField Field() const;
		// The heights the surface lies between, in metres.
		std::array<double, 2> Heights() const;
	};

	// The settings on the world's Terrain, clamped, or the defaults.
	SmoothTerrain SmoothTerrainSettings(const ecs::Store &store);
	// Whether the world's ground is a field. `Terrain::Enabled` says only whether
	// the recipe puts ground into it, so what somebody built stands without one.
	bool HasSmoothTerrain(const ecs::Store &store);

	// What a caller does while the islands and the rivers of the ground are being worked
	// out, which takes about a second once for each seed.
	enum class TerrainWait : uint8_t {
		// Takes the ground as `TerrainSnapshot::Growing` says. For what is asked again
		// each frame.
		Never,
		// Waits when there is no ground yet, so that nothing falls through it.
		Start,
		// Waits. For what needs the answer for the settings as they are, such as a script.
		Always,
	};

	// The ground now. Gathers the regions again when one has changed.
	TerrainSnapshot TerrainSnapshotOf(ecs::Store &store, TerrainWait wait = TerrainWait::Always);

	// The water that was painted, as a field whose inside is water. It has no height
	// function and no rivers, so its volume is all of it, and that is empty in a world
	// without any or without smooth ground.
	TerrainSnapshot PaintedWaterOf(ecs::Store &store);

	// Changes the ground, or the painted water. Creates and removes regions as it needs,
	// so an empty world stays empty when a hole is filled again.
	//
	// The first water in a world without a `WaterBody` of the shape `Terrain` brings one, which
	// says how it looks and moves: painted water is there only while such a body is enabled.
	//
	// @param edit  With its centre in metres from the world's zero.
	// @param store A world this machine may write: a replica is told its ground.
	// @return False when nothing was changed because the edit is refused.
	bool
	EditTerrain(ecs::Store &store, const TerrainEdit &edit, TerrainMatter matter = TerrainMatter::Ground);

	// `EditTerrain` for a script. A large edit of a planet's ground is more than a tick can do, so in
	// a world that runs it is worked out behind the ticks and lands some ticks later, all of it in
	// one and in the same tick on every machine. Whoever asks for the ground there with
	// `BringTerrainEdits` or changes it has it land at once, so a script reads what it did.
	bool
	EditTerrainSoon(ecs::Store &store, const TerrainEdit &edit, TerrainMatter matter = TerrainMatter::Ground);
	// Counts a tick for them. Before `PageTerrainEdits`.
	void StepLateTerrainEdits(ecs::Store &store);
	// Has all of them land now.
	void LandTerrainEdits(ecs::Store &store);

	// Puts whole bricks in, or takes them out where the handle is null. What an
	// editor's undo and a script's voxels use.
	bool SetTerrainBricks(
		ecs::Store &store,
		std::span<const TerrainPlacedBrick> bricks,
		TerrainMatter matter = TerrainMatter::Ground
	);

	// The bricks that differ between two volumes, in key order.
	void ChangedTerrainBricks(
		const TerrainVolume &before, const TerrainVolume &after, std::vector<TerrainBrickKey> &out
	);

	// The rectangle in which the ground of two volumes differs, with what is beside
	// an edit and reads it for its slope. For whoever keeps something made from the
	// ground and has to make the changed part again.
	//
	// @param voxelSize Of both.
	// @param low,high  Metres from the world's zero, along x and z.
	// @return False when they are the same, and the rectangle is as it was.
	bool ChangedTerrainArea(
		const TerrainVolume &before,
		const TerrainVolume &after,
		float voxelSize,
		std::array<double, 2> &low,
		std::array<double, 2> &high
	);

	// The same as a box, for round ground.
	bool ChangedTerrainBox(
		const TerrainVolume &before,
		const TerrainVolume &after,
		float voxelSize,
		std::array<double, 3> &low,
		std::array<double, 3> &high
	);

	// The layers of the world's ground by `Index`, the first of two that share
	// one. Some plain ones when it has none.
	std::vector<TerrainLayer> TerrainLayersOf(ecs::Store &store);

	// How far a point is above the ground, in metres, negative inside it. The
	// field between its samples.
	float TerrainDistanceAt(const TerrainField &field, const std::array<double, 3> &place);
	// The same of all the ground of a world.
	//
	// @return False where a planet that still waits for its map may turn out to have nearer ground.
	bool
	TerrainDistanceTo(const TerrainSnapshot &ground, const std::array<double, 3> &place, float &distance);

	// The top of the ground over one point.
	struct TerrainFooting {
		// Metres from the world's zero.
		double Height = 0.0;
		// Of length one, out of the ground.
		core::Vector3 Normal{0.0f, 1.0f, 0.0f};
		// The painted layer there, or `TERRAIN_NATURAL`.
		uint8_t Material = TERRAIN_NATURAL;
	};

	// Where something set down from above stands, edits included. For what puts
	// many things on the ground: a column nobody edited costs four heights.
	//
	// @param x,z Metres from the world's zero, so a caller with a `Transform`
	//            adds the origin with `world::WorldPointOf`.
	// @return False over a hole that goes through, or without ground. Always on round
	//         ground, which has no columns: see `RoundFootingAt`.
	bool TerrainFootingAt(const TerrainSnapshot &ground, double x, double z, TerrainFooting &out);

	// The top of round ground over or under one place.
	struct RoundFooting {
		// Metres from the world's zero.
		PlanetPlace Place{};
		// Of length one: out of the ground, and out of the body.
		//@{
		core::Vector3 Normal{0.0f, 1.0f, 0.0f};
		core::Vector3 Up{0.0f, 1.0f, 0.0f};
		//@}
		// Metres over the zero height of the body.
		double Altitude = 0.0;
		// The painted layer there, or `TERRAIN_NATURAL`.
		uint8_t Material = TERRAIN_NATURAL;
	};

	// `TerrainFootingAt` for round ground: where something set down along the pull of the
	// nearest body stands, edits included. Four heights where nobody edited. What was built
	// more than `ROUND_FOOTING_ABOVE` voxels over the highest land is not looked for.
	//
	// @param place Metres from the world's zero, at any height.
	// @return False over a hole that goes through, or on flat ground.
	bool RoundFootingAt(const TerrainSnapshot &ground, const PlanetPlace &place, RoundFooting &out);
	inline constexpr double ROUND_FOOTING_ABOVE = 256.0;

	// The same where the caller already has the heights, which are nearly all of the cost. Things
	// closer together than a voxel share their four columns.
	//
	// @param heights `TerrainField::HeightAt` of the four columns round the place, x first.
	bool TerrainFootingAt(
		const TerrainSnapshot &ground,
		double x,
		double z,
		const std::array<float, 4> &heights,
		TerrainFooting &out
	);

	// Where a line straight up and down goes through painted water.
	struct PaintedWaterSpan {
		// Metres from the world's zero.
		//@{
		double Top = 0.0;
		double Bottom = 0.0;
		//@}
		// Of length one, out of the water at its top.
		core::Vector3 Normal{0.0f, 1.0f, 0.0f};
	};

	// The painted water a place is in, or the first one under it. Water may hang over other
	// water, and each is a span of its own.
	//
	// @param water From `PaintedWaterOf`.
	// @param place Metres from the world's zero.
	// @return False without any there.
	bool
	PaintedWaterAt(const TerrainSnapshot &water, const std::array<double, 3> &place, PaintedWaterSpan &out);

	// The box round all painted water, in metres from the world's zero. False without any.
	bool
	PaintedWaterBounds(const TerrainSnapshot &water, std::array<double, 3> &low, std::array<double, 3> &high);

	// A signature of the edits in a rectangle, in metres from the world's zero.
	// Zero where there are none. With `TerrainSnapshot::Recipe` it says whether
	// anything that stands on the rectangle must be set down again.
	uint64_t TerrainEditSignature(
		const TerrainSnapshot &ground, const std::array<double, 2> &low, const std::array<double, 2> &high
	);
	// The same for a box, which is what round ground needs.
	uint64_t TerrainEditSignatureInBox(
		const TerrainSnapshot &ground, const std::array<double, 3> &low, const std::array<double, 3> &high
	);

	// Where a line first meets the ground, worked out from the field, so it needs
	// no chunk near by.
	//
	// @param from      Metres from the world's zero.
	// @param direction Of length one.
	// @param reach     Metres the line goes, at most `MAXIMUM_TERRAIN_HORIZON` over flat ground.
	// @param hit       Within a hundredth of a voxel of the ground.
	// @return False when it meets none, or starts inside the ground.
	bool TerrainHit(
		const TerrainSnapshot &ground,
		const std::array<double, 3> &from,
		const core::Vector3 &direction,
		double reach,
		std::array<double, 3> &hit
	);

	// The components and classes. Called by the scene's own registration.
	//@{
	void RegisterTerrainComponents();
	void RegisterTerrainRivers();
	void RegisterTerrainClasses(ecs::ClassId instance, ecs::ClassId terrain);
	//@}
}

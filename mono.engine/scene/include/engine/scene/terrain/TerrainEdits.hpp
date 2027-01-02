#pragma once

// Which edits of the ground are in memory, which machine is told of them, and how a game
// keeps them somewhere of its own.
//
// Smooth ground is edited in `TerrainRegion`s of 32 voxels a side. On flat ground all of
// them stand in the world and go to every client. A planet has room for more than that, so
// round ground is dealt with in patches of `TERRAIN_PATCH` regions a side:
//
//   - A server sends a client the patches within reach of its player, the nearest first
//     (`TerrainInterest`).
//     Reach grows with how much was edited in one place, by the rule that chooses how finely
//     ground is drawn, so a crater is there as soon as it could be seen.
//   - Once more bricks are edited than a world keeps, the patches nobody is near go into
//     `TerrainPack`s: one instance each, packed small and laid on the disk where the host
//     has a place for them. They come back before anybody gets there.
//
// A pack is saved with its world and with a place file. It is never sent.
//
// @tier L7 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::world {
	class CellSpill;
}

namespace engine::scene {
	// Regions along one side of a patch.
	inline constexpr int32_t TERRAIN_PATCH = 4;
	// The bricks a world of round ground keeps out of packs when nothing asks for more. What is
	// left up to `MAX_TERRAIN_BRICKS` is for what is dug before the next look.
	inline constexpr size_t TERRAIN_BRICKS_KEPT = MAX_TERRAIN_BRICKS / 4 * 3;
	// The most edited bricks one world has, packs and all.
	inline constexpr size_t MAX_PACKED_TERRAIN_BRICKS = size_t(1) << 22;

	// Where a region is and whether it is of ground or of painted water.
	struct TerrainRegionKey {
		int32_t X = 0, Y = 0, Z = 0;
		TerrainMatter Matter = TerrainMatter::Ground;
		auto operator<=>(const TerrainRegionKey &) const = default;
	};

	// `12,-3,40`, or `12,-3,40,water`: at most 40 characters, so that it can be the key of a
	// data store.
	//@{
	std::string TerrainRegionName(const TerrainRegionKey &key);
	// Nothing for any other text, and for a region outside the lattice.
	std::optional<TerrainRegionKey> ParseTerrainRegionName(std::string_view name);
	//@}

	class TerrainPackBytes;

	// The edited regions of one patch, packed. Nothing in it is ground until it is taken out.
	struct TerrainPack {
		// One edited region and where its bytes are in the pack.
		struct Region {
			TerrainRegionKey Place;
			// `TerrainRegion::Key`.
			uint64_t Key = 0;
			// Where its bytes are, in the form `ReadTerrainRegion` gives.
			uint32_t Offset = 0, Size = 0;
			uint32_t Bricks = 0;
		};
		// In patches from the world's zero.
		std::array<int32_t, 3> Patch{};
		// In order of their places.
		std::vector<Region> Regions;
		std::shared_ptr<const TerrainPackBytes> Bytes;
		// A signature of all of it.
		uint64_t Key = 0;
	};

	// Moves patches of edits between the world and their packs as people come and go. Once a
	// tick, before the ground is made solid. Does nothing in a replica, and little more than a
	// look where a world has less than `TERRAIN_BRICKS_KEPT`.
	//
	// What is within `TERRAIN_EDITS_NEAR` metres of somebody comes first, some of it each call and the
	// nearest of everybody in turns. `StepPlanetWait` holds what moves there until it has come.
	//
	// @param spill Where packs are laid down, or null to keep them in memory.
	void PageTerrainEdits(ecs::Store &store, world::CellSpill *spill = nullptr);
	inline constexpr double TERRAIN_EDITS_NEAR = 64.0;

	// Takes every pack that reaches into a box out at once, and has the large edits land that
	// `EditTerrainSoon` began there, for whoever reads or changes the
	// ground where nobody may be. Nearly nothing in a world without packs.
	//
	// @param low,high Metres from the world's zero.
	void
	BringTerrainEdits(ecs::Store &store, const std::array<double, 3> &low, const std::array<double, 3> &high);
	// The same along a line of `reach` metres.
	void BringTerrainEditsAlong(
		ecs::Store &store, const std::array<double, 3> &from, const core::Vector3 &way, double reach
	);

	// While it is held, patches stay where they are but for what is brought. For an editor that
	// compares the ground before a stroke with the ground after it.
	void HoldTerrainEdits(ecs::Store &store, bool held);

	// What of a world was edited, in order of place, packs included.
	std::vector<TerrainRegionKey> EditedTerrainRegions(ecs::Store &store);

	// One region as bytes for a file or a data store: a mark, then a zstd frame with a check sum.
	//
	// @return False where nothing is edited.
	bool ReadTerrainRegion(ecs::Store &store, const TerrainRegionKey &key, std::vector<std::byte> &out);

	// Puts a region back as it was read, over what is there. No bytes at all take the edits of the
	// region away.
	//
	// @param bytes From anywhere: they are looked through before anything changes.
	// @return Null, or why nothing was changed.
	const char *
	WriteTerrainRegion(ecs::Store &store, const TerrainRegionKey &key, std::span<const std::byte> bytes);
	// More than any region takes.
	inline constexpr size_t MAXIMUM_TERRAIN_REGION_BYTES = 256 * 1024;

	// Takes away every edit of the ground or of the water, packs included.
	//
	// @return Whether there was one.
	bool ClearTerrainEdits(ecs::Store &store, TerrainMatter matter);

	// Regions changed by brushes and scripts, for the event that tells of them. What
	// `WriteTerrainRegion` puts in is not among them, nor what only goes in or out of a pack.
	//
	// @param next As `NextTerrainRegionChange` gave it, and after that as the last call left it.
	// @param out  Each region once, in order of place.
	void
	TakeTerrainRegionChanges(const ecs::Store &store, uint64_t &next, std::vector<TerrainRegionKey> &out);
	// The number of the next change, for whoever wants to hear only of those to come.
	uint64_t NextTerrainRegionChange(const ecs::Store &store);
	// How many are kept for a reader that does not come.
	inline constexpr size_t MAXIMUM_TERRAIN_REGION_CHANGES = size_t(1) << 16;

	// How much a world holds and what moving it took.
	struct TerrainEditsStatistics {
		// Bricks and regions that stand in the world.
		size_t Bricks = 0, Regions = 0;
		// Those in packs, how many packs, and their bytes.
		size_t PackedBricks = 0, PackedRegions = 0, Packs = 0;
		uint64_t PackedBytes = 0;
		// Patches taken out and put away since the world was opened, and those of them that somebody
		// was held for.
		uint64_t Brought = 0, Packed = 0, Waited = 0;
	};
	TerrainEditsStatistics TerrainEditsStatisticsOf(ecs::Store &store);

	// On the `Terrain`: large edits of round ground a script made that have not landed yet, see
	// `EditTerrainSoon`. No two touch. Saved with the world, so that none is lost.
	struct TerrainLateEdit {
		std::array<double, 3> Centre{};
		core::Vector3 Extent{};
		float Blend = 0.0f;
		float Strength = 1.0f;
		// Until it lands.
		uint32_t Ticks = 0;
		TerrainEditKind Kind = TerrainEditKind::Subtract;
		TerrainBrushShape Shape = TerrainBrushShape::Ball;
		uint8_t Material = TERRAIN_NATURAL;
		// Always zero, so that equal rows have equal bytes.
		std::array<uint8_t, 5> Spare{};
	};
	// The component that holds them. Rows from `Count` on are empty.
	struct TerrainLateEdits {
		std::array<TerrainLateEdit, 4> Edits{};
		uint32_t Count = 0;
		uint32_t Spare = 0;
	};

	// On the root of a character whose player looks on from another machine: how much of the edited
	// ground round it that machine has to have before it moves the character by itself.
	// `TerrainInterest` writes it in the tick that puts the character there, and it travels with
	// the pose, so nobody is ahead of the ground they are on. What is dug later is not in it.
	struct EditsAround {
		// The lowest of the eight patches it is among.
		std::array<int32_t, 3> Patch{};
		// The regions of each, x fastest, then y, then z.
		std::array<uint8_t, 8> Regions{};
		bool operator==(const EditsAround &) const = default;
	};
	// Whether a replica has what the `EditsAround` of a row asks for. One without that asks for
	// nothing.
	bool HasEditsAround(ecs::Store &store, ecs::Entity root);

	// Which edits of round ground each client is sent: those within reach of it, the nearest
	// first, and more only as its connection takes them. Everything on flat ground.
	class TerrainInterest {
	  public:
		// One client that is sent edits.
		struct Viewer {
			// Of the connection, unlike any other's.
			uint64_t Id = 0;
			// Its `Player`, or null for one that only looks in through a wormhole.
			ecs::Entity Player;
			// Whether bytes of what it was shown before still wait for its connection
			// (`Authority::StatusOf`). It is shown nothing more meanwhile but what is within
			// `TERRAIN_EDITS_NEAR`, which goes before everything else and to everybody in turns.
			bool Busy = false;
		};
		// Regions or packs whose entities follow each other, and the number of their patch.
		struct Row {
			uint64_t Entity = 0;
			uint32_t Count = 0;
			uint32_t Patch = 0;
			// Of a pack: sent to nobody.
			static constexpr uint32_t PACKED = 0xFFFFFFFFu;
		};

		// Settles who is near what, on the world's thread and before the publish.
		void Prepare(ecs::Store &store, std::span<const Viewer> viewers);

		// Takes back what `accepted` allows of the edits too far from a viewer, and of all packs.
		// Only reads, so every publishing lane may ask at once.
		//
		// @param candidates Entities in rising order.
		void
		Narrow(uint64_t viewer, std::span<const ecs::Entity> candidates, std::span<uint8_t> accepted) const;

		// Whether anything is held back from anybody.
		bool Active() const {
			return Rows != nullptr && !Rows->empty();
		}

	  private:
		struct Standing {
			// Voxels from the world's zero.
			std::vector<std::array<double, 3>> Places;
			// Where they were when `Near` was filled.
			std::vector<std::array<double, 3>> Looked;
			// By the number of a patch: whether it is within reach, and whether it is sent yet.
			//@{
			std::vector<uint8_t> Near;
			std::vector<uint8_t> Shown;
			//@}
			// What is within reach and not sent, with the voxels to it, the furthest first.
			std::vector<std::pair<double, uint32_t>> Waiting;
			// The changes it has followed.
			//@{
			uint64_t Patches = 0;
			uint64_t Grades = 0;
			//@}
			bool Asked = false;
			bool Here = false;
			// What the row on the character said, and which of its patches were close by then.
			//@{
			EditsAround Around;
			uint8_t Close = 0;
			//@}
		};

		void WriteAround(ecs::Store &store, ecs::Entity player, Standing &standing, double seen);

		// By entity, or null for a world without any.
		std::shared_ptr<const std::vector<Row>> Rows;
		// Whether packs are all that is held back.
		bool Flat = true;
		// What the standings go by.
		//@{
		const void *World = nullptr;
		float Detail = 0.0f;
		float VoxelSize = 0.0f;
		//@}
		std::unordered_map<uint64_t, Standing> Standings;
		// Whose turn it is to be looked round for, and to be sent what is close by.
		size_t Turn = 0, CloseTurn = 0;
	};

	// Metres from an edit at which it is still sent and kept, for one that is `size` metres
	// across, where the ground is drawn with this `Detail`. Past it the ground is drawn in cells
	// too wide to show it.
	double TerrainEditSeenFrom(double size, double detail);

	// The component and the class of a pack. Called by the scene's own registration.
	//@{
	void RegisterTerrainPackComponent();
	void RegisterEditsAroundComponent();
	void RegisterLateTerrainEditsComponent();
	void RegisterTerrainPackClass(ecs::ClassId instance);
	//@}
}

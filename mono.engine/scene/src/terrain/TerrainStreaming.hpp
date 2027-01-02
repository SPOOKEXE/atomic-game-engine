#pragma once

// What grid ground and smooth ground share when they follow the viewers.
//
// @tier L7 · shared

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene::detail {
	// A square of ground, counted in squares from the world's zero. A cube where the ground is
	// round, and `Y` is zero elsewhere.
	struct GroundSquare {
		int32_t X = 0;
		int32_t Z = 0;
		int32_t Y = 0;
		auto operator<=>(const GroundSquare &) const = default;
	};

	// Ground a call of `StreamGround` found nothing to do for, and how far the viewers
	// may go before there could be something. Hundreds of chunks that stand there cost
	// a tick the compare.
	struct GroundSettled {
		// What the answer hung on besides the viewers. Zero is not settled.
		//@{
		uint64_t Terrain = 0;
		uint64_t Chunks = 0;
		uint64_t Parents = 0;
		//@}
		double Extent = 0.0;
		double Reach = 0.0;
		uint64_t Recipe = 0;
		std::shared_ptr<const void> Source;
		// Metres from the world's zero, with a Y of zero where squares are not cubes.
		std::vector<std::array<double, 3>> Viewers;
		// Metres one of them may go.
		double Slack = 0.0;
		// How many chunks stand.
		size_t Standing = 0;
		// Which squares have the chunk they want, in order. Only where `GroundSquares::Loose` is.
		std::vector<GroundSquare> Squares{};
	};

	struct GroundWanted;

	// How ground is cut into squares and which of them are wanted.
	struct GroundSquares {
		// Metres.
		//@{
		double Extent = 64.0;
		double Reach = 0.0;
		//@}
		// The most of them there are at once, those nearest a viewer.
		size_t Most = MAX_TERRAIN_CHUNKS;
		// Whether squares are cubes, for ground that has no up of its own.
		bool Cubes = false;
		// Says of cubes whether anything may be in them, one to a byte, so that only those
		// count to `Most`. Needed with `Cubes`.
		std::function<void(std::span<const GroundSquare>, std::span<uint8_t>)> Passes{};
		// Everything `Signature` reads: a number, and an object that is replaced when it
		// changes.
		//@{
		uint64_t Recipe = 0;
		std::shared_ptr<const void> Source{};
		//@}
		// What the chunk of a square must have been built from. Zero wants none.
		std::function<uint64_t(const GroundSquare &)> Signature;
		// Makes a chunk. False when the store refused it.
		std::function<bool(const GroundSquare &, uint64_t signature)> Build;
		// Called once with the squares of this call and their signatures, nearest first,
		// before the first is built: work for several threads. May be empty.
		std::function<void(std::span<const GroundSquare>, std::span<const uint64_t>)> Prepare{};
		// Called after the last is built with those the next calls will want, nearest first and
		// at most `GROUND_SQUARES_AHEAD`. May be empty.
		std::function<void(std::span<const GroundSquare>, std::span<const uint64_t>)> Ahead{};
		// What building a square takes of `budget`. Empty is one each.
		std::function<size_t(const GroundSquare &)> Cost{};
		// Whether things collide with a chunk yet. The one it replaces stays until
		// then. Empty is at once.
		std::function<bool(ecs::Entity)> Solid{};
		// For a camera with nobody near it, whose ground no tick waits for: the cubes round it, or
		// null while they are not known. Empty where every viewer's ground is waited for.
		//
		// @param eye   Metres from the world's zero.
		// @param wait  Set where these are not the last word, so that the next call has to ask again.
		std::function<std::shared_ptr<const GroundWanted>(const std::array<double, 3> &eye, bool &wait)>
			Flown{};
		// The cubes that loose bodies touch, each once and in order: with `resting` all bodies,
		// else those that move, with how far they may come in this tick. Needed with `Flown`, for
		// when a cube of that is done may not say where a body ends up.
		std::function<std::vector<GroundSquare>(bool resting)> Loose{};
		// Whether the work for a cube of `Flown` is done. Needed with it.
		std::function<bool(const GroundSquare &, uint64_t signature)> Made{};
		// Whether to leave a square whose chunk is old to the next call, and only to begin on its
		// new one now. Asked only where the old one stands until then. Empty is never.
		//
		// It may not hang on how far other threads are, or ground would change in another tick on
		// another machine. Nor may it say so again of a square that `Ahead` was called with last
		// time, or ground that is edited in every tick would never change.
		std::function<bool(const GroundSquare &)> PutOff{};
		// Called when a square's old chunk has gone and its new one is solid.
		std::function<void(const GroundSquare &)> Replaced{};
	};

	// Squares a call says it did not get to. About what the next two or three calls build.
	inline constexpr size_t GROUND_SQUARES_AHEAD = 8;

	// Keeps the chunks round the viewers and takes the others away. A chunk whose
	// signature is old stays until its new one is built, so nothing falls through
	// ground that is being edited.
	//
	// @param terrain   Their parent, or none to take every chunk away.
	// @param budget    What this call may build, in `Cost`, nearest first. At least one
	//                  chunk is built, and always those a viewer stands on.
	// @return How many chunks were built, put off or taken away.
	size_t StreamGround(ecs::Store &store, ecs::Entity terrain, const GroundSquares &squares, size_t budget);

	// Makes one chunk: a part of its own that collides as its mesh.
	//
	// @param centre Metres from the world's zero.
	// @param mesh   Round its own middle. The chunk shares its arrays.
	// @param drawn  Whether the part is also what is seen.
	bool MakeGroundChunk(
		ecs::Store &store,
		ecs::Entity terrain,
		const TerrainChunk &chunk,
		const std::array<double, 3> &centre,
		const core::Vector3 &halfExtent,
		const PreparedEditableMesh &mesh,
		bool drawn
	);

	// Squares of smooth ground that collide. Physics stops a world for good at 1024
	// editable meshes, of which a game has some of its own and a square being
	// replaced has two.
	inline constexpr size_t MAXIMUM_SMOOTH_SQUARES = 512;

	// Edits at more heights than this over one square do not collide above it.
	inline constexpr size_t MAXIMUM_EDITED_HEIGHTS = 16;

	// The edited ground over one square of 32 voxels, and a little round it.
	struct TerrainEditedColumn {
		int32_t X = 0, Z = 0;
		// Of the bricks. Never zero.
		uint64_t Signature = 0;
		// The heights an edit reaches, in chunks, lowest first. A list and not a range:
		// somebody may build a kilometre up. In place, because an edit copies every
		// column of the world.
		std::array<int32_t, MAXIMUM_EDITED_HEIGHTS> Lowest{};
		uint32_t Count = 0;

		std::span<const int32_t> Heights() const {
			return {Lowest.data(), Count};
		}
	};
	// Of the ground as it is now, in order of X, then Z.
	std::shared_ptr<const std::vector<TerrainEditedColumn>> TerrainEditedColumnsOf(ecs::Store &store);

	class GroundPiecesHeld;

	// The squares viewers want, and what that was worked out from. While ground is being
	// filled in, every tick asks for them again.
	struct GroundWanted {
		struct Square {
			GroundSquare Key;
			double DistanceSquared = 0.0;
		};
		std::vector<std::array<double, 3>> Viewers;
		double Extent = 0.0, Reach = 0.0;
		size_t Most = 0;
		// What `GroundSquares::Passes` hung on, for cubes alone.
		//@{
		uint64_t Recipe = 0;
		std::shared_ptr<const void> Source;
		//@}
		// Nearest first.
		std::vector<Square> Squares;
	};

	// What a world keeps between two calls: its own, and empty in one that was just
	// loaded.
	struct TerrainHeightsHeld {
		// What its smooth ground is made of, see `GroundPieces.hpp`.
		std::shared_ptr<GroundPiecesHeld> Pieces;
		GroundSettled Settled;
		std::shared_ptr<const GroundWanted> Wanted;
	};

	// Registers `TerrainHeightsHeld`.
	void RegisterTerrainHeights();

	// `StreamTerrain` for smooth ground: its full detail round each viewer, as
	// parts that collide and are not drawn.
	size_t StreamSmoothTerrain(ecs::Store &store, ecs::Entity terrain, size_t maxBuilds);
}

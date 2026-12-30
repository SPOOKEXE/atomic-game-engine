#pragma once

// What smooth ground collides with, a square at a time, made once for all worlds of the
// process.
//
// Play in Studio holds a server and its players, whose ground is the same. A piece is known
// by everything it is made from, so whichever world asks first makes it and the others share
// its arrays. Making one is pure and waits for nothing, so a world may stop until another
// thread has finished the one it needs, and a tick ends the same whoever made it and when.
//
// @tier L7 · shared

#include "TerrainStreaming.hpp"

#include <engine/core/types/Vector3.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::scene::detail {
	// The ground of one square as one mesh round its middle.
	struct GroundMesh {
		PreparedEditableMesh Mesh;
		// Metres from the world's zero.
		std::array<double, 3> Centre{};
		core::Vector3 HalfExtent;
	};

	class GroundPiece {
	  public:
		struct Key {
			// The recipe with the function behind it, whose name may be given to another one.
			uint64_t Ground = 0;
			// Of the recipe and the edits that reach the square.
			uint64_t Signature = 0;
			GroundSquare Square;

			bool operator==(const Key &) const = default;
		};
		static Key KeyOf(const TerrainSnapshot &ground, const GroundSquare &square, uint64_t signature);

		// The piece of a key. It is let go with the last holder.
		//
		// @threadsafe
		static std::shared_ptr<GroundPiece> Of(const Key &key);

		explicit GroundPiece(const Key &key) : Made(key) {}

		// The mesh, made on this thread when nobody has, or else waited for.
		//
		// @param ground The ground the key is of.
		// @param edited The edits over the square, or null without any.
		// @threadsafe
		const GroundMesh &Get(const TerrainSnapshot &ground, const TerrainEditedColumn *edited);

		const Key &Of() const {
			return Made;
		}

	  private:
		Key Made;
		std::once_flag Once;
		GroundMesh Mesh;
	};

	// The pieces a world stands on and those it will need next.
	class GroundPiecesHeld {
	  public:
		// Holds the piece of a square, in place of an older one there.
		const std::shared_ptr<GroundPiece> &
		Hold(const TerrainSnapshot &ground, const GroundSquare &square, uint64_t signature);

		// Begins on squares a later tick wants, on threads that have nothing else to do. Only
		// saves that tick the work: it makes what is not there by then itself.
		//
		// @param signatures Of the squares.
		void MakeAhead(
			const TerrainSnapshot &ground,
			const std::shared_ptr<const std::vector<TerrainEditedColumn>> &columns,
			std::span<const GroundSquare> squares,
			std::span<const uint64_t> signatures
		);

		// Lets go of every square that is not among these, in their order.
		void KeepOnly(std::span<const GroundSquare> squares);

		// Lets the work begun ahead move on and end.
		void Tend();

		size_t Count() const {
			return Pieces.size();
		}

		// What the cubes of round ground come to.
		//@{
		// Brings the lists below up to date with the ground.
		void Follow(const TerrainSnapshot &ground);
		// Whether ground may be in each cube, for `GroundSquares::Passes`. On every thread.
		void
		Passes(const TerrainSnapshot &ground, std::span<const GroundSquare> cubes, std::span<uint8_t> out);
		// What a cube is made from, or zero when nothing is in it as far as is known.
		uint64_t SignatureOf(const TerrainSnapshot &ground, const GroundSquare &cube) const;
		// Says that a cube turned out to have nothing in it.
		void MarkEmpty(const GroundSquare &cube, uint64_t signature) {
			Empties[cube] = signature;
		}
		//@}

	  private:
		// By square.
		std::vector<std::shared_ptr<GroundPiece>> Pieces;
		struct SquareHash {
			size_t operator()(const GroundSquare &square) const {
				const uint64_t across = uint64_t(uint32_t(square.X)) << 32 | uint32_t(square.Z);
				return size_t(TerrainMix(across, uint32_t(square.Y)));
			}
		};
		// Of the bricks that reach into a cube. A sum, so that one can be taken out again.
		struct CubeEdits {
			uint64_t Sum = 0;
			uint32_t Bricks = 0;
		};
		uint64_t Recipe = 0;
		// arch-waiver ecs-copy: the edits `Edited` was brought up to, which never change.
		std::shared_ptr<const TerrainVolume> Volume;
		std::unordered_map<GroundSquare, CubeEdits, SquareHash> Edited;
		// Whether the ground as it grew may be in a cube, for those somebody was near.
		std::unordered_map<GroundSquare, bool, SquareHash> Grown;
		std::unordered_map<GroundSquare, uint64_t, SquareHash> Empties;
		parallel::TaskScope Ahead{
			"ground ahead", parallel::TaskLane::Background, core::ProfileCategory::Terrain
		};
	};

	// A signature of what the recipe makes where the ground of a square is read. Never zero.
	uint64_t RecipeOverSquare(const TerrainSnapshot &ground, const GroundSquare &square);

	// The edits over one square, or null.
	const TerrainEditedColumn *
	EditedColumnAt(std::span<const TerrainEditedColumn> columns, const GroundSquare &square);
}

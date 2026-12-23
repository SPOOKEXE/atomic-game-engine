#pragma once

// The smooth ground of a world as rays meet it: a mesh and an instance of a
// `GeometryScene` for each chunk of a set of its own.
//
// The set is made by the same `TerrainChunks` as the one that is drawn, but
// coarser, since rays pick up light and shape from the ground and not its detail.
// Past the finest levels every vertex stands where the level above would have it,
// which leaves about a third of the triangles and no seam open, as `TerrainVertex`
// says. A set is shown when the last of its trees is built and not before, so
// ground that arrives or is dug never opens a hole.
//
// Its surface is off from the drawn one by about a cell, `Slip`, and a drawn place may
// be under it: `OutOfGround` of `path-common.glsl` is for that.
//
// Holds no device object. `RayScene::SyncGround` gives it its place and its colours.

#include "raytrace/GeometryScene.hpp"
#include "terrain/TerrainChunks.hpp"

#include <engine/world/WorldOrigin.hpp>

#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace engine::render {
	struct TerrainView;

	// How much ground a scene holds.
	struct RayGroundRules {
		// The most widths of a chunk from which it stays whole, as `SmoothTerrain::Detail`.
		// Where that is too much for the budget, down to one.
		float Detail = 2.0f;
		// The first level whose vertices stand where the next one has them.
		uint8_t FoldFrom = 2;
		// Triangles of a set. Past it the ground is coarser, and then ends nearer, by
		// halves, down to a few hundred metres. The scene never holds more than twice as
		// many, which is one set on show and one that is about to be.
		uint32_t MostTriangles = 1u << 19;

		bool operator==(const RayGroundRules &) const = default;
	};

	class RayGround {
	  public:
		RayGround() = default;
		RayGround(const RayGround &) = delete;
		RayGround &operator=(const RayGround &) = delete;

		// Moves the ground's work along and hands `scene` what is ready. Call before
		// each `GeometryScene::Update`.
		//
		// @param ground   Null when the world has none, which takes away what was there.
		// @param eye      Relative to the world's origin.
		// @param material The material row every chunk names.
		// @param waits    The drawn ground is still being made, so this one lets it go first
		//                 for a while.
		void Sync(
			GeometryScene &scene,
			const TerrainView *ground,
			const glm::vec3 &eye,
			const RayGroundRules &rules,
			uint32_t material,
			bool waits
		);

		// Whether another `Sync` would get further.
		bool Working() const {
			return Chunks != nullptr && !Resting && (Pending || !Chunks->Settled());
		}
		// Triangles on show, and with those that wait to be or to go.
		//@{
		uint32_t ShownTriangles() const {
			return Visible;
		}
		uint32_t HeldTriangles() const {
			return Held;
		}
		//@}
		uint32_t ChunkCount() const {
			return uint32_t(Shown.size());
		}
		// Metres from the eye the ground goes on for.
		double Reach() const {
			return Horizon * StepOf(Step).Share;
		}
		// Metres from the eye within which it is the finest there is, and how far off the
		// drawn ground it may be past that, a metre of the way.
		//@{
		float Exact() const {
			return Fine;
		}
		float Slip() const {
			return Slope;
		}
		//@}
		// Metres above the world's zero, about where the ground on show is on average.
		float MeanHeight() const {
			return Height;
		}

	  private:
		struct Piece {
			uint32_t Mesh = NO_GEOMETRY, Slot = NO_GEOMETRY;
			uint32_t Triangles = 0;
			// Of its low corner, from the world's zero.
			std::array<double, 3> Corner{};
			// The middle of its height, and square metres it covers.
			double Middle = 0.0, Area = 0.0;
			bool Shown = false;
		};

		void Clear(GeometryScene &scene);
		// Starts the chunks over. What is on show stays until something takes its place.
		void Restart(GeometryScene &scene);
		// How much ground there is, from the most on down.
		struct Amount {
			float Detail = 1.0f;
			double Share = 1.0;
		};
		Amount StepOf(uint32_t step) const;
		// The step at which the ground is as coarse as it gets, and whole.
		uint32_t Coarsest() const;
		// Goes on with a step less.
		void Shrink();
		// Hands chunks that have arrived to the scene.
		void Take(GeometryScene &scene);
		bool Ready(const GeometryScene &scene) const;
		void Swap(GeometryScene &scene);
		void Remove(GeometryScene &scene, uint32_t id);
		GeometryInstance PlaceOf(const Piece &piece, bool shown) const;

		std::unique_ptr<TerrainChunks> Chunks;
		// By what each chunk has as its `FirstVertex`.
		std::unordered_map<uint32_t, Piece> Pieces;
		uint32_t LastId = 0;
		// The pieces on show, and the ones that will be once all of them are ready.
		std::vector<uint32_t> Shown, Next;
		// A set that was more than the budget.
		std::vector<uint32_t> TooMany;
		// Those nothing wants any more, of which some may still be on show.
		std::vector<uint32_t> Leaving;
		bool Pending = false;
		RayGroundRules Rules;
		// arch-waiver ecs-copy: what the placed pieces are measured from, kept to see the world move on.
		world::WorldOrigin Origin;
		uint32_t Material = 0;
		double Horizon = 0.0;
		// How much there is room for.
		uint32_t Step = 0;
		// The detail `Next` was picked with.
		float NextDetail = 1.0f;
		float Voxel = 1.0f, Fine = 0.0f, Slope = 0.0f;
		uint32_t Held = 0, Visible = 0;
		float Height = 0.0f;
		// `Sync`s the drawn ground was let go first, those since the last change of
		// `Step`, and how many of them until there may be more again.
		uint32_t Waited = 0, SinceStep = 0, GrowsAfter = 0;
		// It found no room and waits before it tries again.
		bool Resting = false;
	};

	// The chunk's mesh in metres from its low corner, without the triangles that fold
	// away. A corner's `TexCoord.x` is the layer it is painted with.
	GeometryMesh RayGroundMesh(
		const scene::TerrainChunkSurface &surface, uint8_t level, float voxelSize, uint8_t foldFrom
	);
}

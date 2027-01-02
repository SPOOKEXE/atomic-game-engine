#pragma once

// The smooth ground of a world as rays meet it: a mesh and an instance of a
// `GeometryScene` for each chunk of a set of its own.
//
// The set is made by the same `TerrainChunks` as the one that is drawn, but
// coarser, since rays pick up light and shape from the ground and not its detail.
// Past the finest levels every vertex stands where the level above would have it,
// which leaves about a third of the triangles and no seam open, as `TerrainVertex`
// says. A set is shown when the last of its trees is there and not before, so
// ground that arrives or is dug never opens a hole.
//
// Tasks make the pieces, trees and all, out of surfaces that are theirs alone. The
// caller's thread copies a few finished ones a call. Work nobody wants any more ends on
// a worker too, so that nothing here ever waits for one.
//
// Its surface is off from the drawn one by about a cell, `Slip`, and a drawn place may
// be under it: `OutOfGround` of `path-common.glsl` is for that.
//
// Holds no device object. `RayScene::SyncGround` gives it its place and its colours.

#include "raytrace/GeometryScene.hpp"
#include "terrain/TerrainChunks.hpp"

#include <engine/parallel/Tasks.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	struct TerrainRuleRow;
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
			return Work != nullptr && !Resting && (Pending || !Work->Chunks.Settled());
		}
		// Whether a set waits for its place in the tree over the instances.
		bool Arriving() const {
			return Pending;
		}
		// Tasks that have not ended, of the set being made and of those given up.
		//@{
		size_t Making() const {
			return Work == nullptr ? 0 : Work->Chunks.Working() + Work->Scope.Outstanding();
		}
		size_t Ending() const {
			return Ends.Outstanding();
		}
		//@}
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

		// A piece on its way. In the order of `TerrainChunks::Waiting`, but for those
		// whose chunk was let go meanwhile.
		struct Build {
			uint32_t Id = 0;
			// What the task that makes it makes, and which of those it is.
			parallel::Arrival<std::shared_ptr<std::vector<BuiltGeometry>>> Batch;
			size_t Index = 0;
		};
		// What tasks are at. Its end waits for the running ones, so it goes through
		// `Leave`.
		struct Workshop {
			TerrainChunks Chunks;
			std::deque<Build> Builds;
			parallel::TaskScope Scope{
				"ray scene ground", parallel::TaskLane::Background, core::ProfileCategory::Render
			};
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
		// Gives up what tasks are at, and has another task wait for them.
		void Leave();
		// Starts tasks for chunks that have arrived.
		void Start();
		// Hands pieces that are made to the scene.
		void Take(GeometryScene &scene);
		// Whether pieces are about to go.
		bool Lets() const;
		// The scene had no room for more.
		void Refuse(GeometryScene &scene);
		// Places the pieces of `Next`. False when there was no room.
		bool PlaceNext(GeometryScene &scene);
		bool Ready(const GeometryScene &scene) const;
		void Swap(GeometryScene &scene);
		void Remove(GeometryScene &scene, uint32_t id);
		GeometryInstance PlaceOf(const Piece &piece, bool shown) const;

		std::unique_ptr<Workshop> Work;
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
		std::shared_ptr<const scene::RoundGround> Round;
		// What the corners of round ground were covered by, and `TerrainView::LayersKey` then.
		std::shared_ptr<const std::vector<TerrainRuleRow>> Covers;
		uint64_t CoversKey = 0;
		float Voxel = 1.0f, Fine = 0.0f, Slope = 0.0f;
		uint32_t Held = 0, Visible = 0;
		float Height = 0.0f;
		// `Sync`s the drawn ground was let go first, those since the last change of
		// `Step`, and how many of them until there may be more again.
		uint32_t Waited = 0, SinceStep = 0, GrowsAfter = 0;
		// It found no room and waits before it tries again.
		bool Resting = false;
		// Waits for what `Leave` was given.
		parallel::TaskScope Ends{
			"ray scene ground end", parallel::TaskLane::Background, core::ProfileCategory::Render
		};
	};

	// The chunk's mesh in metres from its low corner, without the triangles that fold
	// away. A corner's `TexCoord.x` is the layer it is painted with. On round ground the
	// corner's coordinate is `PackRoundCover` of what covers it.
	//
	// @param round  The bodies of the ground, or null for flat ground.
	// @param covers The rules of its layers, as `TerrainRulesFor` has them.
	// @param corner The chunk's low corner from the world's zero, in metres.
	GeometryMesh RayGroundMesh(
		const scene::TerrainChunkSurface &surface,
		uint8_t level,
		float voxelSize,
		uint8_t foldFrom,
		const scene::RoundGround *round = nullptr,
		std::span<const TerrainRuleRow> covers = {},
		const std::array<double, 3> &corner = {}
	);
}

#pragma once

// The world's real geometry as two levels of BVH (R08): one tree per mesh in
// mesh space, and one tree over the placed instances.
//
//     GeometryScene scene;
//     const uint32_t mesh = scene.AddMesh(std::move(shape));
//     const uint32_t part = scene.AddInstance({mesh, frame, scale});
//     scene.Update(GeometryBudget{});          // once a frame
//     const GeometryHit hit = scene.Closest({origin, direction});
//
// **`Update` is where every tree is built or refitted, inside a budget.** A
// mesh past the budget is built by background tasks and shown by a later `Update`,
// meshes in the order they were asked for: until then its instances are absent,
// or keep their last shape when they had one, and the report says so. What is
// there at the end does not depend on how many workers there are. Moving
// an instance refits the boxes above it. The instance tree is rebuilt only
// when instances it does not hold arrive, or refitting has made it poor.
//
// The arrays are flat and laid out as the device reads them, and `Closest`
// walks the same arrays `ray-scene.glsl` does, so both find the same hit.
// This class names no device; `src/raytrace/RayScene` uploads what
// `TakeChanges` lists.
//
// A fixed tick must not read answers made here from device results: those
// arrive frames late. Physics keeps its own indexes.
//
// @tier L12 · client

#include "raytrace/Bvh.hpp"
#include "raytrace/WideNodes.hpp"

#include <engine/core/types/CFrame.hpp>
#include <engine/parallel/Tasks.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <atomic>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	// Most triangles and instances one scene holds. Past either, an addition is
	// refused, so content cannot grow the trees without end.
	inline constexpr uint32_t MAXIMUM_SCENE_TRIANGLES = 1u << 22;
	inline constexpr uint32_t MAXIMUM_SCENE_INSTANCES = 1u << 18;

	// "No such mesh or instance."
	inline constexpr uint32_t NO_GEOMETRY = ~0u;

	// Which rays see an instance: a ray sees it when the masks share a bit. The
	// blended half holds surfaces a ray may pass through.
	namespace ray_mask {
		inline constexpr uint32_t CAMERA = 1u << 0;
		inline constexpr uint32_t BOUNCE = 1u << 1;
		inline constexpr uint32_t SHADOW = 1u << 2;
		inline constexpr uint32_t CAMERA_BLENDED = 1u << 3;
		inline constexpr uint32_t BOUNCE_BLENDED = 1u << 4;
		inline constexpr uint32_t SHADOW_BLENDED = 1u << 5;
		inline constexpr uint32_t EVERYTHING = (1u << 6) - 1;
		// The world's colliders as device bodies meet them. Past `EVERYTHING`, so
		// no ray of a picture sees one.
		inline constexpr uint32_t COLLIDES = 1u << 6;
		// The world's smooth ground, for the rays that light pictures. Its copy here is
		// coarser than the drawn one, so rays that measure and pick never see it.
		inline constexpr uint32_t GROUND = 1u << 7;
		// Boxes of haze that stand for plants. `TraceScene` in ray-scene.glsl takes such an
		// instance for the unit box in its frame and picks how deep in it a ray stops.
		// `Closest` would find the box's sides, so no ray that is answered here asks for one.
		inline constexpr uint32_t CAMERA_HAZE = 1u << 8;
		inline constexpr uint32_t BOUNCE_HAZE = 1u << 9;
		inline constexpr uint32_t SHADOW_HAZE = 1u << 10;
	}

	// A mesh's geometry, in its own space.
	struct GeometryMesh {
		std::vector<glm::vec3> Positions;
		// One per position, or empty for the triangles' own normals.
		std::vector<glm::vec3> Normals;
		// One per position, or empty for none.
		std::vector<glm::vec2> TexCoords;
		// Three per triangle.
		std::vector<uint32_t> Indices;
		// The material run of each triangle, or empty for run zero.
		std::vector<uint32_t> Runs;
		// One per position, or empty for none: a linear colour, and in w the share of it
		// that is leaf, which takes the instance's tint and lets light through.
		std::vector<glm::vec4> Paint;
	};

	// A mesh placed in the world. A mesh point `p` lands at
	// `Frame * (Scale * (p - Centre))`.
	struct GeometryInstance {
		uint32_t Mesh = NO_GEOMETRY;
		core::CFrame Frame{};
		glm::vec3 Scale{1.0f};
		glm::vec3 Centre{0.0f};
		// The material of the mesh's run zero; run `n` uses `FirstMaterial + n`.
		uint32_t FirstMaterial = 0;
		uint32_t Mask = ray_mask::EVERYTHING;
		// RGBA8 in linear light, red lowest, for materials that say they are a plant's.
		uint32_t Tint = 0;
		// Takes its place in the tree though its mask is zero, so that `InstanceReady` says
		// when a change of the mask alone will show it.
		bool Early = false;

		bool operator==(const GeometryInstance &other) const;
	};

	// The alpha channel of a cutout material's texture, for rays on the CPU.
	struct AlphaMask {
		uint32_t Width = 0, Height = 0;
		std::vector<uint8_t> Alpha;
	};

	// A material whose texture decides where its surface is: a ray passes
	// wherever `Scale` times the sampled alpha is under `Cutoff`.
	struct GeometryCutout {
		std::shared_ptr<const AlphaMask> Mask;
		float Cutoff = 0.5f;
		float Scale = 1.0f;
		// The image's cell in a sheet: scale, then offset.
		glm::vec3 Cell{1.0f, 0.0f, 0.0f};
		// Takes the nearest texel rather than a blend of four.
		bool Pixelated = false;

		bool operator==(const GeometryCutout &) const = default;
	};

	// What a scene ray found.
	struct GeometryHit {
		bool Found = false;
		float Distance = std::numeric_limits<float>::infinity();
		uint32_t Instance = 0;
		// The triangle's index in the mesh as it was given, and its material.
		uint32_t Triangle = 0;
		uint32_t Material = 0;
		// Weights of the second and third corners.
		float U = 0.0f, V = 0.0f;
		// The triangle's row in `Triangles()`.
		uint32_t Row = 0;
	};

	// The most one `Update` may do. Each part always makes some progress, so a
	// small budget is slow and never stuck: the smallest step visits one mesh's
	// triangles once. On a 2020s desktop core the defaults come to about 2 ms
	// for each of the four.
	struct GeometryBudget {
		// Box visits that `Update` may wait for mesh trees; a mesh of n triangles costs
		// about n log2(n). One that costs more is built in the background, and showing it
		// costs four visits a triangle. With the largest number there is, `Update` waits for
		// every mesh.
		uint64_t MeshWork = 1u << 17;
		// Triangles of deforming meshes refitted.
		uint64_t RefitTriangles = 1u << 15;
		// Instances moved, longest-waiting first. A waiting one stays where it was.
		uint32_t InstanceMoves = 1u << 13;
		// Box visits spent rebuilding the instance tree.
		uint64_t InstanceWork = 1u << 17;
		// How much worse a refitted tree may get, as a multiple of its cost when
		// built, before it is rebuilt.
		float RebuildCost = 1.7f;
		// Things put into the instance tree where it stands, taken out of it or put elsewhere
		// in it, one to two microseconds each. The rest wait for the next update: a new thing
		// is not met until then, and one that is gone is never met.
		uint32_t InstanceLinks = 1u << 8;
	};

	// What one `Update` did, and what still waits.
	struct GeometryUpdate {
		// With those that came built since the last one.
		uint32_t MeshesBuilt = 0;
		uint32_t MeshesRefitted = 0;
		// The triangles of those.
		uint64_t TrianglesRefitted = 0;
		uint32_t InstancesMoved = 0;
		// Changes made to the instance tree where it stands.
		uint32_t InstancesLinked = 0;
		bool InstanceTreeRebuilt = false;
		// Trees still to build, poses newer than their tree, and instances not yet
		// where they were put.
		uint32_t PendingMeshes = 0;
		uint32_t PendingPoses = 0;
		uint32_t PendingInstances = 0;
		// Things for which the instance tree is still to change, those that wait to be met
		// among them. Rays find the right things without the others.
		uint32_t PendingLinks = 0;

		bool Complete() const {
			return PendingMeshes == 0 && PendingPoses == 0 && PendingInstances == 0;
		}
	};

	// Device rows, matched by `ray-scene.glsl`.
	//@{
	struct TracedTriangle {
		glm::vec3 A{0.0f};
		uint32_t Source = 0;
		glm::vec3 B{0.0f};
		uint32_t Run = 0;
		glm::vec3 C{0.0f};
		// Zero for a mesh without `Paint`, else one more than its leaf in steps of 254.
		uint32_t Leaf = 0;
	};
	static_assert(sizeof(TracedTriangle) == 48);

	// One corner of a triangle: texture coordinate, octahedral normal, and its paint as
	// three mantissas of nine bits and one exponent.
	struct TracedCorner {
		glm::vec2 TexCoord{0.0f};
		uint32_t Normal = 0;
		uint32_t Paint = 0;
	};
	static_assert(sizeof(TracedCorner) == 16);

	// World to mesh space, as `dot(Row.xyz, p - Position) + Row.w`.
	struct TracedInstance {
		glm::vec4 Rows[3]{};
		glm::vec3 Position{0.0f};
		uint32_t FirstNode = 0;
		uint32_t FirstTriangle = 0;
		uint32_t FirstMaterial = 0;
		uint32_t Mask = 0;
		uint32_t Tint = 0;
	};
	static_assert(sizeof(TracedInstance) == 80);
	//@}

	// A mesh with its tree and rows, as `BuildGeometry` makes it on any thread. Without a
	// `Shape` there is none.
	struct BuiltGeometry {
		std::shared_ptr<const GeometryMesh> Shape;
		std::shared_ptr<const std::vector<uint32_t>> Order;
		std::vector<BvhNode> Nodes;
		std::vector<WideNode> Wide;
		std::vector<TracedTriangle> Triangles;
		std::vector<TracedCorner> Corners;
		float Cost = 0.0f;
	};

	// Builds what `GeometryScene::AddMesh` and `Update` would, all of it at once. Touches
	// nothing but its argument. Has no `Shape` when `AddMesh` would refuse the mesh.
	BuiltGeometry BuildGeometry(GeometryMesh mesh);

	// A run of rows, first and count.
	struct GeometryRange {
		uint32_t First = 0;
		uint32_t Count = 0;
	};

	// Rows written since the last `TakeChanges`, sorted and merged.
	struct GeometryChanges {
		std::vector<GeometryRange> InstanceNodes, InstanceRows, Instances, MeshNodes, Triangles;
		bool Empty() const {
			return InstanceNodes.empty() && InstanceRows.empty() && Instances.empty() && MeshNodes.empty() &&
				   Triangles.empty();
		}
	};

	// Hands out runs of a growing array and takes them back.
	class RowRanges {
	  public:
		uint32_t Claim(uint32_t count);
		void Release(uint32_t first, uint32_t count);
		uint32_t End() const {
			return High;
		}

	  private:
		std::map<uint32_t, uint32_t> Free;
		uint32_t High = 0;
	};

	// The two-level scene. Not thread-safe.
	class GeometryScene {
	  public:
		GeometryScene();

		// Adds a mesh and queues its tree. NO_GEOMETRY when an index is out of
		// range, the arrays disagree, or the scene is full. Triangles with a
		// coordinate that is not finite are left out.
		uint32_t AddMesh(GeometryMesh mesh);

		// Adds a mesh that was built elsewhere. Its rows are copied here and now, 160 bytes
		// a triangle or so, and it is ready when this returns. NO_GEOMETRY when there is
		// none in it or the scene is full.
		uint32_t AddBuilt(BuiltGeometry built);

		// Makes room for so many triangles more, so that they arrive without the rows
		// moving in memory, which is a long frame once there are a million of them.
		void Reserve(uint32_t triangles);

		// Adds a mesh that deforms on its own, starting from `source`'s shape.
		// It copies the source's tree and is refitted to each pose.
		uint32_t AddDeforming(uint32_t source);

		// Replaces a mesh's geometry. The same triangles with moved corners
		// refit its tree; anything else rebuilds it, showing the old shape until
		// the new tree is ready. False as `AddMesh` refuses.
		bool ReplaceMesh(uint32_t mesh, GeometryMesh shape);

		// Gives a mesh new corner positions, and normals unless empty. Applied by
		// `Update` within the refit budget, longest-waiting first. False for a
		// count that is not the mesh's or a coordinate that is not finite.
		bool Pose(uint32_t mesh, std::vector<glm::vec3> positions, std::vector<glm::vec3> normals);

		void RemoveMesh(uint32_t mesh);

		// Places a mesh. NO_GEOMETRY when the scene is full. A frame or scale that
		// is not finite, or a zero scale, places nothing but keeps the slot.
		uint32_t AddInstance(const GeometryInstance &instance);
		void SetInstance(uint32_t slot, const GeometryInstance &instance);
		void RemoveInstance(uint32_t slot);

		// Makes a material a cutout for CPU rays, or solid again with no mask.
		void SetCutout(uint32_t material, GeometryCutout cutout);

		// Builds and refits within `budget`.
		GeometryUpdate Update(const GeometryBudget &budget);

		// The nearest hit on an instance `mask` sees, and whether there is any.
		// At one distance the lower instance wins, then the lower triangle.
		GeometryHit Closest(const Ray &ray, uint32_t mask = ray_mask::EVERYTHING) const;
		bool Any(const Ray &ray, uint32_t mask = ray_mask::EVERYTHING) const;

		// Changes whenever a ray could answer differently, and only then.
		uint64_t Revision() const {
			return Version;
		}

		// Device rows. The instance tree's leaves hold one instance each, named by
		// `First`; a mesh's nodes and triangles are relative to its instance's
		// `FirstNode` and `FirstTriangle`.
		//@{
		const std::vector<BvhNode> &InstanceNodes() const {
			return TopNodes;
		}
		// The same tree for rays, from the first row. A child's word names an instance, or
		// another row.
		const std::vector<WideNode> &InstanceRows() const {
			return TopRows;
		}
		const std::vector<TracedInstance> &Instances() const {
			return Rows;
		}
		const std::vector<BvhNode> &MeshNodes() const {
			return BottomNodes;
		}
		// The same trees for rays, each from half its instance's `FirstNode`, which is even.
		// They change where `MeshNodes` do.
		const std::vector<WideNode> &WideNodes() const {
			return WideRows;
		}
		const std::vector<TracedTriangle> &Triangles() const {
			return TriangleRows;
		}
		// Three per triangle.
		const std::vector<TracedCorner> &Corners() const {
			return CornerRows;
		}
		// A triangle row's change covers its three corners too.
		GeometryChanges TakeChanges();
		//@}

		// The triangles of a mesh's tree, for lights that sample its surface.
		std::span<const TracedTriangle> TrianglesOf(uint32_t mesh) const;
		// Changes with the mesh's triangles.
		uint64_t MeshRevision(uint32_t mesh) const;
		bool MeshReady(uint32_t mesh) const;
		// Whether the last `Update` left a slot as it was put, so that a change of its mask
		// shows with the next one.
		bool InstanceReady(uint32_t slot) const;

		size_t TriangleCount() const {
			return HeldTriangles;
		}

		size_t InstanceCount() const {
			return Parts.size() - FreeParts.size();
		}

		// Whether a new tree over the instances is under way. Until it is there rays walk the
		// last one, which may no longer suit where things are.
		bool Rebuilding() const {
			return InstanceBuild;
		}
		// How many times what it cost when built a ray's way through that tree costs now.
		float InstanceTreeWear() const;

		// Moves asked for and moves made so far. They are made in the order asked, so
		// a row says what it was last given once the second has caught up with what
		// the first was then.
		//@{
		uint64_t AskedMoves() const {
			return MovesAsked;
		}
		uint64_t MadeMoves() const {
			return MovesMade;
		}
		//@}

	  private:
		struct Mesh {
			bool Used = false;
			// The geometry its tree should show.
			std::shared_ptr<const GeometryMesh> Shape;
			// The geometry the tree on show was built from, and each tree triangle's
			// index in it.
			std::shared_ptr<const GeometryMesh> Built;
			std::shared_ptr<const std::vector<uint32_t>> Order;
			// `Shape`'s corners moved by the last pose, or empty for where they were.
			std::vector<glm::vec3> Positions, Normals;
			// A mesh of the same shape whose tree this one may copy.
			uint32_t Twin = NO_GEOMETRY;
			GeometryRange Nodes, Tree;
			// Where the wide tree of one that is posed takes its boxes from, or empty.
			std::vector<WideSources> WideFrom;
			float BuiltCost = 0.0f;
			uint64_t Revision = 0;
			bool BuildQueued = false, PoseQueued = false;
			// It is in `Makings`, once at most.
			bool UnderWay = false;
			// Slots that place it.
			std::vector<uint32_t> Users;
		};

		struct Placed {
			GeometryInstance Source;
			bool Used = false, MoveQueued = false;
			// It `Stands` and has no leaf; it is in one of the two link queues.
			bool Waits = false, LinkQueued = false;
			// Left out of a new tree's boxes, as it is about to be taken out of it.
			bool Swept = false;
			// Where it is in its mesh's `Users`.
			uint32_t User = 0;
			uint32_t Leaf = NO_GEOMETRY;
			// Its box in the world; empty when nothing is placed.
			BvhBox Box;
		};

		// A free slot for a mesh of that shape, with nothing built yet.
		uint32_t Hold(std::shared_ptr<const GeometryMesh> shape);
		void QueueBuild(uint32_t mesh);
		void QueuePose(uint32_t mesh);
		void QueueMove(uint32_t slot);
		// A mesh whose tree is on its way.
		struct Making {
			uint32_t Mesh = NO_GEOMETRY;
			// A mesh whose tree it copies if that still has the same shape by then.
			uint32_t Twin = NO_GEOMETRY;
			// The shape, then all of it.
			BuiltGeometry Built;
			// Where `Built` comes from when a task makes it, and what tells that task to stop.
			std::optional<parallel::Arrival<BuiltGeometry>> Arrives;
			std::shared_ptr<std::atomic<bool>> Unwanted;
			// Its rows, written a few at a time beside the old ones, and how many are.
			GeometryRange Tree;
			uint32_t Row = 0;
			// The boxes are not those of the rows: a pose's, or a twin's.
			bool Posed = false;
			// Its cost was taken from the budget when it was built.
			bool Paid = false;
		};
		void BuildMeshes(uint64_t work, GeometryUpdate &report);
		// Takes the first mesh out of the queue.
		Making NextBuild();
		// Builds what `work` has room for from the front of the queue, on every thread, and
		// waits for it.
		void BuildNow(uint64_t &work);
		// Has a background task build one.
		void BuildBehind(Making &making);
		// Copies rows of a finished tree, and puts it on show after the last. False when there
		// is more to do.
		bool Show(Making &making, uint64_t &work);
		// Puts a finished tree on show in place of the mesh's old one.
		void Publish(Making &making);
		// Makes the triangle rows reach to `end`.
		void HoldRows(uint32_t end);
		// Claims room for a tree's nodes and writes them.
		GeometryRange ClaimNodes(std::span<const BvhNode> nodes);
		// Writes the mesh's triangles where its corners are now, and refits its
		// boxes. Touches nothing that is another mesh's. Gives the `BvhCost` of the new boxes.
		float Refit(Mesh &mesh);
		// Refits the meshes whose poses have waited longest, on every thread.
		void RefitPoses(const GeometryBudget &budget, GeometryUpdate &report);
		void ReleaseTree(Mesh &mesh);
		void Detach(uint32_t slot);
		// Writes a slot's row and box from its source.
		void Place(uint32_t slot);
		// What a slot's leaf covers: nothing while no ray sees it, so a ray never
		// comes near one that is switched off, and switching it on needs no new tree.
		BvhBox ShownBox(uint32_t slot) const;
		void RefitAbove(uint32_t leaf);
		// Refits every box of an instance tree as it was built, from its leaves.
		void SweepInstances();
		void RebuildInstances(uint64_t work, bool worn, GeometryUpdate &report);
		// Whether a slot is to have a leaf.
		bool Stands(uint32_t slot) const;
		// Notes whether a slot waits for a leaf.
		void Await(uint32_t slot);
		void QueueLink(uint32_t slot);
		// Does what a slot in a link queue wants. False when that was nothing.
		bool Relink(uint32_t slot);
		// Changes the instance tree where it stands: a thing that arrives or jumps goes where
		// it adds the least area, and what it leaves closes up behind it.
		//@{
		// Puts a node with all below it in the tree.
		void Hang(const BvhNode &node, uint8_t height);
		// Takes one out again.
		void Unhang(uint32_t index);
		// Writes a node with what is under it to a row.
		void Settle(uint32_t index, const BvhNode &node, uint8_t height);
		// Says that nodes were written.
		void Touch(uint32_t first, uint32_t count);
		// Makes the rows anew that hold what was touched.
		void WidenInstances();
		// Refits boxes and heights from a node up, and turns what gets better by it.
		void Lift(uint32_t index);
		// Swaps a child of a node with one of the other child's, where that makes the other
		// child smaller and the node no higher. Things that arrive in a row would make a chain
		// without it.
		bool Turn(uint32_t index);
		// The node over a leaf, or the leaf, that has moved away from what it was paired with.
		uint32_t Misfit(uint32_t leaf) const;
		// Whether one more level fits.
		bool HasRoom() const {
			return Heights[0] < BVH_MAX_DEPTH;
		}
		//@}
		template <bool AnyHit> GeometryHit Trace(const Ray &ray, uint32_t mask) const;
		bool Passes(uint32_t material, uint32_t triangle, float u, float v) const;

		std::vector<Mesh> Meshes;
		std::vector<uint32_t> FreeMeshes;
		std::deque<uint32_t> BuildQueue, PoseQueue;
		// Meshes under way, shown from the front.
		std::deque<Making> Makings;

		std::vector<Placed> Parts;
		// Used again in the order they came free, so that a leaf left behind is gone by then.
		std::deque<uint32_t> FreeParts;
		std::deque<uint32_t> MoveQueue;
		uint64_t MovesAsked = 0, MovesMade = 0;
		// Slots that wait for a leaf, and leaves moved or put in since the tree's cost was
		// last measured.
		size_t Unleafed = 0, Moves = 0;
		// Slots that want a leaf, and slots whose leaf wants another place or to go, in turn.
		std::deque<uint32_t> Arrivals, LinkQueue;
		// For each node the one above it, how many levels are under it, and its area when it
		// was last put together. Then pairs of rows that no node has.
		std::vector<uint32_t> Parents;
		std::vector<uint8_t> Heights;
		std::vector<float> Snug;
		std::vector<uint32_t> FreePairs;
		BvhBuilder InstanceBuilder;
		bool InstanceBuild = false;
		float InstanceCost = 0.0f;

		std::vector<BvhNode> TopNodes, BottomNodes;
		// A row for the root and one for each pair of `TopNodes`.
		std::vector<WideNode> TopRows, WideRows;
		// Nodes written since `TopRows` was right, unless that is too many to list.
		std::vector<uint32_t> Touched;
		bool AllTouched = false;
		std::vector<TracedInstance> Rows;
		std::vector<TracedTriangle> TriangleRows;
		std::vector<TracedCorner> CornerRows;
		RowRanges NodeRanges, TriangleRanges;
		GeometryChanges Changes;
		std::unordered_map<uint32_t, GeometryCutout> Cutouts;
		size_t HeldTriangles = 0;
		uint32_t CameBuilt = 0;
		uint64_t Version = 1;

		// Last, so that it is over before the rest goes.
		parallel::TaskScope Builds{
			"ray scene trees", parallel::TaskLane::Background, core::ProfileCategory::Render
		};
	};

	// A unit vector in 32 bits, and back.
	uint32_t PackNormal(const glm::vec3 &normal);
	glm::vec3 UnpackNormal(uint32_t packed);
}

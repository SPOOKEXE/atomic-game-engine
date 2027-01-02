#pragma once

// Bounding volume hierarchies for geometry rays (R08): the ray, the node, the
// ray tests every traversal shares, and a builder that can stop part way.
//
//     BvhBuilder builder;
//     builder.Begin(boxes, BVH_LEAF_SIZE);
//     uint64_t work = budget;
//     while (!builder.Step(work)) { /* carry on next frame */ }
//
// `raytrace/GeometryScene` holds the trees; `ray-scene.glsl` walks the same
// nodes with the same tests on the device.
//
// @tier L12 · client

#include <glm/vec3.hpp>

#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace engine::render {
	// A ray from Origin along Direction, hitting only between Minimum and
	// Maximum. Distances are in lengths of Direction, which need not be one.
	struct Ray {
		glm::vec3 Origin{0.0f};
		glm::vec3 Direction{0.0f, 0.0f, -1.0f};
		float Minimum = 0.0f;
		float Maximum = std::numeric_limits<float>::infinity();
	};

	// An axis-aligned box. Empty until something grows it.
	struct BvhBox {
		glm::vec3 Minimum{std::numeric_limits<float>::infinity()};
		glm::vec3 Maximum{-std::numeric_limits<float>::infinity()};

		void Grow(const glm::vec3 &point);
		void Grow(const BvhBox &other);
		bool Empty() const;
		float Area() const;
	};

	// One node: a box, and either two children (`Count` zero, children at
	// `First` and `First + 1`) or `Count` items from `First`. A child always
	// follows its parent, so a backwards sweep refits a tree.
	struct BvhNode {
		glm::vec3 Minimum{0.0f};
		uint32_t First = 0;
		glm::vec3 Maximum{0.0f};
		uint32_t Count : 16 = 0;
		// In the tree over a scene's instances, every bit any instance under the node has in
		// its `ray_mask`, so that a ray goes by what it cannot see. Zero in a mesh's tree.
		uint32_t Mask : 16 = 0;
	};
	static_assert(sizeof(BvhNode) == 32);

	// Most triangles a mesh tree's leaf holds.
	inline constexpr uint32_t BVH_LEAF_SIZE = 4;

	// The deepest any node sits below the root. Traversal keeps at most one
	// pending sibling per level, so this bounds the stack: `ray-scene.glsl`
	// holds 96 entries for the scene's tree and a mesh's together. Splitting by
	// area over a skewed input (centres spaced geometrically) peels one item a
	// level; the builder switches to halving while enough levels remain, so no
	// leaf is ever over size.
	inline constexpr uint32_t BVH_MAX_DEPTH = 45;

	// Builds a tree with binned surface-area splits, a bounded amount of work
	// at a time. The result does not depend on how the work was cut up.
	class BvhBuilder {
	  public:
		// Starts a tree over `boxes`, leaves holding at most `leafSize`. Empty
		// boxes are left out. Drops any build under way.
		void Begin(std::vector<BvhBox> boxes, uint32_t leafSize);

		// Spends up to `work` box visits, lowering it by what was used, and
		// finishes the node it is on. True when the tree is complete.
		bool Step(uint64_t &work);

		bool Active() const {
			return !Tasks.empty();
		}

		// The finished tree. `Order` lists box indices in leaf order.
		std::vector<BvhNode> Nodes;
		std::vector<uint32_t> Order;

	  private:
		struct Task {
			uint32_t Node, First, Count, Depth;
		};
		// What is being sorted into the tree, moved about whole so that a node's own are
		// next to each other. The fourth lanes carry the box's index and the item's bins,
		// one to a byte.
		struct Item {
			float Low[4], High[4], Centre[4];
		};
		void Split(const Task &task);

		std::vector<Item> Items;
		std::vector<Task> Tasks;
		uint32_t LeafSize = BVH_LEAF_SIZE;
	};

	// What a ray costs to trace through the tree, on average: nodes and items
	// visited, weighted by box area. Refitting a tree that no longer suits its
	// contents raises it, which is how a rebuild is chosen.
	float BvhCost(std::span<const BvhNode> nodes);

	// One over each axis, with a large stand-in of the same sign for zero.
	glm::vec3 InverseDirection(const glm::vec3 &direction);

	// Whether a ray meets a box within its range, and where it enters. Widened
	// by the rounding of its own arithmetic, so it never misses a box holding a
	// hit.
	bool RayBox(
		const Ray &ray,
		const glm::vec3 &inverse,
		const glm::vec3 &minimum,
		const glm::vec3 &maximum,
		float &entry
	);

	// A ray turned so it runs along +z, which every triangle test needs.
	struct RayShear {
		int X = 0, Y = 1, Z = 2;
		glm::vec3 Shear{0.0f};
	};
	RayShear ShearOf(const glm::vec3 &direction);

	// The watertight test of Woop, Benthin and Wald: a ray through an edge two
	// triangles share hits at least one of them. `u` and `v` weigh `b` and `c`.
	// Both sides of a triangle are hit.
	bool RayTriangle(
		const Ray &ray,
		const RayShear &shear,
		const glm::vec3 &a,
		const glm::vec3 &b,
		const glm::vec3 &c,
		float &t,
		float &u,
		float &v
	);
}

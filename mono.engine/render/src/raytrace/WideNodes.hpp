#pragma once

// A mesh's tree as rays on the device walk it (R08): up to four boxes a node, each
// side in eight bits. One read tells a ray what would take it three of `BvhNode`,
// and reads that wait for one another are most of what a ray costs there.
//
//     WideBuilder builder;
//     builder.Begin(nodes);
//     while (!builder.Step(nodes, work)) { /* carry on next frame */ }
//
// `BvhBuilder`'s tree stays as it is beside it: it is what gets refitted, and what
// the CPU's rays and device bodies walk. `GeometryScene` keeps the scene's own tree in
// these nodes too, but makes them itself, as that tree changes a node at a time.
//
// @tier L12 · client

#include "raytrace/Bvh.hpp"

#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	inline constexpr uint32_t WIDE_CHILDREN = 4;

	// A child's word: the items it holds in the top bits and the first of them, or for a
	// node of its own none and where that is, counted from the tree's first.
	inline constexpr uint32_t WIDE_COUNT_SHIFT = 29;
	static_assert(BVH_LEAF_SIZE < 7, "the largest count stands for no child at all");
	// Those that are not there come last.
	inline constexpr uint32_t NO_WIDE_CHILD = 0xffffffffu;

	// Matched by `RayWide` in ray-scene.glsl. A side lies at
	// `Origin + Scale * step`, a byte a child, the first child's lowest.
	struct WideNode {
		glm::vec3 Origin{0.0f};
		// Powers of two, so that the product is exact, and the sum is the same number
		// whether or not a device joins the two.
		float ScaleX = 1.0f;
		std::array<uint32_t, WIDE_CHILDREN> Words{NO_WIDE_CHILD, NO_WIDE_CHILD, NO_WIDE_CHILD, NO_WIDE_CHILD};
		std::array<uint32_t, 3> Low{};
		float ScaleY = 1.0f;
		std::array<uint32_t, 3> High{};
		float ScaleZ = 1.0f;

		// A child's box as the device reads it, never smaller than the one it was made from.
		BvhBox Box(uint32_t child) const;
	};
	static_assert(sizeof(WideNode) == 64);

	// The most `WideNode`s a tree of `nodes` needs.
	constexpr uint32_t WideRoom(uint32_t nodes) {
		return (nodes + 1) / 2;
	}

	// The node of the tree that each child of a `WideNode` stands for. Those that are not there
	// name none.
	using WideSources = std::array<uint32_t, WIDE_CHILDREN>;

	// Puts a node's boxes round where its children are now, after a refit of the tree.
	void FitWide(WideNode &wide, std::span<const BvhNode> nodes, const WideSources &sources);

	// Turns a tree into one of `WideNode`s, a bounded amount of work at a time. A ray
	// never has more than `BVH_MAX_DEPTH` nodes of it put off at once, as in the tree it
	// came from.
	class WideBuilder {
	  public:
		// Starts on a tree. Its nodes must be the same at every `Step`.
		void Begin(std::span<const BvhNode> nodes);

		// Spends up to `work` box visits, lowering it by what was used. True when done.
		bool Step(std::span<const BvhNode> nodes, uint64_t &work);

		// All of it at once.
		void Build(std::span<const BvhNode> nodes);

		std::vector<WideNode> Nodes;
		// Of each of `Nodes`, for `FitWide`.
		std::vector<WideSources> Sources;

	  private:
		// A node to widen, and how many nodes may be put off below it.
		struct Open {
			uint32_t Node, Room;
		};
		// One for each of `Nodes` that is or will be there.
		std::vector<Open> Queue;
		// Levels under each node of the tree.
		std::vector<uint8_t> Heights;
	};
}

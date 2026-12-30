#pragma once

// How near the nearest visible box is, asked for many places at once.
//
// Lights past the frame's budget are ordered by how near they reach what a camera
// sees. Several hundred of them over a few hundred boxes are more than a hundred
// thousand distances, most of them to boxes on the far side, so the boxes are kept
// as a tree and a question walks only the near branches.
//
// @tier L7 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace engine::scene {

	// The two distances a place is ordered by. Infinite when there are no boxes.
	struct ReceiverDistance {
		// To the nearest point of any box, squared.
		float NearestSquared = std::numeric_limits<float>::infinity();
		// To the nearest middle of any box, squared.
		float CentreSquared = std::numeric_limits<float>::infinity();
	};

	// Which boxes count for a question. A tree over a whole world serves every camera in it
	// this way, and only what a search comes near is ever asked about.
	class ReceiverFilter {
	  public:
		virtual ~ReceiverFilter() = default;

		// Whether any receiver inside a box may count. It must say yes to a box that holds
		// one `Counts` says yes to, but for the receivers `Build` was told to keep apart.
		virtual bool MayCount(const core::AABB &box) const = 0;

		// Whether a receiver counts.
		//
		// @param row Its place in the list `Build` was given.
		virtual bool Counts(uint32_t row) const = 0;
	};

	// Boxes in the order a search walks them.
	//
	// The answers are the numbers a plain walk over every box gives, to the bit, so
	// which lights are drawn does not depend on how they were found.
	class ReceiverIndex {
	  public:
		// Takes the boxes, keeping the memory of the last ones.
		//
		// @param questions How many places will be asked about. For a few the boxes are
		//                  walked one by one, which costs less than a tree.
		// @param apart     Rows of receivers that each search looks at one by one, for a
		//                  filter that lets them count wherever their box is. In order.
		void
		Build(std::span<const core::AABB> receivers, size_t questions, std::span<const uint32_t> apart = {});

		// @param filter Which receivers count, or null for all of them.
		// @param limit  What is farther than this is of no interest, and a distance over it may
		//               come back as any other that is over it too. A search ends far sooner.
		// @threadsafe
		ReceiverDistance Nearest(
			const core::Vector3 &place,
			const ReceiverFilter *filter = nullptr,
			const ReceiverDistance &limit = {}
		) const;

		// The same for many places, over the workers when there are enough.
		//
		// @param filter Asked from many threads at once.
		void Nearest(
			std::span<const core::Vector3> places,
			std::vector<ReceiverDistance> &out,
			const ReceiverFilter *filter = nullptr
		) const;

		// About how many receivers a question looks at.
		size_t Effort() const;

	  private:
		// A box and what lies in it: a box of a receiver with its middle, or a stretch of
		// the tree with the box round the middles in it.
		struct Extent {
			float Low[3];
			float High[3];
			float MiddleLow[3];
			float MiddleHigh[3];
			// Of a receiver, its place in the list it came in.
			uint32_t Row = 0;
		};
		struct Node {
			Extent Box;
			// The receivers of a leaf. An inner node has none, and its first child follows it.
			uint32_t First = 0;
			uint32_t Count = 0;
			uint32_t Second = 0;
		};

		// Some receivers and the node that is to hold them.
		struct Stretch {
			uint32_t First = 0;
			uint32_t Count = 0;
			uint32_t Node = 0;
		};

		// Makes the node of a stretch.
		//
		// @return Whether it has children, which are then in `near` and `far`.
		bool Split(const Stretch &stretch, Stretch &near, Stretch &far);
		// The same for all that is under it.
		void SplitAll(const Stretch &stretch);

		// The receivers that are no proper box or were to be kept apart come first and are
		// always looked at.
		std::vector<Extent> Receivers;
		uint32_t Loose = 0;
		std::vector<Node> Nodes;
	};
}

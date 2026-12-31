#pragma once

// An order of the rows of a draw list that does not know where they stand in it.
//
// @tier shared

#include <engine/scene/DrawInstance.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::scene {

	class RowFacts;

	// What `GroupByLook` puts together, but for the values an authored shader reads, which a
	// script may write in every frame.
	uint64_t LookBesideValues(const DrawInstance &row);

	// Which of two rows is drawn first, for as long as both look as they do.
	//
	// **Of two faces in one plane the one drawn first is seen**, and built places are full of
	// them. The place of a row in its list says nothing here: the last row takes the place of
	// one that goes. So the rows are ranked by what they are, first by their look, so that rows
	// that can share a draw are together, and then by their source. Looks count in the order in
	// which they were first met, and keep that number. No row that comes, goes or changes has
	// two others trade ranks.
	//
	// @since v0.28
	class RowRanks {
	  public:
		// Ranks the rows, unless that was done under the same promise.
		//
		// @param rows    The draw list.
		// @param promise As for `RowFacts::Read`, as are `from` and `written`.
		// @param facts   What is known of the rows, or null to ask each of them.
		// @threadsafe No.
		void Read(
			std::span<const DrawInstance> rows,
			uint64_t promise,
			uint64_t from = 0,
			std::span<const uint32_t> written = {},
			const RowFacts *facts = nullptr
		);

		// How many rows it knows.
		size_t Count() const {
			return Keys.size();
		}
		// All rows, the first one first.
		std::span<const uint32_t> Rows() const {
			return Order;
		}
		// The rank of a row.
		uint32_t RankOf(uint32_t row) const {
			return Ranks[row];
		}
		// Puts some rows into the order of their ranks. Each is in there once, and any that is
		// not known goes behind all others.
		void Sort(std::span<uint32_t> rows) const;

	  private:
		struct Key {
			uint64_t Source = 0;
			uint64_t Variant = 0;
			// `LookBesideValues`, and the number it has.
			uint64_t Look = 0;
			uint32_t Number = 0;
			bool operator==(const Key &) const = default;
		};
		bool Before(const Key &left, uint32_t leftRow, const Key &right, uint32_t rightRow) const;
		// Takes `Written` with `Fresh`, their keys, into the order, and the rows past `count` out.
		void Patch(size_t count);
		void SortAll();

		uint64_t Promise = 0;
		std::vector<Key> Keys;
		std::vector<uint32_t> Order;
		std::vector<uint32_t> Ranks;
		// The number of each look that was met.
		std::unordered_map<uint64_t, uint32_t> Numbers;
		// The rows that have another key than before, ascending, and what they have now.
		std::vector<uint32_t> Written;
		std::vector<Key> Fresh;
		std::vector<uint64_t> Looks;
		std::vector<uint32_t> Next;
		mutable std::vector<uint64_t> Marks;
	};
}

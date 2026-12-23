#pragma once

// Which row of a list is which, from one list to the next.
//
//     RowMatcher rows;
//     if (rows.Match(std::move(keys)))
//         for (uint32_t id : rows.Gone()) Drop(id);
//     Things[rows.Ids()[row]]
//
// A row keeps its number for as long as some row has its key, wherever in the list
// that is. Rows added, taken out or swapped cost only themselves: what stays where
// it was, from the front or from the back, is not looked up.
//
// Private to the renderer.

#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	// What tells one row from another. Rows with one identity, such as a hand-made
	// list's, are told apart by their order among themselves.
	struct RowKey {
		uint64_t Source = 0, Variant = 0;
		uint32_t World = 0, Occurrence = 0;
		auto operator<=>(const RowKey &) const = default;
	};

	class RowMatcher {
	  public:
		// Takes the next list, each key with `Occurrence` zero. False when it is the
		// one before.
		bool Match(std::vector<RowKey> &&keys);

		// The number of every row, under `Limit`.
		std::span<const uint32_t> Ids() const {
			return Numbers;
		}
		// Numbers the last `Match` found no row for. The next one may give them out
		// again.
		std::span<const uint32_t> Gone() const {
			return Lost;
		}
		// One past the highest number ever given out.
		size_t Limit() const {
			return Held.size();
		}

	  private:
		struct Hash {
			size_t operator()(const RowKey &key) const;
		};
		struct Entry {
			RowKey Key;
			// Its row in the list before is not in the new one, as far as is known.
			bool Loose = false;
		};
		// Numbers the rows between the first `head` and the last `tail`, but for those
		// that are where they were unless `whole`. False when a key repeats, which only
		// a whole pass gets right.
		bool Number(const std::vector<RowKey> &keys, size_t head, size_t tail, bool whole);

		std::vector<RowKey> Keys;
		std::vector<uint32_t> Numbers, Lost, Free;
		std::vector<Entry> Held;
		std::unordered_map<RowKey, uint32_t, Hash> Index;
		// Some key is in the list more than once.
		bool Repeats = false;
	};
}

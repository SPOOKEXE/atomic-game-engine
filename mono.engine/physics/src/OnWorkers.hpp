#pragma once

// Two loops the pipeline runs over its rows on workers, whose answers are the
// ones the plain loop gives.
//
// @tier L8 · shared

#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::physics {

	// The sum of `each(row)` over `rows` rows, at least `grain` of them to a worker.
	template <class Each> uint64_t SumOnWorkers(size_t rows, size_t grain, Each &&each) {
		std::atomic<uint64_t> total{0};
		parallel::Jobs::For(
			rows,
			grain,
			[&](size_t begin, size_t end) {
				uint64_t sum = 0;
				for (size_t row = begin; row < end; row++)
					sum += each(row);
				total.fetch_add(sum, std::memory_order_relaxed);
			},
			grain * 2
		);
		return total.load(std::memory_order_relaxed);
	}

	// Writes the rows worth keeping to the front of the caller's arrays, in order,
	// and returns how many there are. The arrays must have room for every row.
	//
	// @param each `each(row, to)` writes the row at `to`, which is not past `row`,
	//             and returns true, or returns false to leave it out.
	// @param move `move(from, to, count)` shifts written rows down.
	template <class Each, class Move>
	size_t KeepOnWorkers(size_t rows, size_t grain, Each &&each, Move &&move) {
		const size_t chunks = (rows + grain - 1) / grain;
		static thread_local std::vector<size_t> ownerKept;
		std::vector<size_t> &kept = ownerKept;
		kept.assign(chunks, 0);
		parallel::Jobs::For(
			chunks,
			1,
			[&](size_t first, size_t last) {
				for (size_t chunk = first; chunk < last; chunk++) {
					const size_t begin = chunk * grain;
					const size_t end = std::min(begin + grain, rows);
					size_t to = begin;
					for (size_t row = begin; row < end; row++)
						to += each(row, to) ? 1 : 0;
					kept[chunk] = to - begin;
				}
			},
			2
		);
		size_t total = 0;
		for (size_t chunk = 0; chunk < chunks; chunk++) {
			if (total != chunk * grain && kept[chunk] != 0) move(chunk * grain, total, kept[chunk]);
			total += kept[chunk];
		}
		return total;
	}
}

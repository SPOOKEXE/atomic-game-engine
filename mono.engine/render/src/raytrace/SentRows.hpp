#pragma once

// What a device buffer holds of an array of rows, to send only the ones that changed.
//
//     sent.Begin(rows.size());
//     for (uint32_t index = 0; index < rows.size(); ++index)
//         sent.Put(index, rows[index]);
//     Upload(sent.Rows(), sent.Changed());
//
// @tier L12 · client

#include "raytrace/GeometryScene.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

namespace engine::render {
	template <class Row> class SentRows {
		static_assert(std::is_trivially_copyable_v<Row>);

	  public:
		// Starts over with `count` rows, every one of which is to be put.
		void Begin(size_t count) {
			Held.resize(count);
			Known = std::min(Known, count);
			Ranges.clear();
		}

		// The row at `index`, in rising order. One that was not there before counts as changed
		// whatever is in it.
		void Put(uint32_t index, const Row &row) {
			if (index < Known && std::memcmp(&Held[index], &row, sizeof(Row)) == 0) return;
			Held[index] = row;
			if (!Ranges.empty() && index <= Ranges.back().First + Ranges.back().Count + GAP)
				Ranges.back().Count = index + 1 - Ranges.back().First;
			else
				Ranges.push_back({index, 1});
			Known = std::max<size_t>(Known, index + 1);
		}

		std::span<const Row> Rows() const {
			return Held;
		}

		// Runs of rows to send, in rising order. A few rows between two that changed are sent
		// with them.
		std::span<const GeometryRange> Changed() const {
			return Ranges;
		}

		// How many rows `Changed` covers.
		size_t ChangedRows() const {
			size_t rows = 0;
			for (const GeometryRange &range : Ranges)
				rows += range.Count;
			return rows;
		}

	  private:
		static constexpr uint32_t GAP = 4;
		std::vector<Row> Held;
		std::vector<GeometryRange> Ranges;
		// How many rows from the first on the device has.
		size_t Known = 0;
	};
}

#pragma once

// A number for what something is made of, to tell whether it has changed since it was
// drawn. Two things with one number are taken for the same, so everything that shows in
// the picture has to go in.

#include <engine/core/math/Noise.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>

namespace engine::render {
	class ContentHash {
	  public:
		ContentHash &Add(uint64_t word) {
			Sum = core::math::noise::Mix(Sum ^ word * 0x9E3779B97F4A7C15ull);
			return *this;
		}
		ContentHash &Add(const void *place) {
			return Add(uint64_t(reinterpret_cast<uintptr_t>(place)));
		}

		// Adds a row bit by bit, so it must have no gaps between its fields.
		template <class Row>
			requires(std::is_trivially_copyable_v<Row> && sizeof(Row) % sizeof(uint32_t) == 0)
		ContentHash &AddRow(const Row &row) {
			std::array<uint64_t, (sizeof(Row) + 7) / 8> words{};
			std::memcpy(words.data(), &row, sizeof(Row));
			for (const uint64_t word : words)
				Add(word);
			return *this;
		}
		template <class Row> ContentHash &AddRows(std::span<const Row> rows) {
			Add(uint64_t(rows.size()));
			for (const Row &row : rows)
				AddRow(row);
			return *this;
		}

		// Never zero, which stands for something nobody can vouch for.
		uint64_t Value() const {
			return Sum != 0 ? Sum : 1;
		}

	  private:
		uint64_t Sum = 0x5D4E1A7F3C2B9086ull;
	};
}

#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

// The hash a signed row's bytes are compared by from one tick to the next.
namespace engine::replication {

	// Noncryptographic and process-local: it never crosses the wire, and `Audit`
	// owns the shared digest. Collisions remain possible.
	//
	// **Each word is scrambled before it joins the hash.** A row is mostly floats,
	// two to a word, and floats change together in their top bits: a vector turns
	// round, or two heights go from 0 to 2. A multiply moves bits only upwards, so
	// a plain FNV step over words leaves such a change in the top bit, and the
	// same change one word later takes it out again. The row then reads as
	// unchanged and no client ever hears of it. These are the rounds of xxHash64,
	// where a word's top bit reaches the middle of the hash first.
	//
	// @param bytes The row, at any alignment.
	// @param count How many bytes it holds.
	inline uint64_t HashBytes(const void *bytes, size_t count) {
		constexpr uint64_t FIRST = 0x9e3779b185ebca87ull;
		constexpr uint64_t SECOND = 0xc2b2ae3d27d4eb4full;
		constexpr uint64_t STEP = 0x85ebca77c2b2ae63ull;

		const auto *cursor = static_cast<const unsigned char *>(bytes);
		uint64_t hash = 1469598103934665603ull;
		const auto fold = [&hash](uint64_t word) {
			hash = std::rotl(hash ^ (std::rotl(word * SECOND, 31) * FIRST), 27) * FIRST + STEP;
		};

		// `memcpy` rather than a cast through `uint64_t *`: a column is aligned
		// to its component and not to eight. A fixed-size copy compiles to one
		// load.
		size_t index = 0;
		for (; index + sizeof(uint64_t) <= count; index += sizeof(uint64_t)) {
			uint64_t word = 0;
			std::memcpy(&word, cursor + index, sizeof(word));
			fold(word);
		}

		// At most seven bytes, in one zero-padded word, so the tail costs one
		// step rather than one per byte.
		if (index < count) {
			uint64_t word = 0;
			std::memcpy(&word, cursor + index, count - index);
			fold(word);
		}

		return hash;
	}
}

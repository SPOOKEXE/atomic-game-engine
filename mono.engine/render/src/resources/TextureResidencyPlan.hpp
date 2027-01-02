#pragma once

// Which mip level each streamed texture should hold inside a budget. No device here, so the
// decision is testable alone; `TextureTable::UpdateStreaming` carries it out.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render::detail {
	// One streamed texture. A level's cost is the bytes of the chain from it down.
	struct ResidencyItem {
		std::span<const size_t> ChainBytes;
		// The finest level resident now.
		uint32_t Resident = 0;
		// The level views ask for, or `Base` when none does.
		uint32_t Wanted = 0;
		// The level they will ask for soon, at most `Wanted`.
		uint32_t Soon = 0;
		// What a texture nobody asks for keeps, and the coarsest level a full budget may push to.
		uint32_t Base = 0;
		uint32_t Tail = 0;
		// Whether anything asks for it now.
		bool Asked = false;
		// Higher keeps its detail longer.
		float Priority = 0;
		// The answer.
		uint32_t Target = 0;
	};

	// Fills every `Target`. `fixed` is what the budget holds beside these textures. Detail finer
	// than asked for goes first, then what is only wanted soon, then detail that is wanted, a level from
	// everyone at a time and the least wanted first, and last of all the base levels.
	// @return the bytes the targets need, `fixed` included. Above `budget` only when even the
	//         tails do not fit.
	size_t PlanResidency(std::span<ResidencyItem> items, size_t fixed, size_t budget);
}

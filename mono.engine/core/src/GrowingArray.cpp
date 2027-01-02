#include "platform/Pages.hpp"

#include <engine/core/GrowingArray.hpp>

#include <cstdlib>

namespace engine::core {

	namespace {
		// Memory is asked for in such steps, each of which is a system call. A multiple of
		// every page size there is.
		constexpr size_t STEP = size_t{1} << 20;

		size_t InSteps(size_t bytes) {
			return (bytes + STEP - 1) / STEP * STEP;
		}
	}

	GrowingMemory::~GrowingMemory() {
		if (Kept)
			pages::Release(First, InSteps(Most));
		else
			std::free(First);
	}

	std::byte *GrowingMemory::Grow(size_t bytes) {
		if (bytes <= Ready) return First;
		if (bytes > Most) throw std::bad_alloc();
		if (First == nullptr) {
			First = pages::Keep(InSteps(Most));
			Kept = First != nullptr;
		}
		if (Kept) {
			const size_t ready = InSteps(bytes);
			if (!pages::Fill(First + Ready, ready - Ready)) throw std::bad_alloc();
			Ready = ready;
			return First;
		}
		// By a quarter, so that many small steps do not copy it each time.
		const size_t ready = std::min(std::max(InSteps(bytes), Ready + Ready / 4), std::max(Most, bytes));
		void *const larger = std::realloc(First, ready);
		if (larger == nullptr) throw std::bad_alloc();
		First = static_cast<std::byte *>(larger);
		Ready = ready;
		return First;
	}
}

#pragma once

// A view's draw rows with the carriers of its groups or its bodies behind them.
//
// A carrier is one row that stands for many things on the device. There are a few of them
// behind thousands of rows, and both lists are kept as one from frame to frame: only what was
// written is copied again, and the one list has a promise and written rows of its own, as the
// view's rows do. See `WrittenRows`.

#include <engine/render/presentation/WrittenRows.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {

	// One target's list. Not safe to use from two threads at once.
	class CarriedRows {
	  public:
		// Has the list follow the rows and the carriers.
		//
		// @param rows     The view's rows, which may not lie in this list.
		// @param carriers Compared with the last ones, so nobody has to promise them.
		// @param revision What promises `rows`, or zero. Set to what promises the list, which
		//                 is zero when that was.
		// @param written  What was written of `rows`. Set to what was written of the list.
		// @return The list, until the next call.
		std::span<const scene::DrawInstance> Join(
			std::span<const scene::DrawInstance> rows,
			std::span<const scene::DrawInstance> carriers,
			uint64_t &revision,
			WrittenRows &written
		);

		// Gives the memory back, for a view that has no carriers any more.
		void Clear();

	  private:
		std::vector<scene::DrawInstance> List;
		// How many of the list are the view's own, where they lay, and what promised them.
		size_t Own = 0;
		const scene::DrawInstance *From = nullptr;
		uint64_t OwnRevision = 0;
		// What promises the list.
		uint64_t Revision = 0;
	};
}

#pragma once

// Which fetched content a streamed world still needs.
//
// In a world that streams, what is drawn now is a small part of what has been
// drawn since the join. This keeps each name from the moment something names
// it until nothing has for a while, so walking back and forth over a cell edge
// does not fetch a mesh twice.
//
// It owns no device resource. The renderer and the sound catalogue do, and the
// client tells them what this lets go.
//
// @tier client

#include <engine/core/Name.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace client {

	// The content one world holds.
	class ContentResidency {
	  public:
		// Says what the world names now. Replaces the last answer.
		void Want(std::span<const engine::core::Name> names, double nowSeconds);

		// Says what live and waiting cells lease. Replaces the last answer.
		void Lease(std::span<const engine::core::Name> names, double nowSeconds);

		// Takes everything nothing has named for `graceSeconds`, in name order.
		//
		// @param out Cleared, then filled.
		void Release(double nowSeconds, double graceSeconds, std::vector<engine::core::Name> &out);

		// How many names it holds.
		size_t Count() const {
			return Held.size();
		}

	  private:
		struct Entry {
			engine::core::Name Name;
			bool Named = false;
			bool Leased = false;
			double Since = 0.0;
		};

		void Mark(std::span<const engine::core::Name> names, bool Entry::*reason, double nowSeconds);

		std::unordered_map<uint32_t, Entry> Held;
		// Entries nothing names, so a settled world looks at none.
		size_t Idle = 0;
	};
}

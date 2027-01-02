#pragma once

#include <algorithm>
#include <cstddef>
#include <map>

namespace engine::replication {

	// Which bytes of a blob have arrived. Chunks come in order but for a resend, so
	// this is nearly always one range however large the blob is.
	class ReceivedRanges {
	  public:
		// Marks `from` up to `to` as arrived.
		//
		// @return How many of them had not.
		size_t Mark(size_t from, size_t to) {
			if (from >= to) return 0;
			size_t fresh = to - from;
			// The first range that ends at or after `from`. All that touch become one.
			auto at = Ends.lower_bound(from);
			while (at != Ends.end() && at->second <= to) {
				fresh -= std::min(at->first, to) - std::min(std::max(at->second, from), to);
				from = std::min(from, at->second);
				to = std::max(to, at->first);
				at = Ends.erase(at);
			}
			Ends.emplace_hint(at, to, from);
			return fresh;
		}
		size_t Count() const {
			return Ends.size();
		}
		void Clear() {
			Ends.clear();
		}

	  private:
		// Where each range begins, by where it ends.
		std::map<size_t, size_t> Ends;
	};
}

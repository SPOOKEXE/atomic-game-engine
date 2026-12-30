#pragma once

// What a buffer on the device holds of a list that is made again as a whole.
//
// A mesh of an interface is built anew when one word in it changes, and nearly
// all of it comes out as it was. This keeps the bytes that were sent and finds
// the few that differ, so only those go over the bus.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace engine::render {
	class SentBytes {
	  public:
		struct Range {
			uint32_t Offset = 0;
			uint32_t Size = 0;

			bool operator==(const Range &) const = default;
		};

		// The bytes looked at together. Smaller finds less to send, in more copies.
		static constexpr size_t BLOCK = 1024;

		// Finds where `now` differs from what the buffer holds, in rising order, and takes it as sent.
		std::span<const Range> Change(std::span<const std::byte> now) {
			Ranges.clear();
			for (size_t at = 0; at < now.size(); at += BLOCK) {
				const size_t size = std::min(BLOCK, now.size() - at);
				if (at + size <= Sent.size() && std::memcmp(Sent.data() + at, now.data() + at, size) == 0)
					continue;
				// One block that is the same between two that are not goes along.
				if (!Ranges.empty() && at - (Ranges.back().Offset + Ranges.back().Size) <= BLOCK)
					Ranges.back().Size = uint32_t(at + size) - Ranges.back().Offset;
				else
					Ranges.push_back({uint32_t(at), uint32_t(size)});
			}
			Sent.assign(now.begin(), now.end());
			return Ranges;
		}

		// To be called when the buffer is made again, or a copy to it never reached the device.
		void Forget() {
			Sent.clear();
		}

	  private:
		std::vector<std::byte> Sent;
		std::vector<Range> Ranges;
	};
}

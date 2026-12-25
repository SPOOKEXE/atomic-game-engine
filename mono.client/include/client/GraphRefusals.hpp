#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace client {
	// Why an image graph does not publish, said once for each reason however often it is tried.
	class GraphRefusals {
	  public:
		// How often a graph whose picture is not there is tried before that is said: a second or
		// two. A script may make the picture in the same frame as the graph, and it is uploaded
		// after the graphs have been worked out, or some frames later when many are waiting.
		static constexpr uint32_t PATIENCE = 120;

		// Counts one refusal.
		//
		// @param patience How many refusals for the same reason go by in silence.
		// @return True the one time it is to be said.
		bool Due(const std::string &reason, uint32_t patience) {
			uint32_t &count = Counts[reason];
			return count <= patience && count++ == patience;
		}

	  private:
		std::unordered_map<std::string, uint32_t> Counts;
	};
}

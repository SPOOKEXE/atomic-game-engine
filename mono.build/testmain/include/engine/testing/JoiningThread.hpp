#pragma once

// A thread for tests that joins when it goes out of scope, so a list of them
// waits for its work at the end of a block. `std::jthread` is this, and Apple's
// standard library does not have it.

#include <thread>
#include <utility>

namespace engine::testing {

	// Runs `work` at once on a thread of its own and joins on destruction.
	class JoiningThread {
	  public:
		template <typename Work> explicit JoiningThread(Work &&work) : Thread(std::forward<Work>(work)) {}
		JoiningThread(JoiningThread &&) noexcept = default;
		JoiningThread &operator=(JoiningThread &&) = delete;
		~JoiningThread() {
			Join();
		}

		// Waits for the work now. Harmless when it was already waited for.
		void Join() {
			if (Thread.joinable()) Thread.join();
		}

	  private:
		std::thread Thread;
	};
}

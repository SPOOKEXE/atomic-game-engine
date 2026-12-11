#include <atomic>
#include <csignal>
#include <studio/Termination.hpp>

namespace studio {

	namespace {
		// Lock-free, so the handler may store to it.
		std::atomic<int> Received{0};
		static_assert(std::atomic<int>::is_always_lock_free);

		void OnTermination(int signal) {
			Received.store(signal, std::memory_order_relaxed);
		}
	}

	void InstallTerminationHandlers() {
		std::signal(SIGINT, OnTermination);
		std::signal(SIGTERM, OnTermination);
	}

	int PendingTerminationSignal() {
		return Received.load(std::memory_order_relaxed);
	}

	int TakeTerminationSignal() {
		return Received.exchange(0, std::memory_order_relaxed);
	}

	const char *TerminationSignalName(int signal) {
		switch (signal) {
		case SIGINT:
			return "SIGINT";
		case SIGTERM:
			return "SIGTERM";
		default:
			return "signal";
		}
	}
}

#include <engine/core/CoreWait.hpp>

#include <charconv>
#include <fcntl.h>
#include <unistd.h>

namespace engine::core {

	namespace {
		// The scheduler's record of one thread. The link names whoever opens it, so each
		// thread holds its own.
		struct ThreadRecord {
			int File = open("/proc/thread-self/schedstat", O_RDONLY | O_CLOEXEC);

			ThreadRecord() = default;
			ThreadRecord(const ThreadRecord &) = delete;
			ThreadRecord &operator=(const ThreadRecord &) = delete;
			~ThreadRecord() {
				if (File >= 0) close(File);
			}
		};
	}

	uint64_t CoreWaitNanoseconds() {
		thread_local const ThreadRecord record;
		if (record.File < 0) return 0;
		// Time on a core, time waiting for one, and how often it got one.
		char text[96];
		const ssize_t length = pread(record.File, text, sizeof(text), 0);
		if (length <= 0) return 0;
		const char *const end = text + length;
		uint64_t ran = 0;
		const auto [after, failed] = std::from_chars(text, end, ran);
		if (failed != std::errc{} || after == end) return 0;
		uint64_t waited = 0;
		std::from_chars(after + 1, end, waited);
		return waited;
	}
}

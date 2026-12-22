#include <engine/parallel/FileLock.hpp>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <utility>

namespace engine::parallel {

	namespace {
		// The locked descriptor, or minus one. A link in the file's place is
		// refused, so nobody can point the lock at a file of their choice.
		int Lock(const std::filesystem::path &file, int flags) {
			const int handle = ::open(file.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW | flags, 0600);
			if (handle >= 0 && ::flock(handle, LOCK_EX | LOCK_NB) != 0) {
				::close(handle);
				return -1;
			}
			return handle;
		}
	}

	std::optional<FileLock> FileLock::Take(const std::filesystem::path &file) {
		const int handle = Lock(file, O_CREAT);
		return handle < 0 ? std::nullopt : std::optional(FileLock(handle));
	}

	std::optional<FileLock> FileLock::TakeExisting(const std::filesystem::path &file) {
		const int handle = Lock(file, 0);
		return handle < 0 ? std::nullopt : std::optional(FileLock(handle));
	}

	FileLock::FileLock(FileLock &&other) noexcept : Handle(std::exchange(other.Handle, -1)) {}

	FileLock &FileLock::operator=(FileLock &&other) noexcept {
		std::swap(Handle, other.Handle);
		return *this;
	}

	FileLock::~FileLock() {
		if (Handle >= 0) ::close(static_cast<int>(Handle));
	}
}

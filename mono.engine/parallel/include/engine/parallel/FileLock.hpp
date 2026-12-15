#pragma once

// A lock on a file that ends with the process holding it.
//
// For telling a directory somebody is using from one a crash left behind. The
// operating system lets go of the lock however the process died, which a process
// id written into the file cannot promise: ids are used again, and two containers
// sharing a disk have ids of their own.
//
// @tier L2 · shared

#include <cstdint>
#include <filesystem>
#include <optional>

namespace engine::parallel {

	// One held lock. Letting go of the object lets go of the lock and leaves the
	// file.
	//
	// @since v0.27
	class FileLock {
	  public:
		// Creates the file when it is not there and takes its lock.
		//
		// @return Nothing when somebody holds it, in this process or another, or
		//         when the file cannot be opened.
		static std::optional<FileLock> Take(const std::filesystem::path &file);

		// As `Take`, for a file that has to be there already.
		static std::optional<FileLock> TakeExisting(const std::filesystem::path &file);

		FileLock(FileLock &&other) noexcept;
		FileLock &operator=(FileLock &&other) noexcept;
		~FileLock();

	  private:
		explicit FileLock(intptr_t handle) : Handle(handle) {}

		intptr_t Handle = -1;
	};
}

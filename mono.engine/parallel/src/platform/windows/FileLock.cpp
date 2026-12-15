#include <engine/parallel/FileLock.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <utility>
#include <windows.h>

namespace engine::parallel {

	namespace {
		// A file opened to share with nobody is locked for as long as it is open.
		// Others may still delete it once it is closed.
		std::optional<intptr_t> Open(const std::filesystem::path &file, DWORD disposition) {
			const HANDLE handle = ::CreateFileW(
				file.c_str(),
				GENERIC_READ | GENERIC_WRITE,
				0,
				nullptr,
				disposition,
				FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
				nullptr
			);
			if (handle == INVALID_HANDLE_VALUE) return std::nullopt;
			return reinterpret_cast<intptr_t>(handle);
		}
	}

	std::optional<FileLock> FileLock::Take(const std::filesystem::path &file) {
		const auto handle = Open(file, OPEN_ALWAYS);
		return handle ? std::optional(FileLock(*handle)) : std::nullopt;
	}

	std::optional<FileLock> FileLock::TakeExisting(const std::filesystem::path &file) {
		const auto handle = Open(file, OPEN_EXISTING);
		return handle ? std::optional(FileLock(*handle)) : std::nullopt;
	}

	FileLock::FileLock(FileLock &&other) noexcept : Handle(std::exchange(other.Handle, -1)) {}

	FileLock &FileLock::operator=(FileLock &&other) noexcept {
		std::swap(Handle, other.Handle);
		return *this;
	}

	FileLock::~FileLock() {
		if (Handle != -1) ::CloseHandle(reinterpret_cast<HANDLE>(Handle));
	}
}

#include <engine/assets/Bundle.hpp>

#include <windows.h>

namespace engine::assets {
	namespace {
		// A resource that `mono_bundle_program` put in the program's resource table.
		std::span<const std::byte> Resource(const wchar_t *name) {
			// 10 is RT_RCDATA, whose own macro is narrow or wide with the build.
			const HRSRC found = FindResourceW(nullptr, name, MAKEINTRESOURCEW(10));
			if (found == nullptr) return {};
			const HGLOBAL loaded = LoadResource(nullptr, found);
			const void *data = loaded == nullptr ? nullptr : LockResource(loaded);
			if (data == nullptr) return {};
			return {static_cast<const std::byte *>(data), SizeofResource(nullptr, found)};
		}
	}

	BundleArchives LinkedBundle() {
		return {.Files = Resource(L"ATOMIC_FILES"), .Demos = Resource(L"ATOMIC_DEMOS")};
	}
}

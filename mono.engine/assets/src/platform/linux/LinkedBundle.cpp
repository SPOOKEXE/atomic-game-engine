#include <engine/assets/Bundle.hpp>

// `mono_bundle_program` defines these in a program that ships as one file. Weak, so that
// they are all null in every other one. A compiler may take an array's address to be never
// null, so the length answers whether there is one.
extern "C" {
[[gnu::weak]] extern const std::byte atomic_bundle_files[];
[[gnu::weak]] extern const std::byte atomic_bundle_files_end[];
[[gnu::weak]] extern const std::byte atomic_bundle_demos[];
[[gnu::weak]] extern const std::byte atomic_bundle_demos_end[];
}

namespace engine::assets {
	BundleArchives LinkedBundle() {
		const auto length = [](const std::byte *begin, const std::byte *end) {
			return static_cast<size_t>(end - begin);
		};
		return {
			.Files = {atomic_bundle_files, length(atomic_bundle_files, atomic_bundle_files_end)},
			.Demos = {atomic_bundle_demos, length(atomic_bundle_demos, atomic_bundle_demos_end)},
		};
	}
}

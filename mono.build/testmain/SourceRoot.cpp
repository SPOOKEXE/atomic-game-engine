#include <engine/testing/SourceRoot.hpp>

namespace engine::testing {

	const std::filesystem::path &SourceRoot() {
		static const std::filesystem::path root(MONO_SOURCE_ROOT);
		return root;
	}

}

#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/resources/Shaders.hpp>

#include <string>

namespace engine::resources {

	std::filesystem::path Shader(std::string_view name) {
		// A render pipeline in a game file names shaders too, so a name is a file in
		// the staged folder and never a route out of it. That covers a drive or a
		// UNC share on Windows, where opening the path is itself a login.
		if (name.empty() || name.find_first_of(std::string_view("/\\:\0", 4)) != std::string_view::npos) {
			ENGINE_WARN("'{}' is not a built-in shader name", name);
			return {};
		}
		return core::Paths::Shaders(SHADER_MODULE) / std::string(name);
	}

	std::filesystem::path ShaderSettings() {
		return core::Paths::Shaders(SHADER_MODULE) / "settings.txt";
	}
}

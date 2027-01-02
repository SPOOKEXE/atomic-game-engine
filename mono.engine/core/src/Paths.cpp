#include "platform/Executable.hpp"

#include <engine/core/Paths.hpp>
#include <engine/core/Version.hpp>

#include <system_error>

namespace engine::core {

	const std::filesystem::path &Paths::Executable() {
		static const std::filesystem::path executable = platform::ExecutablePath();
		return executable;
	}

	const std::filesystem::path &Paths::Base() {
		static const std::filesystem::path base = [] {
			const auto &executable = Executable();
			if (executable.empty()) {
				// Only reachable if the OS refused to say where we are. The
				// working directory is wrong more often than not, but a wrong
				// answer that resolves is better than no answer at all.
				return std::filesystem::current_path();
			}
			return executable.parent_path();
		}();
		return base;
	}

	namespace {
		std::filesystem::path &AssetsOverride() {
			static std::filesystem::path override;
			return override;
		}
	}

	const std::filesystem::path &Paths::Assets() {
		const auto &override = AssetsOverride();
		return override.empty() ? Base() : override;
	}

	void Paths::SetAssetsOverride(const std::filesystem::path &directory) {
		AssetsOverride() = directory;
	}

	std::filesystem::path Paths::Shaders(std::string_view module) {
		return Assets() / "shaders" / std::filesystem::path(module);
	}

	std::filesystem::path Paths::Fonts() {
		return Assets() / "fonts";
	}

	std::filesystem::path Paths::Program(std::string_view name) {
		return std::filesystem::path(std::string(name) + std::string(platform::ProgramSuffix()));
	}

	std::filesystem::path Paths::Sibling(std::string_view name, const std::filesystem::path &directory) {
		// `SDL_GetBasePath` and a typed path can end in a separator, which `parent_path` counts.
		const auto here = directory.has_filename() ? directory : directory.parent_path();
		const auto staged = here.parent_path() / std::filesystem::path(name) / Program(name);
		std::error_code failure;
		if (std::filesystem::is_regular_file(staged, failure)) return staged;

		const std::string prefix = "atomic-" + std::string(name) + "-" + std::string(Version()) + "-";
		const std::string_view suffix = platform::ProgramSuffix();
		std::filesystem::directory_iterator entries(here, failure);
		for (; !failure && entries != std::filesystem::directory_iterator(); entries.increment(failure)) {
			const std::string file = entries->path().filename().string();
			if (file.size() <= prefix.size() + suffix.size()) continue;
			if (!file.starts_with(prefix) || !file.ends_with(suffix)) continue;
			// A dot in what is left is an archive, a digest or an image of the program.
			const auto platform = file.substr(prefix.size(), file.size() - prefix.size() - suffix.size());
			std::error_code unreadable;
			if (platform.find('.') == std::string::npos && entries->is_regular_file(unreadable))
				return entries->path();
		}
		return staged;
	}
}

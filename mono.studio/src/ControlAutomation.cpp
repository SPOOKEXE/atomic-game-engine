#include "ControlAutomation.hpp"

#include <engine/parallel/Process.hpp>

#include <algorithm>
#include <cctype>
#include <system_error>
#include <utility>

namespace studio::automation {

	namespace {
		std::string FilenamePart(std::string_view scene) {
			std::string part;
			part.reserve(std::min<size_t>(scene.size(), 96));
			for (const unsigned char letter : scene) {
				if (part.size() == 96) {
					break;
				}
				part.push_back(
					std::isalnum(letter) || letter == '-' || letter == '_' ? static_cast<char>(letter) : '_'
				);
			}
			return part.empty() ? "unnamed" : part;
		}

		bool IncludesScenes(ScreenshotTarget target) {
			return target == ScreenshotTarget::Scene || target == ScreenshotTarget::All;
		}

		bool IncludesStudio(ScreenshotTarget target) {
			return target == ScreenshotTarget::Studio || target == ScreenshotTarget::All;
		}
	}

	std::filesystem::path
	ScreenshotFolder::PathFor(const std::filesystem::path &temporary, uint64_t process) {
		return temporary / "atomic-game-engine" / "screenshots" / ("studio-" + std::to_string(process));
	}

	std::filesystem::path ScreenshotFolder::Open(std::string &failure) {
		std::error_code error;
		const std::filesystem::path temporary = std::filesystem::temp_directory_path(error);
		if (error) {
			failure = "could not find the system temporary directory: " + error.message();
			return {};
		}
		return Open(PathFor(temporary, engine::parallel::CurrentProcessId()), failure);
	}

	std::filesystem::path ScreenshotFolder::Open(std::filesystem::path folder, std::string &failure) {
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		if (error) {
			failure = "could not create the screenshot directory: " + error.message();
			return {};
		}
		Folder = std::move(folder);
		return Folder;
	}

	void ScreenshotFolder::Keep(const std::filesystem::path &file) {
		Files.insert(file);
	}

	void ScreenshotFolder::Clear() {
		// A file somebody took away already is no failure, and the folder stays when it holds
		// a file that is not Studio's.
		std::error_code ignored;
		for (const std::filesystem::path &file : Files)
			std::filesystem::remove(file, ignored);
		if (!Folder.empty()) std::filesystem::remove(Folder, ignored);
		Files.clear();
		Folder.clear();
	}

	bool ParseScreenshotTarget(std::string_view spelling, ScreenshotTarget &target) {
		if (spelling == "scene") {
			target = ScreenshotTarget::Scene;
			return true;
		}
		if (spelling == "studio") {
			target = ScreenshotTarget::Studio;
			return true;
		}
		if (spelling == "all") {
			target = ScreenshotTarget::All;
			return true;
		}
		return false;
	}

	bool
	ParseKeyboardModifiers(std::span<const std::string> names, uint8_t &modifiers, std::string &failure) {
		modifiers = KeyboardModifierNone;
		failure.clear();
		for (const std::string &name : names) {
			if (name == "shift") {
				modifiers |= KeyboardModifierShift;
			} else if (name == "control") {
				modifiers |= KeyboardModifierControl;
			} else if (name == "alt") {
				modifiers |= KeyboardModifierAlt;
			} else if (name == "gui") {
				modifiers |= KeyboardModifierGui;
			} else {
				failure = "modifier must be shift, control, alt or gui";
				return false;
			}
		}
		return true;
	}

	std::vector<ScreenshotTask> PlanScreenshots(
		const std::filesystem::path &directory,
		ScreenshotTarget target,
		std::span<const VisibleScene> visible,
		std::string_view scene,
		std::string &failure
	) {
		failure.clear();
		std::vector<ScreenshotTask> tasks;

		if (!scene.empty() && !IncludesScenes(target)) {
			failure = "scene can only be used with target scene or all";
			return tasks;
		}

		if (IncludesScenes(target)) {
			for (const VisibleScene &view : visible) {
				if (!scene.empty() && view.Name != scene) {
					continue;
				}
				const bool alreadyPlanned =
					std::any_of(tasks.begin(), tasks.end(), [&](const ScreenshotTask &task) {
						return !task.Studio && task.Scene == view.Name;
					});
				if (alreadyPlanned) {
					continue;
				}

				std::string leaf = "scene-" + FilenamePart(view.Name);
				std::filesystem::path path = directory / (leaf + ".bmp");
				for (size_t suffix = 2; std::any_of(
						 tasks.begin(),
						 tasks.end(),
						 [&](const ScreenshotTask &task) { return task.Path == path; }
					 );
					 suffix++) {
					path = directory / (leaf + "-" + std::to_string(suffix) + ".bmp");
				}

				tasks.push_back(
					ScreenshotTask{
						.Path = std::move(path),
						.Scene = view.Name,
						.Slot = view.Slot,
					}
				);
			}

			if (!scene.empty() && tasks.empty()) {
				failure = "no visible viewport shows scene '" + std::string(scene) + "'";
				return {};
			}
			if (target == ScreenshotTarget::Scene && tasks.empty()) {
				failure = "there are no visible scene views to capture";
				return {};
			}
		}

		if (IncludesStudio(target)) {
			tasks.push_back(
				ScreenshotTask{
					.Path = directory / "studio.bmp",
					.Scene = {},
					.Slot = 0,
					.Studio = true,
				}
			);
		}
		return tasks;
	}
}

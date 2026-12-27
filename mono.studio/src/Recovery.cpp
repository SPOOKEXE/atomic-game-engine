// How Studio ends when the graphics device is lost.
//
// Nothing can be drawn after that, so nobody could press Save or answer a question. A
// refused frame is not this: the renderer skips it and the next one tries again.

#include <engine/core/Log.hpp>
#include <engine/game/Game.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/DeviceLoss.hpp>

#include <SDL3/SDL_messagebox.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <studio/Widgets.hpp>
#include <vector>

namespace studio {
	using engine::world::WorldId;

	namespace {
		// A path in the recovery folder that no file has yet.
		std::filesystem::path FreeRecoveryPath(std::string name, const std::filesystem::path &extension) {
			std::replace_if(
				name.begin(),
				name.end(),
				[](char c) { return std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos; },
				'_'
			);
			const std::filesystem::path folder = ConfigRoot() / "recovered";
			std::error_code error;
			std::filesystem::create_directories(folder, error);
			std::filesystem::path path = folder / name;
			path += extension;
			for (int copy = 2; std::filesystem::exists(path, error); ++copy) {
				path = folder / (name + "-" + std::to_string(copy));
				path += extension;
			}
			return path;
		}
	}

	std::filesystem::path Editor::WriteRecoveryCopy(std::string &error) {
		// A run plays on the authored world, and only Stop brings back what was authored.
		std::vector<WorldId> running;
		for (const WorldRun &run : Runs)
			running.push_back(run.World);
		for (const WorldId world : running)
			EndRun(world);
		// Without this the copy would lack what is being typed. A conflict with an external
		// editor stops it half way, and the rest is still worth keeping.
		if (!FlushExportBuffers()) ENGINE_WARN("some open scripts could not be put into the recovery copy");
		const std::filesystem::path path =
			GamePath.empty()
				? FreeRecoveryPath(std::string(Label(GameName, "Untitled")), engine::game::GAME_EXTENSION)
				: FreeRecoveryPath(GamePath.stem().string(), GamePath.extension());
		return WriteGameFile(path, error) ? path : std::filesystem::path{};
	}

	void Editor::CloseAfterDeviceLoss() {
		Running = false;
		const std::string reason(engine::render::DeviceLossOf(Renderer));
		ENGINE_ERROR("the graphics device is lost, so Studio closes: {}", reason);
		std::string message = "The graphics device was lost and nothing more can be drawn.\n" + reason;
		if (HasUnsavedChanges()) {
			std::string error;
			if (const std::filesystem::path copy = WriteRecoveryCopy(error); copy.empty()) {
				ENGINE_ERROR("the unsaved changes could not be kept: {}", error);
				message += "\n\nThe unsaved changes could not be kept: " + error;
			} else {
				ENGINE_WARN("the unsaved changes are in {}", copy.string());
				message += "\n\nYour unsaved changes are in\n" + copy.string();
				Recent.Remember(copy);
			}
		}
		if (!Settings.Headless)
			SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Studio has to close", message.c_str(), nullptr);
	}
}

// What is left of a session when the graphics device is lost in the middle of it.

#include "../../mono.engine/render/src/RendererTestHooks.hpp"
#include "EditorState.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.recovery")
TEST_DEPENDS("studio.viewports")

namespace studio {
	// Reaches the editor's own session, as its menus do.
	struct RecoveryProbe {
		static bool Initialise(Editor &editor) {
			Options options;
			options.Headless = true;
			options.StartViewports = 1;
			// Only a loop that misses the loss gets this far.
			options.MaximumFrames = 30;
			return editor.Initialise(options);
		}

		static void AddPart(Editor &editor, const char *name) {
			editor.Universe->Enter(editor.Active, [&](engine::ecs::Store &store) {
				const auto part = store.CreateInstance(engine::scene::PartClass(), name);
				REQUIRE(store.SetParent(part, engine::scene::WorkspaceOf(store)));
			});
			editor.Modified = true;
		}

		static bool Play(Editor &editor) {
			return editor.BeginRun(editor.Active, RunMode::Play);
		}

		static bool Running(const Editor &editor) {
			return editor.AnyRunning();
		}

		static std::filesystem::path Copy(Editor &editor) {
			std::string error;
			const auto path = editor.WriteRecoveryCopy(error);
			INFO(error);
			CHECK_FALSE(path.empty());
			return path;
		}
	};
}

TEST_CASE("a lost device ends Studio with the unsaved work in a file", "[studio][recovery][gpu]") {
	using Probe = studio::RecoveryProbe;
	namespace fs = std::filesystem;
	struct Scratch {
		fs::path Previous = studio::ConfigRoot();
		fs::path Root =
			fs::temp_directory_path() / ("atomic-studio-recovery-" + std::to_string(std::random_device{}()));
		Scratch() {
			fs::create_directories(Root);
			studio::SetConfigRoot(Root);
		}
		~Scratch() {
			engine::render::test_support::FrameBatchSubmitFailure.Disarm();
			studio::SetConfigRoot(Previous);
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}
	} scratch;
	const auto read = [](const fs::path &path) {
		std::ostringstream text;
		text << std::ifstream(path, std::ios::binary).rdbuf();
		return text.str();
	};

	studio::Editor editor;
	REQUIRE(Probe::Initialise(editor));
	Probe::AddPart(editor, "WrittenBeforePlay");
	REQUIRE(Probe::Play(editor));
	Probe::AddPart(editor, "MadeByTheRun");

	engine::render::test_support::FrameBatchSubmitFailure.Arm(engine::render::test_support::LOST_DEVICE);
	CHECK(editor.Run() == 1);
	CHECK_FALSE(Probe::Running(editor));

	std::vector<fs::path> kept;
	for (const auto &entry : fs::directory_iterator(scratch.Root / "recovered"))
		kept.push_back(entry.path());
	REQUIRE(kept.size() == 1);
	const std::string saved = read(kept.front());
	CHECK(saved.find("WrittenBeforePlay") != std::string::npos);
	CHECK(saved.find("MadeByTheRun") == std::string::npos);

	// A later loss does not write over the first one's copy.
	const fs::path second = Probe::Copy(editor);
	CHECK(second != kept.front());
	CHECK(read(kept.front()) == saved);
	editor.Shutdown();
}

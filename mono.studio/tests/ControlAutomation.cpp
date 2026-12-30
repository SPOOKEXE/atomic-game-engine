#include "ControlAutomation.hpp"

#include <engine/parallel/Process.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

TEST_SUITE_ID("studio.controlautomation")

using studio::automation::ParseKeyboardModifiers;
using studio::automation::ParseScreenshotTarget;
using studio::automation::PlanScreenshots;
using studio::automation::ScreenshotTarget;
using studio::automation::VisibleScene;

TEST_CASE("control automation accepts only the public spellings and safe targets", "[studio][control]") {
	SECTION("screenshot targets accept only the public MCP spellings") {
		ScreenshotTarget target = ScreenshotTarget::All;
		CHECK(ParseScreenshotTarget("scene", target));
		CHECK(target == ScreenshotTarget::Scene);
		CHECK(ParseScreenshotTarget("studio", target));
		CHECK(target == ScreenshotTarget::Studio);
		CHECK(ParseScreenshotTarget("all", target));
		CHECK(target == ScreenshotTarget::All);
		CHECK_FALSE(ParseScreenshotTarget("window", target));
	}

	SECTION("keyboard modifiers accept the stable MCP spellings") {
		const std::array names{std::string("control"), std::string("shift"), std::string("control")};
		uint8_t modifiers = 0;
		std::string failure;
		CHECK(ParseKeyboardModifiers(names, modifiers, failure));
		CHECK(failure.empty());
		CHECK((modifiers & studio::automation::KeyboardModifierControl) != 0);
		CHECK((modifiers & studio::automation::KeyboardModifierShift) != 0);

		const std::array unknown{std::string("super")};
		CHECK_FALSE(ParseKeyboardModifiers(unknown, modifiers, failure));
		CHECK(failure == "modifier must be shift, control, alt or gui");
	}

	SECTION("each visible scene gets a safe distinct screenshot path") {
		const std::array visible{
			VisibleScene{"Start/Room", 0},
			VisibleScene{"Start?Room", 1},
			VisibleScene{"Start/Room", 2},
		};
		std::string failure;
		const auto tasks = PlanScreenshots("/tmp/atomic", ScreenshotTarget::All, visible, {}, failure);

		CHECK(failure.empty());
		REQUIRE(tasks.size() == 3);
		CHECK(tasks[0].Path == "/tmp/atomic/scene-Start_Room.bmp");
		CHECK(tasks[0].Scene == "Start/Room");
		CHECK(tasks[0].Slot == 0);
		CHECK(tasks[1].Path == "/tmp/atomic/scene-Start_Room-2.bmp");
		CHECK(tasks[1].Scene == "Start?Room");
		CHECK(tasks[1].Slot == 1);
		CHECK(tasks[2].Path == "/tmp/atomic/studio.bmp");
		CHECK(tasks[2].Studio);
	}

	SECTION("two Studios write into folders of their own and each removes only its files") {
		namespace fs = std::filesystem;
		using studio::automation::ScreenshotFolder;
		const uint64_t process = engine::parallel::CurrentProcessId();
		const fs::path temporary =
			fs::temp_directory_path() / ("atomic-screenshot-folders-" + std::to_string(process));
		const auto write = [](const fs::path &file) { std::ofstream(file) << "picture"; };

		std::string failure;
		ScreenshotFolder first, second;
		const fs::path one = first.Open(ScreenshotFolder::PathFor(temporary, 1), failure);
		const fs::path two = second.Open(ScreenshotFolder::PathFor(temporary, 2), failure);
		REQUIRE(failure.empty());
		REQUIRE(one != two);
		const auto planned = [&](const fs::path &folder) {
			return PlanScreenshots(folder, ScreenshotTarget::Studio, {}, {}, failure).at(0).Path;
		};
		for (const auto &[folder, path] : {std::pair{&first, planned(one)}, {&second, planned(two)}}) {
			folder->Keep(path);
			write(path);
		}
		write(two / "mine.bmp");

		first.Clear();
		CHECK_FALSE(fs::exists(one));
		CHECK(fs::exists(planned(two)));
		second.Clear();
		CHECK_FALSE(fs::exists(planned(two)));
		CHECK(fs::exists(two / "mine.bmp"));

		// The folder of the running program is one the operating system's id names.
		CHECK(first.Open(failure) == ScreenshotFolder::PathFor(fs::temp_directory_path(), process));
		first.Clear();
		fs::remove_all(temporary);
	}

	SECTION("a named scene must be visible and Studio-only rejects the name") {
		const std::array visible{VisibleScene{"Start", 0}};
		std::string failure;

		CHECK(PlanScreenshots("/tmp/atomic", ScreenshotTarget::Scene, visible, "Other", failure).empty());
		CHECK(failure == "no visible viewport shows scene 'Other'");

		CHECK(PlanScreenshots("/tmp/atomic", ScreenshotTarget::Studio, visible, "Start", failure).empty());
		CHECK(failure == "scene can only be used with target scene or all");
	}

	SECTION("scene capture refuses an empty viewport set while all still captures Studio") {
		std::string failure;
		CHECK(PlanScreenshots("/tmp/atomic", ScreenshotTarget::Scene, {}, {}, failure).empty());
		CHECK(failure == "there are no visible scene views to capture");

		const auto tasks = PlanScreenshots("/tmp/atomic", ScreenshotTarget::All, {}, {}, failure);
		CHECK(failure.empty());
		REQUIRE(tasks.size() == 1);
		CHECK(tasks.front().Studio);
	}
}

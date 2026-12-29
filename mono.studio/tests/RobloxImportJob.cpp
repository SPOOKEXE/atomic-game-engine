// Roblox import on a worker, through the editor and without a window.

#include "../src/RobloxImportJob.hpp"

#include "../src/EditorState.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <client/ContentDemand.hpp>
#include <client/Scene.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <thread>
#include <utility>

TEST_SUITE_ID("studio.robloximportjob")
TEST_DEPENDS("studio.robloximport")
TEST_DEPENDS("engine.world.universe")

namespace studio {
	struct RobloxImportProbe {
		static RobloxImportJob &Job(Editor &editor) {
			return *editor.State->RobloxImport;
		}
		static const std::string &Status(const Editor &editor) {
			return editor.RobloxImportStatus;
		}
		static const RobloxImportAnalysis &Analysis(const Editor &editor) {
			return editor.RobloxAnalysis;
		}
		static bool HasModel(const Editor &editor) {
			return editor.RobloxImportModel != nullptr;
		}
		static bool AskAgain(Editor &editor, RobloxClassMappings classes) {
			return Job(editor).Analyse(editor.RobloxImportModel, std::move(classes), {});
		}
		static bool Analyse(Editor &editor, const std::filesystem::path &path) {
			return editor.BeginRobloxAnalysis(path);
		}
		static bool Import(Editor &editor) {
			return editor.BeginRobloxImport();
		}
		static void Cancel(Editor &editor) {
			editor.CancelRobloxImport();
		}
		static bool Running(const Editor &editor) {
			return editor.RobloxImportInProgress();
		}
		static void Forget(Editor &editor) {
			editor.ResetWorldReferences();
		}
		static void Activate(Editor &editor) {
			editor.ApplyPendingWorldActions();
		}
		static engine::world::WorldId Active(const Editor &editor) {
			return editor.Active;
		}
		static engine::core::Vector3 Eye(const Editor &editor) {
			return editor.CameraFrame.Position;
		}
		// Runs the work to its end the way frames do, and checks that the
		// fraction never goes back.
		static bool Finish(Editor &editor) {
			const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			float last = 0.0f;
			while (editor.RobloxImportInProgress() && std::chrono::steady_clock::now() < until) {
				const float now = Job(editor).Fraction();
				if (now < last || now > 1.0f) return false;
				last = now;
				editor.PumpRobloxImport();
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return !editor.RobloxImportInProgress();
		}
	};
}

namespace {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using Probe = studio::RobloxImportProbe;

	struct Scratch {
		std::filesystem::path Root = std::filesystem::temp_directory_path() / "atomic-roblox-import-job-test";

		Scratch() {
			std::filesystem::remove_all(Root);
			std::filesystem::create_directories(Root);
			studio::SetConfigRoot(Root / "config");
		}
		~Scratch() {
			studio::SetConfigRoot({});
			std::filesystem::remove_all(Root);
		}

		std::filesystem::path Place(const std::string &name, size_t parts, bool camera) const {
			const std::filesystem::path path = Root / (name + ".rbxlx");
			std::ofstream out(path);
			out << R"(<roblox version="4"><Item class="Workspace" referent="W"><Properties>)"
				   R"(<string name="Name">Workspace</string></Properties>)";
			if (camera) {
				out << R"(<Item class="Camera" referent="C"><Properties><string name="Name">Camera</string>)"
					   R"(<CoordinateFrame name="CFrame"><X>12</X><Y>34</Y><Z>56</Z><R00>1</R00><R01>0</R01>)"
					   R"(<R02>0</R02><R10>0</R10><R11>1</R11><R12>0</R12><R20>0</R20><R21>0</R21><R22>1</R22>)"
					   R"(</CoordinateFrame></Properties></Item>)";
			}
			for (size_t part = 0; part < parts; part++) {
				out << R"(<Item class="Part" referent="P)" << part
					<< R"("><Properties><string name="Name">Block)" << part
					<< "</string></Properties></Item>";
			}
			out << R"(<Item class="NoSuchRobloxClass" referent="X"><Properties><string name="Name">Odd</string>)"
				   R"(</Properties></Item></Item></roblox>)";
			return path;
		}
	};

	size_t WorldCount(const studio::Editor &editor) {
		return editor.Universe->Worlds().size();
	}
}

TEST_CASE("a roblox place is analysed and imported by a worker", "[studio][robloximport][job]") {
	// With no workers the frame does the work itself, and the result is the same.
	const int workers = GENERATE(0, 3);
	if (workers > 0) engine::parallel::Jobs::Start(static_cast<unsigned>(workers));
	struct Pool {
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	} pool;
	const Scratch scratch;
	const auto place = scratch.Place("Tycoon", 2000, true);
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	const auto open = editor.Universe->Create({.Name = Name("Tycoon")});
	editor.Active = open;

	CHECK_FALSE(Probe::Import(editor));
	REQUIRE(Probe::Analyse(editor, place));
	CHECK(Probe::Running(editor));
	CHECK_FALSE(Probe::Analyse(editor, place));
	REQUIRE(Probe::Finish(editor));
	CHECK(Probe::Status(editor) == "analysis complete");
	CHECK(Probe::Analysis(editor).Instances == 2003);
	REQUIRE(Probe::Analysis(editor).MissingClasses.size() == 1);
	CHECK(Probe::Analysis(editor).MissingClasses.front().ClassName == "NoSuchRobloxClass");

	// Another class choice is analysed off the frame too, from the same model.
	REQUIRE(Probe::AskAgain(editor, {{"NoSuchRobloxClass", "Model"}}));
	REQUIRE(Probe::Finish(editor));
	CHECK(Probe::Analysis(editor).MissingClasses.empty());

	// The open world is untouched until the place is there whole, under a free name.
	REQUIRE(Probe::Import(editor));
	CHECK(WorldCount(editor) == 1);
	REQUIRE(Probe::Finish(editor));
	REQUIRE(WorldCount(editor) == 2);
	const auto imported = editor.Universe->Find(Name("Tycoon 2"));
	REQUIRE(imported.IsValid());
	CHECK(Probe::Active(editor) == open);
	Probe::Activate(editor);
	CHECK(Probe::Active(editor) == imported);
	CHECK(Probe::Eye(editor) == engine::core::Vector3{12.0f, 34.0f, 56.0f});
	size_t parts = 0;
	REQUIRE(editor.Universe->Enter(imported, [&](Store &store) {
		const Entity workspace = store.FindFirstRoot("Workspace");
		REQUIRE(workspace != engine::ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(workspace, "Block1999") != engine::ecs::NULL_ENTITY);
		CHECK(store.FindFirstRoot("Lighting") != engine::ecs::NULL_ENTITY);
		store.Each<const engine::scene::Transform, const engine::scene::Bounds>(
			[&](Entity, const engine::scene::Transform &, const engine::scene::Bounds &) { parts++; }
		);
	}) == engine::world::WorldStatus::Ok);
	CHECK(parts >= 2000);

	// What a first frame does once is done already, so drawing it walks nothing.
	REQUIRE(editor.Universe->Enter(imported, [&](Store &store) {
		const auto inside = engine::ecs::Components::Of<engine::scene::InsideWorld>();
		const auto rendered = engine::ecs::Components::Of<engine::scene::Rendered>();
		CHECK(store.CountMatching<engine::scene::InsideWorld>() >= 2000);
		CHECK(store.CountMatching<engine::scene::Rendered>() >= 2000);
		CHECK(client::ContentRowsRead(store) >= 2000);
		const uint64_t insideBefore = store.ComponentMutationVersion(inside);
		const uint64_t renderedBefore = store.ComponentMutationVersion(rendered);
		const uint64_t read = client::ContentRowsRead(store);
		REQUIRE(client::SettlePresentation(store));
		CHECK(store.ComponentMutationVersion(inside) < insideBefore + 100);
		CHECK(store.ComponentMutationVersion(rendered) < renderedBefore + 100);
		CHECK(client::ContentRowsRead(store) < read + 100);
	}) == engine::world::WorldStatus::Ok);
}

TEST_CASE("a stopped or failed roblox import leaves nothing behind", "[studio][robloximport][job]") {
	engine::parallel::Jobs::Start(3);
	struct Pool {
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	} pool;
	const Scratch scratch;
	auto editor = std::make_unique<studio::Editor>();
	editor->Universe = std::make_unique<engine::world::Universe>();
	editor->Active = editor->Universe->Create({.Name = Name("open")});

	REQUIRE(Probe::Analyse(*editor, scratch.Root / "missing.rbxl"));
	REQUIRE(Probe::Finish(*editor));
	CHECK(Probe::Status(*editor).find("could not open") == 0);
	{ std::ofstream(scratch.Root / "broken.rbxl") << "<roblox!not a place"; }
	REQUIRE(Probe::Analyse(*editor, scratch.Root / "broken.rbxl"));
	REQUIRE(Probe::Finish(*editor));
	CHECK_FALSE(Probe::Status(*editor).empty());
	CHECK_FALSE(Probe::HasModel(*editor));

	const auto place = scratch.Place("Large", 20000, false);
	REQUIRE(Probe::Analyse(*editor, place));
	Probe::Cancel(*editor);
	REQUIRE(Probe::Finish(*editor));
	CHECK(Probe::Status(*editor) == "stopped, nothing was imported");
	CHECK_FALSE(Probe::HasModel(*editor));

	// Stopped by the button, then by another game being opened.
	REQUIRE(Probe::Analyse(*editor, place));
	REQUIRE(Probe::Finish(*editor));
	REQUIRE(Probe::HasModel(*editor));
	REQUIRE(Probe::Import(*editor));
	Probe::Cancel(*editor);
	REQUIRE(Probe::Finish(*editor));
	CHECK(WorldCount(*editor) == 1);
	REQUIRE(Probe::Import(*editor));
	Probe::Forget(*editor);
	REQUIRE(Probe::Finish(*editor));
	CHECK(WorldCount(*editor) == 1);
	CHECK(Probe::Status(*editor) == "stopped, nothing was imported");

	// And it can be done after all.
	REQUIRE(Probe::Import(*editor));
	REQUIRE(Probe::Finish(*editor));
	CHECK(WorldCount(*editor) == 2);

	// Closing the editor does not wait for work to finish by itself.
	REQUIRE(Probe::Analyse(*editor, place));
	editor.reset();
}

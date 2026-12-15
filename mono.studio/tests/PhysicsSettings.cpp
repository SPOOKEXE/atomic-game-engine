// The Physics Settings panel driven through a backend-free ImGui frame: the
// clicks a person makes, the world they change, undo, redo and the saved file.

#include "PanelPicture.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/SurfaceTable.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.physics_settings")
TEST_DEPENDS("engine.scene.collisiongroups")
TEST_DEPENDS("studio.commands")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::Collider;

namespace studio {
	struct PhysicsPanelProbe {
		static void Open(Editor &editor, engine::world::WorldId world) {
			editor.Active = world;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.ShowPhysicsSettings = true;
		}
		static void Draw(Editor &editor) {
			editor.DrawPhysicsSettings();
		}
		static CommandLog &Log(Editor &editor) {
			return *editor.Commands;
		}
		static void OpenProfiler(Editor &editor, engine::world::WorldId world) {
			editor.Active = world;
			editor.ShowPhysicsSolver = true;
		}
		static void DrawProfiler(Editor &editor) {
			editor.DrawPhysicsSolver();
		}
	};
}

using studio::PhysicsPanelProbe;

namespace {
	struct PanelJobs {
		PanelJobs() {
			engine::parallel::Jobs::Start(1);
		}
		~PanelJobs() {
			engine::parallel::Jobs::Stop();
		}
	};

	void Type(const auto &draw, ImVec2 at, const std::string &text) {
		panelpicture::Click(draw, at);
		ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_A, true);
		panelpicture::Frame(draw, at);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_A, false);
		ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
		panelpicture::Frame(draw, at);
		ImGui::GetIO().AddInputCharactersUTF8(text.c_str());
		panelpicture::Frame(draw, at);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
		panelpicture::Frame(draw, at);
		ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
		panelpicture::Frame(draw);
	}
}

TEST_CASE("the collision group matrix edits the world and undoes", "[studio][physics]") {
	PanelJobs jobs;
	panelpicture::Context context({760.0f, 320.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	const auto world = editor.Universe->Create({.Name = Name("studio.physics-settings")});
	PhysicsPanelProbe::Open(editor, world);

	Entity ball;
	Entity ghost;
	editor.Universe->Enter(world, [&](Store &store) {
		engine::scene::InstallServices(store);
		ball = store.CreateInstance(engine::scene::PartClass(), "Ball");
		ghost = store.CreateInstance(engine::scene::PartClass(), "Ghost");
		for (const char *name : {"Characters", "Projectiles", "Triggers"})
			REQUIRE(
				engine::scene::RegisterCollisionGroup(store, name) == engine::scene::CollisionGroupStatus::Ok
			);
		for (const Entity part : {ball, ghost})
			REQUIRE(
				engine::scene::SetCollisionGroup(
					engine::scene::CollisionGroupsOf(store),
					*store.GetMutable<Collider>(part),
					Name("Projectiles")
				) == engine::scene::CollisionGroupStatus::Ok
			);
		// A mask of its own, which a group edit leaves alone.
		store.GetMutable<Collider>(ghost)->Mask = engine::spatial::LayerMask(0);
	});

	const auto draw = [&] { PhysicsPanelProbe::Draw(editor); };
	const auto groups = [&] {
		engine::spatial::CollisionGroups held;
		editor.Universe->Enter(world, [&](Store &store) { held = engine::scene::CollisionGroupsOf(store); });
		return held;
	};
	const auto collider = [&](Entity part) {
		Collider held;
		editor.Universe->Enter(world, [&](Store &store) { held = *store.Get<Collider>(part); });
		return held;
	};
	const auto cell = [&](int column, int rowsFromEnd, int count) {
		// A table settles its header and column sizes over its first frames.
		for (int settle = 0; settle < 3; settle++)
			for (int settle = 0; settle < 3; settle++)
				panelpicture::Frame(draw);
		const ImGuiTable *table = panelpicture::TableOf(3 + count);
		REQUIRE(table != nullptr);
		return panelpicture::CellOf(*table, column, rowsFromEnd);
	};

	// Characters against Projectiles: one click, and the part's mask follows.
	const Collider before = collider(ball);
	panelpicture::Click(draw, cell(3 + 2, 2, 4));
	panelpicture::SavePanelPicture("physics-groups");
	CHECK_FALSE(groups().Collidable(Name("Characters"), Name("Projectiles")));
	CHECK(groups().Collidable(Name("Characters"), Name("Triggers")));
	CHECK(collider(ball).Mask != before.Mask);
	CHECK(collider(ghost).Mask.Bits == 0);

	// Remove Projectiles. Both parts move to Default.
	panelpicture::Click(draw, cell(2, 1, 4));
	CHECK(groups().Count() == 3);
	CHECK(collider(ball).Layer == engine::spatial::LayerMask::Only(0));
	CHECK(collider(ghost).Layer == engine::spatial::LayerMask::Only(0));

	// Undo gives the group, its matrix row and each part's own bits back.
	studio::CommandLog &log = PhysicsPanelProbe::Log(editor);
	REQUIRE(log.Undo());
	CHECK_FALSE(groups().Collidable(Name("Characters"), Name("Projectiles")));
	CHECK(collider(ball).Layer == before.Layer);
	CHECK(collider(ghost).Layer == before.Layer);
	CHECK(collider(ghost).Mask.Bits == 0);
	REQUIRE(log.Undo());
	CHECK(collider(ball).Mask == before.Mask);
	REQUIRE(log.Redo());
	REQUIRE(log.Redo());
	CHECK(groups().Count() == 3);
	CHECK(collider(ball).Layer == engine::spatial::LayerMask::Only(0));
	REQUIRE(log.Undo());

	// Rename in place, refused onto a name that is taken.
	Type(draw, cell(0, 1, 4), "Shots");
	CHECK(groups().IndexOf(Name("Projectiles")) == engine::spatial::NO_GROUP);
	CHECK_FALSE(groups().Collidable(Name("Characters"), Name("Shots")));
	const auto renamed = groups();
	Type(draw, cell(0, 1, 4), "Triggers");
	CHECK(groups() == renamed);

	// What a save writes, a fresh world reads.
	std::string error;
	const std::string saved = engine::game::WriteWorldDocument(*editor.Universe, world, error);
	REQUIRE(editor.Universe->Destroy(world) == engine::world::WorldStatus::Ok);
	const auto opened = engine::game::ReadWorldDocument(*editor.Universe, saved, Name{}, error);
	INFO(error);
	REQUIRE(opened.IsValid());
	editor.Universe->Enter(opened, [&](Store &store) {
		CHECK(engine::scene::CollisionGroupsOf(store) == renamed);
	});
}

TEST_CASE("surfaces and contact rules are edited in their tabs", "[studio][physics]") {
	PanelJobs jobs;
	panelpicture::Context context({1400.0f, 320.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	const auto world = editor.Universe->Create({.Name = Name("studio.physics-surfaces")});
	PhysicsPanelProbe::Open(editor, world);
	editor.Universe->Enter(world, [](Store &store) { engine::scene::InstallServices(store); });

	const auto draw = [&] {
		PhysicsPanelProbe::Draw(editor);
		ImGui::SetWindowSize("Physics Settings", ImGui::GetIO().DisplaySize);
	};
	const auto surfaces = [&] {
		engine::scene::SurfaceTable held;
		editor.Universe->Enter(world, [&](Store &store) {
			if (const auto *table = store.Resource<engine::scene::SurfaceTable>()) held = *table;
		});
		return held;
	};
	const auto cell = [&](int columns, int column) {
		for (int settle = 0; settle < 3; settle++)
			panelpicture::Frame(draw);
		const ImGuiTable *table = panelpicture::TableOf(columns);
		REQUIRE(table != nullptr);
		return panelpicture::CellOf(*table, column, 0);
	};
	const auto open = [&](const char *tab) {
		for (int settle = 0; settle < 3; settle++)
			panelpicture::Frame(draw);
		panelpicture::Click(draw, panelpicture::TabAt(tab));
		panelpicture::Frame(draw);
	};

	open("Surfaces");
	Type(draw, panelpicture::BelowTabs(), "Ice");
	REQUIRE(surfaces().Rows.size() == 1);
	CHECK(surfaces().Rows[0].Material == Name("Ice"));
	const float friction = surfaces().Rows[0].Properties.Friction;

	// One drag is one step, however many frames it lasts.
	ImVec2 at = cell(13, 2);
	panelpicture::Frame(draw, at);
	panelpicture::Frame(draw, at, true);
	for (int step = 0; step < 6; step++) {
		at.x += 10.0f;
		panelpicture::Frame(draw, at, true);
	}
	CHECK(surfaces().Rows[0].Properties.Friction == friction);
	panelpicture::Frame(draw, at);
	panelpicture::Frame(draw);
	const float dragged = surfaces().Rows[0].Properties.Friction;
	CHECK(dragged > friction);
	panelpicture::SavePanelPicture("physics-surfaces");
	studio::CommandLog &log = PhysicsPanelProbe::Log(editor);
	REQUIRE(log.Undo());
	CHECK(surfaces().Rows[0].Properties.Friction == friction);
	REQUIRE(log.Redo());
	CHECK(surfaces().Rows[0].Properties.Friction == dragged);

	// A rule for everything against Ice, then switched off.
	open("Contact Rules");
	panelpicture::Click(draw, panelpicture::BelowTabs());
	REQUIRE(surfaces().Rules.size() == 1);
	CHECK(surfaces().Rules[0].Second == Name("Ice"));
	CHECK(surfaces().Rules[0].Enabled);
	panelpicture::Click(draw, cell(8, 5));
	CHECK_FALSE(surfaces().Rules[0].Enabled);
	panelpicture::SavePanelPicture("physics-rules");

	// Renaming the surface takes its rule along.
	open("Surfaces");
	Type(draw, cell(13, 0), "Frost");
	CHECK(surfaces().Rows[0].Material == Name("Frost"));
	CHECK(surfaces().Rules[0].Second == Name("Frost"));
	REQUIRE(log.Undo());
	CHECK(surfaces().Rules[0].Second == Name("Ice"));
	panelpicture::Click(draw, cell(13, 12));
	CHECK(surfaces().Rows.empty());
}

TEST_CASE(
	"the profiler's live tabs list a world's problems and select what is clicked", "[studio][physics]"
) {
	PanelJobs jobs;
	panelpicture::Context context({900.0f, 360.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	const auto world = editor.Universe->Create({.Name = Name("studio.physics-profiler")});
	PhysicsPanelProbe::OpenProfiler(editor, world);
	Entity weld;
	editor.Universe->Enter(world, [&](Store &store) {
		const Entity workspace = engine::scene::InstallServices(store);
		weld = store.CreateInstance(engine::ecs::Classes::Find(Name("WeldConstraint")), "Unfinished");
		REQUIRE(store.SetParent(weld, workspace));
	});

	const auto draw = [&] { PhysicsPanelProbe::DrawProfiler(editor); };
	// The tab bar settles its tab widths over its first frames.
	for (int settle = 0; settle < 3; settle++)
		panelpicture::Frame(draw);
	panelpicture::Click(draw, panelpicture::TabAt("Problems"));
	for (int settle = 0; settle < 3; settle++)
		panelpicture::Frame(draw);
	panelpicture::SavePanelPicture("physics-problems");
	const ImGuiTable *table = panelpicture::TableOf(2);
	REQUIRE(table != nullptr);
	CHECK_FALSE(editor.IsSelected(weld));
	panelpicture::Click(draw, panelpicture::CellOf(*table, 0, 0));
	CHECK(editor.IsSelected(weld));

	// The other tabs draw an empty world without complaint.
	for (const char *tab : {"Contacts", "Joints", "Destruction"}) {
		panelpicture::Click(draw, panelpicture::TabAt(tab));
		panelpicture::Frame(draw);
	}
}

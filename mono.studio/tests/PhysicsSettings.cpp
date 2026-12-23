// The Physics Settings panel driven through a backend-free ImGui frame: the
// clicks a person makes, the world they change, undo, redo and the saved file.

#include "PanelPicture.hpp"
#include "PhysicsInspection.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <studio/Projection.hpp>

TEST_SUITE_ID("studio.physics_settings")
TEST_DEPENDS("engine.scene.collisiongroups")
TEST_DEPENDS("studio.commands")

using engine::core::Name;
using engine::core::Vector3;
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

		// A panel showing `world` from `eye`, filling the frame, with the joint
		// handles on.
		static void OpenViewport(Editor &editor, engine::world::WorldId world, Vector3 eye) {
			editor.RegisterOperators();
			editor.Active = world;
			editor.SelectionWorld = world;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			editor.ShowPhysicsJoints = true;
			auto &slot = editor.Overlays[0];
			slot.Presented = true;
			slot.PresentedWorld = world;
			slot.PresentedFrame = engine::core::CFrame(eye);
			slot.PresentedLens.FieldOfViewRadians = 1.0f;
			slot.Width = ImGui::GetIO().DisplaySize.x;
			slot.Height = ImGui::GetIO().DisplaySize.y;
			slot.Drawn = true;
		}
		// The whole overlay pass, as a frame runs it, clicks included.
		static void DrawViewport(Editor &editor) {
			auto &slot = editor.Overlays[0];
			slot.List = ImGui::GetBackgroundDrawList();
			editor.DrawViewportOverlays();
		}
		static ImVec2 OnScreen(Editor &editor, Vector3 at) {
			glm::vec2 point{};
			REQUIRE(editor.ProjectionFor(0).WorldToPanel(at, point));
			return {point.x, point.y};
		}
		static void DrawMenuBar(Editor &editor) {
			editor.DrawMenuBar();
		}
		static void Select(Editor &editor, engine::world::WorldId world, std::vector<Entity> chosen) {
			editor.SelectionWorld = world;
			editor.Selection = std::move(chosen);
		}
		static std::vector<Entity> Selected(const Editor &editor) {
			return editor.Selection;
		}
		static bool Dragging(const Editor &editor) {
			return editor.HandleDrag.Handle >= 0;
		}
		static void HideJoints(Editor &editor) {
			editor.ShowPhysicsJoints = false;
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

namespace {
	// Two anchored parts in a world a viewport looks at.
	struct Bench {
		PanelJobs Jobs;
		panelpicture::Context Gui{{1280.0f, 720.0f}};
		studio::Editor Editor;
		engine::world::WorldId World;
		Entity Left;
		Entity Right;

		Bench() {
			engine::scene::RegisterSceneComponents();
			engine::scene::RegisterSceneClasses();
			Editor.Universe = std::make_unique<engine::world::Universe>();
			World = Editor.Universe->Create({.Name = Name("studio.physics-handles")});
			Editor.Universe->Enter(World, [&](Store &store) {
				const Entity workspace = engine::scene::InstallServices(store);
				for (const float x : {-2.0f, 2.0f}) {
					const Entity part = engine::scene::MakePart(
						store,
						{.Frame = engine::core::CFrame(Vector3{x, 0, 0}),
						 .Size = {1, 1, 1},
						 .Simulated = false}
					);
					REQUIRE(store.SetParent(part, workspace));
					(x < 0 ? Left : Right) = part;
				}
			});
			PhysicsPanelProbe::OpenViewport(Editor, World, {0, 0, 8});
		}

		template <class T> T Read(Entity instance) {
			T value;
			Editor.Universe->Enter(World, [&](Store &store) { value = *store.Get<T>(instance); });
			return value;
		}
		// The instances directly under a part, by class name.
		std::vector<Entity> Under(Entity part, const char *klass) {
			std::vector<Entity> found;
			Editor.Universe->Enter(World, [&](Store &store) {
				const auto wanted = engine::ecs::Classes::Find(Name(klass));
				store.EachChild(part, [&](Entity child) {
					if (store.IsA(child, wanted)) found.push_back(child);
				});
			});
			return found;
		}
		Vector3 At(Entity attachment) {
			Vector3 at;
			Editor.Universe->Enter(World, [&](Store &store) {
				at = engine::scene::ResolveAttachment(store, attachment).Position;
			});
			return at;
		}

		void Viewport(ImVec2 mouse, bool down) {
			panelpicture::Frame([&] { PhysicsPanelProbe::DrawViewport(Editor); }, mouse, down);
		}
		// Presses on a point, moves over several frames and lets go.
		void Drag(ImVec2 from, ImVec2 to) {
			Viewport(from, false);
			Viewport(from, false);
			Viewport(from, true);
			REQUIRE(PhysicsPanelProbe::Dragging(Editor));
			for (int step = 1; step <= 4; step++)
				Viewport(
					{from.x + (to.x - from.x) * step / 4.0f, from.y + (to.y - from.y) * step / 4.0f}, true
				);
			Viewport(to, false);
			REQUIRE_FALSE(PhysicsPanelProbe::Dragging(Editor));
		}

		void Menu(ImVec2 mouse, bool down = false) {
			panelpicture::Frame([&] { PhysicsPanelProbe::DrawMenuBar(Editor); }, mouse, down);
		}
		static ImGuiWindow *Open(const char *name) {
			ImGuiWindow *window = ImGui::FindWindowByName(name);
			// Dropdowns on one level share an id, and only the name tells them apart.
			return window != nullptr && window->Active && std::string(window->Name) == name ? window
																							: nullptr;
		}
		// Opens a dropdown: presses the first one, then slides along the bar.
		ImGuiWindow *OpenMenu(const char *name) {
			const std::string id = std::string(name) + "###Menu_00";
			Menu({15.0f, 10.0f});
			Menu({15.0f, 10.0f}, true);
			Menu({15.0f, 10.0f});
			for (float x = 15.0f; x < 500.0f && Open(id.c_str()) == nullptr; x += 6.0f)
				Menu({x, 10.0f});
			Menu(ImGui::GetIO().MousePos);
			REQUIRE(Open(id.c_str()) != nullptr);
			return Open(id.c_str());
		}
		void Press(ImVec2 at) {
			Menu(at);
			Menu(at);
			Menu(at, true);
			Menu(at);
			Menu({-1.0f, -1.0f});
		}
		static ImVec2 Row(const ImGuiWindow &menu, int row) {
			return {
				menu.Pos.x + 30.0f,
				menu.Pos.y + menu.WindowPadding.y + ImGui::GetTextLineHeightWithSpacing() * (row + 0.5f)
			};
		}
		void Undo() {
			Press(Row(*OpenMenu("Edit"), 0));
		}
		void Redo() {
			Press(Row(*OpenMenu("Edit"), 1));
		}
		// Insert > Constraint > the `row`th class.
		void Connect(int row) {
			const ImGuiWindow *insert = OpenMenu("Insert");
			const float bottom = insert->Pos.y + insert->Size.y;
			const float x = insert->Pos.x + 30.0f;
			for (float y = insert->Pos.y + 8.0f; y < bottom && Open("Constraint###Menu_01") == nullptr;
				 y += 6.0f)
				Menu({x, y});
			const ImGuiWindow *submenu = Open("Constraint###Menu_01");
			panelpicture::SavePanelPicture("physics-connect-menu");
			REQUIRE(submenu != nullptr);
			Menu({x, ImGui::GetIO().MousePos.y});
			Press(Row(*submenu, row));
		}
	};
}

TEST_CASE(
	"Insert > Constraint joins two parts in one undo step, and redo joins them again", "[studio][physics]"
) {
	Bench bench;
	studio::Editor &editor = bench.Editor;
	const auto &log = PhysicsPanelProbe::Log(editor);

	// With one part chosen the rows are off.
	PhysicsPanelProbe::Select(editor, bench.World, {bench.Left});
	bench.Connect(2);
	CHECK(bench.Under(bench.Left, "Constraint").empty());
	CHECK_FALSE(log.CanUndo());

	PhysicsPanelProbe::Select(editor, bench.World, {bench.Left, bench.Right});
	bench.Connect(1);
	const auto joined = [&] {
		const std::vector<Entity> joints = bench.Under(bench.Left, "HingeConstraint");
		const std::vector<Entity> near = bench.Under(bench.Left, "Attachment");
		const std::vector<Entity> far = bench.Under(bench.Right, "Attachment");
		REQUIRE(joints.size() == 1);
		REQUIRE(near.size() == 1);
		REQUIRE(far.size() == 1);
		const auto joint = bench.Read<engine::scene::Constraint>(joints[0]);
		CHECK(joint.Attachment0 == near[0]);
		CHECK(joint.Attachment1 == far[0]);
		CHECK(bench.At(near[0]).X == Catch::Approx(0.0f).margin(1e-5));
		CHECK(bench.At(far[0]).X == Catch::Approx(0.0f).margin(1e-5));
		return joints[0];
	};
	const Entity first = joined();
	CHECK(PhysicsPanelProbe::Selected(editor) == std::vector<Entity>{first});

	// One press takes the joint and both attachments away, and nothing is left
	// to undo. One more puts all three back, joined.
	bench.Undo();
	CHECK(bench.Under(bench.Left, "Instance").empty());
	CHECK(bench.Under(bench.Right, "Instance").empty());
	CHECK_FALSE(log.CanUndo());
	bench.Redo();
	(void)joined();
	CHECK_FALSE(log.CanRedo());

	// Twice round gives the same.
	bench.Undo();
	CHECK(bench.Under(bench.Right, "Instance").empty());
	bench.Redo();
	(void)joined();

	// A weld names the parts and makes nothing else.
	bench.Undo();
	PhysicsPanelProbe::Select(editor, bench.World, {bench.Left, bench.Right});
	bench.Connect(0);
	const auto welded = [&] {
		const std::vector<Entity> welds = bench.Under(bench.Left, "WeldConstraint");
		REQUIRE(welds.size() == 1);
		CHECK(bench.Under(bench.Left, "Attachment").empty());
		CHECK(bench.Read<engine::scene::WeldConstraint>(welds[0]).Part0 == bench.Left);
		CHECK(bench.Read<engine::scene::WeldConstraint>(welds[0]).Part1 == bench.Right);
	};
	welded();
	bench.Undo();
	CHECK(bench.Under(bench.Left, "Instance").empty());
	CHECK_FALSE(log.CanUndo());
	bench.Redo();
	welded();
}

TEST_CASE("dragging a joint's or an attachment's handle is one undo step", "[studio][physics]") {
	Bench bench;
	studio::Editor &editor = bench.Editor;
	const auto &log = PhysicsPanelProbe::Log(editor);
	PhysicsPanelProbe::Select(editor, bench.World, {bench.Left, bench.Right});
	bench.Connect(1);
	Entity joint = bench.Under(bench.Left, "HingeConstraint").at(0);
	const Entity anchor = bench.Under(bench.Left, "Attachment").at(0);

	const auto handle = [&](studio::HandleKind kind) {
		for (const studio::ConstraintHandle &each : studio::ConstraintHandles(
				 bench.Read<engine::scene::Constraint>(joint), engine::core::CFrame(bench.At(anchor))
			 ))
			if (each.Kind == kind) return each;
		FAIL("no such handle");
		return studio::ConstraintHandle{};
	};

	// The break load's handle hangs below the joint; half a metre down is more
	// than three decades.
	const studio::ConstraintHandle load = handle(studio::HandleKind::BreakForce);
	bench.Drag(
		PhysicsPanelProbe::OnScreen(editor, load.Position),
		PhysicsPanelProbe::OnScreen(editor, load.Position + load.Direction * 3.0f)
	);
	const float dragged = bench.Read<engine::scene::Constraint>(joint).BreakForce;
	CHECK(dragged == Catch::Approx(999.0f).epsilon(0.05f));
	// The press took the handle and chose nothing else.
	CHECK(PhysicsPanelProbe::Selected(editor) == std::vector<Entity>{joint});
	CHECK(log.NextUndo() == "Constraint Handle");

	bench.Undo();
	CHECK(bench.Read<engine::scene::Constraint>(joint).BreakForce == 0.0f);
	CHECK(log.NextUndo() == "Connect with HingeConstraint");
	bench.Redo();
	CHECK(bench.Read<engine::scene::Constraint>(joint).BreakForce == dragged);

	// Undoing the joint as well and redoing both puts the load on the rebuilt
	// joint, which still joins the rebuilt attachments.
	bench.Undo();
	bench.Undo();
	REQUIRE(bench.Under(bench.Left, "Instance").empty());
	bench.Redo();
	bench.Redo();
	joint = bench.Under(bench.Left, "HingeConstraint").at(0);
	const auto rebuilt = bench.Read<engine::scene::Constraint>(joint);
	CHECK(rebuilt.BreakForce == dragged);
	const Entity rebuiltAnchor = bench.Under(bench.Left, "Attachment").at(0);
	CHECK(rebuilt.Attachment0 == rebuiltAnchor);
	CHECK(rebuilt.Attachment1 == bench.Under(bench.Right, "Attachment").at(0));

	// An attachment's X arrow, a metre to the right.
	PhysicsPanelProbe::Select(editor, bench.World, {rebuiltAnchor});
	const Vector3 tip = studio::AttachmentHandles(engine::core::CFrame(bench.At(rebuiltAnchor)))[0].Position;
	bench.Drag(
		PhysicsPanelProbe::OnScreen(editor, tip), PhysicsPanelProbe::OnScreen(editor, tip + Vector3{1, 0, 0})
	);
	CHECK(bench.At(rebuiltAnchor).X == Catch::Approx(1.0f).margin(0.02));
	CHECK(bench.At(rebuiltAnchor).Y == Catch::Approx(0.0f).margin(1e-4));
	CHECK(log.NextUndo() == "Move Attachment");
	bench.Undo();
	CHECK(bench.At(rebuiltAnchor).X == Catch::Approx(0.0f).margin(1e-5));
	CHECK(log.NextUndo() == "Constraint Handle");
	bench.Redo();
	CHECK(bench.At(rebuiltAnchor).X == Catch::Approx(1.0f).margin(0.02));

	// A press that moves nothing is no edit.
	PhysicsPanelProbe::Select(editor, bench.World, {joint});
	const ImVec2 still = PhysicsPanelProbe::OnScreen(
		editor,
		studio::ConstraintHandles(
			bench.Read<engine::scene::Constraint>(joint), engine::core::CFrame(bench.At(rebuiltAnchor))
		)[0]
			.Position
	);
	bench.Drag(still, still);
	CHECK(log.NextUndo() == "Move Attachment");

	// Switching the view off mid-drag keeps what was dragged, as one step.
	bench.Viewport(still, false);
	bench.Viewport(still, true);
	bench.Viewport({still.x, still.y + 40.0f}, true);
	PhysicsPanelProbe::HideJoints(editor);
	bench.Viewport({still.x, still.y + 80.0f}, true);
	CHECK_FALSE(PhysicsPanelProbe::Dragging(editor));
	CHECK(bench.Read<engine::scene::Constraint>(joint).BreakForce > dragged);
	CHECK(log.NextUndo() == "Constraint Handle");
	bench.Undo();
	CHECK(bench.Read<engine::scene::Constraint>(joint).BreakForce == dragged);
}

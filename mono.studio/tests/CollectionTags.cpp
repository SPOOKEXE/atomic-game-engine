// The Collection Tags plugin that ships with Studio, loaded headless from the
// bundled plugin folder and driven through its own panel.

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/gui/Services.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <studio/Plugins.hpp>

TEST_SUITE_ID("studio.collection_tags")
TEST_DEPENDS("studio.plugins")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using studio::LoadedPlugin;

namespace {
	// A bundled folder holding a copy of the plugin, and a config root of its own.
	struct Install {
		std::filesystem::path Root;

		Install() {
			Root = std::filesystem::temp_directory_path() /
				   ("atomic-collection-tags-" + std::to_string(engine::parallel::CurrentProcessId()));
			std::filesystem::remove_all(Root);
			std::filesystem::create_directories(Root / "bundled");
			std::filesystem::copy(
				engine::testing::SourceRoot() / "mono.studio/plugins/collection-tags",
				Root / "bundled" / "collection-tags",
				std::filesystem::copy_options::recursive
			);
			studio::SetConfigRoot(Root / "config");
			studio::SetBundledPluginRoot(Root / "bundled");
		}

		~Install() {
			studio::SetBundledPluginRoot({});
			studio::SetConfigRoot({});
			std::filesystem::remove_all(Root);
		}
	};

	bool Run(LoadedPlugin &plugin, const std::string &source) {
		const bool ran = plugin.Vm->Run(source, "test");
		if (!ran) UNSCOPED_INFO(plugin.Vm->LastError());
		return ran;
	}

	// Finds the tag's row in the panel, so each check reads what a person sees.
	constexpr const char *PANEL = R"(
		local CollectionService = game:GetService('CollectionService')
		local Selection = game:GetService('Selection')
		local TagManager = require(plugin:FindFirstChild('TagManager'))
		local a = workspace:FindFirstChild('A')
		local b = workspace:FindFirstChild('B')
		local c = workspace:FindFirstChild('C')
		local function row(name)
			local widget = game:GetService('PluginGuiService'):FindFirstChild('CollectionTags', true)
			assert(widget, 'no widget')
			local found = widget:FindFirstChild('Root'):FindFirstChild('List'):FindFirstChild(name)
			assert(found, 'no row for ' .. name)
			return found
		end
	)";

	// An editor with a history, three parts in its workspace and the plugin
	// loaded, for the undo cases.
	struct Session {
		Install Installed;
		studio::Editor Editor;
		LoadedPlugin *Plugin = nullptr;

		Session() {
			engine::scene::EnsureClassTree();
			Editor.Universe = std::make_unique<engine::world::Universe>();
			Editor.Active = Editor.Universe->Create({.Name = Name("collection-tags-undo")});
			Editor.SelectionWorld = Editor.Active;
			Editor.Commands = std::make_unique<studio::CommandLog>(*Editor.Universe);
			Editor.Universe->Enter(Editor.Active, [](Store &store) {
				const Entity workspace = engine::scene::InstallServices(store);
				(void)engine::gui::InstallGuiServices(store);
				engine::physics::PreparePhysicsWorld(store);
				for (const char *name : {"A", "B", "C"})
					REQUIRE(
						store.SetParent(store.CreateInstance(engine::scene::PartClass(), name), workspace)
					);
			});
			Editor.LoadPlugins();
			REQUIRE(Editor.ScriptPlugins.size() == 1);
			Plugin = &Editor.ScriptPlugins.front();
			INFO(Plugin->Error);
			REQUIRE(Plugin->Running);
		}

		// Reads the scene being edited.
		template <class Body> void Read(Body &&body) {
			Editor.Universe->Enter(Editor.Active, [&](Store &store) {
				body(store, engine::scene::WorkspaceOf(store));
			});
		}
	};
}

TEST_CASE(
	"the bundled Collection Tags plugin tags the selection and keeps its colours in the place",
	"[studio][plugins][tags]"
) {
	engine::scene::EnsureClassTree();
	Install install;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("collection-tags")});
	editor.SelectionWorld = editor.Active;
	editor.Universe->Enter(editor.Active, [](Store &store) {
		const Entity workspace = engine::scene::InstallServices(store);
		(void)engine::gui::InstallGuiServices(store);
		// As `Editor::PrepareWorld` does, so the tooltip's raycast has an index.
		engine::physics::PreparePhysicsWorld(store);
		for (const char *name : {"A", "B", "C"})
			REQUIRE(store.SetParent(store.CreateInstance(engine::scene::PartClass(), name), workspace));
	});

	editor.LoadPlugins();
	REQUIRE(editor.ScriptPlugins.size() == 1);
	LoadedPlugin &plugin = editor.ScriptPlugins.front();
	INFO(plugin.Error);
	REQUIRE(plugin.Running);
	CHECK(plugin.Bundled);
	CHECK(plugin.Manifest.Id == "atomic.collection-tags");
	REQUIRE(plugin.Toolbars.size() == 1);
	REQUIRE(plugin.Toolbars.front().Buttons.size() == 1);
	REQUIRE(plugin.Widgets.size() == 1);
	CHECK_FALSE(plugin.Widgets.front().Open);
	// Its button joins Studio's View tab and its widget is a Windows menu row.
	CHECK(plugin.Toolbars.front().Tab == "atomic.default-studio/view");
	CHECK(plugin.Widgets.front().WindowsMenuSection == "General");

	// Opening it the way the Windows menu does lights the button on the next beat.
	const auto beat = [&] { editor.PumpPlugins(1.0f / 60.0f); };
	plugin.Widgets.front().Open = true;
	beat();
	CHECK(plugin.Toolbars.front().Buttons.front().Active);
	plugin.Widgets.front().Open = false;
	beat();
	CHECK_FALSE(plugin.Toolbars.front().Buttons.front().Active);

	// Its toolbar button opens the panel.
	REQUIRE(plugin.Vm->FireHostEvent(plugin.Toolbars.front().Buttons.front().Instance, "Click", {}));
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		assert(TagManager.Create('Door') == 'Door')
		Selection:Set({ a, b })
	)"));
	beat();

	// The row's box tags the whole selection, then shows a partial selection,
	// then takes the tag off everything selected.
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		local apply = row('Door'):FindFirstChild('Apply')
		assert(apply.Text == '', apply.Text)
		apply:EmulateClick()
		assert(CollectionService:HasTag(a, 'Door') and CollectionService:HasTag(b, 'Door'))
		assert(not CollectionService:HasTag(c, 'Door'))
	)"));
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		assert(row('Door'):FindFirstChild('Apply').Text == 'x')
		Selection:Set({ a, c })
	)"));
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		local apply = row('Door'):FindFirstChild('Apply')
		assert(apply.Text == '-', apply.Text)
		apply:EmulateClick()
		assert(CollectionService:HasTag(c, 'Door'))
		Selection:Set({ a, b, c })
	)"));
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		local apply = row('Door'):FindFirstChild('Apply')
		assert(apply.Text == 'x', apply.Text)
		apply:EmulateClick()
		for _, part in { a, b, c } do
			assert(not CollectionService:HasTag(part, 'Door'))
		end
		assert(TagManager.Apply({ b }, 'Door', true) == 1)
		TagManager.Set('Door', 'Color', Color3.fromRGB(10, 200, 30))
		TagManager.Set('Door', 'DrawType', 'Sphere')
	)"));
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		local swatch = row('Door'):FindFirstChild('Visible')
		assert(swatch.BackgroundColor3:ToHex() == '0ac81e', swatch.BackgroundColor3:ToHex())
		local drawn = plugin:FindFirstChild('Adornments'):GetChildren()
		assert(#drawn == 1 and drawn[1]:IsA('SphereHandleAdornment'), #drawn)
	)"));

	// The Highlight draw type is one real Highlight over the carrier, depth
	// tested while the tag is not drawn on top.
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		TagManager.Set('Door', 'DrawType', 'Highlight')
	)"));
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		local drawn = plugin:FindFirstChild('Adornments'):GetChildren()
		assert(#drawn == 1 and drawn[1]:IsA('Highlight'), #drawn)
		assert(drawn[1].Adornee == b)
		assert(drawn[1].FillColor:ToHex() == '0ac81e', drawn[1].FillColor:ToHex())
		assert(drawn[1].DepthMode == Enum.HighlightDepthMode.Occluded, tostring(drawn[1].DepthMode))
		TagManager.Set('Door', 'DrawType', 'Sphere')
	)"));
	beat();

	// A tag starting with "." stays out of the list until Hidden is on.
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		assert(CollectionService:AddTag(a, '.internal'))
		assert(CollectionService:AddTag(a, 'Door'))
	)"));
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		local root = row('Door').Parent.Parent
		assert(root:FindFirstChild('List'):FindFirstChild('.internal') == nil)
		root:FindFirstChild('Hidden'):EmulateClick()
	)"));
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		row('.internal').Parent.Parent:FindFirstChild('Hidden'):EmulateClick()
	)"));
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		assert(row('Door').Parent:FindFirstChild('.internal') == nil)
	)"));

	// A row's right-click menu draws the tag another way.
	REQUIRE(Run(plugin, std::string(PANEL) + "row('Door'):FindFirstChild('Name'):VirtualRightClick()"));
	REQUIRE(plugin.Showing.Token != 0);
	const auto actionNamed = [&](std::string_view id) {
		for (const auto &action : plugin.Actions)
			if (action.Id == id) return action.Instance;
		return NULL_ENTITY;
	};
	const Entity drawBox = actionNamed("CollectionTags.DrawBox");
	REQUIRE(drawBox != NULL_ENTITY);
	plugin.Showing.Chosen = drawBox;
	plugin.Showing.Closed = true;
	beat();
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		assert(TagManager.Get('Door').DrawType == 'Box', TagManager.Get('Door').DrawType)
	)"));

	// The pointer over the edit view: Studio writes where it is and the eye
	// the panel drew, and the tooltip names the part under it and its shown
	// tags beside the pointer.
	editor.Universe->Enter(editor.Active, [](Store &store) {
		const Entity camera = engine::scene::EnsureWorldCamera(store);
		REQUIRE(camera != NULL_ENTITY);
		const Entity a = store.FindFirstChild(engine::scene::WorkspaceOf(store), "A");
		store.GetMutable<engine::scene::Transform>(a)->Frame =
			engine::core::CFrame(engine::core::Vector3{100, 0, 0});
		engine::scene::Camera lens;
		lens.FieldOfViewRadians = 70.0f * 3.14159265f / 180.0f;
		store.SetResource(
			engine::scene::PresentedView{
				camera,
				engine::core::CFrame(engine::core::Vector3{100, 0, 20}),
				lens,
				engine::core::Vector2{200, 100}
			}
		);
		engine::scene::InputState input;
		input.MousePosition = engine::core::Vector2{100, 50};
		input.MouseDelta = engine::core::Vector2{1, 0};
		store.SetResource(input);
	});
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		local gui = plugin:FindFirstChild('CollectionTagsTooltip')
		assert(gui and gui.Enabled, 'tooltip hidden')
		local window = gui:FindFirstChild('Window')
		local title = window:FindFirstChild('Title')
		assert(title.Text == 'A' and window:FindFirstChild('Class').Text == 'Part', title.Text)
		assert(window:FindFirstChild('Door') and window:FindFirstChild('.internal') == nil)
		assert(window.Position == UDim2.fromOffset(120, 50), tostring(window.Position))
	)"));
	// The beat delivered the motion, so the next one is quiet.
	editor.Universe->Enter(editor.Active, [](Store &store) {
		const auto *input = store.Resource<engine::scene::InputState>();
		REQUIRE(input != nullptr);
		CHECK(input->MouseDelta.X == 0.0f);
		// Motion over another panel arrives processed and hides it.
		auto *moved = store.ResourceMutable<engine::scene::InputState>();
		moved->PointerElsewhere = true;
		moved->MouseDelta = engine::core::Vector2{3, 0};
	});
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		assert(not plugin:FindFirstChild('CollectionTagsTooltip').Enabled)
		row('Door').Parent.Parent:FindFirstChild('Tips'):EmulateClick()
		assert(plugin:GetSetting('tooltip') == false)
	)"));

	// The settings live in the place: a document of ServerStorage carries the
	// Configuration, its colour and the tag on the part.
	std::string document;
	editor.Universe->Enter(editor.Active, [&](Store &store) {
		const Entity storage =
			engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ServerStorage")));
		REQUIRE(storage != NULL_ENTITY);
		const Entity list = store.FindFirstChild(storage, "TagList");
		REQUIRE(list != NULL_ENTITY);
		const Entity part = store.FindFirstChild(engine::scene::WorkspaceOf(store), "B");
		REQUIRE(store.SetParent(part, list));
		document = engine::game::WriteInstanceDocument(store, list);
	});
	REQUIRE_FALSE(document.empty());

	Store copy("collection-tags-copy");
	std::string error;
	const Entity list = engine::game::ReadInstanceDocument(copy, document, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(copy.Alive(list));
	const Entity config = copy.FindFirstChild(list, "Door");
	REQUIRE(config != NULL_ENTITY);
	CHECK(copy.IsA(config, engine::ecs::Classes::Find(Name("Configuration"))));
	engine::ecs::AttributeValue color;
	REQUIRE(engine::ecs::GetAttribute(copy, config, Name("Color"), color));
	REQUIRE(color.Type == engine::ecs::PropertyType::Color3);
	CHECK(color.Color3.ToHex() == "0ac81e");
	engine::ecs::AttributeValue draw;
	REQUIRE(engine::ecs::GetAttribute(copy, config, Name("DrawType"), draw));
	CHECK(draw.String == "Box");
	const Entity part = copy.FindFirstChild(list, "B");
	REQUIRE(part != NULL_ENTITY);
	CHECK(engine::scene::HasTag(copy, part, Name("Door")));

	// An installed plugin with the same id takes the bundled one's place.
	const auto installed = install.Root / "config" / "plugins" / "my-tags";
	std::filesystem::create_directories(installed);
	std::ofstream(installed / "plugin.json") << R"({"name":"My Tags","id":"atomic.collection-tags"})";
	std::ofstream(installed / "main.luau") << "local x = 1\n";
	editor.LoadPlugins();
	REQUIRE(editor.ScriptPlugins.size() == 1);
	CHECK_FALSE(editor.ScriptPlugins.front().Bundled);
	CHECK(editor.ScriptPlugins.front().Manifest.Name == "My Tags");
	CHECK(editor.ScriptPlugins.front().Shadows.filename() == "collection-tags");
}

TEST_CASE("a Collection Tags edit is one step of Studio's undo history", "[studio][plugins][tags][undo]") {
	Session session;
	LoadedPlugin &plugin = *session.Plugin;
	const auto beat = [&] { session.Editor.PumpPlugins(1.0f / 60.0f); };
	REQUIRE(plugin.Vm->FireHostEvent(plugin.Toolbars.front().Buttons.front().Instance, "Click", {}));
	beat();
	REQUIRE(Run(plugin, std::string(PANEL) + R"(
		assert(TagManager.Create('Door') == 'Door')
		Selection:Set({ a, b })
	)"));
	beat();
	const size_t created = session.Editor.Commands->Depth();
	REQUIRE(created > 0);
	REQUIRE(Run(plugin, std::string(PANEL) + "row('Door'):FindFirstChild('Apply'):EmulateClick()"));
	CHECK(session.Editor.Commands->NextUndo() == "Add Tag");

	const auto tagged = [&](const char *part) {
		bool carries = false;
		session.Read([&](Store &store, Entity workspace) {
			carries = engine::scene::HasTag(store, store.FindFirstChild(workspace, part), Name("Door"));
		});
		return carries;
	};
	const auto configured = [&] {
		bool found = false;
		session.Read([&](Store &store, Entity) {
			const Entity storage =
				engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ServerStorage")));
			const Entity list = store.FindFirstChild(storage, "TagList");
			found = list != NULL_ENTITY && store.FindFirstChild(list, "Door") != NULL_ENTITY;
		});
		return found;
	};
	REQUIRE(tagged("A"));
	REQUIRE(tagged("B"));
	REQUIRE(configured());

	// One undo takes the tag off both parts and leaves the tag's settings.
	session.Editor.UndoEdit();
	CHECK_FALSE(tagged("A"));
	CHECK_FALSE(tagged("B"));
	CHECK(configured());
	CHECK(session.Editor.Commands->Depth() == created);

	// The next one takes back the Create, settings and all.
	session.Editor.UndoEdit();
	CHECK_FALSE(configured());

	session.Editor.RedoEdit();
	CHECK(configured());
	session.Editor.RedoEdit();
	CHECK(tagged("A"));
	CHECK(tagged("B"));
	CHECK_FALSE(tagged("C"));
}

TEST_CASE(
	"a plugin's recording is one undo step, and a cancelled one is put back", "[studio][plugins][undo]"
) {
	Session session;
	LoadedPlugin &plugin = *session.Plugin;
	const size_t before = session.Editor.Commands->Depth();

	// A new folder, a part moved into it and renamed, and an attribute, as
	// one recording.
	REQUIRE(Run(plugin, R"(
		local ChangeHistoryService = game:GetService('ChangeHistoryService')
		local id = ChangeHistoryService:TryBeginRecording('Build', 'Build a folder')
		assert(id)
		local folder = Instance.new('Folder')
		folder.Name = 'Built'
		folder.Parent = workspace
		local a = workspace:FindFirstChild('A')
		a.Parent = folder
		a.Name = 'Moved'
		a:SetAttribute('Weight', 3)
		ChangeHistoryService:FinishRecording(id, Enum.FinishRecordingOperation.Commit)
	)"));
	REQUIRE(session.Editor.Commands->Depth() > before);
	CHECK(session.Editor.Commands->NextUndo() == "Build a folder");

	const auto built = [&](Store &store, Entity workspace) {
		const Entity folder = store.FindFirstChild(workspace, "Built");
		REQUIRE(folder != NULL_ENTITY);
		const Entity moved = store.FindFirstChild(folder, "Moved");
		REQUIRE(moved != NULL_ENTITY);
		engine::ecs::AttributeValue weight;
		REQUIRE(engine::ecs::GetAttribute(store, moved, Name("Weight"), weight));
		CHECK(weight.Double == 3.0);
	};
	session.Read(built);

	session.Editor.UndoEdit();
	CHECK(session.Editor.Commands->Depth() == before);
	session.Read([](Store &store, Entity workspace) {
		CHECK(store.FindFirstChild(workspace, "Built") == NULL_ENTITY);
		const Entity a = store.FindFirstChild(workspace, "A");
		REQUIRE(a != NULL_ENTITY);
		engine::ecs::AttributeValue weight;
		CHECK_FALSE(engine::ecs::GetAttribute(store, a, Name("Weight"), weight));
	});
	session.Editor.RedoEdit();
	session.Read(built);

	// A cancel puts back a destroy and a rename, and leaves no step.
	const size_t committed = session.Editor.Commands->Depth();
	REQUIRE(Run(plugin, R"(
		local ChangeHistoryService = game:GetService('ChangeHistoryService')
		local id = ChangeHistoryService:TryBeginRecording('Wreck')
		workspace:FindFirstChild('B'):Destroy()
		workspace:FindFirstChild('C').Name = 'Renamed'
		ChangeHistoryService:FinishRecording(id, Enum.FinishRecordingOperation.Cancel)
	)"));
	CHECK(session.Editor.Commands->Depth() == committed);
	CHECK_FALSE(session.Editor.Commands->CanRedo());
	session.Read([](Store &store, Entity workspace) {
		CHECK(store.FindFirstChild(workspace, "B") != NULL_ENTITY);
		CHECK(store.FindFirstChild(workspace, "C") != NULL_ENTITY);
		CHECK(store.FindFirstChild(workspace, "Renamed") == NULL_ENTITY);
	});
}

TEST_CASE("plugin writes between two waypoints are one undo step", "[studio][plugins][undo]") {
	Session session;
	LoadedPlugin &plugin = *session.Plugin;
	REQUIRE(Run(plugin, R"(
		local ChangeHistoryService = game:GetService('ChangeHistoryService')
		ChangeHistoryService:SetWaypoint('Before rename')
		workspace:FindFirstChild('A').Name = 'First'
		workspace:FindFirstChild('B').Name = 'Second'
		ChangeHistoryService:SetWaypoint('Rename')
	)"));
	CHECK(session.Editor.Commands->NextUndo() == "Rename");
	session.Editor.UndoEdit();
	session.Read([](Store &store, Entity workspace) {
		CHECK(store.FindFirstChild(workspace, "A") != NULL_ENTITY);
		CHECK(store.FindFirstChild(workspace, "B") != NULL_ENTITY);
	});
	CHECK_FALSE(session.Editor.Commands->CanUndo());
}

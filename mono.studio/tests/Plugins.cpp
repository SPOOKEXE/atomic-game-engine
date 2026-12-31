// Discovering, starting and beating the editor's plugins.
//
// **What is under test is the isolation.** A plugin system whose happy path
// works and whose failure path takes the editor with it is worse than no plugin
// system, because the failure arrives on somebody else's machine with a script
// nobody here wrote. So most of these cases install something broken and assert
// that the rest still run.
//
// The panel is not tested and does not need to be: it draws a list and a button,
// and what the button does is `LoadPlugins`, which is.

#include "../src/DataFactoryHost.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/control/Surface.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/Clock.hpp>
#include <engine/script/Host.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/DataFactory.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <imgui.h>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <studio/Plugins.hpp>
#include <thread>
#include <vector>

TEST_SUITE_ID("studio.plugins")
TEST_DEPENDS("engine.scripthost.scripting")

namespace studio {
	struct FactoryPluginProbe {
		// Applies the runs queued so far, as the next frame does.
		static void ApplyRuns(Editor &editor) {
			editor.ApplyPendingRunActions();
		}

		static void Step(Editor &editor, float frameSeconds) {
			editor.Simulate(frameSeconds);
		}
		static void
		PresentPreview(Editor &editor, engine::world::WorldId world, const std::function<void()> &present) {
			editor.PresentWithAnimationPreview(std::span(&world, 1), present);
		}
		static bool Start(Editor &editor) {
			return editor.StartDataFactoryHost();
		}
		static void Prepare(Editor &editor, engine::world::WorldId world) {
			editor.PrepareWorldIn(world);
		}
		static engine::world::DataFactorySession &Session(Editor &editor) {
			return *editor.FactoryHost->Session();
		}
		static void InstallTools(Editor &editor, engine::control::Surface &surface) {
			editor.FactoryHost->InstallTools({surface});
		}
		static void Open(Editor &editor, engine::world::WorldId world, Entity script) {
			editor.OpenScriptTab(world, script);
		}
		static void Close(Editor &editor, size_t index) {
			editor.CloseScriptTab(index);
		}
		static const std::vector<OpenScript> &Tabs(const Editor &editor) {
			return editor.Scripts;
		}
		static void SetDraft(Editor &editor, size_t index, std::string text) {
			editor.Scripts.at(index).Text = std::move(text);
			editor.Scripts.at(index).Modified = true;
		}
		static void PrepareHistory(Editor &editor) {
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
		}
		static void RecordCreate(Editor &editor, engine::world::WorldId world, Entity instance) {
			editor.Universe->Enter(world, [&](engine::ecs::Store &store) {
				editor.Commands->RecordCreate(store, world, instance, "Create instance");
			});
		}
		static bool CanUndo(const Editor &editor) {
			return editor.Commands->CanUndo();
		}
		static void Undo(Editor &editor) {
			editor.UndoEdit();
		}
		static bool CanRedo(const Editor &editor) {
			return editor.Commands->CanRedo();
		}
		static void Redo(Editor &editor) {
			editor.RedoEdit();
		}
		static void SetPlugins(Editor &editor, std::vector<PluginPresentation *> plugins) {
			editor.Plugins = std::move(plugins);
		}
	};
}

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using studio::BeatCppPlugins;
using studio::BeatPlugins;
using studio::BuiltinStudioPanel;
using studio::BuiltinStudioTool;
using studio::ClampPluginToolWidth;
using studio::ComposeToolbar;
using studio::DiscoverPlugins;
using studio::LoadedCppPlugin;
using studio::LoadedPlugin;
using studio::LoadToolbarPreferences;
using studio::MakeDefaultStudioPlugin;
using studio::ParsePluginManifest;
using studio::PLUGIN_FAULT_LIMIT;
using studio::PluginBindingLanguage;
using studio::PluginBindingRegistry;
using studio::PluginButton;
using studio::PluginControlKind;
using studio::PluginDock;
using studio::PluginGroupImageCache;
using studio::PluginManifest;
using studio::PluginRunTarget;
using studio::PluginToolbar;
using studio::PluginToolbarPlacement;
using studio::PluginToolbarTrack;
using studio::PluginWidget;
using studio::PluginWidgetLabel;
using studio::RegisterSelectionComponent;
using studio::SaveToolbarPreferences;
using studio::SELECTED_COMPONENT;
using studio::StartCppPlugins;
using studio::StartPlugins;
using studio::StopCppPlugins;
using studio::ToolbarItemPreference;
using studio::ToolbarPreferences;
using studio::ToolbarTabPreference;

namespace {
	// A plugins folder, written per case and removed after it. Named by process
	// and case, so two test runs at once never delete each other's files.
	struct Folder {
		std::filesystem::path Root;

		Folder() {
			static uint64_t cases = 0;
			Root = std::filesystem::temp_directory_path() /
				   ("atomic-studio-plugins-" + std::to_string(engine::parallel::CurrentProcessId()) + "-" +
					std::to_string(++cases));
			std::filesystem::remove_all(Root);
			std::filesystem::create_directories(Root);
			studio::SetConfigRoot(Root / "config");
		}

		~Folder() {
			studio::SetConfigRoot({});
			std::filesystem::remove_all(Root);
		}

		void Add(const std::string &folder, const char *manifest, const char *source) {
			std::filesystem::create_directories(Root / folder);

			std::ofstream out(Root / folder / "plugin.json");
			out << manifest;

			if (source != nullptr) {
				std::ofstream script(Root / folder / "main.luau");
				script << source;
			}
		}

		void
		AddWithMain(const std::string &folder, const char *manifest, const char *main, const char *source) {
			std::filesystem::create_directories(Root / folder);
			std::ofstream(Root / folder / "plugin.json") << manifest;
			std::ofstream(Root / folder / main) << source;
		}
	};

	const LoadedPlugin *Named(const std::vector<LoadedPlugin> &plugins, std::string_view name) {
		for (const LoadedPlugin &plugin : plugins) {
			if (plugin.Manifest.Name == name) {
				return &plugin;
			}
		}
		return nullptr;
	}

	std::vector<studio::ToolbarItemLocation> ItemsOf(const studio::ToolbarTabView &tab) {
		std::vector<studio::ToolbarItemLocation> items;
		for (const studio::ToolbarRowView &row : tab.Rows) {
			for (const studio::ToolbarCellView &cell : row.Cells) {
				items.insert(items.end(), cell.Items.begin(), cell.Items.end());
			}
		}
		return items;
	}

	studio::PluginPresentation Present(const studio::CppPluginDefinition &definition) {
		studio::PluginPresentation plugin;
		plugin.Manifest = definition.Manifest;
		plugin.Native = true;
		studio::CppPluginContext context;
		context.Presentation = &plugin;
		std::string error;
		plugin.Running = definition.Open(context, error);
		INFO(error);
		return plugin;
	}

	studio::PluginPresentation DefaultPresentation() {
		return Present(MakeDefaultStudioPlugin());
	}

	const studio::ToolbarTabView *TabWithId(const studio::ToolbarLayoutView &layout, const std::string &id) {
		for (const studio::ToolbarTabView &tab : layout.Tabs) {
			if (tab.Id == id) {
				return &tab;
			}
		}
		return nullptr;
	}
}

TEST_CASE("CanvasGroup image sources are copied once per renderer revision", "[studio][plugins]") {
	PluginGroupImageCache cache;
	const Name asset("test.plugin.group-image");
	constexpr uint64_t revision = 17;
	constexpr uintptr_t texture = 91;
	size_t copies = 0;

	auto resolve = [&] {
		cache.BeginRevision(revision);
		if (!cache.NeedsCopy(revision, texture, asset)) {
			return;
		}
		copies++;
		engine::assets::TextureData image;
		image.Width = 1;
		image.Height = 1;
		image.Pixels.resize(4);
		REQUIRE(cache.Store(texture, asset, std::move(image), PluginGroupImageCache::MAXIMUM_BYTES));
	};

	resolve();
	const size_t copiesBeforeUnchangedFrame = copies;
	resolve();
	CHECK(copies - copiesBeforeUnchangedFrame == 0);
	CHECK(copies == 1);

	cache.BeginRevision(revision + 1);
	CHECK(cache.NeedsCopy(revision + 1, texture, asset));
}

// --- the manifest --------------------------------------------------------------

TEST_CASE("a manifest needs a name and defaults the rest", "[studio][plugins]") {
	PluginManifest manifest;
	std::string error;

	REQUIRE(ParsePluginManifest(R"({"name": "Align"})", manifest, error));
	CHECK(manifest.Name == "Align");
	CHECK(manifest.Main == "main.luau");
	CHECK(manifest.Enabled);
	CHECK(manifest.Description.empty());

	CHECK_FALSE(ParsePluginManifest(R"({"description": "no name"})", manifest, error));
	CHECK_FALSE(error.empty());

	CHECK_FALSE(ParsePluginManifest(R"({"name": ""})", manifest, error));
	CHECK_FALSE(ParsePluginManifest("{ this is not json", manifest, error));
}

TEST_CASE("a manifest may raise its plugin's memory limit up to the ceiling", "[studio][plugins]") {
	PluginManifest manifest;
	std::string error;

	REQUIRE(ParsePluginManifest(R"({"name": "Small"})", manifest, error));
	CHECK(manifest.MemoryMegabytes == studio::PLUGIN_MEMORY_DEFAULT_MEGABYTES);
	REQUIRE(ParsePluginManifest(R"({"name": "Big", "memoryMegabytes": 256})", manifest, error));
	CHECK(manifest.MemoryMegabytes == 256u);

	CHECK_FALSE(ParsePluginManifest(R"({"name": "Huge", "memoryMegabytes": 4096})", manifest, error));
	CHECK_FALSE(ParsePluginManifest(R"({"name": "None", "memoryMegabytes": 0})", manifest, error));
	CHECK_FALSE(ParsePluginManifest(R"({"name": "Half", "memoryMegabytes": 1.5})", manifest, error));
}

TEST_CASE("a main that escapes its own folder is refused", "[studio][plugins]") {
	// **A manifest is a file somebody downloaded.** A `main` pointing outside
	// the plugin's folder is that file reading one it was never given.
	PluginManifest manifest;
	std::string error;

	CHECK_FALSE(ParsePluginManifest(R"({"name": "Bad", "main": "../../secrets"})", manifest, error));
	CHECK_FALSE(error.empty());

	CHECK_FALSE(ParsePluginManifest(R"({"name": "Bad", "main": "/etc/passwd"})", manifest, error));
	CHECK_FALSE(ParsePluginManifest(R"({"name": "Bad", "main": ""})", manifest, error));

	// Down is fine. It is only up that is refused.
	CHECK(ParsePluginManifest(R"({"name": "Fine", "main": "src/main.luau"})", manifest, error));
	CHECK(ParsePluginManifest(R"({"name": "Fine", "main": "a/../b/main.luau"})", manifest, error));
}

TEST_CASE("plugin run targets are explicit and default to Studio", "[studio][plugins]") {
	PluginManifest manifest;
	std::string error;

	REQUIRE(ParsePluginManifest(R"({"name":"Old"})", manifest, error));
	CHECK(studio::RunsIn(manifest.Runs, PluginRunTarget::Studio));
	CHECK_FALSE(studio::RunsIn(manifest.Runs, PluginRunTarget::PlaytestServer));
	CHECK_FALSE(studio::RunsIn(manifest.Runs, PluginRunTarget::PlaytestClient));

	REQUIRE(ParsePluginManifest(
		R"({"name":"Play","runs":["playtest-server","playtest-client"]})", manifest, error
	));
	CHECK_FALSE(studio::RunsIn(manifest.Runs, PluginRunTarget::Studio));
	CHECK(studio::RunsIn(manifest.Runs, PluginRunTarget::PlaytestServer));
	CHECK(studio::RunsIn(manifest.Runs, PluginRunTarget::PlaytestClient));

	CHECK_FALSE(ParsePluginManifest(R"({"name":"Bad","runs":[]})", manifest, error));
	CHECK(error.find("at least one") != std::string::npos);
	CHECK_FALSE(ParsePluginManifest(R"({"name":"Bad","runs":["shipping"]})", manifest, error));
	CHECK(error.find("unknown") != std::string::npos);
}

TEST_CASE("dynamic plugin bindings are collected with their owner", "[studio][plugins]") {
	PluginBindingRegistry registry;
	size_t changes = 0;
	registry.OnChanged([&] { changes++; });

	std::string error;
	auto owner = registry.OpenScope();
	REQUIRE(owner.Add(
		"Suite.Version",
		[](engine::script::HostArguments, engine::script::HostValue &result, std::string &) {
			result = engine::script::HostValue::Of(21.0);
			return true;
		},
		error
	));
	CHECK(changes == 1);
	CHECK(registry.Names(engine::script::Language::Luau) == std::vector<std::string>{"Suite.Version"});
	CHECK(registry.Names(engine::script::Language::JavaScript).empty());

	auto duplicate = registry.OpenScope();
	CHECK_FALSE(duplicate.Add("Suite.Version", [](auto, auto &, auto &) { return true; }, error));
	CHECK(error.find("already registered") != std::string::npos);

	engine::script::HostValue result;
	REQUIRE(registry.Call(engine::script::Language::Luau, "Suite.Version", {}, result, error));
	CHECK(result.AsNumber() == 21.0);

	owner.Close();
	CHECK(changes == 2);
	CHECK(registry.Names(engine::script::Language::Luau).empty());
	CHECK_FALSE(registry.Call(engine::script::Language::Luau, "Suite.Version", {}, result, error));
}

TEST_CASE("dynamic Studio bindings cannot hide built-in host calls", "[studio][plugins]") {
	PluginBindingRegistry studioRegistry;
	auto studioOwner = studioRegistry.OpenScope();
	std::string error;
	CHECK_FALSE(studioOwner.Add("Notify", [](auto, auto &, auto &) { return true; }, error));
	CHECK(error.find("built-in Studio host function") != std::string::npos);
	CHECK(studioRegistry.Names(engine::script::Language::Luau).empty());

	PluginBindingRegistry serverRegistry(PluginRunTarget::PlaytestServer);
	auto serverOwner = serverRegistry.OpenScope();
	REQUIRE(serverOwner.Add("Notify", [](auto, auto &, auto &) { return true; }, error));
	CHECK(serverRegistry.Names(engine::script::Language::Luau) == std::vector<std::string>{"Notify"});
	CHECK_FALSE(serverOwner.Add(
		"Bad.Language", [](auto, auto &, auto &) { return true; }, error, static_cast<uint8_t>(0x80)
	));
	CHECK(error.find("unknown script language") != std::string::npos);
}

TEST_CASE("Luau host tables gain and lose native plugin bindings", "[studio][plugins]") {
	class BindingSurface final : public engine::script::HostSurface {
	  public:
		explicit BindingSurface(PluginBindingRegistry &registry) : Registry(registry) {}

		std::string_view GlobalName() const override {
			return "plugin";
		}

		std::vector<std::string> Names() const override {
			return Registry.Names(engine::script::Language::Luau);
		}

		bool Call(
			std::string_view name,
			engine::script::HostArguments arguments,
			engine::script::HostValue &result,
			std::string &failure
		) override {
			return Registry.Call(engine::script::Language::Luau, name, arguments, result, failure);
		}

		PluginBindingRegistry &Registry;
	};

	engine::scene::EnsureClassTree();
	Store store("dynamic-luau-binding");
	PluginBindingRegistry registry;
	BindingSurface surface(registry);
	std::string error;
	auto owner = registry.OpenScope();
	REQUIRE(owner.Add(
		"Echo",
		[](engine::script::HostArguments arguments, engine::script::HostValue &result, std::string &) {
			result = engine::script::HostValue::Of(arguments[0].AsNumber() + 1.0);
			return true;
		},
		error
	));

	engine::script::RuntimeLimits limits;
	limits.Role.Studio = true;
	limits.Origin = engine::script::ScriptOrigin::Plugin;
	auto runtime = engine::script::MakeRuntime(store, engine::script::Language::Luau, limits);
	REQUIRE(runtime != nullptr);
	runtime->SetHost(&surface);
	REQUIRE(runtime->Run("assert(plugin.Echo(41) == 42)", "dynamic-add"));

	owner.Close();
	runtime->SetHost(&surface);
	INFO(runtime->LastError());
	CHECK(runtime->Run("assert(plugin.Echo == nil)", "dynamic-remove"));
}

TEST_CASE("native plugin close runs before its Luau bindings are collected", "[studio][plugins]") {
	Store store("native-plugin");
	PluginBindingRegistry registry;
	bool opened = false;
	bool closedWithBinding = false;
	size_t beats = 0;

	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Native Suite";
	definition.Manifest.Id = "test.native-suite";
	definition.Open = [&](studio::CppPluginContext &context, std::string &error) {
		opened = true;
		return context.Bindings->Add("Suite.Ping", [](auto, auto &, auto &) { return true; }, error);
	};
	definition.Heartbeat = [&](studio::CppPluginContext &, float, std::string &) {
		beats++;
		return true;
	};
	definition.Close = [&](studio::CppPluginContext &) {
		closedWithBinding = !registry.Names(engine::script::Language::Luau).empty();
	};

	std::vector<LoadedCppPlugin> plugins;
	StartCppPlugins(plugins, {definition}, store, registry);
	REQUIRE(plugins.size() == 1);
	CHECK(opened);
	CHECK(plugins.front().Native);
	CHECK(plugins.front().Running);
	CHECK(BeatCppPlugins(plugins, 1.0f / 60.0f) == 1);
	CHECK(beats == 1);

	StopCppPlugins(plugins);
	CHECK(closedWithBinding);
	CHECK(registry.Names(engine::script::Language::Luau).empty());
}

TEST_CASE("C++ plugin definitions register and unregister dynamically", "[studio][plugins]") {
	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Registered Native";
	definition.Manifest.Id = "test.registered-native";
	definition.Open = [](studio::CppPluginContext &, std::string &) { return true; };

	const uint64_t before = studio::CppPluginRegistryRevision();
	std::string error;
	studio::CppPluginDefinition invalid = definition;
	invalid.Manifest.Id = "test.invalid-native";
	invalid.Manifest.Runs = static_cast<studio::PluginRunTargets>(0x80);
	auto invalidRegistration = studio::RegisterCppPlugin(invalid, error);
	CHECK_FALSE(invalidRegistration.IsOpen());
	CHECK(error.find("unknown run target") != std::string::npos);

	auto registration = studio::RegisterCppPlugin(definition, error);
	INFO(error);
	REQUIRE(registration.IsOpen());
	CHECK(studio::CppPluginRegistryRevision() > before);
	const auto registered = studio::RegisteredCppPlugins();
	CHECK(std::any_of(registered.begin(), registered.end(), [](const auto &plugin) {
		return plugin.Manifest.Id == "test.registered-native";
	}));

	const uint64_t loaded = studio::CppPluginRegistryRevision();
	registration.Close();
	CHECK(studio::CppPluginRegistryRevision() > loaded);
	const auto removed = studio::RegisteredCppPlugins();
	CHECK(std::none_of(removed.begin(), removed.end(), [](const auto &plugin) {
		return plugin.Manifest.Id == "test.registered-native";
	}));
}

TEST_CASE("starting a factory run preserves another world's history", "[studio][plugins][factory]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	REQUIRE(studio::FactoryPluginProbe::Start(editor));
	auto &factory = studio::FactoryPluginProbe::Session(editor);
	const auto created = factory.CreateWorld(
		{.InstanceId = "factory-run-history", .Seed = 42, .TickRate = 60.0, .OperationId = "create"}
	);
	REQUIRE(created.Status == engine::world::DataFactoryStatus::Ok);
	const auto running = editor.Universe->Find(Name("factory-run-history"));
	const auto other = editor.Universe->Create({.Name = Name("other-history")});
	REQUIRE(running.IsValid());
	REQUIRE(other.IsValid());
	studio::FactoryPluginProbe::PrepareHistory(editor);
	Entity target = NULL_ENTITY;
	Entity unrelated = NULL_ENTITY;
	editor.Universe->Enter(running, [&](Store &store) {
		target = store.CreateInstance(engine::scene::PartClass(), "Target");
	});
	editor.Universe->Enter(other, [&](Store &store) {
		engine::scene::InstallServices(store);
		unrelated = store.CreateInstance(engine::scene::PartClass(), "Unrelated");
	});
	REQUIRE(target != NULL_ENTITY);
	REQUIRE(unrelated != NULL_ENTITY);
	studio::FactoryPluginProbe::RecordCreate(editor, running, target);
	studio::FactoryPluginProbe::RecordCreate(editor, other, unrelated);
	REQUIRE(studio::FactoryPluginProbe::CanUndo(editor));
	SECTION("undo") {
		REQUIRE(editor.BeginRun(running, studio::RunMode::Server));
		REQUIRE(studio::FactoryPluginProbe::CanUndo(editor));
		studio::FactoryPluginProbe::Undo(editor);
		editor.Universe->Enter(other, [&](const Store &store) { CHECK_FALSE(store.Alive(unrelated)); });
		CHECK(editor.IsRunning(running));
	}
	SECTION("redo") {
		studio::FactoryPluginProbe::Undo(editor);
		REQUIRE(studio::FactoryPluginProbe::CanRedo(editor));
		REQUIRE(editor.BeginRun(running, studio::RunMode::Server));
		REQUIRE(studio::FactoryPluginProbe::CanRedo(editor));
		studio::FactoryPluginProbe::Redo(editor);
		editor.Universe->Enter(other, [&](const Store &store) {
			CHECK(store.FindFirstRoot("Unrelated") != NULL_ENTITY);
		});
		CHECK(editor.IsRunning(running));
	}
	SECTION("undo after stopping") {
		REQUIRE(editor.BeginRun(running, studio::RunMode::Server));
		editor.EndRun(running);
		CHECK_FALSE(editor.IsRunning(running));
		REQUIRE(studio::FactoryPluginProbe::CanUndo(editor));
		studio::FactoryPluginProbe::Undo(editor);
		editor.Universe->Enter(other, [&](const Store &store) { CHECK_FALSE(store.Alive(unrelated)); });
	}
	SECTION("a callback cannot start the run") {
		bool started = true;
		editor.Universe->Enter(running, [&](Store &) {
			started = editor.BeginRun(running, studio::RunMode::Server);
		});
		CHECK_FALSE(started);
		CHECK_FALSE(editor.IsRunning(running));
		CHECK(studio::FactoryPluginProbe::CanUndo(editor));
	}
}

TEST_CASE("factory replacement rebinds plugins to the new store", "[studio][plugins][factory]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	std::vector<uint64_t> opened;
	size_t closed = 0;
	engine::world::DataFactorySession *heartbeatFactory = nullptr;
	engine::world::DataFactoryWorldRequest heartbeatRequest;
	engine::world::DataFactoryStatus heartbeatStatus = engine::world::DataFactoryStatus::Ok;
	bool invokeFactory = false;
	bool retireInHeartbeat = false;
	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Factory lifecycle";
	definition.Manifest.Id = "test.factory-lifecycle";
	definition.Open = [&](studio::CppPluginContext &context, std::string &) {
		opened.push_back(context.WorldStore->Identity());
		return true;
	};
	definition.Close = [&](studio::CppPluginContext &) { ++closed; };
	definition.Heartbeat = [&](studio::CppPluginContext &, float, std::string &) {
		if (invokeFactory) {
			invokeFactory = false;
			heartbeatStatus = retireInHeartbeat ? heartbeatFactory->RetireWorld(heartbeatRequest).Status
												: heartbeatFactory->ResetWorld(heartbeatRequest).Status;
		}
		return true;
	};
	std::string error;
	auto registration = studio::RegisterCppPlugin(definition, error);
	INFO(error);
	REQUIRE(registration.IsOpen());
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	REQUIRE(studio::FactoryPluginProbe::Start(editor));
	auto &factory = studio::FactoryPluginProbe::Session(editor);
	engine::world::DataFactoryWorldRequest create{
		.InstanceId = "factory-plugin", .Seed = 42, .TickRate = 60.0, .OperationId = "create"
	};
	const auto created = factory.CreateWorld(create);
	REQUIRE(created.Status == engine::world::DataFactoryStatus::Ok);
	REQUIRE(opened.size() == 1);
	const auto original = opened.front();
	auto reset = create;
	reset.OperationId = "reset";
	reset.ExpectedWorldEpoch = created.WorldEpoch;
	reset.ExpectedWorldVersion = created.WorldVersion;
	reset.ExpectedTick = created.Clock.Tick;
	SECTION("rejected replacement leaves plugin attached") {
		++reset.ExpectedWorldVersion;
		CHECK(factory.ResetWorld(reset).Status != engine::world::DataFactoryStatus::Ok);
		CHECK(opened.size() == 1);
		CHECK(closed == 0);
	}
	SECTION("committed replacement restarts plugin") {
		REQUIRE(editor.RunCommand("local value = 1"));
		REQUIRE(editor.CommandHost.Vm != nullptr);
		REQUIRE(factory.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
		REQUIRE(closed == 1);
		REQUIRE(opened.size() == 2);
		CHECK(opened.back() != original);
		CHECK(editor.CommandHost.Vm == nullptr);
		CHECK(editor.RunCommand("local value = 2"));
		CHECK(editor.CommandHost.Vm != nullptr);
	}
	SECTION("nested replacement is held until the beat has returned") {
		heartbeatFactory = &factory;
		heartbeatRequest = reset;
		invokeFactory = true;
		editor.PumpPlugins(0.0f);
		CHECK_FALSE(invokeFactory);
		// Asked from inside the plugin's beat, so it waited rather than ran.
		CHECK(heartbeatStatus == engine::world::DataFactoryStatus::Pending);
		// It ran once the beat returned, and asking again collects the outcome.
		CHECK(opened.size() == 2);
		CHECK(closed == 1);
		CHECK(factory.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
		CHECK(opened.size() == 2);
		CHECK(closed == 1);
	}
	SECTION("retirement closes the plugin before its store is destroyed") {
		REQUIRE(factory.RetireWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
		CHECK(closed == 1);
		CHECK(opened.size() == 1);
	}
	SECTION("nested retirement waits for the beat before closing the plugin") {
		heartbeatFactory = &factory;
		heartbeatRequest = reset;
		retireInHeartbeat = true;
		invokeFactory = true;
		editor.PumpPlugins(0.0f);
		CHECK_FALSE(invokeFactory);
		CHECK(heartbeatStatus == engine::world::DataFactoryStatus::Pending);
		CHECK(closed == 1);
		CHECK(factory.RetireWorld(reset).Status == engine::world::DataFactoryStatus::Ok);
		CHECK(closed == 1);
	}
	SECTION("factory pause and Play pause each keep the world stopped") {
		engine::parallel::Jobs::Start(1);
		const auto world = editor.Universe->Find(Name(create.InstanceId));
		REQUIRE(editor.BeginRun(world, studio::RunMode::Server));
		studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		CHECK(factory.Inspect(create.InstanceId).Clock.Tick == created.Clock.Tick);
		REQUIRE(
			factory.Resume(create.InstanceId, created.Clock.Tick).Status ==
			engine::world::DataFactoryStatus::Ok
		);
		studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		const auto tick = factory.Inspect(create.InstanceId).Clock.Tick;
		REQUIRE(tick > created.Clock.Tick);
		REQUIRE(
			factory.Pause(create.InstanceId, engine::world::DataFactoryPauseScope::AllSystems, tick).Status ==
			engine::world::DataFactoryStatus::Ok
		);
		studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		CHECK(factory.Inspect(create.InstanceId).Clock.Tick == tick);
		editor.Runs.front().Paused = true;
		REQUIRE(factory.Resume(create.InstanceId, tick).Status == engine::world::DataFactoryStatus::Ok);
		studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		CHECK(factory.Inspect(create.InstanceId).Clock.Tick == tick);
		CHECK(editor.Universe->StateOf(world) == engine::world::WorldState::Suspended);
		editor.Runs.front().Paused = false;
		studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		CHECK(factory.Inspect(create.InstanceId).Clock.Tick > tick);
		editor.EndRun(world);
	}
	SECTION("an unrelated play run keeps its VM, cadence and both replicas") {
		engine::parallel::Jobs::Start(1);
		const auto running =
			editor.Universe->Create({.Name = Name("other-run"), .TickRate = 60.0, .ScriptTickRate = 30.0});
		studio::FactoryPluginProbe::Prepare(editor, running);
		editor.Universe->Enter(running, [](Store &store) {
			const Entity part = store.CreateInstance(engine::scene::PartClass(), "Counter");
			store.SetParent(part, engine::scene::WorkspaceOf(store));
		});
		editor.PlayClients = 2;
		REQUIRE(editor.BeginRun(running, studio::RunMode::Play));
		REQUIRE(editor.Runs.size() == 1);
		auto *runtime = editor.Runs.front().Runtime.get();
		REQUIRE(runtime != nullptr);
		REQUIRE(runtime->Run(R"(
			local counter = workspace.Counter
			local count = 0
			task.spawn(function()
				while true do
					task.wait(0)
					count += 1
					counter.Transparency = count / 1000
				end
			end)
		)"));
		REQUIRE(editor.Runs.front().Links.size() == 2);
		std::array<studio::PlayLink *, 2> links{
			editor.Runs.front().Links[0].get(), editor.Runs.front().Links[1].get()
		};
		auto transparency = [&](engine::world::WorldId world) {
			float value = -1;
			editor.Universe->Enter(world, [&](const Store &store) {
				store.EachDescendant(engine::scene::WorkspaceOf(store), [&](Entity entity) {
					if (store.InstanceNameOf(entity) == Name("Counter"))
						value = store.Get<engine::scene::Visual>(entity)->Transparency;
				});
			});
			return value;
		};
		for (int frame = 0; frame < 7; ++frame)
			studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		const float before = transparency(running);
		REQUIRE(before > 0);
		// The initial replica snapshot replaces its store before incremental updates begin.
		std::array<uint64_t, 2> replicaIdentities{};
		for (size_t index = 0; index < links.size(); ++index) {
			const float replicated = transparency(links[index]->ReplicaWorld());
			REQUIRE(replicated > 0.0f);
			REQUIRE(replicated <= before);
			editor.Universe->Enter(links[index]->ReplicaWorld(), [&](const Store &store) {
				replicaIdentities[index] = store.Identity();
			});
		}
		uint64_t identity = 0;
		engine::ecs::WorldTime time;
		engine::script::ScriptClock scriptClock;
		engine::physics::PhysicsClock physicsClock;
		editor.Universe->Enter(running, [&](const Store &store) {
			identity = store.Identity();
			time = store.Time();
			scriptClock = *store.Resource<engine::script::ScriptClock>();
			physicsClock = *engine::physics::PhysicsClockOf(store);
		});
		REQUIRE(factory.ResetWorld(reset).Status == engine::world::DataFactoryStatus::Ok);

		engine::control::Surface surface("studio-test", "test");
		studio::FactoryPluginProbe::InstallTools(editor, surface);
		const auto tool =
			std::find_if(surface.Registered().begin(), surface.Registered().end(), [](const auto &entry) {
				return entry.Name == "run_script_package";
			});
		REQUIRE(tool != surface.Registered().end());
		const auto current = factory.Inspect(create.InstanceId);
		const std::string source = "return";
		const std::string hash =
			engine::assets::Hasher::Of(std::as_bytes(std::span(source.data(), source.size()))).ToHex();
		const std::string manifest =
			"{\"format\":\"atomic.data-script.v1\",\"entry\":\"package.luau\",\"source_hash\":\"" + hash +
			"\",\"assets\":[],\"parameters\":[],\"capabilities\":[],\"budget\":{\"source_bytes\":1024,"
			"\"asset_bytes\":0,\"assets\":0,\"parameters\":0},\"seed\":0}";
		std::string failure;
		const auto reply = tool->Call(
			{{"instance_id", create.InstanceId},
			 {"expected_tick", current.Clock.Tick},
			 {"expected_world_epoch", current.WorldEpoch},
			 {"expected_world_version", current.WorldVersion},
			 {"operation_id", "package-during-unrelated-play"},
			 {"language", "luau"},
			 {"manifest", manifest},
			 {"source_base64", "cmV0dXJu"},
			 {"assets", nlohmann::json::array()}},
			failure
		);
		INFO(failure);
		REQUIRE(failure.empty());
		REQUIRE(reply["terminal"] == "completed");
		CHECK(editor.Runs.front().Runtime.get() == runtime);
		editor.Universe->Enter(running, [&](const Store &store) {
			CHECK(store.Identity() == identity);
			CHECK(store.Time().Tick == time.Tick);
			CHECK(store.Time().Elapsed == time.Elapsed);
			const auto *script = store.Resource<engine::script::ScriptClock>();
			CHECK(script->Accumulator == scriptClock.Accumulator);
			CHECK(script->ObservedTick == scriptClock.ObservedTick);
			const auto *physics = engine::physics::PhysicsClockOf(store);
			CHECK(physics->Accumulator == physicsClock.Accumulator);
		});
		for (size_t index = 0; index < links.size(); ++index) {
			CHECK(editor.Runs.front().Links[index].get() == links[index]);
			editor.Universe->Enter(links[index]->ReplicaWorld(), [&](const Store &store) {
				CHECK(store.Identity() == replicaIdentities[index]);
			});
		}
		for (int frame = 0; frame < 6; ++frame)
			studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		CHECK(transparency(running) > before);
		for (auto *link : links)
			CHECK(transparency(link->ReplicaWorld()) > before);

		editor.Runs.front().Paused = true;
		editor.Universe->Enter(running, [](Store &store) {
			store.EachDescendant(engine::scene::WorkspaceOf(store), [&](Entity entity) {
				if (store.InstanceNameOf(entity) == Name("Counter"))
					store.GetMutable<engine::scene::Visual>(entity)->Transparency = 0.75f;
			});
		});
		for (int frame = 0; frame < 4; ++frame)
			studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		CHECK(transparency(running) == 0.75f);
		for (auto *link : links)
			CHECK(transparency(link->ReplicaWorld()) == 0.75f);
		editor.Runs.front().Paused = false;
		for (int frame = 0; frame < 4; ++frame)
			studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		CHECK(transparency(running) > before);
		CHECK(transparency(running) < 0.75f);
		editor.EndRun(running);
		CHECK(transparency(editor.Universe->Find(Name("other-run"))) == 0.0f);
		const auto factoryWorld = editor.Universe->Find(Name(create.InstanceId));
		CHECK(factory.AllSystemsPaused(create.InstanceId));
		CHECK(editor.Universe->StateOf(factoryWorld) == engine::world::WorldState::Suspended);
		const auto pausedTick = factory.Inspect(create.InstanceId).Clock.Tick;
		studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		CHECK(factory.Inspect(create.InstanceId).Clock.Tick == pausedTick);
		REQUIRE(factory.Resume(create.InstanceId, pausedTick).Status == engine::world::DataFactoryStatus::Ok);
		studio::FactoryPluginProbe::Step(editor, 1.0f / 60.0f);
		CHECK(factory.Inspect(create.InstanceId).Clock.Tick > pausedTick);
	}
}

TEST_CASE(
	"factory package keeps tab bindings when a plugin closes and reopens a tab", "[studio][plugins][factory]"
) {
	engine::scene::EnsureClassTree();
	Folder folder;
	bool rearrange = false;
	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Factory tab lifecycle";
	definition.Manifest.Id = "test.factory-tab-lifecycle";
	definition.Open = [](studio::CppPluginContext &, std::string &) { return true; };
	engine::world::WorldId firstWorld;
	Entity firstScript = NULL_ENTITY;
	definition.Close = [&](studio::CppPluginContext &context) {
		if (!rearrange) return;
		rearrange = false;
		studio::FactoryPluginProbe::Close(*context.Owner, 0);
		studio::FactoryPluginProbe::Open(*context.Owner, firstWorld, firstScript);
	};
	std::string error;
	auto registration = studio::RegisterCppPlugin(definition, error);
	INFO(error);
	REQUIRE(registration.IsOpen());
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	REQUIRE(studio::FactoryPluginProbe::Start(editor));
	auto &session = studio::FactoryPluginProbe::Session(editor);
	engine::world::DataFactoryWorldRequest create{
		.InstanceId = "factory-tabs", .Seed = 41, .TickRate = 60.0, .OperationId = "create-tabs"
	};
	const auto created = session.CreateWorld(create);
	REQUIRE(created.Status == engine::world::DataFactoryStatus::Ok);
	firstWorld = editor.Universe->Create({.Name = Name("tabs-first")});
	const auto secondWorld = editor.Universe->Create({.Name = Name("tabs-second")});
	auto createScript = [&](engine::world::WorldId world, const char *path, const char *source) {
		Entity script = NULL_ENTITY;
		editor.Universe->Enter(world, [&](Store &store) {
			script = store.CreateInstance(engine::script::ScriptClass(), "Script");
			engine::script::SetSourcePath(store, script, Name(path));
			if (store.Resource<engine::script::SourceCache>() == nullptr)
				store.SetResource(engine::script::SourceCache{});
			store.ResourceMutable<engine::script::SourceCache>()->Set(Name(path), source);
		});
		return script;
	};
	firstScript = createScript(firstWorld, "Scripts/first.luau", "first source");
	const Entity secondScript = createScript(secondWorld, "Scripts/second.luau", "second source");
	REQUIRE(firstScript != NULL_ENTITY);
	REQUIRE(secondScript != NULL_ENTITY);
	studio::FactoryPluginProbe::Open(editor, firstWorld, firstScript);
	studio::FactoryPluginProbe::Open(editor, secondWorld, secondScript);
	REQUIRE(studio::FactoryPluginProbe::Tabs(editor).size() == 2);
	const uint64_t oldFirstIdentity = studio::FactoryPluginProbe::Tabs(editor)[0].FactoryTabIdentity;
	const uint64_t secondIdentity = studio::FactoryPluginProbe::Tabs(editor)[1].FactoryTabIdentity;
	studio::FactoryPluginProbe::SetDraft(editor, 1, "unsaved second draft");

	engine::control::Surface surface("studio-test", "test");
	studio::FactoryPluginProbe::InstallTools(editor, surface);
	const auto tool =
		std::find_if(surface.Registered().begin(), surface.Registered().end(), [](const auto &entry) {
			return entry.Name == "run_script_package";
		});
	REQUIRE(tool != surface.Registered().end());
	const std::string source = "return";
	const std::string hash =
		engine::assets::Hasher::Of(std::as_bytes(std::span(source.data(), source.size()))).ToHex();
	const std::string manifest =
		"{\"format\":\"atomic.data-script.v1\",\"entry\":\"package.luau\",\"source_hash\":\"" + hash +
		"\",\"assets\":[],\"parameters\":[],\"capabilities\":[],\"budget\":{\"source_bytes\":1024,"
		"\"asset_bytes\":0,\"assets\":0,\"parameters\":0},\"seed\":0}";
	const nlohmann::json request = {
		{"instance_id", "factory-tabs"},
		{"expected_tick", created.Clock.Tick},
		{"expected_world_epoch", created.WorldEpoch},
		{"expected_world_version", created.WorldVersion},
		{"operation_id", "package-tabs"},
		{"language", "luau"},
		{"manifest", manifest},
		{"source_base64", "cmV0dXJu"},
		{"assets", nlohmann::json::array()}
	};
	rearrange = true;
	std::string failure;
	const auto reply = tool->Call(request, failure);
	REQUIRE(failure.empty());
	REQUIRE(reply["terminal"] == "completed");
	CHECK_FALSE(rearrange);
	const auto &tabs = studio::FactoryPluginProbe::Tabs(editor);
	REQUIRE(tabs.size() == 2);
	CHECK(tabs[0].FactoryTabIdentity == secondIdentity);
	CHECK(tabs[0].World == secondWorld);
	CHECK(tabs[0].Instance == secondScript);
	CHECK(tabs[0].Text == "unsaved second draft");
	CHECK(tabs[0].Modified);
	CHECK(tabs[1].FactoryTabIdentity != oldFirstIdentity);
	CHECK(tabs[1].World == firstWorld);
	CHECK(tabs[1].Instance == firstScript);
	CHECK(tabs[1].Text == "first source");
}

TEST_CASE("plugin reload waits for a widget callback to finish", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	const bool javascript = GENERATE(false, true);
	const bool failCallback = GENERATE(false, true);
	const bool outerEntry = GENERATE(false, true);
	const bool nativeThrow = GENERATE(false, true);
	Folder folder;
	const auto path = folder.Root / "config" / "plugins" / "reload-callback";
	std::filesystem::create_directories(path);
	std::ofstream(path / "plugin.json")
		<< (javascript ? R"({"name":"Reload Callback","main":"main.js"})" : R"({"name":"Reload Callback"})");
	std::ofstream source(path / (javascript ? "main.js" : "main.luau"));
	if (javascript) {
		source << "const panel = plugin.CreateWidget('Reload', true);\n"
				  "plugin.SetWidgetRender(panel, function() { plugin.NativeReload(); "
			   << (failCallback ? "throw new Error('callback failed');" : "") << " });\n";
	} else {
		source << "local panel = plugin.CreateWidget('Reload', true)\n"
				  "plugin.SetWidgetRender(panel, function() plugin.NativeReload() "
			   << (failCallback ? "error('callback failed')" : "") << " end)\n";
	}
	source.close();

	std::vector<std::string> events;
	bool requested = false;
	struct Context {
		ImGuiContext *Handle = ImGui::CreateContext();
		Context() {
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = ImVec2(1280, 720);
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}
		~Context() {
			ImGui::DestroyContext(Handle);
		}
	} context;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("reload-callback")});
	auto requestReload = [&] {
		if (!requested) {
			requested = true;
			events.emplace_back("before reload");
			editor.LoadPlugins();
			editor.LoadPlugins();
			events.emplace_back("after reload");
		}
	};
	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Reload Binding";
	definition.Manifest.Id = "test.reload-binding";
	definition.Open = [&](studio::CppPluginContext &context, std::string &error) {
		events.emplace_back("open");
		return context.Bindings->Add(
			"NativeReload",
			[&](auto, auto &, auto &) {
				requestReload();
				return true;
			},
			error,
			static_cast<studio::PluginBindingLanguages>(PluginBindingLanguage::Both)
		);
	};
	definition.Close = [&](studio::CppPluginContext &) { events.emplace_back("close"); };
	std::string error;
	auto registration = studio::RegisterCppPlugin(definition, error);
	INFO(error);
	REQUIRE(registration.IsOpen());

	editor.LoadPlugins();
	REQUIRE(editor.ScriptPlugins.size() == 1);
	INFO(editor.ScriptPlugins.front().Error);
	REQUIRE(editor.ScriptPlugins.front().Running);
	if (nativeThrow) {
		REQUIRE(editor.ScriptPlugins.front().Widgets.size() == 1);
		editor.ScriptPlugins.front().Widgets.front().NativeRender = [&] {
			requestReload();
			throw std::runtime_error("native render failed");
		};
	}
	ImGui::NewFrame();
	auto draw = [&] {
		if (nativeThrow) {
			CHECK_THROWS_AS(editor.DrawPluginWidgets(), std::runtime_error);
			ImGui::End();
		} else {
			editor.DrawPluginWidgets();
		}
	};
	if (outerEntry) {
		editor.Universe->Enter(editor.Active, [&](Store &) {
			draw();
			editor.LoadPlugins();
			CHECK((events == std::vector<std::string>{"open", "before reload", "after reload"}));
		});
	} else {
		draw();
	}
	ImGui::Render();
	if (outerEntry || nativeThrow) editor.PumpPlugins(0.0f);
	CHECK((events == std::vector<std::string>{"open", "before reload", "after reload", "close", "open"}));
	REQUIRE(editor.ScriptPlugins.size() == 1);
	INFO(editor.ScriptPlugins.front().Error);
	CHECK(editor.ScriptPlugins.front().Running);
}

TEST_CASE("native plugin close can request reload without reentering lifecycle", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	bool closing = false;
	bool reentered = false;
	size_t opened = 0;
	size_t closed = 0;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("reload-from-close")});
	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Reload From Close";
	definition.Manifest.Id = "test.reload-from-close";
	definition.Open = [&](studio::CppPluginContext &, std::string &) {
		opened++;
		reentered |= closing;
		return true;
	};
	definition.Close = [&](studio::CppPluginContext &) {
		closed++;
		reentered |= closing;
		closing = true;
		editor.LoadPlugins();
		editor.LoadPlugins();
		closing = false;
	};
	std::string error;
	auto registration = studio::RegisterCppPlugin(definition, error);
	INFO(error);
	REQUIRE(registration.IsOpen());
	editor.LoadPlugins();
	editor.LoadPlugins();
	CHECK_FALSE(reentered);
	CHECK(opened == 2);
	CHECK(closed == 1);
	editor.PumpPlugins(0.0f);
	editor.PumpPlugins(0.0f);
	CHECK_FALSE(reentered);
	CHECK(opened == 2);
	CHECK(closed == 1);
	editor.Shutdown();
	CHECK_FALSE(reentered);
	CHECK(opened == 2);
	CHECK(closed == 2);
}

TEST_CASE("native plugins registered during startup are discovered", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	studio::CppPluginRegistration later;
	bool laterOpened = false;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("registration-during-startup")});
	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Register During Startup";
	definition.Manifest.Id = "test.register-during-startup";
	definition.Open = [&](studio::CppPluginContext &, std::string &error) {
		if (!later.IsOpen()) {
			studio::CppPluginDefinition added;
			added.Manifest.Name = "Registered Later";
			added.Manifest.Id = "test.registered-later";
			added.Open = [&](studio::CppPluginContext &, std::string &) {
				laterOpened = true;
				return true;
			};
			later = studio::RegisterCppPlugin(std::move(added), error);
		}
		return later.IsOpen();
	};
	std::string error;
	auto registration = studio::RegisterCppPlugin(definition, error);
	INFO(error);
	REQUIRE(registration.IsOpen());
	editor.LoadPlugins();
	REQUIRE(later.IsOpen());
	CHECK_FALSE(laterOpened);
	editor.PumpPlugins(0.0f);
	CHECK(laterOpened);
}

TEST_CASE("native heartbeat reload waits for plugin iteration", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	bool requested = false;
	bool beating = false;
	bool reentered = false;
	size_t opened = 0;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("heartbeat-reload")});
	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Heartbeat Reload";
	definition.Manifest.Id = "test.heartbeat-reload";
	definition.Open = [&](studio::CppPluginContext &, std::string &) {
		opened++;
		reentered |= beating;
		return true;
	};
	definition.Close = [&](studio::CppPluginContext &) { reentered |= beating; };
	definition.Heartbeat = [&](studio::CppPluginContext &context, float, std::string &) {
		if (!requested) {
			requested = true;
			beating = true;
			context.Owner->LoadPlugins();
			beating = false;
		}
		return true;
	};
	std::string error;
	auto registration = studio::RegisterCppPlugin(definition, error);
	INFO(error);
	REQUIRE(registration.IsOpen());
	editor.LoadPlugins();
	editor.PumpPlugins(0.0f);
	CHECK(requested);
	CHECK_FALSE(reentered);
	CHECK(opened == 1);
	editor.PumpPlugins(0.0f);
	CHECK(opened == 2);
}

// Stop destroys the active world and restores it from the snapshot. A Studio
// plugin's Unloading handler must still see the world it ran against, which
// holds a part the snapshot does not.
TEST_CASE("stopping the active world unloads Studio plugins before destroying it", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	engine::parallel::Jobs::Start(1);
	Folder folder;
	const auto path = folder.Root / "config" / "plugins" / "stop-unload";
	std::filesystem::create_directories(path);
	std::ofstream(path / "plugin.json") << R"({"name":"Stop Unload"})";
	std::ofstream(path / "main.luau")
		<< "plugin.Unloading:Connect(function()\n"
		   "\tplugin:SetSetting('runOnly', workspace:FindFirstChild('RunOnly') ~= nil)\n"
		   "end)\n";

	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("stop-unload")});
	editor.SelectionWorld = editor.Active;
	editor.Universe->Enter(editor.Active, [](Store &store) {
		(void)engine::scene::InstallServices(store);
		(void)engine::gui::InstallGuiServices(store);
	});
	editor.LoadPlugins();
	REQUIRE(editor.ScriptPlugins.size() == 1);
	INFO(editor.ScriptPlugins.front().Error);
	REQUIRE(editor.ScriptPlugins.front().Running);

	REQUIRE(editor.BeginRun(editor.Active, studio::RunMode::Server));
	editor.Universe->Enter(editor.Active, [](Store &store) {
		REQUIRE(store.SetParent(
			store.CreateInstance(engine::scene::PartClass(), "RunOnly"), engine::scene::WorkspaceOf(store)
		));
	});
	editor.EndRun(editor.Active);

	REQUIRE(editor.ScriptPlugins.size() == 1);
	CHECK(editor.ScriptPlugins.front().Running);
	std::ifstream settings(studio::PluginSettingsPath(editor.ScriptPlugins.front()));
	REQUIRE(settings);
	CHECK(nlohmann::json::parse(settings).at("runOnly") == true);
}

// Studio's plugins stay on the world they were started against when another
// one becomes active, as an import makes it. Stopping or removing that world
// must take them off first and put them on the active one.
TEST_CASE("a world that is not active takes no Studio plugin with it", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	engine::parallel::Jobs::Start(1);
	Folder folder;
	const auto path = folder.Root / "config" / "plugins" / "other-world";
	std::filesystem::create_directories(path);
	std::ofstream(path / "plugin.json") << R"({"name":"Other World"})";
	std::ofstream(path / "main.luau")
		<< "local mark = workspace:FindFirstChildOfClass('Part')\n"
		   "plugin.Unloading:Connect(function()\n"
		   "\tplugin:SetSetting(mark.Name, workspace:FindFirstChild(mark.Name) == mark)\n"
		   "end)\n";

	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Commands = std::make_unique<studio::CommandLog>(*editor.Universe);
	const auto make = [&](const char *name) {
		const auto world = editor.Universe->Create({.Name = Name(name)});
		editor.Universe->Enter(world, [&](Store &store) {
			const Entity workspace = engine::scene::InstallServices(store);
			(void)engine::gui::InstallGuiServices(store);
			REQUIRE(store.SetParent(store.CreateInstance(engine::scene::PartClass(), name), workspace));
		});
		return world;
	};
	const auto running = [&](engine::world::WorldId world) {
		REQUIRE(editor.ScriptPlugins.size() == 1);
		INFO(editor.ScriptPlugins.front().Error);
		CHECK(editor.ScriptPlugins.front().Running);
		CHECK(editor.ScriptPlugins.front().World == world);
	};
	const auto unloadedFrom = [&](const char *name) {
		std::ifstream settings(studio::PluginSettingsPath(editor.ScriptPlugins.front()));
		REQUIRE(settings);
		CHECK(nlohmann::json::parse(settings).value(name, false));
	};

	const auto first = make("First");
	editor.Active = first;
	editor.SelectionWorld = first;
	editor.LoadPlugins();
	running(first);
	REQUIRE(editor.BeginRun(first, studio::RunMode::Server));

	const auto second = make("Second");
	editor.Active = second;
	editor.EndRun(first);
	running(second);
	unloadedFrom("First");

	const auto third = make("Third");
	editor.Active = third;
	editor.RemoveWorld(second);
	CHECK_FALSE(editor.Universe->NameOf(second).IsValid());
	running(third);
	unloadedFrom("Second");
}

// `--demo` with a world file and `--run`: the file is still being read when the
// startup worlds begin, so its own run has to follow the import.
TEST_CASE("an imported startup demo begins in the asked run mode", "[studio][import]") {
	engine::scene::EnsureClassTree();
	engine::parallel::Jobs::Start(1);
	Folder folder;
	const auto path = folder.Root / "Late.aworld";
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Commands = std::make_unique<studio::CommandLog>(*editor.Universe);
	const auto start = editor.Universe->Create({.Name = Name("Late")});
	editor.Universe->Enter(start, [](Store &store) {
		(void)engine::scene::InstallServices(store);
		(void)engine::gui::InstallGuiServices(store);
	});
	std::string error;
	const bool exported = engine::game::ExportWorld(*editor.Universe, start, path, error);
	INFO(error);
	REQUIRE(exported);

	// Starting a run gives its viewport the focus.
	ImGui::CreateContext();
	struct ContextScope {
		~ContextScope() {
			ImGui::DestroyContext();
		}
	} context;
	const auto import = [&](studio::RunMode mode) {
		editor.DemoRunMode = mode;
		REQUIRE(editor.ImportWorldFile(path));
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (editor.WorldImportInProgress() && std::chrono::steady_clock::now() < until) {
			editor.PumpWorldImport();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		REQUIRE_FALSE(editor.WorldImportInProgress());
		studio::FactoryPluginProbe::ApplyRuns(editor);
		return editor.ModeOf(editor.Active);
	};
	CHECK(import(studio::RunMode::Server) == studio::RunMode::Server);
	CHECK(editor.Active != start);
	CHECK(editor.ModeOf(start) == studio::RunMode::Edit);
	// The mode is for that one world: a later import opens for editing.
	CHECK(editor.DemoRunMode == studio::RunMode::Edit);
	CHECK(import(studio::RunMode::Edit) == studio::RunMode::Edit);
}

TEST_CASE("playtest plugin close reload waits for world removal", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	bool requested = false;
	bool closing = false;
	bool reentered = false;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("studio-world")});
	const auto playtestWorld = editor.Universe->Create({.Name = Name("playtest-world")});
	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Playtest Close Reload";
	definition.Manifest.Id = "test.playtest-close-reload";
	definition.Manifest.Runs = studio::PluginTarget(PluginRunTarget::PlaytestServer);
	definition.Open = [&](studio::CppPluginContext &, std::string &) {
		reentered |= closing;
		return true;
	};
	definition.Close = [&](studio::CppPluginContext &context) {
		reentered |= closing;
		if (!requested) {
			requested = true;
			closing = true;
			context.Owner->LoadPlugins();
			closing = false;
		}
	};
	std::string error;
	auto registration = studio::RegisterCppPlugin(definition, error);
	INFO(error);
	REQUIRE(registration.IsOpen());
	editor.LoadPlugins();
	editor.StartPlaytestPlugins(playtestWorld, PluginRunTarget::PlaytestServer);
	REQUIRE(editor.PlaytestPluginSets.size() == 1);
	editor.StopPlaytestPlugins(playtestWorld);
	CHECK(requested);
	CHECK_FALSE(reentered);
	CHECK(editor.PlaytestPluginSets.empty());
	editor.PumpPlugins(0.0f);
	CHECK(editor.PlaytestPluginSets.empty());
}

TEST_CASE("playtest heartbeat stops its client after plugin iteration", "[studio][plugins]") {
	engine::parallel::Jobs::Start(1);
	engine::scene::EnsureClassTree();
	Folder folder;
	bool beating = false;
	bool requested = false;
	bool closedDuringHeartbeat = false;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	const auto authority = editor.Universe->Create({.Name = Name("playtest-authority")});
	editor.Active = authority;
	editor.Universe->Enter(authority, [](Store &store) { engine::scene::InstallServices(store); });

	auto link = std::make_unique<studio::PlayLink>();
	std::string error;
	REQUIRE(link->Start(*editor.Universe, authority, 60.0f, error, "client"));
	const auto replica = link->ReplicaWorld();
	studio::Editor::WorldRun run;
	run.World = authority;
	run.Mode = studio::RunMode::Play;
	run.Links.push_back(std::move(link));
	editor.Runs.push_back(std::move(run));

	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Stop Own Client";
	definition.Manifest.Id = "test.stop-own-client";
	definition.Manifest.Runs = studio::PluginTarget(PluginRunTarget::PlaytestClient);
	definition.Open = [](studio::CppPluginContext &, std::string &) { return true; };
	definition.Close = [&](studio::CppPluginContext &) { closedDuringHeartbeat |= beating; };
	definition.Heartbeat = [&](studio::CppPluginContext &context, float, std::string &) {
		if (!requested) {
			requested = true;
			beating = true;
			context.Owner->StopPlayLink(*context.Owner->Runs.front().Links.front());
			beating = false;
		}
		return true;
	};
	auto registration = studio::RegisterCppPlugin(definition, error);
	INFO(error);
	REQUIRE(registration.IsOpen());
	editor.LoadPlugins();
	editor.StartPlaytestPlugins(replica, PluginRunTarget::PlaytestClient);
	REQUIRE(editor.PlaytestPluginSets.size() == 1);

	editor.PumpPlugins(0.0f);
	CHECK(requested);
	CHECK_FALSE(closedDuringHeartbeat);
	CHECK(editor.Runs.front().Links.front()->IsRunning());
	editor.PumpPlugins(0.0f);
	CHECK_FALSE(editor.Runs.front().Links.front()->IsRunning());
	CHECK(editor.PlaytestPluginSets.empty());
	editor.Runs.clear();
}

TEST_CASE("faulted C++ plugins close before losing their bindings", "[studio][plugins]") {
	Store store("faulted-native-plugin");
	PluginBindingRegistry registry;
	bool closed = false;

	studio::CppPluginDefinition definition;
	definition.Manifest.Name = "Faulted Native";
	definition.Manifest.Id = "test.faulted-native";
	definition.Open = [](studio::CppPluginContext &context, std::string &error) {
		return context.Bindings->Add("Faulted.Ping", [](auto, auto &, auto &) { return true; }, error);
	};
	definition.Heartbeat = [](studio::CppPluginContext &, float, std::string &error) {
		error = "beat failed";
		return false;
	};
	definition.Close = [&](studio::CppPluginContext &) {
		closed = !registry.Names(engine::script::Language::Luau).empty();
	};

	std::vector<LoadedCppPlugin> plugins;
	StartCppPlugins(plugins, {definition}, store, registry);
	for (size_t fault = 0; fault < PLUGIN_FAULT_LIMIT; fault++) {
		BeatCppPlugins(plugins, 1.0f / 60.0f);
	}
	REQUIRE(plugins.size() == 1);
	CHECK_FALSE(plugins.front().Running);
	CHECK(closed);
	CHECK(registry.Names(engine::script::Language::Luau).empty());
}

TEST_CASE("C++ plugins start only in their selected playtest role", "[studio][plugins]") {
	Store store("native-playtest-target");
	PluginBindingRegistry registry(PluginRunTarget::PlaytestServer);
	bool studioOpened = false;
	bool serverOpened = false;

	studio::CppPluginDefinition studioDefinition;
	studioDefinition.Manifest.Name = "Studio Native";
	studioDefinition.Manifest.Id = "test.studio-native";
	studioDefinition.Open = [&](studio::CppPluginContext &, std::string &) {
		studioOpened = true;
		return true;
	};

	studio::CppPluginDefinition serverDefinition;
	serverDefinition.Manifest.Name = "Server Native";
	serverDefinition.Manifest.Id = "test.server-native";
	serverDefinition.Manifest.Runs = studio::PluginTarget(PluginRunTarget::PlaytestServer);
	serverDefinition.Open = [&](studio::CppPluginContext &context, std::string &) {
		serverOpened = context.Target == PluginRunTarget::PlaytestServer;
		return true;
	};

	std::vector<LoadedCppPlugin> plugins;
	StartCppPlugins(
		plugins, {studioDefinition, serverDefinition}, store, registry, PluginRunTarget::PlaytestServer
	);
	REQUIRE(plugins.size() == 2);
	CHECK_FALSE(studioOpened);
	CHECK_FALSE(plugins[0].Running);
	CHECK(plugins[0].Error.find("does not run") != std::string::npos);
	CHECK(serverOpened);
	CHECK(plugins[1].Running);
	StopCppPlugins(plugins);
}

TEST_CASE("the default Studio plugin owns the standard toolbar", "[studio][plugins]") {
	const studio::PluginPresentation plugin = DefaultPresentation();

	CHECK(plugin.Builtin);
	CHECK(plugin.Running);
	CHECK(plugin.Manifest.Id == "atomic.default-studio");
	CHECK(plugin.Manifest.Description == "Default Widgets");
	REQUIRE(plugin.Toolbars.size() == 6);
	REQUIRE(plugin.Widgets.size() == 3);

	const std::array expectedWidgets = {
		std::tuple{
			"component-inspector", "Components", BuiltinStudioPanel::ComponentInspector, PluginDock::Right
		},
		std::tuple{"dataset-editor", "Dataset Editor", BuiltinStudioPanel::DatasetEditor, PluginDock::Bottom},
		std::tuple{"roblox-import", "Roblox Import", BuiltinStudioPanel::RobloxImport, PluginDock::Bottom},
	};
	for (size_t index = 0; index < expectedWidgets.size(); index++) {
		const PluginWidget &widget = plugin.Widgets[index];
		const auto &[id, title, panel, dock] = expectedWidgets[index];
		CHECK(widget.Id == id);
		CHECK(widget.Title == title);
		CHECK(widget.BuiltinPanel == panel);
		CHECK(widget.Dock == dock);
		CHECK(
			widget.Open ==
			(panel != BuiltinStudioPanel::DatasetEditor && panel != BuiltinStudioPanel::RobloxImport)
		);
		CHECK(widget.SynchronizedOpen == widget.Open);
		CHECK_FALSE(widget.Render.Valid());
	}

	std::set<std::string> toolbarIds;
	std::set<std::string> controlIds;
	for (const PluginToolbar &toolbar : plugin.Toolbars) {
		CHECK(toolbarIds.insert(toolbar.Id).second);
		CHECK_FALSE(toolbar.Buttons.empty());
		CHECK(toolbar.Rows.size() == 1);
		CHECK(toolbar.Columns.size() == toolbar.Buttons.size());
		for (const PluginButton &button : toolbar.Buttons) {
			CHECK(controlIds.insert(toolbar.Id + "/" + button.Id).second);
			CHECK_FALSE(button.Row.empty());
			CHECK_FALSE(button.Column.empty());
		}
	}
	CHECK(plugin.Toolbars.front().Id == "transport");
	CHECK(plugin.Toolbars.front().Placement == PluginToolbarPlacement::Pinned);
	CHECK(plugin.Toolbars.front().Buttons.size() == 11);
	CHECK(std::none_of(plugin.Toolbars.begin(), plugin.Toolbars.end(), [](const PluginToolbar &toolbar) {
		return toolbar.Id == "demo";
	}));

	const auto view =
		std::find_if(plugin.Toolbars.begin(), plugin.Toolbars.end(), [](const PluginToolbar &toolbar) {
			return toolbar.Id == "view";
		});
	REQUIRE(view != plugin.Toolbars.end());
	const std::array expected = {
		std::pair{"grid", BuiltinStudioTool::Grid},
		std::pair{"particles", BuiltinStudioTool::Particles},
		std::pair{"indicator", BuiltinStudioTool::ViewportIndicator},
		std::pair{"cursor", BuiltinStudioTool::Cursor3D},
		std::pair{"orbit", BuiltinStudioTool::OrbitAroundCursor},
		std::pair{"direction-lock", BuiltinStudioTool::DirectionLock},
		std::pair{"output", BuiltinStudioTool::OutputPanel},
		std::pair{"assets", BuiltinStudioTool::AssetsPanel},
		std::pair{"statistics", BuiltinStudioTool::StatisticsPanel},
		std::pair{"datasets", BuiltinStudioTool::DatasetEditorPanel},
		std::pair{"camera", BuiltinStudioTool::CameraSpeed},
	};
	REQUIRE(view->Buttons.size() == expected.size());
	for (size_t index = 0; index < expected.size(); index++) {
		CHECK(view->Buttons[index].Id == expected[index].first);
		CHECK(view->Buttons[index].Kind == PluginControlKind::Builtin);
		CHECK(view->Buttons[index].Builtin == expected[index].second);
	}

	const auto toolbarNamed = [&](std::string_view id) -> const PluginToolbar & {
		const auto found =
			std::find_if(plugin.Toolbars.begin(), plugin.Toolbars.end(), [&](const PluginToolbar &toolbar) {
				return toolbar.Id == id;
			});
		REQUIRE(found != plugin.Toolbars.end());
		return *found;
	};

	// Insert Object closes the Home tab; the selection modes it does not edit
	// live on Model, which ends with the two viewport display toggles.
	const PluginToolbar &home = toolbarNamed("home");
	REQUIRE_FALSE(home.Buttons.empty());
	CHECK(home.Buttons.back().Builtin == BuiltinStudioTool::InsertObject);
	for (const PluginButton &button : home.Buttons) {
		CHECK(button.Builtin != BuiltinStudioTool::ScaleFaces);
		CHECK(button.Builtin != BuiltinStudioTool::Lock);
		CHECK(button.Builtin != BuiltinStudioTool::Align);
		CHECK(button.Builtin != BuiltinStudioTool::Facing);
	}
	const PluginToolbar &model = toolbarNamed("model");
	const std::array modelTail = {
		std::tuple{"scale-faces", "Faces", BuiltinStudioTool::ScaleFaces},
		std::tuple{"lock", "Lock", BuiltinStudioTool::Lock},
		std::tuple{"align", "Align", BuiltinStudioTool::Align},
		std::tuple{"facing", "View Orientation", BuiltinStudioTool::Facing},
		std::tuple{"wireframe", "Wireframe", BuiltinStudioTool::Wireframe},
		std::tuple{"indicator", "Direction Gizmo", BuiltinStudioTool::ViewportIndicator},
	};
	REQUIRE(model.Buttons.size() >= modelTail.size());
	const size_t tailStart = model.Buttons.size() - modelTail.size();
	for (size_t index = 0; index < modelTail.size(); index++) {
		const auto &[id, name, tool] = modelTail[index];
		CHECK(model.Buttons[tailStart + index].Id == id);
		CHECK(model.Buttons[tailStart + index].Name == name);
		CHECK(model.Buttons[tailStart + index].Builtin == tool);
	}
}

TEST_CASE("plugin widget labels keep matching titles separate", "[studio][plugins]") {
	studio::PluginPresentation first;
	first.Root = "plugins/first";
	studio::PluginPresentation second;
	second.Manifest.Id = "tools.second";

	PluginWidget widget;
	widget.Title = "Explorer";
	widget.Id = "tree";

	CHECK(PluginWidgetLabel(first, widget) == "Explorer###plugin.first.tree");
	CHECK(PluginWidgetLabel(second, widget) == "Explorer###plugin.tools.second.tree");
}

TEST_CASE("a disabled Default Studio plugin contributes no toolbar", "[studio][plugins]") {
	studio::PluginPresentation plugin = DefaultPresentation();
	plugin.Manifest.Enabled = false;
	plugin.Running = false;
	std::vector<studio::PluginPresentation *> plugins = {&plugin};

	const studio::ToolbarLayoutView layout = ComposeToolbar(plugins, {});
	CHECK(layout.PinnedRows.empty());
	CHECK(layout.Tabs.empty());
}

TEST_CASE("Explorer/Properties owns its panels and joins the View tab", "[studio][plugins]") {
	studio::PluginPresentation defaults = DefaultPresentation();
	const studio::CppPluginDefinition definition = studio::MakeExplorerPropertiesPlugin();
	studio::PluginPresentation panels = Present(definition);
	REQUIRE(panels.Running);
	CHECK(panels.Manifest.Id == "atomic.explorer-properties");
	CHECK_FALSE(panels.Builtin);

	REQUIRE(panels.Widgets.size() == 2);
	CHECK(panels.Widgets[0].BuiltinPanel == BuiltinStudioPanel::Explorer);
	CHECK(panels.Widgets[1].BuiltinPanel == BuiltinStudioPanel::Properties);
	for (const PluginWidget &widget : panels.Widgets) {
		CHECK(widget.WindowsMenuSection == "General");
		CHECK(widget.Open);
	}
	CHECK(std::none_of(defaults.Widgets.begin(), defaults.Widgets.end(), [](const PluginWidget &widget) {
		return widget.BuiltinPanel == BuiltinStudioPanel::Explorer ||
			   widget.BuiltinPanel == BuiltinStudioPanel::Properties;
	}));
	std::vector<studio::PluginPresentation *> both = {&defaults, &panels};
	CHECK(studio::HostsBuiltinPanel(both, BuiltinStudioPanel::Explorer));
	panels.Running = false;
	CHECK_FALSE(studio::HostsBuiltinPanel(both, BuiltinStudioPanel::Explorer));
	panels.Running = true;

	REQUIRE(panels.Toolbars.size() == 1);
	PluginToolbar &toolbar = panels.Toolbars[0];
	CHECK(toolbar.Tab == "atomic.default-studio/view");
	REQUIRE(toolbar.Buttons.size() == 2);
	const std::string explorerKey = studio::PluginToolKey(panels, toolbar, 0, toolbar.Buttons[0], 0);
	const std::string propertiesKey = studio::PluginToolKey(panels, toolbar, 0, toolbar.Buttons[1], 1);

	// Both toggles land at the end of Default Studio's View tab, which gains no
	// sibling tab for them.
	const std::string viewKey = studio::PluginTabKey("atomic.default-studio/view");
	const studio::ToolbarLayoutView joined = ComposeToolbar(both, {});
	CHECK(joined.Tabs.size() == ComposeToolbar(std::vector{&defaults}, {}).Tabs.size());
	const studio::ToolbarTabView *view = TabWithId(joined, viewKey);
	REQUIRE(view != nullptr);
	const auto items = ItemsOf(*view);
	REQUIRE(items.size() >= 2);
	CHECK(items[items.size() - 2].Key == explorerKey);
	CHECK(items.back().Key == propertiesKey);

	// A layout saved while Default Studio held the toggle still applies.
	ToolbarPreferences saved;
	ToolbarItemPreference &renamed = saved.Items.emplace_back();
	renamed.Key = toolbar.Buttons[0].FormerKeys.front();
	renamed.Tab = viewKey;
	renamed.Visible = false;
	const auto hidden = ItemsOf(*TabWithId(ComposeToolbar(both, saved), viewKey));
	CHECK(std::none_of(hidden.begin(), hidden.end(), [&](const auto &item) {
		return item.Key == explorerKey;
	}));
	CHECK(std::any_of(hidden.begin(), hidden.end(), [&](const auto &item) {
		return item.Key == propertiesKey;
	}));

	// The toggle writes its widget, and the heartbeat reads a closed window back.
	REQUIRE(toolbar.Buttons[0].NativeOnChanged);
	const engine::script::HostValue off = engine::script::HostValue::Of(false);
	toolbar.Buttons[0].NativeOnChanged(engine::script::HostArguments(&off, 1));
	CHECK_FALSE(panels.Widgets[0].Open);
	panels.Widgets[1].Open = false;
	studio::CppPluginContext context;
	context.Presentation = &panels;
	std::string error;
	REQUIRE(definition.Heartbeat(context, 0.0f, error));
	CHECK_FALSE(toolbar.Buttons[1].Active);

	// Without Default Studio there is nothing to join, so the toolbar keeps a tab.
	std::vector<studio::PluginPresentation *> alone = {&panels};
	const studio::ToolbarLayoutView own = ComposeToolbar(alone, {});
	REQUIRE(own.Tabs.size() == 1);
	CHECK(own.Tabs[0].Name == "Panels");
	CHECK(studio::PluginTabKey("view").empty());
	CHECK(studio::PluginTabKey("/view").empty());
	CHECK(studio::PluginTabKey("atomic.default-studio/").empty());
}

TEST_CASE("toolbar composition uses stable overrides", "[studio][plugins]") {
	studio::PluginPresentation plugin = DefaultPresentation();
	std::vector<studio::PluginPresentation *> plugins = {&plugin};

	const std::string moved =
		studio::PluginToolKey(plugin, plugin.Toolbars[0], 0, plugin.Toolbars[0].Buttons[0], 0);
	const std::string hidden =
		studio::PluginToolKey(plugin, plugin.Toolbars[0], 0, plugin.Toolbars[0].Buttons[1], 1);

	ToolbarPreferences preferences;
	preferences.Tabs.push_back(ToolbarTabPreference{"custom", "My Tools", true, true});
	preferences.Items.push_back(ToolbarItemPreference{moved, "custom", true, 12.0f, "custom-row", "left", 0});
	preferences.Items.push_back(ToolbarItemPreference{hidden, "", false, 92.0f, {}, {}, 0});

	const auto composed = ComposeToolbar(plugins, preferences);
	const auto custom = std::find_if(composed.Tabs.begin(), composed.Tabs.end(), [](const auto &tab) {
		return tab.Id == "custom";
	});
	REQUIRE(custom != composed.Tabs.end());
	const auto customItems = ItemsOf(*custom);
	REQUIRE(customItems.size() == 1);
	CHECK(customItems.front().Key == moved);
	CHECK(customItems.front().Width == studio::PLUGIN_TOOL_MINIMUM_WIDTH);
	REQUIRE(custom->Rows.size() == 1);
	CHECK(custom->Rows.front().Id == "custom-row");

	for (const auto &tab : composed.Tabs) {
		const auto items = ItemsOf(tab);
		CHECK(std::none_of(items.begin(), items.end(), [&](const auto &item) { return item.Key == hidden; }));
	}
	CHECK_FALSE(composed.PinnedRows.empty());
}

TEST_CASE("composed toolbar tooltips own plugin metadata", "[studio][plugins]") {
	studio::PluginPresentation plugin = DefaultPresentation();
	REQUIRE_FALSE(plugin.Toolbars.empty());
	REQUIRE_FALSE(plugin.Toolbars.front().Buttons.empty());
	plugin.Toolbars.front().Buttons.front().Tooltip = "before reload";
	std::vector<studio::PluginPresentation *> plugins = {&plugin};

	auto composed = ComposeToolbar(plugins, {});
	REQUIRE_FALSE(composed.PinnedRows.empty());
	REQUIRE_FALSE(composed.PinnedRows.front().Cells.empty());
	REQUIRE_FALSE(composed.PinnedRows.front().Cells.front().Items.empty());
	const std::string &ownedTooltip = composed.PinnedRows.front().Cells.front().Items.front().Tooltip;
	CHECK(ownedTooltip == "before reload");

	plugin.Toolbars.front().Buttons.front().Tooltip = "after reload";
	CHECK(ownedTooltip == "before reload");
	composed = ComposeToolbar(plugins, {});
	REQUIRE_FALSE(composed.PinnedRows.empty());
	REQUIRE_FALSE(composed.PinnedRows.front().Cells.empty());
	REQUIRE_FALSE(composed.PinnedRows.front().Cells.front().Items.empty());
	CHECK(composed.PinnedRows.front().Cells.front().Items.front().Tooltip == "after reload");
}

TEST_CASE("toolbar preferences round trip by stable text keys", "[studio][plugins]") {
	Folder folder;
	const std::filesystem::path path = folder.Root / "toolbar.json";

	ToolbarPreferences saved;
	saved.Tabs.push_back(ToolbarTabPreference{"custom", "Custom", false, true});
	saved.Tabs.push_back(
		ToolbarTabPreference{"pinned", "Pinned", true, false, PluginToolbarPlacement::Pinned, 4}
	);
	saved.Items.push_back(
		ToolbarItemPreference{"plugin/toolbar/tool", "custom", true, 144.0f, "row-a", "column-b", 7}
	);

	std::string error;
	REQUIRE(SaveToolbarPreferences(path, saved, error));
	ToolbarPreferences loaded;
	REQUIRE(LoadToolbarPreferences(path, loaded, error));
	REQUIRE(loaded.Tabs.size() == 2);
	REQUIRE(loaded.Items.size() == 1);
	CHECK(loaded.Tabs[0].Id == "custom");
	CHECK_FALSE(loaded.Tabs[0].Visible);
	CHECK(loaded.Items[0].Key == "plugin/toolbar/tool");
	CHECK(loaded.Items[0].Width == 144.0f);
	CHECK(loaded.Items[0].Row == "row-a");
	CHECK(loaded.Items[0].Column == "column-b");
	CHECK(loaded.Items[0].Order == 7);
	CHECK(loaded.Tabs[1].Placement == PluginToolbarPlacement::Pinned);
	CHECK(loaded.Tabs[1].Order == 4);
}

TEST_CASE("toolbar preferences ignore fields of the wrong type", "[studio][plugins]") {
	Folder folder;
	const std::filesystem::path path = folder.Root / "toolbar.json";
	{
		std::ofstream out(path);
		out << R"({"tabs":[{"id":7,"name":false},{"id":"kept","name":"Kept"}],)"
			   R"("items":[{"key":"kept/tool","tab":9,"visible":"yes","width":[]} ]})";
	}

	ToolbarPreferences loaded;
	std::string error;
	REQUIRE(LoadToolbarPreferences(path, loaded, error));
	REQUIRE(loaded.Tabs.size() == 1);
	CHECK(loaded.Tabs[0].Id == "kept");
	REQUIRE(loaded.Items.size() == 1);
	CHECK(loaded.Items[0].Tab.empty());
	CHECK(loaded.Items[0].Visible);
	CHECK(loaded.Items[0].Width == 92.0f);
}

TEST_CASE("toolbar widths reject non-finite values and clamp bounds", "[studio][plugins]") {
	CHECK(ClampPluginToolWidth(-20.0f) == studio::PLUGIN_TOOL_MINIMUM_WIDTH);
	CHECK(ClampPluginToolWidth(900.0f) == studio::PLUGIN_TOOL_MAXIMUM_WIDTH);
	CHECK(ClampPluginToolWidth(std::numeric_limits<float>::quiet_NaN()) == 92.0f);
	CHECK(ClampPluginToolWidth(std::numeric_limits<float>::infinity()) == 92.0f);
}

TEST_CASE("toolbar grids preserve declared cells and flat plugin compatibility", "[studio][plugins]") {
	LoadedPlugin plugin;
	plugin.Manifest.Id = "grid";
	plugin.Running = true;

	PluginToolbar pinned;
	pinned.Name = "Pinned";
	pinned.Id = "pinned";
	pinned.Placement = PluginToolbarPlacement::Pinned;
	pinned.Rows = {PluginToolbarTrack{"top"}, PluginToolbarTrack{"bottom"}};
	pinned.Columns = {PluginToolbarTrack{"left"}, PluginToolbarTrack{"right", 180.0f}};
	PluginButton a;
	a.Name = "A";
	a.Id = "a";
	a.Row = "bottom";
	a.Column = "right";
	pinned.Buttons.push_back(std::move(a));
	PluginButton b;
	b.Name = "B";
	b.Id = "b";
	b.Row = "top";
	b.Column = "left";
	pinned.Buttons.push_back(std::move(b));
	plugin.Toolbars.push_back(std::move(pinned));

	PluginToolbar legacy;
	legacy.Name = "Legacy";
	legacy.Id = "legacy";
	PluginButton first;
	first.Name = "First";
	legacy.Buttons.push_back(std::move(first));
	PluginButton second;
	second.Name = "Second";
	legacy.Buttons.push_back(std::move(second));
	plugin.Toolbars.push_back(std::move(legacy));

	std::vector<LoadedPlugin> plugins;
	plugins.push_back(std::move(plugin));
	const studio::ToolbarLayoutView layout = ComposeToolbar(plugins, {});
	REQUIRE(layout.PinnedRows.size() == 2);
	CHECK(layout.PinnedRows[0].Id.find("top") != std::string::npos);
	CHECK(layout.PinnedRows[1].Id.find("bottom") != std::string::npos);
	REQUIRE(layout.PinnedRows[1].Cells.size() == 1);
	REQUIRE(layout.PinnedRows[1].Cells.front().Items.size() == 1);
	CHECK(layout.PinnedRows[1].Cells.front().Items.front().Width == 180.0f);
	CHECK(layout.PinnedRows[1].Cells.front().Items.front().ControlLabel == "A###control");
	REQUIRE(layout.Tabs.size() == 1);
	const std::string tabId = studio::PluginToolbarKey(plugins.front(), plugins.front().Toolbars[1], 1);
	CHECK(layout.Tabs.front().Label == "Legacy###toolbar." + tabId);
	CHECK(layout.Tabs.front().Context == "toolbar-context." + tabId);
	REQUIRE(layout.Tabs.front().Rows.size() == 1);
	REQUIRE(layout.Tabs.front().Rows.front().Cells.size() == 2);
	CHECK(ItemsOf(layout.Tabs.front()).size() == 2);
	// Two pinned rows, the tab strip, and the tab's one row.
	CHECK(layout.VisualRows == 4);

	ToolbarPreferences hidden;
	hidden.Tabs.push_back(
		ToolbarTabPreference{
			studio::PluginToolbarKey(plugins.front(), plugins.front().Toolbars.front(), 0),
			"Pinned",
			false,
			false,
			PluginToolbarPlacement::Pinned,
			0,
		}
	);
	const studio::ToolbarLayoutView hiddenLayout = ComposeToolbar(plugins, hidden);
	CHECK(hiddenLayout.PinnedRows.empty());
	REQUIRE(hiddenLayout.Tabs.size() == 1);
	CHECK(hiddenLayout.Tabs.front().Name == "Legacy");
}

TEST_CASE("toolbar placement text is strict and stable", "[studio][plugins]") {
	CHECK(std::string(studio::Describe(PluginToolbarPlacement::Tabbed)) == "Tabbed");
	CHECK(std::string(studio::Describe(PluginToolbarPlacement::Pinned)) == "Pinned");
	CHECK(studio::ParsePluginToolbarPlacement("tabbed") == PluginToolbarPlacement::Tabbed);
	CHECK(studio::ParsePluginToolbarPlacement("Pinned") == PluginToolbarPlacement::Pinned);
	CHECK_FALSE(studio::ParsePluginToolbarPlacement("floating").has_value());
}

// --- discovery -----------------------------------------------------------------

TEST_CASE("plugins are discovered in folder order", "[studio][plugins]") {
	Folder folder;
	folder.Add("charlie", R"({"name": "Charlie"})", "return\n");
	folder.Add("alpha", R"({"name": "Alpha"})", "return\n");
	folder.Add("bravo", R"({"name": "Bravo"})", "return\n");

	// A folder with no manifest is somebody's notes, not a broken plugin.
	std::filesystem::create_directories(folder.Root / "notes");

	const std::vector<LoadedPlugin> found = DiscoverPlugins(folder.Root);
	REQUIRE(found.size() == 3);

	// **Sorted, because a directory walk is not.** Plugins run in this order and
	// one may build on what another left in the world.
	CHECK(found[0].Manifest.Name == "Alpha");
	CHECK(found[1].Manifest.Name == "Bravo");
	CHECK(found[2].Manifest.Name == "Charlie");

	// A folder that is not there at all is a fresh install, not an error.
	CHECK(DiscoverPlugins(folder.Root / "nowhere").empty());
}

TEST_CASE("a broken manifest is listed with its reason", "[studio][plugins]") {
	Folder folder;
	folder.Add("good", R"({"name": "Good"})", "return\n");
	folder.Add("broken", "{ this is not json", "return\n");

	const std::vector<LoadedPlugin> found = DiscoverPlugins(folder.Root);
	REQUIRE(found.size() == 2);

	// **Listed rather than skipped**, because a folder with a manifest is a
	// plugin and saying why it did not load is the whole point of walking it.
	const LoadedPlugin *broken = Named(found, "broken");
	REQUIRE(broken != nullptr);
	CHECK_FALSE(broken->Error.empty());
	CHECK_FALSE(broken->Running);
	CHECK_FALSE(broken->DefinitionValid);

	CHECK(Named(found, "Good") != nullptr);
}

TEST_CASE("duplicate plugin identities remain blocked until rediscovery", "[studio][plugins]") {
	Folder folder;
	folder.Add("first", R"({"name":"First","id":"shared"})", "return\n");
	folder.Add("second", R"({"name":"Second","id":"shared"})", "return\n");

	const std::vector<LoadedPlugin> found = DiscoverPlugins(folder.Root);
	REQUIRE(found.size() == 2);
	CHECK_FALSE(found[0].DefinitionValid);
	CHECK_FALSE(found[1].DefinitionValid);
	CHECK(found[0].Error.find("duplicate plugin id") != std::string::npos);
	CHECK(found[1].Error == found[0].Error);
}

// --- running -------------------------------------------------------------------

TEST_CASE("script plugins start only in selected Studio playtest roles", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	folder.Add(
		"server",
		R"({"name":"Server Tool","runs":"playtest-server"})",
		"assert(game:GetService('RunService'):IsServer())\n"
	);

	Store studioStore("studio-context");
	std::vector<LoadedPlugin> studioPlugins = DiscoverPlugins(folder.Root);
	StartPlugins(studioPlugins, studioStore);
	REQUIRE(studioPlugins.size() == 1);
	CHECK_FALSE(studioPlugins.front().Running);
	CHECK(studioPlugins.front().Error.find("does not run") != std::string::npos);

	Store serverStore("server-context");
	std::vector<LoadedPlugin> serverPlugins = DiscoverPlugins(folder.Root);
	StartPlugins(serverPlugins, serverStore, {}, PluginRunTarget::PlaytestServer);
	REQUIRE(serverPlugins.size() == 1);
	INFO(serverPlugins.front().Error);
	REQUIRE(serverPlugins.front().Running);
	CHECK(serverPlugins.front().Vm->Role().Server);
	CHECK_FALSE(serverPlugins.front().Vm->Role().Client);
	CHECK(serverPlugins.front().Vm->Role().Studio);

	Folder clientFolder;
	clientFolder.Add(
		"client",
		R"({"name":"Client Tool","runs":"playtest-client"})",
		"assert(game:GetService('RunService'):IsClient())\n"
	);
	Store clientStore("client-context");
	std::vector<LoadedPlugin> clientPlugins = DiscoverPlugins(clientFolder.Root);
	StartPlugins(clientPlugins, clientStore, {}, PluginRunTarget::PlaytestClient);
	REQUIRE(clientPlugins.size() == 1);
	INFO(clientPlugins.front().Error);
	REQUIRE(clientPlugins.front().Running);
	CHECK_FALSE(clientPlugins.front().Vm->Role().Server);
	CHECK(clientPlugins.front().Vm->Role().Client);
	CHECK(clientPlugins.front().Vm->Role().Studio);
}

TEST_CASE("every plugin gets its own globals", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;

	folder.Add("one", R"({"name": "One"})", "shared = 'one'\n");
	folder.Add("two", R"({"name": "Two"})", "assert(shared == nil, 'saw another plugin\\'s global')\n");

	Store store("plugins");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store);

	// **The assertion is inside the second plugin.** Two plugins sharing a
	// runtime would share a global table, and the one that ran second would see
	// what the first left - so this fails by the second plugin refusing to
	// start rather than by anything here.
	for (const LoadedPlugin &plugin : plugins) {
		INFO(plugin.Manifest.Name << ": " << plugin.Error);
		CHECK(plugin.Running);
	}
}

TEST_CASE("a plugin that will not start does not stop the others", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;

	folder.Add("alpha", R"({"name": "Alpha"})", "local x = 1\n");
	folder.Add("bravo", R"({"name": "Bravo"})", "this is not luau at all ((\n");
	folder.Add("charlie", R"({"name": "Charlie"})", "local y = 2\n");
	folder.Add("delta", R"({"name": "Delta", "main": "missing.luau"})", "local z = 3\n");
	folder.Add("echo", R"({"name": "Echo", "enabled": false})", "local w = 4\n");

	Store store("plugins");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store);

	CHECK(Named(plugins, "Alpha")->Running);
	CHECK(Named(plugins, "Charlie")->Running);

	// Each failure carries its own reason, which is what tells an author which
	// of five plugins is at fault.
	const LoadedPlugin *bravo = Named(plugins, "Bravo");
	CHECK_FALSE(bravo->Running);
	CHECK_FALSE(bravo->Error.empty());

	const LoadedPlugin *delta = Named(plugins, "Delta");
	CHECK_FALSE(delta->Running);
	CHECK(delta->Error.find("missing.luau") != std::string::npos);

	// Switched off is a state, not a failure - it stays on disk and stays listed.
	const LoadedPlugin *echo = Named(plugins, "Echo");
	CHECK_FALSE(echo->Running);
	CHECK(echo->Error == "switched off");
}

TEST_CASE("a plugin that throws every beat is switched off", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;

	folder.Add(
		"faulty",
		R"({"name": "Faulty"})",
		"game:GetService('RunService').Heartbeat:Connect(function()\n"
		"  error('every frame')\n"
		"end)\n"
	);
	folder.Add(
		"steady",
		R"({"name": "Steady"})",
		"beats = 0\n"
		"game:GetService('RunService').Heartbeat:Connect(function()\n"
		"  beats += 1\n"
		"end)\n"
	);

	Store store("plugins");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store);

	REQUIRE(Named(plugins, "Faulty")->Running);
	REQUIRE(Named(plugins, "Steady")->Running);

	for (size_t beat = 0; beat < PLUGIN_FAULT_LIMIT + 2; beat++) {
		BeatPlugins(plugins, 1.0f / 60.0f);
	}

	// **Off rather than logged sixty times a second**, which is the whole of the
	// fault limit: a plugin whose heartbeat raises does it again next frame and
	// every frame after.
	const LoadedPlugin *faulty = Named(plugins, "Faulty");
	CHECK_FALSE(faulty->Running);
	CHECK(faulty->Faults >= PLUGIN_FAULT_LIMIT);
	CHECK_FALSE(faulty->Error.empty());

	// And the one beside it is untouched, which is the property that matters.
	CHECK(Named(plugins, "Steady")->Running);

	// A stopped plugin is not beaten again.
	CHECK(BeatPlugins(plugins, 1.0f / 60.0f) == 1);
}

TEST_CASE(
	"a plugin's task.wait and task.delay resume on its beats in a world that never ticks", "[studio][plugins]"
) {
	engine::scene::EnsureClassTree();
	Folder folder;
	if (GENERATE(false, true)) {
		folder.AddWithMain(
			"waiter",
			R"({"name": "Waiter", "main": "main.js"})",
			"main.js",
			"function mark(name) { const folder = Instance.new('Folder'); folder.Name = name; folder.Parent "
			"= "
			"workspace; }\n"
			"task.delay(0.05, () => mark('Delayed'));\n"
			"game.GetService('RunService').Heartbeat.Connect(() => mark('Beat'));\n"
			"task.spawn(async () => { const waited = await task.wait(0.1); if (waited >= 0.1) "
			"mark('Waited'); "
			"if (time() >= 0.1 && elapsedTime() === time()) mark('Timed'); });\n"
		);
	} else {
		folder.Add(
			"waiter",
			R"({"name": "Waiter"})",
			"local function mark(name)\n"
			"  local folder = Instance.new('Folder')\n"
			"  folder.Name = name\n"
			"  folder.Parent = workspace\n"
			"end\n"
			"task.delay(0.05, mark, 'Delayed')\n"
			"game:GetService('RunService').Heartbeat:Connect(function() mark('Beat') end)\n"
			"local waited = task.wait(0.1)\n"
			"if waited >= 0.1 then mark('Waited') end\n"
			"if time() >= 0.1 and elapsedTime() == time() then mark('Timed') end\n"
		);
	}

	// The edit world: nothing advances its tick.
	Store store("plugins");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store);
	REQUIRE(Named(plugins, "Waiter")->Running);

	const auto marked = [&](std::string_view name) {
		return store.FindFirstChild(engine::scene::WorkspaceOf(store), name) != NULL_ENTITY;
	};
	for (int beat = 0; beat < 2; beat++)
		BeatPlugins(plugins, 1.0f / 60.0f);
	CHECK(marked("Beat"));
	CHECK_FALSE(marked("Delayed"));
	CHECK_FALSE(marked("Waited"));

	for (int beat = 0; beat < 2; beat++)
		BeatPlugins(plugins, 1.0f / 60.0f);
	CHECK(marked("Delayed"));
	CHECK_FALSE(marked("Waited"));

	for (int beat = 0; beat < 3; beat++)
		BeatPlugins(plugins, 1.0f / 60.0f);
	CHECK(marked("Waited"));
	// `time()` reads the same beats, so it moved while the world's clock did not.
	CHECK(marked("Timed"));
	CHECK(store.Time().Tick == 0);
	CHECK(Named(plugins, "Waiter")->Error.empty());
}

TEST_CASE(
	"a plugin's animator previews a buffered clip in a world being edited without saving it",
	"[studio][plugins]"
) {
	engine::scene::EnsureClassTree();
	Folder folder;
	folder.Add(
		"preview",
		R"({"name": "Preview"})",
		"local clip = Instance.new('AnimationBuffer')\n"
		"local records = buffer.create(clip.KeyframeBytes * 2)\n"
		"for index = 0, 1 do\n"
		"  local offset = index * clip.KeyframeBytes\n"
		"  buffer.writef32(records, offset + 4, index)\n"
		"  buffer.writef32(records, offset + 28, math.sin(index * 0.5))\n"
		"  buffer.writef32(records, offset + 32, math.cos(index * 0.5))\n"
		"end\n"
		"assert(clip:BakeAnimation(1, records))\n"
		"clip.Parent = workspace\n"
		"local rig = Instance.new('SkinnedMeshPart')\n"
		"rig.Name = 'Rig'\n"
		"rig.Parent = workspace\n"
		"local root = Instance.new('Bone')\n"
		"root.Parent = rig\n"
		"rig:SetBones({ root })\n"
		"local animator = Instance.new('Animator')\n"
		"animator.Rig = rig\n"
		"animator.EvaluationThrottled = false\n"
		"animator.Parent = rig\n"
		"local animation = Instance.new('Animation')\n"
		"animation.AnimationBuffer = clip\n"
		"animation.Parent = animator\n"
		"local track = Instance.new('AnimationTrack')\n"
		"track.Name = 'Idle'\n"
		"track.Animation = animation\n"
		"track.FadeTime = 0\n"
		"track.WeightTarget = 1\n"
		"track.Looped = true\n"
		"track.IsPlaying = true\n"
		"track.Parent = animator\n"
		"root:GetPropertyChangedSignal('Transform'):Connect(function() rig.Name = 'BoneChanged' end)\n"
	);

	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	const auto world = editor.Universe->Create({.Name = Name("edited")});
	REQUIRE(world.IsValid());
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	editor.Universe->Enter(world, [&](Store &store) { StartPlugins(plugins, store); });
	REQUIRE(Named(plugins, "Preview")->Running);
	REQUIRE_FALSE(editor.IsRunning(world));

	Entity rig = NULL_ENTITY;
	Entity track = NULL_ENTITY;
	Entity bone = NULL_ENTITY;
	editor.Universe->Enter(world, [&](Store &store) {
		rig = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Rig");
		REQUIRE(rig != NULL_ENTITY);
		track = store.FindFirstChild(rig, "Idle", true);
		bone = store.FindFirstChildOfClass(rig, engine::ecs::Classes::Find(Name("Bone")));
	});
	REQUIRE(track != NULL_ENTITY);
	REQUIRE(bone != NULL_ENTITY);

	// Change signals fire at a phase boundary, and nothing here runs phases, so
	// each frame flushes them by hand. The plugin's own setup writes go first.
	size_t fired = 0;
	const auto boundary = [&] {
		editor.Universe->Enter(world, [&](Store &store) {
			fired = store.FlushSignals();
			store.ClearChanges();
			BeatPlugins(plugins, 0.0f);
		});
	};
	boundary();
	editor.Universe->Enter(world, [&](Store &store) {
		if (store.InstanceNameOf(rig) != Name("Rig")) (void)store.SetInstanceName(rig, "Rig");
		store.ClearChanges();
	});

	studio::FactoryPluginProbe::PrepareHistory(editor);
	std::string saved;
	editor.Universe->Enter(world, [&](Store &store) {
		saved = engine::game::WriteInstanceDocument(store, engine::scene::WorkspaceOf(store));
	});
	REQUIRE_FALSE(saved.empty());

	const auto frame = [&] {
		editor.Universe->Enter(world, [&](Store &) { BeatPlugins(plugins, 0.25f); });
		studio::FactoryPluginProbe::Step(editor, 0.25f);
		// The skin palette is what the renderer draws, so that is what is read.
		engine::core::CFrame pose;
		studio::FactoryPluginProbe::PresentPreview(editor, world, [&] {
			editor.Universe->Enter(world, [&](Store &store) {
				(void)engine::render::EvaluateAnimations(store);
				(void)engine::scene::ResolveBones(store);
				engine::render::DrawList drawn;
				drawn.Instances.emplace_back().Source = rig.Id;
				engine::render::CollectSkinPalettes(store, drawn);
				REQUIRE(drawn.JointFrames.size() == 1);
				pose = drawn.JointFrames[0];
			});
		});
		boundary();
		return pose;
	};
	const engine::core::CFrame first = frame();
	const engine::core::CFrame second = frame();
	const engine::core::CFrame third = frame();
	// The preview reaches the picture: the pose moves from frame to frame.
	CHECK_FALSE(first.FuzzyEq(second, 1e-4f));
	CHECK_FALSE(second.FuzzyEq(third, 1e-4f));

	// And never the world: the rows, the document, the modified flag and the
	// undo log are as the plugin authored them, and its listener heard nothing.
	editor.Universe->Enter(world, [&](Store &store) {
		CHECK(store.InstanceNameOf(rig) == Name("Rig"));
		const auto *playing = store.Get<engine::scene::AnimationTrack>(track);
		REQUIRE(playing != nullptr);
		CHECK(playing->Playing);
		CHECK(playing->TimePosition == 0.0f);
		CHECK(store.Get<engine::scene::Bone>(bone)->Transform.FuzzyEq(engine::core::CFrame{}, 0.0f));
		CHECK_FALSE(store.HasResource<engine::scene::AnimationPreview>());
		// The tracks' clock moved and the world's did not.
		CHECK(store.Time().Tick == 0);
		CHECK(engine::game::WriteInstanceDocument(store, engine::scene::WorkspaceOf(store)) == saved);
	});
	CHECK_FALSE(editor.HasUnsavedChanges());
	CHECK_FALSE(studio::FactoryPluginProbe::CanUndo(editor));

	// The listener does hear an authored write to the same row.
	editor.Universe->Enter(world, [&](Store &store) {
		engine::scene::Bone authored = *store.Get<engine::scene::Bone>(bone);
		authored.Transform = engine::core::CFrame(engine::core::Vector3{0.0f, 1.0f, 0.0f});
		store.Set(bone, authored);
	});
	boundary();
	editor.Universe->Enter(world, [&](Store &store) {
		CHECK(store.InstanceNameOf(rig) == Name("BoneChanged"));
	});
	CHECK(fired == 1);
	CHECK(Named(plugins, "Preview")->Error.empty());
}

TEST_CASE("restarting a plugin drops callbacks owned by its old runtime", "[studio][plugins]") {
	LoadedPlugin plugin;
	plugin.Manifest.Name = "Rejected";
	plugin.Error = "invalid definition";
	plugin.DefinitionValid = false;
	plugin.OnUndo = engine::script::HostCallback{11};
	plugin.OnRedo = engine::script::HostCallback{12};
	plugin.OnRecordingStarted = engine::script::HostCallback{13};
	plugin.OnRecordingFinished = engine::script::HostCallback{14};

	std::vector<LoadedPlugin> plugins;
	plugins.push_back(std::move(plugin));
	Store store("callbacks");
	StartPlugins(plugins, store);

	CHECK_FALSE(plugins.front().OnUndo.Valid());
	CHECK_FALSE(plugins.front().OnRedo.Valid());
	CHECK_FALSE(plugins.front().OnRecordingStarted.Valid());
	CHECK_FALSE(plugins.front().OnRecordingFinished.Valid());
}

// --- the selection bridge ------------------------------------------------------

TEST_CASE("a plugin reads the selection as a component", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	REQUIRE(RegisterSelectionComponent());

	// **A tag, so the query is the whole API.** There is no selection function
	// for a plugin to call, and this is why: a selection is per-entity state
	// about the world, which is what a component is for.
	const engine::ecs::ComponentId id = engine::ecs::Components::Find(Name(std::string(SELECTED_COMPONENT)));
	REQUIRE(id.IsValid());
	REQUIRE(engine::ecs::Schemas::Of(id) != nullptr);
	CHECK(engine::ecs::Schemas::Of(id)->Fields().empty());

	Store store("plugins");
	const Entity chosen = store.CreateInstance(engine::scene::PartClass(), "Chosen");
	const Entity ignored = store.CreateInstance(engine::scene::PartClass(), "Ignored");

	store.SetComponent(chosen, id, nullptr);

	const engine::ecs::ComponentId terms[] = {id};
	CHECK(store.CountMatching(terms) == 1);

	std::vector<Entity> found;
	store.EachMatching(terms, [&found](Entity entity) { found.push_back(entity); });
	REQUIRE(found.size() == 1);
	CHECK(found.front() == chosen);
	CHECK(found.front() != ignored);

	// And a plugin can change it, which is what makes the bridge two-way.
	Folder folder;
	folder.Add(
		"selector",
		R"({"name": "Selector"})",
		"local chosen = World:Query('studio.Selected')\n"
		"assert(#chosen == 1, 'the selection did not cross, got ' .. #chosen)\n"
		"assert(chosen[1].Name == 'Chosen', 'the wrong instance crossed')\n"
	);

	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store);

	INFO(plugins.front().Error);
	CHECK(plugins.front().Running);
}

// --- the editor's surface ------------------------------------------------------
//
// **A stand-in host rather than a live `Editor`.** Starting one needs a window,
// a renderer and a universe; what these cases are about is the *shape* a plugin
// sees - that a toolbar answers an id, that a button's handler is held and can
// be called, that the widget calls are refused outside a render. The editor's
// own implementation is `PluginSurface.cpp` and is exercised by running it.

namespace {
	using engine::script::HostArguments;
	using engine::script::HostCallback;
	using engine::script::HostSurface;
	using engine::script::HostTag;
	using engine::script::HostValue;

	// The same surface shape `PluginSurface` offers, over a plugin's own record.
	class Surface final : public HostSurface {
	  public:
		explicit Surface(LoadedPlugin &plugin) : Plugin(plugin) {}

		std::string_view GlobalName() const override {
			return "plugin";
		}

		std::vector<std::string> Names() const override {
			return {
				"CreateToolbar",
				"CreateToolbarTab",
				"CreateToolbarRow",
				"CreateToolbarColumn",
				"CreateButton",
				"CreateLabel",
				"SetToolCell",
				"CreateWidget",
				"SetWidgetRender",
				"Label",

				// A dotted name is a service, which is how the editor offers
				// `Selection` - see `PluginSurface.cpp`.
				"Selection.Get",
				"Selection.Set",
			};
		}

		bool Call(
			std::string_view name, HostArguments arguments, HostValue &result, std::string &failure
		) override {
			const auto text = [&](size_t at) {
				return at < arguments.size() ? std::string(arguments[at].AsText()) : std::string{};
			};

			if (name == "CreateToolbar" || name == "CreateToolbarTab") {
				PluginToolbar toolbar;
				toolbar.Name = text(0);
				if (name == "CreateToolbarTab" && text(2) == "Pinned") {
					toolbar.Placement = PluginToolbarPlacement::Pinned;
				}
				Plugin.Toolbars.push_back(std::move(toolbar));
				result = HostValue::Of(static_cast<double>(Plugin.Toolbars.size()));
				return true;
			}
			if (name == "CreateToolbarRow" || name == "CreateToolbarColumn") {
				const auto bar = static_cast<size_t>(arguments[0].AsNumber(0.0));
				if (bar < 1 || bar > Plugin.Toolbars.size()) {
					failure = "no such toolbar";
					return false;
				}
				auto &tracks = name == "CreateToolbarRow" ? Plugin.Toolbars[bar - 1].Rows
														  : Plugin.Toolbars[bar - 1].Columns;
				const float width = name == "CreateToolbarColumn" && arguments.size() > 2 &&
											arguments[2].Tag == HostTag::Number
										? static_cast<float>(arguments[2].Number)
										: 0.0f;
				tracks.push_back(PluginToolbarTrack{text(1), width});
				result = HostValue::Of(static_cast<double>(tracks.size()));
				return true;
			}
			if (name == "CreateButton") {
				const auto bar = static_cast<size_t>(arguments[0].AsNumber(0.0));
				if (bar < 1 || bar > Plugin.Toolbars.size()) {
					failure = "no such toolbar";
					return false;
				}

				PluginButton button;
				button.Name = text(1);
				button.Tooltip = text(2);
				if (arguments.size() > 3 && arguments[3].Tag == HostTag::Callback) {
					button.OnClick = arguments[3].Callback;
				}

				Plugin.Toolbars[bar - 1].Buttons.push_back(button);
				result = HostValue::Of(static_cast<double>(Plugin.Toolbars[bar - 1].Buttons.size()));
				return true;
			}
			if (name == "CreateLabel") {
				const auto bar = static_cast<size_t>(arguments[0].AsNumber(0.0));
				if (bar < 1 || bar > Plugin.Toolbars.size()) {
					failure = "no such toolbar";
					return false;
				}
				PluginButton label;
				label.Name = text(1);
				label.Kind = PluginControlKind::Label;
				Plugin.Toolbars[bar - 1].Buttons.push_back(std::move(label));
				result = HostValue::Of(static_cast<double>(Plugin.Toolbars[bar - 1].Buttons.size()));
				return true;
			}
			if (name == "SetToolCell") {
				const auto bar = static_cast<size_t>(arguments[0].AsNumber(0.0));
				const auto tool = static_cast<size_t>(arguments[1].AsNumber(0.0));
				const auto row = static_cast<size_t>(arguments[2].AsNumber(0.0));
				const auto column = static_cast<size_t>(arguments[3].AsNumber(0.0));
				if (bar < 1 || bar > Plugin.Toolbars.size() || tool < 1 ||
					tool > Plugin.Toolbars[bar - 1].Buttons.size() || row < 1 ||
					row > Plugin.Toolbars[bar - 1].Rows.size() || column < 1 ||
					column > Plugin.Toolbars[bar - 1].Columns.size()) {
					failure = "no such toolbar cell";
					return false;
				}
				PluginButton &button = Plugin.Toolbars[bar - 1].Buttons[tool - 1];
				button.Row = Plugin.Toolbars[bar - 1].Rows[row - 1].Id;
				button.Column = Plugin.Toolbars[bar - 1].Columns[column - 1].Id;
				return true;
			}
			if (name == "CreateWidget") {
				PluginWidget widget;
				widget.Title = text(0);
				widget.Open = true;
				Plugin.Widgets.push_back(std::move(widget));
				result = HostValue::Of(static_cast<double>(Plugin.Widgets.size()));
				return true;
			}
			if (name == "SetWidgetRender") {
				const auto at = static_cast<size_t>(arguments[0].AsNumber(0.0));
				if (at < 1 || at > Plugin.Widgets.size() || arguments[1].Tag != HostTag::Callback) {
					failure = "SetWidgetRender takes a widget and a function";
					return false;
				}
				Plugin.Widgets[at - 1].Render = arguments[1].Callback;
				return true;
			}
			if (name == "Selection.Get") {
				std::vector<HostValue> held;
				for (const std::string &selected : Selected) {
					held.push_back(HostValue::Of(std::string_view(selected)));
				}
				result = HostValue::List(std::move(held));
				return true;
			}
			if (name == "Selection.Set") {
				// The same rule `PluginSurface` applies: an array of the right
				// kind of thing, validated whole before anything changes.
				const HostValue &value = arguments.empty() ? HostValue{} : arguments[0];

				if (value.Tag != HostTag::Array) {
					failure = std::string("Selection:Set expects an array, and was given ") +
							  engine::script::Describe(value.Tag);
					return false;
				}

				// **Skipped rather than refused**, which is the editor's rule:
				// the argument being the wrong shape is the call being wrong,
				// and an item that has gone is the world having moved on.
				std::vector<std::string> wanted;
				for (const HostValue &item : value.Items) {
					if (item.Tag != HostTag::String) {
						Ignored++;
						continue;
					}
					wanted.emplace_back(item.AsText());
				}

				Selected = std::move(wanted);
				return true;
			}
			if (name == "Label") {
				if (!Drawing) {
					failure = "Label may only be called while a widget is drawing";
					return false;
				}
				Drawn.push_back(text(0));
				return true;
			}
			return false;
		}

		LoadedPlugin &Plugin;
		bool Drawing = false;
		std::vector<std::string> Drawn;
		std::vector<std::string> Selected;
		size_t Ignored = 0;
	};
}

TEST_CASE("a plugin creates toolbars and buttons at its top level", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;

	folder.Add(
		"tools",
		R"({"name": "Tools"})",
		"local bar = plugin.CreateToolbar('My Tools')\n"
		"assert(bar == 1, 'the first toolbar is 1, got ' .. tostring(bar))\n"
		"pressed = 0\n"
		"plugin.CreateButton(bar, 'Align', 'Align the selection', function()\n"
		"  pressed += 1\n"
		"end)\n"
		"plugin.CreateButton(bar, 'Clear', '', function() end)\n"
	);

	Store store("plugins");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);

	Surface *surface = nullptr;
	StartPlugins(plugins, store, [&surface](LoadedPlugin &plugin) {
		auto made = std::make_unique<Surface>(plugin);
		surface = made.get();
		return made;
	});

	REQUIRE(plugins.size() == 1);
	INFO(plugins.front().Error);
	REQUIRE(plugins.front().Running);

	// **The top level is where a plugin builds its toolbar**, which is why the
	// host is installed before the entry script rather than after it.
	REQUIRE(plugins.front().Toolbars.size() == 1);
	CHECK(plugins.front().Toolbars[0].Name == "My Tools");
	REQUIRE(plugins.front().Toolbars[0].Buttons.size() == 2);
	CHECK(plugins.front().Toolbars[0].Buttons[0].Name == "Align");
	CHECK(plugins.front().Toolbars[0].Buttons[0].Tooltip == "Align the selection");

	// The handler crossed and can be called from the editor's frame, which is
	// the whole reason a button is possible at all.
	const HostCallback click = plugins.front().Toolbars[0].Buttons[0].OnClick;
	REQUIRE(click.Valid());
	CHECK(plugins.front().Vm->Invoke(click, {}));
	CHECK(plugins.front().Vm->Invoke(click, {}));

	(void)surface;
}

TEST_CASE("Luau and JavaScript plugins configure the same viewport grid", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	folder.AddWithMain(
		"grid-luau",
		R"({"name":"Grid Luau","main":"main.luau"})",
		"main.luau",
		"plugin.SetViewportOption('Grid Step', 2.5)\n"
		"plugin.SetViewportOption('Grid Major', 6)\n"
		"plugin.SetViewportOption('Grid Offset X', 12)\n"
		"plugin.SetViewportOption('Grid Colour', '#336699')\n"
		"plugin.SetViewportOption('Particles', false)\n"
		"plugin.SetViewportOption('Baked Probes', true)\n"
		"local bar = plugin.CreateToolbar('Grid Controls')\n"
		"plugin.CreateDropdown(bar, 'Spacing', '', {'Fine', 'Coarse'}, 1, function() end)\n"
		"assert(plugin.GetViewportOption('Grid Step') == 2.5)\n"
		"assert(plugin.GetViewportOption('Grid Major') == 6)\n"
		"assert(plugin.GetViewportOption('Grid Offset X') == 12)\n"
		"assert(plugin.GetViewportOption('Grid Colour') == '336699FF')\n"
		"assert(plugin.GetViewportOption('Particles') == false)\n"
		"assert(plugin.GetViewportOption('Baked Probes') == true)\n"
	);
	folder.AddWithMain(
		"grid-js",
		R"({"name":"Grid JavaScript","main":"main.js"})",
		"main.js",
		"plugin.SetViewportOption('Grid Scale', 3.5);\n"
		"plugin.SetViewportOption('Grid Size', 900);\n"
		"plugin.SetViewportOption('Grid Offset Z', -24);\n"
		"plugin.SetViewportOption('Grid Axis X Color', '#CC3344');\n"
		"const bar = plugin.CreateToolbar('Grid Controls JS');\n"
		"plugin.CreateDropdown(bar, 'Spacing', '', ['Fine', 'Coarse'], 2, function() {});\n"
		"if (plugin.GetViewportOption('Grid Scale') !== 3.5) throw new Error('step');\n"
		"if (plugin.GetViewportOption('Grid Size') !== 900) throw new Error('reach');\n"
		"if (plugin.GetViewportOption('Grid Offset Z') !== -24) throw new Error('offset');\n"
		"if (plugin.GetViewportOption('Grid Axis X Colour') !== 'CC3344FF') throw new Error('colour');\n"
	);

	studio::Editor editor;
	Store store("plugin-grid-options");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store, [&editor, &store](LoadedPlugin &plugin) {
		return studio::MakePluginSurface(editor, plugin, store);
	});

	REQUIRE(plugins.size() == 2);
	for (const LoadedPlugin &plugin : plugins) {
		INFO(plugin.Manifest.Name << ": " << plugin.Error);
		CHECK(plugin.Running);
		REQUIRE(plugin.Toolbars.size() == 1);
		REQUIRE(plugin.Toolbars.front().Buttons.size() == 1);
		CHECK(plugin.Toolbars.front().Buttons.front().Kind == PluginControlKind::Dropdown);
		CHECK(plugin.Toolbars.front().Buttons.front().Options.size() == 2);
	}
}

TEST_CASE("a Luau plugin declares a pinned toolbar grid and label", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	folder.Add(
		"grid-tools",
		R"({"name": "Grid Tools"})",
		"local bar = plugin.CreateToolbarTab('Transport', 'transport', 'Pinned')\n"
		"local row = plugin.CreateToolbarRow(bar, 'primary')\n"
		"local left = plugin.CreateToolbarColumn(bar, 'left')\n"
		"local right = plugin.CreateToolbarColumn(bar, 'right', 240)\n"
		"local action = plugin.CreateButton(bar, 'Act', '', function() end)\n"
		"local status = plugin.CreateLabel(bar, 'Ready')\n"
		"plugin.SetToolCell(bar, action, row, left)\n"
		"plugin.SetToolCell(bar, status, row, right)\n"
	);

	Store store("plugins");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store, [](LoadedPlugin &plugin) { return std::make_unique<Surface>(plugin); });

	INFO(plugins.front().Error);
	REQUIRE(plugins.front().Running);
	REQUIRE(plugins.front().Toolbars.size() == 1);
	const PluginToolbar &toolbar = plugins.front().Toolbars.front();
	CHECK(toolbar.Placement == PluginToolbarPlacement::Pinned);
	REQUIRE(toolbar.Rows.size() == 1);
	REQUIRE(toolbar.Columns.size() == 2);
	REQUIRE(toolbar.Buttons.size() == 2);
	CHECK(toolbar.Buttons[0].Row == "primary");
	CHECK(toolbar.Buttons[0].Column == "left");
	CHECK(toolbar.Columns[1].Width == 240.0f);
	CHECK(toolbar.Buttons[1].Kind == PluginControlKind::Label);
	CHECK(toolbar.Buttons[1].Column == "right");
}

TEST_CASE("a dock widget exposes its retained DockWidgetPluginGui", "[studio][plugins][gui]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	folder.Add(
		"retained-panel",
		R"({"name": "Retained Panel"})",
		"local widget = plugin.CreateWidget('Retained', true)\n"
		"local root = plugin.GetWidgetGui(widget)\n"
		"assert(root:IsA('PluginGui'))\n"
		"local button = Instance.new('TextButton')\n"
		"button.Name = 'Action'\n"
		"button.Size = UDim2.fromScale(1, 1)\n"
		"button.Parent = root\n"
	);

	studio::Editor editor;
	Store store("plugin-retained-widget");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store, [&editor, &store](LoadedPlugin &plugin) {
		return studio::MakePluginSurface(editor, plugin, store);
	});

	REQUIRE(plugins.size() == 1);
	INFO(plugins.front().Error);
	REQUIRE(plugins.front().Running);
	REQUIRE(plugins.front().Widgets.size() == 1);
	const Entity root = plugins.front().Widgets.front().Gui;
	REQUIRE(store.Alive(root));
	CHECK(store.IsA(root, engine::gui::GuiClass("DockWidgetPluginGui")));
	std::vector<Entity> children;
	store.EachChild(root, [&](Entity child) { children.push_back(child); });
	REQUIRE(children.size() == 1);
	CHECK(store.IsA(children.front(), engine::gui::GuiClass("TextButton")));
	plugins.clear();
	CHECK_FALSE(store.Alive(root));
}

TEST_CASE("a growing widget callback keeps its close state", "[studio][plugins][gui]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	const auto path = folder.Root / "config" / "plugins" / "growing-widget";
	std::filesystem::create_directories(path);
	std::ofstream(path / "plugin.json") << R"({"name":"Growing Widget"})";
	std::ofstream(path / "main.luau") << "local panel = plugin.CreateWidget('Original', true)\n"
										 "local done = false\n"
										 "plugin.SetWidgetRender(panel, function()\n"
										 "  if done then return end\n"
										 "  done = true\n"
										 "  for i = 1, 32 do plugin.CreateWidget('Extra ' .. i, false) end\n"
										 "  plugin.SetWidgetOpen(panel, false)\n"
										 "end)\n";
	struct Context {
		ImGuiContext *Handle = ImGui::CreateContext();
		Context() {
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = ImVec2(1280, 720);
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}
		~Context() {
			ImGui::DestroyContext(Handle);
		}
	} context;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("widget-world")});
	editor.LoadPlugins();
	REQUIRE(editor.ScriptPlugins.size() == 1);
	REQUIRE(editor.ScriptPlugins.front().Running);
	REQUIRE(editor.ScriptPlugins.front().Widgets.size() == 1);
	const Entity gui = editor.ScriptPlugins.front().Widgets.front().Gui;
	ImGui::NewFrame();
	editor.DrawPluginWidgets();
	ImGui::Render();
	CHECK_FALSE(editor.ScriptPlugins.front().Widgets.front().Open);
	editor.Universe->Enter(editor.Active, [&](Store &store) {
		const auto *layer = store.Get<engine::gui::Layer>(gui);
		REQUIRE(layer != nullptr);
		CHECK_FALSE(layer->Enabled);
	});
}

TEST_CASE("plugin widget text boxes accept supplementary Unicode", "[studio][plugins][gui][input]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	const auto path = folder.Root / "config" / "plugins" / "text-widget";
	std::filesystem::create_directories(path);
	std::ofstream(path / "plugin.json") << R"({"name":"Text Widget"})";
	std::ofstream(path / "main.luau") << "local widget = plugin.CreateWidget('Text', true)\n"
										 "local entry = Instance.new('TextBox')\n"
										 "entry.Name = 'Entry'\n"
										 "entry.Size = UDim2.fromOffset(180, 40)\n"
										 "entry.Parent = plugin.GetWidgetGui(widget)\n";
	struct Context {
		ImGuiContext *Handle = ImGui::CreateContext();
		Context() {
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = ImVec2(1280, 720);
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}
		~Context() {
			ImGui::DestroyContext(Handle);
		}
	} context;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("widget-input")});
	editor.Universe->Enter(editor.Active, [](Store &store) { (void)engine::gui::InstallGuiServices(store); });
	editor.LoadPlugins();
	REQUIRE(editor.ScriptPlugins.size() == 1);
	INFO(editor.ScriptPlugins.front().Error);
	REQUIRE(editor.ScriptPlugins.front().Running);
	REQUIRE(editor.ScriptPlugins.front().Widgets.size() == 1);
	const Entity gui = editor.ScriptPlugins.front().Widgets.front().Gui;
	Entity entry;
	editor.Universe->Enter(editor.Active, [&](Store &store) {
		entry = store.FindFirstChild(gui, "Entry");
		REQUIRE(entry != engine::ecs::NULL_ENTITY);
		REQUIRE(engine::gui::Focus(store, entry));
	});
	ImGui::NewFrame();
	ImGui::SetNextWindowFocus();
	editor.DrawPluginWidgets();
	ImGui::Render();
	const std::string window =
		studio::PluginWidgetLabel(editor.ScriptPlugins.front(), editor.ScriptPlugins.front().Widgets.front());
	ImGui::SetWindowFocus(window.c_str());
	ImGui::GetIO().AddInputCharactersUTF8("hello caf\xC3\xA9 \xF0\x9F\x98\x80");
	ImGui::NewFrame();
	editor.DrawPluginWidgets();
	CHECK(editor.GuiTextInputFrame == ImGui::GetFrameCount());
	ImGui::Render();
	editor.Universe->Enter(editor.Active, [&](const Store &store) {
		const auto *label = store.Get<engine::gui::Label>(entry);
		REQUIRE(label != nullptr);
		CHECK(label->Text == "hello caf\xC3\xA9 \xF0\x9F\x98\x80");
	});
	editor.Universe->Enter(editor.Active, [&](Store &store) {
		auto *element = store.GetMutable<engine::gui::Element>(entry);
		REQUIRE(element != nullptr);
		element->Visible = false;
	});
	ImGui::GetIO().AddInputCharactersUTF8("x");
	ImGui::NewFrame();
	editor.DrawPluginWidgets();
	CHECK(editor.GuiTextInputFrame != ImGui::GetFrameCount());
	ImGui::Render();
	editor.Universe->Enter(editor.Active, [&](const Store &store) {
		const auto *label = store.Get<engine::gui::Label>(entry);
		REQUIRE(label != nullptr);
		CHECK(label->Text == "hello caf\xC3\xA9 \xF0\x9F\x98\x80");
	});
	ImGui::NewFrame();
	ImGui::SetNextWindowFocus();
	ImGui::Begin("other panel");
	CHECK(ImGui::IsWindowFocused());
	ImGui::End();
	editor.DrawPluginWidgets();
	CHECK(editor.GuiTextInputFrame != ImGui::GetFrameCount());
	ImGui::Render();
}

TEST_CASE("a widget renders through its callback and only then", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;

	folder.Add(
		"panel",
		R"({"name": "Panel"})",
		"local widget = plugin.CreateWidget('Align', true)\n"
		"plugin.SetWidgetRender(widget, function()\n"
		"  plugin.Label('drawn')\n"
		"end)\n"
	);

	Store store("plugins");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);

	Surface *surface = nullptr;
	StartPlugins(plugins, store, [&surface](LoadedPlugin &plugin) {
		auto made = std::make_unique<Surface>(plugin);
		surface = made.get();
		return made;
	});

	REQUIRE(plugins.front().Running);
	REQUIRE(surface != nullptr);
	REQUIRE(plugins.front().Widgets.size() == 1);
	CHECK(plugins.front().Widgets[0].Title == "Align");
	CHECK(plugins.front().Widgets[0].Open);

	const HostCallback render = plugins.front().Widgets[0].Render;
	REQUIRE(render.Valid());

	// **Inside the gate**, which is where the editor calls it from.
	surface->Drawing = true;
	CHECK(plugins.front().Vm->Invoke(render, {}));
	surface->Drawing = false;

	REQUIRE(surface->Drawn.size() == 1);
	CHECK(surface->Drawn.front() == "drawn");

	// **Outside it the same call is refused**, because a `Label` from a
	// heartbeat would draw into whatever window the editor was building. The
	// invoke fails, which is what the fault counter reads.
	CHECK_FALSE(plugins.front().Vm->Invoke(render, {}));
	CHECK(surface->Drawn.size() == 1);
}

TEST_CASE("a plugin that misuses the surface is refused, not crashed", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;

	// Every one of these is a plugin author's ordinary mistake, and each has to
	// arrive as a script error rather than as an editor that is no longer there.
	folder.Add(
		"wrong",
		R"({"name": "Wrong"})",
		"local ok, message = pcall(function() plugin.CreateButton(99, 'x', '', function() end) end)\n"
		"assert(not ok, 'a button on a toolbar that does not exist was accepted')\n"
		"assert(string.find(message, 'toolbar') ~= nil, 'the reason was lost: ' .. message)\n"
		"\n"
		"local caught = pcall(function() plugin.Label('outside a widget') end)\n"
		"assert(not caught, 'a widget call from the top level was accepted')\n"
		"\n"
		"assert(plugin.NoSuchThing == nil, 'an unlisted name is a member')\n"
	);

	Store store("plugins");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store, [](LoadedPlugin &plugin) { return std::make_unique<Surface>(plugin); });

	INFO(plugins.front().Error);
	CHECK(plugins.front().Running);
}

TEST_CASE("the selection is a service, not a plugin call", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;

	// **Roblox's shape exactly**, which is the point of moving it: somebody who
	// has written a Studio plugin already types this.
	folder.Add(
		"selection",
		R"({"name": "Selection user"})",
		"local Selection = game:GetService('Selection')\n"
		"assert(Selection == _G_unused or type(Selection) == 'table', 'no Selection service')\n"
		"assert(type(Selection.Get) == 'function', 'Selection has no Get')\n"
		"\n"
		"Selection:Set({ 'a', 'b' })\n"
		"local held = Selection:Get()\n"
		"assert(#held == 2, 'the selection did not come back, got ' .. #held)\n"
		"assert(held[1] == 'a', 'the wrong entry')\n"
		"\n"
		"-- **An empty array deselects everything**, which is the whole of what\n"
		"-- it means. It was refused before an empty table read as an array.\n"
		"Selection:Set({})\n"
		"assert(#Selection:Get() == 0, 'an empty array did not deselect')\n"
		"\n"
		"-- And it is not on the plugin table any more.\n"
		"assert(plugin.GetSelection == nil, 'GetSelection is still a plugin call')\n"
		"assert(plugin.SetSelection == nil, 'SetSelection is still a plugin call')\n"
	);

	Store store("plugins");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);

	Surface *surface = nullptr;
	StartPlugins(plugins, store, [&surface](LoadedPlugin &plugin) {
		auto made = std::make_unique<Surface>(plugin);
		surface = made.get();
		return made;
	});

	INFO(plugins.front().Error);
	REQUIRE(plugins.front().Running);
	REQUIRE(surface != nullptr);
	CHECK(surface->Selected.empty());
}

TEST_CASE("Selection refuses the wrong shape and skips the wrong items", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;

	// **Two mistakes, two answers.** The argument being the wrong shape is the
	// call being wrong and is refused; an item that is not selectable is the
	// world having moved on and is skipped with a warning, so a plugin
	// selecting the results of a query it ran three frames ago ends up with the
	// ones that are still there.
	folder.Add(
		"strict",
		R"({"name": "Strict"})",
		"local Selection = game:GetService('Selection')\n"
		"\n"
		"local function refused(body)\n"
		"  local ok, message = pcall(body)\n"
		"  assert(not ok, 'that was accepted and should not have been')\n"
		"  return message\n"
		"end\n"
		"\n"
		"-- The shape. Every one of these is what somebody types before they\n"
		"-- read anything, and each has to arrive as a message.\n"
		"local bare = refused(function() Selection:Set('a') end)\n"
		"assert(string.find(bare, 'array') ~= nil, 'the reason was lost: ' .. bare)\n"
		"assert(string.find(bare, 'string') ~= nil, 'it did not say what it got: ' .. bare)\n"
		"\n"
		"refused(function() Selection:Set(nil) end)\n"
		"refused(function() Selection:Set() end)\n"
		"refused(function() Selection:Set(7) end)\n"
		"refused(function() Selection:Set({ a = 1 }) end)\n"
		"\n"
		"-- The items. A bad one does not fail the call; the good ones land.\n"
		"Selection:Set({ 'a', 7, 'c', false })\n"
		"local held = Selection:Get()\n"
		"assert(#held == 2, 'the good items did not land, got ' .. #held)\n"
		"assert(held[1] == 'a' and held[2] == 'c', 'the wrong ones landed')\n"
		"\n"
		"-- **An array whose every item was skipped clears it**, which is the\n"
		"-- honest reading: the plugin asked for a selection of things that are\n"
		"-- not there.\n"
		"Selection:Set({ 1, 2, 3 })\n"
		"assert(#Selection:Get() == 0, 'a wholly bad list left the old selection')\n"
	);

	Store store("plugins");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);

	Surface *surface = nullptr;
	StartPlugins(plugins, store, [&surface](LoadedPlugin &plugin) {
		auto made = std::make_unique<Surface>(plugin);
		surface = made.get();
		return made;
	});

	INFO(plugins.front().Error);
	REQUIRE(plugins.front().Running);
	REQUIRE(surface != nullptr);
	CHECK(surface->Selected.empty());

	// Five items were skipped across the two calls, which is what the warning
	// counts.
	CHECK(surface->Ignored == 5);
}

namespace {
	void WriteFile(const std::filesystem::path &path, const char *text) {
		std::filesystem::create_directories(path.parent_path());
		std::ofstream(path) << text;
	}
}

TEST_CASE("a playtest client plugin builds its tree in a replica", "[studio][plugins][replication]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	const std::filesystem::path root = folder.Root / "replica-tool";
	WriteFile(root / "plugin.json", R"({"name": "Replica Tool", "runs": "playtest-client"})");
	WriteFile(
		root / "main.luau",
		"assert(require('./lib').answer == 42)\n"
		"assert(require(script.Parent.Kit.Tool) == 7, 'a script in a model file builds in a replica')\n"
		"assert(script.Parent.Config.Inner.Value == 'kept', 'a model property is written locally')\n"
		"local made = Instance.new('Folder')\n"
		"made.Parent = script.Parent\n"
		"ran = true\n"
	);
	WriteFile(root / "lib.luau", "return {answer = 42}\n");
	WriteFile(
		root / "Config.model.json",
		R"({"className": "Folder", "children": [{"name": "Inner", "className": "StringValue", "properties": {"Value": "kept"}}]})"
	);
	WriteFile(
		root / "Kit.rbxmx",
		R"(<roblox version="4"><Item class="Folder"><Properties><string name="Name">Kit</string></Properties>)"
		R"(<Item class="ModuleScript"><Properties><string name="Name">Tool</string>)"
		R"(<ProtectedString name="Source"><![CDATA[return 7]]></ProtectedString></Properties></Item></Item></roblox>)"
	);

	Store replica("replica-plugin");
	const Entity game =
		replica.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Folder")), "Game");
	replica.SetAdoptOnly(true);
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, replica, {}, PluginRunTarget::PlaytestClient);
	REQUIRE(plugins.size() == 1);
	INFO(plugins.front().Error);
	REQUIRE(plugins.front().Running);

	const Entity instance = plugins.front().Tree.Instance();
	CHECK(Store::IsPredicted(instance));
	CHECK(Store::IsPredicted(replica.ParentOf(instance)));
	CHECK(Store::IsPredicted(replica.FindFirstChild(instance, "Config")));

	// Authority over the game's own rows is unchanged.
	CHECK(
		replica.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Folder")), "x") == NULL_ENTITY
	);
	std::string renamed = "Renamed";
	CHECK_FALSE(replica.SetProperty(game, engine::core::Name("Name"), &renamed, sizeof(renamed)));
}

TEST_CASE("a plugin folder is its instance tree and require follows it", "[studio][plugins][require]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	const std::filesystem::path root = folder.Root / "anatomy";
	WriteFile(root / "plugin.json", R"({"name": "Anatomy"})");
	WriteFile(
		root / "main.luau",
		"local a = require('./core/a')\n"
		"assert(a.value == 42, 'core/a sees shared/b')\n"
		"assert(require(script.Parent.core.a) == a, 'a path and an instance are one module')\n"
		"assert(script.Parent:IsA('Plugin'))\n"
		"assert(script.Parent.Parent:IsA('PluginGuiService'))\n"
		"assert(script.Parent.Config.Inner:IsA('Folder'), 'a model.json is its instances')\n"
		"local ok, refused = pcall(require, '../../outside')\n"
		"assert(not ok and string.find(refused, \"leaves plugin 'Anatomy'\"), refused)\n"
		"local ok2, cycle = pcall(require, './loop/x')\n"
		"assert(not ok2 and string.find(cycle, \"'loop/y.luau' requires 'loop/x.luau'\"), cycle)\n"
		"local ok3, line = pcall(require, './broken')\n"
		"assert(not ok3 and string.find(line, 'broken.luau:2'), line)\n"
		"ran = (ran or 0) + 1\n"
	);
	WriteFile(root / "core" / "a.luau", "local b = require('../shared/b')\nreturn {value = b.base * 2}\n");
	WriteFile(root / "shared" / "b.luau", "return {base = 21}\n");
	WriteFile(root / "loop" / "x.luau", "return require('./y')\n");
	WriteFile(root / "loop" / "y.luau", "return require('./x')\n");
	WriteFile(root / "broken.luau", "local x = 1\nerror('boom')\n");
	WriteFile(root / "extra.server.luau", "assert(script.Name == 'extra')\n");
	WriteFile(
		root / "Config.model.json",
		R"({"className": "Folder", "children": [{"name": "Inner", "className": "Folder"}]})"
	);

	Store store("plugin-require");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store);
	REQUIRE(plugins.size() == 1);
	INFO(plugins.front().Error);
	REQUIRE(plugins.front().Running);

	const Entity service = store.FindFirstRoot("PluginGuiService");
	REQUIRE(service != NULL_ENTITY);
	CHECK(store.Has<engine::ecs::NotArchivable>(service));
	const Entity instance = plugins.front().Tree.Instance();
	CHECK(store.ParentOf(instance) == service);
	CHECK(store.InstanceNameOf(instance).Text() == "Anatomy");
	const Entity core = store.FindFirstChild(instance, "core");
	REQUIRE(core != NULL_ENTITY);
	CHECK(store.IsA(store.FindFirstChild(core, "a"), engine::script::ModuleScriptClass()));
	CHECK(store.IsA(store.FindFirstChild(instance, "extra"), engine::script::ScriptClass()));

	// A world script never runs a plugin's scripts: the plugin host does.
	CHECK(engine::script::ScriptsIn(store, true, true).empty());

	plugins.clear();
	CHECK_FALSE(store.Alive(instance));
}

TEST_CASE("plugin is a Plugin instance with Roblox's members", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	folder.Add(
		"roblox",
		R"({"name": "Roblox Shaped", "id": "roblox-shaped"})",
		"assert(plugin.Name == 'Roblox Shaped')\n"
		"assert(plugin:IsA('Plugin'))\n"
		"local toolbar = plugin:CreateToolbar('Shapes')\n"
		"assert(toolbar.Parent == plugin)\n"
		"local button = toolbar:CreateButton('make', 'Make a shape', 'rbxassetid://1', 'Make')\n"
		"button.ClickableWhenViewportHidden = true\n"
		"clicks = 0\n"
		"button.Click:Connect(function() clicks += 1; plugin:SetSetting('clicks', clicks) end)\n"
		"assert(plugin:GetSetting('missing') == nil)\n"
		"local info = DockWidgetPluginGuiInfo.new(Enum.InitialDockState.Float, true, false, 200, 300, 150, "
		"150)\n"
		"local widget = plugin:CreateDockWidgetPluginGui('ShapePanel', info)\n"
		"widget.Title = 'Shape Panel'\n"
		"assert(widget.Title == 'Shape Panel' and widget.Enabled)\n"
		"assert(widget.Parent == game:GetService('PluginGuiService'))\n"
		"Instance.new('Frame').Parent = widget\n"
		"local action = plugin:CreatePluginAction('shape.make', 'Make Shape', 'Makes one', '', true)\n"
		"assert(action.ActionId == 'shape.make')\n"
		"assert(plugin.CreateToolbar ~= nil and type(plugin.CreateWidget) == 'function')\n"
		"plugin.Deactivation:Connect(function() deactivated = true end)\n"
		"plugin:Activate(true)\n"
		"assert(plugin:IsActivated() and plugin:IsActivatedWithExclusiveMouse())\n"
		"plugin:Deactivate()\n"
		"assert(plugin:GetMouse():IsA('PluginMouse'))\n"
		"assert(type(plugin:GetSelectedRibbonTool()) == 'string')\n"
	);

	studio::Editor editor;
	Store store("plugin-roblox");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store, [&editor, &store](LoadedPlugin &plugin) {
		return studio::MakePluginSurface(editor, plugin, store);
	});
	REQUIRE(plugins.size() == 1);
	LoadedPlugin &plugin = plugins.front();
	INFO(plugin.Error);
	REQUIRE(plugin.Running);

	REQUIRE(plugin.Toolbars.size() == 1);
	REQUIRE(plugin.Toolbars[0].Buttons.size() == 1);
	const PluginButton &button = plugin.Toolbars[0].Buttons[0];
	CHECK(button.Name == "Make");
	CHECK(button.Id == "make");
	CHECK(button.ClickableWhenViewportHidden);
	REQUIRE(plugin.Widgets.size() == 1);
	CHECK(plugin.Widgets[0].Title == "Shape Panel");
	REQUIRE(plugin.Actions.size() == 1);
	CHECK(plugin.Actions[0].Text == "Make Shape");

	// A press fires `Click`, and the handler's setting reaches the disk.
	REQUIRE(plugin.Vm->FireHostEvent(button.Instance, "Click", {}));
	std::ifstream settings(studio::PluginSettingsPath(plugin));
	REQUIRE(settings);
	CHECK(nlohmann::json::parse(settings).at("clicks") == 1);
	CHECK(plugin.Vm->Run("assert(plugin:GetSetting('clicks') == 1)", "check"));

	REQUIRE(
		plugin.Vm->Run("plugin.Unloading:Connect(function() plugin:SetSetting('unloaded', true) end)", "u")
	);
	const Entity widgetGui = plugin.Widgets[0].Gui;
	const std::filesystem::path settingsPath = studio::PluginSettingsPath(plugin);
	std::vector<Entity> made;
	for (const Entity root : {plugin.Tree.Instance(), widgetGui})
		store.EachDescendant(root, [&](Entity descendant) { made.push_back(descendant); });
	REQUIRE(made.size() >= 3);
	studio::UnloadPlugins(plugins);
	CHECK(plugins.empty());
	CHECK_FALSE(store.Alive(widgetGui));
	// The plugin's whole tree goes, not only its roots: a toolbar or a widget's
	// frame left behind would be an orphan root in the world the plugin left.
	for (const Entity descendant : made)
		CHECK_FALSE(store.Alive(descendant));
	std::ifstream after(settingsPath);
	CHECK(nlohmann::json::parse(after).at("unloaded") == true);
}

TEST_CASE(
	"a Luau plugin joins an existing tab and lists its widget in the Windows menu", "[studio][plugins]"
) {
	engine::scene::EnsureClassTree();
	Folder folder;
	folder.Add(
		"tags",
		R"({"name": "Tags", "id": "tags"})",
		"local toolbar = plugin:CreateToolbar('Tags', 'atomic.default-studio/view')\n"
		"toolbar:CreateButton('tags', 'Show the tag editor', '', 'Tags')\n"
		"assert(not pcall(function() plugin:CreateToolbar('Broken', 'view') end))\n"
		"local info = DockWidgetPluginGuiInfo.new(Enum.InitialDockState.Right, true)\n"
		"local widget = plugin:CreateDockWidgetPluginGui('TagEditor', info)\n"
		"widget.Title = 'Tag Editor'\n"
		"assert(widget.WindowsMenuSection == '')\n"
		"widget.WindowsMenuSection = 'General'\n"
		"assert(widget.WindowsMenuSection == 'General')\n"
		"local other = plugin:CreateDockWidgetPluginGui('TagList', info)\n"
		"other.Title = 'Tag List'\n"
		"other.WindowsMenuSection = 'Tagging'\n"
	);

	studio::Editor editor;
	Store store("plugin-tags");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store, [&editor, &store](LoadedPlugin &plugin) {
		return studio::MakePluginSurface(editor, plugin, store);
	});
	REQUIRE(plugins.size() == 1);
	LoadedPlugin &plugin = plugins.front();
	INFO(plugin.Error);
	REQUIRE(plugin.Running);
	REQUIRE(plugin.Toolbars.size() == 1);
	CHECK(plugin.Toolbars[0].Tab == "atomic.default-studio/view");

	studio::PluginPresentation defaults = DefaultPresentation();
	studio::PluginPresentation panels = Present(studio::MakeExplorerPropertiesPlugin());
	std::vector<studio::PluginPresentation *> presented = {&defaults, &panels, &plugin};
	const auto tabs = ComposeToolbar(presented, {});
	const studio::ToolbarTabView *view = TabWithId(tabs, studio::PluginTabKey("atomic.default-studio/view"));
	REQUIRE(view != nullptr);
	const std::string tagsKey =
		studio::PluginToolKey(plugin, plugin.Toolbars[0], 0, plugin.Toolbars[0].Buttons[0], 0);
	CHECK(ItemsOf(*view).back().Key == tagsKey);

	// Plugin widgets come from data: Explorer and Properties close Studio's
	// General section, the Luau widget follows them, and a new section follows
	// Studio's own.
	studio::FactoryPluginProbe::SetPlugins(editor, presented);
	const std::vector<studio::TopbarItem> window = editor.TopbarItems("Windows");
	std::vector<std::pair<std::string, std::string>> rows;
	for (const studio::TopbarItem &row : window) {
		rows.emplace_back(row.Section, row.Label);
	}
	const auto at = [&](std::string_view section, std::string_view label) {
		return std::find(rows.begin(), rows.end(), std::pair{std::string(section), std::string(label)}) -
			   rows.begin();
	};
	CHECK(
		std::count(rows.begin(), rows.end(), std::pair{std::string("General"), std::string("Explorer")}) == 1
	);
	CHECK(at("General", "Explorer") < at("General", "Properties"));
	CHECK(at("General", "Properties") == at("General", "Tag Editor") - 1);
	CHECK(at("General", "Tag Editor") < at("Script", "Debugger"));
	CHECK(at("Tagging", "Tag List") == std::ssize(rows) - 1);
	studio::FactoryPluginProbe::SetPlugins(editor, {});
}

TEST_CASE("plugin menus wait for a choice and selection changes are signals", "[studio][plugins]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	folder.Add(
		"menus",
		R"({"name": "Menus"})",
		"local Selection = game:GetService('Selection')\n"
		"local changed = 0\n"
		"local connection\n"
		"connection = Selection.SelectionChanged:Connect(function()\n"
		"\tchanged += 1\n"
		"\tconnection:Disconnect()\n"
		"\tplugin:SetSetting('changed', changed)\n"
		"end)\n"
		"Selection.SelectionChanged:Once(function() plugin:SetSetting('once', true) end)\n"
		"local menu = plugin:CreatePluginMenu('main', 'Main')\n"
		"assert(menu:IsA('PluginMenu') and menu.Title == 'Main')\n"
		"local one = menu:AddNewAction('menus.one', 'One')\n"
		"local sub = plugin:CreatePluginMenu('sub', 'More')\n"
		"sub:AddNewAction('menus.two', 'Two')\n"
		"menu:AddSeparator()\n"
		"menu:AddMenu(sub)\n"
		"task.spawn(function() plugin:SetSetting('picked', menu:ShowAsync() == one) end)\n"
	);

	studio::Editor editor;
	Store store("plugin-menus");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store, [&editor, &store](LoadedPlugin &plugin) {
		return studio::MakePluginSurface(editor, plugin, store);
	});
	REQUIRE(plugins.size() == 1);
	LoadedPlugin &plugin = plugins.front();
	INFO(plugin.Error);
	REQUIRE(plugin.Running);

	// Two menus, the submenu row after a separator, and menu-only actions.
	REQUIRE(plugin.Menus.size() == 2);
	REQUIRE(plugin.Menus[0].Rows.size() == 3);
	CHECK(plugin.Menus[0].Rows[1].Target == NULL_ENTITY);
	CHECK(plugin.Menus[0].Rows[2].Submenu);
	REQUIRE(plugin.Actions.size() == 2);
	CHECK_FALSE(plugin.Actions[0].Listed);

	// `ShowAsync` suspended its caller; choosing answers with the action.
	REQUIRE(plugin.Showing.Token != 0);
	CHECK(plugin.Showing.Menu == plugin.Menus[0].Instance);
	const auto setting = [&plugin](const char *key) {
		std::ifstream file(studio::PluginSettingsPath(plugin));
		const nlohmann::json settings = file ? nlohmann::json::parse(file, nullptr, false) : nlohmann::json();
		return settings.is_object() && settings.contains(key) ? settings.at(key) : nlohmann::json();
	};
	CHECK(setting("picked").is_null());
	REQUIRE(plugin.Vm->ResolveHostCall(
		plugin.Showing.Token, true, engine::script::HostValue::Of(plugin.Actions[0].Instance), {}
	));
	REQUIRE(plugin.Vm->Heartbeat(0.0f));
	CHECK(setting("picked") == true);

	// One dispatcher in the host's slot fans out to every connection, and a
	// disconnected one stops hearing.
	REQUIRE(plugin.OnSelectionChanged.Valid());
	CHECK(plugin.Vm->Invoke(plugin.OnSelectionChanged, {}));
	CHECK(plugin.Vm->Invoke(plugin.OnSelectionChanged, {}));
	CHECK(setting("changed") == 1);
	CHECK(setting("once") == true);
}

TEST_CASE("a JavaScript plugin gets the Plugin object and relative require", "[studio][plugins][require]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	const std::filesystem::path root = folder.Root / "javascript";
	WriteFile(root / "plugin.json", R"({"name": "JS Shaped", "main": "main.js"})");
	WriteFile(
		root / "main.js",
		"const counter = require('./core/counter');\n"
		"if (counter.base !== 42) throw new Error('core/counter sees shared/base');\n"
		"if (require(script.Parent.FindFirstChild('core').FindFirstChild('counter')) !== counter)\n"
		"\tthrow new Error('a path and an instance are one module');\n"
		"let cycle = '';\n"
		"try { require('./loop/x'); } catch (error) { cycle = String(error); }\n"
		"if (!cycle.includes(\"'loop/y.js' requires 'loop/x.js'\")) throw new Error(cycle);\n"
		"if (!plugin.IsA('Plugin') || plugin.Name !== 'JS Shaped') throw new Error('plugin object');\n"
		"const toolbar = plugin.CreateToolbar('JS Tools');\n"
		"const button = toolbar.CreateButton('js-make', 'Make one', '', 'Make');\n"
		"plugin.CreateLabel(toolbar, 'Ready');\n"
		"plugin.Activate(true);\n"
		"if (!plugin.IsActivated()) throw new Error('Plugin.Activate');\n"
		"plugin.Deactivate();\n"
		"button.Click.Connect(() => plugin.SetSetting('clicks', 1));\n"
		"plugin.Unloading.Connect(() => plugin.SetSetting('unloaded', true));\n"
	);
	WriteFile(
		root / "core" / "counter.js",
		"const shared = require('../shared/base');\nreturn { base: shared.value * 2 };\n"
	);
	WriteFile(root / "shared" / "base.js", "return { value: 21 };\n");
	WriteFile(root / "loop" / "x.js", "return require('./y');\n");
	WriteFile(root / "loop" / "y.js", "return require('./x');\n");
	WriteFile(root / "extra.server.js", "plugin.SetSetting('extra', script.Name);\n");
	WriteFile(root / "ignored.server.luau", "error('a Luau script in a JavaScript plugin does not run')\n");

	studio::Editor editor;
	Store store("plugin-javascript");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store, [&editor, &store](LoadedPlugin &plugin) {
		return studio::MakePluginSurface(editor, plugin, store);
	});
	REQUIRE(plugins.size() == 1);
	LoadedPlugin &plugin = plugins.front();
	INFO(plugin.Error);
	REQUIRE(plugin.Running);
	REQUIRE(plugin.Toolbars.size() == 1);
	REQUIRE(plugin.Toolbars[0].Buttons.size() == 2);

	REQUIRE(plugin.Vm->FireHostEvent(plugin.Toolbars[0].Buttons[0].Instance, "Click", {}));
	const std::filesystem::path settingsPath = studio::PluginSettingsPath(plugin);
	studio::UnloadPlugins(plugins);
	std::ifstream file(settingsPath);
	REQUIRE(file);
	const nlohmann::json settings = nlohmann::json::parse(file);
	CHECK(settings.at("clicks") == 1);
	CHECK(settings.at("extra") == "extra");
	CHECK(settings.at("unloaded") == true);
}

TEST_CASE("a script outside a plugin has no plugin surface", "[studio][plugins][security]") {
	engine::scene::EnsureClassTree();
	Store store("game-world");
	const auto game = engine::script::MakeRuntime(store, engine::script::Language::Luau);
	REQUIRE(game != nullptr);
	CHECK(game->Run("assert(plugin == nil)", "game"));
	CHECK_FALSE(game->Run("game:GetService('PluginGuiService')", "game"));
	CHECK(game->LastError().find("plugin-host") != std::string::npos);
	// A game's path require walks the game's tree from a script; a chunk with
	// none has nothing to be relative to, and never reaches a plugin resolver.
	CHECK_FALSE(game->Run("require('./x')", "game"));
	CHECK(game->LastError().find("no requiring script") != std::string::npos);
}

TEST_CASE("every example plugin loads, answers its buttons and unloads", "[studio][plugins][examples]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	studio::Editor editor;
	Store store("example-plugins");
	std::vector<LoadedPlugin> plugins =
		DiscoverPlugins(engine::testing::SourceRoot() / "mono.studio/plugins");
	REQUIRE(plugins.size() == 5);
	StartPlugins(plugins, store, [&editor, &store](LoadedPlugin &plugin) {
		return studio::MakePluginSurface(editor, plugin, store);
	});

	std::vector<Entity> made;
	for (LoadedPlugin &plugin : plugins) {
		INFO(plugin.Manifest.Name << ": " << plugin.Error);
		REQUIRE(plugin.Running);
		made.push_back(plugin.Tree.Instance());
		REQUIRE_FALSE(plugin.Toolbars.empty());
		for (const PluginToolbar &toolbar : plugin.Toolbars) {
			for (const PluginButton &button : toolbar.Buttons) {
				CHECK(plugin.Vm->FireHostEvent(button.Instance, "Click", {}));
			}
		}
		for (const PluginWidget &widget : plugin.Widgets)
			made.push_back(widget.Gui);
	}

	studio::UnloadPlugins(plugins);
	for (const Entity instance : made)
		CHECK_FALSE(store.Alive(instance));
}

namespace {
	// Native dialogs that answer at once: a save or open lands in `Folder`,
	// and the clipboard is a string.
	class FakeNative final : public studio::PluginNative {
	  public:
		std::filesystem::path Folder;
		std::string Clipboard;
		std::string LastFilter;

		void SaveFile(
			std::string_view name, std::vector<studio::PluginFileFilter> filters, Answer answer
		) override {
			if (!filters.empty()) LastFilter = filters.front().Pattern;
			answer((Folder / name).string());
		}
		void OpenFile(std::vector<studio::PluginFileFilter>, Answer answer) override {
			answer((Folder / "big.bin").string());
		}
		void OpenFolder(Answer answer) override {
			answer(Folder.string());
		}
		bool SetClipboard(const std::string &text) override {
			Clipboard = text;
			return true;
		}
		std::string GetClipboard() override {
			return Clipboard;
		}
	};

	nlohmann::json SettingOf(const LoadedPlugin &plugin, const char *key) {
		std::ifstream file(studio::PluginSettingsPath(plugin));
		const nlohmann::json settings = file ? nlohmann::json::parse(file, nullptr, false) : nlohmann::json();
		return settings.is_object() && settings.contains(key) ? settings.at(key) : nlohmann::json();
	}
}

TEST_CASE("plugin files go through a dialog and the clipboard round trips", "[studio][plugins][files]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	const std::filesystem::path out = folder.Root / "out";
	std::filesystem::create_directories(out);
	const std::string luau =
		"task.spawn(function()\n"
		"\tlocal big = buffer.fromstring(string.rep(string.char(0, 1, 255, 10), 262144))\n"
		"\tlocal saved = plugin:SaveFile('big.bin', big, {{ Name = 'Binary', Pattern = 'bin' }})\n"
		"\tlocal opened = plugin.OpenFile({{ Pattern = 'bin' }})\n"
		"\tplugin:SetSetting('same', saved == 'big.bin' and opened.Name == 'big.bin'\n"
		"\t\tand buffer.tostring(opened.Data) == buffer.tostring(big))\n"
		"\tplugin:SetSetting('folder', plugin:SaveFolder('pack', {\n"
		"\t\t['character.json'] = '{}', ['tiles/1001.png'] = buffer.fromstring('png') }))\n"
		"\tlocal ok, err = pcall(function() return plugin:SaveFolder('x', { ['../out'] = 'no' }) end)\n"
		"\tplugin:SetSetting('escape', not ok and string.find(err, 'inside') ~= nil)\n"
		"\tplugin:SetClipboard('share')\n"
		"\tplugin:SetSetting('clip', plugin:GetClipboard())\n"
		"end)\n";
	const std::string javascript =
		"(async () => {\n"
		"\tconst big = new Uint8Array(1048576);\n"
		"\tfor (let i = 0; i < big.length; i++) big[i] = i % 251;\n"
		"\tconst saved = await plugin.SaveFile('big.bin', big);\n"
		"\tconst opened = await plugin.OpenFile([{ Name: 'Binary', Pattern: 'bin' }]);\n"
		"\tlet same = saved === 'big.bin' && opened.Data.length === big.length;\n"
		"\tfor (let i = 0; same && i < big.length; i++) same = opened.Data[i] === big[i];\n"
		"\tplugin.SetSetting('same', same);\n"
		"\tplugin.SetSetting('folder', await plugin.SaveFolder('pack', {\n"
		"\t\t'character.json': '{}', 'tiles/1001.png': new Uint8Array([1, 2]) }));\n"
		"\tplugin.SetSetting('escape', true);\n"
		"\tplugin.SetClipboard('share');\n"
		"\tplugin.SetSetting('clip', plugin.GetClipboard());\n"
		"})();\n";
	const bool isLuau = GENERATE(true, false);
	if (isLuau)
		folder.Add("files", R"({"name": "Files"})", luau.c_str());
	else
		folder.AddWithMain("files", R"({"name": "Files", "main": "main.js"})", "main.js", javascript.c_str());

	studio::Editor editor;
	auto native = std::make_unique<FakeNative>();
	FakeNative &fake = *native;
	fake.Folder = out;
	editor.PluginNativeHost = std::move(native);
	Store store("plugin-files");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store, [&editor, &store](LoadedPlugin &plugin) {
		return studio::MakePluginSurface(editor, plugin, store);
	});
	REQUIRE(plugins.size() == 1);
	LoadedPlugin &plugin = plugins.front();
	INFO(plugin.Error);
	REQUIRE(plugin.Running);

	// Each file call waits for its dialog and resumes on a later beat.
	for (int beat = 0; beat < 3; beat++) {
		CHECK(plugin.Filing.Token != 0);
		editor.ResolvePluginFiles(plugins);
		REQUIRE(plugin.Vm->Heartbeat(0.0f));
	}
	INFO(plugin.Vm->LastError());
	CHECK(plugin.Filing.Token == 0);
	CHECK(std::filesystem::file_size(out / "big.bin") == 1048576u);
	CHECK(SettingOf(plugin, "same") == true);
	CHECK(SettingOf(plugin, "folder") == "pack");
	CHECK(std::filesystem::exists(out / "pack" / "character.json"));
	CHECK(std::filesystem::exists(out / "pack" / "tiles" / "1001.png"));
	CHECK(SettingOf(plugin, "escape") == true);
	CHECK(fake.Clipboard == "share");
	CHECK(SettingOf(plugin, "clip") == "share");
	if (isLuau) CHECK(fake.LastFilter == "bin");
}

TEST_CASE("a plugin runtime holds what its manifest's memory limit allows", "[studio][plugins][memory]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	folder.Add("big", R"({"name": "Big", "memoryMegabytes": 256})", "");
	folder.Add("small", R"({"name": "Small"})", "");
	Store store("plugin-memory");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store);
	const LoadedPlugin *big = Named(plugins, "Big");
	const LoadedPlugin *small = Named(plugins, "Small");
	REQUIRE(big != nullptr);
	REQUIRE(small != nullptr);
	REQUIRE(big->Running);
	REQUIRE(small->Running);

	const char *hold = "local keep = {} for i = 1, 200 do keep[i] = buffer.create(1024 * 1024) end";
	CHECK(big->Vm->Run(hold, "hold"));
	CHECK_FALSE(small->Vm->Run(hold, "hold"));
}

TEST_CASE("plugin ReadFile reads data files inside the plugin's own folder", "[studio][plugins][files]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	folder.Add(
		"data",
		R"({"name": "Data"})",
		"local bytes = plugin:ReadFile('family/human/data.bin')\n"
		"plugin:SetSetting('read', buffer.len(bytes) == 3 and buffer.readu8(bytes, 2) == 255)\n"
		"plugin:SetSetting('flat', buffer.len(plugin.ReadFile('family/human/data.bin')) == 3)\n"
		"plugin:SetSetting('missing', plugin:ReadFile('nothing.bin') == nil)\n"
		"plugin:SetSetting('escape', not pcall(function() return plugin:ReadFile('../x') end))\n"
		"plugin:SetSetting('absolute', not pcall(function() return plugin:ReadFile('/etc/hostname') end))\n"
	);
	std::filesystem::create_directories(folder.Root / "data" / "family" / "human");
	std::ofstream(folder.Root / "data" / "family" / "human" / "data.bin", std::ios::binary)
		<< std::string("\x01\x02\xff", 3);
	std::ofstream(folder.Root / "x") << "outside";

	studio::Editor editor;
	Store store("plugin-read-file");
	std::vector<LoadedPlugin> plugins = DiscoverPlugins(folder.Root);
	StartPlugins(plugins, store, [&editor, &store](LoadedPlugin &plugin) {
		return studio::MakePluginSurface(editor, plugin, store);
	});
	REQUIRE(plugins.size() == 1);
	LoadedPlugin &plugin = plugins.front();
	INFO(plugin.Error);
	REQUIRE(plugin.Running);
	CHECK(SettingOf(plugin, "read") == true);
	CHECK(SettingOf(plugin, "flat") == true);
	CHECK(SettingOf(plugin, "missing") == true);
	CHECK(SettingOf(plugin, "escape") == true);
	CHECK(SettingOf(plugin, "absolute") == true);
}

TEST_CASE("plugin text fields hold long text up to their limit", "[studio][plugins][gui][input]") {
	engine::scene::EnsureClassTree();
	Folder folder;
	const auto path = folder.Root / "config" / "plugins" / "long-text";
	std::filesystem::create_directories(path);
	std::ofstream(path / "plugin.json") << R"({"name":"Long Text"})";
	std::ofstream(path / "main.luau")
		<< "local panel = plugin.CreateWidget('Share', true)\n"
		   "local share = string.rep('abcdé', 4096)\n"
		   "plugin.SetWidgetRender(panel, function()\n"
		   "  plugin:SetSetting('single', plugin.InputText('Share', share) == share)\n"
		   "  plugin:SetSetting('multi', plugin.InputTextMultiline('Many', share) == share)\n"
		   "  plugin:SetSetting('cut', plugin.InputText('Cut', 'abé', 3))\n"
		   "end)\n";
	struct Context {
		ImGuiContext *Handle = ImGui::CreateContext();
		Context() {
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = ImVec2(1280, 720);
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}
		~Context() {
			ImGui::DestroyContext(Handle);
		}
	} context;
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	editor.Active = editor.Universe->Create({.Name = Name("text-world")});
	editor.LoadPlugins();
	REQUIRE(editor.ScriptPlugins.size() == 1);
	const LoadedPlugin &plugin = editor.ScriptPlugins.front();
	INFO(plugin.Error);
	REQUIRE(plugin.Running);
	ImGui::NewFrame();
	editor.DrawPluginWidgets();
	ImGui::Render();
	// 24 KiB of text survives both fields, and a cut never splits a character.
	CHECK(SettingOf(plugin, "single") == true);
	CHECK(SettingOf(plugin, "multi") == true);
	CHECK(SettingOf(plugin, "cut") == "ab");
}

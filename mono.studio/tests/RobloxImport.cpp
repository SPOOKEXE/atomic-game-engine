// Roblox place analysis without an ImGui window.

#include <engine/assets/Animation.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/game/Game.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/imagecodec/Image.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <span>
#include <sstream>
#include <string>
#include <studio/Config.hpp>
#include <studio/RobloxImport.hpp>
#include <studio/RojoSync.hpp>
#include <thread>
#include <tuple>

TEST_SUITE_ID("studio.robloximport")
TEST_DEPENDS("engine.bake.robloxmodel")
TEST_DEPENDS("engine.scene.part")

namespace {
	// The Material a part wears through `MaterialInstance`.
	engine::ecs::Entity WornMaterial(const engine::ecs::Store &store, engine::ecs::Entity part) {
		engine::ecs::Entity material;
		REQUIRE(store.GetProperty(part, engine::core::Name("MaterialInstance"), &material, sizeof(material)));
		REQUIRE(material != engine::ecs::NULL_ENTITY);
		return material;
	}

	struct ScratchConfig {
		std::filesystem::path Root = std::filesystem::temp_directory_path() / "atomic-roblox-import-test";

		ScratchConfig() {
			std::filesystem::remove_all(Root);
			studio::SetConfigRoot(Root);
		}

		~ScratchConfig() {
			studio::SetConfigRoot({});
			std::filesystem::remove_all(Root);
		}
	};

	engine::bake::RobloxInstance ScriptNode(std::string name, std::string className, std::string source) {
		engine::bake::RobloxInstance script;
		script.Name = std::move(name);
		script.ClassName = std::move(className);
		engine::bake::RobloxValue value;
		value.Set(std::move(source));
		script.Properties.push_back({"Source", std::move(value)});
		return script;
	}

	engine::bake::RobloxInstance Holder(std::string name, std::string className) {
		engine::bake::RobloxInstance holder;
		holder.Name = std::move(name);
		holder.ClassName = std::move(className);
		return holder;
	}

	void SetProperty(engine::bake::RobloxInstance &instance, std::string name, auto payload) {
		engine::bake::RobloxValue value;
		value.Set(std::move(payload));
		instance.Properties.push_back({std::move(name), std::move(value)});
	}

	// Fills `Scripts` from the tree, in tree order, as the place reader does.
	void CollectScripts(
		engine::bake::RobloxModel &model,
		const std::vector<engine::bake::RobloxInstance> &nodes,
		const std::string &above = {}
	) {
		for (const engine::bake::RobloxInstance &node : nodes) {
			const std::string path = above.empty() ? node.Name : above + "/" + node.Name;
			for (const engine::bake::RobloxProperty &property : node.Properties) {
				if (property.Name == "Source") {
					model.Scripts.push_back({path, node.ClassName, property.Value.As<std::string>()});
				}
			}
			CollectScripts(model, node.Children, path);
		}
	}

	// A place with a script in every position a Rojo project can hold: loose,
	// inside a folder, a model and a tool, inside other scripts, and under the
	// names Rojo reads as something else in a plain file.
	engine::bake::RobloxModel RojoSetupModel() {
		engine::bake::RobloxInstance service = Holder("ServerScriptService", "ServerScriptService");
		service.Children.push_back(ScriptNode("Boot", "Script", "print('boot')\n"));
		engine::bake::RobloxInstance shared = Holder("Shared", "Folder");
		shared.Children.push_back(ScriptNode("Util", "ModuleScript", "return { ready = true }\n"));
		service.Children.push_back(std::move(shared));

		engine::bake::RobloxInstance rig = Holder("Rig", "Model");
		engine::bake::RobloxInstance move = ScriptNode("Move", "Script", "print('complex')\n");
		SetProperty(move, "RunContext", std::string("Client"));
		rig.Children.push_back(std::move(move));
		// A part named like the script beside it is no obstacle: Rojo tells
		// them apart by class.
		rig.Children.push_back(Holder("Move", "Part"));
		service.Children.push_back(std::move(rig));
		service.Children.push_back(ScriptNode("init", "ModuleScript", "return {}\n"));
		service.Children.push_back(ScriptNode("Tool.server", "ModuleScript", "return 'module'\n"));

		// Main holds a script of its own name, a model that is no folder, and a
		// module with a part that no file describes.
		engine::bake::RobloxInstance main = ScriptNode("Main", "ModuleScript", "return 'main'\n");
		engine::bake::RobloxInstance twin = ScriptNode("Main", "Script", "print('inner')\n");
		SetProperty(twin, "Disabled", true);
		main.Children.push_back(std::move(twin));
		engine::bake::RobloxInstance kit = Holder("Kit", "Model");
		engine::bake::RobloxInstance tuned = ScriptNode("v1.2", "LocalScript", "print('tuned')\n");
		SetProperty(tuned, "Disabled", true);
		SetProperty(tuned, "RunContext", std::string("Legacy"));
		kit.Children.push_back(std::move(tuned));
		engine::bake::RobloxInstance leaf = ScriptNode("Leaf", "ModuleScript", "return 'leaf'\n");
		leaf.Children.push_back(Holder("Handle", "Part"));
		kit.Children.push_back(std::move(leaf));
		main.Children.push_back(std::move(kit));
		service.Children.push_back(std::move(main));

		engine::bake::RobloxModel model;
		model.Roots.push_back(std::move(service));
		CollectScripts(model, model.Roots);
		return model;
	}
}

TEST_CASE(
	"roblox analysis, asset choices and class mappings round trip through config", "[studio][robloximport]"
) {
	SECTION("roblox analysis separates missing classes properties and type conflicts") {
		engine::scene::EnsureClassTree();

		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance part;
		part.ClassName = "Part";
		part.Name = "Known";
		engine::bake::RobloxValue size;
		size.Set(engine::core::Vector3{});
		part.Properties.push_back({"Size", size});
		engine::bake::RobloxValue wrongTransparency;
		wrongTransparency.Set(std::string{});
		part.Properties.push_back({"Transparency", wrongTransparency});
		part.Properties.push_back({"RobloxOnly", size});

		engine::bake::RobloxInstance future;
		future.ClassName = "FutureRobloxClass";
		future.Name = "Future";
		part.Children.push_back(std::move(future));
		model.Roots.push_back(std::move(part));

		const studio::RobloxImportAnalysis analysis = studio::AnalyzeRobloxImport(model);
		CHECK(analysis.Instances == 2);
		CHECK(analysis.Classes == 2);
		REQUIRE(analysis.MissingClasses.size() == 1);
		CHECK(analysis.MissingClasses[0].ClassName == "FutureRobloxClass");
		REQUIRE(analysis.MissingProperties.size() == 1);
		CHECK(analysis.MissingProperties[0].PropertyName == "RobloxOnly");
		REQUIRE(analysis.ConflictingProperties.size() == 1);
		CHECK(analysis.ConflictingProperties[0].PropertyName == "Transparency");
		CHECK(analysis.ConflictingProperties[0].SourceType == "Text");
	}

	SECTION("roblox asset choices group uses and keep persistent selections") {
		engine::bake::RobloxModel model;
		model.Assets.push_back({
			"123",
			"rbxassetid://123",
			engine::bake::RobloxAssetKind::Animation,
			"Workspace/Animation",
			"Animation",
			"AnimationId",
		});
		model.Assets.push_back({
			"123",
			"https://www.roblox.com/asset/?id=123",
			engine::bake::RobloxAssetKind::Animation,
			"Workspace/Driver",
			"LocalScript",
			"Source",
		});

		studio::RobloxAssetMappings mappings{{"123", "animations/slash.anim"}};
		const std::vector<studio::RobloxAssetChoice> choices = studio::RobloxAssetChoices(model, mappings);
		REQUIRE(choices.size() == 1);
		CHECK(choices[0].Identifier == "123");
		CHECK(choices[0].Uses == 2);
		CHECK(choices[0].LocalAsset == "animations/slash.anim");
	}

	SECTION("roblox asset mappings survive a config round trip") {
		ScratchConfig scratch;
		studio::RobloxAssetMappings written{
			{"123", "animations/slash.anim"},
			{"456", "textures/sword.png"},
		};
		std::string error;
		REQUIRE(studio::SaveRobloxAssetMappings(written, error));

		studio::RobloxAssetMappings loaded;
		REQUIRE(studio::LoadRobloxAssetMappings(loaded, error));
		CHECK(loaded == written);
	}

	SECTION("roblox class mappings survive a config round trip") {
		ScratchConfig scratch;
		studio::RobloxClassMappings written{
			{"MeshPart", "Part"},
			{"RobloxOnlyContainer", "Folder"},
		};
		std::string error;
		REQUIRE(studio::SaveRobloxClassMappings(written, error));

		studio::RobloxClassMappings loaded;
		REQUIRE(studio::LoadRobloxClassMappings(loaded, error));
		CHECK(loaded == written);
	}

	SECTION("a missing roblox class can map to an engine class") {
		engine::scene::EnsureClassTree();
		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance source;
		source.ClassName = "FuturePart";
		source.Name = "Mapped";
		engine::bake::RobloxValue size;
		size.Set(engine::core::Vector3{4.0f, 2.0f, 6.0f});
		source.Properties.push_back({"Size", size});
		model.Roots.push_back(std::move(source));

		const studio::RobloxClassMappings classMappings{{"FuturePart", "Part"}};
		const studio::RobloxImportAnalysis analysis = studio::AnalyzeRobloxImport(model, classMappings);
		CHECK(analysis.MissingClasses.empty());
		CHECK(analysis.MissingProperties.empty());
		CHECK(analysis.ConflictingProperties.empty());

		engine::ecs::Store store("roblox-class-map");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(
			studio::ImportRobloxPlace(
				store, model, studio::RobloxAssetMappings{}, classMappings, report, error
			)
		);
		const engine::ecs::Entity mapped = store.FindFirstRoot("Mapped");
		REQUIRE(mapped != engine::ecs::NULL_ENTITY);
		CHECK(store.ClassOf(mapped) == engine::scene::PartClass());
		CHECK(report.Properties == 1);
		CHECK(report.FolderFallbackClasses.empty());
	}

	SECTION("roblox native and explicit class mappings take precedence") {
		engine::scene::EnsureClassTree();
		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance native;
		native.ClassName = "MeshPart";
		native.Name = "Native";
		model.Roots.push_back(std::move(native));
		engine::bake::RobloxInstance explicitMapping;
		explicitMapping.ClassName = "Seat";
		explicitMapping.Name = "Explicit";
		model.Roots.push_back(std::move(explicitMapping));
		const studio::RobloxClassMappings mappings{{"MeshPart", "Part"}, {"Seat", "MeshPart"}};
		const studio::RobloxImportAnalysis analysis = studio::AnalyzeRobloxImport(model, mappings);
		REQUIRE(analysis.Substitutions.empty());
		engine::ecs::Store store("roblox-class-precedence");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, mappings, report, error));
		CHECK(
			store.ClassOf(store.FindFirstRoot("Native")) ==
			engine::ecs::Classes::Find(engine::core::Name("MeshPart"))
		);
		CHECK(
			store.ClassOf(store.FindFirstRoot("Explicit")) ==
			engine::ecs::Classes::Find(engine::core::Name("MeshPart"))
		);
		CHECK(report.Substitutions.empty());
	}
}

TEST_CASE("a roblox place merges service roots and stages mapped script source", "[studio][robloximport]") {
	engine::scene::EnsureClassTree();
	engine::ecs::Store store("roblox-import");
	const engine::ecs::Entity workspace = store.CreateInstance(studio::FolderClass(), "Workspace");
	REQUIRE(workspace != engine::ecs::NULL_ENTITY);

	engine::bake::RobloxModel model;
	engine::bake::RobloxInstance root;
	root.ClassName = "Workspace";
	root.Name = "Workspace";

	engine::bake::RobloxInstance part;
	part.ClassName = "Part";
	part.Name = "Floor";
	engine::bake::RobloxValue size;
	size.Set(engine::core::Vector3{20.0f, 1.0f, 20.0f});
	part.Properties.push_back({"Size", size});
	engine::bake::RobloxValue colour;
	colour.Set(engine::core::Color3{0.2f, 0.4f, 0.8f});
	part.Properties.push_back({"Color", colour});
	engine::bake::RobloxValue transparency;
	transparency.Set(0.375f);
	part.Properties.push_back({"Transparency", transparency});
	root.Children.push_back(std::move(part));

	engine::bake::RobloxInstance script;
	script.ClassName = "LocalScript";
	script.Name = "Driver";
	engine::bake::RobloxValue source;
	source.Set(std::string("local animation = 'rbxassetid://123'"));
	script.Properties.push_back({"Source", source});
	root.Children.push_back(std::move(script));
	model.Roots.push_back(std::move(root));
	model.Assets.push_back({
		"123",
		"rbxassetid://123",
		engine::bake::RobloxAssetKind::Animation,
		"Workspace/Driver",
		"LocalScript",
		"Source",
	});

	studio::RobloxImportResult report;
	std::string error;
	REQUIRE(
		studio::ImportRobloxPlace(
			store,
			model,
			studio::RobloxAssetMappings{{"123", "animations/slash.anim"}},
			studio::RobloxClassMappings{},
			report,
			error
		)
	);
	CHECK(error.empty());
	CHECK(report.ReusedRoots == 1);
	CHECK(report.Instances == 3);
	CHECK(report.Scripts == 1);
	CHECK(report.DisabledScripts == 1);

	const engine::script::SourceCache *cache = store.Resource<engine::script::SourceCache>();
	REQUIRE(cache != nullptr);
	const std::string *program = cache->Find(engine::core::Name("Workspace/Driver"));
	REQUIRE(program != nullptr);
	CHECK(program->find("animations/slash.anim") != std::string::npos);
	CHECK(store.FindFirstRoot("Workspace") == workspace);
	const engine::ecs::Entity driver = store.FindFirstChild(workspace, "Driver");
	REQUIRE(driver != engine::ecs::NULL_ENTITY);
	CHECK(store.Has<engine::script::Disabled>(driver));

	// The import must apply the values, not merely count the recognized
	// properties. `Size` writes both the render bounds and collision extent,
	// while `Color` and `Transparency` populate the part visual.
	const engine::ecs::Entity floor = store.FindFirstChild(workspace, "Floor");
	REQUIRE(floor != engine::ecs::NULL_ENTITY);
	const engine::scene::Bounds *bounds = store.Get<engine::scene::Bounds>(floor);
	REQUIRE(bounds != nullptr);
	CHECK(bounds->HalfExtent == engine::core::Vector3{10.0f, 0.5f, 10.0f});
	const engine::scene::Visual *visual = store.Get<engine::scene::Visual>(floor);
	REQUIRE(visual != nullptr);
	CHECK(visual->Tint == engine::core::Color3{0.2f, 0.4f, 0.8f});
	CHECK(visual->Transparency == 0.375f);
}

TEST_CASE("a roblox analysis and import tell how far they are and stop", "[studio][robloximport][progress]") {
	engine::bake::RobloxModel model;
	engine::bake::RobloxInstance workspace;
	workspace.ClassName = workspace.Name = "Workspace";
	for (int index = 0; index < 3000; index++) {
		engine::bake::RobloxInstance part;
		part.ClassName = part.Name = "Part";
		workspace.Children.push_back(std::move(part));
	}
	model.Roots.push_back(std::move(workspace));
	for (int index = 0; index < 20; index++)
		model.Scripts.push_back(
			{"Workspace/Script" + std::to_string(index), "Script", "game:GetService('NoSuchService')\n"}
		);

	// Every fraction told, and an answer that turns to "stop" at `Limit`.
	struct Listener {
		std::vector<float> Told;
		float Limit = 2.0f;
		studio::RobloxProgress Callback() {
			return [this](float fraction) {
				Told.push_back(fraction);
				return fraction < Limit;
			};
		}
	};
	const auto complete = [](const Listener &listener) {
		return listener.Told.size() > 20 && listener.Told.front() == 0.0f && listener.Told.back() == 1.0f &&
			   std::is_sorted(listener.Told.begin(), listener.Told.end());
	};
	const auto import = [&model](Listener &listener, studio::RobloxImportResult &result, std::string &error) {
		engine::ecs::Store store("roblox-progress");
		studio::RobloxImportOptions options;
		options.Progress = listener.Callback();
		return studio::ImportRobloxPlace(store, model, {}, {}, result, error, options);
	};

	Listener analysed;
	const auto analysis = studio::AnalyzeRobloxImport(model, {}, analysed.Callback());
	CHECK(complete(analysed));
	CHECK(analysis.Instances == 3001);
	CHECK(analysis.ScriptFindings.size() == 20);

	Listener imported;
	studio::RobloxImportResult result;
	std::string error;
	REQUIRE(import(imported, result, error));
	CHECK(complete(imported));
	CHECK(result.Instances == 3001);

	// A stop is final: the callback is not asked again. The last fractions are
	// past the instances, where the scripts and the references are.
	for (const float limit : {0.0f, 0.5f, 0.99f, 1.0f}) {
		CAPTURE(limit);
		Listener stopped{{}, limit};
		(void)studio::AnalyzeRobloxImport(model, {}, stopped.Callback());
		CHECK(std::count_if(stopped.Told.begin(), stopped.Told.end(), [&](float at) {
				  return at >= limit;
			  }) == 1);

		Listener cancelled{{}, limit};
		studio::RobloxImportResult untouched;
		error.clear();
		CHECK_FALSE(import(cancelled, untouched, error));
		CHECK(error == studio::ROBLOX_IMPORT_CANCELLED);
		CHECK(untouched.Instances == 0);
		CHECK(std::count_if(cancelled.Told.begin(), cancelled.Told.end(), [&](float at) {
				  return at >= limit;
			  }) == 1);
	}
}

// Every field of an analysis as lines, in the order it reports them.
static std::vector<std::string> RowsOf(const studio::RobloxImportAnalysis &analysis) {
	std::vector<std::string> rows{
		std::to_string(analysis.Instances) + " in " + std::to_string(analysis.Classes)
	};
	for (const auto &gap : analysis.MissingClasses)
		rows.push_back("class " + gap.ClassName + " " + std::to_string(gap.Instances));
	for (const auto *gaps : {&analysis.MissingProperties, &analysis.ConflictingProperties})
		for (const auto &gap : *gaps)
			rows.push_back(
				"gap " + gap.ClassName + "." + gap.PropertyName + " " + gap.SourceType + ">" +
				gap.ExpectedType + " " + std::to_string(gap.Occurrences)
			);
	for (const auto &entry : analysis.Substitutions)
		rows.push_back(
			entry.SourceClass + ">" + entry.TargetClass + " " + entry.Note + " " +
			std::to_string(entry.Instances)
		);
	return rows;
}

TEST_CASE(
	"a large roblox place imports the same on any thread, whatever its instances share",
	"[studio][robloximport][threads]"
) {
	using engine::core::Name;
	// Four houses of forty floors of ten parts. Neighbouring parts differ in the
	// order of their properties and in the values a remembered name could get
	// wrong: a material, a word that is no material, and a collision group.
	constexpr int HOUSES = 4, FLOORS = 40, PARTS = 10;
	constexpr size_t ALL = HOUSES * FLOORS * PARTS;
	const auto set = [](engine::bake::RobloxInstance &node, std::string name, auto value) {
		engine::bake::RobloxProperty property;
		property.Name = std::move(name);
		property.Value.Set(std::move(value));
		node.Properties.push_back(std::move(property));
	};
	engine::bake::RobloxModel model;
	engine::bake::RobloxInstance workspace;
	workspace.ClassName = workspace.Name = "Workspace";
	size_t number = 0;
	for (int house = 0; house < HOUSES; house++) {
		engine::bake::RobloxInstance building;
		building.ClassName = "Model";
		building.Name = "House" + std::to_string(house);
		for (int floor = 0; floor < FLOORS; floor++) {
			engine::bake::RobloxInstance storey;
			storey.ClassName = "Model";
			storey.Name = "Floor" + std::to_string(floor);
			for (int index = 0; index < PARTS; index++, number++) {
				engine::bake::RobloxInstance part;
				part.ClassName = "Part";
				part.Name = "Part" + std::to_string(number);
				const std::array<std::string, 3> materials{"Wood", "NoSuchMaterial", "Neon"};
				const auto material = [&] { set(part, "Material", materials[number % 3]); };
				const auto group = [&] { set(part, "CollisionGroup", "Group" + std::to_string(number % 2)); };
				number % 2 == 0 ? material() : group();
				set(part, "RobloxOnly", static_cast<double>(number));
				set(part, "Transparency", static_cast<double>(number % 5) / 10.0);
				number % 2 == 0 ? group() : material();
				if (number % 7 == 0) set(part, "Shape", std::string("Cylinder"));
				if (number % 11 == 0) {
					engine::bake::RobloxInstance surface;
					surface.ClassName = surface.Name = "SurfaceAppearance";
					set(surface, "ColorMap", "rbxassetid://" + std::to_string(number % 3 + 1));
					set(surface, "EmissiveStrength", 1.0);
					part.Children.push_back(std::move(surface));
				}
				if (number % 13 == 0) {
					engine::bake::RobloxInstance joint;
					joint.ClassName = joint.Name = "Snap";
					engine::bake::RobloxInstance inside;
					inside.ClassName = inside.Name = "Folder";
					joint.Children.push_back(std::move(inside));
					part.Children.push_back(std::move(joint));
				}
				storey.Children.push_back(std::move(part));
			}
			building.Children.push_back(std::move(storey));
		}
		workspace.Children.push_back(std::move(building));
	}
	// Named after everything above, so the target's place in the file counts the
	// surfaces and joints that never became instances.
	size_t surfaces = 0, joints = 0, cylinders = 0;
	for (size_t at = 0; at < ALL; at++) {
		surfaces += at % 11 == 0 ? 1 : 0;
		joints += at % 13 == 0 ? 1 : 0;
		cylinders += at % 7 == 0 ? 1 : 0;
	}
	const size_t before = 1 + HOUSES + HOUSES * FLOORS + ALL + surfaces + joints * 2;
	engine::bake::RobloxInstance pointer;
	pointer.ClassName = "ObjectValue";
	pointer.Name = "Pointer";
	set(pointer, "Value", engine::bake::RobloxReference{static_cast<uint32_t>(before + 1)});
	engine::bake::RobloxInstance target;
	target.ClassName = "Folder";
	target.Name = "Target";
	workspace.Children.push_back(std::move(pointer));
	workspace.Children.push_back(std::move(target));
	model.Roots.push_back(std::move(workspace));

	struct Outcome {
		std::vector<std::string> Analysis;
		studio::RobloxImportResult Report;
		std::vector<std::byte> World;
		std::string Error;
	};
	const auto run = [&model](Outcome &out) {
		out.Analysis = RowsOf(studio::AnalyzeRobloxImport(model));
		engine::ecs::Store store("roblox-large");
		if (!studio::ImportRobloxPlace(store, model, {}, {}, out.Report, out.Error)) return;
		engine::core::ByteWriter writer;
		store.Save(writer);
		out.World.assign(writer.Bytes().begin(), writer.Bytes().end());

		const auto root = store.FindFirstRoot("Workspace");
		const auto found = store.FindFirstChild(root, "Pointer");
		engine::ecs::Entity named;
		if (!store.GetProperty(found, Name("Value"), &named, sizeof(named)) ||
			named != store.FindFirstChild(root, "Target"))
			out.Error = "the reference names something else";
		for (size_t at = 0; at < ALL && out.Error.empty(); at++) {
			const auto part = store.FindFirstChild(root, "Part" + std::to_string(at), true);
			Name material, group;
			if (!store.GetProperty(part, Name("Material"), &material, sizeof(material)) ||
				!store.GetProperty(part, Name("CollisionGroup"), &group, sizeof(group)) ||
				(at % 3 == 0 && material.Text() != "Wood") || (at % 3 == 2 && material.Text() != "Neon") ||
				(at % 3 == 1 && material.Text() == "NoSuchMaterial") ||
				group.Text() != "Group" + std::to_string(at % 2))
				out.Error = "part " + std::to_string(at) + " holds a neighbour's value";
		}
	};

	// One thread with no pool, as every other test here runs.
	struct Pool {
		unsigned Before = engine::parallel::Jobs::WorkerCount();
		~Pool() {
			engine::parallel::Jobs::Stop();
			if (Before > 0) engine::parallel::Jobs::Start(Before);
		}
	} pool;
	engine::parallel::Jobs::Stop();
	Outcome alone;
	run(alone);
	REQUIRE(alone.Error.empty());
	const auto skipped = [&alone](std::string_view property) {
		size_t count = 0;
		for (const auto &skip : alone.Report.SkippedProperties)
			if (skip.PropertyName == property) count += skip.Occurrences;
		return count;
	};
	CHECK(skipped("RobloxOnly") == ALL);
	CHECK(skipped("Material") == ALL / 3 + (ALL % 3 > 1 ? 1 : 0));
	CHECK(skipped("EmissiveStrength") == surfaces);
	CHECK(alone.Report.Instances == before - joints * 2 + 2);
	CHECK(alone.Report.Materials == 3);
	CHECK(alone.Analysis.front() == std::to_string(before - joints + 2) + " in 7");
	for (const auto &entry : alone.Report.Substitutions) {
		if (entry.SourceClass == "Part (Cylinder)") CHECK(entry.Instances == cylinders);
		if (entry.SourceClass == "SurfaceAppearance") CHECK(entry.Instances == surfaces);
		if (entry.SourceClass == "Snap") CHECK(entry.Instances == joints);
	}

	// A background task, with the pool to share its work.
	engine::parallel::Jobs::Start(4);
	const uint64_t classes = engine::ecs::Classes::Revision();
	Outcome behind;
	std::thread::id worker;
	{
		engine::parallel::TaskScope scope("test.roblox", engine::parallel::TaskLane::Background);
		std::atomic<bool> ended = false;
		scope.Start("test.roblox", [&] {
			worker = std::this_thread::get_id();
			run(behind);
			ended = true;
		});
		while (!ended)
			std::this_thread::yield();
		scope.Join();
	}
	CHECK(worker != std::this_thread::get_id());
	CHECK(engine::ecs::Classes::Revision() == classes);
	CHECK(behind.Error.empty());
	CHECK(behind.Analysis == alone.Analysis);
	CHECK(behind.World.size() > 100000);
	CHECK(behind.World == alone.World);
	CHECK(behind.Report.Properties == alone.Report.Properties);
}

TEST_CASE("a roblox place port writes and reloads its world", "[studio][robloximport]") {
	ScratchConfig scratch;
	std::filesystem::create_directories(scratch.Root);
	const std::filesystem::path source = scratch.Root / "source.rbxlx";
	const std::filesystem::path destination = scratch.Root / "Ported.aworld";
	std::ofstream(source) << R"xml(
		<roblox version="4">
			<Item class="Part" referent="RBX0">
				<Properties>
					<string name="Name">Block</string>
					<Vector3 name="size"><X>0.125</X><Y>3.25</Y><Z>0.03125</Z></Vector3>
					<Color3uint8 name="Color">4294901760</Color3uint8>
					<float name="Transparency">0.375</float>
					<string name="CollisionGroup">Ground</string>
				</Properties>
			</Item>
			<Item class="Part" referent="RBX6">
				<Properties>
					<string name="Name">TintedBlock</string>
					<Vector3 name="Size"><X>3.5</X><Y>7</Y><Z>1.25</Z></Vector3>
					<Color3 name="Color"><R>0.25</R><G>0.5</G><B>0.75</B></Color3>
				</Properties>
			</Item>
			<Item class="RemoteEvent" referent="RBX1">
				<Properties><string name="Name">InterfaceRemote</string></Properties>
			</Item>
			<Item class="BindableEvent" referent="RBX2">
				<Properties><string name="Name">InterfaceBindable</string></Properties>
			</Item>
			<Item class="SoundGroup" referent="RBX3">
				<Properties><string name="Name">InterfaceAudio</string></Properties>
			</Item>
			<Item class="GuiService" referent="RBX4">
				<Properties><string name="Name">GuiService</string></Properties>
			</Item>
			<Item class="ChangeHistoryService" referent="RBX5">
				<Properties><string name="Name">ChangeHistoryService</string></Properties>
			</Item>
			<Item class="SoundService" referent="RBX7">
				<Properties><string name="Name">SoundService</string></Properties>
				<Item class="Folder" referent="RBX8">
					<Properties><string name="Name">Music</string></Properties>
					<Item class="Sound" referent="RBX9">
						<Properties><string name="Name">Theme</string></Properties>
					</Item>
				</Item>
			</Item>
		</roblox>
	)xml";

	studio::RobloxWorldPortResult report;
	std::string error;
	REQUIRE(
		studio::PortRobloxPlace(
			source, destination, studio::RobloxAssetMappings{}, studio::RobloxClassMappings{}, report, error
		)
	);
	CHECK(error.empty());
	CHECK(report.Analysis.Instances == 10);
	CHECK(report.Import.Instances == 10);
	CHECK(std::filesystem::file_size(destination) > 0);

	// The emitted .aworld carries the Ground group a fresh world has never heard of.
	engine::world::Universe loaded;
	const engine::world::WorldId world =
		engine::game::ImportWorld(loaded, destination, engine::core::Name{}, error);
	REQUIRE(world.IsValid());
	CHECK(error.empty());
	loaded.Enter(world, [](engine::ecs::Store &store) {
		const engine::ecs::Entity block = store.FindFirstRoot("Block");
		REQUIRE(block != engine::ecs::NULL_ENTITY);
		const engine::scene::Bounds *bounds = store.Get<engine::scene::Bounds>(block);
		REQUIRE(bounds != nullptr);
		CHECK(bounds->HalfExtent == engine::core::Vector3{0.0625f, 1.625f, 0.015625f});
		const engine::scene::Collider *collider = store.Get<engine::scene::Collider>(block);
		REQUIRE(collider != nullptr);
		CHECK(collider->Extent == bounds->HalfExtent);
		const engine::scene::Visual *visual = store.Get<engine::scene::Visual>(block);
		REQUIRE(visual != nullptr);
		CHECK(visual->Tint == engine::core::Color3{1.0f, 0.0f, 0.0f});
		CHECK(visual->Transparency == 0.375f);
		const auto &groups = engine::scene::CollisionGroupsOf(store);
		const uint32_t group = groups.IndexOf(engine::core::Name("Ground"));
		REQUIRE(group != engine::spatial::NO_GROUP);
		CHECK(collider->Layer.Bits == engine::spatial::LayerMask::Only(group).Bits);
		CHECK(collider->Mask.Bits == groups.MaskFor(group).Bits);

		const engine::ecs::Entity tinted = store.FindFirstRoot("TintedBlock");
		REQUIRE(tinted != engine::ecs::NULL_ENTITY);
		const engine::scene::Bounds *tintedBounds = store.Get<engine::scene::Bounds>(tinted);
		const engine::scene::Visual *tintedVisual = store.Get<engine::scene::Visual>(tinted);
		REQUIRE(tintedBounds != nullptr);
		REQUIRE(tintedVisual != nullptr);
		CHECK(tintedBounds->HalfExtent == engine::core::Vector3{1.75f, 3.5f, 0.625f});
		CHECK(tintedVisual->Tint == engine::bake::RobloxColour(0.25f, 0.5f, 0.75f));

		for (const std::string_view name :
			 {"InterfaceRemote",
			  "InterfaceBindable",
			  "InterfaceAudio",
			  "GuiService",
			  "ChangeHistoryService"}) {
			const engine::ecs::Entity instance = store.FindFirstRoot(name);
			REQUIRE(instance != engine::ecs::NULL_ENTITY);
		}
		CHECK(
			store.ClassOf(store.FindFirstRoot("InterfaceRemote")) ==
			engine::ecs::Classes::Find(engine::core::Name("RemoteEvent"))
		);
		CHECK(
			store.ClassOf(store.FindFirstRoot("InterfaceBindable")) ==
			engine::ecs::Classes::Find(engine::core::Name("BindableEvent"))
		);
		CHECK(
			store.ClassOf(store.FindFirstRoot("InterfaceAudio")) ==
			engine::ecs::Classes::Find(engine::core::Name("SoundGroup"))
		);
		const engine::ecs::Entity service = engine::scene::SoundServiceOf(store);
		REQUIRE(service != engine::ecs::NULL_ENTITY);
		const engine::ecs::Entity music = store.FindFirstChild(service, "Music");
		REQUIRE(music != engine::ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(music, "Theme") != engine::ecs::NULL_ENTITY);
	});
}

namespace {
	engine::bake::RobloxInstance PartNode(std::string className, std::string name) {
		engine::bake::RobloxInstance part;
		part.ClassName = std::move(className);
		part.Name = std::move(name);
		return part;
	}

	template <typename T> void AddValue(engine::bake::RobloxInstance &node, std::string name, T value) {
		engine::bake::RobloxValue held;
		held.Set(std::move(value));
		node.Properties.push_back({std::move(name), std::move(held)});
	}

	// Three interleaved big-endian int32 chunk deltas, as SmoothGrid stores them.
	void ChunkPosition(std::string &grid, int32_t x, int32_t y, int32_t z) {
		const std::array<uint32_t, 3> axes{
			static_cast<uint32_t>(x), static_cast<uint32_t>(y), static_cast<uint32_t>(z)
		};
		for (int shift = 24; shift >= 0; shift -= 8) {
			for (const uint32_t axis : axes) {
				grid.push_back(static_cast<char>((axis >> shift) & 0xFF));
			}
		}
	}

	// Fills the rest of a chunk with air in runs of 256.
	void AirRuns(std::string &grid, size_t voxels) {
		while (voxels > 0) {
			const size_t run = std::min<size_t>(voxels, 256);
			grid.push_back(static_cast<char>(0x80));
			grid.push_back(static_cast<char>(run - 1));
			voxels -= run;
		}
	}
}

TEST_CASE("roblox smooth terrain decodes and becomes one mesh part", "[studio][robloximport][terrain]") {
	SECTION("roblox smooth terrain decodes chunk deltas runs and occupancy") {
		std::string grid{"\x01\x05", 2};
		ChunkPosition(grid, 1, 0, -1);
		grid.push_back(static_cast<char>(0x82)); // grass, full, run follows
		grid.push_back(3);						 // four voxels along x
		grid.push_back(static_cast<char>(0x42)); // grass, occupancy follows
		grid.push_back(10);						 // mostly empty, so air
		AirRuns(grid, 32768 - 5);

		studio::RobloxTerrainMesh mesh;
		std::string error;
		REQUIRE(studio::BuildRobloxTerrainMesh(grid, mesh, error));
		CHECK(mesh.Chunks == 1);
		CHECK(mesh.SolidVoxels == 4);
		// One bar of four voxels: six faces, each a merged rectangle.
		CHECK(mesh.Solid.Indices.size() == 6 * 6);
		CHECK(mesh.Solid.Positions.size() == 6 * 4);
		CHECK(mesh.Water.Indices.empty());
		CHECK(mesh.Solid.Minimum == engine::core::Vector3{128.0f, 0.0f, -128.0f});
		CHECK(mesh.Solid.Maximum == engine::core::Vector3{144.0f, 4.0f, -124.0f});
		CHECK(studio::RobloxTerrainMaterialName(mesh.Solid.Materials.front()) == "Grass");

		std::string overflow{"\x01\x05", 2};
		ChunkPosition(overflow, 0, 0, 0);
		AirRuns(overflow, 32768 - 1);
		overflow.push_back(static_cast<char>(0x82));
		overflow.push_back(5);
		studio::RobloxTerrainMesh untouched;
		untouched.Chunks = 7;
		CHECK_FALSE(studio::BuildRobloxTerrainMesh(overflow, untouched, error));
		CHECK(untouched.Chunks == 7);
		CHECK_FALSE(error.empty());
	}

	SECTION("roblox smooth terrain reads the zero count escape") {
		// Newer places write a count byte of 0 and one more byte; the run is one voxel.
		std::string grid{"\x01\x05", 2};
		ChunkPosition(grid, 0, 0, 0);
		grid.push_back(static_cast<char>(0xC2)); // grass, occupancy and count follow
		grid.push_back(static_cast<char>(0xF4)); // solid
		grid.push_back(0);						 // escape
		grid.push_back(static_cast<char>(0xFF)); // skipped
		AirRuns(grid, 32768 - 1);

		studio::RobloxTerrainMesh mesh;
		std::string error;
		REQUIRE(studio::BuildRobloxTerrainMesh(grid, mesh, error));
		CHECK(mesh.SolidVoxels == 1);
		CHECK(mesh.Solid.Indices.size() == 6 * 6);
		CHECK(mesh.Solid.Maximum == engine::core::Vector3{4.0f, 4.0f, 4.0f});
	}

	SECTION("roblox smooth terrain stores its voxels x fastest, then z, then y") {
		// Two voxels along x, three rows along z, then one voxel a layer up.
		std::string grid{"\x01\x05", 2};
		ChunkPosition(grid, 0, 0, 0);
		for (int row = 0; row < 3; ++row) {
			grid.push_back(static_cast<char>(0x82)); // grass, full, run follows
			grid.push_back(1);						 // two voxels
			AirRuns(grid, 30);
		}
		AirRuns(grid, 1024 - 3 * 32);
		grid.push_back(static_cast<char>(0x02));
		AirRuns(grid, 32768 - 1025);

		studio::RobloxTerrainMesh mesh;
		std::string error;
		REQUIRE(studio::BuildRobloxTerrainMesh(grid, mesh, error));
		CHECK(mesh.SolidVoxels == 7);
		CHECK(mesh.Solid.Minimum == engine::core::Vector3{0.0f, 0.0f, 0.0f});
		CHECK(mesh.Solid.Maximum == engine::core::Vector3{8.0f, 8.0f, 12.0f});
	}

	SECTION("roblox terrain hides faces between neighbours, across chunks too") {
		// Voxel x = 31 of chunk 0 and x = 0 of chunk 1 touch across the chunk edge;
		// the face between them must not be drawn. A water voxel beside the second
		// shows the solid face toward it, and hides its own face toward the solid.
		std::string grid{"\x01\x05", 2};
		ChunkPosition(grid, 0, 0, 0);
		AirRuns(grid, 31);
		grid.push_back(static_cast<char>(0x02)); // grass at x = 31
		AirRuns(grid, 32768 - 32);
		ChunkPosition(grid, 1, 0, 0);
		grid.push_back(static_cast<char>(0x08)); // rock at x = 0
		grid.push_back(static_cast<char>(0x01)); // water at x = 1
		AirRuns(grid, 32768 - 2);

		studio::RobloxTerrainMesh mesh;
		std::string error;
		REQUIRE(studio::BuildRobloxTerrainMesh(grid, mesh, error));
		CHECK(mesh.Chunks == 2);
		// Two solid voxels, five faces each: the shared face is hidden on both sides.
		CHECK(mesh.Solid.Indices.size() / 6 == 10);
		// The water voxel shows five faces: not the one against the rock.
		CHECK(mesh.Water.Indices.size() / 6 == 5);
		// Every face points away from its voxel: no normal crosses x = 128 inward.
		for (size_t vertex = 0; vertex < mesh.Solid.Positions.size(); ++vertex)
			if (mesh.Solid.Positions[vertex].X == 128.0f) CHECK(mesh.Solid.Normals[vertex].X == 0.0f);
	}

	SECTION("roblox terrain becomes one mesh part beside the existing terrain") {
		std::string grid{"\x01\x05", 2};
		ChunkPosition(grid, 0, 0, 0);
		grid.push_back(static_cast<char>(0x81)); // water
		grid.push_back(1);
		AirRuns(grid, 32768 - 2);

		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance workspace = PartNode("Workspace", "Workspace");
		engine::bake::RobloxInstance terrain = PartNode("Terrain", "Terrain");
		AddValue(terrain, "SmoothGrid", grid);
		AddValue(terrain, "WaterColor", engine::core::Color3{0.0f, 0.25f, 0.5f});
		workspace.Children.push_back(std::move(terrain));
		model.Roots.push_back(std::move(workspace));

		const studio::RobloxImportAnalysis analysis = studio::AnalyzeRobloxImport(model);
		CHECK(analysis.MissingProperties.empty());

		engine::ecs::Store store("roblox-terrain");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		CHECK(report.TerrainChunks == 1);
		CHECK(report.TerrainTriangles == 0);
		CHECK(report.TerrainWaterTriangles == 12);

		const engine::ecs::Entity root = store.FindFirstRoot("Workspace");
		REQUIRE(root != engine::ecs::NULL_ENTITY);
		const engine::ecs::ClassId terrainClass = engine::ecs::Classes::Find(engine::core::Name("Terrain"));
		size_t terrains = 0;
		store.EachChild(root, [&](engine::ecs::Entity child) {
			terrains += store.ClassOf(child) == terrainClass ? 1 : 0;
		});
		CHECK(terrains == 1);

		const engine::ecs::Entity meshes = store.FindFirstChild(root, "TerrainMesh");
		REQUIRE(meshes != engine::ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(meshes, "TerrainSurface") == engine::ecs::NULL_ENTITY);
		const engine::ecs::Entity water = store.FindFirstChild(meshes, "TerrainWater");
		REQUIRE(water != engine::ecs::NULL_ENTITY);
		engine::core::Vector3 size;
		REQUIRE(store.GetProperty(water, engine::core::Name("Size"), &size, sizeof(size)));
		CHECK(size == engine::core::Vector3{8.0f, 4.0f, 4.0f});
		bool collides = true;
		REQUIRE(store.GetProperty(water, engine::core::Name("CanCollide"), &collides, sizeof(collides)));
		CHECK_FALSE(collides);

		// The part draws the mesh beneath it.
		const engine::ecs::Entity editable = store.FindFirstChild(water, "TerrainWaterMesh");
		REQUIRE(editable != engine::ecs::NULL_ENTITY);
		const auto *held = store.Get<engine::scene::EditableMesh>(editable);
		REQUIRE(held != nullptr);
		CHECK(held->Indices.size() == 36);
		engine::core::Name meshId;
		REQUIRE(store.GetProperty(water, engine::core::Name("MeshId"), &meshId, sizeof(meshId)));
		CHECK(meshId == engine::scene::EditableMeshContentName(store, editable));

		// Coloured by the terrain's palette image, one block per material.
		const engine::ecs::Entity palette = store.FindFirstChild(meshes, "TerrainPalette");
		REQUIRE(palette != engine::ecs::NULL_ENTITY);
		engine::core::Name texture;
		const engine::ecs::Entity ground = WornMaterial(store, water);
		REQUIRE(store.GetProperty(ground, engine::core::Name("ColorMap"), &texture, sizeof(texture)));
		CHECK(texture == engine::scene::EditableImageContentName(store, palette));
		const auto *image = store.Get<engine::scene::EditableImage>(palette);
		REQUIRE(image != nullptr);
		// The water slot holds the place's water colour: (0, 0.25, 0.5) linear.
		const size_t waterTexel = (static_cast<size_t>(image->Width) * 8 + 16 + 8) * 4;
		CHECK(image->Pixels[waterTexel] == 0);
		CHECK(image->Pixels[waterTexel + 2] > image->Pixels[waterTexel + 1]);
	}
}

TEST_CASE("roblox properties map to supported values or report why not", "[studio][robloximport]") {
	SECTION("roblox substitutions preserve spatial part values and report approximations") {
		engine::scene::EnsureClassTree();
		engine::bake::RobloxModel model;
		for (const std::string_view sourceClass :
			 {"Seat", "VehicleSeat", "TrussPart", "WedgePart", "CornerWedgePart", "UnionOperation"}) {
			engine::bake::RobloxInstance source;
			source.ClassName = std::string(sourceClass);
			source.Name = std::string(sourceClass);
			engine::bake::RobloxValue size;
			size.Set(engine::core::Vector3{0.125f, 3.25f, 0.03125f});
			source.Properties.push_back({"Size", std::move(size)});
			engine::bake::RobloxValue frame;
			frame.Set(engine::core::CFrame(engine::core::Vector3{4.0f, -2.0f, 0.5f}));
			source.Properties.push_back({"CFrame", std::move(frame)});
			engine::bake::RobloxValue color;
			color.Set(engine::core::Color3{0.25f, 0.5f, 0.75f});
			source.Properties.push_back({"Color", std::move(color)});
			model.Roots.push_back(std::move(source));
		}
		engine::bake::RobloxInstance container;
		container.ClassName = "Folder";
		container.Name = "Container";
		engine::bake::RobloxInstance hat;
		hat.ClassName = "Hat";
		hat.Name = "Hat";
		container.Children.push_back(std::move(hat));
		model.Roots.push_back(std::move(container));

		const studio::RobloxImportAnalysis analysis = studio::AnalyzeRobloxImport(model);
		CHECK(analysis.MissingClasses.empty());
		REQUIRE(analysis.Substitutions.size() == 7);

		engine::ecs::Store store("roblox-substitutions");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		CHECK(report.Substitutions.size() == analysis.Substitutions.size());
		const engine::ecs::Entity containerEntity = store.FindFirstRoot("Container");
		REQUIRE(containerEntity != engine::ecs::NULL_ENTITY);
		const engine::ecs::Entity accessory = store.FindFirstChild(containerEntity, "Hat");
		REQUIRE(accessory != engine::ecs::NULL_ENTITY);
		CHECK(store.ClassOf(accessory) == engine::ecs::Classes::Find(engine::core::Name("Accessory")));
		for (const std::string_view sourceClass : {"Seat", "VehicleSeat", "TrussPart", "UnionOperation"}) {
			const engine::ecs::Entity instance = store.FindFirstRoot(sourceClass);
			REQUIRE(instance != engine::ecs::NULL_ENTITY);
			CHECK(store.ClassOf(instance) == engine::scene::PartClass());
			const engine::scene::Bounds *bounds = store.Get<engine::scene::Bounds>(instance);
			const engine::scene::Collider *collider = store.Get<engine::scene::Collider>(instance);
			REQUIRE(bounds != nullptr);
			REQUIRE(collider != nullptr);
			engine::core::Vector3 size;
			REQUIRE(store.GetProperty(instance, engine::core::Name("Size"), &size, sizeof(size)));
			CHECK(size == engine::core::Vector3{0.125f, 3.25f, 0.03125f});
			CHECK(bounds->HalfExtent == engine::core::Vector3{0.0625f, 1.625f, 0.015625f});
			CHECK(collider->Extent == bounds->HalfExtent);
			const engine::scene::Visual *visual = store.Get<engine::scene::Visual>(instance);
			REQUIRE(visual != nullptr);
			CHECK(visual->Tint == engine::core::Color3{0.25f, 0.5f, 0.75f});
			engine::core::CFrame frame;
			REQUIRE(store.GetProperty(instance, engine::core::Name("CFrame"), &frame, sizeof(frame)));
			CHECK(frame.Position == engine::core::Vector3{4.0f, -2.0f, 0.5f});
		}
	}

	SECTION("a line handle's width in pixels becomes metres") {
		engine::scene::EnsureClassTree();
		engine::gui::RegisterGuiClasses();
		engine::bake::RobloxInstance line;
		line.ClassName = "LineHandleAdornment";
		line.Name = "Line";
		engine::bake::RobloxValue thickness;
		thickness.Set(10.0);
		line.Properties.push_back({"Thickness", std::move(thickness)});
		engine::bake::RobloxModel model;
		model.Roots.push_back(std::move(line));
		engine::ecs::Store store("roblox-line-handle");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		const auto *shape = store.Get<engine::gui::LineHandleShape>(store.FindFirstRoot("Line"));
		REQUIRE(shape != nullptr);
		CHECK(shape->Thickness == Catch::Approx(0.2f));
	}

	SECTION("the sun of a new Roblox place is as strong as that of a new world here") {
		engine::bake::RobloxInstance lighting;
		lighting.ClassName = "Lighting";
		lighting.Name = "Lighting";
		engine::bake::RobloxValue brightness;
		brightness.Set(3.0);
		lighting.Properties.push_back({"Brightness", std::move(brightness)});
		engine::bake::RobloxModel model;
		model.Roots.push_back(std::move(lighting));
		engine::ecs::Store store("roblox-lighting");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		const auto *light =
			store.Get<engine::scene::LightingServiceComponent>(store.FindFirstRoot("Lighting"));
		REQUIRE(light != nullptr);
		CHECK(light->Brightness == Catch::Approx(engine::scene::LightingServiceComponent{}.Brightness));
	}

	SECTION("roblox sky faces and surface appearances map to supported parent properties") {
		engine::scene::EnsureClassTree();
		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance sky;
		sky.ClassName = "Sky";
		sky.Name = "Sky";
		for (const auto &[source, target] : std::array<std::pair<std::string_view, std::string_view>, 6>{{
				 {"SkyboxFt", "front.atex"},
				 {"SkyboxBk", "back.atex"},
				 {"SkyboxLf", "left.atex"},
				 {"SkyboxRt", "right.atex"},
				 {"SkyboxUp", "up.atex"},
				 {"SkyboxDn", "down.atex"},
			 }}) {
			engine::bake::RobloxValue value;
			value.Set(std::string(target));
			sky.Properties.push_back({std::string(source), std::move(value)});
		}
		model.Roots.push_back(std::move(sky));

		engine::bake::RobloxInstance mesh;
		mesh.ClassName = "MeshPart";
		mesh.Name = "Mesh";
		engine::bake::RobloxValue size;
		size.Set(engine::core::Vector3{0.125f, 3.25f, 0.03125f});
		mesh.Properties.push_back({"Size", std::move(size)});
		engine::bake::RobloxValue meshId;
		meshId.Set(std::string("mesh.amesh"));
		mesh.Properties.push_back({"MeshId", std::move(meshId)});
		engine::bake::RobloxInstance appearance;
		appearance.ClassName = "SurfaceAppearance";
		appearance.Name = "Appearance";
		for (const auto &[name, value] : std::array<std::pair<std::string_view, std::string_view>, 4>{{
				 {"ColorMap", "colour.atex"},
				 {"NormalMap", "normal.atex"},
				 {"RoughnessMap", "rough.atex"},
				 {"MetalnessMap", "metal.atex"},
			 }}) {
			engine::bake::RobloxValue property;
			property.Set(std::string(value));
			appearance.Properties.push_back({std::string(name), std::move(property)});
		}
		engine::bake::RobloxValue color;
		color.Set(engine::core::Color3{0.1f, 0.2f, 0.3f});
		appearance.Properties.push_back({"Color", std::move(color)});
		engine::bake::RobloxValue unsupported;
		unsupported.Set(std::string("ignored"));
		appearance.Properties.push_back({"Unsupported", std::move(unsupported)});
		mesh.Children.push_back(std::move(appearance));
		model.Roots.push_back(std::move(mesh));

		engine::ecs::Store store("roblox-sky-surface");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		const engine::ecs::Entity skybox = store.FindFirstRoot("Sky");
		REQUIRE(skybox != engine::ecs::NULL_ENTITY);
		for (const auto &[name, expected] : std::array<std::pair<std::string_view, std::string_view>, 6>{{
				 {"Front", "front.atex"},
				 {"Back", "back.atex"},
				 {"Left", "left.atex"},
				 {"Right", "right.atex"},
				 {"Up", "up.atex"},
				 {"Down", "down.atex"},
			 }}) {
			engine::core::Name actual;
			REQUIRE(
				store.GetProperty(skybox, engine::core::Name(std::string(name)), &actual, sizeof(actual))
			);
			CHECK(actual == engine::core::Name(std::string(expected)));
		}
		const engine::ecs::Entity meshPart = store.FindFirstRoot("Mesh");
		REQUIRE(meshPart != engine::ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(meshPart, "Appearance") == engine::ecs::NULL_ENTITY);
		const engine::scene::Bounds *bounds = store.Get<engine::scene::Bounds>(meshPart);
		const engine::scene::Collider *collider = store.Get<engine::scene::Collider>(meshPart);
		REQUIRE(bounds != nullptr);
		REQUIRE(collider != nullptr);
		engine::core::Vector3 fullSize;
		REQUIRE(store.GetProperty(meshPart, engine::core::Name("Size"), &fullSize, sizeof(fullSize)));
		CHECK(fullSize == engine::core::Vector3{0.125f, 3.25f, 0.03125f});
		CHECK(bounds->HalfExtent == engine::core::Vector3{0.0625f, 1.625f, 0.015625f});
		CHECK(collider->Extent == bounds->HalfExtent);
		const auto readName = [&](std::string_view name) {
			engine::core::Name value;
			REQUIRE(store.GetProperty(
				WornMaterial(store, meshPart), engine::core::Name(std::string(name)), &value, sizeof(value)
			));
			return value;
		};
		CHECK(readName("ColorMap") == engine::core::Name("colour.atex"));
		CHECK(readName("NormalMap") == engine::core::Name("normal.atex"));
		CHECK(readName("RoughnessMap") == engine::core::Name("rough.atex"));
		CHECK(readName("MetalnessMap") == engine::core::Name("metal.atex"));
		engine::core::Color3 surface;
		REQUIRE(store.GetProperty(meshPart, engine::core::Name("SurfaceColor"), &surface, sizeof(surface)));
		CHECK(surface == engine::core::Color3{0.1f, 0.2f, 0.3f});
		CHECK(report.Instances == 3);
		REQUIRE(report.SkippedProperties.size() == 1);
		CHECK(report.SkippedProperties[0].ClassName == "SurfaceAppearance");
		CHECK(report.SkippedProperties[0].PropertyName == "Unsupported");
		REQUIRE(report.Substitutions.size() == 2);
		CHECK(report.Substitutions[1].SourceClass == "SurfaceAppearance");
		CHECK(report.Substitutions[1].TargetClass == "Material");
		// The analysis looks for the maps on the Material, not on the part.
		const studio::RobloxImportAnalysis analysis = studio::AnalyzeRobloxImport(model);
		REQUIRE(analysis.MissingProperties.size() == 1);
		CHECK(analysis.MissingProperties[0].PropertyName == "Unsupported");
	}

	SECTION("roblox UI endpoints import without a folder fallback") {
		engine::bake::RobloxModel model;
		for (const std::string_view className :
			 {"RemoteEvent", "BindableEvent", "SoundGroup", "GuiService", "ChangeHistoryService"}) {
			engine::bake::RobloxInstance instance;
			instance.ClassName = std::string(className);
			instance.Name = std::string(className);
			model.Roots.push_back(std::move(instance));
		}

		engine::game::RegisterGameClasses();
		const studio::RobloxImportAnalysis analysis = studio::AnalyzeRobloxImport(model);
		CHECK(analysis.MissingClasses.empty());

		engine::ecs::Store store("roblox-import-ui-endpoints");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(
			studio::ImportRobloxPlace(
				store, model, studio::RobloxAssetMappings{}, studio::RobloxClassMappings{}, report, error
			)
		);
		CHECK(error.empty());
		CHECK(report.FolderFallbackClasses.empty());
		CHECK(report.ReusedRoots == 2);
	}

	SECTION("scaled roblox text keeps its room to grow") {
		engine::game::RegisterGameClasses();
		engine::bake::RobloxModel model;
		for (const bool scaled : {true, false}) {
			engine::bake::RobloxInstance label;
			label.ClassName = "TextLabel";
			label.Name = scaled ? "Scaled" : "Plain";
			engine::bake::RobloxValue value;
			value.Set(scaled);
			label.Properties.push_back({"TextScaled", value});
			value.Set(14.0);
			label.Properties.push_back({"TextSize", value});
			model.Roots.push_back(std::move(label));
		}
		engine::ecs::Store store("roblox-scaled-text");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		CHECK(store.Get<engine::gui::Label>(store.FindFirstRoot("Scaled"))->Size == 100);
		CHECK(store.Get<engine::gui::Label>(store.FindFirstRoot("Plain"))->Size == 14);
	}

	SECTION("roblox import groups fallback classes and skipped properties") {
		engine::scene::EnsureClassTree();

		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance root;
		root.ClassName = "Folder";
		root.Name = "Root";

		engine::bake::RobloxValue sourceText;
		sourceText.Set(std::string("unsupported"));
		engine::bake::RobloxInstance second;
		second.ClassName = "UnmappedContainer";
		second.Name = "Second";
		second.Properties.push_back({"RobloxOnly", sourceText});
		root.Children.push_back(std::move(second));

		engine::bake::RobloxInstance first;
		first.ClassName = "UnmappedContainer";
		first.Name = "First";
		first.Properties.push_back({"RobloxOnly", sourceText});
		root.Children.push_back(std::move(first));

		engine::bake::RobloxInstance mapped;
		mapped.ClassName = "MappedPart";
		mapped.Name = "Mapped";
		mapped.Properties.push_back({"Size", sourceText});
		root.Children.push_back(std::move(mapped));
		model.Roots.push_back(std::move(root));

		engine::ecs::Store store("roblox-import-report");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(
			studio::ImportRobloxPlace(
				store,
				model,
				studio::RobloxAssetMappings{},
				studio::RobloxClassMappings{{"MappedPart", "Part"}},
				report,
				error
			)
		);
		CHECK(error.empty());
		REQUIRE(report.FolderFallbackClasses.size() == 1);
		CHECK(report.FolderFallbackClasses[0].ClassName == "UnmappedContainer");
		CHECK(report.FolderFallbackClasses[0].Instances == 2);
		REQUIRE(report.SkippedProperties.size() == 2);
		CHECK(report.SkippedProperties[0].ClassName == "MappedPart");
		CHECK(report.SkippedProperties[0].PropertyName == "Size");
		CHECK(report.SkippedProperties[0].Reason == "source value type is incompatible");
		CHECK(report.SkippedProperties[0].Occurrences == 1);
		CHECK(report.SkippedProperties[1].ClassName == "UnmappedContainer");
		CHECK(report.SkippedProperties[1].PropertyName == "RobloxOnly");
		CHECK(report.SkippedProperties[1].Reason == "no matching engine property");
		CHECK(report.SkippedProperties[1].Occurrences == 2);
	}

	SECTION("a roblox collision group is registered before the part uses it") {
		engine::scene::EnsureClassTree();

		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance part;
		part.ClassName = "Part";
		part.Name = "Enemy";
		engine::bake::RobloxValue group;
		group.Set(std::string("Enemies"));
		part.Properties.push_back({"CollisionGroup", std::move(group)});
		model.Roots.push_back(std::move(part));

		engine::ecs::Store store("roblox-collision-group");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(
			studio::ImportRobloxPlace(
				store, model, studio::RobloxAssetMappings{}, studio::RobloxClassMappings{}, report, error
			)
		);

		const auto &groups = engine::scene::CollisionGroupsOf(store);
		const uint32_t index = groups.IndexOf(engine::core::Name("Enemies"));
		REQUIRE(index != engine::spatial::NO_GROUP);
		const engine::ecs::Entity enemy = store.FindFirstRoot("Enemy");
		REQUIRE(enemy != engine::ecs::NULL_ENTITY);
		const engine::scene::Collider *collider = store.Get<engine::scene::Collider>(enemy);
		REQUIRE(collider != nullptr);
		CHECK(collider->Layer.Bits == engine::spatial::LayerMask::Only(index).Bits);
		CHECK(collider->Mask.Bits == groups.MaskFor(index).Bits);
		CHECK(report.Properties == 1);
	}

	SECTION("roblox import preserves integers and rejects unrepresentable numbers") {
		engine::scene::EnsureClassTree();
		engine::ecs::Store store("roblox-numbers");
		engine::bake::RobloxModel model;
		const auto add = [&](std::string name, auto number) {
			engine::bake::RobloxInstance node;
			node.ClassName = "IntValue";
			node.Name = std::move(name);
			engine::bake::RobloxValue value;
			value.Set(number);
			node.Properties.push_back({"Value", value});
			model.Roots.push_back(std::move(node));
		};
		add("Precise", int64_t{9007199254740993});
		add("Maximum", std::numeric_limits<int64_t>::max());
		add("Minimum", std::numeric_limits<int64_t>::min());
		add("Overflow", 9223372036854775808.0);
		add("Fraction", 1.5);
		add("NotFinite", std::numeric_limits<double>::infinity());
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		CHECK(report.Properties == 3);
		const auto integer = [&](const char *name) {
			int64_t value = 0;
			REQUIRE(store.GetProperty(
				store.FindFirstRoot(name), engine::core::Name("Value"), &value, sizeof(value)
			));
			return value;
		};
		CHECK(integer("Precise") == 9007199254740993);
		CHECK(integer("Maximum") == std::numeric_limits<int64_t>::max());
		CHECK(integer("Minimum") == std::numeric_limits<int64_t>::min());
		CHECK(integer("Overflow") == 0);
		CHECK(integer("Fraction") == 0);
		CHECK(integer("NotFinite") == 0);
	}

	SECTION("roblox particle sequences reach their authored properties") {
		const std::string xml =
			R"xml(<roblox version="4"><Item class="ParticleEmitter" referent="RBX0"><Properties>
			<string name="Name">Emitter</string>
			<NumberSequence name="Size">0 2 0.5 0.5 4 1 1 0 0</NumberSequence>
			<ColorSequence name="Color">0 1 0 0 0 1 0 0 1 0</ColorSequence>
		</Properties></Item></roblox>)xml";
		engine::bake::RobloxModel model;
		std::string error;
		REQUIRE(engine::bake::ReadRobloxFile(std::as_bytes(std::span(xml.data(), xml.size())), model, error));
		REQUIRE(model.LostProperties.empty());
		engine::ecs::Store store("roblox-sequences");
		studio::RobloxImportResult report;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		CHECK(report.Properties == 2);
		const auto emitter = store.FindFirstRoot("Emitter");
		engine::core::NumberSequence size;
		REQUIRE(store.GetProperty(emitter, engine::core::Name("Size"), &size, sizeof(size)));
		REQUIRE(size.Count == 3);
		CHECK(size.Keypoints[1] == engine::core::NumberKeypoint{0.5f, 4.0f, 1.0f});
		engine::core::ColorSequence colour;
		REQUIRE(store.GetProperty(emitter, engine::core::Name("Color"), &colour, sizeof(colour)));
		REQUIRE(colour.Count == 2);
		CHECK(colour.Keypoints[1] == engine::core::ColorKeypoint{1.0f, {0.0f, 0.0f, 1.0f}});
	}

	SECTION("roblox import refuses invalid sequences without changing their authored order") {
		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance emitter;
		emitter.Name = "Emitter";
		emitter.ClassName = "ParticleEmitter";
		engine::bake::RobloxValue size;
		size.Set(engine::bake::RobloxNumberSequence{{0, 1}, {0.75f, 2}, {0.5f, 3}, {1, 4}});
		emitter.Properties.push_back({"Size", size});
		model.Roots.push_back(std::move(emitter));
		engine::ecs::Store store("roblox-invalid-sequences");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		CHECK(report.Properties == 0);
		REQUIRE(report.SkippedProperties.size() == 1);
		CHECK(report.SkippedProperties[0].PropertyName == "Size");
	}

	SECTION("roblox part shapes become builtin meshes in the roblox frame") {
		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance ball = PartNode("Part", "Ball");
		AddValue(ball, "Shape", std::string("Ball"));
		model.Roots.push_back(std::move(ball));

		engine::bake::RobloxInstance corner = PartNode("CornerWedgePart", "Corner");
		AddValue(corner, "Size", engine::core::Vector3{1.0f, 2.0f, 3.0f});
		AddValue(corner, "CFrame", engine::core::CFrame(engine::core::Vector3{5.0f, 6.0f, 7.0f}));
		model.Roots.push_back(std::move(corner));

		engine::bake::RobloxInstance block = PartNode("Part", "Block");
		AddValue(block, "Shape", std::string("Block"));
		model.Roots.push_back(std::move(block));

		const studio::RobloxImportAnalysis analysis = studio::AnalyzeRobloxImport(model);
		CHECK(analysis.MissingClasses.empty());
		CHECK(analysis.MissingProperties.empty());

		engine::ecs::Store store("roblox-shapes");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		CHECK(report.SkippedProperties.empty());

		const engine::ecs::ClassId meshPart = engine::ecs::Classes::Find(engine::core::Name("MeshPart"));
		const engine::ecs::Entity sphere = store.FindFirstRoot("Ball");
		REQUIRE(sphere != engine::ecs::NULL_ENTITY);
		CHECK(store.ClassOf(sphere) == meshPart);
		CHECK(store.ClassOf(store.FindFirstRoot("Block")) == engine::scene::PartClass());

		const engine::ecs::Entity wedge = store.FindFirstRoot("Corner");
		REQUIRE(wedge != engine::ecs::NULL_ENTITY);
		CHECK(store.ClassOf(wedge) == meshPart);
		engine::core::Vector3 size;
		REQUIRE(store.GetProperty(wedge, engine::core::Name("Size"), &size, sizeof(size)));
		CHECK(size == engine::core::Vector3{3.0f, 2.0f, 1.0f});
		engine::core::CFrame frame;
		REQUIRE(store.GetProperty(wedge, engine::core::Name("CFrame"), &frame, sizeof(frame)));
		CHECK(frame.Position == engine::core::Vector3{5.0f, 6.0f, 7.0f});
		// The builtin apex at (-x, -z) lands on Roblox's (+x, -z) corner.
		const engine::core::Vector3 apex = frame.PointToWorldSpace({-0.5f, 0.5f, -0.5f}) - frame.Position;
		CHECK(apex.X > 0.49f);
		CHECK(apex.Z < -0.49f);
	}

	SECTION("roblox tags attributes and legacy joints import") {
		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance part = PartNode("Part", "Guard");
		part.Tags = {"Enemy"};
		engine::bake::RobloxValue speed;
		speed.Set(2.5);
		part.Attributes.push_back({"Speed", speed});
		part.Children.push_back(PartNode("Snap", "Snap"));
		model.Roots.push_back(std::move(part));

		const studio::RobloxImportAnalysis analysis = studio::AnalyzeRobloxImport(model);
		CHECK(analysis.MissingClasses.empty());

		engine::ecs::Store store("roblox-tags");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		CHECK(report.Tags == 1);
		CHECK(report.Attributes == 1);
		const engine::ecs::Entity guard = store.FindFirstRoot("Guard");
		REQUIRE(guard != engine::ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(guard, "Snap") == engine::ecs::NULL_ENTITY);
		CHECK(engine::scene::HasTag(store, guard, engine::core::Name("Enemy")));
		engine::ecs::AttributeValue value;
		REQUIRE(engine::ecs::GetAttribute(store, guard, engine::core::Name("Speed"), value));
		CHECK(value.Double == 2.5);
	}

	SECTION("a roblox model stands at its primary part, its stored pivot or its middle") {
		// Preorder: Primary 0, its part 1, Stored 2, Plain 3, its parts 4 and 5.
		engine::bake::RobloxModel model;
		const auto part = [](engine::core::Vector3 position) {
			engine::bake::RobloxInstance made = PartNode("Part", "Part");
			AddValue(made, "Size", engine::core::Vector3{2.0f, 2.0f, 2.0f});
			AddValue(made, "CFrame", engine::core::CFrame(position));
			return made;
		};
		engine::bake::RobloxInstance primary = PartNode("Model", "Primary");
		AddValue(primary, "PrimaryPart", engine::bake::RobloxReference{1});
		AddValue(primary, "WorldPivotData", engine::core::CFrame(engine::core::Vector3{9.0f, 9.0f, 9.0f}));
		primary.Children.push_back(part({5.0f, 0.0f, 0.0f}));
		AddValue(
			primary.Children.front(),
			"PivotOffset",
			engine::core::CFrame(engine::core::Vector3{0.0f, 1.0f, 0.0f})
		);
		model.Roots.push_back(std::move(primary));
		engine::bake::RobloxInstance stored = PartNode("Model", "Stored");
		AddValue(stored, "WorldPivotData", engine::core::CFrame(engine::core::Vector3{1.0f, 2.0f, 3.0f}));
		model.Roots.push_back(std::move(stored));
		engine::bake::RobloxInstance plain = PartNode("Model", "Plain");
		plain.Children.push_back(part({0.0f, 0.0f, 0.0f}));
		plain.Children.push_back(part({4.0f, 0.0f, 0.0f}));
		model.Roots.push_back(std::move(plain));

		engine::ecs::Store store("roblox-pivots");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		const auto pivot = [&](const char *name) {
			return engine::scene::PivotOf(store, store.FindFirstRoot(name)).Position;
		};
		CHECK(pivot("Primary") == engine::core::Vector3{5.0f, 1.0f, 0.0f});
		CHECK(pivot("Stored") == engine::core::Vector3{1.0f, 2.0f, 3.0f});
		CHECK(pivot("Plain") == engine::core::Vector3{2.0f, 0.0f, 0.0f});
	}

	SECTION("roblox references resolve to the instances they name") {
		// Preorder: Boards 0, Board 1, Stray 2, Sign 3. The board's adornee comes
		// later in the tree, so it can only resolve once everything is built.
		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance boards;
		boards.ClassName = "Folder";
		boards.Name = "Boards";
		const auto board = [](std::string name, uint32_t target) {
			engine::bake::RobloxInstance gui;
			gui.ClassName = "SurfaceGui";
			gui.Name = std::move(name);
			engine::bake::RobloxValue adornee;
			adornee.Set(engine::bake::RobloxReference{target});
			gui.Properties.push_back({"Adornee", adornee});
			return gui;
		};
		boards.Children.push_back(board("Board", 3));
		boards.Children.push_back(board("Stray", 99));
		model.Roots.push_back(std::move(boards));
		model.Roots.push_back(PartNode("Part", "Sign"));

		engine::game::RegisterGameClasses();
		engine::ecs::Store store("roblox-references");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));

		const engine::ecs::Entity sign = store.FindFirstRoot("Sign");
		const engine::ecs::Entity folder = store.FindFirstRoot("Boards");
		REQUIRE(sign != engine::ecs::NULL_ENTITY);
		REQUIRE(folder != engine::ecs::NULL_ENTITY);
		const engine::gui::Surface *placed =
			store.Get<engine::gui::Surface>(store.FindFirstChild(folder, "Board"));
		REQUIRE(placed != nullptr);
		CHECK(placed->Adornee == sign);

		// A reference past the tree is reported, never aimed at something else.
		const engine::gui::Surface *stray =
			store.Get<engine::gui::Surface>(store.FindFirstChild(folder, "Stray"));
		REQUIRE(stray != nullptr);
		CHECK(stray->Adornee == engine::ecs::NULL_ENTITY);
		CHECK(
			std::any_of(
				report.SkippedProperties.begin(), report.SkippedProperties.end(), [](const auto &skip) {
					return skip.PropertyName == "Adornee";
				}
			)
		);
	}

	SECTION("roblox script lint names what the engine cannot provide") {
		engine::bake::RobloxModel model;
		model.Scripts.push_back(
			{"ServerScriptService/Main",
			 "Script",
			 "local players = game:GetService(\"Players\")\n"
			 "local fake = game:GetService('NoSuchService') -- game:GetService(\"Hidden\")\n"
			 "local part = Instance.new(\"Part\")\n"
			 "local body = Instance.new(\"NoSuchClass\")\n"
			 "--[[ Instance.new(\"AlsoHidden\") ]]\n"
			 "local mode = Enum.NoSuchEnum.Value\n"
			 "local lib = require(12345)\n"
			 "local again = game:GetService('NoSuchService')\n"}
		);
		const std::vector<studio::RobloxScriptFinding> findings = studio::LintRobloxScripts(model);
		std::vector<std::tuple<std::string, std::string, size_t>> seen;
		for (const studio::RobloxScriptFinding &finding : findings) {
			seen.emplace_back(finding.Kind, finding.Name, finding.Line);
		}
		CHECK(
			seen == std::vector<std::tuple<std::string, std::string, size_t>>{
						{"service", "NoSuchService", 2},
						{"class", "NoSuchClass", 4},
						{"enum", "Enum.NoSuchEnum", 6},
						{"require", "12345", 7},
					}
		);
	}

	SECTION("roblox special meshes and empty service roots import") {
		engine::bake::RobloxModel model;
		engine::bake::RobloxInstance rock = PartNode("Part", "Rock");
		engine::bake::RobloxInstance mesh = PartNode("SpecialMesh", "Mesh");
		AddValue(mesh, "MeshType", std::string("FileMesh"));
		AddValue(mesh, "MeshId", std::string("rbxassetid://111"));
		AddValue(mesh, "TextureId", std::string("rbxassetid://222"));
		rock.Children.push_back(std::move(mesh));
		model.Roots.push_back(std::move(rock));
		model.Roots.push_back(PartNode("Selection", "Selection"));

		const studio::RobloxImportAnalysis analysis = studio::AnalyzeRobloxImport(model);
		CHECK(analysis.MissingClasses.empty());
		CHECK(analysis.MissingProperties.empty());

		engine::ecs::Store store("roblox-special-mesh");
		studio::RobloxImportResult report;
		std::string error;
		REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
		CHECK(store.FindFirstRoot("Selection") == engine::ecs::NULL_ENTITY);
		const engine::ecs::Entity part = store.FindFirstRoot("Rock");
		REQUIRE(part != engine::ecs::NULL_ENTITY);
		CHECK(store.ClassOf(part) == engine::ecs::Classes::Find(engine::core::Name("MeshPart")));
		CHECK(store.FindFirstChild(part, "Mesh") == engine::ecs::NULL_ENTITY);
		engine::core::Name meshId;
		REQUIRE(store.GetProperty(part, engine::core::Name("MeshId"), &meshId, sizeof(meshId)));
		CHECK(meshId == engine::core::Name("rbxassetid://111"));
	}
}

TEST_CASE(
	"roblox scripts become rojo files wherever rojo can find them again", "[studio][robloximport][rojo]"
) {
	SECTION("a script is ready wherever rojo can express it") {
		const std::vector<studio::RobloxRojoSubject> subjects = studio::RobloxRojoSubjects(RojoSetupModel());
		const std::array<std::pair<const char *, const char *>, 9> expected{{
			{"Boot", "Boot.server.luau"},
			{"Shared/Util", "Shared/Util.luau"},
			{"Rig/Move", "Rig/Move.server.luau"},
			{"init", "init/init.luau"},
			{"Tool.server", "Tool.server/init.luau"},
			{"Main", "Main/init.luau"},
			{"Main/Main", "Main/Main/init.server.luau"},
			{"Main/Kit/v1.2", "Main/Kit/v1.2.client.luau"},
			{"Main/Kit/Leaf", "Main/Kit/Leaf.luau"},
		}};
		REQUIRE(subjects.size() == expected.size());
		for (size_t index = 0; index < expected.size(); index++) {
			CAPTURE(subjects[index].InstancePath, subjects[index].Reason);
			CHECK(subjects[index].Valid);
			CHECK(subjects[index].Reason.empty());
			CHECK(
				subjects[index].InstancePath == std::string("ServerScriptService/") + expected[index].first
			);
			CHECK(
				subjects[index].SourcePath == std::string("src/ServerScriptService/") + expected[index].second
			);
		}
	}

	SECTION("a script rojo could not find again is refused with everything inside it") {
		engine::bake::RobloxInstance service = Holder("ServerScriptService", "ServerScriptService");
		const auto add = [&service](
							 const char *holder,
							 const char *className,
							 const char *script,
							 std::string source = "return {}"
						 ) {
			engine::bake::RobloxInstance node = Holder(holder, className);
			node.Children.push_back(ScriptNode(script, "ModuleScript", std::move(source)));
			service.Children.push_back(std::move(node));
		};
		// Two parts of one name and class, though only the first holds a script.
		add("Flare", "Part", "InFlare");
		service.Children.push_back(Holder("Flare", "Part"));
		// One name, two classes, a script in both: one project node for two.
		add("Door", "Model", "InDoor");
		add("Door", "Tool", "InOtherDoor");
		// One folder on a disk that ignores case.
		add("Lamp", "Model", "InLamp");
		add("lamp", "Model", "InSmallLamp");
		add("../Escape", "Model", "InEscape");
		add("init.luau", "Folder", "InInit");
		add("\xFF", "Folder", "InBytes");
		add("Text", "Folder", "Latin", "return '\xE9'");
		// A refused script takes what it holds with it.
		engine::bake::RobloxInstance outer = ScriptNode("a:b", "ModuleScript", "return {}");
		outer.Children.push_back(ScriptNode("Inner", "ModuleScript", "return {}"));
		service.Children.push_back(std::move(outer));
		add("Kept", "Model", "Ready");

		engine::bake::RobloxModel model;
		model.Roots.push_back(std::move(service));
		engine::bake::RobloxInstance loose = Holder("Loose", "Model");
		loose.Children.push_back(ScriptNode("Stray", "Script", "print(1)"));
		model.Roots.push_back(std::move(loose));
		CollectScripts(model, model.Roots);

		std::map<std::string, std::string> reasons;
		for (const studio::RobloxRojoSubject &subject : studio::RobloxRojoSubjects(model)) {
			CHECK(subject.Valid == subject.Reason.empty());
			reasons[std::filesystem::path(subject.InstancePath).filename().string()] = subject.Reason;
		}
		CHECK(reasons.size() == 13);
		const auto says = [&reasons](const char *script, std::string_view part) {
			CAPTURE(script, reasons[script]);
			CHECK(reasons[script].find(part) != std::string::npos);
		};
		says("InFlare", "ambiguous: more than one Part named Flare");
		says("InDoor", "ambiguous: Door and Door");
		says("InOtherDoor", "ambiguous: Door and Door");
		says("InLamp", "ambiguous: Lamp and lamp");
		says("InSmallLamp", "ambiguous: Lamp and lamp");
		says("InEscape", "safe Rojo file name");
		says("InInit", "init.luau is not a safe Rojo file name");
		says("InBytes", "not UTF-8");
		says("Latin", "not UTF-8");
		says("a:b", "a:b is not a safe Rojo file name");
		says("Inner", "a:b is not a safe Rojo file name");
		says("Stray", "Loose is not a supported Roblox service");
		CHECK(reasons["Ready"].empty());
	}

	SECTION("roblox rojo setup writes a new repeatable project") {
		ScratchConfig scratch;
		std::filesystem::create_directories(scratch.Root);
		const std::filesystem::path destination = scratch.Root / "game-rojo";
		const engine::bake::RobloxModel model = RojoSetupModel();

		studio::RobloxRojoSetupResult setup;
		std::string error;
		REQUIRE(studio::SetupRobloxRojoProject(model, destination, "ImportedGame", setup, error));
		CHECK(error.empty());
		CHECK(setup.ScriptsWritten == model.Scripts.size());
		CHECK(setup.ProjectFile == destination / "default.project.json");

		const auto read = [](const std::filesystem::path &file) {
			std::ifstream in(file, std::ios::binary);
			std::ostringstream text;
			text << in.rdbuf();
			return text.str();
		};
		for (size_t index = 0; index < model.Scripts.size(); index++) {
			CAPTURE(setup.Subjects[index].SourcePath);
			CHECK(read(destination / setup.Subjects[index].SourcePath) == model.Scripts[index].Source);
		}

		// The document as Rojo needs it: a class or a path on a node, never
		// both, and no leave to delete what is not described.
		const std::string projectText = read(setup.ProjectFile);
		const nlohmann::json document = nlohmann::json::parse(projectText);
		CHECK(document["emitLegacyScripts"] == true);
		const auto walk = [](const auto &self, const nlohmann::json &node) -> size_t {
			CHECK(node["$ignoreUnknownInstances"] == true);
			CHECK(node.contains("$className") != node.contains("$path"));
			size_t nodes = 1;
			for (const auto &[key, child] : node.items()) {
				if (key.front() != '$') {
					nodes += self(self, child);
				}
			}
			return nodes;
		};
		CHECK(walk(walk, document["tree"]) == 10);
		const nlohmann::json &tree = document["tree"]["ServerScriptService"];
		CHECK(tree["Rig"]["$className"] == "Model");
		CHECK(tree["Rig"]["Move"]["$path"] == "src/ServerScriptService/Rig/Move.server.luau");
		CHECK(tree["Main"]["$path"] == "src/ServerScriptService/Main");

		// What a project node cannot say inside a script's folder is in the
		// metadata, and only where there is something to say.
		const std::filesystem::path source = destination / "src/ServerScriptService";
		const auto meta = [&](const char *file) { return nlohmann::json::parse(read(source / file)); };
		const nlohmann::json keep{{"ignoreUnknownInstances", true}};
		CHECK(meta("Main/init.meta.json") == keep);
		CHECK(meta("Main/Kit/Leaf.meta.json") == keep);
		CHECK(
			meta("Main/Kit/init.meta.json") ==
			nlohmann::json{{"className", "Model"}, {"ignoreUnknownInstances", true}}
		);
		CHECK(meta("Main/Main/init.meta.json") == nlohmann::json{{"properties", {{"Disabled", true}}}});
		CHECK(meta("Main/Kit/v1.2.meta.json") == nlohmann::json{{"properties", {{"Disabled", true}}}});
		CHECK(meta("Rig/Move.meta.json") == nlohmann::json{{"properties", {{"RunContext", "Client"}}}});
		CHECK_FALSE(std::filesystem::exists(source / "Boot.meta.json"));

		// Our own sync builds the same tree, and a second one adds nothing.
		studio::RojoProject project;
		REQUIRE(studio::ParseRojoProject(projectText, project, error));
		engine::ecs::Store store("generated-rojo");
		engine::scene::InstallServices(store);
		studio::RojoSyncReport first;
		REQUIRE(studio::SyncRojoProject(project, destination, store, first, error));
		CHECK(first.Scripts == model.Scripts.size());
		CHECK(first.Missing.empty());
		const engine::script::SourceCache *cache = store.Resource<engine::script::SourceCache>();
		REQUIRE(cache != nullptr);
		// The instance at a path below the service, by the names on the way.
		const auto find = [](const engine::ecs::Store &world, const std::string &path) {
			engine::ecs::Entity found = world.FindFirstRoot("ServerScriptService");
			std::istringstream names(path);
			for (std::string name; std::getline(names, name, '/');) {
				found = world.FindFirstChild(found, name);
				CAPTURE(path, name);
				REQUIRE(found != engine::ecs::NULL_ENTITY);
			}
			return found;
		};
		for (size_t index = 0; index < model.Scripts.size(); index++) {
			const engine::bake::RobloxScript &script = model.Scripts[index];
			CAPTURE(script.InstancePath);
			const std::string below = script.InstancePath.substr(script.InstancePath.find('/') + 1);
			CHECK(
				store.ClassOf(find(store, below)) ==
				engine::ecs::Classes::Find(engine::core::Name(script.ClassName))
			);
			const std::string *text =
				cache->Find(engine::core::Name(setup.Subjects[index].SourcePath.generic_string()));
			REQUIRE(text != nullptr);
			CHECK(*text == script.Source);
		}
		const auto disabled = [&find](const engine::ecs::Store &world, const char *path) {
			bool value = false;
			(void)world.GetProperty(find(world, path), engine::core::Name("Disabled"), &value, sizeof(value));
			return value;
		};
		CHECK(disabled(store, "Main/Main"));
		CHECK(disabled(store, "Main/Kit/v1.2"));
		CHECK_FALSE(disabled(store, "Boot"));
		CHECK(
			store.ClassOf(find(store, "Main/Kit")) == engine::ecs::Classes::Find(engine::core::Name("Model"))
		);

		studio::RojoSyncReport second;
		REQUIRE(studio::SyncRojoProject(project, destination, store, second, error));
		CHECK(second.Instances == 0);
		CHECK(second.Scripts == model.Scripts.size());

		// Over the imported place the project updates the scripts it finds, and
		// not the part that shares a name with one.
		engine::ecs::Store place("imported-rojo");
		engine::scene::InstallServices(place);
		studio::RobloxImportResult imported;
		REQUIRE(studio::ImportRobloxPlace(place, model, {}, {}, imported, error));
		CHECK(
			std::any_of(
				imported.SkippedProperties.begin(),
				imported.SkippedProperties.end(),
				[](const studio::RobloxPropertySkip &skip) { return skip.PropertyName == "RunContext"; }
			)
		);
		studio::RojoSyncReport over;
		REQUIRE(studio::SyncRojoProject(project, destination, place, over, error));
		CHECK(over.Instances == 0);
		CHECK(over.Scripts == model.Scripts.size());

		// The import left every script disabled. The files say which stay so,
		// and what an author switches off afterwards stays off.
		CHECK_FALSE(disabled(place, "Boot"));
		CHECK(disabled(place, "Main/Main"));
		place.Set(find(place, "Boot"), engine::script::Disabled{});
		REQUIRE(studio::SyncRojoProject(project, destination, place, over, error));
		CHECK(disabled(place, "Boot"));

		studio::RobloxRojoSetupResult again;
		REQUIRE(studio::SetupRobloxRojoProject(model, scratch.Root / "again", "ImportedGame", again, error));
		CHECK(read(again.ProjectFile) == projectText);

		studio::RobloxRojoSetupResult refused;
		CHECK_FALSE(studio::SetupRobloxRojoProject(model, destination, "Changed", refused, error));
		CHECK(error.find("no files were overwritten") != std::string::npos);
	}

	SECTION("a rojo project synced through the roblox translator is linted") {
		const std::filesystem::path root =
			std::filesystem::temp_directory_path() / "atomic-roblox-rojo-translator";
		std::filesystem::remove_all(root);
		std::filesystem::create_directories(root / "src");
		std::ofstream(
			root / "default.project.json"
		) << R"({"name":"Demo","tree":{"$className":"DataModel","ServerScriptService":{"$className":"ServerScriptService","$path":"src"}}})";
		std::ofstream(root / "src" / "Boot.server.luau")
			<< "local fake = game:GetService(\"NoSuchService\")\n";

		engine::ecs::Store store("roblox-rojo-translator");
		studio::RobloxWorldPortResult result;
		std::string error;
		REQUIRE(studio::ImportRobloxRojoProject(store, root / "default.project.json", {}, result, error));
		CHECK(result.Import.Scripts == 1);
		const engine::ecs::Entity service = store.FindFirstRoot("ServerScriptService");
		REQUIRE(service != engine::ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(service, "Boot") != engine::ecs::NULL_ENTITY);
		REQUIRE(result.Analysis.ScriptFindings.size() == 1);
		CHECK(result.Analysis.ScriptFindings[0].Name == "NoSuchService");
		CHECK(result.Analysis.ScriptFindings[0].Line == 1);
		std::filesystem::remove_all(root);
	}
}

namespace {
	// A version 5 CSGMDL mesh: one triangle. Only the ten-byte magic is
	// obfuscated in this version, so the rest is written plainly.
	std::string UnionMeshData(uint8_t red) {
		constexpr std::array<uint8_t, 10> KEY{86, 46, 110, 88, 49, 32, 48, 4, 52, 105};
		std::string out("CSGMDL\x05\0\0\0", 10);
		for (size_t i = 0; i < out.size(); ++i)
			out[i] = static_cast<char>(out[i] ^ KEY[i]);
		const auto u8 = [&](uint8_t v) { out.push_back(static_cast<char>(v)); };
		const auto u16 = [&](uint16_t v) {
			u8(v & 0xFF);
			u8(v >> 8);
		};
		const auto u32 = [&](uint32_t v) {
			u16(v & 0xFFFF);
			u16(v >> 16);
		};
		const auto f32 = [&](float v) {
			uint32_t bits;
			std::memcpy(&bits, &v, 4);
			u32(bits);
		};
		const float corners[3][3] = {{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}};
		u16(3);
		for (const auto &c : corners) {
			f32(c[0]);
			f32(c[1]);
			f32(c[2]);
		}
		u16(3);
		u32(18);
		for (int i = 0; i < 3; ++i) {
			u16(32767);
			u16(32767);
			u16(65534);
		}
		u16(3);
		for (int i = 0; i < 3; ++i) {
			u8(red);
			u8(0);
			u8(0);
			u8(255);
		}
		u16(3);
		u8(6);
		u8(6);
		u8(6);
		u16(3);
		for (int i = 0; i < 3; ++i) {
			f32(0);
			f32(0);
		}
		u16(3);
		u32(18);
		for (int i = 0; i < 9; ++i)
			u16(0);
		u32(3);
		u32(3);
		u8(0);
		u8(1);
		u8(1); // indices 0, 1, 2 as deltas
		u8(2);
		u32(0);
		u32(3); // one level: [0, 3)
		return out;
	}

	// A binary `.rbxm` holding one PartOperationAsset whose MeshData is
	// `meshData`, written uncompressed, as `rbxl download-unions` saves it.
	std::string UnionAssetFile(const std::string &meshData) {
		std::string out("<roblox!\x89\xff\r\n\x1a\n\0\0", 16);
		const auto u32 = [](std::string &to, uint32_t v) {
			for (int i = 0; i < 4; ++i)
				to.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
		};
		const auto text = [&](std::string &to, std::string_view s) {
			u32(to, static_cast<uint32_t>(s.size()));
			to.append(s);
		};
		u32(out, 1); // classes
		u32(out, 1); // instances
		out.append(8, '\0');
		const auto chunk = [&](std::string_view name, const std::string &payload) {
			out.append(name);
			u32(out, 0); // stored uncompressed
			u32(out, static_cast<uint32_t>(payload.size()));
			u32(out, 0);
			out += payload;
		};
		std::string inst;
		u32(inst, 0);
		text(inst, "PartOperationAsset");
		inst.push_back('\0');
		u32(inst, 1);
		inst.append(4, '\0'); // referent 0
		chunk("INST", inst);
		std::string prop;
		u32(prop, 0);
		text(prop, "MeshData");
		prop.push_back('\x01'); // String
		text(prop, meshData);
		chunk("PROP", prop);
		std::string parents;
		parents.push_back('\0');
		u32(parents, 1);
		parents.append(4, '\0');					  // child referent 0
		parents.append(std::string("\0\0\0\x01", 4)); // parent -1, zigzag and big-endian
		chunk("PRNT", parents);
		chunk(std::string_view("END\0", 4), "</roblox>");
		return out;
	}
}

namespace {
	// A version 2.00 Roblox mesh: one triangle over the first three of
	// `vertices` vertices, 40-byte vertices.
	// With a `bone`, the version 4 form skinned wholly to it.
	std::string PartMeshFile(uint32_t vertices = 3, const std::string &bone = {}) {
		std::string out = bone.empty() ? "version 2.00\n" : "version 4.00\n";
		const auto u8 = [&](uint8_t v) { out.push_back(static_cast<char>(v)); };
		const auto u16 = [&](uint16_t v) {
			u8(v & 0xFF);
			u8(v >> 8);
		};
		const auto u32 = [&](uint32_t v) {
			u16(v & 0xFFFF);
			u16(v >> 16);
		};
		const auto f32 = [&](float v) {
			uint32_t bits;
			std::memcpy(&bits, &v, 4);
			u32(bits);
		};
		if (bone.empty()) {
			u16(12);
			u8(40);
			u8(12);
		} else {
			u16(24);
			u16(0);
		}
		u32(vertices);
		u32(1);
		if (!bone.empty()) {
			u16(0);
			u16(1);
			u32(static_cast<uint32_t>(bone.size() + 1));
			u32(0);
		}
		const float corners[3][3] = {{0, 0, 0}, {2, 0, 0}, {0, 4, 0}};
		for (uint32_t v = 0; v < vertices; ++v) {
			const auto &c = corners[std::min<uint32_t>(v, 2)];
			f32(c[0]);
			f32(c[1]);
			f32(c[2]);
			f32(0);
			f32(0);
			f32(1);
			f32(0);
			f32(0);
			u32(0);
			u8(255);
			u8(255);
			u8(255);
			u8(255);
		}
		for (uint32_t v = 0; !bone.empty() && v < vertices; ++v) {
			u32(0);
			u32(255);
		}
		u32(0);
		u32(1);
		u32(2);
		if (!bone.empty()) {
			u32(0);
			u32(0xFFFFFFFF);
			for (int i = 0; i < 13; ++i)
				u32(0);
			out.append(bone.c_str(), bone.size() + 1);
		}
		return out;
	}

	// The shared mesh `name` in the import's ImportedMeshes folder.
	engine::ecs::Entity ImportedMesh(engine::ecs::Store &store, std::string_view name) {
		const engine::ecs::Entity storage = store.FindFirstRoot("ReplicatedStorage");
		if (storage == engine::ecs::NULL_ENTITY) return engine::ecs::NULL_ENTITY;
		const engine::ecs::Entity folder = store.FindFirstChild(storage, "ImportedMeshes");
		return folder == engine::ecs::NULL_ENTITY ? engine::ecs::NULL_ENTITY
												  : store.FindFirstChild(folder, std::string(name));
	}
}

TEST_CASE("a roblox rig keeps its joints, skin and keyframes", "[studio][robloximport][rig]") {
	ScratchConfig config;
	const std::filesystem::path folder = config.Root / "assets";
	std::filesystem::create_directories(folder);
	std::ofstream(folder / "77.mesh", std::ios::binary) << PartMeshFile(3, "Tail");
	using engine::core::CFrame;
	using engine::core::Vector3;

	// Boar { HumanoidRootPart { Hip, Motor6D }, Body, Humanoid, Walk }: the bone
	// the mesh names is in the root part, as a skinned Roblox character has it.
	engine::bake::RobloxInstance boar = PartNode("Model", "Boar");
	engine::bake::RobloxInstance root = PartNode("Part", "HumanoidRootPart");
	engine::bake::RobloxInstance tail = PartNode("Bone", "Tail");
	AddValue(tail, "CFrame", CFrame(Vector3{0, 2, 0}));
	root.Children.push_back(std::move(tail));
	engine::bake::RobloxInstance motor = PartNode("Motor6D", "Body");
	AddValue(motor, "C0", CFrame(Vector3{0, 1, 0}));
	AddValue(motor, "Part0", engine::bake::RobloxReference{1});
	AddValue(motor, "Part1", engine::bake::RobloxReference{4});
	root.Children.push_back(std::move(motor));
	boar.Children.push_back(std::move(root));
	engine::bake::RobloxInstance body = PartNode("MeshPart", "Body");
	AddValue(body, "MeshId", std::string("rbxassetid://77"));
	AddValue(body, "Size", Vector3{4, 8, 2});
	boar.Children.push_back(std::move(body));
	boar.Children.push_back(PartNode("Humanoid", "Humanoid"));
	engine::bake::RobloxInstance walk = PartNode("KeyframeSequence", "Walk");
	for (const double time : {1.0, 0.0}) {
		engine::bake::RobloxInstance key = PartNode("Keyframe", "Keyframe");
		AddValue(key, "Time", time);
		engine::bake::RobloxInstance still = PartNode("Pose", "HumanoidRootPart");
		AddValue(still, "Weight", 0.0);
		engine::bake::RobloxInstance pose = PartNode("Pose", "Tail");
		AddValue(pose, "CFrame", CFrame(Vector3{static_cast<float>(time), 0, 0}));
		AddValue(pose, "EasingStyle", int64_t{1});
		still.Children.push_back(std::move(pose));
		key.Children.push_back(std::move(still));
		walk.Children.push_back(std::move(key));
	}
	boar.Children.push_back(std::move(walk));
	engine::bake::RobloxModel model;
	model.Roots.push_back(std::move(boar));

	engine::ecs::Store store("roblox-rig");
	studio::RobloxImportResult report;
	std::string error;
	studio::RobloxImportOptions options;
	options.RobloxAssets = folder;
	REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error, options));
	CHECK(report.RigJoints == 1);
	CHECK(report.SkinnedParts == 1);
	CHECK(report.Clips == 1);

	const engine::ecs::Entity made = store.FindFirstRoot("Boar");
	const engine::ecs::Entity rig = store.FindFirstChild(made, "HumanoidRootPart");
	const auto *skeleton = store.Get<engine::scene::Skeleton>(rig);
	REQUIRE(skeleton != nullptr);
	CHECK(skeleton->JointCount == 2);
	const auto *bone = store.Get<engine::scene::Bone>(store.FindFirstChild(rig, "Tail"));
	CHECK(bone->Rest.Position.Y == 2.0f);

	const auto *skin = store.Get<engine::scene::Skeleton>(store.FindFirstChild(made, "Body"));
	REQUIRE(skin != nullptr);
	CHECK(skin->JointCount == 0);
	CHECK(skin->PoseScale == 2.0f);
	const auto *mesh = store.Get<engine::scene::EditableMesh>(
		ImportedMesh(store, "Mesh 77 " + std::string(skeleton->Rig.Text()) + " 0")
	);
	REQUIRE(mesh != nullptr);
	REQUIRE(mesh->Joints.size() == 3);
	CHECK(mesh->Joints[0][0] == bone->Joint);
	CHECK(mesh->Weights[0][0] == 1.0f);

	const auto *clip = store.Get<engine::scene::AnimationClip>(store.FindFirstChild(made, "Walk"));
	REQUIRE(clip != nullptr);
	CHECK(clip->Rig == skeleton->Rig);
	engine::core::ByteReader bytes(store.Get<engine::scene::AnimationBuffer>(clip->Buffer)->Data);
	engine::assets::AnimationData data;
	REQUIRE(engine::assets::Animation::Read(bytes, data));
	CHECK(data.Duration == 1.0f);
	REQUIRE(data.Channels.size() == 1);
	CHECK(data.Channels[0].Joint == bone->Joint);
	// A `Constant` pose holds until the key after it.
	REQUIRE(data.Channels[0].Keys.size() == 3);
	CHECK(data.Channels[0].Keys[1].Transform.Position.X == 0.0f);
	CHECK(data.Channels[0].Keys[2].Transform.Position.X == 1.0f);
}

TEST_CASE("roblox mesh parts draw their meshes from a roblox assets folder", "[studio][robloximport][mesh]") {
	ScratchConfig config;
	const std::filesystem::path folder = config.Root / "assets";
	std::filesystem::create_directories(folder);
	std::ofstream(folder / "77.mesh", std::ios::binary) << PartMeshFile();
	std::ofstream(folder / "79.mesh", std::ios::binary) << PartMeshFile(2049);

	engine::bake::RobloxModel model;
	engine::bake::RobloxInstance legacy = PartNode("MeshPart", "Legacy");
	AddValue(legacy, "MeshId", std::string("rbxassetid://77"));
	AddValue(legacy, "CanCollide", true);
	model.Roots.push_back(std::move(legacy));
	// Roblox's spelling since release 645.
	engine::bake::RobloxInstance modern = PartNode("MeshPart", "Modern");
	AddValue(modern, "MeshContent", std::string("rbxassetid://77"));
	AddValue(modern, "CanCollide", false);
	model.Roots.push_back(std::move(modern));
	// Too many vertices for a hull: a loose part keeps its box, an anchored
	// one collides as the mesh.
	engine::bake::RobloxInstance detailed = PartNode("MeshPart", "Detailed");
	AddValue(detailed, "MeshId", std::string("rbxassetid://79"));
	AddValue(detailed, "CanCollide", true);
	AddValue(detailed, "Anchored", false);
	model.Roots.push_back(std::move(detailed));
	engine::bake::RobloxInstance anchored = PartNode("MeshPart", "Anchored");
	AddValue(anchored, "MeshId", std::string("rbxassetid://79"));
	AddValue(anchored, "CanCollide", true);
	AddValue(anchored, "Anchored", true);
	model.Roots.push_back(std::move(anchored));
	engine::bake::RobloxInstance missing = PartNode("MeshPart", "Missing");
	AddValue(missing, "MeshId", std::string("rbxassetid://78"));
	model.Roots.push_back(std::move(missing));

	engine::ecs::Store store("roblox-mesh-parts");
	studio::RobloxImportResult report;
	std::string error;
	studio::RobloxImportOptions options;
	options.RobloxAssets = folder;
	REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error, options));
	CHECK(report.PartMeshes == 4);
	CHECK(report.PartMeshesMissing == 1);
	CHECK(report.BoxCollisions == 1);
	engine::core::Name geometry;
	REQUIRE(store.GetProperty(
		store.FindFirstRoot("Anchored"), engine::core::Name("CollisionGeometry"), &geometry, sizeof(geometry)
	));
	CHECK(geometry == engine::scene::EditableMeshContentName(store, ImportedMesh(store, "Mesh 79")));
	REQUIRE(store.GetProperty(
		store.FindFirstRoot("Detailed"), engine::core::Name("CollisionGeometry"), &geometry, sizeof(geometry)
	));
	CHECK(geometry != engine::scene::EditableMeshContentName(store, ImportedMesh(store, "Mesh 79")));

	// One shared mesh for both parts.
	const engine::ecs::Entity shared = ImportedMesh(store, "Mesh 77");
	REQUIRE(shared != engine::ecs::NULL_ENTITY);
	const auto *held = store.Get<engine::scene::EditableMesh>(shared);
	REQUIRE(held != nullptr);
	CHECK(held->Indices == std::vector<uint32_t>{0, 1, 2});
	const engine::core::Name content = engine::scene::EditableMeshContentName(store, shared);
	for (const char *name : {"Legacy", "Modern"}) {
		CAPTURE(name);
		engine::core::Name meshId;
		REQUIRE(store.GetProperty(
			store.FindFirstRoot(name), engine::core::Name("MeshId"), &meshId, sizeof(meshId)
		));
		CHECK(meshId == content);
	}
	engine::core::Name meshId;
	REQUIRE(store.GetProperty(
		store.FindFirstRoot("Missing"), engine::core::Name("MeshId"), &meshId, sizeof(meshId)
	));
	CHECK(meshId.Text() == "rbxassetid://78");
}

TEST_CASE(
	"roblox unions draw their baked meshes from a roblox assets folder", "[studio][robloximport][union]"
) {
	ScratchConfig config;
	const std::filesystem::path folder = config.Root / "assets";
	std::filesystem::create_directories(folder);
	std::ofstream(folder / "42.rbxm", std::ios::binary) << UnionAssetFile(UnionMeshData(200));
	std::ofstream(folder / "42.physics", std::ios::binary) << "CSGPHS-forty-two";

	engine::bake::RobloxModel model;
	engine::bake::RobloxInstance byId = PartNode("UnionOperation", "ById");
	AddValue(byId, "AssetId", std::string("rbxassetid://42"));
	AddValue(byId, "Anchored", true);
	AddValue(byId, "Color", engine::core::Color3{0.0f, 1.0f, 0.0f});
	model.Roots.push_back(std::move(byId));
	// A union that lost its AssetId, recognised by its collision data.
	engine::bake::RobloxInstance byPhysics = PartNode("UnionOperation", "ByPhysics");
	AddValue(byPhysics, "PhysicalConfigData", std::string("CSGPHS-forty-two"));
	AddValue(byPhysics, "UsePartColor", true);
	AddValue(byPhysics, "Color", engine::core::Color3{0.0f, 1.0f, 0.0f});
	model.Roots.push_back(std::move(byPhysics));
	// Roblox's spelling since release 645.
	engine::bake::RobloxInstance byContent = PartNode("UnionOperation", "ByContent");
	AddValue(byContent, "Content", std::string("https://www.roblox.com//asset/?id=42"));
	model.Roots.push_back(std::move(byContent));
	engine::bake::RobloxInstance unknown = PartNode("UnionOperation", "Unknown");
	AddValue(unknown, "AssetId", std::string("rbxassetid://7"));
	model.Roots.push_back(std::move(unknown));

	engine::ecs::Store store("roblox-unions");
	studio::RobloxImportResult report;
	std::string error;
	studio::RobloxImportOptions options;
	options.RobloxAssets = folder;
	REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error, options));
	CHECK(report.UnionMeshes == 3);
	CHECK(report.UnionTriangles == 3);
	CHECK(report.UnionBoxes == 1);
	CHECK(std::ranges::any_of(report.Notes, [](const std::string &note) {
		return note.find("7.rbxm") != std::string::npos;
	}));

	const engine::ecs::ClassId meshPart = engine::ecs::Classes::Find(engine::core::Name("MeshPart"));
	const engine::ecs::Entity drawn = store.FindFirstRoot("ById");
	REQUIRE(drawn != engine::ecs::NULL_ENTITY);
	CHECK(store.ClassOf(drawn) == meshPart);
	const engine::ecs::Entity editable = ImportedMesh(store, "Union 42");
	REQUIRE(editable != engine::ecs::NULL_ENTITY);
	const auto *held = store.Get<engine::scene::EditableMesh>(editable);
	REQUIRE(held != nullptr);
	CHECK(held->Indices == std::vector<uint32_t>{0, 1, 2});
	// UsePartColor off: the mesh's own colours show, so the part is white.
	CHECK(held->Colours[0].R == Catch::Approx(200 / 255.0f));
	engine::core::Color3 colour;
	REQUIRE(store.GetProperty(drawn, engine::core::Name("Color"), &colour, sizeof(colour)));
	CHECK(colour == engine::core::Color3{1.0f, 1.0f, 1.0f});
	engine::core::Name meshId;
	REQUIRE(store.GetProperty(drawn, engine::core::Name("MeshId"), &meshId, sizeof(meshId)));
	CHECK(meshId == engine::scene::EditableMeshContentName(store, editable));

	// UsePartColor on: white vertices, and the part keeps its colour.
	const engine::ecs::Entity matched = store.FindFirstRoot("ByPhysics");
	REQUIRE(matched != engine::ecs::NULL_ENTITY);
	CHECK(store.ClassOf(matched) == meshPart);
	const auto *tinted = store.Get<engine::scene::EditableMesh>(ImportedMesh(store, "Union 42 white"));
	REQUIRE(tinted != nullptr);
	CHECK(tinted->Colours[0].R == Catch::Approx(1.0f));
	REQUIRE(store.GetProperty(matched, engine::core::Name("Color"), &colour, sizeof(colour)));
	CHECK(colour == engine::core::Color3{0.0f, 1.0f, 0.0f});

	CHECK(store.ClassOf(store.FindFirstRoot("Unknown")) == engine::scene::PartClass());
}

TEST_CASE("roblox surface textures import as shared editable images", "[studio][robloximport][texture]") {
	ScratchConfig config;
	const std::filesystem::path folder = config.Root / "assets";
	std::filesystem::create_directories(folder);
	const std::vector<std::byte> pixels(2 * 2 * 4, std::byte{200});
	std::vector<std::byte> png;
	std::string failure;
	REQUIRE(engine::imagecodec::EncodePng(2, 2, pixels, png, failure));
	std::ofstream(folder / "10.png", std::ios::binary)
		.write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
	std::filesystem::create_directories(folder / "textures");
	std::filesystem::copy_file(folder / "10.png", folder / "12.png");
	std::filesystem::copy_file(folder / "10.png", folder / "textures" / "smoke.png");

	engine::bake::RobloxModel model;
	// A script's image is brought along; its sound and a path out of the folder are not.
	engine::bake::RobloxInstance script = PartNode("Script", "Icons");
	AddValue(
		script,
		"Source",
		std::string(
			"local a, b, c = 'rbxassetid://12', 'rbxassetid://99', 'rbxasset://../textures/smoke.dds'"
		)
	);
	model.Roots.push_back(std::move(script));
	engine::bake::RobloxInstance part = PartNode("MeshPart", "Leaves");
	AddValue(part, "TextureID", std::string("rbxassetid://10"));
	AddValue(part, "Color", engine::core::Color3{0.2f, 0.2f, 0.2f});
	engine::bake::RobloxInstance holed = part;
	holed.Name = "Holed";
	model.Roots.push_back(std::move(holed));
	engine::bake::RobloxInstance surface = PartNode("SurfaceAppearance", "SurfaceAppearance");
	AddValue(surface, "NormalMapContent", std::string("rbxassetid://10"));
	AddValue(surface, "RoughnessMapContent", std::string("rbxassetid://11"));
	AddValue(surface, "AlphaMode", std::string("Transparency"));
	AddValue(surface, "EmissiveStrength", 1.0);
	part.Children.push_back(std::move(surface));
	engine::bake::RobloxInstance sparks = PartNode("ParticleEmitter", "Sparks");
	AddValue(sparks, "TextureContent", std::string("rbxassetid://10"));
	part.Children.push_back(std::move(sparks));
	engine::bake::RobloxInstance smoke = PartNode("ParticleEmitter", "Smoke");
	AddValue(smoke, "Texture", std::string("rbxasset://textures/smoke.dds"));
	part.Children.push_back(std::move(smoke));
	engine::bake::RobloxInstance decal = PartNode("Decal", "Sign");
	AddValue(decal, "Texture", std::string("rbxassetid://10"));
	part.Children.push_back(std::move(decal));
	model.Roots.push_back(std::move(part));

	engine::ecs::Store store("roblox-textures");
	studio::RobloxImportResult report;
	std::string error;
	studio::RobloxImportOptions options;
	options.RobloxAssets = folder;
	REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error, options));
	// One sRGB image for the colour map and the decal, one linear for the normal map.
	CHECK(report.Textures == 4);
	CHECK(report.TextureSlots == 6);
	CHECK(report.TextureSlotsMissing == 1);
	CHECK(report.ScriptImages == 1);

	const engine::ecs::Entity storage = store.FindFirstRoot("ReplicatedStorage");
	REQUIRE(storage != engine::ecs::NULL_ENTITY);
	const engine::ecs::Entity images = store.FindFirstChild(storage, "ImportedTextures");
	REQUIRE(images != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(images, "Image 12") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(images, "Image textures/smoke") != engine::ecs::NULL_ENTITY);
	const engine::ecs::Entity colour = store.FindFirstChild(images, "Image 10");
	const engine::ecs::Entity linear = store.FindFirstChild(images, "Image 10 linear");
	REQUIRE(colour != engine::ecs::NULL_ENTITY);
	REQUIRE(linear != engine::ecs::NULL_ENTITY);

	const engine::ecs::Entity leaves = store.FindFirstRoot("Leaves");
	engine::core::Name name;
	const engine::ecs::Entity material = WornMaterial(store, leaves);
	REQUIRE(store.GetProperty(material, engine::core::Name("ColorMap"), &name, sizeof(name)));
	CHECK(name == engine::scene::EditableImageContentName(store, colour));
	REQUIRE(store.GetProperty(material, engine::core::Name("NormalMap"), &name, sizeof(name)));
	CHECK(name == engine::scene::EditableImageContentName(store, linear));
	// Roblox never multiplies a texture by the part's colour, and shows that
	// colour only through an overlay's holes.
	engine::core::Color3 tint;
	REQUIRE(store.GetProperty(leaves, engine::core::Name("Color"), &tint, sizeof(tint)));
	CHECK(tint == engine::core::Color3{1.0f, 1.0f, 1.0f});
	REQUIRE(
		store.GetProperty(store.FindFirstRoot("Holed"), engine::core::Name("Color"), &tint, sizeof(tint))
	);
	CHECK(tint != engine::core::Color3{1.0f, 1.0f, 1.0f});
	// Without Roblox's emissive mask, a strength of 1 would light the whole surface.
	float emission = -1.0f;
	REQUIRE(store.GetProperty(leaves, engine::core::Name("EmissiveStrength"), &emission, sizeof(emission)));
	CHECK(emission == 0.0f);
	REQUIRE(store.GetProperty(material, engine::core::Name("RoughnessMap"), &name, sizeof(name)));
	CHECK(name.Text() == "rbxassetid://11");
	REQUIRE(store.GetProperty(
		store.FindFirstChild(leaves, "Sign"), engine::core::Name("Texture"), &name, sizeof(name)
	));
	CHECK(name == engine::scene::EditableImageContentName(store, colour));
	REQUIRE(store.GetProperty(
		store.FindFirstChild(leaves, "Sparks"), engine::core::Name("Texture"), &name, sizeof(name)
	));
	CHECK(name == engine::scene::EditableImageContentName(store, colour));
}

TEST_CASE("roblox parts with the same maps share one Material", "[studio][robloximport][material]") {
	engine::bake::RobloxModel model;
	engine::bake::RobloxInstance house = PartNode("Model", "House");
	const auto add = [&](std::string_view className, const char *colour, const char *normal) {
		engine::bake::RobloxInstance part = PartNode(std::string(className), "Wall");
		if (className == "MeshPart") AddValue(part, "TextureID", std::string(colour));
		engine::bake::RobloxInstance surface = PartNode("SurfaceAppearance", "SurfaceAppearance");
		if (className != "MeshPart") AddValue(surface, "ColorMap", std::string(colour));
		AddValue(surface, "NormalMap", std::string(normal));
		part.Children.push_back(std::move(surface));
		house.Children.push_back(std::move(part));
	};
	add("MeshPart", "brick.atex", "brick_n.atex");
	add("MeshPart", "brick.atex", "brick_n.atex");
	// A plain Part has no maps of its own and wears the same Material.
	add("Part", "brick.atex", "brick_n.atex");
	add("MeshPart", "brick.atex", "other_n.atex");
	house.Children.push_back(PartNode("MeshPart", "Plain"));
	model.Roots.push_back(std::move(house));

	engine::ecs::Store store("roblox-materials");
	studio::RobloxImportResult report;
	std::string error;
	REQUIRE(studio::ImportRobloxPlace(store, model, {}, {}, report, error));
	CHECK(report.Materials == 2);
	CHECK(report.MaterialParts == 4);

	const engine::ecs::Entity folder =
		store.FindFirstChild(store.FindFirstRoot("ReplicatedStorage"), "PartMaterials");
	REQUIRE(folder != engine::ecs::NULL_ENTITY);
	std::map<std::string, size_t> wearers;
	const engine::ecs::Entity built = store.FindFirstRoot("House");
	store.EachChild(built, [&](engine::ecs::Entity part) {
		if (store.InstanceNameOf(part).Text() != "Wall") return;
		const engine::ecs::Entity material = WornMaterial(store, part);
		CHECK(store.ParentOf(material) == folder);
		wearers[std::string(store.InstanceNameOf(material).Text())]++;
	});
	// Two sets of maps from parts of one name still get names of their own.
	CHECK(wearers == std::map<std::string, size_t>{{"Wall", 3}, {"Wall 2", 1}});
	engine::ecs::Entity none;
	REQUIRE(store.GetProperty(
		store.FindFirstChild(built, "Plain"), engine::core::Name("MaterialInstance"), &none, sizeof(none)
	));
	CHECK(none == engine::ecs::NULL_ENTITY);
}

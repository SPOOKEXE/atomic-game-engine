#include "ImageComposer.hpp"

#include <engine/gui/Registration.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <studio/Commands.hpp>

TEST_SUITE_ID("studio.imagecomposer.apply")
TEST_DEPENDS("engine.scene.imagegraph")
TEST_DEPENDS("studio.commands")

namespace {
	using namespace engine;
	game::PropertyValue Image(ecs::Store &store, ecs::Entity instance) {
		game::PropertyValue value;
		for (const auto &field : store.PropertiesOf(instance))
			if (field.Name == core::Name("Image")) {
				REQUIRE(game::ReadProperty(store, instance, field, value));
				return value;
			}
		FAIL("Image property was not found");
		return value;
	}
	const ecs::PropertyDescriptor &Inputs(ecs::Store &store, ecs::Entity instance) {
		for (const auto &field : store.PropertiesOf(instance))
			if (field.Name == core::Name("Inputs")) return field;
		throw std::runtime_error("Inputs property was not found");
	}
}

TEST_CASE(
	"named scene input edits validate graph types and preserve undo values", "[studio][imagecomposer]"
) {
	using namespace engine;
	scene::ImageGraphClass();
	ecs::Store store("composer.inputs");
	const auto instance = store.CreateInstance(scene::ImageGraphClass(), "Controller");
	imagegraph::Document graph;
	graph.Nodes = {{"solid", imagegraph::Solid{1, 1}, {}, {}}};
	graph.Outputs = {{"image", "solid"}};
	graph.Parameters = {{"width", 1.}, {"tint", std::array<uint8_t, 4>{1, 2, 3, 255}}};
	graph.Bindings = {{"solid", "width", "width"}, {"solid", "colour", "tint"}};
	game::PropertyValue before, after;
	std::string failure;
	CHECK_FALSE(
		studio::EditImageGraphInstanceInput(
			store, instance, {"width", 2.}, false, false, &graph, before, after, failure
		)
	);
	CHECK_FALSE(
		studio::EditImageGraphInstanceInput(
			store, instance, {"width", true}, false, true, &graph, before, after, failure
		)
	);
	CHECK(store.Get<scene::ImageGraph>(instance)->Inputs.empty());
	REQUIRE(
		studio::EditImageGraphInstanceInput(
			store, instance, {"width", 2.}, false, true, &graph, before, after, failure
		)
	);
	CHECK(store.Get<scene::ImageGraph>(instance)->Inputs.front().Number == 2.);
	REQUIRE(game::WriteAuthoredProperty(store, instance, Inputs(store, instance), before));
	CHECK(store.Get<scene::ImageGraph>(instance)->Inputs.empty());
	REQUIRE(game::WriteAuthoredProperty(store, instance, Inputs(store, instance), after));
	CHECK(store.Get<scene::ImageGraph>(instance)->Inputs.front().Number == 2.);
	REQUIRE(
		studio::EditImageGraphInstanceInput(
			store, instance, {"width", 0.}, true, true, &graph, before, after, failure
		)
	);
	CHECK(store.Get<scene::ImageGraph>(instance)->Inputs.empty());
}

TEST_CASE("live image application writes selected slots as one undoable edit", "[studio][imagecomposer]") {
	SECTION("live image application and its controller undo as one saved edit") {
		using namespace engine;
		parallel::Jobs::Start(1);
		struct StopJobs {
			~StopJobs() {
				parallel::Jobs::Stop();
			}
		} stop;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		world::Universe universe;
		world::WorldSettings settings;
		settings.Name = core::Name("composer.apply");
		const auto world = universe.Create(settings);
		studio::CommandLog log(universe);
		std::array<ecs::Entity, 2> labels;
		universe.Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			labels = {
				store.CreateInstance(ecs::Classes::Find(core::Name("ImageLabel")), "First"),
				store.CreateInstance(ecs::Classes::Find(core::Name("ImageButton")), "Second")
			};
		});
		const auto recording = log.TryBeginRecording("composer.apply", "Apply live image");
		REQUIRE(recording.has_value());
		universe.Enter(world, [&](ecs::Store &store) {
			ecs::Entity controller = ecs::NULL_ENTITY;
			std::vector<studio::ImageComposerWrite> writes;
			std::string failure;
			REQUIRE(
				studio::ApplyImageComposerSelection(
					store,
					labels,
					core::Name("Image"),
					core::Name("published.aimagegraph"),
					core::Name("image"),
					core::Name("saved-controller"),
					true,
					controller,
					writes,
					failure
				)
			);
			REQUIRE(writes.size() == 2);
			CHECK(store.ParentOf(controller) == scene::WorkspaceOf(store));
			CHECK(store.Get<scene::ImageGraph>(controller)->Inputs.empty());
			log.RecordCreate(store, world, controller, "Create ImageGraph");
			for (const auto &write : writes)
				log.RecordProperty(
					world, write.Instance, core::Name("Image"), write.Before, write.After, "Apply live image"
				);
			CHECK(Image(store, labels[0]).Name.Text() == "imagegraph-instance://saved-controller#image");
			CHECK(Image(store, labels[1]).Name == Image(store, labels[0]).Name);
		});
		REQUIRE(log.FinishRecording(*recording, studio::FinishOperation::Commit));
		REQUIRE(log.Undo());
		universe.Enter(world, [&](ecs::Store &store) {
			CHECK_FALSE(Image(store, labels[0]).Name.IsValid());
			CHECK_FALSE(Image(store, labels[1]).Name.IsValid());
			size_t controllers = 0;
			store.Each<scene::ImageGraph>([&](ecs::Entity, const scene::ImageGraph &) { ++controllers; });
			CHECK(controllers == 0);
		});
		REQUIRE(log.Redo());
		universe.Enter(world, [&](ecs::Store &store) {
			CHECK(Image(store, labels[0]).Name.Text() == "imagegraph-instance://saved-controller#image");
			size_t controllers = 0;
			store.Each<scene::ImageGraph>([&](ecs::Entity controller, const scene::ImageGraph &value) {
				++controllers;
				CHECK(value.Graph.Text() == "published.aimagegraph");
				CHECK(scene::ImageGraphContentName(store, controller) == Image(store, labels[0]).Name);
			});
			CHECK(controllers == 1);
		});
	}

	SECTION("live image application refuses unauthorized or unsuitable targets atomically") {
		using namespace engine;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		ecs::Store store("composer.refusal");
		const auto label = store.CreateInstance(ecs::Classes::Find(core::Name("ImageLabel")), "Label");
		const auto part = store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "Part");
		ecs::Entity created = ecs::NULL_ENTITY;
		std::vector<studio::ImageComposerWrite> writes;
		std::string failure;
		const std::array selected{label};
		CHECK_FALSE(
			studio::ApplyImageComposerSelection(
				store,
				selected,
				core::Name("Image"),
				core::Name("published.aimagegraph"),
				core::Name("image"),
				core::Name("identity"),
				false,
				created,
				writes,
				failure
			)
		);
		const std::array mixed{label, part};
		CHECK_FALSE(
			studio::ApplyImageComposerSelection(
				store,
				mixed,
				core::Name("Image"),
				core::Name("published.aimagegraph"),
				core::Name("image"),
				core::Name("identity"),
				true,
				created,
				writes,
				failure
			)
		);
		CHECK_FALSE(Image(store, label).Name.IsValid());
		CHECK(created == ecs::NULL_ENTITY);
		CHECK(writes.empty());
		size_t controllers = 0;
		store.Each<scene::ImageGraph>([&](ecs::Entity, const scene::ImageGraph &) { ++controllers; });
		CHECK(controllers == 0);
	}

	SECTION("a static composer result writes its texture name into every selected slot") {
		using namespace engine;
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		world::Universe universe;
		world::WorldSettings settings;
		settings.Name = core::Name("composer.static");
		const auto world = universe.Create(settings);
		universe.Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			const std::array<ecs::Entity, 2> labels{
				store.CreateInstance(ecs::Classes::Find(core::Name("ImageLabel")), "First"),
				store.CreateInstance(ecs::Classes::Find(core::Name("ImageButton")), "Second")
			};
			std::vector<studio::ImageComposerWrite> writes;
			std::string failure;
			REQUIRE(
				studio::ApplyImageComposerStatic(
					store, labels, core::Name("Image"), core::Name("baked.atex"), true, writes, failure
				)
			);
			REQUIRE(writes.size() == 2);
			for (const auto label : labels)
				CHECK(Image(store, label).Name == core::Name("baked.atex"));
			// A slot the selection lacks writes nothing.
			const auto before = Image(store, labels[0]);
			CHECK_FALSE(
				studio::ApplyImageComposerStatic(
					store, labels, core::Name("NormalMap"), core::Name("other.atex"), true, writes, failure
				)
			);
			CHECK(Image(store, labels[0]).Name == before.Name);
		});
		CHECK(studio::ImageComposerNumericSlot("NormalMap"));
		CHECK_FALSE(studio::ImageComposerNumericSlot("ColorMap"));
	}
}

TEST_CASE("a map applied to a part lands on the Material it wears", "[studio][imagecomposer][material]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	world::Universe universe;
	const auto world = universe.Create({.Name = core::Name("composer.material")});
	studio::CommandLog log(universe);
	const core::Name normal("NormalMap");
	const core::Name baked("baked.atex");
	const auto part = ecs::Classes::Find(core::Name("Part"));
	const auto apply = [&](ecs::Store &store, std::span<const ecs::Entity> selection) {
		studio::ImageComposerTargets targets;
		std::vector<studio::ImageComposerWrite> writes;
		std::string failure;
		REQUIRE(studio::ResolveImageComposerTargets(store, selection, normal, targets, failure));
		REQUIRE(
			studio::ApplyImageComposerStatic(store, targets.Instances, normal, baked, true, writes, failure)
		);
		studio::RecordImageComposerTargets(log, store, world, targets);
		for (const auto &write : writes)
			log.RecordProperty(world, write.Instance, normal, write.Before, write.After, "Apply");
		return targets;
	};
	const auto folder = [](const ecs::Store &store) {
		return store.FindFirstChild(store.FindFirstRoot("ReplicatedStorage"), "PartMaterials");
	};

	SECTION("a part offers the maps and not the same slots of its own") {
		universe.Enter(world, [&](ecs::Store &store) {
			const ecs::Entity wall = store.CreateInstance(part, "Wall");
			const ecs::Entity label =
				store.CreateInstance(ecs::Classes::Find(core::Name("ImageLabel")), "Label");
			const ecs::Entity material = store.CreateInstance(scene::MaterialClass(), "Brick");
			const auto slots = studio::ImageComposerSlots(store, {&wall, 1});
			CHECK(std::ranges::count(slots, "NormalMap") == 1);
			CHECK(std::ranges::count(slots, "ColorMap") == 1);
			const auto mesh = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "Mesh");
			const auto meshSlots = studio::ImageComposerSlots(store, {&mesh, 1});
			CHECK(std::ranges::count(meshSlots, "NormalMap") == 1);
			const std::array both{wall, material};
			CHECK(std::ranges::count(studio::ImageComposerSlots(store, both), "NormalMap") == 1);
			const std::array mixed{wall, label};
			CHECK(studio::ImageComposerSlots(store, mixed).empty());
		});
	}

	SECTION("the parts that share a Material write it once") {
		universe.Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			const ecs::Entity material = store.CreateInstance(scene::MaterialClass(), "Brick");
			const std::array walls{store.CreateInstance(part, "A"), store.CreateInstance(part, "B")};
			for (const ecs::Entity wall : walls)
				REQUIRE(store.SetProperty(wall, core::Name("MaterialInstance"), &material, sizeof(material)));
			const auto targets = apply(store, walls);
			CHECK(targets.Instances == std::vector{material});
			CHECK(targets.Material == ecs::NULL_ENTITY);
			CHECK(store.Get<scene::MaterialRef>(material)->NormalMap == baked);
			CHECK(folder(store) == ecs::NULL_ENTITY);
		});
	}

	SECTION("bare parts get one Material between them, and one undo takes it back") {
		std::array<ecs::Entity, 2> walls;
		universe.Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			walls = {store.CreateInstance(part, "Wall"), store.CreateInstance(part, "Door")};
		});
		const auto recording = log.TryBeginRecording("composer.apply", "Apply");
		REQUIRE(recording.has_value());
		universe.Enter(world, [&](ecs::Store &store) { (void)apply(store, walls); });
		REQUIRE(log.FinishRecording(*recording, studio::FinishOperation::Commit));
		const auto worn = [&](ecs::Store &store) {
			const ecs::Entity material = scene::MaterialOf(store, walls[0]);
			REQUIRE(material != ecs::NULL_ENTITY);
			CHECK(scene::MaterialOf(store, walls[1]) == material);
			CHECK(store.ParentOf(material) == folder(store));
			CHECK(store.Get<scene::MaterialRef>(material)->NormalMap == baked);
			size_t materials = 0;
			store.Each<scene::MaterialRef>([&](ecs::Entity, const scene::MaterialRef &) { ++materials; });
			CHECK(materials == 1);
		};
		universe.Enter(world, worn);
		REQUIRE(log.Undo());
		universe.Enter(world, [&](ecs::Store &store) {
			CHECK(scene::MaterialOf(store, walls[0]) == ecs::NULL_ENTITY);
			CHECK(scene::MaterialOf(store, walls[1]) == ecs::NULL_ENTITY);
			CHECK(folder(store) == ecs::NULL_ENTITY);
		});
		REQUIRE(log.Redo());
		universe.Enter(world, worn);
	}

	SECTION("a locked part refuses and nothing is made") {
		universe.Enter(world, [&](ecs::Store &store) {
			scene::InstallServices(store);
			const std::array walls{store.CreateInstance(part, "Open"), store.CreateInstance(part, "Shut")};
			store.GetMutable<scene::Visual>(walls[1])->Locked = true;
			studio::ImageComposerTargets targets;
			std::string failure;
			CHECK_FALSE(studio::ResolveImageComposerTargets(store, walls, normal, targets, failure));
			CHECK(folder(store) == ecs::NULL_ENTITY);
			CHECK(scene::MaterialOf(store, walls[0]) == ecs::NULL_ENTITY);
		});
	}
}

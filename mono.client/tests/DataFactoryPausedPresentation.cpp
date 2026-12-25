#include "../src/DataFactoryPausedPresentation.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <client/ActiveScenes.hpp>
#include <client/Compositor.hpp>
#include <client/Scene.hpp>

TEST_SUITE_ID("client.data-factory.paused-presentation")

TEST_CASE("first paused world-view collection preserves the checkpoint", "[client][data-factory]") {
	using namespace engine;
	scene::EnsureClassTree();
	ecs::Store store("paused-first-view");
	ecs::Scheduler systems;
	client::InstallPresentation(store, systems, 16);
	const ecs::Entity workspace = scene::InstallServices(store);
	// Plants are collected with the view, and have to leave the world as it was too.
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Wood");
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Pine");
	REQUIRE(store.SetParent(field, workspace));
	REQUIRE(store.SetParent(species, field));
	REQUIRE(scene::AddFoliage(store, field, core::Name("Pine"), {scene::MakeFoliageInstance({})}));
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	core::ByteWriter before;
	REQUIRE(store.Save(before));
	render::WorldViewFrame frame;
	render::CollectWorldView(store, core::Name("paused-first-view"), frame);
	CHECK(frame.Foliage.size() == 1);
	core::ByteWriter after;
	REQUIRE(store.Save(after));
	CHECK(std::ranges::equal(before.Bytes(), after.Bytes()));
}

TEST_CASE(
	"paused data-factory collection publishes one current-tick labeled view", "[client][data-factory]"
) {
	using namespace engine;
	scene::EnsureClassTree();
	render::RegisterPresentationComponents();
	world::Universe worlds;
	const world::WorldId world = worlds.Create({.Name = core::Name("paused-data-factory")});
	uint64_t expectedTick = 0;
	worlds.Enter(world, [&](ecs::Store &store) {
		store.SetResource(render::DrawList{});
		const ecs::Entity workspace = scene::InstallServices(store);
		scene::PartDesc partDesc;
		partDesc.Frame = core::CFrame(core::Vector3{1, 2, 3});
		const ecs::Entity part = scene::MakePart(store, partDesc);
		REQUIRE(store.SetParent(part, workspace));
		const auto label = [&store, part](std::string_view name, std::string_view value) {
			ecs::AttributeValue attribute;
			attribute.Type = ecs::PropertyType::String;
			attribute.String = value;
			REQUIRE(ecs::SetAttribute(store, part, core::Name(name), attribute));
		};
		label("DataFactoryId", "fixture/paused");
		label("DataFactorySemanticId", "fixture/box");
		label("DataFactoryPartId", "fixture/part/paused");
		REQUIRE(scene::SyncRendered(store) == 1);

		const ecs::Entity eye = store.CreateInstance(scene::CameraClass(), "Eye");
		store.Set(eye, scene::Transform{core::CFrame(core::Vector3{4, 5, 6})});
		store.Set(eye, scene::Camera{});
		store.SetResource(scene::ActiveCamera{eye});
		store.AdvanceTick(1.0f / 60.0f);
		render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
		expectedTick = store.Time().Tick;
	});
	core::ByteWriter before;
	REQUIRE(worlds.Save(before));

	client::Compositor rejected;
	worlds.Enter(world, [&](ecs::Store &store) {
		CHECK_FALSE(client::PublishPausedDataFactoryPresentation(store, rejected, world));
	});

	client::Compositor views;
	views.Track(world, core::Name("paused-data-factory"), 1);
	std::optional<client::PausedDataFactoryPresentation> paused;
	worlds.Enter(world, [&](ecs::Store &store) {
		paused = client::PublishPausedDataFactoryPresentation(store, views, world);
		CHECK(store.Time().Tick == expectedTick);
	});
	core::ByteWriter after;
	REQUIRE(worlds.Save(after));
	CHECK(before.Bytes().size() == after.Bytes().size());
	CHECK(std::equal(before.Bytes().begin(), before.Bytes().end(), after.Bytes().begin()));

	REQUIRE(paused);
	CHECK(paused->Tick == expectedTick);
	CHECK(paused->Frame.Position == core::Vector3{4, 5, 6});
	REQUIRE(paused->ObjectLabels.size() == 1);
	CHECK(paused->ObjectLabels.front().StableId == "fixture/paused");
	REQUIRE(paused->SemanticLabels.size() == 1);
	CHECK(paused->SemanticLabels.front().StableId == "fixture/box");
	REQUIRE(paused->PartLabels.size() == 1);
	CHECK(paused->PartLabels.front().StableId == "fixture/part/paused");

	views.Compose(0.0f, world);
	REQUIRE(views.Instances().size() == 1);
	CHECK(views.CameraFrame().Position == core::Vector3{4, 5, 6});
	REQUIRE(views.Views().size() == 1);
	CHECK(views.Views().front().Header.SourceTick == paused->Tick);
	CHECK(views.Views().front().Header.Alpha == 1.0f);
}

TEST_CASE("a frozen collect draws the tick a paused world was stepped to", "[client][data-factory]") {
	using namespace engine;
	scene::EnsureClassTree();
	effects::RegisterEffectClasses();
	render::RegisterPresentationComponents();
	world::Universe worlds;
	const world::WorldId world = worlds.Create({.Name = core::Name("paused-step")});
	ecs::Entity part = ecs::NULL_ENTITY;
	worlds.Enter(world, [&](ecs::Store &store, ecs::Scheduler &systems) {
		client::InstallPresentation(store, systems, 16);
		const ecs::Entity workspace = scene::InstallServices(store);
		part = scene::MakePart(store, {});
		REQUIRE(store.SetParent(part, workspace));
		const ecs::Entity sign = store.CreateInstance(ecs::Classes::Find(core::Name("Decal")), "Sign");
		REQUIRE(store.SetParent(sign, part));
		const ecs::Entity lamp = store.CreateInstance(ecs::Classes::Find(core::Name("PointLight")), "Lamp");
		REQUIRE(store.SetParent(lamp, part));
		REQUIRE(scene::SyncRendered(store) == 1);
		const ecs::Entity eye = store.CreateInstance(scene::CameraClass(), "Eye");
		store.Set(eye, scene::Transform{});
		store.Set(eye, scene::Camera{});
		store.SetResource(scene::ActiveCamera{eye});
		render::CollectInstances(store);

		// The step: the part moves and no presentation phase follows.
		store.Set(part, scene::PreviousTransform{core::CFrame(core::Vector3{1, 2, 3})});
		store.Set(part, scene::Transform{core::CFrame(core::Vector3{7, 8, 9})});
		store.AdvanceTick(1.0f / 60.0f);
		// The last picture before the pause was a quarter into its tick.
		store.SetFrame(1.0f / 240.0f, 0.25f);
		render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	});
	core::ByteWriter before;
	REQUIRE(worlds.Save(before));

	client::ActiveSceneCollector collector;
	const std::array demands{
		client::ActiveSceneDemand{world::Presentation{world, 0.0f, 0.25f}, core::Name("Default PBR")}
	};
	REQUIRE(collector.Collect(worlds, demands, {64.0f, 64.0f}, true) == 1);
	const auto &instances = collector.Scenes()[0].Frame->Instances;
	REQUIRE(instances.size() == 1);
	CHECK(instances[0].Frame.Position == core::Vector3{7, 8, 9});

	// What hangs on the part is at that tick too, and the world is as it was.
	const auto &view = collector.Scenes()[0].View;
	REQUIRE(view.RibbonRuns.size() == 1);
	REQUIRE(view.RibbonVertices.size() == 4);
	core::Vector3 middle;
	for (const effects::RibbonVertex &corner : view.RibbonVertices)
		middle = middle + corner.Position * 0.25f;
	// A decal lies on a face, half a part from its middle.
	CHECK((middle - core::Vector3{7, 8, 9}).Magnitude() < 0.6f);
	REQUIRE(view.Lights.size() == 1);
	CHECK(view.Lights[0].Position == core::Vector3{7, 8, 9});
	core::ByteWriter after;
	REQUIRE(worlds.Save(after));
	CHECK(std::ranges::equal(before.Bytes(), after.Bytes()));
}

// Device-free checks for the shared world-to-renderer presentation boundary.

#include "interface/ViewportFrameScene.hpp"
#include "presentation/PresentationSourceDamage.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceAppearance.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.worldpresentation")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.gui.registration")
TEST_DEPENDS("engine.render.passes")
TEST_DEPENDS("engine.scene.services")

using engine::core::Name;

TEST_CASE(
	"first-person body selection follows player identity across held and native rigs", "[render][eye-body]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	ecs::Store authority{"body-authority"};
	scene::InstallServices(authority);
	const auto player = scene::AddPlayer(authority, "viewer", false, 91);
	const auto model = scene::LoadCharacter(authority, player);
	const auto rig = *authority.Get<scene::Character>(model);
	core::ByteWriter snapshot;
	REQUIRE(authority.Save(snapshot));
	ecs::Store replica{"body-replica"};
	core::ByteReader reader(snapshot.Bytes());
	REQUIRE(replica.Apply(reader, ecs::ApplyMode::Authoritative));
	replica.SetAdoptOnly(true);
	const auto camera = replica.CreatePredictedInstance(scene::CameraClass(), "Eye");
	replica.Set(camera, scene::CameraSubject{.Target = rig.Humanoid, .Automatic = false});
	replica.SetResource(scene::ActiveCamera{camera});
	replica.SetResource(scene::LocalPlayer{player});
	scene::CameraController controller;
	controller.Mode = scene::CameraMode::LockFirstPerson;
	replica.SetResource(controller);
	render::View view;
	render::SelectFirstPersonBody(replica, view);
	CHECK(view.EyeRig == rig.Root.Id);
	REQUIRE(view.EyePlayer == 91);
	REQUIRE(scene::PrepareCameraCharacterHold(replica, player, core::CFrame{}));
	render::ResolveEyeBody(replica, view);
	CHECK(view.EyeRig == rig.Root.Id);
	replica.DestroyInstance(rig.Humanoid);
	REQUIRE(scene::ActivateCameraCharacterHold(replica));
	const auto held = *replica.Resource<scene::CameraCharacterHold>();
	CHECK(replica.GetFullName(held.Root) != replica.GetFullName(rig.Root));
	render::SelectFirstPersonBody(replica, view);
	CHECK(view.EyeRig == rig.Root.Id);
	CHECK(view.EyePlayer == 91);
	render::ResolveEyeBody(authority, view);
	CHECK(view.EyeRig == rig.Root.Id);

	SECTION("retired source root preserves identity") {
		replica.DestroyInstance(rig.Root);
		render::SelectFirstPersonBody(replica, view);
		CHECK(view.EyeRig == held.Root.Id);
		CHECK(view.EyePlayer == 91);
		scene::CameraBodyPose retainedPose;
		retainedPose.SourceRoot = held.SourceRoot;
		replica.SetResource(std::move(retainedPose));
		render::SelectFirstPersonBody(replica, view);
		CHECK(view.EyeRig == held.SourceRoot.Id);
		CHECK(view.EyePlayer == 91);
		render::ResolveEyeBody(authority, view);
		CHECK(view.EyeRig == rig.Root.Id);
	}
	SECTION("duplicate account cannot select an arbitrary rig") {
		const auto second = scene::AddPlayer(authority, "other", false, 91);
		REQUIRE(scene::LoadCharacter(authority, second) != ecs::NULL_ENTITY);
		render::ResolveEyeBody(authority, view);
		CHECK(view.EyeRig == 0);
	}
	SECTION("changed subject clears the player identity") {
		replica.Set(camera, scene::CameraSubject{});
		render::SelectFirstPersonBody(replica, view);
		CHECK(view.EyeRig == 0);
		CHECK_FALSE(view.EyePlayer);
	}
	SECTION("third-person and scriptable cameras show the body") {
		for (const auto mode : {scene::CameraMode::Classic, scene::CameraMode::Scriptable}) {
			replica.ResourceMutable<scene::CameraController>()->Mode = mode;
			render::SelectFirstPersonBody(replica, view);
			CHECK(view.EyeRig == 0);
			CHECK_FALSE(view.EyePlayer);
		}
	}
	SECTION("unavailable player clears a previous resolution") {
		view.EyePlayer = 92;
		render::ResolveEyeBody(authority, view);
		CHECK(view.EyeRig == 0);
	}
}

TEST_CASE("eye body selection invalidates objects without changing the environment", "[render][eye-body]") {
	using namespace engine;
	std::array<scene::DrawInstance, 1> rows{};
	render::View view;
	view.Instances = rows;
	render::ScenePresentationState state;
	state.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Textures;
	state.Lighting.EnvironmentState.Textures.Enabled = true;
	state.Lighting.EnvironmentState.Textures.Front = Name("eye-body.sky");
	const auto before = render::ScenePresentationSignaturesOf(view, state);
	REQUIRE(before.Environment != 0);
	view.EyeRig = 123;
	const auto hidden = render::ScenePresentationSignaturesOf(view, state);
	CHECK(hidden.Objects != before.Objects);
	CHECK(hidden.Environment == before.Environment);
	view.EyeRig = 456;
	CHECK(render::ScenePresentationSignaturesOf(view, state).Objects != hidden.Objects);
	view.EyeRig = 0;
	const std::array<uint32_t, 1> importedHidden{0};
	view.EyeHiddenRows = importedHidden;
	const auto imported = render::ScenePresentationSignaturesOf(view, state);
	CHECK(imported.Objects != before.Objects);
	CHECK(imported.Environment == before.Environment);
}

TEST_CASE("draw list rows revision moves with every row writer", "[render][presentation][cache]") {
	engine::scene::RegisterSceneClasses();
	engine::render::RegisterPresentationComponents();
	engine::ecs::Store store("rows-revision");
	store.SetResource(engine::render::DrawList{});
	const engine::ecs::Entity workspace = engine::scene::InstallServices(store);
	const auto label = [&](engine::ecs::Entity entity, std::string_view name, std::string value) {
		engine::ecs::AttributeValue attribute;
		attribute.Type = engine::ecs::PropertyType::String;
		attribute.String = std::move(value);
		REQUIRE(engine::ecs::SetAttribute(store, entity, Name(name), attribute));
	};
	const engine::ecs::Entity part = engine::scene::MakePart(store, engine::scene::PartDesc{});
	REQUIRE(store.SetParent(part, workspace));
	REQUIRE(engine::scene::SyncRendered(store) == 1);
	const auto *draw = store.Resource<engine::render::DrawList>();
	const auto collect = [&] {
		const uint64_t before = draw->RowsRevision;
		engine::render::CollectInstances(store, engine::render::DrawCollectionTime::CurrentTick);
		store.ClearChanges();
		return draw->RowsRevision != before;
	};

	CHECK(collect());
	CHECK(draw->RowsRevision != 0);
	CHECK_FALSE(collect());

	auto placement = *store.Get<engine::scene::Transform>(part);
	placement.Frame.Position = {1, 2, 3};
	store.Set(part, placement);
	CHECK(collect());
	// Interpolated rows change every presentation until the tick settles.
	store.Set(part, engine::scene::PreviousTransform{placement.Frame});
	CHECK(collect());
	CHECK_FALSE(collect());

	label(part, "DataFactoryId", "object");
	CHECK(collect());
	CHECK_FALSE(collect());
	label(part, "DataFactorySemanticId", "semantic");
	CHECK(collect());
	label(part, "DataFactoryPartId", "part");
	CHECK(collect());
	CHECK_FALSE(collect());

	const engine::ecs::Entity added = engine::scene::MakePart(store, engine::scene::PartDesc{});
	REQUIRE(store.SetParent(added, workspace));
	REQUIRE(engine::scene::SyncRendered(store) == 2);
	CHECK(collect());
	CHECK_FALSE(collect());

	// A replaced list never repeats a revision an earlier list published.
	const uint64_t retired = draw->RowsRevision;
	store.SetResource(engine::render::DrawList{});
	draw = store.Resource<engine::render::DrawList>();
	CHECK(collect());
	CHECK(draw->RowsRevision > retired);
}

TEST_CASE("revised rows sign once and match an unrevised signature", "[render][presentation][damage]") {
	using namespace engine;
	std::array<scene::DrawInstance, 3> rows{};
	render::View unrevised;
	unrevised.Instances = rows;
	render::View revised = unrevised;
	revised.InstanceRevision = render::NextDrawRowsRevision();
	const render::ScenePresentationState state;
	const auto hashed = render::ScenePresentationSignaturesOf(unrevised, state).Objects;
	CHECK(render::ScenePresentationSignaturesOf(revised, state).Objects == hashed);

	// The revision is the caller's promise: an edit under the same revision is
	// not reread, and moving the revision rereads the rows.
	rows[1].Tint.R = 0.5f;
	CHECK(render::ScenePresentationSignaturesOf(revised, state).Objects == hashed);
	revised.InstanceRevision = render::NextDrawRowsRevision();
	const auto edited = render::ScenePresentationSignaturesOf(revised, state).Objects;
	CHECK(edited != hashed);
	CHECK(render::ScenePresentationSignaturesOf(unrevised, state).Objects == edited);
}

TEST_CASE("a row edit invalidates only the camera given that edited row", "[render][presentation][damage]") {
	using namespace engine;
	std::array<scene::DrawInstance, 3> firstRows{};
	std::array<scene::DrawInstance, 3> secondRows{};
	for (size_t index = 0; index < firstRows.size(); index++) {
		firstRows[index].Source = index + 1;
		secondRows[index].Source = index + 1;
	}

	render::View first;
	first.Instances = firstRows;
	render::View second;
	second.Instances = secondRows;
	const render::ScenePresentationState state;
	const uint64_t firstBefore = render::ScenePresentationSignaturesOf(first, state).Objects;
	const uint64_t secondBefore = render::ScenePresentationSignaturesOf(second, state).Objects;
	REQUIRE(firstBefore != 0);
	REQUIRE(secondBefore != 0);

	// Camera views keep independent draw rows. The edit must reach the view
	// whose frame is being signed, while an untouched camera remains reusable.
	firstRows[1].Tint.R = 0.5f;
	CHECK(render::ScenePresentationSignaturesOf(first, state).Objects != firstBefore);
	CHECK(render::ScenePresentationSignaturesOf(second, state).Objects == secondBefore);
}

TEST_CASE("whole-eye images invalidate retained viewport composition", "[render][eye-presentation]") {
	engine::render::View view;
	view.EyeImageKey = Name("viewport-eye");
	view.WorldName = Name("viewer");
	view.World = 3;
	view.Slot = 2;
	const auto pending = engine::render::ScenePresentationSignaturesOf(view, {}).Portals;
	view.EyeImage = 7;
	view.EyeTransparentImages = {11, 13};
	const auto accepted = engine::render::ScenePresentationSignaturesOf(view, {}).Portals;
	REQUIRE(accepted != pending);
	CHECK(engine::render::ScenePresentationSignaturesOf(view, {}).Portals == accepted);
	SECTION("near transparent layer changed") {
		view.EyeTransparentImages[0] = 12;
	}
	SECTION("spatial overlay arrived") {
		view.EyeSpatialOverlayImage = 17;
	}
	SECTION("far transparent layer changed") {
		view.EyeTransparentImages[1] = 14;
	}
	SECTION("transparent layer withdrawn") {
		view.EyeTransparentImages[0] = 0;
	}
	SECTION("transparent layer order changed") {
		std::swap(view.EyeTransparentImages[0], view.EyeTransparentImages[1]);
	}
	SECTION("changed image") {
		view.EyeImage = 8;
	}
	SECTION("withdrawal") {
		view.EyeImage = 0;
	}
	SECTION("different key") {
		view.EyeImageKey = Name("other-eye");
	}
	SECTION("different world") {
		view.World = 4;
	}
	SECTION("different world name") {
		view.WorldName = Name("other-viewer");
	}
	SECTION("different viewport") {
		view.Slot = 4;
	}
	CHECK(engine::render::ScenePresentationSignaturesOf(view, {}).Portals != accepted);
}

TEST_CASE("presentation resources keep their stable saved identity", "[render][presentation]") {
	engine::render::RegisterPresentationComponents();
	engine::render::RegisterPresentationComponents();

	const engine::ecs::ComponentId id = engine::ecs::Components::Find(Name("client.DrawList"));
	REQUIRE(id.IsValid());
	CHECK(id == engine::ecs::Components::Of<engine::render::DrawList>());
}

TEST_CASE("an empty world publishes an empty reusable particle snapshot", "[render][presentation]") {
	engine::effects::RegisterEffectComponents();
	engine::ecs::Store store("empty-presentation");
	engine::render::ParticleFrame frame;
	frame.Pool = 64;
	frame.BlockCount = 2;

	CHECK(engine::render::CollectParticleBatches(store, frame) == 0);
	CHECK(frame.SourceWorld == Name("empty-presentation"));
	CHECK(frame.Revision == 1);
	CHECK(frame.Pool == 0);
	CHECK(frame.BlockCount == 0);

	CHECK(engine::render::CollectParticleBatches(store, frame) == 0);
	CHECK(frame.Revision == 1);

	frame.Clear();
	CHECK_FALSE(frame.SourceWorld.IsValid());
	CHECK(engine::render::CollectParticleBatches(store, frame) == 0);
	CHECK(frame.Revision == 2);
}

TEST_CASE("fully transparent parts never enter the resident draw list", "[render][presentation]") {
	engine::scene::RegisterSceneClasses();
	engine::render::RegisterPresentationComponents();
	engine::ecs::Store store("transparent-presentation");
	store.SetResource(engine::render::DrawList{});
	const engine::ecs::Entity workspace = engine::scene::InstallServices(store);

	const auto part = [&](float authored, float local) {
		const engine::ecs::Entity entity = engine::scene::MakePart(store, engine::scene::PartDesc{});
		REQUIRE(entity != engine::ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(entity, workspace));
		auto visual = *store.Get<engine::scene::Visual>(entity);
		visual.Transparency = authored;
		store.Set(entity, visual);
		store.Set(entity, engine::scene::LocalTransparency{local});
		return entity;
	};

	const engine::ecs::Entity opaque = part(0.0f, 0.0f);
	const engine::ecs::Entity blended = part(0.999f, 0.0f);
	part(1.0f, 0.0f);
	part(2.0f, 0.0f);
	part(0.0f, 1.0f);

	REQUIRE(engine::scene::SyncRendered(store) == 5);
	engine::render::CollectInstances(store);
	auto *drawList = store.ResourceMutable<engine::render::DrawList>();
	REQUIRE(drawList != nullptr);
	REQUIRE(drawList->Instances.size() == 2);
	CHECK(std::count_if(drawList->Instances.begin(), drawList->Instances.end(), [opaque](const auto &row) {
			  return row.Source == opaque.Id;
		  }) == 1);
	CHECK(std::count_if(drawList->Instances.begin(), drawList->Instances.end(), [blended](const auto &row) {
			  return row.Source == blended.Id;
		  }) == 1);

	// A reused draw list may hold last frame's palette. Fresh unrigged rows reset
	// their own offsets, and the no-Skeleton fast path must still clear the pool.
	drawList->Instances[0].SkinFirst = 4;
	drawList->Instances[0].SkinCount = 2;
	drawList->JointFrames.push_back(engine::core::CFrame{});
	store.Set(opaque, engine::scene::LocalTransparency{});
	engine::render::CollectInstances(store);
	CHECK(drawList->Instances[0].SkinFirst == 0);
	CHECK(drawList->Instances[0].SkinCount == 0);
	CHECK(drawList->JointFrames.empty());
}

TEST_CASE("source rows keep ordinary parts before character limbs", "[render][presentation]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("source-row-order");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity ordinary = scene::MakePart(store, scene::PartDesc{});
	const ecs::Entity limb = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(store.SetParent(ordinary, workspace));
	REQUIRE(store.SetParent(limb, workspace));
	store.Set(limb, scene::CharacterLimb{});
	REQUIRE(scene::SyncRendered(store) == 2);

	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	const auto *drawList = store.Resource<render::DrawList>();
	REQUIRE(drawList != nullptr);
	REQUIRE(drawList->Instances.size() == 2);
	CHECK(drawList->Instances[0].Source == ordinary.Id);
	CHECK(drawList->Instances[1].Source == limb.Id);
}

TEST_CASE(
	"world and viewport presentation copy the same declared draw state",
	"[render][presentation][viewportframe]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("presentation-copy-parity");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity viewport = store.CreateInstance(gui::GuiClass("ViewportFrame"), "Preview");
	const ecs::Entity viewportWorld = store.CreateInstance(ecs::Classes::Find(Name("WorldModel")), "World");
	REQUIRE(store.SetParent(viewportWorld, viewport));

	scene::PartDesc desc;
	desc.Frame.Position = {3.0f, -2.0f, 5.0f};
	desc.Size = {2.0f, 4.0f, 6.0f};
	const ecs::Entity worldPart = scene::MakePart(store, desc);
	const ecs::Entity viewportPart = scene::MakePart(store, desc);
	REQUIRE(store.SetParent(worldPart, workspace));
	REQUIRE(store.SetParent(viewportPart, viewportWorld));

	const auto configure = [&](ecs::Entity entity) {
		scene::Visual visual = *store.Get<scene::Visual>(entity);
		visual.Tint = {0.2f, 0.4f, 0.8f};
		visual.Mesh = Name("presentation.parity.mesh");
		visual.Transparency = 0.25f;
		visual.CastShadow = false;
		store.Set(entity, visual);

		scene::SurfaceAppearance appearance;
		appearance.ColourMap = Name("presentation.parity.colour");
		appearance.NormalMap = Name("presentation.parity.normal");
		appearance.Colour = {0.7f, 0.5f, 0.3f};
		appearance.EmissiveTint = {0.1f, 0.2f, 0.3f};
		appearance.EmissiveStrength = 0.4f;
		store.Set(entity, appearance);
		store.Set(entity, scene::Tags{.Mask = 0x15});
		store.Set(entity, scene::LocalTransparency{.Value = 0.0f});

		scene::LODAuto automatic;
		automatic.Meshes[0] = Name("presentation.parity.auto-half");
		automatic.Meshes[1] = Name("presentation.parity.auto-quarter");
		automatic.Levels = 3;
		store.Set(entity, automatic);
		scene::LODCustom custom;
		custom.Meshes[0] = Name("presentation.parity.custom-half");
		custom.Levels = 2;
		store.Set(entity, custom);
		scene::LODSettings lodSettings;
		lodSettings.MinimumDistances[0] = 12.0f;
		store.Set(entity, lodSettings);
		scene::RenderEffects effects;
		effects.Attachments[0].Node = Name("presentation.parity.outline");
		effects.Attachments[0].Enabled = true;
		effects.Count = 1;
		store.Set(entity, effects);
	};
	configure(worldPart);
	configure(viewportPart);

	REQUIRE(scene::SyncRendered(store) == 1);
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	const auto *drawList = store.Resource<render::DrawList>();
	REQUIRE(drawList != nullptr);
	REQUIRE(drawList->Instances.size() == 1);
	std::vector<scene::DrawInstance> viewportInstances;
	render::CollectViewportInstances(store, viewport, viewportInstances);
	REQUIRE(viewportInstances.size() == 1);
	const scene::DrawInstance &world = drawList->Instances.front();
	const scene::DrawInstance &miniature = viewportInstances.front();

	CHECK(world.Source == worldPart.Id);
	CHECK(miniature.Source == viewportPart.Id);
	CHECK(world.Frame.Position.X == miniature.Frame.Position.X);
	CHECK(world.Frame.Position.Y == miniature.Frame.Position.Y);
	CHECK(world.Frame.Position.Z == miniature.Frame.Position.Z);
	CHECK(world.HalfExtent.X == miniature.HalfExtent.X);
	CHECK(world.HalfExtent.Y == miniature.HalfExtent.Y);
	CHECK(world.HalfExtent.Z == miniature.HalfExtent.Z);
	CHECK(world.Tint.R == miniature.Tint.R);
	CHECK(world.Tint.G == miniature.Tint.G);
	CHECK(world.Tint.B == miniature.Tint.B);
	CHECK(world.SurfaceColour.R == miniature.SurfaceColour.R);
	CHECK(world.SurfaceColour.G == miniature.SurfaceColour.G);
	CHECK(world.SurfaceColour.B == miniature.SurfaceColour.B);
	CHECK(world.EmissiveTint.R == miniature.EmissiveTint.R);
	CHECK(world.EmissiveTint.G == miniature.EmissiveTint.G);
	CHECK(world.EmissiveTint.B == miniature.EmissiveTint.B);
	CHECK(world.EmissiveStrength == miniature.EmissiveStrength);
	CHECK(world.Mesh == miniature.Mesh);
	CHECK(world.Texture == miniature.Texture);
	CHECK(world.NormalMap == miniature.NormalMap);
	CHECK(world.TagMask == miniature.TagMask);
	CHECK(world.Transparency == miniature.Transparency);
	CHECK(world.CastShadow == miniature.CastShadow);
	CHECK(world.LodMeshes[0] == miniature.LodMeshes[0]);
	CHECK(world.LodMeshes[1] == miniature.LodMeshes[1]);
	CHECK(world.LodMinimumDistances[0] == miniature.LodMinimumDistances[0]);
	CHECK(world.Effects.Count == miniature.Effects.Count);
	CHECK(world.Effects.Attachments[0].Node == miniature.Effects.Attachments[0].Node);
	CHECK(world.Effects.Attachments[0].Enabled == miniature.Effects.Attachments[0].Enabled);
	CHECK(world.LodMeshes[0] == Name("presentation.parity.custom-half"));
	CHECK(world.LodMeshes[1] == Name("presentation.parity.auto-quarter"));
	CHECK(world.Effects.Attachments[0].Node == Name("presentation.parity.outline"));
}

TEST_CASE("a container's LOD and hide rows reach drawn descendants", "[render][presentation][lod]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("presentation-inherited-lod");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity model = store.CreateInstance(ecs::Classes::Find(Name("Model")), "Grove");
	REQUIRE(store.SetParent(model, workspace));
	const ecs::Entity part = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(store.SetParent(part, model));
	scene::Visual visual = *store.Get<scene::Visual>(part);
	visual.Mesh = Name("presentation.inherited.tree");
	store.Set(part, visual);

	scene::LODAuto policy;
	policy.Meshes[0] = Name("presentation.inherited.model-only");
	policy.Levels = 2;
	store.Set(model, policy);
	store.Set(model, scene::LODHider{120.0f});
	REQUIRE(scene::SyncRendered(store) == 1);

	const auto row = [&]() -> const scene::DrawInstance & {
		render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
		const auto *drawList = store.Resource<render::DrawList>();
		REQUIRE(drawList != nullptr);
		REQUIRE(drawList->Instances.size() == 1);
		return drawList->Instances.front();
	};
	const scene::DrawInstance &inherited = row();
	CHECK(inherited.LodStrategyMode == scene::LodStrategy::Decimated);
	CHECK(inherited.LodLevels == 2);
	CHECK(inherited.LodMeshes[0] == scene::AutoMeshLodArtifactName(visual.Mesh, 1, policy.Ratios[0]));
	CHECK(inherited.LodHideDistance == 120.0f);

	// An edit on the non-drawable holder still reaches the row.
	store.Set(model, scene::LODHider{60.0f});
	CHECK(row().LodHideDistance == 60.0f);

	// Tree edits are answered from the damage pass without a rebuild: one outside
	// every holder touches no row, and a move across a holder re-resolves only
	// the moved rows in place.
	auto *drawList = store.ResourceMutable<render::DrawList>();
	const auto damage = [&] {
		return render::CollectPresentationSourceDamage(store, *drawList, drawList->SourceEntityCount, 0, 0);
	};
	const uint64_t steady = drawList->RowsRevision;
	const ecs::Entity spawned = store.CreateInstance(ecs::Classes::Find(Name("Folder")), "Spawned");
	REQUIRE(store.SetParent(spawned, workspace));
	const render::PresentationSourceDamage outside = damage();
	CHECK_FALSE(outside.Full);
	CHECK_FALSE(outside.Pose);
	CHECK(drawList->RowsRevision == steady);

	REQUIRE(store.SetParent(part, workspace));
	const render::PresentationSourceDamage out = damage();
	CHECK_FALSE(out.Full);
	CHECK(drawList->RowsRevision != steady);
	CHECK(drawList->Instances.front().LodStrategyMode == scene::LodStrategy::None);
	CHECK(drawList->Instances.front().LodHideDistance == 0.0f);

	REQUIRE(store.SetParent(part, spawned));
	REQUIRE(store.SetParent(spawned, model));
	const render::PresentationSourceDamage in = damage();
	CHECK_FALSE(in.Full);
	CHECK(drawList->Instances.front().LodHideDistance == 60.0f);
	CHECK(row().LodHideDistance == 60.0f);
}

TEST_CASE("data-factory object labels sort stable ids by bytes", "[render][presentation]") {
	engine::scene::RegisterSceneClasses();
	engine::render::RegisterPresentationComponents();
	engine::ecs::Store store("object-labels");
	store.SetResource(engine::render::DrawList{});
	const engine::ecs::Entity workspace = engine::scene::InstallServices(store);
	const auto part = [&](std::string id) {
		const auto entity = engine::scene::MakePart(store, engine::scene::PartDesc{});
		REQUIRE(store.SetParent(entity, workspace));
		engine::ecs::AttributeValue value;
		value.Type = engine::ecs::PropertyType::String;
		value.String = id;
		REQUIRE(engine::ecs::SetAttribute(store, entity, Name("DataFactoryId"), value));
		engine::ecs::AttributeValue semantic = value;
		semantic.String = "fixture/box";
		REQUIRE(engine::ecs::SetAttribute(store, entity, Name("DataFactorySemanticId"), semantic));
		engine::ecs::AttributeValue part = value;
		part.String = "fixture/part/" + id;
		REQUIRE(engine::ecs::SetAttribute(store, entity, Name("DataFactoryPartId"), part));
		return entity;
	};
	const auto later = part("zeta");
	const auto earlier = part("alpha");
	REQUIRE(engine::scene::SyncRendered(store) == 2);
	engine::render::CollectInstances(store);
	const auto *draw = store.Resource<engine::render::DrawList>();
	REQUIRE(draw != nullptr);
	REQUIRE(draw->ObjectLabels.size() == 2);
	CHECK(draw->ObjectLabels[0].Label == 1);
	CHECK(draw->ObjectLabels[0].StableId == "alpha");
	CHECK(draw->ObjectLabels[1].Label == 2);
	CHECK(draw->ObjectLabels[1].StableId == "zeta");
	REQUIRE(draw->SemanticLabelsValid);
	REQUIRE(draw->SemanticLabels.size() == 1);
	CHECK(draw->SemanticLabels[0].StableId == "fixture/box");
	REQUIRE(draw->PartLabelsValid);
	REQUIRE(draw->PartLabels.size() == 2);
	CHECK(draw->PartLabels[0].StableId == "fixture/part/alpha");
	CHECK(draw->PartLabels[1].StableId == "fixture/part/zeta");
	for (const auto &instance : draw->Instances) {
		if (instance.Source == earlier.Id) CHECK(instance.ObjectLabel == 1);
		if (instance.Source == later.Id) CHECK(instance.ObjectLabel == 2);
		CHECK(instance.SemanticLabel == 1);
	}

	// Attribute writes do not change the drawable shape. The reusable draw-list
	// path must still refresh labels because an id-only edit changes object-id pixels.
	engine::ecs::AttributeValue changed;
	changed.Type = engine::ecs::PropertyType::String;
	changed.String = "aardvark";
	REQUIRE(engine::ecs::SetAttribute(store, later, Name("DataFactoryId"), changed));
	engine::render::CollectInstances(store);
	REQUIRE(draw->ObjectLabels.size() == 2);
	CHECK(draw->ObjectLabels[0].StableId == "aardvark");
	for (const auto &instance : draw->Instances)
		if (instance.Source == later.Id) CHECK(instance.ObjectLabel == 1);

	// Transform writes and label edits arrive together. Collection must refresh
	// the pose and all three label tables, including a removed authored label.
	auto moved = *store.Get<engine::scene::Transform>(later);
	moved.Frame.Position = {4, 5, 6};
	store.Set(later, moved);
	const auto setStringAttribute =
		[&](engine::ecs::Entity entity, std::string_view name, std::string value) {
			engine::ecs::AttributeValue attribute;
			attribute.Type = engine::ecs::PropertyType::String;
			attribute.String = std::move(value);
			REQUIRE(engine::ecs::SetAttribute(store, entity, Name(name), attribute));
		};
	setStringAttribute(later, "DataFactoryId", "bravo");
	setStringAttribute(later, "DataFactorySemanticId", "fixture/changed-box");
	setStringAttribute(later, "DataFactoryPartId", "fixture/part/changed");
	engine::ecs::AttributeValue remove;
	remove.Type = engine::ecs::PropertyType::Opaque;
	REQUIRE(engine::ecs::SetAttribute(store, earlier, Name("DataFactoryPartId"), remove));
	engine::render::CollectInstances(store, engine::render::DrawCollectionTime::CurrentTick);
	REQUIRE(draw->Instances.size() == 2);
	for (const auto &instance : draw->Instances) {
		if (instance.Source == later.Id) {
			CHECK((instance.Frame.Position == engine::core::Vector3{4, 5, 6}));
			CHECK(instance.ObjectLabel == 2);
			CHECK(instance.SemanticLabel == 2);
			CHECK(instance.PartLabel == 1);
		}
		if (instance.Source == earlier.Id) {
			CHECK(instance.PartLabel == 0);
		}
	}
	REQUIRE(draw->ObjectLabelsValid);
	REQUIRE(draw->ObjectLabels.size() == 2);
	CHECK(draw->ObjectLabels[0].StableId == "alpha");
	CHECK(draw->ObjectLabels[1].StableId == "bravo");
	REQUIRE(draw->SemanticLabelsValid);
	REQUIRE(draw->SemanticLabels.size() == 2);
	REQUIRE(draw->PartLabelsValid);
	REQUIRE(draw->PartLabels.size() == 1);
	CHECK(draw->PartLabels[0].StableId == "fixture/part/changed");
}

TEST_CASE("empty attribute tables clear and restore cached capture labels", "[render][presentation][cache]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("empty-capture-attributes");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	scene::PartDesc paneDesc;
	paneDesc.Size = {16.0f, 9.0f, .4f};
	const ecs::Entity pane = scene::MakePart(store, paneDesc);
	REQUIRE(store.SetParent(pane, workspace));
	paneDesc.Frame.Position.Z = -20.0f;
	const ecs::Entity destination = scene::MakePart(store, paneDesc);
	const ecs::Entity surface = store.CreateInstance(ecs::Classes::Find(Name("SurfaceCamera")), "Mouth");
	REQUIRE(store.SetParent(surface, pane));
	scene::SurfaceCamera camera;
	camera.Face = scene::NormalId::Front;
	camera.Surface = 0;
	store.Set(surface, camera);
	store.Set(surface, scene::Portal{destination});
	scene::PartDesc bodyDesc;
	bodyDesc.Frame.Position.Z = -.2f;
	bodyDesc.Simulated = true;
	const ecs::Entity body = scene::MakePart(store, bodyDesc);
	REQUIRE(store.SetParent(body, workspace));
	constexpr std::array names{"DataFactoryId", "DataFactorySemanticId", "DataFactoryPartId"};
	const auto authorLabels = [&] {
		for (const char *name : names) {
			ecs::AttributeValue value;
			value.Type = ecs::PropertyType::String;
			value.String = std::string("fixture/") + name;
			REQUIRE(ecs::SetAttribute(store, body, Name(name), value));
		}
	};
	const auto checkLabels = [&](bool present) {
		const auto *draw = store.Resource<render::DrawList>();
		REQUIRE(draw != nullptr);
		CHECK(draw->ObjectLabelsValid);
		CHECK(draw->SemanticLabelsValid);
		CHECK(draw->PartLabelsValid);
		CHECK(draw->ObjectLabels.size() == (present ? 1 : 0));
		CHECK(draw->SemanticLabels.size() == (present ? 1 : 0));
		CHECK(draw->PartLabels.size() == (present ? 1 : 0));
		size_t bodyRows = 0;
		for (const auto &row : draw->Instances) {
			const uint32_t label = present && row.Source == body.Id ? 1 : 0;
			CHECK(row.ObjectLabel == label);
			CHECK(row.SemanticLabel == label);
			CHECK(row.PartLabel == label);
			bodyRows += row.Source == body.Id;
		}
		// The near row and its portal copy must carry the same authored labels.
		CHECK(bodyRows == 2);
	};
	authorLabels();
	REQUIRE(scene::SyncRendered(store) == 2);
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	checkLabels(true);
	store.ClearChanges();
	SECTION("removing the resource during a pose update clears both halves") {
		store.RemoveResource<ecs::AttributeTable>();
		auto placement = *store.Get<scene::Transform>(body);
		placement.Frame.Position.X = .2f;
		store.Set(body, placement);
	}
	SECTION("replacing the resource with an empty table clears reused rows") {
		store.SetResource(ecs::AttributeTable{});
	}
	SECTION("removing the last attributes leaves an empty table") {
		for (const char *name : names)
			REQUIRE(ecs::SetAttribute(store, body, Name(name), ecs::AttributeValue{}));
		const auto *attributes = store.Resource<ecs::AttributeTable>();
		REQUIRE(attributes != nullptr);
		REQUIRE(attributes->Entities.empty());
	}
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	checkLabels(false);
	store.ClearChanges();
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	checkLabels(false);
	authorLabels();
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	checkLabels(true);
}

TEST_CASE("ambiguous data-factory ids refuse an object label table", "[render][presentation]") {
	engine::scene::RegisterSceneClasses();
	engine::render::RegisterPresentationComponents();
	engine::ecs::Store store("duplicate-object-labels");
	store.SetResource(engine::render::DrawList{});
	const engine::ecs::Entity workspace = engine::scene::InstallServices(store);
	for (size_t index = 0; index < 2; ++index) {
		const auto entity = engine::scene::MakePart(store, engine::scene::PartDesc{});
		REQUIRE(store.SetParent(entity, workspace));
		engine::ecs::AttributeValue value;
		value.Type = engine::ecs::PropertyType::String;
		value.String = "same";
		REQUIRE(engine::ecs::SetAttribute(store, entity, Name("DataFactoryId"), value));
	}
	REQUIRE(engine::scene::SyncRendered(store) == 2);
	engine::render::CollectInstances(store);
	const auto *draw = store.Resource<engine::render::DrawList>();
	REQUIRE(draw != nullptr);
	CHECK_FALSE(draw->ObjectLabelsValid);
	CHECK(draw->ObjectLabels.empty());
	for (const auto &instance : draw->Instances)
		CHECK(instance.ObjectLabel == 0);
}

TEST_CASE(
	"shared semantic label tables bound unique classes rather than instances", "[render][presentation]"
) {
	engine::scene::RegisterSceneClasses();
	engine::render::RegisterPresentationComponents();
	engine::ecs::Store store("shared-semantic-labels");
	store.SetResource(engine::render::DrawList{});
	const engine::ecs::Entity workspace = engine::scene::InstallServices(store);
	for (size_t index = 0; index < engine::render::MAX_DATA_CAPTURE_OBJECT_LABELS + 1; ++index) {
		const auto entity = engine::scene::MakePart(store, engine::scene::PartDesc{});
		REQUIRE(store.SetParent(entity, workspace));
		engine::ecs::AttributeValue value;
		value.Type = engine::ecs::PropertyType::String;
		value.String = "fixture/shared-box";
		REQUIRE(engine::ecs::SetAttribute(store, entity, Name("DataFactorySemanticId"), value));
	}
	REQUIRE(engine::scene::SyncRendered(store) == engine::render::MAX_DATA_CAPTURE_OBJECT_LABELS + 1);
	engine::render::CollectInstances(store);
	const auto *draw = store.Resource<engine::render::DrawList>();
	REQUIRE(draw != nullptr);
	CHECK(draw->SemanticLabelsValid);
	REQUIRE(draw->SemanticLabels.size() == 1);
	CHECK(draw->SemanticLabels[0].StableId == "fixture/shared-box");
}

TEST_CASE("irrelevant transform writes do not hide visible source changes", "[render][presentation][cache]") {
	engine::scene::RegisterSceneClasses();
	engine::render::RegisterPresentationComponents();
	engine::ecs::Store store("cached-presentation");
	store.SetResource(engine::render::DrawList{});
	const engine::ecs::Entity workspace = engine::scene::InstallServices(store);
	const engine::ecs::Entity visible = engine::scene::MakePart(store, engine::scene::PartDesc{});
	REQUIRE(store.SetParent(visible, workspace));
	REQUIRE(engine::scene::SyncRendered(store) == 1);

	engine::render::CollectInstances(store);
	auto *drawList = store.ResourceMutable<engine::render::DrawList>();
	REQUIRE(drawList != nullptr);
	store.ClearChanges();

	// A transform outside Workspace has no Rendered tag. Its motion must leave
	// the visible result alone without masking the next visible write.
	const engine::ecs::Entity hidden = engine::scene::MakePart(store, engine::scene::PartDesc{});
	REQUIRE(hidden != engine::ecs::NULL_ENTITY);
	auto placement = *store.Get<engine::scene::Transform>(hidden);
	placement.Frame.Position.X = 4.0f;
	store.Set(hidden, placement);
	engine::render::CollectInstances(store);
	REQUIRE(drawList->Instances.size() == 1);
	CHECK(drawList->Instances.front().Source == visible.Id);

	auto visual = *store.Get<engine::scene::Visual>(visible);
	visual.Tint.R = 0.25f;
	store.Set(visible, visual);
	engine::render::CollectInstances(store);
	REQUIRE(drawList->Instances.size() == 1);
	CHECK(drawList->Instances.front().Tint.R == 0.25f);
}

TEST_CASE("presentation retains visible changes across unpresented ticks", "[render][presentation][cache]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("unpresented-source-changes");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity visible = scene::MakePart(store, scene::PartDesc{});
	const ecs::Entity hidden = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(store.SetParent(visible, workspace));
	REQUIRE(scene::SyncRendered(store) == 1);
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	store.ClearChanges();

	SECTION("a later hidden pose write does not mask the earlier visible pose") {
		auto placement = *store.Get<scene::Transform>(visible);
		placement.Frame.Position.X = 10.0f;
		store.Set(visible, placement);
		// A simulation tick can clear row bits without presenting this world.
		// Both entities already exist, so membership stays unchanged.
		store.ClearChanges();
		placement = *store.Get<scene::Transform>(hidden);
		placement.Frame.Position.X = 2.0f;
		store.Set(hidden, placement);
		render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
		const auto *draw = store.Resource<render::DrawList>();
		REQUIRE(draw->Instances.size() == 1);
		CHECK(draw->Instances[0].Source == visible.Id);
		CHECK(draw->Instances[0].Frame.Position.X == 10.0f);
	}
	SECTION("a later hidden tint write does not mask the earlier visible tint") {
		auto visual = *store.Get<scene::Visual>(visible);
		visual.Tint.R = .25f;
		store.Set(visible, visual);
		store.ClearChanges();
		visual = *store.Get<scene::Visual>(hidden);
		visual.Tint.R = .75f;
		store.Set(hidden, visual);
		render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
		const auto *draw = store.Resource<render::DrawList>();
		REQUIRE(draw->Instances.size() == 1);
		CHECK(draw->Instances[0].Source == visible.Id);
		CHECK(draw->Instances[0].Tint.R == .25f);
	}
	SECTION("multiple retained hidden writes preserve the source fast path") {
		auto placement = *store.Get<scene::Transform>(hidden);
		placement.Frame.Position.X = 2.0f;
		store.Set(hidden, placement);
		placement.Frame.Position.X = 3.0f;
		store.Set(hidden, placement);
		auto *draw = store.ResourceMutable<render::DrawList>();
		const auto damage = render::CollectPresentationSourceDamage(store, *draw, 1, 0, 0);
		CHECK_FALSE(damage.Pose);
		CHECK_FALSE(damage.Full);
		store.ClearChanges();
		placement.Frame.Position.X = 4.0f;
		store.Set(hidden, placement);
		const auto afterClear = render::CollectPresentationSourceDamage(store, *draw, 1, 0, 0);
		CHECK_FALSE(afterClear.Pose);
		CHECK_FALSE(afterClear.Full);
	}
}

TEST_CASE("cached presentation discards obsolete portal cuts", "[render][presentation][cache][portal]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("cached-portal-cuts");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	scene::PartDesc paneDesc;
	paneDesc.Size = {16.0f, 9.0f, .4f};
	const ecs::Entity pane = scene::MakePart(store, paneDesc);
	REQUIRE(store.SetParent(pane, workspace));
	paneDesc.Frame.Position.Z = -20.0f;
	const ecs::Entity destination = scene::MakePart(store, paneDesc);
	const ecs::Entity surface = store.CreateInstance(ecs::Classes::Find(Name("SurfaceCamera")), "Mouth");
	REQUIRE(store.SetParent(surface, pane));
	scene::SurfaceCamera camera;
	camera.Face = scene::NormalId::Front;
	camera.Surface = 0;
	store.Set(surface, camera);
	scene::Portal portal{destination};
	portal.DestinationWorld = Name("other-room");
	store.Set(surface, portal);
	scene::PartDesc bodyDesc;
	bodyDesc.Frame.Position.Z = -.2f;
	bodyDesc.Simulated = true;
	const ecs::Entity body = scene::MakePart(store, bodyDesc);
	REQUIRE(store.SetParent(body, workspace));
	REQUIRE(scene::SyncRendered(store) == 2);
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	const auto bodyRow = [&]() -> const scene::DrawInstance & {
		const auto *draw = store.Resource<render::DrawList>();
		for (const auto &row : draw->Instances) {
			if (row.Source == body.Id) return row;
		}
		FAIL("the presented body is missing");
		return draw->Instances.front();
	};
	REQUIRE(bodyRow().SeamMask == 1);
	REQUIRE(bodyRow().SeamNormal.Magnitude() > .9f);
	store.ClearChanges();
	const uint64_t cutRevision = store.Resource<render::DrawList>()->RowsRevision;
	SECTION("the body leaves the aperture through a pose-only update") {
		auto placement = *store.Get<scene::Transform>(body);
		placement.Frame.Position.X = 30.0f;
		store.Set(body, placement);
	}
	SECTION("the portal stops participating while geometry is unchanged") {
		portal.Enabled = false;
		store.Set(surface, portal);
	}
	SECTION("the aperture moves away while the body stays still") {
		auto placement = *store.Get<scene::Transform>(pane);
		placement.Frame.Position.X = 30.0f;
		store.Set(pane, placement);
	}
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	// Every route that removes the cut, including the seam writer alone, moves the revision.
	CHECK(store.Resource<render::DrawList>()->RowsRevision != cutRevision);
	CHECK(bodyRow().SeamMask == 0);
	CHECK(bodyRow().SeamNormal.Magnitude() == 0.0f);
	CHECK(bodyRow().SeamOffset == 0.0f);
	CHECK(bodyRow().SeamFirst.Magnitude() == 0.0f);
	CHECK(bodyRow().SeamSecond.Magnitude() == 0.0f);
	CHECK(bodyRow().SeamCentre.Magnitude() == 0.0f);

	// Reusing a restored source must derive the original cut again.
	auto placement = *store.Get<scene::Transform>(body);
	placement.Frame = bodyDesc.Frame;
	store.Set(body, placement);
	placement = *store.Get<scene::Transform>(pane);
	placement.Frame = {};
	store.Set(pane, placement);
	portal.Enabled = true;
	store.Set(surface, portal);
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	CHECK(bodyRow().SeamMask == 1);
	CHECK(bodyRow().SeamNormal.Magnitude() > .9f);
	store.ClearChanges();
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	CHECK(bodyRow().SeamMask == 1);
	CHECK(bodyRow().SeamNormal.Magnitude() > .9f);
}

TEST_CASE("pose-only presentation preserves static draw metadata", "[render][presentation][cache]") {
	engine::scene::RegisterSceneClasses();
	engine::render::RegisterPresentationComponents();
	engine::ecs::Store store("pose-presentation");
	store.SetResource(engine::render::DrawList{});
	const engine::ecs::Entity workspace = engine::scene::InstallServices(store);
	const engine::ecs::Entity part = engine::scene::MakePart(store, engine::scene::PartDesc{});
	REQUIRE(store.SetParent(part, workspace));
	auto visual = *store.Get<engine::scene::Visual>(part);
	visual.Tint = engine::core::Color3{0.25f, 0.5f, 0.75f};
	store.Set(part, visual);
	REQUIRE(engine::scene::SyncRendered(store) == 1);
	engine::render::CollectInstances(store);
	auto *drawList = store.ResourceMutable<engine::render::DrawList>();
	REQUIRE(drawList != nullptr);
	REQUIRE(drawList->Instances.size() == 1);
	const engine::core::Color3 tint = drawList->Instances[0].Tint;

	auto previous = *store.Get<engine::scene::PreviousTransform>(part);
	auto current = *store.Get<engine::scene::Transform>(part);
	previous.Frame.Position.X = 2.0f;
	current.Frame.Position.X = 6.0f;
	store.Set(part, previous);
	store.Set(part, current);
	store.SetFrame(1.0f / 240.0f, 0.5f);
	engine::render::CollectInstances(store);

	REQUIRE(drawList->Instances.size() == 1);
	CHECK(drawList->Instances[0].Frame.Position.X == 4.0f);
	CHECK(drawList->Instances[0].Tint == tint);
	CHECK(drawList->HasInterpolation);

	previous.Frame = current.Frame;
	store.Set(part, previous);
	engine::render::CollectInstances(store);
	CHECK(drawList->Instances[0].Frame.Position.X == 6.0f);
	CHECK(drawList->Instances[0].Tint == tint);
	CHECK_FALSE(drawList->HasInterpolation);
}

TEST_CASE(
	"pose updates retain source identity after cached row order changes", "[render][presentation][cache]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("draw-source-order");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity first = scene::MakePart(store, scene::PartDesc{});
	const ecs::Entity second = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(store.SetParent(first, workspace));
	REQUIRE(store.SetParent(second, workspace));
	auto firstFrame = *store.Get<scene::Transform>(first);
	auto secondFrame = *store.Get<scene::Transform>(second);
	firstFrame.Frame.Position.X = 1.0f;
	secondFrame.Frame.Position.X = 9.0f;
	store.Set(first, firstFrame);
	store.Set(second, secondFrame);
	REQUIRE(scene::SyncRendered(store) == 2);
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	const auto *draw = store.Resource<render::DrawList>();
	REQUIRE(draw != nullptr);
	REQUIRE(draw->Instances.size() == 2);

	// A cached source order can drift from the current query order. A pose-only
	// update must detect that mismatch before writing frames onto other parts.
	auto *mutableDraw = store.ResourceMutable<render::DrawList>();
	std::swap(mutableDraw->Instances[0], mutableDraw->Instances[1]);
	firstFrame.Frame.Position.X = 2.0f;
	store.Set(first, firstFrame);
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	REQUIRE(draw->Instances.size() == 2);
	for (const auto &row : draw->Instances) {
		if (row.Source == first.Id) CHECK(row.Frame.Position.X == 2.0f);
		if (row.Source == second.Id) CHECK(row.Frame.Position.X == 9.0f);
	}
}

TEST_CASE("optional LOD and effect rows reach the cached draw list", "[render][presentation][lod]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("optional-render-state");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity part = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(store.SetParent(part, workspace));

	scene::LODAuto automatic;
	automatic.Meshes[0] = Name("lod.auto-half");
	automatic.Meshes[1] = Name("lod.auto-quarter");
	automatic.Ratios[0] = 0.4f;
	automatic.Levels = 3;
	store.Set(part, automatic);
	scene::LODCustom custom;
	custom.Meshes[0] = Name("lod.custom-half");
	custom.Levels = 3;
	store.Set(part, custom);
	scene::LODSettings settings;
	settings.MinimumDistances[0] = 17.0f;
	settings.MinimumDistances[1] = 43.0f;
	settings.MinimumDistances[2] = 91.0f;
	store.Set(part, settings);
	scene::RenderEffects effects;
	effects.Attachments[0].Node = Name("outline");
	effects.Attachments[0].Enabled = true;
	effects.Count = 1;
	store.Set(part, effects);

	REQUIRE(scene::SyncRendered(store) == 1);
	render::CollectInstances(store);
	auto *drawList = store.ResourceMutable<render::DrawList>();
	REQUIRE(drawList != nullptr);
	REQUIRE(drawList->Instances.size() == 1);
	CHECK(drawList->Instances[0].LodMeshes[0] == Name("lod.custom-half"));
	CHECK(drawList->Instances[0].LodMeshes[1] == Name("lod.auto-quarter"));
	CHECK(drawList->Instances[0].LodRatios[0] == 0.4f);
	CHECK(drawList->Instances[0].LodMinimumDistances[0] == 17.0f);
	CHECK(drawList->Instances[0].LodMinimumDistances[1] == 43.0f);
	CHECK(drawList->Instances[0].LodMinimumDistances[2] == 91.0f);
	CHECK(drawList->Instances[0].Effects.Attachments[0].Node == Name("outline"));

	custom.Meshes[0] = Name("lod.changed");
	custom.Meshes[1] = Name("lod.custom-quarter");
	effects.Attachments[0].Node = Name("posterise");
	store.Set(part, custom);
	store.Set(part, effects);
	render::CollectInstances(store);
	CHECK(drawList->Instances[0].LodMeshes[0] == Name("lod.changed"));
	CHECK(drawList->Instances[0].Effects.Attachments[0].Node == Name("posterise"));
}

TEST_CASE("a draw list flattens each rig palette beside its instance", "[render][presentation][skinning]") {
	engine::scene::RegisterSceneClasses();
	engine::render::RegisterPresentationComponents();
	engine::ecs::Store store("skinned-presentation");
	store.SetResource(engine::render::DrawList{});
	const engine::ecs::Entity workspace = engine::scene::InstallServices(store);
	const engine::ecs::Entity rig = engine::scene::MakePart(store, engine::scene::PartDesc{});
	REQUIRE(store.SetParent(rig, workspace));
	store.Set(rig, engine::scene::Skeleton{Name("presentation.Rig"), 2, {}});

	for (uint16_t joint = 0; joint < 2; joint++) {
		const engine::ecs::Entity bone =
			store.CreateInstance(engine::scene::BoneClass(), joint == 0 ? "Root" : "Child");
		REQUIRE(store.SetParent(bone, rig));
		engine::scene::Bone pose;
		pose.Joint = joint;
		pose.ParentJoint = engine::scene::NO_JOINT;
		pose.WorldFrame = engine::core::CFrame(engine::core::Vector3(static_cast<float>(joint + 1), 0, 0));
		store.Set(bone, pose);
	}

	REQUIRE(engine::scene::SyncRendered(store) == 1);
	engine::render::CollectInstances(store);
	const auto *drawList = store.Resource<engine::render::DrawList>();
	REQUIRE(drawList != nullptr);
	REQUIRE(drawList->Instances.size() == 1);
	CHECK(drawList->Instances[0].SkinFirst == 0);
	CHECK(drawList->Instances[0].SkinCount == 2);
	REQUIRE(drawList->JointFrames.size() == 2);
	CHECK(drawList->JointFrames[0].Position.X == 1.0f);
	CHECK(drawList->JointFrames[1].Position.X == 2.0f);
}

TEST_CASE("copied skin palettes are rebased and malformed runs are disabled", "[render][skinning]") {
	std::array<engine::scene::DrawInstance, 2> instances{};
	instances[0].SkinFirst = 1;
	instances[0].SkinCount = 2;
	instances[1].SkinFirst = 3;
	instances[1].SkinCount = 2;
	const std::array source{
		engine::core::CFrame(engine::core::Vector3{1, 0, 0}),
		engine::core::CFrame(engine::core::Vector3{2, 0, 0}),
		engine::core::CFrame(engine::core::Vector3{3, 0, 0}),
	};
	std::vector<engine::core::CFrame> destination{engine::core::CFrame(engine::core::Vector3{9, 0, 0})};

	engine::render::RebaseSkinPalettes(instances, source, destination);

	CHECK(instances[0].SkinFirst == 1);
	CHECK(instances[0].SkinCount == 2);
	CHECK(instances[1].SkinFirst == 0);
	CHECK(instances[1].SkinCount == 0);
	REQUIRE(destination.size() == 3);
	CHECK(destination[1].Position.X == 2.0f);
	CHECK(destination[2].Position.X == 3.0f);
}

TEST_CASE("world pipeline selection is qualified and replaced in one engine cache", "[render][pipeline]") {
	engine::graph::PipelineSet first;
	REQUIRE(first.Set(Name("main"), engine::graph::DefaultPbrDocument()));
	REQUIRE(first.Set(Name("reflection"), engine::graph::DefaultPbrDocument()));

	engine::render::Renderer renderer;
	CHECK(
		engine::render::InstallWorldPipeline(first, renderer, 17, Name("reflection")) == Name("reflection#17")
	);
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("reflection#17")});

	engine::graph::PipelineSet replacement;
	REQUIRE(replacement.Set(Name("cinematic"), engine::graph::DefaultPbrDocument()));
	CHECK(
		engine::render::InstallWorldPipeline(replacement, renderer, 17, Name("cinematic")) ==
		Name("cinematic#17")
	);
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("cinematic#17")});
}

TEST_CASE("scene presentation signature excludes viewport geometry", "[render][presentation][damage]") {
	engine::scene::DrawInstance instance;
	instance.Source = 7;
	const std::array instances{instance};

	engine::render::View view;
	view.Instances = instances;
	view.World = 9;
	view.WorldName = Name("signature-world");
	const engine::render::ScenePresentationState state;
	const uint64_t scene = engine::render::ScenePresentationSignature(view, state);

	CHECK(scene == engine::render::ScenePresentationSignature(view, state));
	CHECK(
		engine::render::ViewportPresentationSignature(800, 600) !=
		engine::render::ViewportPresentationSignature(801, 600)
	);
	CHECK(scene == engine::render::ScenePresentationSignature(view, state));
}

TEST_CASE("camera and renderer state invalidate scene pixels", "[render][presentation][damage]") {
	engine::scene::DrawInstance instance;
	const std::array instances{instance};
	engine::render::View view;
	view.Instances = instances;
	engine::render::ScenePresentationState state;
	const uint64_t original = engine::render::ScenePresentationSignature(view, state);

	view.CameraFrame.Position.X = 1.0f;
	CHECK(engine::render::ScenePresentationSignature(view, state) != original);

	view.CameraFrame.Position.X = 0.0f;
	state.Untextured = true;
	CHECK(engine::render::ScenePresentationSignature(view, state) != original);

	state.Untextured = false;
	state.Wireframe = true;
	CHECK(engine::render::ScenePresentationSignature(view, state) != original);
}

TEST_CASE(
	"semantic override lighting ignores padding in the presentation signature", "[render][presentation]"
) {
	using namespace engine;
	using LightingStorage = std::array<std::byte, sizeof(scene::WorldLighting)>;
	alignas(scene::WorldLighting) LightingStorage firstBytes, secondBytes;
	firstBytes.fill(std::byte{0x1a});
	secondBytes.fill(std::byte{0xe5});
	auto *first = std::construct_at(reinterpret_cast<scene::WorldLighting *>(firstBytes.data()));
	auto *second = std::construct_at(reinterpret_cast<scene::WorldLighting *>(secondBytes.data()));
	static_assert(
		offsetof(scene::VolumeState, Enabled) + sizeof(scene::VolumeState::Enabled) <
		sizeof(scene::VolumeState)
	);
	// This slot is outside VolumeCount and its final byte is padding, so it cannot change rendered lighting.
	auto *const padding =
		reinterpret_cast<std::byte *>(&second->Volumes.front()) + sizeof(scene::VolumeState) - 1;
	*padding = std::byte{0xe5};
	CHECK(std::memcmp(first, second, sizeof(scene::WorldLighting)) != 0);

	std::array instances{scene::DrawInstance{}};
	render::View left, right;
	left.Instances = instances;
	right.Instances = instances;
	left.OverrideLighting = right.OverrideLighting = true;
	std::memcpy(&left.Lighting, first, sizeof(left.Lighting));
	std::memcpy(&right.Lighting, second, sizeof(right.Lighting));
	const auto signature = [](const render::View &view) {
		return render::ScenePresentationSignaturesOf(view, {}).Objects;
	};
	const uint64_t original = signature(left);
	CHECK(original == signature(right));
	CHECK(
		render::LightingPresentationSignature(*first, {}) ==
		render::LightingPresentationSignature(*second, {})
	);

	right.Lighting.BloomIntensity = 1.0f;
	CHECK(original != signature(right));
	right.Lighting = left.Lighting;
	right.Lighting.VolumeCount = 1;
	right.Lighting.Volumes[0].Enabled = true;
	CHECK(original != signature(right));

	std::destroy_at(first);
	std::destroy_at(second);
}

TEST_CASE("camera oscillation never settles the scene presentation cache", "[render][presentation][damage]") {
	engine::scene::DrawInstance instance;
	const std::array instances{instance};
	engine::render::View view;
	view.Instances = instances;
	engine::render::ScenePresentationState state;
	engine::render::PresentationDamageTracker tracker;

	for (uint32_t iteration = 0; iteration < 512; ++iteration) {
		view.CameraFrame.Position.Z = iteration % 2 == 0 ? 0.0f : 8.0f;
		view.Camera.FieldOfViewRadians = iteration % 2 == 0 ? 0.61f : 0.5061455f;
		const engine::render::PresentationSignatures signatures{
			.Scene = engine::render::ScenePresentationSignaturesOf(view, state),
		};
		const engine::render::PresentationDamage damage = tracker.Inspect(signatures);
		CHECK(damage.Scene);
		tracker.Commit(signatures);
	}
}

TEST_CASE(
	"content bindings and active lens captures invalidate their rendered scene",
	"[render][presentation][damage]"
) {
	using namespace engine;
	const std::array instances{scene::DrawInstance{}};
	render::View view;
	view.Instances = instances;
	view.ContentOwner = Name("first-assets");
	std::array owners{render::WorldContentOwner{Name("foreign-world"), Name("foreign-assets")}};
	view.ForeignContentOwners = owners;
	render::ScenePresentationState state;
	const auto signature = [&] { return render::ScenePresentationSignaturesOf(view, state).Objects; };
	const auto initial = signature();
	SECTION("owner bindings change which same-name resources are drawn") {
		view.ContentOwner = Name("second-assets");
		CHECK(signature() != initial);
		view.ContentOwner = Name("first-assets");
		CHECK(signature() == initial);
		owners[0].Owner = Name("replacement-foreign-assets");
		CHECK(signature() != initial);
		owners[0].Owner = Name("foreign-assets");
		owners[0].World = Name("another-foreign-world");
		CHECK(signature() != initial);
	}
	SECTION("owner changes invalidate each resident world layer") {
		const std::array particles{render::ParticleBatch{}};
		const std::array portals{render::PortalView{}};
		view.Particles = particles;
		view.Portals = portals;
		state.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Textures;
		state.Lighting.EnvironmentState.Textures.Front = Name("owner-sky");
		const auto before = render::ScenePresentationSignaturesOf(view, state);
		const auto visibility = render::ParticleVisibilitySignature(view);
		view.ContentOwner = Name("second-assets");
		const auto after = render::ScenePresentationSignaturesOf(view, state);
		CHECK(after.Objects != before.Objects);
		CHECK(after.Environment != before.Environment);
		CHECK(after.Particles != before.Particles);
		CHECK(after.Portals != before.Portals);
		CHECK(render::ParticleVisibilitySignature(view) != visibility);
	}
	SECTION("inactive lens overrides do not animate an otherwise unchanged scene") {
		view.LensTimeSeconds = 5;
		view.LensPrograms = 18;
		view.LensContentOwner = Name("unused-lenses");
		CHECK(signature() == initial);
		view.LensTimeSeconds = 6;
		CHECK(signature() == initial);
	}
	SECTION("active lenses include captured time and effective program selection") {
		state.Lighting.ShaderLensCount = 1;
		state.Lighting.ShaderLenses[0].Shader = Name("warped-room");
		view.LensTimeSeconds = 5;
		const auto timed = signature();
		view.LensTimeSeconds = 6;
		CHECK(signature() != timed);
		view.LensTimeSeconds = 5;
		CHECK(signature() == timed);
		view.LensContentOwner = Name("other-lens-owner");
		CHECK(signature() != timed);
		view.LensPrograms = 18;
		const auto captured = signature();
		view.LensContentOwner = Name("irrelevant-authored-owner");
		CHECK(signature() == captured);
		view.LensPrograms = 19;
		CHECK(signature() != captured);
		view.LensPrograms = 18;
		state.Lighting.ShaderLenses[0].Strength = 2;
		CHECK(signature() != captured);
		view.Instances = {};
		CHECK(signature() != 0);
		view.OverrideLighting = true;
		CHECK(signature() == 0);
	}
}

TEST_CASE("a changed joint palette invalidates scene pixels", "[render][presentation][skinning]") {
	engine::scene::DrawInstance instance;
	instance.SkinCount = 1;
	const std::array instances{instance};
	std::array joints{engine::core::CFrame{}};
	engine::render::View view;
	view.Instances = instances;
	view.JointFrames = joints;
	const uint64_t original = engine::render::ScenePresentationSignature(view, {});

	joints[0].Position.X = 1.0f;
	CHECK(engine::render::ScenePresentationSignature(view, {}) != original);
}

TEST_CASE("absent object layer cannot invalidate scene pixels", "[render][presentation][damage]") {
	engine::render::View view;
	engine::render::ScenePresentationState state;
	CHECK(engine::render::ScenePresentationSignaturesOf(view, state).Objects == 0);

	view.CameraFrame.Position.X = 42.0f;
	view.World = 91;
	state.Animation = 12;
	state.Resources = 34;
	state.Untextured = true;
	state.Lighting.Ambient = {0.2f, 0.4f, 0.6f};
	CHECK(engine::render::ScenePresentationSignaturesOf(view, state).Objects == 0);
}

TEST_CASE("only selected environment state invalidates scene pixels", "[render][presentation][damage]") {
	engine::render::View view;
	engine::render::ScenePresentationState state;
	const uint64_t original = engine::render::ScenePresentationSignature(view, state);

	state.Lighting.EnvironmentState.CloudLayer.Cover = 0.9f;
	state.Lighting.EnvironmentState.Air.Density = 0.8f;
	CHECK(engine::render::ScenePresentationSignature(view, state) == original);

	state.Lighting.EnvironmentState.HasAtmosphere = true;
	CHECK(engine::render::ScenePresentationSignature(view, state) != original);

	state = {};
	state.Lighting.EnvironmentState.Textures.Front = Name("unused.atex");
	CHECK(engine::render::ScenePresentationSignature(view, state) == original);
	state.Lighting.EnvironmentState.Skybox = engine::scene::SkyboxSource::Textures;
	CHECK(engine::render::ScenePresentationSignature(view, state) != original);

	state.Lighting.EnvironmentState.Textures.Enabled = false;
	const uint64_t disabled = engine::render::ScenePresentationSignature(view, state);
	state.Lighting.EnvironmentState.Textures.Front = Name("still-unused.atex");
	CHECK(engine::render::ScenePresentationSignature(view, state) == disabled);

	state = {};
	state.Lighting.EnvironmentState.HasAtmosphere = true;
	state.Lighting.EnvironmentState.HasAtmosphereCompute = true;
	state.Lighting.EnvironmentState.AirCompute.Enabled = false;
	const uint64_t authoredAtmosphere = engine::render::ScenePresentationSignature(view, state);
	state.Lighting.EnvironmentState.AirCompute.Shader = engine::scene::AtmosphereProceduralShader::Alien;
	CHECK(engine::render::ScenePresentationSignature(view, state) == authoredAtmosphere);
	state.Lighting.EnvironmentState.AirCompute.Enabled = true;
	CHECK(engine::render::ScenePresentationSignature(view, state) != authoredAtmosphere);

	state = {};
	state.Lighting.EnvironmentState.HasClouds = true;
	state.Lighting.EnvironmentState.CloudLayer.Enabled = false;
	const uint64_t authoredClouds = engine::render::ScenePresentationSignature(view, state);
	state.Lighting.EnvironmentState.CloudVolume.Shader = engine::scene::CloudComputeShader::Voxel;
	CHECK(engine::render::ScenePresentationSignature(view, state) == authoredClouds);
	state.Lighting.EnvironmentState.CloudLayer.Enabled = true;
	CHECK(engine::render::ScenePresentationSignature(view, state) != authoredClouds);
}

TEST_CASE("empty Lighting has no retained environment layer", "[render][presentation][cache]") {
	engine::scene::DrawInstance instance;
	const std::array instances{instance};
	engine::render::View view;
	view.Instances = instances;
	engine::render::ScenePresentationState state;
	CHECK_FALSE(engine::render::EnvironmentLayerPresent(state.Lighting));
	CHECK(engine::render::ScenePresentationSignaturesOf(view, state).Environment == 0);

	state.Lighting.Ambient.R = 0.75f;
	const engine::render::ScenePresentationSignatures changed =
		engine::render::ScenePresentationSignaturesOf(view, state);
	CHECK(changed.Environment == 0);
	CHECK(changed.Objects != engine::render::ScenePresentationSignaturesOf(view, {}).Objects);
}

TEST_CASE("only enabled selected providers create an environment layer", "[render][presentation][cache]") {
	engine::scene::WorldLighting lighting;
	lighting.EnvironmentState.Skybox = engine::scene::SkyboxSource::Textures;
	CHECK_FALSE(engine::render::EnvironmentLayerPresent(lighting));

	lighting.EnvironmentState.Textures.Front = Name("front.atex");
	CHECK(engine::render::EnvironmentLayerPresent(lighting));

	lighting = {};
	lighting.EnvironmentState.HasAtmosphere = true;
	CHECK(engine::render::EnvironmentLayerPresent(lighting));
	lighting.EnvironmentState.HasAtmosphereCompute = true;
	lighting.EnvironmentState.AirCompute.Enabled = false;
	CHECK_FALSE(engine::render::EnvironmentLayerPresent(lighting));

	lighting = {};
	lighting.EnvironmentState.HasClouds = true;
	lighting.EnvironmentState.CloudLayer.Enabled = false;
	CHECK_FALSE(engine::render::EnvironmentLayerPresent(lighting));
	lighting.EnvironmentState.CloudLayer.Enabled = true;
	CHECK(engine::render::EnvironmentLayerPresent(lighting));
}

TEST_CASE("scene cache causes are signed independently", "[render][presentation][cache]") {
	engine::render::View view;
	engine::effects::EmitterBlock block;
	engine::render::ParticleBatch batch;
	batch.Block = &block;
	const std::array particlesInView{batch};
	engine::render::ScenePresentationState state;
	const engine::render::ScenePresentationSignatures original =
		engine::render::ScenePresentationSignaturesOf(view, state);

	view.Particles = particlesInView;
	view.ParticleRevision++;
	const engine::render::ScenePresentationSignatures particles =
		engine::render::ScenePresentationSignaturesOf(view, state);
	CHECK(particles.Objects == original.Objects);
	CHECK(particles.Particles != original.Particles);
	CHECK(particles.Environment == original.Environment);
	CHECK(particles.Portals == original.Portals);

	view.Particles = {};
	view.ParticleRevision--;
	state.Lighting.EnvironmentState.HasAtmosphere = true;
	const engine::render::ScenePresentationSignatures environment =
		engine::render::ScenePresentationSignaturesOf(view, state);
	CHECK(environment.Objects == original.Objects);
	CHECK(environment.Particles == original.Particles);
	CHECK(environment.Environment != original.Environment);
	CHECK(environment.Portals == original.Portals);
}

TEST_CASE(
	"particle visibility ignores simulation time but notices camera and resident changes",
	"[render][presentation][cache]"
) {
	engine::render::View view;
	engine::effects::EmitterBlock block;
	engine::render::ParticleBatch batch;
	batch.Block = &block;
	const std::array particles{batch};
	view.Particles = particles;

	const uint64_t original = engine::render::ParticleVisibilitySignature(view);
	view.ParticleRevision++;
	CHECK(engine::render::ParticleVisibilitySignature(view) == original);

	view.CameraFrame.Position.X = 1.0f;
	CHECK(engine::render::ParticleVisibilitySignature(view) != original);
	view.CameraFrame.Position.X = 0.0f;
	view.ParticleResidentRevision++;
	CHECK(engine::render::ParticleVisibilitySignature(view) != original);
}

TEST_CASE("device particle cache follows source input and simulation time", "[render][presentation][cache]") {
	using namespace engine;
	render::View view;
	const auto absent = render::ScenePresentationSignaturesOf(view, {});
	view.GpuParticles.emplace();
	view.GpuParticles->Field.SpawnSamples.push_back({{1, 2, 3}, 10, {}, 0});
	const auto present = render::ScenePresentationSignaturesOf(view, {});
	CHECK(present.Particles != absent.Particles);
	CHECK(present.Objects == absent.Objects);
	CHECK(present.Environment == absent.Environment);
	const auto visibility = render::ParticleVisibilitySignature(view);
	render::ParticleLayerVisibility cache;
	cache.Commit(visibility, false);
	CHECK_FALSE(cache.RequiresImage(true, false, visibility));
	view.GpuParticles->Seconds = 1.0 / 60;
	CHECK(render::ScenePresentationSignaturesOf(view, {}).Particles != present.Particles);
	CHECK(cache.RequiresImage(true, false, render::ParticleVisibilitySignature(view)));
	const auto signature = [&] { return render::ScenePresentationSignaturesOf(view, {}).Particles; };
	const auto advanced = signature();
	view.GpuParticles->Field.SpawnSamples[0].Position.X = 7;
	CHECK(signature() != advanced);
	const auto editedSamples = signature();
	view.GpuParticles->ForceField.Tangential = 20;
	CHECK(signature() != editedSamples);
	const auto editedFlow = signature();
	view.CameraFrame.Position.Z = 20;
	CHECK(signature() != editedFlow);
	view.GpuParticles.reset();
	CHECK(render::ScenePresentationSignaturesOf(view, {}).Particles == absent.Particles);
	CHECK(render::ParticleVisibilitySignature(view) == 0);
}

TEST_CASE("fitted projection changes invalidate every present image cause", "[render][presentation][cache]") {
	engine::render::View view;
	engine::scene::DrawInstance instance;
	view.Instances = std::span(&instance, 1);
	engine::render::PortalView portal;
	view.Portals = std::span(&portal, 1);
	engine::effects::EmitterBlock block;
	engine::render::ParticleBatch particle;
	particle.Block = &block;
	view.Particles = std::span(&particle, 1);
	engine::render::ScenePresentationState state;
	state.Lighting.EnvironmentState.HasAtmosphere = true;
	const auto absent = engine::render::ScenePresentationSignaturesOf(view, state);
	view.Projection = glm::mat4{1};
	const auto fitted = engine::render::ScenePresentationSignaturesOf(view, state);
	CHECK(fitted.Objects != absent.Objects);
	CHECK(fitted.Environment != absent.Environment);
	CHECK(fitted.Particles != absent.Particles);
	CHECK(fitted.Portals != absent.Portals);
	const auto visibility = engine::render::ParticleVisibilitySignature(view);
	for (int column = 0; column < 4; column++) {
		for (int row = 0; row < 4; row++) {
			view.Projection = glm::mat4{1};
			(*view.Projection)[column][row] += .125f;
			const auto changed = engine::render::ScenePresentationSignaturesOf(view, state);
			CHECK(changed.Objects != fitted.Objects);
			CHECK(changed.Environment != fitted.Environment);
			CHECK(changed.Particles != fitted.Particles);
			CHECK(changed.Portals != fitted.Portals);
			CHECK(engine::render::ParticleVisibilitySignature(view) != visibility);
		}
	}
	view.Projection = glm::mat4{1};
	(*view.Projection)[2][1] = -0.0f;
	const auto equivalent = engine::render::ScenePresentationSignaturesOf(view, state);
	CHECK(equivalent.Objects == fitted.Objects);
	CHECK(equivalent.Environment == fitted.Environment);
	CHECK(equivalent.Particles == fitted.Particles);
	CHECK(equivalent.Portals == fitted.Portals);
	CHECK(engine::render::ParticleVisibilitySignature(view) == visibility);
}

TEST_CASE(
	"imported portal generations and entrance bindings invalidate the retained portal image",
	"[render][presentation][cache]"
) {
	engine::render::View view;
	engine::render::PortalView portal;
	view.Portals = std::span(&portal, 1);
	const auto local = engine::render::ScenePresentationSignaturesOf(view, {});
	portal.ExternalImage = true;
	const auto unavailable = engine::render::ScenePresentationSignaturesOf(view, {});
	CHECK(unavailable.Portals != local.Portals);
	portal.ImportedImage = 123;
	portal.ImagePortal = Name("import.entrance");
	const auto accepted = engine::render::ScenePresentationSignaturesOf(view, {});
	CHECK(accepted.Portals != unavailable.Portals);
	CHECK(engine::render::ScenePresentationSignaturesOf(view, {}).Portals == accepted.Portals);
	portal.ImportedImage++;
	CHECK(engine::render::ScenePresentationSignaturesOf(view, {}).Portals != accepted.Portals);
	portal.ImportedImage--;
	portal.ImagePortal = Name("import.replaced-entrance");
	CHECK(engine::render::ScenePresentationSignaturesOf(view, {}).Portals != accepted.Portals);
	CHECK(accepted.Objects == 0);
	CHECK(accepted.Environment == 0);
	CHECK(accepted.Particles == 0);
}

TEST_CASE(
	"request mirrors derive slots without an active camera or authored camera mutations",
	"[render][presentation][surface-slots]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	ecs::Store store("request-mirrors");
	const auto workspace = scene::InstallServices(store);
	store.RemoveResource<scene::ActiveCamera>();
	std::array<ecs::Entity, 2> cameras, panes;
	for (size_t index = 0; index < cameras.size(); ++index) {
		scene::PartDesc part;
		part.Frame.Position = {float(index) * 4, 0, -4};
		part.Size = {2, 2, .1f};
		panes[index] = scene::MakePart(store, part);
		REQUIRE(store.SetParent(panes[index], workspace));
		cameras[index] = store.CreateInstance(ecs::Classes::Find(Name("SurfaceCamera")), "Mirror");
		REQUIRE(store.SetParent(cameras[index], panes[index]));
		auto surface = *store.Get<scene::SurfaceCamera>(cameras[index]);
		surface.Surface = -1;
		store.Set(cameras[index], surface);
	}
	render::View viewer;
	viewer.CameraFrame.Position = {0, 0, 2};
	viewer.VisibilityFrame = core::CFrame(core::Vector3{0, 0, 6});
	std::vector<render::SurfaceView> surfaces;
	REQUIRE(render::CollectSurfaceViews(store, surfaces, {}, &viewer) == 2);
	CHECK(surfaces[0].Index == 0);
	CHECK(surfaces[1].Index == 1);
	const std::array<core::CFrame, 2> lockedFrames{surfaces[0].Frame, surfaces[1].Frame};
	CHECK(viewer.CameraFrame.Position == core::Vector3{0, 0, 2});

	viewer.VisibilityFrame.reset();
	REQUIRE(render::CollectSurfaceViews(store, surfaces, {}, &viewer) == 2);
	for (size_t index = 0; index < cameras.size(); ++index) {
		CHECK(store.Get<scene::SurfaceCamera>(cameras[index])->Surface == -1);
		CHECK(store.Get<scene::Transform>(cameras[index])->Frame.Position == core::Vector3{});
		CHECK(surfaces[index].Frame.Position.Z < -4);
		CHECK(surfaces[index].Frame.Position != lockedFrames[index].Position);
	}
	CHECK(store.Resource<scene::ActiveCamera>() == nullptr);
}

TEST_CASE(
	"request surface slots share scene ordering and preserve foreign rows",
	"[render][presentation][surface-slots]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	ecs::Store store("request-slot-map");
	const auto workspace = scene::InstallServices(store);
	scene::PartDesc part;
	part.Frame.Position = {0, 0, -4};
	const auto pane = scene::MakePart(store, part);
	part.Frame.Position = {0, 0, -12};
	const auto destination = scene::MakePart(store, part);
	REQUIRE(store.SetParent(pane, workspace));
	REQUIRE(store.SetParent(destination, workspace));
	const auto cameraClass = ecs::Classes::Find(core::Name("SurfaceCamera"));
	const auto first = store.CreateInstance(cameraClass, "First");
	const auto second = store.CreateInstance(cameraClass, "Second");
	REQUIRE(store.SetParent(first, pane));
	REQUIRE(store.SetParent(second, pane));
	for (const auto camera : {first, second}) {
		auto surface = *store.Get<scene::SurfaceCamera>(camera);
		surface.Surface = -1;
		store.Set(camera, surface);
		scene::Portal portal;
		portal.Destination = destination;
		store.Set(camera, portal);
	}
	std::vector<scene::SurfaceSlot> slots;
	REQUIRE(scene::GatherSurfaceSlots(store, slots) == 2);
	REQUIRE(slots[0].Camera == first);
	REQUIRE(slots[1].Camera == second);
	std::vector<render::PortalView> portals;
	REQUIRE(render::CollectPortalViews(store, portals, slots) == 2);
	CHECK(portals[0].Index != portals[1].Index);
	CHECK(portals[0].Index >= 0);
	CHECK(portals[1].Index >= 0);
	std::array<scene::DrawInstance, 3> instances{};
	for (auto &instance : instances) {
		instance.Source = pane.Id;
		instance.Surface = -1;
	}
	instances[1].SourceWorld = core::Name("foreign-owner");
	instances[2].SourceWorld = core::Name("request-slot-map");
	std::vector<scene::PortalSeam> seams;
	REQUIRE(scene::GatherPortalSeams(store, seams) == 2);
	for (auto &seam : seams) {
		for (const auto &slot : slots)
			if (slot.Camera == seam.Camera) seam.Surface = slot.Index;
	}
	render::ApplySurfaceSlots(instances, slots, core::Name("request-slot-map"), seams);
	CHECK(instances[0].Surface == 1);
	CHECK(instances[0].SurfaceIsPortal);
	CHECK(instances[1].Surface == -1);
	CHECK(instances[2].Surface == 1);
	CHECK(instances[2].SurfaceIsPortal);
	CHECK(store.Get<scene::SurfaceCamera>(first)->Surface == -1);
	CHECK(store.Get<scene::SurfaceCamera>(second)->Surface == -1);
}

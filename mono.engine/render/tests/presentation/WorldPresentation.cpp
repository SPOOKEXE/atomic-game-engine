// Device-free checks for the shared world-to-renderer presentation boundary.

#include "interface/ViewportFrameScene.hpp"
#include "presentation/PresentationSourceDamage.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/presentation/WrittenRows.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/callback_sink.h>

#include <algorithm>
#include <array>
#include <cmath>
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
	// First person is an eye at the followed head, wherever a camera script
	// put it; `back` metres behind it is third person.
	const auto placeEye = [&](float back) {
		core::CFrame drawn;
		const auto root = scene::CameraSubjectRoot(replica, camera);
		if (root == ecs::NULL_ENTITY || !scene::RenderFrameOf(replica, root, drawn)) return;
		replica.Set(
			camera,
			scene::Transform{
				core::CFrame(drawn.Position + drawn.UpVector() * 1.5f + core::Vector3{0, 0, back})
			}
		);
	};
	const auto select = [&](render::View &into) {
		placeEye(0.0f);
		render::SelectFirstPersonBody(replica, into);
	};
	render::View view;
	select(view);
	CHECK(view.EyeRig == rig.Root.Id);
	REQUIRE(view.EyePlayer == 91);
	REQUIRE(scene::PrepareCameraCharacterHold(replica, player, core::CFrame{}));
	render::ResolveEyeBody(replica, view);
	CHECK(view.EyeRig == rig.Root.Id);
	replica.DestroyInstance(rig.Humanoid);
	REQUIRE(scene::ActivateCameraCharacterHold(replica));
	const auto held = *replica.Resource<scene::CameraCharacterHold>();
	CHECK(replica.GetFullName(held.Root) != replica.GetFullName(rig.Root));
	select(view);
	CHECK(view.EyeRig == rig.Root.Id);
	CHECK(view.EyePlayer == 91);
	render::ResolveEyeBody(authority, view);
	CHECK(view.EyeRig == rig.Root.Id);

	SECTION("retired source root preserves identity") {
		replica.DestroyInstance(rig.Root);
		select(view);
		CHECK(view.EyeRig == held.Root.Id);
		CHECK(view.EyePlayer == 91);
		scene::CameraBodyPose retainedPose;
		retainedPose.SourceRoot = held.SourceRoot;
		replica.SetResource(std::move(retainedPose));
		select(view);
		CHECK(view.EyeRig == held.SourceRoot.Id);
		CHECK(view.EyePlayer == 91);
		render::ResolveEyeBody(authority, view);
		CHECK(view.EyeRig == rig.Root.Id);
	}
	SECTION("duplicate account cannot select an arbitrary rig") {
		// `AddPlayer` would make the second one a guest, so the same account is written by hand.
		const auto second = scene::AddPlayer(authority, "other");
		authority.GetMutable<scene::PlayerIdentity>(second)->UserId = 91;
		REQUIRE(scene::LoadCharacter(authority, second) != ecs::NULL_ENTITY);
		render::ResolveEyeBody(authority, view);
		CHECK(view.EyeRig == 0);
	}
	SECTION("changed subject clears the player identity") {
		replica.Set(camera, scene::CameraSubject{});
		select(view);
		CHECK(view.EyeRig == 0);
		CHECK_FALSE(view.EyePlayer);
	}
	SECTION("an eye away from the head shows the body") {
		placeEye(5.0f);
		render::SelectFirstPersonBody(replica, view);
		CHECK(view.EyeRig == 0);
		CHECK_FALSE(view.EyePlayer);
	}
	SECTION("unavailable player clears a previous resolution") {
		view.EyePlayer = 92;
		render::ResolveEyeBody(authority, view);
		CHECK(view.EyeRig == 0);
	}
}

TEST_CASE(
	"the object signature follows rows, revisions, eye body, joints, camera and renderer state",
	"[render][presentation][damage]"
) {
	using namespace engine;
	render::ScenePresentationState state;
	const auto objects = [&](const render::View &view) {
		return render::ScenePresentationSignaturesOf(view, state).Objects;
	};

	// An absent object layer signs zero whatever else the view and state hold.
	render::View empty;
	CHECK(objects(empty) == 0);
	empty.CameraFrame.Position.X = 42.0f;
	empty.World = 91;
	state.Animation = 12;
	state.Resources = 34;
	state.Untextured = true;
	state.Lighting.Ambient = {0.2f, 0.4f, 0.6f};
	CHECK(objects(empty) == 0);
	state = {};

	std::array<scene::DrawInstance, 3> firstRows{};
	std::array<scene::DrawInstance, 3> secondRows{};
	for (size_t index = 0; index < firstRows.size(); index++) {
		firstRows[index].Source = index + 1;
		secondRows[index].Source = index + 1;
	}
	firstRows[0].SkinCount = 1;
	std::array joints{core::CFrame{}};
	render::View first;
	first.Instances = firstRows;
	first.JointFrames = joints;
	render::View second;
	second.Instances = secondRows;
	const uint64_t firstBefore = objects(first);
	const uint64_t secondBefore = objects(second);
	REQUIRE(firstBefore != 0);
	REQUIRE(secondBefore != 0);

	// Camera views keep independent draw rows. An edit reaches the view whose
	// frame is being signed, while an untouched camera stays reusable.
	firstRows[1].Tint.R = 0.5f;
	const uint64_t edited = objects(first);
	CHECK(edited != firstBefore);
	CHECK(objects(second) == secondBefore);

	// A revision is the caller's promise: revised rows sign like unrevised ones,
	// an edit under the same revision is not reread, and moving it rereads.
	render::View revised = first;
	revised.InstanceRevision = render::NextDrawRowsRevision();
	CHECK(objects(revised) == edited);
	firstRows[1].Tint.R = 0.25f;
	CHECK(objects(revised) == edited);
	revised.InstanceRevision = render::NextDrawRowsRevision();
	const uint64_t reread = objects(revised);
	CHECK(reread != edited);
	CHECK(objects(first) == reread);

	// Rows that are known to be written are read alone, and the list signs as one read whole.
	std::vector<scene::DrawInstance> many(1000);
	for (size_t index = 0; index < many.size(); index++)
		many[index].Source = index + 1;
	render::View crowd;
	crowd.Instances = many;
	crowd.InstanceRevision = render::NextDrawRowsRevision();
	uint64_t crowded = objects(crowd);
	for (const uint32_t row : {0u, 63u, 64u, 700u, 999u}) {
		render::WrittenRows written;
		written.From = crowd.InstanceRevision;
		written.To = crowd.InstanceRevision = render::NextDrawRowsRevision();
		written.Add(row);
		many[row].Tint.R = 0.5f;
		crowd.Written = &written;
		const uint64_t signature = objects(crowd);
		CHECK(signature != crowded);
		crowded = signature;
		crowd.Written = nullptr;
		render::View whole = crowd;
		whole.InstanceRevision = 0;
		CHECK(objects(whole) == crowded);
	}
	{
		// A note that begins at a list nobody signed says nothing.
		render::WrittenRows written;
		written.From = render::NextDrawRowsRevision();
		written.To = crowd.InstanceRevision = render::NextDrawRowsRevision();
		many[5].Tint.R = 0.5f;
		crowd.Written = &written;
		CHECK(objects(crowd) != crowded);
	}

	const uint64_t original = render::ScenePresentationSignature(first, state);
	joints[0].Position.X = 1.0f;
	CHECK(render::ScenePresentationSignature(first, state) != original);
	joints[0].Position.X = 0.0f;
	first.CameraFrame.Position.X = 1.0f;
	CHECK(render::ScenePresentationSignature(first, state) != original);
	first.CameraFrame.Position.X = 0.0f;
	state.Untextured = true;
	CHECK(render::ScenePresentationSignature(first, state) != original);
	state.Untextured = false;
	state.Wireframe = true;
	CHECK(render::ScenePresentationSignature(first, state) != original);
	state.Wireframe = false;
	CHECK(render::ScenePresentationSignature(first, state) == original);
	// A picture at rest is drawn again when the world's wind is set.
	for (const scene::GlobalWind &wind :
		 {scene::GlobalWind{{0.0f, 0.0f, 6.0f}, 1}, scene::GlobalWind{{}, 0}}) {
		state.Lighting.EnvironmentState.Wind = wind;
		CHECK(render::ScenePresentationSignature(first, state) != original);
	}
	state.Lighting.EnvironmentState.Wind = {};
	CHECK(render::ScenePresentationSignature(first, state) == original);

	// Hiding the eye's own body changes the objects and leaves the environment.
	state.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Textures;
	state.Lighting.EnvironmentState.Textures.Enabled = true;
	state.Lighting.EnvironmentState.Textures.Front = Name("eye-body.sky");
	const auto before = render::ScenePresentationSignaturesOf(first, state);
	REQUIRE(before.Environment != 0);
	first.EyeRig = 123;
	const auto hidden = render::ScenePresentationSignaturesOf(first, state);
	CHECK(hidden.Objects != before.Objects);
	CHECK(hidden.Environment == before.Environment);
	first.EyeRig = 456;
	CHECK(objects(first) != hidden.Objects);
	first.EyeRig = 0;
	const std::array<uint32_t, 1> importedHidden{0};
	first.EyeHiddenRows = importedHidden;
	const auto imported = render::ScenePresentationSignaturesOf(first, state);
	CHECK(imported.Objects != before.Objects);
	CHECK(imported.Environment == before.Environment);

	// A camera that alternates between two poses never settles the cache.
	render::PresentationDamageTracker tracker;
	for (uint32_t iteration = 0; iteration < 512; ++iteration) {
		second.CameraFrame.Position.Z = iteration % 2 == 0 ? 0.0f : 8.0f;
		second.Camera.FieldOfViewRadians = iteration % 2 == 0 ? 0.61f : 0.5061455f;
		const render::PresentationSignatures signatures{
			.Scene = render::ScenePresentationSignaturesOf(second, state),
		};
		CHECK(tracker.Inspect(signatures).Scene);
		tracker.Commit(signatures);
	}
}

TEST_CASE("whole-eye images invalidate retained viewport composition", "[render][eye-presentation]") {
	using engine::render::View;
	View view;
	view.EyeImageKey = Name("viewport-eye");
	view.WorldName = Name("viewer");
	view.World = 3;
	view.Slot = 2;
	const auto portals = [](const View &signed_) {
		return engine::render::ScenePresentationSignaturesOf(signed_, {}).Portals;
	};
	const auto pending = portals(view);
	view.EyeImage = 7;
	view.EyeTransparentImages = {11, 13};
	const auto accepted = portals(view);
	REQUIRE(accepted != pending);
	CHECK(portals(view) == accepted);

	using Change = void (*)(View &);
	const std::array<Change, 11> changes{
		[](View &changed) { changed.EyeTransparentImages[0] = 12; },
		[](View &changed) { changed.EyeSpatialOverlayImage = 17; },
		[](View &changed) { changed.EyeTransparentImages[1] = 14; },
		[](View &changed) { changed.EyeTransparentImages[0] = 0; },
		[](View &changed) { std::swap(changed.EyeTransparentImages[0], changed.EyeTransparentImages[1]); },
		[](View &changed) { changed.EyeImage = 8; },
		[](View &changed) { changed.EyeImage = 0; },
		[](View &changed) { changed.EyeImageKey = Name("other-eye"); },
		[](View &changed) { changed.World = 4; },
		[](View &changed) { changed.WorldName = Name("other-viewer"); },
		[](View &changed) { changed.Slot = 4; },
	};
	for (size_t index = 0; index < changes.size(); ++index) {
		CAPTURE(index);
		View changed = view;
		changes[index](changed);
		CHECK(portals(changed) != accepted);
	}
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
	// The current tick is drawn, so a part whose last tick catches up with it stays
	// where it is and its row is the same one.
	store.Set(part, engine::scene::PreviousTransform{placement.Frame});
	CHECK_FALSE(collect());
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

	// An attribute of another name labels nothing, so the labels go with the last of the three.
	label(added, "Note", "any");
	CHECK_FALSE(collect());
	for (const char *name : {"DataFactoryId", "DataFactorySemanticId", "DataFactoryPartId"})
		REQUIRE(engine::ecs::SetAttribute(store, part, Name(name), engine::ecs::AttributeValue{}));
	CHECK(collect());
	CHECK(draw->ObjectLabels.empty());
	CHECK(draw->SemanticLabels.empty());
	CHECK(draw->PartLabels.empty());
	for (const engine::scene::DrawInstance &row : draw->Instances) {
		CHECK(row.ObjectLabel == 0);
		CHECK(row.SemanticLabel == 0);
		CHECK(row.PartLabel == 0);
	}
	CHECK_FALSE(collect());

	// A replaced list never repeats a revision an earlier list published.
	const uint64_t retired = draw->RowsRevision;
	store.SetResource(engine::render::DrawList{});
	draw = store.Resource<engine::render::DrawList>();
	CHECK(collect());
	CHECK(draw->RowsRevision > retired);
}

TEST_CASE(
	"particle batches publish an empty reusable snapshot and carry an emitter's grade and hook shader",
	"[render][presentation][effects]"
) {
	engine::effects::RegisterEffectClasses();
	engine::effects::RegisterEffectComponents();
	engine::ecs::Store empty("empty-presentation");
	engine::render::ParticleFrame frame;
	frame.Pool = 64;
	frame.BlockCount = 2;

	CHECK(engine::render::CollectParticleBatches(empty, frame) == 0);
	CHECK(frame.SourceWorld == Name("empty-presentation"));
	CHECK(frame.Revision == 1);
	CHECK(frame.Pool == 0);
	CHECK(frame.BlockCount == 0);
	CHECK(engine::render::CollectParticleBatches(empty, frame) == 0);
	CHECK(frame.Revision == 1);
	frame.Clear();
	CHECK_FALSE(frame.SourceWorld.IsValid());
	CHECK(engine::render::CollectParticleBatches(empty, frame) == 0);
	CHECK(frame.Revision == 2);

	engine::ecs::Store store("graded-particles");
	engine::effects::InstallParticles(store, 4096);
	const engine::ecs::Entity part = engine::scene::MakePart(store, engine::scene::PartDesc{});
	const engine::ecs::Entity emitter =
		store.CreateInstance(engine::ecs::Classes::Find(Name("ParticleEmitter")));
	REQUIRE(store.SetParent(emitter, part));
	const Name thermal("Thermal");
	REQUIRE(store.SetProperty(emitter, Name("Effect"), &thermal, sizeof(thermal)));
	const Name hook("SparkHook");
	REQUIRE(store.SetProperty(emitter, Name("ContentShader"), &hook, sizeof(hook)));
	engine::scene::ResolveAttachments(store);
	engine::effects::RefreshEmitters(store);
	engine::effects::StepParticles(store, 1.0f / 60.0f);
	engine::render::ParticleFrame graded;
	REQUIRE(engine::render::CollectParticleBatches(store, graded) == 1);
	CHECK(graded.Batches.front().Effect == engine::scene::SurfaceEffect::Thermal);
	CHECK(graded.Batches.front().Shader == hook);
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
	const auto written =
		std::ranges::find(drawList->Instances, opaque.Id, &engine::scene::DrawInstance::Source);
	REQUIRE(written != drawList->Instances.end());
	written->SkinFirst = 4;
	written->SkinCount = 2;
	drawList->JointFrames.push_back(engine::core::CFrame{});
	store.Set(opaque, engine::scene::LocalTransparency{});
	engine::render::CollectInstances(store);
	REQUIRE(drawList->Instances.size() == 2);
	CHECK(written->Source == opaque.Id);
	CHECK(written->SkinFirst == 0);
	CHECK(written->SkinCount == 0);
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

// Roblox draws Workspace and the contents of a ViewportFrame. A game's template
// parts and lights kept in storage services are drawn by neither path.
TEST_CASE(
	"a part or light in storage is not drawn and the same one in Workspace or a ViewportFrame is",
	"[render][presentation][viewportframe]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("presentation-storage");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity viewport = store.CreateInstance(gui::GuiClass("ViewportFrame"), "Preview");
	const ecs::ClassId pointLight = ecs::Classes::Find(Name("PointLight"));

	// One part per storage service, each holding a lit point light.
	std::vector<ecs::Entity> parts;
	for (const char *service : {"ReplicatedStorage", "ServerStorage", "Lighting"}) {
		const ecs::Entity parent = scene::ServiceOf(store, ecs::Classes::Find(Name(service)));
		REQUIRE(parent != ecs::NULL_ENTITY);
		const ecs::Entity part = scene::MakePart(store, scene::PartDesc{});
		REQUIRE(store.SetParent(part, parent));
		const ecs::Entity light = store.CreateInstance(pointLight, "Lamp");
		REQUIRE(store.SetParent(light, part));
		scene::Light lit;
		lit.Brightness = 1.0f;
		lit.Range = 8.0f;
		store.Set(light, lit);
		parts.push_back(part);
	}

	const auto collect = [&] {
		(void)scene::SyncWorldMembership(store);
		(void)scene::SyncRendered(store);
		render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
		return store.Resource<render::DrawList>()->Instances;
	};
	std::vector<render::SceneLight> lights;
	CHECK(collect().empty());
	CHECK(render::CollectLights(store, {}, {}, lights) == 0);

	REQUIRE(store.SetParent(parts[0], workspace));
	const std::vector<scene::DrawInstance> drawn = collect();
	REQUIRE(drawn.size() == 1);
	CHECK(drawn.front().Source == parts[0].Id);
	CHECK(render::CollectLights(store, {}, {}, lights) == 1);

	// An effect that puts the same lamp at a particle lights that place too, and with a scale
	// it reaches further and is as bright from there.
	effects::EffectRuns runs;
	runs.Flashes.push_back(
		{.Light = store.FindFirstChild(parts[0], "Lamp"),
		 .Position = {0.0f, 50.0f, 0.0f},
		 .Duration = 1.0f,
		 .Scale = 3.0f}
	);
	store.SetResource(std::move(runs));
	REQUIRE(render::CollectLights(store, {}, {}, lights) == 2);
	const auto raised = std::ranges::find_if(lights, [](const render::SceneLight &light) {
		return light.Position.Y == 50.0f;
	});
	REQUIRE(raised != lights.end());
	CHECK(raised->Range == 24.0f);
	CHECK(raised->Colour.R > 8.9f * lights[raised == lights.begin() ? 1 : 0].Colour.R);
	store.SetResource(effects::EffectRuns{});

	// A ViewportFrame draws its own contents and the world does not.
	REQUIRE(store.SetParent(parts[1], viewport));
	CHECK(collect().size() == 1);
	std::vector<scene::DrawInstance> miniature;
	render::CollectViewportInstances(store, viewport, miniature);
	REQUIRE(miniature.size() == 1);
	CHECK(miniature.front().Source == parts[1].Id);
	CHECK(render::CollectLights(store, {}, {}, lights) == 1);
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
	CHECK(row().LodImpostorDistance == 0.0f);
	store.Set(model, scene::LODImpostor{500.0f});
	CHECK(row().LodImpostorDistance == 500.0f);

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
	CHECK(drawList->Instances.front().LodImpostorDistance == 0.0f);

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
	const ecs::Entity surface = store.CreateInstance(ecs::Classes::Find(Name("SurfaceCamera")), "Mouth");
	REQUIRE(store.SetParent(surface, pane));
	scene::SurfaceCamera camera;
	camera.Face = scene::NormalId::Front;
	camera.Surface = 0;
	store.Set(surface, camera);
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
		CHECK(bodyRows == 1);
	};
	authorLabels();
	REQUIRE(scene::SyncRendered(store) == 2);
	render::CollectInstances(store, render::DrawCollectionTime::CurrentTick);
	checkLabels(true);
	store.ClearChanges();
	SECTION("removing the resource during a pose update clears the labels") {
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
		REQUIRE_FALSE(attributes->HasValues());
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

TEST_CASE(
	"ambiguous data-factory ids refuse an object label table and shared semantic ids bound classes",
	"[render][presentation]"
) {
	engine::scene::RegisterSceneClasses();
	engine::render::RegisterPresentationComponents();
	engine::ecs::Store store("duplicate-object-labels");
	store.SetResource(engine::render::DrawList{});
	const engine::ecs::Entity workspace = engine::scene::InstallServices(store);
	const auto label = [&](engine::ecs::Entity entity, std::string_view name, std::string id) {
		engine::ecs::AttributeValue value;
		value.Type = engine::ecs::PropertyType::String;
		value.String = std::move(id);
		REQUIRE(engine::ecs::SetAttribute(store, entity, Name(name), value));
	};
	// One more part than the object label limit, all sharing one semantic id,
	// and the first two sharing one object id.
	constexpr size_t PART_COUNT = engine::render::MAX_DATA_CAPTURE_OBJECT_LABELS + 1;
	for (size_t index = 0; index < PART_COUNT; ++index) {
		const auto entity = engine::scene::MakePart(store, engine::scene::PartDesc{});
		REQUIRE(store.SetParent(entity, workspace));
		if (index < 2) label(entity, "DataFactoryId", "same");
		label(entity, "DataFactorySemanticId", "fixture/shared-box");
	}
	REQUIRE(engine::scene::SyncRendered(store) == PART_COUNT);
	engine::render::CollectInstances(store);
	const auto *draw = store.Resource<engine::render::DrawList>();
	REQUIRE(draw != nullptr);
	CHECK_FALSE(draw->ObjectLabelsValid);
	CHECK(draw->ObjectLabels.empty());
	for (const auto &instance : draw->Instances)
		CHECK(instance.ObjectLabel == 0);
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

	// A cut between two ticks is drawn where it went at once, and the row says that
	// it is not the one from before.
	CHECK(drawList->Instances[0].Cuts == 0);
	for (uint16_t cut = 1; cut <= 2; ++cut) {
		const float there = 100.0f * cut;
		REQUIRE(engine::scene::CutTo(store, part, engine::core::CFrame(engine::core::Vector3(there, 0, 0))));
		engine::render::CollectInstances(store);
		REQUIRE(drawList->Instances.size() == 1);
		CHECK(drawList->Instances[0].Frame.Position.X == there);
		CHECK(drawList->Instances[0].Cuts == cut);
		CHECK_FALSE(drawList->HasInterpolation);
		// A tick's own movement after it is drawn as one, and the row stays the same.
		current = *store.Get<engine::scene::Transform>(part);
		current.Frame.Position.X += 4.0f;
		store.Set(part, current);
		engine::render::CollectInstances(store);
		CHECK(drawList->Instances[0].Frame.Position.X == there + 2.0f);
		CHECK(drawList->Instances[0].Cuts == cut);
	}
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

TEST_CASE("a skinned body is drawn between ticks where a plain part is", "[render][presentation][skinning]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("skinned-between-ticks");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const auto placed = [&] {
		const ecs::Entity part = scene::MakePart(store, scene::PartDesc{});
		REQUIRE(store.SetParent(part, workspace));
		return part;
	};
	const ecs::Entity rig = placed(), plain = placed(), limb = placed();
	store.Set(rig, scene::Skeleton{Name("between.Rig"), 1, {}});
	const ecs::Entity bone = store.CreateInstance(scene::BoneClass(), "Root");
	REQUIRE(store.SetParent(bone, rig));
	scene::Bone pose;
	pose.Joint = 0;
	pose.ParentJoint = scene::NO_JOINT;
	pose.Rest = core::CFrame(core::Vector3(0, 2, 0));
	store.Set(bone, pose);
	// A skinned part of a motor rig wears its root's bones.
	const core::CFrame offset(core::Vector3(0, 1, 0));
	store.Set(limb, scene::Skeleton{Name("between.Rig"), 0, {}});
	store.Set(limb, scene::CharacterLimb{.Root = rig, .Bone = {}, .Offset = offset});
	// A part shown for the first time starts where it is, so they are shown first.
	REQUIRE(scene::SyncRendered(store) == 3);

	const auto stand = [&](const core::CFrame &before, const core::CFrame &now) {
		store.AdvanceTick(1.0f / 60.0f);
		for (const ecs::Entity part : {rig, plain}) {
			store.Set(part, scene::PreviousTransform{before});
			store.Set(part, scene::Transform{now});
		}
		store.Set(limb, scene::PreviousTransform{before * offset});
		store.Set(limb, scene::Transform{now * offset});
		REQUIRE(scene::ResolveBones(store) == 1);
	};
	const auto check = [&](float alpha, float x) {
		INFO("alpha " << alpha);
		store.SetFrame(1.0f / 240.0f, alpha);
		(void)scene::SyncRendered(store);
		render::CollectInstances(store);
		const auto *list = store.Resource<render::DrawList>();
		REQUIRE(list->Instances.size() == 3);
		const auto drawn = [&](ecs::Entity part) -> const scene::DrawInstance & {
			const auto row = std::ranges::find(list->Instances, part.Id, &scene::DrawInstance::Source);
			REQUIRE(row != list->Instances.end());
			return *row;
		};
		const core::CFrame beside = drawn(plain).Frame;
		REQUIRE(std::abs(beside.Position.X - x) < 1e-3f);
		// A vertex at the root's origin, on the rig's one joint and on the limb's.
		for (const ecs::Entity part : {rig, limb}) {
			INFO((part == rig ? "rig" : "limb"));
			const scene::DrawInstance &row = drawn(part);
			REQUIRE(row.SkinCount == 1);
			const core::CFrame worn = row.Frame * list->JointFrames[row.SkinFirst];
			const core::Vector3 wanted =
				beside.PointToWorldSpace(part == rig ? core::Vector3(0, 2, 0) : core::Vector3(0, 3, 0));
			INFO("drawn at x " << worn.Position.X << ", the plain part has it at x " << wanted.X);
			CHECK((worn.Position - wanted).Magnitude() < 1e-3f);
		}
	};

	const core::CFrame first(core::Vector3(10, 0, 5));
	const core::CFrame second = core::CFrame(core::Vector3(12, 1, 5)) * core::CFrame::Angles(0, 0.2f, 0);
	stand(first, second);
	for (const float alpha : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f})
		check(alpha, 10.0f + 2.0f * alpha);

	// A body that was put somewhere else is there at once, like the part.
	const core::CFrame away(core::Vector3(400, 0, 0));
	stand(away, away);
	for (const float alpha : {0.0f, 0.5f})
		check(alpha, 400.0f);
}

TEST_CASE("bones of one part keep their distance far from the origin", "[render][presentation][skinning]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("skinned-far-out");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity rig = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(store.SetParent(rig, workspace));
	store.Set(rig, scene::Skeleton{Name("far.Rig"), 2, {}});
	// A head and a lid, each turned a little out of the pose it was bound in.
	const std::array<core::Vector3, 2> stands{
		core::Vector3(0.1f, 0.4f, -0.2f), core::Vector3(-0.3f, 0.5f, 0.3f)
	};
	for (uint16_t joint = 0; joint < 2; joint++) {
		const ecs::Entity bone = store.CreateInstance(scene::BoneClass(), joint == 0 ? "Head" : "Lid");
		REQUIRE(store.SetParent(bone, rig));
		scene::Bone pose;
		pose.Joint = joint;
		pose.ParentJoint = scene::NO_JOINT;
		pose.Rest = core::CFrame(stands[joint]) * core::CFrame::Angles(0.2f, joint == 0 ? 0.3f : -0.4f, 0.1f);
		pose.InverseBind = core::CFrame(stands[joint]).Inverse();
		store.Set(bone, pose);
	}
	REQUIRE(scene::SyncRendered(store) == 1);

	// From a point on the lid to one on the head, in the part's own space.
	const auto gap = [&](const core::Vector3 &place, const core::CFrame &turn) {
		const core::CFrame frame(place, turn.Rotation());
		store.AdvanceTick(1.0f / 60.0f);
		store.SetFrame(1.0f / 60.0f, 1.0f);
		store.Set(rig, scene::PreviousTransform{frame});
		store.Set(rig, scene::Transform{frame});
		REQUIRE(scene::ResolveBones(store) == 2);
		(void)scene::SyncRendered(store);
		render::CollectInstances(store);
		const auto *list = store.Resource<render::DrawList>();
		REQUIRE(list->JointFrames.size() == 2);
		return list->JointFrames[0].PointToWorldSpace(stands[0]) -
			   list->JointFrames[1].PointToWorldSpace(stands[1]);
	};
	// A bone's place has steps of half a millimetre out there, and no more than
	// that may show between two bones.
	float worst = 0;
	for (int step = 0; step < 64; step++) {
		const float angle = 0.37f * static_cast<float>(step);
		const core::CFrame turn = core::CFrame::Angles(0.5f * std::sin(angle), angle, 0.3f * std::cos(angle));
		const core::Vector3 near = gap(core::Vector3::Zero, turn);
		const core::Vector3 far =
			gap(core::Vector3(-7680.0f, 12.0f, 40.0f + 0.37f * static_cast<float>(step)), turn);
		worst = std::max(worst, (far - near).Magnitude());
	}
	INFO("off by " << 1000.0f * worst << " mm");
	CHECK(worst < 0.0006f);
}

TEST_CASE("a skinned pose is drawn between ticks", "[render][presentation][skinning]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("pose-between-ticks");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity rig = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(store.SetParent(rig, workspace));
	store.Set(rig, scene::Skeleton{Name("pose.Rig"), 1, {}});
	const ecs::Entity bone = store.CreateInstance(scene::BoneClass(), "Root");
	REQUIRE(store.SetParent(bone, rig));
	scene::Bone row;
	row.Joint = 0;
	row.ParentJoint = scene::NO_JOINT;
	store.Set(bone, row);

	const auto pose = [&](float x) {
		store.GetMutable<scene::Bone>(bone)->Transform = core::CFrame(core::Vector3(x, 0, 0));
	};
	const auto ticks = [&](int count) {
		for (int tick = 0; tick < count; tick++)
			store.AdvanceTick(1.0f / 60.0f);
	};
	// Where one picture has the joint.
	const auto drawn = [&](float alpha) {
		store.SetFrame(1.0f / 240.0f, alpha);
		(void)scene::ResolveBones(store);
		(void)scene::SyncRendered(store);
		render::CollectInstances(store);
		const auto *list = store.Resource<render::DrawList>();
		REQUIRE(list->Instances.size() == 1);
		REQUIRE(list->JointFrames.size() == 1);
		return list->JointFrames[0].Position.X;
	};
	const auto near = [](float value, float wanted) { return std::abs(value - wanted) < 1e-4f; };

	SECTION("from the last tick's to this one's, and still when nothing moves") {
		pose(1);
		ticks(1);
		// Seen for the first time: there is no place it came from.
		CHECK(near(drawn(0.25f), 1.0f));
		pose(3);
		ticks(1);
		for (const float alpha : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
			INFO("alpha " << alpha);
			CHECK(near(drawn(alpha), 1.0f + 2.0f * alpha));
		}
		ticks(1);
		CHECK(near(drawn(0.5f), 3.0f));
		const auto *list = store.Resource<render::DrawList>();
		CHECK_FALSE(list->PosesMove);
		const uint64_t rows = list->RowsRevision;
		CHECK(near(drawn(0.75f), 3.0f));
		CHECK(store.Resource<render::DrawList>()->RowsRevision == rows);
		// Ticks on which it stood still do not count as part of the way.
		ticks(9);
		pose(5);
		ticks(1);
		CHECK(near(drawn(0.5f), 4.0f));
	}
	SECTION("over ticks no picture was drawn on") {
		pose(1);
		ticks(1);
		(void)drawn(0.5f);
		pose(2);
		ticks(1);
		(void)drawn(0.5f);
		// Two ticks later. Half a tick before it is a quarter of the way back.
		pose(4);
		ticks(2);
		CHECK(near(drawn(0.5f), 3.5f));
	}
	SECTION("not when it comes back into the world") {
		pose(1);
		ticks(1);
		(void)drawn(0.5f);
		store.GetMutable<scene::Visual>(rig)->Visible = false;
		ticks(1);
		(void)scene::SyncRendered(store);
		render::CollectInstances(store);
		REQUIRE(store.Resource<render::DrawList>()->Instances.empty());
		store.GetMutable<scene::Visual>(rig)->Visible = true;
		pose(9);
		ticks(1);
		CHECK(near(drawn(0.0f), 9.0f));
	}
	SECTION("not over a cut") {
		pose(1);
		ticks(1);
		(void)drawn(0.5f);
		pose(9);
		ticks(1);
		REQUIRE(scene::CutTo(store, rig, core::CFrame(core::Vector3(50, 0, 0))));
		CHECK(near(drawn(0.0f), 9.0f));
		pose(11);
		ticks(1);
		CHECK(near(drawn(0.5f), 10.0f));
	}
	SECTION("the same for two rows of one source") {
		pose(1);
		ticks(1);
		(void)drawn(0.5f);
		pose(3);
		ticks(1);
		(void)scene::ResolveBones(store);
		auto *list = store.ResourceMutable<render::DrawList>();
		list->Instances.push_back(list->Instances[0]);
		render::CollectSkinPalettes(store, *list, 0.5f);
		CHECK(near(list->JointFrames[list->Instances[0].SkinFirst].Position.X, 2.0f));
		CHECK(near(list->JointFrames[list->Instances[1].SkinFirst].Position.X, 2.0f));
		CHECK(list->SkinPoses.size() == 1);
	}
	SECTION("not when a script writes it for every picture") {
		pose(1);
		ticks(1);
		(void)drawn(0.0f);
		pose(2);
		CHECK(near(drawn(0.5f), 2.0f));
		pose(3);
		ticks(1);
		CHECK(near(drawn(0.0f), 3.0f));
		pose(4);
		CHECK(near(drawn(0.5f), 4.0f));
		// The script stops, and what a tick writes is drawn between ticks again.
		ticks(1);
		(void)drawn(0.0f);
		(void)drawn(0.5f);
		pose(6);
		ticks(1);
		CHECK(near(drawn(0.5f), 5.0f));
	}
}

TEST_CASE("skinned rows are found again when bodies come and go", "[render][presentation][skinning]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("skinned-rows");
	store.SetResource(render::DrawList{});
	const ecs::Entity workspace = scene::InstallServices(store);
	const auto placed = [&] {
		const ecs::Entity part = scene::MakePart(store, scene::PartDesc{});
		REQUIRE(store.SetParent(part, workspace));
		return part;
	};
	const auto bone = [&](ecs::Entity part) {
		const ecs::Entity made = store.CreateInstance(scene::BoneClass(), "Root");
		REQUIRE(store.SetParent(made, part));
		scene::Bone row;
		row.Joint = 0;
		row.ParentJoint = scene::NO_JOINT;
		store.Set(made, row);
	};
	const std::array parts{placed(), placed(), placed()};
	for (const size_t rig : {0u, 2u})
		bone(parts[rig]);
	const auto wear = [&](size_t rig) { store.Set(parts[rig], scene::Skeleton{Name("rows.Rig"), 1, {}}); };
	constexpr size_t NONE = 3;
	const auto check = [&](size_t worn, const std::string &when) {
		// Twice in a tick, so the second takes the way that keeps the rows.
		for (const float alpha : {0.25f, 0.75f}) {
			INFO(when << ", alpha " << alpha);
			store.SetFrame(1.0f / 240.0f, alpha);
			(void)scene::ResolveBones(store);
			(void)scene::SyncRendered(store);
			render::CollectInstances(store);
			const auto *list = store.Resource<render::DrawList>();
			REQUIRE(list->Instances.size() == parts.size());
			CHECK(list->JointFrames.size() == (worn == NONE ? 0u : 1u));
			for (const scene::DrawInstance &row : list->Instances)
				CHECK(row.SkinCount == (worn != NONE && row.Source == parts[worn].Id ? 1u : 0u));
		}
	};
	wear(0);
	// Something moves on every tick, so no list is used twice.
	const auto tick = [&] {
		store.AdvanceTick(1.0f / 60.0f);
		const core::CFrame before = store.Get<scene::Transform>(parts[1])->Frame;
		store.Set(parts[1], scene::PreviousTransform{before});
		store.Set(parts[1], scene::Transform{before * core::CFrame(core::Vector3(1, 0, 0))});
	};
	check(0, "at first");
	tick();
	check(0, "beside a part that moves");
	// One goes and one comes in the same tick, so their number stays.
	tick();
	store.Remove<scene::Skeleton>(parts[0]);
	wear(2);
	check(2, "after a change of bodies");
	tick();
	check(2, "and after that");

	// The same in a world that stands still, where nothing but the skeletons
	// themselves can tell.
	store.Set(parts[1], scene::PreviousTransform{store.Get<scene::Transform>(parts[1])->Frame});
	check(2, "standing still");
	const auto rows = [&] { return store.Resource<render::DrawList>()->RowsRevision; };
	const uint64_t kept = rows();
	check(2, "still standing still");
	CHECK(rows() == kept);
	store.Remove<scene::Skeleton>(parts[2]);
	wear(0);
	check(0, "after a change of bodies in a still world");
	store.Remove<scene::Skeleton>(parts[0]);
	check(NONE, "with no body left");
	wear(2);
	check(2, "with a plain part rigged");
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

	// An update that cannot run leaves the last working frame, at the revision it had.
	const auto working = renderer.ResolvePipelineIdentity(Name("cinematic#17"));
	REQUIRE(working.has_value());
	engine::graph::PipelineDocument broken = engine::graph::DefaultPbrDocument();
	broken.Record(
		{.Kind = engine::graph::EditKind::AddNode, .Name = Name("glow"), .NodeKind = Name("composite")}
	);
	broken.Record(
		{.Kind = engine::graph::EditKind::Set, .Key = Name("graph"), .Value = "game.never-authored"}
	);
	REQUIRE(replacement.Set(Name("cinematic"), broken));
	REQUIRE(replacement.Set(Name("spare"), engine::graph::DefaultPbrDocument()));
	CHECK(
		engine::render::InstallWorldPipeline(replacement, renderer, 17, Name("cinematic")) ==
		Name("cinematic#17")
	);
	CHECK(renderer.Pipelines() == std::vector<Name>{Name("cinematic#17")});
	CHECK(renderer.ResolvePipelineIdentity(Name("cinematic#17"))->Revision == working->Revision);

	// The same broken profile with nothing installed falls through to one that runs.
	CHECK(
		engine::render::InstallWorldPipeline(replacement, renderer, 18, Name("cinematic")) == Name("spare#18")
	);
	// And a good update takes its place.
	REQUIRE(replacement.Set(Name("cinematic"), engine::graph::DefaultPbrDocument()));
	CHECK(
		engine::render::InstallWorldPipeline(replacement, renderer, 17, Name("cinematic")) ==
		Name("cinematic#17")
	);
	CHECK(renderer.ResolvePipelineIdentity(Name("cinematic#17"))->Revision != working->Revision);
}

TEST_CASE("a world that asks for an unknown rendering profile is told so", "[render][pipeline]") {
	std::vector<std::string> warnings;
	const auto sink = std::make_shared<spdlog::sinks::callback_sink_mt>([&](const auto &entry) {
		if (entry.level == spdlog::level::warn)
			warnings.emplace_back(entry.payload.data(), entry.payload.size());
	});
	engine::core::Log::Logger().sinks().push_back(sink);
	const auto told = [&](std::string_view what) {
		return std::ranges::any_of(warnings, [&](const std::string &line) {
			return line.find(what) != std::string::npos;
		});
	};
	engine::graph::PipelineSet own;
	REQUIRE(own.Set(Name("main"), engine::graph::DefaultPbrDocument()));
	engine::render::Renderer renderer;

	// One of the game's, one of the engine's, and the setting a world starts with.
	CHECK(engine::render::InstallWorldPipeline(own, renderer, 21, Name("main")) == Name("main#21"));
	CHECK(
		engine::render::InstallWorldPipeline(own, renderer, 21, Name("RayTracedQuality")) ==
		Name("RayTracedQuality#21")
	);
	CHECK(engine::render::InstallWorldPipeline(own, renderer, 21, Name("DefaultPBR")) == Name("main#21"));
	CHECK_FALSE(told("no rendering profile"));

	// The game's first frame stands in, and DefaultPBR where the game has none.
	CHECK(
		engine::render::InstallWorldPipeline(own, renderer, 21, Name("Ray Traced Fast")) == Name("main#21")
	);
	CHECK(told("no rendering profile is called 'Ray Traced Fast'"));
	CHECK(told("world 21 is drawn with 'main'"));
	CHECK(
		engine::render::InstallWorldPipeline({}, renderer, 22, Name("Ray Traced Fast")) ==
		Name("DefaultPBR#22")
	);
	CHECK(told("world 22 is drawn with 'DefaultPBR'"));
	std::erase(engine::core::Log::Logger().sinks(), sink);
}

TEST_CASE("the rows are signed only while nothing else of the picture moved", "[render][presentation]") {
	using namespace engine;
	std::array instances{scene::DrawInstance{}, scene::DrawInstance{}};
	render::View view;
	view.Instances = instances;
	uint64_t last = 0;
	const auto signature = [&] {
		render::ScenePresentationState state;
		state.LastBesideRows = &last;
		return render::ScenePresentationSignaturesOf(view, state).Objects;
	};
	const auto first = signature();
	const auto still = signature();
	CHECK(first != still);
	CHECK(signature() == still);

	// A row that moves under a still camera is seen, and seen again when it goes back.
	const auto held = instances[1];
	instances[1].Frame.Position.X += 1.0f;
	CHECK(signature() != still);
	instances[1] = held;
	CHECK(signature() == still);

	// No two pictures of a moving camera are the same one, and the first where it
	// stands again counts as another too.
	view.CameraFrame.Position.X = 1.0f;
	const auto moving = signature();
	view.CameraFrame.Position.X = 2.0f;
	const auto further = signature();
	CHECK(moving != still);
	CHECK(further != moving);
	const auto stands = signature();
	CHECK(stands != further);
	CHECK(signature() == stands);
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

	// Owner bindings change which same-name resources are drawn.
	view.ContentOwner = Name("second-assets");
	CHECK(signature() != initial);
	view.ContentOwner = Name("first-assets");
	CHECK(signature() == initial);
	owners[0].Owner = Name("replacement-foreign-assets");
	CHECK(signature() != initial);
	owners[0].Owner = Name("foreign-assets");
	owners[0].World = Name("another-foreign-world");
	CHECK(signature() != initial);
	owners[0].World = Name("foreign-world");
	REQUIRE(signature() == initial);

	// Inactive lens overrides do not animate an otherwise unchanged scene.
	view.LensTimeSeconds = 5;
	view.LensPrograms = 18;
	view.LensContentOwner = Name("unused-lenses");
	CHECK(signature() == initial);
	view.LensTimeSeconds = 6;
	CHECK(signature() == initial);
	view.LensPrograms = 0;
	view.LensContentOwner = {};

	// An owner change invalidates each resident world layer.
	{
		const std::array particles{render::ParticleBatch{}};
		const std::array surfaces{render::SurfaceView{}};
		render::View layered = view;
		render::ScenePresentationState sky;
		layered.Particles = particles;
		layered.Surfaces = surfaces;
		sky.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Textures;
		sky.Lighting.EnvironmentState.Textures.Front = Name("owner-sky");
		const auto before = render::ScenePresentationSignaturesOf(layered, sky);
		const auto visibility = render::ParticleVisibilitySignature(layered);
		layered.ContentOwner = Name("second-assets");
		const auto after = render::ScenePresentationSignaturesOf(layered, sky);
		CHECK(after.Objects != before.Objects);
		CHECK(after.Environment != before.Environment);
		CHECK(after.Particles != before.Particles);
		CHECK(after.Portals != before.Portals);
		CHECK(render::ParticleVisibilitySignature(layered) != visibility);
	}

	// Active lenses include captured time and effective program selection.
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

TEST_CASE(
	"the environment layer and its signature follow only enabled selected providers",
	"[render][presentation][cache]"
) {
	using engine::render::EnvironmentLayerPresent;
	using engine::render::ScenePresentationSignature;
	engine::scene::DrawInstance instance;
	const std::array instances{instance};
	engine::render::View drawn;
	drawn.Instances = instances;
	const engine::render::View view;
	engine::render::ScenePresentationState state;
	auto &environment = state.Lighting.EnvironmentState;
	const uint64_t original = ScenePresentationSignature(view, state);

	// Empty Lighting has no retained environment layer, and ambient light is an
	// object cause rather than an environment one.
	CHECK_FALSE(EnvironmentLayerPresent(state.Lighting));
	CHECK(engine::render::ScenePresentationSignaturesOf(drawn, state).Environment == 0);
	state.Lighting.Ambient.R = 0.75f;
	const auto ambient = engine::render::ScenePresentationSignaturesOf(drawn, state);
	CHECK(ambient.Environment == 0);
	CHECK(ambient.Objects != engine::render::ScenePresentationSignaturesOf(drawn, {}).Objects);
	state = {};

	// Cloud and air values without their provider selected sign nothing.
	environment.CloudLayer.Cover = 0.9f;
	environment.Air.Density = 0.8f;
	CHECK(ScenePresentationSignature(view, state) == original);
	environment.HasAtmosphere = true;
	CHECK(EnvironmentLayerPresent(state.Lighting));
	CHECK(ScenePresentationSignature(view, state) != original);
	// Turning the environment on changes only its own cause.
	const auto objectsOnly = engine::render::ScenePresentationSignaturesOf(view, {});
	const auto withAtmosphere = engine::render::ScenePresentationSignaturesOf(view, state);
	CHECK(withAtmosphere.Objects == objectsOnly.Objects);
	CHECK(withAtmosphere.Particles == objectsOnly.Particles);
	CHECK(withAtmosphere.Environment != objectsOnly.Environment);
	CHECK(withAtmosphere.Portals == objectsOnly.Portals);

	// A texture sky needs both the selection and a texture.
	state = {};
	environment.Textures.Front = Name("unused.atex");
	CHECK(ScenePresentationSignature(view, state) == original);
	environment.Skybox = engine::scene::SkyboxSource::Textures;
	CHECK(EnvironmentLayerPresent(state.Lighting));
	CHECK(ScenePresentationSignature(view, state) != original);
	environment.Textures.Front = {};
	CHECK_FALSE(EnvironmentLayerPresent(state.Lighting));
	environment.Textures.Front = Name("unused.atex");
	environment.Textures.Enabled = false;
	const uint64_t disabled = ScenePresentationSignature(view, state);
	environment.Textures.Front = Name("still-unused.atex");
	CHECK(ScenePresentationSignature(view, state) == disabled);

	// A disabled procedural atmosphere ignores its shader choice.
	state = {};
	environment.HasAtmosphere = true;
	environment.HasAtmosphereCompute = true;
	environment.AirCompute.Enabled = false;
	CHECK_FALSE(EnvironmentLayerPresent(state.Lighting));
	const uint64_t authoredAtmosphere = ScenePresentationSignature(view, state);
	environment.AirCompute.Shader = engine::scene::AtmosphereProceduralShader::Alien;
	CHECK(ScenePresentationSignature(view, state) == authoredAtmosphere);
	environment.AirCompute.Enabled = true;
	CHECK(ScenePresentationSignature(view, state) != authoredAtmosphere);

	// Disabled clouds ignore their volume shader.
	state = {};
	environment.HasClouds = true;
	environment.CloudLayer.Enabled = false;
	CHECK_FALSE(EnvironmentLayerPresent(state.Lighting));
	const uint64_t authoredClouds = ScenePresentationSignature(view, state);
	environment.CloudVolume.Shader = engine::scene::CloudComputeShader::Voxel;
	CHECK(ScenePresentationSignature(view, state) == authoredClouds);
	environment.CloudLayer.Enabled = true;
	CHECK(EnvironmentLayerPresent(state.Lighting));
	CHECK(ScenePresentationSignature(view, state) != authoredClouds);
}

TEST_CASE(
	"a view of ribbons alone signs its camera, and only a graded ribbon follows the clock",
	"[render][presentation][cache]"
) {
	using namespace engine;
	render::View view;
	const auto empty = render::ScenePresentationSignature(view, {});
	CHECK_FALSE(render::RibbonsFollowClock(view));

	// A beam, two images on faces and a weather ribbon behind them.
	std::array<effects::RibbonRun, 4> runs;
	view.RibbonRuns = runs;
	const auto still = render::ScenePresentationSignature(view, {});
	CHECK(still != empty);
	// A pool that steps with nothing in it is no other picture.
	view.ParticleRevision++;
	CHECK(render::ScenePresentationSignature(view, {}) == still);
	view.CameraFrame.Position.X = 3.0f;
	CHECK(render::ScenePresentationSignature(view, {}) != still);

	effects::FaceImageStretch faces;
	faces.FirstRun = 1;
	faces.Runs = 2;
	for (const bool told : {true, false}) {
		view.RibbonFaces = told ? &faces : nullptr;
		CHECK_FALSE(render::RibbonsFollowClock(view));
		for (const size_t graded : {size_t{0}, size_t{3}}) {
			runs[graded].Effect = scene::SurfaceEffect::NightVision;
			CHECK(render::RibbonsFollowClock(view));
			runs[graded].Effect = scene::SurfaceEffect::None;
		}
	}
}

TEST_CASE(
	"particle signatures follow resident and device input, time and camera, apart from other causes",
	"[render][presentation][cache]"
) {
	using namespace engine;
	render::View view;
	effects::EmitterBlock block;
	render::ParticleBatch batch;
	batch.Block = &block;
	const std::array particlesInView{batch};
	const auto original = render::ScenePresentationSignaturesOf(view, {});

	// Resident particles change only the particle cause.
	view.Particles = particlesInView;
	view.ParticleRevision++;
	const auto particles = render::ScenePresentationSignaturesOf(view, {});
	CHECK(particles.Objects == original.Objects);
	CHECK(particles.Particles != original.Particles);
	CHECK(particles.Environment == original.Environment);
	CHECK(particles.Portals == original.Portals);

	// Visibility ignores simulation time but notices the camera and residency.
	const uint64_t visible = render::ParticleVisibilitySignature(view);
	view.ParticleRevision++;
	CHECK(render::ParticleVisibilitySignature(view) == visible);
	view.CameraFrame.Position.X = 1.0f;
	CHECK(render::ParticleVisibilitySignature(view) != visible);
	view.CameraFrame.Position.X = 0.0f;
	view.ParticleResidentRevision++;
	CHECK(render::ParticleVisibilitySignature(view) != visible);

	// A device field signs its spawn samples, flow, simulation time and camera.
	view = {};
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
	engine::render::SurfaceView surface;
	view.Surfaces = std::span(&surface, 1);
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
	"request mirrors derive slots without an active camera or authored camera mutations",
	"[render][presentation][surface-slots]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	ecs::Store store("request-mirrors");
	const auto workspace = scene::InstallServices(store);
	store.RemoveResource<scene::ActiveCamera>();
	const auto cameraClass = ecs::Classes::Find(Name("SurfaceCamera"));
	// One that shows nothing before the first mirror and one between the two: it has no face.
	const auto faceless = [&] {
		REQUIRE(store.SetParent(store.CreateInstance(cameraClass, "Faceless"), workspace));
	};
	std::array<ecs::Entity, 2> cameras, panes;
	for (size_t index = 0; index < cameras.size(); ++index) {
		faceless();
		scene::PartDesc part;
		part.Frame.Position = {float(index) * 4, 0, -4};
		part.Size = {2, 2, .1f};
		panes[index] = scene::MakePart(store, part);
		REQUIRE(store.SetParent(panes[index], workspace));
		cameras[index] = store.CreateInstance(cameraClass, "Mirror");
		REQUIRE(store.SetParent(cameras[index], panes[index]));
		auto surface = *store.Get<scene::SurfaceCamera>(cameras[index]);
		surface.Surface = -1;
		store.Set(cameras[index], surface);
	}
	render::View viewer;
	viewer.CameraFrame.Position = {0, 0, 2};
	viewer.VisibilityFrame = core::CFrame(core::Vector3{0, 0, 6});
	std::vector<render::SurfaceView> surfaces;
	REQUIRE(render::CollectSurfaceViews(store, surfaces, &viewer) == 2);
	CHECK(surfaces[0].Index == 0);
	CHECK(surfaces[1].Index == 1);
	CHECK(surfaces[0].PaneCentre.X == 0.0f);
	CHECK(surfaces[1].PaneCentre.X == 4.0f);
	const std::array<core::CFrame, 2> lockedFrames{surfaces[0].Frame, surfaces[1].Frame};
	CHECK(viewer.CameraFrame.Position == core::Vector3{0, 0, 2});

	viewer.VisibilityFrame.reset();
	REQUIRE(render::CollectSurfaceViews(store, surfaces, &viewer) == 2);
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
	REQUIRE(store.SetParent(pane, workspace));
	const auto cameraClass = ecs::Classes::Find(core::Name("SurfaceCamera"));
	const auto first = store.CreateInstance(cameraClass, "First");
	const auto second = store.CreateInstance(cameraClass, "Second");
	REQUIRE(store.SetParent(first, pane));
	REQUIRE(store.SetParent(second, pane));
	for (const auto camera : {first, second}) {
		auto surface = *store.Get<scene::SurfaceCamera>(camera);
		surface.Surface = -1;
		store.Set(camera, surface);
	}
	std::vector<scene::SurfaceSlot> slots;
	REQUIRE(scene::GatherSurfaceSlots(store, slots) == 2);
	REQUIRE(slots[0].Camera == first);
	REQUIRE(slots[1].Camera == second);
	CHECK(slots[0].Index != slots[1].Index);
	CHECK(slots[0].Index >= 0);
	CHECK(slots[1].Index >= 0);
	std::array<scene::DrawInstance, 3> instances{};
	for (auto &instance : instances) {
		instance.Source = pane.Id;
		instance.Surface = -1;
	}
	instances[1].SourceWorld = core::Name("foreign-owner");
	instances[2].SourceWorld = core::Name("request-slot-map");
	render::ApplySurfaceSlots(instances, slots, core::Name("request-slot-map"));
	CHECK(instances[0].Surface == 1);
	CHECK(instances[1].Surface == -1);
	CHECK(instances[2].Surface == 1);
	CHECK(store.Get<scene::SurfaceCamera>(first)->Surface == -1);
	CHECK(store.Get<scene::SurfaceCamera>(second)->Surface == -1);
}

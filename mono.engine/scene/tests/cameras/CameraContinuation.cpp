#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <limits>

TEST_SUITE_ID("engine.scene.cameracontinuation")
TEST_DEPENDS("engine.scene.controls")
TEST_DEPENDS("engine.scene.characters")

using namespace engine;
using core::CFrame;
using core::Vector3;

namespace {
	struct Viewer {
		ecs::Store World{"camera-continuation"};
		ecs::Entity Root, Humanoid, Eye;
		Viewer() {
			scene::RegisterSceneClasses();
			scene::InstallServices(World);
			const auto model = scene::MakeCharacter(World, scene::CharacterDesc{});
			const auto rig = *World.Get<scene::Character>(model);
			Root = rig.Root;
			Humanoid = rig.Humanoid;
			Eye = World.CreateInstance(scene::CameraClass(), "Eye");
			World.Set(Eye, scene::CameraSubject{.Target = Humanoid, .Automatic = false});
			World.SetResource(scene::ActiveCamera{Eye});
			World.SetResource(scene::InputState{});
			Stand(CFrame(Vector3{2, 3, -4}));
		}

		// Puts the root somewhere with nothing left to blend from.
		void Stand(const CFrame &frame) {
			World.Set(Root, scene::Transform{frame});
			World.Set(Root, scene::PreviousTransform{frame});
		}
	};

	void CheckPose(const CFrame &actual, const CFrame &expected) {
		CHECK((actual.Position - expected.Position).Magnitude() < 0.0002f);
		CHECK((actual.LookVector() - expected.LookVector()).Magnitude() < 0.00002f);
		CHECK((actual.UpVector() - expected.UpVector()).Magnitude() < 0.00002f);
		CHECK((actual.RightVector() - expected.RightVector()).Magnitude() < 0.00002f);
	}
}

TEST_CASE(
	"a humanoid camera retains its pose, lens and type through a copied continuation",
	"[scene][camera-continuation]"
) {
	for (const auto type : {scene::CameraType::Custom, scene::CameraType::Scriptable}) {
		for (float scale : {0.25f, 1.0f, 3.0f}) {
			INFO("type=" << static_cast<int>(type) << " scale=" << scale);
			Viewer source, destination;
			source.World.GetMutable<scene::CameraSubject>(source.Eye)->Automatic =
				type == scene::CameraType::Custom;
			REQUIRE_FALSE(source.World.Has<scene::Transform>(source.Humanoid));
			source.World.GetMutable<scene::Camera>(source.Eye)->Type = type;
			source.World.GetMutable<scene::Camera>(source.Eye)->Projection =
				scene::CameraProjection::Orthographic;
			source.World.GetMutable<scene::Camera>(source.Eye)->HideTags = 0b100;
			destination.World.GetMutable<scene::Camera>(destination.Eye)->HideTags = 0b1;
			source.World.Set(
				source.Eye, scene::Transform{CFrame(Vector3{11, 12, 13}) * CFrame::Angles(0.7f, -1.2f, 0.9f)}
			);
			const CFrame before = source.World.Get<scene::Transform>(source.Eye)->Frame;
			const Vector3 sourceRoot = source.World.Get<scene::Transform>(source.Root)->Frame.Position;
			scene::PortalTransform seam{
				CFrame(Vector3{43, -11, 29}) * CFrame::Angles(1.1f, -0.8f, 1.3f), {4, -2, 7}, scale
			};
			auto captured = scene::CaptureCameraContinuation(source.World);
			REQUIRE(captured);
			REQUIRE(scene::MapCameraContinuation(*captured, seam));
			destination.Stand(seam.Place(CFrame(sourceRoot)));
			REQUIRE(
				scene::ApplyCameraContinuation(
					destination.World, destination.Eye, destination.Humanoid, *captured
				)
			);
			CHECK(
				destination.World.Get<scene::CameraSubject>(destination.Eye)->Automatic == captured->Automatic
			);
			CHECK(scene::CameraSubjectRoot(destination.World, destination.Eye) == destination.Root);
			CheckPose(destination.World.Get<scene::Transform>(destination.Eye)->Frame, seam.Place(before));
			CHECK(destination.World.Get<scene::Camera>(destination.Eye)->Type == type);
			CHECK(
				captured->Lens.NearPlane ==
				Catch::Approx(source.World.Get<scene::Camera>(source.Eye)->NearPlane * scale)
			);
			// The picture is as wide on the far side as the seam makes everything, and a
			// tag's bit stays in the world that named it.
			const scene::Camera &arrived = *destination.World.Get<scene::Camera>(destination.Eye);
			CHECK(arrived.Projection == scene::CameraProjection::Orthographic);
			CHECK(
				arrived.OrthographicSize ==
				Catch::Approx(source.World.Get<scene::Camera>(source.Eye)->OrthographicSize * scale)
			);
			CHECK(arrived.HideTags == 0b1);
		}
	}
}

TEST_CASE(
	"a carried camera keeps its arm behind a body that walked on, until its script takes it",
	"[scene][camera-continuation]"
) {
	Viewer source, destination;
	const Vector3 arm{1, 4, 11};
	const Vector3 from = source.World.Get<scene::Transform>(source.Root)->Frame.Position;
	source.World.Set(source.Eye, scene::Transform{CFrame(from + arm)});
	const auto captured = scene::CaptureCameraContinuation(source.World);
	REQUIRE(captured);
	REQUIRE(captured->Arm);

	const auto eye = [&] { return destination.World.Get<scene::Transform>(destination.Eye)->Frame.Position; };
	const auto walk = [&](Vector3 to) { destination.Stand(CFrame(to)); };
	const auto apart = [](Vector3 left, Vector3 right) { return (left - right).Magnitude(); };
	// The body walked on while its copy was on the way, and again before any
	// camera script ran.
	walk({5, 3, -20});
	REQUIRE(
		scene::ApplyCameraContinuation(destination.World, destination.Eye, destination.Humanoid, *captured)
	);
	CHECK(apart(eye(), Vector3{5, 3, -20} + arm) < 1e-4f);
	walk({5, 3, -24});
	scene::FollowCarriedCamera(destination.World);
	CHECK(apart(eye(), Vector3{5, 3, -24} + arm) < 1e-4f);

	// An arm folded through a mouth is read straight, and handed over straight.
	const CFrame straight = destination.World.Get<scene::Transform>(destination.Eye)->Frame;
	const CFrame folded(Vector3{90, 0, 0});
	destination.World.Set(destination.Eye, scene::Transform{folded});
	destination.World.Set(
		destination.Eye,
		scene::WormholeTraveller{folded, straight, CFrame(straight.Position - arm), false, true}
	);
	CHECK(apart(scene::OwnerPoseOf(destination.World, destination.Eye).Position, straight.Position) == 0.0f);
	// Its arm is from where the body stood when it was placed.
	walk({5, 3, -26});
	const auto handed = scene::CaptureCameraContinuation(destination.World);
	REQUIRE(handed);
	CHECK(apart(handed->Frame.Position, straight.Position) == 0.0f);
	CHECK(apart(*handed->Arm, arm) < 1e-4f);

	// A script's own pose ends it.
	destination.World.Set(destination.Eye, scene::Transform{CFrame(Vector3{0, 50, 0})});
	scene::FollowCarriedCamera(destination.World);
	walk({5, 3, -30});
	scene::FollowCarriedCamera(destination.World);
	CHECK(apart(eye(), {0, 50, 0}) == 0.0f);
}

TEST_CASE("a replica can select a humanoid on its local camera", "[scene][camera-continuation]") {
	Viewer viewer;
	const auto camera = viewer.World.CreatePredictedInstance(scene::CameraClass(), "LocalEye");
	const auto surface =
		viewer.World.CreateInstance(ecs::Classes::Find(core::Name("SurfaceCamera")), "AuthoredSurface");
	viewer.World.SetAdoptOnly(true);
	const core::Name subject("CameraSubject");
	CHECK_FALSE(viewer.World.SetProperty(surface, subject, &viewer.Humanoid, sizeof(viewer.Humanoid)));
	CHECK(viewer.World.Get<scene::CameraSubject>(surface)->Target == ecs::NULL_ENTITY);
	REQUIRE(viewer.World.SetProperty(viewer.Eye, subject, &viewer.Humanoid, sizeof(viewer.Humanoid)));
	REQUIRE(viewer.World.SetProperty(camera, subject, &viewer.Humanoid, sizeof(viewer.Humanoid)));
	CHECK(scene::CameraSubjectRoot(viewer.World, camera) == viewer.Root);
	CHECK_FALSE(viewer.World.Get<scene::CameraSubject>(camera)->Automatic);
	const auto invalid = viewer.World.CreatePredicted();
	CHECK_FALSE(viewer.World.SetProperty(camera, subject, &invalid, sizeof(invalid)));
	CHECK(viewer.World.Get<scene::CameraSubject>(camera)->Target == viewer.Humanoid);
	viewer.World.Destroy(viewer.Humanoid);
	ecs::Entity visible = viewer.Humanoid;
	REQUIRE(viewer.World.GetProperty(camera, subject, &visible, sizeof(visible)));
	CHECK(visible == ecs::NULL_ENTITY);
	CHECK(viewer.World.Get<scene::CameraSubject>(camera)->Target == viewer.Humanoid);
	const auto empty = ecs::NULL_ENTITY;
	REQUIRE(viewer.World.SetProperty(camera, subject, &empty, sizeof(empty)));
	CHECK(viewer.World.Get<scene::CameraSubject>(camera)->Target == ecs::NULL_ENTITY);
	CHECK_FALSE(viewer.World.Get<scene::CameraSubject>(camera)->Automatic);
}

TEST_CASE(
	"an explicitly cleared camera subject survives a copied continuation", "[scene][camera-continuation]"
) {
	Viewer source, destination;
	source.World.Set(source.Eye, scene::CameraSubject{.Target = ecs::NULL_ENTITY, .Automatic = false});
	auto captured = scene::CaptureCameraContinuation(source.World);
	REQUIRE(captured);
	const scene::PortalTransform seam{CFrame(Vector3{20, 10, 5}) * CFrame::Angles(.3f, -.4f, .2f), {}, 2};
	REQUIRE(scene::MapCameraContinuation(*captured, seam));
	REQUIRE(
		scene::ApplyCameraContinuation(destination.World, destination.Eye, destination.Humanoid, *captured)
	);
	CHECK(destination.World.Get<scene::CameraSubject>(destination.Eye)->Target == ecs::NULL_ENTITY);
	CHECK_FALSE(destination.World.Get<scene::CameraSubject>(destination.Eye)->Automatic);
	CheckPose(destination.World.Get<scene::Transform>(destination.Eye)->Frame, captured->Frame);
	REQUIRE(
		scene::ApplyCameraContinuation(destination.World, destination.Eye, destination.Humanoid, *captured)
	);
	auto inconsistent = *captured;
	inconsistent.Automatic = true;
	CHECK_FALSE(
		scene::ApplyCameraContinuation(destination.World, destination.Eye, destination.Humanoid, inconsistent)
	);
	CheckPose(destination.World.Get<scene::Transform>(destination.Eye)->Frame, captured->Frame);
	destination.World.GetMutable<scene::Humanoid>(destination.Humanoid)->RootPart = ecs::NULL_ENTITY;
	CHECK(
		scene::ApplyCameraContinuation(destination.World, destination.Eye, destination.Humanoid, *captured)
	);
}

TEST_CASE(
	"camera continuation refuses invalid maps and missing destination roots without mutation",
	"[scene][camera-continuation]"
) {
	Viewer source, destination;
	const auto captured = scene::CaptureCameraContinuation(source.World);
	REQUIRE(captured);
	for (float scale : {0.0f, -1.0f, std::numeric_limits<float>::infinity()}) {
		auto value = *captured;
		scene::PortalTransform seam;
		seam.Scale = scale;
		CHECK_FALSE(scene::MapCameraContinuation(value, seam));
		CheckPose(value.Frame, captured->Frame);
	}
	const CFrame previous = destination.World.Get<scene::Transform>(destination.Eye)->Frame;
	destination.World.GetMutable<scene::Humanoid>(destination.Humanoid)->RootPart = ecs::NULL_ENTITY;
	CHECK_FALSE(
		scene::ApplyCameraContinuation(destination.World, destination.Eye, destination.Humanoid, *captured)
	);
	CheckPose(destination.World.Get<scene::Transform>(destination.Eye)->Frame, previous);
}

TEST_CASE(
	"a retained camera character carries its presented pose without another simulated body",
	"[scene][camera-continuation][camera-hold]"
) {
	for (int retirement = 0; retirement < 6; ++retirement) {
		CAPTURE(retirement);
		scene::RegisterSceneClasses();
		ecs::Store authority{"camera-authority"};
		scene::InstallServices(authority);
		const auto player = scene::AddPlayer(authority, "viewer", false, 91);
		const auto model = scene::LoadCharacter(authority, player);
		const auto source = *authority.Get<scene::Character>(model);
		core::ByteWriter initial;
		REQUIRE(authority.Save(initial));
		ecs::Store replica{"camera-replica"};
		core::ByteReader joining(initial.Bytes());
		REQUIRE(replica.Apply(joining, ecs::ApplyMode::Authoritative));
		replica.SetAdoptOnly(true);
		const auto camera = replica.CreatePredictedInstance(scene::CameraClass(), "viewer");
		replica.Set(camera, scene::CameraSubject{.Target = source.Humanoid, .Automatic = false});
		replica.SetResource(scene::ActiveCamera{camera});
		replica.SetResource(scene::LocalPlayer{player});
		CHECK(scene::CameraSubjectRoot(replica, camera) == source.Root);
		const auto visuals = replica.CountMatching<scene::Visual>();
		const auto colliders = replica.CountMatching<scene::Collider>();
		const CFrame presented{Vector3{2, 2.5f, -4}};
		REQUIRE(scene::PrepareCameraCharacterHold(replica, player, presented));
		const auto held = *replica.Resource<scene::CameraCharacterHold>();
		REQUIRE_FALSE(scene::ActivateCameraCharacterHold(replica));
		REQUIRE(replica.CountMatching<scene::Visual>() == visuals);
		REQUIRE(replica.CountMatching<scene::Collider>() == colliders);
		REQUIRE_FALSE(replica.Has<scene::RigidBody>(held.Root));
		REQUIRE_FALSE(replica.Has<scene::Simulated>(held.Root));
		REQUIRE_FALSE(replica.Has<scene::Motion>(held.Root));
		REQUIRE(scene::PrepareCameraCharacterHold(replica, player, presented));
		REQUIRE(replica.Resource<scene::CameraCharacterHold>()->Root == held.Root);
		scene::DrawInstance bodyRow;
		bodyRow.Source = source.Root.Id;
		bodyRow.Rig = source.Root.Id;
		bodyRow.Frame = presented * CFrame(Vector3{0, 1, 0});
		bodyRow.SkinFirst = 1;
		bodyRow.SkinCount = 1;
		bodyRow.Mesh = core::Name("retained.mesh");
		std::vector<scene::DrawInstance> rows{bodyRow};
		std::vector<CFrame> joints{CFrame{}, CFrame(Vector3{1, 2, 3})};
		REQUIRE(scene::ContinueCameraBodyPose(replica, presented, rows, joints));
		REQUIRE(replica.Resource<scene::CameraBodyPose>()->Rows.size() == 1);
		auto invalidRows = rows;
		invalidRows[0].SkinFirst = static_cast<uint32_t>(joints.size() + 1);
		CHECK_FALSE(scene::ContinueCameraBodyPose(replica, presented, invalidRows, joints));
		std::vector<scene::DrawInstance> oversizedRows(257, bodyRow);
		CHECK_FALSE(scene::ContinueCameraBodyPose(replica, presented, oversizedRows, joints));
		REQUIRE(replica.Resource<scene::CameraBodyPose>()->Rows.size() == 1);
		if (retirement == 0) replica.DestroyInstance(source.Root);
		if (retirement == 1) replica.DestroyInstance(source.Humanoid);
		if (retirement == 2) replica.DestroyInstance(player);
		if (retirement == 3) replica.Remove<scene::PlayerCharacters>(player);
		if (retirement == 5) replica.DestroyInstance(model);
		if (retirement == 4) {
			REQUIRE(scene::RemoveCharacter(authority, player));
			authority.DestroyInstance(player);
			core::ByteWriter snapshot;
			REQUIRE(authority.Save(snapshot));
			core::ByteReader replacing(snapshot.Bytes());
			// Replication keeps the viewer's active camera when replacing authority state.
			REQUIRE(replica.Apply(
				replacing,
				ecs::ApplyMode::Authoritative,
				ecs::ApplyClock::RestoreSnapshot,
				[](ecs::ComponentId id) { return id != ecs::Components::Of<scene::ActiveCamera>(); }
			));
		}
		REQUIRE(scene::ActivateCameraCharacterHold(replica));
		CHECK(scene::CameraSubjectRoot(replica, camera) == held.Root);
		const auto moved = CFrame(Vector3{5, 3, -8}) * CFrame::Angles(0, .5f, 0);
		rows.clear();
		joints.assign(2, CFrame{});
		REQUIRE(scene::ContinueCameraBodyPose(replica, moved, rows, joints));
		REQUIRE(rows.size() == 1);
		CheckPose(rows[0].Frame, moved * CFrame(Vector3{0, 1, 0}));
		CHECK(rows[0].Mesh == bodyRow.Mesh);
		CHECK(rows[0].Rig == source.Root.Id);
		CHECK(rows[0].SkinFirst == 2);
		REQUIRE(joints.size() == 3);
		CheckPose(joints[2], CFrame(Vector3{1, 2, 3}));
		core::ByteWriter savedPose;
		REQUIRE(replica.Save(savedPose));
		ecs::Store restored{"restored-pose"};
		core::ByteReader poseReader(savedPose.Bytes());
		REQUIRE(restored.Load(poseReader));
		REQUIRE(restored.Resource<scene::CameraBodyPose>());
		CHECK(restored.Resource<scene::CameraBodyPose>()->Rows.empty());
		CHECK(replica.Resource<scene::LocalPlayer>()->Instance == held.Player);
		CHECK(scene::CharacterOf(replica, held.Player) == held.Model);
		CHECK(scene::PlayerOf(replica, held.Model) == held.Player);
		CHECK(replica.Get<scene::Humanoid>(held.Humanoid)->RootPart == held.Root);
		CHECK(replica.Get<scene::CameraSubject>(camera)->Target == held.Humanoid);
		CHECK_FALSE(replica.Get<scene::CameraSubject>(camera)->Automatic);
		scene::ReleaseCameraCharacterHold(replica);
		CHECK_FALSE(replica.Alive(held.Player));
		CHECK_FALSE(replica.Alive(held.Model));
		CHECK_FALSE(replica.Alive(held.Root));
		CHECK_FALSE(replica.Alive(held.Humanoid));
		CHECK_FALSE(replica.HasResource<scene::CameraCharacterHold>());
		CHECK_FALSE(replica.HasResource<scene::CameraBodyPose>());
	}
}

TEST_CASE(
	"retained camera cleanup respects a newer explicit selection", "[scene][camera-continuation][camera-hold]"
) {
	for (int selection = 0; selection < 6; ++selection) {
		CAPTURE(selection);
		Viewer viewer;
		const auto player = scene::AddPlayer(viewer.World, "viewer", false, 91);
		const auto model = scene::LoadCharacter(viewer.World, player);
		const auto rig = *viewer.World.Get<scene::Character>(model);
		const auto camera = viewer.World.CreatePredictedInstance(scene::CameraClass(), "local camera");
		viewer.World.Set(camera, scene::CameraSubject{.Target = rig.Humanoid, .Automatic = false});
		viewer.World.SetResource(scene::ActiveCamera{camera});
		viewer.World.SetResource(scene::LocalPlayer{player});
		viewer.World.SetAdoptOnly(true);
		const auto target = selection % 3 == 0 ? viewer.Humanoid : ecs::NULL_ENTITY;
		if (selection >= 3)
			viewer.World.Set(camera, scene::CameraSubject{.Target = target, .Automatic = false});
		REQUIRE(scene::PrepareCameraCharacterHold(viewer.World, player, CFrame{}));
		viewer.World.Set(camera, scene::CameraSubject{.Target = target, .Automatic = false});
		if (selection % 3 == 2) {
			viewer.World.SetResource(scene::ActiveCamera{viewer.Eye});
			viewer.World.GetMutable<scene::Camera>(viewer.Eye)->Type = scene::CameraType::Scriptable;
		}
		viewer.World.DestroyInstance(rig.Root);
		REQUIRE(scene::ActivateCameraCharacterHold(viewer.World));
		CHECK(viewer.World.Get<scene::CameraSubject>(camera)->Target == target);
		scene::ReleaseCameraCharacterHold(viewer.World);
		CHECK(viewer.World.Get<scene::CameraSubject>(camera)->Target == target);
		CHECK(
			viewer.World.Resource<scene::ActiveCamera>()->Entity == (selection % 3 == 2 ? viewer.Eye : camera)
		);
		if (selection % 3 == 2)
			CHECK(viewer.World.Get<scene::Camera>(viewer.Eye)->Type == scene::CameraType::Scriptable);
	}
}

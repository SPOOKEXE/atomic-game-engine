#include "portal/PortalImageBudget.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/portal/PortalGeometryDraw.hpp>
#include <engine/render/portal/PortalImageDemand.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/ext/matrix_clip_space.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <numbers>

TEST_SUITE_ID("engine.render.portalimagedemand")
TEST_DEPENDS("engine.scene.surfacecameras")
TEST_DEPENDS("engine.render.portalexchange")

TEST_CASE("nested portal budgets split the pixels evenly between children", "[render][portal-demand]") {
	using namespace engine::render;
	std::array children{PortalChildBudget{.Pixels = 32 * 32}, PortalChildBudget{.Pixels = 64 * 64}};
	uint32_t childBudget = 0;
	uint64_t localPixels = 0;
	REQUIRE(PlanPortalChildBudgets(children, 2 * 64 * 64, false, childBudget, localPixels));
	CHECK(childBudget == 64 * 64);
	CHECK(localPixels == 0);
	CHECK_FALSE(PlanPortalChildBudgets(children, 64 * 64, false, childBudget, localPixels));

	std::array oversized{PortalChildBudget{.Pixels = 512 * 288}};
	CHECK_FALSE(PlanPortalChildBudgets(oversized, 262144 - 512 * 288, false, childBudget, localPixels));
}

TEST_CASE("nested portal image extent fits a fair slice within pixel rounding", "[render][portal-demand]") {
	using namespace engine::render;
	PortalChildExtentFit fit;
	REQUIRE(FitPortalChildExtent(512, 288, 114688, 1, fit));
	CHECK(fit.Width == 451);
	CHECK(fit.Height == 253);
	CHECK(fit.Pixels <= 114688);
	CHECK(fit.MaximumExtent == 451);
	CHECK(std::abs(int(fit.Width) * 288 - int(fit.Height) * 512) <= 512);
	REQUIRE(FitPortalChildExtent(512, 288, 114103, 1, fit));
	CHECK(fit.Width == 451);
	CHECK(fit.Height == 253);
	REQUIRE(FitPortalChildExtent(1, 512, 8, 1, fit));
	CHECK(fit.Width == 1);
	CHECK(fit.Height == 8);

	REQUIRE(FitPortalChildExtent(512, 288, 114688, 4, fit));
	CHECK(fit.Pixels <= 114688);
	CHECK(fit.Width < 451);
	CHECK(fit.Height < 253);

	REQUIRE(FitPortalChildExtent(512, 288, 262144, 1, fit));
	CHECK(fit.Width == 512);
	CHECK(fit.Height == 288);
	CHECK_FALSE(FitPortalChildExtent(512, 288, 3, 4, fit));
}

TEST_CASE(
	"source-world eyes export their retained body with account identity",
	"[render][portal-eye-demand][body-origin]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	world::RegisterMailboxTypes();
	ecs::Store store("replica");
	scene::InstallServices(store);
	const auto player = scene::AddPlayer(store, "viewer", false, 91);
	const auto model = scene::LoadCharacter(store, player);
	const auto root = store.Get<scene::Character>(model)->Root;
	world::Replica replica;
	replica.Active = true;
	replica.Of = core::Name("authority");
	store.SetResource(replica);
	scene::CameraCharacterHold held;
	held.SourceRoot = root;
	held.Player = player;
	held.Active = true;
	store.SetResource(held);
	scene::CameraBodyPose pose;
	pose.SourceRoot = root;
	store.SetResource(pose);
	scene::DrawInstance row;
	row.Rig = root.Id;
	row.Source = root.Id;
	row.Frame.Position = {7, 8, 9};
	std::vector<scene::DrawInstance> rows(3, row);
	rows[1].SourceWorld = core::Name("foreign");
	rows[2].Variant = 1;
	store.DestroyInstance(root);
	std::vector<std::byte> bytes;
	std::string error;
	REQUIRE(render::CollectPortalEyeGeometry(store, core::Name("authority"), rows, {}, bytes, error));
	render::PortalGeometry decoded;
	REQUIRE(render::DecodePortalGeometry(bytes, decoded, error));
	REQUIRE(decoded.Rows.size() == 1);
	CHECK(decoded.Rows[0].Player == "91");
	CHECK(decoded.Rows[0].Pose[0] == 7);
	CHECK(decoded.Rows[0].Pose[1] == 8);
	CHECK(decoded.Rows[0].Pose[2] == 9);
	store.RemoveResource<scene::CameraCharacterHold>();
	REQUIRE(render::CollectPortalEyeGeometry(store, core::Name("authority"), rows, {}, bytes, error));
	CHECK(bytes.empty());
	const auto replacementModel = scene::LoadCharacter(store, player);
	const auto replacementRoot = store.Get<scene::Character>(replacementModel)->Root;
	store.SetResource(scene::LocalPlayer{player});
	store.RemoveResource<scene::CameraBodyPose>();
	rows.assign(1, row);
	rows[0].Source = replacementRoot.Id;
	rows[0].Rig = replacementRoot.Id;
	REQUIRE(render::CollectPortalEyeGeometry(store, core::Name("authority"), rows, {}, bytes, error));
	REQUIRE(render::DecodePortalGeometry(bytes, decoded, error));
	REQUIRE(decoded.Rows.size() == 1);
	CHECK(decoded.Rows[0].Player == "91");
}

namespace {
	using namespace engine;
	using namespace engine::render;
	View Viewer() {
		View view;
		view.World = 7;
		view.WorldName = core::Name("near-room");
		view.CameraFrame = core::CFrame(core::Vector3{0, 0, 8});
		return view;
	}
	constexpr PortalImageDemandSettings SETTINGS{.Width = 1280, .Height = 720};
	glm::mat4 ReceivedProjection(const PortalImageRequest &request, const core::CFrame &frame) {
		scene::SurfaceLens lens;
		const auto &f = request.Frustum;
		lens.Left = f[0];
		lens.Right = f[1];
		lens.Bottom = f[2];
		lens.Top = f[3];
		lens.NearPlane = f[4];
		lens.FarPlane = f[5];
		lens.ClipNormal = {request.ClipPlane[0], request.ClipPlane[1], request.ClipPlane[2]};
		lens.ClipDistance = -request.ClipPlane[3];
		return scene::SurfaceProjection(lens, frame);
	}
}

TEST_CASE("whole-eye requests preserve off-axis cameras and bound pixels", "[render][portal-eye-demand]") {
	auto eye = Viewer();
	eye.CameraFrame = core::CFrame(core::Vector3{40, -7, 15}) * core::CFrame::Angles(.2f, -.6f, .4f);
	eye.Camera.NearPlane = .2f;
	eye.Camera.FarPlane = 150;
	eye.Projection = glm::frustumRH_ZO(-.3f, .5f, -.2f, .4f, .2f, 150.f);
	auto settings = SETTINGS;
	settings.MaximumExtent = 320;
	PortalImageDemand demand;
	auto &request = demand.Request;
	REQUIRE(
		BuildPortalEyeDemand(core::Name("player-eye"), eye, settings, demand) == PortalDemandStatus::Ready
	);
	CHECK(request.Projection == PortalImageProjection::Eye);
	CHECK_FALSE(request.Entrance.has_value());
	CHECK(request.Geometry.empty());
	CHECK(request.Width == 320);
	CHECK(request.Height == 180);
	CHECK(demand.Binding.World == eye.World);
	CHECK(demand.Binding.WorldName == eye.WorldName);
	CHECK(demand.Binding.ViewSlot == eye.Slot);
	CHECK(demand.Binding.Portal == core::Name("player-eye"));
	const auto sample = eye.CameraFrame.PointToWorldSpace({.5f, -.2f, -4});
	const glm::vec4 point{sample.X, sample.Y, sample.Z, 1};
	const auto expectedClip = *eye.Projection * eye.CameraFrame.Inverse().ToMatrix() * point;
	const auto capturedClip = demand.Binding.Sampling * point;
	CHECK(glm::length(capturedClip - expectedClip) < .0001f);
	CHECK(capturedClip.w == Catch::Approx(4.f).margin(.00001f));
	const auto reconstructed = ReceivedProjection(request, eye.CameraFrame);
	for (int column = 0; column < 4; ++column)
		for (int row = 0; row < 4; ++row)
			CHECK(
				reconstructed[column][row] == Catch::Approx((*eye.Projection)[column][row]).margin(.00001f)
			);
	const auto original = request;
	eye.CameraFrame.Position.X += .1f;
	REQUIRE(
		BuildPortalEyeDemand(core::Name("player-eye"), eye, settings, demand) == PortalDemandStatus::Ready
	);
	CHECK(request.Key.CameraRevision != original.Key.CameraRevision);
	const auto moved = request;
	const auto movedSampling = demand.Binding.Sampling;
	settings.PixelBudget = 320 * 180 - 1;
	CHECK(
		BuildPortalEyeDemand(core::Name("player-eye"), eye, settings, demand) == PortalDemandStatus::Invalid
	);
	CHECK(request == moved);
	CHECK(demand.Binding.Sampling == movedSampling);
	settings.PixelBudget = SETTINGS.PixelBudget;
	(*eye.Projection)[0][2] = .1f;
	CHECK(
		BuildPortalEyeDemand(core::Name("player-eye"), eye, settings, demand) ==
		PortalDemandStatus::Unsupported
	);
	CHECK(request == moved);
	CHECK(demand.Binding.Sampling == movedSampling);
}

TEST_CASE(
	"whole-eye capture follows the behavior frame while the visible camera moves",
	"[render][portal-eye-demand][camera-lock]"
) {
	auto eye = Viewer();
	const core::CFrame behaviour = eye.CameraFrame;
	eye.VisibilityFrame = behaviour;
	PortalImageDemand original;
	REQUIRE(
		BuildPortalEyeDemand(core::Name("player-eye"), eye, SETTINGS, original) == PortalDemandStatus::Ready
	);

	eye.CameraFrame = core::CFrame(core::Vector3{90, -12, 45}) * core::CFrame::Angles(.2f, .7f, -.1f);
	PortalImageDemand inspected;
	REQUIRE(
		BuildPortalEyeDemand(core::Name("player-eye"), eye, SETTINGS, inspected) == PortalDemandStatus::Ready
	);
	CHECK(inspected.Request.Position == original.Request.Position);
	CHECK(inspected.Request.Orientation == original.Request.Orientation);
	CHECK(inspected.Request.Key.CameraRevision == original.Request.Key.CameraRevision);
	CHECK(inspected.Binding.Sampling == original.Binding.Sampling);

	eye.VisibilityFrame = core::CFrame(core::Vector3{2, 3, 8}) * core::CFrame::Angles(.2f, .7f, -.1f);
	PortalImageDemand moved;
	REQUIRE(
		BuildPortalEyeDemand(core::Name("player-eye"), eye, SETTINGS, moved) == PortalDemandStatus::Ready
	);
	CHECK(moved.Request.Key.CameraRevision != inspected.Request.Key.CameraRevision);
	CHECK(moved.Request.Position[0] == Catch::Approx(2.0f));
	CHECK(moved.Request.Position[1] == Catch::Approx(3.0f));
}

#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Part.hpp>

TEST_CASE(
	"whole-eye player changes invalidate the requested camera", "[render][portal-eye-demand][eye-body]"
) {
	auto eye = Viewer();
	PortalImageDemand initial, selected;
	REQUIRE(BuildPortalEyeDemand(core::Name("eye"), eye, SETTINGS, initial) == PortalDemandStatus::Ready);
	eye.EyePlayer = 91;
	REQUIRE(BuildPortalEyeDemand(core::Name("eye"), eye, SETTINGS, selected) == PortalDemandStatus::Ready);
	CHECK(selected.Request.EyePlayer == "91");
	CHECK(selected.Request.Key.CameraRevision != initial.Request.Key.CameraRevision);
	eye.EyePlayer = 92;
	PortalImageDemand changed;
	REQUIRE(BuildPortalEyeDemand(core::Name("eye"), eye, SETTINGS, changed) == PortalDemandStatus::Ready);
	CHECK(changed.Request.Key.CameraRevision != selected.Request.Key.CameraRevision);
}

TEST_CASE(
	"a demanded portal without an accepted image reports that it awaits one", "[render][portal-demand]"
) {
	using engine::render::PortalDemandStatus;
	using engine::render::PortalPresentation;
	engine::render::PortalView local;
	CHECK(engine::render::PresentationOf(local) == PortalPresentation::Current);

	engine::render::PortalView external;
	external.ExternalImage = true;
	external.ImageDemandStatus = PortalDemandStatus::Hidden;
	CHECK(engine::render::PresentationOf(external) == PortalPresentation::Unrequested);
	external.ImageDemandStatus = PortalDemandStatus::Ready;
	CHECK(engine::render::PresentationOf(external) == PortalPresentation::AwaitingImage);
	external.ImportedImage = 7;
	CHECK(engine::render::PresentationOf(external) == PortalPresentation::Current);
}

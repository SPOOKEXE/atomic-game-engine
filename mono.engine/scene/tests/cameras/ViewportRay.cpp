#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_SUITE_ID("engine.scene.viewport_ray")

TEST_CASE(
	"a viewport pixel maps through the eye, the live viewport and a presented view", "[scene][camera]"
) {
	using namespace engine;
	using Catch::Approx;
	scene::RegisterSceneComponents();
	ecs::Store store("viewport ray");
	const ecs::Entity camera = store.Create();
	store.Set(camera, scene::Transform{core::CFrame(core::Vector3{1, 2, 3})});
	scene::Camera lens;
	lens.FieldOfViewRadians = 2.0f * std::atan(1.0f); // 90 degrees: the image plane spans -1..1 at one metre
	store.Set(camera, lens);

	// Nothing has drawn it: no size, and every pixel is the look ray.
	scene::CameraViewport viewport;
	REQUIRE(scene::ResolveCameraViewport(store, camera, viewport));
	CHECK(viewport.Size.X == 0.0f);
	core::Ray ray = scene::ViewportPointToRay(viewport, core::Vector2{5, 5}, 2.0f);
	CHECK(ray.Direction.Z == Approx(-1.0f));
	CHECK(ray.Origin.Z == Approx(1.0f));

	// The live camera takes the viewport the host reported.
	store.SetResource(scene::ActiveCamera{camera});
	REQUIRE(scene::SetViewportSize(store, 200, 100));
	REQUIRE(scene::ResolveCameraViewport(store, camera, viewport));
	CHECK(viewport.Size.X == 200.0f);
	CHECK(viewport.Size.Y == 100.0f);
	ray = scene::ViewportPointToRay(viewport, core::Vector2{100, 50});
	CHECK(ray.Direction.Z == Approx(-1.0f));
	CHECK(ray.Origin.X == Approx(1.0f));

	// On a dense display the answer is the pointer's own logical pixels.
	REQUIRE(scene::SetViewportSize(store, 600, 300, core::Vector2{200, 100}));
	REQUIRE(scene::ResolveCameraViewport(store, camera, viewport));
	CHECK(viewport.Size == core::Vector2{200, 100});
	REQUIRE(scene::SetViewportSize(store, 200, 100));
	CHECK_FALSE(store.HasResource<scene::ViewportPoints>());

	// The top-right corner: x = aspect, y = 1 on the plane one metre out.
	ray = scene::ViewportPointToRay(viewport, core::Vector2{200, 0});
	const core::Vector3 expected = core::Vector3{2.0f, 1.0f, -1.0f}.Unit();
	CHECK(ray.Direction.X == Approx(expected.X));
	CHECK(ray.Direction.Y == Approx(expected.Y));
	CHECK(ray.Direction.Z == Approx(expected.Z));

	// A presented view naming the camera replaces the eye and the size.
	store.SetResource(
		scene::PresentedView{camera, core::CFrame(core::Vector3{9, 0, 0}), lens, core::Vector2{50, 50}}
	);
	REQUIRE(scene::ResolveCameraViewport(store, camera, viewport));
	CHECK(viewport.Size.X == 50.0f);
	CHECK(viewport.Frame.Position.X == 9.0f);
	ray = scene::ViewportPointToRay(viewport, core::Vector2{0, 25});
	CHECK(ray.Direction.X == Approx(-std::sqrt(0.5f)));
	CHECK(store.Get<scene::Transform>(camera)->Frame.Position.X == 1.0f);

	// Without a vanishing point the rays run side by side, half a picture height out at
	// the top edge.
	scene::Camera flat = lens;
	flat.Projection = scene::CameraProjection::Orthographic;
	flat.OrthographicSize = 8.0f;
	store.SetResource(
		scene::PresentedView{camera, core::CFrame(core::Vector3{9, 0, 0}), flat, core::Vector2{50, 50}}
	);
	REQUIRE(scene::ResolveCameraViewport(store, camera, viewport));
	ray = scene::ViewportPointToRay(viewport, core::Vector2{50, 0}, 3.0f);
	CHECK(ray.Direction.Z == Approx(-1.0f));
	CHECK(ray.Origin.X == Approx(13.0f));
	CHECK(ray.Origin.Y == Approx(4.0f));
	CHECK(ray.Origin.Z == Approx(-3.0f));

	const ecs::Entity plain = store.Create();
	CHECK_FALSE(scene::ResolveCameraViewport(store, plain, viewport));
}

TEST_CASE("a world position is drawn at the pixel whose ray reaches it", "[viewport]") {
	using namespace engine;
	using Catch::Approx;
	scene::CameraViewport viewport;
	viewport.Frame = core::CFrame::LookAt(core::Vector3{4, 6, 9}, core::Vector3{-3, 1, -8});
	viewport.Lens.FieldOfViewRadians = 1.1f;
	viewport.Lens.OrthographicSize = 14.0f;
	viewport.Size = core::Vector2{1280, 720};

	for (const scene::CameraProjection projection :
		 {scene::CameraProjection::Perspective,
		  scene::CameraProjection::Orthographic,
		  scene::CameraProjection::Oblique}) {
		viewport.Lens.Projection = projection;
		for (const core::Vector2 pixel :
			 {core::Vector2{0, 0}, core::Vector2{640, 360}, core::Vector2{1111, 77}}) {
			INFO("projection " << static_cast<int>(projection) << " pixel " << pixel.X);
			const core::Ray ray = scene::ViewportPointToRay(viewport, pixel, 25.0f);
			core::Vector2 back;
			CHECK(scene::WorldToViewportPoint(viewport, ray.Origin, back) > 0.0f);
			CHECK(back.X == Approx(pixel.X).margin(0.05));
			CHECK(back.Y == Approx(pixel.Y).margin(0.05));
		}
	}

	core::Vector2 point;
	const core::Vector3 behind = viewport.Frame.PointToWorldSpace(core::Vector3{1, 0, 5});
	CHECK(scene::WorldToViewportPoint(viewport, behind, point) == Approx(-5.0f).margin(0.001));
	CHECK(point == core::Vector2{640, 360});

	viewport.Size = {};
	CHECK(scene::WorldToViewportPoint(viewport, core::Vector3{}, point) == 0.0f);
}

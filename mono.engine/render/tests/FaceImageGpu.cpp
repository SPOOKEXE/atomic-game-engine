// Real-device proof that a Texture on a large floor covers it at every distance.

#include "RenderFixture.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <span>

TEST_SUITE_ID("engine.render.faceimagegpu")
TEST_DEPENDS("engine.render.fixtures")
TEST_DEPENDS("engine.effects.ribbon")

using namespace engine;

TEST_CASE("a texture on a large floor covers it from every height", "[render][gpu][faceimage][.]") {
	scene::RegisterSceneClasses();
	effects::RegisterEffectClasses();
	ecs::Store store("face-image");
	scene::PartDesc floor;
	floor.Size = {2048, 16, 2048};
	floor.Frame.Position = {0, -8, 0};
	const ecs::Entity part = scene::MakePart(store, floor);
	effects::Texture image;
	image.Face = scene::NormalId::Top;
	image.Colour = {1, 0, 0};
	const ecs::Entity texture = store.CreateInstance(ecs::Classes::Find(core::Name("Texture")), "Texture");
	store.SetParent(texture, part);
	store.Set(texture, image);

	std::array<scene::DrawInstance, 1> rows;
	rows[0].Source = part.Id;
	rows[0].Frame = floor.Frame;
	rows[0].HalfExtent = {1024, 8, 1024};
	rows[0].Tint = {0, 1, 0};

	render::test::FixtureDevice fixture;
	fixture.Initialise();
	const render::SceneTarget target{256, 256};
	render::View view;
	view.Target = &target;
	view.World = 977;
	view.WorldName = core::Name("face-image");
	view.Instances = rows;
	view.Camera.FieldOfViewRadians = 1.2f;
	view.Camera.NearPlane = 0.1f;
	view.Camera.FarPlane = 5000;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {1, 1, 1};

	for (const float height : {2.0f, 5.37f, 6.11f, 13.0f, 41.3f}) {
		INFO("height " << height);
		// Level with the floor's far edge at the top of the picture.
		view.CameraFrame = core::CFrame::LookAt({0.3f, height, 0.7f}, {9.0f, height - 12.0f, -14.0f});
		effects::RibbonBuffer ribbons;
		REQUIRE(effects::BuildRibbons(store, view.CameraFrame.Position, 0, ribbons) == 1);
		view.RibbonVertices = ribbons.Vertices;
		view.RibbonRuns = ribbons.Runs;
		render::OverlayImage overlay;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		const auto shot = render::test::CaptureResource(
			fixture.Render,
			core::Name("composed-image"),
			view.Slot,
			target.Width,
			target.Height,
			render::test::ImageFormat::Bgra8Unorm
		);
		// The floor is green, so a green pixel is one the image lost.
		size_t lost = 0, covered = 0;
		for (uint32_t y = 0; y < target.Height; ++y)
			for (uint32_t x = 0; x < target.Width; ++x) {
				const size_t at = y * shot.RowStrideBytes + x * 4;
				const int green = std::to_integer<int>(shot.Bytes[at + 1]);
				const int red = std::to_integer<int>(shot.Bytes[at + 2]);
				lost += green > red + 40;
				covered += red > green + 40;
			}
		CHECK(lost == 0);
		CHECK(covered > target.Width * target.Height / 2);
	}

	// One behind the eye is left out, and one that no builder measured never is.
	const auto drawn = [&](bool shown, bool measured) {
		view.CameraFrame = core::CFrame::LookAt({0, 40, 0}, {0, shown ? 0.0f : 80.0f, -1});
		effects::RibbonBuffer ribbons;
		REQUIRE(effects::BuildRibbons(store, view.CameraFrame.Position, 0, ribbons) == 1);
		if (!measured) ribbons.Runs[0].Box = effects::RibbonRun{}.Box;
		view.RibbonVertices = ribbons.Vertices;
		view.RibbonRuns = ribbons.Runs;
		render::OverlayImage overlay;
		return fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).DrawCalls;
	};
	(void)drawn(true, true);
	CHECK(drawn(true, true) == drawn(true, false));
	CHECK(drawn(false, true) + 1 == drawn(false, false));
}

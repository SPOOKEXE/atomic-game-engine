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
#include <vector>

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

	// One whose picture is not here is nothing, and not a board of its tint.
	const auto shown = drawn(true, true);
	image.Image = core::Name("rbxassetid://1");
	store.Set(texture, image);
	CHECK(drawn(true, true) + 1 == shown);
}

TEST_CASE(
	"pictures are the same whether a view says which ribbons are face images", "[render][gpu][faceimage][.]"
) {
	scene::RegisterSceneClasses();
	effects::RegisterEffectClasses();
	const render::SceneTarget target{192, 192};
	render::test::FixtureDevice fixture;
	fixture.Initialise();

	struct Wall {
		explicit Wall(const char *name) : Store(name) {}
		ecs::Store Store;
		std::vector<ecs::Entity> Parts, Images;
		effects::RibbonBuffer Ribbons;
	};
	const auto fill = [](Wall &wall, int count, float depth) {
		for (int at = 0; at < count; at++) {
			scene::PartDesc part;
			part.Size = {0.8f, 0.8f, 0.8f};
			part.Frame.Position = {
				static_cast<float>(at % 60) - 30.0f, static_cast<float>(at / 60) - 6.0f, depth
			};
			wall.Parts.push_back(scene::MakePart(wall.Store, part));
			effects::Decal image;
			image.Face = scene::NormalId::Back;
			image.Colour = {static_cast<float>(at % 7) / 7.0f, static_cast<float>(at % 11) / 11.0f, 1.0f};
			image.Transparency = at % 5 == 0 ? 0.5f : 0.0f;
			const ecs::Entity decal =
				wall.Store.CreateInstance(ecs::Classes::Find(core::Name("Decal")), "Sign");
			REQUIRE(wall.Store.SetParent(decal, wall.Parts.back()));
			wall.Store.Set(decal, image);
			wall.Images.push_back(decal);
		}
	};
	// One course of pictures: a still world, one image that moves, a turned eye, a
	// second world in between, more images than fit the buffer, and most of them gone.
	std::vector<uint64_t> crossed;
	const auto course = [&](bool known) {
		Wall wall("face-images.wall"), other("face-images.other");
		fill(wall, 900, -30.0f);
		fill(other, 300, -20.0f);
		crossed.clear();
		std::vector<std::vector<std::byte>> shots;
		const auto shoot = [&](Wall &shown, float turn) {
			render::View view;
			view.Target = &target;
			view.World = 978;
			view.WorldName = core::Name("face-images");
			view.Camera.FarPlane = 500;
			view.CameraFrame = core::CFrame::FromAxisAngle({0, 1, 0}, turn);
			view.OverrideLighting = true;
			view.Lighting.Ambient = {1, 1, 1};
			effects::BuildRibbons(shown.Store, {}, 0, shown.Ribbons);
			view.RibbonVertices = shown.Ribbons.Vertices;
			view.RibbonRuns = shown.Ribbons.Runs;
			if (known) view.RibbonFaces = &shown.Ribbons.Faces;
			render::OverlayImage overlay;
			const auto result = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(result.Submitted);
			crossed.push_back(result.UploadedBytes);
			auto shot = render::test::CaptureResource(
				fixture.Render,
				core::Name("composed-image"),
				view.Slot,
				target.Width,
				target.Height,
				render::test::ImageFormat::Bgra8Unorm
			);
			shots.push_back(std::move(shot.Bytes));
		};
		shoot(wall, 0.0f);
		shoot(wall, 0.0f);
		scene::Transform moved;
		moved.Frame.Position = {0, 2, -8};
		wall.Store.Set(wall.Parts[450], moved);
		shoot(wall, 0.0f);
		shoot(wall, 0.6f);
		shoot(other, 0.0f);
		shoot(wall, 0.0f);
		fill(wall, 1500, -25.0f);
		shoot(wall, 0.0f);
		for (size_t at = 100; at < wall.Parts.size(); at++)
			wall.Store.DestroyInstance(wall.Parts[at]);
		shoot(wall, 0.0f);
		return shots;
	};
	const auto plain = course(false);
	const std::vector<uint64_t> whole = crossed;
	const auto kept = course(true);
	REQUIRE(plain.size() == kept.size());
	for (size_t at = 0; at < plain.size(); at++) {
		INFO("picture " << at);
		CHECK(plain[at] == kept[at]);
		if (at > 1) CHECK(plain[at] != plain[at - 1]);
	}
	// The second picture of a still world sends none of its 86 KB.
	CHECK(crossed[1] + 80'000 < whole[1]);
}

// Images that lie together and look alike are one draw. Told in the other direction none
// follows the one before it, so each is drawn by itself, and the picture has to be the same.
TEST_CASE("neighbouring images that look alike are drawn together", "[render][gpu][faceimage][.]") {
	scene::RegisterSceneClasses();
	effects::RegisterEffectClasses();
	const render::SceneTarget target{192, 192};
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	ecs::Store store("face-images.joined");
	constexpr int COUNT = 5000;
	for (int at = 0; at < COUNT; at++) {
		scene::PartDesc part;
		part.Size = {0.4f, 0.4f, 0.4f};
		part.Frame.Position = {(float(at % 100) - 50.0f) * 0.5f, (float(at / 100) - 25.0f) * 0.5f, -60.0f};
		const ecs::Entity carrier = scene::MakePart(store, part);
		effects::Decal image;
		image.Face = scene::NormalId::Back;
		image.Colour = {float(at % 7) / 7.0f, float(at % 11) / 11.0f, 1.0f};
		// These have no picture and stand between the others.
		if (at % 1000 == 999) image.Image = core::Name("rbxassetid://1");
		const ecs::Entity decal = store.CreateInstance(ecs::Classes::Find(core::Name("Decal")), "Sign");
		REQUIRE(store.SetParent(decal, carrier));
		store.Set(decal, image);
	}
	effects::RibbonBuffer ribbons;
	effects::BuildRibbons(store, {}, 0, ribbons);
	REQUIRE(ribbons.Runs.size() == COUNT);

	struct Shot {
		uint64_t Draws = 0, Triangles = 0;
		std::vector<std::byte> Bytes;
	};
	const auto shoot = [&](std::span<const effects::RibbonRun> runs, const effects::FaceImageStretch *faces) {
		render::View view;
		view.Target = &target;
		view.World = 979;
		view.WorldName = core::Name("face-images-joined");
		view.Camera.FarPlane = 500;
		view.OverrideLighting = true;
		view.Lighting.Ambient = {1, 1, 1};
		view.RibbonVertices = ribbons.Vertices;
		view.RibbonRuns = runs;
		view.RibbonFaces = faces;
		render::OverlayImage overlay;
		(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto result = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(result.Submitted);
		auto shot = render::test::CaptureResource(
			fixture.Render,
			core::Name("composed-image"),
			view.Slot,
			target.Width,
			target.Height,
			render::test::ImageFormat::Bgra8Unorm
		);
		return Shot{result.DrawCalls, result.Triangles, std::move(shot.Bytes)};
	};
	const Shot joined = shoot(ribbons.Runs, &ribbons.Faces);
	const std::vector<effects::RibbonRun> turned(ribbons.Runs.rbegin(), ribbons.Runs.rend());
	const Shot apart = shoot(turned, nullptr);
	CHECK(joined.Bytes == apart.Bytes);
	CHECK(joined.Triangles == apart.Triangles);
	// Five without a picture, and the rest in the pieces those leave.
	CHECK(apart.Draws - joined.Draws == COUNT - 5 - 5);
}

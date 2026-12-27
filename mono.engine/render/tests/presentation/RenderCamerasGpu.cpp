// A `RenderCamera` on a real device: when it draws, what its own shader does to
// the picture, and where the picture goes.

#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/presentation/RenderCameras.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.rendercamerasgpu")
TEST_DEPENDS("engine.scene.rendercameras")

namespace {
	using namespace engine;
	using namespace engine::render::test;

	const core::Name WORLD("render-cameras");

	std::array<uint8_t, 4> Centre(const CapturedImage &image) {
		const size_t offset = (image.Height / 2) * image.RowStrideBytes + (image.Width / 2) * 4;
		std::array<uint8_t, 4> pixel;
		for (size_t channel = 0; channel < 4; ++channel)
			pixel[channel] = static_cast<uint8_t>(image.Bytes[offset + channel]);
		return pixel;
	}
}

TEST_CASE("the camera size follows the lens and the display", "[render][render-camera]") {
	scene::Camera lens;
	auto size = render::RenderCameraTarget(lens, {2560.0f, 1440.0f});
	CHECK(size.Width == 1920);
	CHECK(size.Height == 1080);
	lens.ImageWidth = 320;
	lens.ImageHeight = 200;
	size = render::RenderCameraTarget(lens, {2560.0f, 1440.0f});
	CHECK(size.Width == 320);
	CHECK(size.Height == 200);
	// Only one side set is no size.
	lens.ImageHeight = 0;
	size = render::RenderCameraTarget(lens, {100.0f, 50.0f});
	CHECK(size.Width == 100);
	CHECK(size.Height == 50);
}

TEST_CASE("a RenderCamera draws on request and on its rate", "[render][gpu][render-camera][.]") {
	gui::RegisterGuiClasses();
	scene::RegisterSceneClasses();
	FixtureDevice fixture;
	fixture.Initialise();

	ecs::Store store("render-cameras");
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity camera = store.CreateInstance(scene::RenderCameraClass(), "Monitor");
	REQUIRE(store.SetParent(camera, workspace));
	auto *lens = store.GetMutable<scene::Camera>(camera);
	lens->ImageWidth = 65;
	lens->ImageHeight = 33;
	store.GetMutable<scene::RenderCamera>(camera)->AutoRender = false;

	// It stands aside from the displayed view and looks along X.
	store.GetMutable<scene::Transform>(camera)->Frame =
		core::CFrame(core::Vector3{5, 1, 2}) * core::CFrame::FromAxisAngle({0, 1, 0}, -1.5707964f);

	// The camera's own shader paints its picture one colour, at full strength, once it is told
	// this camera and not the one of the screen.
	const ecs::Entity source = store.CreateInstance(scene::ShaderScriptClass(), "Paint");
	REQUIRE(store.SetParent(source, camera));
	REQUIRE(
		scene::SetShaderSource(
			store,
			source,
			"vec4 Pass(PassInput i) {\n"
			"	bool mine = distance(CameraPosition(), vec3(5, 1, 2)) < 0.01 &&\n"
			"		distance(CameraRay(vec2(0.5)), vec3(1, 0, 0)) < 0.01;\n"
			"	return mine ? vec4(0.0, 4.0, 0.0, 1.0) : vec4(4.0, 0.0, 0.0, 1.0);\n}"
		)
	);
	const ecs::Entity pass = store.CreateInstance(scene::RenderPassClass(), "PaintPass");
	REQUIRE(store.SetParent(pass, camera));
	store.GetMutable<scene::RenderPass>(pass)->Shader = core::Name("Paint");
	store.GetMutable<scene::RenderPass>(pass)->Stage = scene::PassStage::Transparent;

	render::ShaderLibrary library;
	REQUIRE(render::PrepareWorldShaders(store, WORLD, library, fixture.Render));

	scene::DrawInstance row;
	row.Mesh = core::Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
	row.Frame.Position = {0.0f, 0.0f, -6.0f};
	render::SceneTarget target{64, 64};
	render::View view;
	view.World = 41;
	view.WorldName = WORLD;
	view.ContentOwner = WORLD;
	view.Target = &target;
	view.Instances = std::span(&row, 1);

	render::RenderCameras cameras;
	scene::WorldLighting lighting = scene::LightingOf(store);
	const auto render = [&](double seconds) {
		return cameras.Render(
			fixture.Render,
			store,
			{.Displayed = view,
			 .Lighting = lighting,
			 .Extent = {64.0f, 64.0f},
			 .Seconds = seconds,
			 .Owners = std::span(&WORLD, 1)}
		);
	};
	const core::Name content = scene::RenderCameraContentName(store, camera);
	const auto texture = [&] {
		return static_cast<SDL_GPUTexture *>(fixture.Render.TextureHandle(content, WORLD));
	};
	const auto picture = [&] {
		return Centre(CaptureTexture(fixture.Render, texture(), content, 65, 33, ImageFormat::Rgba8Unorm));
	};

	// Off, it waits for a call; two calls in one frame draw once.
	CHECK(render(0.0) == 0);
	REQUIRE(scene::RequestCameraRender(store, camera));
	REQUIRE(scene::RequestCameraRender(store, camera));
	CHECK(render(0.0) == 1);
	CHECK(render(1.0) == 0);
	uint32_t width = 0;
	uint32_t height = 0;
	REQUIRE(fixture.Render.TextureSize(content, width, height, WORLD));
	CHECK(width == 65);
	CHECK(height == 33);
	CHECK(fixture.Render.TextureSamplesSRGB(content, WORLD));
	const auto painted = picture();
	INFO("painted " << int(painted[0]) << "," << int(painted[1]) << "," << int(painted[2]));
	CHECK(painted[1] > 200);
	CHECK(painted[0] < 100);
	CHECK(painted[3] == 255);

	// The same size is written in place, so a resolved handle stays good.
	store.GetMutable<scene::RenderPass>(pass)->Enabled = false;
	SDL_GPUTexture *const before = texture();
	REQUIRE(scene::RequestCameraRender(store, camera));
	CHECK(render(1.0) == 1);
	CHECK(texture() == before);
	const auto plain = picture();
	INFO("plain " << int(plain[0]) << "," << int(plain[1]) << "," << int(plain[2]));
	CHECK(plain != painted);

	// On, it keeps ten a second whatever the frame rate is.
	auto *held = store.GetMutable<scene::RenderCamera>(camera);
	held->AutoRender = true;
	held->FPS = 10.0f;
	size_t drawn = 0;
	for (int frame = 0; frame < 120; ++frame)
		drawn += render(2.0 + frame / 60.0);
	CHECK(drawn >= 19);
	CHECK(drawn <= 21);

	// An empty background leaves the corner clear.
	held = store.GetMutable<scene::RenderCamera>(camera);
	held->AutoRender = false;
	held->TransparentBackground = true;
	REQUIRE(scene::RequestCameraRender(store, camera));
	CHECK(render(5.0) == 1);
	const auto clear = CaptureTexture(fixture.Render, texture(), content, 65, 33, ImageFormat::Rgba8Unorm);
	CHECK(static_cast<uint8_t>(clear.Bytes[3]) == 0);

	store.Destroy(camera);
	CHECK(render(6.0) == 0);
	CHECK_FALSE(fixture.Render.TextureSize(content, width, height, WORLD));
}

// A block that hides and a plant that ends, both at 18.5 metres, on a picture 24 metres
// high: what a lens of 70 degrees sees from 17.1.
TEST_CASE(
	"a screen shows the same from a flat RenderCamera near and far", "[render][gpu][render-camera][.]"
) {
	gui::RegisterGuiClasses();
	scene::RegisterSceneClasses();
	FixtureDevice fixture;
	fixture.Initialise();

	ecs::Store store("render-cameras");
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity camera = store.CreateInstance(scene::RenderCameraClass(), "Monitor");
	REQUIRE(store.SetParent(camera, workspace));
	store.GetMutable<scene::RenderCamera>(camera)->AutoRender = false;
	{
		auto *lens = store.GetMutable<scene::Camera>(camera);
		lens->ImageWidth = lens->ImageHeight = 256;
		lens->Projection = scene::CameraProjection::Orthographic;
		lens->OrthographicSize = 24.0f;
		lens->FarPlane = 4000.0f;
	}
	const core::Name content = scene::RenderCameraContentName(store, camera);

	const core::Name cube(assets::BuiltinName(assets::BuiltinMesh::Cube));
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Block");
	store.SetParent(species, field);
	{
		auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
		look.Meshes[0] = cube;
		look.WindStrength = look.WindFlutter = look.Translucency = look.AlphaCutoff = 0.0f;
		look.ImpostorDistance = -1.0f;
		// For a plant of scale one, and this one is eight times as large.
		look.CullDistance = 18.5f / 8.0f;
	}
	core::CFrame at;
	at.Position = {506.0f, 0.0f, 0.0f};
	REQUIRE(
		scene::AddFoliage(
			store, field, core::Name("Block"), {scene::MakeFoliageInstance(at, 8.0f, {0.1f, 0.9f, 0.1f})}
		)
	);
	std::vector<render::FoliageFieldView> fields;
	render::CollectFoliage(store, fields);

	// The screen stands at the origin, what it shows five hundred metres aside.
	std::array<scene::DrawInstance, 2> rows;
	rows[0].Source = 1;
	rows[0].Mesh = cube;
	rows[0].Texture = content;
	rows[0].HalfExtent = {4.0f, 4.0f, 0.1f};
	rows[1].Source = 2;
	rows[1].Mesh = cube;
	rows[1].Frame.Position = {494.0f, 0.0f, 0.0f};
	rows[1].HalfExtent = {4.0f, 4.0f, 4.0f};
	rows[1].Tint = {0.9f, 0.1f, 0.1f};
	rows[1].LodHideDistance = 18.5f;
	// The colours are counted, so no sheen of the sun lies over them.
	for (scene::DrawInstance &row : rows)
		row.SpecularFactor = 0.0f;

	render::SceneTarget target{256, 256};
	render::View view;
	view.World = 42;
	view.WorldName = WORLD;
	view.ContentOwner = WORLD;
	view.Target = &target;
	view.Instances = rows;
	view.Foliage = fields;
	view.CameraFrame.Position = {0.0f, 0.0f, 7.0f};
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	view.Lighting.Direction = core::Vector3{-0.2f, -0.3f, -1.0f}.Unit();
	view.Lighting.Ambient = {0.4f, 0.4f, 0.4f};

	render::RenderCameras cameras;
	const auto screen = [&](float stand) {
		store.Set(camera, scene::Transform{core::CFrame(core::Vector3{500.0f, 0.0f, stand})});
		REQUIRE(scene::RequestCameraRender(store, camera));
		REQUIRE(
			cameras.Render(
				fixture.Render,
				store,
				{.Displayed = view,
				 .Lighting = view.Lighting,
				 .Extent = {256.0f, 256.0f},
				 .Seconds = stand,
				 .Owners = std::span(&WORLD, 1)}
			) == 1
		);
		view.Damage.Scene = true;
		render::OverlayImage overlay;
		for (int frame = 0; frame < 3; ++frame)
			REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		if (const char *folder = std::getenv("FLAT_CAMERA_PICTURES"))
			render::RequestSceneCapture(
				fixture.Render,
				std::filesystem::path(folder) / ("screen-" + std::to_string(int(stand)) + ".bmp"),
				0
			);
		const uint64_t token =
			render::RequestSceneCapture(fixture.Render, render::SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, true).Submitted);
		auto taken = render::TakeSceneCapture(fixture.Render, token);
		REQUIRE(taken);
		return std::move(taken->Pixels);
	};
	// Pixels clearly red, the block, and clearly green, the plant, on the screen.
	const auto shown = [](const std::vector<uint8_t> &pixels) {
		std::array<size_t, 2> count{};
		for (size_t pixel = 0; pixel < pixels.size(); pixel += 4) {
			const int first = pixels[pixel], green = pixels[pixel + 1], last = pixels[pixel + 2];
			count[0] += std::max(first, last) > green + 60;
			count[1] += green > std::max(first, last) + 60;
		}
		return count;
	};
	const auto near = shown(screen(50.0f)), far = shown(screen(2000.0f));
	INFO("block " << near[0] << " and " << far[0] << ", plant " << near[1] << " and " << far[1]);
	CHECK(near[0] > 1000);
	CHECK(near[1] > 1000);
	CHECK(std::abs(int(near[0]) - int(far[0])) < 20);
	CHECK(std::abs(int(near[1]) - int(far[1])) < 20);
}

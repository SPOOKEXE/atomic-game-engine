// A `RenderCamera` on a real device: when it draws, what its own shader does to
// the picture, and where the picture goes.

#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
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
#include <span>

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

	// The camera's own shader paints its picture one colour, at full strength.
	const ecs::Entity source = store.CreateInstance(scene::ShaderScriptClass(), "Paint");
	REQUIRE(store.SetParent(source, camera));
	REQUIRE(
		scene::SetShaderSource(store, source, "vec4 Pass(PassInput i) { return vec4(0.0, 4.0, 0.0, 1.0); }")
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

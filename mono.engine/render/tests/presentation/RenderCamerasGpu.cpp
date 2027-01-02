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
#include <random>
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
	for (int frame = 0; frame < 120; ++frame) {
		row.Frame.Position = {11.0f, 1.0f, 2.0f + 0.01f * float(frame)};
		drawn += render(2.0 + frame / 60.0);
	}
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

TEST_CASE(
	"a RenderCamera is not drawn again while nothing in it changes", "[render][gpu][render-camera][.]"
) {
	gui::RegisterGuiClasses();
	scene::RegisterSceneClasses();
	FixtureDevice fixture;
	fixture.Initialise();

	ecs::Store store("render-cameras");
	const ecs::Entity workspace = scene::InstallServices(store);
	// One looks at a cube, one at a screen that shows the first one's picture, one away from both.
	std::array<ecs::Entity, 3> cameras;
	std::array<core::Name, 3> contents;
	constexpr std::array<float, 3> STANDS{0.0f, 100.0f, 200.0f};
	for (size_t at = 0; at < cameras.size(); ++at) {
		cameras[at] = store.CreateInstance(scene::RenderCameraClass(), "Camera" + std::to_string(at));
		REQUIRE(store.SetParent(cameras[at], workspace));
		auto *lens = store.GetMutable<scene::Camera>(cameras[at]);
		lens->ImageWidth = lens->ImageHeight = 64;
		store.GetMutable<scene::RenderCamera>(cameras[at])->FPS = 0.0f;
		store.Set(cameras[at], scene::Transform{core::CFrame(core::Vector3{STANDS[at], 0.0f, 0.0f})});
		contents[at] = scene::RenderCameraContentName(store, cameras[at]);
	}

	const auto shader = [&](const char *name, const char *source) {
		const ecs::Entity script = store.CreateInstance(scene::ShaderScriptClass(), name);
		REQUIRE(store.SetParent(script, cameras[0]));
		REQUIRE(scene::SetShaderSource(store, script, source));
		const ecs::Entity pass = store.CreateInstance(scene::RenderPassClass(), std::string(name) + "Pass");
		REQUIRE(store.SetParent(pass, cameras[0]));
		store.GetMutable<scene::RenderPass>(pass)->Shader = core::Name(name);
		store.GetMutable<scene::RenderPass>(pass)->Stage = scene::PassStage::Transparent;
		store.GetMutable<scene::RenderPass>(pass)->Enabled = false;
		return pass;
	};
	const ecs::Entity still =
		shader("Still", "vec4 Pass(PassInput i) { return vec4(Colour(i.UV).gbr, 1.0); }");
	const ecs::Entity grain =
		shader("Grain", "vec4 Pass(PassInput i) { return vec4(vec3(fract(i.Time)), 1.0); }");
	render::ShaderLibrary library;
	REQUIRE(render::PrepareWorldShaders(store, WORLD, library, fixture.Render));

	const core::Name cube(assets::BuiltinName(assets::BuiltinMesh::Cube));
	std::array<scene::DrawInstance, 2> rows;
	for (size_t at = 0; at < rows.size(); ++at) {
		rows[at].Source = at + 1;
		rows[at].Mesh = cube;
		rows[at].Frame.Position = {STANDS[at], 0.0f, -4.0f};
	}
	rows[1].Texture = contents[0];
	render::SceneTarget target{64, 64};
	render::View view;
	view.World = 43;
	view.WorldName = WORLD;
	view.ContentOwner = WORLD;
	view.Target = &target;
	view.Instances = rows;

	render::RenderCameras pictures;
	scene::WorldLighting lighting = scene::LightingOf(store);
	double seconds = 0.0;
	const auto step = [&] {
		seconds += 1.0 / 60.0;
		fixture.Render.SetAnimationTime(seconds);
		return pictures.Render(
			fixture.Render,
			store,
			{.Displayed = view,
			 .Lighting = lighting,
			 .Extent = {64.0f, 64.0f},
			 .Seconds = seconds,
			 .Owners = std::span(&WORLD, 1)}
		);
	};
	// How many are drawn until none is, which has to come.
	const auto settle = [&] {
		size_t drawn = 0;
		int quiet = 0;
		for (int frame = 0; frame < 200 && quiet < 5; ++frame) {
			const size_t now = step();
			drawn += now;
			quiet = now == 0 ? quiet + 1 : 0;
		}
		CHECK(quiet == 5);
		return drawn;
	};
	const auto shot = [&](size_t at) {
		auto *const texture =
			static_cast<SDL_GPUTexture *>(fixture.Render.TextureHandle(contents[at], WORLD));
		return CaptureTexture(fixture.Render, texture, contents[at], 64, 64, ImageFormat::Rgba8Unorm).Bytes;
	};
	const auto ask = [&](size_t at) { REQUIRE(scene::RequestCameraRender(store, cameras[at])); };

	REQUIRE(settle() >= 3);

	// What was kept is what would have been drawn.
	const auto truth = [&](const char *what) {
		INFO(what);
		std::array<std::vector<std::byte>, 3> kept, fresh;
		for (size_t at = 0; at < kept.size(); ++at)
			kept[at] = shot(at);
		for (int turn = 0; turn < 8; ++turn) {
			for (size_t at = 0; at < cameras.size(); ++at)
				ask(at);
			CHECK(step() == 3);
		}
		for (size_t at = 0; at < fresh.size(); ++at) {
			INFO("camera " << at);
			fresh[at] = shot(at);
			CHECK(fresh[at] == kept[at]);
		}
		settle();
	};
	truth("at rest");

	// Each change is seen, and ends in rest again.
	const auto changes = [&](const char *what, size_t at, const auto &change) {
		INFO(what);
		const auto before = shot(at);
		change();
		CHECK(settle() >= 1);
		CHECK(shot(at) != before);
		truth(what);
	};
	changes("a part", 0, [&] { rows[0].Frame.Position.X = 0.7f; });
	changes("its colour, on a screen too", 1, [&] { rows[0].Tint = {1.0f, 0.1f, 0.1f}; });
	changes("the light", 0, [&] { lighting.Ambient = {1.0f, 0.2f, 1.0f}; });
	changes("the camera", 0, [&] {
		store.Set(cameras[0], scene::Transform{core::CFrame(core::Vector3{0.0f, 0.5f, 0.0f})});
	});
	changes("a pass", 0, [&] { store.GetMutable<scene::RenderPass>(still)->Enabled = true; });
	changes("the background", 0, [&] {
		store.GetMutable<scene::RenderCamera>(cameras[0])->TransparentBackground = true;
	});

	// The one with the screen follows the first, and the one that looks away does not.
	ask(0);
	CHECK(step() == 2);
	CHECK(step() == 0);
	ask(2);
	CHECK(step() == 1);
	CHECK(step() == 0);

	// What reads the clock never rests, and the screen shows it.
	store.GetMutable<scene::RenderPass>(grain)->Enabled = true;
	for (int frame = 0; frame < 20; ++frame)
		(void)step();
	const auto early = shot(1);
	for (int frame = 0; frame < 20; ++frame)
		CHECK(step() == 2);
	CHECK(shot(1) != early);
	store.GetMutable<scene::RenderPass>(grain)->Enabled = false;
	settle();
	lighting.Stars = {};
	for (int frame = 0; frame < 20; ++frame)
		CHECK(step() == 3);
	lighting.Stars.Twinkle = 0.0f;
	settle();

	// A mirror in sight takes longer, and comes to rest too.
	const ecs::Entity glass = scene::MakePart(
		store, {.Frame = core::CFrame(core::Vector3{0.0f, 2.0f, -5.0f}), .Size = {3.0f, 1.0f, 0.1f}}
	);
	REQUIRE(store.SetParent(glass, workspace));
	const ecs::Entity eye = store.CreateInstance(ecs::Classes::Find(core::Name("SurfaceCamera")), "Mirror");
	REQUIRE(store.SetParent(eye, glass));
	store.GetMutable<scene::SurfaceCamera>(eye)->Face = scene::NormalId::Back;
	std::vector<render::SurfaceView> panes;
	REQUIRE(render::CollectSurfaceViews(store, panes, &view) == 1);
	std::vector<scene::DrawInstance> more(rows.begin(), rows.end());
	more.reserve(rows.size() + 2);
	scene::DrawInstance &pane = more.emplace_back();
	pane.Source = glass.Id;
	pane.Mesh = cube;
	pane.Frame.Position = {0.0f, 2.0f, -5.0f};
	pane.HalfExtent = {1.5f, 0.5f, 0.05f};
	pane.Surface = panes[0].Index;
	// What it shows of the world behind the camera.
	scene::DrawInstance &behind = more.emplace_back(rows[0]);
	behind.Source = glass.Id + 1;
	behind.Frame.Position = {0.0f, 5.0f, 5.0f};
	view.Instances = more;
	settle();
	truth("a mirror");
	const auto mirrored = shot(0);
	behind.Tint = {0.1f, 0.1f, 1.0f};
	settle();
	CHECK(shot(0) != mirrored);
	truth("a mirror of another world");

	// Four are drawn in a frame, but those that rest take no turn from the others.
	std::vector<ecs::Entity> extras;
	for (int extra = 0; extra < 4; ++extra) {
		extras.push_back(store.CreateInstance(scene::RenderCameraClass(), "More" + std::to_string(extra)));
		REQUIRE(store.SetParent(extras.back(), workspace));
		auto *lens = store.GetMutable<scene::Camera>(extras.back());
		lens->ImageWidth = lens->ImageHeight = 16;
		store.GetMutable<scene::RenderCamera>(extras.back())->FPS = 0.0f;
	}
	CHECK(step() == 4);

	// Dropped content comes back.
	settle();
	fixture.Render.DropTexture(contents[0], WORLD);
	CHECK(settle() >= 1);
	CHECK(fixture.Render.TextureHandle(contents[0], WORLD) != nullptr);
}

// Two cameras stand in one place. One rests when it can, the other is asked for each picture.
TEST_CASE(
	"a RenderCamera sleeps through what it cannot see, and its picture stays the true one",
	"[render][gpu][render-camera][.]"
) {
	gui::RegisterGuiClasses();
	scene::RegisterSceneClasses();
	FixtureDevice fixture;
	fixture.Initialise();
	ecs::Store store("render-cameras");
	const ecs::Entity workspace = scene::InstallServices(store);
	std::array<ecs::Entity, 2> cameras;
	std::array<core::Name, 2> contents;
	for (size_t at = 0; at < cameras.size(); ++at) {
		cameras[at] = store.CreateInstance(scene::RenderCameraClass(), "Twin" + std::to_string(at));
		REQUIRE(store.SetParent(cameras[at], workspace));
		auto *lens = store.GetMutable<scene::Camera>(cameras[at]);
		lens->ImageWidth = lens->ImageHeight = 96;
		store.GetMutable<scene::RenderCamera>(cameras[at])->FPS = 0.0f;
		store.Set(cameras[at], scene::Transform{core::CFrame(core::Vector3{0.0f, 3.0f, 12.0f})});
		contents[at] = scene::RenderCameraContentName(store, cameras[at]);
	}
	// A lamp beside the picture, whose light falls into it.
	const ecs::Entity stand = scene::MakePart(
		store, {.Frame = core::CFrame(core::Vector3{14.0f, 3.0f, 0.0f}), .Size = {0.2f, 0.2f, 0.2f}}
	);
	REQUIRE(store.SetParent(stand, workspace));
	const ecs::Entity lamp = store.CreateInstance(ecs::Classes::Find(core::Name("PointLight")), "Lamp");
	REQUIRE(store.SetParent(lamp, stand));
	auto light = *store.Get<scene::Light>(lamp);
	light.Range = 24.0f;
	light.Brightness = 4.0f;
	light.Shadows = true;
	store.Set(lamp, light);

	const core::Name cube(assets::BuiltinName(assets::BuiltinMesh::Cube));
	const auto box = [&](const core::Vector3 &at, const core::Vector3 &half) {
		scene::DrawInstance row;
		row.Mesh = cube;
		row.Frame.Position = at;
		row.HalfExtent = half;
		return row;
	};
	std::vector<scene::DrawInstance> rows{
		box({0, -1, 0}, {80, 0.5f, 80}), box({0, 1, -8}, {4, 1.5f, 0.5f}), box({0, 30, -78}, {1, 1, 1})
	};
	constexpr size_t FIRST = 3, MOVERS = 6;
	for (size_t part = 0; part < MOVERS; ++part) {
		rows.push_back(box({60, 1, 60}, {1, 0.4f + 0.3f * float(part), 1}));
		rows.back().Tint = {float(part % 2), float(part % 3) * 0.5f, 0.4f};
	}
	for (size_t at = 0; at < rows.size(); ++at)
		rows[at].Source = at + 1;
	render::SceneTarget target{96, 96};
	render::View view;
	view.World = 44;
	view.WorldName = WORLD;
	view.ContentOwner = WORLD;
	view.Target = &target;
	view.Instances = rows;

	render::RenderCameras pictures;
	scene::WorldLighting lighting = scene::LightingOf(store);
	lighting.Stars = {};
	lighting.Stars.Twinkle = 0.0f;
	lighting.Direction = core::Vector3{-0.6f, -0.7f, -0.2f}.Unit();
	double seconds = 0.0;
	// Whether the first one was drawn.
	const auto step = [&] {
		seconds += 1.0 / 60.0;
		fixture.Render.SetAnimationTime(seconds);
		REQUIRE(scene::RequestCameraRender(store, cameras[1]));
		const size_t drawn = pictures.Render(
			fixture.Render,
			store,
			{.Displayed = view,
			 .Lighting = lighting,
			 .Extent = {96.0f, 96.0f},
			 .Seconds = seconds,
			 .Owners = std::span(&WORLD, 1)}
		);
		REQUIRE(drawn >= 1);
		return drawn == 2;
	};
	const auto same = [&] {
		std::array<std::vector<std::byte>, 2> taken;
		for (size_t at = 0; at < taken.size(); ++at) {
			auto *const texture =
				static_cast<SDL_GPUTexture *>(fixture.Render.TextureHandle(contents[at], WORLD));
			taken[at] =
				CaptureTexture(fixture.Render, texture, contents[at], 96, 96, ImageFormat::Rgba8Unorm).Bytes;
		}
		return taken[0] == taken[1];
	};
	const auto settle = [&] {
		int quiet = 0;
		for (int frame = 0; frame < 100 && quiet < 3; ++frame)
			quiet = step() ? 0 : quiet + 1;
		CHECK(quiet == 3);
		CHECK(same());
	};
	settle();

	const auto put = [&](size_t part, const core::Vector3 &at) { rows[FIRST + part].Frame.Position = at; };
	// Someone who walks about behind it wakes nobody.
	for (int frame = 0; frame < 30; ++frame) {
		put(0, {40.0f + 0.3f * float(frame), 1.0f, 50.0f});
		CHECK_FALSE(step());
	}
	CHECK(same());
	// In sight, by the shadow of the sun, by that of the lamp, and as the last one leaves again.
	const auto wakes = [&](const char *what, const core::Vector3 &at) {
		INFO(what);
		put(0, at);
		CHECK(step());
		settle();
		put(0, {40, 1, 50});
		CHECK(step());
		settle();
	};
	wakes("in sight", {1, 1, 0});
	wakes("a shadow of the sun", {24, 26, 8});
	// The sun now throws that one's aside.
	lighting.Direction = core::Vector3{0.7f, -0.7f, 0.0f}.Unit();
	settle();
	wakes("a shadow of the lamp", {12.0f, 2, 0});
	put(0, {12.0f, 40, 0});
	CHECK(step());
	settle();
	put(0, {12.0f, 41, 0});
	CHECK(step());
	settle();

	// Anything anywhere: kept or not, the picture is the one of its twin.
	std::mt19937 random(5);
	const auto between = [&](float low, float high) {
		return std::uniform_real_distribution<float>(low, high)(random);
	};
	int kept = 0, drawn = 0;
	for (int frame = 0; frame < 200; ++frame) {
		if (frame % 50 == 0)
			lighting.Direction = core::Vector3{between(-1, 1), between(-0.9f, -0.3f), between(-1, 1)}.Unit();
		const size_t part = size_t(frame / 12) % MOVERS;
		if (frame % 12 == 0) {
			rows[FIRST + part].Frame = core::CFrame::FromAxisAngle(
				core::Vector3{between(-1, 1), 1, between(-1, 1)}.Unit(), between(0, 3)
			);
			put(part, {between(-60, 60), between(0, 28), between(-60, 60)});
		}
		(step() ? drawn : kept)++;
		INFO("frame " << frame);
		CHECK(same());
	}
	CHECK(kept > 40);
	CHECK(drawn > 40);

	// Parts that come and go, as shots do: out of sight they wake nobody.
	settle();
	uint64_t next = 100;
	const auto spawn = [&](size_t place, const core::Vector3 &at) {
		scene::DrawInstance row = box(at, {0.7f, 0.7f, 0.7f});
		row.Source = next++;
		row.Tint = {between(0, 1), between(0, 1), between(0, 1)};
		rows.insert(rows.begin() + ptrdiff_t(place), row);
		view.Instances = rows;
	};
	// The store fills the hole with the last row.
	const auto remove = [&](size_t place) {
		rows[place] = rows.back();
		rows.pop_back();
		view.Instances = rows;
	};
	for (int frame = 0; frame < 20; ++frame) {
		spawn(rows.size(), {40.0f + 0.3f * float(frame), 1.0f, 50.0f});
		if (frame > 4) remove(FIRST + MOVERS);
		CHECK_FALSE(step());
	}
	CHECK(same());
	spawn(2, {0, 1, 0});
	CHECK(step());
	settle();
	rows.erase(rows.begin() + 2);
	view.Instances = rows;
	CHECK(step());
	settle();
	kept = drawn = 0;
	for (int frame = 0; frame < 200; ++frame) {
		// Often enough apart for it to fall asleep in between.
		if (frame % 12 == 0) {
			if (rows.size() > FIRST + MOVERS + 6)
				remove(FIRST + size_t(between(0, 0.999f) * float(rows.size() - FIRST)));
			else
				spawn(
					FIRST + size_t(between(0, 0.999f) * float(rows.size() - FIRST)),
					{between(-60, 60), between(0, 28), between(-60, 60)}
				);
		}
		(step() ? drawn : kept)++;
		INFO("frame " << frame);
		CHECK(same());
	}
	CHECK(kept > 40);
	CHECK(drawn > 15);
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

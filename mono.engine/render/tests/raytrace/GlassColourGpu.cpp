// The colour glass gives what is seen through it: drawn frames against traced ones and the
// picture `reference-trace` settles on.

#include "GlassBlock.hpp"
#include "RendererTestHooks.hpp"
#include "WetStage.hpp"

#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.raytrace.glass_colour")
TEST_DEPENDS("engine.render.raytrace.lighting")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// No multiple of 64, which the images of a scene are rounded up to.
	constexpr uint32_t WIDTH = 480, HEIGHT = 270;
	constexpr core::Color3 RED{0.9f, 0.2f, 0.12f}, GREEN{0.35f, 0.85f, 0.45f}, BLUE{0.3f, 0.55f, 0.95f};
	const glm::quat AHEAD(1, 0, 0, 0);

	glm::quat Turned(float angle) {
		return glm::angleAxis(angle, glm::vec3(0, 1, 0));
	}

	// The middle of the picture, so many pixels out from it.
	glm::vec3 Middle(const HdrImage &image, uint32_t reach = 10) {
		glm::dvec3 sum(0.0);
		for (uint32_t y = 135 - reach; y < 135 + reach; ++y)
			for (uint32_t x = 240 - reach; x < 240 + reach; ++x)
				sum += glm::dvec3(image.At(x, y));
		return glm::vec3(sum / double(4 * reach * reach));
	}

	std::string Told(glm::vec3 light) {
		return std::to_string(light.r) + " " + std::to_string(light.g) + " " + std::to_string(light.b);
	}

	// How many pixels differ in the first `columns`.
	size_t Strays(const HdrImage &one, const HdrImage &other, uint32_t columns) {
		size_t count = 0;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < columns; ++x)
				count += one.At(x, y) != other.At(x, y) ? 1 : 0;
		return count;
	}

	// A wall that shines by itself five metres ahead, and clear things before it.
	struct Room : Stage {
		size_t Solid = 0;

		Room() : Stage(WIDTH, HEIGHT) {
			View.Camera.FieldOfViewRadians = 0.9f;
			scene::DrawInstance &wall = Add({0, 0, -5}, AHEAD, {14, 9}, {0, 0, 0});
			wall.EmissiveTint = {0.5f, 0.5f, 0.5f};
			wall.EmissiveStrength = 1.0f;
			Solid = Rows.size();
			assets::TextureData squares;
			squares.Width = squares.Height = 2;
			squares.Format = assets::TextureFormat::RGBA8;
			for (const int level : {255, 0, 0, 255})
				for (int channel = 0; channel < 4; ++channel)
					squares.Pixels.push_back(std::byte(channel < 3 ? level : 255));
			REQUIRE(Fixture.Render.AddTexture(core::Name("glass.squares"), squares));
		}

		void Bare() {
			Rows.resize(Solid);
		}

		// The built-in block, which bends the look.
		scene::DrawInstance &
		Block(glm::vec3 at, glm::quat turn, glm::vec3 size, core::Color3 colour, float thickness) {
			scene::DrawInstance &row = Add(at, turn, {size.x, size.y}, colour);
			row.Mesh = {};
			row.HalfExtent.Z = size.z * 0.5f;
			row.TransmissionFactor = 1.0f;
			row.IndexOfRefraction = 1.5f;
			row.Thickness = thickness;
			row.SpecularFactor = 1.0f;
			row.RoughnessMap = row.MetalnessMap = core::Name("stage.black");
			return row;
		}

		scene::DrawInstance &Sheet(glm::vec3 at, glm::quat turn, core::Color3 colour) {
			scene::DrawInstance &row = Block(at, turn, {1.6f, 1.6f, 1.0f}, colour, 0.0f);
			row.Mesh = core::Name("stage.panel");
			row.IndexOfRefraction = 1.0f;
			return row;
		}

		HdrImage Seen(const std::string &name, int frames) {
			++View.Slot;
			for (int frame = 0; frame < frames; ++frame)
				Draw();
			const HdrImage image = Capture("image-export");
			image.Save("tint-" + name);
			return image;
		}
	};

	struct Case {
		const char *Name;
		// Adds the clear things, white ones if so told.
		std::function<void(Room &, bool white)> Add;
	};

	const std::vector<Case> &Cases() {
		constexpr core::Color3 WHITE{1, 1, 1};
		static const std::vector<Case> cases{
			{"a red sheet",
			 [=](Room &room, bool white) { room.Sheet({0, 0, -3}, AHEAD, white ? WHITE : RED); }},
			{"a red sheet aslant",
			 [=](Room &room, bool white) { room.Sheet({0, 0, -3}, Turned(0.8f), white ? WHITE : RED); }},
			{"a thick green block",
			 [=](Room &room, bool white) {
				 room.Block({0, 0, -3}, AHEAD, {1.6f, 1.6f, 1.0f}, white ? WHITE : GREEN, 0.6f);
			 }},
			{"a thick block aslant",
			 [=](Room &room, bool white) {
				 room.Block({0, 0, -3}, Turned(0.5f), {2.4f, 1.6f, 0.8f}, white ? WHITE : GREEN, 0.6f);
			 }},
			{"a block half in the wall",
			 [=](Room &room, bool white) {
				 room.Block({0, 0, -5}, AHEAD, {1.6f, 1.6f, 1.2f}, white ? WHITE : GREEN, 0.6f);
			 }},
			{"two panes in a row",
			 [=](Room &room, bool white) {
				 room.Block({0, 0, -2.5f}, AHEAD, {1.6f, 1.6f, 0.06f}, white ? WHITE : GREEN, 0.06f);
				 room.Block({0, 0, -3.5f}, Turned(0.4f), {2.2f, 1.6f, 0.06f}, white ? WHITE : BLUE, 0.06f);
			 }},
			{"a sheet and a block",
			 [=](Room &room, bool white) {
				 room.Block({0, 0, -2.6f}, AHEAD, {1.6f, 1.6f, 0.5f}, white ? WHITE : BLUE, 0.5f);
				 room.Sheet({0, 0, -3.6f}, AHEAD, white ? WHITE : GREEN);
			 }},
			{"a ball off its middle",
			 [=](Room &room, bool white) {
				 room.Block({0.4f, 0.2f, -3}, AHEAD, {1.6f, 1.6f, 1.6f}, white ? WHITE : GREEN, 0.8f).Mesh =
					 core::Name("engine.Sphere");
			 }},
			{"a block round the eye",
			 [=](Room &room, bool white) {
				 room.Block({0, 0, -1}, AHEAD, {3, 3, 4}, white ? WHITE : GREEN, 2.0f);
			 }},
			{"a pane with a picture", [=](Room &room, bool white) {
				 scene::DrawInstance &pane = room.Block({0, 0, -3}, AHEAD, {1.6f, 1.6f, 0.1f}, WHITE, 0.1f);
				 if (!white) pane.Texture = core::Name("glass.squares");
			 }},
		};
		return cases;
	}
}

TEST_CASE("drawn glass has the colour rays give it", "[render][gpu][raytrace][.]") {
	Room room;
	std::vector<glm::vec3> drawn;
	for (const std::string kind : {"Drawn", "Ray Traced Quality", "Reference"}) {
		const bool truth = kind == "Reference";
		if (!truth) room.Use(kind == "Drawn" ? Raster() : FullSize(kind.c_str()));
		size_t at = 0;
		for (const Case &one : Cases()) {
			// What is left of the light behind it, beside white glass of the same form.
			const auto look = [&](bool white) {
				room.Bare();
				one.Add(room, white);
				const std::string name = std::string(one.Name) + (white ? " white " : " ") + kind;
				return Middle(truth ? TracedTruth(room, 64, 8) : room.Seen(name, kind == "Drawn" ? 2 : 30));
			};
			const glm::vec3 left = look(false) / look(true);
			if (kind == "Drawn") {
				drawn.push_back(left);
				continue;
			}
			UNSCOPED_INFO(
				kind << ", " << one.Name << ": drawn " << Told(drawn[at]) << ", rays " << Told(left)
			);
			for (int channel = 0; channel < 3; ++channel)
				CHECK(std::abs(drawn[at][channel] - left[channel]) < 0.02f * left[channel] + 0.004f);
			++at;
		}
	}
}

TEST_CASE("glass without colour is drawn as it was", "[render][gpu][.]") {
	Room room;
	room.Use(Raster());
	room.View.Lighting.Direct = {1.6f, 1.5f, 1.35f};
	room.View.Lighting.Direction = {0.35f, -0.8f, -0.45f};
	// A wall on which glass that bends is seen to.
	room.Rows.front().EmissiveMap = core::Name("glass.squares");
	// @param columns How much of the picture is compared, from the left.
	const auto same = [&](const char *name, uint32_t columns = WIDTH) {
		INFO(name);
		const HdrImage with = room.Seen(std::string("white ") + name, 2);
		test_support::EyeTintOff.Arm();
		const HdrImage without = room.Seen(std::string("white off ") + name, 2);
		test_support::EyeTintOff.Disarm();
		CHECK(Strays(with, without, columns) == 0);
		return with;
	};
	const HdrImage bare = same("nothing");
	room.Block({0.4f, 0, -3}, Turned(0.4f), {1.6f, 1.6f, 0.5f}, {1, 1, 1}, 0.2f);
	room.Sheet({-0.6f, 0.2f, -2.4f}, Turned(-0.3f), {1, 1, 1}).IndexOfRefraction = 1.5f;
	const HdrImage white = same("two");
	CHECK(Strays(white, bare, WIDTH) > 0);
	// White by its picture, which the pass cannot know: it adds up nothing.
	room.Rows.back().Texture = {};
	room.Rows[room.Rows.size() - 2].Texture = {};
	const HdrImage plain = same("no pictures");
	// A coloured one far beside them changes nothing where they are.
	room.Block({2.2f, 0, -4}, AHEAD, {0.4f, 0.4f, 0.1f}, RED, 0.1f);
	CHECK(Strays(same("and red", WIDTH * 5 / 8), plain, WIDTH * 5 / 8) == 0);
	// A flat pane that does not bend leaves what is behind it to the byte.
	room.Bare();
	room.Sheet({0, 0, -3}, AHEAD, {1, 1, 1}).Texture = {};
	CHECK(Strays(same("flat"), bare, WIDTH) == 0);

	// Values nothing should have. The wall keeps an honest colour.
	const float junk = std::numeric_limits<float>::quiet_NaN(),
				endless = std::numeric_limits<float>::infinity();
	room.Rows.front().EmissiveMap = {};
	room.Bare();
	const glm::vec3 most = Middle(room.Seen("bare", 2));
	for (const core::Color3 colour : {core::Color3{junk, junk, junk}, {-4, 0, 2}, {endless, 9, 1}}) {
		for (const float thickness : {0.1f, 0.0f, junk, endless}) {
			room.Bare();
			room.Block({0, 0, -3}, Turned(0.2f), {1.6f, 1.6f, 0.1f}, colour, 0.1f).Thickness = thickness;
			const glm::vec3 light = Middle(room.Seen("junk", 2));
			CAPTURE(colour.R, colour.G, colour.B, thickness, Told(light));
			for (int channel = 0; channel < 3; ++channel) {
				CHECK(light[channel] >= 0.0f);
				CHECK(light[channel] <= 1.02f * most[channel]);
			}
		}
	}
	// An eye in a block has the metres it looks through before it. A pane behind it counts for nothing.
	room.Bare();
	room.Block({0, 0, 0}, AHEAD, {1.6f, 1.6f, 1.6f}, GREEN, 0.5f);
	room.Block({0, 0, 3}, AHEAD, {1.6f, 1.6f, 0.1f}, RED, 0.1f);
	const glm::vec3 within = Middle(room.Seen("within", 2)) / most,
					paper = glm::pow(glm::vec3(GREEN.R, GREEN.G, GREEN.B), glm::vec3(0.8f / 0.5f));
	CAPTURE(Told(within), Told(paper));
	CHECK(glm::all(glm::lessThan(glm::abs(within - paper), glm::vec3(0.02f))));
}

TEST_CASE("a thin pane shows what is behind it in its place, however it is turned", "[render][gpu][.]") {
	Room room;
	room.Use(Raster());
	room.Rows.front().EmissiveMap = core::Name("glass.squares");
	const HdrImage bare = room.Seen("place bare", 2);
	for (const float turn : {0.0f, 0.4f, 0.8f, -0.8f}) {
		room.Bare();
		room.Block({0, 0, -3}, Turned(turn), {2.0f, 1.6f, 0.02f}, {1, 1, 1}, 0.02f).SpecularFactor = 0.0f;
		const HdrImage seen = room.Seen("place " + std::to_string(turn), 2);
		// The edges of the squares may move by the thickness of the pane, which is a pixel here.
		size_t moved = 0;
		for (uint32_t y = 105; y < 165; ++y)
			for (uint32_t x = 200; x < 280; ++x)
				moved += std::abs(seen.At(x, y).g - bare.At(x, y).g) > 0.1f ? 1 : 0;
		INFO("turned " << turn << ": " << moved << " of 4800 pixels show something else");
		CHECK(moved <= 180);
	}
}

TEST_CASE("glass has its colour in a mirror and past a mouth", "[render][gpu][portal][wormhole][.]") {
	Room room;
	room.Use(Raster());
	scene::RegisterSceneClasses();
	// The eye has its back to the wall and the glass.
	const glm::quat turned = Turned(std::numbers::pi_v<float>);
	room.View.CameraFrame = core::CFrame({0, 0, 0}, turned);
	std::array<SurfaceView, 1> surfaces;
	struct Glass {
		const char *Name;
		std::function<void(Room &, core::Color3)> Add;
		glm::vec3 Leaves;
	};
	const auto deep = [](core::Color3 colour, float times) {
		return glm::pow(glm::vec3(colour.R, colour.G, colour.B), glm::vec3(times));
	};
	const std::vector<Glass> glasses{
		{"a sheet",
		 [](Room &stage, core::Color3 colour) { stage.Sheet({0, 0, -3}, AHEAD, colour); },
		 deep(GREEN, 1.0f)},
		{"a block",
		 [](Room &stage, core::Color3 colour) {
			 stage.Block({0, 0, -3}, AHEAD, {1.6f, 1.6f, 1.0f}, colour, 0.6f);
		 },
		 deep(GREEN, 1.0f / 0.6f)},
		{"two in a row",
		 [](Room &stage, core::Color3 colour) {
			 stage.Block({0, 0, -2.5f}, AHEAD, {1.6f, 1.6f, 0.06f}, colour, 0.06f);
			 stage.Sheet({0, 0, -3.5f}, AHEAD, colour);
		 },
		 deep(GREEN, 2.0f)},
	};
	const auto shows = [&](const std::string &where) {
		const size_t solid = room.Rows.size();
		for (const Glass &glass : glasses) {
			const auto look = [&](core::Color3 colour) {
				room.Rows.resize(solid);
				glass.Add(room, colour);
				// The far side is small in a ball.
				return Middle(room.Seen(where + " " + glass.Name + (colour.R < 1.0f ? "" : " white"), 8), 2);
			};
			const glm::vec3 white = look({1, 1, 1}), left = look(GREEN) / white;
			INFO(where << ", " << glass.Name << ": " << Told(left) << ", white " << Told(white));
			CHECK(white.g > 0.3f);
			for (int channel = 0; channel < 3; ++channel)
				CHECK(std::abs(left[channel] - glass.Leaves[channel]) < 0.02f);
		}
		room.Rows.resize(solid);
	};

	// The wall behind the glass, then the sky there.
	const auto check = [&](const std::string &where) {
		shows(where);
		const core::CFrame stood = room.Rows.front().Frame;
		room.Rows.front().Frame.Position = {0, 0, 60};
		scene::Environment &environment = room.View.Lighting.EnvironmentState;
		environment.Skybox = scene::SkyboxSource::Compute;
		environment.SkyCompute.Zenith = environment.SkyCompute.Horizon =
			environment.SkyCompute.Ground = {0.7f, 0.7f, 0.7f};
		environment.SkyCompute.SunSize = 0.0f;
		environment.SkyCompute.Enabled = true;
		shows(where + " to the sky");
		environment = {};
		room.Rows.front().Frame = stood;
	};

	SECTION("a mirror") {
		scene::SurfacePane pane;
		pane.Centre = {0, 0, 4};
		pane.Normal = {0, 0, -1};
		pane.First = {2, 0, 0};
		pane.Second = {0, 1.5f, 0};
		const auto eye = scene::ReflectCamera(pane, room.View.CameraFrame, {});
		SurfaceView &surface = surfaces[0];
		surface.Index = 0;
		surface.Frame = eye.Frame;
		surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
		surface.PaneCentre = pane.Centre;
		surface.PaneNormal = pane.Normal;
		surface.PaneFirst = pane.First;
		surface.PaneSecond = pane.Second;
		surface.Width = WIDTH;
		surface.Height = HEIGHT;
		scene::DrawInstance &row = room.Add({0, 0, 4.05f}, AHEAD, {4, 3}, {1, 1, 1});
		row.Mesh = {};
		row.HalfExtent.Z = 0.04f;
		row.Surface = surface.Index;
		row.CastShadow = false;
		room.View.Surfaces = surfaces;
		check("mirror");
	}
	SECTION("a mouth") {
		test_support::WormholeSynchronousBake.Arm();
		for (const scene::WormholeShape shape : {scene::WormholeShape::Box, scene::WormholeShape::Sphere}) {
			const bool ball = shape == scene::WormholeShape::Sphere;
			auto &light = room.View.Lighting;
			light.WormholeCount = 1;
			scene::WormholeState &pair = light.Wormholes[0];
			pair = {};
			// Out of the second one looks where the eye has its back.
			pair.FrameA = core::CFrame({0, 0, 3}, turned);
			pair.FrameB = core::CFrame({0, 0, 0.5f}, AHEAD);
			pair.EntityA = 900;
			pair.EntityB = 901;
			pair.Shape = shape;
			pair.Size = ball ? core::Vector3{1.5f, 1.5f, 1.5f} : core::Vector3{3, 2.4f, 0.1f};
			pair.Depth = ball ? 0.25f : 0.01f;
			pair.Softness = ball ? 0.2f : 0.01f;
			check(ball ? "ball" : "door");
		}
		test_support::WormholeSynchronousBake.Disarm();
	}
}

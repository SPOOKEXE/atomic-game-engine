// The sun on a pool behind clear things: how its colour reaches the bed and the net of light on
// it, in drawn frames, in traced ones and in the picture `reference-trace` settles on.

#include "../raytrace/GlassBlock.hpp"
#include "../raytrace/WetStage.hpp"
#include "RendererTestHooks.hpp"

#include <engine/testing/Suite.hpp>

#include <cmath>
#include <limits>
#include <optional>
#include <string>

TEST_SUITE_ID("engine.render.water.glass")
TEST_DEPENDS("engine.render.raytrace.water")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// No multiple of 64, which the images of a scene are rounded up to.
	constexpr uint32_t WIDTH = 480, HEIGHT = 270;
	constexpr core::Color3 RED{0.9f, 0.2f, 0.12f};
	constexpr float PANE = 0.06f;

	// Pixels from `Low` up to `High`.
	struct Patch {
		glm::uvec2 Low, High;

		glm::vec3 Mean(const HdrImage &image) const {
			return Sum(image, [](glm::dvec3 light) { return light; });
		}

		// How far one picture strays from another there, in each colour.
		glm::vec3 Apart(const HdrImage &one, const HdrImage &other) const {
			glm::dvec3 sum(0.0);
			for (uint32_t y = Low.y; y < High.y; ++y)
				for (uint32_t x = Low.x; x < High.x; ++x) {
					const glm::dvec3 apart = glm::dvec3(one.At(x, y)) - glm::dvec3(other.At(x, y));
					sum += apart * apart;
				}
			return glm::sqrt(glm::vec3(sum / double(Count())));
		}

		size_t Count() const {
			return size_t(High.x - Low.x) * (High.y - Low.y);
		}

		template <typename Of> glm::vec3 Sum(const HdrImage &image, Of of) const {
			glm::dvec3 sum(0.0);
			for (uint32_t y = Low.y; y < High.y; ++y)
				for (uint32_t x = Low.x; x < High.x; ++x)
					sum += of(glm::dvec3(image.At(x, y)));
			return glm::vec3(sum / double(Count()));
		}
	};

	struct Pool : WetStage {
		ecs::Entity Water;
		size_t Solid = 0;

		// A pale bed a metre under water, seen from over it. The panes hang over the eye.
		Pool() : WetStage(WIDTH, HEIGHT) {
			Add({0, -1.0f, -3.0f}, UPWARDS, {14, 14}, {0.7f, 0.7f, 0.7f});
			Water = Fill(scene::WaterShape::Rectangle, {0, 0, -3}, {14, 1.1f, 14});
			View.CameraFrame = core::CFrame::Angles(-1.1f, 0.0f, 0.0f);
			View.CameraFrame.Position = {0.0f, 2.2f, -1.0f};
			Solid = Rows.size();
			assets::TextureData squares;
			squares.Width = squares.Height = 2;
			squares.Format = assets::TextureFormat::RGBA8;
			for (const int level : {255, 0, 0, 255})
				for (int channel = 0; channel < 4; ++channel)
					squares.Pixels.push_back(std::byte(channel < 3 ? level : 255));
			REQUIRE(Fixture.Render.AddTexture(core::Name("glass.squares"), squares));
		}

		// The bed under the middle of the picture.
		glm::vec3 Middle() const {
			return {0.0f, -1.0f, -1.0f - 3.2f / std::tan(1.1f)};
		}

		// A level pane whose light falls round the middle of the picture. `high` metres over the
		// bed, which no eye here looks at.
		scene::DrawInstance &Hang(float high, float thick, core::Color3 colour, float side = 5.0f) {
			const glm::vec3 way =
				glm::vec3(View.Lighting.Direction.X, View.Lighting.Direction.Y, View.Lighting.Direction.Z);
			return AddGlass(
				*this, Middle() - way * (high / -way.y), UPWARDS, {side, side, thick}, colour, PANE
			);
		}

		void Bare() {
			Rows.resize(Solid);
		}
	};

	// What a pane's colour is after `metres` straight down through it, along the light's way.
	glm::vec3 OnPaper(const Pool &pool, core::Color3 colour, float metres) {
		const auto &way = pool.View.Lighting.Direction;
		const float longer = glm::length(glm::vec3(way.X, way.Y, way.Z)) / -way.Y;
		return glm::pow(glm::vec3(colour.R, colour.G, colour.B), glm::vec3(metres * longer / PANE));
	}

	std::string Told(glm::vec3 light) {
		return std::to_string(light.r) + " " + std::to_string(light.g) + " " + std::to_string(light.b);
	}
}

TEST_CASE("clear things over a pool colour the sun on its bed", "[render][gpu][water][raytrace][.]") {
	Pool pool;
	const Patch middle{{200, 115}, {280, 155}};
	std::optional<glm::vec3> drawn;
	for (const std::string kind : {"Drawn", "Ray Traced Quality", "Path Traced", "Reference"}) {
		const bool traced = kind != "Drawn", truth = kind == "Reference";
		if (!truth) pool.Use(traced ? FullSize(kind.c_str()) : Raster());
		const auto look = [&](const std::string &name) {
			const HdrImage image = truth ? pool.Truth("glass-" + name)
										 : pool.Settled("glass-" + name + "-" + kind, traced ? 40 : 3);
			return middle.Mean(image);
		};
		pool.Bare();
		const glm::vec3 bare = look("bare");
		// Without the sun: the board lets nothing of it through.
		scene::DrawInstance &board = pool.Hang(6.0f, PANE, {0.5f, 0.5f, 0.5f});
		board.TransmissionFactor = board.Thickness = 0.0f;
		const glm::vec3 dark = look("dark");
		CAPTURE(kind, Told(bare), Told(dark));
		CHECK(glm::all(glm::greaterThan(bare, dark * 1.5f)));
		// What is left of the sun, one colour at a time.
		const auto left = [&](const std::string &name) { return (look(name) - dark) / (bare - dark); };
		const auto agree = [&](const char *what, glm::vec3 seen, glm::vec3 paper, float off) {
			UNSCOPED_INFO(kind << ", " << what << ": seen " << Told(seen) << ", on paper " << Told(paper));
			for (int channel = 0; channel < 3; ++channel)
				CHECK(std::abs(seen[channel] - paper[channel]) < off);
		};
		// Light that lands beside a pane still comes round to the bed under it.
		const float off = traced ? 0.05f : 0.02f;

		pool.Bare();
		pool.Hang(6.0f, PANE, RED);
		const glm::vec3 one = left("pane"), paper = OnPaper(pool, RED, PANE);
		agree("a red pane", one, paper, off);
		// Red light on the bed, and little else.
		CHECK(one.r > 3.0f * one.g);

		pool.Hang(5.0f, PANE, {0.5f, 0.9f, 0.9f});
		agree("two panes", left("two"), paper * OnPaper(pool, {0.5f, 0.9f, 0.9f}, PANE), off);

		pool.Bare();
		pool.Hang(6.0f, 3.0f * PANE, RED);
		const glm::vec3 thick = left("thick");
		agree("a thick one", thick, OnPaper(pool, RED, 3.0f * PANE), off);
		CHECK(thick.r < one.r - 0.05f);

		// A sheet has its colour once, however the light falls on it.
		pool.Bare();
		pool.Hang(6.0f, PANE, RED).Thickness = 0.0f;
		const glm::vec3 sheet(RED.R, RED.G, RED.B);
		agree("a sheet with two sides", left("sheet"), sheet * sheet, off);

		// A solid with a picture on it has the mean of the picture all through: of black and white
		// squares, half.
		pool.Bare();
		pool.Hang(6.0f, PANE, {1, 1, 1}).Texture = core::Name("glass.squares");
		agree("one with a picture", left("picture"), OnPaper(pool, {0.5f, 0.5f, 0.5f}, PANE), off);

		pool.Bare();
		scene::DrawInstance &pale = pool.Hang(6.0f, PANE, RED);
		pale.CastShadow = false;
		agree("one that casts no shadow", left("shadowless"), glm::vec3(1.0f), off);
	}
}

TEST_CASE("a drawn pool without clear things over it is as it was", "[render][gpu][water][.]") {
	Pool pool;
	auto *look = pool.Store.GetMutable<scene::WaterAppearance>(pool.Water);
	look->Caustics = look->Ripples = 1.0f;
	const Patch middle{{200, 115}, {280, 155}};
	pool.Use(Raster());
	const HdrImage bare = pool.Settled("alone", 3);
	const auto same = [&](const char *name) {
		INFO(name);
		CHECK(pool.Settled(std::string("alone-") + name, 3).Pixels == bare.Pixels);
	};
	{
		test_support::SunTintOff.Arm();
		same("without-the-pass");
		pool.Hang(6.0f, PANE, RED);
		same("pane-without-the-pass");
		test_support::SunTintOff.Disarm();
	}
	const HdrImage red = pool.Settled("alone-red", 3);
	CHECK(middle.Mean(red).g < 0.8f * middle.Mean(bare).g);
	// It moves off, and is gone.
	pool.Rows.back().Frame.Position.X += 40.0f;
	same("moved");
	pool.Rows.back().Frame.Position.X -= 40.0f;
	CHECK(pool.Settled("alone-back", 3).Pixels == red.Pixels);
	pool.Bare();
	same("deleted");

	// Values nothing should have. The bed keeps an honest colour.
	const float junk = std::numeric_limits<float>::quiet_NaN(),
				endless = std::numeric_limits<float>::infinity();
	for (const core::Color3 colour : {core::Color3{junk, junk, junk}, {-4, 0, 2}, {endless, 9, 1}}) {
		for (const float thickness : {PANE, 0.0f, junk, endless}) {
			pool.Bare();
			pool.Hang(6.0f, PANE, colour).Thickness = thickness;
			const HdrImage seen = pool.Settled("alone-junk", 2);
			const glm::vec3 light = middle.Mean(seen), most = middle.Mean(bare);
			CAPTURE(colour.R, colour.G, colour.B, thickness, Told(light));
			for (int channel = 0; channel < 3; ++channel) {
				CHECK(light[channel] >= 0.0f);
				CHECK(light[channel] <= 1.02f * most[channel]);
			}
		}
	}
}

TEST_CASE("the net of light on a bed is the sun's alone", "[render][gpu][water][.]") {
	Pool pool;
	// Which way the relief of a flat board leans: its red and green are the slopes.
	const auto relief = [&](const char *name, glm::vec3 normal) {
		assets::TextureData map;
		map.Width = map.Height = 1;
		map.Format = assets::TextureFormat::RGBA8;
		for (int channel = 0; channel < 3; ++channel)
			map.Pixels.push_back(std::byte(std::lround((normal[channel] * 0.5f + 0.5f) * 255.0f)));
		map.Pixels.push_back(std::byte{255});
		REQUIRE(pool.Fixture.Render.AddTexture(core::Name(name), map));
		return core::Name(name);
	};
	// Three boards side by side over the bed: one that leans to the sun, one that leans from it as
	// far as the sun stands low, and one that shines by itself.
	const glm::vec3 at = pool.Middle() + glm::vec3(0, 0.02f, 0);
	const auto &way = pool.View.Lighting.Direction;
	const glm::vec3 toSun = -glm::normalize(glm::vec3(way.X, way.Y, way.Z));
	// The green of a relief leans down the picture.
	const glm::vec3 own = glm::inverse(UPWARDS) * toSun * glm::vec3(1, -1, 1);
	const glm::vec3 away = glm::normalize(glm::vec3(-own.x, -own.y, 0.3f * own.z));
	pool.Add(at - glm::vec3(1.2f, 0, 0), UPWARDS, {1.2f, 1.2f}, {0.7f, 0.7f, 0.7f}).NormalMap =
		relief("glass.to", own);
	pool.Add(at, UPWARDS, {1.2f, 1.2f}, {0.7f, 0.7f, 0.7f}).NormalMap = relief("glass.from", away);
	scene::DrawInstance &lamp =
		pool.Add(at + glm::vec3(1.2f, 0, 0), UPWARDS, {1.2f, 1.2f}, {0.0f, 0.0f, 0.0f});
	lamp.EmissiveTint = {0.5f, 0.5f, 0.5f};
	lamp.EmissiveStrength = 1.0f;
	pool.Solid = pool.Rows.size();
	// Pixels a metre on the bed under the middle of the picture.
	const float metre = float(HEIGHT) * 0.5f / std::tan(0.55f) / (3.2f / std::sin(1.1f));
	const auto board = [&](float x) {
		const glm::vec2 half(0.35f * metre, 0.25f * metre);
		const glm::vec2 centre(WIDTH * 0.5f + x * metre, HEIGHT * 0.5f);
		return Patch{glm::uvec2(centre - half), glm::uvec2(centre + half)};
	};
	const Patch towards = board(-1.2f), from = board(0.0f), shines = board(1.2f);

	auto *look = pool.Store.GetMutable<scene::WaterAppearance>(pool.Water);
	look->Ripples = 1.0f;
	const auto net = [&](const std::string &name) {
		look = pool.Store.GetMutable<scene::WaterAppearance>(pool.Water);
		look->Caustics = 0.0f;
		const HdrImage without = pool.Settled("net-off-" + name, 40);
		look->Caustics = 1.0f;
		return std::pair(without, pool.Settled("net-" + name, 40));
	};
	for (const std::string kind : {"Drawn", "Ray Traced Quality", "Path Traced"}) {
		pool.Use(kind == "Drawn" ? Raster() : FullSize(kind.c_str()));
		// Above the water and in it.
		for (const bool under : {false, true}) {
			pool.View.CameraFrame.Position = {0.0f, 2.2f, -1.0f};
			if (under) {
				const glm::vec3 back =
					pool.View.CameraFrame.Rotation() * glm::vec3(0, 0, 0.95f / std::sin(1.1f));
				const glm::vec3 eye = pool.Middle() + back * 0.999f;
				pool.View.CameraFrame.Position = {eye.x, eye.y - 0.05f, eye.z};
			}
			pool.Bare();
			const std::string name = kind + (under ? "-under" : "");
			const auto [plain, netted] = net(name);
			if (under) {
				// Too near to hold all three. What it looks at leans from the sun.
				const Patch whole{{200, 115}, {280, 155}};
				const glm::vec3 share = whole.Apart(plain, netted) / whole.Mean(plain);
				CAPTURE(name, Told(share));
				CHECK(share.g < 0.02f);
				continue;
			}
			const glm::vec3 bright = towards.Apart(plain, netted), dull = from.Apart(plain, netted),
							own_ = shines.Apart(plain, netted);
			CAPTURE(name, Told(bright), Told(dull), Told(own_));
			CHECK(bright.g > 0.05f * towards.Mean(plain).g);
			CHECK(dull.g < 0.15f * bright.g);
			CHECK(own_.g < 0.05f * bright.g);

			// Under a red pane the net is red.
			pool.Hang(6.0f, PANE, RED);
			const auto [plainRed, nettedRed] = net(name + "-red");
			const glm::vec3 red = towards.Apart(plainRed, nettedRed) / bright,
							paper = OnPaper(pool, RED, PANE);
			CAPTURE(Told(red), Told(paper));
			for (int channel = 0; channel < 3; ++channel)
				CHECK(std::abs(red[channel] - paper[channel]) < 0.06f);
		}
	}
}

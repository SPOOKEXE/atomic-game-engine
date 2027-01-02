// The edges of things that ride with the camera while the ground races by behind them: a
// chased car, a rail on it, a bar under its window. And what must leave no ghost: a thing
// that crosses a still ground, and see-through ones, which have no motion of their own.

#include "../StageFixture.hpp"
#include "UpscaleFrame.hpp"

#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.ridingedges")
TEST_DEPENDS("engine.render.upscale")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 256, HEIGHT = 160, FINE = 4;
	constexpr int FRAMES = 40, SEEN = 6;
	// How far off things and the ground stand, and how things are turned. The view is 90
	// degrees high.
	constexpr float NEAR = 4.0f, FAR = 10.0f, TILT = 0.12f;
	// Pixels a unit covers.
	constexpr float NEAR_SCALE = 0.5f * float(HEIGHT) / NEAR, FAR_SCALE = 0.5f * float(HEIGHT) / FAR;
	const glm::quat TILTED = glm::angleAxis(TILT, glm::vec3(0, 0, 1));

	struct Bar {
		const char *Name;
		glm::vec2 At, Size;
	};
	constexpr std::array<Bar, 3> BARS{{
		{"a body", {-3.2f, 2.2f}, {4.0f, 1.2f}},
		{"a rail", {-3.2f, 0.2f}, {4.0f, 0.08f}},
		{"a bar under a pane", {2.8f, 1.4f}, {4.0f, 0.3f}},
	}};

	// A wall of green and blue spots of a pixel and of four. Things are red, so the red
	// light of a pixel says how much of it they cover.
	void AddGround(Stage &stage) {
		constexpr uint32_t SIDE = 64, SPOT = 4;
		uint32_t seed = 7;
		const auto next = [&] { return (seed = seed * 1664525u + 1013904223u) >> 24; };
		std::vector<uint32_t> spots(SIDE / SPOT * (SIDE / SPOT));
		for (uint32_t &spot : spots)
			spot = next();
		assets::TextureData picture;
		picture.Width = picture.Height = SIDE;
		picture.Format = assets::TextureFormat::RGBA8;
		for (uint32_t y = 0; y < SIDE; ++y)
			for (uint32_t x = 0; x < SIDE; ++x) {
				const auto light = std::byte((next() + spots[y / SPOT * (SIDE / SPOT) + x / SPOT]) / 2);
				picture.Pixels.insert(picture.Pixels.end(), {std::byte{0}, light, light, std::byte{255}});
			}
		REQUIRE(stage.Fixture.Render.AddTexture(core::Name("riding.ground"), picture));
		constexpr float TILE = float(SIDE) / FAR_SCALE;
		for (int column = -3; column < 7; ++column)
			for (int row = -2; row < 2; ++row)
				stage
					.Add(
						{TILE * float(column), TILE * (float(row) + 0.5f), -FAR},
						glm::quat(1, 0, 0, 0),
						{TILE, TILE},
						{1, 1, 1}
					)
					.Texture = core::Name("riding.ground");
	}

	// The scene as it stands, drawn large and averaged down.
	HdrImage Truth(Stage &stage) {
		const SceneTarget target = stage.Target;
		const core::Name pipeline = stage.View.Pipeline;
		stage.Target.Width *= FINE;
		stage.Target.Height *= FINE;
		stage.View.Pipeline = core::Name("truth");
		stage.View.Slot += 7;
		stage.Use(Raster());
		const HdrImage large = stage.Capture("image-export");
		stage.View.Slot -= 7;
		stage.View.Pipeline = pipeline;
		stage.Target = target;
		HdrImage small{target.Width, target.Height, {}};
		for (uint32_t y = 0; y < small.Height; ++y)
			for (uint32_t x = 0; x < small.Width; ++x) {
				glm::vec3 sum{0.0f};
				for (uint32_t sample = 0; sample < FINE * FINE; ++sample)
					sum += large.At(x * FINE + sample % FINE, y * FINE + sample / FINE);
				small.Pixels.emplace_back(sum / float(FINE * FINE), 1.0f);
			}
		return small;
	}

	// How far the long edges of a bar are from where they should be, column by column, in
	// pixels: the mean square about their mean, so a bar a little wide has no steps.
	float Steps(const HdrImage &image, const HdrImage &truth, const Bar &bar) {
		const float middle = float(WIDTH) * 0.5f + bar.At.x * NEAR_SCALE;
		const float line = float(HEIGHT) * 0.5f - bar.At.y * NEAR_SCALE;
		const float reach = bar.Size.x * NEAR_SCALE * 0.42f, half = bar.Size.y * NEAR_SCALE * 0.5f;
		// One with less than a few pixels across has both edges in one look.
		const bool thin = half < 2.0f;
		float steps = 0.0f;
		for (const float side : {-1.0f, 1.0f}) {
			float sum = 0.0f, squares = 0.0f;
			int count = 0;
			for (int x = int(middle - reach); x < int(middle + reach); ++x, ++count) {
				const float along = line - (float(x) + 0.5f - middle) * std::tan(TILT);
				const int edge = int(thin ? along : along + side * half);
				const float full = thin ? 0.8f : truth.At(x, int(along)).r;
				float apart = 0.0f;
				for (int y = edge - 3; y <= edge + 3; ++y)
					if (thin || side * float(y - int(along)) >= 0.0f)
						apart += (image.At(x, y).r - truth.At(x, y).r) / full;
				sum += apart;
				squares += apart * apart;
			}
			const float mean = sum / float(count);
			steps += 0.5f * (squares / float(count) - mean * mean);
		}
		return steps;
	}

	void Prepare(Stage &stage, const char *method = "fsr2", float scale = 2.0f / 3.0f) {
		stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {1, 1, 1};
		AddGround(stage);
		stage.Use(UpscaledFrame(method, scale) + ExportNode("image-export", "upscaled"));
	}
}

TEST_CASE("what rides with the camera keeps its edges at speed", "[render][upscale][gpu]") {
	// Each bar's steps while the ground goes by `speed` pixels a frame.
	const auto ride = [](float speed) {
		Stage stage(WIDTH, HEIGHT);
		Prepare(stage);
		const size_t first = stage.Rows.size();
		for (const Bar &bar : BARS)
			stage.Add({bar.At.x, bar.At.y, -NEAR}, TILTED, bar.Size, {0.8f, 0.02f, 0.02f});
		stage.Add({2.8f, 1.4f, -NEAR + 0.05f}, TILTED, {4.4f, 2.0f}, {0.0f, 0.2f, 0.5f}).Transparency = 0.6f;
		const std::vector<scene::DrawInstance> begin = stage.Rows;
		// A camera that chases never keeps its thing quite still.
		const auto put = [&](int frame) {
			const float eye = speed / FAR_SCALE * float(frame);
			const float sway = 0.85f * std::sin(0.35f * float(frame)) / NEAR_SCALE;
			stage.View.CameraFrame.Position.X = eye;
			for (size_t row = first; row < begin.size(); ++row) {
				stage.Rows[row].Frame.Position.X = begin[row].Frame.Position.X + eye + sway;
				stage.Rows[row].Frame.Position.Y = begin[row].Frame.Position.Y + 0.7f * sway;
			}
			return glm::vec2(sway, 0.7f * sway);
		};
		std::vector<HdrImage> images;
		for (int frame = 0; frame < FRAMES; ++frame) {
			put(frame);
			if (frame < FRAMES - SEEN)
				stage.Draw();
			else
				images.push_back(stage.Capture("image-export"));
		}
		images.back().Save("riding-" + std::to_string(int(speed)));
		std::array<float, BARS.size()> steps{};
		for (int seen = 0; seen < SEEN; ++seen) {
			const glm::vec2 off = put(FRAMES - SEEN + seen);
			const HdrImage truth = Truth(stage);
			for (size_t at = 0; at < BARS.size(); ++at) {
				Bar bar = BARS[at];
				bar.At += off;
				steps[at] += Steps(images[seen], truth, bar) / float(SEEN);
			}
		}
		for (float &step : steps)
			step = std::sqrt(step);
		return steps;
	};
	const auto rest = ride(0.0f), fast = ride(6.0f);
	// The pane has no motion the upscaler knows of, so what lies under it keeps less.
	constexpr std::array<float, BARS.size()> MOST{1.15f, 1.08f, 1.45f};
	for (size_t at = 0; at < BARS.size(); ++at) {
		INFO(BARS[at].Name << ": steps of " << fast[at] << " pixels at speed, " << rest[at] << " at rest");
		CHECK(rest[at] < 0.2f);
		CHECK(fast[at] < MOST[at] * rest[at]);
	}
}

TEST_CASE("what crosses a still ground leaves no ghost behind it", "[render][upscale][gpu]") {
	struct Crossing {
		const char *Name;
		// Pixels a frame, how much one layer lets through, and how many there are.
		float Speed, Through;
		int Layers;
		// The most red light too much or too little on it and in the forty pixels behind.
		float On, Behind;
		// How many frames show it before it steps on, as when a picture is drawn more often
		// than its world moves.
		int Shown = 1;
		const char *Method = "fsr2";
		float Scale = 2.0f / 3.0f;
	};
	for (const Crossing &crossing :
		 {Crossing{"a solid thing", 3.0f, 0.0f, 1, 0.05f, 0.05f},
		  Crossing{"a puff of smoke", 3.0f, 0.82f, 6, 0.05f, 0.08f},
		  Crossing{"a slow puff", 0.7f, 0.82f, 6, 0.037f, 0.014f},
		  Crossing{"a sprite", 4.0f, 0.02f, 1, 0.16f, 0.055f},
		  Crossing{"a sprite of the engine's own", 4.0f, 0.02f, 1, 0.15f, 0.02f, 1, "temporal"},
		  Crossing{"a sprite of the network", 4.0f, 0.02f, 1, 0.2f, 0.01f, 1, "neural", 0.5f},
		  Crossing{"a slow sprite of the engine's own", 0.7f, 0.02f, 1, 0.19f, 0.055f, 1, "temporal"},
		  Crossing{"a still sprite", 0.0f, 0.02f, 1, 0.055f, 0.002f},
		  Crossing{"a still sprite of the engine's own", 0.0f, 0.02f, 1, 0.045f, 0.002f, 1, "temporal"},
		  Crossing{"a still sprite of the network", 0.0f, 0.02f, 1, 0.04f, 0.002f, 1, "neural", 0.5f},
		  Crossing{"a thing in steps", 1.0f, 0.0f, 1, 0.07f, 0.004f, 2, "temporal", 1.0f},
		  Crossing{"a thing in long steps", 1.0f, 0.0f, 1, 0.07f, 0.01f, 3, "temporal", 1.0f}}) {
		Stage stage(WIDTH, HEIGHT);
		Prepare(stage, crossing.Method, crossing.Scale);
		const size_t first = stage.Rows.size();
		for (int layer = 0; layer < crossing.Layers; ++layer)
			stage.Add({0, 0, -NEAR + 0.01f * float(layer)}, TILTED, {1.6f, 1.6f}, {0.8f, 0.1f, 0.1f})
				.Transparency = crossing.Through;
		// A puff rises and grows, and is thicker in its middle.
		const bool puff = crossing.Layers > 1;
		const auto put = [&](int frame) {
			const auto left = float(frame / crossing.Shown * crossing.Shown - FRAMES);
			const glm::vec2 at(2.0f + crossing.Speed * left / NEAR_SCALE, puff ? 0.5f + 0.01f * left : 0.5f);
			for (size_t row = first; row < stage.Rows.size(); ++row) {
				stage.Rows[row].Frame.Position.X = at.x;
				stage.Rows[row].Frame.Position.Y = at.y;
				if (!puff) continue;
				const float half = (0.7f + 0.02f * float(frame)) * (0.3f + 0.24f * float(row - first));
				stage.Rows[row].HalfExtent = {half, half, 0.5f};
			}
			return at;
		};
		for (int frame = 0; frame < FRAMES; ++frame) {
			put(frame);
			stage.Draw();
		}
		const glm::vec2 at = put(FRAMES);
		const HdrImage image = stage.Capture("image-export"), truth = Truth(stage);
		image.Save(std::string("crossing-") + crossing.Name);
		const float half = NEAR_SCALE * (puff ? 2.25f : 0.92f);
		const int left = int(float(WIDTH) * 0.5f + at.x * NEAR_SCALE - half);
		const int right = std::min(int(WIDTH), left + int(2.0f * half));
		const float line = float(HEIGHT) * 0.5f - at.y * NEAR_SCALE;
		const auto ghost = [&](int from, int to) {
			float squares = 0.0f;
			int count = 0;
			for (int y = std::max(0, int(line - half)); y < std::min(int(HEIGHT), int(line + half)); ++y)
				for (int x = std::max(0, from); x < to; ++x, ++count) {
					const float apart = image.At(x, y).r - truth.At(x, y).r;
					squares += apart * apart;
				}
			return std::sqrt(squares / float(count));
		};
		const float on = ghost(left, right), behind = ghost(left - 40, left);
		INFO(crossing.Name << ": red light off by " << on << " on it, " << behind << " behind it");
		CHECK(on < crossing.On);
		CHECK(behind < crossing.Behind);
	}
}

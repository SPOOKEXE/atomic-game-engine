#pragma once

// Scenes an upscaler is judged on and how it is measured: against the same scene drawn four
// times as large and averaged down. For a method and a size, as not each draws every size.

#include "../StageFixture.hpp"
#include "UpscaleFrame.hpp"

#include <engine/graph/PipelineDocument.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace engine::render::test {
	inline constexpr uint32_t FINE = 4;

	// The most of FSR 1's error that is left once FSR 2, or a better one, has settled.
	inline constexpr float SETTLED_OF_FSR1 = 0.6f;
	// The most `SmearOfMover` and `SmearOfWires` may find.
	//@{
	inline constexpr float SMEARED_MOVER = 0.09f;
	inline constexpr float SMEARED_WIRES = 0.01f;
	//@}

	inline std::string PlainFrame() {
		return graph::Write(graph::DefaultPbrDocument()) + ExportNode("image-export", "wormholed");
	}

	// Fence posts, slats and a tilted board over a floor: edges at every angle and
	// some of them thinner than a drawn pixel.
	inline void Dress(Stage &stage) {
		stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.5f, 0.5f, 0.55f};
		stage.View.Lighting.Direct = {1.2f, 1.1f, 1.0f};
		stage.View.Lighting.Direction = {0.4f, -0.8f, -0.45f};
		stage.Add({0, 0, -12}, glm::quat(1, 0, 0, 0), {40, 30}, {0.25f, 0.35f, 0.5f});
		stage.Add({0, -2, -6}, UPWARDS, {30, 14}, {0.6f, 0.55f, 0.45f});
		for (int post = 0; post < 14; ++post)
			stage.Add(
				{-5.2f + 0.8f * post, 0, -7}, glm::quat(1, 0, 0, 0), {0.045f, 5}, {0.95f, 0.92f, 0.85f}
			);
		for (int slat = 0; slat < 9; ++slat)
			stage.Add(
				{-2.5f, -1.4f + 0.35f * slat, -5},
				glm::angleAxis(0.2f, glm::vec3(0, 0, 1)),
				{2.2f, 0.12f},
				{0.8f, 0.2f + 0.08f * slat, 0.15f}
			);
		stage.Add(
			{2.6f, 0.2f, -5}, glm::angleAxis(0.6f, glm::vec3(0, 0, 1)), {1.6f, 1.6f}, {0.1f, 0.6f, 0.3f}
		);
	}

	// The scene as it stands, drawn large and averaged down.
	inline HdrImage Truth(Stage &stage) {
		const SceneTarget target = stage.Target;
		const core::Name pipeline = stage.View.Pipeline;
		stage.Target.Width = target.Width * FINE;
		stage.Target.Height = target.Height * FINE;
		stage.View.Pipeline = core::Name("truth");
		stage.View.Slot += 7;
		stage.Use(PlainFrame());
		const HdrImage large = stage.Capture("image-export");
		stage.View.Slot -= 7;
		stage.View.Pipeline = pipeline;
		stage.Target = target;
		REQUIRE(large.Width == target.Width * FINE);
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

	// Leaves a stage with nothing on it, seen from where it began, with no history.
	inline void Clear(Stage &stage) {
		stage.Rows.clear();
		stage.View.CameraFrame = {};
		// `Truth` draws seven further on.
		stage.View.Slot += 8;
	}

	// How far a picture is from the truth where something went, and everywhere else.
	struct Smear {
		float Trail = 0.0f;
		float Rest = 0.0f;
	};

	// A panel that slides over the posts, and the band it left in the last ten frames.
	inline Smear SmearOfMover(Stage &stage, std::string_view method) {
		Clear(stage);
		const uint32_t width = stage.Target.Width, height = stage.Target.Height;
		Dress(stage);
		stage.Use(UpscaledFrame(method, 0.6f) + ExportNode("image-export", "upscaled"));
		scene::DrawInstance &mover =
			stage.Add({-4, 0.5f, -4}, glm::quat(1, 0, 0, 0), {1.2f, 1.2f}, {1.0f, 1.0f, 0.1f});
		for (int frame = 0; frame < 40; ++frame)
			stage.Draw();
		constexpr float STEP = 0.12f;
		for (int frame = 0; frame < 30; ++frame) {
			mover.Frame.Position.X += STEP;
			stage.Draw();
		}
		mover.Frame.Position.X += STEP;
		const HdrImage image = stage.Capture("image-export");
		const HdrImage truth = Truth(stage);
		image.Save("upscale-moving-" + std::string(method));
		truth.Save("upscale-moving-truth-" + std::string(method));
		// The band it left in the last ten frames, against the rest of the image.
		const float aspect = float(width) / float(height);
		const auto column = [&](float x) { return (0.5f + x / (4 * 2 * aspect)) * float(width); };
		const auto line = [&](float y) { return (0.5f - y / (4 * 2)) * float(height); };
		const float left = column(mover.Frame.Position.X - 0.6f - 10 * STEP);
		const float right = column(mover.Frame.Position.X - 0.6f);
		const float trail = DisplayError(image, truth, [&](uint32_t x, uint32_t y) {
			return x > left && x + 2 < right && y > line(1.0f) && y < line(0.0f);
		});
		const float rest = DisplayError(image, truth, [&](uint32_t x, uint32_t) { return x + 4 < left; });
		return {trail, rest};
	}

	// Thin wires the camera passes, and the columns they crossed in the last ten frames.
	inline float SmearOfWires(Stage &stage, std::string_view method) {
		Clear(stage);
		const uint32_t width = stage.Target.Width, height = stage.Target.Height;
		constexpr int WIRES = 5;
		constexpr float STEP = 0.1f, DEEP = 3.0f, APART = 1.5f;
		stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.6f, 0.6f, 0.6f};
		stage.Add({0, 0, -30}, glm::quat(1, 0, 0, 0), {90, 60}, {0.55f, 0.7f, 0.85f});
		for (int wire = 0; wire < WIRES; ++wire)
			stage.Add(
				{APART * float(wire - WIRES / 2), 0, -DEEP},
				glm::quat(1, 0, 0, 0),
				{0.08f, 9},
				{0.02f, 0.02f, 0.02f}
			);
		stage.Use(UpscaledFrame(method, 0.5f) + ExportNode("image-export", "upscaled"));
		core::Vector3 &eye = stage.View.CameraFrame.Position;
		eye.X = -1.2f;
		for (int frame = 0; frame < 24; ++frame) {
			eye.X += STEP;
			stage.Draw();
		}
		eye.X += STEP;
		const HdrImage image = stage.Capture("image-export");
		const HdrImage truth = Truth(stage);
		image.Save("upscale-wires-" + std::string(method));
		truth.Save("upscale-wires-truth-" + std::string(method));
		// The columns each wire crossed in the last ten frames. It goes left as the
		// camera goes right.
		const float scale = 0.5f * float(height) / DEEP;
		const auto trailed = [&](uint32_t x, uint32_t) {
			for (int wire = 0; wire < WIRES; ++wire) {
				const float at = float(width) * 0.5f + (APART * float(wire - WIRES / 2) - eye.X) * scale;
				if (float(x) > at + 4.0f && float(x) < at + 10.0f * STEP * scale) return true;
			}
			return false;
		};
		return DisplayError(image, truth, trailed);
	}
}

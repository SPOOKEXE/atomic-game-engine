// NVIDIA DLSS on a card that has it, in a build that has their SDK.

#include "UpscaleScene.hpp"

#include <engine/render/upscale/Upscaler.hpp>
#include <engine/testing/Suite.hpp>

#include <cstdio>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.render.dlssgpu")
TEST_DEPENDS("engine.render.upscalegpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	std::string Frame(std::string_view method, float scale) {
		return UpscaledFrame(method, scale) + ExportNode("image-export", "upscaled");
	}

	// A scene drawn small until its history has settled, in a view of its own.
	HdrImage Settled(Stage &stage, std::string_view method, float scale, int frames = 96) {
		Clear(stage);
		Dress(stage);
		stage.Use(Frame(method, scale));
		for (int frame = 0; frame < frames; ++frame)
			stage.Draw();
		return stage.Capture("image-export");
	}

	bool WholePicture(const HdrImage &image) {
		size_t lit = 0;
		for (const glm::vec4 &pixel : image.Pixels)
			lit += pixel.g > 0.001f && pixel.g < 10.0f;
		// Behind the scene the picture is black.
		return lit > image.Pixels.size() * 9 / 10;
	}

	bool Same(const HdrImage &image, const HdrImage &other) {
		return DisplayError(image, other) < 0.0005f;
	}
}

// Where DLSS cannot draw, `temporal` stands in, whose picture is the same each time. So a
// picture that differs from its says that NVIDIA drew.
//
// One device for all of it, as NVIDIA's runtime starts once in a process.
TEST_CASE("DLSS draws the sizes it takes as well as FSR 2 does", "[render][gpu][upscale][dlss][.]") {
	// It is measured larger than the others are in UpscaleGpu.cpp: it takes no small picture.
	Stage stage(640, 400);
	const UpscalerCapability here = UpscalerCapabilityOf(stage.Fixture.Render, UpscaleMethod::Dlss);
	CHECK(here.Available == here.Reason.empty());
	CHECK(UpscalerCapabilityOf(stage.Fixture.Render, UpscaleMethod::Dlss).Reason == here.Reason);
	// A build without the SDK refuses before it has a device.
	if (!WhyUpscalerUnavailable(UpscaleMethod::Dlss).empty()) CHECK_FALSE(here.Available);
	if (!here.Available) SKIP(here.Reason);

	{
		Dress(stage);
		const HdrImage truth = Truth(stage);
		truth.Save("dlss-still-truth");
		const float edges = DisplayError(Settled(stage, "fsr1", 0.5f), truth);
		const HdrImage own = Settled(stage, "temporal", 0.5f), dlss = Settled(stage, "dlss", 0.5f);
		// Still means still: the next frame may not shimmer.
		const float shimmer = DisplayError(stage.Capture("image-export"), dlss);
		dlss.Save("dlss-still");
		own.Save("dlss-still-temporal");
		std::printf(
			"still: fsr1 %.4f, temporal %.4f, dlss %.4f, shimmer %.4f\n",
			edges,
			DisplayError(own, truth),
			DisplayError(dlss, truth),
			shimmer
		);
		CHECK_FALSE(Same(dlss, own));
		CHECK(DisplayError(dlss, truth) < SETTLED_OF_FSR1 * edges);
		CHECK(shimmer < 0.02f);
	}
	{
		const Smear dlss = SmearOfMover(stage, "dlss"), own = SmearOfMover(stage, "temporal");
		std::printf("mover: trail %.4f, rest %.4f\n", dlss.Trail, dlss.Rest);
		CHECK(dlss.Rest != own.Rest);
		CHECK(dlss.Trail < SMEARED_MOVER);
		CHECK(dlss.Rest < SMEARED_MOVER);
	}
	{
		const float dlss = SmearOfWires(stage, "dlss"), own = SmearOfWires(stage, "temporal");
		std::printf("wires: trail %.4f, temporal's %.4f\n", dlss, own);
		CHECK(dlss != own);
		CHECK(dlss < SMEARED_WIRES);
	}

	const auto drawn = [&](float scale, bool taken) {
		INFO("scale " << scale);
		const HdrImage dlss = Settled(stage, "dlss", scale, 24);
		dlss.Save("dlss-" + std::to_string(int(scale * 100.0f)));
		CHECK(WholePicture(dlss));
		CHECK(Same(dlss, Settled(stage, "temporal", scale, 24)) != taken);
	};
	for (const float scale : {1.0f, 2.0f / 3.0f, 0.58f, 0.5f, 1.0f / 3.0f})
		drawn(scale, true);
	// Nothing between a third and a half.
	drawn(0.4f, false);

	// Another size, a cut, two views by turns, and a frame of another upscaler between.
	Settled(stage, "dlss", 0.5f, 8);
	stage.Target.Width = 480;
	stage.Target.Height = 300;
	stage.Draw();
	stage.View.CameraFrame.Position.X += 60.0f;
	stage.Draw();
	stage.View.CameraFrame.Position.X -= 60.0f;
	const size_t slot = stage.View.Slot;
	for (size_t frame = 0; frame < 24; ++frame) {
		stage.View.Slot = slot + (frame & 1);
		stage.Draw();
	}
	stage.View.Slot = slot;
	stage.Use(Frame("temporal", 0.5f));
	stage.Draw();
	stage.Use(Frame("dlss", 0.5f));
	for (int frame = 0; frame < 24; ++frame)
		stage.Draw();
	const HdrImage after = stage.Capture("image-export");
	CHECK(after.Width == 480);
	CHECK(WholePicture(after));
	CHECK(DisplayError(after, Settled(stage, "dlss", 0.5f, 24)) < 0.02f);
}

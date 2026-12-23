// A part that is part of the way through appearing is drawn in some pixels and
// not in others, and what takes its place fills exactly the rest.

#include "RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/generators/catch_generators.hpp>

#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.reveal");

TEST_CASE("two shares of one place cover it once", "[render][reveal][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	const bool forward = GENERATE(false, true);
	const auto document = forward ? graph::DefaultForwardTierCDocument() : graph::DefaultPbrDocument();
	REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(core::Name("reveal"), graph));

	scene::DrawInstance floor;
	floor.Source = 1;
	floor.Frame.Position = {0.0f, -0.5f, 0.0f};
	floor.HalfExtent = {8.0f, 0.5f, 8.0f};
	scene::DrawInstance ball = floor;
	ball.Source = 2;
	ball.Mesh = core::Name(assets::BuiltinName(assets::BuiltinMesh::Sphere));
	ball.Frame.Position = {0.0f, 1.6f, 0.0f};
	ball.HalfExtent = {1.5f, 1.5f, 1.5f};
	ball.Tint = {0.8f, 0.1f, 0.1f};
	ball.CastShadow = false;

	SceneTarget target{320, 240};
	OverlayImage overlay;
	const auto take = [&](std::vector<float> shares) {
		std::vector<scene::DrawInstance> rows{floor};
		for (const float share : shares) {
			rows.push_back(ball);
			rows.back().Source = rows.size();
			rows.back().Reveal = share;
		}
		View view;
		view.World = 61;
		view.WorldName = core::Name("reveal-world");
		view.Pipeline = core::Name("reveal");
		view.Target = &target;
		view.CameraFrame = core::CFrame::LookAt({0.0f, 3.0f, 7.0f}, {0.0f, 1.4f, 0.0f});
		view.Instances = rows;
		for (int frame = 0; frame < 2; ++frame)
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		const uint64_t token = RequestSceneCapture(device.Render, SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		auto taken = TakeSceneCapture(device.Render, token);
		REQUIRE(taken);
		return std::move(taken->Pixels);
	};
	// Pixels clearly red, which only the ball is.
	const auto red = [](const std::vector<uint8_t> &image) {
		size_t count = 0;
		for (size_t pixel = 0; pixel + 3 < image.size(); pixel += 4)
			count += image[pixel] > image[pixel + 1] + 40;
		return count;
	};
	const auto whole = take({0.0f});
	const size_t all = red(whole);
	INFO("forward " << forward << ", red " << all);
	REQUIRE(all > 3000);
	CHECK(take({1.0f}) == whole);
	for (const float share : {0.25f, 0.5f, 0.75f}) {
		const auto coming = take({share}), going = take({share - 1.0f});
		INFO("share " << share << ": " << red(coming) << " and " << red(going));
		CHECK(std::abs(double(red(coming)) / double(all) - share) < 0.08);
		CHECK(std::abs(double(red(going)) / double(all) - (1.0 - share)) < 0.08);
		CHECK(take({share, share - 1.0f}) == whole);
	}
}

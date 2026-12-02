#include "../RenderFixture.hpp"

#include <engine/render/pipeline/PipelineObserver.hpp>
#include <engine/testing/Suite.hpp>

TEST_SUITE_ID("engine.render.observepipeline")
TEST_DEPENDS("engine.graph.enginegraph")

TEST_CASE("an observed pipeline reports every node of its last finished frame", "[render][gpu]") {
	using namespace engine;
	using namespace engine::render;
	test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	SceneTarget target{16, 16};
	View view;
	view.World = 3;
	view.WorldName = core::Name("observed-world");
	view.Target = &target;
	OverlayImage overlay;
	const auto frame = [&] { renderer.Render(std::span(&view, 1), overlay, nullptr, false); };

	frame();
	CHECK(render::ObservedRun(renderer).Nodes.empty());
	const auto identity = renderer.ResolvePipelineIdentity(view.Pipeline);
	REQUIRE(identity.has_value());
	const core::Name pipeline = identity->Name;
	REQUIRE(pipeline.IsValid());
	render::ObservePipeline(renderer, pipeline);
	frame();
	// A frame publishes when the next one starts.
	CHECK(render::ObservedRun(renderer).Nodes.empty());
	frame();
	const auto &run = render::ObservedRun(renderer);
	CHECK(run.Pipeline == pipeline);
	REQUIRE_FALSE(run.Nodes.empty());
	for (const auto &node : run.Nodes) {
		CHECK(node.Status == ang::NodeStatus::Ran);
		CHECK_FALSE(node.Node.Text().starts_with("render."));
		CHECK(node.BeginMilliseconds >= 0.0);
		// Each value is a tick count converted to milliseconds separately, so
		// a node ending with the run can sum one rounding step past it.
		CHECK(node.BeginMilliseconds + node.Milliseconds <= run.Milliseconds + 1.0e-9);
	}
	render::ObservePipeline(renderer, {});
	frame();
	CHECK(render::ObservedRun(renderer).Nodes.empty());
}

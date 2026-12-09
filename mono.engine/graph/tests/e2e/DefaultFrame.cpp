// Running the engine's default frame, end to end: the PBR document builds,
// compiles reproducibly and executes on a recording runner for every shape of
// frame a host asks for. No views, split screen, two worlds, worlds out of
// panel order, a failing pass and a disabled interface each check that shared
// work runs once per world, view work once per view, and window work once per
// frame, in an order a profiler can read.

#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/RenderStage.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.graph.e2e.defaultframe")
TEST_TIER("e2e")
TEST_DEPENDS("engine.graph.rendergraph")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.graph.renderstage")

using engine::core::Name;
using engine::graph::CompiledGraph;
using engine::graph::GraphStatus;
using engine::graph::NodeId;
using engine::graph::NodeRunner;
using engine::graph::NodeScope;
using engine::graph::RenderGraph;
using engine::graph::RunContext;

namespace {
	// Writes down what it was asked to do, as `name` or `name@view`, and can be
	// told to fail one node.
	struct Recorder : NodeRunner {
		std::vector<std::string> Ran;
		std::string FailOn;

		bool Run(const RunContext &context) override {
			std::string line{context.Name.Text()};
			if (context.View != RunContext::WHOLE_FRAME) line += "@" + std::to_string(context.View);
			Ran.push_back(line);
			return std::string{context.Name.Text()} != FailOn;
		}

		size_t Count(std::string_view line) const {
			return static_cast<size_t>(std::count(Ran.begin(), Ran.end(), line));
		}

		size_t At(std::string_view line, size_t from = 0) const {
			return static_cast<size_t>(std::find(Ran.begin() + from, Ran.end(), line) - Ran.begin());
		}
	};

	struct Frame {
		RenderGraph Graph;
		CompiledGraph Compiled;
		engine::graph::RenderStageProjection Execution;

		explicit Frame(RenderGraph graph) : Graph(std::move(graph)) {
			Name offender;
			REQUIRE(Graph.Compile(Compiled, offender) == GraphStatus::Ok);
			REQUIRE(
				engine::graph::ProjectRenderStage(Graph, Compiled, Execution, offender) ==
				engine::graph::EngineGraphStatus::Ok
			);
		}

		Recorder Run(size_t views) const {
			Recorder recorder;
			REQUIRE(engine::graph::ExecuteRenderStage(Graph, Execution, recorder, views));
			return recorder;
		}

		Recorder Run(std::span<const uint64_t> worlds) const {
			Recorder recorder;
			REQUIRE(engine::graph::ExecuteRenderStage(Graph, Execution, recorder, worlds));
			return recorder;
		}
	};

	RenderGraph DefaultGraph() {
		RenderGraph graph;
		Name offender;
		REQUIRE(
			engine::graph::Build(engine::graph::DefaultPbrDocument(), graph, offender) ==
			engine::graph::PipelineDocumentStatus::Ok
		);
		return graph;
	}
}

TEST_CASE("the default frame runs shared work per world, passes per view and chrome per frame", "[graph]") {
	const Frame frame(DefaultGraph());
	const RenderGraph &graph = frame.Graph;

	// The shadow atlas is per world, the overlay and chrome per frame,
	// everything between per view.
	CHECK(graph.Find(NodeId{1})->Scope == NodeScope::World);
	for (const NodeId id : frame.Compiled.PerView) {
		INFO(graph.Find(id)->Name.Text());
		CHECK(graph.Find(id)->Scope == NodeScope::View);
	}
	for (const NodeId id : frame.Compiled.Final) {
		INFO(graph.Find(id)->Name.Text());
		CHECK(graph.Find(id)->Scope == NodeScope::Frame);
	}

	// **Ties break by declaration order**, so a second compile is identical and
	// `just determinism` can compare byte for byte.
	{
		CompiledGraph again;
		Name offender;
		REQUIRE(graph.Compile(again, offender) == GraphStatus::Ok);
		CHECK(again.Shared == frame.Compiled.Shared);
		CHECK(again.PerView == frame.Compiled.PerView);
		CHECK(again.Final == frame.Compiled.Final);
	}

	// No views: the shared block and the window's block, in compiled order,
	// and nothing per view.
	{
		const Recorder none = frame.Run(0);
		REQUIRE(none.Ran.size() == frame.Compiled.Shared.size() + frame.Compiled.Final.size());
		size_t index = 0;
		for (const NodeId id : frame.Compiled.Shared)
			CHECK(none.Ran[index++] == std::string{graph.Find(id)->Name.Text()});
		for (const NodeId id : frame.Compiled.Final)
			CHECK(none.Ran[index++] == std::string{graph.Find(id)->Name.Text()});
		CHECK(none.Count("shadow") == 1);
		CHECK(none.Count("interface") == 1);
		const Recorder emptyWorlds = frame.Run(std::span<const uint64_t>{});
		CHECK(emptyWorlds.Ran == none.Ran);
	}

	// Four split-screen views of one world pay for one shadow pass and four
	// colour passes, and the shared work goes first.
	{
		const Recorder four = frame.Run(4);
		CHECK(four.Count("shadow") == 1);
		CHECK(std::count_if(four.Ran.begin(), four.Ran.end(), [](const std::string &line) {
				  return line.rfind("gbuffer@", 0) == 0;
			  }) == 4);
		CHECK(four.Ran.front() == "world");
	}

	// Two views: view outermost, so everything between the two cameras belongs
	// to view 0, and the chrome is drawn once, last.
	{
		const Recorder two = frame.Run(2);
		const size_t first = two.At("camera@0");
		const size_t second = two.At("camera@1");
		REQUIRE(first < second);
		REQUIRE(second < two.Ran.size());
		for (size_t index = first; index < second; ++index)
			CHECK(two.Ran[index].find("@1") == std::string::npos);
		CHECK(two.Ran.back() == "output-image");
		CHECK(two.Count("interface") == 1);
		CHECK(two.Count("output-image") == 1);
		CHECK(two.Count("overlay") == 1);
		CHECK(two.Count("gbuffer@1") == 1);
	}

	// The count overload is every view in one world.
	{
		const uint64_t sameWorld[] = {0, 0, 0};
		CHECK(frame.Run(3).Ran == frame.Run(sameWorld).Ran);
		const uint64_t oneWorld[] = {7, 7};
		const Recorder shared = frame.Run(oneWorld);
		CHECK(shared.Count("shadow") == 1);
		CHECK(shared.Count("gbuffer@0") == 1);
		CHECK(shared.Count("gbuffer@1") == 1);
	}

	// Two worlds pay for two shadow passes (D00040), and each world's views run
	// straight after its own shared work, or the second world's shadow pass
	// would overwrite the first's before its views sampled it.
	{
		const uint64_t twoWorlds[] = {1, 2};
		const Recorder split = frame.Run(twoWorlds);
		CHECK(split.Count("shadow") == 2);
		CHECK(split.Count("interface") == 1);
		const size_t firstShadow = split.At("shadow");
		const size_t secondShadow = split.At("shadow", firstShadow + 1);
		CHECK(firstShadow < split.At("gbuffer@0"));
		CHECK(split.At("gbuffer@0") < secondShadow);
		CHECK(secondShadow < split.At("gbuffer@1"));
	}

	// Views of one world need not be adjacent: a studio's panels are in panel
	// order. Two worlds, so two shadow passes, and all three views draw.
	{
		const uint64_t panels[] = {1, 2, 1};
		const Recorder scattered = frame.Run(panels);
		CHECK(scattered.Count("shadow") == 2);
		CHECK(scattered.Count("gbuffer@0") == 1);
		CHECK(scattered.Count("gbuffer@1") == 1);
		CHECK(scattered.Count("gbuffer@2") == 1);
	}

	// A failing pass abandons the frame: its writes are undefined, so view 1 is
	// never started.
	{
		Recorder failing;
		failing.FailOn = "gbuffer";
		CHECK_FALSE(engine::graph::ExecuteRenderStage(graph, frame.Execution, failing, 2));
		CHECK(failing.Count("gbuffer@1") == 0);
	}
}

TEST_CASE("the default frame with its interface switched off still composes and presents", "[graph]") {
	RenderGraph graph = DefaultGraph();
	NodeId interface;
	{
		const Frame before(DefaultGraph());
		for (const NodeId id : before.Compiled.Final)
			if (before.Graph.Find(id)->Name == Name("interface")) interface = id;
	}
	REQUIRE(interface.IsValid());
	REQUIRE(graph.SetEnabled(interface, false));

	const Frame frame(std::move(graph));
	const Recorder ran = frame.Run(1);
	CHECK(ran.Count("interface") == 0);
	CHECK(ran.Count("overlay") == 1);
	CHECK(ran.Ran.back() == "output-image");
}

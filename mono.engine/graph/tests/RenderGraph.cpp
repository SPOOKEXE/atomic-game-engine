// The frame as a graph, run on a machine with no GPU.
//
// **Every case here runs a real executor**, because the thing worth checking is
// not that a list came out sorted - it is that a shadow pass runs once while a
// colour pass runs four times, and that the two happen in that order. A
// recording `NodeRunner` is what makes that assertable at all, and it is the
// same trick `bake::Graph` uses to test a bake with no filesystem.

#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/RenderStage.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.graph.rendergraph")
TEST_TIER("fast")

using engine::core::Name;
using engine::graph::CompiledGraph;
using engine::graph::GraphStatus;
using engine::graph::Node;
using engine::graph::NodeId;
using engine::graph::NodeRunner;
using engine::graph::NodeScope;
using engine::graph::RenderGraph;
using engine::graph::ResourceDesc;
using engine::graph::ResourceId;
using engine::graph::ResourceKind;
using engine::graph::RunContext;

namespace {

	// Writes down what it was asked to do, and can be told to fail.
	struct Recorder : NodeRunner {
		std::vector<std::string> Ran;
		std::string FailOn;

		bool Run(const RunContext &context) override {
			std::string line{context.Name.Text()};
			if (context.View != RunContext::WHOLE_FRAME) {
				line += "@" + std::to_string(context.View);
			}
			Ran.push_back(line);
			return std::string{context.Name.Text()} != FailOn;
		}
	};

	ResourceId Colour(RenderGraph &graph, const char *name) {
		return graph.AddResource({.Name = Name(name), .Kind = ResourceKind::Colour});
	}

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

TEST_CASE("kinds, scopes and formats have stable names and formats parse exactly", "[graph][formats]") {
	using engine::graph::Describe;
	CHECK(std::string(Describe(ResourceKind::Colour)) == "colour");
	CHECK(std::string(Describe(ResourceKind::Depth)) == "depth");
	CHECK(std::string(Describe(ResourceKind::Texture)) == "texture");
	CHECK(std::string(Describe(ResourceKind::Storage)) == "storage");
	CHECK(std::string(Describe(ResourceKind::Buffer)) == "buffer");
	CHECK(std::string(Describe(ResourceKind::Camera)) == "camera");
	CHECK(std::string(Describe(ResourceKind::Entities)) == "entities");

	// The document format writes these words, so a collision would be two
	// scopes that saved as one.
	CHECK(std::string(Describe(NodeScope::Frame)) == "frame");
	CHECK(std::string(Describe(NodeScope::World)) == "world");
	CHECK(std::string(Describe(NodeScope::View)) == "view");
	CHECK(engine::graph::RunsPerView(NodeScope::View));
	CHECK_FALSE(engine::graph::RunsPerView(NodeScope::World));
	CHECK_FALSE(engine::graph::RunsPerView(NodeScope::Frame));

	engine::graph::ResourceFormat parsed = engine::graph::ResourceFormat::R8;
	CHECK(engine::graph::ParseResourceFormat("RGBA16F", parsed));
	CHECK(parsed == engine::graph::ResourceFormat::RGBA16F);
	CHECK_FALSE(engine::graph::ParseResourceFormat("rgba16f", parsed));
	CHECK(parsed == engine::graph::ResourceFormat::RGBA16F);
	// Full float ambient response keeps four channels.
	REQUIRE(engine::graph::ParseResourceFormat("RGBA32F", parsed));
	CHECK(parsed == engine::graph::ResourceFormat::RGBA32F);
	CHECK(std::string_view(Describe(parsed)) == "RGBA32F");
	CHECK(engine::graph::BitsPerPixel(parsed) == 128);
	CHECK(engine::graph::ChannelCount(parsed) == 4);
}

TEST_CASE("resource shape and access are executable graph contracts", "[graph][resource-contract]") {
	RenderGraph graph;
	const ResourceId readable = graph.AddResource({
		.Name = Name("readable"),
		.Kind = ResourceKind::Texture,
		.Format = engine::graph::ResourceFormat::RGBA8,
		.Width = 8,
		.Height = 8,
		.Access = engine::graph::ResourceAccess::Read,
		.Samples = 4,
		.Depth = 1,
		.Layers = 2,
		.FirstMip = 0,
		.MipCount = 2,
		.Lifetime = engine::graph::ResourceLifetime::History,
	});
	REQUIRE(readable.IsValid());
	const auto *desc = graph.FindResourceDesc(readable);
	REQUIRE(desc != nullptr);
	CHECK(desc->External);
	CHECK(desc->Bytes(1, 1) == 2560);

	const ResourceId buffer = graph.AddResource({
		.Name = Name("generated-index"),
		.Kind = ResourceKind::Buffer,
		.Width = 16,
		.Height = 4,
		.Access = engine::graph::ResourceAccess::ReadWrite,
		.BufferStride = 12,
	});
	const auto *bufferDesc = graph.FindResourceDesc(buffer);
	REQUIRE(bufferDesc != nullptr);
	CHECK(bufferDesc->Bytes(1, 1) == 768);

	graph.AddNode({.Name = Name("bad-writer"), .Writes = {readable}});
	Name offender;
	CHECK(graph.Validate(offender) == GraphStatus::WriteAccessDenied);
	CHECK(offender == Name("readable"));

	RenderGraph writeOnly;
	const ResourceId writable = writeOnly.AddResource({
		.Name = Name("writable"),
		.Kind = ResourceKind::Texture,
		.External = true,
		.Access = engine::graph::ResourceAccess::Write,
	});
	writeOnly.AddNode({.Name = Name("bad-reader"), .Reads = {writable}});
	CHECK(writeOnly.Validate(offender) == GraphStatus::ReadAccessDenied);
}

TEST_CASE("invalid resource allocation shapes are refused", "[graph][resource-contract]") {
	RenderGraph graph;
	CHECK_FALSE(graph.AddResource({.Name = Name("samples"), .Samples = 0}).IsValid());
	CHECK_FALSE(graph.AddResource({.Name = Name("depth"), .Depth = 0}).IsValid());
	CHECK_FALSE(graph.AddResource({.Name = Name("layers"), .Layers = 0}).IsValid());
	CHECK_FALSE(graph.AddResource({.Name = Name("mips"), .MipCount = 0}).IsValid());
	CHECK_FALSE(graph.AddResource({.Name = Name("mip-range"), .FirstMip = 31, .MipCount = 2}).IsValid());
}

TEST_CASE(
	"an image longer than any device takes is refused with its limit", "[graph][resource-contract][hostile]"
) {
	using namespace engine::graph;
	constexpr uint32_t LONGEST = RenderGraph::MAXIMUM_IMAGE_EXTENT;
	uint32_t made = 0;
	const auto admits = [&](ResourceKind kind, uint32_t width, uint32_t height) {
		RenderGraph graph;
		return graph
			.AddResource(
				{.Name = Name("image " + std::to_string(++made)),
				 .Kind = kind,
				 .Width = width,
				 .Height = height}
			)
			.IsValid();
	};
	for (const ResourceKind kind :
		 {ResourceKind::Colour, ResourceKind::Depth, ResourceKind::Texture, ResourceKind::Storage}) {
		CHECK(admits(kind, LONGEST, LONGEST));
		CHECK_FALSE(admits(kind, LONGEST + 1, 1));
		CHECK_FALSE(admits(kind, 1, LONGEST + 1));
		CHECK_FALSE(admits(kind, UINT32_MAX, UINT32_MAX));
		// One side alone does not fix the size, so the view still decides it.
		CHECK(admits(kind, LONGEST + 1, 0));
	}
	// The rows of a buffer, as the shipped path tracing frames declare them.
	CHECK(admits(ResourceKind::Buffer, 1572864, 1));

	PipelineDocument document;
	PipelineDocumentError error;
	REQUIRE(
		Read("renderpipeline 4\nresource \"huge\" colour RGBA8 size=16385x1\n", document, error) ==
		PipelineDocumentStatus::Ok
	);
	RenderGraph graph;
	CHECK(ReplayDocument(document, nullptr, graph, error) == PipelineDocumentStatus::Refused);
	CHECK(error.Offender == Name("huge"));
	CHECK(error.Reason.find("at most 16384 on a side") != std::string::npos);
}

TEST_CASE("every read needs a write above it, in declaration order", "[graph]") {
	CompiledGraph compiled;
	Name offender;

	// The consumer first is an error rather than something to sort out. **A
	// read-modify-write chain is why dependency sorting is not the execution
	// model**: `opaque`, `transparent`, `overlay` and `interface` all read *and*
	// write colour, so no dependency edge recovers which goes on top.
	{
		RenderGraph graph;
		const ResourceId early = Colour(graph, "early");
		const ResourceId late = Colour(graph, "late");
		graph.AddNode({.Name = Name("consumer"), .Reads = {early}, .Writes = {late}});
		graph.AddNode({.Name = Name("producer"), .Reads = {}, .Writes = {early}});
		CHECK(graph.Compile(compiled, offender) == GraphStatus::ReadsBeforeWrite);
		CHECK(offender == Name("consumer"));
	}

	// The right way round compiles and runs in the order it was written.
	{
		RenderGraph fixed;
		const ResourceId a = Colour(fixed, "early");
		const ResourceId b = Colour(fixed, "late");
		fixed.AddNode({.Name = Name("producer"), .Reads = {}, .Writes = {a}});
		fixed.AddNode({.Name = Name("consumer"), .Reads = {a}, .Writes = {b}});
		REQUIRE(fixed.Compile(compiled, offender) == GraphStatus::Ok);
		engine::graph::RenderStageProjection compiledExecution;
		REQUIRE(
			engine::graph::ProjectRenderStage(fixed, compiled, compiledExecution, offender) ==
			engine::graph::EngineGraphStatus::Ok
		);
		Recorder recorder;
		REQUIRE(engine::graph::ExecuteRenderStage(fixed, compiledExecution, recorder, 1));
		CHECK(recorder.Ran == std::vector<std::string>{"producer@0", "consumer@0"});
	}

	// **The case a naive dependency walk calls a loop.** Drawing onto what a
	// previous pass wrote is the reason `Attachment::Clear` exists.
	{
		RenderGraph graph;
		const ResourceId colour = Colour(graph, "colour");
		graph.AddNode({.Name = Name("opaque"), .Reads = {}, .Writes = {colour}});
		graph.AddNode({.Name = Name("transparent"), .Reads = {colour}, .Writes = {colour}});
		CHECK(graph.Compile(compiled, offender) == GraphStatus::Ok);
	}

	// A shared node runs once for a frame of four views, so there is no single
	// per-view result for it to read, whatever order they were declared in.
	{
		RenderGraph graph;
		const ResourceId perView = Colour(graph, "perview");
		const ResourceId shared = Colour(graph, "shared");
		graph.AddNode(
			{.Name = Name("consumer"), .Reads = {perView}, .Writes = {shared}, .Scope = NodeScope::Frame}
		);
		graph.AddNode({.Name = Name("producer"), .Reads = {}, .Writes = {perView}, .Scope = NodeScope::View});
		CHECK(graph.Compile(compiled, offender) == GraphStatus::ReadsBeforeWrite);
		CHECK(offender == Name("consumer"));
	}

	// A read nothing writes: a producer deleted or never added.
	{
		RenderGraph graph;
		const ResourceId colour = Colour(graph, "colour");
		const ResourceId missing = Colour(graph, "missing");
		graph.AddNode({.Name = Name("reader"), .Reads = {missing}, .Writes = {colour}});
		CHECK(graph.Compile(compiled, offender) == GraphStatus::ReadsBeforeWrite);
		CHECK(offender == Name("reader"));
	}

	// Switching a producer off is the same missing producer, and the error
	// names the pass that noticed rather than drawing black.
	{
		RenderGraph graph;
		const ResourceId early = Colour(graph, "early");
		const ResourceId late = Colour(graph, "late");
		const NodeId producer = graph.AddNode({.Name = Name("producer"), .Reads = {}, .Writes = {early}});
		graph.AddNode({.Name = Name("consumer"), .Reads = {early}, .Writes = {late}});
		REQUIRE(graph.SetEnabled(producer, false));
		CHECK(graph.Compile(compiled, offender) == GraphStatus::ReadsBeforeWrite);
		CHECK(offender == Name("consumer"));
	}

	// An external resource enters the graph through a read with no writer.
	{
		RenderGraph graph;
		const ResourceId history =
			graph.AddResource({.Name = Name("history"), .Kind = ResourceKind::Texture, .External = true});
		REQUIRE(graph.AddNode(
						 {.Name = Name("composite"), .Kind = Name("composite"), .Reads = {history}}
		).IsValid());
		CHECK(graph.Compile(compiled, offender) == GraphStatus::Ok);
		CHECK(compiled.PerView.size() == 1);
	}
}

TEST_CASE("validation refuses unobservable, unnamed and conflicting graphs", "[graph]") {
	Name offender;
	{
		RenderGraph graph;
		const ResourceId colour = Colour(graph, "colour");
		graph.AddNode({.Name = Name("shared"), .Writes = {colour}, .Scope = NodeScope::Frame});
		graph.AddNode({.Name = Name("perview"), .Writes = {colour}, .Scope = NodeScope::View});
		// The last view would silently discard the shared work, which looks like
		// the shared pass never running.
		CHECK(graph.Validate(offender) == GraphStatus::SharedWriteConflict);
		CHECK(offender == Name("colour"));
	}
	{
		RenderGraph graph;
		const ResourceId colour = Colour(graph, "colour");
		graph.AddNode({.Name = Name("pass"), .Writes = {colour}});
		graph.AddNode({.Name = Name("pass"), .Writes = {colour}});
		CHECK(graph.Validate(offender) == GraphStatus::DuplicateNode);
	}
	{
		RenderGraph graph;
		graph.AddNode({.Name = Name("pointless"), .Reads = {}, .Writes = {}});
		CHECK(graph.Validate(offender) == GraphStatus::WritesNothing);
		CHECK(offender == Name("pointless"));
	}
	{
		// A sink (`viewer`, `capture`) writes nothing the graph can see, but
		// reading something makes it observable enough to run.
		RenderGraph graph;
		const ResourceId colour = Colour(graph, "colour");
		graph.AddNode({.Name = Name("opaque"), .Writes = {colour}});
		graph.AddNode({.Name = Name("viewer"), .Reads = {colour}, .Writes = {}});
		CHECK(graph.Validate(offender) == GraphStatus::Ok);
	}
	{
		RenderGraph graph;
		graph.AddNode({.Name = Name("pass"), .Writes = {ResourceId{99}}});
		CHECK(graph.Validate(offender) == GraphStatus::UnknownResource);
	}
	{
		// Two declarations of one name would make behaviour depend on which a
		// node happened to be handed.
		RenderGraph graph;
		CHECK(Colour(graph, "colour").IsValid());
		CHECK_FALSE(Colour(graph, "colour").IsValid());
		CHECK(graph.ResourceCount() == 1);
	}
}

TEST_CASE("a disabled node leaves the compile entirely", "[graph]") {
	RenderGraph graph = DefaultGraph();
	const ResourceId inspection = Colour(graph, "inspection");
	const engine::graph::NodeId optional = graph.AddNode({
		.Name = Name("optional-inspection"),
		.Kind = Name("clear"),
		.Writes = {inspection},
		.Scope = NodeScope::Frame,
	});
	REQUIRE(optional.IsValid());

	CompiledGraph before;
	Name offender;
	REQUIRE(graph.Compile(before, offender) == GraphStatus::Ok);
	engine::graph::RenderStageProjection beforeExecution;
	REQUIRE(
		engine::graph::ProjectRenderStage(graph, before, beforeExecution, offender) ==
		engine::graph::EngineGraphStatus::Ok
	);

	REQUIRE(graph.SetEnabled(optional, false));

	CompiledGraph after;
	REQUIRE(graph.Compile(after, offender) == GraphStatus::Ok);
	engine::graph::RenderStageProjection afterExecution;
	REQUIRE(
		engine::graph::ProjectRenderStage(graph, after, afterExecution, offender) ==
		engine::graph::EngineGraphStatus::Ok
	);

	// **Out of the compile rather than skipped at run time**, so switching a
	// pass off costs nothing per frame instead of a branch per node per view.
	CHECK(after.Final.size() == before.Final.size() - 1);
	CHECK(after.PerView.size() == before.PerView.size());

	Recorder recorder;
	REQUIRE(engine::graph::ExecuteRenderStage(graph, afterExecution, recorder, 1));
	CHECK(std::find(recorder.Ran.begin(), recorder.Ran.end(), "optional-inspection") == recorder.Ran.end());
}

TEST_CASE("duplicate diagnostics follow authored node order", "[graph]") {
	RenderGraph graph;
	const ResourceId colour = Colour(graph, "duplicate-colour");
	Name expected;
	GraphStatus status = GraphStatus::DuplicateNode;
	SECTION("disabled duplicate is still invalid") {
		REQUIRE(graph.AddNode({.Name = Name("same"), .Writes = {colour}}).IsValid());
		REQUIRE(graph.AddNode({.Name = Name("same"), .Writes = {colour}, .Enabled = false}).IsValid());
		expected = Name("same");
	}
	SECTION("the first repeated name wins, regardless of name ordering") {
		for (const char *name : {"z-last", "a-first", "z-last", "a-first"}) {
			REQUIRE(graph.AddNode({.Name = Name(name), .Writes = {colour}}).IsValid());
		}
		expected = Name("z-last");
	}
	SECTION("an earlier invalid node takes precedence") {
		REQUIRE(graph.AddNode({.Name = Name("invalid")}).IsValid());
		REQUIRE(graph.AddNode({.Name = Name("invalid"), .Writes = {colour}}).IsValid());
		status = GraphStatus::WritesNothing;
		expected = Name("invalid");
	}
	SECTION("duplicate wins over its own invalid fields") {
		REQUIRE(graph.AddNode({.Name = Name("same"), .Writes = {colour}}).IsValid());
		REQUIRE(graph.AddNode({.Name = Name("same")}).IsValid());
		expected = Name("same");
	}
	Name offender;
	CHECK(graph.Validate(offender) == status);
	CHECK(offender == expected);
}

TEST_CASE("duplicate detection covers the node limit", "[graph]") {
	RenderGraph graph;
	const ResourceId colour = Colour(graph, "bounded-colour");
	bool duplicate = false;
	SECTION("all unique") {}
	SECTION("last node repeats the first") {
		duplicate = true;
	}
	for (uint32_t index = 0; index < RenderGraph::MAXIMUM_NODES - 1; ++index) {
		const Name name(std::string("bounded-") + std::to_string(index));
		REQUIRE(graph.AddNode({.Name = name, .Writes = {colour}}).IsValid());
	}
	const Name finalName(duplicate ? "bounded-0" : "bounded-last");
	REQUIRE(graph.AddNode({.Name = finalName, .Writes = {colour}}).IsValid());
	CHECK_FALSE(graph.AddNode({.Name = Name("overflow"), .Writes = {colour}}).IsValid());
	// A bound so an editor cannot build a graph that takes unbounded time to compile.
	CHECK(graph.Count() == RenderGraph::MAXIMUM_NODES);
	Name offender;
	CHECK(graph.Validate(offender) == (duplicate ? GraphStatus::DuplicateNode : GraphStatus::Ok));
	if (duplicate) CHECK(offender == Name("bounded-0"));
}

// --- the three scopes ------------------------------------------------------------

// **`Frame` and `World` were one value and the executor could already tell them
// apart.** `Execute` runs the shared block once per *distinct world* and the
// final block once for the frame, which is two different "not per view" - and a
// boolean could say only that neither was per view.
TEST_CASE("a world-scoped pass runs once per world, not once per view", "[graph]") {
	RenderGraph graph;
	const ResourceId atlas = graph.AddResource({.Name = Name("atlas"), .Kind = ResourceKind::Depth});
	const ResourceId colour = Colour(graph, "colour");

	graph.AddNode({
		.Name = Name("shadow"),
		.Kind = Name("shadow"),
		.Reads = {},
		.Writes = {atlas},
		.Scope = NodeScope::World,
	});
	graph.AddNode({
		.Name = Name("opaque"),
		.Kind = Name("opaque"),
		.Reads = {atlas},
		.Writes = {colour},
		.Scope = NodeScope::View,
	});

	CompiledGraph compiled;
	Name offender;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	engine::graph::RenderStageProjection compiledExecution;
	REQUIRE(
		engine::graph::ProjectRenderStage(graph, compiled, compiledExecution, offender) ==
		engine::graph::EngineGraphStatus::Ok
	);

	// Two views of **one** world: the atlas is rendered once and both views
	// sample it. This is the whole reason the scope exists - four split-screen
	// players of one map pay for one shadow map.
	{
		Recorder runner;
		const uint64_t worlds[] = {7, 7};
		REQUIRE(engine::graph::ExecuteRenderStage(graph, compiledExecution, runner, worlds));

		CHECK(std::count(runner.Ran.begin(), runner.Ran.end(), std::string("shadow")) == 1);
		CHECK(std::count(runner.Ran.begin(), runner.Ran.end(), std::string("opaque@0")) == 1);
		CHECK(std::count(runner.Ran.begin(), runner.Ran.end(), std::string("opaque@1")) == 1);
	}

	// Two views of **two** worlds: two atlases, because a second world's casters
	// are different casters. A frame-scoped pass would have rendered one and lit
	// the second world with the first one's shadows.
	{
		Recorder runner;
		const uint64_t worlds[] = {7, 9};
		REQUIRE(engine::graph::ExecuteRenderStage(graph, compiledExecution, runner, worlds));

		CHECK(std::count(runner.Ran.begin(), runner.Ran.end(), std::string("shadow")) == 2);
	}
}

TEST_CASE("frame setup runs once before the worlds that consume it", "[graph][frame-prefix]") {
	RenderGraph graph;
	const ResourceId resident = Colour(graph, "resident");
	const ResourceId world = Colour(graph, "world");
	const ResourceId colour = Colour(graph, "colour");
	graph.AddNode({
		.Name = Name("upload"),
		.Kind = Name("upload"),
		.Writes = {resident},
		.Scope = NodeScope::Frame,
	});
	graph.AddNode({
		.Name = Name("world"),
		.Kind = Name("world"),
		.Reads = {resident},
		.Writes = {world},
		.Scope = NodeScope::World,
	});
	graph.AddNode({
		.Name = Name("draw"),
		.Kind = Name("draw"),
		.Reads = {world},
		.Writes = {colour},
		.Scope = NodeScope::View,
	});
	CompiledGraph compiled;
	Name offender;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	engine::graph::RenderStageProjection compiledExecution;
	REQUIRE(
		engine::graph::ProjectRenderStage(graph, compiled, compiledExecution, offender) ==
		engine::graph::EngineGraphStatus::Ok
	);
	Recorder runner;
	SECTION("whole frame shares setup across nonadjacent views of two worlds") {
		const uint64_t worlds[] = {7, 9, 7};
		REQUIRE(engine::graph::ExecuteRenderStage(graph, compiledExecution, runner, worlds));
		CHECK(
			runner.Ran == std::vector<std::string>{"upload", "world", "draw@0", "draw@2", "world", "draw@1"}
		);
	}
	SECTION("explicit view execution uses a first-setup flag rather than world zero") {
		REQUIRE(engine::graph::ExecuteRenderView(graph, compiledExecution, runner, 4, 12, true, true));
		REQUIRE(engine::graph::ExecuteRenderView(graph, compiledExecution, runner, 6, 12, false, false));
		REQUIRE(engine::graph::ExecuteRenderView(graph, compiledExecution, runner, 9, 19, true, false));
		CHECK(
			runner.Ran == std::vector<std::string>{"upload", "world", "draw@4", "draw@6", "world", "draw@9"}
		);
	}
	SECTION("empty frames still execute setup exactly once") {
		REQUIRE(
			engine::graph::ExecuteRenderStage(graph, compiledExecution, runner, std::span<const uint64_t>{})
		);
		CHECK(runner.Ran == std::vector<std::string>{"upload", "world"});
	}
	SECTION("the count overload uses one setup for every camera") {
		REQUIRE(engine::graph::ExecuteRenderStage(graph, compiledExecution, runner, 2));
		CHECK(runner.Ran == std::vector<std::string>{"upload", "world", "draw@0", "draw@1"});
	}
	SECTION("failed setup never reaches a world or view") {
		runner.FailOn = "upload";
		const uint64_t worlds[] = {7, 9};
		CHECK_FALSE(engine::graph::ExecuteRenderStage(graph, compiledExecution, runner, worlds));
		CHECK(runner.Ran == std::vector<std::string>{"upload"});
	}
	SECTION("a frame setup request cannot silently skip the shared block") {
		CHECK_FALSE(engine::graph::ExecuteRenderView(graph, compiledExecution, runner, 4, 12, false, true));
		CHECK(runner.Ran.empty());
	}
	SECTION("frame setup carries no world or camera identity") {
		struct ScopeRecorder : NodeRunner {
			std::vector<size_t> Worlds;
			std::vector<size_t> Views;
			bool Run(const RunContext &context) override {
				Worlds.push_back(context.World);
				Views.push_back(context.View);
				return true;
			}
		} scopes;
		REQUIRE(engine::graph::ExecuteRenderView(graph, compiledExecution, scopes, 4, 12, true, true));
		CHECK(scopes.Worlds == std::vector<size_t>{RunContext::WHOLE_FRAME, 12, 12});
		CHECK(scopes.Views == std::vector<size_t>{RunContext::WHOLE_FRAME, RunContext::WHOLE_FRAME, 4});
	}
	SECTION("device schedule retains setup before its world consumers") {
		engine::graph::ExecutionSchedule schedule;
		REQUIRE(
			engine::graph::CompileSchedule(graph, schedule, offender) == engine::graph::ScheduleStatus::Ok
		);
		std::vector<std::string> scheduled;
		for (const auto &wave : schedule.Waves) {
			for (const auto &node : wave.Nodes) {
				scheduled.emplace_back(graph.Find(node.Node)->Name.Text());
			}
		}
		CHECK(scheduled == std::vector<std::string>{"upload", "world", "draw"});
	}
}

TEST_CASE("interleaved frame setup preserves order and refuses per-world input", "[graph][frame-prefix]") {
	RenderGraph graph;
	const ResourceId world = Colour(graph, "world");
	const ResourceId resident = Colour(graph, "resident");
	const ResourceId colour = Colour(graph, "colour");
	graph.AddNode({.Name = Name("world"), .Writes = {world}, .Scope = NodeScope::World});
	const NodeId setup =
		graph.AddNode({.Name = Name("upload"), .Writes = {resident}, .Scope = NodeScope::Frame});
	graph.AddNode({.Name = Name("draw"), .Reads = {resident}, .Writes = {colour}, .Scope = NodeScope::View});
	CompiledGraph compiled;
	Name offender;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	engine::graph::RenderStageProjection compiledExecution;
	REQUIRE(
		engine::graph::ProjectRenderStage(graph, compiled, compiledExecution, offender) ==
		engine::graph::EngineGraphStatus::Ok
	);
	Recorder runner;
	const uint64_t worlds[] = {7, 9};
	REQUIRE(engine::graph::ExecuteRenderStage(graph, compiledExecution, runner, worlds));
	CHECK(runner.Ran == std::vector<std::string>{"world", "upload", "draw@0", "world", "draw@1"});
	engine::graph::ExecutionSchedule schedule;
	REQUIRE(engine::graph::CompileSchedule(graph, schedule, offender) == engine::graph::ScheduleStatus::Ok);
	REQUIRE(schedule.Waves.size() == 3);
	CHECK(graph.Find(schedule.Waves[0].Nodes[0].Node)->Name == Name("world"));
	CHECK(graph.Find(schedule.Waves[1].Nodes[0].Node)->Name == Name("upload"));

	RenderGraph invalid;
	const ResourceId invalidWorld = Colour(invalid, "world");
	const ResourceId invalidResident = Colour(invalid, "resident");
	invalid.AddNode({.Name = Name("world"), .Writes = {invalidWorld}, .Scope = NodeScope::World});
	Node replacement = *graph.Find(setup);
	replacement.Reads = {invalidWorld};
	replacement.Writes = {invalidResident};
	invalid.AddNode(replacement);
	CHECK(invalid.Validate(offender) == GraphStatus::FrameReadsWorld);
	CHECK(offender == Name("upload"));
	CHECK(invalid.Compile(compiled, offender) == GraphStatus::FrameReadsWorld);
	CHECK(
		engine::graph::CompileSchedule(invalid, schedule, offender) ==
		engine::graph::ScheduleStatus::InvalidGraph
	);
}

TEST_CASE("frame seeds cannot be mutated into per-world storage", "[graph][frame-prefix]") {
	RenderGraph graph;
	const ResourceId resident = Colour(graph, "resident");
	const ResourceId colour = Colour(graph, "colour");
	graph.AddNode({.Name = Name("seed"), .Writes = {resident}, .Scope = NodeScope::Frame});
	const NodeId update = graph.AddNode({
		.Name = Name("update"),
		.Reads = {resident},
		.Writes = {resident},
		.Scope = NodeScope::World,
	});
	graph.AddNode({.Name = Name("draw"), .Reads = {resident}, .Writes = {colour}, .Scope = NodeScope::View});
	CompiledGraph compiled;
	Name offender;
	CHECK(graph.Validate(offender) == GraphStatus::FrameWorldWriteConflict);
	CHECK(offender == Name("resident"));
	CHECK(graph.Compile(compiled, offender) == GraphStatus::FrameWorldWriteConflict);
	engine::graph::ExecutionSchedule schedule;
	CHECK(
		engine::graph::CompileSchedule(graph, schedule, offender) ==
		engine::graph::ScheduleStatus::InvalidGraph
	);
	REQUIRE(graph.SetEnabled(update, false));
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	engine::graph::RenderStageProjection compiledExecution;
	REQUIRE(
		engine::graph::ProjectRenderStage(graph, compiled, compiledExecution, offender) ==
		engine::graph::EngineGraphStatus::Ok
	);
	Recorder runner;
	const uint64_t worlds[] = {7, 9};
	REQUIRE(engine::graph::ExecuteRenderStage(graph, compiledExecution, runner, worlds));
	CHECK(runner.Ran == std::vector<std::string>{"seed", "draw@0", "draw@1"});
}

TEST_CASE("a frame-scoped pass runs once however many worlds there are", "[graph]") {
	RenderGraph graph;
	const ResourceId colour = Colour(graph, "colour");
	const ResourceId window = Colour(graph, "window");

	graph.AddNode({
		.Name = Name("opaque"),
		.Kind = Name("opaque"),
		.Reads = {},
		.Writes = {colour},
		.Scope = NodeScope::View,
	});
	graph.AddNode({
		.Name = Name("interface"),
		.Kind = Name("interface"),
		.Reads = {},
		.Writes = {window},
		.Scope = NodeScope::Frame,
	});

	CompiledGraph compiled;
	Name offender;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	engine::graph::RenderStageProjection compiledExecution;
	REQUIRE(
		engine::graph::ProjectRenderStage(graph, compiled, compiledExecution, offender) ==
		engine::graph::EngineGraphStatus::Ok
	);

	// The editor's chrome is drawn over the whole window, once, whatever is
	// underneath it. Two worlds and two views change nothing about that.
	Recorder runner;
	const uint64_t worlds[] = {7, 9};
	REQUIRE(engine::graph::ExecuteRenderStage(graph, compiledExecution, runner, worlds));

	CHECK(std::count(runner.Ran.begin(), runner.Ran.end(), std::string("interface")) == 1);
	CHECK(std::count(runner.Ran.begin(), runner.Ran.end(), std::string("opaque@0")) == 1);
	CHECK(std::count(runner.Ran.begin(), runner.Ran.end(), std::string("opaque@1")) == 1);
}

// --- shared work at both ends -------------------------------------------------

TEST_CASE("a shared node's declared position decides which end of the views it runs at", "[graph]") {
	for (const bool after : {true, false}) {
		CAPTURE(after);
		RenderGraph graph;
		const ResourceId colour = Colour(graph, "colour");
		const ResourceId window = Colour(graph, "window");
		const Node draw{
			.Name = Name("draw"), .Kind = Name("draw"), .Writes = {colour}, .Scope = NodeScope::View
		};
		const Node present{
			.Name = Name("present"), .Kind = Name("present"), .Writes = {window}, .Scope = NodeScope::Frame
		};
		graph.AddNode(after ? draw : present);
		graph.AddNode(after ? present : draw);

		CompiledGraph compiled;
		Name offender;
		REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
		engine::graph::RenderStageProjection compiledExecution;
		REQUIRE(
			engine::graph::ProjectRenderStage(graph, compiled, compiledExecution, offender) ==
			engine::graph::EngineGraphStatus::Ok
		);
		CHECK(compiled.Shared.size() == (after ? 0u : 1u));
		CHECK(compiled.PerView.size() == 1);
		CHECK(compiled.Final.size() == (after ? 1u : 0u));

		Recorder recorder;
		REQUIRE(engine::graph::ExecuteRenderStage(graph, compiledExecution, recorder, 3));
		REQUIRE(recorder.Ran.size() == 4);
		CHECK((after ? recorder.Ran.back() : recorder.Ran.front()) == "present");
		CHECK(recorder.Ran[after ? 0 : 1] == "draw@0");
	}
}

TEST_CASE("a shared node between two per-view nodes is refused while both run", "[graph]") {
	// The one arrangement three blocks cannot express. Refused rather than
	// hoisted to an end, because either end changes what it reads.
	RenderGraph graph;
	const ResourceId a = Colour(graph, "a");
	const ResourceId b = Colour(graph, "b");
	const ResourceId c = Colour(graph, "c");
	graph.AddNode({.Name = Name("first"), .Kind = Name("k"), .Writes = {a}, .Scope = NodeScope::View});
	graph.AddNode({.Name = Name("middle"), .Kind = Name("k"), .Writes = {b}, .Scope = NodeScope::Frame});
	const NodeId last =
		graph.AddNode({.Name = Name("last"), .Kind = Name("k"), .Writes = {c}, .Scope = NodeScope::View});

	CompiledGraph compiled;
	Name offender;
	CHECK(graph.Compile(compiled, offender) == GraphStatus::SharedBetweenViews);
	CHECK(offender == Name("middle"));
	// Nothing half-compiled is left behind for a caller that ignored the status.
	CHECK(compiled.Shared.empty());
	CHECK(compiled.PerView.empty());
	CHECK(compiled.Final.empty());

	// Checked over the enabled set: the middle node is only "between" views
	// while the per-view node after it runs.
	REQUIRE(graph.SetEnabled(last, false));
	CHECK(graph.Compile(compiled, offender) == GraphStatus::Ok);
	CHECK(compiled.Final.size() == 1);
}

TEST_CASE("a node id means nothing outside the graph that issued it", "[graph]") {
	// **The property a renderer got wrong, so it is worth stating outright.** A
	// `RunContext` carries ids, and ids are positions in the graph that issued
	// them - so the same number names a different node in a different graph.
	//
	// `render::Renderer` resolved every `RunContext` against the *standard*
	// graph while running a view's own pipeline. Nothing failed loudly: a custom
	// `raster` node came back with no parameters, so an authored shader became
	// "no shader set, so it draws nothing"; and a node writing `colour` resolved
	// to a different resource, so a post pass wrote a texture nothing presented.
	// Both read as a pass that never ran.
	//
	// A headless test cannot reach that code - it needs a GPU device - so this
	// asserts the property underneath it, which is what makes the mistake
	// possible and what a future caller has to keep in mind.
	RenderGraph first;
	const ResourceId firstColour = first.AddResource({.Name = Name("colour"), .Kind = ResourceKind::Colour});
	const NodeId firstNode = first.AddNode({.Name = Name("opaque"), .Kind = Name("opaque")});

	RenderGraph second;
	const ResourceId secondDepth = second.AddResource({.Name = Name("depth"), .Kind = ResourceKind::Depth});
	const NodeId secondNode = second.AddNode({.Name = Name("effect"), .Kind = Name("raster")});

	// The same numbers, issued independently.
	REQUIRE(firstColour.Value == secondDepth.Value);
	REQUIRE(firstNode.Value == secondNode.Value);

	// And naming entirely different things, which is the whole point: resolving
	// one graph's id against the other finds something rather than nothing.
	const Node *crossed = second.Find(firstNode);
	REQUIRE(crossed != nullptr);
	CHECK(crossed->Name == Name("effect"));
	CHECK(crossed->Name != first.Find(firstNode)->Name);

	const ResourceDesc *swapped = second.FindResourceDesc(firstColour);
	REQUIRE(swapped != nullptr);
	CHECK(swapped->Kind == ResourceKind::Depth);
	CHECK(swapped->Kind != first.FindResourceDesc(firstColour)->Kind);
}

TEST_CASE("late legacy graph refusals preserve every accepted execution block", "[graph]") {
	RenderGraph accepted;
	const auto shared = Colour(accepted, "accepted-shared");
	const auto view = Colour(accepted, "accepted-view");
	const auto final = Colour(accepted, "accepted-final");
	accepted.AddNode({.Name = Name("accepted-setup"), .Writes = {shared}, .Scope = NodeScope::World});
	accepted.AddNode(
		{.Name = Name("accepted-view"), .Reads = {shared}, .Writes = {view}, .Scope = NodeScope::View}
	);
	accepted.AddNode({.Name = Name("accepted-final"), .Writes = {final}, .Scope = NodeScope::Frame});
	CompiledGraph compiled;
	Name offender;
	REQUIRE(accepted.Compile(compiled, offender) == GraphStatus::Ok);
	engine::graph::RenderStageProjection compiledExecution;
	REQUIRE(
		engine::graph::ProjectRenderStage(accepted, compiled, compiledExecution, offender) ==
		engine::graph::EngineGraphStatus::Ok
	);
	REQUIRE_FALSE(compiled.Shared.empty());
	REQUIRE_FALSE(compiled.PerView.empty());
	REQUIRE_FALSE(compiled.Final.empty());
	const auto retained = compiled;
	RenderGraph refused;
	const auto a = Colour(refused, "a");
	const auto b = Colour(refused, "b");
	const auto c = Colour(refused, "c");
	GraphStatus expected = GraphStatus::SharedBetweenViews;
	Name expectedOffender("middle");
	SECTION("late shared node between views") {
		refused.AddNode({.Name = Name("first"), .Writes = {a}, .Scope = NodeScope::View});
		refused.AddNode({.Name = Name("middle"), .Writes = {b}, .Scope = NodeScope::Frame});
		refused.AddNode({.Name = Name("last"), .Writes = {c}, .Scope = NodeScope::View});
	}
	SECTION("late read before its producer") {
		refused.AddNode({.Name = Name("valid-prefix"), .Writes = {a}, .Scope = NodeScope::World});
		refused.AddNode(
			{.Name = Name("early-reader"), .Reads = {c}, .Writes = {b}, .Scope = NodeScope::View}
		);
		refused.AddNode({.Name = Name("late-writer"), .Writes = {c}, .Scope = NodeScope::Frame});
		expected = GraphStatus::ReadsBeforeWrite;
		expectedOffender = Name("early-reader");
	}
	REQUIRE(refused.Validate(offender) == GraphStatus::Ok);
	CHECK(refused.Compile(compiled, offender) == expected);
	CHECK(offender == expectedOffender);
	CHECK(compiled.Shared == retained.Shared);
	CHECK(compiled.PerView == retained.PerView);
	CHECK(compiled.Final == retained.Final);
	Recorder recorder;
	REQUIRE(engine::graph::ExecuteRenderStage(accepted, compiledExecution, recorder, 2));
	CHECK(
		recorder.Ran ==
		std::vector<std::string>{"accepted-setup", "accepted-view@0", "accepted-view@1", "accepted-final"}
	);
}

TEST_CASE("render graph resource admission preserves handles at its bounded capacity", "[graph]") {
	RenderGraph graph;
	for (size_t index = 0; index < RenderGraph::MAXIMUM_RESOURCES; index++) {
		const auto id = graph.AddResource({.Name = Name("bounded-" + std::to_string(index))});
		REQUIRE(id.Value == index + 1);
	}
	CHECK_FALSE(graph.AddResource({.Name = Name("one-over")}).IsValid());
	CHECK(graph.ResourceCount() == RenderGraph::MAXIMUM_RESOURCES);
	for (uint32_t value = 1; value <= graph.ResourceCount(); value++)
		CHECK(
			graph.FindResourceDesc(ResourceId{value})->Name == Name("bounded-" + std::to_string(value - 1))
		);
}

TEST_CASE("render graph bounds each binding list before copying enabled or disabled nodes", "[graph]") {
	const bool enabled = GENERATE(true, false);
	RenderGraph graph;
	const auto resource = Colour(graph, "bounded");
	Node node;
	node.Name = Name("at-cap");
	node.Enabled = enabled;
	node.Reads.assign(RenderGraph::MAXIMUM_RESOURCE_USES, resource);
	node.Writes.assign(RenderGraph::MAXIMUM_RESOURCE_USES, resource);
	node.ReadPorts.assign(RenderGraph::MAXIMUM_RESOURCE_USES, Name("read"));
	node.WritePorts.assign(RenderGraph::MAXIMUM_RESOURCE_USES, Name("write"));
	const auto accepted = graph.AddNode(node);
	REQUIRE(accepted.IsValid());
	CHECK(graph.Find(accepted)->Reads == node.Reads);
	CHECK(graph.Find(accepted)->Writes == node.Writes);
	CHECK(graph.Find(accepted)->ReadPorts == node.ReadPorts);
	CHECK(graph.Find(accepted)->WritePorts == node.WritePorts);
	node.Name = Name("one-over");
	SECTION("reads") {
		node.Reads.push_back(resource);
	}
	SECTION("writes") {
		node.Writes.push_back(resource);
	}
	SECTION("read ports") {
		node.ReadPorts.push_back(Name("read"));
	}
	SECTION("write ports") {
		node.WritePorts.push_back(Name("write"));
	}
	CHECK_FALSE(graph.AddNode(node).IsValid());
	CHECK_FALSE(graph.AddNode(std::move(node)).IsValid());
	CHECK(graph.Count() == 1);
	CHECK(graph.Find(accepted)->Name == Name("at-cap"));
	// Port annotations remain optional; admission does not invent an alignment rule.
	Node unannotated;
	unannotated.Name = Name("unannotated");
	unannotated.Reads = {resource};
	CHECK(graph.AddNode(std::move(unannotated)).IsValid());
}

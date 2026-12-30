#include "../RenderFixture.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/ContextNodeTable.hpp"
#include "pipeline/RenderNodeExecutor.hpp"

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/RenderStage.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/render/pipeline/GraphRunner.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.graphrunner")
TEST_DEPENDS("engine.graph.rendergraph")

using engine::core::Name;
using engine::graph::CompiledGraph;
using engine::graph::RenderGraph;
using engine::graph::RunContext;
using engine::render::GraphRunner;
using engine::render::NodeTable;

namespace {
	RenderGraph DefaultGraph() {
		RenderGraph graph;
		Name offender;
		REQUIRE(
			engine::graph::Build(engine::graph::DefaultPbrDocument(), graph, offender) ==
			engine::graph::PipelineDocumentStatus::Ok
		);
		return graph;
	}

	CompiledGraph Compile(const RenderGraph &graph) {
		CompiledGraph compiled;
		Name offender;
		REQUIRE(graph.Compile(compiled, offender) == engine::graph::GraphStatus::Ok);
		return compiled;
	}

	engine::graph::RenderStageProjection Project(const RenderGraph &graph, const CompiledGraph &compiled) {
		engine::graph::RenderStageProjection projection;
		Name offender;
		REQUIRE(
			engine::graph::ProjectRenderStage(graph, compiled, projection, offender) ==
			engine::graph::EngineGraphStatus::Ok
		);
		return projection;
	}

	void Record(const RenderGraph &graph, NodeTable &table, std::vector<std::string> &ran) {
		for (uint32_t value = 1; value <= graph.Count(); value++) {
			const engine::graph::Node *node = graph.Find(engine::graph::NodeId{value});
			REQUIRE(node != nullptr);
			table.Set(node->Kind, [&ran](const RunContext &context) {
				std::string entry(context.Name.Text());
				if (context.View != RunContext::WHOLE_FRAME) {
					entry += "@" + std::to_string(context.View);
				}
				ran.push_back(std::move(entry));
				return true;
			});
		}
	}

	// The default PBR graph with a `lighting-baseline` output written beside
	// deferred lighting's colour, before or after it, at the colour's 65 by 37
	// extent or a mismatched 33 by 19.
	RenderGraph BaselineGraph(bool baselineFirst, bool matchingExtent) {
		using engine::graph::EditKind;
		engine::graph::PipelineDocument document;
		document.Record(
			{.Kind = EditKind::AddResource,
			 .Name = Name("lighting-baseline"),
			 .Resource = engine::graph::ResourceKind::Colour,
			 .Format = engine::graph::ResourceFormat::RGBA32F,
			 .Width = matchingExtent ? 65u : 33u,
			 .Height = matchingExtent ? 37u : 19u}
		);
		const engine::graph::Edit baselineWrite{
			.Kind = EditKind::Writes, .Target = Name("lighting-baseline"), .Key = Name("lighting-baseline")
		};
		const engine::graph::PipelineDocument base =
			engine::graph::FlatDocument(engine::graph::DefaultPbrDocument());
		Name writer;
		for (auto edit : base.Edits()) {
			if (edit.Kind == EditKind::AddNode) writer = edit.Name;
			if (edit.Kind == EditKind::AddResource && edit.Name == Name("lit")) {
				edit.Width = 65;
				edit.Height = 37;
			}
			const bool colourWrite = writer == Name("deferred-lighting") && edit.Kind == EditKind::Writes &&
									 edit.Target == Name("lit");
			if (colourWrite && baselineFirst) document.Record(baselineWrite);
			document.Record(edit);
			if (colourWrite && !baselineFirst) document.Record(baselineWrite);
		}
		RenderGraph graph;
		Name offender;
		REQUIRE(engine::graph::Build(document, graph, offender) == engine::graph::PipelineDocumentStatus::Ok);
		return graph;
	}
}

TEST_CASE("the default graph is dispatched in authored order", "[render][graph]") {
	const RenderGraph graph = DefaultGraph();
	std::vector<std::string> ran;
	NodeTable table;
	Record(graph, table, ran);

	GraphRunner runner(table);
	const uint64_t worlds[] = {7};
	const auto execution = Project(graph, Compile(graph));
	REQUIRE(engine::graph::ExecuteRenderStage(graph, execution, runner, worlds));

	CHECK(
		ran == std::vector<std::string>{
				   "world",
				   "mesh-residency",
				   "shadow",
				   "rain-exposure",
				   "surface-wetness",
				   "skybox-compute",
				   "clouds-compute",
				   "weather-residency",
				   "weather-field",
				   "weather-summary",
				   "weather-shadow-map",
				   "camera@0",
				   "last-frame@0",
				   "entities@0",
				   "cull-frustum@0",
				   "order-draw@0",
				   "delta-upload@0",
				   "select-lod@0",
				   "local-shadows@0",
				   "surface-capture@0",
				   "gbuffer@0",
				   "terrain@0",
				   "foliage@0",
				   "impostors@0",
				   "particle-meshes@0",
				   "depth-linearise@0",
				   "decals@0",
				   "ssao@0",
				   "ssao-upsample@0",
				   "deferred-lighting@0",
				   "bounced-light@0",
				   "screen-space-reflections@0",
				   "lighting-passes@0",
				   "water-simulate@0",
				   "water-surface@0",
				   "sky@0",
				   "weather-integrate@0",
				   "weather-history@0",
				   "weather-reconstruct@0",
				   "fog@0",
				   "mirror-overlay@0",
				   "transparent@0",
				   "highlights@0",
				   "water-underwater@0",
				   "transparent-passes@0",
				   "wormholes@0",
				   "shader-lenses@0",
				   "dof@0",
				   "god-rays@0",
				   "bloom@0",
				   "tonemap@0",
				   "adornments@0",
				   "present",
				   "interface",
				   "overlay",
				   "output-image",
			   }
	);
	CHECK(runner.Submitted() == ran.size());
	CHECK_FALSE(runner.Unhandled().IsValid());
}

TEST_CASE("world work is shared while view work is repeated", "[render][graph]") {
	const RenderGraph graph = DefaultGraph();
	std::vector<std::string> ran;
	NodeTable table;
	Record(graph, table, ran);

	GraphRunner runner(table);
	const uint64_t worlds[] = {3, 3, 9};
	const auto execution = Project(graph, Compile(graph));
	REQUIRE(engine::graph::ExecuteRenderStage(graph, execution, runner, worlds));

	CHECK(std::count(ran.begin(), ran.end(), "shadow") == 2);
	CHECK(std::count(ran.begin(), ran.end(), "world") == 2);
	CHECK(std::count(ran.begin(), ran.end(), "skybox-compute") == 2);
	CHECK(std::count(ran.begin(), ran.end(), "clouds-compute") == 2);
	CHECK(std::count(ran.begin(), ran.end(), "weather-residency") == 2);
	CHECK(std::count(ran.begin(), ran.end(), "weather-field") == 2);
	CHECK(std::count(ran.begin(), ran.end(), "weather-summary") == 2);
	CHECK(std::count(ran.begin(), ran.end(), "weather-shadow-map") == 2);
	CHECK(std::count(ran.begin(), ran.end(), "weather-history@0") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "weather-history@1") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "weather-history@2") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "weather-integrate@0") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "weather-integrate@1") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "weather-integrate@2") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "weather-reconstruct@0") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "weather-reconstruct@1") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "weather-reconstruct@2") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "gbuffer@0") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "gbuffer@1") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "gbuffer@2") == 1);
	CHECK(std::count(ran.begin(), ran.end(), "present") == 1);
}

TEST_CASE("graph runner readers observe authored resource versions", "[render][graph]") {
	for (const bool secondEnabled : {true, false}) {
		CAPTURE(secondEnabled);
		RenderGraph graph;
		const auto colour =
			graph.AddResource({.Name = Name("authored-colour"), .Kind = engine::graph::ResourceKind::Colour});
		const auto add = [&](const char *name, const char *kind, bool writes, bool enabled = true) {
			engine::graph::Node node;
			node.Name = Name(name);
			node.Kind = Name(kind);
			node.Scope = engine::graph::NodeScope::View;
			node.Enabled = enabled;
			if (writes)
				node.Writes = {colour};
			else
				node.Reads = {colour};
			graph.AddNode(node);
		};
		add("first", "write-authored-colour", true);
		add("before-overwrite", "read-authored-colour", false);
		add("second", "write-authored-colour", true, secondEnabled);
		add("after-overwrite", "read-authored-colour", false);

		std::array<std::string, 2> current;
		std::vector<std::string> observed;
		std::vector<std::string> order;
		NodeTable table;
		REQUIRE(table.Set(Name("write-authored-colour"), [&](const RunContext &context) {
			REQUIRE(context.View < current.size());
			current[context.View] = std::string(context.Name.Text());
			order.push_back(current[context.View] + "@" + std::to_string(context.View));
			return true;
		}));
		REQUIRE(table.Set(Name("read-authored-colour"), [&](const RunContext &context) {
			REQUIRE(context.View < current.size());
			const std::string label = std::string(context.Name.Text()) + "@" + std::to_string(context.View);
			order.push_back(label);
			observed.push_back(label + "=" + current[context.View]);
			return true;
		}));
		GraphRunner runner(table);
		const uint64_t worlds[] = {7, 8};
		const auto execution = Project(graph, Compile(graph));
		REQUIRE(engine::graph::ExecuteRenderStage(graph, execution, runner, worlds));
		CHECK(runner.Submitted() == (secondEnabled ? 8 : 6));
		std::vector<std::string> expectedOrder;
		std::vector<std::string> expectedObserved;
		for (size_t view = 0; view < 2; ++view) {
			const std::string suffix = "@" + std::to_string(view);
			expectedOrder.push_back("first" + suffix);
			expectedOrder.push_back("before-overwrite" + suffix);
			if (secondEnabled) expectedOrder.push_back("second" + suffix);
			expectedOrder.push_back("after-overwrite" + suffix);
			expectedObserved.push_back("before-overwrite" + suffix + "=first");
			expectedObserved.push_back("after-overwrite" + suffix + (secondEnabled ? "=second" : "=first"));
		}
		CHECK(order == expectedOrder);
		CHECK(observed == expectedObserved);
	}
}

TEST_CASE("graph runner dispatches history reads before same-frame writes", "[render][graph]") {
	RenderGraph graph;
	const auto history = graph.AddResource(
		{.Name = Name("history-colour"),
		 .Kind = engine::graph::ResourceKind::Colour,
		 .External = true,
		 .Lifetime = engine::graph::ResourceLifetime::History}
	);
	const auto add = [&](const char *name, const char *kind, bool writes) {
		engine::graph::Node node;
		node.Name = Name(name);
		node.Kind = Name(kind);
		node.Scope = engine::graph::NodeScope::View;
		if (writes)
			node.Writes = {history};
		else
			node.Reads = {history};
		graph.AddNode(node);
	};
	add("read-previous", "read-history", false);
	add("first-write", "write-history", true);
	add("second-write", "write-history", true);
	engine::graph::ExecutionSchedule schedule;
	Name offender;
	REQUIRE(engine::graph::CompileSchedule(graph, schedule, offender) == engine::graph::ScheduleStatus::Ok);
	const auto compiled = Compile(graph);
	const auto execution = Project(graph, compiled);

	// This small store models generations to check dispatch. It does not exercise GPU aliasing.
	std::string previous = "prior";
	std::string next;
	std::vector<std::string> observed;
	std::vector<std::string> order;
	NodeTable table;
	REQUIRE(table.Set(Name("read-history"), [&](const RunContext &context) {
		order.emplace_back(context.Name.Text());
		observed.push_back(previous);
		return true;
	}));
	REQUIRE(table.Set(Name("write-history"), [&](const RunContext &context) {
		order.emplace_back(context.Name.Text());
		next = std::string(context.Name.Text());
		return true;
	}));
	const uint64_t worlds[] = {7};
	for (size_t frame = 0; frame < 2; ++frame) {
		GraphRunner runner(table);
		REQUIRE(engine::graph::ExecuteRenderStage(graph, execution, runner, worlds));
		CHECK(runner.Submitted() == 3);
		CHECK(next == "second-write");
		previous = next;
		next.clear();
	}
	CHECK(observed == std::vector<std::string>{"prior", "second-write"});
	CHECK(
		order ==
		std::vector<std::string>{
			"read-previous", "first-write", "second-write", "read-previous", "first-write", "second-write"
		}
	);
}

TEST_CASE("graph runner carries world values through views before frame work", "[render][graph]") {
	RenderGraph graph;
	const auto worldColour =
		graph.AddResource({.Name = Name("world-colour"), .Kind = engine::graph::ResourceKind::Colour});
	const auto viewColour =
		graph.AddResource({.Name = Name("view-colour"), .Kind = engine::graph::ResourceKind::Colour});
	engine::graph::Node world;
	world.Name = Name("world-write");
	world.Kind = Name("write-world-colour");
	world.Scope = engine::graph::NodeScope::World;
	world.Writes = {worldColour};
	graph.AddNode(world);
	engine::graph::Node view;
	view.Name = Name("view-read");
	view.Kind = Name("read-world-colour");
	view.Scope = engine::graph::NodeScope::View;
	view.Reads = {worldColour};
	view.Writes = {viewColour};
	graph.AddNode(view);
	engine::graph::Node frame;
	frame.Name = Name("frame-read");
	frame.Kind = Name("read-view-colour");
	frame.Scope = engine::graph::NodeScope::Frame;
	frame.Reads = {viewColour};
	graph.AddNode(frame);
	engine::graph::ExecutionSchedule schedule;
	Name offender;
	REQUIRE(engine::graph::CompileSchedule(graph, schedule, offender) == engine::graph::ScheduleStatus::Ok);

	std::array<std::string, 2> worldValues;
	std::array<std::string, 3> viewValues;
	std::vector<std::string> order;
	std::string frameValue;
	NodeTable table;
	REQUIRE(table.Set(Name("write-world-colour"), [&](const RunContext &context) {
		REQUIRE(context.View == RunContext::WHOLE_FRAME);
		REQUIRE(context.World < worldValues.size());
		worldValues[context.World] = "world" + std::to_string(context.World);
		order.push_back("W" + std::to_string(context.World));
		return true;
	}));
	REQUIRE(table.Set(Name("read-world-colour"), [&](const RunContext &context) {
		REQUIRE(context.View < viewValues.size());
		REQUIRE(context.World < worldValues.size());
		viewValues[context.View] = worldValues[context.World];
		order.push_back("V" + std::to_string(context.View));
		return true;
	}));
	REQUIRE(table.Set(Name("read-view-colour"), [&](const RunContext &context) {
		REQUIRE(context.View == RunContext::WHOLE_FRAME);
		REQUIRE(context.World == RunContext::WHOLE_FRAME);
		frameValue = viewValues[0] + "," + viewValues[1] + "," + viewValues[2];
		order.push_back("F");
		return true;
	}));
	GraphRunner runner(table);
	const uint64_t worlds[] = {7, 7, 9};
	const auto execution = Project(graph, Compile(graph));
	REQUIRE(engine::graph::ExecuteRenderStage(graph, execution, runner, worlds));
	CHECK(runner.Submitted() == 6);
	CHECK(order == std::vector<std::string>{"W0", "V0", "V1", "W1", "V2", "F"});
	CHECK(viewValues == std::array<std::string, 3>{"world0", "world0", "world1"});
	CHECK(frameValue == "world0,world0,world1");
}

TEST_CASE("clouds consume the skybox producer in the same world invocation", "[render][graph]") {
	const RenderGraph graph = DefaultGraph();
	const engine::graph::Node *skybox = nullptr;
	const engine::graph::Node *clouds = nullptr;
	for (uint32_t value = 1; value <= graph.Count(); ++value) {
		const auto *node = graph.Find(engine::graph::NodeId{value});
		if (node == nullptr) continue;
		if (node->Kind == Name("skybox-compute")) skybox = node;
		if (node->Kind == Name("clouds-compute")) clouds = node;
	}
	REQUIRE(skybox != nullptr);
	REQUIRE(clouds != nullptr);
	REQUIRE(skybox->Writes.size() == 1);
	REQUIRE(clouds->Reads.size() == 1);
	CHECK(skybox->Scope == engine::graph::NodeScope::World);
	CHECK(clouds->Scope == engine::graph::NodeScope::World);
	CHECK(clouds->Reads.front() == skybox->Writes.front());

	const CompiledGraph compiled = Compile(graph);
	const auto position = [&](Name kind) {
		for (size_t index = 0; index < compiled.Shared.size(); ++index) {
			const auto *node = graph.Find(compiled.Shared[index]);
			if (node != nullptr && node->Kind == kind) return index;
		}
		return compiled.Shared.size();
	};
	CHECK(position(Name("skybox-compute")) < position(Name("clouds-compute")));
}

TEST_CASE("missing backend kinds are reported before execution", "[render][graph]") {
	RenderGraph graph;
	const auto target = graph.AddResource({.Name = Name("target")});
	REQUIRE(target.IsValid());

	engine::graph::Node first;
	first.Name = Name("zeta");
	first.Kind = Name("missing-zeta");
	first.Writes = {target};
	first.Scope = engine::graph::NodeScope::View;
	REQUIRE(graph.AddNode(first).IsValid());

	engine::graph::Node second = first;
	second.Name = Name("alpha");
	second.Kind = Name("missing-alpha");
	REQUIRE(graph.AddNode(second).IsValid());

	NodeTable table;
	const std::vector<Name> missing = table.Missing(graph);
	REQUIRE(missing.size() == 2);
	CHECK(missing[0] == Name("missing-alpha"));
	CHECK(missing[1] == Name("missing-zeta"));

	table.Set(Name("missing-zeta"), [](const RunContext &) { return true; });
	GraphRunner runner(table);
	const auto execution = Project(graph, Compile(graph));
	CHECK_FALSE(engine::graph::ExecuteRenderStage(graph, execution, runner, size_t{1}));
	CHECK(runner.Unhandled() == Name("missing-alpha"));
}

TEST_CASE("invalid node registrations are refused", "[render][graph]") {
	NodeTable table;
	CHECK_FALSE(table.Set({}, [](const RunContext &) { return true; }));
	CHECK_FALSE(table.Set(Name("valid"), {}));
	CHECK(table.Set(Name("valid"), [](const RunContext &) { return true; }));
	CHECK(table.Has(Name("valid")));
	CHECK(table.Count() == 1);
	table.Clear();
	CHECK(table.Count() == 0);
}

TEST_CASE("registered handler refusal reports the authored node", "[render][graph]") {
	RenderGraph graph;
	const auto target = graph.AddResource({.Name = Name("target")});
	REQUIRE(target.IsValid());
	engine::graph::Node node;
	node.Name = Name("deferred-output");
	node.Kind = Name("deferred-lighting");
	node.Writes = {target};
	node.Scope = engine::graph::NodeScope::View;
	REQUIRE(graph.AddNode(node).IsValid());

	NodeTable table;
	REQUIRE(table.Set(Name("deferred-lighting"), [](const RunContext &) { return false; }));
	const auto execution = Project(graph, Compile(graph));
	for (const auto tier :
		 {engine::render::ProfilingTier::Off,
		  engine::render::ProfilingTier::Cpu,
		  engine::render::ProfilingTier::Full}) {
		GraphRunner runner(table, tier);
		CHECK_FALSE(engine::graph::ExecuteRenderStage(graph, execution, runner, size_t{1}));
		CHECK(runner.Rejected() == Name("deferred-output"));
		CHECK_FALSE(runner.Unhandled().IsValid());
	}
}

TEST_CASE("deferred baseline port extent follows its port in either order", "[render][graph]") {
	const bool baselineFirst = GENERATE(false, true);
	const bool matchingExtent = GENERATE(false, true);
	CAPTURE(baselineFirst, matchingExtent);
	const RenderGraph graph = BaselineGraph(baselineFirst, matchingExtent);
	const engine::graph::Node *deferred = nullptr;
	for (uint32_t value = 1; value <= graph.Count(); ++value) {
		const auto *node = graph.Find(engine::graph::NodeId{value});
		if (node != nullptr && node->Kind == Name("deferred-lighting")) {
			deferred = node;
			break;
		}
	}
	REQUIRE(deferred != nullptr);
	const auto colourPort =
		std::find(deferred->WritePorts.begin(), deferred->WritePorts.end(), Name("colour"));
	const auto baselinePort =
		std::find(deferred->WritePorts.begin(), deferred->WritePorts.end(), Name("lighting-baseline"));
	REQUIRE(colourPort != deferred->WritePorts.end());
	REQUIRE(baselinePort != deferred->WritePorts.end());
	const auto *colour = graph.FindResourceDesc(deferred->Writes[colourPort - deferred->WritePorts.begin()]);
	const auto *baseline =
		graph.FindResourceDesc(deferred->Writes[baselinePort - deferred->WritePorts.begin()]);
	REQUIRE(colour != nullptr);
	REQUIRE(baseline != nullptr);
	uint32_t colourWidth = 0, colourHeight = 0, baselineWidth = 0, baselineHeight = 0;
	colour->Resolve(1, 1, colourWidth, colourHeight);
	baseline->Resolve(1, 1, baselineWidth, baselineHeight);
	CHECK(colourWidth == 65);
	CHECK(colourHeight == 37);
	CHECK(baseline->Format == engine::graph::ResourceFormat::RGBA32F);
	CHECK((baselineWidth == colourWidth && baselineHeight == colourHeight) == matchingExtent);
}

TEST_CASE("backend support and catalogue declarations stay in lockstep", "[render][graph]") {
	engine::graph::RegisterRenderNodeKinds();
	const std::vector<engine::render::BackendNode> backends = engine::render::BackendNodes();
	for (const std::string_view kind : engine::render::BuiltInBackendKinds()) {
		const auto *spec = engine::graph::NodeCatalogue::Find(Name(kind));
		INFO("backend kind: " << kind);
		REQUIRE(spec != nullptr);
		CHECK(spec->BuiltInBackend);
	}

	for (const engine::graph::NodeKindSpec &spec : engine::graph::NodeCatalogue::All()) {
		const auto backend = std::find_if(
			backends.begin(), backends.end(), [&spec](const engine::render::BackendNode &candidate) {
				return candidate.Kind == spec.Kind;
			}
		);
		INFO("kind: " << spec.Kind.Text());
		CHECK((backend != backends.end()) == spec.BuiltInBackend);
		if (backend != backends.end()) {
			CHECK(backend->Scope == spec.Scope);
			CHECK(backend->Queue == spec.Queue);
		}
	}
}

TEST_CASE("GraphRunner owns profiling tiers and dropped mark accounting", "[render][profile]") {
	const RenderGraph graph = DefaultGraph();
	std::vector<std::string> ran;
	NodeTable table;
	Record(graph, table, ran);

	size_t opened = 0;
	size_t closed = 0;
	engine::render::NodeProfileHooks profile;
	profile.Enabled = [](const RunContext &context) { return context.Kind != Name("shadow"); };
	profile.Begin = [&opened](const RunContext &) { opened++; };
	profile.End = [&closed](const RunContext &context) {
		closed++;
		return context.Kind == Name("gbuffer") ? size_t{2} : size_t{0};
	};
	GraphRunner full(table, engine::render::ProfilingTier::Full, std::move(profile));
	const uint64_t worlds[] = {7};
	const auto execution = Project(graph, Compile(graph));
	REQUIRE(engine::graph::ExecuteRenderStage(graph, execution, full, worlds));
	// Bloom is a separate HDR graph pass and is profiled with the rest of the
	// view chain, even when its authored intensity leaves it pass-through.
	CHECK(opened == ran.size() - 1);
	CHECK(closed == opened);
	CHECK(full.DroppedProfileMarks() == 2);

	opened = 0;
	closed = 0;
	engine::render::NodeProfileHooks disabled;
	disabled.Begin = [&opened](const RunContext &) { opened++; };
	disabled.End = [&closed](const RunContext &) {
		closed++;
		return size_t{4};
	};
	GraphRunner off(table, engine::render::ProfilingTier::Off, std::move(disabled));
	REQUIRE(engine::graph::ExecuteRenderStage(graph, execution, off, worlds));
	CHECK(opened == 0);
	CHECK(closed == 0);
	CHECK(off.DroppedProfileMarks() == 0);
}

TEST_CASE(
	"deferred baseline extents validate in either port order and a refused replacement keeps the last good "
	"pipeline",
	"[render][gpu][graph][lighting-baseline-extent][.]"
) {
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	render::OverlayImage overlay;

	// Deferred lighting runs only when its baseline matches the colour extent,
	// whichever output port was declared first.
	for (const bool baselineFirst : {false, true}) {
		for (const bool matchingExtent : {false, true}) {
			CAPTURE(baselineFirst, matchingExtent);
			const Name pipelineName(
				std::string("baseline-extent-") + (baselineFirst ? "first-" : "second-") +
				(matchingExtent ? "matching" : "mismatched")
			);
			REQUIRE(fixture.Render.SetPipeline(pipelineName, BaselineGraph(baselineFirst, matchingExtent)));
			render::SceneTarget target{65, 37};
			render::View view;
			view.Pipeline = pipelineName;
			view.Target = &target;
			const auto report = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			CHECK(report.Ran(Name("deferred-lighting")) == matchingExtent);
		}
	}

	// A backend-refused replacement preserves the installed projected render result.
	{
		const Name pipelineName("projected-last-good");
		const auto pipeline = DefaultGraph();
		REQUIRE(fixture.Render.SetPipeline(pipelineName, pipeline));
		const auto identity = fixture.Render.ResolvePipelineIdentity(pipelineName);
		REQUIRE(identity);
		scene::DrawInstance instance;
		instance.Source = 1;
		instance.Frame.Position = {0.0f, 0.0f, -4.0f};
		instance.HalfExtent = {1.0f, 1.0f, 1.0f};
		instance.Tint = {1.0f, 0.0f, 0.0f};
		instance.CastShadow = false;
		render::SceneTarget target{33, 25};
		render::View view;
		view.World = 991;
		view.WorldName = Name("projected-last-good-world");
		view.Pipeline = pipelineName;
		view.Target = &target;
		view.Instances = std::span(&instance, 1);
		view.OverrideLighting = true;
		view.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
		view.Lighting.OutdoorAmbient = {};
		view.Lighting.Direct = {};
		const auto draw = [&] {
			const auto report = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(report.Ran(Name("gbuffer")));
			REQUIRE(report.Ran(Name("deferred-lighting")));
			REQUIRE(report.Ran(Name("tonemap")));
			return render::test::CapturePresentationResource(
				fixture.Render, Name("tonemapped"), 0, target.Width, target.Height
			);
		};
		const auto before = draw();
		auto refused = pipeline;
		const auto storage =
			refused.AddResource({.Name = Name("unsupported-result"), .Kind = graph::ResourceKind::Storage});
		REQUIRE(storage.IsValid());
		REQUIRE(refused
					.AddNode(
						{.Name = Name("unsupported-result"),
						 .Kind = Name("unsupported-projection-test"),
						 .Writes = {storage},
						 .Scope = graph::NodeScope::Frame}
					)
					.IsValid());
		const auto refusal = fixture.Render.SetPipelineWithResult(pipelineName, refused);
		REQUIRE(refusal.Failure);
		CHECK(refusal.Failure->Stage == render::PipelineAdmissionStage::Backend);
		CHECK(refusal.Failure->Offender == Name("unsupported-projection-test"));
		const auto retained = fixture.Render.ResolvePipelineIdentity(pipelineName);
		REQUIRE(retained);
		CHECK(retained->Revision == identity->Revision);
		const auto after = draw();
		const auto pixel = [](const render::test::CapturedImage &image) {
			const auto *centre =
				image.Bytes.data() + (image.Height / 2) * image.RowStrideBytes + (image.Width / 2) * 4;
			return std::array{
				std::to_integer<int>(centre[0]),
				std::to_integer<int>(centre[1]),
				std::to_integer<int>(centre[2])
			};
		};
		const auto expected = pixel(before);
		const auto actual = pixel(after);
		CHECK(expected[0] > expected[1] + 32);
		CHECK(expected[0] > expected[2] + 32);
		for (size_t channel = 0; channel < expected.size(); channel++)
			CHECK(std::abs(actual[channel] - expected[channel]) <= 1);
	}
}

TEST_CASE("immutable renderer dispatch borrows each current recording", "[render][graph]") {
	using namespace engine::render;
	Renderer owner;
	auto state = std::make_unique<ViewRecording::Impl>();
	state->ProfileTier = ProfilingTier::Off;
	ViewRecording::Impl::InstalledPipeline pipeline;
	FrameResult firstResult;
	FrameResult secondResult;
	const ViewInput input;
	const auto prepared = std::make_unique<PreparedView>();
	prepared->Pipeline = &pipeline;
	prepared->Damage.Scene = true;
	auto first = std::make_unique<ViewRecording>(owner, *state, firstResult, input, *prepared);
	auto second = std::make_unique<ViewRecording>(owner, *state, secondResult, input, *prepared);
	RunContext context;
	context.Kind = Name("world");
	context.Name = Name("first-world");
	{
		GraphRunner runner(first->Dispatch(), ProfilingTier::Off);
		REQUIRE(runner.Run(context));
	}
	CHECK(firstResult.Ran(Name("first-world")));
	CHECK(secondResult.Nodes.empty());
	first.reset();
	context.Name = Name("second-world");
	const auto dispatch = second->Dispatch();
	for (const auto &kind : BuiltInBackendKinds())
		CHECK(dispatch.Has(dispatch.Context, Name(kind)));
	GraphRunner runner(dispatch, ProfilingTier::Off);
	REQUIRE(runner.Run(context));
	CHECK(secondResult.Ran(Name("second-world")));
	CHECK_FALSE(firstResult.Ran(Name("second-world")));

	prepared->Damage.Scene = false;
	context.Name = Name("idle-world");
	REQUIRE(runner.Run(context));
	CHECK_FALSE(secondResult.Ran(context.Name));
	pipeline.RetainedFamilies = RetainedUpload;
	context.Name = Name("retained-world");
	REQUIRE(runner.Run(context));
	CHECK(secondResult.Ran(context.Name));

	context.Kind = Name("uninstalled-recording-handler");
	CHECK_FALSE(runner.Run(context));
	CHECK(runner.Unhandled() == context.Kind);
}

TEST_CASE("renderer dispatch copies custom handlers for each recording", "[render][graph]") {
	using namespace engine;
	graph::NodeKindSpec spec;
	spec.Kind = Name("dispatch-replacement-test");
	spec.Scope = graph::NodeScope::Frame;
	spec.Queue = graph::ExecutionQueue::Cpu;
	REQUIRE(graph::RegisterNodeKind(spec));
	render::Renderer owner;
	auto state = std::make_unique<render::ViewRecording::Impl>();
	render::FrameResult result;
	const render::ViewInput input;
	const auto prepared = std::make_unique<render::PreparedView>();
	prepared->Damage.Scene = true;
	render::ViewRecording recording(owner, *state, result, input, *prepared);
	size_t firstCalls = 0;
	size_t replacementCalls = 0;
	REQUIRE(owner.InstallNodeHandler(spec.Kind, [&](const RunContext &) {
		++firstCalls;
		return true;
	}));
	RunContext context;
	context.Kind = spec.Kind;
	context.Name = Name("custom-output");
	GraphRunner runner(recording.Dispatch(), render::ProfilingTier::Off);
	REQUIRE(runner.Run(context));
	REQUIRE(owner.InstallNodeHandler(spec.Kind, [&](const RunContext &) {
		++replacementCalls;
		return false;
	}));
	REQUIRE(runner.Run(context));
	CHECK(firstCalls == 2);
	CHECK(replacementCalls == 0);
	render::FrameResult nextResult;
	render::ViewRecording nextRecording(owner, *state, nextResult, input, *prepared);
	GraphRunner nextRunner(nextRecording.Dispatch(), render::ProfilingTier::Off);
	CHECK_FALSE(nextRunner.Run(context));
	CHECK(firstCalls == 2);
	CHECK(replacementCalls == 1);
	CHECK(nextRunner.Rejected() == context.Name);
	CHECK_FALSE(nextRunner.Unhandled().IsValid());

	std::vector<size_t> observedCounts;
	REQUIRE(
		owner.InstallNodeHandler(spec.Kind, [calls = size_t{0}, &observedCounts](const RunContext &) mutable {
			observedCounts.push_back(++calls);
			return true;
		})
	);
	GraphRunner mutableRunner(recording.Dispatch(), render::ProfilingTier::Off);
	REQUIRE(mutableRunner.Run(context));
	REQUIRE(mutableRunner.Run(context));
	GraphRunner nextMutableRunner(nextRecording.Dispatch(), render::ProfilingTier::Off);
	REQUIRE(nextMutableRunner.Run(context));
	CHECK(observedCounts == std::vector<size_t>{1, 2, 1});
}

TEST_CASE("descriptor precedence follows the active retained families", "[render][graph]") {
	struct Recording {
		bool Authored(const RunContext &) {
			return false;
		}
		bool Geometry(const RunContext &) {
			return true;
		}
	};
	engine::render::ContextNodeTable<Recording> table;
	const Name kind("tessellate");
	table.SelectFamily(engine::render::RetainedAuthored);
	REQUIRE(table.Set(kind, &Recording::Authored));
	table.SelectFamily(engine::render::RetainedGeometry);
	REQUIRE(table.Set(kind, &Recording::Geometry));
	CHECK(table.Find(kind, UINT16_MAX) == &Recording::Geometry);
	CHECK(table.Find(kind, engine::render::RetainedAuthored) == &Recording::Authored);
	CHECK(table.Find(kind, engine::render::RetainedGeometry) == &Recording::Geometry);
	CHECK(table.Find(kind, 0) == nullptr);
	CHECK(table.Has(kind));
	CHECK_FALSE(table.Has(Name("absent")));
	CHECK_FALSE(table.Set({}, &Recording::Authored));
	CHECK_FALSE(table.Set(kind, nullptr));
}

TEST_CASE("the bounded descriptor catalogue refuses overflow", "[render][graph]") {
	struct Recording {
		bool Run(const RunContext &) {
			return true;
		}
	};
	engine::render::ContextNodeTable<Recording> table;
	for (size_t index = 0; index < 128; ++index)
		REQUIRE(table.Set(Name("descriptor-capacity"), &Recording::Run));
	CHECK_THROWS_AS(table.Set(Name("descriptor-overflow"), &Recording::Run), std::length_error);
}

TEST_CASE("descriptor indexing separates colliding kinds and family chains", "[render][graph]") {
	struct Recording {
		bool First(const RunContext &) {
			return true;
		}
		bool Second(const RunContext &) {
			return false;
		}
	};
	std::array<std::vector<Name>, 256> buckets;
	std::vector<Name> colliding;
	// Three distinct names sharing the descriptor hash exercise both successful
	// probing and a missing kind beyond occupied buckets, without reserving IDs.
	for (size_t index = 0; index < 513 && colliding.empty(); ++index) {
		const Name name("descriptor-index-collision-" + std::to_string(index));
		const uint32_t bucket = (name.Id() * 0x9e3779b9u) >> 24u;
		buckets[bucket].push_back(name);
		if (buckets[bucket].size() == 3) colliding = buckets[bucket];
	}
	REQUIRE(colliding.size() == 3);
	engine::render::ContextNodeTable<Recording> table;
	table.SelectFamily(1);
	REQUIRE(table.Set(colliding[0], &Recording::First));
	table.SelectFamily(2);
	REQUIRE(table.Set(colliding[1], &Recording::Second));
	table.SelectFamily(4);
	REQUIRE(table.Set(colliding[0], &Recording::Second));
	CHECK(table.Find(colliding[0], 1) == &Recording::First);
	CHECK(table.Find(colliding[0], 4) == &Recording::Second);
	CHECK(table.Find(colliding[0], UINT16_MAX) == &Recording::Second);
	CHECK(table.Find(colliding[1], 2) == &Recording::Second);
	CHECK(table.Resolve(colliding[0], 0).Known);
	CHECK(table.Resolve(colliding[0], 0).Run == nullptr);
	CHECK(table.Has(colliding[1]));
	CHECK_FALSE(table.Has(colliding[2]));
	CHECK_FALSE(table.Resolve(colliding[2], UINT16_MAX).Known);
	CHECK(table.Find(colliding[2], UINT16_MAX) == nullptr);
}

TEST_CASE(
	"a full descriptor index resolves every registered kind and stops missing probes", "[render][graph]"
) {
	struct Recording {
		bool Run(const RunContext &) {
			return true;
		}
	};
	engine::render::ContextNodeTable<Recording> table;
	std::array<Name, 128> names;
	for (size_t index = 0; index < names.size(); ++index) {
		names[index] = Name("descriptor-index-capacity-" + std::to_string(index));
		REQUIRE(table.Set(names[index], &Recording::Run));
	}
	for (const Name name : names) {
		CHECK(table.Has(name));
		CHECK(table.Find(name, 0) == &Recording::Run);
	}
	CHECK_FALSE(table.Has(Name("descriptor-index-capacity-missing")));
	CHECK_FALSE(table.Has({}));
	CHECK_THROWS_AS(
		table.Set(Name("descriptor-index-capacity-overflow"), &Recording::Run), std::length_error
	);
}

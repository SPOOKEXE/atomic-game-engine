// Where a node editor draws things, checked without an editor.
//
// **The edges are the part worth testing.** Columns are counting; the edge
// derivation is a decision - `RenderGraph` stores no wires, so what a line
// between two boxes *means* is chosen here, and choosing it wrong draws a
// canvas that is true about resources and false about data.

#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/PipelineView.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <string>

TEST_SUITE_ID("engine.graph.pipelineview")
TEST_DEPENDS("engine.graph.rendergraph")

using engine::core::Name;
using engine::graph::Band;
using engine::graph::CompiledGraph;
using engine::graph::Describe;
using engine::graph::GraphStatus;
using engine::graph::LayoutPipeline;
using engine::graph::PipelineLayout;
using engine::graph::RenderGraph;
using engine::graph::ResourceId;
using engine::graph::ResourceKind;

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

	PipelineLayout LayoutOf(const RenderGraph &graph) {
		CompiledGraph compiled;
		Name offender;
		REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
		return LayoutPipeline(graph, compiled);
	}

	// Whether an edge exists from one named node to another, over a resource.
	bool Joined(
		const RenderGraph &graph,
		const PipelineLayout &layout,
		std::string_view from,
		std::string_view to,
		std::string_view resource
	) {
		return std::any_of(
			layout.Edges.begin(), layout.Edges.end(), [&](const engine::graph::PlacedEdge &edge) {
				return graph.Find(edge.From)->Name == Name(from) && graph.Find(edge.To)->Name == Name(to) &&
					   edge.Resource == Name(resource);
			}
		);
	}

	size_t EdgesInto(const RenderGraph &graph, const PipelineLayout &layout, std::string_view to) {
		return static_cast<size_t>(std::count_if(
			layout.Edges.begin(), layout.Edges.end(), [&](const engine::graph::PlacedEdge &edge) {
				return graph.Find(edge.To)->Name == Name(to);
			}
		));
	}
}

TEST_CASE("every enabled node is placed, in execution order", "[graph]") {
	const RenderGraph graph = DefaultGraph();
	const PipelineLayout layout = LayoutOf(graph);
	CompiledGraph compiled;
	Name offender;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);

	const size_t expectedNodes = compiled.Shared.size() + compiled.PerView.size() + compiled.Final.size();
	REQUIRE(layout.Nodes.size() == expectedNodes);
	size_t placedIndex = 0;
	for (const auto *block : {&compiled.Shared, &compiled.PerView, &compiled.Final}) {
		for (const auto id : *block)
			CHECK(layout.Nodes[placedIndex++].Node == id);
	}
	CHECK(layout.Nodes.front().Name == Name("world"));
	CHECK(layout.Nodes.back().Name == Name("output-image"));
}

TEST_CASE("nodes are banded the way the frame runs", "[graph]") {
	const RenderGraph graph = DefaultGraph();
	const PipelineLayout layout = LayoutOf(graph);

	const auto bandOf = [&layout](std::string_view name) {
		for (const auto &placed : layout.Nodes) {
			if (placed.Name == Name(name)) {
				return placed.Where;
			}
		}
		FAIL("no such node");
		return Band::PerView;
	};

	CHECK(bandOf("shadow") == Band::Shared);
	CHECK(bandOf("weather-residency") == Band::Shared);
	CHECK(bandOf("weather-field") == Band::Shared);
	CHECK(bandOf("weather-summary") == Band::Shared);
	CHECK(bandOf("weather-shadow-map") == Band::Shared);
	CHECK(bandOf("gbuffer") == Band::PerView);
	CHECK(bandOf("weather-integrate") == Band::PerView);
	CHECK(bandOf("weather-history") == Band::PerView);
	CHECK(bandOf("weather-reconstruct") == Band::PerView);
	CHECK(bandOf("interface") == Band::Final);
	CHECK(bandOf("output-image") == Band::Final);
}

TEST_CASE("columns restart within each band", "[graph]") {
	// **A column is a position within a band, not across the frame.** The three
	// bands are drawn as three groups; each has its own first column.
	const RenderGraph graph = DefaultGraph();
	const PipelineLayout layout = LayoutOf(graph);

	const auto columnOf = [&layout](std::string_view name) {
		for (const auto &placed : layout.Nodes) {
			if (placed.Name == Name(name)) {
				return placed.Column;
			}
		}
		FAIL("no such node");
		return 0u;
	};

	std::array<uint32_t, 3> nextColumn{};
	uint32_t maximumColumns = 0;
	for (const auto &placed : layout.Nodes) {
		const size_t bandIndex = placed.Where == Band::Shared ? 0 : placed.Where == Band::PerView ? 1 : 2;
		CHECK(placed.Column == nextColumn[bandIndex]++);
		maximumColumns = std::max(maximumColumns, nextColumn[bandIndex]);
	}
	CHECK(layout.Columns == maximumColumns);
	CHECK(columnOf("world") == 0);
	CHECK(columnOf("camera") == 0);
	CHECK(columnOf("present") == 0);
}

// --- the edges ----------------------------------------------------------------

TEST_CASE("an edge joins a reader to the node that wrote what it reads", "[graph]") {
	const RenderGraph graph = DefaultGraph();
	const PipelineLayout layout = LayoutOf(graph);

	CHECK(Joined(graph, layout, "world", "surface-capture", "world-entities"));
	CHECK(Joined(graph, layout, "shadow", "surface-capture", "shadow"));
	CHECK(Joined(graph, layout, "shadow", "deferred-lighting", "shadow"));
	CHECK(Joined(graph, layout, "surface-capture", "mirror-overlay", "mirror-views"));
	CHECK(Joined(graph, layout, "foliage", "impostors", "albedo"));
	CHECK(Joined(graph, layout, "impostors", "terrain", "albedo"));
	CHECK(Joined(graph, layout, "terrain", "particle-meshes", "albedo"));
	CHECK(Joined(graph, layout, "particle-meshes", "depth-linearise", "depth"));
	CHECK(Joined(graph, layout, "particle-meshes", "decals", "normal"));
	CHECK(Joined(graph, layout, "decals", "deferred-lighting", "normal"));
	CHECK(Joined(graph, layout, "fog", "mirror-overlay", "volume-lit"));
	CHECK(Joined(graph, layout, "mirror-overlay", "transparent", "mirrored"));
	// Particles fade in front of water too, so it is the depth with the water in it.
	CHECK(Joined(graph, layout, "water-surface", "transparent", "linear-depth"));
	CHECK(Joined(graph, layout, "transparent", "highlights", "display"));
	CHECK(Joined(graph, layout, "highlights", "water-underwater", "display"));
	CHECK(Joined(graph, layout, "water-underwater", "transparent-passes", "display"));
	CHECK(Joined(graph, layout, "transparent-passes", "wormholes", "display"));
	CHECK(Joined(graph, layout, "wormholes", "shader-lenses", "wormholed"));
	CHECK(Joined(graph, layout, "shader-lenses", "dof", "lens-b"));
	CHECK(Joined(graph, layout, "dof", "god-rays", "dof"));
	CHECK(Joined(graph, layout, "god-rays", "bloom", "god-rays"));
	CHECK(Joined(graph, layout, "bloom", "tonemap", "bloom"));
	CHECK(Joined(graph, layout, "tonemap", "adornments", "tonemapped"));
	CHECK(Joined(graph, layout, "particle-meshes", "water-surface", "depth"));
	CHECK(Joined(graph, layout, "water-surface", "adornments", "depth"));
	CHECK(Joined(graph, layout, "adornments", "present", "tonemapped"));
	CHECK(Joined(graph, layout, "interface", "overlay", "interface-image"));
	CHECK(Joined(graph, layout, "overlay", "output-image", "composed-image"));
}

TEST_CASE("the edge comes from the last writer, not from every earlier one", "[graph]") {
	// **The whole decision this file exists to make.** `opaque` writes colour
	// and `transparent` writes it again; a fourth pass reading colour sees
	// `transparent`'s version. An editor drawing a line from `opaque` as well
	// would be stating something true about the resource and false about the
	// data.
	RenderGraph graph;
	const ResourceId colour = graph.AddResource({.Name = Name("colour"), .Kind = ResourceKind::Colour});

	graph.AddNode({
		.Name = Name("opaque"),
		.Kind = Name("k"),
		.Reads = {},
		.Writes = {colour},
		.Parameters = {},
	});
	graph.AddNode({
		.Name = Name("transparent"),
		.Kind = Name("k"),
		.Reads = {colour},
		.Writes = {colour},
		.Parameters = {},
	});
	graph.AddNode({
		.Name = Name("readback"),
		.Kind = Name("k"),
		.Reads = {colour},
		.Writes = {colour},
		.Parameters = {},
	});

	const PipelineLayout layout = LayoutOf(graph);

	CHECK(Joined(graph, layout, "transparent", "readback", "colour"));
	CHECK_FALSE(Joined(graph, layout, "opaque", "readback", "colour"));

	// Exactly one line into it, rather than one per earlier writer.
	CHECK(EdgesInto(graph, layout, "readback") == 1);
}

TEST_CASE("a read-modify-write node is joined to the pass in front of it", "[graph]") {
	// `transparent` reads the colour it also writes. Resolving reads before
	// recording writes is what stops it being joined to itself.
	const RenderGraph graph = DefaultGraph();
	const PipelineLayout layout = LayoutOf(graph);

	const bool selfJoined =
		std::any_of(layout.Edges.begin(), layout.Edges.end(), [](const engine::graph::PlacedEdge &edge) {
			return edge.From == edge.To;
		});
	CHECK_FALSE(selfJoined);
}

TEST_CASE("a resource nothing wrote draws no edge", "[graph]") {
	// `Compile` refuses this as `ReadsBeforeWrite`, so a layout only meets it
	// when a caller laid out a compile it did not check. No edge beats an edge
	// from nowhere.
	RenderGraph graph;
	const ResourceId colour = graph.AddResource({.Name = Name("colour"), .Kind = ResourceKind::Colour});
	const ResourceId shadow = graph.AddResource({.Name = Name("shadow"), .Kind = ResourceKind::Depth});
	graph.AddNode({
		.Name = Name("opaque"),
		.Kind = Name("k"),
		.Reads = {shadow},
		.Writes = {colour},
		.Parameters = {},
	});

	CompiledGraph compiled;
	Name offender;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::ReadsBeforeWrite);

	// Laid out anyway, which is what a widget showing a broken graph does.
	compiled.PerView.push_back(engine::graph::NodeId{1});
	const PipelineLayout layout = LayoutPipeline(graph, compiled);

	CHECK(layout.Nodes.size() == 1);
	CHECK(layout.Edges.empty());
}

TEST_CASE("a disabled node is absent from the layout", "[graph]") {
	// The layout is a view of what will run. A widget wanting to grey out a
	// switched-off pass asks the graph, which still holds it.
	RenderGraph graph = DefaultGraph();

	CompiledGraph before;
	Name offender;
	REQUIRE(graph.Compile(before, offender) == GraphStatus::Ok);

	engine::graph::NodeId surfaceCapture;
	const PipelineLayout beforeLayout = LayoutPipeline(graph, before);
	for (const auto &placed : beforeLayout.Nodes) {
		if (placed.Name == Name("surface-capture")) {
			surfaceCapture = placed.Node;
		}
	}
	REQUIRE(surfaceCapture.IsValid());
	REQUIRE(graph.SetEnabled(surfaceCapture, false));

	const PipelineLayout after = LayoutOf(graph);
	CHECK(after.Nodes.size() + 1 == beforeLayout.Nodes.size());
	CHECK_FALSE(Joined(graph, after, "surface-capture", "mirror-overlay", "mirror-views"));
}

TEST_CASE("an empty compile lays out to nothing and every band has a description", "[graph]") {
	{
		const RenderGraph graph;
		const PipelineLayout layout = LayoutOf(graph);

		CHECK(layout.Nodes.empty());
		CHECK(layout.Edges.empty());
		CHECK(layout.Columns == 0);
	}
	{
		for (const Band band : {Band::Shared, Band::PerView, Band::Final}) {
			CHECK(std::string(Describe(band)) != "unknown");
		}
	}
}

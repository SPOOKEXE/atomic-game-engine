#include <engine/ang/Compile.hpp>
#include <engine/graph/PipelineGraph.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.graph.pipelinegraph")
TEST_DEPENDS("engine.ang.graph")

using namespace engine;

TEST_CASE("the default pipeline reads as a legal node graph", "[graph][pipelinegraph]") {
	ang::Registry types;
	ang::Graph graph;
	std::string error;
	graph::PipelineSet set;
	const std::vector<std::string> engines{
		"Default 2D",
		"Default Orthographic",
		"Default PBR",
		"Default Pseudo 3D",
		"Path Traced",
		"Raster Upscaled",
		"Ray Traced Performance",
		"Ray Traced Quality"
	};
	CHECK(graph::PipelineGraphNames(set) == engines);
	for (const std::string &name : engines) {
		ang::Registry kinds;
		ang::Graph frame;
		CHECK(graph::OpenPipelineGraph(set, name, kinds, frame, error));
		CHECK(frame.Nodes().size() > 10);
	}
	const bool opened = graph::OpenPipelineGraph(set, "Default PBR", types, graph, error);
	INFO(error);
	REQUIRE(opened);
	CHECK(graph.Nodes().size() > 10);
	CHECK(graph.Links().size() > 10);
	ang::Plan plan;
	const ang::CompileResult result = ang::Compile(graph, types, {.Runs = ang::Domain::Frame}, plan);
	for (const ang::Diagnostic &diagnostic : result.Diagnostics) {
		UNSCOPED_INFO(diagnostic.Node << "." << diagnostic.Port << ": " << diagnostic.Message);
	}
	CHECK(result.Ok);
	CHECK(!graph::OpenPipelineGraph(set, "missing", types, graph, error));
	CHECK(graph.Nodes().size() > 10);
}

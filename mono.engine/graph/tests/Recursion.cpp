// What a document says about the views inside it: where the settings live, what a
// frame that says nothing means, and what is refused.

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/Recursion.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

TEST_SUITE_ID("engine.graph.recursion")
TEST_DEPENDS("engine.graph.subgraphassets")

namespace {
	using namespace engine;
	using namespace engine::graph;
	using core::Name;

	// The default frame with settings aimed at nodes inside its subgraphs.
	PipelineDocument Default(std::initializer_list<std::array<const char *, 3>> settings) {
		PipelineDocument document = DefaultPbrDocument();
		for (const auto &[node, key, value] : settings)
			document.Record({.Kind = EditKind::Set, .Name = Name(node), .Key = Name(key), .Value = value});
		return document;
	}

	FrameRecursion Read(const PipelineDocument &document, const PipelineSet *library = nullptr) {
		RenderGraph graph;
		PipelineDocumentError error;
		const PipelineDocumentStatus built = Build(document, library, graph, error);
		INFO(error.Reason);
		REQUIRE(built == PipelineDocumentStatus::Ok);
		return RecursionOf(graph);
	}

	const RecursionSettings &Of(const FrameRecursion &recursion, RecursionSource source) {
		return recursion[static_cast<size_t>(source)];
	}
}

TEST_CASE("a frame states how far it looks into itself", "[graph][recursion]") {
	RegisterRenderNodeKinds();

	// Every source belongs to a node kind that declares its settings in range.
	for (size_t index = 0; index < RECURSION_SOURCE_COUNT; index++) {
		const auto source = static_cast<RecursionSource>(index);
		size_t kinds = 0;
		for (const NodeKindSpec &kind : NodeCatalogue::All()) {
			const auto sources = RecursionSourcesOf(kind.Kind);
			if (std::find(sources.begin(), sources.end(), source) == sources.end()) continue;
			kinds++;
			const auto declares = [&](const char *part) {
				const Name setting(RecursionSettingName(source, part));
				return std::any_of(kind.Params.begin(), kind.Params.end(), [&](const ParameterSpec &param) {
					return param.Name == setting;
				});
			};
			INFO(Describe(source));
			CHECK(declares("depth") == (MAX_RECURSION_DEPTH[index] != 0));
			CHECK(declares("budget"));
			CHECK(declares("scale"));
			CHECK(declares("graph") == TakesRecursionGraph(source));
		}
		CHECK(kinds >= 1);
	}

	// Saying nothing means what it meant before.
	CHECK(Read(DefaultPbrDocument()) == FrameRecursion{});

	const FrameRecursion stated = Read(Default(
		{{"surface-capture", "recursion.mirror.depth", "2"},
		 {"surface-capture", "recursion.mirror.scale", "0.5"},
		 {"surface-capture", "recursion.portal.budget", "1.5"},
		 {"wormholes", "recursion.doorway.depth", "3"},
		 {"wormholes", "recursion.doorway.graph", "Inner"},
		 {"gbuffer", "recursion.camera.budget", "0.25"}}
	));
	CHECK(Of(stated, RecursionSource::Mirror) == RecursionSettings{.Depth = 2, .Scale = 0.5f, .Graph = {}});
	CHECK(Of(stated, RecursionSource::Portal) == RecursionSettings{.Pixels = 1'500'000, .Graph = {}});
	CHECK(Of(stated, RecursionSource::Doorway) == RecursionSettings{.Depth = 3, .Graph = Name("Inner")});
	CHECK(Of(stated, RecursionSource::Camera) == RecursionSettings{.Pixels = 250'000, .Graph = {}});

	// The built-in subgraphs hand the same settings to the frame that uses them.
	std::string text = Write(DefaultPbrDocument());
	const auto after = [&](const std::string &line, const std::string &more) {
		REQUIRE(text.find(line) != std::string::npos);
		text.insert(text.find(line) + line.size(), more);
	};
	after(
		"set \"graph\" \"engine.reflections\"\n", "set \"mirror-depth\" \"2\"\nset \"portal-scale\" \"0.5\"\n"
	);
	after("set \"graph\" \"engine.geometry\"\n", "set \"camera-graph\" \"Inner\"\n");
	after("set \"graph\" \"engine.translucency\"\n", "set \"doorway-budget\" \"2\"\n");
	PipelineDocument exposed;
	PipelineDocumentError fault;
	REQUIRE(graph::Read(text, exposed, fault) == PipelineDocumentStatus::Ok);
	const FrameRecursion through = Read(exposed);
	CHECK(Of(through, RecursionSource::Mirror).Depth == 2);
	CHECK(Of(through, RecursionSource::Portal).Scale == 0.5f);
	CHECK(Of(through, RecursionSource::Camera).Graph == Name("Inner"));
	CHECK(Of(through, RecursionSource::Doorway).Pixels == 2'000'000);

	// A node's own numbers are held inside their range, and a node that is off
	// states nothing.
	Node node;
	node.Kind = Name("surface-capture");
	node.Parameters = {
		{Name("recursion.mirror.depth"), "9"},
		{Name("recursion.mirror.scale"), "0"},
		{Name("recursion.mirror.budget"), "-3"}
	};
	CHECK(
		RecursionOf(node, RecursionSource::Mirror) ==
		RecursionSettings{.Depth = 3, .Scale = LEAST_RECURSION_SCALE, .Graph = {}}
	);
	PipelineDocument off = Default({{"surface-capture", "recursion.mirror.depth", "2"}});
	off.Record({.Kind = EditKind::Enable, .Name = Name("surface-capture"), .Enabled = false});
	CHECK(Of(Read(off), RecursionSource::Mirror) == RecursionSettings{});
}

TEST_CASE("a subgraph exposes its recursion and a set keeps the frames it names", "[graph][recursion]") {
	RegisterRenderNodeKinds();
	const auto parse = [](const std::string &body) {
		PipelineDocument document;
		PipelineDocumentError error;
		const PipelineDocumentStatus read = graph::Read("renderpipeline 4\n" + body, document, error);
		INFO(error.Reason);
		REQUIRE(read == PipelineDocumentStatus::Ok);
		return document;
	};
	PipelineSet set;
	REQUIRE(set.Set(Name("my.mirrors"), parse(R"(resource "world" entities R8
input "world"
output "views"
node "surface-capture" view
reads "world" "world-state"
writes "views" "surface"
parameter "bounces" "surface-capture" "recursion.mirror.depth"
)")));
	const std::string frame = R"(node "world" world
writes "all" "entities"
node "mirrors" "composite" view
set "graph" "my.mirrors"
set "bounces" "BOUNCES"
reads "all" "world"
writes "seen" "views"
)";
	const auto with = [&](const char *bounces) {
		std::string text = frame;
		text.replace(text.find("BOUNCES"), 7, bounces);
		return parse(text);
	};
	CHECK(Of(Read(with("1"), &set), RecursionSource::Mirror).Depth == 1);
	CHECK(Of(Read(with("3"), &set), RecursionSource::Mirror).Depth == 3);

	// Deeper than the renderer goes is refused by name rather than cut.
	RenderGraph graph;
	PipelineDocumentError error;
	CHECK(Build(with("4"), &set, graph, error) != PipelineDocumentStatus::Ok);
	CHECK(error.Reason.find("from 0 to 3") != std::string::npos);

	// A frame named for the inner views has to be there, be a frame, and stay.
	const auto admit = [](const PipelineDocument &document, const PipelineSet &within, std::string &reason) {
		PipelineExpansion expansion;
		PipelineDocumentError refused;
		if (ExpandDocument(document, &within, expansion, refused) == PipelineDocumentStatus::Ok) return true;
		reason = refused.Reason;
		return false;
	};
	PipelineSet frames;
	REQUIRE(frames.Set(Name("Main"), DefaultPbrDocument()));
	REQUIRE(frames.Set(Name("Inner"), DefaultForwardTierCDocument()));
	PipelineSet named = frames;
	REQUIRE(named.Set(Name("Main"), Default({{"wormholes", "recursion.doorway.graph", "Inner"}})));
	CHECK(PlanReplacement(frames, named, admit));

	PipelineSet missing = frames;
	REQUIRE(missing.Set(Name("Main"), Default({{"wormholes", "recursion.doorway.graph", "Gone"}})));
	ReplacementPlan plan = PlanReplacement(frames, missing, admit);
	CHECK(plan.Refused == Name("Main"));
	CHECK(plan.Reason.find("\"Gone\", which is no frame of this set") != std::string::npos);

	PipelineSet removed = named;
	removed.Remove(Name("Inner"));
	plan = PlanReplacement(named, removed, admit);
	CHECK(plan.Refused == Name("Main"));
	CHECK(plan.Reason.find("\"Inner\"") != std::string::npos);
	// Unless the set was broken that way already.
	PipelineSet other = removed;
	REQUIRE(other.Set(Name("Spare"), DefaultForwardTierCDocument()));
	PipelineSet without = other;
	without.Remove(Name("Spare"));
	CHECK(PlanReplacement(other, without, admit));
}

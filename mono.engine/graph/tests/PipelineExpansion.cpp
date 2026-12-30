// Composites and the built-in subgraphs: what they expand to, what reaches
// inside them, and what is refused.

#include "HostileSets.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.graph.pipelineexpansion")
TEST_DEPENDS("engine.graph.pipelinedocument")

using namespace engine::graph;
using engine::core::Name;

namespace {
	using Status = PipelineDocumentStatus;

	PipelineDocument Parse(const std::string &body) {
		PipelineDocument document;
		PipelineDocumentError error;
		const Status read = Read("renderpipeline 4\n" + body, document, error);
		INFO(error.Reason);
		REQUIRE(read == Status::Ok);
		return document;
	}

	// Every node in order with its ports, settings and state, then every resource
	// it touches by name: what two frames have to share to be one frame.
	std::string Frame(const PipelineDocument &document, const PipelineSet *library = nullptr) {
		RenderGraph graph;
		PipelineDocumentError error;
		const Status replayed = ReplayDocument(document, library, graph, error);
		INFO(error.Reason);
		REQUIRE(replayed == Status::Ok);

		PipelineDocument nodes;
		std::vector<std::string> resources;
		for (uint32_t index = 1; index <= graph.Count(); ++index) {
			const Node &node = *graph.Find({index});
			nodes.Record(
				{.Kind = EditKind::AddNode, .Name = node.Name, .NodeKind = node.Kind, .Scope = node.Scope}
			);
			const auto ports = [&](EditKind kind, const auto &ids, const std::vector<Name> &names) {
				for (size_t at = 0; at < ids.size(); ++at) {
					const ResourceDesc &desc = *graph.FindResourceDesc(ids[at]);
					nodes.Record({.Kind = kind, .Target = desc.Name, .Key = names[at]});
					PipelineDocument one;
					one.Record({
						.Kind = EditKind::AddResource,
						.Name = desc.Name,
						.Resource = desc.Kind,
						.Format = desc.Format,
						.Width = desc.Width,
						.Height = desc.Height,
						.Divisor = desc.Divisor,
						.External = desc.External,
						.Access = desc.Access,
						.Samples = desc.Samples,
						.Depth = desc.Depth,
						.Layers = desc.Layers,
						.FirstMip = desc.FirstMip,
						.MipCount = desc.MipCount,
						.ColourSpace = desc.ColourSpace,
						.AlphaSpace = desc.AlphaSpace,
						.BufferStride = desc.BufferStride,
						.Lifetime = desc.Lifetime,
						.Owner = desc.Owner,
						.HistoryGeneration = desc.HistoryGeneration,
					});
					resources.push_back(Write(one));
				}
			};
			ports(EditKind::Reads, node.Reads, node.ReadPorts);
			ports(EditKind::Writes, node.Writes, node.WritePorts);
			for (const NodeParameter &setting : node.Parameters)
				nodes.Record({.Kind = EditKind::Set, .Key = setting.Key, .Value = setting.Value});
			if (!node.Enabled) nodes.Record({.Kind = EditKind::Enable, .Name = node.Name, .Enabled = false});
		}
		std::sort(resources.begin(), resources.end());
		resources.erase(std::unique(resources.begin(), resources.end()), resources.end());
		std::string out = Write(nodes);
		for (const std::string &resource : resources)
			out += resource;
		return out;
	}

	PipelineSet GoldenFrames(const char *file) {
		std::ifstream input(engine::testing::SourceRoot() / "mono.engine/graph/tests/golden" / file);
		REQUIRE(input);
		const std::string text{std::istreambuf_iterator<char>(input), {}};
		PipelineSet set;
		PipelineDocumentError error;
		const Status read = Read(text, set, error);
		INFO(error.Reason);
		REQUIRE(read == Status::Ok);
		return set;
	}

	// The frame without the passes for water and bounced light, which no saved document drew in secret.
	PipelineDocument WithoutLater(const PipelineDocument &document) {
		PipelineDocumentError error;
		PipelineExpansion expansion;
		REQUIRE(ExpandDocument(document, nullptr, expansion, error) == Status::Ok);
		PipelineDocument kept;
		bool dropping = false;
		for (const Edit &edit : expansion.Flat.Edits()) {
			if (edit.Kind == EditKind::AddNode)
				dropping =
					edit.NodeKind.Text().starts_with("water-") || edit.NodeKind == Name("bounced-light");
			const bool ofNode = edit.Kind == EditKind::AddNode || edit.Kind == EditKind::Reads ||
								edit.Kind == EditKind::Writes || edit.Kind == EditKind::Set;
			if (!dropping || !ofNode) kept.Record(edit);
		}
		return kept;
	}

	struct Refusal {
		Status Why;
		std::string Offender;
		std::string Reason;
	};

	Refusal Refused(const PipelineDocument &document, const PipelineSet *library = nullptr) {
		RenderGraph graph;
		PipelineDocumentError error;
		const Status built = Build(document, library, graph, error);
		return {built, std::string(error.Offender.Text()), error.Reason};
	}

	std::vector<std::string> NodeNames(const PipelineDocument &flat) {
		std::vector<std::string> names;
		for (const Edit &edit : flat.Edits())
			if (edit.Kind == EditKind::AddNode) names.emplace_back(edit.Name.Text());
		return names;
	}

	// A tint from `in` to `out`, with a private scratch target between two passes
	// and a mask that may be left out.
	constexpr const char *TINT = R"(resource "in" colour RGBA16F
resource "mask" colour RGBA8
input "in"
input "mask" optional
output "out"
resource "scratch" colour RGBA16F divisor=2
node "first" "blur" view
reads "in" "source"
writes "scratch" "colour"
node "second" "raster" view
reads "scratch" "a"
reads "mask" "b"
writes "out" "colour"
)";

	// What an outer document starts with to have something to tint.
	constexpr const char *SOURCE = R"(resource "lit" colour RGBA16F external=yes
)";
}

TEST_CASE("the shipped frames expand to the frames their authors wrote pass by pass", "[graph][composite]") {
	const PipelineSet flat = GoldenFrames("DefaultFrames.pipelines");
	CHECK(Frame(DefaultPbrDocument()) == Frame(*flat.Find(Name("default"))));
	CHECK(Frame(DefaultPbrDataCaptureDocument()) == Frame(*flat.Find(Name("capture"))));

	// A node says which composite it came out of. Two stand in the frame itself: the
	// local shadows, whose atlases several composites read, and the adornments, which
	// are a layer of their own.
	PipelineDocumentError error;
	PipelineExpansion expansion;
	REQUIRE(ExpandDocument(DefaultPbrDocument(), nullptr, expansion, error) == Status::Ok);
	CHECK(expansion.NodeSources.size() + 2 == NodeNames(expansion.Flat).size());
	CHECK_FALSE(expansion.CompositeOf(Name("local-shadows")).IsValid());
	CHECK(expansion.CompositeOf(Name("gbuffer")) == Name("geometry"));
	CHECK(expansion.CompositeOf(Name("bloom")) == Name("post"));
	// Flat text is a document like any other, and the patchable form states every
	// resource before the node that writes it.
	CHECK(Frame(expansion.Flat) == Frame(DefaultPbrDocument()));
	const PipelineDocument patchable = FlatDocument(DefaultPbrDocument());
	CHECK(Frame(patchable) == Frame(DefaultPbrDocument()));
	std::vector<Name> stated;
	for (const Edit &edit : patchable.Edits()) {
		if (edit.Kind == EditKind::AddResource) stated.push_back(edit.Name);
		if (edit.Kind != EditKind::Writes) continue;
		INFO(edit.Target.Text());
		CHECK(std::find(stated.begin(), stated.end(), edit.Target) != stated.end());
	}
}

TEST_CASE(
	"a saved version 3 frame opens with every pass its nodes used to run inside", "[graph][composite]"
) {
	const PipelineSet saved = GoldenFrames("DefaultFramesVersion3.pipelines");
	// Its captures work the sky out and its particles never fade, because the wires to the
	// sky's image and to the depth came later.
	const auto unwired = [](const PipelineDocument &document) {
		std::string frame = Frame(document);
		const auto cut = [&](const char *node, const std::string &wire) {
			const size_t from = frame.find(node), at = frame.find(wire, from);
			REQUIRE(at < frame.find("writes ", from));
			frame.erase(at, wire.size());
		};
		cut("node \"surface-capture\"", "reads \"environment-clouds\" \"environment\"\n");
		cut("node \"transparent\"", "reads \"linear-depth\" \"linear-depth\"\n");
		return frame;
	};
	CHECK(unwired(WithoutLater(DefaultPbrDocument())) == Frame(*saved.Find(Name("default"))));
	CHECK(unwired(WithoutLater(DefaultPbrDataCaptureDocument())) == Frame(*saved.Find(Name("capture"))));
}

TEST_CASE("a pass taken out of an older node is named, wired and switched like it", "[graph][composite]") {
	// Unnamed ports bind in the order the node declares them, a taken name gets a
	// number, and a node that was off stays off whole.
	PipelineDocument document;
	PipelineDocumentError error;
	const Status read = Read(
		R"(renderpipeline 2
resource "linear" colour R16F 0 0 1 no
resource "facing" colour RGB10A2 0 0 1 no
resource "shade" colour R8 0 0 4 yes
resource "shade-trace" colour R8 0 0 1 no
node "ssao-upsample" "clear" view no
writes "linear"
writes "shade-trace"
writes "facing"
node "corners" "ssao" view no
reads "linear"
reads "facing"
writes "shade"
enable "corners" no
)",
		document,
		error
	);
	INFO(error.Reason);
	REQUIRE(read == Status::Ok);
	RenderGraph graph;
	REQUIRE(ReplayDocument(document, nullptr, graph, error) == Status::Ok);
	REQUIRE(graph.Count() == 3);
	const Node &traced = *graph.Find({2});
	const Node &widened = *graph.Find({3});
	CHECK(widened.Name == Name("ssao-upsample-2"));
	CHECK(widened.Kind == Name("ssao-upsample"));
	CHECK_FALSE(widened.Enabled);
	REQUIRE(widened.Reads.size() == 2);
	CHECK(widened.Reads[0] == traced.Writes[0]);
	CHECK(widened.Reads[1] == traced.Reads[0]);
	CHECK(graph.FindResourceDesc(widened.Writes[0])->Name == Name("shade"));
	const ResourceDesc &trace = *graph.FindResourceDesc(traced.Writes[0]);
	CHECK(trace.Name == Name("shade-trace-2"));
	CHECK(trace.Divisor == 4);
	CHECK(trace.External);
}

TEST_CASE("every built-in subgraph previews on its own and states its boundary", "[graph][composite]") {
	REQUIRE(BuiltinSubgraphs().size() > 1);
	CHECK(std::is_sorted(BuiltinSubgraphs().begin(), BuiltinSubgraphs().end(), [](Name left, Name right) {
		return left.Text() < right.Text();
	}));
	for (const Name name : BuiltinSubgraphs()) {
		INFO(name.Text());
		const PipelineDocument *document = BuiltinSubgraph(name);
		REQUIRE(document != nullptr);
		CHECK(IsSubgraph(*document));
		CHECK_FALSE(BoundaryOf(*document).empty());
		CHECK(Refused(*document).Why == Status::Subgraph);
		RenderGraph graph;
		PipelineDocumentError error;
		CHECK(ReplayDocument(*document, nullptr, graph, error) == Status::Ok);
		INFO(error.Reason);
		CompiledGraph compiled;
		Name offender;
		CHECK(graph.Compile(compiled, offender) == GraphStatus::Ok);
	}
	CHECK(BuiltinSubgraph(Name("engine.nothing")) == nullptr);
	CHECK(BoundaryOf(DefaultPbrDocument()).empty());

	const std::vector<BoundaryPort> ports = BoundaryOf(*BuiltinSubgraph(Name("engine.geometry")));
	const auto port = [&](const char *name) {
		const auto found = std::find_if(ports.begin(), ports.end(), [&](const BoundaryPort &candidate) {
			return candidate.Name == Name(name);
		});
		REQUIRE(found != ports.end());
		return *found;
	};
	CHECK(port("shadow").Kind == ResourceKind::Depth);
	CHECK(port("shadow").Direction == PortDirection::Input);
	CHECK_FALSE(port("shadow").Required);
	CHECK(port("ordered-entities").Required);
	CHECK(port("albedo").Direction == PortDirection::Output);
	CHECK(port("albedo").Format == ResourceFormat::RGBA8_SRGB);
}

TEST_CASE("one subgraph used twice keeps its nodes and resources apart", "[graph][composite]") {
	PipelineSet set;
	set.Set(Name("my.tint"), Parse(TINT));
	const PipelineDocument document = Parse(std::string(SOURCE) + R"(resource "keep" colour RGBA8 divisor=4
node "warm" "composite" view
set "graph" "my.tint"
reads "lit" "in"
writes "warmed" "out"
node "cool" "composite" view
set "graph" "my.tint"
reads "warmed" "in"
reads "keep" "mask"
writes "out"
node "second" "raster" view
reads "out" "a"
writes "scratch" "colour"
)");
	PipelineExpansion expansion;
	PipelineDocumentError error;
	REQUIRE(ExpandDocument(document, &set, expansion, error) == Status::Ok);
	// `second` and `scratch` belong to the outer document though it declares them
	// last, so both uses step aside.
	CHECK(
		NodeNames(expansion.Flat) ==
		std::vector<std::string>{"first", "warm/second", "cool/first", "cool/second", "second"}
	);
	CHECK(expansion.CompositeOf(Name("first")) == Name("warm"));
	CHECK(expansion.CompositeOf(Name("cool/first")) == Name("cool"));
	CHECK_FALSE(expansion.CompositeOf(Name("second")).IsValid());

	RenderGraph graph;
	REQUIRE(ReplayDocument(document, &set, graph, error) == Status::Ok);
	const auto wired = [&](uint32_t node, const std::vector<std::string> &reads, const char *write) {
		std::vector<std::string> actual;
		for (const ResourceId id : graph.Find({node})->Reads)
			actual.emplace_back(graph.FindResourceDesc(id)->Name.Text());
		CHECK(actual == reads);
		CHECK(graph.FindResourceDesc(graph.Find({node})->Writes[0])->Name == Name(write));
	};
	wired(1, {"lit"}, "warm/scratch");
	// The mask nobody gave is gone from the node that could have used it.
	wired(2, {"warm/scratch"}, "warmed");
	wired(3, {"warmed"}, "cool/scratch");
	wired(4, {"cool/scratch", "keep"}, "out");
	wired(5, {"out"}, "scratch");
}

TEST_CASE("edits outside a composite reach the nodes inside it by flat name", "[graph][composite]") {
	// Each pair has to be the same frame.
	const std::string frame = Write(DefaultPbrDocument());
	const auto edited = [&](const std::string &lines) {
		PipelineDocument document;
		PipelineDocumentError error;
		REQUIRE(Read(frame + lines, document, error) == Status::Ok);
		return document;
	};
	CHECK(
		Frame(edited("enable \"lighting\" no\n")) == Frame(edited(
														 "enable \"ssao\" no\nenable \"ssao-upsample\" no\n"
														 "enable \"deferred-lighting\" no\n"
														 "enable \"bounced-light\" no\n"
														 "enable \"screen-space-reflections\" no\n"
														 "enable \"lighting-passes\" no\n"
													 ))
	);
	// Off and on again leaves a node that is off on its own still off.
	CHECK(Frame(edited("enable \"geometry\" no\nenable \"geometry\" yes\n")) == Frame(edited("")));

	RenderGraph graph;
	PipelineDocumentError error;
	REQUIRE(
		ReplayDocument(
			edited(
				"set \"intensity\" \"0.5\" \"bloom\"\nset \"intensity\" \"0.75\" \"bloom\"\n"
				"move \"bloom\" 10 20\n"
			),
			nullptr,
			graph,
			error
		) == Status::Ok
	);
	for (uint32_t index = 1; index <= graph.Count(); ++index)
		if (graph.Find({index})->Name == Name("bloom"))
			CHECK(graph.Find({index})->Number(Name("intensity"), 0.0f) == 0.75f);

	// A later plain node may read what a composite made and did not hand out.
	RenderGraph tapped;
	CHECK(
		ReplayDocument(
			edited("node \"tap\" \"capture\" frame\nreads \"god-rays\" \"source\"\n"), nullptr, tapped, error
		) == Status::Ok
	);

	// A disabled composite behaves as a disabled node does: the pass that needs
	// what only it wrote has nothing to read.
	const Refusal dark = Refused(edited("enable \"post\" no\n"));
	CHECK(dark.Why == Status::Invalid);
	CHECK(dark.Offender == Refused(edited("enable \"tonemap\" no\n")).Offender);
	// The reflection map is external, so the pass that reads it goes on without.
	CHECK(Refused(edited("enable \"reflections\" no\n")).Why == Status::Ok);
}

TEST_CASE("a set replaces a built-in subgraph and is found before it", "[graph][composite]") {
	PipelineSet set;
	set.Set(Name("engine.image"), Parse(R"(resource "colour" colour RGBA16F
resource "linear-depth" colour R32F
resource "depth" depth D24S8
input "colour"
input "linear-depth" optional
input "depth" optional
output "result"
resource "result" colour RGBA8_SRGB
node "tonemap" view
reads "colour" "colour"
writes "result" "colour"
)"));
	set.Set(Name("main"), DefaultPbrDocument());
	const std::vector<std::string> names = NodeNames(FlatDocument(DefaultPbrDocument(), &set));
	CHECK(std::count(names.begin(), names.end(), "tonemap") == 1);
	CHECK(std::count(names.begin(), names.end(), "bloom") == 0);
	CHECK(Refused(DefaultPbrDocument(), &set).Why == Status::Ok);
	CHECK(FrameNames(set) == std::vector<Name>{Name("main")});

	// A broken replacement is reported rather than passed over for the built-in.
	set.Set(Name("engine.image"), PipelineDocument{});
	CHECK(Refused(DefaultPbrDocument(), &set).Why == Status::NotSubgraph);
}

TEST_CASE("merging two sets keeps every frame what it was", "[graph][composite]") {
	const std::string use = R"(node "tint" "composite" view
set "graph" "my.tint"
reads "lit" "in"
writes "out"
)";
	PipelineSet ours;
	ours.Set(Name("my.tint"), Parse(TINT));
	ours.Set(Name("main"), Parse(SOURCE + use));
	ours.Set(Name("stock"), DefaultPbrDocument());

	// The same `main` over a different tint, and a replacement for a built-in that
	// only this set's own frames may see.
	PipelineSet theirs;
	theirs.Set(
		Name("my.tint"),
		Parse(
			"resource \"in\" colour RGBA16F\ninput \"in\"\noutput \"out\"\n"
			"node \"only\" \"blur\" view\nreads \"in\" \"source\"\nwrites \"out\" \"colour\"\n"
		)
	);
	theirs.Set(Name("main"), Parse(SOURCE + use));
	PipelineDocument post = *BuiltinSubgraph(Name("engine.post"));
	post.Record({.Kind = EditKind::Enable, .Name = Name("dof"), .Enabled = false});
	theirs.Set(Name("engine.post"), post);
	theirs.Set(Name("bright"), DefaultPbrDocument());

	// Frames named for inner views: on the node itself, and through a parameter of the
	// subgraph that holds it. Both sides have a `feed` of their own.
	const std::string scene = Write(DefaultForwardTierCDocument());
	ours.Set(Name("feed"), DefaultPbrTierBDocument());
	theirs.Set(Name("feed"), DefaultForwardTierCDocument());
	PipelineDocument direct = DefaultPbrDocument();
	direct.Record(
		{.Kind = EditKind::Set,
		 .Name = Name("wormholes"),
		 .Key = Name("recursion.doorway.graph"),
		 .Value = "feed"}
	);
	theirs.Set(Name("direct"), direct);
	std::string stated = Write(DefaultPbrDocument());
	const std::string geometry = "set \"graph\" \"engine.geometry\"\n";
	stated.insert(stated.find(geometry) + geometry.size(), "set \"camera-graph\" \"feed\"\n");
	theirs.Set(Name("exposed"), Parse(stated.substr(stated.find('\n') + 1)));

	const std::string ourMain = Frame(*ours.Find(Name("main")), &ours);
	const std::string theirMain = Frame(*theirs.Find(Name("main")), &theirs);
	const std::string theirBright = Frame(*theirs.Find(Name("bright")), &theirs);
	REQUIRE(ourMain != theirMain);

	const auto names = MergePipelines(ours, theirs, "Guest");
	CHECK(names.at(Name("main").Id()) == Name("Guest/main"));
	CHECK(names.at(Name("bright").Id()) == Name("bright"));
	CHECK(Frame(*ours.Find(Name("main")), &ours) == ourMain);
	CHECK(Frame(*ours.Find(Name("Guest/main")), &ours) == theirMain);
	CHECK(Frame(*ours.Find(Name("bright")), &ours) == theirBright);
	CHECK(Frame(*ours.Find(Name("stock")), &ours) == Frame(DefaultPbrDocument()));
	REQUIRE(names.at(Name("feed").Id()) == Name("Guest/feed"));
	CHECK(Write(*ours.Find(Name("Guest/feed"))) == scene);
	for (const char *frame : {"direct", "exposed"}) {
		INFO(frame);
		CHECK(Frame(*ours.Find(Name(frame)), &ours).find(".graph\" \"Guest/feed\"") != std::string::npos);
	}
}

TEST_CASE("a composite that cannot stand for its subgraph is refused by name", "[graph][composite]") {
	PipelineSet set;
	set.Set(Name("my.tint"), Parse(TINT));
	set.Set(Name("my.frame"), Parse(SOURCE));
	set.Set(Name("my.loop"), Parse(R"(output "x"
node "again" "composite" view
set "graph" "my.loop"
writes "x"
)"));
	for (size_t level = 0; level <= MAXIMUM_SUBGRAPH_DEPTH; ++level)
		set.Set(
			Name("deep." + std::to_string(level)),
			Parse(
				"output \"x\"\nnode \"down\" \"composite\" view\nset \"graph\" \"deep." +
				std::to_string(level + 1) + "\"\nwrites \"x\"\n"
			)
		);
	set.Set(
		Name("deep." + std::to_string(MAXIMUM_SUBGRAPH_DEPTH + 1)),
		Parse("output \"x\"\nnode \"camera\" view\nwrites \"x\"\n")
	);

	struct Case {
		std::string Lines;
		Status Why;
		const char *Offender;
		// A word the reason must hold for somebody to act on it.
		const char *Says;
	};
	const std::string use = "node \"t\" \"composite\" view\nset \"graph\" \"my.tint\"\n";
	for (const Case &refused : {
			 Case{"node \"t\" \"composite\" view\n", Status::UnknownSubgraph, "t", "set"},
			 Case{
				 "node \"t\" \"composite\" view\nset \"graph\" \"gone\"\n",
				 Status::UnknownSubgraph,
				 "gone",
				 "built-in"
			 },
			 Case{
				 "node \"t\" \"composite\" view\nset \"graph\" \"my.frame\"\n",
				 Status::NotSubgraph,
				 "my.frame",
				 "whole frame"
			 },
			 Case{
				 "node \"t\" \"composite\" view\nset \"graph\" \"my.loop\"\nwrites \"x\"\n",
				 Status::RecursiveSubgraph,
				 "my.loop",
				 "itself"
			 },
			 Case{
				 "node \"t\" \"composite\" view\nset \"graph\" \"deep.0\"\nwrites \"x\"\n",
				 Status::TooDeep,
				 "deep.16",
				 "16"
			 },
			 Case{use + "writes \"o\" \"out\"\n", Status::UnboundInput, "in", "reads"},
			 Case{use + "reads \"lit\" \"inn\"\n", Status::UnknownPort, "inn", "\"mask\""},
			 Case{use + "reads \"lit\" \"in\"\nreads \"lit\" \"in\"\n", Status::UnknownPort, "in", "twice"},
			 Case{use + "reads \"dark\" \"in\"\n", Status::UnknownName, "dark", "above"},
			 Case{
				 use + "reads \"lit\" \"in\"\nset \"radius\" \"2\"\n",
				 Status::BadSetting,
				 "radius",
				 "inner node"
			 },
			 Case{
				 "node \"t\" \"composite\" frame\nset \"graph\" \"my.tint\"\nreads \"lit\" \"in\"\n",
				 Status::ScopeMismatch,
				 "first",
				 "per frame"
			 },
			 Case{
				 use + "reads \"lit\" \"in\"\nset \"radius\" \"2\" \"t/first\"\n",
				 Status::UnknownName,
				 "t/first",
				 "above"
			 },
		 }) {
		INFO(refused.Lines);
		const Refusal actual = Refused(Parse(SOURCE + refused.Lines), &set);
		INFO(actual.Reason);
		CHECK(actual.Why == refused.Why);
		CHECK(actual.Offender == refused.Offender);
		CHECK(actual.Reason.find(refused.Says) != std::string::npos);
	}

	// An optional input has to feed only ports that can do without.
	set.Set(
		Name("my.strict"),
		Parse(
			"resource \"in\" colour RGBA16F\ninput \"in\" optional\noutput \"out\"\n"
			"node \"first\" \"blur\" view\nreads \"in\" \"source\"\nwrites \"out\" \"colour\"\n"
		)
	);
	const Refusal strict =
		Refused(Parse("node \"t\" \"composite\" view\nset \"graph\" \"my.strict\"\nwrites \"out\"\n"), &set);
	CHECK(strict.Why == Status::BadInput);
	CHECK(strict.Offender == "in");
}

TEST_CASE("a precision setting lands on the resource and is refused where it cannot", "[graph][precision]") {
	const std::string frame = Write(DefaultPbrDocument());
	const auto replay = [&](const std::string &lines, RenderGraph &graph, PipelineDocumentError &error) {
		PipelineDocument document;
		REQUIRE(Read(frame + lines, document, error) == Status::Ok);
		return ReplayDocument(document, nullptr, graph, error);
	};
	const auto format = [](const RenderGraph &graph, const char *name) {
		for (uint32_t index = 1; index <= graph.ResourceCount(); ++index)
			if (graph.FindResourceDesc({index})->Name == Name(name))
				return graph.FindResourceDesc({index})->Format;
		FAIL("no resource " << name);
		return ResourceFormat::RGBA8;
	};

	struct Lands {
		const char *Lines;
		const char *Resource;
		ResourceFormat Format;
	};
	for (const Lands &lands : {
			 Lands{"set \"precision\" \"float11\" \"deferred-lighting\"\n", "lit", ResourceFormat::RG11B10F},
			 Lands{"set \"precision\" \"float8\" \"deferred-lighting\"\n", "lit", ResourceFormat::RG11B10F},
			 Lands{"set \"precision\" \"auto\" \"deferred-lighting\"\n", "lit", ResourceFormat::RGBA16F},
			 // One port, and the general word for the rest of the node.
			 Lands{"set \"precision.mesh-uv\" \"float32\" \"gbuffer\"\n", "mesh-uv", ResourceFormat::RG32F},
			 Lands{"set \"precision.mesh-uv\" \"float32\" \"gbuffer\"\n", "normal", ResourceFormat::RGB10A2},
			 Lands{
				 "set \"precision\" \"float16\" \"depth-linearise\"\n", "linear-depth", ResourceFormat::R16F
			 },
			 // The width it has already keeps the encoding it was declared with.
			 Lands{"set \"precision\" \"unorm8\" \"tonemap\"\n", "tonemapped", ResourceFormat::RGBA8_SRGB},
			 // A pass that is off asks for nothing.
			 Lands{
				 "set \"precision\" \"float11\" \"ssao\"\nenable \"ssao\" no\n",
				 "occlusion",
				 ResourceFormat::R8
			 },
		 }) {
		INFO(lands.Lines);
		RenderGraph graph;
		PipelineDocumentError error;
		const Status replayed = replay(lands.Lines, graph, error);
		INFO(error.Reason);
		REQUIRE(replayed == Status::Ok);
		CHECK(format(graph, lands.Resource) == lands.Format);
	}

	struct Refuses {
		const char *Lines;
		Status Why;
		const char *Offender;
		const char *Says;
	};
	for (const Refuses &refuses : {
			 Refuses{"set \"precision\" \"half\" \"bloom\"\n", Status::BadSetting, "bloom", "float16"},
			 Refuses{"set \"precision.glow\" \"float16\" \"bloom\"\n", Status::BadSetting, "bloom", "glow"},
			 Refuses{"set \"precision\" \"float16\" \"shadow\"\n", Status::BadSetting, "shadow", "depth"},
			 Refuses{
				 "set \"precision.object-ids\" \"float16\" \"gbuffer\"\n",
				 Status::BadSetting,
				 "gbuffer",
				 "uint32"
			 },
		 }) {
		INFO(refuses.Lines);
		RenderGraph graph;
		PipelineDocumentError error;
		CHECK(replay(refuses.Lines, graph, error) == refuses.Why);
		INFO(error.Reason);
		CHECK(error.Offender == Name(refuses.Offender));
		CHECK(error.Reason.find(refuses.Says) != std::string::npos);
	}

	// Two passes into one target have to agree.
	const auto shared = [](const std::string &first, const std::string &second) {
		return Refused(Parse(
			"resource \"from\" colour RGBA16F external=yes\nresource \"to\" colour RGBA16F\n"
			"node \"a\" \"blur\" view\nreads \"from\" \"source\"\nwrites \"to\" \"colour\"\n" +
			first + "node \"b\" \"blur\" view\nreads \"from\" \"source\"\nwrites \"to\" \"colour\"\n" + second
		));
	};
	CHECK(shared("set \"precision\" \"float32\"\n", "").Why == Status::Ok);
	CHECK(shared("set \"precision\" \"float32\"\n", "set \"precision\" \"float32\"\n").Why == Status::Ok);
	const Refusal conflict = shared("set \"precision\" \"float32\"\n", "set \"precision\" \"float16\"\n");
	CHECK(conflict.Why == Status::PrecisionConflict);
	CHECK(conflict.Offender == "to");
	CHECK(conflict.Reason.find("float32") != std::string::npos);
	CHECK(conflict.Reason.find("float16") != std::string::npos);
}

TEST_CASE(
	"subgraphs that only multiply are refused before they are all placed", "[graph][composite][hostile]"
) {
	PipelineSet hostile = test::MultiplyingSubgraphs(test::Handing::Nothing);
	hostile.Set(Name("main"), test::MultiplyingFrame(test::Handing::Nothing));
	const Refusal refused = Refused(*hostile.Find(Name("main")), &hostile);
	INFO(refused.Reason);
	CHECK(refused.Why == Status::Refused);
	CHECK(refused.Reason.find("composites") != std::string::npos);
}

TEST_CASE("merging a set asks once which parameters name a frame", "[graph][composite][hostile]") {
	PipelineSet hostile = test::MultiplyingSubgraphs(test::Handing::Parameter);
	hostile.Set(Name("main"), test::MultiplyingFrame(test::Handing::Parameter));
	hostile.Set(Name("feed"), DefaultForwardTierCDocument());
	// One that contains itself answers too.
	hostile.Set(Name("my.loop"), Parse(R"(output "x"
node "again" "composite" view
set "graph" "my.loop"
set "p" "feed"
writes "x"
parameter "p" "again" "p"
)"));
	PipelineSet ours;
	ours.Set(Name("feed"), DefaultPbrTierBDocument());
	const auto names = MergePipelines(ours, hostile, "Guest");
	CHECK(names.at(Name("feed").Id()) == Name("Guest/feed"));
	// The parameter reaches no node, so its value is text and not a frame.
	CHECK(Write(*ours.Find(Name("main"))) == Write(test::MultiplyingFrame(test::Handing::Parameter)));
	CHECK(ours.Find(Name("my.loop")) != nullptr);
}

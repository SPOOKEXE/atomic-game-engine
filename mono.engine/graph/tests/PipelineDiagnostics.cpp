// The faults a pipeline can have that the pipeline itself can report.
//
// **Every case here is a fault observed in a shipping frame**, taken from a GPU
// capture somebody spent an afternoon reading. The point of this file is that
// six of them are arithmetic: a graph that knows who writes what and who reads
// it can find them with no GPU, no capture and no timing.
//
// So each case builds the smallest graph that has one fault, asserts it is
// reported, and - the half that matters more - asserts the *correct* version of
// the same graph reports nothing. A check that fires on everything is a check
// people turn off.

#include <engine/graph/PipelineDiagnostics.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

TEST_SUITE_ID("engine.graph.pipelinediagnostics")
TEST_DEPENDS("engine.graph.rendergraph")
TEST_DEPENDS("engine.graph.pipelinecatalogue")

using engine::core::Name;
using engine::graph::Diagnose;
using engine::graph::Diagnostic;
using engine::graph::DiagnosticKind;
using engine::graph::DiagnosticSeverity;
using engine::graph::Node;
using engine::graph::NodeId;
using engine::graph::RenderGraph;
using engine::graph::ResourceFormat;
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

	void Kinds() {
		engine::graph::RegisterRenderNodeKinds();
	}

	// How many of one kind were reported.
	size_t Count(const std::vector<Diagnostic> &found, DiagnosticKind kind) {
		return static_cast<size_t>(std::count_if(found.begin(), found.end(), [kind](const Diagnostic &one) {
			return one.Kind == kind;
		}));
	}

	// Whether a named node was reported for a kind.
	bool Names(const std::vector<Diagnostic> &found, DiagnosticKind kind, const char *node) {
		return std::any_of(found.begin(), found.end(), [kind, node](const Diagnostic &one) {
			return one.Kind == kind && one.Node == Name(node);
		});
	}

	ResourceId Declare(RenderGraph &graph, const char *name, ResourceKind kind, ResourceFormat format) {
		return graph.AddResource({.Name = Name(name), .Kind = kind, .Format = format});
	}

	NodeId
	Add(RenderGraph &graph,
		const char *name,
		const char *kind,
		std::vector<ResourceId> reads,
		std::vector<ResourceId> writes,
		std::vector<engine::graph::NodeParameter> parameters = {}) {
		Node node;
		node.Name = Name(name);
		node.Kind = Name(kind);
		node.Reads = std::move(reads);
		node.Writes = std::move(writes);
		node.Parameters = std::move(parameters);
		return graph.AddNode(std::move(node));
	}
}

// --- the frame we actually ship -------------------------------------------------

// **The first thing this has to do is not cry wolf on our own frame.** A checker
// that reported six faults in the pipeline the engine draws every frame would be
// one nobody read the output of, and every case below would be worthless.
TEST_CASE("the default frame reports no warnings", "[graph][diagnostics]") {
	Kinds();

	const std::vector<Diagnostic> found = Diagnose(DefaultGraph());

	for (const Diagnostic &one : found) {
		INFO(
			engine::graph::Describe(one.Severity)
			<< " " << engine::graph::Describe(one.Kind) << " on '" << one.Node.Text() << "': " << one.Message
		);
		CHECK(one.Severity != DiagnosticSeverity::Warning);
		CHECK(one.Kind != DiagnosticKind::SamplesOwnTarget);
	}
}

TEST_CASE("every built-in frame compiles, survives text and reports no warnings", "[graph][diagnostics]") {
	Kinds();
	REQUIRE(engine::graph::BuiltinFrames().size() == 8);
	for (const Name name : engine::graph::BuiltinFrames()) {
		INFO(name.Text());
		const engine::graph::PipelineDocument *document = engine::graph::BuiltinFrame(name);
		REQUIRE(document != nullptr);
		CHECK_FALSE(engine::graph::IsSubgraph(*document));
		engine::graph::PipelineDocument read;
		engine::graph::PipelineDocumentError error;
		REQUIRE(
			engine::graph::Read(engine::graph::Write(*document), read, error) ==
			engine::graph::PipelineDocumentStatus::Ok
		);
		RenderGraph graph;
		const auto replayed = engine::graph::ReplayDocument(read, nullptr, graph, error);
		INFO(error.Reason);
		REQUIRE(replayed == engine::graph::PipelineDocumentStatus::Ok);
		engine::graph::CompiledGraph compiled;
		Name offender;
		REQUIRE(graph.Compile(compiled, offender) == engine::graph::GraphStatus::Ok);
		// One that draws small ends at the view's size, with one motion pass.
		const bool small = !name.Text().starts_with("Default");
		for (const char *kind : {"upscale", "velocity"})
			CHECK(std::ranges::count_if(compiled.PerView, [&](const engine::graph::NodeId id) {
					  return graph.Find(id)->Kind == Name(kind);
				  }) == (small ? 1 : 0));
		// The flat frame has no pass that reads the whole world.
		if (name != Name("Default 2D"))
			for (const Diagnostic &one : Diagnose(graph)) {
				INFO(engine::graph::Describe(one.Kind) << " on '" << one.Node.Text() << "': " << one.Message);
				CHECK(one.Severity != DiagnosticSeverity::Warning);
			}
	}
}

TEST_CASE("internal lens scratch does not hide unused final output", "[graph][diagnostics]") {
	Kinds();
	RenderGraph graph;
	const auto input = Declare(graph, "input", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const auto depth = Declare(graph, "depth", ResourceKind::Colour, ResourceFormat::R32F);
	const auto output = Declare(graph, "output", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const auto scratch = Declare(graph, "scratch", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const auto nextOutput = Declare(graph, "next", ResourceKind::Colour, ResourceFormat::RGBA16F);
	graph.AddNode(
		Node{
			.Name = Name("lens"),
			.Kind = Name("shader-lenses"),
			.Reads = {input, depth},
			.ReadPorts = {Name("colour"), Name("depth")},
			.Writes = {scratch, output},
			.WritePorts = {Name("scratch"), Name("colour")}
		}
	);
	graph.AddNode(
		Node{
			.Name = Name("next-lens"),
			.Kind = Name("shader-lenses"),
			.Reads = {output, depth},
			.ReadPorts = {Name("colour"), Name("depth")},
			.Writes = {nextOutput, scratch},
			.WritePorts = {Name("colour"), Name("scratch")}
		}
	);
	const auto diagnostics = Diagnose(graph);
	CHECK(Count(diagnostics, DiagnosticKind::DeadResource) == 1);
	CHECK(Names(diagnostics, DiagnosticKind::DeadResource, "next-lens"));
	CHECK(Names(diagnostics, DiagnosticKind::DeadNode, "next-lens"));
	CHECK_FALSE(Names(diagnostics, DiagnosticKind::DeadNode, "lens"));
	CHECK(Count(diagnostics, DiagnosticKind::WastedWrite) == 0);
}

// --- fault 1 and 7: written and never read ---------------------------------------

TEST_CASE("a resource nothing reads is reported, and removing its pass silences it", "[graph][diagnostics]") {
	Kinds();
	RenderGraph graph;

	const ResourceId colour = Declare(graph, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId spare = Declare(graph, "spare", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);

	Add(graph, "opaque", "opaque", {}, {colour});

	// The fault: a pass copies the frame into a buffer nothing ever touches
	// again. Observed verbatim in the captured frame.
	Add(graph, "stash", "blit", {colour}, {spare});
	Add(graph, "present", "present", {colour}, {window});

	const std::vector<Diagnostic> found = Diagnose(graph);

	CHECK(Names(found, DiagnosticKind::DeadResource, "stash"));
	CHECK(Names(found, DiagnosticKind::DeadNode, "stash"));

	// **And the swapchain is not reported**, though nothing reads it either.
	// That is the whole point of the terminal exemption: `present`'s output
	// leaves the graph.
	CHECK_FALSE(Names(found, DiagnosticKind::DeadResource, "present"));

	RenderGraph fixed;
	const ResourceId fixedColour = Declare(fixed, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId fixedWindow = Declare(fixed, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);
	Add(fixed, "opaque", "opaque", {}, {fixedColour});
	Add(fixed, "present", "present", {fixedColour}, {fixedWindow});
	const std::vector<Diagnostic> clean = Diagnose(fixed);
	CHECK(Count(clean, DiagnosticKind::DeadResource) == 0);
	CHECK(Count(clean, DiagnosticKind::DeadNode) == 0);
}

// --- fault 2: a clear whose every pixel is overwritten ----------------------------

TEST_CASE(
	"a write overwritten before any read is reported, and blending over it is not", "[graph][diagnostics]"
) {
	Kinds();
	{
		RenderGraph graph;
		const ResourceId target = Declare(graph, "target", ResourceKind::Colour, ResourceFormat::RGBA16F);
		const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);

		// Exactly the captured frame's opening: a clear, then a copy over the
		// whole thing, and nothing read what the clear wrote.
		Add(graph, "clear", "clear", {}, {target});
		Add(graph, "fill", "opaque", {}, {target});
		Add(graph, "present", "present", {target}, {window});

		const std::vector<Diagnostic> found = Diagnose(graph);
		CHECK(Names(found, DiagnosticKind::WastedWrite, "clear"));
		CHECK_FALSE(Names(found, DiagnosticKind::WastedWrite, "fill"));
	}
	{
		RenderGraph graph;
		const ResourceId colour = Declare(graph, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
		const ResourceId depth = Declare(graph, "depth", ResourceKind::Depth, ResourceFormat::D24S8);
		const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);

		// **The case that makes the check usable.** `transparent` reads `colour`
		// and writes it back, a refinement rather than a replacement; a check
		// that only compared writers would report the whole standard frame.
		Add(graph, "opaque", "opaque", {}, {colour, depth});
		Add(graph, "transparent", "transparent", {colour, depth}, {colour});
		Add(graph, "present", "present", {colour}, {window});

		CHECK(Count(Diagnose(graph), DiagnosticKind::WastedWrite) == 0);
	}
}

// --- reading what nothing wrote ---------------------------------------------------

TEST_CASE("a read of an unwritten resource is reported", "[graph][diagnostics]") {
	Kinds();
	RenderGraph graph;

	const ResourceId colour = Declare(graph, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId ghost = Declare(graph, "ghost", ResourceKind::Texture, ResourceFormat::RGBA8);
	const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);

	// **Not the same as reading before writing**, which `Compile` already
	// refuses. Nothing writes this at all, so the pass samples whatever the
	// allocator last left in that memory - which is a black screen on one
	// machine and last frame's fog on another.
	Add(graph, "opaque", "opaque", {ghost}, {colour});
	Add(graph, "present", "present", {colour}, {window});

	CHECK(Names(Diagnose(graph), DiagnosticKind::UnwrittenRead, "opaque"));
}

// --- fault 8: a subgraph that goes nowhere -----------------------------------------

TEST_CASE("a cluster wired only to itself is reported", "[graph][diagnostics]") {
	Kinds();
	RenderGraph graph;

	const ResourceId colour = Declare(graph, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);
	const ResourceId scratch = Declare(graph, "scratch", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId scratch2 = Declare(graph, "scratch2", ResourceKind::Colour, ResourceFormat::RGBA16F);

	Add(graph, "opaque", "opaque", {}, {colour});
	Add(graph, "present", "present", {colour}, {window});

	// **The fault as observed**: *"draws whose resources have nothing to do with
	// previous or following draws"*. Each of these two looks fine on its own -
	// the first's output is read, the second's input is written - and together
	// they reach nothing.
	Add(graph, "orphan-a", "blit", {colour}, {scratch});
	Add(graph, "orphan-b", "blit", {scratch}, {scratch2});

	const std::vector<Diagnostic> found = Diagnose(graph);

	// `orphan-b` writes something nothing reads, so it is dead outright.
	CHECK(Names(found, DiagnosticKind::DeadNode, "orphan-b"));

	// `orphan-a`'s output *is* read - by `orphan-b` - so only the reachability
	// walk catches it. This is the assertion the whole check exists for.
	CHECK(Names(found, DiagnosticKind::Disconnected, "orphan-a"));

	// And nothing on the real chain is reported.
	CHECK_FALSE(Names(found, DiagnosticKind::Disconnected, "opaque"));
	CHECK_FALSE(Names(found, DiagnosticKind::Disconnected, "present"));
}

// --- fault 6: more bits than anybody takes -------------------------------------------

TEST_CASE("a target wider than its readers is reported", "[graph][diagnostics]") {
	Kinds();
	RenderGraph graph;

	// Deferred lighting writes `RGBA16F` at 64 bits; `smaa-edges` takes
	// `RGB10A2` at 32.
	const ResourceId colour = Declare(graph, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId edges = Declare(graph, "edges", ResourceKind::Colour, ResourceFormat::RG8);
	const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);

	Add(graph, "lighting", "deferred-lighting", {}, {colour});
	Add(graph, "smaa-edges", "smaa-edges", {colour}, {edges});
	Add(graph, "present", "present", {edges}, {window});

	const std::vector<Diagnostic> found = Diagnose(graph);

	CHECK(Names(found, DiagnosticKind::FormatOverspend, "lighting"));

	const auto lossy = std::find_if(found.begin(), found.end(), [](const Diagnostic &one) {
		return one.Kind == DiagnosticKind::LossyWire;
	});
	REQUIRE(lossy != found.end());
	CHECK(lossy->Severity == DiagnosticSeverity::Warning);
}

TEST_CASE("an explicit blit makes format narrowing an authored hint", "[graph][diagnostics]") {
	Kinds();
	RenderGraph graph;

	const ResourceId hdr = Declare(graph, "hdr", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId display = Declare(graph, "display", ResourceKind::Colour, ResourceFormat::RGB10A2);
	const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);

	Add(graph, "lighting", "deferred-lighting", {}, {hdr});
	Add(graph, "convert", "blit", {hdr}, {display}, {{.Key = Name("format"), .Value = "RGB10A2"}});
	Add(graph, "present", "present", {display}, {window});

	const std::vector<Diagnostic> found = Diagnose(graph);
	const auto lossy = std::find_if(found.begin(), found.end(), [](const Diagnostic &one) {
		return one.Kind == DiagnosticKind::LossyWire;
	});
	REQUIRE(lossy != found.end());
	CHECK(lossy->Node == Name("convert"));
	CHECK(lossy->Severity == DiagnosticSeverity::Hint);
	CHECK_FALSE(Names(found, DiagnosticKind::FormatOverspend, "lighting"));
}

// --- fault 3, as far as a declaration reaches -------------------------------------

TEST_CASE("an alpha channel no reader takes is reported", "[graph][diagnostics]") {
	Kinds();
	RenderGraph graph;

	const ResourceId colour = Declare(graph, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId pyramid = Declare(graph, "pyramid", ResourceKind::Storage, ResourceFormat::R32F);
	const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);

	// **The question is what a reader *declares*, not what it happens to
	// sample.** `hzb` takes a single-channel `R32F`, so nothing in this graph is
	// arranged to look at deferred lighting's alpha. A first version of this case used
	// `bloom`, whose input slot declares `RGBA16F` - four channels - and the
	// check correctly said nothing: bloom asks for the alpha even though its
	// output has none.
	Add(graph, "lighting", "deferred-lighting", {}, {colour});
	Add(graph, "hzb", "hzb", {colour}, {pyramid});
	Add(graph, "present", "present", {pyramid}, {window});

	const std::vector<Diagnostic> found = Diagnose(graph);
	CHECK(Names(found, DiagnosticKind::UnusedAlpha, "lighting"));

	// **It cannot know the channel is blank** - that needs a readback, which is
	// the last stage of the plan. It can say nothing is arranged to use it, and
	// that is why this is a hint.
	const auto alpha = std::find_if(found.begin(), found.end(), [](const Diagnostic &one) {
		return one.Kind == DiagnosticKind::UnusedAlpha;
	});
	REQUIRE(alpha != found.end());
	CHECK(alpha->Severity == DiagnosticSeverity::Hint);
}

// --- fault 11: the list and the frame disagree -------------------------------------

TEST_CASE("a pass declared before what feeds it is reported by name", "[graph][diagnostics]") {
	Kinds();
	RenderGraph graph;

	const ResourceId shadow = Declare(graph, "shadow", ResourceKind::Depth, ResourceFormat::D32F);
	const ResourceId colour = Declare(graph, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);

	Add(graph, "opaque", "opaque", {shadow}, {colour});
	Add(graph, "shadow", "shadow", {}, {shadow});
	Add(graph, "present", "present", {colour}, {window});

	const std::vector<Diagnostic> found = Diagnose(graph);
	REQUIRE(Names(found, DiagnosticKind::OutOfOrder, "opaque"));

	// `Compile` refuses this rather than sorting it silently.
	engine::graph::CompiledGraph compiled;
	Name offender;
	CHECK(graph.Compile(compiled, offender) == engine::graph::GraphStatus::ReadsBeforeWrite);

	// So the value here is saying **which pass to move**: the compiler answers
	// with a resource name and stops, which says nothing about where.
	const auto ordered = std::find_if(found.begin(), found.end(), [](const Diagnostic &one) {
		return one.Kind == DiagnosticKind::OutOfOrder;
	});
	REQUIRE(ordered != found.end());
	CHECK(ordered->Node == Name("opaque"));
	CHECK(ordered->Message.find("shadow") != std::string::npos);

	// The right way round is silent.
	{
		RenderGraph fixed;
		const ResourceId fixedShadow = Declare(fixed, "shadow", ResourceKind::Depth, ResourceFormat::D32F);
		const ResourceId fixedColour =
			Declare(fixed, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
		const ResourceId fixedWindow =
			Declare(fixed, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);
		Add(fixed, "shadow", "shadow", {}, {fixedShadow});
		Add(fixed, "opaque", "opaque", {fixedShadow}, {fixedColour});
		Add(fixed, "present", "present", {fixedColour}, {fixedWindow});
		CHECK(Count(Diagnose(fixed), DiagnosticKind::OutOfOrder) == 0);
	}

	// A pass in both the reader and writer list of one resource is in order
	// with itself, or the standard frame's `transparent` would be reported.
	{
		RenderGraph refining;
		const ResourceId refined = Declare(refining, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
		const ResourceId depth = Declare(refining, "depth", ResourceKind::Depth, ResourceFormat::D24S8);
		const ResourceId out = Declare(refining, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);
		Add(refining, "opaque", "opaque", {}, {refined, depth});
		Add(refining, "transparent", "transparent", {refined, depth}, {refined});
		Add(refining, "present", "present", {refined}, {out});
		CHECK(Count(Diagnose(refining), DiagnosticKind::OutOfOrder) == 0);
	}
}

// --- the rules about the report itself ----------------------------------------------

TEST_CASE("a disabled pass is not a faulty pass", "[graph][diagnostics]") {
	Kinds();
	RenderGraph graph;

	const ResourceId colour = Declare(graph, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId spare = Declare(graph, "spare", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);

	Add(graph, "opaque", "opaque", {}, {colour});
	const NodeId stash = Add(graph, "stash", "blit", {colour}, {spare});
	Add(graph, "present", "present", {colour}, {window});

	REQUIRE(Names(Diagnose(graph), DiagnosticKind::DeadNode, "stash"));

	// **Switching a pass off is not the same as it being broken.** A report that
	// listed every disabled node would bury the findings that matter, and a pass
	// somebody turned off is a decision rather than a fault.
	graph.SetEnabled(stash, false);
	CHECK_FALSE(Names(Diagnose(graph), DiagnosticKind::DeadNode, "stash"));
}

TEST_CASE("warnings come before hints and the order is stable", "[graph][diagnostics]") {
	Kinds();
	RenderGraph graph;

	const ResourceId colour = Declare(graph, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId bloom = Declare(graph, "bloom", ResourceKind::Colour, ResourceFormat::RG11B10F);
	const ResourceId spare = Declare(graph, "spare", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId window = Declare(graph, "window", ResourceKind::Colour, ResourceFormat::RGB10A2);

	Add(graph, "opaque", "opaque", {}, {colour});
	Add(graph, "bloom", "bloom", {colour}, {bloom});
	Add(graph, "stash", "blit", {colour}, {spare});
	Add(graph, "present", "present", {bloom}, {window});

	const std::vector<Diagnostic> found = Diagnose(graph);
	REQUIRE(found.size() > 1);

	// **A panel redraws this every frame.** A list that reordered itself between
	// two frames would be unreadable, which is the same argument
	// `NodeCatalogue::All` makes about the add menu.
	bool seenHint = false;
	for (const Diagnostic &one : found) {
		if (one.Severity == DiagnosticSeverity::Hint) {
			seenHint = true;
		} else {
			CHECK_FALSE(seenHint);
		}
	}

	const std::vector<Diagnostic> again = Diagnose(graph);
	REQUIRE(again.size() == found.size());
	for (size_t at = 0; at < found.size(); at++) {
		CHECK(again[at].Kind == found[at].Kind);
		CHECK(again[at].Node == found[at].Node);
	}
}

TEST_CASE("every diagnostic names a node and says something", "[graph][diagnostics]") {
	Kinds();
	CHECK(Diagnose(RenderGraph{}).empty());

	RenderGraph graph;
	const ResourceId colour = Declare(graph, "colour", ResourceKind::Colour, ResourceFormat::RGBA16F);
	const ResourceId ghost = Declare(graph, "ghost", ResourceKind::Texture, ResourceFormat::RGBA8);
	const ResourceId spare = Declare(graph, "spare", ResourceKind::Colour, ResourceFormat::RGBA16F);

	Add(graph, "opaque", "opaque", {ghost}, {colour});
	Add(graph, "stash", "blit", {colour}, {spare});

	const std::vector<Diagnostic> found = Diagnose(graph);
	REQUIRE_FALSE(found.empty());

	for (const Diagnostic &one : found) {
		INFO(engine::graph::Describe(one.Kind));

		// **A diagnostic a panel cannot place is one nobody acts on.**
		CHECK(one.Node.IsValid());
		CHECK_FALSE(one.Message.empty());
		CHECK(std::string(engine::graph::Describe(one.Kind)) != "?");
	}
}

TEST_CASE(
	"a pass that samples its own target is reported, and blending onto it is not", "[graph][diagnostics]"
) {
	// **The hazard SDL documents.** Every target this engine writes is cycled,
	// and cycling leaves it undefined until written again, so a fullscreen pass
	// sampling what it draws into reads undefined memory that looks plausible
	// most of the time.
	Kinds();
	{
		RenderGraph graph;
		const ResourceId scene = graph.AddResource({.Name = Name("colour"), .Kind = ResourceKind::Colour});
		Add(graph, "opaque", "opaque", {}, {scene});
		// `raster`'s first input slot is a texture, so this one samples.
		Add(graph, "blur", "raster", {scene}, {scene});

		bool reported = false;
		for (const Diagnostic &one : Diagnose(graph)) {
			if (one.Kind == DiagnosticKind::SamplesOwnTarget && one.Node == Name("blur")) {
				reported = true;
				CHECK(one.Resource == Name("colour"));
				CHECK(one.Severity == DiagnosticSeverity::Warning);
			}
		}
		CHECK(reported);
	}
	{
		// `transparent` blends onto the attachment inside one render pass, which
		// the hardware does natively: no sampling, no hazard.
		RenderGraph graph;
		const ResourceId scene = graph.AddResource({.Name = Name("colour"), .Kind = ResourceKind::Colour});
		const ResourceId depth = graph.AddResource({.Name = Name("depth"), .Kind = ResourceKind::Depth});
		Add(graph, "opaque", "opaque", {}, {scene, depth});
		Add(graph, "transparent", "transparent", {scene, depth}, {scene});
		for (const Diagnostic &one : Diagnose(graph)) {
			INFO("reported " << Describe(one.Kind) << " on " << std::string(one.Node.Text()));
			CHECK(one.Kind != DiagnosticKind::SamplesOwnTarget);
		}
	}
}

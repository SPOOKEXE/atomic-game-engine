// A render graph as edits: recorded, replayed, written, read back.
//
// **The headline case is that the engine's default frame survives the round
// trip.** The document layer is checked against the graph the renderer installs,
// not only against fixtures.

#include <engine/graph/PipelineDocument.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.graph.rendergraph")

using engine::core::Name;
using engine::graph::CompiledGraph;
using engine::graph::DefaultPbrDocument;
using engine::graph::Edit;
using engine::graph::EditKind;
using engine::graph::FlatDocument;
using engine::graph::GraphStatus;
using engine::graph::NodeId;
using engine::graph::NodeScope;
using engine::graph::PipelineDocument;
using engine::graph::PipelineDocumentStatus;
using engine::graph::PipelineSet;
using engine::graph::Read;
using engine::graph::RenderGraph;
using engine::graph::ResourceKind;
using engine::graph::Write;

namespace {
	bool ContainsKind(const RenderGraph &graph, const std::vector<NodeId> &nodes, Name kind) {
		return std::any_of(nodes.begin(), nodes.end(), [&](NodeId id) {
			const auto *node = graph.Find(id);
			return node != nullptr && node->Kind == kind;
		});
	}

	bool HasKindsInOrder(
		const RenderGraph &graph, const std::vector<NodeId> &nodes, const std::vector<Name> &kinds
	) {
		size_t next = 0;
		for (const NodeId id : nodes) {
			const auto *node = graph.Find(id);
			if (node != nullptr && next < kinds.size() && node->Kind == kinds[next]) next++;
		}
		return next == kinds.size();
	}

	Edit Resource(std::string_view name, ResourceKind kind = ResourceKind::Colour) {
		Edit edit;
		edit.Kind = EditKind::AddResource;
		edit.Name = Name(name);
		edit.Resource = kind;
		return edit;
	}

	Edit NodeEdit(std::string_view name, bool perView = true) {
		Edit edit;
		edit.Kind = EditKind::AddNode;
		edit.Name = Name(name);
		edit.NodeKind = Name(name);
		edit.Scope = perView ? NodeScope::View : NodeScope::Frame;
		return edit;
	}

	Edit NodeKindEdit(std::string_view name, std::string_view kind) {
		Edit edit = NodeEdit(name);
		edit.NodeKind = Name(kind);
		return edit;
	}

	Edit Touch(EditKind kind, std::string_view target) {
		Edit edit;
		edit.Kind = kind;
		edit.Target = Name(target);
		return edit;
	}

	Edit Enable(std::string_view name, bool enabled) {
		Edit edit;
		edit.Kind = EditKind::Enable;
		edit.Name = Name(name);
		edit.Enabled = enabled;
		return edit;
	}

	Edit Parameter(std::string_view key, std::string value) {
		Edit edit;
		edit.Kind = EditKind::Set;
		edit.Key = Name(key);
		edit.Value = std::move(value);
		return edit;
	}
}

// --- the default frame --------------------------------------------------------

TEST_CASE("the default document builds the engine frame and survives text", "[graph]") {
	RenderGraph graph;
	Name offender;
	REQUIRE(Build(DefaultPbrDocument(), graph, offender) == PipelineDocumentStatus::Ok);

	CompiledGraph compiled;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);

	CHECK(graph.Find(compiled.Shared.front())->Name == Name("world"));
	CHECK(HasKindsInOrder(
		graph,
		compiled.Shared,
		{Name("world"),
		 Name("mesh-residency"),
		 Name("shadow"),
		 Name("skybox-compute"),
		 Name("clouds-compute")}
	));
	CHECK(HasKindsInOrder(
		graph,
		compiled.PerView,
		{Name("camera"),
		 Name("last-frame"),
		 Name("entities"),
		 Name("cull-frustum"),
		 Name("order-draw"),
		 Name("delta-upload"),
		 Name("select-lod"),
		 Name("surface-capture"),
		 Name("gbuffer"),
		 Name("depth-linearise"),
		 Name("decals"),
		 Name("ssao"),
		 Name("deferred-lighting"),
		 Name("sky"),
		 Name("fog"),
		 Name("mirror-overlay"),
		 Name("transparent"),
		 Name("shader-lenses"),
		 Name("bloom"),
		 Name("tonemap"),
		 Name("adornments")}
	));
	CHECK(HasKindsInOrder(
		graph, compiled.Final, {Name("present"), Name("interface"), Name("overlay"), Name("output-image")}
	));
	CHECK(ContainsKind(graph, compiled.Shared, Name("weather-residency")));
	CHECK(ContainsKind(graph, compiled.Shared, Name("weather-field")));
	CHECK(ContainsKind(graph, compiled.Shared, Name("weather-summary")));
	CHECK(ContainsKind(graph, compiled.Shared, Name("weather-shadow-map")));
	CHECK(ContainsKind(graph, compiled.PerView, Name("weather-integrate")));
	CHECK(ContainsKind(graph, compiled.PerView, Name("weather-history")));
	CHECK(ContainsKind(graph, compiled.PerView, Name("weather-reconstruct")));
	for (const NodeId id : compiled.Shared)
		CHECK(graph.Find(id)->Scope != NodeScope::View);
	for (const NodeId id : compiled.PerView)
		CHECK(graph.Find(id)->Scope == NodeScope::View);
	for (const NodeId id : compiled.Final)
		CHECK(graph.Find(id)->Scope == NodeScope::Frame);
	CHECK(graph.Find(compiled.PerView.front())->Name == Name("camera"));
	CHECK(graph.Find(compiled.PerView.back())->Name == Name("adornments"));
	CHECK(graph.Find(compiled.Final.back())->Name == Name("output-image"));

	bool emissive = false;
	bool occlusion = false;
	bool composedImage = false;
	bool skyHistory = false;
	bool cloudsHistory = false;
	for (uint32_t value = 1; value <= graph.ResourceCount(); value++) {
		const auto *resource = graph.FindResourceDesc(engine::graph::ResourceId{value});
		REQUIRE(resource != nullptr);
		emissive = emissive || (resource->Name == Name("emissive") &&
								resource->Format == engine::graph::ResourceFormat::RGBA16F);
		occlusion =
			occlusion || (resource->Name == Name("occlusion") &&
						  resource->Format == engine::graph::ResourceFormat::R8 && resource->Divisor == 2);
		composedImage = composedImage || (resource->Name == Name("composed-image") && !resource->External);
		skyHistory = skyHistory || (resource->Name == Name("environment-sky") &&
									resource->Lifetime == engine::graph::ResourceLifetime::History &&
									resource->Width == 1024 && resource->Height == 512);
		cloudsHistory = cloudsHistory || (resource->Name == Name("environment-clouds") &&
										  resource->Lifetime == engine::graph::ResourceLifetime::History &&
										  resource->Width == 1024 && resource->Height == 512);
	}
	CHECK(emissive);
	CHECK(occlusion);
	CHECK(composedImage);
	CHECK(skyHistory);
	CHECK(cloudsHistory);

	const PipelineDocument document = DefaultPbrDocument();
	PipelineDocument reloaded;
	REQUIRE(Read(Write(document), reloaded, offender) == PipelineDocumentStatus::Ok);
	REQUIRE(reloaded.Count() == document.Count());
	CHECK(Write(reloaded) == Write(document));
	RenderGraph roundTripped;
	CHECK(Build(reloaded, roundTripped, offender) == PipelineDocumentStatus::Ok);
}

TEST_CASE(
	"the data capture document exposes each capture source at its own format", "[graph][data-capture]"
) {
	using engine::graph::ResourceFormat;
	RenderGraph graph;
	Name offender;
	REQUIRE(
		Build(engine::graph::DefaultPbrDataCaptureDocument(), graph, offender) == PipelineDocumentStatus::Ok
	);
	const auto named = [&](const char *name) -> const engine::graph::Node * {
		for (uint32_t index = 1; index <= graph.Count(); ++index) {
			const auto *node = graph.Find(NodeId{index});
			if (node && node->Name == Name(name)) return node;
		}
		return nullptr;
	};
	// A capture node of kind `capture` reading one `source`, checked against the
	// resource it should read.
	const auto source = [&](const char *capture, const char *resource, ResourceFormat format) {
		INFO(capture);
		const engine::graph::Node *node = named(capture);
		REQUIRE(node != nullptr);
		CHECK(node->Kind == Name("capture"));
		CHECK(node->Scope == NodeScope::Frame);
		REQUIRE(!node->Reads.empty());
		CHECK(node->ReadPorts.front() == Name("source"));
		const auto *read = graph.FindResourceDesc(node->Reads.front());
		REQUIRE(read != nullptr);
		CHECK(read->Name == Name(resource));
		CHECK(read->Format == format);
		return read;
	};

	// SSAO stays an independent half-resolution R8 source.
	CHECK(source("data-capture-ambient-occlusion", "occlusion", ResourceFormat::R8)->Divisor == 2);
	CHECK(named("data-capture-ambient-occlusion")->Reads.size() == 1);
	// The HDR capture reads the completed transparent scene.
	source("data-capture", "display", ResourceFormat::RGBA16F);
	source("data-capture-mesh-uv", "mesh-uv", ResourceFormat::RG16F);
	source("data-capture-first-surface-validity", "first-surface-validity", ResourceFormat::R8);

	// Directional response is written beside the colour by deferred lighting.
	const engine::graph::Node *lighting = named("deferred-lighting");
	REQUIRE(lighting != nullptr);
	CHECK(
		lighting->WritePorts == std::vector<Name>{
									Name("colour"),
									Name("lighting-baseline"),
									Name("directional-response"),
									Name("local-light-response-0"),
									Name("local-light-shadow-visibility-0"),
									Name("local-light-response-1"),
									Name("local-light-shadow-visibility-1"),
									Name("local-light-response-2"),
									Name("local-light-shadow-visibility-2"),
									Name("local-light-response-3"),
									Name("local-light-shadow-visibility-3")
								}
	);
	source("data-capture-directional-response", "directional-response", ResourceFormat::RGBA32F);

	// Camera reprojection is its own node, apart from optical flow.
	const engine::graph::Node *motion = named("camera-motion");
	REQUIRE(motion != nullptr);
	CHECK(motion->Kind == Name("camera-motion"));
	CHECK(motion->ReadPorts == std::vector<Name>{Name("depth")});
	CHECK(motion->WritePorts == std::vector<Name>{Name("velocity")});
	source("data-capture-motion-vectors", "camera-motion-vectors", ResourceFormat::RG16F);

	// Channels pack on the GPU into one RGBA32F target.
	const engine::graph::Node *pack = named("data-capture-pack-channels");
	REQUIRE(pack != nullptr);
	CHECK(pack->Kind == Name("pack-channels"));
	CHECK(pack->ReadPorts == std::vector<Name>{Name("r"), Name("g"), Name("b"), Name("a")});
	CHECK(pack->WritePorts == std::vector<Name>{Name("packed")});
	CHECK(pack->Integer(Name("r-component"), 9) == 0);
	CHECK(pack->Integer(Name("g-component"), 9) == 0);
	CHECK(pack->Integer(Name("b-component"), 9) == 0);
	CHECK(pack->Integer(Name("a-component"), 9) == 2);
	const auto *packed = graph.FindResourceDesc(pack->Writes.front());
	REQUIRE(packed != nullptr);
	CHECK(packed->Name == Name("packed-gpu"));
	CHECK(packed->Format == ResourceFormat::RGBA32F);
	REQUIRE(named("data-capture-packed-gpu") != nullptr);
	CHECK(named("data-capture-packed-gpu")->Reads == std::vector{pack->Writes.front()});

	// One aligned second surface is peeled, read with its depth.
	const engine::graph::Node *peel = named("depth-peel");
	REQUIRE(peel != nullptr);
	CHECK(peel->Kind == Name("depth-peel"));
	CHECK(peel->ReadPorts == std::vector<Name>{Name("first-depth"), Name("entities"), Name("instances")});
	CHECK(peel->WritePorts == std::vector<Name>{Name("z"), Name("depth"), Name("validity")});
	source("data-capture-second-surface", "second-surface-validity", ResourceFormat::R8);
	const engine::graph::Node *second = named("data-capture-second-surface");
	CHECK(second->ReadPorts == std::vector<Name>{Name("source"), Name("depth")});
	const auto *depth = graph.FindResourceDesc(second->Reads[1]);
	REQUIRE(depth != nullptr);
	CHECK(depth->Name == Name("second-surface-depth"));
	CHECK(depth->Format == ResourceFormat::R32F);
}

TEST_CASE("older documents and sets upgrade resources to the current contract", "[graph][document]") {
	PipelineDocument document;
	Name offender;
	REQUIRE(
		Read("renderpipeline 1\nresource \"colour\" colour RGBA8 0 0 1\n", document, offender) ==
		PipelineDocumentStatus::Ok
	);
	REQUIRE(document.Count() == 1);
	CHECK_FALSE(document.Edits()[0].External);
	CHECK(Write(document) == "renderpipeline 4\nresource \"colour\" colour RGBA8\n");
	REQUIRE(
		Read("renderpipeline 2\nresource \"history\" texture RGBA16F 0 0 1 yes\n", document, offender) ==
		PipelineDocumentStatus::Ok
	);
	CHECK(document.Edits()[0].Lifetime == engine::graph::ResourceLifetime::External);

	// Older node lines end in a flag that never affected a schedule.
	REQUIRE(
		Read("renderpipeline 3\nnode \"shadow\" \"shadow\" world yes\n", document, offender) ==
		PipelineDocumentStatus::Ok
	);
	CHECK(Write(document) == "renderpipeline 4\nnode \"shadow\" world\n");

	PipelineSet set;
	REQUIRE(
		Read(
			"renderpipelines 1\npipeline \"main\"\nresource \"colour\" colour RGBA8 0 0 1\n", set, offender
		) == PipelineDocumentStatus::Ok
	);
	const PipelineDocument *main = set.Find(Name("main"));
	REQUIRE(main != nullptr);
	REQUIRE(main->Count() == 1);
	CHECK_FALSE(main->Edits()[0].External);
	CHECK(Write(set) == "renderpipelines 4\npipeline \"main\"\nresource \"colour\" colour RGBA8\n");
}

TEST_CASE("a saved mirror-capture node loads as a surface-capture node", "[graph][document]") {
	// The port row and settings `mirror-capture` was saved with, once with named
	// reads and once with the positional reads of the oldest files.
	const auto body = [](bool named) {
		const auto port = [named](const char *name) {
			return named ? " \"" + std::string(name) + "\"" : std::string();
		};
		return "resource \"last\" colour RGBA8 0 0 1 yes\n"
			   "resource \"world\" entities R8 0 0 1 yes\n"
			   "resource \"shadow\" depth D32F 0 0 1 yes\n"
			   "resource \"mirrors\" colour RGBA8 0 0 1 yes\n"
			   "node \"mirrors\" \"mirror-capture\" view no\n"
			   "set \"feedback\" \"flat\"\n"
			   "reads \"last\"" +
			   port("last-frame") + "\nreads \"world\"" + port("world-state") + "\nreads \"shadow\"" +
			   port("shadow") + "\nset \"max-recursion\" \"2\"\nwrites \"mirrors\"" + port("surface") +
			   "\nnode \"other\" \"tonemap\" view no\nset \"feedback\" \"kept\"\nreads \"last\"\n";
	};
	const auto check = [](const PipelineDocument &document, bool named) {
		RenderGraph graph;
		Name offender;
		REQUIRE(ReplayDocument(document, graph, offender) == PipelineDocumentStatus::Ok);
		const auto *mirrors = graph.Find(engine::graph::NodeId{1});
		REQUIRE(mirrors != nullptr);
		CHECK(mirrors->Kind == Name("surface-capture"));
		CHECK(mirrors->Parameters.empty());
		REQUIRE(mirrors->Reads.size() == 2);
		CHECK(graph.FindResourceDesc(mirrors->Reads[0])->Name == Name("world"));
		CHECK(graph.FindResourceDesc(mirrors->Reads[1])->Name == Name("shadow"));
		if (named) CHECK(mirrors->ReadPorts == std::vector<Name>{Name("world-state"), Name("shadow")});
		CHECK(mirrors->Writes.size() == 1);
		// Only that node is rewritten.
		const auto *other = graph.Find(engine::graph::NodeId{2});
		REQUIRE(other != nullptr);
		CHECK(other->Parameters.size() == 1);
		CHECK(other->Reads.size() == 1);
	};
	for (const bool named : {true, false}) {
		Name offender;
		PipelineDocument document;
		REQUIRE(Read("renderpipeline 2\n" + body(named), document, offender) == PipelineDocumentStatus::Ok);
		check(document, named);
		PipelineSet set;
		REQUIRE(
			Read("renderpipelines 2\npipeline \"Saved\"\n" + body(named), set, offender) ==
			PipelineDocumentStatus::Ok
		);
		REQUIRE(set.Find(Name("Saved")) != nullptr);
		check(*set.Find(Name("Saved")), named);
	}
}

TEST_CASE("resource and canvas contracts survive text and runtime build", "[graph][document]") {
	PipelineDocument document;
	Edit resource = Resource("history");
	resource.Resource = ResourceKind::Texture;
	resource.Format = engine::graph::ResourceFormat::RGBA16F;
	resource.Access = engine::graph::ResourceAccess::ReadWrite;
	resource.Samples = 4;
	resource.Depth = 8;
	resource.Layers = 3;
	resource.FirstMip = 2;
	resource.MipCount = 5;
	resource.ColourSpace = engine::graph::ResourceColourSpace::Linear;
	resource.AlphaSpace = engine::graph::ResourceAlphaSpace::Premultiplied;
	resource.BufferStride = 32;
	resource.Lifetime = engine::graph::ResourceLifetime::History;
	resource.Owner = Name("world.main");
	resource.HistoryGeneration = 7;
	document.Record(resource);
	document.Record({.Kind = EditKind::Group, .Name = Name("lighting"), .Target = Name("post")});
	document.Record({.Kind = EditKind::Comment, .Name = Name("lighting"), .Value = "keep linear"});
	document.Record({.Kind = EditKind::Mute, .Name = Name("lighting"), .Enabled = true});
	document.Record({.Kind = EditKind::Preview, .Target = Name("history")});

	PipelineDocument reloaded;
	Name offender;
	const std::string text = Write(document);
	REQUIRE(Read(text, reloaded, offender) == PipelineDocumentStatus::Ok);
	CHECK(Write(reloaded) == text);
	REQUIRE(reloaded.Count() == 5);
	CHECK(reloaded.Edits()[1].Target == Name("post"));
	CHECK(reloaded.Edits()[2].Value == "keep linear");
	CHECK(reloaded.Edits()[3].Enabled);
	CHECK(reloaded.Edits()[4].Target == Name("history"));

	RenderGraph graph;
	REQUIRE(Build(reloaded, graph, offender) == PipelineDocumentStatus::Ok);
	const auto *built = graph.FindResourceDesc(engine::graph::ResourceId{1});
	REQUIRE(built != nullptr);
	CHECK(built->Access == engine::graph::ResourceAccess::ReadWrite);
	CHECK(built->Samples == 4);
	CHECK(built->Depth == 8);
	CHECK(built->Layers == 3);
	CHECK(built->FirstMip == 2);
	CHECK(built->MipCount == 5);
	CHECK(built->ColourSpace == engine::graph::ResourceColourSpace::Linear);
	CHECK(built->AlphaSpace == engine::graph::ResourceAlphaSpace::Premultiplied);
	CHECK(built->BufferStride == 32);
	CHECK(built->Lifetime == engine::graph::ResourceLifetime::History);
	CHECK(built->External);
	CHECK(built->Owner == Name("world.main"));
	CHECK(built->HistoryGeneration == 7);
}

TEST_CASE("optional default graph nodes can be disabled without breaking their consumers", "[graph]") {
	PipelineDocument document = DefaultPbrDocument();
	Edit shadow;
	shadow.Kind = EditKind::Enable;
	shadow.Name = Name("shadow");
	shadow.Enabled = false;
	document.Record(shadow);
	Edit ssao = shadow;
	ssao.Name = Name("ssao");
	document.Record(ssao);
	Edit surfaceCapture = shadow;
	surfaceCapture.Name = Name("surface-capture");
	document.Record(surfaceCapture);
	Edit clouds = shadow;
	clouds.Name = Name("clouds-compute");
	document.Record(clouds);
	Edit skybox = shadow;
	skybox.Name = Name("skybox-compute");
	document.Record(skybox);

	RenderGraph graph;
	Name offender;
	REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);
	RenderGraph defaults;
	REQUIRE(Build(DefaultPbrDocument(), defaults, offender) == PipelineDocumentStatus::Ok);
	const auto resourceNames = [](const RenderGraph &candidate) {
		std::vector<Name> names;
		names.reserve(candidate.ResourceCount());
		for (uint32_t index = 1; index <= candidate.ResourceCount(); ++index) {
			const auto *resource = candidate.FindResourceDesc(engine::graph::ResourceId{index});
			if (resource != nullptr) names.push_back(resource->Name);
		}
		return names;
	};
	const std::vector<Name> actualResources = resourceNames(graph);
	const std::vector<Name> defaultResources = resourceNames(defaults);
	CHECK(actualResources.size() == graph.ResourceCount());
	CHECK(defaultResources.size() == defaults.ResourceCount());
	CHECK(actualResources == defaultResources);
	for (const std::string_view name : {
			 "weather-pages",
			 "weather-previous-pages",
			 "weather-field",
			 "weather-summary",
			 "weather-shadow",
			 "weather-cloud-history",
			 "weather-depth-history",
			 "weather-clouds",
			 "weather-cloud-depth",
			 "weather-resolved",
			 "weather-lit",
		 }) {
		CHECK(std::find(actualResources.begin(), actualResources.end(), Name(name)) != actualResources.end());
	}
	CompiledGraph compiled;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);

	for (const NodeId id : compiled.Shared) {
		CHECK(graph.Find(id)->Kind != Name("shadow"));
		CHECK(graph.Find(id)->Kind != Name("clouds-compute"));
		CHECK(graph.Find(id)->Kind != Name("skybox-compute"));
	}
	for (const NodeId id : compiled.PerView) {
		CHECK(graph.Find(id)->Kind != Name("ssao"));
		CHECK(graph.Find(id)->Kind != Name("surface-capture"));
	}
}

TEST_CASE("the fog stage can be removed by routing the next compositor to its input", "[graph]") {
	const PipelineDocument defaultDocument = FlatDocument(DefaultPbrDocument());
	PipelineDocument document;
	bool skippingFog = false;
	Name currentNode;
	for (const Edit &source : defaultDocument.Edits()) {
		if (source.Kind == EditKind::AddNode) {
			currentNode = source.Name;
			skippingFog = source.NodeKind == Name("fog");
			if (skippingFog) continue;
		}
		if (skippingFog) continue;
		Edit edit = source;
		if (currentNode == Name("mirror-overlay") && edit.Kind == EditKind::Reads &&
			edit.Target == Name("volume-lit")) {
			edit.Target = Name("sky-lit");
		}
		document.Record(std::move(edit));
	}

	RenderGraph graph;
	Name offender;
	REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);
	CompiledGraph compiled;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	for (const NodeId id : compiled.PerView) {
		CHECK(graph.Find(id)->Kind != Name("fog"));
	}
}

// --- recording ----------------------------------------------------------------

TEST_CASE("recording checks nothing, undo drops the last edit and sockets survive text", "[graph]") {
	CHECK_FALSE(PipelineDocument{}.Undo());

	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(NodeEdit("opaque"));
	Edit write = Touch(EditKind::Writes, "colour");
	write.Key = Name("colour");
	document.Record(write);
	// An editor lets somebody declare a read and then rename the resource, so
	// being wrong is `Build`'s business rather than `Record`'s.
	document.Record(Touch(EditKind::Reads, "never.declared"));
	REQUIRE(document.Count() == 4);
	REQUIRE(document.Undo());
	CHECK(document.Count() == 3);

	PipelineDocument reloaded;
	Name offender;
	REQUIRE(Read(Write(document), reloaded, offender) == PipelineDocumentStatus::Ok);
	REQUIRE(reloaded.Count() == 3);
	CHECK(reloaded.Edits()[2].Key == Name("colour"));
	CHECK(Write(reloaded) == Write(document));
}

// --- building -----------------------------------------------------------------

TEST_CASE("document replay preserves edit failures and defers schedule validation", "[graph][document]") {
	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(NodeEdit("writer"));
	document.Record(Touch(EditKind::Writes, "colour"));
	SECTION("unknown resource") {
		document.Record(NodeEdit("reader"));
		document.Record(Touch(EditKind::Reads, "missing"));
	}
	SECTION("duplicate resource") {
		document.Record(Resource("colour"));
	}
	SECTION("invalid graph") {
		document.Record(NodeEdit("empty"));
	}
	SECTION("valid graph") {}

	RenderGraph replayed;
	RenderGraph built;
	Name replayOffender("sentinel");
	Name buildOffender("sentinel");
	const auto replayStatus = engine::graph::ReplayDocument(document, replayed, replayOffender);
	const auto buildStatus = Build(document, built, buildOffender);
	CHECK(replayed.Count() == built.Count());
	CHECK(replayed.ResourceCount() == built.ResourceCount());
	if (replayStatus != PipelineDocumentStatus::Ok) {
		CHECK(buildStatus == replayStatus);
		CHECK(buildOffender == replayOffender);
		return;
	}
	CHECK(replayOffender == Name("sentinel"));
	if (document.Edits().back().Kind == EditKind::AddNode) {
		CHECK(buildStatus == PipelineDocumentStatus::Invalid);
		CHECK(buildOffender == Name("empty"));
	} else {
		CHECK(buildStatus == PipelineDocumentStatus::Ok);
		CHECK_FALSE(buildOffender.IsValid());
	}
}

TEST_CASE("a broken document is refused at build with the offender named", "[graph][document]") {
	struct Broken {
		const char *Why;
		std::vector<Edit> Edits;
		PipelineDocumentStatus Status;
		const char *Offender;
	};
	const std::vector<Broken> cases{
		{"a read naming an undeclared resource",
		 {Resource("colour"),
		  NodeEdit("opaque"),
		  Touch(EditKind::Writes, "colour"),
		  Touch(EditKind::Reads, "shadow")},
		 PipelineDocumentStatus::UnknownName,
		 "shadow"},
		{"a read before any node",
		 {Resource("colour"), Touch(EditKind::Reads, "colour")},
		 PipelineDocumentStatus::UnknownName,
		 nullptr},
		{"enabling an undeclared node",
		 {Enable("opaque", false)},
		 PipelineDocumentStatus::UnknownName,
		 "opaque"},
		{"a duplicate resource name",
		 {Resource("colour"), Resource("colour", ResourceKind::Depth)},
		 PipelineDocumentStatus::Refused,
		 "colour"},
		// A broken save file says so on load: this one reads a resource nothing
		// wrote, which a caller would otherwise find at the first frame.
		{"a graph that will not compile",
		 {Resource("colour"),
		  Resource("shadow", ResourceKind::Depth),
		  NodeEdit("opaque"),
		  Touch(EditKind::Reads, "shadow"),
		  Touch(EditKind::Writes, "colour")},
		 PipelineDocumentStatus::Invalid,
		 nullptr},
		{"a node that writes nothing",
		 {Resource("colour"), NodeEdit("ghost")},
		 PipelineDocumentStatus::Invalid,
		 nullptr},
		// A `set` that configures nothing is a document built wrong rather than
		// a line to skip, the same reading `reads` takes.
		{"a parameter with no node before it",
		 {Parameter("mask", "1")},
		 PipelineDocumentStatus::UnknownName,
		 nullptr},
	};
	for (const Broken &broken : cases) {
		INFO(broken.Why);
		PipelineDocument document;
		for (const Edit &edit : broken.Edits)
			document.Record(edit);
		RenderGraph graph;
		Name offender;
		CHECK(Build(document, graph, offender) == broken.Status);
		if (broken.Offender != nullptr) CHECK(offender == Name(broken.Offender));
	}
}

TEST_CASE("a disabled node survives a save and leaves the compile", "[graph][interface]") {
	Name offender;
	RenderGraph originalGraph;
	REQUIRE(Build(DefaultPbrDocument(), originalGraph, offender) == PipelineDocumentStatus::Ok);
	CompiledGraph original;
	REQUIRE(originalGraph.Compile(original, offender) == GraphStatus::Ok);

	// The reason `SetEnabled` is an operation rather than a field: a pass
	// somebody switched off has to survive a save.
	PipelineDocument document = DefaultPbrDocument();
	document.Record(Enable("surface-capture", false));
	PipelineDocument reloaded;
	REQUIRE(Read(Write(document), reloaded, offender) == PipelineDocumentStatus::Ok);
	RenderGraph graph;
	REQUIRE(Build(reloaded, graph, offender) == PipelineDocumentStatus::Ok);
	CompiledGraph compiled;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	CHECK(compiled.PerView.size() + 1 == original.PerView.size());
	CHECK_FALSE(ContainsKind(graph, compiled.PerView, Name("surface-capture")));

	// The game interface goes without taking the frame output with it.
	PipelineDocument noInterface = DefaultPbrDocument();
	noInterface.Record(Enable("interface", false));
	RenderGraph interfaceGraph;
	REQUIRE(Build(noInterface, interfaceGraph, offender) == PipelineDocumentStatus::Ok);
	CompiledGraph interfaceCompiled;
	REQUIRE(interfaceGraph.Compile(interfaceCompiled, offender) == GraphStatus::Ok);
	CHECK(interfaceCompiled.Final.size() + 1 == original.Final.size());
	CHECK_FALSE(ContainsKind(interfaceGraph, interfaceCompiled.Final, Name("interface")));
	CHECK(ContainsKind(interfaceGraph, interfaceCompiled.Final, Name("output-image")));
}

// --- the text format ----------------------------------------------------------

TEST_CASE("document text refuses malformed lines and cannot be forged", "[graph][document]") {
	PipelineDocument document;
	Name offender;

	const PipelineDocument empty;
	CHECK(Write(empty) == "renderpipeline 4\n");
	CHECK(Read(Write(empty), document, offender) == PipelineDocumentStatus::Ok);
	CHECK(document.Count() == 0);

	for (const char *text :
		 {"",
		  "renderpipeline 5\n",
		  "node \"a\" \"a\" yes no\n",
		  "renderpipeline 1\nexplode\n",
		  "renderpipeline 1\nresource \"a\" glitter 0 0\n",
		  "renderpipeline 1\nnode \"a\" \"a\" maybe no\n",
		  "renderpipeline 1\nresource \"a\" colour 0\n"}) {
		INFO(text);
		CHECK(Read(text, document, offender) == PipelineDocumentStatus::Malformed);
	}
	// Trailing text is refused, and the offender is the whole line.
	CHECK(
		Read("renderpipeline 1\nreads \"colour\" extra\n", document, offender) ==
		PipelineDocumentStatus::Malformed
	);
	CHECK(offender == Name("reads \"colour\" extra"));

	// A name holding a newline is quoted, so it cannot forge a second edit.
	PipelineDocument forged;
	forged.Record(Resource("colour\nnode \"stolen\" \"stolen\" yes no"));
	PipelineDocument reloaded;
	REQUIRE(Read(Write(forged), reloaded, offender) == PipelineDocumentStatus::Ok);
	REQUIRE(reloaded.Count() == 1);
	CHECK(reloaded.Edits()[0].Name == Name("colour\nnode \"stolen\" \"stolen\" yes no"));

	for (const PipelineDocumentStatus status :
		 {PipelineDocumentStatus::Ok,
		  PipelineDocumentStatus::UnknownName,
		  PipelineDocumentStatus::Refused,
		  PipelineDocumentStatus::Malformed,
		  PipelineDocumentStatus::Invalid,
		  PipelineDocumentStatus::Subgraph,
		  PipelineDocumentStatus::UnknownSubgraph,
		  PipelineDocumentStatus::NotSubgraph,
		  PipelineDocumentStatus::RecursiveSubgraph,
		  PipelineDocumentStatus::TooDeep,
		  PipelineDocumentStatus::UnboundInput,
		  PipelineDocumentStatus::UnknownPort,
		  PipelineDocumentStatus::ScopeMismatch,
		  PipelineDocumentStatus::BadInput,
		  PipelineDocumentStatus::BadSetting,
		  PipelineDocumentStatus::PrecisionConflict}) {
		CHECK(std::string(Describe(status)) != "unknown");
	}
	for (const EditKind kind :
		 {EditKind::AddResource,
		  EditKind::AddNode,
		  EditKind::Reads,
		  EditKind::Writes,
		  EditKind::Enable,
		  EditKind::Set,
		  EditKind::Move,
		  EditKind::Group,
		  EditKind::Comment,
		  EditKind::Mute,
		  EditKind::Preview,
		  EditKind::Input,
		  EditKind::Output}) {
		CHECK(std::string(Describe(kind)) != "unknown");
	}
}

TEST_CASE("version 4 text states what differs and reads back the same edits", "[graph][document]") {
	// Canonical as written: every optional field of a resource once, a kind that is
	// and is not the node's name, a set aimed at another node, and a boundary.
	const std::string text = R"(renderpipeline 4
resource "lit" colour RGBA16F divisor=2
resource "odd name" texture RG11B10F size=1024x512 divisor=4 external=yes access=read-write samples=4 depth=2 layers=3 first-mip=1 mips=5 colour-space=linear alpha=straight stride=16 lifetime=history owner="world \"one\"" generation=7
input "lit"
input "odd name" optional
output "lit"
node "ssao" view
reads "lit" "depth"
reads ""
node "second" "blur" frame
writes "lit"
set "radius" "2"
set "precision" "float11" "ssao"
enable "ssao" no
move "second" 40 -8
group "second" "post"
comment "second" "keep"
mute "second" yes
preview "lit"
)";
	PipelineDocument document;
	engine::graph::PipelineDocumentError error;
	REQUIRE(Read(text, document, error) == PipelineDocumentStatus::Ok);
	CHECK(Write(document) == text);
	const Edit &odd = document.Edits()[1];
	CHECK(odd.Width == 1024);
	CHECK(odd.Height == 512);
	CHECK(odd.MipCount == 5);
	CHECK(odd.Owner == Name("world \"one\""));
	CHECK(document.Edits()[3].Optional);
	CHECK(document.Edits()[5].NodeKind == Name("ssao"));

	PipelineSet set;
	set.Set(Name("part"), document);
	set.Set(Name("frame"), DefaultPbrDocument());
	PipelineSet reloaded;
	REQUIRE(Read(Write(set), reloaded, error) == PipelineDocumentStatus::Ok);
	CHECK(Write(reloaded) == Write(set));
	CHECK(Write(*reloaded.Find(Name("part"))) == text);
}

TEST_CASE("a refused line is named by number with what it should have held", "[graph][document]") {
	struct Bad {
		const char *Line;
		const char *Expected;
	};
	for (const Bad &bad : {
			 Bad{"resource \"a\" colour RGBA9", "a format"},
			 Bad{"resource \"a\" colour RGBA8 divisor", "key=value"},
			 Bad{"resource \"a\" colour RGBA8 glow=2", "divisor"},
			 Bad{"resource \"a\" colour RGBA8 size=12", "WIDTHxHEIGHT"},
			 Bad{"resource \"a\" colour RGBA8 lifetime=long", "history"},
			 Bad{"node \"a\" sometimes", "a scope"},
			 Bad{"input \"a\" maybe", "optional"},
			 Bad{"output \"a\" optional", "end there"},
			 Bad{"explode", "a line that starts with"},
		 }) {
		INFO(bad.Line);
		const std::string body = "\nresource \"first\" colour RGBA8\n\n" + std::string(bad.Line) + '\n';
		PipelineDocument document;
		engine::graph::PipelineDocumentError error;
		CHECK(Read("renderpipeline 4" + body, document, error) == PipelineDocumentStatus::Malformed);
		CHECK(error.Offender == Name(bad.Line));
		CHECK(error.Reason.starts_with("line 4: expected "));
		CHECK(error.Reason.find(bad.Expected) != std::string::npos);

		PipelineSet set;
		CHECK(
			Read("renderpipelines 4\npipeline \"x\"" + body, set, error) == PipelineDocumentStatus::Malformed
		);
		CHECK(error.Reason.starts_with("line 5: expected "));
	}
}

TEST_CASE("an undeclared resource is declared by the port that writes it", "[graph][document]") {
	PipelineDocument document;
	engine::graph::PipelineDocumentError error;
	REQUIRE(
		Read(
			"renderpipeline 4\nnode \"camera\" view\nwrites \"eye\" \"camera\"\n"
			"node \"last-frame\" view\nwrites \"before\"\n",
			document,
			error
		) == PipelineDocumentStatus::Ok
	);
	RenderGraph graph;
	REQUIRE(ReplayDocument(document, nullptr, graph, error) == PipelineDocumentStatus::Ok);
	REQUIRE(graph.ResourceCount() == 2);
	CHECK(graph.FindResourceDesc({1})->Kind == ResourceKind::Camera);
	// Without a port name, the line's position picks the port.
	const auto *before = graph.FindResourceDesc({2});
	CHECK(before->Name == Name("before"));
	CHECK(before->Kind == ResourceKind::Colour);

	// A kind with no such port leaves it unknown, and a read never declares.
	for (const char *text :
		 {"renderpipeline 4\nnode \"camera\" view\nwrites \"eye\" \"lens\"\n",
		  "renderpipeline 4\nnode \"mine\" \"a-host-kind\" view\nwrites \"eye\"\n",
		  "renderpipeline 4\nnode \"sky\" view\nreads \"eye\" \"colour\"\n"}) {
		INFO(text);
		REQUIRE(Read(text, document, error) == PipelineDocumentStatus::Ok);
		RenderGraph refused;
		CHECK(ReplayDocument(document, nullptr, refused, error) == PipelineDocumentStatus::UnknownName);
		CHECK(error.Offender == Name("eye"));
	}
}

// --- many trees in one editor -------------------------------------------------

TEST_CASE("a set holds, replaces and removes named pipelines in name order", "[graph]") {
	PipelineSet set;
	CHECK_FALSE(set.Set(Name{}, DefaultPbrDocument()));
	CHECK(set.Count() == 0);

	// Saving over a pipeline is what "save" means: an existing name is replaced.
	REQUIRE(set.Set(Name("main"), PipelineDocument{}));
	REQUIRE(set.Set(Name("main"), DefaultPbrDocument()));
	CHECK(set.Count() == 1);
	CHECK(set.Find(Name("main"))->Count() > 0);

	PipelineDocument cheap;
	cheap.Record(Resource("colour"));
	cheap.Record(NodeEdit("opaque"));
	cheap.Record(Touch(EditKind::Writes, "colour"));
	REQUIRE(set.Set(Name("reflection"), cheap));
	set.Set(Name("alpha"), PipelineDocument{});
	CHECK(set.Count() == 3);
	CHECK(set.Find(Name("reflection"))->Count() == 3);
	CHECK(set.Find(Name("absent")) == nullptr);

	// Names come back sorted whatever order they went in, which is what makes
	// a save byte-identical run to run.
	REQUIRE(set.Names().size() == 3);
	CHECK(set.Names()[0] == Name("alpha"));
	CHECK(set.Names()[1] == Name("main"));
	CHECK(set.Names()[2] == Name("reflection"));
	PipelineSet other;
	other.Set(Name("reflection"), cheap);
	other.Set(Name("alpha"), PipelineDocument{});
	other.Set(Name("main"), DefaultPbrDocument());
	CHECK(Write(other) == Write(set));

	REQUIRE(set.Remove(Name("main")));
	CHECK(set.Count() == 2);
	CHECK(set.Find(Name("main")) == nullptr);
	CHECK(set.Names()[0] == Name("alpha"));
	CHECK_FALSE(set.Remove(Name("main")));
}

TEST_CASE("set text round trips and refuses malformed or forged lines", "[graph][document]") {
	Name offender;
	const PipelineSet empty;
	CHECK(Write(empty) == "renderpipelines 4\n");
	PipelineSet emptied;
	CHECK(Read(Write(empty), emptied, offender) == PipelineDocumentStatus::Ok);
	CHECK(emptied.Count() == 0);

	PipelineSet set;
	set.Set(Name("main"), DefaultPbrDocument());
	PipelineDocument cheap;
	cheap.Record(Resource("colour"));
	cheap.Record(NodeEdit("opaque", false));
	cheap.Record(Touch(EditKind::Writes, "colour"));
	set.Set(Name("reflection"), cheap);

	PipelineSet reloaded;
	REQUIRE(Read(Write(set), reloaded, offender) == PipelineDocumentStatus::Ok);
	REQUIRE(reloaded.Count() == 2);
	CHECK(Write(reloaded) == Write(set));
	// The per-pipeline contents survived, including the field the version turns on.
	REQUIRE(reloaded.Find(Name("reflection")) != nullptr);
	CHECK(reloaded.Find(Name("reflection"))->Edits()[1].Scope == NodeScope::Frame);
	RenderGraph graph;
	CHECK(Build(*reloaded.Find(Name("main")), graph, offender) == PipelineDocumentStatus::Ok);

	// Different first words, so a reader knows which shape it holds from the
	// first line.
	PipelineDocument document;
	CHECK(Read(Write(DefaultPbrDocument()), reloaded, offender) == PipelineDocumentStatus::Malformed);
	CHECK(Read(Write(PipelineSet{}), document, offender) == PipelineDocumentStatus::Malformed);

	// A malformed line is named as the offender.
	CHECK(
		Read("renderpipelines 1\nresource \"colour\" colour 0 0\n", reloaded, offender) ==
		PipelineDocumentStatus::Malformed
	);
	CHECK(offender == Name("resource \"colour\" colour 0 0"));
	CHECK(
		Read("renderpipelines 1\npipeline \"main\"\nexplode\n", reloaded, offender) ==
		PipelineDocumentStatus::Malformed
	);
	CHECK(offender == Name("explode"));
	CHECK(Read("renderpipelines 1\npipeline\n", reloaded, offender) == PipelineDocumentStatus::Malformed);
	CHECK(
		Read("renderpipelines 1\npipeline \"\"\n", reloaded, offender) == PipelineDocumentStatus::Malformed
	);

	// A pipeline name holding a newline cannot forge a second pipeline.
	PipelineSet forged;
	forged.Set(Name("main\npipeline \"stolen\""), DefaultPbrDocument());
	PipelineSet forgedBack;
	REQUIRE(Read(Write(forged), forgedBack, offender) == PipelineDocumentStatus::Ok);
	CHECK(forgedBack.Count() == 1);
}

TEST_CASE(
	"node parameters, multi-line shaders included, survive a round trip byte for byte", "[graph][document]"
) {
	// **The difference between a kind and a node.** Two `raster` nodes are the
	// same kind and run different shaders; a save file that lost parameters
	// would lose everything about a pipeline except its shape. The quoting
	// escapes newlines, so the shader somebody is editing travels in the node.
	const std::string glsl = "#version 450\n"
							 "layout(location = 0) in vec2 inUv;\n"
							 "layout(location = 0) out vec4 outColour;\n"
							 "void main() {\n"
							 "\toutColour = vec4(inUv, 0.0, 1.0);\n"
							 "}\n";

	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(NodeKindEdit("tint", "raster"));
	document.Record(Parameter("mask", "0x0f"));
	document.Record(Parameter("source", glsl));
	document.Record(Touch(EditKind::Writes, "colour"));

	const std::string text = Write(document);
	INFO(text);
	// One line per edit: a raw newline would make the next line of GLSL read as
	// a document word.
	CHECK(text.find("\n#version") == std::string::npos);

	PipelineDocument read;
	Name offender;
	REQUIRE(Read(text, read, offender) == PipelineDocumentStatus::Ok);
	// Byte-identical, not merely equivalent, or the file diffs every open.
	CHECK(Write(read) == text);

	RenderGraph graph;
	REQUIRE(Build(read, graph, offender) == PipelineDocumentStatus::Ok);
	const engine::graph::Node *node = graph.Find(engine::graph::NodeId{1});
	REQUIRE(node != nullptr);
	REQUIRE(node->Parameter(Name("source")) != nullptr);
	CHECK(*node->Parameter(Name("source")) == glsl);
	CHECK(node->Integer(Name("mask"), 0) == 15);
}

TEST_CASE("parameters land on the node above them", "[graph][document]") {
	PipelineDocument document;
	document.Record(Resource("a"));
	document.Record(Resource("b"));

	document.Record(NodeKindEdit("one", "clear"));
	document.Record(Parameter("mask", "1"));
	document.Record(Touch(EditKind::Writes, "a"));

	document.Record(NodeKindEdit("two", "clear"));
	document.Record(Parameter("mask", "2"));
	document.Record(Touch(EditKind::Writes, "b"));

	RenderGraph graph;
	Name offender;
	INFO("offender: " << std::string(offender.Text()));
	REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);

	const engine::graph::Node *one = graph.Find(engine::graph::NodeId{1});
	const engine::graph::Node *two = graph.Find(engine::graph::NodeId{2});
	REQUIRE(one != nullptr);
	REQUIRE(two != nullptr);

	// **Each node keeps its own**, which is the whole point: a second node of
	// the same kind must not inherit the first's configuration.
	REQUIRE(one->Parameter(Name("mask")) != nullptr);
	REQUIRE(two->Parameter(Name("mask")) != nullptr);
	CHECK(*one->Parameter(Name("mask")) == "1");
	CHECK(*two->Parameter(Name("mask")) == "2");
}

TEST_CASE("a parameter reads as a number and falls back when it cannot", "[graph]") {
	engine::graph::Node node;
	node.Parameters.push_back(engine::graph::NodeParameter{Name("radius"), "12.5"});
	node.Parameters.push_back(engine::graph::NodeParameter{Name("mask"), "0x0f"});
	node.Parameters.push_back(engine::graph::NodeParameter{Name("count"), "31"});
	node.Parameters.push_back(engine::graph::NodeParameter{Name("half"), "1."});
	node.Parameters.push_back(engine::graph::NodeParameter{Name("junk"), "wat"});

	CHECK(node.Number(Name("radius"), 0.0f) == 12.5f);
	CHECK(node.Integer(Name("mask"), 0) == 15);
	CHECK(node.Integer(Name("count"), 0) == 31);

	// **Unset takes the fallback, and so does unreadable.** A half-typed number
	// in an editor is a state somebody is passing through, not a pipeline to
	// reject - see `Node::Number`.
	CHECK(node.Number(Name("missing"), 7.0f) == 7.0f);
	CHECK(node.Number(Name("junk"), 7.0f) == 7.0f);
	CHECK(node.Integer(Name("junk"), 9) == 9);

	// **Unset and set-to-nothing are different answers**, and only the first
	// should take a default. `Parameter` is what tells them apart.
	node.Parameters.push_back(engine::graph::NodeParameter{Name("blank"), ""});
	CHECK(node.Parameter(Name("blank")) != nullptr);
	CHECK(node.Parameter(Name("missing")) == nullptr);
}

TEST_CASE(
	"world HDR composition keeps every spatial layer before lenses and encoding", "[graph][world-hdr]"
) {
	const auto document = engine::graph::DefaultWorldHdrDocument();
	CHECK(Write(document) == Write(DefaultPbrDocument()));
	RenderGraph graph;
	Name offender;
	REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);
	CompiledGraph compiled;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	std::vector<Name> spatial;
	for (const auto id : compiled.PerView) {
		spatial.push_back(graph.Find(id)->Kind);
	}
	const std::vector<Name> expectedTail{
		Name("mirror-overlay"),
		Name("transparent"),
		Name("highlights"),
		Name("water-underwater"),
		Name("authored-passes"),
		Name("wormholes"),
		Name("shader-lenses"),
		Name("dof"),
		Name("god-rays"),
		Name("bloom"),
		Name("tonemap"),
		Name("adornments")
	};
	REQUIRE(spatial.size() >= expectedTail.size());
	CHECK(std::vector<Name>(spatial.end() - expectedTail.size(), spatial.end()) == expectedTail);
	for (uint32_t value = 1; value <= graph.ResourceCount(); ++value) {
		const auto *resource = graph.FindResourceDesc(engine::graph::ResourceId{value});
		if (resource->Name == Name("mirror-views") || resource->Name == Name("mirrored") ||
			resource->Name == Name("display") || resource->Name == Name("wormholed") ||
			resource->Name == Name("lens-b")) {
			CHECK(resource->Format == engine::graph::ResourceFormat::RGBA16F);
		}
	}
	CHECK(std::count(spatial.begin(), spatial.end(), Name("surface-capture")) == 1);
	for (const auto id : compiled.PerView) {
		const auto *node = graph.Find(id);
		if (node->Kind != Name("shader-lenses")) continue;
		REQUIRE(node->Reads.size() == 2);
		REQUIRE(node->Writes.size() == 2);
		CHECK(node->ReadPorts == std::vector<Name>{Name("colour"), Name("depth")});
		CHECK(node->WritePorts == std::vector<Name>{Name("colour"), Name("scratch")});
		CHECK(graph.FindResourceDesc(node->Reads[0])->Name == Name("wormholed"));
		CHECK(graph.FindResourceDesc(node->Reads[1])->Format == engine::graph::ResourceFormat::R32F);
		CHECK(node->Writes[0] != node->Writes[1]);
		CHECK(graph.FindResourceDesc(node->Writes[1])->Format == engine::graph::ResourceFormat::RGBA16F);
	}
	PipelineDocument restored;
	REQUIRE(Read(Write(document), restored, offender) == PipelineDocumentStatus::Ok);
	CHECK(Write(restored) == Write(document));
}

TEST_CASE(
	"portal body graph exports an opaque pair in the selected capture projection", "[graph][portal-body]"
) {
	for (const bool lenses : {false, true})
		for (const bool overlay : {false, true})
			for (const size_t layerCount : {size_t{0}, size_t{1}, size_t{2}})
				for (const bool seam : {false, true}) {
					const auto document = engine::graph::DefaultPortalBodyDocument(
						seam, layerCount != 0, overlay, lenses, layerCount
					);
					RenderGraph graph;
					Name offender;
					REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);
					CompiledGraph compiled;
					REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
					REQUIRE_FALSE(compiled.PerView.empty());
					const auto position = [&](const char *name) {
						for (size_t index = 0; index < compiled.PerView.size(); ++index)
							if (graph.Find(compiled.PerView[index])->Name == Name(name)) return index;
						return compiled.PerView.size();
					};
					const auto depth = position("opaque-depth-export");
					const auto body = position("body-compose");
					REQUIRE(depth < compiled.PerView.size());
					REQUIRE(body < compiled.PerView.size());
					CHECK(depth < body);
					if (layerCount == 2) {
						CHECK(body < position("transparent-1-compose"));
						CHECK(position("transparent-1-compose") < position("transparent-0-compose"));
					}
					if (layerCount != 0) CHECK(body < position("transparent-0-compose"));
					const auto physical = layerCount ? position("transparent-0-compose") : body;
					if (overlay) CHECK(physical < position("spatial-overlay-compose"));
					if (lenses)
						CHECK(
							(overlay ? position("spatial-overlay-compose") : physical) <
							position("shader-lenses")
						);

					const auto finalKind = lenses	 ? "shader-lenses"
										   : overlay ? "colour-compose"
													 : "depth-compose";
					CHECK(graph.Find(compiled.PerView.back())->Kind == Name(finalKind));
					REQUIRE(compiled.Final.size() == 1);
					const auto *exported = graph.Find(compiled.Final.front());
					CHECK(exported->Kind == Name("capture"));
					REQUIRE(exported->Reads.size() == 2);
					CHECK(
						graph.FindResourceDesc(exported->Reads[0])->Format ==
						engine::graph::ResourceFormat::RGBA16F
					);
					CHECK(
						graph.FindResourceDesc(exported->Reads[1])->Format ==
						engine::graph::ResourceFormat::R32F
					);
					if (lenses) {
						const auto *lens = graph.Find(compiled.PerView.back());
						REQUIRE(lens->Reads.size() == 2);
						CHECK(lens->Reads[1] == exported->Reads[1]);
						REQUIRE(lens->Writes.size() == 2);
						CHECK(lens->Writes[0] == exported->Reads[0]);
						CHECK(lens->Writes[0] != lens->Writes[1]);
					}
					size_t pairedImages = 0;
					for (const auto id : compiled.PerView) {
						const auto *node = graph.Find(id);
						if (node->Kind != Name("eye-image")) continue;
						if (node->Parameter(Name("layer")) &&
							*node->Parameter(Name("layer")) == "spatial-overlay") {
							CHECK(node->Writes.size() == 1);
							continue;
						}
						++pairedImages;
						REQUIRE(node->Parameter(Name("scope")));
						CHECK(*node->Parameter(Name("scope")) == "opaque-lighting");
						REQUIRE(node->Parameter(Name("projection")));
						CHECK(*node->Parameter(Name("projection")) == (seam ? "seam" : "eye"));
						CHECK(node->Writes.size() == 2);
					}
					CHECK(pairedImages == 1 + layerCount);
					PipelineDocument restored;
					REQUIRE(Read(Write(document), restored, offender) == PipelineDocumentStatus::Ok);
					CHECK(Write(restored) == Write(document));
				}
}

TEST_CASE("retained ambient graph merges room geometry before SSAO", "[graph][portal-body][ambient]") {
	for (const bool seam : {false, true}) {
		const auto document = engine::graph::DefaultPortalBodyDocument(seam, true, true, true, 2, true);
		RenderGraph graph;
		Name offender;
		const auto status = Build(document, graph, offender);
		INFO(offender.Text());
		REQUIRE(status == PipelineDocumentStatus::Ok);
		CompiledGraph compiled;
		const auto compiledStatus = graph.Compile(compiled, offender);
		INFO(offender.Text());
		REQUIRE(compiledStatus == GraphStatus::Ok);
		const auto position = [&](const char *name) {
			for (size_t index = 0; index < compiled.PerView.size(); ++index)
				if (graph.Find(compiled.PerView[index])->Name == Name(name)) return index;
			return compiled.PerView.size();
		};
		const auto find = [&](const char *name) {
			const auto at = position(name);
			REQUIRE(at < compiled.PerView.size());
			return graph.Find(compiled.PerView[at]);
		};
		CHECK(position("room-image") < position("ambient-merge"));
		CHECK(position("depth-linearise") < position("ambient-merge"));
		CHECK(position("ambient-merge") < position("ssao"));
		CHECK(position("ssao") < position("deferred-lighting"));
		CHECK(position("ssao") < position("ambient-correct"));
		CHECK(position("ambient-correct") < position("body-compose"));
		CHECK(position("body-compose") < position("transparent-1-compose"));
		CHECK(position("spatial-overlay-compose") < position("shader-lenses"));
		const auto *merged = find("ambient-merge");
		const auto *ssao = find("ssao");
		REQUIRE(merged->Writes.size() == 2);
		CHECK(ssao->Reads == merged->Writes);
		CHECK(graph.FindResourceDesc(merged->Writes[0])->Format == engine::graph::ResourceFormat::R32F);
		CHECK(graph.FindResourceDesc(merged->Writes[1])->Format == engine::graph::ResourceFormat::RGB10A2);
		const auto *room = find("room-image");
		REQUIRE(room->Writes.size() == 5);
		CHECK(graph.FindResourceDesc(room->Writes.back())->Format == engine::graph::ResourceFormat::RGBA32F);
		const auto *body = find("body-compose");
		CHECK(body->Reads[2] == find("ambient-correct")->Writes[0]);
		const auto *correction = find("ambient-correct");
		CHECK(correction->ReadPorts.front() == Name("lighting-baseline"));
		CHECK(correction->Reads.front() == room->Writes.back());
		PipelineDocument restored;
		REQUIRE(Read(Write(document), restored, offender) == PipelineDocumentStatus::Ok);
		CHECK(Write(restored) == Write(document));
	}
}

TEST_CASE(
	"deferred lighting optionally exports unrounded lighting planes in the same node", "[graph][ambient]"
) {
	for (const bool directional : {false, true}) {
		PipelineDocument document;
		document.Record(
			{.Kind = EditKind::AddResource,
			 .Name = Name("lighting-baseline"),
			 .Resource = engine::graph::ResourceKind::Colour,
			 .Format = engine::graph::ResourceFormat::RGBA32F}
		);
		if (directional)
			document.Record(
				{.Kind = EditKind::AddResource,
				 .Name = Name("directional-response"),
				 .Resource = engine::graph::ResourceKind::Colour,
				 .Format = engine::graph::ResourceFormat::RGBA32F}
			);
		Name current;
		const auto base = FlatDocument(DefaultPbrDocument());
		for (const auto &edit : base.Edits()) {
			if (edit.Kind == EditKind::AddNode) current = edit.Name;
			document.Record(edit);
			if (current == Name("deferred-lighting") && edit.Kind == EditKind::Writes) {
				document.Record(
					{.Kind = EditKind::Writes,
					 .Target = Name("lighting-baseline"),
					 .Key = Name("lighting-baseline")}
				);
				if (directional)
					document.Record(
						{.Kind = EditKind::Writes,
						 .Target = Name("directional-response"),
						 .Key = Name("directional-response")}
					);
			}
		}
		RenderGraph graph;
		Name offender;
		REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);
		CompiledGraph compiled;
		REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
		for (const auto id : compiled.PerView) {
			const auto *node = graph.Find(id);
			if (node->Kind != Name("deferred-lighting")) continue;
			REQUIRE(node->Writes.size() == (directional ? 3 : 2));
			CHECK(graph.FindResourceDesc(node->Writes[0])->Format == engine::graph::ResourceFormat::RGBA16F);
			CHECK(graph.FindResourceDesc(node->Writes[1])->Format == engine::graph::ResourceFormat::RGBA32F);
			CHECK(node->WritePorts[1] == Name("lighting-baseline"));
			if (directional) {
				CHECK(node->WritePorts[2] == Name("directional-response"));
				CHECK(
					graph.FindResourceDesc(node->Writes[2])->Format == engine::graph::ResourceFormat::RGBA32F
				);
			}
		}
		PipelineDocument restored;
		REQUIRE(Read(Write(document), restored, offender) == PipelineDocumentStatus::Ok);
		CHECK(Write(restored) == Write(document));
	}
}

TEST_CASE(
	"retained directional body graph binds the complete native correction inputs",
	"[graph][portal-body][directional]"
) {
	using engine::graph::ResourceFormat;
	for (const bool seam : {false, true})
		for (const bool ambientRequested : {false, true}) {
			CAPTURE(seam, ambientRequested);
			const auto document =
				engine::graph::DefaultPortalBodyDocument(seam, true, true, true, 2, ambientRequested, true);
			RenderGraph graph;
			Name offender;
			REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);
			CompiledGraph compiled;
			REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
			const auto find = [&](const char *name) {
				const auto at =
					std::find_if(compiled.PerView.begin(), compiled.PerView.end(), [&](NodeId id) {
						return graph.Find(id)->Name == Name(name);
					});
				REQUIRE(at != compiled.PerView.end());
				return graph.Find(*at);
			};
			const auto *room = find("room-image");
			const auto *correction = find("ambient-correct");
			REQUIRE(room->Writes.size() == 6);
			REQUIRE(correction->Reads.size() == 7);
			REQUIRE(correction->ReadPorts.size() == 7);
			struct ExpectedInput {
				const char *Port;
				const char *Resource;
				ResourceFormat Format;
			};
			const std::array expected{
				ExpectedInput{"lighting-baseline", "room-lighting-baseline", ResourceFormat::RGBA32F},
				ExpectedInput{"response", "room-ambient-response", ResourceFormat::RGBA32F},
				ExpectedInput{"occlusion", "occlusion", ResourceFormat::R8},
				ExpectedInput{"directional-response", "room-directional-response", ResourceFormat::RGBA32F},
				ExpectedInput{"room-depth", "room-depth", ResourceFormat::R32F},
				ExpectedInput{"room-normal", "room-normal", ResourceFormat::RGB10A2},
				ExpectedInput{"shadow", "shadow", ResourceFormat::D32F}
			};
			for (const auto &input : expected) {
				const auto at =
					std::find(correction->ReadPorts.begin(), correction->ReadPorts.end(), Name(input.Port));
				REQUIRE(at != correction->ReadPorts.end());
				const auto resource = correction->Reads[at - correction->ReadPorts.begin()];
				const auto *description = graph.FindResourceDesc(resource);
				REQUIRE(description);
				CHECK(description->Name == Name(input.Resource));
				CHECK(description->Format == input.Format);
				if (std::string_view(input.Resource).starts_with("room-"))
					CHECK(
						std::find(room->Writes.begin(), room->Writes.end(), resource) != room->Writes.end()
					);
			}
			const auto *body = find("body-compose");
			const auto background =
				std::find(body->ReadPorts.begin(), body->ReadPorts.end(), Name("background"));
			REQUIRE(background != body->ReadPorts.end());
			REQUIRE(correction->Writes.size() == 1);
			CHECK(body->Reads[background - body->ReadPorts.begin()] == correction->Writes.front());
			CHECK(graph.FindResourceDesc(correction->Writes.front())->Format == ResourceFormat::RGBA16F);
			CHECK(find("ambient-merge")->Writes.size() == 2);
		}
}

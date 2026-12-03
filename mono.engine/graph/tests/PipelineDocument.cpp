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

TEST_CASE("the default document builds the engine frame", "[graph]") {
	RenderGraph graph;
	Name offender;
	REQUIRE(Build(DefaultPbrDocument(), graph, offender) == PipelineDocumentStatus::Ok);

	CompiledGraph fromDocument;
	REQUIRE(graph.Compile(fromDocument, offender) == GraphStatus::Ok);

	CHECK(graph.Find(fromDocument.Shared.front())->Name == Name("world"));
	CHECK(ContainsKind(graph, fromDocument.Shared, Name("mesh-residency")));
	CHECK(ContainsKind(graph, fromDocument.Shared, Name("shadow")));
	CHECK(ContainsKind(graph, fromDocument.Shared, Name("skybox-compute")));
	CHECK(ContainsKind(graph, fromDocument.Shared, Name("clouds-compute")));
	CHECK(ContainsKind(graph, fromDocument.Shared, Name("weather-residency")));
	CHECK(ContainsKind(graph, fromDocument.Shared, Name("weather-field")));
	CHECK(ContainsKind(graph, fromDocument.Shared, Name("weather-summary")));
	CHECK(ContainsKind(graph, fromDocument.Shared, Name("weather-shadow-map")));
	CHECK(ContainsKind(graph, fromDocument.PerView, Name("weather-integrate")));
	CHECK(ContainsKind(graph, fromDocument.PerView, Name("weather-history")));
	CHECK(ContainsKind(graph, fromDocument.PerView, Name("weather-reconstruct")));
	for (const NodeId id : fromDocument.Shared)
		CHECK(graph.Find(id)->Scope != NodeScope::View);
	for (const NodeId id : fromDocument.PerView)
		CHECK(graph.Find(id)->Scope == NodeScope::View);
	for (const NodeId id : fromDocument.Final)
		CHECK(graph.Find(id)->Scope == NodeScope::Frame);
	CHECK(graph.Find(fromDocument.PerView.front())->Name == Name("camera"));
	CHECK(graph.Find(fromDocument.PerView.back())->Name == Name("tonemap"));
	CHECK(graph.Find(fromDocument.Final.back())->Name == Name("output-image"));
}

TEST_CASE("the default document round trips through text", "[graph]") {
	const PipelineDocument document = DefaultPbrDocument();

	PipelineDocument reloaded;
	Name offender;
	REQUIRE(Read(Write(document), reloaded, offender) == PipelineDocumentStatus::Ok);

	REQUIRE(reloaded.Count() == document.Count());
	CHECK(Write(reloaded) == Write(document));

	// And the reloaded one still builds a frame that compiles.
	RenderGraph graph;
	CHECK(Build(reloaded, graph, offender) == PipelineDocumentStatus::Ok);
}

TEST_CASE("the data capture document keeps SSAO as an independent R8 source", "[graph][data-capture]") {
	RenderGraph graph;
	Name offender;
	REQUIRE(
		Build(engine::graph::DefaultPbrDataCaptureDocument(), graph, offender) == PipelineDocumentStatus::Ok
	);

	const engine::graph::Node *ambient = nullptr;
	for (uint32_t index = 1; index <= graph.Count(); ++index) {
		const auto *node = graph.Find(NodeId{index});
		if (node && node->Name == Name("data-capture-ambient-occlusion")) ambient = node;
	}
	REQUIRE(ambient != nullptr);
	CHECK(ambient->Kind == Name("capture"));
	CHECK(ambient->Scope == NodeScope::Frame);
	REQUIRE(ambient->Reads.size() == 1);
	CHECK(ambient->ReadPorts == std::vector<Name>{Name("source")});
	const auto *occlusion = graph.FindResourceDesc(ambient->Reads.front());
	REQUIRE(occlusion != nullptr);
	CHECK(occlusion->Name == Name("occlusion"));
	CHECK(occlusion->Format == engine::graph::ResourceFormat::R8);
	CHECK(occlusion->Divisor == 2);
}

TEST_CASE("the HDR capture reads the completed transparent scene", "[graph][data-capture]") {
	RenderGraph graph;
	Name offender;
	REQUIRE(
		Build(engine::graph::DefaultPbrDataCaptureDocument(), graph, offender) == PipelineDocumentStatus::Ok
	);
	const engine::graph::Node *capture = nullptr;
	for (uint32_t index = 1; index <= graph.Count(); ++index) {
		const auto *node = graph.Find(NodeId{index});
		if (node && node->Name == Name("data-capture")) capture = node;
	}
	REQUIRE(capture != nullptr);
	const auto *source = graph.FindResourceDesc(capture->Reads.front());
	REQUIRE(source != nullptr);
	CHECK(source->Name == Name("display"));
	CHECK(source->Format == engine::graph::ResourceFormat::RGBA16F);
}

TEST_CASE(
	"the data capture document retains directional response for shadow visibility", "[graph][data-capture]"
) {
	RenderGraph graph;
	Name offender;
	REQUIRE(
		Build(engine::graph::DefaultPbrDataCaptureDocument(), graph, offender) == PipelineDocumentStatus::Ok
	);
	const engine::graph::Node *lighting = nullptr;
	const engine::graph::Node *capture = nullptr;
	for (uint32_t index = 1; index <= graph.Count(); ++index) {
		const auto *node = graph.Find(NodeId{index});
		if (node && node->Name == Name("deferred-lighting")) lighting = node;
		if (node && node->Name == Name("data-capture-directional-response")) capture = node;
	}
	REQUIRE(lighting != nullptr);
	const std::vector<Name> expectedWritePorts{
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
	};
	CHECK(lighting->WritePorts == expectedWritePorts);
	REQUIRE(capture != nullptr);
	CHECK(capture->Kind == Name("capture"));
	CHECK(capture->ReadPorts == std::vector<Name>{Name("source")});
	REQUIRE(capture->Reads.size() == 1);
	const auto *response = graph.FindResourceDesc(capture->Reads.front());
	REQUIRE(response != nullptr);
	CHECK(response->Name == Name("directional-response"));
	CHECK(response->Format == engine::graph::ResourceFormat::RGBA32F);
}

TEST_CASE("the data capture document exposes a GPU packed RGBA32F target", "[graph][data-capture]") {
	RenderGraph graph;
	Name offender;
	REQUIRE(
		Build(engine::graph::DefaultPbrDataCaptureDocument(), graph, offender) == PipelineDocumentStatus::Ok
	);
	const engine::graph::Node *pack = nullptr;
	const engine::graph::Node *capture = nullptr;
	for (uint32_t index = 1; index <= graph.Count(); ++index) {
		const auto *node = graph.Find(NodeId{index});
		if (node && node->Name == Name("data-capture-pack-channels")) pack = node;
		if (node && node->Name == Name("data-capture-packed-gpu")) capture = node;
	}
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
	CHECK(packed->Format == engine::graph::ResourceFormat::RGBA32F);
	REQUIRE(capture != nullptr);
	CHECK(capture->Reads == std::vector{pack->Writes.front()});
}

TEST_CASE(
	"the data capture document names camera reprojection separately from optical flow",
	"[graph][data-capture]"
) {
	RenderGraph graph;
	Name offender;
	REQUIRE(
		Build(engine::graph::DefaultPbrDataCaptureDocument(), graph, offender) == PipelineDocumentStatus::Ok
	);
	const engine::graph::Node *motion = nullptr;
	const engine::graph::Node *capture = nullptr;
	for (uint32_t index = 1; index <= graph.Count(); ++index) {
		const auto *node = graph.Find(NodeId{index});
		if (node && node->Name == Name("camera-motion")) motion = node;
		if (node && node->Name == Name("data-capture-motion-vectors")) capture = node;
	}
	REQUIRE(motion != nullptr);
	CHECK(motion->Kind == Name("camera-motion"));
	CHECK(motion->ReadPorts == std::vector<Name>{Name("depth")});
	CHECK(motion->WritePorts == std::vector<Name>{Name("velocity")});
	REQUIRE(capture != nullptr);
	CHECK(capture->Kind == Name("capture"));
	CHECK(capture->ReadPorts == std::vector<Name>{Name("source")});
	const auto *vectors = graph.FindResourceDesc(capture->Reads.front());
	REQUIRE(vectors != nullptr);
	CHECK(vectors->Name == Name("camera-motion-vectors"));
	CHECK(vectors->Format == engine::graph::ResourceFormat::RG16F);
}

TEST_CASE(
	"the data capture document reads exact visible mesh UVs as compact half floats", "[graph][data-capture]"
) {
	RenderGraph graph;
	Name offender;
	REQUIRE(
		Build(engine::graph::DefaultPbrDataCaptureDocument(), graph, offender) == PipelineDocumentStatus::Ok
	);
	const engine::graph::Node *capture = nullptr;
	for (uint32_t index = 1; index <= graph.Count(); ++index) {
		const auto *node = graph.Find(NodeId{index});
		if (node && node->Name == Name("data-capture-mesh-uv")) capture = node;
	}
	REQUIRE(capture != nullptr);
	CHECK(capture->Kind == Name("capture"));
	CHECK(capture->ReadPorts == std::vector<Name>{Name("source")});
	const auto *uv = graph.FindResourceDesc(capture->Reads.front());
	REQUIRE(uv != nullptr);
	CHECK(uv->Name == Name("mesh-uv"));
	CHECK(uv->Format == engine::graph::ResourceFormat::RG16F);
}

TEST_CASE("the data capture document records visible opaque or masked coverage", "[graph][data-capture]") {
	RenderGraph graph;
	Name offender;
	REQUIRE(
		Build(engine::graph::DefaultPbrDataCaptureDocument(), graph, offender) == PipelineDocumentStatus::Ok
	);
	const engine::graph::Node *capture = nullptr;
	for (uint32_t index = 1; index <= graph.Count(); ++index) {
		const auto *node = graph.Find(NodeId{index});
		if (node && node->Name == Name("data-capture-first-surface-validity")) capture = node;
	}
	REQUIRE(capture != nullptr);
	CHECK(capture->Kind == Name("capture"));
	CHECK(capture->Scope == NodeScope::Frame);
	CHECK(capture->ReadPorts == std::vector<Name>{Name("source")});
	const auto *validity = graph.FindResourceDesc(capture->Reads.front());
	REQUIRE(validity != nullptr);
	CHECK(validity->Name == Name("first-surface-validity"));
	CHECK(validity->Format == engine::graph::ResourceFormat::R8);
}

TEST_CASE("the data capture document peels one aligned second surface", "[graph][data-capture]") {
	RenderGraph graph;
	Name offender;
	REQUIRE(
		Build(engine::graph::DefaultPbrDataCaptureDocument(), graph, offender) == PipelineDocumentStatus::Ok
	);

	const engine::graph::Node *peel = nullptr;
	const engine::graph::Node *capture = nullptr;
	for (uint32_t index = 1; index <= graph.Count(); ++index) {
		const auto *node = graph.Find(NodeId{index});
		if (node && node->Name == Name("depth-peel")) peel = node;
		if (node && node->Name == Name("data-capture-second-surface")) capture = node;
	}
	REQUIRE(peel != nullptr);
	CHECK(peel->Kind == Name("depth-peel"));
	CHECK(peel->ReadPorts == std::vector<Name>{Name("first-depth"), Name("entities"), Name("instances")});
	CHECK(peel->WritePorts == std::vector<Name>{Name("z"), Name("depth"), Name("validity")});
	REQUIRE(capture != nullptr);
	CHECK(capture->Kind == Name("capture"));
	CHECK(capture->Scope == NodeScope::Frame);
	CHECK(capture->ReadPorts == std::vector<Name>{Name("source"), Name("depth")});
	const auto *validity = graph.FindResourceDesc(capture->Reads[0]);
	const auto *depth = graph.FindResourceDesc(capture->Reads[1]);
	REQUIRE(validity != nullptr);
	REQUIRE(depth != nullptr);
	CHECK(validity->Name == Name("second-surface-validity"));
	CHECK(validity->Format == engine::graph::ResourceFormat::R8);
	CHECK(depth->Name == Name("second-surface-depth"));
	CHECK(depth->Format == engine::graph::ResourceFormat::R32F);
}

TEST_CASE("older documents upgrade resources to the current contract", "[graph][document]") {
	PipelineDocument document;
	Name offender;
	REQUIRE(
		Read("renderpipeline 1\nresource \"colour\" colour RGBA8 0 0 1\n", document, offender) ==
		PipelineDocumentStatus::Ok
	);
	REQUIRE(document.Count() == 1);
	CHECK_FALSE(document.Edits()[0].External);
	CHECK(
		Write(document) ==
		"renderpipeline 3\nresource \"colour\" colour RGBA8 0 0 1 no auto 1 1 1 0 1 auto auto 0 "
		"transient \"\" 0\n"
	);
	REQUIRE(
		Read("renderpipeline 2\nresource \"history\" texture RGBA16F 0 0 1 yes\n", document, offender) ==
		PipelineDocumentStatus::Ok
	);
	CHECK(document.Edits()[0].Lifetime == engine::graph::ResourceLifetime::External);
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

TEST_CASE("the default PBR document carries material emission and ambient occlusion", "[graph]") {
	RenderGraph graph;
	Name offender;
	REQUIRE(Build(DefaultPbrDocument(), graph, offender) == PipelineDocumentStatus::Ok);

	CompiledGraph compiled;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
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
		 Name("ssao"),
		 Name("deferred-lighting"),
		 Name("sky"),
		 Name("fog"),
		 Name("portal-overlay"),
		 Name("mirror-overlay"),
		 Name("transparent"),
		 Name("shader-lenses"),
		 Name("bloom"),
		 Name("tonemap")}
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

	PipelineDocument reloaded;
	REQUIRE(Read(Write(DefaultPbrDocument()), reloaded, offender) == PipelineDocumentStatus::Ok);
	RenderGraph roundTripped;
	CHECK(Build(reloaded, roundTripped, offender) == PipelineDocumentStatus::Ok);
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
	const PipelineDocument defaultDocument = DefaultPbrDocument();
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
		if (currentNode == Name("portal-overlay") && edit.Kind == EditKind::Reads &&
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

TEST_CASE("undo drops the last edit", "[graph]") {
	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(NodeEdit("opaque"));

	REQUIRE(document.Count() == 2);
	REQUIRE(document.Undo());
	CHECK(document.Count() == 1);

	CHECK_FALSE(PipelineDocument{}.Undo());
}

TEST_CASE("recording validates nothing", "[graph]") {
	// An editor lets somebody declare a read and then rename the resource, so
	// being wrong is `Build`'s business rather than `Record`'s.
	PipelineDocument document;
	document.Record(Touch(EditKind::Reads, "never.declared"));
	CHECK(document.Count() == 1);
}

TEST_CASE("resource bindings retain their named node sockets", "[graph]") {
	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(NodeEdit("opaque"));
	Edit write = Touch(EditKind::Writes, "colour");
	write.Key = Name("colour");
	document.Record(write);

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
		CHECK(replayed.Count() == 1);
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

TEST_CASE("a read naming an undeclared resource is refused", "[graph]") {
	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(NodeEdit("opaque"));
	document.Record(Touch(EditKind::Writes, "colour"));
	document.Record(Touch(EditKind::Reads, "shadow"));

	RenderGraph graph;
	Name offender;
	CHECK(Build(document, graph, offender) == PipelineDocumentStatus::UnknownName);
	CHECK(offender == Name("shadow"));
}

TEST_CASE("a read before any node is refused", "[graph]") {
	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(Touch(EditKind::Reads, "colour"));

	RenderGraph graph;
	Name offender;
	CHECK(Build(document, graph, offender) == PipelineDocumentStatus::UnknownName);
}

TEST_CASE("enabling a node the document has not declared is refused", "[graph]") {
	PipelineDocument document;
	document.Record(Enable("opaque", false));

	RenderGraph graph;
	Name offender;
	CHECK(Build(document, graph, offender) == PipelineDocumentStatus::UnknownName);
	CHECK(offender == Name("opaque"));
}

TEST_CASE("a duplicate resource name is refused", "[graph]") {
	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(Resource("colour", ResourceKind::Depth));

	RenderGraph graph;
	Name offender;
	CHECK(Build(document, graph, offender) == PipelineDocumentStatus::Refused);
	CHECK(offender == Name("colour"));
}

TEST_CASE("a document whose graph will not compile is refused at load", "[graph]") {
	// **A broken save file says so on load.** This one reads a resource nothing
	// wrote, which `RenderGraph::Compile` calls `ReadsBeforeWrite` - and a
	// caller that got `Ok` here would find out at the first frame instead.
	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(Resource("shadow", ResourceKind::Depth));
	document.Record(NodeEdit("opaque"));
	document.Record(Touch(EditKind::Reads, "shadow"));
	document.Record(Touch(EditKind::Writes, "colour"));

	RenderGraph graph;
	Name offender;
	CHECK(Build(document, graph, offender) == PipelineDocumentStatus::Invalid);
}

TEST_CASE("a node that writes nothing is refused at load", "[graph]") {
	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(NodeEdit("ghost"));

	RenderGraph graph;
	Name offender;
	CHECK(Build(document, graph, offender) == PipelineDocumentStatus::Invalid);
}

TEST_CASE("an enable edit survives the round trip and the build", "[graph]") {
	// The reason `SetEnabled` is an operation rather than a field: a pass
	// somebody switched off has to survive a save.
	PipelineDocument document = DefaultPbrDocument();
	document.Record(Enable("surface-capture", false));

	PipelineDocument reloaded;
	Name offender;
	REQUIRE(Read(Write(document), reloaded, offender) == PipelineDocumentStatus::Ok);

	RenderGraph graph;
	REQUIRE(Build(reloaded, graph, offender) == PipelineDocumentStatus::Ok);

	CompiledGraph compiled;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	RenderGraph originalGraph;
	REQUIRE(Build(DefaultPbrDocument(), originalGraph, offender) == PipelineDocumentStatus::Ok);
	CompiledGraph original;
	REQUIRE(originalGraph.Compile(original, offender) == GraphStatus::Ok);

	// Out of the compile entirely, which is what disabling means here.
	CHECK(compiled.PerView.size() + 1 == original.PerView.size());
	CHECK_FALSE(ContainsKind(graph, compiled.PerView, Name("surface-capture")));
}

TEST_CASE("the game interface can be disabled without removing the frame output", "[graph][interface]") {
	PipelineDocument document = DefaultPbrDocument();
	document.Record(Enable("interface", false));

	RenderGraph graph;
	Name offender;
	REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);

	CompiledGraph compiled;
	REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	RenderGraph originalGraph;
	REQUIRE(Build(DefaultPbrDocument(), originalGraph, offender) == PipelineDocumentStatus::Ok);
	CompiledGraph original;
	REQUIRE(originalGraph.Compile(original, offender) == GraphStatus::Ok);
	CHECK(compiled.Final.size() + 1 == original.Final.size());
	CHECK(std::none_of(compiled.Final.begin(), compiled.Final.end(), [&](NodeId node) {
		return graph.Find(node)->Kind == Name("interface");
	}));
	CHECK(std::any_of(compiled.Final.begin(), compiled.Final.end(), [&](NodeId node) {
		return graph.Find(node)->Kind == Name("output-image");
	}));
}

TEST_CASE("legacy optional flags are accepted and discarded", "[graph]") {
	std::string legacy = Write(DefaultPbrDocument());
	const std::string oldNode = "node \"shadow\" \"shadow\" world no";
	const size_t nodeAt = legacy.find(oldNode);
	REQUIRE(nodeAt != std::string::npos);
	legacy.replace(nodeAt, oldNode.size(), "node \"shadow\" \"shadow\" world yes");

	PipelineDocument document;
	Name offender;
	REQUIRE(Read(legacy, document, offender) == PipelineDocumentStatus::Ok);
	CHECK(Write(document).find(oldNode) != std::string::npos);
}

// --- the text format ----------------------------------------------------------

TEST_CASE("a name holding a newline cannot forge an edit", "[graph]") {
	PipelineDocument document;
	document.Record(Resource("colour\nnode \"stolen\" \"stolen\" yes no"));

	PipelineDocument reloaded;
	Name offender;
	REQUIRE(Read(Write(document), reloaded, offender) == PipelineDocumentStatus::Ok);

	REQUIRE(reloaded.Count() == 1);
	CHECK(reloaded.Edits()[0].Name == Name("colour\nnode \"stolen\" \"stolen\" yes no"));
}

TEST_CASE("text with no header is refused", "[graph]") {
	PipelineDocument document;
	Name offender;

	CHECK(Read("", document, offender) == PipelineDocumentStatus::Malformed);
	CHECK(Read("renderpipeline 4\n", document, offender) == PipelineDocumentStatus::Malformed);
	CHECK(Read("node \"a\" \"a\" yes no\n", document, offender) == PipelineDocumentStatus::Malformed);
}

TEST_CASE("a malformed edit is refused rather than defaulted", "[graph]") {
	PipelineDocument document;
	Name offender;

	CHECK(Read("renderpipeline 1\nexplode\n", document, offender) == PipelineDocumentStatus::Malformed);
	CHECK(
		Read("renderpipeline 1\nresource \"a\" glitter 0 0\n", document, offender) ==
		PipelineDocumentStatus::Malformed
	);
	CHECK(
		Read("renderpipeline 1\nnode \"a\" \"a\" maybe no\n", document, offender) ==
		PipelineDocumentStatus::Malformed
	);
	CHECK(
		Read("renderpipeline 1\nresource \"a\" colour 0\n", document, offender) ==
		PipelineDocumentStatus::Malformed
	);
}

TEST_CASE("trailing text on a line is refused", "[graph]") {
	PipelineDocument document;
	Name offender;

	CHECK(
		Read("renderpipeline 1\nreads \"colour\" extra\n", document, offender) ==
		PipelineDocumentStatus::Malformed
	);
	CHECK(offender == Name("reads \"colour\" extra"));
}

TEST_CASE("an empty document round trips to a header and nothing else", "[graph]") {
	const PipelineDocument document;
	CHECK(Write(document) == "renderpipeline 3\n");

	PipelineDocument reloaded;
	Name offender;
	CHECK(Read(Write(document), reloaded, offender) == PipelineDocumentStatus::Ok);
	CHECK(reloaded.Count() == 0);
}

TEST_CASE("every status and edit kind has a description", "[graph]") {
	for (const PipelineDocumentStatus status :
		 {PipelineDocumentStatus::Ok,
		  PipelineDocumentStatus::UnknownName,
		  PipelineDocumentStatus::Refused,
		  PipelineDocumentStatus::Malformed,
		  PipelineDocumentStatus::Invalid}) {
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
		  EditKind::Preview}) {
		CHECK(std::string(Describe(kind)) != "unknown");
	}
}

// --- many trees in one editor -------------------------------------------------

TEST_CASE("a set holds several named pipelines", "[graph]") {
	PipelineSet set;
	REQUIRE(set.Set(Name("main"), DefaultPbrDocument()));

	PipelineDocument cheap;
	cheap.Record(Resource("colour"));
	cheap.Record(NodeEdit("opaque"));
	cheap.Record(Touch(EditKind::Writes, "colour"));
	REQUIRE(set.Set(Name("reflection"), cheap));

	CHECK(set.Count() == 2);
	REQUIRE(set.Find(Name("main")) != nullptr);
	CHECK(set.Find(Name("reflection"))->Count() == 3);
	CHECK(set.Find(Name("absent")) == nullptr);
}

TEST_CASE("names come back sorted whatever order they went in", "[graph]") {
	// **What makes a save byte-identical run to run**, and therefore diffable.
	PipelineSet set;
	set.Set(Name("zebra"), PipelineDocument{});
	set.Set(Name("alpha"), PipelineDocument{});
	set.Set(Name("middle"), PipelineDocument{});

	REQUIRE(set.Count() == 3);
	CHECK(set.Names()[0] == Name("alpha"));
	CHECK(set.Names()[1] == Name("middle"));
	CHECK(set.Names()[2] == Name("zebra"));

	PipelineSet other;
	other.Set(Name("middle"), PipelineDocument{});
	other.Set(Name("zebra"), PipelineDocument{});
	other.Set(Name("alpha"), PipelineDocument{});
	CHECK(Write(other) == Write(set));
}

TEST_CASE("setting an existing name replaces rather than refuses", "[graph]") {
	// Saving over a pipeline is what "save" means.
	PipelineSet set;
	set.Set(Name("main"), PipelineDocument{});
	REQUIRE(set.Find(Name("main"))->Count() == 0);

	set.Set(Name("main"), DefaultPbrDocument());
	CHECK(set.Count() == 1);
	CHECK(set.Find(Name("main"))->Count() > 0);
}

TEST_CASE("an unnamed pipeline is refused", "[graph]") {
	PipelineSet set;
	CHECK_FALSE(set.Set(Name{}, DefaultPbrDocument()));
	CHECK(set.Count() == 0);
}

TEST_CASE("removing takes the document with the name", "[graph]") {
	PipelineSet set;
	set.Set(Name("main"), DefaultPbrDocument());
	set.Set(Name("debug"), PipelineDocument{});

	REQUIRE(set.Remove(Name("main")));
	CHECK(set.Count() == 1);
	CHECK(set.Find(Name("main")) == nullptr);
	CHECK(set.Names()[0] == Name("debug"));

	CHECK_FALSE(set.Remove(Name("main")));
}

TEST_CASE("a set round trips through text", "[graph]") {
	PipelineSet set;
	set.Set(Name("main"), DefaultPbrDocument());

	PipelineDocument cheap;
	cheap.Record(Resource("colour"));
	cheap.Record(NodeEdit("opaque", false));
	cheap.Record(Touch(EditKind::Writes, "colour"));
	set.Set(Name("reflection"), cheap);

	PipelineSet reloaded;
	Name offender;
	REQUIRE(Read(Write(set), reloaded, offender) == PipelineDocumentStatus::Ok);

	REQUIRE(reloaded.Count() == 2);
	CHECK(Write(reloaded) == Write(set));

	// The per-pipeline contents survived, including the field the version turns
	// on.
	REQUIRE(reloaded.Find(Name("reflection")) != nullptr);
	CHECK(reloaded.Find(Name("reflection"))->Edits()[1].Scope == NodeScope::Frame);

	// And the main one still builds a frame that compiles.
	RenderGraph graph;
	CHECK(Build(*reloaded.Find(Name("main")), graph, offender) == PipelineDocumentStatus::Ok);
}

TEST_CASE("version one pipeline sets upgrade their resource lifetime", "[graph][document]") {
	PipelineSet set;
	Name offender;
	REQUIRE(
		Read(
			"renderpipelines 1\npipeline \"main\"\nresource \"colour\" colour RGBA8 0 0 1\n", set, offender
		) == PipelineDocumentStatus::Ok
	);
	const PipelineDocument *main = set.Find(Name("main"));
	REQUIRE(main != nullptr);
	REQUIRE(main->Count() == 1);
	CHECK_FALSE(main->Edits()[0].External);
	CHECK(
		Write(set) ==
		"renderpipelines 3\npipeline \"main\"\nresource \"colour\" colour RGBA8 0 0 1 no auto 1 1 1 0 1 "
		"auto auto 0 transient \"\" 0\n"
	);
}

TEST_CASE("an empty set round trips to a header and nothing else", "[graph]") {
	const PipelineSet set;
	CHECK(Write(set) == "renderpipelines 3\n");

	PipelineSet reloaded;
	Name offender;
	CHECK(Read(Write(set), reloaded, offender) == PipelineDocumentStatus::Ok);
	CHECK(reloaded.Count() == 0);
}

TEST_CASE("a set and a document do not read as each other", "[graph]") {
	// **Different first words**, so a reader knows which shape it is holding
	// from the first line rather than from whether a `pipeline` line turns up.
	PipelineSet set;
	PipelineDocument document;
	Name offender;

	CHECK(Read(Write(DefaultPbrDocument()), set, offender) == PipelineDocumentStatus::Malformed);
	CHECK(Read(Write(PipelineSet{}), document, offender) == PipelineDocumentStatus::Malformed);
}

TEST_CASE("an edit before the first pipeline line is refused", "[graph]") {
	PipelineSet set;
	Name offender;

	CHECK(
		Read("renderpipelines 1\nresource \"colour\" colour 0 0\n", set, offender) ==
		PipelineDocumentStatus::Malformed
	);
	CHECK(offender == Name("resource \"colour\" colour 0 0"));
}

TEST_CASE("a malformed edit inside a named pipeline names the line", "[graph]") {
	PipelineSet set;
	Name offender;

	CHECK(
		Read("renderpipelines 1\npipeline \"main\"\nexplode\n", set, offender) ==
		PipelineDocumentStatus::Malformed
	);
	CHECK(offender == Name("explode"));
}

TEST_CASE("a pipeline line with no name is refused", "[graph]") {
	PipelineSet set;
	Name offender;

	CHECK(Read("renderpipelines 1\npipeline\n", set, offender) == PipelineDocumentStatus::Malformed);
	CHECK(Read("renderpipelines 1\npipeline \"\"\n", set, offender) == PipelineDocumentStatus::Malformed);
}

TEST_CASE("a pipeline name holding a newline cannot forge a second pipeline", "[graph]") {
	PipelineSet set;
	set.Set(Name("main\npipeline \"stolen\""), DefaultPbrDocument());

	PipelineSet reloaded;
	Name offender;
	REQUIRE(Read(Write(set), reloaded, offender) == PipelineDocumentStatus::Ok);
	CHECK(reloaded.Count() == 1);
}

TEST_CASE("a node's parameters survive a round trip", "[graph][document]") {
	// **The difference between a kind and a node.** Two `filter-tag` nodes are
	// the same kind and filter different tags; two `raster` nodes are the same
	// kind and run different shaders. A save file that lost that would lose
	// everything about a pipeline except its shape.
	PipelineDocument document;
	document.Record(Resource("colour"));

	document.Record(NodeKindEdit("filter", "filter-tag"));
	document.Record(Parameter("mask", "0x0f"));
	document.Record(Parameter("shader", "blur.frag"));
	document.Record(Touch(EditKind::Writes, "colour"));

	const std::string text = Write(document);
	INFO(text);

	PipelineDocument read;
	Name offender;
	REQUIRE(Read(text, read, offender) == PipelineDocumentStatus::Ok);

	// **Byte-identical, not merely equivalent.** A save file that reorders or
	// respells what it read is a file that shows a diff every time it is opened.
	CHECK(Write(read) == text);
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

TEST_CASE("a parameter with no node before it is refused", "[graph][document]") {
	// A `set` that configures nothing is a document built wrong rather than a
	// line to skip - the same reading `reads` takes.
	PipelineDocument document;
	document.Record(Parameter("mask", "1"));

	RenderGraph graph;
	Name offender;
	CHECK(Build(document, graph, offender) == PipelineDocumentStatus::UnknownName);
}

TEST_CASE("a parameter can carry a multi-line shader", "[graph][document]") {
	// **The quoting already escapes newlines**, which is what makes a pipeline
	// document able to carry the shader as well as the shape of a frame. A
	// shader somebody is editing has no baked form and will have a different one
	// a keystroke later - keeping it in the node is what makes the save file the
	// whole pipeline rather than a reference to files beside it.
	const std::string glsl = "#version 450\n"
							 "layout(location = 0) in vec2 inUv;\n"
							 "layout(location = 0) out vec4 outColour;\n"
							 "void main() {\n"
							 "\toutColour = vec4(inUv, 0.0, 1.0);\n"
							 "}\n";

	PipelineDocument document;
	document.Record(Resource("colour"));
	document.Record(NodeKindEdit("tint", "raster"));
	document.Record(Parameter("source", glsl));
	document.Record(Touch(EditKind::Writes, "colour"));

	const std::string text = Write(document);
	INFO(text);

	// One line per edit, whatever the shader looks like - a newline that reached
	// the file raw would make the next line of GLSL read as a document word.
	CHECK(text.find("\n#version") == std::string::npos);

	PipelineDocument read;
	Name offender;
	REQUIRE(Read(text, read, offender) == PipelineDocumentStatus::Ok);
	CHECK(Write(read) == text);

	RenderGraph graph;
	REQUIRE(Build(read, graph, offender) == PipelineDocumentStatus::Ok);

	const engine::graph::Node *node = graph.Find(engine::graph::NodeId{1});
	REQUIRE(node != nullptr);
	REQUIRE(node->Parameter(Name("source")) != nullptr);

	// Byte for byte, tabs and all: a shader that came back with its whitespace
	// rearranged would compile and diff forever.
	CHECK(*node->Parameter(Name("source")) == glsl);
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
		Name("portal-overlay"),
		Name("mirror-overlay"),
		Name("transparent"),
		Name("wormholes"),
		Name("shader-lenses"),
		Name("dof"),
		Name("god-rays"),
		Name("bloom"),
		Name("tonemap")
	};
	REQUIRE(spatial.size() >= expectedTail.size());
	CHECK(std::vector<Name>(spatial.end() - expectedTail.size(), spatial.end()) == expectedTail);
	for (uint32_t value = 1; value <= graph.ResourceCount(); ++value) {
		const auto *resource = graph.FindResourceDesc(engine::graph::ResourceId{value});
		if (resource->Name == Name("mirror-views") || resource->Name == Name("portaled") ||
			resource->Name == Name("mirrored") || resource->Name == Name("display") ||
			resource->Name == Name("wormholed") || resource->Name == Name("lens-b")) {
			CHECK(resource->Format == engine::graph::ResourceFormat::RGBA16F);
		}
	}
	CHECK(std::count(spatial.begin(), spatial.end(), Name("surface-capture")) == 1);
	CHECK(std::count(spatial.begin(), spatial.end(), Name("mirror-capture")) == 0);
	CHECK(std::count(spatial.begin(), spatial.end(), Name("portal-capture")) == 0);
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
	for (const bool apertures : {false, true})
		for (const bool lenses : {false, true})
			for (const bool overlay : {false, true})
				for (const size_t layerCount : {size_t{0}, size_t{1}, size_t{2}})
					for (const bool seam : {false, true}) {
						const auto document = engine::graph::DefaultPortalBodyDocument(
							seam, layerCount != 0, overlay, lenses, apertures, layerCount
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
						if (apertures) {
							const auto aperture = position("portal-overlay");
							const auto depth = position("opaque-depth-export");
							const auto body = position("body-compose");
							REQUIRE(aperture < compiled.PerView.size());
							REQUIRE(depth < compiled.PerView.size());
							REQUIRE(body < compiled.PerView.size());
							CHECK(aperture < depth);
							CHECK(depth < body);
							const auto *apertureNode = graph.Find(compiled.PerView[aperture]);
							const auto *depthNode = graph.Find(compiled.PerView[depth]);
							const auto *bodyNode = graph.Find(compiled.PerView[body]);
							CHECK(apertureNode->Reads[1] == depthNode->Reads[0]);
							REQUIRE(depthNode->Reads.size() == 2);
							CHECK(depthNode->Reads[1] == apertureNode->Writes[0]);
							CHECK(depthNode->ReadPorts[1] == Name("after-colour"));
							CHECK(apertureNode->Writes[0] == bodyNode->Reads[1]);
							CHECK(depthNode->Writes[0] == bodyNode->Reads[3]);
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
						} else {
							CHECK(position("portal-overlay") == compiled.PerView.size());
						}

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

TEST_CASE(
	"retained ambient graph merges room geometry before SSAO and apertures", "[graph][portal-body][ambient]"
) {
	for (const bool seam : {false, true})
		for (const bool nested : {false, true}) {
			const auto document =
				engine::graph::DefaultPortalBodyDocument(seam, true, true, true, nested, 2, true);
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
			if (nested) CHECK(position("deferred-lighting") < position("portal-overlay"));
			const auto *merged = find("ambient-merge");
			const auto *ssao = find("ssao");
			REQUIRE(merged->Writes.size() == 2);
			CHECK(ssao->Reads == merged->Writes);
			CHECK(graph.FindResourceDesc(merged->Writes[0])->Format == engine::graph::ResourceFormat::R32F);
			CHECK(
				graph.FindResourceDesc(merged->Writes[1])->Format == engine::graph::ResourceFormat::RGB10A2
			);
			const auto *room = find("room-image");
			REQUIRE(room->Writes.size() == 5);
			CHECK(
				graph.FindResourceDesc(room->Writes.back())->Format == engine::graph::ResourceFormat::RGBA32F
			);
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
		const auto base = DefaultPbrDocument();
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
			const auto document = engine::graph::DefaultPortalBodyDocument(
				seam, true, true, true, true, 2, ambientRequested, true
			);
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

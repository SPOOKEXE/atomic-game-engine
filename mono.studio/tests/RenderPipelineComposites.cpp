#include <engine/angview/Layout.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <studio/RenderPipelineGraph.hpp>
#include <utility>
#include <vector>

TEST_SUITE_ID("studio.renderpipelinecomposites")
TEST_DEPENDS("studio.renderpipelinegraph")

using namespace engine::graph;
using engine::core::Name;
namespace ang = engine::ang;

namespace {
	PipelineDocument Parse(const std::string &text) {
		PipelineDocument document;
		PipelineDocumentError error;
		const PipelineDocumentStatus read = Read("renderpipeline 4\n" + text, document, error);
		INFO(error.Reason);
		REQUIRE(read == PipelineDocumentStatus::Ok);
		return document;
	}

	std::string Expanded(const PipelineDocument &document, const PipelineSet &library = {}) {
		PipelineExpansion expansion;
		PipelineDocumentError error;
		const PipelineDocumentStatus expanded = ExpandDocument(document, &library, expansion, error);
		INFO(error.Reason);
		REQUIRE(expanded == PipelineDocumentStatus::Ok);
		return Write(expansion.Flat);
	}

	// A document on a canvas, with the set it belongs to.
	struct Canvas {
		explicit Canvas(PipelineDocument document, PipelineSet library = {})
			: Basis(std::move(document)), Catalogue(std::move(library)) {
			std::string error;
			const bool loaded = studio::LoadRenderPipelineGraph(Basis, Graph, error, Catalogue);
			INFO(error);
			REQUIRE(loaded);
			Catalogue.ShowBoundary(Graph);
		}

		PipelineDocument Save() const {
			PipelineDocument saved;
			std::string error;
			const bool ok = studio::SaveRenderPipelineGraph(Graph, Basis, saved, error, Catalogue);
			INFO(error);
			REQUIRE(ok);
			return saved;
		}

		std::string Refusal() const {
			PipelineDocument saved;
			std::string error;
			REQUIRE_FALSE(studio::SaveRenderPipelineGraph(Graph, Basis, saved, error, Catalogue));
			return error;
		}

		void Apply(const ang::Edit &edit) {
			const ang::EditResult applied = Graph.Apply(edit);
			INFO(applied.Error);
			REQUIRE(applied.Ok);
		}

		std::string Add(std::string def) {
			const std::string id = Graph.NewNodeId(def);
			Apply(ang::edit::AddNode{{.Id = id, .Def = std::move(def)}});
			return id;
		}

		// Replaces whatever the input was wired to.
		void Wire(const std::string &from, const char *output, const std::string &to, const char *input) {
			for (const ang::Link &link : std::vector(Graph.Links().begin(), Graph.Links().end()))
				if (link.ToNode == to && link.ToPort == input) Apply(ang::edit::RemoveLink{link});
			const ang::Link link{from, output, to, input};
			const ang::LinkVerdict verdict = ang::CheckNewLink(Graph, Catalogue.Types(), link);
			INFO(verdict.Reason);
			REQUIRE(verdict.Ok);
			Apply(ang::edit::AddLink{link});
		}

		PipelineDocument Basis;
		studio::RenderPipelineCatalogue Catalogue;
		ang::Graph Graph;
	};

	std::vector<std::string> NodeOrder(const PipelineDocument &document) {
		std::vector<std::string> names;
		for (const Edit &edit : document.Edits())
			if (edit.Kind == EditKind::AddNode) names.emplace_back(edit.Name.Text());
		return names;
	}

	size_t At(const std::vector<std::string> &names, std::string_view name) {
		return static_cast<size_t>(std::find(names.begin(), names.end(), name) - names.begin());
	}

	void Builds(const PipelineDocument &document, const PipelineSet &library = {}) {
		RenderGraph graph;
		PipelineDocumentError error;
		const PipelineDocumentStatus built = Build(document, &library, graph, error);
		INFO(error.Reason);
		CHECK(built == PipelineDocumentStatus::Ok);
	}
}

TEST_CASE("a canvas nobody touched gives its document back", "[studio][pipeline]") {
	const auto same = [](const PipelineDocument &document) {
		CHECK(Write(Canvas(document).Save()) == Write(document));
	};
	SECTION("the frames the engine ships") {
		same(DefaultPbrDocument());
		same(DefaultPbrDataCaptureDocument());
		same(DefaultPortalBodyDocument(true, true, true, true, 2, true, true));
		same(DefaultPbrTierBDocument());
		same(DefaultForwardTierCDocument());
		for (const Name name : BuiltinFrames())
			same(*BuiltinFrame(name));
		same(FlatDocument(DefaultPbrDocument()));
	}
	SECTION("the subgraphs the engine ships") {
		for (const Name name : BuiltinSubgraphs()) {
			INFO(name.Text());
			same(*BuiltinSubgraph(name));
		}
	}
	SECTION("settings, switches and places for a composite and the nodes inside it") {
		std::string text = Write(DefaultPbrDocument());
		text += "set \"precision\" \"float16\" \"deferred-lighting\"\n"
				"enable \"depth-peel\" yes\n"
				"enable \"translucency\" no\n"
				"move \"lighting\" 320 40\n"
				"move \"bloom\" 10 20\n"
				"comment \"post\" \"lenses and tone\"\n";
		same(Parse(text.substr(text.find('\n') + 1)));
	}
}

TEST_CASE("the default profile opens as its composites", "[studio][pipeline]") {
	const Canvas canvas(DefaultPbrDocument());
	CHECK(canvas.Graph.Nodes().size() == NodeOrder(DefaultPbrDocument()).size());
	const ang::NodeInstance *lighting = canvas.Graph.FindNode("lighting");
	REQUIRE(lighting != nullptr);
	CHECK(lighting->Def == "render.graph.engine.lighting");
	const auto wired = [&](const char *from, const char *output, const char *to, const char *input) {
		const std::span<const ang::Link> links = canvas.Graph.Links();
		return std::find(links.begin(), links.end(), ang::Link{from, output, to, input}) != links.end();
	};
	CHECK(wired("geometry", "albedo", "lighting", "albedo"));
	// Water draws over the lit scene and its depth, and what follows reads those.
	CHECK(wired("lighting", "lit", "water", "lit"));
	CHECK(wired("water", "lit", "atmosphere", "colour"));
	CHECK(wired("water", "linear-depth", "post", "linear-depth"));
	CHECK(wired("post", "result", "adornments", "colour"));
	CHECK(wired("adornments", "colour", "output", "colour"));
}

TEST_CASE("nodes nobody placed stand clear of each other", "[studio][pipeline]") {
	const Canvas canvas(DefaultPbrDocument());
	const engine::angview::LayoutHooks pictures{
		.Title = {},
		.Image = [&](const ang::NodeInstance &node) {
			const auto type = canvas.Catalogue.TypeOf(node);
			const bool image = !studio::RenderPipelinePreviewPort(type.Outputs).empty();
			return engine::angview::NodeImage{.Handle = image ? 1u : 0u, .Aspect = 1.0f};
		},
	};
	engine::angview::Layout layout;
	layout.Build(canvas.Graph, canvas.Catalogue.Types(), studio::RenderPipelineTheme(), pictures);
	const auto &nodes = layout.Nodes();
	REQUIRE(nodes.size() > 1);
	for (size_t first = 0; first < nodes.size(); first++)
		for (size_t second = first + 1; second < nodes.size(); second++) {
			INFO(nodes[first].Id << " and " << nodes[second].Id);
			CHECK_FALSE(nodes[first].Bounds.Overlaps(nodes[second].Bounds));
		}
}

TEST_CASE("a canvas change is written where the document says it", "[studio][pipeline]") {
	Canvas canvas(DefaultPbrDocument());

	SECTION("switching a composite off adds one line") {
		canvas.Apply(ang::edit::SetParam{"translucency", "enabled", ang::Value(false)});
		CHECK(Write(canvas.Save()) == Write(DefaultPbrDocument()) + "enable \"translucency\" no\n");
	}

	SECTION("a pass wired between two composites runs between them") {
		const std::string grade = canvas.Add("render.pass.bloom");
		canvas.Wire("translucency", "result", grade, "source");
		canvas.Wire(grade, "bloom", "post", "colour");
		const PipelineDocument saved = canvas.Save();
		// The composite's own bloom keeps its name, so the new pass takes another.
		const std::vector<std::string> order = NodeOrder(saved);
		CHECK(At(order, "bloom.2") == At(order, "translucency") + 1);
		CHECK(At(order, "post") == At(order, "bloom.2") + 1);
		Builds(saved);
		CHECK(Write(Canvas(saved).Save()) == Write(saved));
	}

	SECTION("a second use of a subgraph names its nodes under itself") {
		const std::string second = canvas.Add("render.graph.engine.image");
		canvas.Wire("translucency", "result", second, "colour");
		canvas.Wire("geometry", "linear-depth", second, "linear-depth");
		canvas.Wire(second, "result", "adornments", "colour");
		// Water has drawn over the G-buffer's depth by then.
		CHECK(canvas.Refusal().find("read the changed image instead") != std::string::npos);
		canvas.Wire("water", "linear-depth", second, "linear-depth");
		const PipelineDocument saved = canvas.Save();
		Builds(saved);
		CHECK(Expanded(saved).find("image/tonemap") != std::string::npos);
		// The adornments draw over the picture in place, so what makes it goes first.
		const std::vector<std::string> order = NodeOrder(saved);
		CHECK(At(order, "image") < At(order, "adornments"));
	}

	SECTION("removing a composite removes what aimed at the nodes inside it") {
		std::string text = Write(DefaultPbrDocument());
		text +=
			"set \"precision\" \"float16\" \"bloom\"\nset \"precision\" \"float16\" \"deferred-lighting\"\n";
		Canvas aimed(Parse(text.substr(text.find('\n') + 1)));
		aimed.Wire("translucency", "result", "output", "colour");
		aimed.Apply(ang::edit::RemoveNode{"post"});
		const std::string saved = Write(aimed.Save());
		CHECK(saved.find("\"bloom\"") == std::string::npos);
		CHECK(saved.find("set \"precision\" \"float16\" \"deferred-lighting\"") != std::string::npos);
		Builds(aimed.Save());
	}

	SECTION("a wire a pass changes in place cannot also be read from before it") {
		const std::string text = "resource \"image\" colour RGBA16F\n"
								 "node \"first\" \"dof\" view\n"
								 "writes \"image\" \"colour\"\n"
								 "node \"second\" \"fog\" view\n"
								 "reads \"image\" \"colour\"\n"
								 "writes \"image\" \"colour\"\n"
								 "node \"third\" \"tonemap\" view\n"
								 "reads \"image\" \"colour\"\n"
								 "writes \"shown\" \"colour\"\n";
		Canvas chain(Parse(text));
		CHECK(Write(chain.Save()) == "renderpipeline 4\n" + text);
		// Reading the first write is still possible, by running before the second.
		chain.Wire("first", "colour", "third", "colour");
		const std::vector<std::string> order = NodeOrder(chain.Save());
		CHECK(At(order, "third") < At(order, "second"));
	}
}

TEST_CASE("a subgraph is edited through its boundary nodes", "[studio][pipeline]") {
	const Name post("engine.image");
	Canvas canvas(*BuiltinSubgraph(post));
	REQUIRE(canvas.Graph.FindNode(studio::RENDER_INPUTS) != nullptr);
	REQUIRE(canvas.Graph.FindNode(studio::RENDER_OUTPUTS) != nullptr);
	const auto edit = [&](const char *side, auto change) {
		std::vector<studio::RenderPipelineBoundaryPort> ports =
			studio::RenderBoundaryPorts(*canvas.Graph.FindNode(side));
		change(ports);
		canvas.Apply(studio::SetRenderBoundaryPorts(side, ports));
		canvas.Catalogue.ShowBoundary(canvas.Graph);
	};
	// The default frame with the edited subgraph in its set.
	const auto inFrame = [&](const PipelineDocument &subgraph) {
		PipelineSet set;
		set.Set(post, subgraph);
		return std::pair{DefaultPbrDocument(), set};
	};

	SECTION("a change inside changes every frame that uses it") {
		canvas.Apply(ang::edit::SetParam{"bloom", "enabled", ang::Value(false)});
		canvas.Apply(ang::edit::SetParam{"god-rays", "precision", ang::Value("float16")});
		const auto [frame, set] = inFrame(canvas.Save());
		const std::string flat = Expanded(frame, set);
		CHECK(flat != Expanded(frame));
		CHECK(flat.find("enable \"bloom\" no") != std::string::npos);
	}

	SECTION("an output takes the resource wired into it") {
		canvas.Wire("bloom", "bloom", studio::RENDER_OUTPUTS, "result");
		const PipelineDocument saved = canvas.Save();
		std::vector<BoundaryPort> ports = BoundaryOf(saved);
		REQUIRE(ports.size() == BoundaryOf(*BuiltinSubgraph(post)).size());
		CHECK(ports.back().Name == Name("result"));
		const Canvas reopened(saved);
		const std::span<const ang::Link> links = reopened.Graph.Links();
		CHECK(
			std::find(
				links.begin(), links.end(), ang::Link{"bloom", "bloom", studio::RENDER_OUTPUTS, "result"}
			) != links.end()
		);
		// Tone mapping still writes an image, under a name of its own.
		CHECK(Write(saved).find("writes \"tonemap.colour\" \"colour\"") != std::string::npos);
	}

	SECTION("ports are added, renamed and removed") {
		edit(studio::RENDER_INPUTS, [](auto &ports) {
			ports.push_back(
				{.Name = Name("mask"),
				 .Kind = ResourceKind::Colour,
				 .Format = ResourceFormat::R8,
				 .Optional = true}
			);
			for (auto &port : ports)
				if (port.Name == Name("linear-depth")) port.Name = Name("distance");
		});
		// Links name ports, so a rename carries them over.
		for (const ang::Link &link : std::vector(canvas.Graph.Links().begin(), canvas.Graph.Links().end()))
			if (link.FromNode == studio::RENDER_INPUTS && link.FromPort == "linear-depth") {
				canvas.Apply(ang::edit::RemoveLink{link});
				canvas.Apply(ang::edit::AddLink{{link.FromNode, "distance", link.ToNode, link.ToPort}});
			}
		edit(studio::RENDER_OUTPUTS, [](auto &ports) { ports.push_back({.Name = Name("glow")}); });
		canvas.Wire("bloom", "bloom", studio::RENDER_OUTPUTS, "glow");
		const PipelineDocument saved = canvas.Save();
		const std::string text = Write(saved);
		CHECK(text.find("input \"mask\" optional") != std::string::npos);
		CHECK(text.find("resource \"mask\" colour R8") != std::string::npos);
		CHECK(text.find("\"linear-depth\"") == std::string::npos);
		CHECK(text.find("reads \"distance\" \"depth\"") != std::string::npos);
		const std::vector<BoundaryPort> ports = BoundaryOf(saved);
		const auto has = [&](const char *name, PortDirection side) {
			return std::any_of(ports.begin(), ports.end(), [&](const BoundaryPort &port) {
				return port.Name == Name(name) && port.Direction == side;
			});
		};
		CHECK(has("mask", PortDirection::Input));
		CHECK(has("distance", PortDirection::Input));
		CHECK(has("glow", PortDirection::Output));
		CHECK(has("result", PortDirection::Output));
	}

	SECTION("one image cannot leave under two names") {
		edit(studio::RENDER_OUTPUTS, [](auto &ports) { ports.push_back({.Name = Name("copy")}); });
		canvas.Wire("tonemap", "colour", studio::RENDER_OUTPUTS, "copy");
		CHECK(canvas.Refusal().find("\"copy\"") != std::string::npos);
	}
}

// A frame as ordered layers: what the default one has, what an effect put into one
// is wired to, and which changes of layer cannot run.

#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.graph.framelayers")
TEST_DEPENDS("engine.graph.subgraphassets")

namespace {
	using namespace engine;
	using namespace engine::graph;
	using core::Name;
	using Status = PipelineDocumentStatus;

	PipelineDocument Parse(const std::string &body) {
		PipelineDocument document;
		PipelineDocumentError error;
		const Status read = Read("renderpipeline 4\n" + body, document, error);
		INFO(error.Reason);
		REQUIRE(read == Status::Ok);
		return document;
	}

	// A picture that needs the depth, and one that needs nothing else.
	PipelineSet Library() {
		PipelineSet set;
		set.Set(Name("my.glow"), Parse(R"(resource "picture" colour RGBA16F
resource "linear-depth" colour R32F
input "picture"
input "linear-depth"
output "glowing"
node "rays" "god-rays" view
reads "picture" "colour"
reads "linear-depth" "depth"
writes "glowing" "colour"
)"));
		return set;
	}

	struct Flat {
		std::vector<std::string> Order;
		RenderGraph Graph;

		explicit Flat(const PipelineDocument &document, const PipelineSet &library = {}) {
			PipelineDocumentError error;
			const Status built = Build(document, &library, Graph, error);
			INFO(error.Reason);
			REQUIRE(built == Status::Ok);
			for (uint32_t index = 1; index <= Graph.Count(); ++index)
				Order.emplace_back(Graph.Find({index})->Name.Text());
		}

		const Node &At(std::string_view name) const {
			for (uint32_t index = 1; index <= Graph.Count(); ++index)
				if (Graph.Find({index})->Name.Text() == name) return *Graph.Find({index});
			FAIL("no node " << name);
			return *Graph.Find({1});
		}
		std::string Port(std::string_view node, std::string_view port, bool read) const {
			const Node &held = At(node);
			const auto &names = read ? held.ReadPorts : held.WritePorts;
			const auto &ids = read ? held.Reads : held.Writes;
			for (size_t index = 0; index < ids.size(); ++index)
				if (names[index].Text() == port)
					return std::string(Graph.FindResourceDesc(ids[index])->Name.Text());
			return {};
		}
		std::string In(std::string_view node, std::string_view port = "colour") const {
			return Port(node, port, true);
		}
		std::string Out(std::string_view node, std::string_view port = "colour") const {
			return Port(node, port, false);
		}
		size_t Place(std::string_view name) const {
			return static_cast<size_t>(std::find(Order.begin(), Order.end(), name) - Order.begin());
		}
	};

	std::string Refusal(const PipelineDocument &document, const PipelineSet &library = {}) {
		RenderGraph graph;
		PipelineDocumentError error;
		CHECK(Build(document, &library, graph, error) == Status::BadLayer);
		return error.Reason;
	}

	bool Has(const std::string &text, std::string_view part) {
		return text.find(part) != std::string::npos;
	}

	std::vector<std::string> Names(const PipelineDocument &document) {
		std::vector<std::string> names;
		for (const FrameLayer &layer : LayersOf(document))
			names.emplace_back(layer.Name.Text());
		return names;
	}

	PipelineDocument With(const PipelineDocument &base, const PipelineSet &set, EffectPlace place) {
		PipelineDocument document = base;
		std::string error;
		const bool added = AddEffect(document, &set, place, Name("my.glow"), error);
		INFO(error);
		REQUIRE(added);
		return document;
	}
}

TEST_CASE("the default frame is seven layers that change nothing it draws", "[graph][layers]") {
	const PipelineDocument frame = DefaultPbrDocument();
	CHECK(
		Names(frame) ==
		std::vector<std::string>{
			"prepare", "world-opaque", "background", "world-transparent", "post", "world-overlay", "interface"
		}
	);
	const std::vector<FrameLayer> layers = LayersOf(frame);
	// Each takes what the one before it makes, and the picture ends in the window.
	for (size_t index = 2; index < layers.size(); ++index)
		CHECK(layers[index].Takes == layers[index - 1].Makes);
	CHECK(layers.back().Makes == Name("composed-image"));
	CHECK(LayerOf(frame, Name("geometry")) == Name("world-opaque"));
	CHECK(LayerOf(frame, Name("adornments")) == Name("world-overlay"));

	PipelineDocument plain;
	for (const Edit &edit : frame.Edits())
		if (edit.Kind != EditKind::Layer) plain.Record(edit);
	PipelineExpansion layered, unlayered;
	PipelineDocumentError error;
	REQUIRE(ExpandDocument(frame, nullptr, layered, error) == Status::Ok);
	REQUIRE(ExpandDocument(plain, nullptr, unlayered, error) == Status::Ok);
	CHECK(Write(layered.Flat) == Write(unlayered.Flat));
	// A frame saved before layers existed gets the same ones back, once.
	CHECK(StateDefaultLayers(plain));
	CHECK(plain.Edits().size() == frame.Edits().size());
	CHECK(Write(plain) == Write(frame));
	CHECK_FALSE(StateDefaultLayers(plain));

	// The text keeps what a line says, and says what is wrong with one that is not.
	PipelineDocument changed = frame;
	std::string why;
	REQUIRE(HideLayer(changed, Name("background"), true, why));
	REQUIRE(CloseLayer(changed, Name("prepare"), true, why));
	const std::string text = Write(changed);
	CHECK(Has(text, "layer \"background\" \"lit\" \"volume-lit\" hidden\n"));
	CHECK(Has(text, "layer \"prepare\" closed\n"));
	PipelineDocument again;
	REQUIRE(Read(text, again, error) == Status::Ok);
	CHECK(again.Edits().size() == changed.Edits().size());
	CHECK(Write(again) == text);
	for (const char *line :
		 {"layer \"a\" \"only-one\"", "layer \"a\" shut", "at \"post\" above", "at \"post\" before"})
		CHECK(Read(std::string("renderpipeline 4\n") + line + "\n", again, error) == Status::Malformed);

	// Showing a layer closed is the canvas's business, so the frame is the same one.
	PipelineDocument closed = frame;
	REQUIRE(CloseLayer(closed, Name("post"), true, why));
	CHECK(RevisionOf(closed, nullptr) == RevisionOf(frame, nullptr));
}

TEST_CASE("an effect is put at a point of a layer without a wire", "[graph][layers]") {
	const PipelineSet set = Library();
	const PipelineDocument frame = DefaultPbrDocument();
	const Flat before(frame);
	const auto place = [](const char *layer, LayerPoint point, const char *anchor = "") {
		return EffectPlace{Name("glow"), Name(layer), point, Name(anchor)};
	};
	const std::string rays = "rays";

	SECTION("at the start of a layer it draws on what the layer takes") {
		const Flat flat(With(frame, set, place("post", LayerPoint::Start)), set);
		REQUIRE(flat.Order.size() == before.Order.size() + 1);
		CHECK(flat.Place(rays) == flat.Place("shader-lenses") - 1);
		CHECK(flat.In(rays) == "wormholed");
		CHECK(flat.In(rays, "depth") == "linear-depth");
		CHECK(flat.In("shader-lenses") == flat.Out(rays));
		CHECK(flat.Out("tonemap") == "tonemapped");
	}
	SECTION("at the end it draws on what the layer makes, and what follows takes it") {
		const Flat flat(With(frame, set, place("world-opaque", LayerPoint::End)), set);
		// Water is the last of the solid world, so an effect here draws over it.
		CHECK(flat.Place(rays) == flat.Place("water-surface") + 1);
		CHECK(flat.In(rays) == "lit");
		CHECK(flat.In("sky") == flat.Out(rays));
		// Passes of the layer itself still draw in place on the image before it.
		CHECK(flat.Out("lighting-passes") == "lit");
	}
	SECTION("beside a node inside a composite") {
		const Flat flat(With(frame, set, place("post", LayerPoint::Before, "tonemap")), set);
		CHECK(flat.Place(rays) == flat.Place("tonemap") - 1);
		CHECK(flat.In(rays) == "god-rays");
		CHECK(flat.In("tonemap") == flat.Out(rays));
		// Bloom ran earlier and keeps the picture it had.
		CHECK(flat.In("bloom", "source") == "god-rays");
		const Flat after(With(frame, set, place("post", LayerPoint::After, "dof")), set);
		CHECK(after.In(rays) == "dof");
		CHECK(after.In("god-rays") == after.Out(rays));
	}
	SECTION("several at one point run in the order they were added") {
		PipelineDocument two = With(frame, set, place("post", LayerPoint::End));
		two = With(two, set, {Name("second"), Name("post"), LayerPoint::End, {}});
		const Flat flat(two, set);
		const std::string next = "second/rays";
		CHECK(flat.Place(next) == flat.Place(rays) + 1);
		CHECK(flat.In(rays) == "tonemapped");
		CHECK(flat.In(next) == flat.Out(rays));
		CHECK(flat.In("adornments") == flat.Out(next));
		CHECK(flat.Out("adornments") == flat.Out(next));
		CHECK(flat.In("present", "image") == flat.Out(next));

		// One that is off hands the picture on, and the other still draws.
		two.Record({.Kind = EditKind::Enable, .Name = Name("glow"), .Enabled = false});
		const Flat off(two, set);
		CHECK_FALSE(off.At(rays).Enabled);
		CHECK(off.In(next) == "tonemapped");

		// Moving one is one line, and so is taking its layer away.
		std::string error;
		REQUIRE(MoveEffect(two, {Name("second"), Name("background"), LayerPoint::Start, {}}, error));
		CHECK(Flat(two, set).In(next) == "lit");
		CHECK(LayerOf(two, Name("second")) == Name("background"));
	}
	SECTION("a pass of the document is an effect as well as a subgraph is") {
		PipelineDocument document = frame;
		const PipelineDocument haze = Parse(R"(node "haze" "god-rays" view
reads "linear-depth" "depth"
at "world-transparent" after "transparent"
)");
		for (const Edit &edit : haze.Edits())
			document.Record(edit);
		const Flat flat(document);
		CHECK(flat.Place("haze") == flat.Place("transparent") + 1);
		CHECK(flat.In("haze") == "display");
		CHECK(flat.In("highlights") == flat.Out("haze"));
	}
	SECTION("a place that is not there is refused by name") {
		const auto refused = [&](const EffectPlace &at) {
			PipelineDocument document = With(frame, set, place("post", LayerPoint::End));
			std::string error;
			REQUIRE(MoveEffect(document, at, error));
			return Refusal(document, set);
		};
		const std::string anchor = refused(place("post", LayerPoint::Before, "fog"));
		CHECK(Has(anchor, "\"fog\""));
		CHECK(Has(anchor, "\"tonemap\""));
		CHECK(Has(refused(place("prepare", LayerPoint::End)), "no image reaches"));
		// What can be named, with one there already that cannot stand where it is.
		PipelineDocument lost = With(frame, set, place("post", LayerPoint::Before, "fog"));
		const std::vector<Name> anchors = LayerAnchors(lost, &set, Name("post"), LayerPoint::Before);
		CHECK(std::count(anchors.begin(), anchors.end(), Name("tonemap")) == 1);
		CHECK(std::count(anchors.begin(), anchors.end(), Name("rays")) == 0);
		const std::vector<Name> opaque = LayerAnchors(frame, &set, Name("world-opaque"), LayerPoint::After);
		CHECK(std::count(opaque.begin(), opaque.end(), Name("deferred-lighting")) == 1);
		CHECK(std::count(opaque.begin(), opaque.end(), Name("ssao")) == 0);
		CHECK(LayerAnchors(frame, &set, Name("prepare"), LayerPoint::Before).empty());
		PipelineDocument document = With(frame, set, place("post", LayerPoint::End));
		std::string error;
		CHECK_FALSE(MoveEffect(document, place("nowhere", LayerPoint::End), error));
		CHECK_FALSE(MoveEffect(document, {Name("post"), Name("post"), LayerPoint::End, {}}, error));
		CHECK_FALSE(AddEffect(document, &set, place("post", LayerPoint::End), Name("my.glow"), error));
		CHECK(Has(error, "there already"));
		CHECK_FALSE(AddEffect(
			document, &set, {Name("other"), Name("post"), LayerPoint::End, {}}, Name("my.missing"), error
		));
		// Shared work makes no picture.
		REQUIRE(AddEffect(
			document, &set, {Name("other"), Name("post"), LayerPoint::End, {}}, Name("engine.scene"), error
		));
		CHECK(Has(Refusal(document, set), "no free image"));
	}
}

TEST_CASE("layers are hidden and moved where the frame can still run", "[graph][layers]") {
	const PipelineSet set = Library();
	const PipelineDocument frame = DefaultPbrDocument();
	std::string error;
	const auto hidden = [&](const char *name, const PipelineDocument &from) {
		PipelineDocument document = from;
		REQUIRE(HideLayer(document, Name(name), true, error));
		return document;
	};

	SECTION("a hidden layer hands on the picture it was given") {
		const Flat flat(hidden("background", frame));
		CHECK_FALSE(flat.At("sky").Enabled);
		CHECK_FALSE(flat.At("fog").Enabled);
		CHECK(flat.In("mirror-overlay") == "lit");
		const Flat both(hidden("world-transparent", hidden("background", frame)));
		CHECK(both.In("shader-lenses") == "lit");
		const Flat plain(hidden("post", frame));
		CHECK(plain.In("adornments") == "wormholed");
		CHECK(plain.Out("adornments") == "wormholed");
		CHECK(plain.In("present", "image") == "wormholed");
		CHECK_FALSE(Flat(hidden("world-overlay", frame)).At("adornments").Enabled);

		// Its effects go with it.
		const Flat effect(
			hidden("post", With(frame, set, {Name("glow"), Name("post"), LayerPoint::Start, {}})), set
		);
		CHECK_FALSE(effect.At("rays").Enabled);
		CHECK(effect.In("present", "image") == "wormholed");
	}
	SECTION("one that others need cannot be hidden, and says who needs it") {
		const std::string reason = Refusal(hidden("world-opaque", frame));
		CHECK(Has(reason, "\"world-opaque\" cannot be hidden"));
		CHECK(Has(reason, "\"atmosphere\""));
		CHECK(Has(Refusal(hidden("prepare", frame)), "\"prepare\" cannot be hidden"));
	}
	SECTION("a moved layer draws on the picture that reaches it there") {
		PipelineDocument fogged = frame;
		REQUIRE(MoveLayer(fogged, Name("background"), 3, error));
		CHECK(Names(fogged)[3] == "background");
		const Flat flat(fogged);
		CHECK(flat.Place("sky") > flat.Place("wormholes"));
		CHECK(flat.In("mirror-overlay") == "lit");
		CHECK(flat.In("sky") == "wormholed");
		CHECK(flat.In("shader-lenses") == "volume-lit");
		// And back again is the document it was.
		REQUIRE(MoveLayer(fogged, Name("background"), 2, error));
		CHECK(Write(fogged) == Write(frame));
	}
	SECTION("an order that cannot run names both layers") {
		PipelineDocument early = frame;
		REQUIRE(MoveLayer(early, Name("prepare"), 1, error));
		const std::string reason = Refusal(early);
		CHECK(Has(reason, "\"world-opaque\" cannot come before"));
		CHECK(Has(reason, "\"prepare\""));
		PipelineDocument late = frame;
		REQUIRE(MoveLayer(late, Name("world-opaque"), 2, error));
		CHECK(Has(Refusal(late), "\"world-opaque\" starts the picture"));
		CHECK(Has(Refusal(late), "\"background\""));
	}
	SECTION("a layer whose nodes were deleted hands on the picture") {
		PipelineDocument emptied;
		bool skipping = false;
		for (const Edit &edit : frame.Edits()) {
			if (edit.Kind == EditKind::AddNode || edit.Kind == EditKind::Layer)
				skipping = edit.Kind == EditKind::AddNode && edit.Name == Name("atmosphere");
			if (!skipping) emptied.Record(edit);
		}
		CHECK(Flat(emptied).In("mirror-overlay") == "lit");
	}
	SECTION("a layer of one's own holds effects") {
		PipelineDocument document = frame;
		REQUIRE(AddLayer(document, Name("mood"), 4, error));
		CHECK_FALSE(AddLayer(document, Name("mood"), 4, error));
		CHECK(Names(document)[4] == "mood");
		CHECK(Flat(document).Order == Flat(frame).Order);
		document = With(document, set, {Name("glow"), Name("mood"), LayerPoint::End, {}});
		const Flat flat(document, set);
		CHECK(flat.In("rays") == "wormholed");
		CHECK(flat.In("shader-lenses") == flat.Out("rays"));
		CHECK_FALSE(RemoveLayer(document, Name("mood"), error));
		CHECK(Has(error, "\"glow\""));
		const Flat off(hidden("mood", document), set);
		CHECK_FALSE(off.At("rays").Enabled);
		CHECK(off.In("shader-lenses") == "wormholed");

		PipelineDocument empty = frame;
		REQUIRE(AddLayer(empty, Name("mood"), 99, error));
		REQUIRE(RemoveLayer(empty, Name("mood"), error));
		CHECK(Write(empty) == Write(frame));
	}
	SECTION("a subgraph has none, and a frame names each once") {
		PipelineDocument part = *set.Find(Name("my.glow"));
		part.Record({.Kind = EditKind::Layer, .Name = Name("inner")});
		PipelineSet with = set;
		with.Set(Name("my.glow"), part);
		CHECK(Has(
			Refusal(With(frame, set, {Name("glow"), Name("post"), LayerPoint::End, {}}), with), "no layers"
		));
		PipelineDocument twice = frame;
		twice.Record({.Kind = EditKind::Layer, .Name = Name("post")});
		CHECK(Has(Refusal(twice), "twice"));
	}
}

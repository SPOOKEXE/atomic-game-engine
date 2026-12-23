#include "RenderPipelineWorkspace.hpp"

#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

TEST_SUITE_ID("studio.renderpipelineworkspace")
TEST_DEPENDS("studio.renderpipelinecomposites")

using namespace engine::graph;
using engine::core::Name;
namespace ang = engine::ang;
using studio::RenderPipelineBoundaryPort;
using studio::RenderPipelineWorkspace;

namespace {
	const Name FRAME("Default PBR");
	const Name POST("engine.image");

	// Stands in for the renderer: a frame has to build, a subgraph to expand.
	bool Admit(const PipelineDocument &document, const PipelineSet &set, std::string &error) {
		RenderGraph graph;
		PipelineDocumentError refused;
		const PipelineDocumentStatus status = IsSubgraph(document)
												  ? ReplayDocument(document, &set, graph, refused)
												  : Build(document, &set, graph, refused);
		error = refused.Reason;
		return status == PipelineDocumentStatus::Ok;
	}

	struct Panel {
		Panel() {
			Profiles.Set(FRAME, DefaultPbrDocument());
			REQUIRE(Work.Open(Profiles, FRAME));
		}

		RenderPipelineWorkspace::SaveResult Save() {
			return Work.Save(Profiles, Admit);
		}

		void Saves() {
			const bool saved = Save() == RenderPipelineWorkspace::SaveResult::Saved;
			INFO(Work.Status);
			REQUIRE(saved);
		}

		void Set(const char *node, const char *param, ang::Value value) {
			REQUIRE(Work.Apply(ang::edit::SetParam{node, param, std::move(value)}));
		}

		void Makes(std::vector<std::string> nodes, const char *name) {
			const bool made = Work.MakeSubsystem(nodes, Name(name));
			INFO(Work.Status);
			REQUIRE(made);
		}

		std::string Text(Name name) const {
			const PipelineDocument *document = Profiles.Find(name);
			return document == nullptr ? std::string() : Write(*document);
		}

		PipelineSet Profiles;
		RenderPipelineWorkspace Work;
	};

	// The nodes of a frame with what they read and write, by name and in order.
	std::string Frame(const PipelineDocument &document, const PipelineSet &set) {
		RenderGraph graph;
		PipelineDocumentError refused;
		const PipelineDocumentStatus status = ReplayDocument(document, &set, graph, refused);
		INFO(refused.Reason);
		REQUIRE(status == PipelineDocumentStatus::Ok);
		std::string text;
		for (uint32_t value = 1; value <= graph.Count(); value++) {
			const Node &node = *graph.Find(NodeId{value});
			text += std::string(node.Name.Text()) + (node.Enabled ? "" : " off") + '\n';
			const auto list = [&](const auto &resources, const auto &ports) {
				for (size_t slot = 0; slot < resources.size(); slot++) {
					const ResourceDesc &resource = *graph.FindResourceDesc(resources[slot]);
					text += "  " + std::string(ports[slot].Text()) + ' ' + std::string(resource.Name.Text()) +
							' ' + Describe(resource.Format) + ' ' + std::to_string(resource.Divisor) +
							(resource.External ? " external" : "") + '\n';
				}
			};
			list(node.Reads, node.ReadPorts);
			list(node.Writes, node.WritePorts);
		}
		return text;
	}
}

TEST_CASE("editing a built-in subgraph copies it into the set", "[studio][pipeline]") {
	Panel panel;
	const std::string frame = panel.Text(FRAME);
	const std::string flat = Frame(DefaultPbrDocument(), panel.Profiles);

	REQUIRE(panel.Work.Enter("post"));
	CHECK(panel.Work.Shown() == POST);
	CHECK(panel.Work.ShowsBuiltin());
	// Looking does not copy.
	CHECK(panel.Save() == RenderPipelineWorkspace::SaveResult::Unchanged);
	CHECK(panel.Profiles.Find(POST) == nullptr);

	panel.Set("god-rays", "precision", ang::Value("float32"));
	panel.Saves();
	CHECK(panel.Work.Status.find("copied the built-in \"engine.image\"") != std::string::npos);
	CHECK(panel.Work.ShowsCopy());
	// The canvas still knows every node it shows.
	for (const ang::NodeInstance &node : panel.Work.Canvas().Nodes())
		CHECK(panel.Work.Catalogue().Types().FindNode(node.Def) != nullptr);
	REQUIRE(panel.Profiles.Find(POST) != nullptr);
	CHECK(Frame(DefaultPbrDocument(), panel.Profiles) != flat);
	CHECK(panel.Text(FRAME) == frame);

	SECTION("undoing the edit gives the built-in back") {
		REQUIRE(panel.Work.Undo());
		panel.Saves();
		CHECK(panel.Profiles.Find(POST) == nullptr);
		CHECK(Frame(DefaultPbrDocument(), panel.Profiles) == flat);
	}
	SECTION("removing the copy from the set shows the built-in again") {
		panel.Profiles.Remove(POST);
		CHECK(panel.Work.Follow(panel.Profiles));
		CHECK(panel.Work.Shown() == POST);
		CHECK(panel.Work.ShowsBuiltin());
		CHECK_FALSE(panel.Work.CanUndo());
	}
	SECTION("going back shows the frame with its own undo steps") {
		panel.Work.Leave(0);
		CHECK(panel.Work.Shown() == FRAME);
		CHECK(panel.Work.Path().size() == 1);
	}
}

TEST_CASE("a refused edit stays on the canvas and out of the set", "[studio][pipeline]") {
	Panel panel;
	const uint64_t before = panel.Profiles.Revision();
	const auto renderer = [](const PipelineDocument &document, const PipelineSet &set, std::string &error) {
		if (!Admit(document, set, error)) return false;
		PipelineExpansion expansion;
		PipelineDocumentError refused;
		ExpandDocument(document, &set, expansion, refused);
		if (IsSubgraph(document) || Write(expansion.Flat).find("\"precision\"") == std::string::npos)
			return true;
		error = "this device cannot draw that";
		return false;
	};
	REQUIRE(panel.Work.Enter("post"));
	panel.Set("god-rays", "precision", ang::Value("float16"));
	CHECK(panel.Work.Save(panel.Profiles, renderer) == RenderPipelineWorkspace::SaveResult::Refused);
	CHECK(panel.Work.Status == "\"Default PBR\": this device cannot draw that");
	CHECK(panel.Work.Refused());
	CHECK(panel.Profiles.Revision() == before);

	// The edit waits through navigation and goes in with the one that makes it fit.
	panel.Work.Leave(0);
	REQUIRE(panel.Work.Enter("post"));
	CHECK(
		studio::RenderPipelineParam(*panel.Work.Canvas().FindNode("god-rays"), "precision") ==
		ang::Value("float16")
	);
	panel.Saves();
	CHECK(panel.Text(POST).find("set \"precision\" \"float16\"") != std::string::npos);
}

TEST_CASE("a boundary edit reaches every composite that uses it", "[studio][pipeline]") {
	Panel panel;
	const std::string frame = panel.Text(FRAME);
	REQUIRE(panel.Work.Enter("post"));

	SECTION("a rename") {
		studio::RenderPipelineBoundaryPort port;
		for (const auto &held : panel.Work.Ports(true))
			if (held.Name == Name("colour")) port = held;
		port.Name = Name("hdr");
		REQUIRE(panel.Work.ChangePort(true, Name("colour"), port));
		panel.Saves();
		CHECK(panel.Text(FRAME).find("reads \"wormholed\" \"hdr\"") != std::string::npos);
		CHECK_FALSE(panel.Work.ChangePort(true, Name("hdr"), {.Name = Name("linear-depth")}));

		REQUIRE(panel.Work.Undo());
		panel.Saves();
		CHECK(panel.Text(FRAME) == frame);
		CHECK(panel.Profiles.Find(POST) == nullptr);
	}
	SECTION("a new input waits for the composite that has to bind it") {
		REQUIRE(panel.Work.AddPort(true, Name("mask")));
		CHECK(panel.Save() == RenderPipelineWorkspace::SaveResult::Refused);
		CHECK(panel.Work.Status.find("needs its input \"mask\"") != std::string::npos);
		CHECK(panel.Profiles.Find(POST) == nullptr);
		panel.Work.Leave(0);
		REQUIRE(panel.Work.Apply(ang::edit::AddLink{{"geometry", "albedo", "post", "mask"}}));
		panel.Saves();
		CHECK(panel.Profiles.Find(POST) != nullptr);
		CHECK(panel.Text(FRAME).find("reads \"albedo\" \"mask\"") != std::string::npos);
	}
	SECTION("the boundary nodes cannot be deleted or copied") {
		ang::Graph &canvas = panel.Work.ViewedCanvas();
		std::vector<ang::EditRecord> records;
		records.push_back(canvas.Apply(ang::edit::RemoveNode{studio::RENDER_INPUTS}).Record);
		panel.Work.Record(std::move(records));
		CHECK(panel.Work.Canvas().FindNode(studio::RENDER_INPUTS) != nullptr);
		CHECK(panel.Save() == RenderPipelineWorkspace::SaveResult::Unchanged);
	}
}

TEST_CASE("a subgraph's parameters, versions and instances are edited as one asset", "[studio][pipeline]") {
	const Name glow("my.glow");
	const Name main("main");
	const auto parse = [](const std::string &body) {
		PipelineDocument document;
		PipelineDocumentError error;
		const bool read = Read("renderpipeline 4\n" + body, document, error) == PipelineDocumentStatus::Ok;
		INFO(error.Reason);
		REQUIRE(read);
		return document;
	};
	Panel panel;
	panel.Profiles = {};
	panel.Profiles.Set(glow, parse(R"(resource "in" colour RGBA16F
input "in"
output "out"
node "soften" "blur" view
reads "in" "source"
writes "out" "colour"
set "radius" "6"
)"));
	panel.Profiles.Set(main, parse(R"(resource "lit" colour RGBA16F external=yes
node "near" "composite" view
set "graph" "my.glow"
reads "lit" "in"
writes "a" "out"
node "far" "composite" view
set "graph" "my.glow"
reads "a" "in"
writes "b" "out"
)"));
	RenderPipelineWorkspace &work = panel.Work;
	const auto says = [&](Name document, const char *line) {
		INFO(panel.Text(document));
		return panel.Text(document).find(line) != std::string::npos;
	};
	const auto does = [&](bool done) {
		INFO(work.Status);
		REQUIRE(done);
	};

	REQUIRE(work.Open(panel.Profiles, glow));
	CHECK(work.Users().size() == 2);
	does(work.Expose("soften", Name("radius"), Name("spread")));
	REQUIRE(work.Parameters().size() == 1);
	CHECK(work.Parameters()[0].Node == Name("soften"));
	// One setting has one owner, and a name a composite needs is taken.
	CHECK_FALSE(work.Expose("soften", Name("radius"), Name("again")));
	CHECK_FALSE(work.Expose("soften", Name("sigma"), Name("graph")));
	panel.Saves();
	CHECK(says(glow, "parameter \"spread\" \"soften\" \"radius\""));

	// The composite shows it with the subgraph's own value, and an edit is one line.
	REQUIRE(work.Open(panel.Profiles, main));
	const auto type = work.Catalogue().Types().FindNode(work.Canvas().FindNode("far")->Def);
	REQUIRE(type != nullptr);
	REQUIRE(type->FindParam("spread") != nullptr);
	CHECK(type->FindParam("spread")->Default == ang::Value(6.0));
	panel.Set("far", "spread", ang::Value(12.0));
	panel.Saves();
	CHECK(says(main, "set \"spread\" \"12\""));

	// An edit of the subgraph says what else it changes.
	REQUIRE(work.Open(panel.Profiles, glow));
	panel.Set("soften", "radius", ang::Value(9.0));
	panel.Saves();
	CHECK(work.Status.find("2 instances in 1 frame") != std::string::npos);

	// The next version renames a pass, a port and the parameter. Everybody follows.
	does(work.RaiseVersion());
	does(work.RenameParameter(Name("spread"), Name("reach")));
	does(work.RenameParameter(Name("reach"), Name("width")));
	RenderPipelineBoundaryPort port = work.Ports(true)[0];
	port.Name = Name("picture");
	does(work.ChangePort(true, Name("in"), port));
	panel.Set("soften", studio::RENDER_PIPELINE_LABEL, ang::Value(std::string("smooth")));
	panel.Saves();
	CHECK(says(glow, "version 2"));
	CHECK(says(glow, "migrate 1 parameter \"spread\" \"width\""));
	CHECK(says(glow, "migrate 1 input \"in\" \"picture\""));
	CHECK(says(glow, "parameter \"width\" \"smooth\" \"radius\""));
	CHECK(says(main, "set \"width\" \"12\""));
	CHECK(says(main, "\"picture\""));

	// A frame from elsewhere that was wired for version 1 opens with every wire on.
	panel.Profiles.Set(Name("other"), parse(R"(resource "lit" colour RGBA16F external=yes
node "g" "composite" view
set "graph" "my.glow"
set "version" "1"
set "spread" "3"
reads "lit" "in"
writes "a" "out"
)"));
	const std::string ran = Frame(*panel.Profiles.Find(Name("other")), panel.Profiles);
	REQUIRE(work.Open(panel.Profiles, Name("other")));
	CHECK(work.Status.find("1 composite brought") != std::string::npos);
	CHECK(work.Canvas().FindNode("g")->Params.at("width") == ang::Value(3.0));
	panel.Saves();
	CHECK(says(Name("other"), "set \"version\" \"2\""));
	CHECK(Frame(*panel.Profiles.Find(Name("other")), panel.Profiles) == ran);

	// A published copy is another revision to choose, and cannot be edited.
	std::string error;
	const Name published = PublishSubgraph(panel.Profiles, glow, error);
	REQUIRE(published == Name("my.glow@2"));
	REQUIRE(work.Open(panel.Profiles, main));
	CHECK(work.RevisionsOf(glow) == work.RevisionsOf(published));
	REQUIRE(work.RevisionsOf(glow).size() == 2);
	does(work.UseRevision("near", published));
	panel.Saves();
	CHECK(says(main, "set \"graph\" \"my.glow@2\""));
	const std::string kept = panel.Text(published);
	REQUIRE(work.Open(panel.Profiles, published));
	panel.Set("smooth", "radius", ang::Value(1.0));
	CHECK(panel.Save() == RenderPipelineWorkspace::SaveResult::Refused);
	CHECK(work.Status.find("never changes") != std::string::npos);
	CHECK(panel.Text(published) == kept);

	// Taking a composite apart keeps the value it gave.
	REQUIRE(work.Open(panel.Profiles, main));
	const std::string flat = Frame(*panel.Profiles.Find(main), panel.Profiles);
	does(work.Expand("far"));
	panel.Saves();
	CHECK_FALSE(says(main, "\"my.glow\"\n"));
	CHECK(Frame(*panel.Profiles.Find(main), panel.Profiles) == flat);
	RenderGraph graph;
	PipelineDocumentError refused;
	REQUIRE(
		ReplayDocument(*panel.Profiles.Find(main), &panel.Profiles, graph, refused) ==
		PipelineDocumentStatus::Ok
	);
	std::string radius;
	for (const NodeParameter &held : graph.Find(NodeId{static_cast<uint32_t>(graph.Count())})->Parameters)
		if (held.Key == Name("radius")) radius = held.Value;
	CHECK(radius == "12");

	// Removing a parameter takes the lines that set it, and undo brings both back.
	REQUIRE(work.Open(panel.Profiles, glow));
	does(work.RemoveParameter(Name("width")));
	panel.Saves();
	CHECK(says(glow, "migrate 1 parameter \"spread\"\n"));
	CHECK_FALSE(says(Name("other"), "\"width\""));
	REQUIRE(work.Undo());
	panel.Saves();
	CHECK(says(glow, "parameter \"width\""));
	CHECK(says(Name("other"), "set \"width\" \"3\""));
}

TEST_CASE("make subsystem and expand keep the frame", "[studio][pipeline]") {
	Panel panel;

	SECTION("passes of one composite become a nested one, and come back") {
		REQUIRE(panel.Work.Enter("post"));
		const std::string flat = Frame(DefaultPbrDocument(), panel.Profiles);
		panel.Makes({"dof", "god-rays"}, "optics");
		panel.Saves();
		REQUIRE(panel.Profiles.Find(Name("optics")) != nullptr);
		CHECK(Frame(DefaultPbrDocument(), panel.Profiles) == flat);
		CHECK(panel.Text(POST).find("node \"optics\" \"composite\" view") != std::string::npos);

		REQUIRE(panel.Work.Enter("optics"));
		CHECK(panel.Work.Path().size() == 3);
		CHECK(panel.Work.Canvas().FindNode("dof") != nullptr);
		REQUIRE(panel.Work.Trace() != nullptr);
		CHECK(panel.Work.Trace()->Nodes.at("dof").size() == 1);
		panel.Work.Leave(1);

		REQUIRE(panel.Work.Expand("optics"));
		panel.Saves();
		CHECK(Frame(DefaultPbrDocument(), panel.Profiles) == flat);
		CHECK(panel.Text(POST).find("composite") == std::string::npos);

		SECTION("undo goes back over both") {
			REQUIRE(panel.Work.Undo());
			CHECK(panel.Work.Canvas().FindNode("optics") != nullptr);
			REQUIRE(panel.Work.Undo());
			panel.Saves();
			CHECK(panel.Profiles.Find(POST) == nullptr);
			CHECK(panel.Profiles.Find(Name("optics")) == nullptr);
			REQUIRE(panel.Work.Redo());
			panel.Saves();
			CHECK(panel.Profiles.Find(Name("optics")) != nullptr);
		}
	}
	SECTION("composites of the frame") {
		const std::string flat = Frame(DefaultPbrDocument(), panel.Profiles);
		// Lighting runs between them and reads the depth that water changes.
		CHECK_FALSE(
			panel.Work.MakeSubsystem(std::vector<std::string>{"geometry", "water"}, Name("around-lighting"))
		);
		CHECK(panel.Work.Status.find("select the passes between them as well") != std::string::npos);
		panel.Makes({"geometry", "lighting", "water"}, "solid");
		panel.Saves();
		CHECK(Frame(*panel.Profiles.Find(FRAME), panel.Profiles) == flat);
	}
	SECTION("every run of neighbours in a layer stays in it, and none crosses into the next") {
		const std::vector<FrameLayer> layers = LayersOf(DefaultPbrDocument());
		REQUIRE(layers.size() > 1);
		const std::string flat = Frame(DefaultPbrDocument(), panel.Profiles);
		std::unordered_map<uint32_t, NodeScope> scopes;
		for (const PipelineDocument document = DefaultPbrDocument(); const Edit &edit : document.Edits())
			if (edit.Kind == EditKind::AddNode) scopes[edit.Name.Id()] = edit.Scope;
		// The layers of the frame as it is in the set, with the nodes each holds.
		const auto held = [](const Panel &shown) {
			std::string text;
			for (const FrameLayer &layer : LayersOf(*shown.Profiles.Find(FRAME))) {
				text += std::string(layer.Name.Text()) + ' ' + std::string(layer.Takes.Text()) + ' ' +
						std::string(layer.Makes.Text()) + ':';
				for (const Name node : layer.Nodes)
					text += ' ' + std::string(node.Text());
				text += '\n';
			}
			return text;
		};
		const std::string whole = held(panel);

		size_t runs = 0;
		for (size_t index = 0; index < layers.size(); index++) {
			const std::vector<Name> &nodes = layers[index].Nodes;
			REQUIRE_FALSE(nodes.empty());
			for (size_t first = 0; first < nodes.size(); first++) {
				std::vector<std::string> run;
				std::string names;
				// Passes of two scopes are refused for that.
				for (size_t last = first;
					 last < nodes.size() && scopes.at(nodes[last].Id()) == scopes.at(nodes[first].Id());
					 last++) {
					run.emplace_back(nodes[last].Text());
					names += ' ' + run.back();
					INFO(layers[index].Name.Text() << ":" << names);
					runs++;
					Panel fresh;
					fresh.Makes(run, "run");
					fresh.Saves();
					CHECK(Frame(*fresh.Profiles.Find(FRAME), fresh.Profiles) == flat);
					std::string made = whole;
					const size_t row = made.find(std::string(layers[index].Name.Text()) + ' ');
					made.replace(made.find(names, made.find(':', row)), names.size(), " run");
					CHECK(held(fresh) == made);

					REQUIRE(fresh.Work.Expand("run"));
					fresh.Saves();
					CHECK(Frame(*fresh.Profiles.Find(FRAME), fresh.Profiles) == flat);
					CHECK(held(fresh) == whole);
				}
			}
			if (index + 1 == layers.size()) continue;
			const Name last = nodes.back();
			const Name next = layers[index + 1].Nodes.front();
			if (scopes.at(last.Id()) != scopes.at(next.Id())) continue;
			INFO(last.Text() << " and " << next.Text());
			CHECK_FALSE(panel.Work.MakeSubsystem(
				std::vector<std::string>{std::string(last.Text()), std::string(next.Text())}, Name("across")
			));
			CHECK(
				panel.Work.Status.find("nothing could be put between the two any more") != std::string::npos
			);
		}
		CHECK(runs > layers.size());
		CHECK(panel.Save() == RenderPipelineWorkspace::SaveResult::Unchanged);
	}
	SECTION("one pass of a chain that draws on one image") {
		for (const auto &[part, pass] : std::vector<std::pair<const char *, const char *>>{
				 {"post", "tonemap"},
				 {"translucency", "transparent"},
				 {"translucency", "highlights"},
				 {"translucency", "water-underwater"}
			 }) {
			INFO(part << ", " << pass);
			Panel fresh;
			const std::string flat = Frame(DefaultPbrDocument(), fresh.Profiles);
			REQUIRE(fresh.Work.Enter(part));
			fresh.Makes({pass}, "link");
			fresh.Saves();
			CHECK(Frame(DefaultPbrDocument(), fresh.Profiles) == flat);
		}
	}
	SECTION("water, which changes the image and both depths in place") {
		const std::string flat = Frame(DefaultPbrDocument(), panel.Profiles);
		REQUIRE(panel.Work.Expand("water"));
		panel.Saves();
		CHECK(Frame(*panel.Profiles.Find(FRAME), panel.Profiles) == flat);
		panel.Makes({"water-simulate", "water-surface"}, "lake");
		panel.Saves();
		CHECK(Frame(*panel.Profiles.Find(FRAME), panel.Profiles) == flat);

		// An edit inside goes to the new subsystem and moves nothing else.
		REQUIRE(panel.Work.Enter("lake"));
		panel.Set("water-surface", "enabled", ang::Value(false));
		panel.Saves();
		std::string off = flat;
		const size_t at = off.find("water-surface\n");
		REQUIRE(at != std::string::npos);
		off.insert(at + std::string_view("water-surface").size(), " off");
		CHECK(Frame(*panel.Profiles.Find(FRAME), panel.Profiles) == off);
	}
	SECTION("a setting aimed inside follows its node") {
		panel.Profiles.Set(FRAME, [] {
			PipelineDocument document = DefaultPbrDocument();
			document.Record(
				{.Kind = EditKind::Set, .Name = Name("bloom"), .Key = Name("precision"), .Value = "float16"}
			);
			document.Record({.Kind = EditKind::Enable, .Name = Name("depth-peel"), .Enabled = true});
			return document;
		}());
		REQUIRE(panel.Work.Open(panel.Profiles, FRAME));
		const std::string flat = Frame(*panel.Profiles.Find(FRAME), panel.Profiles);
		REQUIRE(panel.Work.Expand("post"));
		REQUIRE(panel.Work.Expand("geometry"));
		panel.Saves();
		CHECK(Frame(*panel.Profiles.Find(FRAME), panel.Profiles) == flat);
		panel.Makes({"dof", "god-rays", "bloom"}, "glow");
		panel.Saves();
		CHECK(Frame(*panel.Profiles.Find(FRAME), panel.Profiles) == flat);
	}
	SECTION("a selection no single subgraph can stand for is refused") {
		CHECK_FALSE(panel.Work.MakeSubsystem(std::vector<std::string>{"scene", "post"}, Name("mixed")));
		CHECK(panel.Work.Status.find("a subsystem holds one kind") != std::string::npos);
		CHECK_FALSE(
			panel.Work.MakeSubsystem(std::vector<std::string>{"geometry", "atmosphere"}, Name("around"))
		);
		CHECK_FALSE(panel.Work.MakeSubsystem(std::vector<std::string>{"post"}, POST));
		CHECK(panel.Save() == RenderPipelineWorkspace::SaveResult::Unchanged);
	}
}

TEST_CASE("layers and effects are edited on the canvas and as layers", "[studio][pipeline][layers]") {
	Panel panel;
	std::string why;
	const auto edit = [&](const RenderPipelineWorkspace::LayerChange &change) {
		return panel.Work.EditLayers(change, "done");
	};
	const auto effect = [&](const char *name, EffectPlace place) {
		place.Node = Name(name);
		return edit([place](PipelineDocument &document, const PipelineSet &set, std::string &error) {
			return AddEffect(document, &set, place, Name("engine.image"), error);
		});
	};
	const std::string before = panel.Text(FRAME);

	// Every node says its layer, and nothing is an edit yet.
	const auto &captions = panel.Work.LayerCaptions();
	CHECK(captions.at("geometry").find("world-opaque") != std::string::npos);
	CHECK(captions.at("adornments").find("world-overlay") != std::string::npos);
	CHECK(panel.Save() == RenderPipelineWorkspace::SaveResult::Unchanged);

	// Hidden and shut are the layer's own, and the canvas shows both.
	REQUIRE(edit([](PipelineDocument &document, const PipelineSet &, std::string &error) {
		return HideLayer(document, Name("background"), true, error) &&
			   CloseLayer(document, Name("prepare"), true, error);
	}));
	CHECK(panel.Work.Status == "done");
	CHECK(captions.at("atmosphere").find("hidden") != std::string::npos);
	panel.Saves();
	CHECK(panel.Text(FRAME).find("layer \"background\" \"lit\" \"volume-lit\" hidden") != std::string::npos);
	const std::string closedNode = [&] {
		for (const FrameLayer &layer : LayersOf(panel.Work.Document()))
			if (layer.Name == Name("prepare")) return panel.Work.CanvasNode(layer.Nodes.front());
		return std::string();
	}();
	REQUIRE(panel.Work.Canvas().FindNode(closedNode) != nullptr);
	CHECK(panel.Work.Canvas().FindNode(closedNode)->Collapsed);

	// An order that cannot run is refused with a reason and leaves the frame.
	const std::string kept = panel.Text(FRAME);
	CHECK_FALSE(edit([](PipelineDocument &document, const PipelineSet &, std::string &error) {
		return MoveLayer(document, Name("world-opaque"), 3, error);
	}));
	CHECK(panel.Work.Status.find("world-opaque") != std::string::npos);
	CHECK(panel.Save() == RenderPipelineWorkspace::SaveResult::Unchanged);
	CHECK(panel.Text(FRAME) == kept);

	// An effect arrives without a wire, keeps its line through edits of the canvas,
	// and a pass beside it keeps its own place.
	REQUIRE(effect("extra", {{}, Name("post"), LayerPoint::Before, Name("dof")}));
	CHECK(captions.at("extra").find("before dof") != std::string::npos);
	panel.Saves();
	CHECK(panel.Text(FRAME).find("at \"post\" before \"dof\"") != std::string::npos);
	const std::string withEffect = Frame(*panel.Profiles.Find(FRAME), panel.Profiles);
	REQUIRE(panel.Work.Apply(ang::edit::MoveNode{"extra", {40.0f, 60.0f}}));
	panel.Saves();
	CHECK(Frame(*panel.Profiles.Find(FRAME), panel.Profiles) == withEffect);
	CHECK(panel.Text(FRAME).find("at \"post\" before \"dof\"") != std::string::npos);
	panel.Set("extra", "enabled", false);
	panel.Saves();
	CHECK(Frame(*panel.Profiles.Find(FRAME), panel.Profiles) != withEffect);
	panel.Set("extra", "enabled", true);
	panel.Saves();
	CHECK(Frame(*panel.Profiles.Find(FRAME), panel.Profiles) == withEffect);

	// The node an effect stands beside can go into a subgraph and come out again.
	REQUIRE(panel.Work.Expand("post"));
	panel.Saves();
	CHECK(panel.Text(FRAME).find("at \"post\" before") != std::string::npos);
	CHECK(LayersOf(*panel.Profiles.Find(FRAME)).size() == 7);
	panel.Makes({"dof", "god-rays"}, "optics");
	panel.Saves();
	CHECK_FALSE(panel.Work.MakeSubsystem(std::vector<std::string>{"extra", "bloom"}, Name("both")));
	CHECK(panel.Work.Status.find("extra") != std::string::npos);
	CHECK_FALSE(panel.Work.Expand("extra"));

	// A name that is taken gets a number.
	CHECK(panel.Work.FreeNodeName("extra") != Name("extra"));
	CHECK(panel.Work.FreeNodeName("fresh") == Name("fresh"));

	while (panel.Work.CanUndo())
		REQUIRE(panel.Work.Undo());
	panel.Save();
	CHECK(panel.Text(FRAME) == before);
}

TEST_CASE("canvas nodes are followed into the frame by name", "[studio][pipeline]") {
	Panel panel;
	const studio::RenderPipelineTrace *trace = panel.Work.Trace();
	REQUIRE(trace != nullptr);
	const auto names = [&](const char *node) {
		std::vector<std::string> found;
		for (const NodeId id : trace->Nodes.at(node))
			found.emplace_back(trace->Graph.Find(id)->Name.Text());
		return found;
	};
	std::vector<std::string> inside;
	for (const Edit &edit : BuiltinSubgraph(Name("engine.lighting"))->Edits())
		if (edit.Kind == EditKind::AddNode) inside.emplace_back(edit.Name.Text());
	CHECK(names("lighting") == inside);
	REQUIRE(trace->Output("lighting", "lit") != nullptr);
	CHECK(trace->Output("lighting", "lit")->Name == Name("lit"));

	REQUIRE(panel.Work.Enter("lighting"));
	trace = panel.Work.Trace();
	REQUIRE(trace != nullptr);
	CHECK(names("ssao") == std::vector<std::string>{"ssao"});
	CHECK(trace->Graph.Count() > 2);
	CHECK(trace->Output("ssao", "occlusion")->Divisor == 2);
}

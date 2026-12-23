#include "RenderPipelineWorkspace.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("studio.renderpipelineworkspace")
TEST_DEPENDS("studio.renderpipelinecomposites")

using namespace engine::graph;
using engine::core::Name;
namespace ang = engine::ang;
using studio::RenderPipelineWorkspace;

namespace {
	const Name FRAME("Default PBR");
	const Name POST("engine.post");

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
	CHECK(panel.Work.Status.find("copied the built-in \"engine.post\"") != std::string::npos);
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
		// Water runs between them and changes the depth both sides read.
		CHECK_FALSE(panel.Work.MakeSubsystem(
			std::vector<std::string>{"lighting", "atmosphere", "translucency"}, Name("around-water")
		));
		CHECK(panel.Work.Status.find("select the passes between them as well") != std::string::npos);
		panel.Makes({"lighting", "water", "atmosphere", "translucency"}, "shade");
		panel.Saves();
		CHECK(Frame(*panel.Profiles.Find(FRAME), panel.Profiles) == flat);
	}
	SECTION("every run of neighbouring composites of the frame") {
		// Each writes some images in place, so a run has to hand on the right state of them.
		const std::vector<std::string> parts{
			"geometry", "lighting", "water", "atmosphere", "translucency", "post"
		};
		for (size_t first = 0; first < parts.size(); first++)
			for (size_t last = first; last < parts.size(); last++) {
				INFO(parts[first] << " to " << parts[last]);
				Panel fresh;
				const std::string flat = Frame(DefaultPbrDocument(), fresh.Profiles);
				fresh.Makes({parts.begin() + first, parts.begin() + last + 1}, "run");
				fresh.Saves();
				CHECK(Frame(*fresh.Profiles.Find(FRAME), fresh.Profiles) == flat);
				REQUIRE(fresh.Work.Expand("run"));
				fresh.Saves();
				CHECK(Frame(*fresh.Profiles.Find(FRAME), fresh.Profiles) == flat);
			}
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

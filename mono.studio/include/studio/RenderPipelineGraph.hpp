#pragma once

// arch-waiver public-header: forward studio API. Render-pipeline tooling uses
// this complete graph contract.

// The adapter between the engine's render-pipeline document and an ang graph
// drawn by an angview canvas. The canvas owns editing gestures; this owns what
// its typed ports mean to a render graph.
//
// Node ids are durable document ids: a loaded pass keeps its pass name as its
// id, and renaming a pass changes its label param, never its id.
//
// A composite is one node. Nothing here expands a document: a canvas holds what
// the author wrote, and saving it writes that back.

#include <engine/ang/Compile.hpp>
#include <engine/ang/Runner.hpp>
#include <engine/angview/Theme.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/PipelineProfile.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>

#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <studio/RenderPipelineCatalogue.hpp>
#include <studio/RenderPipelineTrace.hpp>
#include <unordered_map>
#include <utility>
#include <vector>

namespace studio {

	// Param holding a pass's name. Absent on a new pass, which saves as its kind.
	inline constexpr const char *RENDER_PIPELINE_LABEL = "__render.label";

	// Wide enough for a composite's port names on both sides.
	inline constexpr float RENDER_PIPELINE_NODE_WIDTH = 220.0f;

	// How the canvas draws. The arrangement of unplaced nodes measures with it.
	engine::angview::Theme RenderPipelineTheme();

	// The node types of a canvas that has no pipeline set of its own.
	const engine::ang::Registry &RenderPipelineTypes();

	// A node's param, or its definition default, or an empty value.
	engine::ang::Value RenderPipelineParam(const engine::ang::NodeInstance &node, std::string_view key);

	// The name a node shows and saves under: its label, else its kind's.
	std::string RenderPipelineLabel(const engine::ang::NodeInstance &node);

	// The image output a pass previews, or empty when it writes no image. The
	// second form is for a composite, whose outputs its catalogue knows.
	//@{
	std::string RenderPipelinePreviewPort(std::string_view def);
	std::string RenderPipelinePreviewPort(std::span<const engine::graph::PortSpec> outputs);
	//@}

	// Rebuilds a canvas graph from a document, one node for each of its own nodes.
	// Reads become typed links. A read no link can show, and a setting the node type
	// does not know, stay on the node as hidden params. A subgraph also gets the two
	// boundary nodes.
	//
	// A node the document never placed is arranged by what feeds it.
	//
	// @param catalogue The set the document belongs to.
	bool LoadRenderPipelineGraph(
		const engine::graph::PipelineDocument &document,
		engine::ang::Graph &graph,
		std::string &error,
		const RenderPipelineCatalogue &catalogue = BuiltinRenderPipelineCatalogue()
	);

	// What a subgraph's boundary was called in the document a canvas was loaded from,
	// and what it is called now. A name that is gone maps to an invalid one.
	struct RenderPipelineBoundaryRenames {
		std::unordered_map<uint32_t, engine::core::Name> Inputs;
		std::unordered_map<uint32_t, engine::core::Name> Outputs;
		std::unordered_map<uint32_t, engine::core::Name> Parameters;
	};

	// What the nodes and wires of a canvas are called in the document it saves as.
	struct RenderPipelineNames {
		// Canvas node id to node name.
		std::unordered_map<std::string, engine::core::Name> Nodes;
		// Canvas node id and output port to resource name, for each output that has
		// one. The inputs of a subgraph are outputs of `RENDER_INPUTS`.
		std::map<std::pair<std::string, std::string>, engine::core::Name> Resources;
		// Canvas node ids in the order they run.
		std::vector<std::string> Order;
		RenderPipelineBoundaryRenames Boundary;
	};

	// Writes a canvas back as `basis` with what changed on it. `basis` is the
	// document the canvas was loaded from, and stays that across saves: a line
	// nothing touched is written as it was, so an untouched canvas gives back the
	// same document.
	//
	// Nodes keep the document's order until a wire needs another one. A subgraph's
	// output names the resource wired into it.
	//
	// @param catalogue The set the document belongs to.
	// @param names     Filled on success when given.
	bool SaveRenderPipelineGraph(
		const engine::ang::Graph &graph,
		const engine::graph::PipelineDocument &basis,
		engine::graph::PipelineDocument &document,
		std::string &error,
		const RenderPipelineCatalogue &catalogue = BuiltinRenderPipelineCatalogue(),
		RenderPipelineNames *names = nullptr
	);

	// Canvas run feedback: per node, its status and CPU time from the node records
	// of one drawn frame (`RenderPipelineFrames::Nodes`), the GPU time from
	// `profile` where one is measured, and the bytes of the resources it writes. A composite has one plan
	// entry for each node inside it, which the view adds up. A node the frame did not visit reports Idle so
	// the canvas shows its bytes alone. `timeline` gets the part of that frame the canvas shows. `profile` is
	// of `trace`'s graph.
	void RenderPipelineFeedback(
		const engine::ang::Graph &graph,
		const RenderPipelineTrace &trace,
		const engine::graph::PipelineProfile &profile,
		std::span<const engine::render::RenderNodeRecord> records,
		engine::ang::Plan &plan,
		engine::ang::RunReport &report,
		engine::ang::RunTimeline &timeline
	);

	// The passes of one composite, with their times added up.
	struct RenderPipelinePassGroup {
		// The outermost composite. Invalid for a pass that is in none.
		engine::core::Name Composite;
		double Elapsed = 0.0;
		double Wall = 0.0;
		// Indices into the profile's passes, in the order they run.
		std::vector<size_t> Passes;
	};

	// A profile's passes by the composite they came out of, in the order each group
	// starts to run. A pass outside every composite is a group of its own.
	std::vector<RenderPipelinePassGroup>
	GroupRenderPasses(const RenderPipelineTrace &trace, const engine::graph::PipelineProfile &profile);

	// Whether the render pipeline panels should load for `activeWorld`. Only a
	// change of world loads: a failed or empty load is reported once and not
	// retried every frame, because each load resets selection and view and so
	// killed every drag in the canvas. Explicit profile picks load directly.
	inline bool RenderPipelineNeedsLoad(std::optional<uint32_t> triedWorld, uint32_t activeWorld) {
		return !triedWorld.has_value() || *triedWorld != activeWorld;
	}

	// Reports why the renderer would refuse a frame without changing the document.
	// A subgraph is no frame, so it only has to replay. `library` is the set the
	// document belongs to.
	bool ValidateRenderPipelineAdmission(
		const engine::graph::PipelineDocument &document,
		const engine::graph::PipelineSet &library,
		const engine::render::Renderer &renderer,
		std::string &error
	);
}

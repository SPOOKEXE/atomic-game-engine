#pragma once

// arch-waiver public-header: forward studio API. `RenderPipelineGraph.hpp` names
// these types.

// What a render pipeline canvas can hold: one node type per registered pass and
// one per subgraph of the canvas's own pipeline set and the engine's library.
//
// A composite is a plain `ang` node type whose ports are its subgraph's
// boundary. A canvas that shows a subgraph also has two nodes for that
// subgraph's own boundary: one whose outputs are what a caller hands in, and one
// whose inputs are what it takes out. Their types follow the canvas, so they are
// set with `ShowBoundary`.
//
// @tier L13 · client

#include <engine/ang/Graph.hpp>
#include <engine/ang/Registry.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/SubgraphAssets.hpp>

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace studio {

	// Type id prefixes, followed by a pass kind or a subgraph's name.
	inline constexpr std::string_view RENDER_PASS_PREFIX = "render.pass.";
	inline constexpr std::string_view RENDER_COMPOSITE_PREFIX = "render.graph.";
	// The two boundary nodes, as type ids and as node ids on the canvas.
	inline constexpr const char *RENDER_INPUTS = "render.boundary.inputs";
	inline constexpr const char *RENDER_OUTPUTS = "render.boundary.outputs";
	// The wire type of everything with pixels: colour, depth, texture and storage.
	inline constexpr const char *RENDER_IMAGE_TYPE = "render.image";
	// The category composites are listed under.
	inline constexpr const char *RENDER_SUBSYSTEM_CATEGORY = "Subsystem";

	// One subgraph a canvas may place as a composite.
	struct RenderPipelineSubgraph {
		engine::core::Name Graph{};
		// The scope of the nodes inside, which is the scope a composite of it needs.
		engine::graph::NodeScope Scope = engine::graph::NodeScope::View;
		// Whether this is the engine's document and not one the set holds.
		bool BuiltIn = false;
		std::vector<engine::graph::PortSpec> Inputs{};
		std::vector<engine::graph::PortSpec> Outputs{};
		// What a composite of it may set.
		std::vector<engine::graph::SubgraphParameter> Parameters{};
		uint32_t Version = 1;
		// Whether the document says its version, or is at 1 for want of one.
		bool StatesVersion = false;
		uint64_t Revision = 0;
		// Why it cannot be expanded, or empty.
		std::string Error{};
	};

	// Reads the boundary of a subgraph. `library` is the set it belongs to, where its
	// own composites are looked up.
	RenderPipelineSubgraph ReadRenderPipelineSubgraph(
		engine::core::Name name,
		const engine::graph::PipelineDocument &document,
		const engine::graph::PipelineSet &library
	);

	// One boundary port of the subgraph a canvas shows.
	struct RenderPipelineBoundaryPort {
		// The resource's name and the port's.
		engine::core::Name Name{};
		// The name it had when the canvas loaded. Invalid for a port added since.
		engine::core::Name Loaded{};
		engine::graph::ResourceKind Kind = engine::graph::ResourceKind::Colour;
		engine::graph::ResourceFormat Format = engine::graph::ResourceFormat::RGBA16F;
		// An input a caller may leave unbound.
		bool Optional = false;
	};

	// A node type as the document adapter reads it: a pass, a composite or a
	// boundary node.
	struct RenderPipelineNodeType {
		std::vector<engine::graph::PortSpec> Inputs{};
		std::vector<engine::graph::PortSpec> Outputs{};
		// The catalogue entry. Null for a composite and for a boundary node.
		const engine::graph::NodeKindSpec *Pass = nullptr;
		// Null unless this is a composite whose subgraph was found.
		const RenderPipelineSubgraph *Subgraph = nullptr;

		const engine::graph::PortSpec *Input(std::string_view port) const;
		const engine::graph::PortSpec *Output(std::string_view port) const;
	};

	// The node types a render pipeline canvas can hold.
	class RenderPipelineCatalogue {
	  public:
		explicit RenderPipelineCatalogue(engine::graph::PipelineSet library = {});

		// Takes a newer set. Subgraphs are read again only when one of them changed.
		// `Types` keeps its address, and the boundary nodes it shows.
		void SetLibrary(engine::graph::PipelineSet library);
		const engine::graph::PipelineSet &Library() const {
			return Set;
		}

		const engine::ang::Registry &Types() const {
			return Shown;
		}

		// Every subgraph, sorted by name.
		std::span<const RenderPipelineSubgraph> Subgraphs() const {
			return Graphs;
		}
		const RenderPipelineSubgraph *Find(engine::core::Name graph) const;

		// A pipeline of the set, else a built-in subgraph, else null.
		const engine::graph::PipelineDocument *Document(engine::core::Name name) const;

		// Gives the boundary nodes of `graph` the ports they hold.
		//
		// @return Whether a type changed, so a view has to lay out again.
		bool ShowBoundary(const engine::ang::Graph &graph);

		// What a canvas node is. Boundary ports are read from the node itself.
		RenderPipelineNodeType TypeOf(const engine::ang::NodeInstance &node) const;

	  private:
		void Rebuild();
		void ShowTypes();

		// arch-waiver ecs-copy: the set an editor is trying out, which the store does
		// not have until the renderer accepts it.
		engine::graph::PipelineSet Set;
		std::vector<RenderPipelineSubgraph> Graphs;
		// The text of each subgraph the set holds, to tell whether one changed.
		std::map<std::string, std::string> Read;
		// Passes and composites, the boundary nodes of one canvas, and both together.
		engine::ang::Registry Base;
		std::vector<engine::ang::NodeDef> Boundary;
		engine::ang::Registry Shown;
		std::string ShownBoundary;
	};

	// A catalogue with the engine's subgraphs and no set.
	const RenderPipelineCatalogue &BuiltinRenderPipelineCatalogue();

	// The type id of a composite of this subgraph, and back. Invalid for a node
	// that is not a composite.
	std::string RenderCompositeType(engine::core::Name graph);
	engine::core::Name RenderCompositeGraph(std::string_view def);

	// Whether a type id is one of the two boundary nodes.
	bool IsRenderBoundary(std::string_view def);

	// The ports a boundary node holds, and the param edit that gives it others.
	std::vector<RenderPipelineBoundaryPort> RenderBoundaryPorts(const engine::ang::NodeInstance &node);
	engine::ang::edit::SetParam
	SetRenderBoundaryPorts(std::string node, std::span<const RenderPipelineBoundaryPort> ports);
	// The param itself, for a node that is being built.
	inline constexpr const char *RENDER_BOUNDARY_PARAM = "__render.boundary";
	engine::ang::Value RenderBoundaryValue(std::span<const RenderPipelineBoundaryPort> ports);
}

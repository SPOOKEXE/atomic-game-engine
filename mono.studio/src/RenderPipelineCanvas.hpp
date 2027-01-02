#pragma once

// What loading a render pipeline document leaves on a canvas node, shared by the
// code that reads a canvas back.
//
// @tier L13 · client

#include <engine/ang/Graph.hpp>
#include <engine/core/Name.hpp>
#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineDocument.hpp>

#include <string>
#include <string_view>
#include <unordered_map>

namespace studio::render_pipeline {

	// The document name of a loaded node. Absent on a node added since.
	inline constexpr const char *ORIGINAL_NAME = "__render.original";
	inline constexpr const char *AUTHORING_COMMENT = "__render.authoring.comment";
	inline constexpr const char *AUTHORING_MUTED = "__render.authoring.muted";
	// Whether the document's `preview` line names an output of the node, and which.
	inline constexpr const char *AUTHORING_PREVIEW = "__render.authoring.preview";
	inline constexpr const char *AUTHORING_PREVIEW_PORT = "__render.authoring.preview-port";
	// Prefixes followed by a port: the resource a loaded output writes, and the one
	// an input reads that no link can show.
	inline constexpr const char *WRITTEN_RESOURCE = "__render.write.";
	inline constexpr const char *NAMED_READ = "__render.read.";
	// Prefix followed by a setting the node type does not declare.
	inline constexpr const char *UNKNOWN_PARAMETER = "__render.parameter.";

	// On an effect: its `at` line, as `PlaceText` writes it. Its picture ports have no
	// wire, since the layer binds them.
	inline constexpr const char *LAYER_PLACE = "__render.layer";
	std::string PlaceText(const engine::graph::EffectPlace &place);
	// Whether a node has one, and where it says.
	bool ReadPlace(const engine::ang::NodeInstance &node, engine::graph::EffectPlace &place);

	// On a node that replaces others of its document: the place in the document's
	// order it takes, counted in nodes.
	inline constexpr const char *PLACE_HINT = "__render.place";
	// Prefix followed by an output port: the resource such a node goes on writing.
	inline constexpr const char *KEPT_RESOURCE = "__render.keep.";

	// The param of an output's resource setting: `lifetime`, `resolution`, `width`
	// or `height`.
	std::string ResourceParam(std::string_view port, std::string_view setting);

	// How the canvas spells a resource's lifetime and size.
	std::string LifetimeOf(const engine::graph::Edit &resource);
	std::string ResolutionOf(const engine::graph::Edit &resource);

	// A node's text param, or empty.
	std::string TextOf(const engine::ang::NodeInstance &node, const std::string &key);

	// A document's resource edits by name id, with the ones its output ports
	// declare. A document that does not expand gives only its own lines.
	std::unordered_map<uint32_t, engine::graph::Edit>
	ResourceEdits(const engine::graph::PipelineDocument &document, const engine::graph::PipelineSet &library);

	// The resource an output port of a pass declares when no line does.
	engine::graph::Edit
	ImpliedResource(engine::core::Name kind, engine::core::Name port, engine::core::Name resource);

	// The port a `reads` or `writes` line binds: its own, the one at its position
	// for a pass, or the one of the resource's name for a composite.
	//
	// @param kind  The node's kind.
	// @param index Which `reads` or `writes` line of the node it is.
	std::string BoundPort(
		engine::core::Name kind,
		engine::graph::PortDirection direction,
		engine::core::Name key,
		engine::core::Name resource,
		size_t index
	);
}

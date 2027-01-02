#pragma once

#include <engine/core/Name.hpp>
#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineDocument.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace studio::render_pipeline {

	// The document projection retains authoring order and records the canvas does
	// not expose. Nodegraph IDs stay on the other side of this private boundary.
	struct Binding {
		std::string Port;
		engine::core::Name Resource;
	};

	struct AuthoredNode {
		engine::core::Name Name;
		engine::core::Name Kind;
		engine::graph::NodeScope Scope = engine::graph::NodeScope::View;
		bool Enabled = true;
		float X = 0.0f;
		float Y = 0.0f;
		bool Moved = false;
		std::vector<Binding> Reads;
		std::vector<Binding> Writes;
		std::vector<engine::graph::NodeParameter> Parameters;
		// Where the node stands when it is an effect put into a layer.
		std::optional<engine::graph::EffectPlace> Place;
	};

	std::vector<AuthoredNode> AuthoredNodes(const engine::graph::PipelineDocument &document);

	// The frames a world may be drawn with: the project's own, then those of the engine it does
	// not replace.
	std::vector<engine::core::Name> FrameChoices(const engine::graph::PipelineSet &profiles);

	// The ones of `FrameChoices` that trace no rays, for `Lighting.RenderingFallback`.
	std::vector<engine::core::Name> FallbackChoices(const engine::graph::PipelineSet &profiles);

	// The passes of a profile an effect component can attach to, in the order they
	// run.
	struct EffectNodes {
		std::vector<engine::core::Name> Compute;
		std::vector<engine::core::Name> PostProcess;
	};
	EffectNodes FindEffectNodes(const engine::graph::PipelineSet &profiles, engine::core::Name profile);

	// The effect passes of the profile asked for last. Finding them expands the
	// whole frame, so it is done again only when the set or the profile changed.
	class EffectNodeCache {
	  public:
		const EffectNodes &For(const engine::graph::PipelineSet &profiles, engine::core::Name profile);

	  private:
		EffectNodes Found;
		engine::core::Name Profile;
		std::optional<uint64_t> Revision;
	};

	// Edits a plugin may make to a document. Each one checks the edit against
	// the node catalogue and replays the result, and on refusal fills `error`
	// and leaves the document unchanged. `library` is the set the document belongs
	// to, where its composites are looked up. A name may be a node's, a composite's
	// or, to place or switch it, a node's inside one.

	// Adds a node of a registered kind, or a composite of the subgraph `kind`
	// names, with one empty row per port, placed at `(x, y)`. Refuses a taken name,
	// an unknown kind, and a second node of a kind that is not `Repeatable`.
	bool AddNode(
		engine::graph::PipelineDocument &document,
		const engine::graph::PipelineSet &library,
		engine::core::Name name,
		engine::core::Name kind,
		float x,
		float y,
		std::string &error
	);

	// Places an existing node on the canvas.
	bool MoveNode(
		engine::graph::PipelineDocument &document,
		const engine::graph::PipelineSet &library,
		engine::core::Name name,
		float x,
		float y,
		std::string &error
	);

	// Turns an existing node on or off.
	bool SetNodeEnabled(
		engine::graph::PipelineDocument &document,
		const engine::graph::PipelineSet &library,
		engine::core::Name name,
		bool enabled,
		std::string &error
	);

	// Wires an output port into an input port. The output's resource is reused
	// when it has one; otherwise it gets one named `<node>.<port>`. The node that
	// writes moves in front of the one that reads when it ran after it. Refuses
	// ports of different kinds.
	//
	// @param resource Set to the resource the two ports now share.
	bool ConnectPorts(
		engine::graph::PipelineDocument &document,
		const engine::graph::PipelineSet &library,
		engine::core::Name from,
		engine::core::Name output,
		engine::core::Name to,
		engine::core::Name input,
		engine::core::Name &resource,
		std::string &error
	);

	// Unbinds one port of a node, leaving its row empty. A pass that draws over its
	// image has an input and an output of one name: the input goes first.
	bool DisconnectPort(
		engine::graph::PipelineDocument &document,
		const engine::graph::PipelineSet &library,
		engine::core::Name node,
		engine::core::Name port,
		std::string &error
	);

	// Changes the layers of a frame, or the effects put into them, with one of the
	// functions of `graph::FrameLayers`. Refuses an order that cannot run.
	bool ChangeLayers(
		engine::graph::PipelineDocument &document,
		const engine::graph::PipelineSet &library,
		const std::function<bool(engine::graph::PipelineDocument &, std::string &)> &change,
		std::string &error
	);

	// Gives a node's parameter a value as the document writes it, `float16` for a
	// precision, or removes the line for an empty one, which is the default again.
	// Refuses a parameter the kind does not have and a precision the output cannot
	// be stored at.
	bool SetNodeParameter(
		engine::graph::PipelineDocument &document,
		const engine::graph::PipelineSet &library,
		engine::core::Name name,
		engine::core::Name parameter,
		const std::string &value,
		std::string &error
	);
}

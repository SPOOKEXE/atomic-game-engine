#pragma once

// A frame as ordered, named layers.
//
// A `layer` line opens a layer, and the nodes under it belong to it until the next
// one. A layer states the image it takes and the one it makes, so the layers of a
// frame are a chain:
//
//     layer "background" "lit" "volume-lit"
//     layer "world-transparent" "volume-lit" "wormholed"
//
// The chain is what makes a layer more than a heading. Hiding one, or moving it,
// wires the next to whatever image reaches it. An effect is put at a point of a
// layer and needs no wire for the picture:
//
//     node "glow" "composite" view
//     set "graph" "my.glow"
//     at "post" before "tonemap"
//
// Layers exist only in documents, as composites do. Expansion turns them into plain
// nodes in plain order, so the renderer never sees one and pays nothing for them.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/graph/PipelineDocument.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace engine::graph {

	// Where in a layer an effect goes.
	enum class LayerPoint : uint8_t {
		// On the image the layer takes, before its first node.
		Start,
		// On the image the layer makes, after its last node.
		End,
		// On the image a node of the layer is about to read, or has just written.
		//@{
		Before,
		After,
		//@}
	};

	// The word an `at` line uses: `start`, `end`, `before`, `after`.
	const char *Describe(LayerPoint point);
	bool ParseLayerPoint(std::string_view text, LayerPoint &out);

	// One effect's place, as its `at` line says it.
	struct EffectPlace {
		core::Name Node;
		core::Name Layer;
		LayerPoint Point = LayerPoint::End;
		// The node `Before` and `After` name. A node inside a composite is named as
		// the flat frame names it.
		core::Name Anchor;

		bool operator==(const EffectPlace &) const = default;
	};

	// One layer of a document, in the order it draws.
	struct FrameLayer {
		core::Name Name;
		// The image it takes and the one it makes, as its line says. A layer that
		// starts the picture takes none, and one that only holds effects or shared
		// work states neither.
		core::Name Takes;
		core::Name Makes;
		bool Hidden = false;
		// Drawn as headers on Studio's canvas.
		bool Closed = false;
		// Its nodes and composites, in order, without the effects put into it.
		std::vector<core::Name> Nodes;
		std::vector<EffectPlace> Effects;
	};

	// The layers of a document, or none when it has no `layer` line. Nodes above the
	// first line belong to no layer.
	std::vector<FrameLayer> LayersOf(const PipelineDocument &document);

	// The layer a node is in or was put into, or an invalid name.
	core::Name LayerOf(const PipelineDocument &document, core::Name node);

	// The nodes of a layer an effect can stand before or after, in the order they run:
	// those that read, or for `After` write, a picture. Nodes inside composites are
	// there under the names a frame runs them by. Empty when the frame does not expand.
	std::vector<core::Name> LayerAnchors(
		const PipelineDocument &document, const PipelineSet *library, core::Name layer, LayerPoint point
	);

	// Changes to a document's layers. Each returns false, says why and leaves the
	// document alone when the name is unknown or taken. Whether the frame still runs
	// is for `ExpandDocument` to say, as for any other edit.
	//@{
	// Adds an empty layer that hands its image on, before the layer at `index`.
	bool AddLayer(PipelineDocument &document, core::Name name, size_t index, std::string &error);
	// Moves a layer with everything in it, so it is the one at `index` afterwards.
	bool MoveLayer(PipelineDocument &document, core::Name name, size_t index, std::string &error);
	// Removes an empty layer. Its effects have to go first.
	bool RemoveLayer(PipelineDocument &document, core::Name name, std::string &error);
	bool HideLayer(PipelineDocument &document, core::Name name, bool hidden, std::string &error);
	bool CloseLayer(PipelineDocument &document, core::Name name, bool closed, std::string &error);
	// Adds a composite of a subgraph at a point of a layer.
	bool AddEffect(
		PipelineDocument &document,
		const PipelineSet *library,
		const EffectPlace &place,
		core::Name subgraph,
		std::string &error
	);
	// Puts an effect somewhere else.
	bool MoveEffect(PipelineDocument &document, const EffectPlace &place, std::string &error);
	//@}

	// Gives a frame made of the built-in subgraphs the layers of the default frame.
	// False when it has layers already or its composites are not in that order.
	bool StateDefaultLayers(PipelineDocument &document);
}

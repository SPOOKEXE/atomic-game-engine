#pragma once

// How layers become plain nodes. `ExpandDocument` is the only caller.

#include "PipelineInternal.hpp"

#include <engine/graph/FrameLayers.hpp>

#include <string>
#include <unordered_map>
#include <vector>

namespace engine::graph {

	// A document with its `layer` and `at` lines worked out as far as they can be
	// before composites are inlined.
	struct LayerPlan {
		// The document without those lines: hidden layers switched off, and every read
		// of a layer's image wired to the one that reaches it.
		PipelineDocument Document;

		struct Layer {
			core::Name Name;
			// The images at its two ends, or invalid names.
			core::Name In;
			core::Name Out;
			bool Hidden = false;
		};
		std::vector<Layer> Layers;
		// Node or composite of the document to the layer it is in, by index.
		std::unordered_map<uint32_t, size_t> LayerOf;

		struct Effect {
			EffectPlace Place;
			size_t Layer = 0;
			// Switched off by its own line or by its layer.
			bool Off = false;
			// Stand-ins for the image it reads and the one it makes.
			core::Name In;
			core::Name Out;
		};
		std::vector<Effect> Effects;
	};

	bool HasLayers(const PipelineDocument &document);

	PipelineDocumentStatus PlanLayers(
		const PipelineDocument &document,
		const PipelineSet *library,
		LayerPlan &plan,
		PipelineDocumentError &error
	);

	// Moves the effects of an expanded plan to their points and wires the picture
	// through them.
	PipelineDocumentStatus
	PlaceEffects(const LayerPlan &plan, PipelineExpansion &expansion, PipelineDocumentError &error);
}

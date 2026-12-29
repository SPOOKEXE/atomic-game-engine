#pragma once

// The renderer-owned support table and custom handler lifecycle boundary.
//
// The graph catalogue describes authoring. This table declares the renderer's
// executable support and stays device free for admission tests.

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/render/pipeline/GraphRunner.hpp>

#include <array>
#include <string_view>
#include <vector>

namespace engine::render {

	// One renderer-supported built-in node declaration.
	struct BackendNode {
		// The node kind handled by the renderer.
		core::Name Kind;

		// Its default execution scope.
		graph::NodeScope Scope;

		// Its default device queue.
		graph::ExecutionQueue Queue;
	};

	// The capability list is deliberately independent from NodeCatalogue. A
	// catalogue entry remains authorable until this list gains its executor.
	inline const auto &BuiltInBackendKinds() {
		static constexpr auto kinds = std::to_array<std::string_view>({
			"world",
			"shadow",
			"local-shadows",
			"rain-exposure",
			"surface-wetness",
			"camera",
			"entities",
			"cull-frustum",
			"cull-distance",
			"filter-tag",
			"order-draw",
			"mesh-residency",
			"delta-upload",
			"select-lod",
			"last-frame",
			"surface-capture",
			"forward",
			"gbuffer",
			"terrain",
			"foliage",
			"impostors",
			"particle-meshes",
			"depth-peel",
			"decals",
			"depth-linearise",
			"depth-validity",
			"camera-motion",
			"velocity",
			"upscale",
			"ray-trace",
			"path-trace",
			"depth-compose",
			"ambient-response",
			"ambient-merge",
			"ambient-correct",
			"colour-compose",
			"spatial-overlay",
			"transparent-layer",
			"fxaa",
			"taa",
			"smaa-edges",
			"smaa-blend",
			"smaa-resolve",
			"hzb",
			"skybox-compute",
			"clouds-compute",
			"weather-residency",
			"weather-field",
			"weather-summary",
			"weather-shadow-map",
			"weather-history",
			"weather-integrate",
			"weather-reconstruct",
			"ssao",
			"ssao-upsample",
			"deferred-lighting",
			"bounced-light",
			"screen-space-reflections",
			"authored-passes",
			"water-simulate",
			"water-surface",
			"water-motion",
			"water-underwater",
			"sky",
			"fog",
			"wormholes",
			"shader-lenses",
			"bloom",
			"dof",
			"god-rays",
			"tonemap",
			"adornments",
			"eye-image",
			"mirror-overlay",
			"transparent",
			"highlights",
			"exposure-grade",
			"hsv",
			"mix",
			"transform-crop",
			"blur",
			"pack-channels",
			"blit",
			"raster",
			"dispatch",
			"present",
			"viewer",
			"capture",
			"overlay",
			"interface",
			"output-image",
			"tessellate",
			"tessellated-draw",
			"global-illumination",
			"raytrace",
			"pathtrace",
			"reference-trace",
		});
		return kinds;
	}

	// Returns every built-in node the renderer can execute, with the graph's
	// scope and queue metadata used only after support has been selected here.
	inline std::vector<BackendNode> BackendNodes() {
		graph::RegisterRenderNodeKinds();
		std::vector<BackendNode> nodes;
		nodes.reserve(BuiltInBackendKinds().size());
		for (const std::string_view kind : BuiltInBackendKinds()) {
			const core::Name name(kind);
			const graph::NodeKindSpec *spec = graph::NodeCatalogue::Find(name);
			if (spec != nullptr) nodes.push_back(BackendNode{name, spec->Scope, spec->Queue});
		}
		return nodes;
	}

	// Builds a handler table for every built-in backend kind.
	inline NodeTable BackendTable(const NodeHandler &handler) {
		NodeTable nodes;
		for (const BackendNode &node : BackendNodes())
			nodes.Set(node.Kind, handler);
		return nodes;
	}
}

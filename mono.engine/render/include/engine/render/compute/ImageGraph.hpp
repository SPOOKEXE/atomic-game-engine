#pragma once

// Authored image graphs evaluated on a renderer's GPU.
//
// A host installs a graph document with its resident source bindings, then
// evaluates one named output per frame into an ordinary published texture.
// Graphs too large to keep resident run in slices and report Pending; the
// host provides the source `ImageGraphNeededSource` names and calls again.
// A graph that has not changed for two seconds gives its resident intermediates
// up to one that would otherwise be sliced, and keeps its published outputs.
//
//     imagegraph::Diagnostic diagnostic;
//     render::SetImageGraph(renderer, owner, name, document, bindings, diagnostic);
//     const auto result = render::EvaluateImageGraph(renderer, owner, name, "image", texture, diagnostic);
//     render::DropImageGraph(renderer, owner, name);
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/render/ImageGraphBinding.hpp>

#include <span>
#include <string_view>

namespace engine::render {

	class Renderer;

	// Installs a bounded authored graph and exact resident source bindings. A refused
	// installation preserves the previous graph and every published output. Mesh
	// attribute nodes must already be lowered to data sources (`ImageGraphMeshes.hpp`);
	// wide precision and blur need rgba16 storage images.
	bool SetImageGraph(
		Renderer &renderer,
		core::Name owner,
		core::Name name,
		const imagegraph::Document &document,
		std::span<const ImageGraphSourceBinding> sources,
		imagegraph::Diagnostic &diagnostic
	);

	// Gives nodes of an installed graph the operations they have in `resolved`, keeping its plan,
	// sources and resident images. `resolved` and `changed` come from imagegraph::UpdateInputs, which
	// promises that no extent, budget or source moved. False when no such graph is installed.
	bool EditImageGraph(
		Renderer &renderer,
		core::Name owner,
		core::Name name,
		const imagegraph::Document &resolved,
		std::span<const size_t> changed
	);

	// Evaluates only the selected dirty dependency cone before consumers record.
	// Publishes an ordinary texture in `owner`; unchanged calls submit no work.
	// Images keep only the channels that differ and sample as four. Same-size updates
	// preserve TextureHandle until one needs more channels than the texture keeps.
	// Refusal retains accepted pixels.
	// A graph too large to keep resident runs as one job at a time, a slice of pixel
	// work per call, freeing each intermediate after its last reader; those calls
	// return Pending.
	ImageGraphEvaluation EvaluateImageGraph(
		Renderer &renderer,
		core::Name owner,
		core::Name name,
		std::string_view output,
		core::Name publishedTexture,
		imagegraph::Diagnostic &diagnostic
	);

	// The content-addressed source the last Pending evaluation of this graph waits for,
	// or an invalid name when it waits for nothing.
	core::Name ImageGraphNeededSource(const Renderer &renderer, core::Name owner, core::Name name);

	// The texture whose absence made the last evaluation of this graph Refused, or an invalid
	// name when it did not end so. It may still be loading, or be the output of another graph.
	core::Name ImageGraphMissingSource(const Renderer &renderer, core::Name owner, core::Name name);

	// Releases this graph's intermediates and outputs without touching its sources.
	bool DropImageGraph(Renderer &renderer, core::Name owner, core::Name name);

	// Polls completed timestamp queries without waiting and returns traffic totals.
	ImageGraphStatistics ImageGraphProfile(Renderer &renderer);
}

#pragma once

// Queued captures of render-graph images. A caller names an enabled
// `capture` node, the next Render copies or keeps its image, and the caller
// takes the result (or adopts a resident one into a portal) by token.
//
//     const uint64_t token = render::QueueResourceImage(renderer, pipeline, core::Name("export"));
//     // ...after the next Render...
//     if (auto image = render::TakeResourceImage(renderer, token)) Use(*image);
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/render/resources/ResourceImage.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::render {

	class Renderer;
	struct PortalImageBinding;

	// Queue one image from an enabled capture node, without waiting for the
	// device. Six requests/results may be held. Resident colour captures are
	// bounded to 512x512; copied pixels use the shared 64 MiB staging bound.
	// Directional shadow captures use the shadow map resolution. A full queue refuses
	// before recording.
	// The node must run before a result exists. File captures remain independent.
	bool RequestResourceImage(Renderer &renderer, const ResourceImageRequest &request);

	// Admit one to six captures together, or leave the queue unchanged. All
	// requests must use one pipeline, view and delivery mode, with distinct tokens.
	// This reserves queue slots only; publication must still validate every result.
	bool RequestResourceImages(Renderer &renderer, std::span<const ResourceImageRequest> requests);

	// Assign a renderer-local token and queue atomically. Zero means refusal.
	uint64_t QueueResourceImage(
		Renderer &renderer,
		core::Name pipeline,
		core::Name node,
		size_t viewSlot = 0,
		ResourceImageDelivery delivery = ResourceImageDelivery::CopiedPixels,
		std::string expectedSnapshotId = {}
	);

	// Generate tokens and admit the whole capture group. Refusal preserves outputs.
	bool QueueResourceImages(
		Renderer &renderer,
		core::Name pipeline,
		std::span<const core::Name> nodes,
		size_t viewSlot,
		ResourceImageDelivery delivery,
		std::span<uint64_t> tokens
	);

	// Check successful resident submission and exact extent before publishing a
	// receipt. This neither waits for the GPU nor transfers capture ownership.
	bool CanPublishResourceImage(const Renderer &renderer, uint64_t token, uint32_t width, uint32_t height);

	// Move a submitted resident capture into this renderer's portal ownership.
	// Ordered GPU submissions make it usable without a CPU readback or wait.
	// Zero refuses without consuming the capture. No device handle crosses hosts.
	uint64_t AdoptResourceImage(Renderer &renderer, uint64_t token, const PortalImageBinding &binding);

	// Adopt one capture frame as a group, preserving captures, previous imports
	// and output handles on refusal. Tokens and destination owners must be
	// distinct; all captures must share pipeline, view, frame and extent.
	bool AdoptResourceImages(
		Renderer &renderer,
		std::span<const uint64_t> tokens,
		std::span<const PortalImageBinding> bindings,
		std::span<uint64_t> handles
	);

	// Take only this caller's completed request when several producers share a renderer.
	std::optional<ResourceImage> TakeResourceImage(Renderer &renderer, uint64_t token);

	// Take a bounded copied group in token order only when every result is ready.
	// Missing, duplicate, resident or pending tokens consume nothing. Failed
	// captures are returned too, so callers can retire a refused layer set.
	std::optional<std::vector<ResourceImage>>
	TakeResourceImages(Renderer &renderer, std::span<const uint64_t> tokens);

	// Poll completed scene fences and move out owned image bytes exactly once.
	std::vector<ResourceImage> TakeResourceImages(Renderer &renderer);

	// Suppress delivery. A submitted copy keeps its slot until its fence signals.
	bool CancelResourceImage(Renderer &renderer, uint64_t token);
}

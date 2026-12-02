#pragma once

// Imported portal images on a renderer.
//
// A destination renderer receives captured portal radiance as owned images:
// single opaque images, layer sets (opaque base plus ordered transparent
// layers) and destination-composed body images. Each returns a handle that the
// portal-capture node samples until `DropPortalImage` retires it. Captured lens
// programs travel with the layers and are retained here by name and hash.
//
//     const uint64_t image = render::QueuePortalImage(renderer, binding, std::move(reply));
//     if (image != 0 && render::PortalImageLayerSetReady(renderer, image)) { ... }
//     render::DropPortalImage(renderer, image);
//
// @tier L12 · client

#include <engine/render/portal/PortalImageImport.hpp>

#include <cstdint>
#include <span>

namespace engine::render {

	class Renderer;
	struct View;
	struct PortalImageReply;
	struct PortalImageLayerSet;
	struct PortalImageCapture;
	struct PortalCaptureLenses;

	// Queues owned, authenticated linear RGBA16F pixels for the portal-capture
	// node. Returns zero on refusal. Changed pixels or fitted-view revisions
	// invalidate the previous handle; identical radiance avoids another upload.
	uint64_t
	QueuePortalImage(Renderer &renderer, const PortalImageBinding &binding, PortalImageReply &&reply);

	// Queue a complete copied set into new slots, retaining previous imports.
	// Handles are base first, then ordered transparent layers. Refusal preserves
	// input and handles; optional resident cache entries may be evicted for allocation.
	bool QueuePortalImageLayerSet(
		Renderer &renderer,
		const PortalImageBinding &binding,
		PortalImageLayerSet &&layers,
		std::span<uint64_t> handles
	);
	// True only after every member of this exact base handle's set was submitted.
	// Dropping any member with DropPortalImage retires the entire set.
	bool PortalImageLayerSetReady(const Renderer &renderer, uint64_t base);

	// Compose destination-space opaque body rows against an accepted room group.
	// The view supplies only body geometry, its palettes and a caller-owned target;
	// camera and lighting come from the capture. World and slot must match its owner.
	// Returns an owned resident image for aperture sampling, or zero on refusal.
	// Reuses the preceding composed image for this binding; DropPortalImage retires it.
	uint64_t ComposePortalBodyImage(Renderer &renderer, const PortalImageCapture &capture, const View &body);

	// Invalidates one owned image at an owning-thread frame boundary.
	bool DropPortalImage(Renderer &renderer, uint64_t handle);
	// Reports current CPU and GPU budgets used by imported portal images.
	PortalImageImportUsage PortalImageUsage(const Renderer &renderer);

	// Retain immutable captured lens programs independently of world replica residency.
	// Zero means empty input or refusal. Matching live name/hash sets share a token.
	uint64_t RetainPortalLensPrograms(Renderer &renderer, const PortalCaptureLenses &lenses);
	// Drops one reference to a retained captured lens-program group.
	void ReleasePortalLensPrograms(Renderer &renderer, uint64_t token);
}

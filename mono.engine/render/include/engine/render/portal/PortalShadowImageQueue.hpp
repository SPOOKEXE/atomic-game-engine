#pragma once

// Imported portal shadow images on a renderer.
//
// A source world's D32 shadow map, copied into the destination renderer so the
// native shadow node can sample it for a portal capture. Handles stay valid
// until `DropPortalShadowImage`.
//
//     const uint64_t shadow = render::QueuePortalShadowImage(renderer, binding, std::move(image));
//     if (render::IsPortalShadowImageReady(renderer, shadow)) { ... }
//     render::DropPortalShadowImage(renderer, shadow);
//
// @tier L12 · client

#include <cstdint>

namespace engine::render {

	class Renderer;
	struct PortalShadowImageBinding;
	struct PortalShadowImage;

	// Immutable copied D32 source map. Zero means refused; readiness follows submission.
	uint64_t QueuePortalShadowImage(
		Renderer &renderer, const PortalShadowImageBinding &binding, PortalShadowImage &&image
	);
	// Lossless source depth retained in a storage buffer, decoded by the native shadow node.
	// Subnormal samples use raw D32 storage because fragment output can flush them.
	// Shares import CPU/GPU budgets; refusal preserves the input.
	uint64_t QueuePackedPortalShadowImage(
		Renderer &renderer, const PortalShadowImageBinding &binding, PortalShadowImage &&image
	);
	// Reports whether an accepted shadow image has finished device upload.
	bool IsPortalShadowImageReady(const Renderer &renderer, uint64_t handle);
	// Retires a shadow-image handle and its resident resources.
	bool DropPortalShadowImage(Renderer &renderer, uint64_t handle);
}

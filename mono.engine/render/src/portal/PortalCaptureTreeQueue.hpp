#pragma once

// Imported portal capture trees on a renderer.
//
// A capture tree is an authenticated set of nested portal captures (a room and
// the rooms seen through its portals). Importing one queues every node's layer
// set.
//
//     const uint64_t tree = render::QueuePortalCaptureTree(renderer, root, std::move(captured));
//     if (const auto *imported = render::FindPortalCaptureTree(renderer, tree)) { ... }
//     render::DropPortalCaptureTree(renderer, tree);
//
// @tier L12 · client

#include <cstdint>

namespace engine::render {

	class Renderer;
	struct PortalImageBinding;
	struct PortalCaptureTree;
	struct ImportedPortalCaptureTree;

	// Imports an authenticated tree into independent groups. Zero means refusal;
	// older trees survive, but the supplied pixel storage may have been consumed.
	uint64_t
	QueuePortalCaptureTree(Renderer &renderer, const PortalImageBinding &root, PortalCaptureTree &&tree);
	// Queue-safe readiness: every node's uploads were successfully submitted.
	// This does not claim GPU fence completion or nested body composition parity.
	bool PortalCaptureTreeReady(const Renderer &renderer, uint64_t token);
	// Borrowed until tree retirement or renderer shutdown; null before readiness.
	const ImportedPortalCaptureTree *FindPortalCaptureTree(const Renderer &renderer, uint64_t token);
	// Retires a captured tree with its images and lens programs.
	void DropPortalCaptureTree(Renderer &renderer, uint64_t token);
}

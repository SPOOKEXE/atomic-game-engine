#pragma once

// Imported portal capture trees on a renderer.
//
// A capture tree is an authenticated set of nested portal captures (a room and
// the rooms seen through its portals). Importing one queues every node's layer
// set; leases let display and candidate owners hold it independently.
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
	// Independent display/candidate ownership, bounded to two live leases per renderer.
	// Leases keep the original charged images, without extending transport deadlines.
	// The lease owner must hard Drop on endpoint or authorization retirement.
	uint64_t AcquirePortalCaptureTreeLease(Renderer &renderer, uint64_t token);
	// Releases one independently owned tree lease.
	void ReleasePortalCaptureTreeLease(Renderer &renderer, uint64_t lease);
	// Release the original import owner. Hard Drop revokes every lease as well.
	void ReleasePortalCaptureTree(Renderer &renderer, uint64_t token);
	// Revokes the import owner and all leases for a captured tree.
	void DropPortalCaptureTree(Renderer &renderer, uint64_t token);
}

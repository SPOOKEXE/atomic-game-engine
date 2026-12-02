#pragma once

// Composing imported portal capture trees on a renderer.
//
// Composition draws the destination body through an imported tree into one
// owned root image, either at once or as a job that asks the host for each
// node's source shadow map. Preparation admits every source shadow ahead of a
// pose, so later compositions reuse the uploaded maps.
//
//     uint64_t job = 0;
//     auto status = render::BeginPortalCaptureTreeComposition(renderer, tree, body, job);
//     const auto progress = render::PollPortalCaptureTreeComposition(renderer, job);
//     render::CancelPortalCaptureTreeComposition(renderer, job);
//
// @tier L12 · client

#include <engine/render/portal/PortalCaptureTreeCompose.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::render {

	class Renderer;
	struct View;
	struct PortalShadowImage;
	struct PortalShadowSnapshot;

	// Composes current body through an admitted tree, returning an owned root image.
	// Child cameras must clip their mapped entrance. Failure preserves existing images.
	uint64_t ComposePortalCaptureTree(Renderer &renderer, uint64_t token, const View &rootBody);
	// Copies body geometry, palettes and content-owner mappings; captured lighting replaces
	// caller lights. One job owns at most the tree metadata byte limit in copied work.
	// Unsupported borrowed inputs are refused. Tree retirement cancels its job.
	// Pending with no request waits for submitted GPU work. BudgetExceeded can be retried.
	// Invalid responses preserve the pending request; only Poll transfers a completed image.
	PortalTreeCompositionStatus
	BeginPortalCaptureTreeComposition(Renderer &renderer, uint64_t tree, const View &rootBody, uint64_t &job);
	// Transfers completed composition progress and its image once.
	PortalTreeCompositionProgress PollPortalCaptureTreeComposition(Renderer &renderer, uint64_t job);
	// Supplies an owned source shadow image to a waiting tree job.
	PortalTreeCompositionStatus
	AcceptPortalCaptureTreeShadow(Renderer &renderer, uint64_t job, PortalShadowImage &&image);
	// The host authenticates the manifest envelope. Assembly bytes share all portal import
	// CPU admission; mismatched metadata is refused before allocation. One node assembles at a time.
	PortalTreeCompositionStatus BeginPortalCaptureTreeShadowAssembly(
		Renderer &renderer, uint64_t job, const PortalShadowSnapshot &manifest
	);
	// The final tile attempts composition. BudgetExceeded retains the complete map; Commit
	// retries without replaying tiles. Only Poll transfers a completed composition image.
	PortalTreeCompositionStatus AcceptPortalCaptureTreeShadowTile(
		Renderer &renderer, uint64_t job, uint32_t node, std::span<const std::byte> packet
	);
	// Retries composition from a complete assembled shadow map.
	PortalTreeCompositionStatus
	CommitPortalCaptureTreeShadowAssembly(Renderer &renderer, uint64_t job, uint32_t node);
	// Cancels pending requests and owned work for a composition job.
	void CancelPortalCaptureTreeComposition(Renderer &renderer, uint64_t job);

	// Two independently leased preparations admit every source shadow before a pose is copied.
	// Poll Complete means every map upload has finished; no image is transferred.
	// Requests carry accepted eye identity. The source's declared native shadow domain is
	// checked during preparation; exact all-node body/domain agreement is checked at pose Begin.
	PortalTreeCompositionStatus BeginPortalCaptureTreePreparation(
		Renderer &renderer, uint64_t tree, const View &referenceBody, uint64_t &preparation
	);
	// Reports upload completion and next missing shadow request.
	PortalTreeCompositionProgress PollPortalCaptureTreePreparation(Renderer &renderer, uint64_t preparation);
	// Supplies a complete source shadow image to a preparation.
	PortalTreeCompositionStatus
	AcceptPortalPreparedShadow(Renderer &renderer, uint64_t preparation, PortalShadowImage &&image);
	// The preparation equivalents assemble one authenticated source map before its
	// ordered GPU upload. They use the reference body's exact per-node fit.
	PortalTreeCompositionStatus BeginPortalCaptureTreePreparationShadowAssembly(
		Renderer &renderer, uint64_t preparation, const PortalShadowSnapshot &manifest
	);
	// Adds an authenticated tile to the preparation's current source map.
	PortalTreeCompositionStatus AcceptPortalPreparedShadowTile(
		Renderer &renderer, uint64_t preparation, uint32_t node, std::span<const std::byte> packet
	);
	// Admits a fully assembled source map without replaying its tiles.
	PortalTreeCompositionStatus
	CommitPortalPreparedShadowAssembly(Renderer &renderer, uint64_t preparation, uint32_t node);
	// Cancels one shadow-preparation lease and its pending uploads.
	void CancelPortalCaptureTreePreparation(Renderer &renderer, uint64_t preparation);
	// Reuses prepared GPU maps with one latest-pose snapshot and one final queue fence.
	// Existing composition Poll/Cancel APIs own completion; source maps remain reusable.
	PortalTreeCompositionStatus BeginPreparedPortalCaptureTreeComposition(
		Renderer &renderer, uint64_t preparation, const View &rootBody, uint64_t &job
	);
}

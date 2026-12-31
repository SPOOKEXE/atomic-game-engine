#pragma once

#include <engine/core/types/AABB.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {

	enum class SurfaceCaptureStatus : uint8_t { Ok, Invalid, BudgetExceeded };
	inline constexpr uint16_t NO_SURFACE_CAPTURE = UINT16_MAX;
	inline constexpr size_t MAX_SURFACE_CAPTURES = scene::MAX_SURFACES;

	// The smallest side a mirror capture is shrunk to for its screen footprint.
	inline constexpr uint32_t MIN_MIRROR_CAPTURE_EXTENT = 16;

	// The most captures one path through the plan can hold.
	inline constexpr uint32_t MAX_CAPTURE_DEPTH = 32;

	// One mirror seen from one camera. Indices identify copied inputs inside one
	// view only: no world identity or GPU handle enters the camera plan.
	struct SurfaceCaptureEntry {
		core::CFrame Frame;
		scene::CameraMatrices Matrices;
		uint32_t Width = 0;
		uint32_t Height = 0;
		uint32_t Depth = 0;
		uint16_t Source = 0;
		int16_t Slot = -1;
		int16_t Arrival = -1;
		int16_t RootSlot = -1;
		// The capture whose picture shows this one, or NO_SURFACE_CAPTURE for a root.
		uint16_t Parent = NO_SURFACE_CAPTURE;
		// One of the captures this one's picture shows, and another that its parent's shows.
		uint16_t Child = NO_SURFACE_CAPTURE;
		uint16_t Sibling = NO_SURFACE_CAPTURE;
	};

	// Every capture one view owes, in the order they were found. `Postorder`
	// lists children before their parent, which is the order they record in.
	struct SurfaceCapturePlan {
		std::vector<SurfaceCaptureEntry> Entries;
		std::vector<uint16_t> Postorder;
		std::array<uint16_t, scene::MAX_SURFACES> Roots;
		uint64_t Pixels = 0;

		// The capture that the mirror in `slot` shows inside the picture `entry`, or
		// NO_SURFACE_CAPTURE.
		uint16_t ChildOf(const SurfaceCaptureEntry &entry, size_t slot) const {
			uint16_t child = entry.Child;
			while (child != NO_SURFACE_CAPTURE && size_t(Entries[child].Slot) != slot)
				child = Entries[child].Sibling;
			return child;
		}
	};

	struct SurfaceCaptureRequest {
		std::span<const SurfaceView> Mirrors;
		core::CFrame Frame;
		glm::mat4 Projection{1};
		uint64_t PixelBudget = 0;
		uint32_t Width = 0;
		uint32_t Height = 0;
		uint32_t Depth = 0;
		// Mirror captures along one path; the total path remains bounded by Depth.
		uint32_t MirrorDepth = MAX_CAPTURE_DEPTH;
		// The most root mirrors captured. Past it the ones spanning the most
		// pixels keep their captures, lower slots first on a tie.
		uint32_t RootLimit = UINT32_MAX;
		// The larger side of the texture each root slot holds now, indexed by
		// slot; zero or a missing entry means none. A root mirror keeps a held
		// size while it still covers more than a quarter of it on screen.
		std::span<const uint32_t> Held;
		// The size of each level's captures on the picture that shows them, in (0, 1].
		float Scale = 1.0f;
		// The pixels a frame would like to stay inside, or zero for no such wish.
		// Unlike `PixelBudget`, whose excess refuses the plan, a plan over it is
		// made again smaller: a level shallower at a time, then at half the scale up
		// to three times, then with half the root mirrors.
		uint64_t PixelGoal = 0;
	};

	struct CaptureBlendSlot {
		uint32_t Slot = 0;
		uint32_t Source = 0;
		float DistanceSquared = 0;
	};

	// Sort packed slots, not copied scene rows. Equal distances keep authored
	// source order. Retained scratch and an explicit tie key avoid stable-sort allocation.
	bool OrderCaptureTransparency(
		std::span<const scene::DrawInstance> instances,
		std::span<const uint32_t> packed,
		uint32_t first,
		uint32_t count,
		const core::Vector3 &eye,
		std::vector<CaptureBlendSlot> &output
	);

	// The larger side of a mirror capture whose authored larger side is
	// `authored`, when its pane spans `needed` pixels on its parent's image.
	//
	// A capture maps its whole pane onto its texture, so the texture needs no
	// more texels than the pane covers pixels. The result is the authored size
	// halved until one more halving would drop below `needed`, and never below
	// MIN_MIRROR_CAPTURE_EXTENT: the authored size is a ceiling, and the steps are
	// powers of two so a moving pane reallocates its targets rarely. A `held`
	// size larger than that is kept until `needed` falls to a quarter of it, so a
	// pane hovering at one step's edge does not reallocate every frame.
	uint32_t MirrorCaptureExtent(uint32_t authored, uint32_t needed, uint32_t held);

	// How many pixels the larger axis of a pane's projected bounding box spans
	// on a `width` x `height` image seen through `viewProjection`. A pane with a
	// corner at or behind the eye's plane returns UINT32_MAX, since its
	// footprint has no bound.
	uint32_t PaneScreenExtent(
		const glm::mat4 &viewProjection,
		const core::Vector3 &centre,
		const core::Vector3 &first,
		const core::Vector3 &second,
		uint32_t width,
		uint32_t height
	);

	// Whether the box `frame` and `halfExtent` describe can cover the centre of
	// a pixel of a `width` x `height` image seen through `viewProjection`. A box
	// that covers none draws no fragment there, so nothing it would show is
	// ever sampled. The projected outline is tested against each centre its
	// bounds hold. Conservative: a corner at or behind the eye's plane, an
	// outline within a sixteenth of a pixel of a centre, or bounds holding more
	// than 64 centres answers true.
	bool BoxReachesPixelCentre(
		const glm::mat4 &viewProjection,
		const core::CFrame &frame,
		const core::Vector3 &halfExtent,
		uint32_t width,
		uint32_t height
	);

	// What a capture sees: its frustum, and how small a thing may look in it, as the view's own
	// `cull-frustum` asks.
	struct CaptureSight {
		graph::Frustum Frustum;
		graph::SmallestSeen Smallest;

		// @param width, height Pixels of the picture, whose projection may stretch one of them.
		static CaptureSight Of(const glm::mat4 &viewProjection, uint32_t width, uint32_t height);

		bool Sees(const scene::DrawInstance &row) const;
	};

	// Takes the rows that `sight` does not see out of `order`.
	void KeepSeen(
		std::span<const scene::DrawInstance> instances,
		const CaptureSight &sight,
		std::vector<CaptureBlendSlot> &order
	);

	// The world-space box of each packed slot a capture draws, built once a
	// frame and shared by every capture. Consecutive slots are also grouped in
	// blocks of BLOCK, each with the union of its slots' boxes, so a capture can
	// reject a whole block with one test. The box of a skinned one has room for its bones.
	struct CaptureSlotBounds {
		static constexpr uint32_t BLOCK = 16;
		std::vector<core::AABB> Slots;
		std::vector<core::AABB> Blocks;
		// Whether each slot shows at any size, see `graph::ShowsWhenSmall`, and of each block the
		// widest diagonal of a box, or endless where one of them does.
		std::vector<uint8_t> ShowsSmall;
		std::vector<float> Widest;

		// Bounds packed slots [0, count), where `packed[slot]` indexes `instances`.
		// Returns false, leaving nothing built, when a slot names no instance.
		bool Build(
			std::span<const scene::DrawInstance> instances, std::span<const uint32_t> packed, uint32_t count
		);

		void Clear();

		// Appends one box as the next slot.
		void Add(const core::AABB &box, bool showsSmall = true);
	};

	// Sets `mask[slot]` to 1 for each bounded slot whose box `sight` may see
	// and 0 for the rest, and returns how many may be seen. Conservative: a slot
	// that is visible and covers a sample or more is never cleared.
	uint32_t
	CullCaptureSlots(const CaptureSlotBounds &bounds, const CaptureSight &sight, std::vector<uint8_t> &mask);

	// Walks the mirrors visible from the view and, inside each capture, the ones
	// visible from its reflected camera, depth first in slot order. The path is
	// a fixed MAX_CAPTURE_DEPTH stack and MAX_SURFACE_CAPTURES bounds the total,
	// which also bounds work for tiny images with many visible panes. Failure
	// clears the partial plan before any target can be allocated.
	SurfaceCaptureStatus PlanSurfaceCaptures(const SurfaceCaptureRequest &request, SurfaceCapturePlan &plan);

	// The inputs PlanSurfaceCaptures reads, as a stable per-view cache key.
	uint64_t SurfaceCaptureSignature(const SurfaceCaptureRequest &request);
}

#pragma once

// Wormhole mouths: authored data and the bounded value snapshot a renderer reads.
//
// A `Wormhole` is one mouth. Its `Destination` names the other mouth, and the
// pair is one throat: the mouth that names the other is side A, the mouth it
// names is side B, and the throat's shape comes from side A. The 4D surface,
// the geodesic march and the lens table live in `engine::wormhole` (L2); this
// file only holds what an author sets and resolves it into copies, so a
// headless world means the same thing and no world pointer reaches a renderer.
//
// Planar `Portal` is a separate path and is untouched by this one.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::scene {

	// The mouth's 3D shape. Mirrors `wormhole::ShapeKind` by ordinal; the
	// renderer converts, because this module does not link `wormhole`.
	//
	// Size per shape: Sphere X = radius. Disc X = radius, Z = rim rounding.
	// Box XYZ = half extents. Prism X = half side of an equilateral triangle in
	// XY, Z = half depth. Torus X = ring radius, Y = tube radius. Cylinder
	// X = radius, Z = half height. Z is the through axis.
	enum class WormholeShape : uint8_t { Sphere, Disc, Box, Prism, Torus, Cylinder };

	// One wormhole mouth, placed by its `Transform`.
	//
	// @since v0.26
	struct Wormhole {
		// The other mouth. A mouth naming another `Wormhole` is side A of that
		// pair. `NULL_ENTITY`, a deleted mouth or a non-mouth draws nothing.
		// An entity, like `Portal::Destination`, because both mouths are in one
		// store; the far world is `DestinationWorld`.
		ecs::Entity Destination;

		// Which world side B shows, or an invalid name for this one. Read by
		// nothing yet: cross-world wormholes are a later phase.
		core::Name DestinationWorld = {};

		// Shape dimensions in studs, per `WormholeShape`.
		core::Vector3 Size{1.0f, 1.0f, 1.0f};

		// Half-length of the throat along w. Floored at 1 mm where it is read.
		float Depth = 0.5f;

		// Throat cross-section scale at its middle. Below 1 pinches, above 1 bulges.
		float Squash = 1.0f;

		// Smooth-union radius at both rims. Capped at Depth where it is read.
		float Softness = 0.1f;

		// Radius beyond which space is flat. Zero derives three times the shape's
		// bounding radius.
		float LensRadius = 0.0f;

		WormholeShape Shape = WormholeShape::Sphere;

		// False removes the pair from every snapshot.
		bool Enabled = true;

		// Explicit padding retained for the authored component layout.
		uint8_t Reserved[2] = {};
	};

	// One resolved mouth pair, copied across the presentation boundary.
	struct WormholeState {
		// World frames of mouth A and mouth B.
		core::CFrame FrameA;
		core::CFrame FrameB;
		// Store-local ids of the two mouths; never leave the process. The
		// renderer keys its per-mouth captures on them.
		uint64_t EntityA = 0;
		uint64_t EntityB = 0;
		core::Vector3 Size{1.0f, 1.0f, 1.0f};
		float Depth = 0.5f;
		float Squash = 1.0f;
		float Softness = 0.1f;
		// The authored lens radius; zero still means derived.
		float LensRadius = 0.0f;
		WormholeShape Shape = WormholeShape::Sphere;
	};

	// Pairs per presentation snapshot. Each pair costs two environment cubes
	// and a per-pixel march, so the snapshot is bounded like the lens list.
	inline constexpr size_t MAX_SCENE_WORMHOLES = 8;

	// Resolves enabled, linked mouth pairs in ascending entity order of mouth A.
	// A pair named from both ends is reported once, from the lower id. A mouth
	// already in an earlier pair is skipped. Non-finite or degenerate frames
	// are refused.
	//
	// @return How many leading entries of `out` were written.
	size_t ResolveWormholes(const ecs::Store &store, std::span<WormholeState> out);

	// Registers `scene.Wormhole` with its validating writer and reader.
	void RegisterWormholeComponents();

	// Registers the `Wormhole` class under `PVInstance` with its properties.
	void RegisterWormholeClasses(ecs::ClassId pvInstance);
}

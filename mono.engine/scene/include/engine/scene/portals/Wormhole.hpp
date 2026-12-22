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
// Cross-world mouths use a local stand-in: a mouth with a valid
// `DestinationWorld` is this world's real mouth,
// and the mouth it names is a stand-in placed where the far world's mouth is.
// The pair is resolved and drawn as usual; the stand-in's side is marked
// remote, its cube comes from the far world's renderer, nothing is captured
// or released through it here, and a rider that commits to it continues on
// the far world's server. Each world authors its own half the same way.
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

	// The mouth's 3D shape. Mirrors `wormhole::ShapeKind` by ordinal, and is
	// cast to it where scene and the renderer call the `wormhole` library.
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
		// An entity because both mouths are in one store; the far world is
		// `DestinationWorld`.
		ecs::Entity Destination;

		// The world the other mouth is really in, or an invalid name for this
		// one. When valid, `Destination` is a local stand-in for that world's
		// mouth: it is placed where the far mouth is, its side shows the far
		// world, and this mouth's throat parameters define the pair. Exact
		// when both worlds share
		// a coordinate frame, otherwise the far frame is baked into the
		// stand-in's placement. Traversal does not depend on it, because a
		// rider's state is mouth-local.
		core::Name DestinationWorld = {};

		// Shape dimensions in studs, per `WormholeShape`. Each in (0, 100000];
		// read with a 1 mm floor.
		core::Vector3 Size{1.0f, 1.0f, 1.0f};

		// Half-length of the throat along w, in studs. Read as [1 mm, 10]
		// whatever the shape's size. A throat long against its cross-section
		// takes more march steps in the lens pass.
		float Depth = 0.5f;

		// Throat cross-section scale at its middle, [0.25, 3]. Below 1 pinches,
		// above 1 bulges.
		float Squash = 1.0f;

		// Smooth-union radius at both rims. Read as [a fifth of the throat's
		// feature length, the smaller of Depth and a quarter of the shape's
		// bounding size]: zero is the hardest edge allowed, never a crease.
		float Softness = 0.1f;

		// Radius of the lens sphere. Zero or below is automatic, 1.5 times the
		// shape's bounding radius; an explicit value is read within [1.1, 8]
		// bounding radii.
		float LensRadius = 0.0f;

		WormholeShape Shape = WormholeShape::Sphere;

		// False removes the pair from every snapshot.
		bool Enabled = true;

		// Explicit padding retained for the authored component layout.
		uint8_t Reserved[2] = {};
	};

	// `WormholeState::RemoteSide` of a pair whose mouths are both in this world.
	inline constexpr uint8_t WORMHOLE_LOCAL_PAIR = 2;

	// One resolved mouth pair, copied across the presentation boundary. Its
	// throat fields are the effective values (`wormhole::Sanitized`), and
	// LensRadius is the effective radius, never zero.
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
		// The side (0 A, 1 B) whose mouth is a stand-in for a mouth in
		// RemoteWorld, or WORMHOLE_LOCAL_PAIR.
		uint8_t RemoteSide = WORMHOLE_LOCAL_PAIR;
		// The far world of a cross-world pair; invalid otherwise. Process-local.
		core::Name RemoteWorld;
	};

	// Pairs per presentation snapshot. The renderer draws only the nearest
	// few (each costs two environment cubes and a per-pixel march), so this
	// bounds the copy and the traversal list, not the GPU cost.
	inline constexpr size_t MAX_SCENE_WORMHOLES = 16;

	// A parked rider, copied for drawing: the renderer draws its entities at
	// their lens-apparent place and keeps them out of the mouth cubes.
	struct WormholeRiderState {
		uint64_t Entity = 0;
		// Index into WorldLighting::Wormholes.
		uint32_t Pair = 0;
		float Position[4] = {};
	};
	inline constexpr size_t MAX_SCENE_WORMHOLE_RIDERS = 32;

	// The active camera's own throat state, when it is a rider. The renderer
	// then draws the whole frame as one march from this point.
	struct WormholeEyeState {
		bool Inside = false;
		uint8_t EntrySide = 0;
		uint32_t Pair = 0;
		float Position[4] = {};
		// The images of the entry mouth's local X, Y, Z axes on the surface.
		float Axes[12] = {};
	};

	struct WormholeRider;

	// Fills `eye` from a camera rider of one of `pairs`, for an eye with no
	// entity behind it (Studio's free camera). False, with `eye` untouched,
	// when its pair is not in `pairs`.
	bool
	WormholeEyeOf(const WormholeRider &rider, std::span<const WormholeState> pairs, WormholeEyeState &eye);

	// Copies parked riders and the active camera's throat state for the pairs
	// already resolved into `pairs`, then an observer's published ridings for
	// bodies with no local rider. Riders of pairs not in `pairs` are skipped.
	//
	// @return How many leading entries of `riders` were written.
	size_t ResolveWormholeRiders(
		const ecs::Store &store,
		std::span<const WormholeState> pairs,
		std::span<WormholeRiderState> riders,
		WormholeEyeState &eye
	);

	// Resolves enabled, linked mouth pairs in ascending entity order of mouth A.
	// A pair named from both ends is reported once, from the lower id. A mouth
	// already in an earlier pair is skipped. Non-finite or degenerate frames
	// are refused, and so is a pair whose two mouths both name a world. A
	// cross-world pair takes its throat from the mouth that names the world.
	// A mouth marked `OutsideWorld` (see WorldMembership.hpp) opens nothing.
	//
	// @return How many leading entries of `out` were written.
	size_t ResolveWormholes(const ecs::Store &store, std::span<WormholeState> out);

	// Registers `scene.Wormhole` with its validating writer and reader.
	void RegisterWormholeComponents();

	// Registers the `Wormhole` class under `PVInstance` with its properties.
	void RegisterWormholeClasses(ecs::ClassId pvInstance);
}

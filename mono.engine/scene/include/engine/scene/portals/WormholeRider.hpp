#pragma once

// Throat riders and the crossing log: the ECS side of wormhole traversal.
//
// `physics` steps these (`engine/physics/Wormholes.hpp`); this file only holds
// the state, so `scene` keeps its dependency list and a headless world means
// the same thing. The snapshot copies a renderer reads are in `Wormhole.hpp`.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/portals/Wormhole.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::scene {

	// What a rider is, which decides how it is parked and how it moves.
	enum class WormholeRiderKind : uint8_t {
		// A simulated body: parked out of physics, carries its speed.
		Body,
		// A character's root body: parked, speed and heading from its move input.
		Character,
		// A part moved by a script or tween: moves by what its owner writes.
		Kinematic,
		// A camera: moves by what its controller writes, or follows its subject.
		Camera,
	};

	// A body or camera whose reference point is in a mouth's throat region.
	//
	// The state is the library rider's (`engine::wormhole`): a point on the 4D
	// surface in mouth-local coordinates of the pair, a unit tangent direction,
	// a speed, and three tangent axes that are the images of the entry mouth's
	// local axes. Doubles, because a 1 mm throat is crossed in sub-millimetre
	// steps. Side B's chart is mouth B's frame reflected: a library point p on
	// side B is world `FrameB * (R * p)` with R `wormhole::ChartReflection`
	// (through the centre for a sphere, across the mouth plane otherwise).
	// That reflection is what makes passing through orientation-preserving
	// and a doorway with two equal frames a straight pass.
	//
	// A parked body keeps its `Transform` at the projection of the state (side
	// by the sign of w, through that mouth) with its entry rotation, and loses
	// `Simulated`, `Motion` and `Collider` until it leaves; the removed values
	// are held here. No wire form: same-world riders are local to the authority.
	//
	// @since v0.26
	struct WormholeRider {
		// The pair, by its two mouths.
		ecs::Entity MouthA;
		ecs::Entity MouthB;
		double Position[4] = {};
		double Direction[4] = {};
		double Axes[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
		double Speed = 0.0;
		// Where the body was in world when it entered, for the crossing map.
		core::CFrame Entry;
		// The parameters the state was last stepped on, so a live edit rescales it.
		core::Vector3 Size{1.0f, 1.0f, 1.0f};
		float Depth = 0.5f;
		float Squash = 1.0f;
		float Softness = 0.1f;
		// Angular velocity at entry, in the entry mouth's chart.
		core::Vector3 Angular;
		// The collider removed while parked.
		Collider Parked;
		WormholeShape Shape = WormholeShape::Sphere;
		WormholeRiderKind Kind = WormholeRiderKind::Body;
		// 0 entered through A, 1 through B.
		uint8_t EntrySide = 0;
		// The side holding authority: 0 A, 1 B. Moves only past the band.
		uint8_t AuthoritySide = 0;
		// A crossing was offered (w changed sign) and is not yet committed.
		bool Offered = false;
		bool HadCollider = false;
		bool WasSimulated = false;
		bool HadMotion = false;
	};

	// Bookkeeping for things moved by an owner rather than by physics: a
	// camera's controller, a script or a tween. A relative owner (a fly
	// camera) adds to what was written last, so its step is its write minus
	// that. An absolute owner (a script or tween setting CFrame, a scriptable
	// camera) writes poses in its own chart, so its step is its write minus its
	// previous write, turned by Chart. Either keeps moving smoothly after its
	// pose was mapped through a mouth. A throat wall does not move in XYZ while
	// w changes, so the two cannot be told apart from the poses alone.
	//
	// @since v0.26
	struct WormholeTraveller {
		// The pose this system wrote last.
		core::CFrame Written;
		// The pose the owner wrote last, in its own chart.
		core::CFrame Intended;
		// Rotation from the owner's chart into the world, accumulated over crossings.
		core::CFrame Chart;
		// Whether the owner writes absolute poses.
		bool Absolute = false;
	};

	// One step of the authority protocol at a throat's centre, recorded for
	// same-world play. Cross-world play hands these to the transfer protocol.
	enum class WormholeCrossingKind : uint8_t {
		// w changed sign: the far side is offered authority.
		Offer,
		// The rider went past the band on the far side: authority moved.
		Commit,
		// The rider came back across w = 0 before the band: the offer is withdrawn.
		Cancel,
	};

	struct WormholeCrossing {
		ecs::Entity Rider;
		WormholeCrossingKind Kind = WormholeCrossingKind::Offer;
		// The side authority moves to (Offer, Commit) or stays on (Cancel): 0 A, 1 B.
		uint8_t Side = 0;
	};

	// The crossings recorded since the last read. A resource; whoever consumes
	// them clears the list. Capped, so an unread log cannot grow without bound.
	//
	// @since v0.26
	struct WormholeCrossingLog {
		std::vector<WormholeCrossing> Events;
		// Every event ever recorded, kept when Events is trimmed.
		uint64_t Total = 0;
	};
	inline constexpr size_t MAX_WORMHOLE_CROSSING_EVENTS = 1024;

	// One static box of a doorway mouth's frame (`wormhole::FramePieces`).
	// Created and moved by `physics::PlaceWormholeFrames` on a bare entity, so
	// it is never saved; the mouth's own `Transform` places it.
	//
	// @since v0.26
	struct WormholeFramePiece {
		ecs::Entity Mouth;
		uint32_t Index = 0;
	};

	// Registers the rider, traveller and frame piece types.
	void RegisterWormholeRiderComponents();
}

#pragma once

// Throat riders and the crossing log: the ECS side of wormhole traversal.
//
// `physics` steps these (`engine/physics/Wormholes.hpp`); this file only holds
// the state, so `scene` keeps its dependency list and a headless world means
// the same thing. The snapshot copies a renderer reads are in `Wormhole.hpp`.
//
// @tier L7 · shared

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/portals/Wormhole.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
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
	// (across the mouth plane, for every shape).
	// That reflection is what makes passing through orientation-preserving
	// and a doorway with two equal frames a straight pass.
	//
	// A parked body keeps its `Transform` at the projection of the state (side
	// by the sign of w, through that mouth) with its entry rotation, and loses
	// `Simulated`, `Motion` and `Collider` until it leaves; the removed values
	// are held here. No wire form: observers read `WormholeRiding`, and a
	// cross-world handoff carries `WormholeCarry`.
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
		// A cross-world handoff sealed this state: the rider is not stepped
		// until the transfer commits (the body leaves) or is cancelled.
		bool Sealed = false;
	};

	// The replicated view of a body rider, written by the authority every tick
	// a `WormholeRider` exists and removed with it. A remote observer draws the
	// body at its lens-apparent place from it, and a client predicting that
	// body adopts it as its own rider, so prediction continues through the
	// throat instead of starting over. Mouths are entity ids, which a replica
	// shares with its authority.
	//
	// @since v0.26
	struct WormholeRiding {
		ecs::Entity MouthA;
		ecs::Entity MouthB;
		double Position[4] = {};
		double Direction[4] = {};
		double Axes[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
		double Speed = 0.0;
		WormholeRiderKind Kind = WormholeRiderKind::Body;
		uint8_t EntrySide = 0;
		uint8_t AuthoritySide = 0;
		bool Offered = false;
	};

	// The throat state of a character a client predicts for itself without
	// simulating it: a replica's local player (`client::LocalPlayerPrediction`).
	// The pose and velocity stay with the prediction; this holds the rider
	// while the prediction rides a throat. `physics::StepPredictedThroat`
	// steps it. Mouths are entity ids, which a replica shares with its authority.
	//
	// @since v0.26
	struct PredictedThroat {
		WormholeRider Rider;
		bool Riding = false;
	};

	// Copies a rider into its replicated view.
	WormholeRiding RidingOf(const WormholeRider &rider);

	// A rider's state carried by a cross-world handoff, relative to the
	// source's real mouth: side 0 is the mouth the source world owns, side 1
	// its stand-in. The destination's own pair has these the other way round,
	// so `AdmitWormholeCarry` maps side 0 onto its stand-in. Everything is
	// mouth-local, so the two worlds need not share coordinates for traversal.
	//
	// @since v0.26
	struct WormholeCarry {
		double Position[4] = {};
		double Direction[4] = {};
		double Axes[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
		double Speed = 0.0;
		core::CFrame Entry;
		core::Vector3 Size{1.0f, 1.0f, 1.0f};
		float Depth = 0.5f;
		float Squash = 1.0f;
		float Softness = 0.1f;
		core::Vector3 Angular;
		// The parked collider in its registered codec, empty when none.
		std::vector<std::byte> Collider;
		// The source's real mouth frame, to pick between several pairs to one world.
		core::CFrame SourceMouth;
		WormholeShape Shape = WormholeShape::Sphere;
		WormholeRiderKind Kind = WormholeRiderKind::Body;
		uint8_t EntrySide = 0;
		uint8_t AuthoritySide = 0;
		bool Offered = false;
		bool WasSimulated = false;
		bool HadMotion = false;
	};

	// Writes a carry into a bounded wire form, and reads it back. A read
	// refuses non-finite values, unknown enums and oversized collider bytes.
	void WriteWormholeCarry(core::ByteWriter &writer, const WormholeCarry &carry);
	bool ReadWormholeCarry(core::ByteReader &reader, WormholeCarry &out);

	// Captures the body rider on `entity` of a cross-world pair. False when
	// there is none or its pair is not cross-world.
	bool CaptureWormholeCarry(const ecs::Store &store, ecs::Entity entity, WormholeCarry &out);

	// Makes an admitted body a rider of this world's pair to `sourceWorld`: it
	// is parked, and its `Transform` is put at the rider's projection. With
	// several pairs to that world, the one whose stand-in is nearest the
	// carry's source mouth. False, with the body untouched, when there is none.
	bool AdmitWormholeCarry(
		ecs::Store &store, ecs::Entity entity, const WormholeCarry &carry, core::Name sourceWorld
	);

	// One cross-world mouth this world owns, for interest and image demand.
	struct WormholeRoute {
		// This world's real mouth and the stand-in for the far one.
		ecs::Entity Mouth;
		ecs::Entity StandIn;
		core::CFrame MouthFrame;
		core::CFrame StandInFrame;
		// Radius of the sphere around each mouth inside which a body or eye
		// can reach the throat or see through it: the lens bound.
		float Reach = 0.0f;
		core::Name DestinationWorld;
	};

	// Appends every resolved cross-world pair in this store.
	void GatherWormholeRoutes(const ecs::Store &store, std::vector<WormholeRoute> &out);

	// One camera-arm piece past a stand-in mouth, cast in the far world. The
	// stand-in sits where the far mouth is, so the piece is in the far
	// world's coordinates as it is.
	//
	// @since v0.26
	struct WormholeFarCast {
		// The stand-in the piece leaves through.
		ecs::Entity StandIn;
		// The far world, as `WormholeState::RemoteWorld` names it.
		core::Name World;
		core::Vector3 Origin;
		// Unit length.
		core::Vector3 Direction;
		float Length = 0.0f;
		// The answer: whether a solid surface is within `Length`, and where.
		bool Hit = false;
		core::Vector3 HitPosition;
		core::Vector3 HitNormal;
	};

	// Far-world casts a world's camera scripts asked for, and the host's
	// answers. A resource. `physics::AskWormholeArm` writes `Asked`, one per
	// stand-in, and reads `Answered`; a host holding the far worlds calls
	// `physics::ServeWormholeFarCasts` between frames, which answers what was
	// asked and clears it. Never saved: world names are process-local.
	//
	// @since v0.26
	struct WormholeFarCasts {
		std::array<WormholeFarCast, MAX_SCENE_WORMHOLES> Asked{};
		uint32_t AskedCount = 0;
		std::array<WormholeFarCast, MAX_SCENE_WORMHOLES> Answered{};
		uint32_t AnsweredCount = 0;
	};

	// Where the active camera's eye is when it left this world through a
	// stand-in: its `Transform` is then a point in the far world. A resource,
	// there only while the eye is away, written by
	// `physics::TraverseWormholeCameras`; a host draws the far world for it.
	// Never saved: world names are process-local.
	//
	// @since v0.27
	struct EyeWorld {
		// The stand-in the eye left through, and the only way back in for an eye
		// that follows nobody.
		ecs::Entity StandIn;
		// The far world, as `WormholeState::RemoteWorld` names it.
		core::Name World;
	};

	// Where a world that `EyeWorld` says its eye has left is heard from: the
	// mouth the eye went in by, or `eye` when the eye is in this world.
	//
	// @since v0.27
	core::Vector3 EarOf(const ecs::Store &store, const core::Vector3 &eye);

	// Bookkeeping for things moved by an owner rather than by physics: a
	// camera's controller, a script or a tween. A relative owner (a fly
	// camera) adds to what was written last, so its step is its write minus
	// that. An absolute owner (a script or tween setting CFrame, a scriptable
	// camera) writes poses in its own chart, so its step is its write minus its
	// previous write, turned by Chart; one that reads its mapped pose back and
	// writes relative to it is taken as relative from then on (its write lands
	// nearer the pose written for it than its chart puts it). Either keeps
	// moving smoothly after its pose was mapped through a mouth. A throat wall
	// does not move in XYZ while w changes, so the two cannot be told apart
	// from the poses alone.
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
		// Whether this is an eye on an arm behind the body it follows: Written is
		// then where the arm's end came out, Intended where it would be with no
		// mouth in the way, for a frame in which nobody places the camera, and
		// Chart the drawn frame of the body it was placed for.
		bool Following = false;
	};

	// Where a camera's owner left it: its `Transform`, but the straight end of a
	// following eye's arm while `Transform` is still that arm folded through a
	// mouth, which is not a pose its owner wrote.
	//
	// @return Identity for an entity with no `Transform`.
	// @since v0.27
	core::CFrame OwnerPoseOf(const ecs::Store &store, ecs::Entity camera);

	// An eye its owner places itself every frame with no entity behind it, such
	// as Studio's free camera: the pose last handed back and its throat state.
	// `physics::RideFreeEye` steps it.
	//
	// @since v0.26
	struct FreeEyeRide {
		core::CFrame Written;
		// Set while the eye is inside a throat (`WormholeRiderKind::Camera`).
		std::optional<WormholeRider> Rider;
		bool Known = false;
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

	// One entry of `WormholeCrossingLog`: which rider took which protocol
	// step, toward which side.
	struct WormholeCrossing {
		// The riding body.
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

	// Registers the rider, riding, traveller and frame piece types.
	void RegisterWormholeRiderComponents();
}

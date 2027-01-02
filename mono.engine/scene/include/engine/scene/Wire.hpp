#pragma once

// What a replicated component looks like on a datagram, and what that costs.
//
// **A `Transform` is a `core::CFrame` and a `core::CFrame` is twenty-eight
// bytes**, which is most of every delta a moving world produces. Twelve of them
// are a position nobody can see to the last micrometre and sixteen are a unit
// quaternion, which carries one redundant number: its own length. So a position
// crosses as three fixed-point values on a stated grid and a rotation crosses as
// *smallest-three* - the largest component dropped, the other three sent, the
// dropped one recovered from unit length - and twenty-eight bytes become ten.
// `Motion` is two `Vector3`s and becomes twelve.
//
// **This is what goes on the wire and never what goes in the store.** The
// server is authoritative and a quantised value must not feed back into its own
// simulation, or `just determinism` and `just replay-check` stop being
// byte-identical. That is why these live in `ecs::WireFormat` rather than over
// `TypeDescriptor::Write`: a codec fitted over the file serialisation would make
// every recording lossy, and the replay check would go on passing because it
// would be comparing one lossy file against another. `ecs/TypeDescriptor.hpp`
// carries the rest of that argument.
//
// **The grid's step is a sixteenth of a metre**, so what stands on whole, half
// and quarter metres is where the server has it, and a floor and the wall on it
// meet. A step that is no power of two would move every one of them.
// `WorldBounds::HalfExtent` says how far a world goes; `WireCoversWorld` says
// whether a world of that size fits the grid.
//
// **Two kinds of position cross as three floats, marked by the one axis code the
// grid never uses.** One outside the grid arrives where it is instead of against a
// wall at the grid's edge. And one that somebody chose, in thousandths or in
// 512ths of a metre, with a rotation the four bytes hold as it is: what is built
// from such parts would else be up to three centimetres apart on a client, for a
// body to trip over. What moves passes such a place by chance alone, so it stays
// in the short form. A
// velocity outside its grid is clamped and never wrapped. Every decode clamps
// as well as every encode, because the bits arriving from a peer are not the
// bits an encoder wrote.
//
// @tier L7 · shared

#include <engine/ecs/TypeDescriptor.hpp>

#include <cstdint>

namespace engine::scene {

	// Steps from the origin to the far edge, on each axis, for every
	// sixteen-bit quantity here.
	//
	// **32767 of the 32768 a signed sixteen-bit code offers, and the one that
	// is dropped buys symmetry, and marks a wide position.** With all 32768 the negative edge would reach
	// one step further than the positive one, so `+HalfExtent` would not be
	// representable, an entity pinned against the far wall - which is exactly
	// where `Bounce` puts one - would decode a whole step short, and the error
	// bound below would need two halves. One code is a cheaper price than a
	// bound with an exception in it.
	inline constexpr int32_t WIRE_STEPS = 32767;

	// Metres between two adjacent position codes. A power of two, so a place on the
	// grid is exact at both ends.
	inline constexpr float WIRE_POSITION_STEP_METRES = 0.0625f;

	// How far the position grid reaches from the origin, in metres: 2047.9375. A
	// position past it on any axis crosses in the wide form.
	inline constexpr float WIRE_POSITION_HALF_EXTENT_METRES =
		static_cast<float>(WIRE_STEPS) * WIRE_POSITION_STEP_METRES;

	// The farthest from the origin a position may cross at, in metres, on each
	// axis. A float is already 64 m coarse here. It bounds what a peer can put
	// in a world, so that a square of it is still finite.
	inline constexpr float WIRE_POSITION_LIMIT_METRES = 1'073'741'824.0f;

	// The most a decoded coordinate on the grid differs from the one encoded, in
	// metres. One in the wide form is exact.
	//
	// **Half a step, everywhere in the world including both edges** - 3.125 cm
	// at the extent above. Per axis, so the worst case on a 3D distance is
	// sqrt(3) of it, 5.42 cm. Stated rather than hoped for, and
	// `engine.scene.wire` measures it across the whole extent rather than
	// trusting this line.
	inline constexpr float WIRE_POSITION_ERROR_METRES = WIRE_POSITION_STEP_METRES * 0.5f;

	// The largest a quaternion's second-largest component can be.
	//
	// One over root two. Whichever component of a unit quaternion is largest is
	// at least a half, and the other three are therefore each no larger than
	// this - which is the whole reason smallest-three costs less than sending
	// four components of the same precision.
	inline constexpr float WIRE_ROTATION_LIMIT = 0.70710678118654752440f;

	// Steps from zero to `WIRE_ROTATION_LIMIT`, for each of the three
	// components that are sent.
	//
	// 511 of the 512 a ten-bit signed field offers, dropped for the symmetry
	// `WIRE_STEPS` explains. Ten bits each plus a two-bit index for the
	// component that was left out is exactly thirty-two, so a rotation is one
	// four-byte word rather than four floats.
	inline constexpr int32_t WIRE_ROTATION_STEPS = 511;

	// The most a decoded rotation differs from the one encoded, in radians.
	//
	// **0.24 degrees, and it is derived rather than measured.** Each sent
	// component lands within half a step, so the three of them are within
	// sqrt(3)/2 of a step - 0.0012. The dropped component is recovered as
	// sqrt(1 - s), whose error is the error in `s` over twice the component
	// itself; that component is at least a half, so the division at most
	// doubles nothing and the term is at most 0.0017. Together the quaternion
	// moves by at most 0.0021, and an angle is twice the quaternion distance.
	//
	// A sweep over four hundred thousand random orientations plus every
	// equal-component case reaches 0.00408, so this is a bound with three per
	// cent of room in it rather than a comfortable one. `engine.scene.wire`
	// asserts both halves: that nothing exceeds it, and that something comes
	// close enough for it to mean anything.
	inline constexpr float WIRE_ROTATION_ERROR_RADIANS = 0.0042f;

	// How fast the linear velocity grid reaches, in metres per second.
	//
	// Faster than anything this engine simulates, because the cost of reaching
	// too far is precision nobody notices and the cost of reaching too short is
	// a projectile that arrives slower than it left.
	inline constexpr float WIRE_LINEAR_HALF_EXTENT_METRES_PER_SECOND = 256.0f;

	// The most a decoded linear velocity differs from the one encoded.
	//
	// **3.9 mm/s, and the number to compare it against is the position grid
	// rather than zero.** Over one tick of a 60 Hz world that is 65 micrometres
	// of travel - fifteen times below `WIRE_POSITION_ERROR_METRES` - so a
	// velocity quantised this coarsely cannot be seen in any position derived
	// from it within a tick. That is the whole justification for velocity
	// having a grid of its own rather than the position one.
	inline constexpr float WIRE_LINEAR_ERROR_METRES_PER_SECOND =
		WIRE_LINEAR_HALF_EXTENT_METRES_PER_SECOND / static_cast<float>(WIRE_STEPS) * 0.5f;

	// How fast the angular velocity grid reaches, in radians per second.
	// Ten turns a second, which is past what anything readable spins at.
	inline constexpr float WIRE_ANGULAR_HALF_EXTENT_RADIANS_PER_SECOND = 64.0f;

	// The most a decoded angular velocity differs from the one encoded, in
	// radians per second. Just under a milliradian.
	inline constexpr float WIRE_ANGULAR_ERROR_RADIANS_PER_SECOND =
		WIRE_ANGULAR_HALF_EXTENT_RADIANS_PER_SECOND / static_cast<float>(WIRE_STEPS) * 0.5f;

	// How long a position integrated from a decoded velocity stays better than
	// the decoded position it started from, in seconds.
	//
	// **A quarter of a second, and it stays well below the position error.**
	// Interpolating between two decoded poses keeps the error inside
	// `WIRE_POSITION_ERROR_METRES` whatever the elapsed time. *Integrating*
	// does not: the position error is the one it started with plus
	// `WIRE_LINEAR_ERROR_METRES_PER_SECOND` times the seconds since, so it grows
	// linearly and the bound is a function of time rather than of the grid.
	// The position grid reaches 2 km so that the authored NonEuclidean worlds
	// fit. Keeping the 256 m/s velocity grid preserves useful local movement
	// precision: over this quarter-second cap it adds 0.98 mm, well below the
	// 3.125 cm positional uncertainty. Per axis and on a 3D distance alike.
	//
	// Past the cap the presentation chooses to hold rather than extend a guess;
	// `replication::InterpolationSettings::ExtrapolateSeconds` owns that limit.
	// `engine.scene.wire` measures the growth rather than trusting this
	// paragraph, and `client.replicated` pins the two constants against each
	// other because `replication` may not see this header.
	inline constexpr float WIRE_DEAD_RECKON_SECONDS = 0.25f;

	// Bytes one `Transform` occupies on the wire, against twenty-eight in the
	// store: three sixteen-bit axes and one packed rotation.
	inline constexpr uint32_t WIRE_TRANSFORM_BYTES = 10;

	// Bytes one occupies in the wide form, for a position outside the grid or one
	// somebody chose: the mark, three floats and one packed rotation.
	inline constexpr uint32_t WIRE_TRANSFORM_WIDE_BYTES = 18;

	// The most bytes one occupies when it must arrive with no loss: a wide position
	// and four rotation floats. See `ecs::WireFormat::WriteExact`.
	inline constexpr uint32_t WIRE_TRANSFORM_EXACT_BYTES = 34;

	// Bytes one `Motion` occupies on the wire, against twenty-four in the
	// store: six sixteen-bit axes.
	inline constexpr uint32_t WIRE_MOTION_BYTES = 12;

	// Bytes one `Attachment` occupies on the wire, against fifty-six in the store:
	// the authored frame as seven floats.
	inline constexpr uint32_t WIRE_ATTACHMENT_BYTES = 28;

	// Whether the position grid covers a world of this size.
	//
	// A larger world still replicates. What is outside the grid costs
	// `WIRE_TRANSFORM_WIDE_BYTES` a row and leaves the pose lane, so a game that
	// plays out there wants a world origin that follows it.
	//
	// @param halfExtent The world's `WorldBounds::HalfExtent`, in metres.
	// @return `true` when every position in that world crosses in the short form.
	constexpr bool WireCoversWorld(float halfExtent) {
		return halfExtent <= WIRE_POSITION_HALF_EXTENT_METRES;
	}

	// The compact form `Transform` crosses a replication wire in.
	//
	// @return Ten bytes, three quantised axes and one packed rotation, or
	//         `WIRE_TRANSFORM_WIDE_BYTES` in the wide form. `WriteExact` takes up
	//         to `WIRE_TRANSFORM_EXACT_BYTES`.
	ecs::WireFormat TransformWire();

	// The compact form `Motion` crosses a replication wire in.
	//
	// @return Twelve bytes: three quantised linear axes and three angular ones.
	ecs::WireFormat MotionWire();

	// The form `Attachment` crosses a replication wire in: what was authored, with no
	// loss. Each machine works the world frame out from its own parts, so a read leaves
	// that field as it found it.
	//
	// @return Twenty-eight bytes: a position and a rotation in floats.
	ecs::WireFormat AttachmentWire();
}

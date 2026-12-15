#pragma once

// Where a world's zero is, so positions far out keep float precision.
//
// Every `Transform` is relative to the world's origin, a whole number of steps
// of a power-of-two size. A place in the world is `Steps * Step + Transform`.
// Moving the origin by whole steps moves every root-space position by a power
// of two times a whole number, which loses no bit for anything that ends up
// nearer the new origin. See X9 in
// `docs/system-plans/extreme-physics-streaming-spatial.md`.
//
// @tier L4 · shared

#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstdint>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::world {

	// The step a world gets when it names none, in metres.
	inline constexpr float DEFAULT_ORIGIN_STEP = 1'024.0f;
	// The smallest and largest step, in metres. Both powers of two.
	inline constexpr float MINIMUM_ORIGIN_STEP = 1.0f;
	inline constexpr float MAXIMUM_ORIGIN_STEP = 65'536.0f;
	// How many steps the origin may sit from zero on one axis. At the largest
	// step this is past the edge of any planet system a float could draw.
	inline constexpr int64_t MAXIMUM_ORIGIN_STEPS = int64_t{1} << 32;
	// How many steps one shift may move on one axis, so the distance it moves
	// is a float with no rounding.
	inline constexpr int64_t MAXIMUM_SHIFT_STEPS = int64_t{1} << 23;

	// Resource: the world's origin, and when it follows the reference.
	struct WorldOrigin {
		// Whole steps from zero on each axis.
		std::array<int64_t, 3> Steps{};
		// Metres in one step. A power of two.
		float Step = DEFAULT_ORIGIN_STEP;
		// How far the reference may get from the origin before the origin
		// moves to it, in metres. Zero means never. At least `Step` otherwise,
		// so a reference on a boundary does not move it back and forth.
		float RebaseDistance = 0.0f;
		// How far the reference points lay from their centre at the last
		// check, in metres. Wider than `RebaseDistance` leaves the origin where
		// it is: one origin cannot serve all of them.
		float Spread = 0.0f;
		// Shifts so far.
		uint32_t Shifts = 0;
	};

	// A place in the world in metres from zero, with double's precision.
	struct WorldPoint {
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
	};

	// Whether the values are ones the world accepts: a power-of-two step in
	// range, steps in range, and a finite rebase distance of zero or at least
	// one step.
	bool IsValid(const WorldOrigin &origin);

	// The world's origin, or the default one when it has none.
	WorldOrigin WorldOriginOf(const ecs::Store &store);

	// Where a position relative to the origin is in the world.
	WorldPoint WorldPointOf(const WorldOrigin &origin, const core::Vector3 &position);
	WorldPoint WorldPointOf(const ecs::Store &store, const core::Vector3 &position);

	// The position relative to the origin of a place in the world. Far from
	// the origin it rounds as float does.
	core::Vector3 LocalPositionOf(const WorldOrigin &origin, const WorldPoint &point);
	core::Vector3 LocalPositionOf(const ecs::Store &store, const WorldPoint &point);

	// Moves one owner's world-space state by `delta` metres. Called by
	// `ShiftWorldOrigin` after the origin has moved by `-delta`.
	using OriginShift = void (*)(ecs::Store &store, const core::Vector3 &delta);

	// Adds an owner's part to every shift. The owner's name orders the parts,
	// so the order does not depend on which module registered first.
	//
	// @return False for an empty name, a null shift, or a name already taken.
	bool RegisterOriginShift(std::string_view owner, OriginShift shift);

	// Moves the origin by whole steps, and every root-space position the other
	// way. Run at a barrier, before physics.
	//
	// @return False, with nothing changed, when the world's origin is not
	//         valid, the move is wider than `MAXIMUM_SHIFT_STEPS` or it would
	//         take the origin past `MAXIMUM_ORIGIN_STEPS`.
	bool ShiftWorldOrigin(ecs::Store &store, const std::array<int64_t, 3> &steps);

	// The component above. Called by `RegisterMailboxTypes`.
	void RegisterWorldOriginTypes();
}

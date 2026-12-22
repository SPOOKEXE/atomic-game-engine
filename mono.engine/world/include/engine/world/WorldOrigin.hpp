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

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstdint>
#include <optional>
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
		// How far the points the origin follows lay from their middle at the
		// last check, in metres. See `scene::FollowWorldOrigin`.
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

	// How far from the origin a position still holds a quarter of a millimetre,
	// in metres. Past it a place is kept in `FarPlace` too.
	inline constexpr float EXACT_REACH = 4'096.0f;

	// On a row the origin left far behind: where it was before float rounded
	// it, so it is there again to the bit when the origin comes back.
	struct FarPlace {
		// Metres from the world's zero.
		std::array<double, 3> At{};
		// The rounded position the last shift left it at. A row anywhere else
		// has moved since, and `At` no longer says where it is.
		core::Vector3 Written;
		// Explicit padding.
		float Reserved = 0.0f;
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

	// What to add to a position relative to `from` to have it relative to `to`.
	//
	// @return Nothing when the two are away from zero by different steps, or
	//         farther apart than `MAXIMUM_SHIFT_STEPS`.
	std::optional<core::Vector3> MoveBetween(const WorldOrigin &from, const WorldOrigin &to);

	// What to add to a position kept since the last call to have it where it was
	// in the world. For a reader that keeps positions outside the world.
	//
	// @param seen Where the world's zero was at the last call. Updated.
	// @return Nothing when the origin has not moved.
	std::optional<core::Vector3> OriginMoveSince(const ecs::Store &store, WorldPoint &seen);

	// Moves the world-space positions in one value of a component.
	using OriginPlace = void (*)(void *value, const core::Vector3 &delta);

	// Says how a component's values move, for one that arrives relative to
	// another origin and is moved before it is written.
	//
	// @return False for an invalid name, a null function, or a name taken.
	bool RegisterOriginPlace(core::Name component, OriginPlace place);

	// How a component's values move, or null when they hold no place.
	OriginPlace OriginPlaceOf(core::Name component);

	// Moves one owner's world-space state by `delta` metres. Called by
	// `ShiftWorldOrigin` after the origin has moved by `-delta`.
	using OriginShift = void (*)(ecs::Store &store, const core::Vector3 &delta);

	// Adds an owner's part to every shift. The owner's name orders the parts,
	// so the order does not depend on which module registered first.
	//
	// @return False for an empty name, a null shift, or a name already taken.
	bool RegisterOriginShift(std::string_view owner, OriginShift shift);

	// A map from places to places, `map * (place * scale)`, read before a shift
	// by `delta`, as the same map of the same places after it.
	core::CFrame ShiftedMap(const core::CFrame &map, float scale, const core::Vector3 &delta);

	// Whether a world has state in world space that no `OriginShift` moves.
	using OriginHold = bool (*)(ecs::Store &store);

	// Names a feature whose world-space state no shift moves. A world using it
	// keeps its origin where it is, which costs precision far out and puts
	// nothing in the wrong place.
	//
	// @return False for an empty name, a null test, or a name already taken.
	bool RegisterOriginHold(std::string_view feature, OriginHold holds);

	// The first feature, by name, that keeps this world's origin where it is,
	// or an empty view when it may move.
	std::string_view OriginHeldBy(ecs::Store &store);

	// Moves the origin by whole steps, and every root-space position the other
	// way. Run at a barrier, before physics.
	//
	// An active `Replica` moves even when a feature holds it: its authority
	// has moved already, and everything that arrives is relative to that.
	//
	// @return False, with nothing changed, when the world's origin is not
	//         valid, a feature holds it, the move is wider than
	//         `MAXIMUM_SHIFT_STEPS` or it would take the origin past
	//         `MAXIMUM_ORIGIN_STEPS`.
	bool ShiftWorldOrigin(ecs::Store &store, const std::array<int64_t, 3> &steps);

	// The components above. Called by `RegisterMailboxTypes`.
	void RegisterWorldOriginTypes();
}

#pragma once

// `WorldStreamingService`: which streaming cells there are, how far each has
// got, asking for a region to be kept loaded, and places that outlast a move of
// the world's origin.
//
// A lease is the caller's side of the world. The server's keeps a region sent
// to a player, or to everybody; a client's keeps what this client builds for
// itself and changes nothing on the server.
//
// Methods raise for an argument that can never be right and return nil or
// false for one that is refused.

#include <span>

namespace engine::script {
	struct InstanceMethod;

	// The service's methods:
	//
	// - `GetCellName(position)` -> string?: the cell a place is in.
	// - `GetCellsInRegion(centre, size)` -> { string }: the declared cells a box
	//   touches, in name order.
	// - `GetCellInfo(name)` -> table?: one declared cell, as this host holds it.
	// - `RequestRegion(centre, size, seconds, options?)` -> number?: a lease, or
	//   nil when its owner holds as many as it may. Options are `Purpose`, and
	//   on the server `Player` and `Priority`.
	// - `ReleaseRegion(lease)` -> boolean: gives one back.
	// - `GetStreamingStatistics()` -> table: counts for the whole world.
	// - `GetOrigin()` -> { X, Y, Z }: where position zero is in the world.
	// - `ToAbsolute(position)` -> { X, Y, Z }: where a position is in the world,
	//   whatever the origin does next. Plain numbers, so nothing is rounded.
	// - `FromAbsolute(point)` -> Vector3: the position of such a point now.
	std::span<const InstanceMethod> StreamingInstanceMethods();
}

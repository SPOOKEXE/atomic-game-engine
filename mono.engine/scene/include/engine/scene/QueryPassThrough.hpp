#pragma once

// Which queries go straight through a part that still collides.
//
// @tier L7 · shared

namespace engine::scene {
	// Glass a camera sees past, foliage a shot goes through. A part without one
	// stops every query its collider is open to. Read by queries that name that
	// purpose; see `physics::QueryPurpose`.
	struct QueryPassThrough {
		bool Camera = false;
		bool Aim = false;
	};
}

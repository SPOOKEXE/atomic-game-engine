#pragma once

// Which `Player.UserId` a person gets.
//
// A client proves on every join that it holds a key (`replication::Identify`).
// The number follows from that key alone, so the same person has the same number
// on every server, after every restart and after a teleport, and no server has to
// write down who is who.
//
// @tier L12 · shared

#include <engine/assets/Signature.hpp>

#include <cstdint>

namespace engine::game {

	// The number of the person who holds a key.
	//
	// From `scene::FIRST_PROVED_USER_ID` up to 2^53, so a script holds it exactly
	// and it never meets a number a world counted out. Games save data under it:
	// another answer for the same key loses everybody's saves.
	//
	// It takes about a tenth of a millisecond on purpose. Somebody who wants the
	// number of another person has to try keys, and pays this for each one.
	//
	// @param key A key the client proved it holds.
	int64_t UserIdOf(const assets::PublicKey &key);
}

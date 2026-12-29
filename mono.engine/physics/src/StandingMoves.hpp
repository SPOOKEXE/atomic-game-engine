#pragma once

// The moves of characters that stand still, kept from one tick to the next.
//
// A character that stands asks for the same move over the same colliders every tick,
// and a client asks it again when it predicts and when it is corrected. The answer is
// worked out again only when the question changed.
//
// **The question is everything the move reads**, compared to the bit: the pose, the
// numbers of the move and each collider that was gathered, with which bake of its
// geometry it had. So a kept answer is the one the sweeps would give, whoever asks,
// and the rule that `MoveCharacter` is a pure function stands.

#include "SolidShapes.hpp"

#include <engine/physics/MoveCharacter.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace engine::physics {

	// One move of a character that stands on something still.
	struct StandingQuestion {
		// The mover, which `MoveCharacter` tells two bodies in one place apart by.
		uint64_t Body = 0;
		// The pose, the velocity, the capsule, the time and the numbers of
		// `CharacterMoveParams`.
		std::array<float, 18> Numbers{};
		// The colliders gathered for the move, in the order they came.
		std::span<const SolidShape> Shapes;
	};

	// The answer kept for this very question. Safe from any thread.
	//
	// @param store Read for whether what was hit can still be climbed.
	std::optional<CharacterMoveResult>
	FindStandingMove(const ecs::Store &store, const StandingQuestion &question);

	// Keeps an answer. The number kept is bounded, and an older one makes room.
	void KeepStandingMove(
		const ecs::Store &store, const StandingQuestion &question, const CharacterMoveResult &answer
	);

	// Drops every answer, so the next moves are worked out. For tests and measurements.
	void ForgetStandingMoves();
}

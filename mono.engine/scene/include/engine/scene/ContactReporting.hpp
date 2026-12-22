#pragma once

// Which contact news one part asks for.
//
// `physics` reports pairs rather than parts, so a report passes when both
// sides let it: either part can silence the pair's beginnings and endings, and
// either can ask for the steps between and for hard hits. A part without this
// component is heard beginning and ending and nothing more.
//
// Runtime state: a snapshot holds it and a world document does not.
//
// @tier L7 · shared

#include <cstdint>

namespace engine::scene {

	// The contact news one part asks for.
	struct ContactReporting {
		// The smallest push reported as an impact, in newton seconds over one
		// step. Zero asks for none.
		float ImpulseThreshold = 0.0f;

		bool Began = true;
		bool Ended = true;

		// A report each step while the two touch and are awake.
		bool Persisted = false;

		// Explicit padding: uninitialised bytes would reach a snapshot.
		uint8_t Reserved = 0;

		bool operator==(const ContactReporting &) const = default;
	};
}

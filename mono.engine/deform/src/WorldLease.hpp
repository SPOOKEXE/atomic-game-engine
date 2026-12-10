#pragma once

// Ties a world's runtime, kept in a module-level map by `Store::Identity`, to
// the system that steps it.
//
// A deform system's step function holds one through a shared pointer. Each
// step notes the store's identity and forgets the entry for an identity the
// store has left (`Clear`, `Load` and `Apply` give it a new one), and the
// scheduler dropping the system when its world closes forgets the last one.
// Without it, every closed world (each reconnect's replica) kept its entry
// until the process exited.
//
// @tier L9 · shared

#include <cstdint>
#include <optional>

namespace engine::deform::detail {

	class WorldLease {
	  public:
		// `forget` erases one identity's entry and takes the map's own lock.
		explicit WorldLease(void (*forget)(uint64_t)) : Forget(forget) {}
		WorldLease(const WorldLease &) = delete;
		WorldLease &operator=(const WorldLease &) = delete;
		~WorldLease() {
			if (Held) Forget(*Held);
		}

		// Called on the stepping thread before each step.
		void Note(uint64_t identity) {
			if (Held && *Held != identity) Forget(*Held);
			Held = identity;
		}

	  private:
		void (*Forget)(uint64_t);
		std::optional<uint64_t> Held;
	};
}

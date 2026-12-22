#pragma once

// Ties a world's runtime, kept in a module-level map by `Store::Identity`, to
// the system that steps it.
//
// A deform system's step function holds one through a shared pointer. Each
// step notes the store's identity and tick. An identity the store has left
// (`Clear`, `Load`, `Apply` and `Promote` give it a new one) is forgotten, and
// the scheduler dropping the system when its world closes forgets the last one.
// Without it, every closed world (each reconnect's replica) kept its entry
// until the process exited.
//
// A store whose clock went on by exactly one tick across the change holds the
// same world: an overlay or a promotion between two steps keeps the clock
// (`ApplyClock::PreserveLocal`), while `Clear` zeroes it and `Load` sets the
// one saved. Its runtime moves to the new identity instead, so a replica does
// not build every cloth, soft body and strand again from rest each time an
// oversized row arrives as an overlay. The rows are read again each step, so a
// group they no longer describe is still rebuilt.
//
// @tier L9 · shared

#include <cstdint>
#include <optional>
#include <utility>

namespace engine::deform::detail {

	class WorldLease {
	  public:
		// `forget` erases one identity's entry and `move` gives it another
		// identity; each takes the map's own lock.
		WorldLease(void (*forget)(uint64_t), void (*move)(uint64_t, uint64_t)) : Forget(forget), Move(move) {}
		WorldLease(const WorldLease &) = delete;
		WorldLease &operator=(const WorldLease &) = delete;
		~WorldLease() {
			if (Held) Forget(*Held);
		}

		// Called on the stepping thread before each step.
		void Note(uint64_t identity, uint64_t tick) {
			if (Held && *Held != identity) {
				if (tick == HeldTick + 1)
					Move(*Held, identity);
				else
					Forget(*Held);
			}
			Held = identity;
			HeldTick = tick;
		}

	  private:
		void (*Forget)(uint64_t);
		void (*Move)(uint64_t, uint64_t);
		std::optional<uint64_t> Held;
		uint64_t HeldTick = 0;
	};

	// Gives the entry under `from` the key `to`, in place, so pointers into it
	// stay good. An entry already under `to` is replaced.
	template <class Map> void Rekey(Map &map, uint64_t from, uint64_t to) {
		auto node = map.extract(from);
		if (node.empty()) return;
		map.erase(to);
		node.key() = to;
		map.insert(std::move(node));
	}
}

#pragma once

// A map from a 64-bit id to a 32-bit number, in two flat arrays.
//
// For the one question asked of millions of ids: where is this one's row. It
// takes 16 to 32 bytes an entry, where a node map takes one allocation an entry.
// There is no way to walk it, because the order would be the hash's and not the
// caller's.
//
// Id zero is no id and is never held.
//
// @tier L0 · shared

#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace engine::core {

	// A flat map from a nonzero 64-bit id to a 32-bit number.
	class IdMap {
	  public:
		// What `Find` answers for an id that is not held.
		static constexpr uint32_t NOTHING = UINT32_MAX;

		uint32_t Find(uint64_t id) const {
			if (Held == 0) return NOTHING;
			for (size_t at = HomeOf(id);; at = (at + 1) & Mask()) {
				if (Ids[at] == id) return id == 0 ? NOTHING : Values[at];
				if (Ids[at] == 0) return NOTHING;
			}
		}

		bool Contains(uint64_t id) const {
			return Find(id) != NOTHING;
		}

		// Adds an id, or replaces its number.
		void Set(uint64_t id, uint32_t value) {
			if (id == 0) return;
			Reserve(Held + 1);
			size_t at = HomeOf(id);
			while (Ids[at] != 0 && Ids[at] != id)
				at = (at + 1) & Mask();
			Held += Ids[at] == 0 ? 1 : 0;
			Ids[at] = id;
			Values[at] = value;
		}

		// @return Whether the id was held.
		bool Erase(uint64_t id) {
			if (!Contains(id)) return false;
			size_t hole = HomeOf(id);
			while (Ids[hole] != id)
				hole = (hole + 1) & Mask();
			// Entries after the hole move back into it when their own place is not
			// between the two, so no search stops short of them.
			for (size_t at = (hole + 1) & Mask(); Ids[at] != 0; at = (at + 1) & Mask()) {
				if (((at - HomeOf(Ids[at])) & Mask()) < ((at - hole) & Mask())) continue;
				Ids[hole] = Ids[at];
				Values[hole] = Values[at];
				hole = at;
			}
			Ids[hole] = 0;
			Held--;
			return true;
		}

		// Makes room for `count` ids, so that many can be added without a rehash.
		void Reserve(size_t count) {
			const size_t wanted = std::bit_ceil(count + count / 3 + 1);
			if (wanted <= Ids.size()) return;
			IdMap wider;
			wider.Ids.resize(wanted < 16 ? 16 : wanted, 0);
			wider.Values.resize(wider.Ids.size(), 0);
			for (size_t at = 0; at < Ids.size(); at++) {
				if (Ids[at] == 0) continue;
				size_t to = wider.HomeOf(Ids[at]);
				while (wider.Ids[to] != 0)
					to = (to + 1) & wider.Mask();
				wider.Ids[to] = Ids[at];
				wider.Values[to] = Values[at];
			}
			wider.Held = Held;
			*this = std::move(wider);
		}

		// Forgets every id and keeps the storage.
		void Clear() {
			Ids.assign(Ids.size(), 0);
			Held = 0;
		}

		size_t Size() const {
			return Held;
		}

		// Bytes held, used or not.
		size_t RetainedBytes() const {
			return Ids.capacity() * sizeof(uint64_t) + Values.capacity() * sizeof(uint32_t);
		}

	  private:
		size_t Mask() const {
			return Ids.size() - 1;
		}
		size_t HomeOf(uint64_t id) const {
			return static_cast<size_t>(
				(id * 0x9E37'79B9'7F4A'7C15ull) >> (64 - std::countr_zero(Ids.size()))
			);
		}

		std::vector<uint64_t> Ids;
		std::vector<uint32_t> Values;
		size_t Held = 0;
	};
}

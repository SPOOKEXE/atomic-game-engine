#pragma once

// The bounded store every hook family appends records to.
//
// Fixed capacity, overwrite on full, and the overwrites are counted, so a slow
// or absent consumer loses old records and never grows a backlog. The storage is
// allocated by the first record: a world whose family stays off holds an empty
// ring and no memory behind it.
//
// @tier L0 · shared

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace engine::core {

	// One pipeline's completed records, oldest first. Single-threaded: an owner
	// with several producers puts its own lock around it.
	template <class Record, size_t Capacity> class HookRing {
		static_assert(Capacity > 0);

	  public:
		// The most records one ring keeps.
		static constexpr size_t CAPACITY = Capacity;

		// Adds a record, replacing the oldest one when the ring is full.
		void Append(Record record) {
			if (Slots.empty()) Slots.reserve(Capacity);
			const size_t slot = (First + Held) % Capacity;
			if (slot < Slots.size())
				Slots[slot] = std::move(record);
			else
				Slots.push_back(std::move(record));
			if (Held < Capacity) {
				Held++;
				return;
			}
			First = (First + 1) % Capacity;
			Lost++;
		}

		// Removes and returns the oldest record, or nothing when empty.
		std::optional<Record> Take() {
			if (Held == 0) return std::nullopt;
			std::optional<Record> taken(std::move(Slots[First]));
			First = (First + 1) % Capacity;
			Held--;
			return taken;
		}

		// Copies every retained record in production order.
		std::vector<Record> Copy() const {
			std::vector<Record> copied;
			copied.reserve(Held);
			for (size_t index = 0; index < Held; index++)
				copied.push_back(Slots[(First + index) % Capacity]);
			return copied;
		}

		// One retained record, counted from the oldest. A reader that remembers where
		// it stopped walks back from `Size()` instead of copying the whole ring.
		const Record &At(size_t index) const {
			return Slots[(First + index) % Capacity];
		}

		// How many records are retained.
		size_t Size() const {
			return Held;
		}

		// How many records were replaced before anybody took them.
		uint64_t Overwritten() const {
			return Lost;
		}

		// Drops every record, the count of lost ones and the storage.
		void Clear() {
			*this = HookRing{};
		}

	  private:
		std::vector<Record> Slots;
		size_t First = 0;
		size_t Held = 0;
		uint64_t Lost = 0;
	};
}

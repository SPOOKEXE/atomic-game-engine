#pragma once

// Which rows of a draw list were written between two of its revisions.
//
// Somebody who kept the rows of the first revision then reads only those, and not all of
// a list in which one thing moved. It travels with the revision, and each step that makes
// another revision of it makes another one of `From` in the same way.
//
// **Nobody has to know of it.** A revision made without it does not match `To`, and a list
// that was missed does not match `From`. Either way all rows are looked at.
//
// @tier L9 · client

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::render {

	struct WrittenRows {
		// Past so many rows comparing all of them costs little more. One that is full
		// says nothing.
		static constexpr size_t MOST = 192;

		// The revision the list had before, or zero when that is not known.
		uint64_t From = 0;
		// The revision it has with these rows written.
		uint64_t To = 0;
		uint32_t Count = 0;
		// Whether any row may also stand somewhere else, though nothing else about it is
		// new. A place in which many things move says no more than that.
		bool Moved = false;
		// In no order, and one may be there twice.
		std::array<uint32_t, MOST> Rows;

		void Add(uint32_t row) {
			if (Count < MOST) Rows[Count] = row;
			Count++;
		}

		// Says that any row may have been written.
		void Lose() {
			Count = MOST + 1;
		}

		// Whether the rows of `revision` are those of `From` but for the listed ones.
		bool Tells(uint64_t revision) const {
			return !Moved && TellsLooks(revision);
		}

		// The same for all of a row but its `Frame`, which any row may have another of when
		// `Moved` says so.
		bool TellsLooks(uint64_t revision) const {
			return From != 0 && revision != 0 && To == revision && Count <= MOST;
		}

		// Also tells what `next` tells, for rows that missed both. Knows of nothing any more
		// when `next` is null, starts at another revision than this one ends at, or no room
		// is left for its rows.
		void Follow(const WrittenRows *next) {
			if (next == nullptr || !next->TellsLooks(next->To) || !TellsLooks(next->From)) {
				From = 0;
				return;
			}
			for (const uint32_t row : next->Listed())
				Add(row);
			Moved = Moved || next->Moved;
			To = next->To;
		}

		std::span<const uint32_t> Listed() const {
			return {Rows.data(), Count <= MOST ? Count : 0};
		}
	};
}

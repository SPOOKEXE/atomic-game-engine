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

	// The rows that differ between the revisions `From` and `To` of one draw list.
	struct WrittenRows {
		// A game that fades or hides a thousand things at once is still told of. Past so many
		// comparing all rows costs little more, and one that is full says nothing.
		static constexpr size_t MOST = 1280;

		// The revision the list had before, or zero when that is not known.
		uint64_t From = 0;
		// The revision it has with these rows written.
		uint64_t To = 0;
		uint32_t Count = 0;
		// Whether any row may also stand somewhere else, though nothing else about it is
		// new. A place in which many things move says no more than that.
		bool Moved = false;
		// Whether a row may show another thing than it did, which also lets the list be longer
		// or shorter than before. The last row stands where one was taken out, and new ones
		// come behind all others.
		bool Replaced = false;
		// How many rows the list of `From` had. All behind them are listed.
		uint32_t Had = 0;
		// In no order, and one may be there twice. One may also be of a row that is gone by now.
		std::array<uint32_t, MOST> Rows;

		void Add(uint32_t row) {
			if (Count < MOST) Rows[Count] = row;
			Count++;
		}

		// Says that any row may have been written.
		void Lose() {
			Count = MOST + 1;
		}

		// Whether the rows of `revision` are those of `From` but for the listed ones, and each
		// row shows what it did.
		bool Tells(uint64_t revision) const {
			return !Moved && TellsLooks(revision);
		}

		// The same for all of a row but its `Frame`, which any row may have another of when
		// `Moved` says so.
		bool TellsLooks(uint64_t revision) const {
			return !Replaced && TellsPlaces(revision);
		}

		// The same as `TellsLooks`, for a reader who also follows `Replaced` and `Had`.
		bool TellsPlaces(uint64_t revision) const {
			return From != 0 && revision != 0 && To == revision && Count <= MOST;
		}

		// The same as `Tells`, for such a reader.
		bool Names(uint64_t revision) const {
			return !Moved && TellsPlaces(revision);
		}

		// How many rows the list of `From` had, if the one of `To` has `now`.
		size_t RowsBefore(size_t now) const {
			return Replaced ? Had : now;
		}

		// Also tells what `next` tells, for rows that missed both. Knows of nothing any more
		// when `next` is null, starts at another revision than this one ends at, or no room
		// is left for its rows.
		void Follow(const WrittenRows *next) {
			if (next == nullptr || !next->TellsPlaces(next->To) || !TellsPlaces(next->From)) {
				From = 0;
				return;
			}
			for (const uint32_t row : next->Listed())
				Add(row);
			if (!Replaced) Had = next->Had;
			Moved = Moved || next->Moved;
			Replaced = Replaced || next->Replaced;
			To = next->To;
		}

		std::span<const uint32_t> Listed() const {
			return {Rows.data(), Count <= MOST ? Count : 0};
		}
	};
}

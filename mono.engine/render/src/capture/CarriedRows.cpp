#include "capture/CarriedRows.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>

#include <algorithm>
#include <cstring>

namespace engine::render {
	std::span<const scene::DrawInstance> CarriedRows::Join(
		std::span<const scene::DrawInstance> rows,
		std::span<const scene::DrawInstance> carriers,
		uint64_t &revision,
		WrittenRows &written
	) {
		const size_t had = List.size(), hadOwn = Own;
		const bool same =
			revision != 0 && revision == OwnRevision && rows.data() == From && rows.size() == Own;
		const bool told = !same && OwnRevision != 0 && written.TellsPlaces(revision) &&
						  written.From == OwnRevision && written.RowsBefore(rows.size()) == Own;
		WrittenRows next;
		if (same || told) {
			next.From = Revision;
			next.Had = static_cast<uint32_t>(had);
		}
		// Another number of rows has every carrier stand somewhere else.
		const bool shifted = hadOwn != rows.size();
		const size_t compared = shifted ? 0 : std::min(carriers.size(), had - hadOwn);
		size_t copied = 0;

		List.resize(rows.size() + carriers.size());
		if (told) {
			for (const uint32_t row : written.Listed()) {
				if (row >= rows.size()) continue;
				next.Add(row);
				if (!written.Moved) List[row] = rows[row];
			}
			next.Moved = written.Moved;
			next.Replaced = written.Replaced;
			copied = next.Count;
		}
		if (!same && (!told || written.Moved)) {
			std::copy(rows.begin(), rows.end(), List.begin());
			copied = rows.size();
		}
		for (size_t at = 0; at < carriers.size(); at++) {
			scene::DrawInstance &kept = List[rows.size() + at];
			if (at < compared && std::memcmp(&kept, &carriers[at], sizeof(kept)) == 0) continue;
			kept = carriers[at];
			next.Add(static_cast<uint32_t>(rows.size() + at));
			next.Replaced = true;
			copied++;
		}
		next.Replaced = next.Replaced || had != List.size();
		ENGINE_DELTA_ROWS("render.carriers.rows.join", copied + compared, copied);

		const bool stands = same && copied == 0 && had == List.size();
		Own = rows.size();
		From = rows.data();
		OwnRevision = revision;
		if (revision == 0)
			Revision = 0;
		else if (!stands)
			Revision = scene::NonzeroSignature(scene::MixSignature(NextDrawRowsRevision(), 0x43617272));
		revision = Revision;
		next.To = Revision;
		if (stands || next.From == 0) next = {};
		written = next;
		return List;
	}

	void CarriedRows::Clear() {
		*this = {};
	}
}

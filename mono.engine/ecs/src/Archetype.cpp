#include "Archetype.hpp"

#include <engine/ecs/ChangeChannel.hpp>
#include <engine/ecs/Components.hpp>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <new>

namespace engine::ecs {
	namespace {
		uint64_t
		RemapDirtyBits(uint64_t mask, std::span<const ComponentId> from, std::span<const ComponentId> to) {
			uint64_t result = 0;
			while (mask != 0) {
				const size_t index = static_cast<size_t>(std::countr_zero(mask));
				mask &= mask - 1;
				if (index >= from.size()) continue;
				const auto found = std::lower_bound(to.begin(), to.end(), from[index]);
				if (found == to.end() || *found != from[index]) continue;
				const size_t destination = static_cast<size_t>(found - to.begin());
				if (destination < DirtyBits::CAPACITY) result |= uint64_t{1} << destination;
			}
			return result;
		}
	}

	Archetype::Archetype(const ComponentSet &set) : Members(&set) {
		Columns.reserve(set.Size());
		for (const ComponentId id : set.Ids()) {
			Columns.emplace_back(id);
		}
	}

	Column *Archetype::Find(ComponentId id) {
		// A binary search over the set's sorted ids gives the position, and the
		// column at that position is the one - the two arrays are built
		// together and stay parallel for the table's whole life.
		const std::span<const ComponentId> ids = Members->Ids();
		const auto found = std::lower_bound(ids.begin(), ids.end(), id);
		if (found == ids.end() || *found != id) {
			return nullptr;
		}
		return &Columns[static_cast<size_t>(found - ids.begin())];
	}

	const Column *Archetype::Find(ComponentId id) const {
		return const_cast<Archetype *>(this)->Find(id);
	}

	size_t Archetype::ResidentBytes() const {
		size_t bytes = Ids.capacity() * sizeof(Entity);
		for (const Column &column : Columns) {
			bytes += column.ResidentBytes();
		}
		return bytes;
	}

	size_t Archetype::Append(Entity entity) {
		const size_t row = Ids.size();
		Ids.push_back(entity);

		for (Column &column : Columns) {
			column.PushDefault();
		}

		return row;
	}

	Entity Archetype::RemoveSwapBack(size_t row) {
		const size_t last = Ids.size() - 1;

		for (Column &column : Columns) {
			column.RemoveSwapBack(row);
		}

		Entity moved = NULL_ENTITY;
		if (row != last) {
			// The entity that used to be in the last row now lives in `row`,
			// and its directory entry still says otherwise. Returning it is
			// what makes that the caller's problem rather than a silent
			// inconsistency - there is no way for the store to work it out
			// afterwards.
			moved = Ids[last];
			Ids[row] = moved;
		}

		Ids.pop_back();
		TrimIds();
		return moved;
	}

	void Archetype::TrimIds() {
		// The id array is the one part of a row that is not a `Column`, and it
		// had the same leak: `pop_back` never returns capacity, so a table that
		// peaked at ten thousand rows kept eighty kilobytes of handles for a
		// hundred entities. At eight bytes against a thirty-two byte row that is
		// a quarter of what chunking gives back.
		//
		// Rebuilt rather than chunked. `VisitChangedRuns` hands a callback
		// `entities + start` beside a value pointer, and one contiguous array is
		// what keeps that a single addition - worth more than the bytes a second
		// chunk directory would save.
		//
		// A quarter full before it shrinks, and it shrinks to half: a population
		// has to double before it can shrink again, so a world oscillating
		// across the threshold does not rebuild on every oscillation. The copies
		// are geometric, so settling from a peak costs O(peak) once.
		if (Ids.capacity() < 4 * Ids.size() + 4) {
			return;
		}

		std::vector<Entity> tightened;
		try {
			tightened.reserve(2 * Ids.size() + 1);
		} catch (const std::bad_alloc &) {
			// Trimming is optional. Returning the moved entity lets the caller
			// repair its directory even when memory is exhausted.
			return;
		}
		tightened.assign(Ids.begin(), Ids.end());
		Ids.swap(tightened);
	}

	void Archetype::Reserve(size_t rows) {
		Ids.reserve(rows);
		for (Column &column : Columns) {
			column.Reserve(rows);
		}
	}

	size_t Archetype::AdoptRow(Archetype &source, size_t sourceRow, Entity entity) {
		const size_t row = Ids.size();
		Ids.push_back(entity);

		// Walk both sorted id lists together rather than searching one for each
		// member of the other. Both are sorted by component id, so this is a
		// merge - linear in the wider of the two rather than n log n.
		const std::span<const ComponentId> theirs = source.Members->Ids();
		const std::span<const ComponentId> ours = Members->Ids();

		size_t here = 0;
		size_t there = 0;

		while (here < ours.size()) {
			while (there < theirs.size() && theirs[there] < ours[here]) {
				// A component the source had and this table does not. Dropped,
				// which is what removing a component means.
				there++;
			}

			if (there < theirs.size() && theirs[there] == ours[here]) {
				Columns[here].PushMovedFrom(source.Columns[there], sourceRow);
				there++;
			} else {
				// A component this table has and the source did not, which is
				// what adding one means. The caller assigns the value straight
				// after; defaulting first is what keeps the row constructed at
				// every point in between.
				Columns[here].PushDefault();
			}

			here++;
		}

		// Dirty bits name positions in a table, so moving the row changes their
		// meaning whenever the component set changes.
		const ComponentId dirty = Components::Assigned<DirtyBits>();
		if (dirty.IsValid()) {
			if (Column *bits = Find(dirty); bits != nullptr) {
				auto &value = *static_cast<DirtyBits *>(bits->At(row));
				if (value.Mask != 0) value.Mask = RemapDirtyBits(value.Mask, theirs, ours);
			}
		}

		return row;
	}

	void Archetype::AdoptAll(Archetype &source) {
		const size_t rows = source.Rows();
		const std::span<const ComponentId> theirs = source.Members->Ids();
		const std::span<const ComponentId> ours = Members->Ids();

		// A source column is either handed over or dropped, and either way the
		// source keeps an empty column of its own type in that slot.
		size_t there = 0;
		for (size_t here = 0; here < ours.size(); here++) {
			while (there < theirs.size() && theirs[there] < ours[here]) {
				source.Columns[there] = Column(theirs[there]);
				there++;
			}
			if (there < theirs.size() && theirs[there] == ours[here]) {
				Columns[here] = std::move(source.Columns[there]);
				source.Columns[there] = Column(theirs[there]);
				there++;
			} else {
				Columns[here].Reserve(rows);
				for (size_t row = 0; row < rows; row++) {
					Columns[here].PushDefault();
				}
			}
		}
		for (; there < theirs.size(); there++) {
			source.Columns[there] = Column(theirs[there]);
		}

		Ids = std::move(source.Ids);
		source.Ids = {};

		const ComponentId dirty = Components::Assigned<DirtyBits>();
		if (!dirty.IsValid()) return;
		Column *bits = Find(dirty);
		if (bits == nullptr) return;
		for (size_t row = 0; row < rows; row++) {
			auto &value = *static_cast<DirtyBits *>(bits->At(row));
			if (value.Mask != 0) value.Mask = RemapDirtyBits(value.Mask, theirs, ours);
		}
	}
}

namespace engine::ecs {

	bool Archetype::Write(core::ByteWriter &writer, bool savedOnly) const {
		const auto unwritable = [](const Column &column) {
			return !column.Describe().Serialisable && column.Describe().Size > 0;
		};
		if (!savedOnly && std::any_of(Columns.begin(), Columns.end(), unwritable)) return false;

		// The entity ids first, because a reader needs them to put the
		// directory back before it can make sense of anything pointing at them.
		for (const Entity entity : Ids) {
			writer.WriteUInt64(entity.Id);
		}

		for (const Column &column : Columns) {
			if (savedOnly && unwritable(column)) continue;
			if (!column.Write(writer)) {
				return false;
			}
		}

		return true;
	}

	bool Archetype::Read(core::ByteReader &reader, size_t rows, std::span<const ComponentId> order) {
		Ids.clear();
		// Every row opens with its handle, so a count past the bytes left is a
		// lie told before anything is allocated.
		if (rows > reader.Remaining() / sizeof(uint64_t)) {
			reader.Fail();
			return false;
		}
		Ids.reserve(rows);

		for (size_t row = 0; row < rows; row++) {
			Ids.push_back(Entity{reader.ReadUInt64()});
		}
		if (reader.Failed()) {
			Ids.clear();
			return false;
		}

		// This table's own order, which is only right when the same process
		// wrote the bytes. See the header for why that is a real distinction.
		if (order.empty()) {
			for (Column &column : Columns) {
				if (!column.Read(reader, rows)) {
					Ids.clear();
					return false;
				}
			}
			return true;
		}

		// **The writer's order, column by column, and every one of them has to
		// be found.** An id in `order` this table does not hold would mean the
		// caller interned a different set from the one it is reading, and there
		// is no way to skip a column whose length is only knowable by reading
		// it - so the whole table is refused rather than read halfway.
		for (const ComponentId id : order) {
			Column *column = Find(id);
			if (column == nullptr) {
				Ids.clear();
				return false;
			}
			if (!column->Read(reader, rows)) {
				Ids.clear();
				return false;
			}
		}

		// Dirty bits name positions in the writer's component order. The
		// component IDs themselves can have a different order in this process.
		const auto localOrder = Members->Ids();
		const ComponentId dirty = Components::Assigned<DirtyBits>();
		Column *bits = dirty.IsValid() ? Find(dirty) : nullptr;
		if (bits != nullptr &&
			!std::equal(order.begin(), order.end(), localOrder.begin(), localOrder.end())) {
			for (size_t row = 0; row < rows; row++) {
				auto &value = *static_cast<DirtyBits *>(bits->At(row));
				value.Mask = RemapDirtyBits(value.Mask, order, localOrder);
			}
		}

		return true;
	}
}

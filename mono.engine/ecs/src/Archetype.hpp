#pragma once

// One table: every entity carrying exactly one set of components.
//
// Private to this module on purpose. An archetype is the storage layout, and
// the layout is the thing most likely to change - `ecs/AGENTS.md` says
// everything public here is a migration cost, and a table is not something
// userland or another module should be able to name. `Store` exposes what an
// archetype can do, never the archetype.
//
// The shape is one entity id array plus one Column per component in the set,
// all the same length, so row `n` of every column belongs to entity `n` of the
// id array. A system iterating `<Transform, Motion>` gets two base pointers and
// a count.
//
// Rows are removed by swapping the last one into the hole, so **row indices are
// not stable** and every removal tells the caller which entity moved, because
// that entity's directory entry now points at the wrong row.
//
// @tier L3 · shared

#include <engine/ecs/Column.hpp>
#include <engine/ecs/ComponentSet.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::ecs {

	// The rows of every entity sharing one component set.
	class Archetype {
	  public:
		// The place of a column that a table does not have.
		static constexpr uint16_t NO_COLUMN = 0xFFFF;

		// Creates an empty table for one component set.
		//
		// @param set The interned set this table holds, which outlives it.
		explicit Archetype(const ComponentSet &set);

		// A table is built in place and never copied.
		Archetype(const Archetype &) = delete;

		// A table is built in place and never assigned.
		Archetype &operator=(const Archetype &) = delete;

		// Tables move so that the store can hold them in a growable container.
		Archetype(Archetype &&) noexcept = default;

		// Tables move so that the store can hold them in a growable container.
		Archetype &operator=(Archetype &&) noexcept = default;

		// The component set this table holds.
		//
		// @return The interned set.
		const ComponentSet &Set() const {
			return *Members;
		}

		// The number of rows, which is the number of entities in this table.
		//
		// @return The row count.
		size_t Rows() const {
			return Ids.size();
		}

		// Where a component's column stands, which is also the place of its bit in
		// `DirtyBits`. Looked up by the component's index.
		//
		// @param id The component to find.
		// @return The place, or `NO_COLUMN` when this table has no such component.
		uint16_t PlaceOf(ComponentId id) const {
			return id.Index < Places.size() ? Places[id.Index] : NO_COLUMN;
		}

		// The column for one component, or null when this table has no such
		// component.
		//
		// @param id The component to find.
		// @return The column, or `nullptr`.
		Column *Find(ComponentId id);

		// The column for one component, read-only.
		//
		// @param id The component to find.
		// @return The column, or `nullptr`.
		const Column *Find(ComponentId id) const;

		// The column at a position in the set's sorted id list.
		//
		// For a caller that resolved its terms once and is iterating many
		// tables: the position is the same for every table holding that set.
		//
		// @param position The index into Set().Ids().
		// @return The column.
		Column &ColumnAt(size_t position) {
			return Columns[position];
		}

		// Read-only twin of `ColumnAt`, for diagnostics.
		const Column &ColumnAt(size_t position) const {
			return Columns[position];
		}

		// How many columns this table stores.
		size_t ColumnCount() const {
			return Columns.size();
		}

		// Bytes this table's storage is holding, live rows or not.
		//
		// Every column plus the id array beside them, because the id array grows
		// with the population exactly as a column does and is a quarter of a
		// row's bytes at the shapes `ecs/docs/TODO.md` measures.
		//
		// @return The resident bytes.
		size_t ResidentBytes() const;

		// The entity ids, one per row, in row order.
		//
		// @return A view valid until the next structural change.
		const std::vector<Entity> &Entities() const {
			return Ids;
		}

		// The entity in one row.
		//
		// @param row The row, which must be less than Rows().
		// @return The entity.
		Entity EntityAt(size_t row) const {
			return Ids[row];
		}

		// Renames the entity a row belongs to, leaving the row where it is.
		//
		// **For promotion, and nothing else.** A predicted entity becoming a
		// server one keeps every component value it had; what changes is the
		// handle naming it, and the id array is the one copy of that handle the
		// row itself carries. Moving the row instead would churn every column
		// for a change that is one 64-bit write.
		//
		// @param row    The row to rename, which must be less than Rows().
		// @param entity The handle the row now belongs to.
		void Rename(size_t row, Entity entity) {
			Ids[row] = entity;
		}

		// Appends a row for `entity`, default-constructing every component.
		//
		// @param entity The entity taking the new row.
		// @return The new row's index.
		size_t Append(Entity entity);

		// Removes one row by moving the last row into it.
		//
		// @param row The row to remove.
		// @return The entity that moved into `row`, or NULL_ENTITY when the
		//         removed row was the last one and nothing moved.
		Entity RemoveSwapBack(size_t row);

		// Grows every column to hold at least `rows`.
		//
		// @param rows The row capacity to guarantee.
		void Reserve(size_t rows);

		// Moves one entity's components out of `source` into a new row here.
		//
		// Components this table does not hold are dropped; components it holds
		// that the source did not are default-constructed. That covers both
		// directions of a structural change with one operation.
		//
		// The source row is **not** removed - the caller does that, because it
		// also has to fix up whichever entity the removal moves.
		//
		// @param source    The table to move from.
		// @param sourceRow The row to move.
		// @param entity    The entity taking the new row.
		// @return The new row's index.
		size_t AdoptRow(Archetype &source, size_t sourceRow, Entity entity);

		// Moves every row of `source` into this table, which must be empty, by
		// taking over its columns instead of copying row by row.
		//
		// The same result as `AdoptRow` on each row in order, so components
		// this table does not hold are dropped and ones the source did not hold
		// are default-constructed. Rows keep their indices, and `source` is
		// left empty. What a whole table costs is the new columns alone, which
		// for a tag is nothing.
		//
		// @param source The table to empty into this one.
		void AdoptAll(Archetype &source);

		// Appends this table's rows to a writer: the entity ids, then every
		// column in set order.
		//
		// The component set is *not* written here. Only the store knows how to
		// record it - as names, so a restore in another process resolves them
		// to whatever ids it assigned.
		//
		// @param writer   The writer to append to.
		// @param savedOnly Passes over a column with no serialisation, which
		//                 leaves bytes to compare and not to read back.
		// @return `false` when a component has no serialisation and was not to
		//         be passed over, in which case nothing usable was written.
		bool Write(core::ByteWriter &writer, bool savedOnly = false) const;

		// Replaces this table's contents with `rows` rows read from `reader`.
		//
		// **`order` is the writer's column order and is not optional across
		// processes.** `Write` emits columns in *its* set order, which is
		// ascending by *its* component ids - and `ComponentSet::Intern` sorts
		// by the reading process's ids, which are assignment order and differ
		// whenever the two programs registered their components in a different
		// sequence. A server whose `ecs.Hierarchy` is registered last and a
		// client whose `ecs.Hierarchy` is id 2 hold the same set in two
		// different column orders, and a reader that walked its own order would
		// read a `Transform`'s bytes as a `Hierarchy`.
		//
		// That is not a hypothetical and it is not usually a *failure*: it
		// happens to abort when a mismatched pair disagrees about length, and
		// loads silently wrong when it does not. Passing the order the snapshot
		// recorded is what makes the bytes land on the column they were written
		// from.
		//
		// An empty `order` means "this reader's own order", which is correct
		// only when the same process wrote them - a scratch copy inside one
		// program - and is the default for that reason.
		//
		// @param reader The reader to consume.
		// @param rows   The row count the caller read from the header.
		// @param order  The writer's column order, as this process's ids.
		// @return `false` on a short or corrupt buffer, leaving the table empty.
		bool Read(core::ByteReader &reader, size_t rows, std::span<const ComponentId> order = {});

	  private:
		// Gives back the id array's capacity once it is far past the row count.
		void TrimIds();

		// The interned set, which lives for the process.
		const ComponentSet *Members;

		// One per component in Members, in the set's sorted order - so a term
		// resolved to a position stays valid for every table sharing the set.
		std::vector<Column> Columns;

		// Where a component's column stands, by the component's index and as
		// long as the highest one here. About a kilobyte a table.
		std::vector<uint16_t> Places;

		std::vector<Entity> Ids;
	};
}

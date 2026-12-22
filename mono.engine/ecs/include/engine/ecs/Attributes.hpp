#pragma once

// Arbitrary named values on an instance, which is the one thing a component
// column cannot be.
//
// **A resource, not a component, and that is the whole decision.** Every other
// per-entity fact in this engine is a column: fixed layout, dense, iterated. An
// attribute is a name an author invents at run time mapped to a value whose type
// they also pick, and there is no column shape for that - a component holding a
// map would be a heap allocation per row on `Instance`, which is every row in
// the world, and `AGENTS.md` rule 3 forbids it outright for anything that has to
// survive being memcpy'd across a process boundary.
//
// So the table is one-of-a-kind world state, which is `ecs/AGENTS.md`'s
// definition of a resource, and the cost lands where it belongs: **an entity with
// no attributes costs nothing at all**, not even a byte on its row. That is the
// case that matters, because it is almost every entity.
//
// **The key is `(Entity, Name)` and the lookup is a hash.** Not a column read -
// so this is deliberately *not* something to read per frame per entity. It is a
// script surface: `part:GetAttribute("Health")` on the frame something is hit,
// not `for every part, read its health` in a system. Anything iterated wants a
// component, and the day a game's attribute becomes hot is the day it should
// become one.
//
// **The value types are `ecs::PropertyType`'s and not a new list.** An attribute
// and a property are the same question - "what can userland hold" - asked at run
// time and at declaration time, and two answers would mean two marshallers in
// each binding and two widgets in the properties panel. What an attribute cannot
// be is `Reference`: a handle is meaningless outside the world holding it, and an
// attribute crosses a save file.
//
// @tier L3 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/NumberRange.hpp>
#include <engine/core/types/Rect.hpp>
#include <engine/core/types/Sequence.hpp>
#include <engine/core/types/UDim.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::ecs {

	class Store;

	// One attribute's value, whatever type it is.
	//
	// **A struct with every field rather than a variant**, which is
	// `game::PropertyValue`'s trade and is made for the same reason: this crosses
	// between a store, a script and a document with its type carried alongside,
	// and a variant would cost a visitor at each of the three.
	//
	// It is the widest type in this header by far - the two sequences are 656
	// bytes between them - and that is affordable only because attributes are
	// stored in a resource table rather than in a column. A `PropertyValue`-shaped
	// thing in an archetype would be the mistake this whole file exists to avoid.
	//
	// @since v0.10
	struct AttributeValue {
		// Which of the fields below is meaningful.
		//
		// `Opaque` is what an unset attribute reads as, which is how
		// `GetAttribute` says "there is no such thing" without a second return.
		PropertyType Type = PropertyType::Opaque;

		// The plain scalar cases, one per width `PropertyType` names.
		//
		// **Read only when `Type` says so**, which is the whole discipline of a
		// struct-with-every-field: nothing here is cleared when another case is
		// written, so a reader that trusts `Float` without checking `Type` gets
		// whatever the last `Float` attribute on this entity happened to be.
		//@{
		bool Bool = false;
		int32_t Int32 = 0;
		int64_t Int64 = 0;
		float Float = 0.0f;
		double Double = 0.0;
		//@}

		// Used for both `Name` and `Enum`, exactly as `game::PropertyValue` does.
		core::Name Name;

		// The owning-string case. **The one an author actually reaches for**, and
		// the reason `PropertyType::String` exists at all: a value a game
		// *computes* must be able to go away, where a `core::Name` never does.
		std::string String;

		// The datatype cases - every `core/types` value a script can author.
		//
		// **The two sequences are 656 bytes between them and are carried
		// anyway**, which is the trade this struct's header opens with: an
		// attribute lives in a resource table rather than in a column, so width costs
		// the entities that have one instead of every entity in the world.
		//
		// Each is named for its type so a reader never has to look up which
		// field a `PropertyType` selects - the enum member and the field spell
		// the same word.
		//@{
		core::Vector3 Vector3;
		core::CFrame CFrame;
		core::Color3 Color3;
		core::Vector2 Vector2;
		core::UDim UDim;
		core::UDim2 UDim2;
		core::Rect Rect;
		core::NumberRange NumberRange;
		core::NumberSequence NumberSequence;
		core::ColorSequence ColorSequence;
		//@}
	};

	// Reports whether a type may be stored as an attribute.
	//
	// **`Reference` is the only refusal, and it is not an oversight.** An
	// `ecs::Entity` is a handle within one world and an attribute survives a save
	// file, so storing one would write a number that means a different row when it
	// is read back - rule 4's hazard with no name to fall back on. A game that
	// wants to point at something stores its instance's name.
	//
	// `Opaque` is refused too, because it is the absence of a value rather than
	// one.
	//
	// @param type The type to test.
	// @return `true` when an attribute may hold it.
	bool AttributeTypeAllowed(PropertyType type);

	// One attribute of one instance, with the revision of its last change.
	//
	// **Held compactly, not as an `AttributeValue`.** A value of a small type
	// (a number, a vector, a `CFrame`, a name) is kept as the bytes of its one
	// field, so a slot is under a cache line and an instance's slots sit
	// together. A string or a sequence is kept whole on the heap and reused by
	// the next write of the same kind, so rewriting one does not allocate.
	//
	// **A removed attribute keeps its slot as `Opaque`**, so the revision of the
	// removal stays readable by a listener that polls it. Every reader of values
	// skips such a slot.
	struct AttributeSlot {
		// The attribute's `core::Name` id in this process.
		uint32_t Name = 0;

		// The value's type. `Opaque` marks a removal.
		PropertyType Type = PropertyType::Opaque;

		// The table revision of the last write or removal. Zero for a value that
		// was copied in without one, as `SelectAttributes` does.
		uint64_t Revision = 0;

		// The field `Type` selects, for a small type; zeroed past its width.
		std::array<std::byte, 32> Small{};

		// The whole value, for a type too wide for `Small`; null otherwise.
		std::unique_ptr<AttributeValue> Wide;

		AttributeSlot() = default;
		AttributeSlot(const AttributeSlot &other);
		AttributeSlot &operator=(const AttributeSlot &other);
		AttributeSlot(AttributeSlot &&) noexcept = default;
		AttributeSlot &operator=(AttributeSlot &&) noexcept = default;
		~AttributeSlot();

		// Whether the slot holds a value rather than a removal.
		bool Live() const {
			return Type != PropertyType::Opaque;
		}

		// Copies the value into `out`: its type and the field the type selects.
		// Other fields of `out` are left as they were.
		void Read(AttributeValue &out) const;
	};

	// Every attribute slot of one instance.
	struct AttributeRow {
		// The instance's id narrowed to its index; `DropAttributes` erases the
		// row when the instance is destroyed, so a reused index inherits nothing.
		uint32_t Entity = 0;

		// How many slots hold a value rather than a removal.
		uint32_t Live = 0;

		// The table's journal stamp for this row's newest change. See
		// `AttributeTable::ChangedSince`.
		uint64_t Stamp = 0;

		// Unordered and scanned linearly: an instance carries a handful of
		// attributes, and the name and revision sit at the front of each slot.
		std::vector<AttributeSlot> Slots;

		// The slot for `name`, live or removed, or null.
		const AttributeSlot *Find(uint32_t name) const;
	};

	// Every attribute in one world.
	//
	// A resource. See the header for why this is not a component.
	//
	// **One flat table, not a map of maps.** Rows sit in one vector, found
	// through an open-addressed index keyed by the entity's index, and each row
	// keeps its values and their revisions side by side. A script reading or
	// writing one attribute is one probe of the index and one scan of a short
	// row, with no allocation once the slot exists. Rows move when another row
	// is erased, so nothing outside the table keeps a row or slot pointer
	// across a write.
	//
	// @since v0.10
	class AttributeTable {
	  public:
		AttributeTable();
		AttributeTable(const AttributeTable &other);
		AttributeTable(AttributeTable &&other) noexcept;
		AttributeTable &operator=(const AttributeTable &other);
		AttributeTable &operator=(AttributeTable &&other) noexcept;
		~AttributeTable();

		// The next revision `TakeRevision` hands out. Runtime only, never saved.
		uint64_t NextRevision = 1;

		// The row for an instance, or null when it has never had an attribute.
		const AttributeRow *Find(uint32_t entity) const;

		// The slot for one attribute, live or removed, or null.
		const AttributeSlot *FindSlot(uint32_t entity, uint32_t name) const;

		// Reads one live attribute into `out`.
		//
		// @return `false`, leaving `out` alone, when it is absent or removed.
		bool Read(uint32_t entity, uint32_t name, AttributeValue &out) const;

		// Every row, in no particular order. A row whose `Live` is zero holds only
		// the revisions of removals.
		std::span<const AttributeRow> Rows() const {
			return rows;
		}

		// Whether any instance holds a live value.
		bool HasValues() const {
			return values != 0;
		}

		// A fresh revision: never zero, always above every one handed out before.
		uint64_t TakeRevision();

		// Sets one attribute and the revision it was set at. An `Opaque`
		// value records a removal: the slot is kept with `revision` and stops
		// reading as a value. Only the field `value.Type` selects is copied, so a
		// write moves a few bytes rather than a whole `AttributeValue`.
		void SetValue(uint32_t entity, uint32_t name, const AttributeValue &value, uint64_t revision);

		// Sets one attribute's revision and leaves its value alone, creating a
		// removed slot when there is none.
		void SetRevision(uint32_t entity, uint32_t name, uint64_t revision);

		// Replaces (or adds) the row for `row.Entity` with `row`.
		void ReplaceRow(AttributeRow row);

		// Drops one instance's row, values and revisions alike.
		//
		// @return `false` when the instance had none.
		bool EraseRow(uint32_t entity);

		// Drops every row. `NextRevision` is left alone.
		void Clear();

		// **The change journal**, which lets a reader find the rows written
		// since it last looked without walking the table. Every write, removal
		// or replaced row stamps its row and notes it here; a reader keeps the
		// `JournalCursor` it last read and asks `ChangedSince` for what moved
		// after it. Runtime only, never saved.
		//
		// A copied or moved table starts a journal of its own with a new
		// `JournalId`, so a reader holding a cursor into another table can tell
		// that the cursor means nothing here and walk the rows once instead.
		uint64_t JournalId() const {
			return journalId;
		}

		// The stamp of the newest change. A later `ChangedSince` with this
		// cursor lists only rows written after this call.
		uint64_t JournalCursor() const {
			return stamp;
		}

		// Appends to `out` the entity index of every row changed after
		// `cursor`, once each, in the order of their newest change. Erased rows
		// are left out. Costs the changes since `cursor`, not the table.
		void ChangedSince(uint64_t cursor, std::vector<uint32_t> &out) const;

	  private:
		// One entry of the open-addressed index. `Position` is the row's place
		// in `rows` plus one, so zero marks an empty entry.
		struct IndexEntry {
			uint32_t Entity = 0;
			uint32_t Position = 0;
		};

		// One journal entry: a row and the stamp it was given.
		struct Change {
			uint64_t Stamp = 0;
			uint32_t Entity = 0;
		};

		size_t Probe(uint32_t entity) const;
		AttributeRow &RowFor(uint32_t entity);
		void Grow();
		void Touch(AttributeRow &row);

		std::vector<AttributeRow> rows;
		std::vector<IndexEntry> index; // Power-of-two size, at most half full.
		size_t values = 0;			   // Live slots across every row.

		// Ascending by stamp. An entry whose row now holds a newer stamp is
		// superseded and is dropped when the journal outgrows the rows.
		std::vector<Change> journal;
		uint64_t stamp = 0;
		uint64_t journalId = 0;
	};

	// Copies attributes for the supplied visible authority instances only.
	// Predicted, client-local and dead owners are excluded. Work is bounded by
	// the supplied owner list and its attributes; runtime revisions are omitted.
	AttributeTable SelectAttributes(const Store &store, std::span<const Entity> instances);

	// Gives an incoming copy of the table revisions that continue `previous`.
	// A replica replaces its whole table when a new one arrives and the wire
	// carries no revisions, so without this every arrival would restart them
	// and a changed value could repeat its old revision. Unchanged values keep
	// their revision; changed, added and removed ones get a new one.
	void CarryAttributeRevisions(const AttributeTable &previous, AttributeTable &incoming);

	// Writes one instance's attribute changes for a replica: every slot of
	// `row` whose revision is above `after`, removals included, by name as
	// text. With `after` zero the entry is the whole row instead (live slots
	// only), marked to replace whatever the reader holds for the instance.
	// The format is private to this pair; `ReadAttributeChanges` reads it.
	//
	// @return The newest revision `row` holds, which a reader of this entry is
	//         current through. A partial entry with no slot above `after` is
	//         not written and returns zero; a whole entry is always written,
	//         and returns zero only for a row with no revisions at all.
	uint64_t WriteAttributeChanges(core::ByteWriter &writer, const AttributeRow &row, uint64_t after);

	// Reads one entry written by `WriteAttributeChanges` into `entity`'s row.
	// A value that differs from the one held takes a fresh revision of
	// `table`, as does a removal of a live value, so a listener polling
	// revisions hears exactly what changed. A whole-row entry removes every
	// live value it does not name. With a null `table` the entry is read and
	// dropped, which keeps a reader in step past a refused row.
	//
	// @return `false` when the entry is malformed.
	bool ReadAttributeChanges(core::ByteReader &reader, AttributeTable *table, uint32_t entity);

	// Reads one attribute.
	//
	// @param store    The world.
	// @param instance The instance.
	// @param name     The attribute's name.
	// @param out      On success, its type and the field the type selects are
	//                 written; other fields and every failure leave it alone.
	// @return `false` when the instance has no such attribute.
	bool GetAttribute(const Store &store, Entity instance, core::Name name, AttributeValue &out);

	// Whether any instance carries an attribute called `name`. Walks only the
	// instances that have attributes, so a caller about to look `name` up on
	// every drawn instance can skip all of them when nothing has it.
	//
	// @since v0.26
	bool AnyAttributeNamed(const Store &store, core::Name name);

	// Returns the latest write revision of one attribute, or zero when it has
	// never been written in this incarnation of the world.  Revisions are
	// runtime-only and are deliberately not part of snapshots.
	uint64_t AttributeRevision(const Store &store, Entity instance, core::Name name);

	// Writes one attribute, creating the table if the world has none.
	//
	// **Setting a value of type `Opaque` removes the attribute**, which is
	// Roblox's `SetAttribute(name, nil)` and is the only spelling that lets a
	// script take one back. A separate `RemoveAttribute` would be a second way to
	// say it, and the two would drift the first time one of them started firing a
	// signal the other did not.
	//
	// @param store    The world.
	// @param instance The instance. Must be alive.
	// @param name     The attribute's name.
	// @param value    What to store. `Opaque` removes.
	// @return `false` for a dead instance, a refused type, or a table that
	//         cannot be created in an adopt-only store.
	bool SetAttribute(Store &store, Entity instance, core::Name name, const AttributeValue &value);

	// Writes one value the way a save does.
	void WriteAttributeValue(core::ByteWriter &writer, const AttributeValue &value);
	// Reads one value `WriteAttributeValue` wrote. A type no attribute holds
	// reads as `Opaque`; check `reader.Failed()` for a short or bad input.
	AttributeValue ReadAttributeValue(core::ByteReader &reader);

	// Every attribute an instance carries, by name.
	//
	// **Sorted by name rather than in hash order**, because the callers are a
	// script iterating and a document being written, and both want the same
	// answer twice - `mono.tools/bindings`' argument for sorting a component set,
	// applied to a value somebody saves.
	//
	// @param store    The world.
	// @param instance The instance.
	// @return The names, sorted. Empty for an instance with none.
	std::vector<core::Name> AttributeNames(const Store &store, Entity instance);

	// Drops every attribute an instance carries.
	//
	// **Not the destroy path.** An instance being destroyed is cleaned up by
	// `StoreState`'s `DropAttributes`, which reaches the table by component id
	// because it sits below this header - one hook rather than two, for the
	// reason written there. This is the deliberate call: a scripting surface
	// clearing an instance's attributes in one step rather than naming each.
	//
	// @param store    The world.
	// @param instance The instance.
	// @return How many were dropped.
	size_t ClearAttributes(Store &store, Entity instance);

	// Registers the `AttributeTable` resource under an explicit name.
	//
	// Idempotent and process-wide, like every other registration.
	void RegisterAttributeComponents();
}

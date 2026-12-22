#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <type_traits>
#include <vector>

namespace engine::ecs {

	bool AttributeTypeAllowed(PropertyType type) {
		// A closed refusal rather than a closed acceptance: an attribute is the
		// least restricted place userland holds anything. Roblox's holds no ray.
		return type != PropertyType::Reference && type != PropertyType::Opaque && type != PropertyType::Ray;
	}

	namespace {
		// The table, or null. Const path - never creates one.
		const AttributeTable *TableOf(const Store &store) {
			return store.Resource<AttributeTable>();
		}

		// Places an entity index in the index. Indices are handed out densely
		// and scripts tend to visit instances in the order they were made, so
		// neighbouring indices keep neighbouring entries and a walk over them
		// reads the index in order. The high half is folded in so indices far
		// apart, such as the predicted range, still spread.
		size_t HashEntity(uint32_t entity) {
			return entity ^ (entity >> 16);
		}

		// A process-unique journal identity for a new, copied or cleared table.
		uint64_t NewJournalId() {
			static std::atomic<uint64_t> next{1};
			return next.fetch_add(1, std::memory_order_relaxed);
		}

		// Calls `visit` with the field of `value` that `type` selects, when that
		// field is small enough for `AttributeSlot::Small`.
		//
		// @return `false` for a type a slot holds whole. Every enumerator is
		//         listed, so a new type is a compile warning here rather than a
		//         value silently held in the wrong form.
		template <class Value, class Visit>
		bool VisitSmallField(Value &value, PropertyType type, Visit &&visit) {
			switch (type) {
			case PropertyType::Bool:
				visit(value.Bool);
				return true;
			case PropertyType::Int32:
				visit(value.Int32);
				return true;
			case PropertyType::Int64:
				visit(value.Int64);
				return true;
			case PropertyType::Float:
				visit(value.Float);
				return true;
			case PropertyType::Double:
				visit(value.Double);
				return true;
			case PropertyType::Name:
			case PropertyType::Enum:
				visit(value.Name);
				return true;
			case PropertyType::Vector3:
				visit(value.Vector3);
				return true;
			case PropertyType::CFrame:
				visit(value.CFrame);
				return true;
			case PropertyType::Color3:
				visit(value.Color3);
				return true;
			case PropertyType::Vector2:
				visit(value.Vector2);
				return true;
			case PropertyType::UDim:
				visit(value.UDim);
				return true;
			case PropertyType::UDim2:
				visit(value.UDim2);
				return true;
			case PropertyType::Rect:
				visit(value.Rect);
				return true;
			case PropertyType::NumberRange:
				visit(value.NumberRange);
				return true;
			case PropertyType::String:
			case PropertyType::NumberSequence:
			case PropertyType::ColorSequence:
			case PropertyType::Reference:
			case PropertyType::Ray:
			case PropertyType::Opaque:
				return false;
			}
			return false;
		}

		// The slot for `name` in `row`, added as a removal when there is none.
		AttributeSlot &SlotIn(AttributeRow &row, uint32_t name) {
			for (AttributeSlot &slot : row.Slots) {
				if (slot.Name == name) return slot;
			}
			AttributeSlot &slot = row.Slots.emplace_back();
			slot.Name = name;
			return slot;
		}

		// Stores `value` in `slot`, which must not be a removal. A small field
		// is copied as bytes; a wide value reuses the slot's heap value when it
		// has one, so a string rewritten each tick keeps its buffer.
		void Hold(AttributeSlot &slot, const AttributeValue &value) {
			const bool small = VisitSmallField(value, value.Type, [&slot](const auto &field) {
				using Field = std::remove_cvref_t<decltype(field)>;
				static_assert(std::is_trivially_copyable_v<Field> && sizeof(Field) <= sizeof(slot.Small));
				slot.Small = {};
				std::memcpy(slot.Small.data(), &field, sizeof(Field));
			});
			if (small) {
				slot.Wide.reset();
			} else if (slot.Wide == nullptr) {
				slot.Wide = std::make_unique<AttributeValue>(value);
			} else if (value.Type == PropertyType::String) {
				slot.Wide->Type = PropertyType::String;
				slot.Wide->String = value.String;
			} else {
				*slot.Wide = value;
			}
			slot.Type = value.Type;
		}
	}

	AttributeSlot::AttributeSlot(const AttributeSlot &other)
		: Name(other.Name), Type(other.Type), Revision(other.Revision), Small(other.Small),
		  Wide(other.Wide == nullptr ? nullptr : std::make_unique<AttributeValue>(*other.Wide)) {}

	AttributeSlot &AttributeSlot::operator=(const AttributeSlot &other) {
		if (this != &other) {
			*this = AttributeSlot(other);
		}
		return *this;
	}

	AttributeSlot::~AttributeSlot() = default;

	void AttributeSlot::Read(AttributeValue &out) const {
		if (Wide != nullptr) {
			// A string assigns into `out`'s own buffer; a sequence copies whole.
			if (Type == PropertyType::String) {
				out.String = Wide->String;
				out.Type = Type;
			} else {
				out = *Wide;
			}
			return;
		}
		VisitSmallField(out, Type, [this](auto &field) { std::memcpy(&field, Small.data(), sizeof(field)); });
		out.Type = Type;
	}

	AttributeTable::AttributeTable() : journalId(NewJournalId()) {}

	AttributeTable::AttributeTable(const AttributeTable &other)
		: NextRevision(other.NextRevision), rows(other.rows), index(other.index), values(other.values),
		  journal(other.journal), stamp(other.stamp), journalId(NewJournalId()) {}

	AttributeTable::AttributeTable(AttributeTable &&other) noexcept
		: NextRevision(other.NextRevision), rows(std::move(other.rows)), index(std::move(other.index)),
		  values(other.values), journal(std::move(other.journal)), stamp(other.stamp),
		  journalId(NewJournalId()) {
		other.Clear();
	}

	AttributeTable &AttributeTable::operator=(const AttributeTable &other) {
		if (this != &other) {
			NextRevision = other.NextRevision;
			rows = other.rows;
			index = other.index;
			values = other.values;
			journal = other.journal;
			stamp = other.stamp;
			journalId = NewJournalId();
		}
		return *this;
	}

	AttributeTable &AttributeTable::operator=(AttributeTable &&other) noexcept {
		if (this != &other) {
			NextRevision = other.NextRevision;
			rows = std::move(other.rows);
			index = std::move(other.index);
			values = other.values;
			journal = std::move(other.journal);
			stamp = other.stamp;
			journalId = NewJournalId();
			other.Clear();
		}
		return *this;
	}

	AttributeTable::~AttributeTable() = default;

	const AttributeSlot *AttributeRow::Find(uint32_t name) const {
		for (const AttributeSlot &slot : Slots) {
			if (slot.Name == name) return &slot;
		}
		return nullptr;
	}

	size_t AttributeTable::Probe(uint32_t entity) const {
		// The entry holding `entity`, or the empty entry where it would go.
		const size_t mask = index.size() - 1;
		size_t at = HashEntity(entity) & mask;
		while (index[at].Position != 0 && index[at].Entity != entity) {
			at = (at + 1) & mask;
		}
		return at;
	}

	const AttributeRow *AttributeTable::Find(uint32_t entity) const {
		if (rows.empty()) return nullptr;
		const IndexEntry &entry = index[Probe(entity)];
		return entry.Position == 0 ? nullptr : &rows[entry.Position - 1];
	}

	const AttributeSlot *AttributeTable::FindSlot(uint32_t entity, uint32_t name) const {
		const AttributeRow *row = Find(entity);
		return row == nullptr ? nullptr : row->Find(name);
	}

	bool AttributeTable::Read(uint32_t entity, uint32_t name, AttributeValue &out) const {
		const AttributeSlot *slot = FindSlot(entity, name);
		if (slot == nullptr || !slot->Live()) return false;
		slot->Read(out);
		return true;
	}

	uint64_t AttributeTable::TakeRevision() {
		uint64_t revision = NextRevision++;
		if (revision == 0) {
			revision = NextRevision++;
		}
		return revision;
	}

	void AttributeTable::Grow() {
		// Doubles the index and re-seats every row. Kept at most half full so a
		// probe ends within a few entries.
		const size_t size = index.empty() ? 16 : index.size() * 2;
		index.assign(size, IndexEntry{});
		for (size_t position = 0; position < rows.size(); position++) {
			index[Probe(rows[position].Entity)] =
				IndexEntry{rows[position].Entity, static_cast<uint32_t>(position + 1)};
		}
	}

	AttributeRow &AttributeTable::RowFor(uint32_t entity) {
		if ((rows.size() + 1) * 2 > index.size()) {
			Grow();
		}
		IndexEntry &entry = index[Probe(entity)];
		if (entry.Position != 0) {
			return rows[entry.Position - 1];
		}
		rows.push_back(AttributeRow{entity, 0, 0, {}});
		entry = IndexEntry{entity, static_cast<uint32_t>(rows.size())};
		return rows.back();
	}

	void
	AttributeTable::SetValue(uint32_t entity, uint32_t name, const AttributeValue &value, uint64_t revision) {
		AttributeRow &row = RowFor(entity);
		AttributeSlot &slot = SlotIn(row, name);
		const bool wasLive = slot.Live();
		if (value.Type == PropertyType::Opaque) {
			slot.Type = PropertyType::Opaque;
			slot.Wide.reset();
			if (wasLive) {
				row.Live--;
				values--;
			}
		} else {
			Hold(slot, value);
			if (!wasLive) {
				row.Live++;
				values++;
			}
		}
		slot.Revision = revision;
		Touch(row);
	}

	void AttributeTable::SetRevision(uint32_t entity, uint32_t name, uint64_t revision) {
		AttributeRow &row = RowFor(entity);
		SlotIn(row, name).Revision = revision;
		Touch(row);
	}

	void AttributeTable::ReplaceRow(AttributeRow row) {
		AttributeRow &held = RowFor(row.Entity);
		values -= held.Live;
		held = std::move(row);
		values += held.Live;
		Touch(held);
	}

	void AttributeTable::Touch(AttributeRow &row) {
		// Every change takes a new stamp, so a reader whose cursor is the last
		// one still sees it. A row that already holds the newest entry moves
		// that entry forward rather than adding one.
		const uint64_t previous = row.Stamp;
		row.Stamp = ++stamp;
		if (previous != 0 && !journal.empty() && journal.back().Stamp == previous) {
			journal.back().Stamp = row.Stamp;
			return;
		}
		journal.push_back(Change{row.Stamp, row.Entity});

		// Superseded entries go once the journal is twice the rows, so it stays
		// bounded by the table and each write pays for its own removal.
		if (journal.size() > 2 * rows.size() + 64) {
			std::erase_if(journal, [this](const Change &change) {
				const AttributeRow *held = Find(change.Entity);
				return held == nullptr || held->Stamp != change.Stamp;
			});
		}
	}

	void AttributeTable::ChangedSince(uint64_t cursor, std::vector<uint32_t> &out) const {
		auto at = std::upper_bound(
			journal.begin(), journal.end(), cursor, [](uint64_t value, const Change &change) {
				return value < change.Stamp;
			}
		);
		for (; at != journal.end(); ++at) {
			// Only a row's newest entry names it, so each row is listed once.
			const AttributeRow *held = Find(at->Entity);
			if (held != nullptr && held->Stamp == at->Stamp) out.push_back(at->Entity);
		}
	}

	bool AttributeTable::EraseRow(uint32_t entity) {
		if (rows.empty()) return false;
		const size_t mask = index.size() - 1;
		size_t hole = Probe(entity);
		if (index[hole].Position == 0) return false;
		const size_t position = index[hole].Position - 1;

		// Backward-shift deletion: pull later entries of the same run into the
		// hole so a probe never stops early at it.
		for (size_t next = (hole + 1) & mask; index[next].Position != 0; next = (next + 1) & mask) {
			const size_t home = HashEntity(index[next].Entity) & mask;
			const bool between = hole <= next ? (hole < home && home <= next) : (hole < home || home <= next);
			if (between) continue;
			index[hole] = index[next];
			hole = next;
		}
		index[hole] = IndexEntry{};

		// The last row fills the gap, and its index entry follows it.
		values -= rows[position].Live;
		if (position + 1 != rows.size()) {
			rows[position] = std::move(rows.back());
			index[Probe(rows[position].Entity)].Position = static_cast<uint32_t>(position + 1);
		}
		rows.pop_back();
		return true;
	}

	void AttributeTable::Clear() {
		rows.clear();
		index.clear();
		values = 0;
		// Every row went at once, which no journal entry says, so a reader's
		// cursor is void.
		journal.clear();
		journalId = NewJournalId();
	}

	AttributeTable SelectAttributes(const Store &store, std::span<const Entity> instances) {
		AttributeTable selected;
		const AttributeTable *table = TableOf(store);
		if (table == nullptr || !table->HasValues()) return selected;
		for (const Entity instance : instances) {
			// The table first: most instances carry no attributes, and the
			// locality test below walks an instance's whole ancestry.
			const AttributeRow *row = table->Find(static_cast<uint32_t>(instance.Id));
			if (row == nullptr || row->Live == 0) continue;
			if (!store.Alive(instance) || Store::IsPredicted(instance) ||
				IsClientLocalInstance(store, instance))
				continue;
			AttributeRow copy = *row;
			std::erase_if(copy.Slots, [](const AttributeSlot &slot) { return !slot.Live(); });
			for (AttributeSlot &slot : copy.Slots)
				slot.Revision = 0;
			selected.ReplaceRow(std::move(copy));
		}
		return selected;
	}

	bool GetAttribute(const Store &store, Entity instance, core::Name name, AttributeValue &out) {
		const AttributeTable *table = TableOf(store);
		if (table == nullptr || !name.IsValid()) {
			return false;
		}
		return table->Read(static_cast<uint32_t>(instance.Id), name.Id(), out);
	}

	bool AnyAttributeNamed(const Store &store, core::Name name) {
		const AttributeTable *table = TableOf(store);
		if (table == nullptr || !name.IsValid()) return false;
		for (const AttributeRow &row : table->Rows()) {
			const AttributeSlot *slot = row.Find(name.Id());
			if (slot != nullptr && slot->Live()) return true;
		}
		return false;
	}

	uint64_t AttributeRevision(const Store &store, Entity instance, core::Name name) {
		const AttributeTable *table = TableOf(store);
		if (table == nullptr || !name.IsValid()) {
			return 0;
		}
		const AttributeSlot *slot = table->FindSlot(static_cast<uint32_t>(instance.Id), name.Id());
		return slot == nullptr ? 0 : slot->Revision;
	}

	bool SetAttribute(Store &store, Entity instance, core::Name name, const AttributeValue &value) {
		if (!name.IsValid() || !store.Alive(instance)) {
			return false;
		}
		const auto entity = static_cast<uint32_t>(instance.Id);

		// **Removal first, before the table is created.** Clearing an attribute on
		// a world that has never had one should not leave an empty table behind -
		// and more usefully, it means `SetAttribute(name, nil)` is safe on any
		// instance rather than only on ones that have been written to.
		if (value.Type == PropertyType::Opaque) {
			auto *table = store.ResourceMutable<AttributeTable>();
			const AttributeSlot *slot = table == nullptr ? nullptr : table->FindSlot(entity, name.Id());
			if (slot == nullptr || !slot->Live()) {
				return true;
			}
			table->SetValue(entity, name.Id(), value, table->TakeRevision());
			return true;
		}

		if (!AttributeTypeAllowed(value.Type)) {
			return false;
		}

		if (!store.HasResource<AttributeTable>()) {
			// Created on first write rather than by whatever furnishes a world,
			// so a world with no attributes carries no table - which is what makes
			// the "costs nothing at all" claim in the header true.
			store.SetResource(AttributeTable{});
		}

		auto *table = store.ResourceMutable<AttributeTable>();
		if (table == nullptr) {
			// An adopt-only replica refuses `SetResource`. Reported rather than
			// asserted: a script running on a replica writing an attribute is an
			// ordinary mistake and not a fault.
			return false;
		}

		table->SetValue(entity, name.Id(), value, table->TakeRevision());
		return true;
	}

	std::vector<core::Name> AttributeNames(const Store &store, Entity instance) {
		std::vector<core::Name> names;

		const AttributeTable *table = TableOf(store);
		if (table == nullptr) {
			return names;
		}

		const AttributeRow *row = table->Find(static_cast<uint32_t>(instance.Id));
		if (row == nullptr) {
			return names;
		}

		names.reserve(row->Live);
		for (const AttributeSlot &slot : row->Slots) {
			if (slot.Live()) names.push_back(core::Name::FromId(slot.Name));
		}

		// By text, not by id: an id is a first-seen counter and its order is
		// whatever the process happened to intern in, which differs between two
		// runs of one scene.
		std::sort(names.begin(), names.end(), [](const core::Name &left, const core::Name &right) {
			return left.Text() < right.Text();
		});
		return names;
	}

	size_t ClearAttributes(Store &store, Entity instance) {
		auto *table = store.ResourceMutable<AttributeTable>();
		if (table == nullptr) {
			return 0;
		}

		const auto entity = static_cast<uint32_t>(instance.Id);
		const AttributeRow *row = table->Find(entity);
		if (row == nullptr) {
			return 0;
		}

		// Each value becomes a removal with its own revision, as removing them
		// one at a time would leave them.
		std::vector<uint32_t> live;
		live.reserve(row->Live);
		for (const AttributeSlot &slot : row->Slots) {
			if (slot.Live()) live.push_back(slot.Name);
		}
		for (const uint32_t name : live) {
			table->SetValue(entity, name, AttributeValue{}, table->TakeRevision());
		}
		return live.size();
	}

	namespace {
		// The wire form.
		//
		// **Both keys cross carefully and for different reasons.** A `core::Name`
		// id is a first-seen counter, so the name is written as *text* - rule 4,
		// exactly as every other name in the engine crosses. An entity id is a
		// slot this world allocated, and it is written raw, which is legal here
		// and only here: a snapshot restores a *whole world* including its entity
		// ids, so the number means the same thing on the way back in. A `game`
		// document, which does not preserve ids, resolves references through its
		// own local table and never reaches this pair.
		//
		// **Field by field and never as an object representation**, which is the
		// rule `scene::WriteVisuals` follows for holding a name and which applies
		// here for a second reason too: a `NumberSequence` is 248 bytes of which
		// the unused tail is most of it, and writing `Count` stops is the
		// difference between a save file that carries a gradient and one that
		// carries twenty slots to say it.
		void WriteValue(core::ByteWriter &writer, const AttributeValue &value) {
			writer.WriteUInt8(static_cast<uint8_t>(value.Type));

			switch (value.Type) {
			case PropertyType::Bool:
				writer.WriteBool(value.Bool);
				break;
			case PropertyType::Int32:
				writer.WriteInt32(value.Int32);
				break;
			case PropertyType::Int64:
				writer.WriteInt64(value.Int64);
				break;
			case PropertyType::Float:
				writer.WriteFloat(value.Float);
				break;
			case PropertyType::Double:
				writer.WriteDouble(value.Double);
				break;
			case PropertyType::Name:
			case PropertyType::Enum:
				writer.WriteName(value.Name);
				break;
			case PropertyType::String:
				writer.WriteString(value.String);
				break;
			case PropertyType::Vector3:
				writer.WriteFloat(value.Vector3.X);
				writer.WriteFloat(value.Vector3.Y);
				writer.WriteFloat(value.Vector3.Z);
				break;
			case PropertyType::Color3:
				writer.WriteFloat(value.Color3.R);
				writer.WriteFloat(value.Color3.G);
				writer.WriteFloat(value.Color3.B);
				break;
			case PropertyType::CFrame:
				writer.WriteFloat(value.CFrame.Position.X);
				writer.WriteFloat(value.CFrame.Position.Y);
				writer.WriteFloat(value.CFrame.Position.Z);
				writer.WriteFloat(value.CFrame.QuaternionX);
				writer.WriteFloat(value.CFrame.QuaternionY);
				writer.WriteFloat(value.CFrame.QuaternionZ);
				writer.WriteFloat(value.CFrame.QuaternionW);
				break;
			case PropertyType::Vector2:
				writer.WriteFloat(value.Vector2.X);
				writer.WriteFloat(value.Vector2.Y);
				break;
			case PropertyType::UDim:
				writer.WriteFloat(value.UDim.Scale);
				writer.WriteFloat(value.UDim.Offset);
				break;
			case PropertyType::UDim2:
				writer.WriteFloat(value.UDim2.X.Scale);
				writer.WriteFloat(value.UDim2.X.Offset);
				writer.WriteFloat(value.UDim2.Y.Scale);
				writer.WriteFloat(value.UDim2.Y.Offset);
				break;
			case PropertyType::Rect:
				writer.WriteFloat(value.Rect.Min.X);
				writer.WriteFloat(value.Rect.Min.Y);
				writer.WriteFloat(value.Rect.Max.X);
				writer.WriteFloat(value.Rect.Max.Y);
				break;
			case PropertyType::NumberRange:
				writer.WriteFloat(value.NumberRange.Minimum);
				writer.WriteFloat(value.NumberRange.Maximum);
				break;
			case PropertyType::NumberSequence:
				writer.WriteUInt32(value.NumberSequence.Count);
				for (uint32_t index = 0; index < value.NumberSequence.Count; index++) {
					const core::NumberKeypoint &stop = value.NumberSequence.Keypoints[index];
					writer.WriteFloat(stop.Time);
					writer.WriteFloat(stop.Value);
					writer.WriteFloat(stop.Envelope);
				}
				break;
			case PropertyType::ColorSequence:
				writer.WriteUInt32(value.ColorSequence.Count);
				for (uint32_t index = 0; index < value.ColorSequence.Count; index++) {
					const core::ColorKeypoint &stop = value.ColorSequence.Keypoints[index];
					writer.WriteFloat(stop.Time);
					writer.WriteFloat(stop.Value.R);
					writer.WriteFloat(stop.Value.G);
					writer.WriteFloat(stop.Value.B);
				}
				break;
			case PropertyType::Reference:
			case PropertyType::Ray:
			case PropertyType::Opaque:
				// Never stored - `AttributeTypeAllowed` refuses both - so nothing
				// is written and the reader writes nothing back.
				break;
			}
		}

		AttributeValue ReadValue(core::ByteReader &reader) {
			AttributeValue value;
			const auto type = static_cast<PropertyType>(reader.ReadUInt8());
			value.Type = type;

			switch (type) {
			case PropertyType::Bool:
				value.Bool = reader.ReadBool();
				break;
			case PropertyType::Int32:
				value.Int32 = reader.ReadInt32();
				break;
			case PropertyType::Int64:
				value.Int64 = reader.ReadInt64();
				break;
			case PropertyType::Float:
				value.Float = reader.ReadFloat();
				break;
			case PropertyType::Double:
				value.Double = reader.ReadDouble();
				break;
			case PropertyType::Name:
			case PropertyType::Enum:
				value.Name = reader.ReadName();
				break;
			case PropertyType::String:
				value.String = std::string(reader.ReadString());
				break;
			case PropertyType::Vector3:
				value.Vector3.X = reader.ReadFloat();
				value.Vector3.Y = reader.ReadFloat();
				value.Vector3.Z = reader.ReadFloat();
				break;
			case PropertyType::Color3:
				value.Color3.R = reader.ReadFloat();
				value.Color3.G = reader.ReadFloat();
				value.Color3.B = reader.ReadFloat();
				break;
			case PropertyType::CFrame:
				value.CFrame.Position.X = reader.ReadFloat();
				value.CFrame.Position.Y = reader.ReadFloat();
				value.CFrame.Position.Z = reader.ReadFloat();
				value.CFrame.QuaternionX = reader.ReadFloat();
				value.CFrame.QuaternionY = reader.ReadFloat();
				value.CFrame.QuaternionZ = reader.ReadFloat();
				value.CFrame.QuaternionW = reader.ReadFloat();
				break;
			case PropertyType::Vector2:
				value.Vector2.X = reader.ReadFloat();
				value.Vector2.Y = reader.ReadFloat();
				break;
			case PropertyType::UDim:
				value.UDim.Scale = reader.ReadFloat();
				value.UDim.Offset = reader.ReadFloat();
				break;
			case PropertyType::UDim2:
				value.UDim2.X.Scale = reader.ReadFloat();
				value.UDim2.X.Offset = reader.ReadFloat();
				value.UDim2.Y.Scale = reader.ReadFloat();
				value.UDim2.Y.Offset = reader.ReadFloat();
				break;
			case PropertyType::Rect:
				value.Rect.Min.X = reader.ReadFloat();
				value.Rect.Min.Y = reader.ReadFloat();
				value.Rect.Max.X = reader.ReadFloat();
				value.Rect.Max.Y = reader.ReadFloat();
				break;
			case PropertyType::NumberRange: {
				const float minimum = reader.ReadFloat();
				value.NumberRange = core::NumberRange{minimum, reader.ReadFloat()};
				break;
			}
			case PropertyType::NumberSequence: {
				const uint32_t count = reader.ReadUInt32();
				for (uint32_t index = 0; index < count && !reader.Failed(); index++) {
					const float time = reader.ReadFloat();
					const float number = reader.ReadFloat();
					const float envelope = reader.ReadFloat();

					// Dropped past capacity rather than refused, for
					// `effects::ReadSequence`'s reason: a file holding twenty-one
					// keypoints was written by a build whose cap was higher, and
					// refusing would make the whole world unloadable over one
					// gradient.
					(void)value.NumberSequence.Add(core::NumberKeypoint{time, number, envelope});
				}
				break;
			}
			case PropertyType::ColorSequence: {
				const uint32_t count = reader.ReadUInt32();
				for (uint32_t index = 0; index < count && !reader.Failed(); index++) {
					const float time = reader.ReadFloat();
					const float red = reader.ReadFloat();
					const float green = reader.ReadFloat();
					const float blue = reader.ReadFloat();
					(void)value.ColorSequence.Add(core::ColorKeypoint{time, core::Color3{red, green, blue}});
				}
				break;
			}
			case PropertyType::Reference:
			case PropertyType::Ray:
			case PropertyType::Opaque:
				break;
			}

			return value;
		}

		void WriteTables(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *tables = static_cast<const AttributeTable *>(source);
			for (size_t index = 0; index < count; index++) {
				const AttributeTable &table = tables[index];

				// Rows holding only removals are runtime state and never cross.
				// Row order changes on restore; snapshot and replay bytes must not.
				std::vector<const AttributeRow *> rows;
				rows.reserve(table.Rows().size());
				for (const AttributeRow &row : table.Rows()) {
					if (row.Live != 0) rows.push_back(&row);
				}
				std::sort(rows.begin(), rows.end(), [](const AttributeRow *left, const AttributeRow *right) {
					return left->Entity < right->Entity;
				});

				writer.WriteUInt32(static_cast<uint32_t>(rows.size()));
				std::vector<const AttributeSlot *> slots;
				AttributeValue scratch;
				for (const AttributeRow *row : rows) {
					writer.WriteUInt32(row->Entity);
					writer.WriteUInt32(row->Live);

					slots.clear();
					for (const AttributeSlot &slot : row->Slots) {
						if (slot.Live()) slots.push_back(&slot);
					}
					std::sort(
						slots.begin(),
						slots.end(),
						[](const AttributeSlot *left, const AttributeSlot *right) {
							return core::Name::FromId(left->Name).Text() <
								   core::Name::FromId(right->Name).Text();
						}
					);
					for (const AttributeSlot *slot : slots) {
						writer.WriteName(core::Name::FromId(slot->Name));
						slot->Read(scratch);
						WriteValue(writer, scratch);
					}
				}
			}
		}

		void ReadTables(core::ByteReader &reader, void *destination, size_t count) {
			auto *tables = static_cast<AttributeTable *>(destination);
			for (size_t index = 0; index < count; index++) {
				AttributeTable &table = tables[index];
				table.Clear();
				table.NextRevision = 1;

				const uint32_t entities = reader.ReadUInt32();
				for (uint32_t entity = 0; entity < entities && !reader.Failed(); entity++) {
					const uint32_t id = reader.ReadUInt32();
					const uint32_t attributes = reader.ReadUInt32();

					for (uint32_t attribute = 0; attribute < attributes && !reader.Failed(); attribute++) {
						const core::Name name = reader.ReadName();
						const AttributeValue value = ReadValue(reader);
						if (reader.Failed()) break;

						// **Interned on the way in, which is what makes the id a
						// valid key.** The name crossed as text and
						// `ReadName` interned it in *this* process, so the id it
						// has now is this process's - which is the whole point of
						// writing the text.
						//
						// An `Opaque` value would read as a removal, so it is
						// dropped, as a value of no storable type always was.
						if (name.IsValid() && value.Type != PropertyType::Opaque) {
							table.SetValue(id, name.Id(), value, table.TakeRevision());
						}
					}
				}
			}
		}

		// Whether two live slots hold the same value, by the bytes each would
		// write. A small field compares its zero-padded bytes, which are those
		// bytes; a wide one is written out, which spares `AttributeValue` a
		// hand-written equality that would drift from the codec.
		bool SameValue(const AttributeSlot &left, const AttributeSlot &right) {
			if (left.Type != right.Type) return false;
			if (left.Wide == nullptr || right.Wide == nullptr) {
				return left.Wide == nullptr && right.Wide == nullptr && left.Small == right.Small;
			}
			core::ByteWriter a;
			core::ByteWriter b;
			WriteValue(a, *left.Wide);
			WriteValue(b, *right.Wide);
			return std::ranges::equal(a.Bytes(), b.Bytes());
		}
	}

	void CarryAttributeRevisions(const AttributeTable &previous, AttributeTable &incoming) {
		struct Carried {
			uint32_t Entity;
			uint32_t Name;
			uint64_t Revision;
		};
		std::vector<Carried> carried;
		incoming.NextRevision = std::max(previous.NextRevision, incoming.NextRevision);

		// Every value `incoming` holds keeps its old revision when it is
		// unchanged and takes a new one otherwise. A slot holding only a
		// removal's revision, as a caller's merged local rows may carry, is
		// left as it is.
		for (const AttributeRow &row : incoming.Rows()) {
			for (const AttributeSlot &slot : row.Slots) {
				if (!slot.Live()) continue;
				const AttributeSlot *old = previous.FindSlot(row.Entity, slot.Name);
				const bool kept =
					old != nullptr && old->Revision != 0 && old->Live() && SameValue(*old, slot);
				carried.push_back({row.Entity, slot.Name, kept ? old->Revision : 0});
			}
		}
		// A value the previous table had and the incoming one lacks was
		// removed, and a removal is a change a listener must hear.
		for (const AttributeRow &row : previous.Rows()) {
			for (const AttributeSlot &slot : row.Slots) {
				if (!slot.Live()) continue;
				const AttributeSlot *now = incoming.FindSlot(row.Entity, slot.Name);
				if (now == nullptr || !now->Live()) carried.push_back({row.Entity, slot.Name, 0});
			}
		}
		for (const Carried &entry : carried) {
			const uint64_t revision = entry.Revision != 0 ? entry.Revision : incoming.TakeRevision();
			incoming.SetRevision(entry.Entity, entry.Name, revision);
		}
	}

	// An entry is a header, then each slot as its name's text and its value
	// with the type first (`Opaque` for a removal). The header is the slot
	// count shifted left once with the whole-row flag in the low bit; a count
	// too large for it is written as the largest one, followed by the count
	// in full.
	namespace {
		constexpr uint32_t HEADER_COUNT_LIMIT = 0x7FFF;
	}

	uint64_t WriteAttributeChanges(core::ByteWriter &writer, const AttributeRow &row, uint64_t after) {
		const bool whole = after == 0;
		uint64_t newest = after;
		uint32_t count = 0;
		for (const AttributeSlot &slot : row.Slots) {
			newest = std::max(newest, slot.Revision);
			if (whole ? slot.Live() : slot.Revision > after) count++;
		}
		if (!whole && count == 0) return 0;

		const uint16_t flag = whole ? 1 : 0;
		if (count < HEADER_COUNT_LIMIT) {
			writer.WriteUInt16(static_cast<uint16_t>((count << 1) | flag));
		} else {
			writer.WriteUInt16(static_cast<uint16_t>((HEADER_COUNT_LIMIT << 1) | flag));
			writer.WriteUInt32(count);
		}

		static thread_local AttributeValue scratch;
		for (const AttributeSlot &slot : row.Slots) {
			if (whole ? !slot.Live() : slot.Revision <= after) continue;
			writer.WriteName(core::Name::FromId(slot.Name));
			if (slot.Live()) {
				slot.Read(scratch);
				WriteValue(writer, scratch);
			} else {
				writer.WriteUInt8(static_cast<uint8_t>(PropertyType::Opaque));
			}
		}
		return newest;
	}

	bool ReadAttributeChanges(core::ByteReader &reader, AttributeTable *table, uint32_t entity) {
		const uint16_t header = reader.ReadUInt16();
		const bool whole = (header & 1) != 0;
		uint32_t count = header >> 1;
		if (count == HEADER_COUNT_LIMIT) count = reader.ReadUInt32();
		// Every slot takes at least a name length and a type byte, so a count
		// past the bytes left is a lie told before anything is allocated.
		if (reader.Failed() || count > reader.Remaining()) return false;

		static thread_local std::vector<uint32_t> named;
		named.clear();
		for (uint32_t at = 0; at < count; at++) {
			const core::Name name = reader.ReadName();
			const AttributeValue value = ReadValue(reader);
			if (reader.Failed()) return false;
			if (table == nullptr || !name.IsValid()) continue;
			named.push_back(name.Id());

			const AttributeSlot *held = table->FindSlot(entity, name.Id());
			const bool live = held != nullptr && held->Live();
			if (value.Type == PropertyType::Opaque) {
				if (live) table->SetValue(entity, name.Id(), value, table->TakeRevision());
				continue;
			}
			if (!AttributeTypeAllowed(value.Type)) continue;
			if (live) {
				AttributeSlot incoming;
				Hold(incoming, value);
				if (SameValue(*held, incoming)) continue;
			}
			table->SetValue(entity, name.Id(), value, table->TakeRevision());
		}

		if (whole && table != nullptr) {
			// A whole row replaces what the reader held: a value it does not
			// name is gone, and the removal is a change a listener must hear.
			if (const AttributeRow *row = table->Find(entity)) {
				static thread_local std::vector<uint32_t> stale;
				stale.clear();
				for (const AttributeSlot &slot : row->Slots) {
					if (slot.Live() && std::find(named.begin(), named.end(), slot.Name) == named.end())
						stale.push_back(slot.Name);
				}
				for (const uint32_t name : stale)
					table->SetValue(entity, name, AttributeValue{}, table->TakeRevision());
			}
		}
		return true;
	}

	void RegisterAttributeComponents() {
		Components::Register<AttributeTable>("ecs.AttributeTable", WriteTables, ReadTables);
	}

	void WriteAttributeValue(core::ByteWriter &writer, const AttributeValue &value) {
		WriteValue(writer, value);
	}

	AttributeValue ReadAttributeValue(core::ByteReader &reader) {
		return ReadValue(reader);
	}
}

#include "WorldPartition.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellRecord.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/SourceCache.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace engine::game {

	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using ecs::Store;
		using world::CellCoordinate;

		// magic, version, reserved, payload length, payload root.
		constexpr size_t RECORD_HEADER_BYTES = 4 + 2 + 2 + 8 + assets::ContentHash::BYTES;

		void WriteLongText(core::ByteWriter &writer, std::string_view text) {
			writer.WriteUInt32(static_cast<uint32_t>(text.size()));
			writer.WriteRaw(text.data(), text.size());
		}

		std::string ReadLongText(core::ByteReader &reader) {
			const uint32_t size = reader.ReadUInt32();
			const std::span<const std::byte> text = reader.ReadRawView(size);
			return {reinterpret_cast<const char *>(text.data()), text.size()};
		}

		void WriteDigest(core::ByteWriter &writer, const assets::ContentHash &hash) {
			writer.WriteRaw(hash.Digest.data(), hash.Digest.size());
		}

		assets::ContentHash ReadDigest(core::ByteReader &reader) {
			assets::ContentHash hash;
			(void)reader.ReadRaw(hash.Digest.data(), hash.Digest.size());
			return hash;
		}

		void WriteCoordinate(core::ByteWriter &writer, const CellCoordinate &cell) {
			writer.WriteInt32(cell.X);
			writer.WriteInt32(cell.Y);
			writer.WriteInt32(cell.Z);
		}

		CellCoordinate ReadCoordinate(core::ByteReader &reader) {
			CellCoordinate cell;
			cell.X = reader.ReadInt32();
			cell.Y = reader.ReadInt32();
			cell.Z = reader.ReadInt32();
			if (!world::IsValid(cell)) reader.Fail();
			return cell;
		}

		// A count no larger than its limit and than what the bytes left can hold.
		uint32_t ReadCount(core::ByteReader &reader, size_t limit, size_t smallest) {
			const uint32_t count = reader.ReadUInt32();
			if (count <= limit && count <= reader.Remaining() / smallest) return count;
			reader.Fail();
			return 0;
		}

		using Metres = std::array<double, 3>;

		world::WorldPoint PointOf(const Metres &metres) {
			return {metres[0], metres[1], metres[2]};
		}

		Metres OriginOf(const Store &store) {
			const world::WorldPoint at = world::WorldPointOf(store, {});
			return {at.X, at.Y, at.Z};
		}

		CellRecordStatus CheckName(std::string_view name, bool required) {
			if (name.size() > CellRecord::MAXIMUM_NAME_BYTES) return CellRecordStatus::OverLimit;
			return required && name.empty() ? CellRecordStatus::Malformed : CellRecordStatus::Ok;
		}

		bool IsMade(std::string_view origin) {
			return origin.starts_with('#');
		}

		template <class Row> bool Contains(const std::vector<Row> &sorted, const Row &row) {
			return std::binary_search(sorted.begin(), sorted.end(), row);
		}

		template <class Row> void Insert(std::vector<Row> &sorted, const Row &row) {
			const auto at = std::lower_bound(sorted.begin(), sorted.end(), row);
			if (at == sorted.end() || *at != row) sorted.insert(at, row);
		}

		TrackedSubtree *FindTracked(CellLedger &ledger, Entity root) {
			const auto at = std::lower_bound(
				ledger.Tracked.begin(),
				ledger.Tracked.end(),
				root,
				[](const TrackedSubtree &tracked, Entity id) { return tracked.Root.Id < id.Id; }
			);
			return root != NULL_ENTITY && at != ledger.Tracked.end() && at->Root == root ? &*at : nullptr;
		}

		// The entry of a root, given a serial when it has none.
		TrackedSubtree &Track(CellLedger &ledger, Entity root) {
			if (TrackedSubtree *known = FindTracked(ledger, root)) return *known;
			const auto at = std::lower_bound(
				ledger.Tracked.begin(),
				ledger.Tracked.end(),
				root,
				[](const TrackedSubtree &tracked, Entity id) { return tracked.Root.Id < id.Id; }
			);
			TrackedSubtree made;
			made.Root = root;
			made.Origin = '#' + std::to_string(++ledger.Serial);
			return *ledger.Tracked.insert(at, std::move(made));
		}

		bool IsCharacterOfPlayer(const Store &store, Entity root) {
			bool played = false;
			static const ecs::ClassId players = ecs::Classes::Find(core::Name("Players"));
			store.EachChild(scene::ServiceOf(store, players), [&](Entity player) {
				played = played || scene::CharacterOf(store, player) == root;
			});
			return played;
		}

		// Whether a player has it: in their backpack, or held by their character.
		bool IsHeld(const Store &store, Entity instance) {
			for (Entity at = store.ParentOf(instance); at != NULL_ENTITY; at = store.ParentOf(at))
				if (store.IsA(at, scene::PlayerClass()) || IsCharacterOfPlayer(store, at)) return true;
			return false;
		}

		// What a record calls an instance, or nothing for one no document holds.
		std::optional<CellRecordTarget> NameTarget(const Store &store, CellLedger &ledger, Entity target) {
			CellRecordTarget named;
			if (const Entity root = scene::StreamedRootOf(store, target);
				root != NULL_ENTITY && !IsCharacterOfPlayer(store, root)) {
				named.Origin = Track(ledger, root).Origin;
				if (target == root) return named;
				named.Path = AuthoredNameOf(store, target, root);
			} else {
				named.Path = AuthoredNameOf(store, target, NULL_ENTITY);
			}
			if (named.Path.empty()) return std::nullopt;
			return named;
		}

		// Writes one subtree as if the world's origin were `at`, which loses
		// nothing a row far from the world's own has in `world::FarPlace`.
		//
		// @param leaving As `WriteInstanceForestDocument`.
		// @return The document, or empty.
		std::string WriteSubtreeAt(
			Store &store,
			Entity root,
			const Metres &at,
			std::vector<InstanceDocumentExternalReference> *leaving
		) {
			std::vector<InstanceDocumentIdentity> written;
			std::string document = WriteInstanceForestDocument(store, {&root, 1}, &written, leaving);
			const Metres now = OriginOf(store);
			if (document.empty() || at == now) return document;

			// In a world of its own, so nothing in this one is seen to move.
			Store aside("cell record");
			world::WorldOrigin origin;
			for (size_t axis = 0; axis < 3; axis++)
				origin.Steps[axis] = static_cast<int64_t>(at[axis] / double{origin.Step});
			aside.SetResource(origin);
			PreparedInstanceForest forest;
			std::vector<Entity> roots;
			std::vector<InstanceDocumentIdentity> made;
			const Entity none;
			std::string error;
			if (!PrepareInstanceForest(document, forest, error) ||
				!RestoreInstanceForest(aside, forest, {&none, 1}, false, error, roots, &made))
				return {};
			std::unordered_map<uint32_t, Entity> live;
			for (const InstanceDocumentIdentity &identity : written)
				live.emplace(identity.LocalId, identity.Instance);
			for (const InstanceDocumentIdentity &identity : made)
				if (const auto from = live.find(identity.LocalId); from != live.end())
					if (const auto *far = store.Get<world::FarPlace>(from->second))
						aside.Set(identity.Instance, *far);
			scene::MoveToWorldOrigin(aside, roots, PointOf(now));
			return WriteInstanceForestDocument(aside, roots);
		}

		// What a cell's record is relative to: the world's origin, or for a cell
		// far from it the whole step nearest the cell.
		Metres RecordOriginOf(const Store &store, const CellCoordinate &cell) {
			const Metres now = OriginOf(store);
			const core::Vector3 size = scene::StreamingGridOf(store).Size;
			const Metres corner{double{size.X} * cell.X, double{size.Y} * cell.Y, double{size.Z} * cell.Z};
			Metres nearest;
			bool far = false;
			for (size_t axis = 0; axis < 3; axis++) {
				constexpr double STEP = world::DEFAULT_ORIGIN_STEP;
				nearest[axis] = std::round(corner[axis] / STEP) * STEP;
				far = far || std::abs(corner[axis] - now[axis]) > world::EXACT_REACH;
			}
			// A world that has not moved is written as it is.
			return far && now != Metres{} ? nearest : now;
		}

		// Writes one subtree down.
		//
		// @param at What its positions are relative to.
		// @return False for one no document holds.
		bool DescribeSubtree(
			Store &store, CellLedger &ledger, Entity root, const Metres &at, CellRecordEntry &out
		) {
			std::vector<InstanceDocumentExternalReference> leaving;
			out.Document = WriteSubtreeAt(store, root, at, &leaving);
			if (out.Document.empty()) return false;
			out.Parent = AuthoredNameOf(store, store.ParentOf(root), NULL_ENTITY);
			for (const InstanceDocumentExternalReference &reference : leaving) {
				std::optional<CellRecordTarget> target = NameTarget(store, ledger, reference.Target);
				if (!target) continue;
				out.References.push_back(
					{reference.Item,
					 std::string(reference.Property.Text()),
					 reference.Component.IsValid() ? std::string(reference.Component.Text()) : std::string(),
					 std::move(*target)}
				);
			}
			std::sort(out.References.begin(), out.References.end());
			out.References.erase(
				std::unique(out.References.begin(), out.References.end()), out.References.end()
			);
			return true;
		}

		assets::ContentHash HashOf(const CellRecordEntry &entry) {
			core::ByteWriter writer;
			WriteLongText(writer, entry.Parent);
			WriteLongText(writer, entry.Document);
			for (const CellRecordReference &reference : entry.References) {
				writer.WriteUInt32(reference.Item);
				WriteLongText(writer, reference.Property);
				WriteLongText(writer, reference.Component);
				WriteLongText(writer, reference.Target.Origin);
				WriteLongText(writer, reference.Target.Path);
			}
			return assets::Hasher::Of(writer.Bytes());
		}

		// A reference to make once everything is back.
		struct OwedReference {
			Entity Holder;
			core::Name Property;
			core::Name Component;
			CellRecordTarget Target;
		};

		// What the newest record says of one origin.
		struct Mention {
			uint64_t Revision = 0;
			size_t Record = 0;
			// The entry, or nothing when it says the subtree is gone.
			std::optional<size_t> Entry;
			// Records that name it.
			size_t Count = 0;
		};

		// One record that was read, with its documents checked.
		struct ReadRecord {
			CellRecord Record;
			std::vector<PreparedInstanceForest> Forests;
		};

		// Reads a record and checks every document in it.
		bool ReadRecordFor(
			const CellRecordBytes &saved, const CellCoordinate &cell, ReadRecord &out, std::string &why
		) {
			const CellRecordStatus status = CellRecord::Read(saved.Bytes, out.Record);
			if (status != CellRecordStatus::Ok) {
				why = Describe(status);
				return false;
			}
			if (out.Record.Coordinate != cell) {
				why = "it is the record of another cell";
				return false;
			}
			if (out.Record.DocumentVersion > FORMAT_VERSION) {
				why = "its instances were written by a newer version";
				return false;
			}
			for (const CellRecordEntry &entry : out.Record.Entries) {
				PreparedInstanceForest forest;
				if (!PrepareInstanceForest(entry.Document, forest, why)) {
					why = "'" + entry.Origin + "': " + why;
					return false;
				}
				if (forest.Roots.size() != 1) {
					why = "'" + entry.Origin + "' is not one subtree";
					return false;
				}
				out.Forests.push_back(std::move(forest));
			}
			return true;
		}

		// Answers whether a cell may leave the world, from one look at the index.
		struct Storable {
			scene::StreamingSettings Settings;
			scene::StreamingIndex Index;

			explicit Storable(const Store &store) : Settings(scene::StreamingSettingsOf(store)) {
				scene::BuildStreamingIndex(store, Index);
			}
			const scene::StreamingCellDeclaration *
			DeclarationOf(const Store &store, const CellCoordinate &cell) const {
				const auto at = Index.ByCoordinate.Find(cell);
				return at ? store.Get<scene::StreamingCellDeclaration>(Index.Rows[*at]) : nullptr;
			}
			bool operator()(const Store &store, const CellCoordinate &cell) const {
				return scene::MayStore(scene::SimulationOf(Settings, DeclarationOf(store, cell)));
			}
		};

		// Names every authored subtree and keeps the hash of those whose cell may
		// leave.
		void TrackAuthored(Store &store, CellLedger &ledger) {
			const AuthoredNames names(store);
			const world::CellGrid grid = scene::StreamingGridOf(store);
			std::vector<scene::StreamedSubtree> subtrees;
			scene::CollectStreamedSubtrees(store, subtrees);
			for (const scene::StreamedSubtree &subtree : subtrees) {
				const std::string_view name = names.Of(subtree.Root);
				if (subtree.Withheld || name.empty()) continue;
				TrackedSubtree tracked;
				tracked.Root = subtree.Root;
				tracked.Origin = name;
				if (const auto *member = store.Get<scene::CellMember>(subtree.Root))
					tracked.Recorded = member->Home;
				else
					tracked.Recorded = grid.CoordinateOf(subtree.Pivot);
				ledger.Tracked.push_back(std::move(tracked));
			}
			std::sort(
				ledger.Tracked.begin(),
				ledger.Tracked.end(),
				[](const TrackedSubtree &left, const TrackedSubtree &right) {
					return left.Root.Id < right.Root.Id;
				}
			);
			const Storable storable(store);
			for (size_t at = 0; at < ledger.Tracked.size(); at++) {
				const TrackedSubtree tracked = ledger.Tracked[at];
				if (!tracked.Recorded || !storable(store, *tracked.Recorded)) continue;
				CellRecordEntry entry;
				if (DescribeSubtree(store, ledger, tracked.Root, {}, entry))
					FindTracked(ledger, tracked.Root)->Authored = HashOf(entry);
			}
		}

		void WriteLedgers(core::ByteWriter &writer, const void *values, size_t count) {
			const auto *ledgers = static_cast<const CellLedger *>(values);
			for (size_t index = 0; index < count; index++) {
				const CellLedger &ledger = ledgers[index];
				writer.WriteString(ledger.World);
				writer.WriteUInt64(ledger.Revision);
				writer.WriteUInt64(ledger.Serial);
				writer.WriteUInt32(static_cast<uint32_t>(ledger.Tracked.size()));
				for (const TrackedSubtree &tracked : ledger.Tracked) {
					writer.WriteUInt64(tracked.Root.Id);
					writer.WriteString(tracked.Origin);
					writer.WriteBool(tracked.Recorded.has_value());
					WriteCoordinate(writer, tracked.Recorded.value_or(CellCoordinate{}));
					WriteDigest(writer, tracked.Authored);
					writer.WriteBool(tracked.Moved);
				}
				for (const auto *cells : {&ledger.Written, &ledger.Unreadable}) {
					writer.WriteUInt32(static_cast<uint32_t>(cells->size()));
					for (const CellCoordinate &cell : *cells)
						WriteCoordinate(writer, cell);
				}
				writer.WriteUInt32(static_cast<uint32_t>(ledger.Waiting.size()));
				for (const CellRecordBytes &waiting : ledger.Waiting) {
					writer.WriteString(waiting.Key);
					writer.WriteUInt32(static_cast<uint32_t>(waiting.Bytes.size()));
					writer.WriteRaw(waiting.Bytes.data(), waiting.Bytes.size());
				}
			}
		}

		void ReadLedgers(core::ByteReader &reader, void *values, size_t count) {
			constexpr size_t TRACKED_BYTES = 8 + 4 + 1 + 12 + assets::ContentHash::BYTES + 1;
			auto *ledgers = static_cast<CellLedger *>(values);
			for (size_t index = 0; index < count; index++) {
				CellLedger ledger;
				ledger.World = reader.ReadString();
				ledger.Revision = reader.ReadUInt64();
				ledger.Serial = reader.ReadUInt64();
				const uint32_t tracked = ReadCount(reader, SIZE_MAX, TRACKED_BYTES);
				for (uint32_t at = 0; at < tracked && !reader.Failed(); at++) {
					TrackedSubtree row;
					row.Root = Entity(reader.ReadUInt64());
					row.Origin = reader.ReadString();
					const bool recorded = reader.ReadBool();
					const CellCoordinate cell = ReadCoordinate(reader);
					if (recorded) row.Recorded = cell;
					row.Authored = ReadDigest(reader);
					row.Moved = reader.ReadBool();
					if (!ledger.Tracked.empty() && ledger.Tracked.back().Root.Id > row.Root.Id) reader.Fail();
					ledger.Tracked.push_back(std::move(row));
				}
				for (auto *cells : {&ledger.Written, &ledger.Unreadable}) {
					const uint32_t held = ReadCount(reader, world::cell_limits::CELLS_PER_WORLD, 12);
					for (uint32_t at = 0; at < held && !reader.Failed(); at++)
						cells->push_back(ReadCoordinate(reader));
					if (!std::is_sorted(cells->begin(), cells->end())) reader.Fail();
				}
				const uint32_t waiting = ReadCount(reader, world::cell_limits::CELLS_PER_WORLD, 8);
				for (uint32_t at = 0; at < waiting && !reader.Failed(); at++) {
					CellRecordBytes row;
					row.Key = reader.ReadString();
					const std::span<const std::byte> bytes = reader.ReadRawView(reader.ReadUInt32());
					row.Bytes.assign(bytes.begin(), bytes.end());
					ledger.Waiting.push_back(std::move(row));
				}
				ledgers[index] = reader.Failed() ? CellLedger{} : std::move(ledger);
			}
		}
	}

	const char *Describe(CellRecordStatus status) {
		switch (status) {
		case CellRecordStatus::Ok:
			return "ok";
		case CellRecordStatus::Malformed:
			return "malformed";
		case CellRecordStatus::UnsupportedVersion:
			return "written by a version this build does not read";
		case CellRecordStatus::RootMismatch:
			return "its contents do not match its header";
		case CellRecordStatus::OverLimit:
			return "over a limit";
		}
		return "?";
	}

	CellRecordStatus CellRecord::Validate() const {
		if (!world::IsValid(Coordinate) || Revision == 0 || DocumentVersion == 0)
			return CellRecordStatus::Malformed;
		if (Entries.size() > MAXIMUM_ENTRIES || Removed.size() > MAXIMUM_ENTRIES)
			return CellRecordStatus::OverLimit;
		for (const double axis : Origin) {
			if (!std::isfinite(axis)) return CellRecordStatus::Malformed;
			if (std::abs(axis) > MAXIMUM_ORIGIN) return CellRecordStatus::OverLimit;
		}
		const auto worst = [](CellRecordStatus a, CellRecordStatus b) {
			return a != CellRecordStatus::Ok ? a : b;
		};
		CellRecordStatus status = CellRecordStatus::Ok;
		size_t bytes = 0;
		for (size_t at = 0; at < Removed.size(); at++) {
			status = worst(status, CheckName(Removed[at], true));
			if (at > 0 && !(Removed[at - 1] < Removed[at])) return CellRecordStatus::Malformed;
		}
		for (size_t at = 0; at < Entries.size(); at++) {
			const CellRecordEntry &entry = Entries[at];
			status = worst(status, CheckName(entry.Origin, true));
			status = worst(status, CheckName(entry.Parent, false));
			if (entry.Document.empty() || (at > 0 && !(Entries[at - 1].Origin < entry.Origin)) ||
				std::binary_search(Removed.begin(), Removed.end(), entry.Origin))
				return CellRecordStatus::Malformed;
			bytes += entry.Document.size();
			if (bytes > MAXIMUM_BYTES || entry.References.size() > MAXIMUM_REFERENCES)
				return CellRecordStatus::OverLimit;
			for (size_t row = 0; row < entry.References.size(); row++) {
				const CellRecordReference &reference = entry.References[row];
				status = worst(status, CheckName(reference.Property, true));
				status = worst(status, CheckName(reference.Component, false));
				status = worst(status, CheckName(reference.Target.Origin, false));
				status = worst(status, CheckName(reference.Target.Path, reference.Target.Origin.empty()));
				if (reference.Item == 0 || (row > 0 && !(entry.References[row - 1] < reference)))
					return CellRecordStatus::Malformed;
			}
		}
		return status;
	}

	bool CellRecord::Write(core::ByteWriter &writer, const CellRecord &record) {
		if (record.Validate() != CellRecordStatus::Ok) return false;
		core::ByteWriter payload;
		WriteCoordinate(payload, record.Coordinate);
		payload.WriteUInt64(record.Revision);
		payload.WriteUInt64(record.SavedTick);
		payload.WriteUInt32(record.DocumentVersion);
		const bool atZero = record.Origin == Metres{};
		if (!atZero)
			for (const double axis : record.Origin)
				payload.WriteDouble(axis);
		WriteDigest(payload, record.Base);
		payload.WriteUInt32(static_cast<uint32_t>(record.Removed.size()));
		for (const std::string &origin : record.Removed)
			payload.WriteString(origin);
		payload.WriteUInt32(static_cast<uint32_t>(record.Entries.size()));
		for (const CellRecordEntry &entry : record.Entries) {
			payload.WriteString(entry.Origin);
			payload.WriteString(entry.Parent);
			WriteLongText(payload, entry.Document);
			payload.WriteUInt32(static_cast<uint32_t>(entry.References.size()));
			for (const CellRecordReference &reference : entry.References) {
				payload.WriteUInt32(reference.Item);
				payload.WriteString(reference.Property);
				payload.WriteString(reference.Component);
				payload.WriteString(reference.Target.Origin);
				payload.WriteString(reference.Target.Path);
			}
		}
		if (payload.Bytes().size() > MAXIMUM_BYTES) return false;
		writer.WriteUInt32(MAGIC);
		writer.WriteUInt16(atZero ? VERSION_AT_ZERO : VERSION);
		writer.WriteUInt16(0);
		writer.WriteUInt64(payload.Bytes().size());
		WriteDigest(writer, assets::Hasher::Of(payload.Bytes()));
		writer.WriteRaw(payload.Bytes().data(), payload.Bytes().size());
		return true;
	}

	CellRecordStatus CellRecord::Read(std::span<const std::byte> bytes, CellRecord &out) {
		if (bytes.size() < RECORD_HEADER_BYTES) return CellRecordStatus::Malformed;
		core::ByteReader header(bytes.first(RECORD_HEADER_BYTES));
		if (header.ReadUInt32() != MAGIC) return CellRecordStatus::Malformed;
		const uint16_t version = header.ReadUInt16();
		if (version != VERSION && version != VERSION_AT_ZERO) return CellRecordStatus::UnsupportedVersion;
		if (header.ReadUInt16() != 0) return CellRecordStatus::Malformed;
		const uint64_t length = header.ReadUInt64();
		const assets::ContentHash root = ReadDigest(header);
		if (length > MAXIMUM_BYTES) return CellRecordStatus::OverLimit;
		const std::span<const std::byte> payload = bytes.subspan(RECORD_HEADER_BYTES);
		if (payload.size() != length) return CellRecordStatus::Malformed;
		if (assets::Hasher::Of(payload) != root) return CellRecordStatus::RootMismatch;

		core::ByteReader reader(payload);
		CellRecord record;
		record.Coordinate = ReadCoordinate(reader);
		record.Revision = reader.ReadUInt64();
		record.SavedTick = reader.ReadUInt64();
		record.DocumentVersion = reader.ReadUInt32();
		if (version != VERSION_AT_ZERO) {
			for (double &axis : record.Origin)
				axis = reader.ReadDouble();
			if (record.Origin == Metres{}) return CellRecordStatus::Malformed;
		}
		record.Base = ReadDigest(reader);
		const uint32_t removed = ReadCount(reader, MAXIMUM_ENTRIES, 4);
		for (uint32_t at = 0; at < removed && !reader.Failed(); at++)
			record.Removed.emplace_back(reader.ReadString());
		const uint32_t entries = ReadCount(reader, MAXIMUM_ENTRIES, 16);
		for (uint32_t at = 0; at < entries && !reader.Failed(); at++) {
			CellRecordEntry entry;
			entry.Origin = reader.ReadString();
			entry.Parent = reader.ReadString();
			entry.Document = ReadLongText(reader);
			const uint32_t references = ReadCount(reader, MAXIMUM_REFERENCES, 20);
			for (uint32_t row = 0; row < references && !reader.Failed(); row++) {
				CellRecordReference reference;
				reference.Item = reader.ReadUInt32();
				reference.Property = reader.ReadString();
				reference.Component = reader.ReadString();
				reference.Target.Origin = reader.ReadString();
				reference.Target.Path = reader.ReadString();
				entry.References.push_back(std::move(reference));
			}
			record.Entries.push_back(std::move(entry));
		}
		if (reader.Failed() || !reader.AtEnd()) return CellRecordStatus::Malformed;
		if (const CellRecordStatus status = record.Validate(); status != CellRecordStatus::Ok) return status;
		out = std::move(record);
		return CellRecordStatus::Ok;
	}

	bool OpenCellRecords(
		Store &store,
		std::string_view world,
		std::span<const CellRecordBytes> saved,
		CellRecordReport &report,
		std::string &error
	) {
		ENGINE_PROFILE_CAT("game.OpenCellRecords", core::ProfileCategory::ECS);
		RegisterGameClasses();
		report = {};
		error.clear();
		if (scene::WorldStreamingServiceOf(store) == NULL_ENTITY ||
			!scene::StreamingSettingsOf(store).Enabled)
			return true;
		if (world::CellNameOf(world, {}).empty()) {
			error = "the world's name is empty or too long to keep its cells by";
			return false;
		}
		CellLedger ledger;
		ledger.World = world;
		TrackAuthored(store, ledger);

		const Storable storable(store);
		std::vector<ReadRecord> records;
		for (const CellRecordBytes &bytes : saved) {
			const std::optional<world::ParsedCellName> key = world::ParseCellName(bytes.Key);
			if (!key || key->World != world) continue;
			ReadRecord read;
			std::string why;
			if (!ReadRecordFor(bytes, key->Coordinate, read, why)) {
				ENGINE_ERROR(
					"streaming: the saved state of '{}' was left as it is and the cell stays loaded: {}",
					bytes.Key,
					why
				);
				Insert(ledger.Unreadable, key->Coordinate);
				report.Unreadable++;
				continue;
			}
			Insert(ledger.Written, key->Coordinate);
			ledger.Revision = std::max(ledger.Revision, read.Record.Revision);
			report.Records++;
			// A cell the game no longer persists is as the world file has it.
			if (storable(store, key->Coordinate)) records.push_back(std::move(read));
		}

		std::map<std::string_view, Mention> mentions;
		const auto mention = [&](std::string_view origin, size_t record, std::optional<size_t> entry) {
			Mention &held = mentions[origin];
			held.Count++;
			if (IsMade(origin)) {
				uint64_t serial = 0;
				(void)std::from_chars(origin.data() + 1, origin.data() + origin.size(), serial);
				ledger.Serial = std::max(ledger.Serial, serial);
			}
			const uint64_t revision = records[record].Record.Revision;
			if (held.Count > 1 && held.Revision >= revision) return;
			held.Revision = revision;
			held.Record = record;
			held.Entry = entry;
		};
		for (size_t record = 0; record < records.size(); record++) {
			for (const std::string &origin : records[record].Record.Removed)
				mention(origin, record, std::nullopt);
			for (size_t entry = 0; entry < records[record].Record.Entries.size(); entry++)
				mention(records[record].Record.Entries[entry].Origin, record, entry);
		}

		std::map<std::string, size_t, std::less<>> authored;
		for (size_t at = 0; at < ledger.Tracked.size(); at++)
			authored.emplace(ledger.Tracked[at].Origin, at);
		std::unordered_set<uint64_t> replaced;
		for (auto at = mentions.begin(); at != mentions.end();) {
			if (IsMade(at->first)) {
				++at;
				continue;
			}
			const auto found = authored.find(at->first);
			if (found == authored.end()) {
				report.Orphaned++;
				at = mentions.erase(at);
				continue;
			}
			replaced.insert(ledger.Tracked[found->second].Root.Id);
			++at;
		}

		// What the rest of the world says about the ones that are replaced.
		std::vector<OwedReference> owed;
		if (!replaced.empty()) {
			for (const InstanceDocumentExternalReference &reference : ReferencesLeaving(store, replaced)) {
				const Entity root = scene::StreamedRootOf(store, reference.Target);
				if (root == NULL_ENTITY || !replaced.contains(root.Id)) continue;
				if (std::optional<CellRecordTarget> target = NameTarget(store, ledger, reference.Target))
					owed.push_back(
						{reference.Holder, reference.Property, reference.Component, std::move(*target)}
					);
			}
		}
		const script::SourceCache *held = store.Resource<script::SourceCache>();
		const script::SourceCache sources = held != nullptr ? *held : script::SourceCache{};
		for (TrackedSubtree &tracked : ledger.Tracked)
			if (replaced.contains(tracked.Root.Id)) store.DestroyInstance(tracked.Root);

		const Entity workspace = scene::WorkspaceOf(store);
		for (const auto &[origin, said] : mentions) {
			const ReadRecord &read = records[said.Record];
			TrackedSubtree tracked;
			const auto known = authored.find(origin);
			if (known != authored.end()) tracked = ledger.Tracked[known->second];
			tracked.Origin = origin;
			tracked.Recorded = read.Record.Coordinate;
			tracked.Moved = said.Count > 1;
			if (said.Entry) {
				const CellRecordEntry &entry = read.Record.Entries[*said.Entry];
				Entity parent = FindAuthored(store, entry.Parent);
				// A folder a script made is not there yet. The subtree still is.
				if (parent == NULL_ENTITY) parent = workspace;
				std::vector<Entity> roots;
				std::vector<InstanceDocumentIdentity> made;
				if (!RestoreInstanceForest(
						store, read.Forests[*said.Entry], {&parent, 1}, false, error, roots, &made
					)) {
					error = "'" + entry.Origin + "' could not be put back: " + error;
					return false;
				}
				scene::MoveToWorldOrigin(store, roots, PointOf(read.Record.Origin));
				tracked.Root = roots.front();
				std::map<uint32_t, Entity> items;
				for (const InstanceDocumentIdentity &identity : made)
					items.emplace(identity.LocalId, identity.Instance);
				for (const CellRecordReference &reference : entry.References)
					if (const auto holder = items.find(reference.Item); holder != items.end())
						owed.push_back(
							{holder->second,
							 core::Name(reference.Property),
							 reference.Component.empty() ? core::Name{} : core::Name(reference.Component),
							 reference.Target}
						);
				report.Restored++;
			} else {
				report.Removed += known != authored.end() ? 1 : 0;
				// Nobody else names something the game made, so nobody has to be
				// told it is gone.
				if (known == authored.end() && !tracked.Moved) continue;
			}
			if (known != authored.end())
				ledger.Tracked[known->second] = std::move(tracked);
			else
				ledger.Tracked.push_back(std::move(tracked));
		}
		// The world's own programs are newer than the ones a record carries.
		if (!mentions.empty()) {
			const script::SourceCache *merged = store.Resource<script::SourceCache>();
			script::SourceCache kept = merged != nullptr ? *merged : script::SourceCache{};
			for (const script::SourceRow &source : sources.Entries())
				kept.Set(source.Path, source.Text);
			if (!kept.Entries().empty()) store.SetResource(std::move(kept));
		}

		std::map<std::string_view, Entity> origins;
		for (const TrackedSubtree &tracked : ledger.Tracked)
			origins.emplace(tracked.Origin, tracked.Root);
		for (const OwedReference &reference : owed) {
			Entity target;
			if (reference.Target.Origin.empty()) {
				target = FindAuthored(store, reference.Target.Path);
			} else if (const auto root = origins.find(reference.Target.Origin); root != origins.end()) {
				target = reference.Target.Path.empty() || !store.Alive(root->second)
							 ? root->second
							 : FindAuthored(store, reference.Target.Path, root->second);
			}
			if (target == NULL_ENTITY || !store.Alive(target) || !store.Alive(reference.Holder)) continue;
			std::string why;
			if (!WriteForestReference(
					store, reference.Holder, reference.Property, reference.Component, target, why
				))
				ENGINE_WARN(
					"streaming: a reference to '{}' was not restored, {}", reference.Target.Origin, why
				);
		}
		std::sort(
			ledger.Tracked.begin(),
			ledger.Tracked.end(),
			[](const TrackedSubtree &left, const TrackedSubtree &right) {
				return left.Root.Id != right.Root.Id ? left.Root.Id < right.Root.Id
													 : left.Origin < right.Origin;
			}
		);
		(void)scene::AssignCells(store);
		store.SetResource(std::move(ledger));
		return true;
	}

	bool RecordCell(Store &store, const CellCoordinate &cell, std::span<const Entity> roots) {
		auto *resource = store.ResourceMutable<CellLedger>();
		if (resource == nullptr) return true;
		if (Contains(resource->Unreadable, cell)) return false;
		ENGINE_PROFILE_CAT("game.RecordCell", core::ProfileCategory::ECS);
		CellLedger ledger = std::move(*resource);

		// A record that cannot be written leaves the ledger as it was, so that the
		// last one still speaks for everything in it.
		std::vector<TrackedSubtree> before;
		for (const Entity root : roots) {
			TrackedSubtree &tracked = Track(ledger, root);
			if (tracked.Recorded == cell) continue;
			before.push_back(tracked);
			tracked.Moved =
				tracked.Moved || (tracked.Recorded && Contains(ledger.Written, *tracked.Recorded));
			tracked.Recorded = cell;
		}

		CellRecord record;
		record.Coordinate = cell;
		record.Revision = ledger.Revision + 1;
		record.SavedTick = store.Time().Tick;
		record.DocumentVersion = FORMAT_VERSION;
		record.Origin = RecordOriginOf(store, cell);
		if (const auto *declared = Storable(store).DeclarationOf(store, cell))
			record.Base.Digest = declared->Root;

		std::vector<TrackedSubtree> speaksFor;
		for (const TrackedSubtree &tracked : ledger.Tracked)
			if (tracked.Recorded == cell) speaksFor.push_back(tracked);
		std::vector<Entity> forgotten;
		for (const TrackedSubtree &tracked : speaksFor) {
			const bool alive = tracked.Root != NULL_ENTITY && store.Alive(tracked.Root);
			if (alive && !store.ClassOf(tracked.Root).IsValid()) continue;
			if (alive && scene::StreamedRootOf(store, tracked.Root) == tracked.Root) {
				CellRecordEntry entry;
				if (IsCharacterOfPlayer(store, tracked.Root)) continue;
				// What it was authored as was hashed at the world's zero.
				const bool compared = !tracked.Moved && !tracked.Authored.IsZero();
				if (compared && (!DescribeSubtree(store, ledger, tracked.Root, {}, entry) ||
								 HashOf(entry) == tracked.Authored))
					continue;
				if (!compared || record.Origin != Metres{}) {
					entry = {};
					if (!DescribeSubtree(store, ledger, tracked.Root, record.Origin, entry)) continue;
				}
				entry.Origin = tracked.Origin;
				record.Entries.push_back(std::move(entry));
				continue;
			}
			if (alive && IsHeld(store, tracked.Root)) continue;
			if (!IsMade(tracked.Origin) || tracked.Moved)
				record.Removed.push_back(tracked.Origin);
			else if (!alive)
				forgotten.push_back(tracked.Root);
		}
		std::sort(record.Removed.begin(), record.Removed.end());
		std::sort(
			record.Entries.begin(),
			record.Entries.end(),
			[](const CellRecordEntry &left, const CellRecordEntry &right) {
				return left.Origin < right.Origin;
			}
		);

		bool kept = true;
		if (!record.Entries.empty() || !record.Removed.empty() || Contains(ledger.Written, cell)) {
			core::ByteWriter writer;
			if (CellRecord::Write(writer, record)) {
				CellRecordBytes waiting;
				waiting.Key = world::CellNameOf(ledger.World, cell);
				waiting.Bytes.assign(writer.Bytes().begin(), writer.Bytes().end());
				const auto at = std::lower_bound(
					ledger.Waiting.begin(),
					ledger.Waiting.end(),
					waiting.Key,
					[](const CellRecordBytes &held, const std::string &key) { return held.Key < key; }
				);
				if (at != ledger.Waiting.end() && at->Key == waiting.Key)
					*at = std::move(waiting);
				else
					ledger.Waiting.insert(at, std::move(waiting));
				ledger.Revision = record.Revision;
				Insert(ledger.Written, cell);
				std::erase_if(ledger.Tracked, [&](const TrackedSubtree &tracked) {
					return std::find(forgotten.begin(), forgotten.end(), tracked.Root) != forgotten.end();
				});
			} else {
				ENGINE_ERROR(
					"streaming: '{}' could not be written down and stays loaded: {}",
					world::CellNameOf(ledger.World, cell),
					Describe(record.Validate())
				);
				for (TrackedSubtree &was : before)
					*FindTracked(ledger, was.Root) = std::move(was);
				kept = false;
			}
		}
		*store.ResourceMutable<CellLedger>() = std::move(ledger);
		return kept;
	}

	std::vector<CellRecordBytes> TakeCellRecords(Store &store) {
		const auto *ledger = store.Resource<CellLedger>();
		if (ledger == nullptr || ledger->Waiting.empty()) return {};
		return std::exchange(store.ResourceMutable<CellLedger>()->Waiting, {});
	}

	void RegisterCellLedger() {
		ecs::Components::Register<CellLedger>("game.CellLedger", WriteLedgers, ReadLedgers);
	}
}

#include <engine/core/Bytes.hpp>
#include <engine/world/CellTable.hpp>

#include <algorithm>
#include <charconv>
#include <limits>
#include <string>
#include <utility>

namespace engine::world {

	namespace {
		constexpr char SHARD_MARK = '~';

		bool IsValid(const CellSplit &split) {
			if (split.Axis > 2 || split.Cuts.size() >= cell_table_limits::SHARDS) return false;
			for (size_t at = 0; at < split.Cuts.size(); at++) {
				if (split.Cuts[at] < -cell_limits::COORDINATE || split.Cuts[at] > cell_limits::COORDINATE)
					return false;
				if (at != 0 && split.Cuts[at] <= split.Cuts[at - 1]) return false;
			}
			return true;
		}

		// The number after the last mark of a name, when it is one `NameOf` writes.
		std::optional<uint32_t> ShardNumberOf(std::string_view world) {
			const size_t mark = world.rfind(SHARD_MARK);
			if (mark == std::string_view::npos || mark == 0) return std::nullopt;
			const std::string_view digits = world.substr(mark + 1);
			uint32_t shard = 0;
			const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), shard);
			if (error != std::errc{} || end != digits.data() + digits.size() || digits.front() == '0' ||
				shard >= cell_table_limits::SHARDS) {
				return std::nullopt;
			}
			return shard;
		}
	}

	std::string_view ShardedWorldOf(std::string_view world) {
		return ShardNumberOf(world) ? world.substr(0, world.rfind(SHARD_MARK)) : world;
	}

	std::optional<CellSplit> ParseCellSplit(std::string_view text) {
		if (text.size() < 3 || text[1] != ':' || text[0] < 'x' || text[0] > 'z') return std::nullopt;
		CellSplit split;
		split.Axis = static_cast<uint8_t>(text[0] - 'x');
		text.remove_prefix(2);
		for (;;) {
			const size_t comma = text.find(',');
			const std::string_view one = text.substr(0, comma);
			int32_t cut = 0;
			const auto [end, error] = std::from_chars(one.data(), one.data() + one.size(), cut);
			if (one.empty() || error != std::errc{} || end != one.data() + one.size()) return std::nullopt;
			split.Cuts.push_back(cut);
			if (comma == std::string_view::npos) break;
			text.remove_prefix(comma + 1);
		}
		return IsValid(split) ? std::optional(std::move(split)) : std::nullopt;
	}

	std::optional<CellTable> CellTable::Create(core::Name world, const CellSplit &split) {
		// A name that reads as a shard would make `Town~1` mean two worlds.
		if (!world.IsValid() || world.Text().empty() || ShardNumberOf(world.Text()) || !IsValid(split))
			return std::nullopt;
		CellTable table;
		table.World_ = world;
		table.Split_ = split;
		table.Revision_ = 1;
		return table;
	}

	core::Name CellTable::NameOf(uint32_t shard) const {
		if (shard >= ShardCount()) return {};
		if (shard == 0) return World_;
		return core::Name(std::string(World_.Text()) + SHARD_MARK + std::to_string(shard));
	}

	std::optional<uint32_t> CellTable::ShardOf(core::Name world) const {
		return world.IsValid() ? ShardNamed(world.Text()) : std::nullopt;
	}

	std::optional<uint32_t> CellTable::ShardNamed(std::string_view world) const {
		if (world.empty() || Revision_ == 0) return std::nullopt;
		if (world == World_.Text()) return 0;
		const auto shard = ShardNumberOf(world);
		if (!shard || *shard >= ShardCount() || ShardedWorldOf(world) != World_.Text()) return std::nullopt;
		return shard;
	}

	const CellTable::GroupHome *CellTable::HomeOf(const CellUnit &group) const {
		const auto at = std::ranges::lower_bound(Groups_, group, {}, &GroupHome::Unit);
		return at != Groups_.end() && at->Unit == group ? &*at : nullptr;
	}

	const CellTable::Entry *CellTable::MovedEntryOf(const CellUnit &unit) const {
		const auto at = std::ranges::lower_bound(Moved_, unit, {}, &Entry::Unit);
		return at != Moved_.end() && at->Unit == unit ? &*at : nullptr;
	}

	uint32_t CellTable::SplitOwnerOf(const CellUnit &unit) const {
		if (IsGroup(unit)) {
			// Off the grid, so its coordinate says nothing about the cuts.
			const GroupHome *home = HomeOf(unit);
			return home == nullptr ? 0 : home->Shard;
		}
		const int32_t along = Split_.Axis == 0 ? unit.X : Split_.Axis == 1 ? unit.Y : unit.Z;
		return static_cast<uint32_t>(
			std::upper_bound(Split_.Cuts.begin(), Split_.Cuts.end(), along) - Split_.Cuts.begin()
		);
	}

	bool CellTable::PlaceGroups(const CellSpace &space) {
		if (Revision_ != 1 || !Groups_.empty()) return false;
		std::vector<GroupHome> homes;
		for (const CellGroup &group : space.Groups()) {
			if (homes.size() == cell_limits::REGIONS) break;
			const CellUnit unit = GroupCell(group.Number);
			homes.push_back({unit, OwnerOf(unit, space).Shard});
		}
		std::ranges::sort(homes, {}, &GroupHome::Unit);
		Groups_ = std::move(homes);
		return true;
	}

	CellOwner CellTable::OwnerOf(const CellUnit &unit) const {
		const Entry *moved = MovedEntryOf(unit);
		return moved != nullptr ? moved->Owner : CellOwner{SplitOwnerOf(unit), 0};
	}

	CellOwner CellTable::OwnerOf(const CellUnit &unit, const CellSpace &space) const {
		if (IsGroup(unit) && HomeOf(unit) == nullptr && MovedEntryOf(unit) == nullptr)
			if (const CellGroup *group = space.GroupOf(unit))
				// Of the grid and not of the space, whose answer may be a group.
				if (const auto centre = space.Grid().CoordinateOf(group->Volume.Frame.Position))
					return OwnerOf(*centre);
		return OwnerOf(unit);
	}

	float CellTable::DistanceTo(const core::Vector3 &position, const CellSpace &space, uint32_t shard) const {
		if (shard >= ShardCount()) return std::numeric_limits<float>::max();
		const auto along = [this](const core::Vector3 &at) {
			return Split_.Axis == 0 ? at.X : Split_.Axis == 1 ? at.Y : at.Z;
		};
		const auto plane = [&](size_t cut) {
			CellCoordinate first;
			(Split_.Axis == 0 ? first.X : Split_.Axis == 1 ? first.Y : first.Z) = Split_.Cuts[cut];
			return along(space.Grid().BoundsOf(first).Minimum);
		};
		const float at = along(position);
		float nearest = 0.0f;
		if (shard > 0) nearest = std::max(nearest, plane(shard - 1) - at);
		if (shard < Split_.Cuts.size()) nearest = std::max(nearest, at - plane(shard));
		for (const Entry &entry : Moved_)
			if (entry.Owner.Shard == shard)
				nearest = std::min(nearest, space.DistanceTo(entry.Unit, position));
		for (const CellGroup &group : space.Groups())
			if (OwnerOf(GroupCell(group.Number), space).Shard == shard)
				nearest = std::min(nearest, space.DistanceTo(GroupCell(group.Number), position));
		return nearest;
	}

	bool CellTable::AreNear(uint32_t left, uint32_t right, const CellSpace &space, float metres) const {
		if (left == right || left >= ShardCount() || right >= ShardCount()) return false;
		const uint32_t low = std::min(left, right), high = std::max(left, right);
		const core::Vector3 size = space.Grid().Size;
		const float cell = Split_.Axis == 0 ? size.X : Split_.Axis == 1 ? size.Y : size.Z;
		const auto between =
			static_cast<float>(int64_t{Split_.Cuts[high - 1]} - int64_t{Split_.Cuts[low]}) * cell;
		if (between <= metres) return true;
		// Units that are somewhere else than the split put them.
		const auto near = [&](const CellUnit &unit, uint32_t owner) {
			if (owner != left && owner != right) return false;
			const auto bounds = space.BoundsOf(unit);
			if (!bounds) return false;
			const core::Vector3 middle = (bounds->Minimum + bounds->Maximum) * 0.5f;
			const float half = (bounds->Maximum - bounds->Minimum).Magnitude() * 0.5f;
			return DistanceTo(middle, space, owner == left ? right : left) <= metres + half;
		};
		return std::ranges::any_of(
				   Moved_, [&](const Entry &entry) { return near(entry.Unit, entry.Owner.Shard); }
			   ) ||
			   std::ranges::any_of(space.Groups(), [&](const CellGroup &group) {
				   const CellUnit unit = GroupCell(group.Number);
				   return near(unit, OwnerOf(unit, space).Shard);
			   });
	}

	CellMove CellTable::Move(const CellUnit &unit, uint64_t expected, uint32_t shard) {
		const CellOwner owner = OwnerOf(unit);
		if (!world::IsValid(unit) || shard >= ShardCount()) return CellMove::Refused;
		if (owner.Epoch != expected) return CellMove::Stale;
		if (owner.Shard == shard) return CellMove::Refused;
		const auto at = std::lower_bound(
			Moved_.begin(), Moved_.end(), unit, [](const Entry &entry, const CellUnit &wanted) {
				return entry.Unit < wanted;
			}
		);
		// Kept when the unit comes home, because its epoch must never go back.
		if (at != Moved_.end() && at->Unit == unit) {
			at->Owner = {shard, owner.Epoch + 1};
		} else {
			if (Moved_.size() >= cell_table_limits::MOVED) return CellMove::Full;
			Moved_.insert(at, Entry{unit, {shard, owner.Epoch + 1}});
		}
		Revision_++;
		return CellMove::Moved;
	}

	void CellTable::Write(core::ByteWriter &writer) const {
		writer.WriteName(World_);
		writer.WriteUInt64(Revision_);
		writer.WriteUInt8(Split_.Axis);
		writer.WriteUInt32(static_cast<uint32_t>(Split_.Cuts.size()));
		for (const int32_t cut : Split_.Cuts)
			writer.WriteInt32(cut);
		writer.WriteUInt32(static_cast<uint32_t>(Groups_.size()));
		for (const GroupHome &group : Groups_) {
			writer.WriteUInt32(static_cast<uint32_t>(group.Unit.Y));
			writer.WriteUInt32(group.Shard);
		}
		writer.WriteUInt32(static_cast<uint32_t>(Moved_.size()));
		for (const Entry &entry : Moved_) {
			writer.WriteInt32(entry.Unit.X);
			writer.WriteInt32(entry.Unit.Y);
			writer.WriteInt32(entry.Unit.Z);
			writer.WriteUInt32(entry.Owner.Shard);
			writer.WriteUInt64(entry.Owner.Epoch);
		}
	}

	std::optional<CellTable> CellTable::Read(core::ByteReader &reader) {
		constexpr size_t ENTRY_BYTES = 3 * 4 + 4 + 8;
		const core::Name world = reader.ReadName();
		const uint64_t revision = reader.ReadUInt64();
		CellSplit split;
		split.Axis = reader.ReadUInt8();
		const uint32_t cuts = reader.ReadUInt32();
		if (reader.Failed() || cuts >= cell_table_limits::SHARDS) return std::nullopt;
		for (uint32_t at = 0; at < cuts; at++)
			split.Cuts.push_back(reader.ReadInt32());
		const uint32_t groups = reader.ReadUInt32();
		if (reader.Failed() || groups > cell_limits::REGIONS) return std::nullopt;
		std::vector<GroupHome> homes;
		for (uint32_t at = 0; at < groups; at++) {
			const uint32_t number = reader.ReadUInt32();
			const uint32_t shard = reader.ReadUInt32();
			if (reader.Failed() || number == 0 || number > cell_limits::REGION_NUMBER || shard > cuts ||
				(!homes.empty() && !(homes.back().Unit < GroupCell(number)))) {
				return std::nullopt;
			}
			homes.push_back({GroupCell(number), shard});
		}
		const uint32_t moved = reader.ReadUInt32();
		if (reader.Failed() || moved > cell_table_limits::MOVED || moved > reader.Remaining() / ENTRY_BYTES)
			return std::nullopt;
		std::optional<CellTable> table = Create(world, split);
		// Each entry took at least one move to make.
		if (!table || revision == 0 || revision - 1 < moved) return std::nullopt;
		table->Revision_ = revision;
		table->Groups_ = std::move(homes);
		table->Moved_.reserve(moved);
		for (uint32_t at = 0; at < moved; at++) {
			Entry entry;
			entry.Unit.X = reader.ReadInt32();
			entry.Unit.Y = reader.ReadInt32();
			entry.Unit.Z = reader.ReadInt32();
			entry.Owner.Shard = reader.ReadUInt32();
			entry.Owner.Epoch = reader.ReadUInt64();
			if (reader.Failed() || !world::IsValid(entry.Unit) || entry.Owner.Shard >= table->ShardCount() ||
				entry.Owner.Epoch == 0 || entry.Owner.Epoch >= revision ||
				(!table->Moved_.empty() && !(table->Moved_.back().Unit < entry.Unit))) {
				return std::nullopt;
			}
			table->Moved_.push_back(entry);
		}
		return table;
	}
}

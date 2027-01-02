#include "ShardTables.hpp"

#include "ShardSets.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/environment/FallHeight.hpp>
#include <engine/scene/environment/GlobalWind.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/scene/streaming/WorldShard.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <tuple>
#include <utility>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using spatial::CollisionGroups;
		using spatial::LayerMask;

		// Where a group is in these tables.
		uint32_t GroupIn(ecs::Store &tables, uint32_t bit, const BitNames::Group &group) {
			const CollisionGroups &groups = CollisionGroupsOf(tables);
			if (const uint32_t found = groups.IndexOf(group.Name); found != spatial::NO_GROUP) return found;
			const auto *shard = tables.Resource<WorldShard>();
			if (shard == nullptr || shard->IsHome()) return 0;
			// The home shard made it a moment ago, and its table is still on the way. The bit may
			// have the name of one that is gone there. Then the last free one, which no new group
			// gets, holds this one until the table comes.
			uint32_t place = bit;
			if (groups.NameOf(bit).IsValid())
				for (place = LayerMask::LAYER_COUNT - 1; place != 0 && groups.NameOf(place).IsValid();)
					place--;
			if (place == 0) return 0;
			std::array<core::Name, LayerMask::LAYER_COUNT> names;
			std::array<LayerMask, LayerMask::LAYER_COUNT> matrix;
			for (uint32_t at = 0; at < LayerMask::LAYER_COUNT; at++) {
				names[at] = groups.NameOf(at);
				matrix[at] = groups.MaskFor(at);
			}
			names[place] = group.Name;
			for (uint32_t at = 0; at < LayerMask::LAYER_COUNT; at++) {
				// By the bits of where it comes from.
				const bool meets = (group.Mask.Bits & LayerMask::Only(at == place ? bit : at).Bits) != 0;
				if (!names[at].IsValid() || meets || (at == bit && place != bit)) continue;
				matrix[place].Bits &= ~LayerMask::Only(at).Bits;
				matrix[at].Bits &= ~LayerMask::Only(place).Bits;
			}
			const auto wider = CollisionGroups::Restore(names, matrix);
			if (!wider) return 0;
			ReplaceCollisionGroups(tables, *wider);
			return place;
		}

		// Layers of a component that has a layer and a mask, as they were.
		template <class T> struct KeptLayers {
			Entity Row;
			LayerMask Layer;
			LayerMask Mask;

			uint32_t Bit() const {
				return static_cast<uint32_t>(std::countr_zero(Layer.Bits));
			}
			// Puts the row in the group at another bit.
			//
			// @param own   What its group met then. A mask that is not that stays.
			// @param meets What it meets now.
			void Move(ecs::Store &rows, uint32_t place, LayerMask own, LayerMask meets) const {
				const LayerMask layer(
					(Layer.Bits & ~LayerMask::Only(Bit()).Bits) | LayerMask::Only(place).Bits
				);
				const LayerMask mask = Mask == own ? meets : Mask;
				const T *now = rows.Get<T>(Row);
				if (now->Layer == layer && now->Mask == mask) return;
				T *moved = rows.GetMutable<T>(Row);
				moved->Layer = layer;
				moved->Mask = mask;
			}
		};

		template <class T> bool IsSoundTable(const T &) {
			return true;
		}
		bool IsSoundTable(const Gravity &gravity) {
			return IsFiniteVector(gravity.Acceleration);
		}
		bool IsSoundTable(const FallHeight &height) {
			return !std::isnan(height.Lowest);
		}
		bool IsSoundTable(const GlobalWind &wind) {
			return IsSoundWind(wind);
		}
		bool IsSoundTable(const CharacterFidelitySettings &settings) {
			std::byte enabled{};
			std::memcpy(&enabled, &settings.Enabled, 1);
			return enabled <= std::byte{1} && settings.ReducedDistance >= 0.0f &&
				   settings.ReducedDistance <= settings.CoarseDistance &&
				   settings.CoarseDistance <= settings.DormantDistance &&
				   std::isfinite(settings.DormantDistance) && std::isfinite(settings.Hysteresis) &&
				   std::isfinite(settings.PromotionSeconds);
		}
		bool IsSoundTable(const DestructionLimits &limits) {
			return limits.PiecesPerTick <= DestructionLimits::MAXIMUM_PIECES_PER_TICK &&
				   limits.FallenPieces <= DestructionLimits::MAXIMUM_FALLEN_PIECES &&
				   limits.GroupPieces <= DestructionLimits::MAXIMUM_GROUP_PIECES &&
				   limits.GroupLinks <= DestructionLimits::MAXIMUM_GROUP_LINKS;
		}

		template <class T> std::vector<std::byte> BytesOf(const T &value) {
			core::ByteWriter writer;
			ecs::Components::Describe(ecs::Components::Of<T>()).Write(writer, &value, 1);
			return writer.TakeBytes();
		}

		// What a script of the home shard sets for the whole world. The place and the time
		// of a world (`world.WorldOrigin`, `world.ServerClock`) are each host's own.
		using HomeTables = std::tuple<
			std::optional<Gravity>,
			std::optional<FallHeight>,
			std::optional<SurfaceBounces>,
			std::optional<SurfaceLimit>,
			std::optional<SurfaceTable>,
			std::optional<CharacterFidelitySettings>,
			std::optional<DestructionLimits>,
			std::optional<CollisionGroups>,
			std::optional<GlobalWind>>;

		template <class T> void WriteTable(const ecs::Store &store, core::ByteWriter &writer) {
			const T *held = store.Resource<T>();
			writer.WriteBool(held != nullptr);
			if (held == nullptr) return;
			const std::vector<std::byte> bytes = BytesOf(*held);
			writer.WriteRaw(bytes.data(), bytes.size());
		}

		template <class T> bool ReadTable(core::ByteReader &reader, std::optional<T> &out) {
			if (!reader.ReadBool()) return !reader.Failed();
			out.emplace();
			ecs::Components::Describe(ecs::Components::Of<T>()).Read(reader, &*out, 1);
			return !reader.Failed() && IsSoundTable(*out);
		}

		template <class T> void PutTable(ecs::Store &store, const std::optional<T> &table) {
			const T *held = store.Resource<T>();
			if (!table) {
				if (held != nullptr) store.RemoveResource<T>();
			} else if (held == nullptr || BytesOf(*held) != BytesOf(*table)) {
				store.SetResource(*table);
			}
		}
		// A group that has another bit there goes to it by name. One that has only another name
		// was renamed.
		void PutTable(ecs::Store &store, const std::optional<CollisionGroups> &groups) {
			const CollisionGroups before = CollisionGroupsOf(store);
			const CollisionGroups after = groups ? *groups : CollisionGroups{};
			if (before == after) return;
			const auto placeOf = [&](uint32_t bit) {
				const core::Name name = before.NameOf(bit);
				const uint32_t found = name.IsValid() ? after.IndexOf(name) : spatial::NO_GROUP;
				return found == spatial::NO_GROUP ? bit : found;
			};
			const auto moving = [&]<class T>(const T *) {
				std::vector<KeptLayers<T>> rows;
				store.Each<const T>([&](Entity row, const T &held) {
					const KeptLayers<T> kept{row, held.Layer, held.Mask};
					if (kept.Bit() < LayerMask::LAYER_COUNT && placeOf(kept.Bit()) != kept.Bit())
						rows.push_back(kept);
				});
				return rows;
			};
			const auto colliders = moving(static_cast<const Collider *>(nullptr));
			const auto holds = moving(static_cast<const CharacterHold *>(nullptr));
			ReplaceCollisionGroups(store, after);
			const auto put = [&](const auto &rows) {
				for (const auto &kept : rows) {
					const uint32_t place = placeOf(kept.Bit());
					kept.Move(store, place, before.MaskFor(kept.Bit()), after.MaskFor(place));
				}
			};
			put(colliders);
			put(holds);
		}
	}

	BitNames NamesOfBits(const ecs::Store &rows, std::span<const Entity> which, const ecs::Store &tables) {
		TagBits tags = 0;
		uint32_t layers = 0;
		for (const Entity row : which) {
			if (const auto *held = rows.Get<Tags>(row)) tags |= held->Mask;
			if (const auto *camera = rows.Get<Camera>(row)) tags |= camera->ShowTags | camera->HideTags;
			if (const auto *mirror = rows.Get<SurfaceCamera>(row)) tags |= mirror->TagFilter;
			const auto add = [&layers](LayerMask layer) { layers |= layer.Bits & (~layer.Bits + 1); };
			if (const auto *collider = rows.Get<Collider>(row)) add(collider->Layer);
			if (const auto *hold = rows.Get<CharacterHold>(row)) add(hold->Layer);
		}
		BitNames names;
		if (const auto *table = tables.Resource<TagTable>())
			for (size_t bit = 0; bit < std::min(table->Names.size(), names.Tags.size()); bit++)
				if ((tags & TagBits{1} << bit) != 0) names.Tags[bit] = table->Names[bit];
		const CollisionGroups &groups = CollisionGroupsOf(tables);
		for (uint32_t bit = 0; bit < LayerMask::LAYER_COUNT; bit++)
			if ((layers & LayerMask::Only(bit).Bits) != 0)
				names.Groups[bit] = {groups.NameOf(bit), groups.MaskFor(bit)};
		return names;
	}

	void WriteBitNames(core::ByteWriter &writer, const BitNames &names) {
		TagBits tags = 0;
		uint32_t groups = 0;
		for (size_t bit = 0; bit < names.Tags.size(); bit++)
			if (names.Tags[bit].IsValid()) tags |= TagBits{1} << bit;
		for (uint32_t bit = 0; bit < LayerMask::LAYER_COUNT; bit++)
			if (names.Groups[bit].Name.IsValid()) groups |= LayerMask::Only(bit).Bits;
		writer.WriteUInt64(tags);
		for (const core::Name &name : names.Tags)
			if (name.IsValid()) writer.WriteName(name);
		writer.WriteUInt32(groups);
		for (const BitNames::Group &group : names.Groups) {
			if (!group.Name.IsValid()) continue;
			writer.WriteName(group.Name);
			writer.WriteUInt32(group.Mask.Bits);
		}
	}

	std::optional<BitNames> ReadBitNames(core::ByteReader &reader) {
		BitNames names;
		if (reader.AtEnd()) {
			names.Known = false;
			return names;
		}
		const TagBits tags = reader.ReadUInt64();
		for (size_t bit = 0; bit < names.Tags.size() && !reader.Failed(); bit++) {
			if ((tags & TagBits{1} << bit) == 0) continue;
			names.Tags[bit] = reader.ReadName();
			if (!names.Tags[bit].IsValid()) return std::nullopt;
		}
		const uint32_t groups = reader.ReadUInt32();
		for (uint32_t bit = 0; bit < LayerMask::LAYER_COUNT && !reader.Failed(); bit++) {
			if ((groups & LayerMask::Only(bit).Bits) == 0) continue;
			names.Groups[bit].Name = reader.ReadName();
			names.Groups[bit].Mask = LayerMask(reader.ReadUInt32());
			if (!names.Groups[bit].Name.IsValid()) return std::nullopt;
		}
		return reader.Failed() ? std::nullopt : std::optional(names);
	}

	void
	NumberBits(ecs::Store &rows, std::span<const Entity> which, const BitNames &names, ecs::Store &tables) {
		if (!names.Known) return;
		// Read before a table changes, which writes on colliders by itself.
		std::vector<KeptLayers<Collider>> colliders;
		std::vector<KeptLayers<CharacterHold>> holds;
		for (const Entity row : which) {
			if (const auto *collider = rows.Get<Collider>(row))
				colliders.push_back({row, collider->Layer, collider->Mask});
			if (const auto *hold = rows.Get<CharacterHold>(row))
				holds.push_back({row, hold->Layer, hold->Mask});
		}

		std::array<TagBits, TagTable::MAXIMUM> bits{};
		TagBits taken = 0;
		for (size_t bit = 0; bit < bits.size(); bit++) {
			if (!names.Tags[bit].IsValid()) continue;
			bits[bit] = RegisterTag(tables, names.Tags[bit], taken);
			taken |= bits[bit];
			if (bits[bit] != 0) continue;
			core::Metrics::Count("shard.tags.dropped", 1.0);
			ENGINE_WARN_EVERY(
				10.0,
				"'{}' is taken off what came into '{}', which uses {} tags already",
				names.Tags[bit].Text(),
				tables.Name(),
				TagTable::MAXIMUM
			);
		}
		const auto numbered = [&bits](TagBits mask) {
			TagBits out = 0;
			for (; mask != 0; mask &= mask - 1)
				out |= bits[static_cast<size_t>(std::countr_zero(mask))];
			return out;
		};
		for (const Entity row : which) {
			if (const auto *held = rows.Get<Tags>(row); held != nullptr && numbered(held->Mask) != held->Mask)
				rows.GetMutable<Tags>(row)->Mask = numbered(held->Mask);
			if (const auto *camera = rows.Get<Camera>(row);
				camera != nullptr && (numbered(camera->ShowTags) != camera->ShowTags ||
									  numbered(camera->HideTags) != camera->HideTags)) {
				auto *changed = rows.GetMutable<Camera>(row);
				changed->ShowTags = numbered(changed->ShowTags);
				changed->HideTags = numbered(changed->HideTags);
			}
			if (const auto *mirror = rows.Get<SurfaceCamera>(row);
				mirror != nullptr && numbered(mirror->TagFilter) != mirror->TagFilter) {
				auto *changed = rows.GetMutable<SurfaceCamera>(row);
				changed->TagFilter = numbered(changed->TagFilter);
			}
		}

		std::array<uint32_t, LayerMask::LAYER_COUNT> places{};
		for (uint32_t bit = 0; bit < LayerMask::LAYER_COUNT; bit++)
			if (names.Groups[bit].Name.IsValid()) places[bit] = GroupIn(tables, bit, names.Groups[bit]);
		const CollisionGroups &groups = CollisionGroupsOf(tables);
		const auto put = [&](const auto &kept) {
			for (const auto &was : kept)
				if (const uint32_t bit = was.Bit();
					bit < LayerMask::LAYER_COUNT && names.Groups[bit].Name.IsValid())
					was.Move(rows, places[bit], names.Groups[bit].Mask, groups.MaskFor(places[bit]));
		};
		put(colliders);
		put(holds);
	}

	namespace {
		std::vector<Entity> AllUnder(const ecs::Store &store, std::span<const Entity> roots) {
			std::vector<Entity> rows;
			for (const Entity root : roots) {
				rows.push_back(root);
				store.EachDescendant(root, [&](Entity below) { rows.push_back(below); });
			}
			return rows;
		}
	}

	bool ShelveNamed(ecs::Store &store, std::span<const Entity> roots, core::ByteWriter &writer) {
		const BitNames names = NamesOfBits(store, AllUnder(store, roots), store);
		if (!store.Shelve(roots, writer)) return false;
		WriteBitNames(writer, names);
		return true;
	}

	bool UnshelveNamed(ecs::Store &store, core::ByteReader &reader, std::vector<Entity> &roots) {
		const size_t before = roots.size();
		if (!store.Unshelve(reader, roots)) return false;
		if (const auto names = ReadBitNames(reader))
			NumberBits(store, AllUnder(store, std::span(roots).subspan(before)), *names, store);
		else
			ENGINE_ERROR("streaming: what came into '{}' has damaged tag names", store.Name());
		return true;
	}

	std::vector<std::byte> WriteHomeTables(const ecs::Store &store) {
		core::ByteWriter writer;
		[&]<class... T>(const std::tuple<std::optional<T>...> *) {
			(WriteTable<T>(store, writer), ...);
		}(static_cast<const HomeTables *>(nullptr));
		return writer.TakeBytes();
	}

	uint64_t PrintOfHomeTables(std::span<const std::byte> tables) {
		uint64_t print = 14'695'981'039'346'656'037ull;
		for (const std::byte byte : tables)
			print = (print ^ std::to_integer<uint64_t>(byte)) * 1'099'511'628'211ull;
		return print;
	}

	bool TakeHomeTables(ecs::Store &store, std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		HomeTables tables;
		const bool whole =
			std::apply([&](auto &...table) { return (ReadTable(reader, table) && ...); }, tables);
		if (!whole || !reader.AtEnd()) return false;
		std::apply([&](const auto &...table) { (PutTable(store, table), ...); }, tables);
		return true;
	}
}

#include "../PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <tuple>
#include <utility>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using world::CellHold;
		using world::CellPriority;
		using world::InterestKind;
		using world::InterestSource;

		constexpr std::array<std::string_view, 2> REGION_SHAPES{"Box", "Ball"};
		constexpr std::array<std::string_view, 4> REGION_LOADS{"Always", "Range", "Inside", "Manual"};

		// Metres past its `EntryMargin` at which somebody is no longer near an
		// `Inside` region, and past its face at which they are no longer in it.
		constexpr float REGION_LEAVE = 2.0f;
		constexpr float REGION_STEP_OUT = 0.5f;
		// A longer way than this in one step is being put somewhere, in metres.
		constexpr float REGION_JUMP = 8.0f;

		constexpr ecs::PropertyDoc STREAMING_REGION_PROPERTY_DOCS[] = {
			{"Size", "Full size of the region, in metres. Up to 8192 on an axis."},
			{"Shape", "`Box`, or the largest `Ball` that fits in it."},
			{"Load",
			 "When it is loaded. `Always` while it is there. `Range` by distance, as cells are. `Inside` "
			 "while a player is in it or within `EntryMargin`. `Manual` while a script says so."},
			{"Group",
			 "Whether what is in it is a cell of its own, so all of it loads, rests and leaves together and "
			 "the ground around it does not. Off, it asks for the grid cells it touches."},
			{"Simulate", "Whether it runs whenever it is loaded, with nobody near."},
			{"Enabled", "Whether it counts."},
			{"Loaded", "Whether a `Manual` region is loaded, for everybody."},
			{"Number", "What it goes by in the names of its cell. Given by the engine."},
			{"EntryMargin", "Metres outside it at which a player counts as entering an `Inside` region."},
		};

		bool IsUnderWorkspace(const ecs::Store &store, Entity instance) {
			static const ecs::ClassId workspace = ecs::Classes::Find(core::Name("Workspace"));
			const Entity root = ServiceOf(store, workspace);
			if (root == NULL_ENTITY) return false;
			for (Entity at = store.ParentOf(instance); at != NULL_ENTITY; at = store.ParentOf(at))
				if (at == root) return true;
			return false;
		}

		// Every region row that could count, by number and then by age.
		std::vector<std::pair<uint32_t, Entity>> RegionRows(const ecs::Store &store) {
			std::vector<std::pair<uint32_t, Entity>> rows;
			const_cast<ecs::Store &>(store).Each<const StreamingRegion>([&](Entity entity,
																			const StreamingRegion &region) {
				if (!store.Has<ecs::ClientLocal>(entity) && !store.Has<OutsideWorld>(entity))
					rows.emplace_back(region.Number, entity);
			});
			std::sort(rows.begin(), rows.end(), [](const auto &left, const auto &right) {
				return std::tie(left.first, left.second.Id) < std::tie(right.first, right.second.Id);
			});
			return rows;
		}

		float MarginOf(const StreamingRegion &region) {
			return std::isfinite(region.EntryMargin) ? std::clamp(region.EntryMargin, 0.0f, 1'000.0f) : 0.0f;
		}

		bool IsGranted(const ecs::Store &store, Entity player, uint32_t number) {
			const auto *grants = store.Get<RegionGrants>(player);
			return grants != nullptr &&
				   std::find(grants->Numbers.begin(), grants->Numbers.end(), number) != grants->Numbers.end();
		}

		bool IsGrantedToAnybody(const ecs::Store &store, uint32_t number) {
			bool granted = false;
			const_cast<ecs::Store &>(store).Each<const RegionGrants>([&](Entity player,
																		 const RegionGrants &) {
				granted = granted || IsGranted(store, player, number);
			});
			return granted;
		}

		// Whether a lease keeps a region loaded, for a player or for anybody.
		bool IsLeased(const ecs::Store &store, Entity player, uint32_t number) {
			const auto *held = store.Resource<StreamingLeases>();
			return held != nullptr &&
				   std::any_of(held->Leases.begin(), held->Leases.end(), [&](const StreamingLease &lease) {
					   return lease.Region == number &&
							  (player == NULL_ENTITY || lease.Owner == NULL_ENTITY || lease.Owner == player);
				   });
		}

		// The nearest of the sources that count for a region, now or where they
		// are heading to.
		struct Nearest {
			float Distance = std::numeric_limits<float>::max();
			const InterestSource *Source = nullptr;
		};

		// Whether being at the source is being at the region. A script's lease and
		// a listener are nobody, and a camera is only where no body is.
		bool Enters(const InterestSource &source, bool bodies) {
			return source.Kind == InterestKind::Character || source.Kind == InterestKind::Portal ||
				   source.Kind == InterestKind::StudioPreview ||
				   (source.Kind == InterestKind::Camera && !bodies);
		}

		float AheadOf(const InterestSource &source, const world::CellVolume &volume) {
			core::Vector3 ahead = source.Velocity * source.HorizonSeconds;
			if (!(ahead.Dot(ahead) <= world::cell_limits::RANGE * world::cell_limits::RANGE)) ahead = {};
			float nearest = std::numeric_limits<float>::max();
			for (int step = 0; step <= 4; step++)
				nearest = std::min(
					nearest, volume.DistanceTo(source.Position + ahead * (static_cast<float>(step) * 0.25f))
				);
			return std::max(0.0f, nearest - source.HalfExtent.Magnitude());
		}

		// Whether a region is asked for, and by whom.
		bool IsAskedFor(
			const ecs::Store &store,
			const StreamingRegions::Row &row,
			std::span<const InterestSource> sources,
			Entity player,
			bool bodies,
			bool held,
			CellHold &hold
		) {
			const StreamingRegion &region = row.Settings;
			if (IsLeased(store, player, region.Number)) return true;
			switch (region.Load) {
			case RegionLoad::Always:
				// Wanted for good and never before what somebody is standing at.
				hold.Kind = InterestKind::AlwaysLoaded;
				hold.Class = CellPriority::Speculative;
				hold.Distance = 0.0f;
				for (const InterestSource &source : sources)
					hold.Distance = std::max(hold.Distance, row.Volume.DistanceTo(source.Position));
				return true;
			case RegionLoad::Manual:
				return region.Loaded || (player == NULL_ENTITY ? IsGrantedToAnybody(store, region.Number)
															   : IsGranted(store, player, region.Number));
			case RegionLoad::Inside: {
				Nearest nearest;
				for (const InterestSource &source : sources)
					if (Enters(source, bodies))
						if (const float distance = row.Volume.DistanceTo(source.Position);
							distance < nearest.Distance)
							nearest = {distance, &source};
				if (!(nearest.Distance <= MarginOf(region) + (held ? REGION_LEAVE : 0.0f))) return false;
				hold.Kind = nearest.Source->Kind;
				hold.Distance = nearest.Distance;
				return true;
			}
			case RegionLoad::Range: {
				bool asked = false;
				for (const InterestSource &source : sources) {
					const float distance = AheadOf(source, row.Volume);
					if (distance >
						(held ? std::max(source.EnterRange, source.LeaveRange) : source.EnterRange))
						continue;
					const CellPriority priority =
						distance <= source.NearRange ? CellPriority::NearSafety : source.Class;
					if (asked && std::tie(hold.Class, hold.Distance) <= std::tie(priority, distance))
						continue;
					asked = true;
					hold.Kind = source.Kind;
					hold.Class = priority;
					hold.Distance = distance;
				}
				return asked;
			}
			}
			return false;
		}

		// The body of a player's character, when it is where it is drawn and
		// nothing else has hold of it.
		Entity FreeBodyOf(const ecs::Store &store, Entity player) {
			const auto *rig = store.Get<Character>(CharacterOf(store, player));
			if (rig == nullptr) return NULL_ENTITY;
			const auto *hold = store.Get<CharacterHold>(rig->Root);
			if (!store.Has<Transform>(rig->Root) || (hold != nullptr && hold->Kind != HoldKind::Platform) ||
				store.Has<WormholeRiding>(rig->Root) || store.Has<OutsideWorld>(rig->Root))
				return NULL_ENTITY;
			return rig->Root;
		}

		template <class Body> void EachRegionPlayer(const ecs::Store &store, Body &&body) {
			static const ecs::ClassId players = ecs::Classes::Find(core::Name("Players"));
			store.EachChild(ServiceOf(store, players), [&](Entity child) {
				// One in another shard is in no region here.
				if (store.IsA(child, PlayerClass()) && !IsGhost(store, child)) body(child);
			});
		}

		bool IsReplica(const ecs::Store &store) {
			const auto *replica = store.Resource<world::Replica>();
			return replica != nullptr && replica->Active;
		}

		template <class Value, auto Read, auto Write>
		ecs::PropertyDescriptor RegionField(std::string_view name, ecs::PropertyType type) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = type;
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<StreamingRegion>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, Entity instance, void *out) {
				const auto *row = store.Get<StreamingRegion>(instance);
				*static_cast<Value *>(out) = Read(row == nullptr ? StreamingRegion{} : *row);
				return true;
			};
			property.Set = [](ecs::Store &store, Entity instance, const void *value) {
				const auto *row = store.Get<StreamingRegion>(instance);
				StreamingRegion updated = row == nullptr ? StreamingRegion{} : *row;
				if (!Write(updated, *static_cast<const Value *>(value))) return false;
				ecs::WriteComponent(store, instance, updated);
				return true;
			};
			return property;
		}

		template <auto Member, const auto &Names>
		ecs::PropertyDescriptor RegionChoice(std::string_view name) {
			return RegionField<
				core::Name,
				[](const StreamingRegion &row) {
					return core::Name(Names[std::min(static_cast<size_t>(row.*Member), Names.size() - 1)]);
				},
				[](StreamingRegion &row, const core::Name &value) {
					for (size_t index = 0; index < Names.size(); index++) {
						if (value != core::Name(Names[index])) continue;
						row.*Member = static_cast<std::remove_cvref_t<decltype(row.*Member)>>(index);
						return true;
					}
					return false;
				}>(name, ecs::PropertyType::Enum);
		}

		ecs::PropertyDescriptor RegionSizeProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Size");
			property.Type = ecs::PropertyType::Vector3;
			property.Size = sizeof(core::Vector3);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Bounds>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, Entity instance, void *out) {
				const auto *bounds = store.Get<Bounds>(instance);
				if (bounds == nullptr) return false;
				*static_cast<core::Vector3 *>(out) = bounds->HalfExtent * 2.0f;
				return true;
			};
			property.Set = [](ecs::Store &store, Entity instance, const void *value) {
				const core::Vector3 half = *static_cast<const core::Vector3 *>(value) * 0.5f;
				if (!world::CellVolume{{}, half}.IsValid()) return false;
				ecs::WriteComponent(store, instance, Bounds{half});
				return true;
			};
			return property;
		}

		void WriteRegions(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const StreamingRegion *>(source);
			for (size_t index = 0; index < count; index++) {
				const StreamingRegion &row = rows[index];
				writer.WriteUInt32(row.Number);
				writer.WriteFloat(row.EntryMargin);
				writer.WriteUInt8(static_cast<uint8_t>(row.Shape));
				writer.WriteUInt8(static_cast<uint8_t>(row.Load));
				for (const bool flag : {row.Group, row.Simulate, row.Enabled, row.Loaded})
					writer.WriteUInt8(flag ? 1 : 0);
			}
		}

		void ReadRegions(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<StreamingRegion *>(destination);
			for (size_t index = 0; index < count; index++) {
				StreamingRegion row;
				row.Number = reader.ReadUInt32();
				row.EntryMargin = reader.ReadFloat();
				const uint8_t shape = reader.ReadUInt8();
				const uint8_t load = reader.ReadUInt8();
				bool sound = row.Number <= world::cell_limits::REGION_NUMBER &&
							 std::isfinite(row.EntryMargin) && shape < REGION_SHAPES.size() &&
							 load < REGION_LOADS.size();
				for (bool *flag : {&row.Group, &row.Simulate, &row.Enabled, &row.Loaded}) {
					const uint8_t value = reader.ReadUInt8();
					sound = sound && value <= 1;
					*flag = value == 1;
				}
				if (!sound) {
					reader.Fail();
					return;
				}
				row.Shape = static_cast<RegionShape>(shape);
				row.Load = static_cast<RegionLoad>(load);
				rows[index] = row;
			}
		}

		void WriteVisits(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const RegionVisits *>(source);
			for (size_t row = 0; row < count; row++) {
				writer.WriteUInt32(static_cast<uint32_t>(rows[row].Inside.size()));
				for (const RegionVisits::Visit &visit : rows[row].Inside) {
					writer.WriteUInt32(visit.Region);
					writer.WriteUInt64(visit.Player.Id);
				}
			}
		}

		void ReadVisits(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<RegionVisits *>(destination);
			for (size_t row = 0; row < count; row++) {
				rows[row] = {};
				const uint32_t held = reader.ReadUInt32();
				if (held > reader.Remaining() / 12) reader.Fail();
				for (uint32_t index = 0; index < held && !reader.Failed(); index++) {
					RegionVisits::Visit visit;
					visit.Region = reader.ReadUInt32();
					visit.Player.Id = reader.ReadUInt64();
					rows[row].Inside.push_back(visit);
				}
			}
		}
	}

	const StreamingRegions::Row *StreamingRegions::Find(uint32_t number) const {
		const auto at =
			std::lower_bound(Rows.begin(), Rows.end(), number, [](const Row &row, uint32_t wanted) {
				return row.Settings.Number < wanted;
			});
		return at != Rows.end() && at->Settings.Number == number ? &*at : nullptr;
	}

	const StreamingRegions::Row *StreamingRegions::Of(const world::CellCoordinate &cell) const {
		return world::IsGroup(cell) ? Find(static_cast<uint32_t>(cell.Y)) : nullptr;
	}

	StreamingRegions StreamingRegionsOf(const ecs::Store &store) {
		StreamingRegions regions;
		const world::CellGrid grid = StreamingGridOf(store);
		regions.Space = world::CellSpace{grid, {}};
		if (!StreamingSettingsOf(store).Enabled) return regions;
		const std::vector<std::pair<uint32_t, Entity>> rows = RegionRows(store);
		if (rows.empty()) return regions;
		std::vector<world::CellGroup> groups;
		for (const auto &[number, entity] : rows) {
			const StreamingRegion &settings = *store.Get<StreamingRegion>(entity);
			// One without a number has not been looked at by the authority yet.
			if (!settings.Enabled || number == 0 || number > world::cell_limits::REGION_NUMBER) continue;
			const auto *placed = store.Get<Transform>(entity);
			const auto *size = store.Get<Bounds>(entity);
			if (placed == nullptr || size == nullptr || !IsUnderWorkspace(store, entity)) continue;
			const world::CellVolume volume{
				placed->Frame, size->HalfExtent, settings.Shape == RegionShape::Ball
			};
			const bool repeated = !regions.Rows.empty() && regions.Rows.back().Settings.Number == number;
			if (repeated || regions.Rows.size() >= world::cell_limits::REGIONS || !volume.IsValid() ||
				StreamedRootOf(store, entity) != NULL_ENTITY) {
				regions.Refused++;
				continue;
			}
			regions.Rows.push_back({entity, settings, volume});
			if (settings.Group) groups.push_back({number, volume});
		}
		if (!groups.empty()) regions.Space = world::CellSpace{grid, std::move(groups)};
		return regions;
	}

	world::CellSpace StreamingSpaceOf(const ecs::Store &store) {
		return StreamingRegionsOf(store).Space;
	}

	bool NumberRegions(ecs::Store &store) {
		const std::vector<std::pair<uint32_t, Entity>> rows = RegionRows(store);
		std::vector<Entity> unnamed;
		std::vector<uint32_t> taken;
		for (const auto &[number, entity] : rows) {
			const bool named = number != 0 && number <= world::cell_limits::REGION_NUMBER &&
							   (taken.empty() || taken.back() != number);
			if (named)
				taken.push_back(number);
			else
				unnamed.push_back(entity);
		}
		if (unnamed.empty()) return false;
		const auto take = [&](const world::CellCoordinate &cell) {
			if (world::IsGroup(cell)) taken.push_back(static_cast<uint32_t>(cell.Y));
		};
		store.Each<const StreamingCellDeclaration>([&](Entity, const StreamingCellDeclaration &cell) {
			take(cell.Coordinate);
		});
		if (const auto *activities = store.Resource<CellActivities>())
			for (const CellActivity &activity : activities->Cells)
				take(activity.Coordinate);
		std::sort(taken.begin(), taken.end());
		std::sort(unnamed.begin(), unnamed.end(), [](Entity left, Entity right) {
			return left.Id < right.Id;
		});
		size_t passed = 0;
		uint32_t next = 1;
		uint32_t last = world::cell_limits::REGION_NUMBER;
		const auto *shard = store.Resource<WorldShard>();
		if (shard != nullptr) {
			// Each shard numbers what is made in it from a span of its own, past what the
			// file has. A number the table has an owner for stays with that one.
			constexpr uint32_t SPAN =
				world::cell_limits::REGION_NUMBER / (world::cell_table_limits::SHARDS + 1);
			next = (shard->Shard + 1) * SPAN + 1;
			last = next + SPAN - 1;
		}
		for (const Entity entity : unnamed) {
			// The lowest free one, so the numbers never run out.
			for (;; next++) {
				while (passed < taken.size() && taken[passed] < next)
					passed++;
				const bool used = passed < taken.size() && taken[passed] == next;
				if (next > last ||
					(!used && (shard == nullptr || !shard->Table.Names(world::GroupCell(next)))))
					break;
			}
			StreamingRegion region = *store.Get<StreamingRegion>(entity);
			region.Number = next <= last ? next++ : 0;
			store.Set(entity, region);
		}
		return true;
	}

	bool DeclareRegionGroups(ecs::Store &store, const StreamingRegions &regions) {
		const Entity service = WorldStreamingServiceOf(store);
		if (service == NULL_ENTITY) return false;
		std::vector<world::CellCoordinate> declared;
		std::vector<Entity> gone;
		store.EachChild(service, [&](Entity child) {
			const auto *cell = store.Get<StreamingCellDeclaration>(child);
			if (cell == nullptr || !world::IsGroup(cell->Coordinate)) return;
			if (regions.Space.GroupOf(cell->Coordinate) != nullptr)
				declared.push_back(cell->Coordinate);
			else if (IsUntouchedCell(*cell))
				gone.push_back(child);
		});
		bool changed = false;
		for (const Entity row : gone)
			changed = store.DestroyAuthored(row) || changed;
		for (const StreamingRegions::Row &row : regions.Rows) {
			const world::CellCoordinate cell = world::GroupCell(row.Settings.Number);
			if (!row.Settings.Group || std::find(declared.begin(), declared.end(), cell) != declared.end())
				continue;
			changed = DeclareCell(store, cell) != NULL_ENTITY || changed;
		}
		return changed;
	}

	void AppendRegionHolds(
		const ecs::Store &store,
		const StreamingRegions &regions,
		std::span<const InterestSource> sources,
		Entity player,
		std::vector<uint32_t> &held,
		std::vector<CellHold> &out
	) {
		const bool bodies = std::any_of(sources.begin(), sources.end(), [](const InterestSource &source) {
			return source.Kind == InterestKind::Character;
		});
		std::vector<uint32_t> asked;
		for (const StreamingRegions::Row &row : regions.Rows) {
			CellHold hold;
			hold.Number = row.Settings.Number;
			hold.Group = row.Settings.Group;
			hold.Runs = row.Settings.Simulate;
			hold.Volume = row.Volume;
			const bool before = std::binary_search(held.begin(), held.end(), hold.Number);
			if (!IsAskedFor(store, row, sources, player, bodies, before, hold)) continue;
			asked.push_back(hold.Number);
			out.push_back(hold);
		}
		held = std::move(asked);
	}

	bool IsRegionOpen(const ecs::Store &store, const StreamingRegions::Row &region, Entity player) {
		if (!region.Settings.Group) return true;
		const uint32_t number = region.Settings.Number;
		if (region.Settings.Load == RegionLoad::Manual && !region.Settings.Loaded && player != NULL_ENTITY &&
			!IsGranted(store, player, number))
			return false;
		if (const auto *activities = store.Resource<CellActivities>())
			if (const CellActivity *activity = activities->Find(world::GroupCell(number));
				activity != nullptr && activity->Ring == CellRing::Stored)
				return false;
		const auto *passes = store.Get<RegionPasses>(player);
		return passes == nullptr ||
			   std::find(passes->Numbers.begin(), passes->Numbers.end(), number) != passes->Numbers.end();
	}

	bool HoldAtRegions(
		const ecs::Store &store,
		const StreamingRegions &regions,
		Entity player,
		const core::Vector3 &from,
		core::Vector3 &to,
		core::Vector3 &velocity
	) {
		// Only the group that owns the place decides: a vault in a dungeon does not
		// wait for the dungeon.
		const auto owner = regions.Space.OwnerOf(to);
		const StreamingRegions::Row *region = owner ? regions.Of(*owner) : nullptr;
		if (region == nullptr || IsRegionOpen(store, *region, player)) return false;
		const core::Vector3 way = to - from;
		const bool put = !(way.Dot(way) <= REGION_JUMP * REGION_JUMP);
		if (put || region->Volume.Contains(from)) {
			if (!put) to = from;
			velocity = {};
			return true;
		}
		return region->Volume.KeepOut(from, to, velocity);
	}

	void StepPlayersAtRegions(ecs::Store &store) {
		if (store.Query<const StreamingRegion>().Count() == 0 && !store.HasResource<RegionVisits>()) return;
		if (IsReplica(store)) return;
		const StreamingRegions regions = StreamingRegionsOf(store);
		if (!regions.Space.Groups().empty())
			EachRegionPlayer(store, [&](Entity player) {
				const Entity body = FreeBodyOf(store, player);
				if (body == NULL_ENTITY) return;
				const auto *before = store.Get<PreviousTransform>(body);
				core::CFrame frame = store.Get<Transform>(body)->Frame;
				const auto *motion = store.Get<Motion>(body);
				core::Vector3 velocity = motion == nullptr ? core::Vector3{} : motion->Linear;
				const core::Vector3 from = before == nullptr ? frame.Position : before->Frame.Position;
				if (!HoldAtRegions(store, regions, player, from, frame.Position, velocity)) return;
				store.GetMutable<Transform>(body)->Frame = frame;
				if (motion != nullptr) store.GetMutable<Motion>(body)->Linear = velocity;
			});
		std::vector<StreamingEvent> events;
		StepRegionVisits(store, regions, NULL_ENTITY, events);
		if (events.empty()) return;
		const auto *said = store.Resource<StreamingEvents>();
		PublishStreamingEvents(store, std::move(events), said != nullptr && said->UnderPressure);
	}

	void StepRegionVisits(
		ecs::Store &store, const StreamingRegions &regions, Entity player, std::vector<StreamingEvent> &events
	) {
		using Visit = RegionVisits::Visit;
		const auto before = [](const Visit &left, const Visit &right) {
			return std::tie(left.Region, left.Player.Id) < std::tie(right.Region, right.Player.Id);
		};
		const auto *held = store.Resource<RegionVisits>();
		const std::vector<Visit> was = held == nullptr ? std::vector<Visit>{} : held->Inside;
		std::vector<Visit> now;
		const auto look = [&](Entity visitor) {
			const auto *rig = store.Get<Character>(CharacterOf(store, visitor));
			const auto *placed = rig == nullptr ? nullptr : store.Get<Transform>(rig->Root);
			if (placed == nullptr || store.Has<OutsideWorld>(rig->Root)) return;
			for (const StreamingRegions::Row &row : regions.Rows) {
				const Visit visit{row.Settings.Number, visitor};
				const bool in = std::binary_search(was.begin(), was.end(), visit, before);
				if (row.Volume.Contains(placed->Frame.Position, in ? REGION_STEP_OUT : 0.0f))
					now.push_back(visit);
			}
		};
		if (player != NULL_ENTITY)
			look(player);
		else
			EachRegionPlayer(store, look);
		std::sort(now.begin(), now.end(), before);
		if (now == was) return;

		const auto say = [&](const std::vector<Visit> &visits, StreamingEventKind kind) {
			for (const Visit &visit : visits) {
				StreamingEvent event;
				event.Coordinate = world::GroupCell(visit.Region);
				event.Kind = kind;
				// Null when the region itself is gone.
				const StreamingRegions::Row *region = regions.Find(visit.Region);
				event.Region = region == nullptr ? NULL_ENTITY : region->Instance;
				event.Player = visit.Player;
				events.push_back(event);
			}
		};
		std::vector<Visit> left, entered;
		std::set_difference(was.begin(), was.end(), now.begin(), now.end(), std::back_inserter(left), before);
		std::set_difference(
			now.begin(), now.end(), was.begin(), was.end(), std::back_inserter(entered), before
		);
		say(left, StreamingEventKind::PlayerLeftRegion);
		say(entered, StreamingEventKind::PlayerEnteredRegion);
		store.SetResource(RegionVisits{std::move(now)});
	}

	bool SetRegionLoaded(ecs::Store &store, Entity region, Entity player, bool loaded) {
		const auto *row = store.Get<StreamingRegion>(region);
		if (row == nullptr || row->Load != RegionLoad::Manual) return false;
		if (player == NULL_ENTITY) {
			if (row->Loaded == loaded) return true;
			StreamingRegion updated = *row;
			updated.Loaded = loaded;
			store.Set(region, updated);
			return true;
		}
		if (!store.IsA(player, PlayerClass())) return false;
		if (row->Number == 0) (void)NumberRegions(store);
		const uint32_t number = store.Get<StreamingRegion>(region)->Number;
		const auto *held = store.Get<RegionGrants>(player);
		RegionGrants grants = held == nullptr ? RegionGrants{} : *held;
		const auto at = std::find(grants.Numbers.begin(), grants.Numbers.end(), number);
		const bool granted = number != 0 && at != grants.Numbers.end();
		if (number == 0) return false;
		if (granted == loaded) return true;
		if (granted) {
			*at = 0;
		} else {
			const auto free = std::find(grants.Numbers.begin(), grants.Numbers.end(), 0u);
			if (free == grants.Numbers.end()) return false;
			*free = number;
		}
		store.Set(player, grants);
		return true;
	}

	ecs::ClassId StreamingRegionClass() {
		static const ecs::ClassId region = [] {
			using ecs::Classes;
			ecs::EnumTable::Register("StreamingRegionShape", REGION_SHAPES);
			ecs::EnumTable::Register("StreamingRegionLoad", REGION_LOADS);
			const ecs::ClassId id = Classes::Register(
				"StreamingRegion",
				Classes::Find(core::Name("PVInstance")),
				std::array{ecs::Components::Of<Bounds>(), ecs::Components::Of<StreamingRegion>()}
			);
			Classes::Default(id, Bounds{{16.0f, 16.0f, 16.0f}});
			using Region = StreamingRegion;
			Classes::Computed(id, RegionSizeProperty());
			ecs::PropertyDescriptor shape = RegionChoice<&Region::Shape, REGION_SHAPES>("Shape");
			shape.EnumName = core::Name("StreamingRegionShape");
			Classes::Computed(id, shape);
			ecs::PropertyDescriptor load = RegionChoice<&Region::Load, REGION_LOADS>("Load");
			load.EnumName = core::Name("StreamingRegionLoad");
			Classes::Computed(id, load);
			Classes::Property<&Region::Group>(id, "Group");
			Classes::Property<&Region::Simulate>(id, "Simulate");
			Classes::Property<&Region::Enabled>(id, "Enabled");
			Classes::Property<&Region::Loaded>(id, "Loaded");
			Classes::ClampedProperty<&Region::EntryMargin, 0.0f, 1'000.0f>(id, "EntryMargin");
			// For a file that keeps properties. A script has the instance.
			ecs::PropertyDescriptor number = RegionField<
				int32_t,
				[](const Region &row) { return static_cast<int32_t>(row.Number); },
				[](Region &row, const int32_t &value) {
					// Written with only `<`: GCC 13 ends this template argument list at a `>`.
					if (value < 0 || static_cast<int32_t>(world::cell_limits::REGION_NUMBER) < value)
						return false;
					row.Number = static_cast<uint32_t>(value);
					return true;
				}>("Number", ecs::PropertyType::Int32);
			number.Scriptable = false;
			Classes::Computed(id, number);
			TagDeclaredProperties(id, core::Name("Streaming"));
			Classes::Document(id, STREAMING_REGION_PROPERTY_DOCS);
			return id;
		}();
		return region;
	}

	void RegisterStreamingRegionComponents() {
		ecs::Components::Register<StreamingRegion>("scene.StreamingRegion", WriteRegions, ReadRegions);
		ecs::Components::Register<RegionGrants>("scene.RegionGrants");
		ecs::Components::Register<RegionPasses>("scene.RegionPasses");
		ecs::Components::Register<RegionVisits>("scene.RegionVisits", WriteVisits, ReadVisits);
	}
}

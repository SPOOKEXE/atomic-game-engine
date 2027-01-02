// See `StreamingMethods.hpp`.

#include "StreamingMethods.hpp"

#include "ArgumentScratch.hpp"

#include <engine/core/types/AABB.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/CellSpace.hpp>
#include <engine/world/CellState.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		using ecs::Entity;

		ScriptValue StreamingNumber(double number) {
			ScriptValue value(ValueTag::Number);
			value.Number = number;
			return value;
		}

		ScriptValue StreamingFlag(bool on) {
			ScriptValue value(on ? ValueTag::True : ValueTag::False);
			value.Boolean = on;
			return value;
		}

		ScriptValue StreamingText(std::string_view text) {
			ScriptValue value(ValueTag::String);
			value.Text = text;
			return value;
		}

		core::Vector3 ReadPlace(ScriptCall &call, size_t index, const char *method) {
			ecs::AttributeValue &value = ArgumentScratch();
			call.ReadAttribute(index, value);
			if (value.Type != ecs::PropertyType::Vector3 || !std::isfinite(value.Vector3.X) ||
				!std::isfinite(value.Vector3.Y) || !std::isfinite(value.Vector3.Z))
				call.Raise((std::string(method) + " needs a finite Vector3").c_str());
			return value.Vector3;
		}

		// Half a region's size, checked against what a lease may reach.
		core::Vector3 ReadHalfExtent(ScriptCall &call, size_t index, const char *method) {
			const core::Vector3 half = ReadPlace(call, index, method) * 0.5f;
			for (const float edge : {half.X, half.Y, half.Z})
				if (edge < 0.0f || edge > scene::MAXIMUM_LEASE_HALF_EXTENT)
					call.Raise((std::string(method) + " needs a size from 0 to 8192 on each axis").c_str());
			return half;
		}

		// Method names are found on every instance, so each body checks its own.
		void RequireStreamingService(ScriptCall &call, const char *method) {
			if (!call.World().IsA(call.Subject(), ecs::Classes::Find(core::Name("WorldStreamingService"))))
				call.Raise((std::string(method) + " is a WorldStreamingService method").c_str());
		}

		// Whether this host may act for players. Elsewhere a script speaks for
		// the local player and nobody else.
		bool IsAuthority(ScriptCall &call) {
			return call.Role().Server && !call.World().AdoptOnly();
		}

		scene::CellRing RingOf(const ecs::Store &store, const world::CellCoordinate &cell) {
			const auto *activities = store.Resource<scene::CellActivities>();
			const scene::CellActivity *activity = activities == nullptr ? nullptr : activities->Find(cell);
			return activity == nullptr ? scene::CellRing::Running : activity->Ring;
		}

		// What a cell is doing here. The world's own host holds every cell, so
		// one its streamer has never touched is there unless it was put away.
		world::CellState StateHere(
			const ecs::Store &store, const world::CellCoordinate &cell, const scene::CellResidency *residency
		) {
			if (RingOf(store, cell) == scene::CellRing::Stored) return world::CellState::Absent;
			if (residency != nullptr && residency->Life.Revision != 0) return residency->Life.State;
			return store.AdoptOnly() ? world::CellState::Absent : world::CellState::Active;
		}

		template <class Body> void EachCell(const ecs::Store &store, Body &&body) {
			const Entity service = scene::WorldStreamingServiceOf(store);
			if (service == ecs::NULL_ENTITY) return;
			store.EachChild(service, [&](Entity row) {
				if (const auto *cell = store.Get<scene::StreamingCellDeclaration>(row)) body(row, *cell);
			});
		}

		void GetCellName(ScriptCall &call) {
			RequireStreamingService(call, "GetCellName");
			const core::Vector3 place = ReadPlace(call, 0, "GetCellName");
			const auto cell = scene::StreamingSpaceOf(call.World()).OwnerOf(place);
			const std::string name =
				cell ? world::CellNameOf(scene::StreamedPlaceOf(call.World()), *cell) : std::string();
			if (name.empty())
				call.ReturnNil();
			else
				call.ReturnString(name);
		}

		void GetCellsInRegion(ScriptCall &call) {
			RequireStreamingService(call, "GetCellsInRegion");
			const core::Vector3 centre = ReadPlace(call, 0, "GetCellsInRegion");
			const core::Vector3 half = ReadHalfExtent(call, 1, "GetCellsInRegion");
			const ecs::Store &store = call.World();
			const world::CellSpace space = scene::StreamingSpaceOf(store);
			const core::AABB box(centre - half, centre + half);
			const world::CellSpan span = space.Grid().ClampedSpanOf(box);
			std::vector<std::string> names;
			EachCell(store, [&](Entity, const scene::StreamingCellDeclaration &cell) {
				const world::CellSpan &reach = cell.Reach;
				if (world::IsGroup(cell.Coordinate)) {
					const world::CellGroup *group = space.GroupOf(cell.Coordinate);
					if (group == nullptr || !group->Volume.Touches(box)) return;
					names.push_back(world::CellNameOf(scene::StreamedPlaceOf(store), cell.Coordinate));
					return;
				}
				if (span.Minimum.X <= reach.Maximum.X && span.Maximum.X >= reach.Minimum.X &&
					span.Minimum.Y <= reach.Maximum.Y && span.Maximum.Y >= reach.Minimum.Y &&
					span.Minimum.Z <= reach.Maximum.Z && span.Maximum.Z >= reach.Minimum.Z)
					names.push_back(world::CellNameOf(scene::StreamedPlaceOf(store), cell.Coordinate));
			});
			std::sort(names.begin(), names.end());
			const std::vector<std::string_view> views(names.begin(), names.end());
			call.ReturnStrings(views);
		}

		void GetCellInfo(ScriptCall &call) {
			RequireStreamingService(call, "GetCellInfo");
			const std::string name = call.AsString(0);
			const ecs::Store &store = call.World();
			const auto parsed = world::ParseCellName(name);
			Entity row = ecs::NULL_ENTITY;
			if (parsed && parsed->World == scene::StreamedPlaceOf(store))
				EachCell(store, [&](Entity at, const scene::StreamingCellDeclaration &cell) {
					if (cell.Coordinate == parsed->Coordinate) row = at;
				});
			if (row == ecs::NULL_ENTITY) {
				call.ReturnNil();
				return;
			}
			const auto &cell = *store.Get<scene::StreamingCellDeclaration>(row);
			const auto *held = store.Get<scene::CellResidency>(row);
			const scene::CellResidency residency = held == nullptr ? scene::CellResidency{} : *held;
			ScriptValue record(ValueTag::Map);
			record.Entries = {
				{"Name", StreamingText(name)},
				{"State", StreamingText(world::Describe(StateHere(store, cell.Coordinate, held)))},
				{"Policy", StreamingText(world::Describe(cell.Policy))},
				{"Simulation", StreamingText(scene::Describe(RingOf(store, cell.Coordinate)))},
				{"Revision", StreamingNumber(static_cast<double>(residency.Life.Revision))},
				{"Wanted", StreamingFlag(residency.Demand != 0)},
				{"Priority", StreamingText(world::Describe(residency.Class))},
				{"Failure", StreamingText(world::Describe(residency.Failure))},
				{"Attempts", StreamingNumber(residency.Attempts)},
				{"Distance", StreamingNumber(residency.Distance)},
				{"Bytes", StreamingNumber(static_cast<double>(residency.Bytes))},
				{"Instances", StreamingNumber(residency.Entities)},
			};
			call.ReturnValue(record);
		}

		// The classes a server script may ask with. The rest belong to a viewer
		// that can see or hear the cell.
		bool ReadPriority(std::string_view text, world::CellPriority &out) {
			for (const auto priority :
				 {world::CellPriority::Gameplay,
				  world::CellPriority::Travel,
				  world::CellPriority::Speculative})
				if (text == world::Describe(priority)) {
					out = priority;
					return true;
				}
			return false;
		}

		void RequestRegion(ScriptCall &call) {
			RequireStreamingService(call, "RequestRegion");
			ecs::Store &store = call.World();
			scene::StreamingLease lease;
			lease.Centre = ReadPlace(call, 0, "RequestRegion");
			lease.HalfExtent = ReadHalfExtent(call, 1, "RequestRegion");
			const double seconds = call.AsNumber(2);
			if (!(seconds > 0.0) || seconds > scene::MAXIMUM_LEASE_SECONDS)
				call.Raise("RequestRegion needs more than 0 and at most 600 seconds");

			const bool authority = IsAuthority(call);
			if (call.Arguments() > 3 && !call.IsNil(3)) {
				std::vector<std::string> fields;
				call.ReadFieldNames(3, fields);
				for (const std::string &field : fields) {
					bool read = true;
					if (field == "Purpose") {
						read = call.ReadFieldProperty(3, field, ecs::PropertyType::Name, {}, &lease.Purpose);
					} else if (field == "Player" || field == "Priority") {
						if (!authority)
							call.Raise(("RequestRegion: '" + field + "' is the server's to set").c_str());
						if (field == "Player") {
							read = call.ReadFieldProperty(
								3, field, ecs::PropertyType::Reference, {}, &lease.Owner
							);
							if (read && !store.IsA(lease.Owner, ecs::Classes::Find(core::Name("Player"))))
								call.Raise("RequestRegion: Player is not a Player");
						} else {
							core::Name priority;
							read = call.ReadFieldProperty(3, field, ecs::PropertyType::Name, {}, &priority);
							if (read && !ReadPriority(priority.Text(), lease.Class))
								call.Raise("RequestRegion: Priority is gameplay, travel or speculative");
						}
					} else {
						call.Raise(("RequestRegion: unknown option '" + field + "'").c_str());
					}
					if (!read)
						call.Raise(("RequestRegion: option '" + field + "' has the wrong type").c_str());
				}
			}
			lease.Needs = authority ? world::CellNeed::Replication | world::CellNeed::Presentation
									: world::CellNeed::Presentation;
			const uint32_t id = scene::TakeStreamingLease(store, lease, static_cast<float>(seconds));
			if (id == 0)
				call.ReturnNil();
			else
				call.ReturnNumber(id);
		}

		void ReleaseRegion(ScriptCall &call) {
			RequireStreamingService(call, "ReleaseRegion");
			const double id = call.AsNumber(0);
			bool released = false;
			if (id >= 1.0 && id <= 4'294'967'295.0 && std::floor(id) == id) {
				ecs::Store &store = call.World();
				const auto *held = store.Resource<scene::StreamingLeases>();
				const auto lease = static_cast<uint32_t>(id);
				// The world's scripts share its leases, whoever each is for.
				Entity owner = ecs::NULL_ENTITY;
				if (held != nullptr)
					for (const scene::StreamingLease &other : held->Leases)
						if (other.Id == lease) owner = other.Owner;
				released = scene::ReleaseStreamingLease(store, lease, owner);
			}
			call.ReturnBoolean(released);
		}

		void GetStreamingStatistics(ScriptCall &call) {
			RequireStreamingService(call, "GetStreamingStatistics");
			const ecs::Store &store = call.World();
			size_t declared = 0;
			size_t active = 0;
			size_t wanted = 0;
			size_t failed = 0;
			double bytes = 0.0;
			EachCell(store, [&](Entity row, const scene::StreamingCellDeclaration &cell) {
				const auto *held = store.Get<scene::CellResidency>(row);
				const world::CellState state = StateHere(store, cell.Coordinate, held);
				declared++;
				active += state == world::CellState::Active || state == world::CellState::Cooling;
				failed += state == world::CellState::Failed;
				if (held == nullptr) return;
				wanted += held->Demand != 0;
				bytes += static_cast<double>(held->Bytes);
			});
			size_t resting = 0, stored = 0;
			if (const auto *activities = store.Resource<scene::CellActivities>()) {
				for (const scene::CellActivity &cell : activities->Cells) {
					resting += cell.Ring == scene::CellRing::Resting;
					stored += cell.Ring == scene::CellRing::Stored;
				}
			}
			const auto *events = store.Resource<scene::StreamingEvents>();
			const auto *leases = store.Resource<scene::StreamingLeases>();
			ScriptValue record(ValueTag::Map);
			record.Entries = {
				{"Enabled", StreamingFlag(scene::StreamingSettingsOf(store).Enabled)},
				{"Declared", StreamingNumber(static_cast<double>(declared))},
				{"Active", StreamingNumber(static_cast<double>(active))},
				{"Wanted", StreamingNumber(static_cast<double>(wanted))},
				{"Failed", StreamingNumber(static_cast<double>(failed))},
				{"Bytes", StreamingNumber(bytes)},
				{"Resting", StreamingNumber(static_cast<double>(resting))},
				{"Stored", StreamingNumber(static_cast<double>(stored))},
				{"Leases",
				 StreamingNumber(leases == nullptr ? 0.0 : static_cast<double>(leases->Leases.size()))},
				{"UnderPressure", StreamingFlag(events != nullptr && events->UnderPressure)},
			};
			call.ReturnValue(record);
		}

		// The regions that count. Numbers those a script has only just made, where
		// this host may.
		scene::StreamingRegions RegionsNow(ScriptCall &call) {
			if (IsAuthority(call)) (void)scene::NumberRegions(call.World());
			return scene::StreamingRegionsOf(call.World());
		}

		void KeepLoaded(ScriptCall &call) {
			RequireStreamingService(call, "KeepLoaded");
			if (!IsAuthority(call)) call.Raise("KeepLoaded is the server's to call");
			ecs::Store &store = call.World();
			const core::Vector3 centre = ReadPlace(call, 0, "KeepLoaded");
			ecs::AttributeValue extent;
			call.ReadAttribute(1, extent);
			scene::StreamingRegion settings;
			core::Vector3 half;
			if (extent.Type == ecs::PropertyType::Vector3) {
				half = extent.Vector3 * 0.5f;
			} else {
				const float radius = static_cast<float>(call.AsNumber(1));
				half = {radius, radius, radius};
				settings.Shape = scene::RegionShape::Ball;
			}
			if (!world::CellVolume{core::CFrame(centre), half}.IsValid())
				call.Raise("KeepLoaded needs a radius up to 4096, or a size up to 8192 on each axis");
			if (RegionsNow(call).Rows.size() >= world::cell_limits::REGIONS)
				call.Raise("KeepLoaded: this world has the 256 regions it may have");
			const Entity region = store.CreateInstance(scene::StreamingRegionClass(), "KeepLoaded");
			if (region == ecs::NULL_ENTITY) call.Raise("KeepLoaded: this world takes no more instances");
			store.GetMutable<scene::Transform>(region)->Frame = core::CFrame(centre);
			store.Set(region, scene::Bounds{half});
			store.Set(region, settings);
			if (!store.SetParent(region, scene::WorkspaceOf(store))) {
				store.DestroyInstance(region);
				call.Raise("KeepLoaded: this world has no Workspace");
			}
			(void)scene::NumberRegions(store);
			call.ReturnInstance(region);
		}

		void GetRegions(ScriptCall &call) {
			RequireStreamingService(call, "GetRegions");
			std::vector<Entity> found;
			for (const scene::StreamingRegions::Row &row : RegionsNow(call).Rows)
				found.push_back(row.Instance);
			call.ReturnInstances(found);
		}

		void GetRegionAt(ScriptCall &call) {
			RequireStreamingService(call, "GetRegionAt");
			const core::Vector3 place = ReadPlace(call, 0, "GetRegionAt");
			const scene::StreamingRegions regions = RegionsNow(call);
			const auto owner = regions.Space.OwnerOf(place);
			const auto *region = owner ? regions.Of(*owner) : nullptr;
			if (region == nullptr)
				call.ReturnNil();
			else
				call.ReturnInstance(region->Instance);
		}

		// The region a method is about.
		Entity ReadRegion(ScriptCall &call, const char *method) {
			const Entity region = call.AsInstance(0);
			if (!call.World().Has<scene::StreamingRegion>(region))
				call.Raise((std::string(method) + " needs a StreamingRegion").c_str());
			return region;
		}

		// The player a method is for, or null when it was left out.
		Entity ReadRegionPlayer(ScriptCall &call, const char *method) {
			if (call.Arguments() < 2 || call.IsNil(1)) return ecs::NULL_ENTITY;
			const Entity player = call.AsInstance(1);
			if (!call.World().IsA(player, ecs::Classes::Find(core::Name("Player"))))
				call.Raise((std::string(method) + " needs a Player, or nothing for everybody").c_str());
			return player;
		}

		void IsRegionReady(ScriptCall &call) {
			RequireStreamingService(call, "IsRegionReady");
			const Entity region = ReadRegion(call, "IsRegionReady");
			Entity player = ReadRegionPlayer(call, "IsRegionReady");
			if (!IsAuthority(call)) {
				const auto *local = call.World().Resource<scene::LocalPlayer>();
				player = local == nullptr ? ecs::NULL_ENTITY : local->Instance;
			}
			const scene::StreamingRegions regions = RegionsNow(call);
			bool ready = false;
			for (const scene::StreamingRegions::Row &row : regions.Rows)
				if (row.Instance == region) ready = scene::IsRegionOpen(call.World(), row, player);
			call.ReturnBoolean(ready);
		}

		void LoadManualRegion(ScriptCall &call, const char *method, bool loaded) {
			RequireStreamingService(call, method);
			const std::string named(method);
			if (!IsAuthority(call)) call.Raise((named + " is the server's to call").c_str());
			const Entity region = ReadRegion(call, method);
			const Entity player = ReadRegionPlayer(call, method);
			if (call.World().Get<scene::StreamingRegion>(region)->Load != scene::RegionLoad::Manual)
				call.Raise((named + " needs a region whose Load is Manual").c_str());
			if (!scene::SetRegionLoaded(call.World(), region, player, loaded))
				call.Raise((named + ": one player has at most 16 regions loaded for them alone").c_str());
		}

		void LoadRegion(ScriptCall &call) {
			LoadManualRegion(call, "LoadRegion", true);
		}

		void UnloadRegion(ScriptCall &call) {
			LoadManualRegion(call, "UnloadRegion", false);
		}

		ScriptValue AbsoluteRecord(const world::WorldPoint &point) {
			ScriptValue record(ValueTag::Map);
			record.Entries = {
				{"X", StreamingNumber(point.X)},
				{"Y", StreamingNumber(point.Y)},
				{"Z", StreamingNumber(point.Z)},
			};
			return record;
		}

		void GetOrigin(ScriptCall &call) {
			RequireStreamingService(call, "GetOrigin");
			call.ReturnValue(AbsoluteRecord(world::WorldPointOf(call.World(), {})));
		}

		void ToAbsolute(ScriptCall &call) {
			RequireStreamingService(call, "ToAbsolute");
			call.ReturnValue(
				AbsoluteRecord(world::WorldPointOf(call.World(), ReadPlace(call, 0, "ToAbsolute")))
			);
		}

		void FromAbsolute(ScriptCall &call) {
			RequireStreamingService(call, "FromAbsolute");
			std::vector<std::string> fields;
			if (call.Arguments() > 0 && !call.IsNil(0)) call.ReadFieldNames(0, fields);
			world::WorldPoint point;
			for (const auto &[name, axis] :
				 {std::pair{"X", &point.X}, std::pair{"Y", &point.Y}, std::pair{"Z", &point.Z}})
				if (std::find(fields.begin(), fields.end(), name) == fields.end() ||
					!call.ReadFieldProperty(0, name, ecs::PropertyType::Double, {}, axis))
					call.Raise("FromAbsolute needs a table of the numbers X, Y and Z");
			const core::Vector3 place = world::LocalPositionOf(call.World(), point);
			if (!std::isfinite(place.X) || !std::isfinite(place.Y) || !std::isfinite(place.Z))
				call.Raise("FromAbsolute needs finite numbers");
			call.ReturnVector3(place);
		}
	}

	std::span<const InstanceMethod> StreamingInstanceMethods() {
		static constexpr InstanceMethod METHODS[] = {
			{"GetCellName", GetCellName},
			{"GetCellsInRegion", GetCellsInRegion},
			{"GetCellInfo", GetCellInfo},
			{"RequestRegion", RequestRegion},
			{"ReleaseRegion", ReleaseRegion},
			{"GetStreamingStatistics", GetStreamingStatistics},
			{"KeepLoaded", KeepLoaded},
			{"GetRegions", GetRegions},
			{"GetRegionAt", GetRegionAt},
			{"IsRegionReady", IsRegionReady},
			{"LoadRegion", LoadRegion},
			{"UnloadRegion", UnloadRegion},
			{"GetOrigin", GetOrigin},
			{"ToAbsolute", ToAbsolute},
			{"FromAbsolute", FromAbsolute},
		};
		return METHODS;
	}
}

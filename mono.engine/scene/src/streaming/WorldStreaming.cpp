#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Teams.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace engine::scene {

	namespace {
		float StreamingClamp(float value, float low, float high, float fallback) {
			return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
		}
	}

	ecs::Entity WorldStreamingServiceOf(const ecs::Store &store) {
		static const ecs::ClassId service = ecs::Classes::Find(core::Name("WorldStreamingService"));
		return service.IsValid() ? ServiceOf(store, service) : ecs::NULL_ENTITY;
	}

	StreamingSettings StreamingSettingsOf(const ecs::Store &store) {
		const StreamingSettings defaults;
		const auto *row = store.Get<StreamingSettings>(WorldStreamingServiceOf(store));
		if (row == nullptr) return defaults;
		StreamingSettings settings = *row;
		using namespace world::cell_limits;
		const auto edge = [](float value, float fallback) {
			return StreamingClamp(value, MINIMUM_EDGE, MAXIMUM_EDGE, fallback);
		};
		settings.CellSize = {
			edge(settings.CellSize.X, defaults.CellSize.X),
			edge(settings.CellSize.Y, defaults.CellSize.Y),
			edge(settings.CellSize.Z, defaults.CellSize.Z)
		};
		settings.NearRange = StreamingClamp(settings.NearRange, 0.0f, RANGE, defaults.NearRange);
		settings.StreamingRange =
			StreamingClamp(settings.StreamingRange, 0.0f, RANGE, defaults.StreamingRange);
		settings.LeaveRange =
			StreamingClamp(settings.LeaveRange, settings.StreamingRange, RANGE, settings.StreamingRange);
		settings.SimulationRange =
			StreamingClamp(settings.SimulationRange, 0.0f, RANGE, defaults.SimulationRange);
		settings.AudioRange = StreamingClamp(settings.AudioRange, 0.0f, RANGE, defaults.AudioRange);
		settings.OriginDistance =
			StreamingClamp(settings.OriginDistance, 0.0f, RANGE, defaults.OriginDistance);
		settings.LookaheadSeconds =
			StreamingClamp(settings.LookaheadSeconds, 0.0f, 10.0f, defaults.LookaheadSeconds);
		settings.GraceSeconds = StreamingClamp(settings.GraceSeconds, 0.0f, 600.0f, defaults.GraceSeconds);
		settings.PlaceholderFade =
			StreamingClamp(settings.PlaceholderFade, 0.0f, 10.0f, defaults.PlaceholderFade);
		settings.FarPlaceholderRange =
			StreamingClamp(settings.FarPlaceholderRange, 0.0f, RANGE, defaults.FarPlaceholderRange);
		settings.MaximumActiveCells =
			std::clamp(settings.MaximumActiveCells, 1, static_cast<int32_t>(CELLS_PER_WORLD));
		settings.ActivationsPerTick = std::clamp(settings.ActivationsPerTick, 1, 1'024);
		settings.MemoryBudgetMegabytes = std::clamp(settings.MemoryBudgetMegabytes, 1, 65'536);
		settings.StagingBudgetMegabytes = std::clamp(settings.StagingBudgetMegabytes, 1, 1'024);
		return settings;
	}

	std::string_view StreamedPlaceOf(const ecs::Store &store) {
		if (const auto *row = store.Get<StreamingSettings>(WorldStreamingServiceOf(store));
			row != nullptr && row->Place.IsValid())
			return row->Place.Text();
		const auto *replica = store.Resource<world::Replica>();
		return replica != nullptr && replica->Active && replica->Of.IsValid() ? replica->Of.Text()
																			  : store.Name();
	}

	void SetStreamedPlace(ecs::Store &store, core::Name place) {
		const ecs::Entity service = WorldStreamingServiceOf(store);
		const auto *row = store.Get<StreamingSettings>(service);
		if (row == nullptr || row->Place == place) return;
		StreamingSettings named = *row;
		named.Place = place;
		store.Set(service, named);
	}

	world::CellGrid StreamingGridOf(const ecs::Store &store) {
		world::CellGrid grid{StreamingSettingsOf(store).CellSize};
		const world::WorldPoint origin = world::WorldPointOf(store, {});
		grid.Origin = {origin.X, origin.Y, origin.Z};
		return grid;
	}

	uint64_t StreamingDeclarationVersion(const ecs::Store &store) {
		// Mutation versions, so a write through a property, a snapshot and a
		// removed row are all seen without observing a column.
		uint64_t version = store.ComponentMutationVersion(ecs::Components::Of<StreamingCellDeclaration>());
		version = version * 0x9E3779B97F4A7C15ull +
				  store.ComponentMutationVersion(ecs::Components::Of<StreamingSettings>());
		// The grid is counted from the origin, so a move is another version.
		for (const int64_t steps : world::WorldOriginOf(store).Steps)
			version = version * 0x9E3779B97F4A7C15ull + static_cast<uint64_t>(steps);
		return version * 0x9E3779B97F4A7C15ull + store.Identity();
	}

	void BuildStreamingIndex(const ecs::Store &store, StreamingIndex &out) {
		out = {};
		out.Grid = StreamingGridOf(store);
		const ecs::Entity service = WorldStreamingServiceOf(store);
		if (service == ecs::NULL_ENTITY) return;

		const std::string_view place = StreamedPlaceOf(store);
		struct Row {
			std::string Name;
			ecs::Entity Entity;
			const StreamingCellDeclaration *Cell = nullptr;
		};
		std::vector<Row> rows;
		store.EachChild(service, [&](ecs::Entity child) {
			const auto *cell = store.Get<StreamingCellDeclaration>(child);
			if (cell == nullptr) return;
			std::string name = world::CellNameOf(place, cell->Coordinate);
			if (name.empty() || rows.size() >= world::cell_limits::CELLS_PER_WORLD) {
				out.Refused++;
				return;
			}
			rows.push_back({std::move(name), child, cell});
		});
		std::sort(rows.begin(), rows.end(), [](const Row &left, const Row &right) {
			return left.Name != right.Name ? left.Name < right.Name : left.Entity.Id < right.Entity.Id;
		});

		std::vector<world::CellCoordinate> coordinates;
		for (Row &row : rows) {
			if (!out.Names.empty() && out.Names.back() == row.Name) {
				out.Refused++;
				continue;
			}
			const auto position = static_cast<uint32_t>(out.Rows.size());
			const world::CellCoordinate at = row.Cell->Coordinate;
			const world::CellSpan &reach = row.Cell->Reach;
			const float bias = StreamingClamp(row.Cell->PriorityBias, -1'000.0f, 1'000.0f, 0.0f);
			out.Rows.push_back(row.Entity);
			out.Names.push_back(std::move(row.Name));
			out.Cells.push_back({at, row.Cell->Policy, bias});
			coordinates.push_back(at);
			if (reach.Contains(at) && reach != world::CellSpan{at, at} && world::IsValid(reach.Minimum) &&
				world::IsValid(reach.Maximum))
				out.Reaches.push_back({position, reach});
		}
		(void)out.ByCoordinate.Build(coordinates);
	}

	void AppendViewerInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		bool preview,
		std::vector<world::InterestSource> &out,
		PortalClosure *portals
	) {
		using world::CellNeed;
		const ActiveCamera *active = store.Resource<ActiveCamera>();
		const Transform *eye = active == nullptr ? nullptr : store.Get<Transform>(active->Entity);
		if (eye != nullptr) {
			const Camera *lens = store.Get<Camera>(active->Entity);
			world::InterestSource camera;
			camera.Name = core::Name(preview ? "preview" : "camera");
			camera.Kind = preview ? world::InterestKind::StudioPreview : world::InterestKind::Camera;
			camera.Needs = CellNeed::Presentation;
			camera.Class = preview ? world::CellPriority::Speculative : world::CellPriority::CameraVisible;
			camera.Position = eye->Frame.Position;
			if (const auto *before = store.Get<PreviousTransform>(active->Entity)) {
				const float step = store.Time().Delta;
				if (step > 0.0f)
					camera.Velocity = (eye->Frame.Position - before->Frame.Position) * (1.0f / step);
			}
			camera.HorizonSeconds = settings.LookaheadSeconds;
			camera.NearRange = settings.NearRange;
			camera.EnterRange = settings.StreamingRange;
			camera.LeaveRange = settings.LeaveRange;
			camera.Forward = eye->Frame.LookVector();
			if (lens != nullptr) {
				// The cone that holds every corner of the view.
				const float vertical = std::tan(std::clamp(lens->FieldOfViewRadians, 0.01f, 3.0f) * 0.5f);
				const float horizontal = vertical * StreamingClamp(active->AspectRatio, 0.01f, 100.0f, 1.0f);
				camera.ConeCosine = 1.0f / std::sqrt(1.0f + vertical * vertical + horizontal * horizontal);
			}
			const size_t first = out.size();
			out.push_back(camera);

			world::InterestSource ears;
			ears.Name = core::Name("listener");
			ears.Kind = world::InterestKind::Audio;
			ears.Needs = CellNeed::Audio;
			ears.Class = world::CellPriority::Audible;
			ears.Position = eye->Frame.Position;
			ears.EnterRange = settings.AudioRange;
			ears.LeaveRange = settings.AudioRange * 1.25f;
			if (!preview) out.push_back(ears);
			AppendPortalInterest(store, settings, first, out, portals);
		}
		if (const LocalPlayer *local = store.Resource<LocalPlayer>())
			AppendCharacterInterest(store, settings, local->Instance, out, portals);
	}

	void AppendCharacterInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		ecs::Entity player,
		std::vector<world::InterestSource> &out,
		PortalClosure *portals
	) {
		if (!store.Alive(player)) return;
		const auto *rig = store.Get<Character>(CharacterOf(store, player));
		if (rig == nullptr) return;
		const Transform *placed = store.Get<Transform>(rig->Root);
		if (placed == nullptr) return;

		world::InterestSource body;
		body.Name = store.InstanceNameOf(player);
		body.Kind = world::InterestKind::Character;
		body.Needs =
			world::CellNeed::Replication | world::CellNeed::Collision | world::CellNeed::Presentation;
		body.Class = world::CellPriority::Gameplay;
		body.Position = placed->Frame.Position;
		if (const Motion *motion = store.Get<Motion>(rig->Root)) body.Velocity = motion->Linear;
		body.HorizonSeconds = settings.LookaheadSeconds;
		body.NearRange = settings.NearRange;
		body.EnterRange = settings.StreamingRange;
		body.LeaveRange = settings.LeaveRange;
		out.push_back(body);
		AppendPortalInterest(store, settings, out.size() - 1, out, portals);
	}

	void AppendSpawnInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		ecs::Entity player,
		std::vector<world::InterestSource> &out
	) {
		world::InterestSource spawn;
		spawn.Name = store.InstanceNameOf(player);
		spawn.Kind = world::InterestKind::Character;
		spawn.Needs = world::CellNeed::Replication;
		spawn.Class = world::CellPriority::JoinCritical;
		spawn.Position = FindSpawn(store, player).Position;
		spawn.NearRange = settings.NearRange;
		spawn.EnterRange = settings.StreamingRange;
		spawn.LeaveRange = settings.LeaveRange;
		out.push_back(spawn);
	}
}

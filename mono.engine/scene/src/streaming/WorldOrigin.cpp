#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace engine::scene {

	using world::WorldOrigin;
	using world::WorldPoint;

	namespace {
		void Move(core::Vector3 &position, const core::Vector3 &delta) {
			position = position + delta;
		}

		// The scene's own world-space state: every placement, where each was
		// when the tick began, attachments pinned to nothing, and leases.
		void ShiftScene(ecs::Store &store, const core::Vector3 &delta) {
			store.Each<Transform>([&](ecs::Entity, Transform &placement) {
				Move(placement.Frame.Position, delta);
			});
			store.MarkAllChanged<Transform>();
			store.Each<PreviousTransform>([&](ecs::Entity, PreviousTransform &previous) {
				Move(previous.Frame.Position, delta);
			});
			std::vector<std::pair<ecs::Entity, Attachment>> attachments;
			store.Each<const Attachment>([&](ecs::Entity entity, const Attachment &point) {
				Attachment moved = point;
				Move(moved.WorldFrame.Position, delta);
				// On nothing, its own frame is in world space.
				const ecs::Entity parent = store.ParentOf(entity);
				if (parent == ecs::NULL_ENTITY || !store.Has<Transform>(parent))
					Move(moved.Frame.Position, delta);
				attachments.emplace_back(entity, moved);
			});
			for (const auto &[entity, point] : attachments)
				store.Set(entity, point);
			if (auto *leases = store.ResourceMutable<StreamingLeases>())
				for (StreamingLease &lease : leases->Leases)
					Move(lease.Centre, delta);
		}

		// Where the origin should follow, and how far apart the points it
		// follows are. Nothing when there is nothing to follow.
		std::optional<std::pair<WorldPoint, double>>
		ReferenceOf(const ecs::Store &store, const WorldOrigin &origin) {
			std::vector<WorldPoint> points;
			if (const auto *leases = store.Resource<StreamingLeases>())
				for (const StreamingLease &lease : leases->Leases)
					points.push_back(world::WorldPointOf(origin, lease.Centre));
			if (points.empty())
				if (const auto *active = store.Resource<ActiveCamera>())
					if (const auto *placement = store.Get<Transform>(active->Entity))
						points.push_back(world::WorldPointOf(origin, placement->Frame.Position));
			if (points.empty()) return std::nullopt;
			WorldPoint centre;
			for (const WorldPoint &point : points) {
				centre.X += point.X;
				centre.Y += point.Y;
				centre.Z += point.Z;
			}
			const double count = static_cast<double>(points.size());
			centre = {centre.X / count, centre.Y / count, centre.Z / count};
			double spread = 0.0;
			for (const WorldPoint &point : points)
				spread = std::max(
					spread,
					std::max(
						{std::abs(point.X - centre.X),
						 std::abs(point.Y - centre.Y),
						 std::abs(point.Z - centre.Z)}
					)
				);
			return std::pair{centre, spread};
		}
	}

	bool FollowWorldOrigin(ecs::Store &store) {
		if (const auto *replica = store.Resource<world::Replica>(); replica != nullptr && replica->Active)
			return false;
		auto *held = store.ResourceMutable<WorldOrigin>();
		if (held == nullptr || held->RebaseDistance == 0.0f || !world::IsValid(*held)) return false;
		const auto reference = ReferenceOf(store, *held);
		if (!reference) return false;
		const auto &[centre, spread] = *reference;
		if (static_cast<float>(spread) != held->Spread) held->Spread = static_cast<float>(spread);
		if (spread > held->RebaseDistance) return false;

		const WorldPoint at = world::WorldPointOf(*held, {});
		const double distance =
			std::max({std::abs(centre.X - at.X), std::abs(centre.Y - at.Y), std::abs(centre.Z - at.Z)});
		if (!std::isfinite(distance) || distance <= held->RebaseDistance) return false;

		// To the step nearest the reference, one bounded move at a time.
		const auto stepsTo = [&](double metres, int64_t from) {
			const double nearest = std::round(metres / static_cast<double>(held->Step));
			const double bounded = std::clamp(
				nearest - static_cast<double>(from),
				static_cast<double>(-world::MAXIMUM_SHIFT_STEPS),
				static_cast<double>(world::MAXIMUM_SHIFT_STEPS)
			);
			return static_cast<int64_t>(bounded);
		};
		const std::array<int64_t, 3> steps{
			stepsTo(centre.X, held->Steps[0]),
			stepsTo(centre.Y, held->Steps[1]),
			stepsTo(centre.Z, held->Steps[2])
		};
		return world::ShiftWorldOrigin(store, steps) && steps != std::array<int64_t, 3>{};
	}

	void RegisterWorldOriginSystem(ecs::Scheduler &scheduler) {
		// Ahead of the cells and of physics, so the whole tick reads one origin.
		scheduler.Add(
			"scene.world-origin",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) { (void)FollowWorldOrigin(store); },
			ecs::SystemOrder{{}, {}, {"scene.cellSimulation", "scene.world-membership"}, {}}
		);
	}

	void RegisterWorldOriginComponents() {
		world::RegisterWorldOriginTypes();
		(void)world::RegisterOriginShift("scene", ShiftScene);
	}
}

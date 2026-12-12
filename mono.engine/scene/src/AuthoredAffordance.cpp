#include <engine/ecs/Store.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Controls.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {
	namespace {
		// The point of `part`'s collider nearest `probe`. Every shape is read as
		// its box (`Extent` per axis, a sphere's radius on all three), which
		// is exact for the boxes authors mark and a little generous otherwise.
		core::Vector3 NearestPoint(const ecs::Store &store, ecs::Entity part, const core::Vector3 &probe) {
			const Transform *transform = store.Get<Transform>(part);
			const Collider *collider = store.Get<Collider>(part);
			if (collider == nullptr) return transform->Frame.Position;
			core::Vector3 extent = collider->Extent;
			if (collider->Shape == ShapeKind::Sphere)
				extent = {extent.X, extent.X, extent.X};
			else if (collider->Shape == ShapeKind::Cylinder)
				extent = {extent.X, extent.Y, extent.X};
			const core::Vector3 local = transform->Frame.PointToObjectSpace(probe);
			const core::Vector3 clamped{
				std::clamp(local.X, -extent.X, extent.X),
				std::clamp(local.Y, -extent.Y, extent.Y),
				std::clamp(local.Z, -extent.Z, extent.Z),
			};
			return transform->Frame.PointToWorldSpace(clamped);
		}

		bool Placed(const ecs::Store &store, ecs::Entity entity) {
			return store.Get<Transform>(entity) != nullptr;
		}
	}

	const AuthoredAffordance *
	ActiveAffordance(const ecs::Store &store, ecs::Entity part, AuthoredAffordanceKind kind) {
		const AuthoredAffordance *affordance =
			store.Alive(part) ? store.Get<AuthoredAffordance>(part) : nullptr;
		if (affordance == nullptr || !affordance->Enabled || affordance->Kind != kind) return nullptr;
		return affordance;
	}

	ecs::Entity FindAffordance(ecs::Store &store, const core::Name &id) {
		ecs::Entity found = ecs::NULL_ENTITY;
		if (!id.IsValid()) return found;
		store.Each<const AuthoredAffordance>([&](ecs::Entity entity, const AuthoredAffordance &affordance) {
			if (!affordance.Enabled || affordance.Kind == AuthoredAffordanceKind::None || affordance.Id != id)
				return;
			if (found == ecs::NULL_ENTITY || entity.Id < found.Id) found = entity;
		});
		return found;
	}

	std::vector<AffordancePoint> AffordancesNear(
		ecs::Store &store, AuthoredAffordanceKind kind, const core::Vector3 &position, float radiusStuds
	) {
		std::vector<AffordancePoint> points;
		if (!std::isfinite(radiusStuds) || radiusStuds < 0.0f || !std::isfinite(position.X) ||
			!std::isfinite(position.Y) || !std::isfinite(position.Z))
			return points;
		const ecs::Store &reader = store;
		store.Query<const Transform, const AuthoredAffordance>().Without<OutsideWorld>().Each(
			[&](ecs::Entity entity, const Transform &, const AuthoredAffordance &affordance) {
				if (!affordance.Enabled || affordance.Kind != kind) return;
				const core::Vector3 nearest = NearestPoint(reader, entity, position);
				const float distance = (nearest - position).Magnitude();
				if (distance <= radiusStuds) points.push_back({entity, affordance.Id, nearest, distance});
			}
		);
		std::sort(
			points.begin(), points.end(), [](const AffordancePoint &left, const AffordancePoint &right) {
				if (left.DistanceStuds != right.DistanceStuds)
					return left.DistanceStuds < right.DistanceStuds;
				if (left.Id.Text() != right.Id.Text()) return left.Id.Text() < right.Id.Text();
				return left.Part.Id < right.Part.Id;
			}
		);
		return points;
	}

	ecs::Entity CharacterBody(const ecs::Store &store, ecs::Entity character) {
		if (!store.Alive(character)) return ecs::NULL_ENTITY;
		ecs::Entity humanoid = store.Get<Humanoid>(character) != nullptr
								   ? character
								   : store.FindFirstChildWhichIsA(character, HumanoidClass(), true);
		if (humanoid != ecs::NULL_ENTITY) {
			const Humanoid *walker = store.Get<Humanoid>(humanoid);
			const ecs::Entity root =
				walker == nullptr || walker->RootPart == ecs::NULL_ENTITY ? humanoid : walker->RootPart;
			if (Placed(store, root)) return root;
		}
		return Placed(store, character) ? character : ecs::NULL_ENTITY;
	}

	AffordancePoint NearestInteractable(ecs::Store &store, ecs::Entity character) {
		const ecs::Entity body = CharacterBody(store, character);
		if (body == ecs::NULL_ENTITY) return {};
		const core::Vector3 position = store.Get<Transform>(body)->Frame.Position;
		for (const AffordancePoint &point : AffordancesNear(
				 store, AuthoredAffordanceKind::Interactable, position, INTERACTION_DISTANCE_STUDS
			 ))
			if (point.Part != body) return point;
		return {};
	}

	InteractionResult Interact(ecs::Store &store, ecs::Entity character, const core::Name &id) {
		const ecs::Entity part = FindAffordance(store, id);
		if (ActiveAffordance(store, part, AuthoredAffordanceKind::Interactable) == nullptr ||
			!Placed(store, part))
			return InteractionResult::UnknownAffordance;
		const ecs::Entity body = CharacterBody(store, character);
		if (body == ecs::NULL_ENTITY) return InteractionResult::NoCharacter;
		const core::Vector3 position = store.Get<Transform>(body)->Frame.Position;
		if ((NearestPoint(store, part, position) - position).Magnitude() > INTERACTION_DISTANCE_STUDS)
			return InteractionResult::OutOfRange;

		if (!store.HasResource<AffordanceInteractionLog>()) store.SetResource(AffordanceInteractionLog{});
		auto &log = *store.ResourceMutable<AffordanceInteractionLog>();
		log.Records.push_back({log.NextSequence++, part, character, id});
		while (log.Records.size() > AffordanceInteractionLog::CAPACITY)
			log.Records.pop_front();
		return InteractionResult::Interacted;
	}
}

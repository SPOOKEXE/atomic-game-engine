#include "Assemblies.hpp"
#include "ImpulseCacheCursor.hpp"
#include "Inertia.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyInspection.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>

#include <algorithm>
#include <cmath>

namespace engine::physics {

	std::vector<BodyMass> InspectBodyMasses(ecs::Store &store) {
		std::vector<BodyMass> rows;
		const PhysicsWorld *world = HasPhysicsWorld(store) ? store.Resource<PhysicsWorld>() : nullptr;
		const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);

		if (world != nullptr)
			for (const RigidAssembly &assembly : PipelineInternals::Solver(*world).Assemblies.List) {
				if (!assembly.Movable || !store.Alive(assembly.Root) ||
					!store.Has<scene::Simulated>(assembly.Root))
					continue;
				const scene::Transform *placed = store.Get<scene::Transform>(assembly.Root);
				if (placed == nullptr) continue;
				BodyMass row;
				row.Root = assembly.Root;
				row.Parts = assembly.MemberCount;
				row.Centre = placed->Frame.PointToWorldSpace(assembly.Centre);
				row.Mass = assembly.Mass;
				row.Turns = assembly.Turns;
				if (row.Turns) TurnTensor(assembly.Inertia, placed->Frame, row.Inertia);
				rows.push_back(row);
			}

		store.Each<const scene::Simulated>([&](ecs::Entity part, const scene::Simulated &) {
			const auto *placed = store.Get<scene::Transform>(part);
			const auto *collider = store.Get<scene::Collider>(part);
			const auto *body = store.Get<scene::RigidBody>(part);
			if (placed == nullptr || collider == nullptr || body == nullptr ||
				body->Kind != scene::BodyKind::Dynamic || store.Has<scene::CharacterRoot>(part) ||
				store.Has<scene::OutsideWorld>(part) || store.Has<scene::PhysicsRootMember>(part))
				return;
			// A part of an assembly is counted with it, or is held by its root.
			if (world != nullptr && world->RigidAssemblyRoot(part) != ecs::NULL_ENTITY) return;
			const float mass =
				scene::MassOf(*collider, *body, store.Get<scene::PhysicsProperties>(part), shapes);
			if (!(mass > 0.0f) || !std::isfinite(mass)) return;
			BodyMass row;
			row.Root = part;
			row.Centre = placed->Frame.Position;
			row.Mass = mass;
			if (const collision::CompoundHull *compound = CompoundOf(*collider, shapes)) {
				float inertia[6];
				CompoundInertia(*compound, mass, inertia);
				TurnTensor(inertia, placed->Frame, row.Inertia);
				row.Centre = placed->Frame.PointToWorldSpace(compound->Mass.Centre);
				row.Turns = true;
			} else {
				const core::Vector3 inverse = InverseInertiaOf(*collider, mass);
				row.Turns = inverse.X > 0.0f && inverse.Y > 0.0f && inverse.Z > 0.0f;
				if (row.Turns) InertiaTensor(inverse, placed->Frame, row.Inertia);
			}
			rows.push_back(row);
		});
		std::sort(rows.begin(), rows.end(), [](const BodyMass &a, const BodyMass &b) {
			return a.Root.Id < b.Root.Id;
		});
		return rows;
	}

	std::vector<ContactPush> InspectContactPushes(const PhysicsWorld &world, size_t limit) {
		// How far a point may sit from the impulse it is matched to, in metres.
		constexpr float MATCH = 0.02f;
		const std::span<const ContactManifold> manifolds = world.Manifolds();
		const ContactSurfaceState &surfaces = PipelineInternals::SurfaceState(world);
		std::vector<ContactPush> rows(std::min(limit, manifolds.size()));
		const bool resolved = surfaces.ManifoldSides.size() == manifolds.size() &&
							  surfaces.Responses.size() == manifolds.size();
		std::vector<uint8_t> claimed;
		ecs::Entity lastA, lastB;
		for (size_t at = 0; at < rows.size(); at++) {
			const ContactManifold &manifold = manifolds[at];
			ContactPush &row = rows[at];
			if (resolved) {
				const ContactSurfaceState::Sides sides = surfaces.ManifoldSides[at];
				const ContactResponse &response = surfaces.Responses[at];
				row.MaterialA = surfaces.Surfaces[sides.First].Material;
				row.MaterialB = surfaces.Surfaces[sides.Second].Material;
				row.StaticFriction = response.StaticFriction;
				row.DynamicFriction = response.DynamicFriction;
				row.Restitution = response.Restitution;
			}
			if (manifold.Trigger) continue;

			// A pair may have several manifolds, so each impulse is taken once.
			ImpulseCacheCursor cursor{world.Impulses()};
			const std::span<const ContactImpulse> pair = cursor.Pair(manifold.A, manifold.B);
			if (at == 0 || manifold.A != lastA || manifold.B != lastB) claimed.assign(pair.size(), 0);
			lastA = manifold.A;
			lastB = manifold.B;
			core::Vector3 first, second;
			ContactTangentBasis(manifold.Normal, first, second);
			for (uint8_t point = 0; point < manifold.PointCount; point++) {
				size_t best = pair.size();
				float nearest = MATCH * MATCH;
				for (size_t index = 0; index < pair.size(); index++) {
					if (claimed[index] != 0) continue;
					const float away =
						(pair[index].Position - manifold.Points[point].Position).MagnitudeSquared();
					if (away > nearest || (best != pair.size() && away == nearest)) continue;
					best = index;
					nearest = away;
				}
				if (best == pair.size()) continue;
				claimed[best] = 1;
				const ContactImpulse &impulse = pair[best];
				row.Points[point] = manifold.Normal * impulse.Normal + first * impulse.Tangent[0] +
									second * impulse.Tangent[1];
				row.Normal += impulse.Normal;
				row.Friction += std::hypot(impulse.Tangent[0], impulse.Tangent[1]);
			}
		}
		return rows;
	}
}

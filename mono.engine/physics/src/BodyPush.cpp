#include "Assemblies.hpp"
#include "Inertia.hpp"
#include "PipelineInternals.hpp"
#include "RigidBlocks.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyPush.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/environment/Gravity.hpp>

#include <cmath>

namespace engine::physics {
	namespace {
		using core::Vector3;

		bool FinitePush(const Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// Whether the solver may move `part` this tick.
		bool Free(const ecs::Store &store, ecs::Entity part) {
			const scene::RigidBody *body = store.Get<scene::RigidBody>(part);
			if (body == nullptr || body->Kind != scene::BodyKind::Dynamic ||
				!store.Has<scene::Motion>(part) || !store.Has<scene::Simulated>(part) ||
				store.Has<scene::CharacterRoot>(part))
				return false;
			const auto *parked = store.Resource<scene::ParkedMotion>();
			return parked == nullptr || !parked->Parks(part);
		}

		std::optional<MovingBody> LoneBody(const ecs::Store &store, ecs::Entity part) {
			const scene::Collider *collider = store.Get<scene::Collider>(part);
			const scene::Transform *transform = store.Get<scene::Transform>(part);
			if (collider == nullptr || transform == nullptr || !Free(store, part)) return std::nullopt;
			const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
			const float mass = scene::MassOf(
				*collider,
				*store.Get<scene::RigidBody>(part),
				store.Get<scene::PhysicsProperties>(part),
				shapes
			);
			if (!(mass > 0.0f) || !std::isfinite(mass)) return std::nullopt;
			MovingBody body{.Root = part, .Mass = mass, .Centre = transform->Frame.Position};
			float inverse[6] = {};
			if (const collision::CompoundHull *compound = CompoundOf(*collider, shapes)) {
				body.Centre = transform->Frame.PointToWorldSpace(compound->Mass.Centre);
				float inertia[6];
				CompoundInertia(*compound, mass, inertia);
				InvertSymmetric(inertia, inverse);
			} else {
				const Vector3 principal = InverseInertiaOf(*collider, mass);
				inverse[0] = principal.X;
				inverse[1] = principal.Y;
				inverse[2] = principal.Z;
			}
			TurnTensor(inverse, transform->Frame, body.InverseInertia);
			const scene::Motion &motion = *store.Get<scene::Motion>(part);
			body.Angular = motion.Angular;
			body.Linear = motion.Linear + motion.Angular.Cross(body.Centre - transform->Frame.Position);
			return body;
		}

		// The assembly's momentum is summed over its members, since gravity and
		// this tick's scripts wrote to each one apart.
		std::optional<MovingBody>
		WeldedBody(const ecs::Store &store, const AssemblySet &set, const RigidAssembly &assembly) {
			if (!assembly.Movable || !(assembly.Mass > 0.0f) || !Free(store, assembly.Root))
				return std::nullopt;
			const scene::Transform *root = store.Get<scene::Transform>(assembly.Root);
			if (root == nullptr) return std::nullopt;
			MovingBody body{
				.Root = assembly.Root,
				.Mass = assembly.Mass,
				.Centre = root->Frame.PointToWorldSpace(assembly.Centre)
			};
			if (assembly.Turns) {
				float inverse[6] = {};
				InvertSymmetric(assembly.Inertia, inverse);
				TurnTensor(inverse, root->Frame, body.InverseInertia);
			}
			const scene::Motion &lead = *store.Get<scene::Motion>(assembly.Root);
			body.Angular = lead.Angular;
			Vector3 momentum;
			for (uint32_t at = 0; at < assembly.MemberCount; at++) {
				const AssemblyMember &member = set.Members[assembly.FirstMember + at];
				const scene::Motion *motion = store.Get<scene::Motion>(member.Part);
				const scene::Transform *place = store.Get<scene::Transform>(member.Part);
				if (motion == nullptr || place == nullptr || !(member.Mass > 0.0f)) continue;
				const Vector3 centre = root->Frame.PointToWorldSpace(member.Centre);
				momentum =
					momentum +
					(motion->Linear + motion->Angular.Cross(centre - place->Frame.Position)) * member.Mass;
			}
			body.Linear = momentum / assembly.Mass;
			return body;
		}
	}

	Vector3 MovingBody::SpinFrom(const Vector3 &impulse) const {
		return TimesTensor(InverseInertia, impulse);
	}

	std::optional<MovingBody> MovingBodyOf(const ecs::Store &store, ecs::Entity part) {
		const PhysicsWorld *world = WorldOfBody(store, part);
		if (world == nullptr || !store.Alive(part)) return std::nullopt;
		const ecs::Entity root = world->RigidAssemblyRoot(part);
		if (root != ecs::NULL_ENTITY) {
			const AssemblySet &set = PipelineInternals::Solver(*world).Assemblies;
			if (const RigidAssembly *assembly = set.Find(root)) return WeldedBody(store, set, *assembly);
		}
		return LoneBody(store, part);
	}

	bool PushBody(ecs::Store &store, const MovingBody &body, const Vector3 &linear, const Vector3 &angular) {
		if (!FinitePush(linear) || !FinitePush(angular)) return false;
		const auto push = [&](ecs::Entity part) {
			scene::Motion *motion = store.GetMutable<scene::Motion>(part);
			const scene::Transform *place = store.Get<scene::Transform>(part);
			if (motion == nullptr || place == nullptr) return;
			motion->Linear = motion->Linear + linear + angular.Cross(place->Frame.Position - body.Centre);
			motion->Angular = motion->Angular + angular;
		};
		PhysicsWorld *world = WorldOfBodyMutable(store, body.Root);
		if (world == nullptr) return false;
		const AssemblySet &set = PipelineInternals::Solver(*world).Assemblies;
		const RigidAssembly *assembly = set.Find(body.Root);
		if (assembly == nullptr) {
			push(body.Root);
			return true;
		}
		for (uint32_t at = 0; at < assembly->MemberCount; at++)
			push(set.Members[assembly->FirstMember + at].Part);
		return true;
	}
}

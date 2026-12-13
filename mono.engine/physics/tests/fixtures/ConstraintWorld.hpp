#pragma once

// A small world of boxes and joints stepped through the real pipeline at a
// chosen physics rate.

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>

#include <cmath>

namespace engine::physics::testing {

	// The rates every constraint rule is held to.
	inline constexpr float RATES[] = {30.0f, 60.0f, 120.0f, 240.0f};

	struct ConstraintWorld {
		ecs::Store Store{"physics_constraints"};
		ecs::Scheduler Systems;
		ecs::Entity Workspace;
		float Delta;

		explicit ConstraintWorld(float rate) : Delta(1.0f / rate) {
			scene::RegisterSceneClasses();
			Workspace = scene::InstallServices(Store);
			PreparePhysicsWorld(Store, 4.0f);
			RegisterPhysicsSystems(Systems);
		}

		// A box of `half` extents. A mass of zero anchors it.
		ecs::Entity Box(const core::Vector3 &position, const core::Vector3 &half, float mass) {
			const ecs::Entity part = Store.CreateInstance(scene::PartClass(), "Box");
			Store.SetParent(part, Workspace);
			Store.Set(part, scene::Transform{core::CFrame(position)});
			scene::Collider collider = *Store.Get<scene::Collider>(part);
			collider.Extent = half;
			Store.Set(part, collider);
			if (mass > 0.0f) {
				scene::RigidBody body = *Store.Get<scene::RigidBody>(part);
				body.Mass = mass;
				Store.Set(part, body);
				Store.Set(part, scene::Simulated{});
				Store.Set(part, scene::Motion{});
			}
			return part;
		}

		ecs::Entity Attach(ecs::Entity part, const core::CFrame &frame = {}) {
			const ecs::Entity attachment = Store.CreateInstance(scene::AttachmentClass(), "Attachment");
			Store.SetParent(attachment, part);
			Store.Set(attachment, scene::Attachment{frame, {}});
			return attachment;
		}

		// A constraint of `className` with its prototype row, edited by `edit`.
		template <class Edit>
		ecs::Entity Join(const char *className, ecs::Entity first, ecs::Entity second, Edit &&edit) {
			const ecs::Entity owner =
				Store.CreateInstance(ecs::Classes::Find(core::Name(className)), className);
			Store.SetParent(owner, Workspace);
			Change(owner, [&](scene::Constraint &joint) {
				joint.Attachment0 = first;
				joint.Attachment1 = second;
				edit(joint);
			});
			return owner;
		}

		// Changes a joint as a script would, between steps.
		template <class Edit> void Change(ecs::Entity owner, Edit &&edit) {
			scene::Constraint joint = *Store.Get<scene::Constraint>(owner);
			edit(joint);
			Store.Set(owner, joint);
		}

		void Step(float gravity) {
			Store.Each<scene::Motion>([&](ecs::Entity part, scene::Motion &motion) {
				const scene::RigidBody *body = Store.Get<scene::RigidBody>(part);
				if (body != nullptr && body->Kind == scene::BodyKind::Dynamic)
					motion.Linear.Y -= gravity * Delta;
			});
			Systems.Tick(Store, Delta);
		}

		void Run(float seconds, float gravity) {
			const int steps = static_cast<int>(std::lround(seconds / Delta));
			for (int step = 0; step < steps; step++)
				Step(gravity);
		}

		const core::CFrame &Frame(ecs::Entity part) const {
			return Store.Get<scene::Transform>(part)->Frame;
		}

		core::Vector3 Velocity(ecs::Entity part) const {
			const scene::Motion *motion = Store.Get<scene::Motion>(part);
			return motion == nullptr ? core::Vector3{} : motion->Linear;
		}

		core::Vector3 Spin(ecs::Entity part) const {
			const scene::Motion *motion = Store.Get<scene::Motion>(part);
			return motion == nullptr ? core::Vector3{} : motion->Angular;
		}

		const PhysicsWorld &Physics() const {
			return *Store.Resource<PhysicsWorld>();
		}

		// Its twist about its own X axis, radians.
		float TwistX(ecs::Entity part) const {
			const glm::quat turn = Frame(part).Rotation();
			return 2.0f * std::atan2(turn.x, turn.w);
		}
	};
}

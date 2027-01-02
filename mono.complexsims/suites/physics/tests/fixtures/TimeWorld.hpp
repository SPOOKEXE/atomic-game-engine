#pragma once

// A world with gravity, the whole physics pipeline and volumes of time, for the suites on local
// time.

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/BodyRate.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/TimeVolume.hpp>

#include <cstdint>
#include <cstring>
#include <vector>

namespace engine::physics::testing {

	// This many workers for as long as it lives, zero for as many as the machine gives.
	struct ScopedJobs {
		unsigned Before;
		explicit ScopedJobs(unsigned workers) : Before(parallel::Jobs::WorkerCount()) {
			parallel::Jobs::Stop();
			parallel::Jobs::Start(workers);
		}
		~ScopedJobs() {
			parallel::Jobs::Stop();
			if (Before != 0) parallel::Jobs::Start(Before);
		}
		ScopedJobs(const ScopedJobs &) = delete;
		ScopedJobs &operator=(const ScopedJobs &) = delete;
	};

	struct TimeWorld {
		ecs::Store Store{"physics_time"};
		ecs::Scheduler Systems;
		ecs::Entity Workspace;
		float Delta = 1.0f / 60.0f;

		explicit TimeWorld(float delta = 1.0f / 60.0f) : Delta(delta) {
			scene::RegisterSceneComponents();
			scene::RegisterSceneClasses();
			PreparePhysicsWorld(Store, 4.0f);
			RegisterPhysicsSystems(Systems);
			Workspace = scene::InstallServices(Store);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Systems);
		}

		// A box with these whole edges. A mass of zero anchors it.
		ecs::Entity Box(const core::CFrame &frame, const core::Vector3 &size, float mass = 1.0f) {
			scene::PartDesc desc;
			desc.Frame = frame;
			desc.Size = size;
			desc.Simulated = mass > 0.0f;
			const ecs::Entity part = scene::MakePart(Store, desc);
			if (mass > 0.0f) Store.GetMutable<scene::RigidBody>(part)->Mass = mass;
			Store.SetParent(part, Workspace);
			return part;
		}

		ecs::Entity Floor() {
			return Box(core::CFrame(core::Vector3{0.0f, -0.5f, 0.0f}), {200.0f, 1.0f, 200.0f}, 0.0f);
		}

		ecs::Entity Volume(const scene::TimeVolume &volume) {
			const ecs::Entity made =
				Store.CreateInstance(ecs::Classes::Find(core::Name("TimeVolume")), "Volume");
			Store.SetParent(made, Workspace);
			Store.Set(made, volume);
			return made;
		}

		// The whole world at one rate.
		ecs::Entity Everywhere(float rate) {
			scene::TimeVolume volume;
			volume.Shape = scene::TimeVolumeShape::Everywhere;
			volume.Rate = rate;
			return Volume(volume);
		}

		// A box of time without a soft edge.
		ecs::Entity Zone(const core::Vector3 &middle, const core::Vector3 &size, float rate) {
			scene::TimeVolume volume;
			volume.Shape = scene::TimeVolumeShape::Box;
			volume.Frame = core::CFrame(middle);
			volume.Size = size;
			volume.Rate = rate;
			volume.Feather = 0.0f;
			return Volume(volume);
		}

		void SetRate(ecs::Entity volume, float rate) {
			Store.GetMutable<scene::TimeVolume>(volume)->Rate = rate;
			Store.MarkChanged<scene::TimeVolume>(volume);
		}

		ecs::Entity Attach(ecs::Entity part, const core::CFrame &frame = {}) {
			const ecs::Entity made = Store.CreateInstance(scene::AttachmentClass(), "Attachment");
			Store.SetParent(made, part);
			Store.Set(made, scene::Attachment{frame, {}});
			return made;
		}

		template <class Edit>
		ecs::Entity Join(const char *kind, ecs::Entity first, ecs::Entity second, Edit &&edit) {
			const ecs::Entity made = Store.CreateInstance(ecs::Classes::Find(core::Name(kind)), kind);
			Store.SetParent(made, Workspace);
			scene::Constraint joint = *Store.Get<scene::Constraint>(made);
			joint.Attachment0 = first;
			joint.Attachment1 = second;
			edit(joint);
			Store.Set(made, joint);
			return made;
		}

		void Weld(ecs::Entity first, ecs::Entity second) {
			const ecs::Entity made =
				Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "Weld");
			Store.SetParent(made, Workspace);
			Store.Set(made, scene::WeldConstraint{first, second});
		}

		void Tick(int count = 1) {
			for (int tick = 0; tick < count; tick++)
				Systems.Tick(Store, Delta);
		}

		core::Vector3 Place(ecs::Entity part) const {
			return Store.Get<scene::Transform>(part)->Frame.Position;
		}

		const core::CFrame &Frame(ecs::Entity part) const {
			return Store.Get<scene::Transform>(part)->Frame;
		}

		// What the world sees, zero for one that is asleep.
		scene::Motion Moving(ecs::Entity part) const {
			const scene::Motion *motion = Store.Get<scene::Motion>(part);
			return motion == nullptr ? scene::Motion{} : *motion;
		}

		bool Asleep(ecs::Entity part) const {
			return !Store.Has<scene::Motion>(part);
		}

		float Rate(ecs::Entity part) const {
			return scene::BodyRateOf(Store, part);
		}

		// The poses and speeds of these bodies, to the bit.
		uint64_t Hash(const std::vector<ecs::Entity> &bodies) const {
			uint64_t hash = 1469598103934665603ull;
			const auto mix = [&hash](const auto &value) {
				unsigned char bytes[sizeof value];
				std::memcpy(bytes, &value, sizeof value);
				for (const unsigned char byte : bytes)
					hash = (hash ^ byte) * 1099511628211ull;
			};
			for (const ecs::Entity body : bodies) {
				const core::CFrame &frame = Frame(body);
				const glm::quat turn = frame.Rotation();
				const scene::Motion motion = Moving(body);
				for (const float part :
					 {frame.Position.X,
					  frame.Position.Y,
					  frame.Position.Z,
					  turn.x,
					  turn.y,
					  turn.z,
					  turn.w,
					  motion.Linear.X,
					  motion.Linear.Y,
					  motion.Linear.Z,
					  motion.Angular.X,
					  motion.Angular.Y,
					  motion.Angular.Z})
					mix(part);
			}
			return hash;
		}
	};
}

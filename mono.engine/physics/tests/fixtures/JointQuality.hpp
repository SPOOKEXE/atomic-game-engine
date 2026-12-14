#pragma once

// A chain hung from a fixed post, a net hung by two corners, and how well their
// joints held.
//
// The links start level and fall, so the chain whips through the fastest motion
// a joint sees and then swings. A heavy last link is a wrecking ball: the hard
// case for an iterative solver, because every light link carries it.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <memory>
#include <vector>

namespace engine::physics::testing {
	inline constexpr float CHAIN_GRAVITY = 9.81f;

	struct ChainScene {
		std::unique_ptr<ecs::Store> Store;
		std::vector<ecs::Entity> Links;
		std::vector<ecs::Entity> Joints;
		std::vector<float> Masses;
	};

	struct ChainQuality {
		// How far apart a joint's two ends came, metres.
		float WorstGap = 0.0f;
		// The same over the last step alone.
		float LastGap = 0.0f;
		double MeanGap = 0.0;
		// Energy that appeared between two steps, summed, and what the chain
		// began with over its lowest reach, joules.
		double EnergyGained = 0.0;
		double EnergyStart = 0.0;
		double EnergyEnd = 0.0;
		double MillisecondsPerStep = 0.0;
		bool Finite = true;
	};

	// Builds the parts and joints of a jointed scene.
	struct ChainBuilder {
		ChainScene &Scene;
		ecs::Entity Workspace;

		explicit ChainBuilder(ChainScene &scene, double rate) : Scene(scene) {
			scene::RegisterSceneClasses();
			scene.Store = std::make_unique<ecs::Store>("physics.joint-quality");
			Workspace = scene::InstallServices(*scene.Store);
			PreparePhysicsWorld(*scene.Store, 4.0f);
			SetPhysicsTickRate(*scene.Store, rate);
		}

		ecs::Entity
		Part(const core::Vector3 &position, const core::Vector3 &extent, float mass, bool anchored) {
			ecs::Store &store = *Scene.Store;
			const ecs::Entity entity = store.CreateInstance(scene::PartClass(), "Link");
			store.SetParent(entity, Workspace);
			store.Set(entity, scene::Transform{core::CFrame(position)});
			scene::Collider collider = *store.Get<scene::Collider>(entity);
			collider.Extent = extent;
			store.Set(entity, collider);
			scene::RigidBody body = *store.Get<scene::RigidBody>(entity);
			body.Mass = mass;
			store.Set(entity, body);
			if (anchored) return entity;
			store.Set(entity, scene::Simulated{});
			store.Set(entity, scene::Motion{});
			Scene.Links.push_back(entity);
			Scene.Masses.push_back(mass);
			return entity;
		}

		ecs::Entity Attach(ecs::Entity owner, const core::Vector3 &at) {
			const ecs::Entity attachment = Scene.Store->CreateInstance(scene::AttachmentClass(), "End");
			Scene.Store->SetParent(attachment, owner);
			Scene.Store->Set(attachment, scene::Attachment{core::CFrame(at), {}});
			return attachment;
		}

		void Join(const char *kind, ecs::Entity first, ecs::Entity second) {
			ecs::Store &store = *Scene.Store;
			const ecs::Entity joint = store.CreateInstance(ecs::Classes::Find(core::Name(kind)), "Joint");
			store.SetParent(joint, Workspace);
			scene::Constraint row = *store.Get<scene::Constraint>(joint);
			row.Attachment0 = first;
			row.Attachment1 = second;
			store.Set(joint, row);
			Scene.Joints.push_back(joint);
		}
	};

	// @param links    Links of one kilogram, a metre apart.
	// @param lastMass What the last one weighs.
	// @param rate     Physics steps per second.
	// @param wedged   Whether the post is wide enough that the first link starts
	//                 inside it, so contact and joint disagree for good.
	// @param kind     The class of every joint.
	inline ChainScene BuildChain(
		size_t links,
		float lastMass,
		double rate,
		bool wedged = false,
		const char *kind = "BallSocketConstraint"
	) {
		ChainScene scene;
		ChainBuilder build(scene, rate);
		const core::Vector3 post = wedged ? core::Vector3{0.3f, 0.1f, 0.1f} : core::Vector3{0.1f, 0.1f, 0.1f};
		ecs::Entity previous = build.Attach(build.Part({}, post, 1.0f, true), {});
		for (size_t at = 0; at < links; at++) {
			const float mass = at + 1 == links ? lastMass : 1.0f;
			const core::Vector3 extent =
				mass > 10.0f ? core::Vector3{0.45f, 0.45f, 0.45f} : core::Vector3{0.3f, 0.1f, 0.1f};
			const ecs::Entity link = build.Part({float(at) + 0.5f, 0.0f, 0.0f}, extent, mass, false);
			build.Join(kind, previous, build.Attach(link, {-0.5f, 0.0f, 0.0f}));
			previous = build.Attach(link, {0.5f, 0.0f, 0.0f});
		}
		return scene;
	}

	// A square net of one kilogram knots a metre apart, hung level by two corners.
	// It falls, folds and swings, so its loops are pulled every way.
	//
	// @param side Knots along each edge.
	// @param load What the knot in the middle weighs.
	inline ChainScene BuildNet(size_t side, float load, double rate) {
		ChainScene scene;
		ChainBuilder build(scene, rate);
		std::vector<ecs::Entity> knots;
		for (size_t z = 0; z < side; z++)
			for (size_t x = 0; x < side; x++)
				knots.push_back(build.Part(
					{float(x), 0.0f, float(z)},
					{0.2f, 0.2f, 0.2f},
					x == side / 2 && z == side / 2 ? load : 1.0f,
					z == 0 && (x == 0 || x + 1 == side)
				));
		const auto tie = [&](ecs::Entity from, ecs::Entity to, const core::Vector3 &along) {
			const ecs::Entity first = build.Attach(from, along * 0.5f);
			build.Join("BallSocketConstraint", first, build.Attach(to, along * -0.5f));
		};
		for (size_t z = 0; z < side; z++)
			for (size_t x = 0; x < side; x++) {
				const ecs::Entity knot = knots[z * side + x];
				if (x + 1 < side) tie(knot, knots[z * side + x + 1], core::Vector3::XAxis);
				if (z + 1 < side) tie(knot, knots[(z + 1) * side + x], core::Vector3::ZAxis);
			}
		return scene;
	}

	inline core::Vector3 ChainEnd(const ecs::Store &store, ecs::Entity attachment) {
		return (store.Get<scene::Transform>(store.ParentOf(attachment))->Frame *
				store.Get<scene::Attachment>(attachment)->Frame)
			.Position;
	}

	// Runs the chain for `seconds` and reports what its joints did. `before` is
	// called ahead of each step with its number.
	template <class Before>
	ChainQuality InspectChain(ChainScene &scene, double rate, double seconds, Before &&before) {
		ecs::Store &store = *scene.Store;
		ecs::Scheduler systems;
		RegisterPhysicsSystems(systems);
		const float step = float(1.0 / rate);
		const auto energy = [&] {
			double total = 0.0;
			for (size_t at = 0; at < scene.Links.size(); at++) {
				const scene::Motion *motion = store.Get<scene::Motion>(scene.Links[at]);
				const float speed = motion == nullptr ? 0.0f : motion->Linear.Magnitude();
				const double height =
					double(store.Get<scene::Transform>(scene.Links[at])->Frame.Position.Y) + double(at) + 0.5;
				total += double(scene.Masses[at]) *
						 (0.5 * double(speed) * double(speed) + double(CHAIN_GRAVITY) * height);
			}
			return total;
		};
		ChainQuality quality;
		quality.EnergyStart = energy();
		double last = quality.EnergyStart;
		const size_t steps = size_t(rate * seconds);
		double spent = 0.0;
		for (size_t tick = 0; tick < steps; tick++) {
			before(tick);
			quality.LastGap = 0.0f;
			for (const ecs::Entity link : scene.Links)
				if (scene::Motion *motion = store.GetMutable<scene::Motion>(link))
					motion->Linear.Y -= CHAIN_GRAVITY * step;
			const auto start = std::chrono::steady_clock::now();
			systems.Tick(store, step);
			spent +=
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
			for (const ecs::Entity joint : scene.Joints) {
				const scene::Constraint &row = *store.Get<scene::Constraint>(joint);
				const float gap =
					(ChainEnd(store, row.Attachment0) - ChainEnd(store, row.Attachment1)).Magnitude();
				quality.Finite = quality.Finite && std::isfinite(gap);
				quality.LastGap = std::max(quality.LastGap, gap);
				quality.WorstGap = std::max(quality.WorstGap, gap);
				quality.MeanGap += double(gap) / double(steps * scene.Joints.size());
			}
			const double after = energy();
			quality.EnergyGained += std::max(0.0, after - last);
			last = after;
		}
		quality.EnergyEnd = last;
		quality.MillisecondsPerStep = spent / double(steps);
		return quality;
	}

	inline ChainQuality InspectChain(ChainScene &scene, double rate, double seconds) {
		return InspectChain(scene, rate, seconds, [](size_t) {});
	}
}

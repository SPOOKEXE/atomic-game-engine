#pragma once

// Rigid-body quality scenes shared by `tests/SolverQuality.cpp` and
// `benchmarks/RigidQuality.cpp`.
//
// Unit boxes, friction 0.5, no restitution, gravity 9.81 at sixty hertz. The
// layouts are the ones the AVBD evaluation measured, so a number printed here
// can be read against that record:
//
// - `Xyz`: eight regions of eight-high columns, four of them on platforms.
// - `Stacks`: sixteen-high columns two metres apart.
// - `MassRatio`: `Stacks` with a 1000 kg box on top of every column.
// - `Impact`: sixteen-high columns thrown at a wall at 30 m/s.
//
// `Inspect` walks one replay and reports what the eye would judge: how far
// bodies drifted sideways, how deep the final overlap is, what speed and energy
// are left, and how many bodies fell asleep still overlapping.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Continuous.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Components.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <vector>

namespace engine::physics::testing {
	enum class RigidLayout { Xyz, Stacks, MassRatio, Impact };

	inline constexpr float RIGID_STEP = 1.0f / 60.0f;
	inline constexpr float RIGID_GRAVITY = 9.81f;
	// A body this far from its authored column has left its stack.
	inline constexpr float RIGID_SCATTER_DISTANCE = 1.0f;
	// A sleeping body overlapping more than this was frozen mid-correction.
	inline constexpr float RIGID_SLEEP_OVERLAP = 0.01f;

	inline const char *RigidLayoutName(RigidLayout layout) {
		switch (layout) {
		case RigidLayout::Xyz:
			return "xyz";
		case RigidLayout::Stacks:
			return "stacks";
		case RigidLayout::MassRatio:
			return "mass-ratio";
		case RigidLayout::Impact:
			return "impact";
		}
		return "unknown";
	}

	struct RigidBodyRecord {
		ecs::Entity Owner;
		core::Vector3 Start;
		float Mass = 1.0f;
	};

	struct RigidScene {
		std::unique_ptr<ecs::Store> Store;
		std::vector<RigidBodyRecord> Bodies;
	};

	inline void PlaceRigid(
		RigidScene &scene,
		core::Vector3 position,
		core::Vector3 extent,
		bool dynamic,
		float mass = 1.0f,
		core::Vector3 velocity = {}
	) {
		ecs::Store &store = *scene.Store;
		const ecs::Entity owner = store.Create();
		store.Set(owner, scene::Transform{core::CFrame{position}});
		scene::Collider collider;
		collider.Extent = extent;
		store.Set(owner, collider);
		scene::PhysicsProperties properties;
		properties.Custom = true;
		properties.Density = mass;
		properties.Friction = 0.5f;
		properties.Elasticity = 0.0f;
		store.Set(owner, properties);
		if (!dynamic) {
			return;
		}
		scene::RigidBody body;
		body.Mass = mass;
		store.Set(owner, body);
		store.Set(owner, scene::Motion{.Linear = velocity, .Angular = {}});
		store.Set(owner, scene::Simulated{});
		scene.Bodies.push_back({owner, position, mass});
	}

	// Builds `count` unit boxes in `layout` over a static floor.
	inline RigidScene BuildRigidScene(RigidLayout layout, size_t count) {
		RigidScene scene{std::make_unique<ecs::Store>("physics.rigid-quality"), {}};
		PreparePhysicsWorld(*scene.Store);
		PlaceRigid(scene, {0, -1, 0}, {16384, 1, 16384}, false);
		if (layout == RigidLayout::Impact) {
			PlaceRigid(scene, {0, 12, 0}, {0.5f, 12, 16384}, false);
		}
		const size_t side = static_cast<size_t>(std::ceil(std::sqrt(double((count + 15) / 16))));
		const size_t localSide = static_cast<size_t>(std::ceil(std::sqrt(double((count + 63) / 64))));
		if (layout == RigidLayout::Xyz) {
			const float span = float(localSide - 1) * 1.5f;
			const float offset = span - 12 > 20 ? span * 0.5f - 12 : 0;
			const float extent = span - 12 > 20 ? span * 0.5f + 8 : 28;
			for (size_t region = 4; region < 8; ++region) {
				PlaceRigid(
					scene,
					{float(region & 1u) * 96 - 48 + offset, 95, float((region >> 1) & 1u) * 96 - 48 + offset},
					{extent, 1, extent},
					false
				);
			}
		}
		for (size_t i = 0; i < count; ++i) {
			core::Vector3 p;
			if (layout == RigidLayout::Xyz) {
				const size_t region = i % 8, local = i / 8, column = local / 8;
				p = {
					float(region & 1u) * 96 - 48 + float(column % localSide) * 1.5f - 12,
					float((region >> 2) & 1u) * 96 + 0.5f + float(local % 8),
					float((region >> 1) & 1u) * 96 - 48 + float(column / localSide) * 1.5f - 12
				};
			} else if (layout == RigidLayout::Impact) {
				p = {-18, 0.5f + float(i % 16) * 1.2f, float(i / 16) * 1.5f};
			} else {
				const size_t column = i / 16;
				p = {float(column % side) * 2, 0.5f + float(i % 16), float(column / side) * 2};
			}
			const bool heavy = layout == RigidLayout::MassRatio && i % 16 == 15;
			PlaceRigid(
				scene,
				p,
				{0.5f, 0.5f, 0.5f},
				true,
				heavy ? 1000.0f : 1.0f,
				layout == RigidLayout::Impact ? core::Vector3{30, 0, 0} : core::Vector3{}
			);
		}
		return scene;
	}

	// One fixed step of the whole pipeline with gravity applied first.
	inline void TickRigidScene(ecs::Store &store) {
		store.AdvanceTick(RIGID_STEP);
		store.Each<scene::Motion, const scene::RigidBody>(
			[](ecs::Entity, scene::Motion &motion, const scene::RigidBody &body) {
				if (body.Kind == scene::BodyKind::Dynamic) motion.Linear.Y -= RIGID_GRAVITY * RIGID_STEP;
			}
		);
		IntegrateMotion(store);
		SweepFastBodies(store);
		SyncBroadphase(store);
		BroadPhase(store);
		NarrowPhase(store);
		Solve(store);
		Publish(store);
	}

	struct RigidQuality {
		size_t Ticks = 0;
		size_t Nonfinite = 0;
		// Bodies more than `RIGID_SCATTER_DISTANCE` from their authored column.
		size_t Scattered = 0;
		size_t Sleeping = 0;
		// Sleeping bodies whose deepest contact exceeds `RIGID_SLEEP_OVERLAP`.
		size_t SleepingOverlapped = 0;
		size_t GroundEscapes = 0;
		size_t WallCrossings = 0;
		float DriftMax = 0.0f;
		float DriftRms = 0.0f;
		float PenetrationMax = 0.0f;
		float SpeedMax = 0.0f;
		float AngularMax = 0.0f;
		double KineticEnergy = 0.0;
		// Means over the last `RIGID_LATE_TICKS` of the replay, which a single
		// final frame of a tumbling pile cannot be trusted to represent.
		double LateKineticEnergy = 0.0;
		double LateSpeedMean = 0.0;
		double LateSleepingFraction = 0.0;
		// Mechanical energy that appeared between two ticks, summed over the
		// replay, joules. Gravity is the only force in these scenes, so energy
		// can be lost to friction and impact and never gained.
		double EnergyGained = 0.0;
	};

	inline constexpr size_t RIGID_LATE_TICKS = 60;

	// Kinetic energy of unit cubes (principal inertia m/6) and how many sleep.
	inline void RigidEnergy(
		const ecs::Store &store,
		const std::vector<RigidBodyRecord> &bodies,
		double &energy,
		double &speed,
		size_t &sleeping
	) {
		energy = 0.0;
		speed = 0.0;
		sleeping = 0;
		for (const RigidBodyRecord &body : bodies) {
			const scene::Motion *motion = store.Get<scene::Motion>(body.Owner);
			if (motion == nullptr) {
				sleeping++;
				continue;
			}
			const core::Vector3 v = motion->Linear;
			const core::Vector3 w = motion->Angular;
			energy += 0.5 * body.Mass * double(v.Dot(v)) + body.Mass * double(w.Dot(w)) / 12.0;
			speed += v.Magnitude();
		}
	}

	// Kinetic energy plus height energy of every body.
	inline double RigidMechanicalEnergy(const ecs::Store &store, const std::vector<RigidBodyRecord> &bodies) {
		double energy = 0.0, speed = 0.0;
		size_t sleeping = 0;
		RigidEnergy(store, bodies, energy, speed, sleeping);
		for (const RigidBodyRecord &body : bodies)
			energy += double(body.Mass) * RIGID_GRAVITY *
					  double(store.Get<scene::Transform>(body.Owner)->Frame.Position.Y);
		return energy;
	}

	// Runs `ticks` steps, then measures the final state. Destructive: the final
	// overlap check gives every sleeper a `Motion` so its contacts are found.
	inline RigidQuality InspectRigidScene(RigidScene &scene, RigidLayout layout, size_t ticks) {
		ecs::Store &store = *scene.Store;
		RigidQuality q;
		const size_t lateBegin = ticks > RIGID_LATE_TICKS ? ticks - RIGID_LATE_TICKS : 0;
		double before = RigidMechanicalEnergy(store, scene.Bodies);
		for (size_t tick = 0; tick < ticks; ++tick) {
			TickRigidScene(store);
			const double after = RigidMechanicalEnergy(store, scene.Bodies);
			q.EnergyGained += std::max(0.0, after - before);
			before = after;
			if (tick >= lateBegin) {
				double energy = 0.0, speed = 0.0;
				size_t sleeping = 0;
				RigidEnergy(store, scene.Bodies, energy, speed, sleeping);
				q.LateKineticEnergy += energy;
				q.LateSpeedMean += speed / double(scene.Bodies.size());
				q.LateSleepingFraction += double(sleeping) / double(scene.Bodies.size());
			}
		}
		if (ticks > lateBegin) {
			const double late = double(ticks - lateBegin);
			q.LateKineticEnergy /= late;
			q.LateSpeedMean /= late;
			q.LateSleepingFraction /= late;
		}
		q.Ticks = ticks;

		std::vector<uint64_t> asleep;
		double driftSquared = 0.0;
		for (const RigidBodyRecord &body : scene.Bodies) {
			const core::Vector3 p = store.Get<scene::Transform>(body.Owner)->Frame.Position;
			const scene::Motion *motion = store.Get<scene::Motion>(body.Owner);
			const core::Vector3 v = motion ? motion->Linear : core::Vector3{};
			const core::Vector3 w = motion ? motion->Angular : core::Vector3{};
			if (!std::isfinite(p.X + p.Y + p.Z + v.X + v.Y + v.Z + w.X + w.Y + w.Z)) {
				q.Nonfinite++;
				continue;
			}
			if (motion == nullptr) {
				q.Sleeping++;
				asleep.push_back(body.Owner.Id);
			}
			q.GroundEscapes += p.Y < -2.0f;
			q.WallCrossings += layout == RigidLayout::Impact && p.X > 1.05f;
			q.SpeedMax = std::max(q.SpeedMax, v.Magnitude());
			q.AngularMax = std::max(q.AngularMax, w.Magnitude());
			// Unit cubes: principal inertia is m/6, so rotational energy is m w^2 / 12.
			q.KineticEnergy += 0.5 * body.Mass * double(v.Dot(v)) + body.Mass * double(w.Dot(w)) / 12.0;
			if (layout != RigidLayout::Impact) {
				const float dx = p.X - body.Start.X, dz = p.Z - body.Start.Z;
				const float drift = std::sqrt(dx * dx + dz * dz);
				driftSquared += double(drift) * drift;
				q.DriftMax = std::max(q.DriftMax, drift);
				q.Scattered += drift > RIGID_SCATTER_DISTANCE;
			}
		}
		q.DriftRms =
			scene.Bodies.empty() ? 0.0f : float(std::sqrt(driftSquared / double(scene.Bodies.size())));
		std::sort(asleep.begin(), asleep.end());

		// Sleeping colliders sit in the static index and form no pair with each
		// other, so wake every one for a discarded collision pass.
		for (const RigidBodyRecord &body : scene.Bodies) {
			if (!store.Has<scene::Motion>(body.Owner)) store.Set(body.Owner, scene::Motion{});
		}
		SyncBroadphase(store);
		BroadPhase(store);
		NarrowPhase(store);
		std::vector<uint64_t> overlapped;
		for (const ContactManifold &m : store.Resource<PhysicsWorld>()->Manifolds()) {
			for (size_t point = 0; point < m.PointCount; ++point) {
				const float depth = m.Points[point].Penetration;
				q.PenetrationMax = std::max(q.PenetrationMax, depth);
				if (depth > RIGID_SLEEP_OVERLAP) {
					overlapped.push_back(m.A.Id);
					overlapped.push_back(m.B.Id);
				}
			}
		}
		std::sort(overlapped.begin(), overlapped.end());
		overlapped.erase(std::unique(overlapped.begin(), overlapped.end()), overlapped.end());
		for (const uint64_t id : asleep) {
			q.SleepingOverlapped += std::binary_search(overlapped.begin(), overlapped.end(), id);
		}
		return q;
	}
}

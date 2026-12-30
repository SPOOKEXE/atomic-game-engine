// See `ClothEnergy.hpp`.

#include "ClothEnergy.hpp"

#include "ParticleGeometry.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/environment/Gravity.hpp>

#include <algorithm>

#if ENGINE_TEST_HOOKS
namespace engine::deform::detail {

	MeteredBody MeterBody(const ecs::Store &store, ecs::Entity part, const Collider *gathered) {
		MeteredBody body;
		body.Part = part;
		const scene::Collider *collider = store.Get<scene::Collider>(part);
		const scene::RigidBody *rigid = store.Get<scene::RigidBody>(part);
		if (collider != nullptr && rigid != nullptr)
			body.Mass = double(scene::MassOf(
				*collider,
				*rigid,
				store.Get<scene::PhysicsProperties>(part),
				scene::ColliderShapes(store),
				part
			));
		if (gathered != nullptr && gathered->Turns) body.InverseInertia = InverseInertia(*gathered);
		const physics::PhysicsWorld *world =
			physics::HasPhysicsWorld(store) ? physics::PhysicsWorldOfRoot(store, ecs::NULL_ENTITY) : nullptr;
		body.Welded = world != nullptr && world->RigidAssemblyRoot(part) != ecs::NULL_ENTITY;
		return body;
	}

	void AddBodies(
		const ecs::Store &store,
		std::span<const MeteredBody> bodies,
		ClothEnergyIsland &island,
		ClothEnergySums &sums
	) {
		// Round a planet no one vector gives a height, so none is claimed.
		const scene::Gravity *gravity =
			scene::WorldGravityOf(store).Round() ? nullptr : store.Resource<scene::Gravity>();
		bool weighed = true;
		for (const MeteredBody &body : bodies) {
			if (body.Welded) Mark(island, ClothEnergyInput::Welded);
			weighed = weighed && body.Mass > 0.0;
			const Vector3 v = physics::LinearVelocity(store, body.Part);
			sums.BodyKinetic +=
				0.5 * body.Mass *
				(double(v.X) * double(v.X) + double(v.Y) * double(v.Y) + double(v.Z) * double(v.Z));
			sums.Momentum[0] += body.Mass * double(v.X);
			sums.Momentum[1] += body.Mass * double(v.Y);
			sums.Momentum[2] += body.Mass * double(v.Z);
			const scene::Transform *placed = store.Get<scene::Transform>(body.Part);
			if (placed == nullptr) continue;
			const Vector3 &inverse = body.InverseInertia;
			if (inverse.X > 0.0f && inverse.Y > 0.0f && inverse.Z > 0.0f) {
				const Vector3 w =
					placed->Frame.VectorToObjectSpace(physics::AngularVelocity(store, body.Part));
				sums.BodyKinetic += 0.5 * (double(w.X) * double(w.X) / double(inverse.X) +
										   double(w.Y) * double(w.Y) / double(inverse.Y) +
										   double(w.Z) * double(w.Z) / double(inverse.Z));
			}
			if (gravity != nullptr) {
				const Vector3 &g = gravity->Acceleration, &at = placed->Frame.Position;
				sums.BodyPotential -= body.Mass * (double(g.X) * double(at.X) + double(g.Y) * double(at.Y) +
												   double(g.Z) * double(at.Z));
			}
		}
		if (weighed) Mark(island, ClothEnergyTerm::Bodies);
		if (gravity != nullptr || bodies.empty()) Mark(island, ClothEnergyTerm::BodyHeights);
	}

	void AddGroup(const StepEnergy &energy, ClothEnergyIsland &island) {
		auto add = [](const EnergySums &from, ClothEnergySums &to) {
			to.ParticleKinetic += from.Kinetic;
			to.ParticlePotential += from.Potential;
			for (size_t kind = 0; kind < from.Elastic.size(); ++kind)
				to.Elastic[kind] += from.Elastic[kind];
			for (size_t axis = 0; axis < 3; ++axis)
				to.Momentum[axis] += from.Momentum[axis];
		};
		add(energy.Start, island.Start);
		add(energy.End, island.End);
		island.Air += energy.Air;
		island.Damping += energy.Damping;
		island.Springs += energy.Springs;
		island.MaxSpeed += energy.MaxSpeed;
		island.Torn += energy.Torn;
		island.HardError = std::max(island.HardError, energy.End.HardError);
		const EnergyInputs &inputs = energy.Inputs;
		if (inputs.NewSubstep) Mark(island, ClothEnergyInput::NewSubstep);
		if (inputs.AnchorWork) Mark(island, ClothEnergyInput::AnchorWork);
		if (inputs.MovingShape) Mark(island, ClothEnergyInput::MovingShape);
		if (inputs.Inertia) Mark(island, ClothEnergyInput::Inertia);
		if (inputs.ShapeKeeping) Mark(island, ClothEnergyInput::ShapeKeeping);
	}

	void LogEnergy(const ClothEnergyRecord &record) {
		ENGINE_INFO(
			"cloth energy at tick {}: {} islands metered in {:.3f} ms",
			record.Tick,
			record.Islands.size(),
			double(record.MeterNanoseconds) / 1e6
		);
		for (const ClothEnergyIsland &island : record.Islands) {
			const double start = island.Start.Total(), end = island.End.Total();
			ENGINE_INFO(
				"cloth energy at tick {}: island of group {} ({} groups, {} bodies): {:.6g} to {:.6g}, "
				"kinetic {:.6g} + {:.6g} bodies, elastic {:.6g}; air {:.6g}, damping {:.6g}, springs {:.6g}, "
				"max speed {:.6g}, torn {:.6g}, place {:.6g}; remainder {:.6g}; hard error {:.3g}; "
				"uncounted {:x}, measured {:x}",
				record.Tick,
				island.Groups.empty() ? 0 : island.Groups.front().Id,
				island.Groups.size(),
				island.Bodies.size(),
				start,
				end,
				island.End.ParticleKinetic,
				island.End.BodyKinetic,
				island.End.ElasticTotal(),
				island.Air,
				island.Damping,
				island.Springs,
				island.MaxSpeed,
				island.Torn,
				island.Place,
				island.Remainder(),
				island.HardError,
				island.Uncounted,
				island.Available
			);
		}
	}
}
#endif

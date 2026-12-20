// See `Cloth.hpp`. Each function names the engine code it ports.

#include "Cloth.hpp"

#include "Bounciness.hpp"
#include "StepEnergy.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>

namespace complexsims {

	using deform::Collider;
	using deform::ColliderShape;

	namespace {
		// ClothSystem.cpp: how far past the cloth and its thickness bodies are
		// gathered, and how far a moving one ties the group to it.
		constexpr float PART_REACH = 2.0f;
		constexpr float SHOVE_REACH = 4.0f;
		// PartColliders.cpp: how far from the particles a body's frame is
		// remembered, as far as a collider may move in a step and be swept.
		constexpr float PART_SWEEP_REACH = 20.0f;

		// PartColliders.hpp `PartReach`.
		struct PartReach {
			float Margin = 0.0f;
			bool Push = false;
			bool Turns = false;
			std::optional<float> Friction;
			float Ties = 0.0f;
		};

		// ClothSystem.cpp `ReachOf`.
		PartReach ReachOf(const ClothSettings &row) {
			PartReach reach;
			reach.Margin = PART_REACH + row.Thickness;
			reach.Push = row.PushParts;
			reach.Turns = true;
			reach.Friction = row.Friction;
			reach.Ties = SHOVE_REACH;
			return reach;
		}

		bool Outside(const Vector3 &lo, const Vector3 &hi, float r, const Vector3 &low, const Vector3 &high) {
			return hi.X + r < low.X || lo.X - r > high.X || hi.Y + r < low.Y || lo.Y - r > high.Y ||
				   hi.Z + r < low.Z || lo.Z - r > high.Z;
		}

		// DeformColliders.cpp `SameFrame`.
		bool SameFrame(const CFrame &a, const CFrame &b) {
			return a.Position == b.Position && a.QuaternionX == b.QuaternionX &&
				   a.QuaternionY == b.QuaternionY && a.QuaternionZ == b.QuaternionZ &&
				   a.QuaternionW == b.QuaternionW;
		}

		// PartColliders.cpp `Jumped`: a free body that moved further than its
		// own speed carries it was put there, and is met where it is.
		bool Jumped(const Body &body, const CFrame &from, const CFrame &to, float dt) {
			if (body.Anchored) return false;
			const float carried = body.Velocity.Magnitude() * dt;
			return (to.Position - from.Position).Magnitude() > std::max(0.5f, carried * 3.0f);
		}

		// PartColliders.cpp `GatherPartColliders`, over the world's bodies.
		void GatherBodies(
			const RigidWorld &world,
			std::span<const Vector3> positions,
			const PartReach &reach,
			const std::map<size_t, CFrame> &last,
			std::map<size_t, CFrame> &seen,
			std::vector<Collider> &out,
			std::vector<size_t> &parts,
			float dt,
			std::vector<size_t> *moving
		) {
			out.clear();
			parts.clear();
			seen.clear();
			if (positions.empty()) return;
			Vector3 low = positions[0], high = low;
			for (const Vector3 &p : positions) {
				low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
				high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
			}
			const float margin = reach.Margin;
			low = low - Vector3(margin, margin, margin);
			high = high + Vector3(margin, margin, margin);
			// Port: every body is a candidate, in index order. The engine asks its
			// physics index (`physics::CollidersInBox`) and walks the store only
			// in a world without one; the bodies it ends up meeting are the same.
			for (size_t index = 0; index < world.Bodies.size(); ++index) {
				const Body &body = world.Bodies[index];
				const CFrame frame = body.Frame();
				const Vector3 &c = frame.Position;
				// Port: the engine's bound is |Bounds::HalfExtent|, the part's
				// box; a sphere's box is its radius on each axis.
				const float r = body.Half.Magnitude();
				const bool remembered = !Outside(c, c, r + PART_SWEEP_REACH, low, high);
				const auto was = last.find(index);
				const bool wasNear = was != last.end();
				Vector3 lo = c, hi = c;
				if (wasNear) {
					const Vector3 &p = was->second.Position;
					lo = Vector3(std::min(lo.X, p.X), std::min(lo.Y, p.Y), std::min(lo.Z, p.Z));
					hi = Vector3(std::max(hi.X, p.X), std::max(hi.Y, p.Y), std::max(hi.Z, p.Z));
				}
				const bool near = !Outside(lo, hi, r, low, high);
				const bool ties = moving != nullptr && !Outside(lo, hi, r + reach.Ties, low, high);
				if (!remembered && !near && !ties) continue;
				if (!body.Collides) continue;
				if (remembered) seen.emplace_hint(seen.end(), index, frame);
				if (ties && !body.Anchored) moving->push_back(index);
				if (!near) continue;
				Collider shape;
				shape.Frame = frame;
				if (wasNear && !SameFrame(was->second, frame) && !Jumped(body, was->second, frame, dt))
					shape.From = was->second;
				if (body.Shape == BodyShape::Sphere) {
					shape.Shape = ColliderShape::Sphere;
					shape.Size = Vector3(body.Half.X, 0, 0);
				} else {
					shape.Shape = ColliderShape::Box;
					shape.Size = body.Half;
				}
				if (reach.Push && !body.Anchored) {
					shape.Mass = std::max(body.Mass, 1e-6f);
					// Port: the lab has no joints, so no body is part of an
					// assembly and every pushed sphere or box turns.
					shape.Turns = reach.Turns;
				}
				if (reach.Friction && body.Friction >= 0.0f)
					shape.Friction =
						std::sqrt(std::max(*reach.Friction, 0.0f) * std::max(body.Friction, 0.0f));
				out.push_back(shape);
				parts.push_back(index);
			}
		}

		// ClothSystem.cpp `SpringDamper` (DeviceGroup.hpp) and `DampSprings`.
		struct SpringDamper {
			uint32_t FirstLink = 0;
			uint32_t EndLink = 0;
			float RatePerSecond = 0.0f;
		};

		void DampSprings(deform::ParticleSystem &system, std::span<const SpringDamper> dampers, float h) {
			namespace detail = engine::deform::detail;
			const std::vector<uint8_t> pinned = detail::PinnedBy(system);
			const double before = system.Energy != nullptr ? detail::KineticEnergy(system, pinned, h) : 0.0;
			for (const SpringDamper &damper : dampers) {
				const float share = 1.0f - std::exp(-damper.RatePerSecond * h);
				for (uint32_t l = damper.FirstLink; l < damper.EndLink; ++l) {
					const deform::Link &link = system.Links[l];
					if (link.Torn) continue;
					const float wa = pinned[link.A] ? 0.0f : system.InverseMasses[link.A];
					const float wb = pinned[link.B] ? 0.0f : system.InverseMasses[link.B];
					const float w = wa + wb;
					if (w == 0.0f) continue;
					const Vector3 d = system.Positions[link.B] - system.Positions[link.A];
					const float length = std::sqrt(d.MagnitudeSquared());
					if (length < 1e-9f) continue;
					const Vector3 along = d / length;
					const Vector3 relative = (system.Positions[link.B] - system.Previous[link.B]) -
											 (system.Positions[link.A] - system.Previous[link.A]);
					const Vector3 taken = along * (relative.Dot(along) * share / w);
					system.Previous[link.A] = system.Previous[link.A] - taken * wa;
					system.Previous[link.B] = system.Previous[link.B] + taken * wb;
				}
			}
			if (system.Energy != nullptr) [[unlikely]]
				system.Energy->Springs += before - detail::KineticEnergy(system, pinned, h);
		}

		// ClothEnergy.cpp `AddBodies`, for the bodies `bodies` names. A body
		// a gather turned (`turns`) adds its spin's energy too.
		void AddBodies(
			const RigidWorld &world,
			std::span<const size_t> bodies,
			std::span<const uint8_t> turns,
			EnergyIsland &island,
			EnergySums &sums
		) {
			for (size_t k = 0; k < bodies.size(); ++k) {
				const Body &body = world.Bodies[bodies[k]];
				const double mass = double(body.Mass);
				island.Weighed = island.Weighed && mass > 0.0;
				const Vector3 &v = body.Velocity;
				sums.BodyKinetic +=
					0.5 * mass *
					(double(v.X) * double(v.X) + double(v.Y) * double(v.Y) + double(v.Z) * double(v.Z));
				sums.Momentum[0] += mass * double(v.X);
				sums.Momentum[1] += mass * double(v.Y);
				sums.Momentum[2] += mass * double(v.Z);
				const Vector3 inverse = turns[k] ? body.InverseInertia() : Vector3();
				if (inverse.X > 0.0f && inverse.Y > 0.0f && inverse.Z > 0.0f) {
					const Vector3 w = body.Frame().VectorToObjectSpace(body.AngularVelocity);
					sums.BodyKinetic += 0.5 * (double(w.X) * double(w.X) / double(inverse.X) +
											   double(w.Y) * double(w.Y) / double(inverse.Y) +
											   double(w.Z) * double(w.Z) / double(inverse.Z));
				}
				const Vector3 &g = world.Gravity, &at = body.Position;
				sums.BodyPotential -= mass * (double(g.X) * double(at.X) + double(g.Y) * double(at.Y) +
											  double(g.Z) * double(at.Z));
			}
		}

		// ClothEnergy.cpp `AddGroup`.
		void AddGroup(const engine::deform::detail::StepEnergy &energy, EnergyIsland &island) {
			auto add = [](const engine::deform::detail::EnergySums &from, EnergySums &to) {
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
			if (energy.Inputs.Any()) island.Uncounted = true;
			island.Reasons.NewSubstep = island.Reasons.NewSubstep || energy.Inputs.NewSubstep;
			island.Reasons.AnchorWork = island.Reasons.AnchorWork || energy.Inputs.AnchorWork;
			island.Reasons.MovingShape = island.Reasons.MovingShape || energy.Inputs.MovingShape;
			island.Reasons.Inertia = island.Reasons.Inertia || energy.Inputs.Inertia;
			island.Reasons.ShapeKeeping = island.Reasons.ShapeKeeping || energy.Inputs.ShapeKeeping;
		}
	}

	Cloth::Cloth() = default;
	Cloth::~Cloth() = default;
	Cloth::Cloth(Cloth &&) noexcept = default;
	Cloth &Cloth::operator=(Cloth &&) noexcept = default;

	// ClothSystem.cpp `Build`, for one lattice and no seams.
	void Cloth::Build(const RigidWorld &world) {
		State.System = deform::ParticleSystem();
		State.Anchors.clear();
		State.Torn = 0;
		State.Tuned = false;
		deform::LatticeShape shape;
		shape.Columns = uint32_t(std::clamp(Lattice.Columns, 2, 256));
		shape.Rows = uint32_t(std::clamp(Lattice.Rows, 2, 256));
		shape.Width = Lattice.Width;
		shape.Height = Lattice.Height;
		shape.Frame = Lattice.Origin;
		shape.Mass = Lattice.Mass;
		shape.Elasticity = Lattice.Elasticity;
		shape.Rigidity = Lattice.Rigidity;
		State.Grid = deform::BuildLattice(State.System, shape);
		const deform::Lattice &grid = State.Grid;
		for (const AnchorSpec &spec : Anchors) {
			AnchorSlot anchor;
			anchor.Target = spec.Target;
			anchor.Strength = spec.Strength;
			switch (spec.Region) {
			case AnchorRegion::Point:
				anchor.Particles.push_back(grid.Particle(
					uint32_t(std::clamp(spec.Column, 0, int32_t(grid.Columns) - 1)),
					uint32_t(std::clamp(spec.Row, 0, int32_t(grid.Rows) - 1))
				));
				break;
			case AnchorRegion::Edge:
				anchor.Particles = grid.Edge(spec.Edge);
				break;
			case AnchorRegion::Corner:
				anchor.Particles.push_back(grid.Edge(spec.Edge).front());
				break;
			case AnchorRegion::All:
				for (uint32_t p = grid.First; p < grid.First + grid.Columns * grid.Rows; ++p)
					anchor.Particles.push_back(p);
				break;
			}
			const std::optional<CFrame> frame =
				spec.Target >= 0 ? std::optional(world.Bodies[size_t(spec.Target)].Frame()) : std::nullopt;
			for (const uint32_t p : anchor.Particles) {
				const Vector3 rest = State.System.Positions[p];
				anchor.Offsets.push_back(frame ? frame->PointToObjectSpace(rest) : rest);
			}
			State.Anchors.push_back(std::move(anchor));
		}
		State.BuiltRest.clear();
		for (const deform::Link &link : State.System.Links)
			State.BuiltRest.push_back(link.Rest);
		State.Written = true;
	}

	// ClothSystem.cpp `UntetherSprings`: a Spring lattice is held by its
	// springs alone. With one lattice that is every tether or none.
	void Cloth::UntetherSprings() {
		if (State.Mode == StretchMode::Spring) State.System.Tethers.clear();
	}

	// ClothSystem.cpp `Retether`, one lattice, never sewn.
	void Cloth::Retether() {
		std::vector<uint32_t> held;
		for (const AnchorSlot &anchor : State.Anchors)
			if (anchor.Strength >= 1.0f && State.Mode == StretchMode::Fixed)
				held.insert(held.end(), anchor.Particles.begin(), anchor.Particles.end());
		std::sort(held.begin(), held.end());
		held.erase(std::unique(held.begin(), held.end()), held.end());
		const float slack = State.Mode == StretchMode::Fixed ? deform::TetherSlack(Lattice.Elasticity) : 0.0f;
		// Lab toggle: no tethers holds nothing, so a tear does not bring them back.
		if (!Settings.Tethers) held.clear();
		State.System.Tether(held, slack, false);
		UntetherSprings();
	}

	// ClothSystem.cpp `Tune`. Returns whether it gave the links new rests or
	// compliances, which the meter counts as a write between steps.
	bool Cloth::Tune() {
		std::vector<deform::LatticePin> pins;
		for (const deform::Anchor &anchor : State.System.Anchors)
			if (anchor.Strength >= 1.0f) pins.push_back({anchor.Particle, anchor.Target});
		const deform::Lattice &grid = State.Grid;
		const float width =
			Lattice.CellWidth > 0.0f ? Lattice.CellWidth : Lattice.Width / float(grid.Columns - 1);
		const float height =
			Lattice.CellHeight > 0.0f ? Lattice.CellHeight : Lattice.Height / float(grid.Rows - 1);
		const size_t count = size_t(grid.Columns) * grid.Rows;
		const engine::core::Vector2 stretch = Lattice.Mode == StretchMode::Spring
												  ? deform::PinnedStretch(grid, pins, width, height)
												  : engine::core::Vector2(1.0f, 1.0f);
		const deform::LatticeMaterial material =
			Lattice.Mode == StretchMode::Spring
				? deform::SpringMaterial(
					  width * stretch.X,
					  height * stretch.Y,
					  count,
					  Lattice.Mass,
					  Lattice.StretchStrength,
					  Lattice.ShearStrength,
					  Lattice.BendStrength
				  )
				: deform::FixedMaterial(
					  width, height, count, Lattice.Mass, Lattice.Elasticity, Lattice.Rigidity
				  );
		if (State.Tuned && material == State.Material && Lattice.Mode == State.Mode) return false;
		const bool resized = material.CellWidth != State.Material.CellWidth ||
							 material.CellHeight != State.Material.CellHeight;
		const bool retether =
			!State.Tuned || Lattice.Mode != State.Mode || (resized && Lattice.Mode == StretchMode::Fixed);
		deform::ApplyMaterial(State.System, grid, material);
		// Lab (S20): the elastic cap, from each link's new rest and compliance.
		deform::ParticleSystem &system = State.System;
		system.LinkCaps.clear();
		if (Lattice.Mode == StretchMode::Spring && Lattice.MaxStretch > 1.0f) {
			system.LinkCaps.assign(system.Links.size(), {});
			const float knee = 1.0f + Lattice.CapKnee * (Lattice.MaxStretch - 1.0f);
			for (uint32_t l = grid.FirstLink; l < grid.EndLink; ++l) {
				const deform::Link &link = system.Links[l];
				if (link.Kind == deform::LinkKind::Tether || link.Kind == deform::LinkKind::Seam) continue;
				system.LinkCaps[l] = {link.Rest * knee, link.Compliance * Lattice.CapRatio};
			}
		}
		State.Material = material;
		State.Mode = Lattice.Mode;
		State.Tuned = true;
		if (retether) Retether();
		return true;
	}

	// Port: the engine has no way to let go of one anchor; an edited
	// ClothAnchor changes the group's signature and rebuilds it at rest. Here
	// the anchor goes and the tethers are rebuilt from what still holds. The
	// meter reads the next step's start again, as the freed particles now
	// hold energy; it judges that step unless tethers moved (a Fixed sheet),
	// which can pull particles with work it does not count.
	void Cloth::Release(size_t index) {
		if (index >= State.Anchors.size()) return;
		State.Anchors.erase(State.Anchors.begin() + std::ptrdiff_t(index));
		if (index < Anchors.size()) Anchors.erase(Anchors.begin() + std::ptrdiff_t(index));
		State.System.Anchors.clear();
		Retether();
		if (State.Mode == StretchMode::Fixed && Settings.Tethers)
			State.Written = true;
		else
			State.Refresh = true;
	}

	std::vector<std::pair<uint32_t, Vector3>> Cloth::HeldTargets() const {
		std::vector<std::pair<uint32_t, Vector3>> held;
		for (const deform::Anchor &anchor : State.System.Anchors)
			if (anchor.Strength >= 1.0f) held.emplace_back(anchor.Particle, anchor.Target);
		return held;
	}

	// ClothSystem.cpp `StepClothRun` for one group: the gather, the meter's
	// start, `ready`, `Solve`, `Finish` and the meter's end.
	ClothStep Cloth::Step(RigidWorld &world, float dt, int substeps) {
		namespace detail = engine::deform::detail;
		ClothStep out;
		GroupState &state = State;
		deform::ParticleSystem &system = state.System;

		// Each group's bodies, gathered before any group moves them, and the
		// moving ones that tie it to them (its island).
		std::vector<Collider> colliders;
		std::vector<size_t> parts, moving;
		if (Settings.CollideWithParts) {
			std::map<size_t, CFrame> seen;
			GatherBodies(
				world,
				system.Positions,
				ReachOf(Settings),
				state.LastFrames,
				seen,
				colliders,
				parts,
				dt,
				&moving
			);
			state.LastFrames = std::move(seen);
		}
		for (const AnchorSlot &anchor : state.Anchors)
			if (anchor.Target >= 0 && !world.Bodies[size_t(anchor.Target)].Anchored)
				moving.push_back(size_t(anchor.Target));
		std::sort(moving.begin(), moving.end());
		moving.erase(std::unique(moving.begin(), moving.end()), moving.end());
		// Whether the gather turns each island body, for its spin's energy.
		std::vector<uint8_t> turns(moving.size(), 0);
		for (size_t k = 0; k < moving.size(); ++k)
			for (size_t c = 0; c < parts.size(); ++c)
				if (parts[c] == moving[k] && colliders[c].Turns) turns[k] = 1;
		EnergyIsland &island = out.Energy;
		island.Metered = Metered;
		island.Bodies = moving.size();
		if (Metered) AddBodies(world, moving, turns, island, island.Start);

		// Anchors follow their targets, from where they were last step.
		system.Anchors.clear();
		for (AnchorSlot &anchor : state.Anchors) {
			const std::optional<CFrame> frame =
				anchor.Target >= 0 ? std::optional(world.Bodies[size_t(anchor.Target)].Frame())
								   : std::nullopt;
			const bool known = anchor.LastTargets.size() == anchor.Particles.size();
			anchor.LastTargets.resize(anchor.Particles.size());
			for (size_t k = 0; k < anchor.Particles.size(); ++k) {
				const Vector3 target =
					frame ? frame->PointToWorldSpace(anchor.Offsets[k]) : anchor.Offsets[k];
				deform::Anchor pull{anchor.Particles[k], target, anchor.Strength, std::nullopt};
				if (known && !(anchor.LastTargets[k] == target)) pull.From = anchor.LastTargets[k];
				anchor.LastTargets[k] = target;
				system.Anchors.push_back(pull);
			}
		}
		// After the anchors, so a Spring lattice sizes itself to where its
		// pins are going this step.
		if (Tune()) state.Written = true;
		// MaskCollisions, for one lattice.
		if (Lattice.CollideParticles)
			system.Collides.clear();
		else
			system.Collides.assign(system.Count(), 0);

		deform::Settings settings;
		settings.Gravity = Settings.Gravity;
		settings.Wind = Settings.Wind;
		settings.WindDrag = Settings.WindDrag;
		settings.Damping = Settings.Bounciness >= 0.0f
							   ? detail::BouncinessDamping(Settings.Bounciness, Settings.Solver)
							   : Settings.Damping;
		settings.Thickness = Settings.Thickness;
		settings.Friction = Settings.Friction;
		settings.Substeps = substeps > 0 ? substeps : deform::SubstepsForStep(Settings.Substeps, dt);
		settings.Iterations = std::max(1, Settings.Iterations);
		settings.SelfCollision = Settings.SelfCollision;
		settings.Solver = Settings.Solver;
		settings.EdgeCollision = Settings.EdgeCollision;
		const float tear = Lattice.TearStretch > 1.0f ? Lattice.TearStretch : 0.0f;
		settings.TearStretch = tear;
		settings.TearLattice = true;
		// A sheet that pushes bodies back has to stop them; cloth that tears
		// must get past the limit, and Spring cloth is its springs.
		if (Settings.PushParts && tear == 0.0f)
			settings.StretchLimit =
				Lattice.Mode == StretchMode::Spring ? 0.0f : deform::StretchLimit(Lattice.Elasticity);
		if (!Settings.StretchLimit) settings.StretchLimit = 0.0f;
		settings.CarryPushed = Settings.CarryPushed;
		settings.ContactBounce = Settings.ContactBounce;
		settings.RestSpeed = Settings.RestSpeed;
		settings.FaceDeepest = Settings.FaceDeepest;
		settings.FaceByCentre = Settings.FaceByCentre;
		settings.FacesLast = Settings.FacesLast;
		// Lab: `FastShare` (S19) for a carried group with a moving part in
		// reach: the fastest such part, or particle at its last substep's
		// speed, travels at most that share of the shortest Stretch rest a
		// substep, at most 64 substeps a 1/60 s.
		if (Settings.FastShare > 0.0f && settings.CarryPushed) {
			float cell = 1e9f;
			for (const deform::Link &link : system.Links)
				if (link.Kind == deform::LinkKind::Stretch) cell = std::min(cell, link.Rest);
			float fastest = 0.0f;
			for (const Collider &c : colliders)
				if (c.Mass > 0.0f && c.From)
					fastest = std::max(fastest, (c.Frame.Position - c.From->Position).Magnitude());
			if (fastest > 0.0f && state.LastSubstep > 0.0f)
				for (size_t i = 0; i < system.Positions.size(); ++i)
					fastest = std::max(
						fastest,
						(system.Positions[i] - system.Previous[i]).Magnitude() * (dt / state.LastSubstep)
					);
			const float most = cell * Settings.FastShare;
			if (fastest > most * float(settings.Substeps))
				settings.Substeps =
					std::min(int(std::ceil(fastest / most)), 64 * std::max(1, int(std::lround(dt * 60.0f))));
		}

		std::vector<SpringDamper> dampers;
		if (Lattice.Mode == StretchMode::Spring && Lattice.SpringDamping > 0.0f)
			dampers.push_back({state.Grid.FirstLink, state.Grid.EndLink, Lattice.SpringDamping});

		if (Metered) {
			if (!state.Energy) state.Energy = std::make_unique<detail::StepEnergy>();
			if (state.Written || state.Refresh) state.Energy->Fresh = true;
			system.Energy = state.Energy.get();
			island.Uncounted = state.Written;
			island.Reasons.Written = state.Written;
		} else {
			state.Energy.reset();
			system.Energy = nullptr;
		}
		state.Written = false;
		state.Refresh = false;
		state.LimitUsed = settings.StretchLimit;

		deform::ParticleSystem::SubstepHook damp;
		if (!dampers.empty() || AfterSubstep)
			damp = [&](float h, float, float to) {
				if (!dampers.empty()) DampSprings(system, dampers, h);
				if (AfterSubstep) AfterSubstep(system, colliders, parts, to);
			};
		const size_t torn = system.Step(dt, settings, colliders, damp);
		state.LastSubstep = dt / float(settings.Substeps);
		out.Torn = torn;
		out.Colliders = colliders.size();

		// Finish: what the cloth was pushed by, it pushes back.
		if (torn > 0) UntetherSprings();
		state.Torn += torn;
		Vector3 placed;
		for (size_t c = 0; c < parts.size() && c < system.ColliderImpulses.size(); ++c) {
			const Collider &collider = colliders[c];
			if (collider.Mass <= 0.0f) continue;
			const bool told = system.ColliderImpulses[c].MagnitudeSquared() > 0.0f;
			const bool shoved =
				system.ColliderShoves[c].MagnitudeSquared() > 0.0f ||
				(collider.Turns && system.ColliderTurns[c] != glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
			if (!told && !shoved) continue;
			Body &body = world.Bodies[parts[c]];
			// Port: `physics::ApplyImpulse` and `ApplyAngularImpulse` as plain
			// velocity changes on the body's own mass and inertia. The engine
			// gives them to the AVBD solver's body, which wakes it and spreads
			// the speed over an assembly; the lab has no sleep or assemblies.
			if (told) {
				body.Velocity = body.Velocity + system.ColliderImpulses[c] / body.Mass;
				if (collider.Turns) {
					const CFrame frame = body.Frame();
					const Vector3 local = frame.VectorToObjectSpace(system.ColliderSpins[c]);
					const Vector3 inverse = body.InverseInertia();
					body.AngularVelocity =
						body.AngularVelocity +
						frame.VectorToWorldSpace(
							Vector3(local.X * inverse.X, local.Y * inverse.Y, local.Z * inverse.Z)
						);
				}
			}
			auto shift = [&](CFrame &frame) {
				const Vector3 at = frame.Position + system.ColliderShoves[c];
				frame = collider.Turns
							? CFrame(at, glm::normalize(system.ColliderTurns[c] * frame.Rotation()))
							: CFrame(at, frame.Rotation());
			};
			// Placed where the solver left it: no speed, the impulse is all of it.
			placed = placed + system.ColliderShoves[c] * collider.Mass;
			CFrame moved = body.Frame();
			shift(moved);
			body.Position = moved.Position;
			body.Orientation = moved.Rotation();
			if (const auto last = state.LastFrames.find(parts[c]); last != state.LastFrames.end())
				shift(last->second);
		}

		if (Metered) {
			AddGroup(*state.Energy, island);
			AddBodies(world, moving, turns, island, island.End);
			// Placing a body where the solver left it gives it no speed, but lifts it.
			island.Place = -double(world.Gravity.Dot(placed));
		}
		return out;
	}
}

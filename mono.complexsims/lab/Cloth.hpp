#pragma once

// One cloth group in the lab: the engine's `ClothSystem.cpp` group step
// (build, anchors, tuning, settings, gather, solve, push back) over plain
// structs instead of ECS rows, against the bodies of a `RigidWorld`.
//
// Ported from mono.engine/deform/src/ClothSystem.cpp, PartColliders.cpp and
// ClothEnergy.cpp. Each place the port behaves differently from the engine is
// marked `Port:` where it happens. What it leaves out entirely: seams and
// several lattices a group, islands and parallel groups, the device (GPU)
// solver, the inertia block, DeformColliders, script Pin/Place/Push/Mend,
// origin shifts and drawing.

#include "RigidWorld.hpp"

#include <engine/deform/Lattice.hpp>
#include <engine/deform/ParticleSystem.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace engine::deform::detail {
	struct StepEnergy;
}

namespace complexsims {

	namespace deform = engine::deform;

	// `scene::ClothGroup`'s fields, with the engine's defaults.
	struct ClothSettings {
		Vector3 Gravity{0.0f, -196.2f, 0.0f};
		Vector3 Wind;
		float WindDrag = 1.0f;
		float Damping = 0.98f;
		// At 0 or above, replaces Damping by `Bounciness.hpp`'s tables.
		float Bounciness = -1.0f;
		float Thickness = 0.05f;
		float Friction = 0.3f;
		// Per 1/60 s (`deform::SubstepsForStep`).
		int Substeps = 4;
		int Iterations = 2;
		bool SelfCollision = false;
		bool CollideWithParts = true;
		// `ClothCollisionMode::Edge`: links and faces meet shapes too.
		bool EdgeCollision = false;
		deform::SolverKind Solver = deform::SolverKind::XPBD;
		// Bodies the cloth meets are pushed back.
		bool PushParts = false;
		// Lab toggles, which the engine does not have. At their defaults the
		// step is the engine's.
		// Off: no stretch limit, even where the engine would set one.
		bool StretchLimit = true;
		// Off: no tethers, even on a Fixed lattice.
		bool Tethers = true;
		// `deform::Settings::CarryPushed`: pushed bodies carried through the
		// substeps (S12's idea).
		bool CarryPushed = false;
		// Carried only (S19): `deform::Settings::ContactBounce` and
		// `RestSpeed`; and, above 0, the most a carried group's fastest
		// pushed part or particle may travel a substep, as a share of its
		// shortest Stretch rest, more substeps taken to keep it there.
		float ContactBounce = -1.0f;
		float RestSpeed = 0.0f;
		float FastShare = 0.0f;
		// `deform::Settings`' Face tries (S19, rejected).
		bool FaceDeepest = false, FaceByCentre = false, FacesLast = false;
	};

	enum class StretchMode : uint8_t { Fixed, Spring };

	// `scene::ClothLattice` and `scene::ClothLatticeTuning` together.
	struct LatticeSpec {
		CFrame Origin;
		float Width = 4.0f;
		float Height = 4.0f;
		int Columns = 16;
		int Rows = 16;
		float Mass = 1.0f;
		float Elasticity = 0.1f;
		float Rigidity = 0.2f;
		// Above 1, the stretch a link tears at.
		float TearStretch = 0.0f;
		// Tuning: 0 takes Width / (Columns - 1) and Height / (Rows - 1).
		float CellWidth = 0.0f;
		float CellHeight = 0.0f;
		float StretchStrength = 10.0f;
		float ShearStrength = 0.5f;
		float BendStrength = 0.05f;
		float SpringDamping = 4.0f;
		StretchMode Mode = StretchMode::Fixed;
		bool CollideParticles = true;
		// Lab (S20): above 1, a Spring lattice's links stiffen past `CapKnee`
		// of the way from rest to this stretch by a second spring of
		// `CapRatio` times their compliance.
		float MaxStretch = 0.0f;
		float CapKnee = 0.5f;
		float CapRatio = 0.03f;
	};

	enum class AnchorRegion : uint8_t { Point, Edge, Corner, All };

	// `scene::ClothAnchor`: a target body (index into the world's bodies,
	// below 0 for the world itself) holding a region of the lattice.
	struct AnchorSpec {
		int Target = -1;
		AnchorRegion Region = AnchorRegion::Edge;
		deform::LatticeEdge Edge = deform::LatticeEdge::Top;
		int Column = 0;
		int Row = 0;
		float Strength = 1.0f;
	};

	// `deform::ClothEnergySums`: one moment of an island.
	struct EnergySums {
		double ParticleKinetic = 0.0;
		double ParticlePotential = 0.0;
		std::array<double, 5> Elastic{};
		double BodyKinetic = 0.0;
		double BodyPotential = 0.0;
		std::array<double, 3> Momentum{};

		double ElasticTotal() const {
			return Elastic[0] + Elastic[1] + Elastic[2] + Elastic[3] + Elastic[4];
		}
		double Total() const {
			return ParticleKinetic + ParticlePotential + ElasticTotal() + BodyKinetic + BodyPotential;
		}
	};

	// `deform::ClothEnergyIsland` for the lab's one group and the bodies its
	// gather ties to it, over one step.
	struct EnergyIsland {
		EnergySums Start;
		EnergySums End;
		double Air = 0.0;
		double Damping = 0.0;
		double Springs = 0.0;
		double MaxSpeed = 0.0;
		double Torn = 0.0;
		// The bodies' rise from where the solver placed them, m |g| h.
		double Place = 0.0;
		double HardError = 0.0;
		size_t Bodies = 0;
		// Inputs the meter cannot count this step: the step's own
		// (`deform::detail::EnergyInputs`), or the group rebuilt, retuned or
		// edited between steps.
		bool Uncounted = false;
		// Which of those it was, for a reader to say why a step went unjudged.
		struct Why {
			bool Written = false;
			bool NewSubstep = false;
			bool AnchorWork = false;
			bool MovingShape = false;
			bool Inertia = false;
			bool ShapeKeeping = false;
		} Reasons;
		// Every body has a mass.
		bool Weighed = true;
		bool Metered = false;

		bool Judged() const {
			return Metered && !Uncounted && Weighed;
		}
		// Above 0 the step made energy.
		double Remainder() const {
			return End.Total() - Start.Total() - (Air - Damping - Springs - MaxSpeed - Torn + Place);
		}
	};

	// What one `Cloth::Step` did.
	struct ClothStep {
		size_t Torn = 0;
		size_t Colliders = 0;
		EnergyIsland Energy;
	};

	class Cloth {
	  public:
		ClothSettings Settings;
		LatticeSpec Lattice;
		std::vector<AnchorSpec> Anchors;
		// Meter every step's energy (`StepEnergy`, `ClothEnergy`). It only
		// reads, so a metered step ends where any other does.
		bool Metered = true;
		// Lab only: called after each substep with the step's colliders,
		// the world body each came from, and how far through the step it is.
		// A probe; it must not write.
		std::function<void(
			const deform::ParticleSystem &, std::span<const deform::Collider>, std::span<const size_t>, float
		)>
			AfterSubstep;

		Cloth();
		~Cloth();
		Cloth(Cloth &&) noexcept;
		Cloth &operator=(Cloth &&) noexcept;

		// Builds the particles from `Lattice` and `Anchors`, against where the
		// world's bodies are now.
		void Build(const RigidWorld &world);

		// One step of `dt`, after the world has moved its bodies: anchors
		// follow their targets, the links are tuned, the bodies in reach are
		// gathered, the system steps, and the bodies it pushed are given the
		// impulse and placed where it left them.
		// With `substeps` above 0, the solver takes that many substeps
		// whatever `Settings::Substeps` asks (the lab's substep ticks).
		ClothStep Step(RigidWorld &world, float dt, int substeps = 0);

		// Lets go of anchor `index` without a rebuild.
		void Release(size_t index);

		// Lab only: the system itself, to set a probe on.
		deform::ParticleSystem &LabSystem() {
			return State.System;
		}
		const deform::ParticleSystem &System() const {
			return State.System;
		}
		const deform::Lattice &Grid() const {
			return State.Grid;
		}
		size_t TornLinks() const {
			return State.Torn;
		}
		// The stretch limit the last step ran with (0 for none). The engine
		// sets one only on a Fixed sheet that pushes bodies and cannot tear.
		float LimitUsed() const {
			return State.LimitUsed;
		}
		// Each particle an anchor of strength 1 holds, with where it is held.
		std::vector<std::pair<uint32_t, Vector3>> HeldTargets() const;
		// The rest each link had when built, before any Spring tuning.
		const std::vector<float> &BuiltRests() const {
			return State.BuiltRest;
		}

	  private:
		struct AnchorSlot {
			int Target = -1;
			float Strength = 1.0f;
			std::vector<uint32_t> Particles;
			std::vector<Vector3> Offsets;
			std::vector<Vector3> LastTargets;
		};
		struct GroupState {
			deform::ParticleSystem System;
			deform::Lattice Grid;
			std::vector<AnchorSlot> Anchors;
			std::vector<float> BuiltRest;
			size_t Torn = 0;
			deform::LatticeMaterial Material;
			StretchMode Mode = StretchMode::Fixed;
			bool Tuned = false;
			std::map<size_t, CFrame> LastFrames;
			std::unique_ptr<engine::deform::detail::StepEnergy> Energy;
			// Written between steps since the last metered one: built,
			// retuned or released where tethers change.
			bool Written = true;
			// Released where nothing else changes: the meter reads the start
			// again (the freed particles now hold energy) and still judges it.
			bool Refresh = false;
			float LimitUsed = 0.0f;
			// Lab: the last step's substep.
			float LastSubstep = 0.0f;
		};
		GroupState State;

		bool Tune();
		void Retether();
		void UntetherSprings();
	};
}

#pragma once

// Scenario presets: each builds a world, a cloth and a script, and `Scene`
// steps them a tick at a time and measures what the engine's cases measure.
//
//     Options options;
//     options.Scenario = "catch";
//     Scene scene = MakeScene(options);
//     while (!scene.Done()) scene.Advance();
//     scene.Result.Rebound / scene.Result.Speed;

#include "Cloth.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace complexsims {

	// How a pushed body meets the cloth inside a tick.
	enum class Coupling : uint8_t {
		// The engine's: the body moves on its own path through the step and is
		// told `Told x m / dt` once at its end.
		Today,
		// `ClothSettings::CarryPushed`: carried through the substeps.
		Carried,
		// The engine probes' stand-in for a carry: the tick split into one
		// cloth step a substep, one solver substep each, the rigid world
		// stepping the body between them (the engine runs 720 ticks at 1
		// substep for the same thing).
		Subticks,
	};

	// What a run asks for. Unset fields take the scenario's own values.
	struct Options {
		std::string Scenario = "catch";
		deform::SolverKind Solver = deform::SolverKind::XPBD;
		int Rate = 60;
		complexsims::Coupling Coupling = complexsims::Coupling::Today;
		// Ticks to run; 0 takes the scenario's.
		int Ticks = 0;
		bool Metered = true;
		std::optional<float> Speed, Damping, WindDrag, Friction, Bounciness, TearStretch, Elasticity;
		std::optional<float> Strength, NetMass, SpringDamping, Pull, Thickness;
		// S20's elastic cap (`LatticeSpec::MaxStretch`, `CapKnee`, `CapRatio`).
		std::optional<float> MaxStretch, CapKnee, CapRatio;
		// Lab (S20): the ladder's ball let go this far along z from the
		// sheet's middle (0), toward a held edge at 5.
		std::optional<float> DropAt;
		// `ClothSettings::ContactBounce` and `RestSpeed` (S19), carried only.
		std::optional<float> ContactBounce, RestSpeed;
		// How far in front of the net the ball is made (1.6, as the engine's).
		std::optional<float> Spawn;
		// The ball's mass on the trampoline and the ladder (1 unless told).
		std::optional<float> BallMass;
		std::optional<int> Substeps, Iterations;
		std::optional<StretchMode> Mode;
		// ThrowIntoNet's switches: Damping 1, WindDrag 0, Friction 0; no
		// weight for cloth or ball; a floor under the net; the bottom edge held.
		std::optional<bool> Closed, Weightless, Floor, HeldBelow;
		// Lab toggles (`ClothSettings`).
		bool StretchLimit = true;
		bool Tethers = true;
		// The ball passes through the cloth: what the cloth does on its own.
		bool GhostBall = false;
	};

	// The scenarios `MakeScene` knows, in the order a picker lists them.
	const std::vector<std::string> &ScenarioNames();

	// The weight ladder (cloth-pieces.md PS2): the trampoline's sheet, and a
	// ball let go at rest `LADDER_DROP` studs over its plane. The user's video
	// drops 1, 2, 4, 8, 16 and 32 kg and the 32 tears; the plan's ladder is 1
	// to 16 with only the 16 tearing, so a rung's mass is the video's kg / 2.
	constexpr float LADDER_DROP = 20.0f;
	// The ladder's StretchStrength unless told. At the trampoline's 10 each
	// solver has a gap between masses 8 and 16, but no TearStretch lies in
	// both (VBD's 8 peaks above XPBD's 16 at 30 ticks); at 20 one does.
	constexpr float LADDER_STRENGTH = 20.0f;
	// The ladder's TearStretch unless told: inside the gap between the
	// untorn peaks of mass 8 and mass 16 under both solvers and both rates,
	// 3.329 to 3.824 x rest (README, "Weight ladder").
	constexpr float LADDER_TEAR = 3.55f;
	const std::vector<float> &LadderMasses();

	// One tick's readings.
	struct Sample {
		int Tick = 0;
		float Time = 0.0f;
		bool HasBall = false;
		Vector3 BallPosition, BallVelocity;
		// Longest whole Stretch link over its current rest, and over the rest
		// it was built with.
		float MaxStretch = 1.0f;
		float MaxStretchBuilt = 1.0f;
		// Longest link of any kind a tear reads (all but tethers) over its
		// rest, among those whole as the tick began, so the tick that tears
		// still shows the links it tore. Over the cloth's TearStretch it is
		// the share of the tear limit the video's HUD prints.
		float PeakLink = 1.0f;
		// Furthest a particle held by a strength 1 anchor is from its target.
		float AnchorDrift = 0.0f;
		size_t Torn = 0;
		// The tick's cloth steps: the first's start, the last's end, their
		// counted terms summed, and `R` their remainders summed.
		EnergyIsland Energy;
		double R = 0.0;
		// Every cloth step this tick was judged.
		bool Judged = true;
		// What the bodies' energy changed by between cloth steps (the rigid
		// world's steps), over this tick.
		double Between = 0.0;
		// Every free particle's and free body's m v.
		Vector3 Momentum;
		double Kinetic = 0.0;
	};

	// Where the energy went over a scenario's window (from `From` to the
	// end), every metered cloth step in it, in the meter's units. `Scale` is
	// the energy the window is about (the ball's entry, the band's stored
	// energy at release, the driven ball's work, the swing's drop), and each
	// term is read as a share of it.
	struct Split {
		std::string ScaleName;
		double Scale = 0.0;
		int From = 0;
		size_t Steps = 0, Judged = 0;
		// Remainders of the judged steps: above 0 the cloth step made energy.
		double R = 0.0;
		// Remainders of the steps the meter could not judge, which hold
		// their uncounted inputs (a driven body's work) and whatever else
		// those steps did.
		double Unjudged = 0.0;
		// Unjudged steps by why: written between steps, a driven (anchored
		// and moving) shape, a moving anchor, a changed substep, other.
		size_t Written = 0, MovingShape = 0, AnchorWork = 0, NewSubstep = 0, Other = 0;
		// The rigid world's steps, and the counted terms (as the meter signs
		// them: Air is gained, the rest taken; Torn is what links held as
		// they tore).
		double Between = 0.0, Air = 0.0, Damping = 0.0, Springs = 0.0, MaxSpeed = 0.0, Torn = 0.0,
			   Place = 0.0;
	};

	// The slingshot's launch: what the band held as the pouch let go and
	// what the ball left with.
	struct Launch {
		int Release = -1;
		// The band's elastic energy at the start of the release step.
		double Stored = 0.0;
		// The ball's fastest kinetic energy after release (with its spin), the
		// tick and speed, and how high it had risen since release.
		double Exit = 0.0;
		int ExitTick = -1;
		float ExitSpeed = 0.0f;
		double BallRise = 0.0;
		// The band at that tick: kinetic, elastic, and its rise in potential
		// since release.
		double BandKinetic = 0.0, BandElastic = 0.0, BandRise = 0.0;
		// The split from release to the exit tick.
		Split ToExit;
		double Efficiency() const {
			return Stored > 0.0 ? Exit / Stored : 0.0;
		}
	};

	// What a whole run did, as the engine's cases read it.
	struct Summary {
		float Speed = 0.0f;
		// The fastest the ball went along `Scene::Out` after it was thrown
		// (the engine's `Rebound`, never below 0).
		float Rebound = 0.0f;
		// How far past the net's plane along -Out the ball's centre went.
		float Depth = 0.0f;
		// The ball's centre was ever past the furthest particle along -Out.
		bool Through = false;
		float MaxStretch = 1.0f;
		float MaxStretchBuilt = 1.0f;
		// The most `Sample::PeakLink` read, and on which tick.
		float PeakLink = 1.0f;
		int PeakTick = -1;
		float AnchorDrift = 0.0f;
		size_t Torn = 0;
		int FirstTear = -1;
		// Over the hit (the engine's: from the first cloth step that told or
		// placed the ball, for a second's cloth steps and one more), the
		// ball's entry energy and what each term took.
		bool Hit = false;
		double Entry = 0.0, R = 0.0, ContactR = 0.0, FreeR = 0.0, Between = 0.0;
		double Damping = 0.0, Air = 0.0, Springs = 0.0, Place = 0.0, BallEnd = 0.0, NetEnd = 0.0;
		bool HitJudged = true;
		// Over every cloth step: how many the meter could judge, the most their
		// remainders summed to and the largest one, in the meter's units
		// (divide by `Split.Scale`).
		size_t Steps = 0, Judged = 0;
		double Made = 0.0, MostMade = -1e300, MostStep = -1e300;
		// The scenario's window and where its energy went.
		Split Energy;
		Launch Sling;
		// The stretch limit the cloth last ran with (0: none).
		float LimitUsed = 0.0f;
		Vector3 MomentumStart, MomentumEnd;
		bool MomentumKnown = false;
	};

	class Scene {
	  public:
		std::string Name;
		Options Opt;
		RigidWorld World;
		Cloth Net;
		// The thrown body, or -1 before it exists.
		int Ball = -1;
		// Which way the ball comes back, and where the net's plane lies along it.
		Vector3 Out{0.0f, 0.0f, 1.0f};
		float Plane = 0.0f;
		// The energy the split is a share of, and what it is; the window starts
		// at `SplitFrom`. A scale of 0 is set as the window opens (the
		// slingshot's stored energy) or at the end (the tear's driven work).
		double Scale = 0.0;
		std::string ScaleName;
		int SplitFrom = 0;
		// The slingshot's release tick, or -1.
		int ReleaseTick = -1;
		int Tick = 0;
		int Ticks = 0;
		// Runs before each tick: throws, drives, releases.
		std::function<void(Scene &)> Script;
		Summary Result;
		std::vector<Sample> Samples;

		float Dt() const {
			return 1.0f / float(Opt.Rate);
		}
		// The last cloth step's substep: a particle's move over it is its speed.
		float Substep() const {
			return LastSubstep;
		}
		bool Done() const {
			return Tick >= Ticks;
		}
		// One tick: the script, then the world and the cloth by `Opt.Coupling`,
		// then the readings.
		const Sample &Advance();

	  private:
		// The hit window's cloth steps left, below 0 before it opens.
		int HitLeft = -1;
		// The bodies' energy at the last cloth step's end, for `Between`.
		std::optional<double> LastBodyEnd;
		// The band's and ball's potential as the slingshot let go.
		double ReleaseBandPotential = 0.0;
		float ReleaseBallHeight = 0.0f;
		void Finish();
		// The last cloth step's substep, which turns a particle's move into speed.
		float LastSubstep = 1.0f / 240.0f;
		// Which links were torn as the last tick ended, for `PeakLink`.
		std::vector<uint8_t> TornBefore;
		void Tally(const ClothStep &step, int stepsPerSecond, Sample &sample);
		void Measure(Sample &sample);
	};

	// Builds `options.Scenario`, or the catch net for a name it does not know.
	Scene MakeScene(const Options &options);

	// Runs a scene to its end.
	Summary Run(const Options &options);

	// The engine's free sheet probe (mono.complexsims/suites/deform/tests/ParticleSystem.cpp, `fling
	// probe: a ball thrown at a free sheet at each substep count`), straight on
	// a ParticleSystem: 30 steps, then the momentum the ball and sheet carry
	// (50 thrown) and their kinetic energy (250 thrown).
	struct FreeSheet {
		double Ball = 0.0, Sheet = 0.0, BallEnergy = 0.0, SheetEnergy = 0.0;
	};
	FreeSheet FreeSheetProbe(deform::SolverKind solver, int substeps, int iterations, Coupling coupling);
}

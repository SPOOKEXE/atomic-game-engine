#pragma once

// A particle system and its two solvers: the one under cloth lattices and
// soft bodies.
//
// Particles carry a position, the position one substep ago, and an inverse
// mass (0 is immovable). Links hold two particles at a rest length with a
// compliance (0 is rigid; larger gives more), solved as XPBD with a multiplier
// accumulated over a substep's iterations, so compliance is a real stiffness
// and not a per-iteration softening. Tethers are long-range limits from a free
// particle to the held particle nearest it along the cloth, so a long lattice
// cannot stretch further than its tether slack however few iterations run.
// Anchors pull a particle to a target each substep; strength 1 pins it there.
// Colliders push particles out to `Thickness` from their surface, swept between
// where the shape began and ended the step, with Coulomb friction relative to
// the shape's own motion. Volumes keep a tetrahedron's volume, which is what
// makes a soft body hold its shape; clusters keep a lump's shape, which is what
// makes soft tissue jiggle as one.
//
// `Settings::Solver` picks how a substep is solved. XPBD projects each
// constraint in turn. VBD (vertex block descent) takes one Newton step per
// particle on the energy of everything touching it, with stiff links, tethers
// and contacts held as augmented Lagrangian constraints whose multipliers carry
// over from substep to substep, and with self contact against the `Faces`
// offset by twice the thickness; see `VertexBlockDescent.cpp`. A collider
// with a mass is pushed back under either: XPBD splits each correction with
// it, VBD gives its offset a Newton step of its own on its contacts. Volumes
// and clusters are projected the XPBD way under either.
//
//     ParticleSystem system;
//     const uint32_t a = system.AddParticle(p, 1.0f);
//     system.Links.push_back({a, b, rest, compliance, LinkKind::Stretch});
//     system.Step(dt, settings, colliders);
//
// Deterministic: every loop runs in index order, and nothing reads a clock.
//
// @tier L9 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace engine::deform {

	namespace detail {
		struct Descent;
		struct LinkOrder;
		struct FrameMath;
		class NearLists;
		class ShapeCodes;
		class SelfGrid;
		struct StepProfile;
		struct StepEnergy;
	}

	using core::CFrame;
	using core::Vector3;

	enum class LinkKind : uint8_t {
		// Along the lattice's rows and columns.
		Stretch,
		// Across a cell's diagonal.
		Shear,
		// Over two cells: resists folding.
		Bend,
		// Between two lattices joined at an edge.
		Seam,
		// A long-range limit: only pulls when longer than its rest.
		Tether,
	};

	// The piece `ParticleSystem::Pieces` names a dropped particle by: none.
	constexpr uint32_t NO_PIECE = UINT32_MAX;

	// Studs a second under which a particle counts as still, for sleep
	// (`ParticleSystem::SleepAfter`): the bound cloth-pieces.md PS10 read
	// still scraps by.
	constexpr float STILL_SPEED = 0.5f;

	// A distance constraint holding particles A and B at `Rest`.
	struct Link {
		uint32_t A = 0;
		uint32_t B = 0;
		float Rest = 0.0f;
		float Compliance = 0.0f;
		LinkKind Kind = LinkKind::Stretch;
		// A torn link no longer holds.
		bool Torn = false;
	};

	// A link's elastic cap (cloth-remake.md S20): past `Knee` studs the link
	// stiffens by a second spring of `Compliance` that only pulls, so its
	// energy is piecewise quadratic and what a load puts in past the knee is
	// stored and given back. A `Knee` of 0 is no cap.
	struct LinkCap {
		float Knee = 0.0f;
		float Compliance = 0.0f;
	};

	// Pulls one particle toward a target each substep.
	struct Anchor {
		uint32_t Particle = 0;
		Vector3 Target;
		// 1 pins the particle on the target; less pulls it that fraction of the
		// way each substep.
		float Strength = 1.0f;
		// Where the target was when the step began, for a moving target: the
		// target then moves along the straight line from here over the
		// substeps, so a fast anchor drags its cloth rather than jumping.
		std::optional<Vector3> From;
	};

	// Four particles whose signed volume is held at `Rest`.
	struct Volume {
		uint32_t Particles[4] = {};
		float Rest = 0.0f;
		float Compliance = 0.0f;
	};

	// Many tetrahedra whose summed volume is held at `Rest` by one
	// multiplier: a press can push one part in as long as another bulges.
	struct VolumeGroup {
		std::vector<std::array<uint32_t, 4>> Tets;
		float Rest = 0.0f;
		float Compliance = 0.0f;
	};

	// A lump of particles that keeps its own shape: each substep its free
	// members are pulled toward the cluster's current centre plus their
	// offset in `Shape`, by `Share`. Translational by default; with `Rotate`,
	// the shape turns with the members (Muller et al. 2005, "Meshless
	// deformations based on shape matching"): the rotation of the members'
	// best fit, found by Muller, Bender, Chentanez and Macklin 2016 ("A
	// robust method to extract the rotational part of deformations") from
	// last substep's, and `Squash` of the volume-kept linear fit mixed in so a
	// lump can squash and bulge as well as turn.
	struct Cluster {
		std::vector<uint32_t> Members;
		// Each member's place about the cluster's centre, in member order.
		std::vector<Vector3> Shape;
		float Share = 0.5f;
		bool Rotate = false;
		float Squash = 0.0f;
		// The last rotation found, which the next search starts from; the
		// first search, from nothing, runs to the end.
		glm::quat Rotation{1.0f, 0.0f, 0.0f, 0.0f};
		bool Fitted = false;
	};

	// The rotation part of `fit` (its columns), improved from `rotation` by
	// `iterations` steps of Muller et al. 2016.
	void ExtractRotation(const glm::mat3 &fit, glm::quat &rotation, int iterations);

	enum class ColliderShape : uint8_t {
		Sphere,
		Capsule,
		Box,
		// The half-space below `Frame`'s up vector.
		Plane,
	};

	// How ParticleSystem::Step solves each substep.
	enum class SolverKind : uint8_t {
		// Extended position based dynamics: each constraint projected in turn.
		XPBD,
		// Vertex block descent (Chen, Liu, Yang and Yuksel 2024) with augmented
		// Lagrangian hard constraints and a clamped friction cone (Giles, Diaz
		// and Yuksel 2025) and offset geometric self contact (Chen et al. 2025).
		VBD,
	};

	// A surface the solver does not own (a posed body, a cloth layer under this
	// one) as a plane one particle stays in front of, for the VBD solver.
	struct ContactPlane {
		uint32_t Particle = 0;
		// Which surface this is, so a contact found again next substep keeps
		// what it learned.
		uint32_t Surface = 0;
		// Where the surface is at the end of the substep, and its outward normal.
		Vector3 Point;
		Vector3 Normal{0.0f, 1.0f, 0.0f};
		// How far the surface point moves over the substep, for friction.
		Vector3 Motion;
		// How far in front of the plane the particle is kept.
		float Offset = 0.0f;
		float Friction = 0.0f;
	};

	// A shape that pushes particles out of it, passed to ParticleSystem::Step.
	struct Collider {
		ColliderShape Shape = ColliderShape::Sphere;
		// Where the shape is at the end of the step.
		CFrame Frame;
		// Box half-extents; for a sphere or capsule, X is the radius and Y the
		// capsule's half-length along the frame's up vector.
		Vector3 Size;
		// Where the shape was when the step began, for a moving shape. Each
		// substep sees it part of the way between the two, and each particle
		// is swept against it in its own frame, so a shape faster than its
		// size a frame still meets what it passes.
		std::optional<CFrame> From;
		// Above 0, the shape can be pushed back: inside the solver every
		// contact moves it as well as the cloth, by their inverse masses,
		// and Step reports in `ColliderImpulses` the momentum that gave it,
		// for the caller to give the shape.
		float Mass = 0.0f;
		// Whether contacts also turn a Box or Sphere with a Mass about its
		// centre, as a solid one of that mass: a tipped brick comes down flat
		// and a spinning one is rubbed still. Other shapes never turn.
		bool Turns = false;
		// The friction against this shape; below 0 takes Settings::Friction.
		float Friction = -1.0f;
		// For a shape with a Mass: carried through the substeps at the speed
		// its contacts leave it, as it would go between ticks, and told its
		// speed at the step's end less its speed at the start, so what a
		// contact gives the cloth it takes from the shape. Otherwise XPBD
		// keeps it on its path through the step and VBD aims it at the speed
		// its last substep left, and either tells it what its contacts moved
		// it over the step's length: under XPBD about 1/Substeps of what they
		// gave the cloth, under VBD their average over the step, so an elastic
		// sheet hit by it makes energy. `ClothSystem` carries the parts a
		// group whose lattices are all Spring pushes (cloth-remake.md D11).
		bool Carried = false;
		// For a carried shape, the speed the scene gave it since the cloth
		// last told it (its weight, a floor), in studs a second. A step meets
		// it as gaining that a substep at a time rather than all at the
		// step's start, as the scene would have, so a ball lying in a sheet
		// does not land on it each tick with a whole tick's weight.
		Vector3 Gained;
		// For a carried shape: the cloth's held particles (pinned, or on an
		// anchor of strength 1) push it under XPBD as an edge of the world
		// would, so one dropped on a held rim stands on it instead of sinking
		// through to be thrown out by the links round it (cloth-remake.md
		// S22). Off, held particles push nothing: `ClothSystem` leaves it off
		// where an anchor rides a part, which its own cloth would push.
		bool MeetsHeld = false;
		// For a carried shape, its contact loss (cloth-remake.md S19): of the
		// speed it came into the cloth at, the share the contacts may give
		// back out the way it came; below 0, none is taken. Only speed the
		// contacts give is taken: the shape is still put out of the cloth,
		// and its own path is its own.
		float Bounce = -1.0f;
		// For a carried shape, its way into the cloth so far, as the last
		// step left it (`ParticleSystem::Approaches`): the fastest velocity
		// it came in at since it last went back out, and whether it is going
		// back out.
		Vector3 Approach;
		bool Leaving = true;
	};

	// Forces, damping, substeps and contact rules for one ParticleSystem::Step.
	struct Settings {
		Vector3 Gravity{0.0f, -196.2f, 0.0f};
		Vector3 Wind;
		// How far a particle settles toward still air, per second, by drag.
		float WindDrag = 0.0f;
		// Velocity kept per second (1 keeps all of it).
		float Damping = 0.98f;
		int Substeps = 4;
		int Iterations = 1;
		// How far particles stay from colliders and from each other.
		float Thickness = 0.05f;
		// Coulomb friction against colliders and, with SelfCollision, between
		// particles: a pressed particle keeps its place on the surface while
		// its slide is under Friction times the push, and slides on less that
		// share otherwise. So cloth stays on slopes gentler than atan(Friction).
		float Friction = 0.3f;
		// Stretch past which a Stretch or Seam link tears (1.5 is half again
		// its rest length), checked as the step ends; with TearLattice, a link
		// of any kind. 0 never tears.
		float TearStretch = 0.0f;
		// Tear as a cloth lattice: links of every kind tear past TearStretch,
		// and a Shear or Bend link tears once every way round it between its
		// ends over cell sides (Stretch links) crosses a torn one, so a scrap
		// its sides cut free is free.
		bool TearLattice = false;
		bool SelfCollision = false;
		// Also test each Stretch link as a segment against sphere and capsule
		// colliders, so a bar thinner than the particle spacing cannot slip
		// between two particles.
		bool EdgeCollision = false;
		// A collider that moves further than this in one step is taken to have
		// jumped there (a teleport) and is not swept.
		float SweepLimit = 20.0f;
		// How far past its rest length a whole Stretch link may be at the end of
		// a substep, as a share of it; 0 leaves links to their compliance. Cloth
		// at this limit is as good as rigid to a pushable shape, which then
		// takes the whole of what is left of their overlap.
		float StretchLimit = 0.0f;
		// Studs a Stretch link may be past that again, whatever its rest, so a
		// finely meshed soft body can be dented as deep as a coarse one. Read
		// only with a StretchLimit.
		float StretchRoom = 0.0f;
		// Studs a second no particle may exceed; 0 for no limit.
		float MaxSpeed = 0.0f;
		// Pull partial anchors before the constraints rather than after, so
		// the constraints (a held volume) have the last word over a soft
		// retention, as tissue wants; cloth keeps them after. XPBD only: VBD
		// solves an anchor with everything else.
		bool PullFirst = false;
		SolverKind Solver = SolverKind::XPBD;
	};

	// The most substeps an authored row may ask for each 1/60 s.
	inline constexpr int MAX_SUBSTEPS_PER_SIXTIETH = 64;
	// The longest step whose substeps are counted in full: a second. A longer
	// one is junk, and takes a second's worth.
	inline constexpr int MAX_SIXTIETHS_PER_STEP = 60;

	// The substeps a step of `dt` seconds takes when a row asks for
	// `perSixtieth` each 1/60 s: as many as keep every substep within
	// 1/(60 x perSixtieth) s, and never fewer than `perSixtieth`, so a 30 tick
	// server steps cloth, soft bodies and strands as finely as a 60 tick one.
	// Exactly `perSixtieth` at 1/60 s and twice it at 1/30; a zero, negative or
	// not finite `dt` takes one sixtieth's.
	int SubstepsForStep(int perSixtieth, float dt);

	// The particles and constraints of one cloth group or soft body, and the solver step.
	class ParticleSystem {
	  public:
		ParticleSystem();
		~ParticleSystem();
		ParticleSystem(ParticleSystem &&) noexcept;
		ParticleSystem &operator=(ParticleSystem &&) noexcept;

		std::vector<Vector3> Positions;
		std::vector<Vector3> Previous;
		std::vector<float> InverseMasses;
		// Where each particle was built; self collision ignores pairs of one
		// piece built within two thicknesses of each other (VBD: within its
		// contact radius of a face or edge).
		std::vector<Vector3> RestPositions;
		std::vector<Link> Links;
		// The cloth's triangles, for `EdgeCollision`'s face test (a shape
		// smaller than a cell, a brick, is kept off the faces as well as the
		// links and particles) and VBD's self contact. A triangle with a torn
		// link along an edge is a hole, met by neither. Empty for none.
		std::vector<std::array<uint32_t, 3>> Faces;
		// Long-range limits, built by `Tether`: each pulls only when longer
		// than its rest.
		std::vector<Link> Tethers;
		std::vector<Anchor> Anchors;
		std::vector<Volume> Volumes;
		std::vector<VolumeGroup> VolumeGroups;
		std::vector<Cluster> Clusters;
		// Per particle, an acceleration added to gravity (a turning frame's
		// outward pull); empty for none.
		std::vector<Vector3> Accelerations;
		// Per collider of the last step, for colliders with a Mass, the
		// momentum the cloth gave it (mass times studs a second). A carried
		// one (`Collider::Carried`) is told its speed at the step's end less
		// its speed at the start, and what a stretch limit stopped of its way
		// in; any other how far its contacts moved it over the step, less
		// what only put it in its place (`Told`). Cloth on a table under a
		// cup holds the cup's weight and lifts it by no overlap; a sheet
		// stretched by a brick throws it back as its links do, and not as its
		// stretch limit does.
		std::vector<Vector3> ColliderImpulses;
		// Per collider of the last step, its `Collider::Approach` and
		// `Leaving` as the step left them, for the caller to hand on to the
		// next; for a shape with no contact loss, as it came.
		std::vector<Vector3> Approaches;
		std::vector<uint8_t> Leavings;
		// Per collider of the last step, how far its contacts (and for a
		// carried one, the speed they left it and `Collider::Gained`'s
		// spread) moved it inside the solver from its path (world space);
		// nothing for a carried shape no contact met. The caller places the
		// shape there, which gives it no speed, and meets it next step from
		// there (its last frame moved by this), so the overlap the solver
		// already resolved is not resolved again.
		std::vector<Vector3> ColliderShoves;
		// Per collider of the last step, how far its contacts turned it inside
		// the solver about its centre (applied after its frame's own rotation,
		// in world space), and the angular momentum they gave it, for a shape
		// that turns. The caller passes both on as it does the two above.
		std::vector<glm::quat> ColliderTurns;
		std::vector<Vector3> ColliderSpins;
		// Per particle, whether it touched a collider during the last step;
		// contact the solver does not own (a body's surface) sets it too.
		std::vector<uint8_t> Touching;
		// Per particle, whether colliders push it (and its links and faces) out;
		// empty means every particle collides. Self collision ignores it.
		std::vector<uint8_t> Collides;
		// Per link, seconds of damping on its stretching speed, solved with
		// the link (a dashpot beside the spring, its force that many seconds
		// of the link's stiffness times its speed); empty means none. Cloth
		// sets it only from a VBD Spring lattice's `Bounciness`
		// (cloth-remake.md S14). XPBD solves it in the link's own update
		// (Macklin, Muller and Chentanez 2016, eq. 26), VBD adds it to its own
		// Rayleigh damping.
		std::vector<float> LinkDampings;
		// Per link, its elastic cap, or empty for none. Cloth sets it only on
		// the links of a Spring lattice with a `MaxStretch` (S20). XPBD solves
		// the caps in a pass of their own after the links each pass, VBD
		// adds each as an energy to its particles' Newton steps, and the
		// meter counts what they hold with their link's kind.
		std::vector<LinkCap> LinkCaps;
		// Per particle, its piece: the lowest particle joined to it through
		// whole Stretch and Seam links (cloth-pieces.md), or `NO_PIECE` once
		// dropped. Empty until `FindPieces` first runs; once it has, a step
		// that tears finds them again, and in a step only self contact reads
		// them: a pair of two pieces meets however close it was built. Cloth
		// finds them as built, after a Mend and after a `Drop`; soft bodies
		// keep none.
		std::vector<uint32_t> Pieces;
		// How many pieces `Pieces` names, dropped particles not counted.
		size_t PieceCount = 0;
		// Times `FindPieces` ran since the caller last zeroed it.
		size_t PieceFinds = 0;
		// Where the Stretch and Seam links are in `Links`, which `FindPieces`
		// reads in place of every link: a 128 x 128 find takes 36 us where
		// one reading every link took 61 (the `pieces found` bench rows).
		// Made by a find that finds it empty; whoever adds, removes or
		// reorders links after a find empties it.
		std::vector<uint32_t> PieceLinks;
		// Per particle, whether `Drop` took it out of the cloth: frozen where
		// it was with inverse mass 0, every link to it torn, in no piece, out
		// of `Collides` and met by no self contact. Empty for none.
		std::vector<uint8_t> Dropped;
		// Seconds a free piece of a torn cloth stays under `STILL_SPEED`
		// before it sleeps (cloth-pieces.md PS13); 0 never sleeps, as a
		// soft body and a system nobody set it on do. Cloth sets it.
		float SleepAfter = 0.0f;
		// Per particle, whether it sleeps: its piece is free (no anchor, no
		// zero inverse mass), the system has torn and holds two pieces or
		// more, and every particle of it stayed still `SleepAfter` seconds.
		// It keeps its place with no speed, its label and its links, and the
		// step neither moves, links, meets nor self contacts it, until a step
		// finds a pushable or moving shape within reach of its piece, a still
		// shape come or gone there, another piece's particles within self
		// contact, or other settings or step length; or until `Wake`, `Drop`,
		// `Mend` or a find that gives a sleeper another piece. VBD keeps its
		// contacts aside meanwhile (`Descent::Dormant`). Empty for none.
		std::vector<uint8_t> Asleep;
		// Per particle of a torn system with a free piece, seconds it has
		// moved under `STILL_SPEED` at each step's end; empty before.
		std::vector<float> StillFor;
		// The settings and step length the sleepers went to sleep under, as
		// `SleepKey` reads them.
		uint64_t SleptUnder = 0;
		// Each sleeping piece by its label, ascending; the still shapes
		// within its reach at the last step, summed by `ShapeKey`; and the
		// box round its particles, lowest then highest corner, which nothing
		// moves while it sleeps.
		std::vector<uint32_t> SleepPieces;
		std::vector<uint64_t> SleepShapes;
		std::vector<Vector3> SleepBoxes;
		// When set, each step adds where its time went and what it looked at
		// (`src/StepProfile.hpp`). The caller keeps it; the solver never reads it.
		detail::StepProfile *Profile = nullptr;
		// When set, each step writes the energy it began and ended with and
		// what its counted losses took (`src/StepEnergy.hpp`). The caller keeps
		// it; the solver never reads it.
		detail::StepEnergy *Energy = nullptr;

		uint32_t AddParticle(const Vector3 &position, float inverseMass);

		// Adds a link at the particles' current distance.
		void Connect(uint32_t a, uint32_t b, float compliance, LinkKind kind);

		// Replaces the tethers: every free particle that `held` reaches through
		// whole Stretch, Shear and Seam links gets one to the held particle
		// nearest it along those links (Kim, Chentanez and Muller 2012, "Long
		// range attachments"). Its rest is the distance between the two where
		// they were built, along the links when `alongLinks` (a curved or
		// sewn rest shape) or straight otherwise (one flat sheet), times
		// `1 + slack`. Rebuilt with the same arguments when links tear, so a
		// torn-off flap is not held by its old path.
		void Tether(std::span<const uint32_t> held, float slack, bool alongLinks);

		// Fills `Pieces` and `PieceCount` from the links as they are: a
		// union-find over whole Stretch and Seam links in link order, the
		// lower root kept, so the answer depends only on which links are
		// whole. Shear links add nothing: a tear leaves one whole only with a
		// whole way round it (cloth-pieces.md U1).
		void FindPieces();

		// Takes `particles` out of the cloth for good (cloth-pieces.md PS7):
		// each is frozen where it is (inverse mass 0, Previous at Positions),
		// every link with an end among them torn, and `Dropped` and
		// `Collides` marked. Finds the pieces again when they were found
		// before, and sets the meter's `Fresh`. Returns how many links tore.
		size_t Drop(std::span<const uint32_t> particles);

		// Rejoins the torn links with both ends in [first, end) that may hold
		// again (cloth-pieces.md PS9): none to a dropped particle, and with
		// `stretch` over 1 none now longer than its rest times `stretch`,
		// which the next step would yank shut and tear again (U4). A Shear
		// or Bend link it rejoins whose every way round still crosses a torn
		// side tears again, as a tear leaves one. Finds the pieces again when
		// they were found before; the caller retethers and marks the meter.
		// Returns how many links of any kind it left rejoined.
		size_t Mend(uint32_t first, uint32_t end, float stretch);

		// Wakes every sleeping particle (`Asleep`) where it lies, at rest,
		// its still time restarted. For a write between steps that may move
		// or hold a sleeper; sets the meter's `Fresh` when one slept.
		void Wake();

		// How many particles sleep.
		size_t SleepingCount() const;

		// Called after each substep with its length and how far through the
		// step it began and ended (0 to 1), for contact the solver does not
		// own (a posed body's surface) to act at every substep.
		using SubstepHook = std::function<void(float h, float from, float to)>;

		// Called by the VBD solver whenever it looks for contact (at least once
		// a substep), with how far through the step the substep begins and
		// ends: adds a plane for each particle near a surface the solver does
		// not own, judged from where the particles are now. The XPBD solver
		// does not call it.
		using PlaneSource = std::function<void(float from, float to, std::vector<ContactPlane> &out)>;

		// Advances `dt` seconds in `settings.Substeps` substeps. Returns how
		// many links tore.
		size_t Step(
			float dt,
			const Settings &settings,
			std::span<const Collider> colliders,
			const SubstepHook &after = {},
			const PlaneSource &planes = {}
		);

		// Moves every particle, and what its anchors pull to, by `offset`
		// without giving it velocity.
		void Translate(const Vector3 &offset);

		size_t Count() const {
			return Positions.size();
		}

	  private:
		// One substep of `h`, with moving targets and colliders `from` to `to`
		// of the way through their motion.
		void
		Substep(float h, const Settings &settings, std::span<const Collider> colliders, float from, float to);
		// Puts particles back outside the shapes; on the substep's `last`
		// pass it also applies friction, once, against everything the shapes
		// pushed this substep.
		void Collide(
			const Settings &settings, std::span<const Collider> colliders, float from, float to, bool last
		);
		void
		CollideEdges(const Settings &settings, std::span<const Collider> colliders, float from, float to);
		void CollideEdgesWithBox(
			const Settings &settings, const Collider &collider, size_t index, float from, float to
		);
		void
		CollideFaces(const Settings &settings, std::span<const Collider> colliders, float from, float to);
		void CollideSelf(float thickness, float friction);
		// One pass over volumes and clusters, then the held region volumes.
		void ProjectShapes(float h2);
		// One pass over the held region volumes.
		void SolveVolumeGroups(float h2);
		// The XPBD multipliers zeroed for a new substep.
		void ResetMultipliers();
		// One VBD substep (`VertexBlockDescent.cpp`).
		void SubstepDescent(
			float h,
			const Settings &settings,
			std::span<const Collider> colliders,
			float from,
			float to,
			const PlaneSource &planes
		);
		// One XPBD pass over links, then tethers, in substeps of `h`.
		void PullLinks(float h);
		// One XPBD pass over `LinkCaps`, each a spring past its knee that
		// only pulls, one by one: `PullLinks` runs it after the links when
		// they are not batched (`detail::LinkBatches::Cap` when they are).
		void PullCaps(float h2);
		// Every such pass of a substep at once for each share of a system whose
		// shares nothing joins, or false where there is but one.
		bool PullApart(const Settings &settings);
		void Retether();
		// `Drop` without the find or the meter's mark.
		size_t Freeze(std::span<const uint32_t> particles);
		// After a step that tore a cloth's links: drops each particle no
		// whole Stretch or Seam link holds that no anchor or zero inverse
		// mass holds either, so a torn-off speck freezes instead of flying
		// (cloth-pieces.md D7). Returns how many links that tore.
		size_t DropLoneParticles();
		// As a step begins: wakes each sleeping piece a shape or another
		// piece may meet in it, or every one under other settings.
		void WakeTouched(float dt, const Settings &settings, std::span<const Collider> colliders);
		// As a step ends: counts each free particle's still time and puts
		// to sleep each free piece still for `SleepAfter` that no shape or
		// piece may meet in the next step.
		void Settle(float dt, const Settings &settings, std::span<const Collider> colliders);
		// For each piece `labels` names (ascending), whether a shape or
		// another piece may meet it in the next step (`touched`): a pushable
		// or moving shape within reach, or with self contact the particles of
		// a piece not named; and the still shapes within its reach summed
		// by `ShapeKey` (`shapes`). One entry a label, and two corners a
		// label of the box round its particles (`corners`).
		void QuietReach(
			std::span<const uint32_t> labels,
			float dt,
			const Settings &settings,
			std::span<const Collider> colliders,
			std::vector<uint8_t> &touched,
			std::vector<uint64_t> &shapes,
			std::vector<Vector3> &corners
		);
		// Wakes the sleeping pieces `wake` marks, one entry a `SleepPieces`
		// slot, where they lie, at rest.
		void WakePieces(const std::vector<uint8_t> &wake);
		// Whether any particle sleeps this step, and `Collides` as the caller
		// left it while the step masks the sleepers out of it.
		bool Sleeping = false;
		std::vector<uint8_t> CollidesKept;
		// Scratch, one entry a particle: per label, a piece's flags, its box
		// and its still time.
		std::vector<uint8_t> PieceFlags;
		std::vector<uint32_t> PieceSlots;
		std::vector<float> PieceStill;
		// Ends a substep with no link past `StretchLimit` and every pushable
		// shape clear of the cloth, which stays where the limit left it.
		void HoldLimits(const Settings &settings, std::span<const Collider> colliders, float from, float to);
		// Pulls whole Stretch links back to within `limit` of their rest and
		// `room` studs more.
		void LimitStretch(float limit, float room);
		// The links `LimitStretch` holds and the longest each may be.
		struct LimitedLink {
			uint32_t A = 0;
			uint32_t B = 0;
			float Most = 0.0f;
			// How far the passes have drawn its ends together.
			float Pull = 0.0f;
		};
		std::vector<LimitedLink> Limited;
		// Whether contact moves only pushable shapes, the cloth staying put.
		bool ClothHeld = false;
		// Fills `FaceWhole`.
		void MarkWholeFaces();
		// Whether a link had torn as the step began, which `MarkWholeFaces`
		// finds.
		bool AnyTorn = false;
		// Per face, whether no link along its edges has torn; empty when no
		// link has.
		std::vector<uint8_t> FaceWhole;
		// Inverse masses with pinned particles zeroed, for one substep.
		std::vector<float> Weights;
		// Each constraint's multiplier, accumulated over one substep's iterations.
		std::vector<float> LinkLambdas;
		std::vector<float> TetherLambdas;
		std::vector<float> CapLambdas;
		// `LinkCaps` as tethers with each knee for rest, for the batched pass.
		std::vector<Link> CapLinks;
		std::vector<float> VolumeLambdas;
		std::vector<float> GroupLambdas;
		std::vector<Vector3> GroupGradients;
		std::vector<uint32_t> GroupTouched;
		// How hard each shape pushed each particle out this substep
		// (shape-major), itself or through a link or face it is an end or
		// corner of, as a distance over the weight that took it, for that
		// shape's friction: a cup on a tablecloth rubs with the push of its own
		// weight, not with the table's under it.
		std::vector<float> Pushes;
		// The way out of the fixed shape that last pushed or touched each
		// particle this step (zero if none). Pressed into that shape by a
		// pushable one, a particle has nothing to give, so the pushable shape
		// takes that part of the correction whole (a cup on a tablecloth on a
		// table rests on the table instead of sinking into a light sheet);
		// along the table it is free, and the two share by weight, so neither
		// gains momentum the other did not lose.
		std::vector<Vector3> Grounds;
		// `ColliderShoves` as the substep began: where a pushed shape was then,
		// so its moves within the substep are swept like any other.
		std::vector<Vector3> SubstepShoves;
		std::vector<glm::quat> SubstepTurns;
		// Per pushable collider, how far the last substep's solve moved it and
		// turned it (an axis times radians, world space) past its path, less
		// any overlap it cleared: the speed it goes on with through the next
		// substep. A stretch limit's moves and `Collider::Gained`'s spread
		// stay out of it.
		std::vector<Vector3> ShoveDrift;
		std::vector<Vector3> TurnDrift;
		// Per pushable collider, the part of this step's moves and turns that
		// Step tells it over the step as speed: its contacts' moves, or for a
		// carried one only what a stretch limit stopped and what cloth
		// pressed into a fixed shape gave it (the rest is its `ShoveDrift` at
		// the end). The rest, an overlap cleared or cloth put back to its
		// stretch limit, is a place: the caller moves the shape there and
		// gives it no speed for it.
		std::vector<Vector3> Told;
		std::vector<Vector3> ToldTurns;
		// While a step carries a shape, per collider, what this substep's
		// contacts through cloth pressed into a fixed shape (`Grounds`) moved
		// and turned it: told over the step, never carried, or cloth yanked
		// from under a cup rams it along at the cloth's speed. XPBD only: VBD
		// carries it, its descent giving the shape that push as a force
		// against its inertia (cloth-remake.md S13).
		std::vector<Vector3> GroundShoves;
		std::vector<Vector3> GroundTurns;
		// Adds to `GroundShoves` and `GroundTurns` how far a contact moved and
		// turned collider `c` from `before` and `turnedBefore`, when one of
		// its `particles` is pressed into a fixed shape.
		void NoteGrounded(
			size_t c,
			const Vector3 &before,
			const glm::quat &turnedBefore,
			std::initializer_list<uint32_t> particles
		);
		// Sets `ShoveDrift` and `TurnDrift` from a substep's solve, `carried`
		// and `carriedTurns` being what it began with and `path` how far
		// `Collider::Gained`'s spread moved it, and adds them to `Told` for a
		// shape `carries` leaves out (a carried one adds its `GroundShoves`).
		// Of what the contacts added, as much as `overlaps` says the shape was
		// inside the cloth as the substep began only cleared that. A carried
		// shape then takes its contact loss (`LoseContact`), `h` being the
		// substep's length and `share` the step's share a substep.
		void CarryShapes(
			std::span<const Collider> colliders,
			std::span<const Vector3> carried,
			std::span<const Vector3> carriedTurns,
			std::span<const Vector3> path,
			std::span<const float> overlaps,
			std::span<const uint8_t> carries,
			float h,
			float share
		);
		// A carried shape's contact loss (`Collider::Bounce`, XPBD only) on
		// `moved`, how far it goes on past its path from substep `h`:
		// `carried` is what it began the substep with, `path`
		// `Collider::Gained`'s spread, `pushed` what this substep's contacts
		// added and `share` the step's share a substep. Its way in is its
		// velocity as it began a substep against the push; the way out is
		// back along that.
		void LoseContact(
			const Collider &collider,
			size_t c,
			const Vector3 &carried,
			const Vector3 &path,
			const Vector3 &pushed,
			Vector3 &moved,
			float h,
			float share
		);
		// After a stretch limit's pass, which moved the pushable shapes from
		// `before` and turned them from `turnsBefore`, and the particles from
		// `Solved`: as much of each move as stopped what was left of the
		// shape's own way in (its path, `path` included, and its drift), or
		// of its way into cloth the solve moved toward it, is speed taken
		// out, added to `Told`. The rest put back cloth the solve let stretch
		// past its limit (the net coming back that threw a caught ball out at
		// a quarter of its speed).
		void KeepStopping(
			const Settings &settings,
			std::span<const Collider> colliders,
			float from,
			float to,
			std::span<const Vector3> before,
			std::span<const glm::quat> turnsBefore,
			std::span<const Vector3> path
		);
		// The particles as the solve left them, before a stretch limit's pass.
		std::vector<Vector3> Solved;
		// How deep inside the cloth's thickness collider `c` was as the
		// substep beginning `from` of the way through the step began, by its
		// particles.
		float Overlap(const Settings &settings, const Collider &collider, size_t c, float from) const;
		// Where the particles were as the step began, kept with a StretchLimit,
		// and how many substeps that is ago at the end of this one.
		std::vector<Vector3> StepStart;
		float SubstepsDone = 1.0f;
		// Moves the point `arm` of pushable collider `c` (from its centre, in
		// its own frame) by `by` in world space, with one impulse there.
		// `frame` is how it stands, not yet shoved, and is turned with it.
		void PushShape(
			size_t c,
			const Collider &collider,
			detail::FrameMath &frame,
			const Vector3 &arm,
			const Vector3 &by
		);
		// Turns it by `by`, an axis times radians in world space.
		void TurnShape(size_t c, const Collider &collider, detail::FrameMath &frame, const Vector3 &by);
		// How collider `c` stands `t` of the way through the step, turned by
		// `turns` but not shoved.
		static detail::FrameMath
		Standing(const Collider &collider, const std::vector<glm::quat> &turns, size_t c, float t);
		// Each particle in a shape's own frame. The face pass turns every
		// particle up front; a link pass turns one when it first needs it,
		// an entry holding for the pass `LocalPasses` names (`LocalPass`
		// counts them; 0 is none).
		std::vector<Vector3> FaceLocal;
		std::vector<uint32_t> LocalPasses;
		uint32_t LocalPass = 0;
		// Starts a pass over `FaceLocal`, returning its number.
		uint32_t NextLocalPass();
		// The part of a move `d` that would press particle `i` into the fixed
		// shape under it.
		Vector3 Held(uint32_t i, const Vector3 &d) const {
			if (i >= Grounds.size()) return Vector3();
			const float into = d.Dot(Grounds[i]);
			return into < 0.0f ? Grounds[i] * into : Vector3();
		}
		// A particle's weight against a pushable shape that moves it along
		// `out` (a unit vector): none straight into a fixed shape under it, its
		// own along that shape.
		float WeightAgainst(uint32_t i, float shoveWeight, const Vector3 &out) const {
			if (ClothHeld) return 0.0f;
			if (shoveWeight <= 0.0f || i >= Grounds.size()) return Weights[i];
			return Weights[i] * (1.0f + std::min(out.Dot(Grounds[i]), 0.0f));
		}
		// One over a collider's mass, 0 for one that cannot be pushed.
		static float ShoveWeight(const Collider &collider) {
			return collider.Mass > 0.0f ? 1.0f / collider.Mass : 0.0f;
		}
		// What `Tether` was last given, to rebuild after a tear.
		std::vector<uint32_t> TetherHeld;
		float TetherSlack = 0.0f;
		bool TetherAlongLinks = false;
		// Finds the particles that press on each other, made on the first step
		// that asks, and whether it has read this step's links.
		std::unique_ptr<detail::SelfGrid> Grid;
		bool GridFollows = false;
		// Which particles are clear of the shape a contact pass is at.
		std::unique_ptr<detail::ShapeCodes> Codes;
		// What lies near each collider; made on the first step.
		std::unique_ptr<detail::NearLists> Near;
		// Which links go together; made on the first step.
		std::unique_ptr<detail::LinkOrder> Order;
		// What the VBD solver keeps between substeps; made on its first substep.
		std::unique_ptr<detail::Descent> Descent;
	};

	// The surface point nearest `point` on `collider` (at its end-of-step
	// `Frame`) and the outward normal there, with `depth` > 0 when `point` is
	// inside it.
	void ClosestOnCollider(
		const Collider &collider, const Vector3 &point, Vector3 &surface, Vector3 &normal, float &depth
	);

	// `a` moved `t` of the way to `b`: position along the line, rotation along
	// the shorter arc.
	CFrame Between(const CFrame &a, const CFrame &b, float t);

}

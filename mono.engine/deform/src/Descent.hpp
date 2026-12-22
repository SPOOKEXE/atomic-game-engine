#pragma once

// What the VBD solver (`ParticleSystem::SubstepDescent`) keeps between
// substeps, and the contacts it holds.
//
// Particles are coloured so that no link or tether joins two of one colour;
// each colour is solved at once (on the job system when it is large enough),
// every particle's new place written aside and only committed when the whole
// colour is done, so a contact between two particles of one colour reads the
// same positions whatever order the colour runs in.
//
// Links, tethers and contacts carry an augmented Lagrangian penalty and
// multiplier (Giles, Diaz and Yuksel 2025), kept from substep to substep and
// decayed a little each time, so the tension a hanging sheet needs is already
// there when the next substep starts instead of being found again by
// iterating.
//
// @tier L9 · shared

#include "ParticleGeometry.hpp"

#include <engine/deform/ParticleSystem.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace engine::deform::detail {

	// A link whose compliance makes it stiffer than this many times its
	// substep inertia (m / h^2) is held hard. Measured on the sawn strip and
	// the spinner: 1 and 10 hold them equally well, 100 lets the spinner's
	// strips stretch 19% instead of 5%.
	inline constexpr float HARD_RATIO = 10.0f;

	// Whether VBD holds a link of `compliance` between ends of inverse masses
	// `a` and `b` as hard in a substep of h^2 = `h2`, its stretch taken out by
	// a multiplier rather than left at what its compliance allows. The energy
	// meter counts such a link as hard too: what it stores is the solve's
	// leftover error (cloth-remake.md U11).
	inline bool HeldHard(float compliance, float a, float b, float h2) {
		const float w = a + b;
		const float mass = w > 0.0f ? 1.0f / w : 0.0f;
		return compliance * mass / h2 * HARD_RATIO < 1.0f;
	}

	// What a contact is between.
	enum class TouchKind : uint8_t {
		// A particle against a collider: the plane where it met the shape, in
		// the shape's own frame, so it moves with the shape.
		Shape,
		// A particle against a plane a `PlaneSource` gave.
		Plane,
		// A particle against a face, edge or corner of the system's own
		// surface (`Count - 1` corners).
		Feature,
		// Two edges of the surface passing near each other.
		Edges,
		// A link passing near a sphere's centre or a capsule's core, or
		// through a box's thickness.
		Link,
		// A point of a shape (a sphere's centre, points along a capsule's
		// core, a box's corners and middles) over a face of the cloth.
		Face,
	};

	// One contact. The normal force is `max(0, Penalty * C + Lambda)` with
	// `C` how far inside the offset it is; the friction force is
	// `Penalty * slide + Grip`, clamped to Friction times the normal force.
	struct Touch {
		TouchKind Kind = TouchKind::Shape;
		uint8_t Count = 1;
		uint32_t Particles[4] = {};
		// With Kind, what finds this contact again at the next search so it
		// keeps its multipliers: the particle (or link, or first edge) and the
		// collider, surface, feature or second edge.
		uint32_t KeyA = 0;
		uint32_t KeyB = 0;
		// Shape, Link and Face: the surface point and outward normal in the
		// shape's frame (the point kept off is the particles blended by
		// `Blend`). Plane: in the world, at the substep's end. Feature and
		// Edges: the direction found when searching, for when the two meet
		// exactly.
		Vector3 Point;
		Vector3 Normal;
		// Plane: how far the surface point moves over the substep.
		Vector3 Motion;
		// How far apart the two sides are kept.
		float Offset = 0.0f;
		// Shape, Link and Face: the collider, and each particle's share of
		// the point kept off it (1; the link's ends either side of where the
		// shape was nearest; the face's corners at the shape's point).
		uint32_t Shape = 0;
		float Blend[3] = {1.0f, 0.0f, 0.0f};
		float Friction = 0.0f;
		float Penalty = 0.0f;
		float Lambda = 0.0f;
		// The normal force it carried into the substep: what a pushable
		// shape's contact rubs with (see `SubstepDescent`).
		float Pressed = 0.0f;
		Vector3 Grip;
		// How far it was already pressing in when the substep began, which
		// AVBD's stabilisation takes out gradually rather than at once.
		float Error = 0.0f;
	};

	// A link's or tether's penalty and multiplier, and its error when the
	// substep began (its length past rest, less what its compliance allows
	// for the multiplier it starts with). A link of rest length 0 (a closed
	// seam) is a vector constraint and uses all of `Lambda` and `Error`; any
	// other uses `.X`.
	struct Dual {
		float Penalty = 0.0f;
		Vector3 Lambda{};
		Vector3 Error{};
		// This substep's, for every sweep to read: the link's mass over h^2
		// and the compliance it is held with (none for one held hard).
		float Unit = 0.0f;
		float Compliance = 0.0f;
		// How much of its penalty that compliance leaves it, as a share and as
		// a stiffness, kept with `Penalty` by Soften.
		float Soft = 1.0f;
		float Stiffness = 0.0f;

		void Soften() {
			Soft = 1.0f / (1.0f + Penalty * Compliance);
			Stiffness = Penalty * Soft;
		}
	};

	// One end of a link, in its particle's list.
	struct LinkEnd {
		uint32_t Other = 0;
		uint32_t Link = 0;
		float Rest = 0.0f;
		// A whole link that pushes and pulls toward a length, which is what
		// four at once are solved as.
		bool Plain = false;
	};

	// The VBD solver's state for one ParticleSystem.
	struct Descent {
		// What the colouring and particle lists were made for.
		uint64_t Signature = 0;
		// Particles by colour: colour c is ColourItems[ColourStart[c]] up to
		// ColourItems[ColourStart[c + 1]].
		std::vector<uint32_t> ColourStart;
		std::vector<uint32_t> ColourItems;
		// Each particle's links and tethers, in the same layout.
		std::vector<uint32_t> LinkStart;
		std::vector<uint32_t> LinkItems;
		// `LinkItems` with what this substep's sweeps read of each link.
		std::vector<LinkEnd> LinkEnds;
		std::vector<uint32_t> TetherStart;
		std::vector<uint32_t> TetherItems;
		std::vector<Dual> LinkDuals;
		std::vector<Dual> TetherDuals;

		// This substep: where each particle began, where inertia alone would
		// take it, and the substep before's motion (for the first guess).
		std::vector<Vector3> Start;
		std::vector<Vector3> Inertia;
		std::vector<Vector3> Moved;
		// Where the iterations left each particle, for the position-only sweep.
		std::vector<Vector3> Solved;
		// Partial anchors by particle, with their targets and stiffness.
		std::vector<uint32_t> AnchorStart;
		std::vector<uint32_t> AnchorItems;
		std::vector<Vector3> AnchorTargets;
		std::vector<float> AnchorStiffness;
		// Each collider's frame at the substep's start and end.
		std::vector<FrameMath> ShapeStart;
		std::vector<FrameMath> ShapeEnd;
		// How far contacts have moved each collider with a mass this step, as
		// the substep began and as it stands (`ColliderShoves`): a shape is
		// met at its frame moved by these.
		std::vector<Vector3> StartShoves;
		std::vector<Vector3> Shoves;
		// Where each such shape is headed with no contact: its shove carried
		// on at the speed the last substep's solve left it (none at a step's
		// start, the scene having given the shape the last step's).
		std::vector<Vector3> ShoveAims;
		// Both again for how contacts turned each shape that turns (about its
		// centre, after its frame's own rotation), the aim as an axis times
		// radians from `StartTurns`.
		std::vector<glm::quat> StartTurns;
		std::vector<Vector3> TurnAims;

		// Contacts, and each particle's (in the same layout as links).
		std::vector<Touch> Touches;
		std::vector<Touch> Kept;
		// The contacts sleepers had as they fell asleep (cloth-pieces.md
		// PS13), unsolved until they wake, when the search that finds them
		// again starts from what they had learned.
		std::vector<Touch> Dormant;
		std::vector<uint32_t> TouchStart;
		std::vector<uint32_t> TouchItems;
		// Those that press each collider with a mass.
		std::vector<std::vector<uint32_t>> ShapeTouches;
		std::vector<ContactPlane> Planes;
		// Where each particle was at the last search, and how far it may move
		// from there before searching again (offset contact's bound;
		// infinite without self contact).
		std::vector<Vector3> Found;
		// Each particle near the collider being searched, in its frame: where
		// it is headed and where it began.
		std::vector<std::array<Vector3, 2>> Local;
		std::vector<float> Bounds;
		std::vector<uint8_t> Clamped;
		// One colour's results before they are committed.
		std::vector<Vector3> Next;

		// The surface for self contact, rebuilt when `Faces` change: its
		// unique edges with the faces beside them, and each particle's faces
		// and edges.
		uint64_t SurfaceSignature = 0;
		std::vector<std::array<uint32_t, 2>> Edges;
		std::vector<std::array<uint32_t, 2>> EdgeFaces;
		std::vector<uint32_t> FaceStart;
		std::vector<uint32_t> FaceItems;
		std::vector<uint32_t> EdgeStart;
		std::vector<uint32_t> EdgeItems;
		std::vector<uint8_t> FaceAlive;
		std::vector<uint8_t> EdgeAlive;
		// The search's scratch: nearest distances per particle, face and edge,
		// and the grid of faces and edges.
		std::vector<float> NearestParticle;
		std::vector<float> NearestFace;
		std::vector<float> NearestEdge;
		std::vector<uint32_t> CellStart;
		std::vector<uint32_t> CellItems;
		std::vector<float> CellBoxes;
		std::vector<uint32_t> CellKeys;
		// What one share of a search found: each gap under the query it
		// measured to a face or edge, and its contacts in their order. Shares
		// are fixed runs of the search's items, so their union is the same at
		// any worker count.
		struct SearchShare {
			std::vector<std::pair<uint32_t, float>> Nearest;
			std::vector<Touch> Touches;
		};
		std::vector<SearchShare> Shares;
	};

	// Adds the offset contacts of `system`'s own surface (particle against
	// face, edge or corner, and edge against edge) within `radius` of each
	// other, with `friction`, and sets each particle's bound to 0.45 of how
	// near the nearest feature not its own is, searched within `query`.
	// `weights` are the substep's inverse masses with pins zeroed.
	void FindSelfContacts(
		const ParticleSystem &system,
		std::span<const float> weights,
		Descent &state,
		float radius,
		float query,
		float friction
	);

	// Rebuilds the surface lists when the faces changed, and marks which
	// faces and edges still hold: those of the faces `whole` marks (empty for
	// all of them).
	void PrepareSurface(const ParticleSystem &system, std::span<const uint8_t> whole, Descent &state);
}

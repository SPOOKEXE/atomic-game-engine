#pragma once

// The CPU reference of the post-skin deformation stage's kernels.
//
// `render` runs the same arithmetic as compute shaders (`deform-*.comp`) on a
// drawn mesh every frame. These functions are the oracle those shaders are
// written against: headless tests check the behaviour here, and a world with
// no renderer (a server, a headless test) evaluates a part's deformers here
// for `MeshPart:GetDeformedPositionsAsync()`.
//
// Every per-vertex result is a gather over lists built once per topology, never
// a scatter, so the GPU result does not depend on scheduling. Positions are in
// world space unless a function says otherwise.
//
// @tier L7 · shared

#include <engine/scene/deform/MeshDeformers.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::scene::meshdeform {

	// One mesh's connectivity at rest, built once per topology and rest shape.
	//
	// Vertices at one rest position (a UV seam) form a weld group and share
	// their ring, so a seam neither creases a normal nor splits a dent.
	struct Topology {
		uint32_t VertexCount = 0;
		// Three vertices per triangle, counter-clockwise seen from outside.
		std::vector<uint32_t> Triangles;
		// The lowest vertex of each vertex's weld group.
		std::vector<uint32_t> Group;
		// Per vertex (CSR, `VertexCount + 1` starts): every triangle touching its group.
		std::vector<uint32_t> TriangleStart, TriangleRing;
		// Per vertex: the triangles its normal smooths over, those within 60
		// degrees of its rest normal, so a hard edge stays hard.
		std::vector<uint32_t> NormalStart, NormalRing;
		// Per vertex: the neighbouring groups (by their lowest vertex) and the
		// clamped cotangent weight of each edge at rest.
		std::vector<uint32_t> NeighbourStart, NeighbourRing;
		std::vector<float> NeighbourWeight;
		// Per vertex: a third of the rest area of its group's triangles.
		std::vector<float> VertexArea;
		// Per vertex: its group lies on an edge with one triangle.
		std::vector<uint8_t> Boundary;
	};

	// Builds the connectivity. `restNormals` may be empty (every triangle
	// smooths into every corner).
	Topology BuildTopology(
		std::span<const glm::vec3> rest,
		std::span<const glm::vec3> restNormals,
		std::span<const uint32_t> triangles
	);

	// Per triangle: the area-weighted normal (the edge cross product, twice the
	// area long) and the position's derivatives along u and v. Pass one of the
	// normal rebuild; the GPU stores these three per triangle.
	struct TriangleFrame {
		glm::vec3 Cross{0.0f};
		glm::vec3 AlongU{0.0f};
		glm::vec3 AlongV{0.0f};
	};
	TriangleFrame FrameOfTriangle(
		const glm::vec3 &p0,
		const glm::vec3 &p1,
		const glm::vec3 &p2,
		const glm::vec2 &t0,
		const glm::vec2 &t1,
		const glm::vec2 &t2
	);

	// Normals and tangents (w the bitangent's handedness) gathered from each
	// vertex's normal ring. `uvs` may be empty, which leaves an arbitrary
	// tangent perpendicular to the normal.
	void RebuildNormals(
		const Topology &topology,
		std::span<const glm::vec3> positions,
		std::span<const glm::vec2> uvs,
		std::vector<glm::vec3> &normals,
		std::vector<glm::vec4> &tangents
	);

	// The 2x2 rest edge matrices a Tension measures against, inverted, and
	// each triangle's rest area (zero where the rest triangle is degenerate).
	struct TensionRest {
		// Per triangle, row-major `(i00, i01, i10, i11)` of `U^-1`.
		std::vector<glm::vec4> Inverse;
		std::vector<float> Area;
	};

	// Rest frames from the rest positions and UV tangents (`coordinates`
	// empty), or from `coordinates` times `scale` (the Attribute source).
	TensionRest BuildTensionRest(
		const Topology &topology,
		std::span<const glm::vec3> rest,
		std::span<const glm::vec2> uvs,
		std::span<const glm::vec2> coordinates,
		float scale
	);

	// Per triangle `(a, b, c, area)` of `C = F^T F`, `F = X U^-1`. Pass one.
	glm::vec4 TriangleStrain(
		const glm::vec4 &inverse, float area, const glm::vec3 &p0, const glm::vec3 &p1, const glm::vec3 &p2
	);

	// The output of an area-weighted mean strain tensor `(a, b, c)`:
	// `(compression, tension, cos 2phi, sin 2phi)`, phi the compression axis.
	// An isotropic strain has no axis and reports zero for both.
	glm::vec4 TensionOfStrain(float a, float b, float c);

	// Measures every vertex. `slack` is a rest compression per vertex, or empty.
	void MeasureTension(
		const Topology &topology,
		const TensionRest &rest,
		std::span<const glm::vec3> positions,
		std::span<const float> slack,
		std::vector<glm::vec4> &out
	);

	// Low-pass over `smoothingSeconds` and a hold of `memorySeconds` on
	// compression, in place on `current` against `state` (last output). With
	// `primed` false the state is taken as it comes.
	void FilterTension(
		std::span<glm::vec4> current,
		std::span<glm::vec4> state,
		float deltaSeconds,
		float smoothingSeconds,
		float memorySeconds,
		bool primed
	);

	// `engine/wrinkle`'s fold height and its derivative along the compression
	// axis, for a rest coordinate `at` (any length unit, the same as
	// `wavelength`), a unit `axis` in the same plane and a compression.
	float WrinkleHeight(
		glm::vec2 at, glm::vec2 axis, float compression, float wavelength, float sharpness, float seed
	);
	float WrinkleSlope(
		glm::vec2 at, glm::vec2 axis, float compression, float wavelength, float sharpness, float seed
	);
	// `lambda = 2 pi (B / K)^(1/4)`: the wavelength of a stiff film on a soft base.
	float WrinkleWavelength(float fabricStiffness, float substrateStiffness);

	// A narrow-band signed distance brick baked from triangles in their own frame.
	struct Brick {
		int32_t Resolution = 0;
		glm::vec3 Minimum{0.0f};
		float Cell = 0.0f;
		float Band = 0.0f;
		std::vector<float> Distances;
	};

	// Exact distances (nearest point through `core::geometry`'s triangle tree,
	// sign from the angle-weighted pseudo-normal) within a few cells of the
	// surface; past them each cell takes the nearest of its neighbours'
	// surface points, swept across the brick, with the sign from a flood fill.
	// Resolution is clamped to 12..64.
	Brick
	BakeBrick(std::span<const glm::vec3> positions, std::span<const uint32_t> triangles, int32_t resolution);

	// Trilinear distance and its gradient; outside the brick, the distance to
	// it is added and the gradient points away from it.
	float SampleBrick(const Brick &brick, const glm::vec3 &point, glm::vec3 &gradient);

	// A contactor's signed distance at a world point and its unit gradient.
	float ContactorDistance(
		const Contactor &contactor, std::span<const Brick> bricks, const glm::vec3 &point, glm::vec3 &gradient
	);

	// `k(r) = (r / r0) exp(1 - r / r0)` with `r0 = 0.3 R`, the rim profile
	// peaking at r0, faded to zero over the last 30% of the patch radius R.
	float RimProfile(float distance, float patch);

	// Per-vertex inputs of a SkinContact.
	struct ContactInputs {
		std::span<const glm::vec3> Positions;
		std::span<const glm::vec3> Normals;
		// Rest positions in world units, for SelfContact's rest distance.
		std::span<const glm::vec3> Rest;
		// 0..1 per vertex, or empty for fully soft.
		std::span<const float> Softness;
		// Region per vertex, or empty for one region.
		std::span<const uint32_t> Region;
	};

	// What a SkinContact keeps between frames.
	struct ContactState {
		std::vector<glm::vec3> Offset;
		std::vector<glm::vec3> Velocity;
		std::vector<float> Memory;
	};

	// One frame of a SkinContact.
	struct ContactResult {
		std::vector<glm::vec3> Positions;
		std::vector<float> Pressure;
		std::vector<float> Memory;
		// The target displacement before dynamics, for tests.
		std::vector<glm::vec3> Target;
		std::vector<ContactReport> Reports;
	};

	// Penetration, spread, rim, SelfContact, dynamics and outputs, as the stage
	// runs them.
	void SolveSkinContact(
		const Topology &topology,
		const SkinContact &settings,
		std::span<const Contactor> contactors,
		std::span<const Brick> bricks,
		const ContactInputs &inputs,
		float deltaSeconds,
		ContactState &state,
		ContactResult &out
	);

	// Pairs SelfContact moves: each vertex inside a surface of another region
	// (or, with one region, of a part of the mesh further than `restDistance`
	// at rest) and the point on that surface it is nearest to.
	struct SelfPair {
		uint32_t Vertex = 0;
		glm::vec3 Point{0.0f};
	};
	void FindSelfContacts(
		const Topology &topology, const ContactInputs &inputs, float restDistance, std::vector<SelfPair> &out
	);

	// The fine mesh of a WrinkleMesh: the coarse mesh split `2^subdivision`
	// along each edge, welded along shared edges, each fine vertex attached to
	// a coarse triangle by barycentric weights.
	struct WrinkleTopology {
		uint32_t CoarseVertexCount = 0;
		// The coarse mesh's triangles, three corners each, that `BaseTriangle` indexes.
		std::vector<uint32_t> CoarseTriangles;
		std::vector<uint32_t> BaseTriangle;
		std::vector<glm::vec3> Barycentric;
		// Rest coordinates in studs along the UV axes, for seeding folds.
		std::vector<glm::vec2> Coordinates;
		// Rest positions (PN-triangle points of the rest coarse mesh) and UVs.
		std::vector<glm::vec3> Rest;
		std::vector<glm::vec2> UVs;
		// Fine connectivity; its neighbour ring is the distance links.
		Topology Fine;
		// Per vertex: rest length to each neighbour in `Fine.NeighbourRing`.
		std::vector<float> EdgeRest;
		// Per vertex (CSR): the vertices across each edge its group lies on, and
		// their rest distances (the bending links).
		std::vector<uint32_t> BendStart, BendRing;
		std::vector<float> BendRest;
		// Per vertex: on an open coarse edge, so held to its attachment point.
		std::vector<uint8_t> Pinned;
		// Indices of the fine mesh to draw.
		std::vector<uint32_t> Triangles;
	};
	WrinkleTopology BuildWrinkleTopology(
		const Topology &coarse,
		std::span<const glm::vec3> rest,
		std::span<const glm::vec3> restNormals,
		std::span<const glm::vec2> uvs,
		int32_t subdivision
	);

	// A PN-triangle point (Vlachos et al. 2001) on corners `p` with normals `n`
	// at weights `w` (w.x on p0).
	glm::vec3 PnPoint(const glm::vec3 p[3], const glm::vec3 n[3], const glm::vec3 &w);

	// What a WrinkleMesh keeps between frames: each fine vertex's offset in
	// its base triangle's frame.
	struct WrinkleState {
		std::vector<glm::vec3> Offset;
	};

	// One frame of a WrinkleMesh: attachment, seeding, `Iterations` Jacobi
	// sweeps over distance and bending links, over-relaxed by 1.5, each
	// followed by the attachment and one-sided projections.
	// `tension` is per coarse vertex as `MeasureTension` writes it;
	// `radiusScale` per coarse vertex or empty.
	void SolveWrinkles(
		const WrinkleTopology &topology,
		const WrinkleMesh &settings,
		std::span<const glm::vec3> coarsePositions,
		std::span<const glm::vec3> coarseNormals,
		std::span<const glm::vec4> tension,
		std::span<const float> radiusScale,
		WrinkleState &state,
		std::vector<glm::vec3> &out
	);
}

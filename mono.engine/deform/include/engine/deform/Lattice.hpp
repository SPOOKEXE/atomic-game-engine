#pragma once

// Building cloth lattices into a `ParticleSystem`, and joining them.
//
// A lattice is a grid of `Columns` x `Rows` particles laid in its frame's XY
// plane, column-major from the -X, -Y corner: particle (c, r) sits at
// `First + r * Columns + c`. It links its rows and columns (Stretch), its cell
// diagonals (Shear) and every second particle (Bend), and lists two triangles
// per cell for drawing.
//
// Material is given the way an author thinks of cloth: `Elasticity` 0 to 1
// (0 barely stretches) and `Rigidity` 0 to 1 (1 hardly folds) for a lattice
// that keeps its size, or spring strengths for one that stretches, turned
// into compliances here so every caller maps them the same way. A built
// lattice's rest lengths and compliances can be changed in place
// (`ApplyMaterial`), so its cloth keeps moving while they change.
//
// @tier L9 · shared

#include <engine/core/types/Vector2.hpp>
#include <engine/deform/ParticleSystem.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::deform {

	enum class LatticeEdge : uint8_t {
		Bottom,
		Top,
		Left,
		Right,
	};

	// Size, resolution, placement and material of a lattice for BuildLattice.
	struct LatticeShape {
		uint32_t Columns = 16;
		uint32_t Rows = 16;
		// The lattice's full width (X) and height (Y).
		float Width = 4.0f;
		float Height = 4.0f;
		CFrame Frame;
		// Total mass, shared evenly between particles.
		float Mass = 1.0f;
		float Elasticity = 0.1f;
		float Rigidity = 0.2f;
	};

	// Where BuildLattice put a lattice in its ParticleSystem, and its draw triangles.
	struct Lattice {
		uint32_t First = 0;
		uint32_t Columns = 0;
		uint32_t Rows = 0;
		// Its links are `Links[FirstLink, EndLink)` of the system.
		uint32_t FirstLink = 0;
		uint32_t EndLink = 0;
		// Where it was built; its rest shape lies flat in this frame's XY plane.
		CFrame Frame;
		// Three particle indices per triangle, counter-clockwise seen from the
		// frame's +Z.
		std::vector<uint32_t> Triangles;

		uint32_t Particle(uint32_t column, uint32_t row) const {
			return First + row * Columns + column;
		}

		// The particles along `edge`, in increasing column or row.
		std::vector<uint32_t> Edge(LatticeEdge edge) const;
	};

	// The link compliances `Elasticity` and `Rigidity` mean.
	float StretchCompliance(float elasticity);
	float BendCompliance(float rigidity);

	// What a stretch compliance becomes for one link of `rest` length in a
	// sheet of `particles` particles weighing `mass` in all. A sheet hanging
	// under its own weight then stretches by the same share (about
	// 0.49 x Elasticity^2 at 196.2 m/s², a twentieth of it at 9.81) whatever its resolution, size
	// or mass: the strain is compliance x weight / width, the width is about
	// rest x sqrt(particles), and a 24 x 24, 4 stud, mass 1 sheet keeps the
	// compliance unscaled.
	float SheetCompliance(float compliance, float rest, size_t particles, float mass);

	// How much longer than their rest a lattice's tethers are: a little more
	// than the sheet stretches under its own weight, so they only catch what
	// the links failed to hold.
	float TetherSlack(float elasticity);

	// How far past its rest any one link goes in a lattice that pushes parts
	// back (Settings::StretchLimit): less than the sheet would stretch under
	// its own weight when elastic, so a brick is stopped by the whole sheet
	// instead of drawing out the few links it lands on.
	float StretchLimit(float elasticity);

	// What a lattice's links hold: the rest length between neighbouring
	// columns and rows, and a compliance per kind of link.
	struct LatticeMaterial {
		float CellWidth = 0.25f;
		float CellHeight = 0.25f;
		// Row links (along X), column links (along Y), cell diagonals and
		// links over two cells.
		float Across = 0.0f;
		float Up = 0.0f;
		float Diagonal = 0.0f;
		float Bend = 0.0f;

		bool operator==(const LatticeMaterial &) const = default;
	};

	// Links that keep their length: stretch from `elasticity` per
	// SheetCompliance, diagonals half as stiff, bends from `rigidity`.
	LatticeMaterial FixedMaterial(
		float cellWidth, float cellHeight, size_t particles, float mass, float elasticity, float rigidity
	);

	// The stretch compliance before SheetCompliance that makes a sheet hung by
	// one edge lengthen by about 1 / `strength` under its own weight at
	// 196.2 m/s², and by a twentieth of that at 9.81.
	float SpringCompliance(float strength);

	// Soft springs: stretch from SpringCompliance(`stretch`), diagonals and
	// bends `shear` and `bend` times as strong, each scaled to its rest by
	// SheetCompliance so the sheet's give does not depend on its resolution.
	LatticeMaterial SpringMaterial(
		float cellWidth,
		float cellHeight,
		size_t particles,
		float mass,
		float stretch,
		float shear,
		float bend
	);

	// A Spring link's elastic cap toward `maxStretch` x its rest
	// (cloth-remake.md S20): from `CAP_KNEE` of the way there it stiffens by
	// a second spring `1 / CAP_SHARE` times as stiff as itself, so a load is
	// stopped short of `maxStretch` and given back what it put in. None (a
	// knee of 0) at `maxStretch` 1 or less.
	inline constexpr float CAP_KNEE = 0.5f;
	inline constexpr float CAP_SHARE = 0.03f;
	LinkCap ElasticCap(const Link &link, float maxStretch);

	// Sets every link of `lattice` to `material`'s rest lengths and
	// compliances, and lays its particles' rest positions out at that cell
	// size in its frame (what straight tethers and self collision measure).
	// The particles themselves do not move.
	void ApplyMaterial(ParticleSystem &system, const Lattice &lattice, const LatticeMaterial &material);

	// Adds a lattice's particles, links and faces to `system`, with
	// FixedMaterial's links at the shape's cell size. Columns and rows are
	// clamped to 2..256.
	Lattice BuildLattice(ParticleSystem &system, const LatticeShape &shape);

	// A held particle of a lattice and where it is held.
	struct LatticePin {
		uint32_t Particle = 0;
		Vector3 At;
	};

	// How far `pins` stretch `lattice` from cells of `cellWidth` by
	// `cellHeight`: X the factor along its rows, Y along its columns. Fitted
	// as the affine map from the pins' rest places in the grid to where they
	// are held, so a sheet held at its corners and pulled wider, taller or
	// sheared reads its new row and column lengths. Pins along one row (or
	// column) give only X (or Y); pins along one slanted line give one factor
	// for both; fewer than two places, or any it cannot read, give 1.
	core::Vector2 PinnedStretch(
		const Lattice &lattice, std::span<const LatticePin> pins, float cellWidth, float cellHeight
	);

	// How LatticeUVs lays texture coordinates.
	enum class LatticeUVLayout : uint8_t {
		// u = column / (Columns - 1), v = 1 - row / (Rows - 1): fixed, so the
		// image stretches with the cloth.
		Rest,
		// From the lattice's centre, the current length along each row (u) and
		// each column (v) divided by the studs one image covers, centred on
		// (0.5, 0.5): every edge carries the same UV per stud however the
		// cloth stretches, and the centre's texel never moves.
		Unrolled,
	};

	// One texture coordinate per particle of a `columns` x `rows` grid laid
	// out as `Lattice` (row by row from row 0), at its current `positions`.
	std::vector<core::Vector2> LatticeUVs(
		std::span<const Vector3> positions,
		uint32_t columns,
		uint32_t rows,
		LatticeUVLayout layout,
		float studsPerImage
	);

	// Seam links between two particle runs, matched by their fraction along
	// each run (so runs of different lengths join end to end). `reversed` runs
	// `b` backwards. Rest length 0 pulls the edges together; otherwise the
	// current distance is kept.
	void Seam(
		ParticleSystem &system,
		const std::vector<uint32_t> &a,
		const std::vector<uint32_t> &b,
		bool reversed,
		float compliance,
		bool closeGap
	);
}

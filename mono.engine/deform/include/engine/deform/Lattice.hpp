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
// (0 barely stretches) and `Rigidity` 0 to 1 (1 hardly folds), turned into
// compliances here so every caller maps them the same way.
//
// @tier L9 · shared

#include <engine/deform/ParticleSystem.hpp>

#include <cstdint>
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
	// 0.49 x Elasticity^2 at standard gravity) whatever its resolution, size
	// or mass: the strain is compliance x weight / width, the width is about
	// rest x sqrt(particles), and a 24 x 24, 4 stud, mass 1 sheet keeps the
	// compliance unscaled.
	float SheetCompliance(float compliance, float rest, size_t particles, float mass);

	// How much longer than their rest a lattice's tethers are: a little more
	// than the sheet stretches under its own weight, so they only catch what
	// the links failed to hold.
	float TetherSlack(float elasticity);

	// Adds a lattice's particles, links and faces to `system`. Columns and
	// rows are clamped to 2..256.
	Lattice BuildLattice(ParticleSystem &system, const LatticeShape &shape);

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

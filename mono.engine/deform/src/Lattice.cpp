// See `engine/deform/Lattice.hpp`.

#include <engine/deform/Lattice.hpp>

#include <algorithm>
#include <cmath>

namespace engine::deform {

	std::vector<uint32_t> Lattice::Edge(LatticeEdge edge) const {
		std::vector<uint32_t> out;
		switch (edge) {
		case LatticeEdge::Bottom:
			for (uint32_t c = 0; c < Columns; ++c)
				out.push_back(Particle(c, 0));
			break;
		case LatticeEdge::Top:
			for (uint32_t c = 0; c < Columns; ++c)
				out.push_back(Particle(c, Rows - 1));
			break;
		case LatticeEdge::Left:
			for (uint32_t r = 0; r < Rows; ++r)
				out.push_back(Particle(0, r));
			break;
		case LatticeEdge::Right:
			for (uint32_t r = 0; r < Rows; ++r)
				out.push_back(Particle(Columns - 1, r));
			break;
		}
		return out;
	}

	// Squared so the useful range sits at the soft end of the slider.
	float StretchCompliance(float elasticity) {
		const float e = std::clamp(elasticity, 0.0f, 1.0f);
		return e * e * 1e-2f;
	}

	float BendCompliance(float rigidity) {
		const float r = 1.0f - std::clamp(rigidity, 0.0f, 1.0f);
		return r * r * 1.0f + 1e-6f;
	}

	Lattice BuildLattice(ParticleSystem &system, const LatticeShape &shape) {
		Lattice lattice;
		lattice.Columns = std::clamp<uint32_t>(shape.Columns, 2, 256);
		lattice.Rows = std::clamp<uint32_t>(shape.Rows, 2, 256);
		lattice.First = uint32_t(system.Count());
		const float inverseMass = float(lattice.Columns * lattice.Rows) / std::max(shape.Mass, 1e-6f);
		for (uint32_t r = 0; r < lattice.Rows; ++r) {
			for (uint32_t c = 0; c < lattice.Columns; ++c) {
				const float x = (float(c) / float(lattice.Columns - 1) - 0.5f) * shape.Width;
				const float y = (float(r) / float(lattice.Rows - 1) - 0.5f) * shape.Height;
				system.AddParticle(shape.Frame.PointToWorldSpace(Vector3(x, y, 0)), inverseMass);
			}
		}
		const float stretch = StretchCompliance(shape.Elasticity);
		const float bend = BendCompliance(shape.Rigidity);
		const uint32_t C = lattice.Columns, R = lattice.Rows;
		for (uint32_t r = 0; r < R; ++r) {
			for (uint32_t c = 0; c < C; ++c) {
				const uint32_t p = lattice.Particle(c, r);
				if (c + 1 < C) system.Connect(p, lattice.Particle(c + 1, r), stretch, LinkKind::Stretch);
				if (r + 1 < R) system.Connect(p, lattice.Particle(c, r + 1), stretch, LinkKind::Stretch);
				if (c + 1 < C && r + 1 < R) {
					system.Connect(p, lattice.Particle(c + 1, r + 1), stretch * 2.0f, LinkKind::Shear);
					system.Connect(
						lattice.Particle(c + 1, r),
						lattice.Particle(c, r + 1),
						stretch * 2.0f,
						LinkKind::Shear
					);
					const uint32_t a = p, b = lattice.Particle(c + 1, r), d = lattice.Particle(c, r + 1),
								   e = lattice.Particle(c + 1, r + 1);
					lattice.Triangles.insert(lattice.Triangles.end(), {a, b, e, a, e, d});
				}
				if (c + 2 < C) system.Connect(p, lattice.Particle(c + 2, r), bend, LinkKind::Bend);
				if (r + 2 < R) system.Connect(p, lattice.Particle(c, r + 2), bend, LinkKind::Bend);
			}
		}
		return lattice;
	}

	void Seam(
		ParticleSystem &system,
		const std::vector<uint32_t> &a,
		const std::vector<uint32_t> &b,
		bool reversed,
		float compliance,
		bool closeGap
	) {
		if (a.empty() || b.empty()) return;
		// Every particle of the longer run gets a partner on the shorter one.
		const bool aLonger = a.size() >= b.size();
		const std::vector<uint32_t> &longer = aLonger ? a : b, &shorter = aLonger ? b : a;
		for (size_t i = 0; i < longer.size(); ++i) {
			const float f = longer.size() == 1 ? 0.0f : float(i) / float(longer.size() - 1);
			size_t j = size_t(std::lround(f * float(shorter.size() - 1)));
			const bool flip = reversed;
			if (flip) j = shorter.size() - 1 - j;
			const uint32_t p = longer[i], q = shorter[j];
			if (p == q) continue;
			system.Connect(p, q, compliance, LinkKind::Seam);
			if (closeGap) system.Links.back().Rest = 0.0f;
		}
	}
}

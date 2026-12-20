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

	float SheetCompliance(float compliance, float rest, size_t particles, float mass) {
		return compliance * rest * std::sqrt(float(std::max<size_t>(particles, 1))) /
			   (4.0f * std::max(mass, 1e-6f));
	}

	float TetherSlack(float elasticity) {
		const float e = std::clamp(elasticity, 0.0f, 1.0f);
		return 0.005f + e * e * 0.5f;
	}

	float StretchLimit(float elasticity) {
		const float e = std::clamp(elasticity, 0.0f, 1.0f);
		return 0.01f + e * e * 0.2f;
	}

	LatticeMaterial FixedMaterial(
		float cellWidth, float cellHeight, size_t particles, float mass, float elasticity, float rigidity
	) {
		const float stretch = StretchCompliance(elasticity);
		const float diagonal = std::sqrt(cellWidth * cellWidth + cellHeight * cellHeight);
		LatticeMaterial material;
		material.CellWidth = cellWidth;
		material.CellHeight = cellHeight;
		material.Across = SheetCompliance(stretch, cellWidth, particles, mass);
		material.Up = SheetCompliance(stretch, cellHeight, particles, mass);
		material.Diagonal = SheetCompliance(stretch, diagonal, particles, mass) * 2.0f;
		material.Bend = BendCompliance(rigidity);
		return material;
	}

	// Measured: a 16 x 16 sheet with the default shear and bend strengths,
	// hung by its top edge at standard gravity, lengthens by about 19 times
	// its unscaled stretch compliance.
	float SpringCompliance(float strength) {
		return 1.0f / (19.0f * std::max(strength, 1e-4f));
	}

	LatticeMaterial SpringMaterial(
		float cellWidth,
		float cellHeight,
		size_t particles,
		float mass,
		float stretch,
		float shear,
		float bend
	) {
		const float base = SpringCompliance(stretch);
		const float diagonal = std::sqrt(cellWidth * cellWidth + cellHeight * cellHeight);
		// A strength of 0 leaves a link that holds nothing, not a division by 0.
		// Bends span two cells, taken at the mean of the two directions.
		constexpr float WEAKEST = 1e-4f;
		LatticeMaterial material;
		material.CellWidth = cellWidth;
		material.CellHeight = cellHeight;
		material.Across = SheetCompliance(base, cellWidth, particles, mass);
		material.Up = SheetCompliance(base, cellHeight, particles, mass);
		material.Diagonal = SheetCompliance(base, diagonal, particles, mass) / std::max(shear, WEAKEST);
		material.Bend =
			SheetCompliance(base, cellWidth + cellHeight, particles, mass) / std::max(bend, WEAKEST);
		return material;
	}

	// The lab's pick (mono.complexsims, S20): a knee half way and a spring
	// 0.03 of the link's compliance held the never-tearing ladder's heaviest
	// ball under 3 x rest under both solvers; a knee three quarters of the
	// way let XPBD past it.
	LinkCap ElasticCap(const Link &link, float maxStretch) {
		if (!(maxStretch > 1.0f) || !(link.Compliance > 0.0f)) return {};
		return {link.Rest * (1.0f + CAP_KNEE * (maxStretch - 1.0f)), link.Compliance * CAP_SHARE};
	}

	void ApplyMaterial(ParticleSystem &system, const Lattice &lattice, const LatticeMaterial &material) {
		const uint32_t C = lattice.Columns, R = lattice.Rows;
		const float w = material.CellWidth, h = material.CellHeight;
		for (uint32_t r = 0; r < R; ++r)
			for (uint32_t c = 0; c < C; ++c)
				system.RestPositions[lattice.Particle(c, r)] = lattice.Frame.PointToWorldSpace(
					Vector3((float(c) - 0.5f * float(C - 1)) * w, (float(r) - 0.5f * float(R - 1)) * h, 0)
				);
		for (uint32_t l = lattice.FirstLink; l < lattice.EndLink && l < system.Links.size(); ++l) {
			Link &link = system.Links[l];
			const auto column = [&](uint32_t p) { return int64_t((p - lattice.First) % C); };
			const auto row = [&](uint32_t p) { return int64_t((p - lattice.First) / C); };
			const float across = float(column(link.B) - column(link.A)) * w;
			const float up = float(row(link.B) - row(link.A)) * h;
			link.Rest = std::sqrt(across * across + up * up);
			switch (link.Kind) {
			case LinkKind::Stretch:
				link.Compliance = row(link.A) == row(link.B) ? material.Across : material.Up;
				break;
			case LinkKind::Shear:
				link.Compliance = material.Diagonal;
				break;
			case LinkKind::Bend:
				link.Compliance = material.Bend;
				break;
			case LinkKind::Seam:
			case LinkKind::Tether:
				break;
			}
		}
	}

	Lattice BuildLattice(ParticleSystem &system, const LatticeShape &shape) {
		Lattice lattice;
		lattice.Columns = std::clamp<uint32_t>(shape.Columns, 2, 256);
		lattice.Rows = std::clamp<uint32_t>(shape.Rows, 2, 256);
		lattice.First = uint32_t(system.Count());
		lattice.Frame = shape.Frame;
		const float inverseMass = float(lattice.Columns * lattice.Rows) / std::max(shape.Mass, 1e-6f);
		for (uint32_t r = 0; r < lattice.Rows; ++r) {
			for (uint32_t c = 0; c < lattice.Columns; ++c) {
				const float x = (float(c) / float(lattice.Columns - 1) - 0.5f) * shape.Width;
				const float y = (float(r) / float(lattice.Rows - 1) - 0.5f) * shape.Height;
				system.AddParticle(shape.Frame.PointToWorldSpace(Vector3(x, y, 0)), inverseMass);
			}
		}
		const uint32_t C = lattice.Columns, R = lattice.Rows;
		lattice.FirstLink = uint32_t(system.Links.size());
		for (uint32_t r = 0; r < R; ++r) {
			for (uint32_t c = 0; c < C; ++c) {
				const uint32_t p = lattice.Particle(c, r);
				if (c + 1 < C) system.Connect(p, lattice.Particle(c + 1, r), 0.0f, LinkKind::Stretch);
				if (r + 1 < R) system.Connect(p, lattice.Particle(c, r + 1), 0.0f, LinkKind::Stretch);
				if (c + 1 < C && r + 1 < R) {
					system.Connect(p, lattice.Particle(c + 1, r + 1), 0.0f, LinkKind::Shear);
					system.Connect(
						lattice.Particle(c + 1, r), lattice.Particle(c, r + 1), 0.0f, LinkKind::Shear
					);
					const uint32_t a = p, b = lattice.Particle(c + 1, r), d = lattice.Particle(c, r + 1),
								   e = lattice.Particle(c + 1, r + 1);
					lattice.Triangles.insert(lattice.Triangles.end(), {a, b, e, a, e, d});
					system.Faces.push_back({a, b, e});
					system.Faces.push_back({a, e, d});
				}
				if (c + 2 < C) system.Connect(p, lattice.Particle(c + 2, r), 0.0f, LinkKind::Bend);
				if (r + 2 < R) system.Connect(p, lattice.Particle(c, r + 2), 0.0f, LinkKind::Bend);
			}
		}
		lattice.EndLink = uint32_t(system.Links.size());
		ApplyMaterial(
			system,
			lattice,
			FixedMaterial(
				shape.Width / float(C - 1),
				shape.Height / float(R - 1),
				size_t(C) * R,
				shape.Mass,
				shape.Elasticity,
				shape.Rigidity
			)
		);
		return lattice;
	}

	core::Vector2 PinnedStretch(
		const Lattice &lattice, std::span<const LatticePin> pins, float cellWidth, float cellHeight
	) {
		core::Vector2 stretch(1.0f, 1.0f);
		const uint32_t count = lattice.Columns * lattice.Rows;
		// Each pin's rest place in the grid, and the means of both.
		std::vector<std::pair<float, float>> rest;
		std::vector<Vector3> held;
		for (const LatticePin &pin : pins) {
			if (pin.Particle < lattice.First || pin.Particle >= lattice.First + count) continue;
			const uint32_t local = pin.Particle - lattice.First;
			rest.emplace_back(
				float(local % lattice.Columns) * cellWidth, float(local / lattice.Columns) * cellHeight
			);
			held.push_back(pin.At);
		}
		if (rest.size() < 2) return stretch;
		double meanX = 0.0, meanY = 0.0;
		Vector3 meanAt;
		for (size_t k = 0; k < rest.size(); ++k) {
			meanX += rest[k].first;
			meanY += rest[k].second;
			meanAt = meanAt + held[k];
		}
		meanX /= double(rest.size());
		meanY /= double(rest.size());
		meanAt = meanAt / float(rest.size());
		// Least squares for At = mean + U (x - meanX) + V (y - meanY).
		double xx = 0.0, xy = 0.0, yy = 0.0, spread = 0.0;
		Vector3 xAt, yAt;
		for (size_t k = 0; k < rest.size(); ++k) {
			const double x = rest[k].first - meanX, y = rest[k].second - meanY;
			const Vector3 at = held[k] - meanAt;
			xx += x * x;
			xy += x * y;
			yy += y * y;
			xAt = xAt + at * float(x);
			yAt = yAt + at * float(y);
			spread += at.MagnitudeSquared();
		}
		const double scale = xx + yy;
		if (!(scale > 1e-12)) return stretch;
		// Tolerances relative to the pins' own spread, so units do not matter.
		constexpr double FLAT = 1e-6;
		const double determinant = xx * yy - xy * xy;
		const auto length = [](const Vector3 &v) { return std::sqrt(v.MagnitudeSquared()); };
		if (determinant > FLAT * scale * scale) {
			const Vector3 u = (xAt * float(yy) - yAt * float(xy)) / float(determinant);
			const Vector3 v = (yAt * float(xx) - xAt * float(xy)) / float(determinant);
			stretch = core::Vector2(length(u), length(v));
		} else if (yy <= FLAT * scale) {
			stretch.X = length(xAt / float(xx));
		} else if (xx <= FLAT * scale) {
			stretch.Y = length(yAt / float(yy));
		} else {
			const float along = float(std::sqrt(spread / scale));
			stretch = core::Vector2(along, along);
		}
		// A pin set gone degenerate (two pins dragged onto one point) must not
		// shrink the cells to nothing.
		constexpr float LEAST = 0.05f, MOST = 100.0f;
		stretch.X = std::clamp(stretch.X, LEAST, MOST);
		stretch.Y = std::clamp(stretch.Y, LEAST, MOST);
		return stretch;
	}

	std::vector<core::Vector2> LatticeUVs(
		std::span<const Vector3> positions,
		uint32_t columns,
		uint32_t rows,
		LatticeUVLayout layout,
		float studsPerImage
	) {
		std::vector<core::Vector2> uvs(size_t(columns) * rows);
		if (columns < 2 || rows < 2 || positions.size() < uvs.size()) return uvs;
		const auto at = [&](uint32_t c, uint32_t r) { return size_t(r) * columns + c; };
		switch (layout) {
		case LatticeUVLayout::Rest:
			for (uint32_t r = 0; r < rows; ++r)
				for (uint32_t c = 0; c < columns; ++c)
					uvs[at(c, r)] =
						core::Vector2(float(c) / float(columns - 1), 1.0f - float(r) / float(rows - 1));
			return uvs;
		case LatticeUVLayout::Unrolled:
			break;
		}
		const float perStud = 1.0f / std::max(studsPerImage, 1e-4f);
		// Each run's length from its first particle to each particle, less its
		// length at the run's middle (between the two middle particles when
		// the count is even), so every run is measured from the lattice's
		// centre line and a sheet growing evenly keeps its centre texel still.
		std::vector<float> along(std::max(columns, rows));
		const auto measure = [&](uint32_t count, auto particle, auto write) {
			along[0] = 0.0f;
			for (uint32_t k = 1; k < count; ++k)
				along[k] =
					along[k - 1] +
					std::sqrt((positions[particle(k)] - positions[particle(k - 1)]).MagnitudeSquared());
			const float middle =
				count % 2 == 1 ? along[count / 2] : 0.5f * (along[count / 2 - 1] + along[count / 2]);
			for (uint32_t k = 0; k < count; ++k)
				write(k, (along[k] - middle) * perStud);
		};
		for (uint32_t r = 0; r < rows; ++r)
			measure(
				columns,
				[&](uint32_t c) { return at(c, r); },
				[&](uint32_t c, float u) { uvs[at(c, r)].X = 0.5f + u; }
			);
		// Image v runs down while rows run up.
		for (uint32_t c = 0; c < columns; ++c)
			measure(
				rows,
				[&](uint32_t r) { return at(c, r); },
				[&](uint32_t r, float v) { uvs[at(c, r)].Y = 0.5f - v; }
			);
		return uvs;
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

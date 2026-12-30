// See `Shape.hpp`.

#include "Shape.hpp"

#include <algorithm>
#include <cmath>

namespace engine::scene::bake {
	Shape::Shape(const TerrainPlanet &planet, const Spread &spread, const std::vector<Crust> &crust)
		: Places(spread), Held(crust), Seed(detail::Mix(uint64_t(planet.Seed) + 0x3c6ef372fe94f82bull)) {}

	ShapePlace Shape::At(const Vec &way, double finest) const {
		const auto octaves = [&](double widest, int most) {
			int count = 1;
			while (count < most && widest * 0.5 > finest)
				widest *= 0.5, ++count;
			return count;
		};
		// The plates know nothing narrower than their places lie apart, so their borders are bent.
		const int bends = octaves(1'100.0, 9);
		const Vec bent = Unit(
			way + Vec{Hills(Seed + 1, way, 1'100.0, bends),
					  Hills(Seed + 2, way, 1'100.0, bends),
					  Hills(Seed + 3, way, 1'100.0, bends)} *
					  0.026
		);
		const int32_t near = Places.Nearest(bent);

		// The crust round there, land and sea apart, by weights that end smoothly.
		const double reach = 2.0 * Places.Apart, scale = 1.0 / (reach * reach);
		double land = 0.0, sea = 0.0, lifted = 0.0, floor = 0.0, trench = 0.0, inland = 0.0;
		double age = 0.0, rested = 0.0;
		std::array<double, 6> folds{};
		const auto add = [&](int32_t at) {
			const Vec off = Places.At[size_t(at)] - bent;
			const double left = 1.0 - Dot(off, off) * scale;
			if (left <= 0.0) return;
			const double weight = left * left * left;
			const Crust &crust = Held[size_t(at)];
			inland += weight * double(crust.Inland);
			if (crust.Land) {
				land += weight, lifted += weight * double(crust.Lifted),
					rested += weight * double(crust.Rested);
			} else
				sea += weight, floor += weight * double(crust.Height),
					trench += weight * double(crust.Trench), age += weight * double(crust.Age);
			// A way and its opposite are one fold, so their products are added up.
			const double much = weight * double(crust.Folded);
			const double x = double(crust.Fold[0]), y = double(crust.Fold[1]), z = double(crust.Fold[2]);
			folds[0] += much * x * x, folds[1] += much * y * y, folds[2] += much * z * z;
			folds[3] += much * x * y, folds[4] += much * x * z, folds[5] += much * y * z;
		};
		add(near);
		for (const int32_t beside : Places.Beside[size_t(near)])
			add(beside);
		const double total = land + sea;
		if (land > 0.0) lifted /= land, rested /= land;
		if (sea > 0.0) floor /= sea, trench /= sea, age /= sea;
		inland /= total;

		ShapePlace out;
		out.Near = near;
		// The longest way of the products, by some steps towards it.
		{
			Vec along =
				Unit({folds[0] + folds[3] * 0.31, folds[1] + folds[4] * 0.17, folds[2] + folds[5] * 0.23});
			double most = 0.0;
			for (const Vec &begin : {Vec{1.0, 0.0, 0.0}, Vec{0.0, 1.0, 0.0}, Vec{0.0, 0.0, 1.0}}) {
				Vec at = begin;
				for (int step = 0; step < 6; ++step)
					at = Unit(
						{folds[0] * at.X + folds[3] * at.Y + folds[4] * at.Z,
						 folds[3] * at.X + folds[1] * at.Y + folds[5] * at.Z,
						 folds[4] * at.X + folds[5] * at.Y + folds[2] * at.Z},
						at
					);
				const double much =
					folds[0] * at.X * at.X + folds[1] * at.Y * at.Y + folds[2] * at.Z * at.Z +
					2.0 * (folds[3] * at.X * at.Y + folds[4] * at.X * at.Z + folds[5] * at.Y * at.Z);
				if (much > most) most = much, along = at;
			}
			out.Fold = Unit(Level(along, way), Unit(Cross(way, {0.31, 0.9, 0.2})));
			out.Folded = std::clamp(most / total, 0.0, 1.0);
		}
		const double young = std::exp(-rested / 90.0);

		// Land: chains on what was lifted, and level land with low swells.
		double high = 0.0;
		const double over = std::max(lifted - 450.0, 0.0);
		if (land > 0.0) {
			const double chains = Step(150.0, 1'600.0, over);
			const double wide = 0.5 + 0.5 * Folds(Seed + 11, way, out.Fold, 260.0, 1.7);
			const double narrow =
				finest < 60.0 ? 0.5 + 0.5 * Folds(Seed + 12, way, out.Fold, 104.0, 1.9) : 0.5;
			const double peaks = Crests(Seed + 13, way, 620.0, octaves(620.0, 6));
			const double folded = Step(0.05, 0.4, out.Folded);
			const double ridge = Mix(1.6 * peaks, 0.5 * wide + 0.5 * narrow, 0.55 * folded);
			// Between the ridges lie valleys, so what is lifted is spread unevenly.
			const double uneven = Mix(1.0, 0.34 + 1.05 * ridge + 0.55 * peaks, chains);
			const int swells = octaves(2'300.0, 8);
			const double plain = std::min(lifted, 450.0) + 210.0 * Hills(Seed + 14, way, 2'300.0, swells) +
								 70.0 * Hills(Seed + 15, way, 420.0, octaves(420.0, 6));
			// Old chains are what is left of them.
			const double worn = 520.0 * out.Folded * (1.0 - chains) * (0.15 + ridge * ridge);
			high = plain + over * uneven + worn;
			// The edge of a continent lies under water, but for where a chain follows it.
			const double wideShelf = Mix(0.05, 0.3, Step(-0.7, 0.8, Hills(Seed + 16, way, 3'100.0, 2))) *
									 Mix(1.0, 0.2, Step(300.0, 1'800.0, over));
			const double rise =
				Step(-0.04, wideShelf, inland + 0.1 * Hills(Seed + 17, way, 900.0, octaves(900.0, 8)));
			high = Mix(-150.0 + 0.25 * std::min(high, 300.0), high, rise);
		}

		double deep = 0.0;
		if (sea > 0.0) {
			// The foot of a continent is filled up with what came off it.
			const double foot = Step(0.0, 0.3, -inland);
			deep = Mix(std::max(floor, -2'600.0), floor, foot) + trench;
			const double fresh = std::exp(-age / 40.0);
			deep += 150.0 * fresh * Folds(Seed + 21, way, out.Fold, 190.0, 1.4);
			deep += 260.0 * Hills(Seed + 22, way, 700.0, octaves(700.0, 7)) * foot;
			// Single drowned mountains.
			const double lone = Hills(Seed + 23, way, 260.0, 2);
			deep += 2'600.0 * Step(0.8, 1.2, lone) * foot;
		}
		const double share = Step(0.22, 0.72, land / total);
		out.Height = land <= 0.0 ? deep : sea <= 0.0 ? high : Mix(deep, high, share);
		out.Height -= Shift;
		out.Steep =
			Mix(0.3, 1.0, std::max(young, 0.35 * out.Folded)) * Mix(0.75, 1.0, Step(0.0, 1'500.0, over));
		out.Rock = std::clamp(
			0.45 + 0.3 * Hills(Seed + 18, way, 900.0, octaves(900.0, 6)) + 0.25 * Step(200.0, 2'500.0, over) +
				0.2 * out.Folded * Folds(Seed + 19, way, out.Fold, 70.0, 2.3),
			0.0,
			1.0
		);
		// What a fold is worth to the ground: old ones less and less.
		out.Folded *= std::exp(-rested / 260.0) * share;
		return out;
	}
}

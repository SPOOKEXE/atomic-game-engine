#pragma once

// Vectors, and noise over the ball, for the bake of a planet's map.
//
// Only the bake's file counts, so unlike the ground it may use any maths. `CMakeLists.txt`
// compiles it with the ground's files all the same, because it shares their noise, and so all of
// the bake's files are compiled alike.
//
// @tier L7 · shared

#include "../PlanetGrid.hpp"
#include "../PlanetNoise.hpp"

#include <engine/parallel/Jobs.hpp>
#include <engine/scene/planets/PlanetBake.hpp>

#include <cmath>
#include <functional>

namespace engine::scene::bake {
	using namespace engine::scene::detail;

	struct Vec {
		double X = 0.0, Y = 0.0, Z = 0.0;

		Vec operator+(const Vec &by) const {
			return {X + by.X, Y + by.Y, Z + by.Z};
		}
		Vec operator-(const Vec &by) const {
			return {X - by.X, Y - by.Y, Z - by.Z};
		}
		Vec operator*(double by) const {
			return {X * by, Y * by, Z * by};
		}
		Vec &operator+=(const Vec &by) {
			return *this = *this + by;
		}
	};
	inline double Dot(const Vec &a, const Vec &b) {
		return a.X * b.X + a.Y * b.Y + a.Z * b.Z;
	}
	inline Vec Cross(const Vec &a, const Vec &b) {
		return {a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X};
	}
	inline double Length(const Vec &of) {
		return std::sqrt(Dot(of, of));
	}
	// Of length one, or `other` where there is no way.
	inline Vec Unit(const Vec &of, const Vec &other = {0.0, 1.0, 0.0}) {
		const double length = Length(of);
		return length > 1.0e-12 ? of * (1.0 / length) : other;
	}
	// What of it lies along the ground at `up`.
	inline Vec Level(const Vec &of, const Vec &up) {
		return of - up * Dot(of, up);
	}
	inline PlanetPlace Place(const Vec &of) {
		return {of.X, of.Y, of.Z};
	}
	inline Vec VecOf(const PlanetPlace &of) {
		return {of[0], of[1], of[2]};
	}

	// Rolling noise at a way out, about -1 to 1, its widest wave `kilometres` long on Earth.
	inline constexpr double EARTH = 6'370.0;
	inline double Hills(uint64_t seed, const Vec &way, double kilometres, int octaves) {
		const double by = EARTH / kilometres;
		return Rolling(seed, std::array<double, 3>{way.X * by, way.Y * by, way.Z * by}, octaves) * 1.6;
	}
	// 0 to 1, high along lines that run together and part.
	inline double Crests(uint64_t seed, const Vec &way, double kilometres, int octaves) {
		double sum = 0.0, total = 0.0, height = 1.0;
		for (int octave = 0; octave < octaves; ++octave) {
			const double by = EARTH / kilometres;
			const double bend = Noise(
				seed + uint64_t(octave) * 0x8ebc6af09c88c6e3ull,
				way.X * by + 5.3 * octave,
				way.Y * by - 3.1 * octave,
				way.Z * by + 1.7 * octave
			);
			const double crest = std::max(1.0 - 2.0 * std::sqrt(bend * bend + 0.0004), 0.0);
			sum += height * crest * crest, total += height;
			height *= 0.5, kilometres *= 0.49;
		}
		return sum / total;
	}

	// Noise that is drawn out along `along`: waves across it `kilometres` apart, each patch of
	// them with a beat of its own. About -1 to 1.
	inline double Folds(uint64_t seed, const Vec &way, const Vec &along, double kilometres, double patch) {
		const double by = EARTH / (kilometres * patch);
		const Vec across = Cross(way, along) * patch;
		const double x = way.X * by, y = way.Y * by, z = way.Z * by;
		const double lowX = std::floor(x), lowY = std::floor(y), lowZ = std::floor(z);
		const double u = x - lowX, v = y - lowY, w = z - lowZ;
		const double shareX = Smooth(u), shareY = Smooth(v), shareZ = Smooth(w);
		double sum = 0.0;
		for (int corner = 0; corner < 8; ++corner) {
			const int right = corner & 1, up = corner >> 1 & 1, on = corner >> 2;
			const uint64_t hash = Hash(seed, int64_t(lowX) + right, int64_t(lowY) + up, int64_t(lowZ) + on);
			const double weight = (right != 0 ? shareX : 1.0 - shareX) * (up != 0 ? shareY : 1.0 - shareY) *
								  (on != 0 ? shareZ : 1.0 - shareZ);
			const Vec from{u - right, v - up, w - on};
			sum += weight * WaveOf(Dot(from, across) + 0.32 * Part(hash, 0)).Cosine;
		}
		return sum;
	}

	// Runs `with(index)` for each of `count`, on all workers.
	template <class F> void Each(size_t count, size_t grain, F &&with) {
		parallel::Jobs::For(
			count,
			grain,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; ++index)
					with(index);
			},
			grain * 2
		);
	}

	// Whether somebody wants the bake to end, and who is told how far it is.
	struct Watch {
		const PlanetBakeOptions &Options;

		bool Stopped() const {
			return Options.Stop != nullptr && Options.Stop->load(std::memory_order_relaxed);
		}
		// @return Whether to go on.
		bool Tell(PlanetBakeStep step, double share) const {
			if (Stopped()) return false;
			if (Options.Progress) Options.Progress(step, float(share));
			return true;
		}
	};

	// As above, for what takes seconds on a large map: leaves the rest out once it is stopped.
	//
	// @return False when it was stopped, and then not everything was run.
	template <class F> bool Each(size_t count, size_t grain, const Watch &watch, F &&with) {
		parallel::Jobs::For(
			count,
			grain,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; ++index) {
					if (index % 256 == 0 && watch.Stopped()) return;
					with(index);
				}
			},
			grain * 2
		);
		return !watch.Stopped();
	}
}

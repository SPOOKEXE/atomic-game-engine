#pragma once

// Seeded value noise over the plane, the same bits on every machine.
//
// Integer hashing picks the lattice values and only adds, multiplies and floors
// combine them, so two hosts that evaluate one coordinate agree exactly. Terrain
// heights, climates and plant patches all need that: each machine works them out
// for itself.
//
// This is not `math.noise`, which is Perlin's table and stays with the script
// surface it copies.
//
// @tier L1 · shared

#include <cstdint>

namespace engine::core::math::noise {

	// SplitMix64's step: one well mixed 64-bit value from another.
	//
	// @threadsafe
	uint64_t Mix(uint64_t value);

	// Smoothly interpolated value noise in `[-1, 1]`, one lattice unit wide.
	//
	// @param seed   Picks the field.
	// @param octave Picks an independent lattice of the same seed.
	// @threadsafe
	double Value(uint64_t seed, double x, double y, int octave = 0);

	// Octaves of value noise, each with half the amplitude and wavelength of the
	// one before, normalised back into `[-1, 1]`.
	//
	// @param octaves One or more.
	// @param ridged  Folds each octave into sharp crests instead of round hills.
	// @threadsafe
	float Fractal(uint64_t seed, double x, double y, int octaves, bool ridged = false);
}

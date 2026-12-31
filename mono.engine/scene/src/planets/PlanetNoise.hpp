#pragma once

// Noise in three axes for the land of round bodies, with the same bits on every machine.
//
// As `GroundNoise.hpp`, whose hash and steps it uses: only for files that `CMakeLists.txt`
// compiles without fusing products.
//
// @tier L7 · shared

#include "../terrain/GroundNoise.hpp"
#include "Eight.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace engine::scene::detail {
	namespace {
		// `std::floor`, which is a call on the oldest machines we build for.
		[[maybe_unused]] double Floor(double x) {
			const auto whole = double(int64_t(x));
			return whole - (x < whole ? 1.0 : 0.0);
		}
		constexpr uint64_t HASH_X = 0x9e3779b97f4a7c15ull, HASH_Y = 0xa0761d6478bd642full,
						   HASH_Z = 0xc2b2ae3d27d4eb4full;
		[[maybe_unused]] uint64_t Hash(uint64_t seed, int64_t x, int64_t y, int64_t z) {
			return Mix(seed + uint64_t(x) * HASH_X + uint64_t(y) * HASH_Y + uint64_t(z) * HASH_Z);
		}

		// What the hashes of the eight corners of a lattice cell give, x in bit zero of the index,
		// y in one, z in two. A `Part` has 20 bits, which half of a double holds whole.
		struct alignas(64) LatticeCell {
			std::array<float, 8> A, B, C;
			// What the hash of its low corner is of, which says all there is to know of the others.
			uint64_t From;
			bool Known;
		};
		// Of the thread, as somebody who asks for one height asks for thousands beside it, and all but
		// the finest waves have the same cells for those. It costs a tenth of working them out.
		// Good until the thread asks again.
		[[maybe_unused]] const LatticeCell &LatticeOf(uint64_t seed, int64_t x, int64_t y, int64_t z) {
			constexpr int BITS = 8;
			thread_local std::array<LatticeCell, size_t(1) << BITS> kept;
			const uint64_t from = seed + uint64_t(x) * HASH_X + uint64_t(y) * HASH_Y + uint64_t(z) * HASH_Z;
			LatticeCell &cell = kept[from >> (64 - BITS)];
			if (cell.From == from && cell.Known) return cell;
			cell.From = from, cell.Known = true;
			constexpr std::array<uint64_t, 8> CORNERS{
				0,
				HASH_X,
				HASH_Y,
				HASH_X + HASH_Y,
				HASH_Z,
				HASH_X + HASH_Z,
				HASH_Y + HASH_Z,
				HASH_X + HASH_Y + HASH_Z
			};
			for (size_t corner = 0; corner < 8; ++corner) {
				const uint64_t hash = Mix(from + CORNERS[corner]);
				cell.A[corner] = float(Part(hash, 0));
				cell.B[corner] = float(Part(hash, 21));
				cell.C[corner] = float(Part(hash, 42));
			}
			return cell;
		}

		// Where a place is in its lattice cell, and how near each corner it is.
		struct InCell {
			const LatticeCell &Cell;
			// Along each axis from the low corner, and from each of the eight.
			//@{
			double U, V, W;
			Eight AlongX, AlongY, AlongZ;
			//@}
			// How much the far side of each axis counts.
			double Right, Up, On;

			ENGINE_EIGHT_INLINE InCell(uint64_t seed, double x, double y, double z)
				: InCell(seed, {x, y, z}, {Floor(x), Floor(y), Floor(z)}) {}
			ENGINE_EIGHT_INLINE
			InCell(uint64_t seed, const std::array<double, 3> &at, const std::array<double, 3> &low)
				: Cell(LatticeOf(seed, int64_t(low[0]), int64_t(low[1]), int64_t(low[2]))), U(at[0] - low[0]),
				  V(at[1] - low[1]), W(at[2] - low[2]), AlongX(Eight(U) - Eight(0, 1, 0, 1, 0, 1, 0, 1)),
				  AlongY(Eight(V) - Eight(0, 0, 1, 1, 0, 0, 1, 1)),
				  AlongZ(Eight(W) - Eight(0, 0, 0, 0, 1, 1, 1, 1)), Right(Smooth(U)), Up(Smooth(V)),
				  On(Smooth(W)) {}

			// They add up to one.
			ENGINE_EIGHT_INLINE Eight Weights() const {
				const double left = 1.0 - Right, under = 1.0 - Up, before = 1.0 - On;
				const double a = left * under, b = Right * under, c = left * Up, d = Right * Up;
				return Eight(a, b, c, d, a, b, c, d) * Eight(before, before, before, before, On, On, On, On);
			}
		};

		// Gradient noise, about -1 to 1, a hill or a hollow to a unit.
		[[maybe_unused]] double Noise(uint64_t seed, double x, double y, double z) {
			const InCell in(seed, x, y, z);
			const Eight::Lanes tall =
				(Eight(in.Cell.A.data()) * in.AlongX + Eight(in.Cell.B.data()) * in.AlongY +
				 Eight(in.Cell.C.data()) * in.AlongZ)
					.Out();
			const double before =
				Mix(Mix(tall[0], tall[1], in.Right), Mix(tall[2], tall[3], in.Right), in.Up);
			const double on = Mix(Mix(tall[4], tall[5], in.Right), Mix(tall[6], tall[7], in.Right), in.Up);
			return Mix(before, on, in.On) * 1.4;
		}

		// Three of it for little more than one, as a way to move a place by.
		[[maybe_unused]] std::array<double, 3> Noises(uint64_t seed, double x, double y, double z) {
			const InCell in(seed, x, y, z);
			const Eight weight = in.Weights();
			const Eight a = Eight(in.Cell.A.data()), b = Eight(in.Cell.B.data()), c = Eight(in.Cell.C.data());
			const Eight::Lanes first = (weight * (a * in.AlongX + b * in.AlongY + c * in.AlongZ)).Out();
			const Eight::Lanes second = (weight * (b * in.AlongX + c * in.AlongY - a * in.AlongZ)).Out();
			const Eight::Lanes third = (weight * (c * in.AlongX - a * in.AlongY + b * in.AlongZ)).Out();
			// One after the other, for the bits hang on the order.
			std::array<double, 3> sum{};
			for (size_t corner = 0; corner < 8; ++corner)
				sum[0] += first[corner], sum[1] += second[corner], sum[2] += third[corner];
			return {sum[0] * 1.4, sum[1] * 1.4, sum[2] * 1.4};
		}

		// @param seed Of the planet.
		[[maybe_unused]] uint64_t PlacesSeed(uint32_t seed) {
			return Mix(uint64_t(seed) + 3) + 5;
		}

		// A place of the map pushed about by less than a cell, or its shores and borders would
		// be as smooth as the map between its cells.
		//
		// @param seed  `PlacesSeed`.
		// @param cells How many of the map lie on the length of the radius.
		[[maybe_unused]] std::array<double, 3>
		Wavered(uint64_t seed, const std::array<double, 3> &way, double cells) {
			std::array<double, 3> out = way;
			double wave = 1.9, far = 0.75;
			for (uint64_t octave = 0; octave < 2; ++octave, wave *= 0.43, far *= 0.4) {
				const double by = cells / wave;
				const std::array<double, 3> off =
					Noises(seed + octave, way[0] * by, way[1] * by, way[2] * by);
				for (size_t axis = 0; axis < 3; ++axis)
					out[axis] += off[axis] * (far / cells);
			}
			const double one = 1.0 / std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
			return {out[0] * one, out[1] * one, out[2] * one};
		}
		// Octaves of it, each turned, so the lattice does not show. -1 to 1.
		//
		// @param at In units of the widest wave.
		[[maybe_unused]] double Rolling(uint64_t seed, std::array<double, 3> at, int octaves) {
			double sum = 0.0, total = 0.0, height = 1.0;
			for (int octave = 0; octave < octaves; ++octave) {
				sum += height * Noise(seed + uint64_t(octave) * 0xe7037ed1a0b428dbull, at[0], at[1], at[2]);
				total += height;
				height *= 0.5;
				// A turn about each axis in one, times 2.03.
				at = {
					(at[1] * 0.8 + at[2] * 0.6) * -2.03,
					(at[0] * 0.8 + at[1] * 0.36 - at[2] * 0.48) * 2.03,
					(at[0] * 0.6 - at[1] * 0.48 + at[2] * 0.64) * 2.03,
				};
			}
			return total > 0.0 ? sum / total : 0.0;
		}

		// About the sine of some whole turns, to a thousandth, with no branch to guess.
		[[maybe_unused]] double Round(double turns) {
			const double off = turns - Floor(turns + 0.5);
			const double arch = off * (8.0 - 16.0 * std::abs(off));
			return arch * (0.775 + 0.225 * std::abs(arch));
		}

		// `Furrows` on a ball: waves across `across`, which is of length one and lies along the
		// ground, moved by a part of a wave round each lattice point. The way `across` and its
		// opposite give the same height, for a fold has no front.
		//
		// @tparam N One place or eight.
		template <class N> struct Fold {
			// -1 to 1, and a quarter of a wave behind it.
			N Height, Behind;
			// How it rises, along `across`.
			N Rise;
		};
		// @param at In units of `patch` waves.
		[[maybe_unused]] Fold<double> Folds(
			uint64_t seed, const std::array<double, 3> &at, const std::array<double, 3> &across, double patch
		) {
			const InCell in(seed, at[0], at[1], at[2]);
			const Eight weight = in.Weights(), moved = 0.35;
			const Eight turns = ((in.AlongX - moved * Eight(in.Cell.A.data())) * across[0] +
								 (in.AlongY - moved * Eight(in.Cell.B.data())) * across[1] +
								 (in.AlongZ - moved * Eight(in.Cell.C.data())) * across[2]) *
								patch;
			const Eight::Lanes cosine = (weight * Round(turns + 0.25)).Out();
			const Eight::Lanes sine = (weight * Round(turns)).Out();
			// One after the other, for the bits hang on the order.
			double cosines = 0.0, sines = 0.0;
			for (size_t corner = 0; corner < 8; ++corner)
				cosines += cosine[corner], sines += sine[corner];
			return {cosines, sines, -2.0 * std::numbers::pi * sines};
		}
	}
}

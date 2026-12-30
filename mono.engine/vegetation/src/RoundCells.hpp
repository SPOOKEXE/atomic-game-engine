#pragma once

// The squares the ground of round bodies is cut into, in place of `Squares.hpp`.
//
// Each of a body's six faces has the same whole number of chunks a side, so chunks, regions,
// tiles and groves all end where a face does. A square is a little narrower away from the
// middle of its face. Distances are between feet: places at a body's zero height, in doubles
// from its middle, which are the same whoever asks and wherever the origin is.

#include "Squares.hpp"

#include <engine/scene/planets/PlanetFaces.hpp>
#include <engine/scene/terrain/RoundGround.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::vegetation {
	using scene::PlanetPlace;

	// The widest square a face is cut into whole, `1 << 5` chunks a side: a grove of far trees.
	inline constexpr int ROUND_WIDEST_SHIFT = 5;

	inline double SquaredBetween(const PlanetPlace &a, const PlanetPlace &b) {
		const double x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
		return x * x + y * y + z * z;
	}

	// Who looks or walks, as the squares near them are found.
	struct RoundEye {
		// Of `RoundCells::Bodies`.
		int32_t Body = 0;
		PlanetPlace Foot{};
		// Metres over the ground below, never less than zero, and over the body's zero height.
		double Over = 0.0;
		double Altitude = 0.0;
	};

	class RoundCells {
	  public:
		explicit RoundCells(std::shared_ptr<const scene::RoundGround> ground);

		// Whether another ground is cut into the very same squares.
		bool SameAs(const RoundCells &other) const;

		const scene::RoundGround &Ground() const {
			return *Round;
		}
		const scene::RoundGround::Body &BodyOf(ChunkKey key) const {
			return Round->Bodies()[static_cast<size_t>(key.Face) / scene::PLANET_FACES];
		}
		// `TerrainPlanet::Seed` of each body, for `PlanetSpeciesOf`.
		std::vector<uint32_t> Seeds() const;
		// Chunks on a side of a face.
		int64_t Side(ChunkKey key) const {
			return Sides[static_cast<size_t>(key.Face) / scene::PLANET_FACES];
		}
		// Metres on a side of a square of `1 << shift` chunks in the middle of a face, and the most
		// metres from its middle to a corner, anywhere.
		double Extent(ChunkKey key, int shift) const;
		double HalfDiagonal(ChunkKey key, int shift) const;

		// The way to a place in a square, `across` and `down` from 0 to 1.
		PlanetPlace WayIn(ChunkKey key, int shift, double across, double down) const;
		// The foot of the middle of a square.
		PlanetPlace MiddleOf(ChunkKey key, int shift) const;
		// Where the field of a square stands: the foot of its middle, unturned, from the origin.
		core::Vector3 FrameOf(ChunkKey key, int shift, const world::WorldPoint &zero) const;

		// @param place Metres from the world's zero.
		RoundEye EyeAt(const world::WorldPoint &place) const;
		// Appends the squares of `1 << shift` chunks that may come within `reach` metres of a foot, in
		// no order and each once.
		void Within(
			int32_t body, const PlanetPlace &foot, double reach, int shift, std::vector<ChunkKey> &out
		) const;

	  private:
		// The same where all of them are on one face, which costs far less. False says they are not.
		bool WithinFace(
			int32_t body, const PlanetPlace &foot, double reach, int shift, std::vector<ChunkKey> &out
		) const;

		std::shared_ptr<const scene::RoundGround> Round;
		std::vector<int64_t> Sides;
	};
}

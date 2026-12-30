#include "RoundCells.hpp"

#include <engine/vegetation/Streaming.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace engine::vegetation {

	namespace {
		// From the middle of a square to a corner, as a share of its side. A square's sides meet at
		// up to 120 degrees at a corner of the cube, where they are 0.82 as long as in the middle.
		constexpr double HALF_DIAGONAL = 0.8166;
	}

	double SquaredBetween(const PlanetPlace &a, const PlanetPlace &b) {
		const double x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
		return x * x + y * y + z * z;
	}

	RoundCells::RoundCells(std::shared_ptr<const scene::RoundGround> ground) : Round(std::move(ground)) {
		for (const scene::RoundGround::Body &body : Round->Bodies()) {
			const double widest =
				static_cast<double>(CHUNK_EXTENT) * double(int64_t{1} << ROUND_WIDEST_SHIFT);
			const double groves = std::ceil(body.Radius * std::numbers::pi * 0.5 / widest);
			Sides.push_back(static_cast<int64_t>(std::max(groves, 1.0)) << ROUND_WIDEST_SHIFT);
		}
	}

	std::vector<uint32_t> RoundCells::Seeds() const {
		std::vector<uint32_t> seeds;
		for (const scene::RoundGround::Body &body : Round->Bodies())
			seeds.push_back(body.Land->Planet().Seed);
		return seeds;
	}

	bool RoundCells::SameAs(const RoundCells &other) const {
		return std::ranges::equal(
			Round->Bodies(),
			other.Round->Bodies(),
			[](const scene::RoundGround::Body &a, const scene::RoundGround::Body &b) {
				return a.Middle == b.Middle && a.Radius == b.Radius;
			}
		);
	}

	double RoundCells::Extent(ChunkKey key, int shift) const {
		return BodyOf(key).Radius * std::numbers::pi * 0.5 * double(int64_t{1} << shift) / double(Side(key));
	}

	double RoundCells::HalfDiagonal(ChunkKey key, int shift) const {
		return Extent(key, shift) * HALF_DIAGONAL;
	}

	PlanetPlace RoundCells::WayIn(ChunkKey key, int shift, double across, double down) const {
		const double step = double(int64_t{1} << shift) / double(Side(key));
		return scene::PlanetWayAt(
			{static_cast<uint32_t>(key.Face) % scene::PLANET_FACES,
			 (double(key.X) + across) * step,
			 (double(key.Z) + down) * step}
		);
	}

	PlanetPlace RoundCells::MiddleOf(ChunkKey key, int shift) const {
		PlanetPlace foot = WayIn(key, shift, 0.5, 0.5);
		for (double &axis : foot)
			axis *= BodyOf(key).Radius;
		return foot;
	}

	core::Vector3 RoundCells::FrameOf(ChunkKey key, int shift, const world::WorldPoint &zero) const {
		const PlanetPlace foot = MiddleOf(key, shift);
		const PlanetPlace &middle = BodyOf(key).Middle;
		return {
			static_cast<float>(middle[0] + foot[0] - zero.X),
			static_cast<float>(middle[1] + foot[1] - zero.Y),
			static_cast<float>(middle[2] + foot[2] - zero.Z)
		};
	}

	RoundEye RoundCells::EyeAt(const world::WorldPoint &place) const {
		const PlanetPlace at{place.X, place.Y, place.Z};
		const scene::RoundGround::Body &body = Round->Nearest(at);
		const PlanetPlace way = Round->UpAt(at);
		RoundEye eye;
		eye.Body = static_cast<int32_t>(&body - Round->Bodies().data());
		for (size_t axis = 0; axis < 3; ++axis)
			eye.Foot[axis] = way[axis] * body.Radius;
		eye.Altitude = std::sqrt(SquaredBetween(at, body.Middle)) - body.Radius;
		eye.Over = std::max(eye.Altitude - body.Land->HeightAt(way), 0.0);
		return eye;
	}

	bool RoundCells::WithinFace(
		int32_t body, const PlanetPlace &foot, double reach, int shift, std::vector<ChunkKey> &out
	) const {
		const double radius = Round->Bodies()[static_cast<size_t>(body)].Radius;
		const scene::PlanetFacePlace place =
			scene::PlanetFaceAt({foot[0] / radius, foot[1] / radius, foot[2] / radius});
		const ChunkKey face{
			0, 0, body * static_cast<int32_t>(scene::PLANET_FACES) + static_cast<int32_t>(place.Face)
		};
		const double half = HalfDiagonal(face, shift), extent = Extent(face, shift);
		if (reach > radius * 0.25) return false;
		// Two columns are this much nearer than in the middle of a face, or two rows.
		constexpr double NARROWEST = 0.7;
		const double squares = static_cast<double>(Side(face) >> shift);
		const double beyond = (reach + half) / (extent * NARROWEST);
		const double x = place.Across * squares, z = place.Down * squares;
		if (std::min(x, z) < beyond || std::max(x, z) + beyond > squares) return false;
		const double least = (reach + half) * (reach + half);
		const auto lowX = static_cast<int64_t>(x - beyond), highX = static_cast<int64_t>(x + beyond),
				   lowZ = static_cast<int64_t>(z - beyond), highZ = static_cast<int64_t>(z + beyond);
		std::vector<double> rows;
		for (int64_t row = lowZ; row <= highZ; ++row)
			rows.push_back(scene::PlanetTangentAt((static_cast<double>(row) + 0.5) / squares));
		for (int64_t column = lowX; column <= highX; ++column) {
			const double across = scene::PlanetTangentAt((static_cast<double>(column) + 0.5) / squares);
			for (int64_t row = lowZ; row <= highZ; ++row) {
				PlanetPlace middle =
					scene::PlanetWayBetween(place.Face, across, rows[static_cast<size_t>(row - lowZ)]);
				for (double &axis : middle)
					axis *= radius;
				if (SquaredBetween(foot, middle) <= least) out.push_back({column, row, face.Face});
			}
		}
		return true;
	}

	void RoundCells::Within(
		int32_t body, const PlanetPlace &foot, double reach, int shift, std::vector<ChunkKey> &out
	) const {
		if (!(reach >= 0.0) || !std::isfinite(foot[0] + foot[1] + foot[2])) return;
		if (WithinFace(body, foot, reach, shift, out)) return;
		// Squares that a square of the grid of `shift` is halved from: a face first, as wide as the
		// power of two over its side.
		struct Node {
			ChunkKey Key;
			int Shift;
		};
		std::vector<Node> open;
		for (int32_t face = 0; face < static_cast<int32_t>(scene::PLANET_FACES); ++face) {
			const ChunkKey key{0, 0, body * static_cast<int32_t>(scene::PLANET_FACES) + face};
			int whole = shift;
			while ((int64_t{1} << whole) < Side(key))
				++whole;
			open.push_back({key, whole});
		}
		while (!open.empty()) {
			const auto [key, wide] = open.back();
			open.pop_back();
			// Past the edge of the face, whose side need not be a power of two.
			if ((key.X << wide) >= Side(key) || (key.Z << wide) >= Side(key)) continue;
			// One that is no small part of the ball bends, and one that hangs over the edge has its
			// middle off the face, so neither says how near it is.
			const double half = HalfDiagonal(key, wide);
			const bool whole = std::max(key.X + 1, key.Z + 1) << wide <= Side(key);
			if (whole && half < BodyOf(key).Radius * 0.25) {
				const double least = reach + half;
				if (SquaredBetween(foot, MiddleOf(key, wide)) > least * least) continue;
			}
			if (wide == shift) {
				out.push_back(key);
				continue;
			}
			for (int64_t z = 0; z < 2; ++z)
				for (int64_t x = 0; x < 2; ++x)
					open.push_back({{key.X * 2 + x, key.Z * 2 + z, key.Face}, wide - 1});
		}
	}
}

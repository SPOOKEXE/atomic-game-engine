#include "Packed.hpp"

#include <engine/core/math/Raster.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

// Contraction is also turned off for this file in `core/CMakeLists.txt`;
// the pragma covers a compiler that honours it and ignores the flag.
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace engine::core::math::raster {

	namespace {
		// One `width`-byte value `index` places into the run at `offset`.
		bool Holds(size_t length, uint64_t offset, uint64_t index, uint64_t width) {
			return RecordsFit(length, offset, index + 1, width, width);
		}

		double F32(ConstBytes bytes, uint64_t at) {
			float value = 0;
			std::memcpy(&value, bytes.data() + at, 4);
			return double(value);
		}

		uint32_t U32(ConstBytes bytes, uint64_t at) {
			uint32_t value = 0;
			std::memcpy(&value, bytes.data() + at, 4);
			return value;
		}

		double F64(ConstBytes bytes, uint64_t at) {
			double value = 0;
			std::memcpy(&value, bytes.data() + at, 8);
			return value;
		}

		// The Luau loop's hash key, collisions and all.
		int64_t Key(int64_t ix, int64_t iy, int64_t iz) {
			return (ix + 512) + (iy + 512) * 1024 + (iz + 512) * 1048576;
		}

		double Clamp(double value, double low, double high) {
			return value < low ? low : (value > high ? high : value);
		}

		constexpr uint64_t FIELDS = 9;
	}

	std::optional<bool> Capsules(
		Bytes pixels,
		uint32_t width,
		uint32_t height,
		uint32_t tile,
		ConstBytes meshBytes,
		const SurfaceStreams &mesh,
		ConstBytes values,
		ConstBytes capsules,
		uint32_t capsuleCount,
		ConstBytes kinds,
		double cell,
		bool channels
	) {
		if (!(cell > 0.0) || !Fits(pixels.size(), Words(Product(width, height)))) return std::nullopt;
		if (!Fits(capsules.size(), Words(capsuleCount * FIELDS))) return std::nullopt;
		if (!RecordsFit(meshBytes.size(), mesh.Triangles, mesh.TriangleCount, 12, 12)) return std::nullopt;
		std::vector<std::byte> meshCopy;
		meshBytes = Unshared(meshBytes, pixels, meshCopy);

		// Everything a pass could read, checked before anything is written.
		for (uint32_t i = 0; i < capsuleCount; ++i) {
			const double kind = F32(capsules, (uint64_t(i) * FIELDS + 8) * 4);
			if (!(kind >= 0.0 && kind <= double(UINT32_MAX)) || std::floor(kind) != kind) return std::nullopt;
			if (channels ? kind > 3.0 : !Holds(kinds.size(), 0, uint64_t(kind), 24)) return std::nullopt;
		}
		double lookups = 0, low[3]{}, high[3]{};
		for (uint64_t c = 0; c < uint64_t(mesh.TriangleCount) * 3; ++c) {
			const uint32_t corner = U32(meshBytes, mesh.Triangles + c * 4);
			if (!Holds(meshBytes.size(), mesh.CornerVertex, corner, 4)) return std::nullopt;
			if (!Holds(meshBytes.size(), mesh.CornerUV, corner, 8)) return std::nullopt;
			const uint32_t vertex = U32(meshBytes, mesh.CornerVertex + uint64_t(corner) * 4);
			if (!Holds(meshBytes.size(), mesh.Positions, vertex, 12)) return std::nullopt;
			if (!Holds(values.size(), 0, vertex, 4)) return std::nullopt;
			for (int k = 0; k < 3; ++k) {
				const double at = F32(meshBytes, mesh.Positions + uint64_t(vertex) * 12 + uint64_t(k) * 4);
				low[k] = c % 3 == 0 ? at : std::min(low[k], at);
				high[k] = c % 3 == 0 ? at : std::max(high[k], at);
			}
			if (c % 3 == 2 && (lookups += CubesTouched(low, high, cell)) > MAX_CUBE_LOOKUPS)
				return std::nullopt;
		}

		// Each capsule's fields as doubles once, and its bounds grown by its
		// radius: a point outside them is farther than the radius from the
		// axis, so skipping it there cannot change a texel.
		struct Capsule {
			double Ax, Ay, Az, Sx, Sy, Sz, Radius, Strength, Kind;
			double Low[3], High[3];
		};
		std::vector<Capsule> list(capsuleCount);
		for (uint32_t i = 0; i < capsuleCount; ++i) {
			const uint64_t fa = uint64_t(i) * FIELDS * 4;
			Capsule &c = list[i];
			c.Ax = F32(capsules, fa);
			c.Ay = F32(capsules, fa + 4);
			c.Az = F32(capsules, fa + 8);
			c.Sx = F32(capsules, fa + 12) - c.Ax;
			c.Sy = F32(capsules, fa + 16) - c.Ay;
			c.Sz = F32(capsules, fa + 20) - c.Az;
			c.Radius = F32(capsules, fa + 24);
			c.Strength = F32(capsules, fa + 28);
			c.Kind = F32(capsules, fa + 32);
			const double pad = c.Radius * (1 + 1e-6) + 1e-9;
			const double b[3] = {F32(capsules, fa + 12), F32(capsules, fa + 16), F32(capsules, fa + 20)};
			const double a[3] = {c.Ax, c.Ay, c.Az};
			for (int k = 0; k < 3; ++k) {
				c.Low[k] = std::min(a[k], b[k]) - pad;
				c.High[k] = std::max(a[k], b[k]) + pad;
			}
		}

		// Capsules by the cubes their bounds touch, in capsule order.
		std::unordered_map<int64_t, std::vector<uint32_t>> cells;
		double entries = 0;
		for (uint32_t i = 0; i < capsuleCount; ++i) {
			const uint64_t at = uint64_t(i) * FIELDS * 4;
			const double r = F32(capsules, at + 24);
			const double lx = std::min(F32(capsules, at), F32(capsules, at + 12)) - r;
			const double ly = std::min(F32(capsules, at + 4), F32(capsules, at + 16)) - r;
			const double lz = std::min(F32(capsules, at + 8), F32(capsules, at + 20)) - r;
			const double hx = std::max(F32(capsules, at), F32(capsules, at + 12)) + r;
			const double hy = std::max(F32(capsules, at + 4), F32(capsules, at + 16)) + r;
			const double hz = std::max(F32(capsules, at + 8), F32(capsules, at + 20)) + r;
			if ((entries += CubesTouched({lx, ly, lz}, {hx, hy, hz}, cell)) > MAX_CUBE_ENTRIES)
				return std::nullopt;
			for (int64_t ix = int64_t(std::floor(lx / cell)); ix <= int64_t(std::floor(hx / cell)); ++ix)
				for (int64_t iy = int64_t(std::floor(ly / cell)); iy <= int64_t(std::floor(hy / cell)); ++iy)
					for (int64_t iz = int64_t(std::floor(lz / cell)); iz <= int64_t(std::floor(hz / cell));
						 ++iz)
						cells[Key(ix, iy, iz)].push_back(i);
		}

		std::byte *out = pixels.data();
		bool touched = false;
		double px[3], py[3], pz[3], pu[3], pv[3], ph[3];
		std::vector<uint32_t> near;
		for (uint32_t t = 0; t < mesh.TriangleCount; ++t) {
			const uint64_t triangle = mesh.Triangles + uint64_t(t) * 12;
			const uint32_t first = U32(meshBytes, triangle);
			if (std::floor(F32(meshBytes, mesh.CornerUV + uint64_t(first) * 8)) != double(tile)) continue;
			for (int c = 0; c < 3; ++c) {
				const uint32_t corner = U32(meshBytes, triangle + uint64_t(c) * 4);
				const uint32_t v = U32(meshBytes, mesh.CornerVertex + uint64_t(corner) * 4);
				px[c] = F32(meshBytes, mesh.Positions + uint64_t(v) * 12);
				py[c] = F32(meshBytes, mesh.Positions + uint64_t(v) * 12 + 4);
				pz[c] = F32(meshBytes, mesh.Positions + uint64_t(v) * 12 + 8);
				const double u = F32(meshBytes, mesh.CornerUV + uint64_t(corner) * 8) - double(tile);
				const double w = F32(meshBytes, mesh.CornerUV + uint64_t(corner) * 8 + 4);
				pu[c] = u * double(width) - 0.5;
				pv[c] = w * double(height) - 0.5;
				ph[c] = F32(values, uint64_t(v) * 4);
			}

			// Capsules near the triangle, first seen first.
			near.clear();
			{
				const double lx = std::min({px[0], px[1], px[2]}), ly = std::min({py[0], py[1], py[2]}),
							 lz = std::min({pz[0], pz[1], pz[2]});
				const double hx = std::max({px[0], px[1], px[2]}), hy = std::max({py[0], py[1], py[2]}),
							 hz = std::max({pz[0], pz[1], pz[2]});
				for (int64_t ix = int64_t(std::floor(lx / cell)); ix <= int64_t(std::floor(hx / cell)); ++ix)
					for (int64_t iy = int64_t(std::floor(ly / cell)); iy <= int64_t(std::floor(hy / cell));
						 ++iy)
						for (int64_t iz = int64_t(std::floor(lz / cell));
							 iz <= int64_t(std::floor(hz / cell));
							 ++iz) {
							const auto found = cells.find(Key(ix, iy, iz));
							if (found == cells.end()) continue;
							for (const uint32_t f : found->second)
								if (std::find(near.begin(), near.end(), f) == near.end()) near.push_back(f);
						}
			}
			const bool valueless = ph[0] == 0 && ph[1] == 0 && ph[2] == 0;
			if (channels && near.empty()) continue;
			if (near.empty() && valueless) continue;

			const double x0 = std::max(std::floor(std::min({pu[0], pu[1], pu[2]})), 0.0);
			const double x1 = std::min(std::ceil(std::max({pu[0], pu[1], pu[2]})), double(width) - 1);
			const double y0 = std::max(std::floor(std::min({pv[0], pv[1], pv[2]})), 0.0);
			const double y1 = std::min(std::ceil(std::max({pv[0], pv[1], pv[2]})), double(height) - 1);
			const double area = (pu[1] - pu[0]) * (pv[2] - pv[0]) - (pu[2] - pu[0]) * (pv[1] - pv[0]);
			if (!(std::abs(area) > 1e-12)) continue;
			for (double y = y0; y <= y1; y += 1) {
				for (double x = x0; x <= x1; x += 1) {
					// Barycentric of the texel centre, with a half-texel
					// tolerance so neighbouring triangles leave no gaps.
					const double w1 = ((pu[1] - x) * (pv[2] - y) - (pu[2] - x) * (pv[1] - y)) / area;
					const double w2 = ((pu[2] - x) * (pv[0] - y) - (pu[0] - x) * (pv[2] - y)) / area;
					const double w3 = 1 - w1 - w2;
					if (!(w1 >= -0.02 && w2 >= -0.02 && w3 >= -0.02)) continue;
					const uint64_t at = (uint64_t(y) * width + uint64_t(x)) * 4;
					const double qx = px[0] * w1 + px[1] * w2 + px[2] * w3;
					const double qy = py[0] * w1 + py[1] * w2 + py[2] * w3;
					const double qz = pz[0] * w1 + pz[1] * w2 + pz[2] * w3;
					double h = 0, pigment = 0, tint = 0;
					for (const uint32_t f : near) {
						const Capsule &cap = list[f];
						if (qx < cap.Low[0] || qx > cap.High[0] || qy < cap.Low[1] || qy > cap.High[1] ||
							qz < cap.Low[2] || qz > cap.High[2])
							continue;
						const double ax = cap.Ax, ay = cap.Ay, az = cap.Az;
						const double sx = cap.Sx, sy = cap.Sy, sz = cap.Sz;
						const double ll = sx * sx + sy * sy + sz * sz;
						const double s =
							ll > 0 ? Clamp(((qx - ax) * sx + (qy - ay) * sy + (qz - az) * sz) / ll, 0, 1) : 0;
						const double dx = qx - ax - sx * s, dy = qy - ay - sy * s, dz = qz - az - sz * s;
						const double radius = cap.Radius;
						const double d2 = dx * dx + dy * dy + dz * dz;
						if (!(d2 < radius * radius)) continue;
						double k = 1 - std::sqrt(d2) / radius;
						k = k * k * (3 - 2 * k) * cap.Strength;
						const double kind = cap.Kind;
						if (channels) {
							const uint64_t channel = at + uint64_t(kind);
							const double value = Clamp(std::floor(255 * k + 0.5), 0, 255);
							if (value > double(uint8_t(out[channel]))) {
								out[channel] = std::byte(uint8_t(value));
								touched = true;
							}
							continue;
						}
						const uint64_t row = uint64_t(kind) * 24;
						const double kh = F64(kinds, row), kp = F64(kinds, row + 8),
									 kt = F64(kinds, row + 16);
						h = kh < 0 ? std::min(h, kh * k) : std::max(h, kh * k);
						pigment = std::max(pigment, kp * k);
						tint = std::abs(kt * k) > std::abs(tint) ? kt * k : tint;
					}
					if (channels) continue;
					touched = true;
					out[at] = std::byte(uint8_t(Clamp(std::floor(128 + 127 * h + 0.5), 0, 255)));
					out[at + 1] = std::byte(uint8_t(Clamp(std::floor(255 * pigment + 0.5), 0, 255)));
					out[at + 2] = std::byte(uint8_t(Clamp(std::floor(128 + 127 * tint + 0.5), 0, 255)));
					out[at + 3] = std::byte(
						uint8_t(Clamp(std::floor(255 * (ph[0] * w1 + ph[1] * w2 + ph[2] * w3) + 0.5), 0, 255))
					);
				}
			}
		}
		return touched;
	}
}

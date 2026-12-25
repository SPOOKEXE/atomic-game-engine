// See `engine/core/math/MeshBuffers.hpp`. The `Into` functions follow the Luau
// nodes plugins fall back to line for line; keep them that way, or the two stop
// agreeing.

#include "Packed.hpp"

#include <engine/core/math/MeshBuffers.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <unordered_map>
#include <vector>

// Contraction is also turned off for this file in `core/CMakeLists.txt`; the
// pragma covers a compiler that honours it and ignores the flag.
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

namespace engine::core::math::mesh {

	namespace {
		constexpr double PI = 3.141592653589793; // Luau's math.pi

		struct P {
			double X, Y, Z;
		};

		std::vector<P> Points(ConstBytes bytes, uint32_t count) {
			std::vector<P> out(count);
			std::memcpy(out.data(), bytes.data(), size_t(count) * 24);
			return out;
		}

		void Write(Bytes bytes, size_t index, const P &p) {
			std::memcpy(bytes.data() + index * 24, &p, 24);
		}

		void WriteIndex(Bytes bytes, size_t at, uint32_t value) {
			std::memcpy(bytes.data() + at * 4, &value, 4);
		}

		uint64_t BandCount(uint32_t rings, uint32_t sides, bool closed) {
			const uint32_t spans = closed ? rings : (rings == 0 ? 0 : rings - 1);
			return Product(Product(spans, sides), 6);
		}

		void Ring(
			const P &p, double tx, double ty, double tz, double radius, uint32_t sides, Bytes out, size_t &at
		) {
			double ux = 0, uy = 1, uz = 0;
			if (std::abs(ty) > 0.9) {
				ux = 1;
				uy = 0;
				uz = 0;
			}
			const double d = ux * tx + uy * ty + uz * tz;
			ux = ux - tx * d;
			uy = uy - ty * d;
			uz = uz - tz * d;
			const double l = std::sqrt(ux * ux + uy * uy + uz * uz);
			ux = ux / l;
			uy = uy / l;
			uz = uz / l;
			const double vx = ty * uz - tz * uy, vy = tz * ux - tx * uz, vz = tx * uy - ty * ux;
			for (uint32_t k = 0; k < sides; ++k) {
				const double a = double(k) / double(sides) * 2 * PI;
				const double c = std::cos(a) * radius, s = std::sin(a) * radius;
				Write(out, at++, {p.X + ux * c + vx * s, p.Y + uy * c + vy * s, p.Z + uz * c + vz * s});
			}
		}
	}

	bool BandsInto(Bytes indices, uint32_t rings, uint32_t sides, bool closed) {
		if (!Fits(indices.size(), Words(BandCount(rings, sides, closed)))) return false;
		size_t at = 0;
		const uint32_t spans = closed ? rings : (rings == 0 ? 0 : rings - 1);
		for (uint32_t r = 0; r < spans; ++r) {
			const uint32_t next = (r + 1) % rings;
			for (uint32_t k = 0; k < sides; ++k) {
				const uint32_t a = r * sides + k, b = r * sides + (k + 1) % sides;
				const uint32_t c = next * sides + k, d = next * sides + (k + 1) % sides;
				for (const uint32_t v : {a, c, b, b, c, d})
					WriteIndex(indices, at++, v);
			}
		}
		return true;
	}

	bool TubeInto(
		Bytes positions,
		ConstBytes points,
		uint32_t count,
		double radius,
		double taper,
		uint32_t sides,
		bool closed
	) {
		if (count < 2 || sides == 0 || !Fits(points.size(), size_t(count) * 24) ||
			!Fits(positions.size(), Product(Product(count, sides), 24)))
			return false;
		const std::vector<P> pts = Points(points, count);
		size_t at = 0;
		for (uint32_t i = 1; i <= count; ++i) {
			P a = pts[std::max(i - 1, 1u) - 1], b = pts[std::min(i + 1, count) - 1];
			if (closed) {
				// Luau's (i - 2) % n + 1 and i % n + 1, with its floored modulo.
				const long n = long(count);
				a = pts[size_t(((long(i) - 2) % n + n) % n)];
				b = pts[size_t(long(i) % n)];
			}
			double tx = b.X - a.X, ty = b.Y - a.Y, tz = b.Z - a.Z;
			double l = std::sqrt(tx * tx + ty * ty + tz * tz);
			if (l < 1e-9) {
				tx = 0;
				ty = 1;
				tz = 0;
				l = 1;
			}
			const double f = double(i - 1) / double(std::max(count - 1, 1u));
			Ring(pts[i - 1], tx / l, ty / l, tz / l, radius * (1 + (taper - 1) * f), sides, positions, at);
		}
		return true;
	}

	bool LatheInto(
		Bytes positions, ConstBytes profile, uint32_t rows, uint32_t sides, double ox, double oy, double oz
	) {
		if (!Fits(profile.size(), size_t(rows) * 16) ||
			!Fits(positions.size(), Product(Product(rows, sides), 24)))
			return false;
		size_t at = 0;
		for (uint32_t r = 0; r < rows; ++r) {
			double radius, h;
			std::memcpy(&radius, profile.data() + size_t(r) * 16, 8);
			std::memcpy(&h, profile.data() + size_t(r) * 16 + 8, 8);
			for (uint32_t k = 0; k < sides; ++k) {
				const double a = double(k) / double(sides) * 2 * PI;
				Write(positions, at++, {ox + std::cos(a) * radius, oy + h, oz + std::sin(a) * radius});
			}
		}
		return true;
	}

	bool CapInto(
		Bytes positions,
		Bytes indices,
		ConstBytes points,
		uint32_t count,
		double height,
		uint32_t rings,
		bool flip
	) {
		if (count < 3 || rings == 0 || !Fits(points.size(), size_t(count) * 24) ||
			!Fits(positions.size(), Product(Product(rings, count) + 1, 24)) ||
			!Fits(indices.size(), Words(Product(Product(rings - 1, count), 6) + uint64_t(count) * 3)))
			return false;
		const std::vector<P> pts = Points(points, count);
		double cx = 0, cy = 0, cz = 0;
		for (const P &p : pts) {
			cx = cx + p.X;
			cy = cy + p.Y;
			cz = cz + p.Z;
		}
		cx = cx / count;
		cy = cy / count;
		cz = cz / count;
		double nx = 0, ny = 0, nz = 0;
		for (uint32_t i = 0; i < count; ++i) {
			const P &a = pts[i], &b = pts[(i + 1) % count];
			nx += (a.Y - b.Y) * (a.Z + b.Z);
			ny += (a.Z - b.Z) * (a.X + b.X);
			nz += (a.X - b.X) * (a.Y + b.Y);
		}
		const double l = std::sqrt(nx * nx + ny * ny + nz * nz);
		if (l < 1e-9) {
			nx = 0;
			ny = 0;
			nz = 1;
		} else {
			nx = nx / l;
			ny = ny / l;
			nz = nz / l;
		}
		if (flip) {
			nx = -nx;
			ny = -ny;
			nz = -nz;
		}
		size_t at = 0;
		for (uint32_t r = 0; r < rings; ++r) {
			const double s = 1 - double(r) / double(rings);
			const double lift = height * std::sqrt(std::max(0.0, 1 - s * s));
			for (const P &p : pts)
				Write(
					positions,
					at++,
					{cx + (p.X - cx) * s + nx * lift,
					 cy + (p.Y - cy) * s + ny * lift,
					 cz + (p.Z - cz) * s + nz * lift}
				);
		}
		const uint32_t tip = rings * count;
		Write(positions, at, {cx + nx * height, cy + ny * height, cz + nz * height});
		size_t index = 0;
		for (uint32_t r = 0; r + 1 < rings; ++r) {
			for (uint32_t i = 0; i < count; ++i) {
				const uint32_t a = r * count + i, b = r * count + (i + 1) % count, c = a + count,
							   d = b + count;
				const uint32_t flipped[6] = {a, c, b, b, c, d}, plain[6] = {a, b, c, b, d, c};
				for (const uint32_t v : flip ? flipped : plain)
					WriteIndex(indices, index++, v);
			}
		}
		for (uint32_t i = 0; i < count; ++i) {
			const uint32_t a = (rings - 1) * count + i, b = (rings - 1) * count + (i + 1) % count;
			const uint32_t flipped[3] = {a, tip, b}, plain[3] = {a, b, tip};
			for (const uint32_t v : flip ? flipped : plain)
				WriteIndex(indices, index++, v);
		}
		return true;
	}

	namespace {
		std::vector<P> Resample(const std::vector<P> &points, uint32_t count) {
			const size_t n = points.size();
			std::vector<double> lengths(n);
			double total = 0;
			for (size_t i = 0; i < n; ++i) {
				const P &a = points[i], &b = points[(i + 1) % n];
				lengths[i] =
					std::sqrt(std::pow(b.X - a.X, 2) + std::pow(b.Y - a.Y, 2) + std::pow(b.Z - a.Z, 2));
				total += lengths[i];
			}
			std::vector<P> out;
			size_t seg = 0;
			double along = 0;
			for (uint32_t k = 0; k < count; ++k) {
				const double target = total * k / count;
				while (seg + 1 < n && along + lengths[seg] < target) {
					along += lengths[seg];
					++seg;
				}
				const P &a = points[seg], &b = points[(seg + 1) % n];
				const double t = lengths[seg] > 0 ? (target - along) / lengths[seg] : 0;
				out.push_back({a.X + (b.X - a.X) * t, a.Y + (b.Y - a.Y) * t, a.Z + (b.Z - a.Z) * t});
			}
			return out;
		}
	}

	bool StitchInto(
		Bytes positions, ConstBytes a, uint32_t aCount, ConstBytes b, uint32_t bCount, uint32_t count
	) {
		if (aCount == 0 || bCount == 0 || count == 0 || !Fits(a.size(), size_t(aCount) * 24) ||
			!Fits(b.size(), size_t(bCount) * 24) || positions.size() < size_t(count) * 48)
			return false;
		const std::vector<P> ra = Resample(Points(a, aCount), count), rb = Resample(Points(b, bCount), count);
		double best = std::numeric_limits<double>::infinity();
		uint32_t shift = 0;
		for (uint32_t k = 0; k < count; ++k) {
			const double d = std::pow(ra[0].X - rb[k].X, 2) + std::pow(ra[0].Y - rb[k].Y, 2) +
							 std::pow(ra[0].Z - rb[k].Z, 2);
			if (d < best) {
				best = d;
				shift = k;
			}
		}
		size_t at = 0;
		for (const P &p : ra)
			Write(positions, at++, p);
		for (uint32_t k = 0; k < count; ++k)
			Write(positions, at++, rb[(k + shift) % count]);
		return true;
	}

	bool MirrorInto(
		Bytes positions,
		Bytes indices,
		ConstBytes source,
		uint32_t vertices,
		ConstBytes sourceIndices,
		uint32_t indexCount
	) {
		if (indexCount % 3 != 0 || !Fits(source.size(), size_t(vertices) * 24) ||
			!Fits(sourceIndices.size(), size_t(indexCount) * 4) || positions.size() < size_t(vertices) * 48 ||
			indices.size() < size_t(indexCount) * 8)
			return false;
		const std::vector<P> pts = Points(source, vertices);
		for (uint32_t i = 0; i < vertices; ++i) {
			Write(positions, i, pts[i]);
			Write(positions, vertices + i, {-pts[i].X, pts[i].Y, pts[i].Z});
		}
		std::vector<uint32_t> idx(indexCount);
		std::memcpy(idx.data(), sourceIndices.data(), size_t(indexCount) * 4);
		for (uint32_t i = 0; i < indexCount; ++i)
			WriteIndex(indices, i, idx[i]);
		for (uint32_t t = 0; t < indexCount; t += 3) {
			WriteIndex(indices, indexCount + t, idx[t] + vertices);
			WriteIndex(indices, indexCount + t + 1, idx[t + 2] + vertices);
			WriteIndex(indices, indexCount + t + 2, idx[t + 1] + vertices);
		}
		return true;
	}

	bool MergeInto(
		Bytes positions,
		Bytes indices,
		ConstBytes a,
		uint32_t aVertices,
		ConstBytes aIndices,
		uint32_t aIndexCount,
		ConstBytes b,
		uint32_t bVertices,
		ConstBytes bIndices,
		uint32_t bIndexCount
	) {
		if (!Fits(a.size(), size_t(aVertices) * 24) || !Fits(b.size(), size_t(bVertices) * 24) ||
			!Fits(aIndices.size(), size_t(aIndexCount) * 4) ||
			!Fits(bIndices.size(), size_t(bIndexCount) * 4) ||
			positions.size() < size_t(aVertices + bVertices) * 24 ||
			indices.size() < size_t(aIndexCount + bIndexCount) * 4)
			return false;
		std::memcpy(positions.data(), a.data(), size_t(aVertices) * 24);
		std::memcpy(positions.data() + size_t(aVertices) * 24, b.data(), size_t(bVertices) * 24);
		std::memcpy(indices.data(), aIndices.data(), size_t(aIndexCount) * 4);
		for (uint32_t i = 0; i < bIndexCount; ++i) {
			uint32_t v;
			std::memcpy(&v, bIndices.data() + size_t(i) * 4, 4);
			WriteIndex(indices, aIndexCount + i, v + aVertices);
		}
		return true;
	}

	int64_t SubdivideInto(
		Bytes positions,
		Bytes indices,
		ConstBytes source,
		uint32_t vertices,
		ConstBytes sourceIndices,
		uint32_t indexCount
	) {
		const size_t triangles = indexCount / 3;
		if (indexCount % 3 != 0 || !Fits(source.size(), size_t(vertices) * 24) ||
			!Fits(sourceIndices.size(), size_t(indexCount) * 4) ||
			positions.size() < (size_t(vertices) + triangles * 3) * 24 || indices.size() < triangles * 48)
			return -1;
		std::vector<P> pts = Points(source, vertices);
		std::vector<uint32_t> idx(indexCount);
		std::memcpy(idx.data(), sourceIndices.data(), size_t(indexCount) * 4);
		for (const uint32_t i : idx)
			if (i >= vertices) return -1;
		std::map<std::pair<uint32_t, uint32_t>, uint32_t> midpoints;
		auto mid = [&](uint32_t a, uint32_t b) {
			const auto key = a < b ? std::pair(a, b) : std::pair(b, a);
			const auto found = midpoints.find(key);
			if (found != midpoints.end()) return found->second;
			const uint32_t i = uint32_t(pts.size());
			pts.push_back({(pts[a].X + pts[b].X) / 2, (pts[a].Y + pts[b].Y) / 2, (pts[a].Z + pts[b].Z) / 2});
			midpoints[key] = i;
			return i;
		};
		size_t at = 0;
		for (size_t t = 0; t < triangles; ++t) {
			const uint32_t a = idx[t * 3], b = idx[t * 3 + 1], c = idx[t * 3 + 2];
			const uint32_t ab = mid(a, b), bc = mid(b, c), ca = mid(c, a);
			for (const uint32_t v : {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca})
				WriteIndex(indices, at++, v);
		}
		for (size_t i = 0; i < pts.size(); ++i)
			Write(positions, i, pts[i]);
		return int64_t(pts.size());
	}

	bool Skin(
		Bytes out,
		ConstBytes input,
		ConstBytes matrices,
		ConstBytes indices,
		ConstBytes weights,
		uint32_t count
	) {
		const uint64_t positions = static_cast<uint64_t>(count) * 3;
		const uint64_t slots = static_cast<uint64_t>(count) * 4;
		if (!Fits(out.size(), Words(positions)) || !Fits(input.size(), Words(positions)) ||
			!Fits(indices.size(), slots * 2) || !Fits(weights.size(), Words(slots))) {
			return false;
		}
		std::vector<std::byte> boneCopy;
		indices = Unshared(indices, out, boneCopy);
		const uint64_t matrixCount = matrices.size() / 48;
		std::vector<float> mScratch, wScratch, pScratch;
		std::vector<uint16_t> iScratch;
		const float *m = View<float>(matrices, matrixCount * 12, mScratch);
		const float *w = View<float>(weights, slots, wScratch);
		const uint16_t *bone = View<uint16_t>(indices, slots, iScratch);
		for (size_t slot = 0; slot < slots; ++slot) {
			if (w[slot] != 0.0f && bone[slot] >= matrixCount) return false;
		}
		// `out` may be `input`: vertex `v` is read whole before it is written.
		const float *p = View<float>(input, positions, pScratch);
		Output<float> result(out, positions, false);
		float *o = result.Data;

		for (size_t v = 0; v < count; ++v) {
			const float x = p[v * 3];
			const float y = p[v * 3 + 1];
			const float z = p[v * 3 + 2];
			float r0 = 0.0f, r1 = 0.0f, r2 = 0.0f;
			const float *vw = w + v * 4;
			const uint16_t *vb = bone + v * 4;
			for (size_t k = 0; k < 4; ++k) {
				const float weight = vw[k];
				if (weight == 0.0f) continue;
				const float *a = m + static_cast<size_t>(vb[k]) * 12;
				const float t0 = a[0] * x + a[1] * y + a[2] * z + a[3];
				const float t1 = a[4] * x + a[5] * y + a[6] * z + a[7];
				const float t2 = a[8] * x + a[9] * y + a[10] * z + a[11];
				r0 = r0 + weight * t0;
				r1 = r1 + weight * t1;
				r2 = r2 + weight * t2;
			}
			o[v * 3] = r0;
			o[v * 3 + 1] = r1;
			o[v * 3 + 2] = r2;
		}
		result.Commit();
		return true;
	}

	bool Normals(
		Bytes out, ConstBytes positions, ConstBytes triangles, std::optional<ConstBytes> weld, uint32_t count
	) {
		const uint64_t values = static_cast<uint64_t>(count) * 3;
		if (!Fits(out.size(), Words(values)) || !Fits(positions.size(), Words(values)) ||
			triangles.size() % 12 != 0) {
			return false;
		}
		const size_t corners = triangles.size() / 4;
		std::vector<uint32_t> tScratch, wScratch;
		const uint32_t *t = View<uint32_t>(triangles, corners, tScratch);
		for (size_t i = 0; i < corners; ++i) {
			if (t[i] >= count) return false;
		}
		const uint32_t *canonical = nullptr;
		std::vector<std::byte> weldCopy;
		if (weld) {
			if (!Fits(weld->size(), Words(count))) return false;
			weld = Unshared(*weld, out, weldCopy);
			canonical = View<uint32_t>(*weld, count, wScratch);
			for (size_t v = 0; v < count; ++v) {
				if (canonical[v] >= count) return false;
			}
		}

		// `out` may be `positions`: every position is read before the first
		// normal is written.
		std::vector<float> pScratch;
		const float *p = View<float>(positions, values, pScratch);
		std::vector<double> sumStorage(values, 0.0);
		double *sums = sumStorage.data();
		for (size_t corner = 0; corner < corners; corner += 3) {
			const size_t a = size_t(t[corner]) * 3, b = size_t(t[corner + 1]) * 3,
						 c = size_t(t[corner + 2]) * 3;
			const double ex = double(p[b]) - double(p[a]);
			const double ey = double(p[b + 1]) - double(p[a + 1]);
			const double ez = double(p[b + 2]) - double(p[a + 2]);
			const double fx = double(p[c]) - double(p[a]);
			const double fy = double(p[c + 1]) - double(p[a + 1]);
			const double fz = double(p[c + 2]) - double(p[a + 2]);
			const double nx = ey * fz - ez * fy;
			const double ny = ez * fx - ex * fz;
			const double nz = ex * fy - ey * fx;
			// Written out rather than looped: the dev build is `-O0`, and this
			// is the hottest loop of every kernel here.
			const uint32_t ta = t[corner], tb = t[corner + 1], tc = t[corner + 2];
			double *sa = sums + size_t(canonical ? canonical[ta] : ta) * 3;
			double *sb = sums + size_t(canonical ? canonical[tb] : tb) * 3;
			double *sc = sums + size_t(canonical ? canonical[tc] : tc) * 3;
			sa[0] += nx;
			sa[1] += ny;
			sa[2] += nz;
			sb[0] += nx;
			sb[1] += ny;
			sb[2] += nz;
			sc[0] += nx;
			sc[1] += ny;
			sc[2] += nz;
		}

		Output<float> result(out, values, false);
		float *o = result.Data;
		for (size_t v = 0; v < count; ++v) {
			const double *sum = sums + size_t(canonical ? canonical[v] : v) * 3;
			const double length = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
			float *normal = o + v * 3;
			if (length > 0.0) {
				normal[0] = static_cast<float>(sum[0] / length);
				normal[1] = static_cast<float>(sum[1] / length);
				normal[2] = static_cast<float>(sum[2] / length);
			} else {
				normal[0] = normal[1] = normal[2] = 0.0f;
			}
		}
		result.Commit();
		return true;
	}

	bool Smooth(
		Bytes out,
		ConstBytes positions,
		ConstBytes offsets,
		ConstBytes neighbours,
		std::optional<ConstBytes> mask,
		uint32_t iterations,
		float amount
	) {
		if (offsets.size() < 4 || offsets.size() % 4 != 0 || iterations > MAX_SMOOTH_ITERATIONS) return false;
		const uint64_t count = offsets.size() / 4 - 1;
		if (count > UINT32_MAX || !Fits(out.size(), Words(count * 3)) ||
			!Fits(positions.size(), Words(count * 3))) {
			return false;
		}
		if (mask && !Fits(mask->size(), Words(count))) return false;
		const uint64_t neighbourCount = neighbours.size() / 4;
		std::vector<uint32_t> oScratch, nScratch;
		std::vector<float> mScratch;
		const uint32_t *offset = View<uint32_t>(offsets, count + 1, oScratch);
		uint32_t previous = 0;
		for (size_t v = 0; v <= count; ++v) {
			if (offset[v] < previous || offset[v] > neighbourCount) return false;
			previous = offset[v];
		}
		const uint32_t *neighbour = View<uint32_t>(neighbours, previous, nScratch);
		for (size_t i = 0; i < previous; ++i) {
			if (neighbour[i] >= count) return false;
		}
		const float *scale = mask ? View<float>(*mask, count, mScratch) : nullptr;

		std::vector<float> current(count * 3);
		std::memcpy(current.data(), positions.data(), current.size() * 4);
		std::vector<float> next(current.size());
		for (uint32_t iteration = 0; iteration < iterations; ++iteration) {
			const float *here = current.data();
			float *there = next.data();
			for (size_t v = 0; v < count; ++v) {
				const uint32_t begin = offset[v];
				const uint32_t end = offset[v + 1];
				const float weight = scale ? amount * scale[v] : amount;
				const float *self = here + v * 3;
				float *moved = there + v * 3;
				if (begin == end || weight == 0.0f) {
					moved[0] = self[0];
					moved[1] = self[1];
					moved[2] = self[2];
					continue;
				}
				double mx = 0.0, my = 0.0, mz = 0.0;
				for (uint32_t i = begin; i < end; ++i) {
					const float *n = here + size_t(neighbour[i]) * 3;
					mx += n[0];
					my += n[1];
					mz += n[2];
				}
				const double inverse = 1.0 / double(end - begin);
				const float tx = static_cast<float>(mx * inverse);
				const float ty = static_cast<float>(my * inverse);
				const float tz = static_cast<float>(mz * inverse);
				const float sx = weight * (tx - self[0]);
				const float sy = weight * (ty - self[1]);
				const float sz = weight * (tz - self[2]);
				moved[0] = self[0] + sx;
				moved[1] = self[1] + sy;
				moved[2] = self[2] + sz;
			}
			current.swap(next);
		}
		std::memcpy(out.data(), current.data(), current.size() * 4);
		return true;
	}

	bool Depth(
		Bytes out,
		ConstBytes positions,
		ConstBytes normals,
		ConstBytes triangles,
		uint32_t triangleCount,
		uint32_t vertexCount,
		ConstBytes starts,
		double limit,
		double cell,
		double inset
	) {
		if (!(cell > 0.0) || !(limit / cell <= MAX_DEPTH_STEPS)) return false;
		const uint64_t n = vertexCount;
		if (!Fits(out.size(), n * 4) || !Fits(positions.size(), n * 12) || !Fits(normals.size(), n * 12) ||
			!Fits(starts.size(), n * 4) || !Fits(triangles.size(), uint64_t(triangleCount) * 12))
			return false;
		std::vector<float> pScratch, nScratch, sScratch;
		std::vector<uint32_t> tScratch;
		const float *p = View<float>(positions, n * 3, pScratch);
		const float *normal = View<float>(normals, n * 3, nScratch);
		const float *start = View<float>(starts, n, sScratch);
		const uint32_t *tri = View<uint32_t>(triangles, uint64_t(triangleCount) * 3, tScratch);
		for (uint64_t i = 0; i < uint64_t(triangleCount) * 3; ++i)
			if (tri[i] >= n) return false;
		for (uint64_t v = 0; v < n; ++v)
			if ((limit - double(start[v])) / cell > MAX_DEPTH_STEPS) return false;

		auto key = [](int64_t ix, int64_t iy, int64_t iz) {
			return (ix + 512) + (iy + 512) * 1024 + (iz + 512) * 1048576;
		};
		std::unordered_map<int64_t, std::vector<uint32_t>> grid;
		double entries = 0;
		for (uint32_t t = 0; t < triangleCount; ++t) {
			const uint32_t a = tri[t * 3], b = tri[t * 3 + 1], c = tri[t * 3 + 2];
			double lo[3], hi[3];
			for (int k = 0; k < 3; ++k) {
				const double va = p[a * 3 + k], vb = p[b * 3 + k], vc = p[c * 3 + k];
				lo[k] = std::min({va, vb, vc});
				hi[k] = std::max({va, vb, vc});
			}
			if ((entries += CubesTouched(lo, hi, cell)) > MAX_CUBE_ENTRIES) return false;
			for (int64_t ix = int64_t(std::floor(lo[0] / cell)); ix <= int64_t(std::floor(hi[0] / cell));
				 ++ix)
				for (int64_t iy = int64_t(std::floor(lo[1] / cell)); iy <= int64_t(std::floor(hi[1] / cell));
					 ++iy)
					for (int64_t iz = int64_t(std::floor(lo[2] / cell));
						 iz <= int64_t(std::floor(hi[2] / cell));
						 ++iz)
						grid[key(ix, iy, iz)].push_back(t);
		}

		std::vector<float> depth(n);
		std::vector<uint8_t> seen(triangleCount, 0);
		std::vector<uint32_t> marked;
		for (uint32_t v = 0; v < vertexCount; ++v) {
			const double dx = -double(normal[v * 3]), dy = -double(normal[v * 3 + 1]),
						 dz = -double(normal[v * 3 + 2]);
			// Start just inside so the vertex's own triangles are not hit.
			const double ox = double(p[v * 3]) + dx * inset, oy = double(p[v * 3 + 1]) + dy * inset,
						 oz = double(p[v * 3 + 2]) + dz * inset;
			double best = limit;
			for (const uint32_t t : marked)
				seen[t] = 0;
			marked.clear();
			// A start at `limit` (as f32) skips the march outright.
			const double from = start[v] >= float(limit) ? best : double(start[v]);
			for (double s = from; s < best; s += cell * 0.5) {
				const double px = ox + dx * s, py = oy + dy * s, pz = oz + dz * s;
				const auto found = grid.find(
					key(int64_t(std::floor(px / cell)),
						int64_t(std::floor(py / cell)),
						int64_t(std::floor(pz / cell)))
				);
				if (found == grid.end()) continue;
				for (const uint32_t t : found->second) {
					if (seen[t]) continue;
					seen[t] = 1;
					marked.push_back(t);
					const uint32_t a = tri[t * 3], b = tri[t * 3 + 1], c = tri[t * 3 + 2];
					if (a == v || b == v || c == v) continue;
					// Moller-Trumbore.
					const double ax = p[a * 3], ay = p[a * 3 + 1], az = p[a * 3 + 2];
					const double e1x = p[b * 3] - ax, e1y = p[b * 3 + 1] - ay, e1z = p[b * 3 + 2] - az;
					const double e2x = p[c * 3] - ax, e2y = p[c * 3 + 1] - ay, e2z = p[c * 3 + 2] - az;
					const double hx = dy * e2z - dz * e2y, hy = dz * e2x - dx * e2z, hz = dx * e2y - dy * e2x;
					const double det = e1x * hx + e1y * hy + e1z * hz;
					if (!(std::abs(det) > 1e-9)) continue;
					const double f = 1 / det;
					const double sx = ox - ax, sy = oy - ay, sz = oz - az;
					const double u = f * (sx * hx + sy * hy + sz * hz);
					if (!(u >= 0 && u <= 1)) continue;
					const double qx = sy * e1z - sz * e1y, qy = sz * e1x - sx * e1z, qz = sx * e1y - sy * e1x;
					const double w = f * (dx * qx + dy * qy + dz * qz);
					if (!(w >= 0 && u + w <= 1)) continue;
					const double d = f * (e2x * qx + e2y * qy + e2z * qz);
					if (d > 0 && d < best) best = d;
				}
			}
			depth[v] = float(best + inset);
		}
		std::memcpy(out.data(), depth.data(), n * 4);
		return true;
	}
}

namespace engine::core::math::triangles {

	namespace {
		// Closest point to (x, y, z) on triangle t (nine f64), as
		// `RestSurface`'s Luau does it: the interior by barycentrics, else the
		// nearest of the three edges, first edge first on a tie.
		void
		ClosestOnTriangle(double x, double y, double z, const double *t, double &ox, double &oy, double &oz) {
			const double ax = t[0], ay = t[1], az = t[2];
			const double ux = t[3] - ax, uy = t[4] - ay, uz = t[5] - az;
			const double vx = t[6] - ax, vy = t[7] - ay, vz = t[8] - az;
			const double px = x - ax, py = y - ay, pz = z - az;
			const double uu = ux * ux + uy * uy + uz * uz, uv = ux * vx + uy * vy + uz * vz,
						 vv = vx * vx + vy * vy + vz * vz;
			const double pu = px * ux + py * uy + pz * uz, pv = px * vx + py * vy + pz * vz;
			const double det = uu * vv - uv * uv;
			if (det > 1e-12) {
				const double a = (vv * pu - uv * pv) / det, b = (uu * pv - uv * pu) / det;
				if (a >= 0 && b >= 0 && a + b <= 1) {
					ox = ax + ux * a + vx * b;
					oy = ay + uy * a + vy * b;
					oz = az + uz * a + vz * b;
					return;
				}
			}
			double bestX = ax, bestY = ay, bestZ = az, best = HUGE_VAL;
			for (int e = 0; e < 3; ++e) {
				const int i = e * 3, j = ((e + 1) % 3) * 3;
				const double ex = t[j] - t[i], ey = t[j + 1] - t[i + 1], ez = t[j + 2] - t[i + 2];
				const double ll = ex * ex + ey * ey + ez * ez;
				double s = 0;
				if (ll > 0) {
					s = ((x - t[i]) * ex + (y - t[i + 1]) * ey + (z - t[i + 2]) * ez) / ll;
					s = s < 0 ? 0 : (s > 1 ? 1 : s);
				}
				const double qx = t[i] + ex * s, qy = t[i + 1] + ey * s, qz = t[i + 2] + ez * s;
				const double d = (x - qx) * (x - qx) + (y - qy) * (y - qy) + (z - qz) * (z - qz);
				if (d < best) {
					bestX = qx;
					bestY = qy;
					bestZ = qz;
					best = d;
				}
			}
			ox = bestX;
			oy = bestY;
			oz = bestZ;
		}
	}

	std::optional<std::array<double, 4>> NearestInRows(
		ConstBytes triangles, uint32_t count, uint32_t stride, double x, double y, double z, double reach
	) {
		if (stride < 10 || !Fits(triangles.size(), Product(Product(count, stride), 8))) return std::nullopt;
		std::vector<double> scratch;
		const double *list = nullptr;
		if (reinterpret_cast<uintptr_t>(triangles.data()) % alignof(double) == 0) {
			list = reinterpret_cast<const double *>(triangles.data());
		} else {
			scratch.resize(size_t(count) * stride);
			std::memcpy(scratch.data(), triangles.data(), scratch.size() * 8);
			list = scratch.data();
		}
		double bx = x, by = y, bz = z, value = 0, best = HUGE_VAL;
		for (uint32_t k = 0; k < count; ++k) {
			const double *t = list + size_t(k) * stride;
			const double corner =
				std::sqrt((t[0] - x) * (t[0] - x) + (t[1] - y) * (t[1] - y) + (t[2] - z) * (t[2] - z)) -
				reach;
			if (!(corner < 0 || corner * corner < best)) continue;
			double qx = 0, qy = 0, qz = 0;
			ClosestOnTriangle(x, y, z, t, qx, qy, qz);
			const double d = (qx - x) * (qx - x) + (qy - y) * (qy - y) + (qz - z) * (qz - z);
			if (d < best) {
				bx = qx;
				by = qy;
				bz = qz;
				value = t[9];
				best = d;
			}
		}
		return std::array<double, 4>{bx, by, bz, value};
	}

	std::optional<std::vector<double>> Facing(
		ConstBytes mesh,
		const GroupedMesh &streams,
		ConstBytes selected,
		ConstBytes values,
		double ox,
		double oy,
		double oz,
		double threshold
	) {
		const uint64_t size = mesh.size();
		if (uint64_t(streams.Triangles) + uint64_t(streams.TriangleCount) * 12 > size) return std::nullopt;
		auto u32 = [&](uint64_t at) {
			uint32_t v = 0;
			std::memcpy(&v, mesh.data() + at, 4);
			return v;
		};
		auto f32 = [&](uint64_t at) {
			float v = 0;
			std::memcpy(&v, mesh.data() + at, 4);
			return double(v);
		};
		// Every corner checked before anything is read.
		for (uint64_t i = 0; i < uint64_t(streams.TriangleCount) * 3; ++i) {
			const uint64_t v = u32(streams.Triangles + i * 4);
			if (uint64_t(streams.Positions) + v * 12 + 12 > size || uint64_t(streams.Groups) + v + 1 > size ||
				(v + 1) * 8 > values.size())
				return std::nullopt;
		}
		std::vector<double> out;
		for (uint32_t t = 0; t < streams.TriangleCount; ++t) {
			const uint64_t at = uint64_t(streams.Triangles) + uint64_t(t) * 12;
			const uint32_t a = u32(at), b = u32(at + 4), c = u32(at + 8);
			const uint8_t group = uint8_t(mesh[streams.Groups + a]);
			if (group >= selected.size() || selected[group] == std::byte{0}) continue;
			const uint64_t pa = streams.Positions + uint64_t(a) * 12,
						   pb = streams.Positions + uint64_t(b) * 12,
						   pc = streams.Positions + uint64_t(c) * 12;
			const double ax = f32(pa), ay = f32(pa + 4), az = f32(pa + 8);
			const double bx = f32(pb), by = f32(pb + 4), bz = f32(pb + 8);
			const double cx = f32(pc), cy = f32(pc + 4), cz = f32(pc + 8);
			const double nx = (by - ay) * (cz - az) - (bz - az) * (cy - ay);
			const double ny = (bz - az) * (cx - ax) - (bx - ax) * (cz - az);
			const double nz = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
			const double l = std::sqrt(nx * nx + ny * ny + nz * nz);
			if (!(l > 0 && (nx * ox + ny * oy + nz * oz) / l > threshold)) continue;
			double value = 0;
			std::memcpy(&value, values.data() + uint64_t(a) * 8, 8);
			out.insert(out.end(), {ax, ay, az, bx, by, bz, cx, cy, cz, value, l / 2});
		}
		return out;
	}
}

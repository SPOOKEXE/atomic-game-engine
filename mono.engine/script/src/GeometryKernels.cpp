// See `engine/script/GeometryKernels.hpp`. Each function follows its Luau
// node line for line; keep them that way, or the fallback stops agreeing.

#include <engine/script/GeometryKernels.hpp>

#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <vector>

namespace engine::script::geometry_kernels {

	namespace {
		constexpr double PI = 3.141592653589793; // Luau's math.pi

		struct P {
			double X, Y, Z;
		};

		bool Fits(ConstBytes bytes, size_t need) { return bytes.size() >= need; }

		std::vector<P> Points(ConstBytes bytes, uint32_t count) {
			std::vector<P> out(count);
			std::memcpy(out.data(), bytes.data(), size_t(count) * 24);
			return out;
		}

		void Write(Bytes bytes, size_t index, const P &p) { std::memcpy(bytes.data() + index * 24, &p, 24); }

		void WriteIndex(Bytes bytes, size_t at, uint32_t value) { std::memcpy(bytes.data() + at * 4, &value, 4); }

		size_t BandCount(uint32_t rings, uint32_t sides, bool closed) {
			const uint32_t spans = closed ? rings : (rings == 0 ? 0 : rings - 1);
			return size_t(spans) * sides * 6;
		}

		void Ring(const P &p, double tx, double ty, double tz, double radius, uint32_t sides, Bytes out, size_t &at) {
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

	bool Bands(Bytes indices, uint32_t rings, uint32_t sides, bool closed) {
		const size_t need = BandCount(rings, sides, closed);
		if (indices.size() < need * 4) return false;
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

	bool Tube(Bytes positions, ConstBytes points, uint32_t count, double radius, double taper, uint32_t sides, bool closed) {
		if (count < 2 || sides == 0 || !Fits(points, size_t(count) * 24) || positions.size() < size_t(count) * sides * 24)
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

	bool Lathe(Bytes positions, ConstBytes profile, uint32_t rows, uint32_t sides, double ox, double oy, double oz) {
		if (!Fits(profile, size_t(rows) * 16) || positions.size() < size_t(rows) * sides * 24) return false;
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

	bool Cap(Bytes positions, Bytes indices, ConstBytes points, uint32_t count, double height, uint32_t rings, bool flip) {
		if (count < 3 || rings == 0 || !Fits(points, size_t(count) * 24) ||
			positions.size() < (size_t(rings) * count + 1) * 24 ||
			indices.size() < (size_t(rings - 1) * count * 6 + size_t(count) * 3) * 4)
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
				Write(positions, at++, {cx + (p.X - cx) * s + nx * lift, cy + (p.Y - cy) * s + ny * lift, cz + (p.Z - cz) * s + nz * lift});
		}
		const uint32_t tip = rings * count;
		Write(positions, at, {cx + nx * height, cy + ny * height, cz + nz * height});
		size_t index = 0;
		for (uint32_t r = 0; r + 1 < rings; ++r) {
			for (uint32_t i = 0; i < count; ++i) {
				const uint32_t a = r * count + i, b = r * count + (i + 1) % count, c = a + count, d = b + count;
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
				lengths[i] = std::sqrt(std::pow(b.X - a.X, 2) + std::pow(b.Y - a.Y, 2) + std::pow(b.Z - a.Z, 2));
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

	bool Stitch(Bytes positions, ConstBytes a, uint32_t aCount, ConstBytes b, uint32_t bCount, uint32_t count) {
		if (aCount == 0 || bCount == 0 || count == 0 || !Fits(a, size_t(aCount) * 24) || !Fits(b, size_t(bCount) * 24) ||
			positions.size() < size_t(count) * 48)
			return false;
		const std::vector<P> ra = Resample(Points(a, aCount), count), rb = Resample(Points(b, bCount), count);
		double best = std::numeric_limits<double>::infinity();
		uint32_t shift = 0;
		for (uint32_t k = 0; k < count; ++k) {
			const double d = std::pow(ra[0].X - rb[k].X, 2) + std::pow(ra[0].Y - rb[k].Y, 2) + std::pow(ra[0].Z - rb[k].Z, 2);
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

	bool Mirror(Bytes positions, Bytes indices, ConstBytes source, uint32_t vertices, ConstBytes sourceIndices, uint32_t indexCount) {
		if (indexCount % 3 != 0 || !Fits(source, size_t(vertices) * 24) || !Fits(sourceIndices, size_t(indexCount) * 4) ||
			positions.size() < size_t(vertices) * 48 || indices.size() < size_t(indexCount) * 8)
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

	bool Merge(
		Bytes positions, Bytes indices, ConstBytes a, uint32_t aVertices, ConstBytes aIndices, uint32_t aIndexCount,
		ConstBytes b, uint32_t bVertices, ConstBytes bIndices, uint32_t bIndexCount
	) {
		if (!Fits(a, size_t(aVertices) * 24) || !Fits(b, size_t(bVertices) * 24) || !Fits(aIndices, size_t(aIndexCount) * 4) ||
			!Fits(bIndices, size_t(bIndexCount) * 4) || positions.size() < size_t(aVertices + bVertices) * 24 ||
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

	int64_t Subdivide(Bytes positions, Bytes indices, ConstBytes source, uint32_t vertices, ConstBytes sourceIndices, uint32_t indexCount) {
		const size_t triangles = indexCount / 3;
		if (indexCount % 3 != 0 || !Fits(source, size_t(vertices) * 24) || !Fits(sourceIndices, size_t(indexCount) * 4) ||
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
}

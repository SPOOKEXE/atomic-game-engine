// See `engine/core/math/Deform.hpp`.

#include "Packed.hpp"

#include <engine/core/math/Deform.hpp>

#include <cmath>
#include <cstring>

namespace engine::core::math::deform {

	namespace {
		template <typename T> T Get(ConstBytes bytes, size_t at) {
			T value;
			std::memcpy(&value, bytes.data() + at, sizeof(T));
			return value;
		}

		double D(Bytes bytes, size_t index) {
			double value;
			std::memcpy(&value, bytes.data() + index * 8, 8);
			return value;
		}

		void SetD(Bytes bytes, size_t index, double value) {
			std::memcpy(bytes.data() + index * 8, &value, 8);
		}

		constexpr size_t LINK = 4 + 4 + 8 * 3;
		constexpr size_t BONE = 16;
		constexpr size_t INFLUENCE = 4 + 8;
	}

	bool SolveLinks(
		Bytes positions, ConstBytes weights, ConstBytes links, uint32_t linkCount, uint32_t iterations
	) {
		const size_t particles = weights.size() / 8;
		if (iterations > MAX_LINK_ITERATIONS || positions.size() < particles * 24 ||
			links.size() < size_t(linkCount) * LINK)
			return false;
		std::vector<std::byte> linkCopy;
		links = Unshared(links, positions, linkCopy);
		for (uint32_t l = 0; l < linkCount; ++l) {
			const uint32_t a = Get<uint32_t>(links, l * LINK), b = Get<uint32_t>(links, l * LINK + 4);
			if (a >= particles || b >= particles) return false;
		}
		for (uint32_t pass = 0; pass < iterations; ++pass) {
			for (uint32_t l = 0; l < linkCount; ++l) {
				const size_t at = size_t(l) * LINK;
				const uint32_t a = Get<uint32_t>(links, at), b = Get<uint32_t>(links, at + 4);
				const double rest = Get<double>(links, at + 8);
				const double wa = Get<double>(weights, size_t(a) * 8),
							 wb = Get<double>(weights, size_t(b) * 8);
				const double w = wa + wb;
				if (w == 0) continue;
				const size_t oa = size_t(a) * 3, ob = size_t(b) * 3;
				const double dx = D(positions, ob) - D(positions, oa),
							 dy = D(positions, ob + 1) - D(positions, oa + 1),
							 dz = D(positions, ob + 2) - D(positions, oa + 2);
				const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
				if (d < 1e-9) continue;
				const double compliance =
					d < rest ? Get<double>(links, at + 24) : Get<double>(links, at + 16);
				const double lambda = (d - rest) / (w + compliance);
				const double fx = dx / d * lambda, fy = dy / d * lambda, fz = dz / d * lambda;
				SetD(positions, oa, D(positions, oa) + fx * wa);
				SetD(positions, oa + 1, D(positions, oa + 1) + fy * wa);
				SetD(positions, oa + 2, D(positions, oa + 2) + fz * wa);
				SetD(positions, ob, D(positions, ob) - fx * wb);
				SetD(positions, ob + 1, D(positions, ob + 1) - fy * wb);
				SetD(positions, ob + 2, D(positions, ob + 2) - fz * wb);
			}
		}
		return true;
	}

	bool ShapeMatch(
		Bytes positions,
		ConstBytes pinned,
		ConstBytes offsets,
		ConstBytes members,
		ConstBytes rest,
		uint32_t clusterCount,
		double share
	) {
		const size_t particles = pinned.size();
		if (positions.size() < particles * 24 || offsets.size() < (size_t(clusterCount) + 1) * 4)
			return false;
		std::vector<std::byte> offsetCopy, memberCopy;
		offsets = Unshared(offsets, positions, offsetCopy);
		members = Unshared(members, positions, memberCopy);
		const uint32_t total = Get<uint32_t>(offsets, size_t(clusterCount) * 4);
		if (members.size() < size_t(total) * 4 || rest.size() < size_t(total) * 24) return false;
		for (uint32_t m = 0; m < total; ++m)
			if (Get<uint32_t>(members, size_t(m) * 4) >= particles) return false;
		for (uint32_t c = 0; c < clusterCount; ++c) {
			const uint32_t first = Get<uint32_t>(offsets, size_t(c) * 4),
						   last = Get<uint32_t>(offsets, size_t(c) * 4 + 4);
			if (first > last || last > total) return false;
		}
		for (uint32_t c = 0; c < clusterCount; ++c) {
			const uint32_t first = Get<uint32_t>(offsets, size_t(c) * 4),
						   last = Get<uint32_t>(offsets, size_t(c) * 4 + 4);
			if (first == last) continue;
			double cx = 0, cy = 0, cz = 0;
			for (uint32_t m = first; m < last; ++m) {
				const size_t at = size_t(Get<uint32_t>(members, size_t(m) * 4)) * 3;
				cx = cx + D(positions, at);
				cy = cy + D(positions, at + 1);
				cz = cz + D(positions, at + 2);
			}
			const double inv = 1.0 / double(last - first);
			cx *= inv;
			cy *= inv;
			cz *= inv;
			for (uint32_t m = first; m < last; ++m) {
				const uint32_t i = Get<uint32_t>(members, size_t(m) * 4);
				if (std::to_integer<uint8_t>(pinned[i]) != 0) continue;
				const size_t at = size_t(i) * 3, r = size_t(m) * 24;
				SetD(
					positions, at, D(positions, at) + (cx + Get<double>(rest, r) - D(positions, at)) * share
				);
				SetD(
					positions,
					at + 1,
					D(positions, at + 1) + (cy + Get<double>(rest, r + 8) - D(positions, at + 1)) * share
				);
				SetD(
					positions,
					at + 2,
					D(positions, at + 2) + (cz + Get<double>(rest, r + 16) - D(positions, at + 2)) * share
				);
			}
		}
		return true;
	}

	namespace {
		// Rotates (px, py, pz) by the unit quaternion (w, x, y, z).
		void Rotate(
			double w,
			double x,
			double y,
			double z,
			double px,
			double py,
			double pz,
			double &ox,
			double &oy,
			double &oz
		) {
			const double tx = 2 * (y * pz - z * py), ty = 2 * (z * px - x * pz), tz = 2 * (x * py - y * px);
			ox = px + w * tx + (y * tz - z * ty);
			oy = py + w * ty + (z * tx - x * tz);
			oz = pz + w * tz + (x * ty - y * tx);
		}
	}

	bool DualQuaternionSkin(
		Bytes out,
		ConstBytes rest,
		ConstBytes bones,
		uint32_t boneCount,
		ConstBytes offsets,
		ConstBytes influences,
		uint32_t vertexCount,
		double girth
	) {
		if (out.size() < size_t(vertexCount) * 24 || rest.size() < size_t(vertexCount) * 24 ||
			bones.size() < size_t(boneCount) * BONE * 8 || offsets.size() < (size_t(vertexCount) + 1) * 4)
			return false;
		std::vector<std::byte> influenceCopy;
		influences = Unshared(influences, out, influenceCopy);
		const uint32_t total = Get<uint32_t>(offsets, size_t(vertexCount) * 4);
		if (influences.size() < size_t(total) * INFLUENCE) return false;
		for (uint32_t k = 0; k < total; ++k)
			if (Get<uint32_t>(influences, size_t(k) * INFLUENCE) >= boneCount) return false;
		auto B = [&](uint32_t bone, size_t field) {
			return Get<double>(bones, (size_t(bone) * BONE + field) * 8);
		};
		for (uint32_t v = 0; v < vertexCount; ++v) {
			const double px = Get<double>(rest, size_t(v) * 24), py = Get<double>(rest, size_t(v) * 24 + 8),
						 pz = Get<double>(rest, size_t(v) * 24 + 16);
			const uint32_t first = Get<uint32_t>(offsets, size_t(v) * 4),
						   last = Get<uint32_t>(offsets, size_t(v) * 4 + 4);
			double qx = 0, qy = 0, qz = 0, sum = 0;
			double b[8] = {};
			for (uint32_t k = first; k < last && k < total; ++k) {
				const uint32_t bone = Get<uint32_t>(influences, size_t(k) * INFLUENCE);
				const double wt = Get<double>(influences, size_t(k) * INFLUENCE + 4);
				if (!(wt > 0)) continue;
				const double hx = B(bone, 0), hy = B(bone, 1), hz = B(bone, 2);
				const double dx = B(bone, 3), dy = B(bone, 4), dz = B(bone, 5);
				const double length = B(bone, 6), stretch = B(bone, 7);
				const double vx = px - hx, vy = py - hy, vz = pz - hz;
				const double a = vx * dx + vy * dy + vz * dz;
				const double along = a < 0 ? a : (a > length ? length * stretch + (a - length) : a * stretch);
				qx += (hx + dx * along + (vx - dx * a) * girth) * wt;
				qy += (hy + dy * along + (vy - dy * a) * girth) * wt;
				qz += (hz + dz * along + (vz - dz * a) * girth) * wt;
				const double sign = B(bone, 8) < 0 ? -wt : wt;
				for (int i = 0; i < 8; ++i)
					b[i] = b[i] + B(bone, 8 + size_t(i)) * sign;
				sum += wt;
			}
			const size_t o = size_t(v) * 3;
			if (sum <= 0) {
				SetD(out, o, px);
				SetD(out, o + 1, py);
				SetD(out, o + 2, pz);
				continue;
			}
			const double still = 1 - sum;
			qx = qx + px * still;
			qy = qy + py * still;
			qz = qz + pz * still;
			b[0] += still;
			const double l = std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2] + b[3] * b[3]);
			for (double &value : b)
				value = value / l;
			const double tx = 2 * (-b[4] * b[1] + b[5] * b[0] - b[6] * b[3] + b[7] * b[2]);
			const double ty = 2 * (-b[4] * b[2] + b[5] * b[3] + b[6] * b[0] - b[7] * b[1]);
			const double tz = 2 * (-b[4] * b[3] - b[5] * b[2] + b[6] * b[1] + b[7] * b[0]);
			double rx, ry, rz;
			Rotate(b[0], b[1], b[2], b[3], qx, qy, qz, rx, ry, rz);
			SetD(out, o, rx + tx);
			SetD(out, o + 1, ry + ty);
			SetD(out, o + 2, rz + tz);
		}
		return true;
	}
}

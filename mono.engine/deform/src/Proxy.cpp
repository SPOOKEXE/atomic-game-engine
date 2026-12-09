// See `Proxy.hpp`.

#include "Proxy.hpp"

#include <engine/deform/BodySurface.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace engine::deform::detail {

	namespace {
		float ProxyLength(const Vector3 &v) {
			return std::sqrt(v.MagnitudeSquared());
		}

		Vector3 Normalised(const Vector3 &v) {
			const float l = ProxyLength(v);
			return l > 1e-12f ? v / l : Vector3(0, 1, 0);
		}

		// Area-weighted vertex normals of a triangle list.
		std::vector<Vector3>
		VertexNormals(std::span<const Vector3> positions, std::span<const uint32_t> triangles) {
			std::vector<Vector3> normals(positions.size());
			for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
				const uint32_t a = triangles[t], b = triangles[t + 1], c = triangles[t + 2];
				const Vector3 n = (positions[b] - positions[a]).Cross(positions[c] - positions[a]);
				normals[a] = normals[a] + n;
				normals[b] = normals[b] + n;
				normals[c] = normals[c] + n;
			}
			for (Vector3 &n : normals)
				n = Normalised(n);
			return normals;
		}

		// The PN triangle's point at weights (w0, w1, w2) for corners p and
		// normals n, and the frame there.
		Vector3 PnPoint(const Vector3 p[3], const Vector3 n[3], const std::array<float, 3> &w) {
			auto control = [&](int i, int j) {
				const float along = (p[j] - p[i]).Dot(n[i]);
				return (p[i] * 2.0f + p[j] - n[i] * along) / 3.0f;
			};
			const Vector3 b210 = control(0, 1), b120 = control(1, 0), b021 = control(1, 2),
						  b012 = control(2, 1), b102 = control(2, 0), b201 = control(0, 2);
			const Vector3 e = (b210 + b120 + b021 + b012 + b102 + b201) / 6.0f;
			const Vector3 v = (p[0] + p[1] + p[2]) / 3.0f;
			const Vector3 b111 = e + (e - v) * 0.5f;
			const float u = w[0], s = w[1], t = w[2];
			return p[0] * (u * u * u) + p[1] * (s * s * s) + p[2] * (t * t * t) + b210 * (3 * u * u * s) +
				   b120 * (3 * u * s * s) + b201 * (3 * u * u * t) + b021 * (3 * s * s * t) +
				   b102 * (3 * u * t * t) + b012 * (3 * s * t * t) + b111 * (6 * u * s * t);
		}

		void Frame(const Vector3 p[3], const Vector3 n[3], const std::array<float, 3> &w, Vector3 axes[3]) {
			const Vector3 normal = Normalised(n[0] * w[0] + n[1] * w[1] + n[2] * w[2]);
			Vector3 edge = p[1] - p[0];
			edge = Normalised(edge - normal * edge.Dot(normal));
			axes[0] = edge;
			axes[1] = normal.Cross(edge);
			axes[2] = normal;
		}
	}

	std::vector<uint32_t> ReduceMesh(
		std::span<const Vector3> positions,
		std::span<const uint32_t> triangles,
		std::span<const uint8_t> keep,
		float edge
	) {
		const size_t n = positions.size();
		std::vector<uint32_t> into(n);
		for (uint32_t v = 0; v < n; ++v)
			into[v] = v;
		if (!(edge > 0.0f) || triangles.empty()) return into;

		std::vector<std::array<uint32_t, 3>> faces;
		for (size_t t = 0; t + 2 < triangles.size(); t += 3)
			faces.push_back({triangles[t], triangles[t + 1], triangles[t + 2]});
		std::vector<uint8_t> fixed(keep.begin(), keep.end());
		fixed.resize(n, 0);
		// Open boundaries (an edge one triangle uses) keep their outline.
		{
			std::map<std::pair<uint32_t, uint32_t>, int> uses;
			for (const auto &f : faces)
				for (int k = 0; k < 3; ++k)
					++uses[{std::min(f[k], f[(k + 1) % 3]), std::max(f[k], f[(k + 1) % 3])}];
			for (const auto &[e, count] : uses)
				if (count != 2) fixed[e.first] = fixed[e.second] = 1;
		}
		std::vector<std::vector<uint32_t>> faceOf(n);
		auto rebuild = [&] {
			for (auto &list : faceOf)
				list.clear();
			for (uint32_t f = 0; f < faces.size(); ++f)
				for (const uint32_t v : faces[f])
					faceOf[v].push_back(f);
		};
		rebuild();
		std::vector<uint8_t> alive(faces.size(), 1);
		auto normal = [&](const std::array<uint32_t, 3> &f) {
			return (positions[f[1]] - positions[f[0]]).Cross(positions[f[2]] - positions[f[0]]);
		};
		auto neighbours = [&](uint32_t v) {
			std::set<uint32_t> out;
			for (const uint32_t f : faceOf[v])
				if (alive[f])
					for (const uint32_t w : faces[f])
						if (w != v) out.insert(w);
			return out;
		};
		// Collapses u into v when that keeps the surface whole.
		auto collapse = [&](uint32_t u, uint32_t v) {
			if (fixed[u]) return false;
			const std::set<uint32_t> nu = neighbours(u), nv = neighbours(v);
			size_t shared = 0;
			for (const uint32_t w : nu)
				shared += nv.count(w);
			if (shared != 2) return false;
			for (const uint32_t f : faceOf[u]) {
				if (!alive[f]) continue;
				const auto &face = faces[f];
				if (std::find(face.begin(), face.end(), v) != face.end()) continue;
				std::array<uint32_t, 3> moved = face;
				for (uint32_t &w : moved)
					if (w == u) w = v;
				const Vector3 before = normal(face), after = normal(moved);
				if (after.Dot(before) <= 0.2f * ProxyLength(after) * ProxyLength(before)) return false;
			}
			for (const uint32_t f : faceOf[u]) {
				if (!alive[f]) continue;
				auto &face = faces[f];
				if (std::find(face.begin(), face.end(), v) != face.end()) {
					alive[f] = 0;
					continue;
				}
				for (uint32_t &w : face)
					if (w == u) w = v;
				faceOf[v].push_back(f);
			}
			faceOf[u].clear();
			into[u] = v;
			return true;
		};
		const float limit = edge * edge;
		for (bool changed = true; changed;) {
			changed = false;
			std::vector<std::pair<float, std::pair<uint32_t, uint32_t>>> edges;
			for (uint32_t f = 0; f < faces.size(); ++f) {
				if (!alive[f]) continue;
				for (int k = 0; k < 3; ++k) {
					const uint32_t a = faces[f][k], b = faces[f][(k + 1) % 3];
					if (a > b) continue;
					const float squared = (positions[b] - positions[a]).MagnitudeSquared();
					if (squared < limit) edges.push_back({squared, {a, b}});
				}
			}
			std::sort(edges.begin(), edges.end());
			std::vector<uint8_t> touched(n, 0);
			for (const auto &[length, e] : edges) {
				const auto [a, b] = e;
				if (into[a] != a || into[b] != b || touched[a] || touched[b]) continue;
				if (collapse(a, b) || collapse(b, a)) {
					for (const uint32_t w : neighbours(into[a] == a ? a : b))
						touched[w] = 1;
					touched[a] = touched[b] = 1;
					changed = true;
				}
			}
		}
		// Resolve chains so each vertex names a kept one.
		for (uint32_t v = 0; v < n; ++v) {
			uint32_t w = v;
			while (into[w] != w)
				w = into[w];
			into[v] = w;
		}
		return into;
	}

	std::vector<ProxyBinding> BindToProxy(
		std::span<const Vector3> drawn, std::span<const Vector3> proxy, std::span<const uint32_t> triangles
	) {
		std::vector<ProxyBinding> out(drawn.size());
		if (triangles.empty()) return out;
		BodySurface surface;
		surface.Update(
			std::vector<Vector3>(proxy.begin(), proxy.end()),
			std::vector<uint32_t>(triangles.begin(), triangles.end()),
			{}
		);
		const std::vector<Vector3> normals = VertexNormals(proxy, triangles);
		uint32_t hint = UINT32_MAX;
		for (size_t v = 0; v < drawn.size(); ++v) {
			const auto hit = surface.Nearest(drawn[v], 1.0f, hint);
			if (!hit) continue;
			hint = hit->Triangle;
			ProxyBinding &binding = out[v];
			binding.Corners = {hit->Corners[0], hit->Corners[1], hit->Corners[2]};
			binding.Weights = {hit->Weights.X, hit->Weights.Y, hit->Weights.Z};
			const Vector3 p[3] = {
				proxy[binding.Corners[0]], proxy[binding.Corners[1]], proxy[binding.Corners[2]]
			};
			const Vector3 nn[3] = {
				normals[binding.Corners[0]], normals[binding.Corners[1]], normals[binding.Corners[2]]
			};
			Vector3 axes[3];
			Frame(p, nn, binding.Weights, axes);
			const Vector3 offset = drawn[v] - PnPoint(p, nn, binding.Weights);
			binding.Offset = Vector3(offset.Dot(axes[0]), offset.Dot(axes[1]), offset.Dot(axes[2]));
		}
		return out;
	}

	void EvaluateBinding(
		std::span<const ProxyBinding> bindings,
		std::span<const Vector3> proxy,
		std::span<const uint32_t> triangles,
		std::vector<Vector3> &out
	) {
		const std::vector<Vector3> normals = VertexNormals(proxy, triangles);
		out.resize(bindings.size());
		for (size_t v = 0; v < bindings.size(); ++v) {
			const ProxyBinding &b = bindings[v];
			const Vector3 p[3] = {proxy[b.Corners[0]], proxy[b.Corners[1]], proxy[b.Corners[2]]};
			const Vector3 n[3] = {normals[b.Corners[0]], normals[b.Corners[1]], normals[b.Corners[2]]};
			Vector3 axes[3];
			Frame(p, n, b.Weights, axes);
			out[v] =
				PnPoint(p, n, b.Weights) + axes[0] * b.Offset.X + axes[1] * b.Offset.Y + axes[2] * b.Offset.Z;
		}
	}
}

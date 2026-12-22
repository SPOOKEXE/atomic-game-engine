// See `engine/scene/meshes/PosedMesh.hpp`.
//
// Local to world follows the renderer exactly (`InstancePacking.hpp`'s
// `ToGpu`): world = Frame.Position + R * (scale * (local - centre)), where the
// part's Size is the box the mesh's own extent is stretched into. A skinned
// vertex is first blended in part space by the palette the renderer builds:
// Frame^-1 * bone world * inverse bind, its translation divided by PoseScale.

#include <engine/core/math/TriangleTree.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>
#include <engine/scene/meshes/PosedMesh.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>

namespace engine::scene {

	namespace {
		using core::CFrame;
		using core::Color3;
		using core::Vector2;
		using core::Vector3;

		// One mesh's local geometry, from an EditableMesh or a loaded source.
		struct Geometry {
			std::shared_ptr<const MeshSource> Source;
			// arch-waiver ecs-copy: a view of the store's mesh for one query, never kept past it.
			const EditableMesh *Editable = nullptr;

			size_t Vertices() const {
				return Editable ? Editable->Positions.size() : (Source ? Source->VertexCount : 0);
			}
			size_t Indices() const {
				return Editable ? Editable->Indices.size() : (Source ? Source->Indices.size() : 0);
			}
			uint32_t Index(size_t i) const {
				return Editable ? Editable->Indices[i] : Source->Indices[i];
			}

			Vector3 Position(size_t v) const {
				if (Editable) return Editable->Positions[v];
				return {Source->Positions[v * 3], Source->Positions[v * 3 + 1], Source->Positions[v * 3 + 2]};
			}

			Vector3 Normal(size_t v) const {
				if (Editable) return v < Editable->Normals.size() ? Editable->Normals[v] : Vector3(0, 1, 0);
				if (Source->Normals.size() < (v + 1) * 3) return Vector3(0, 1, 0);
				return {Source->Normals[v * 3], Source->Normals[v * 3 + 1], Source->Normals[v * 3 + 2]};
			}

			Vector2 UV(size_t v) const {
				if (Editable) return v < Editable->UVs.size() ? Editable->UVs[v] : Vector2();
				if (Source->UVs.size() < (v + 1) * 2) return Vector2();
				return {Source->UVs[v * 2], Source->UVs[v * 2 + 1]};
			}

			Color3 Colour(size_t v) const {
				return Editable && v < Editable->Colours.size() ? Editable->Colours[v] : Color3(1, 1, 1);
			}

			float Alpha(size_t v) const {
				return Editable && v < Editable->Alphas.size() ? Editable->Alphas[v] : 1.0f;
			}

			// The four joint slots and weights of a vertex, or false when unskinned.
			bool Skin(size_t v, std::array<uint16_t, 4> &joints, std::array<float, 4> &weights) const {
				if (Editable) {
					if (v >= Editable->Joints.size()) return false;
					joints = Editable->Joints[v];
					weights = Editable->Weights[v];
					return true;
				}
				if (Source->Joints.size() < (v + 1) * 4 || Source->Weights.size() < (v + 1) * 4) return false;
				for (int k = 0; k < 4; ++k) {
					joints[size_t(k)] = Source->Joints[v * 4 + size_t(k)];
					weights[size_t(k)] = Source->Weights[v * 4 + size_t(k)];
				}
				return true;
			}
		};

		// The AABB centre and half extent of a mesh's local positions, cached
		// by source (immutable) or by editable entity and revision.
		struct Extent {
			Vector3 Centre;
			Vector3 Half;
		};

		Extent ExtentOf(const Geometry &geometry, uint64_t key, uint32_t revision) {
			static std::mutex lock;
			static std::unordered_map<uint64_t, std::pair<uint32_t, Extent>> cache;
			{
				std::lock_guard guard(lock);
				const auto found = cache.find(key);
				if (found != cache.end() && found->second.first == revision) return found->second.second;
			}
			Extent extent;
			const size_t n = geometry.Vertices();
			if (n > 0) {
				Vector3 low = geometry.Position(0), high = low;
				for (size_t v = 1; v < n; ++v) {
					const Vector3 p = geometry.Position(v);
					low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
					high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
				}
				extent.Centre = (low + high) * 0.5f;
				extent.Half = (high - low) * 0.5f;
			}
			std::lock_guard guard(lock);
			if (cache.size() > 4096) cache.clear();
			cache[key] = {revision, extent};
			return extent;
		}

		const EditableMesh *
		EditableNamed(const ecs::Store &store, const core::Name &name, ecs::Entity &owner) {
			const EditableMesh *found = nullptr;
			const_cast<ecs::Store &>(store).Query<const EditableMesh>().Each([&](ecs::Entity e,
																				 const EditableMesh &mesh) {
				if (found == nullptr && EditableMeshContentName(store, e) == name) {
					found = &mesh;
					owner = e;
				}
			});
			return found;
		}

		// A mesh-bearing instance, resolved to its geometry and placement.
		struct Resolved {
			Geometry Mesh;
			CFrame Frame;
			Vector3 Scale{1, 1, 1};
			Vector3 Centre;
			ecs::Entity Part;
			// Joint slot to bone entity, for a skinned part.
			std::vector<ecs::Entity> Bones;
			float PoseScale = 1.0f;
			mutable std::vector<std::optional<CFrame>> Palette;
			// What the shown morph weights move each vertex and its normal by,
			// or nothing when every target sits at its default.
			std::vector<std::pair<Vector3, Vector3>> Morphed;

			// The palette entry the renderer would use for `joint`.
			const std::optional<CFrame> &PaletteAt(const ecs::Store &store, uint16_t joint) const {
				if (Palette.size() < Bones.size()) Palette.resize(Bones.size());
				static const std::optional<CFrame> none;
				if (joint >= Bones.size() || Bones[joint] == ecs::NULL_ENTITY) return none;
				if (!Palette[joint]) {
					const Bone *bone = store.Get<Bone>(Bones[joint]);
					CFrame frame = Frame.Inverse() * (ResolveBone(store, Bones[joint]) * bone->InverseBind);
					frame.Position = frame.Position * (1.0f / std::max(PoseScale, 1e-6f));
					Palette[joint] = frame;
				}
				return Palette[joint];
			}
		};

		void AddMorphs(const ecs::Store &store, ecs::Entity part, Resolved &out) {
			const std::span<const MorphWeight> weights = ShownMorphWeights(store, part);
			if (weights.empty()) return;
			for (const MorphShape &shape : MorphShapesOf(store, part)) {
				const auto shown = std::ranges::find(weights, shape.Name, &MorphWeight::Target);
				const float weight = shown == weights.end() ? 0.0f : shown->Weight - shape.DefaultWeight;
				if (weight == 0.0f) continue;
				out.Morphed.resize(out.Mesh.Vertices());
				for (const MorphVertex &vertex : shape.Vertices)
					if (vertex.Vertex < out.Morphed.size()) {
						auto &[position, normal] = out.Morphed[vertex.Vertex];
						position = position + vertex.Position * weight;
						normal = normal + vertex.Normal * weight;
					}
			}
		}

		std::optional<Resolved> Resolve(const ecs::Store &store, ecs::Entity mesh) {
			if (!store.Alive(mesh)) return std::nullopt;
			Resolved out;
			out.Part = mesh;
			uint64_t key = 0;
			uint32_t revision = 0;
			ecs::Entity editableOwner = ecs::NULL_ENTITY;
			if (const EditableMesh *own = store.Get<EditableMesh>(mesh)) {
				out.Mesh.Editable = own;
				editableOwner = mesh;
			} else if (const Visual *visual = store.Get<Visual>(mesh)) {
				// No mesh named draws the default unit cube, as the renderer does.
				static const core::Name CUBE("engine.Cube");
				out.Mesh.Source = MeshSourceOf(store, visual->Mesh.IsValid() ? visual->Mesh : CUBE);
				if (!out.Mesh.Source) out.Mesh.Editable = EditableNamed(store, visual->Mesh, editableOwner);
			}
			if (out.Mesh.Editable) {
				// The world's incarnation too: entity ids repeat across worlds,
				// and the extent cache is the process's.
				key = editableOwner.Id ^ (store.Identity() * 0x9E3779B97F4A7C15ull);
				revision = out.Mesh.Editable->Revision;
			} else if (out.Mesh.Source) {
				key = uint64_t(reinterpret_cast<uintptr_t>(out.Mesh.Source.get()));
			} else {
				return std::nullopt;
			}
			if (out.Mesh.Vertices() == 0) return std::nullopt;

			const Transform *transform = store.Get<Transform>(mesh);
			out.Frame = transform ? transform->Frame : CFrame();
			Extent extent = ExtentOf(out.Mesh, key, revision);
			// A fixed fit box (an in-place soft body sets one) wins, as it
			// does for the renderer.
			if (out.Mesh.Editable && editableOwner != ecs::NULL_ENTITY)
				if (const EditableMeshFit *fit = store.Get<EditableMeshFit>(editableOwner)) {
					extent.Centre = (fit->Minimum + fit->Maximum) * 0.5f;
					extent.Half = (fit->Maximum - fit->Minimum) * 0.5f;
				}
			out.Centre = extent.Centre;
			if (const Bounds *bounds = store.Get<Bounds>(mesh)) {
				auto axis = [](float half, float ext) { return ext > 1e-6f ? half / ext : half * 2.0f; };
				out.Scale = Vector3(
					axis(bounds->HalfExtent.X, extent.Half.X),
					axis(bounds->HalfExtent.Y, extent.Half.Y),
					axis(bounds->HalfExtent.Z, extent.Half.Z)
				);
			}
			if (const Skeleton *skeleton = store.Get<Skeleton>(mesh)) {
				out.PoseScale = skeleton->PoseScale;
				out.Bones.assign(std::max<size_t>(skeleton->JointCount, 1), ecs::NULL_ENTITY);
				store.EachDescendant(mesh, [&](ecs::Entity e) {
					if (const Bone *bone = store.Get<Bone>(e)) {
						if (bone->Joint >= out.Bones.size())
							out.Bones.resize(size_t(bone->Joint) + 1, ecs::NULL_ENTITY);
						out.Bones[bone->Joint] = e;
					}
				});
			}
			AddMorphs(store, mesh, out);
			return out;
		}

		// A vertex's position and normal in world space.
		void Place(
			const ecs::Store &store,
			const Resolved &r,
			size_t v,
			bool normals,
			Vector3 &position,
			Vector3 &normal
		) {
			Vector3 local = r.Mesh.Position(v);
			Vector3 localNormal = normals ? r.Mesh.Normal(v) : Vector3(0, 1, 0);
			if (!r.Morphed.empty()) {
				local = local + r.Morphed[v].first;
				localNormal = localNormal + r.Morphed[v].second;
			}
			std::array<uint16_t, 4> joints{};
			std::array<float, 4> weights{};
			if (!r.Bones.empty() && r.Mesh.Skin(v, joints, weights)) {
				Vector3 blended, blendedNormal;
				float total = 0.0f;
				for (int k = 0; k < 4; ++k) {
					const float w = weights[size_t(k)];
					if (w <= 0.0f) continue;
					const std::optional<CFrame> &palette = r.PaletteAt(store, joints[size_t(k)]);
					if (!palette) continue;
					blended = blended + palette->PointToWorldSpace(local) * w;
					blendedNormal = blendedNormal + palette->VectorToWorldSpace(localNormal) * w;
					total += w;
				}
				if (total > 0.0f) {
					local = blended / total;
					localNormal = blendedNormal;
				}
			}
			const Vector3 scaled = (local - r.Centre) * r.Scale;
			position = r.Frame.Position + r.Frame.VectorToWorldSpace(scaled);
			// Normals take the inverse scale, so a stretched mesh still faces right.
			auto inverse = [](float s) { return std::abs(s) > 1e-9f ? 1.0f / s : 0.0f; };
			const Vector3 n = r.Frame.VectorToWorldSpace(
				localNormal * Vector3(inverse(r.Scale.X), inverse(r.Scale.Y), inverse(r.Scale.Z))
			);
			const float length = std::sqrt(n.MagnitudeSquared());
			normal = length > 1e-12f ? n / length : Vector3(0, 1, 0);
		}

		// The texel of an EditableImage-backed map at `uv`, or nullopt.
		std::optional<std::array<float, 4>>
		Texel(const ecs::Store &store, const core::Name &map, const Vector2 &uv) {
			if (!map.IsValid()) return std::nullopt;
			std::optional<std::array<float, 4>> out;
			const_cast<ecs::Store &>(store).Query<const EditableImage>().Each(
				[&](ecs::Entity e, const EditableImage &image) {
					if (out || EditableImageContentName(store, e) != map || image.Width == 0 ||
						image.Height == 0)
						return;
					const float u = uv.X - std::floor(uv.X), v = uv.Y - std::floor(uv.Y);
					const uint32_t x = std::min(image.Width - 1, uint32_t(u * float(image.Width)));
					const uint32_t y = std::min(image.Height - 1, uint32_t(v * float(image.Height)));
					const size_t at = (size_t(y) * image.Width + x) * 4;
					if (at + 3 >= image.Pixels.size()) return;
					out = std::array<float, 4>{
						image.Pixels[at] / 255.0f,
						image.Pixels[at + 1] / 255.0f,
						image.Pixels[at + 2] / 255.0f,
						image.Pixels[at + 3] / 255.0f
					};
				}
			);
			return out;
		}

		float Channel(const std::array<float, 4> &texel, uint8_t channel) {
			return channel < 4 ? texel[channel] : texel[0];
		}

		// Colour and PBR values at a point with vertex colour `colour`, alpha
		// `alpha` and texture coordinate `uv`.
		void Shade(
			const ecs::Store &store, const Resolved &r, MeshPoint &point, const Color3 &colour, float alpha
		) {
			Color3 c = colour;
			float shown = alpha;
			if (const Visual *visual = store.Get<Visual>(r.Part)) {
				c = Color3(c.R * visual->Tint.R, c.G * visual->Tint.G, c.B * visual->Tint.B);
				shown *= 1.0f - visual->Transparency;
			}
			if (store.Has<SurfaceAppearance>(r.Part)) {
				// Worked out here, as nothing resolves a server's rows.
				const SurfaceAppearance surface = ResolvedAppearance(store, r.Part);
				c = Color3(c.R * surface.Colour.R, c.G * surface.Colour.G, c.B * surface.Colour.B);
				if (const auto texel = Texel(store, surface.ColourMap, point.UV)) {
					c = Color3(c.R * (*texel)[0], c.G * (*texel)[1], c.B * (*texel)[2]);
					shown *= (*texel)[3];
				}
				if (const auto texel = Texel(store, surface.RoughnessMap, point.UV))
					point.Roughness = Channel(*texel, surface.RoughnessChannel);
				if (const auto texel = Texel(store, surface.MetalnessMap, point.UV))
					point.Metalness = Channel(*texel, surface.MetalnessChannel);
			}
			point.Color = c;
			point.Transparency = std::clamp(1.0f - shown, 0.0f, 1.0f);
		}

		// Every vertex placed, for casts and closest-point searches.
		std::vector<Vector3> Posed(const ecs::Store &store, const Resolved &r) {
			std::vector<Vector3> out(r.Mesh.Vertices());
			Vector3 unused;
			for (size_t v = 0; v < out.size(); ++v)
				Place(store, r, v, false, out[v], unused);
			return out;
		}

		std::optional<MeshPoint> AtTriangle(
			const ecs::Store &store,
			const Resolved &r,
			uint32_t triangle,
			const Vector3 &weights,
			float offset,
			bool normals,
			bool colors
		) {
			if (size_t(triangle) * 3 + 2 >= r.Mesh.Indices()) return std::nullopt;
			const float sum = weights.X + weights.Y + weights.Z;
			if (!(std::abs(sum) > 1e-9f)) return std::nullopt;
			const float w[3] = {weights.X / sum, weights.Y / sum, weights.Z / sum};
			MeshPoint point;
			Vector3 corners[3], cornerNormals[3];
			Vector2 uv;
			Color3 colour(0, 0, 0);
			float alpha = 0.0f;
			for (int k = 0; k < 3; ++k) {
				const uint32_t v = r.Mesh.Index(size_t(triangle) * 3 + size_t(k));
				if (v >= r.Mesh.Vertices()) return std::nullopt;
				Place(store, r, v, normals, corners[k], cornerNormals[k]);
				const Vector2 vuv = r.Mesh.UV(v);
				uv = Vector2(uv.X + vuv.X * w[k], uv.Y + vuv.Y * w[k]);
				const Color3 vc = r.Mesh.Colour(v);
				colour = Color3(colour.R + vc.R * w[k], colour.G + vc.G * w[k], colour.B + vc.B * w[k]);
				alpha += r.Mesh.Alpha(v) * w[k];
			}
			// The face normal, so a point lifted off the surface lifts straight.
			Vector3 normal = core::math::triangles::Normal({corners[0], corners[1], corners[2]});
			if (normal.MagnitudeSquared() < 0.5f) normal = cornerNormals[0];
			point.Normal = normal;
			point.Position = corners[0] * w[0] + corners[1] * w[1] + corners[2] * w[2] + normal * offset;
			point.UV = uv;
			if (colors) Shade(store, r, point, colour, alpha);
			return point;
		}
	}

	CFrame MeshPoint::Frame() const {
		return CFrame(Position) * CFrame::FromRotationBetweenVectors(Vector3(0, 1, 0), Normal);
	}

	bool MeshAlive(const ecs::Store &store, ecs::Entity mesh) {
		return Resolve(store, mesh).has_value();
	}

	uint32_t MeshVertexCount(const ecs::Store &store, ecs::Entity mesh) {
		const auto r = Resolve(store, mesh);
		return r ? uint32_t(r->Mesh.Vertices()) : 0;
	}

	uint32_t MeshTriangleCount(const ecs::Store &store, ecs::Entity mesh) {
		const auto r = Resolve(store, mesh);
		return r ? uint32_t(r->Mesh.Indices() / 3) : 0;
	}

	std::optional<MeshPoint> EvaluateMeshVertex(
		const ecs::Store &store, ecs::Entity mesh, uint32_t vertex, bool normals, bool colors
	) {
		const auto r = Resolve(store, mesh);
		if (!r || vertex >= r->Mesh.Vertices()) return std::nullopt;
		MeshPoint point;
		Place(store, *r, vertex, normals, point.Position, point.Normal);
		point.UV = r->Mesh.UV(vertex);
		if (colors) Shade(store, *r, point, r->Mesh.Colour(vertex), r->Mesh.Alpha(vertex));
		return point;
	}

	std::optional<MeshPoint> EvaluateMeshTriangle(
		const ecs::Store &store,
		ecs::Entity mesh,
		uint32_t triangle,
		const Vector3 &weights,
		float normalOffset,
		bool normals,
		bool colors
	) {
		const auto r = Resolve(store, mesh);
		if (!r) return std::nullopt;
		return AtTriangle(store, *r, triangle, weights, normalOffset, normals, colors);
	}

	namespace {
		// A triangle tree of a mesh's posed surface, by (world, mesh), kept
		// while the posed positions and triangles hash the same, so repeated
		// casts and nearest-point queries against a still mesh share one.
		struct PosedTree {
			uint64_t Hash = 0;
			std::vector<std::byte> Tree;
		};

		std::mutex &TreesLock() {
			static std::mutex lock;
			return lock;
		}

		std::map<std::pair<uint64_t, uint64_t>, PosedTree> &Trees() {
			static std::map<std::pair<uint64_t, uint64_t>, PosedTree> trees;
			return trees;
		}

		// The tree over `posed` and `r`'s triangles (bad triangles dropped),
		// copied out of the cache, or empty when there are none.
		std::vector<std::byte> TreeOf(
			const ecs::Store &store, ecs::Entity mesh, const Resolved &r, const std::vector<Vector3> &posed
		) {
			std::vector<uint32_t> triangles;
			triangles.reserve(r.Mesh.Indices());
			for (size_t t = 0; t * 3 + 2 < r.Mesh.Indices(); ++t) {
				const uint32_t a = r.Mesh.Index(t * 3), b = r.Mesh.Index(t * 3 + 1),
							   c = r.Mesh.Index(t * 3 + 2);
				// A bad corner keeps the triangle's slot as a point on vertex 0.
				const bool good = a < posed.size() && b < posed.size() && c < posed.size();
				triangles.insert(triangles.end(), {good ? a : 0, good ? b : 0, good ? c : 0});
			}
			if (posed.empty() || triangles.empty()) return {};
			uint64_t hash = 1469598103934665603ull;
			auto mix = [&](const void *data, size_t size) {
				const auto *bytes = static_cast<const unsigned char *>(data);
				for (size_t i = 0; i < size; ++i)
					hash = (hash ^ bytes[i]) * 1099511628211ull;
			};
			mix(posed.data(), posed.size() * sizeof(Vector3));
			mix(triangles.data(), triangles.size() * 4);
			const std::pair<uint64_t, uint64_t> key{store.Identity(), mesh.Id};
			{
				std::lock_guard guard(TreesLock());
				const auto found = Trees().find(key);
				if (found != Trees().end() && found->second.Hash == hash) return found->second.Tree;
			}
			auto built = core::math::tree::Build(
				std::as_bytes(std::span(posed)),
				std::as_bytes(std::span(triangles)),
				uint32_t(triangles.size() / 3)
			);
			if (!built) return {};
			std::lock_guard guard(TreesLock());
			if (Trees().size() > 1024) Trees().clear();
			Trees()[key] = PosedTree{hash, *built};
			return *built;
		}
	}

	std::optional<MeshHit> RaycastMesh(
		const ecs::Store &store,
		ecs::Entity mesh,
		const Vector3 &origin,
		const Vector3 &direction,
		float limit
	) {
		const auto r = Resolve(store, mesh);
		if (!r) return std::nullopt;
		const std::vector<Vector3> posed = Posed(store, *r);
		std::optional<MeshHit> best;
		const std::vector<std::byte> tree = TreeOf(store, mesh, *r, posed);
		if (const auto hit = core::math::tree::Cast(tree, origin, direction, limit, true))
			best = MeshHit{hit->Triangle, hit->Weights, hit->Distance, {}};
		if (best) {
			const auto point = AtTriangle(
				store,
				*r,
				best->Triangle,
				Vector3(best->Weights.A, best->Weights.B, best->Weights.C),
				0.0f,
				true,
				true
			);
			if (point) best->Point = *point;
		}
		return best;
	}

	std::optional<MeshHit> ClosestOnMesh(const ecs::Store &store, ecs::Entity mesh, const Vector3 &point) {
		const auto r = Resolve(store, mesh);
		if (!r) return std::nullopt;
		const std::vector<Vector3> posed = Posed(store, *r);
		std::optional<MeshHit> best;
		const std::vector<std::byte> tree = TreeOf(store, mesh, *r, posed);
		if (const auto hit = core::math::tree::Closest(tree, point, INFINITY))
			best = MeshHit{hit->Triangle, hit->Weights, hit->Distance, {}};
		if (best) {
			const auto at = AtTriangle(
				store,
				*r,
				best->Triangle,
				Vector3(best->Weights.A, best->Weights.B, best->Weights.C),
				0.0f,
				true,
				true
			);
			if (at) best->Point = *at;
		}
		return best;
	}

	std::vector<std::optional<SurfaceContact>> ClosestOnMeshMany(
		const ecs::Store &store, ecs::Entity mesh, std::span<const Vector3> points, float limit
	) {
		const auto r = Resolve(store, mesh);
		if (!r) return {};
		const std::vector<Vector3> posed = Posed(store, *r);
		const std::vector<std::byte> tree = TreeOf(store, mesh, *r, posed);
		std::vector<std::optional<SurfaceContact>> out(points.size());
		if (tree.empty()) return out;
		for (size_t i = 0; i < points.size(); ++i) {
			const auto hit = core::math::tree::Closest(tree, points[i], limit);
			if (!hit) continue;
			const size_t t = size_t(hit->Triangle) * 3;
			const uint32_t a = r->Mesh.Index(t), b = r->Mesh.Index(t + 1), c = r->Mesh.Index(t + 2);
			if (a >= posed.size() || b >= posed.size() || c >= posed.size()) continue;
			// The face normal, turned to agree with the mesh's own normal at a
			// corner, so it points out whichever way the triangle is wound.
			Vector3 normal = core::math::triangles::Normal({posed[a], posed[b], posed[c]});
			Vector3 corner, cornerNormal;
			Place(store, *r, a, true, corner, cornerNormal);
			if (normal.Dot(cornerNormal) < 0.0f) normal = normal * -1.0f;
			out[i] = SurfaceContact{hit->Position, normal};
		}
		return out;
	}

	bool TopologyOf(const ecs::Store &store, ecs::Entity mesh, MeshTopology &out) {
		const auto r = Resolve(store, mesh);
		if (!r) return false;
		const size_t n = r->Mesh.Vertices();
		out.Positions.resize(n);
		out.UVs.resize(n);
		for (size_t v = 0; v < n; ++v) {
			out.Positions[v] = r->Mesh.Position(v);
			out.UVs[v] = r->Mesh.UV(v);
		}
		out.Indices.resize(r->Mesh.Indices());
		for (size_t i = 0; i < out.Indices.size(); ++i)
			out.Indices[i] = r->Mesh.Index(i);
		return true;
	}

	bool PoseMesh(const ecs::Store &store, ecs::Entity mesh, std::vector<Vector3> &out) {
		const auto r = Resolve(store, mesh);
		if (!r) return false;
		out = Posed(store, *r);
		return true;
	}

	bool VertexLabels(const ecs::Store &store, ecs::Entity mesh, int channel, std::vector<uint16_t> &out) {
		const auto r = Resolve(store, mesh);
		if (!r) return false;
		const size_t n = r->Mesh.Vertices();
		out.assign(n, 0);
		if (channel >= 0 && channel < int(EDITABLE_ATTRIBUTE_CHANNELS)) {
			if (r->Mesh.Editable == nullptr) return true;
			const auto &values = r->Mesh.Editable->Attributes[size_t(channel)];
			for (size_t v = 0; v < n && v < values.size(); ++v)
				out[v] = uint16_t(std::clamp(std::lround(values[v][3]), 0L, 65535L));
			return true;
		}
		std::array<uint16_t, 4> joints{};
		std::array<float, 4> weights{};
		for (size_t v = 0; v < n; ++v) {
			if (!r->Mesh.Skin(v, joints, weights)) break;
			size_t most = 0;
			for (size_t k = 1; k < 4; ++k)
				if (weights[k] > weights[most]) most = k;
			out[v] = joints[most];
		}
		return true;
	}

	bool VertexAttributes(
		const ecs::Store &store, ecs::Entity mesh, int channel, std::vector<std::array<float, 4>> &out
	) {
		const auto r = Resolve(store, mesh);
		if (!r || r->Mesh.Editable == nullptr || channel < 0 || channel >= int(EDITABLE_ATTRIBUTE_CHANNELS))
			return false;
		const auto &values = r->Mesh.Editable->Attributes[size_t(channel)];
		if (values.size() < r->Mesh.Vertices()) return false;
		out.assign(values.begin(), values.begin() + long(r->Mesh.Vertices()));
		return true;
	}

	bool MeshIsEditable(const ecs::Store &store, ecs::Entity mesh) {
		const auto r = Resolve(store, mesh);
		return r && r->Mesh.Editable != nullptr;
	}

	bool CaptureRestPose(const ecs::Store &store, ecs::Entity mesh, RestPose &out) {
		const auto r = Resolve(store, mesh);
		if (!r) return false;
		out.Local.resize(r->Mesh.Vertices());
		for (size_t v = 0; v < out.Local.size(); ++v)
			out.Local[v] = r->Mesh.Position(v);
		out.Centre = r->Centre;
		out.Scale = r->Scale;
		out.Editable = ecs::NULL_ENTITY;
		if (r->Mesh.Editable) {
			if (store.Get<EditableMesh>(mesh) == r->Mesh.Editable) {
				out.Editable = mesh;
			} else if (const Visual *visual = store.Get<Visual>(mesh)) {
				ecs::Entity owner = ecs::NULL_ENTITY;
				if (EditableNamed(store, visual->Mesh, owner)) out.Editable = owner;
			}
		}
		return true;
	}

	bool PoseRest(
		const ecs::Store &store,
		ecs::Entity mesh,
		const RestPose &rest,
		std::vector<Vector3> &world,
		std::vector<VertexLinear> *linear
	) {
		const auto r = Resolve(store, mesh);
		if (!r || r->Mesh.Vertices() != rest.Local.size()) return false;
		const size_t n = rest.Local.size();
		world.resize(n);
		if (linear) linear->resize(n);
		const Vector3 axes[3] = {Vector3(1, 0, 0), Vector3(0, 1, 0), Vector3(0, 0, 1)};
		for (size_t v = 0; v < n; ++v) {
			Vector3 local = rest.Local[v];
			// The blended skin map's columns, identity when unskinned.
			Vector3 columns[3] = {axes[0], axes[1], axes[2]};
			std::array<uint16_t, 4> joints{};
			std::array<float, 4> weights{};
			if (!r->Bones.empty() && r->Mesh.Skin(v, joints, weights)) {
				Vector3 blended, blendedColumns[3];
				float total = 0.0f;
				for (int k = 0; k < 4; ++k) {
					const float w = weights[size_t(k)];
					if (w <= 0.0f) continue;
					const std::optional<CFrame> &palette = r->PaletteAt(store, joints[size_t(k)]);
					if (!palette) continue;
					blended = blended + palette->PointToWorldSpace(local) * w;
					for (int c = 0; c < 3; ++c)
						blendedColumns[c] = blendedColumns[c] + palette->VectorToWorldSpace(axes[c]) * w;
					total += w;
				}
				if (total > 0.0f) {
					local = blended / total;
					for (int c = 0; c < 3; ++c)
						columns[c] = blendedColumns[c] / total;
				}
			}
			const Vector3 scaled = (local - rest.Centre) * rest.Scale;
			world[v] = r->Frame.Position + r->Frame.VectorToWorldSpace(scaled);
			if (linear) {
				VertexLinear &m = (*linear)[v];
				m.X = r->Frame.VectorToWorldSpace(columns[0] * rest.Scale);
				m.Y = r->Frame.VectorToWorldSpace(columns[1] * rest.Scale);
				m.Z = r->Frame.VectorToWorldSpace(columns[2] * rest.Scale);
			}
		}
		return true;
	}
}

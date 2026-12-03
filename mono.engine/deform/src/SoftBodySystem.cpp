// See `engine/deform/SoftBodySystem.hpp`.

#include <engine/deform/Lattice.hpp>
#include <engine/deform/SoftBodySystem.hpp>

#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>

namespace engine::deform {

	namespace {
		struct BodyState {
			uint64_t Signature = 0;
			ecs::Entity Mesh;
			ParticleSystem System;
			// Mesh vertex to particle.
			std::vector<uint32_t> Weld;
			// Particle to the first Mesh vertex that made it.
			std::vector<uint32_t> Source;
			std::vector<float> Retention;
			// Retention as built, for MendSoftBody to give back.
			std::vector<float> BuiltRetention;
			// Inverse masses of particles a script pinned, to give back.
			std::map<uint32_t, float> Pinned;
			uint32_t Centre = 0;
			scene::MeshTopology Topology;
			std::vector<Vector3> Rest;
			// Each Topology triangle's three edge links, or UINT32_MAX for a
			// triangle that welded flat.
			std::vector<uint32_t> TriangleLinks;
			// Torn links counted when the mesh was last drawn.
			size_t DrawnTorn = 0;
			// In place: the Mesh's shape as captured before anything was
			// written, each vertex's local-to-world map this step, whether
			// the Mesh now holds written positions, and whether this body
			// put the Mesh's fit box there.
			scene::RestPose Captured;
			std::vector<scene::VertexLinear> Linear;
			bool Written = false;
			bool AddedFit = false;
			float Substep = 1.0f / 240.0f;
			bool MeshBuilt = false;
		};

		struct WorldState {
			std::map<uint64_t, BodyState> Bodies;
		};

		std::mutex &Lock() {
			static std::mutex lock;
			return lock;
		}

		WorldState *WorldOf(const ecs::Store &store, bool create) {
			static std::map<uint64_t, WorldState> worlds;
			std::lock_guard guard(Lock());
			const auto found = worlds.find(store.Identity());
			if (found != worlds.end()) return &found->second;
			return create ? &worlds[store.Identity()] : nullptr;
		}

		uint64_t Mix(uint64_t hash, const void *data, size_t size) {
			const auto *bytes = static_cast<const unsigned char *>(data);
			for (size_t i = 0; i < size; ++i)
				hash = (hash ^ bytes[i]) * 1099511628211ull;
			return hash;
		}

		float Length(const Vector3 &v) {
			return std::sqrt(v.MagnitudeSquared());
		}

		// How strongly each layer reaches a rest point: 1 at its centre, 0 at
		// its radius.
		void LayerEffect(const std::vector<std::pair<scene::SoftBodyLayer, CFrame>> &layers, const Vector3 &p,
						 float &softness, float &crease) {
			softness = crease = 0.0f;
			for (const auto &[layer, frame] : layers) {
				if (layer.Radius <= 0.0f) continue;
				const float reach = 1.0f - Length(p - frame.PointToWorldSpace(layer.Center)) / layer.Radius;
				if (reach <= 0.0f) continue;
				softness = std::max(softness, layer.Softness * reach);
				crease = std::max(crease, layer.Crease * reach);
			}
		}

		void Build(BodyState &state, const scene::SoftBody &row,
				   const std::vector<std::pair<scene::SoftBodyLayer, CFrame>> &layers) {
			ParticleSystem &system = state.System;
			system = ParticleSystem();
			const size_t vertices = state.Rest.size();
			float extent = 0.0f;
			for (const Vector3 &p : state.Rest)
				extent = std::max(extent, std::abs(p.X) + std::abs(p.Y) + std::abs(p.Z));
			const float cell = std::max(extent, 1.0f) * 1e-5f;

			// Weld seam duplicates so the body stays closed.
			std::map<std::array<int64_t, 3>, uint32_t> welded;
			state.Weld.assign(vertices, 0);
			state.Source.clear();
			for (size_t v = 0; v < vertices; ++v) {
				const Vector3 &p = state.Rest[v];
				const std::array<int64_t, 3> key{int64_t(std::llround(p.X / cell)), int64_t(std::llround(p.Y / cell)),
												 int64_t(std::llround(p.Z / cell))};
				const auto found = welded.find(key);
				if (found != welded.end()) {
					state.Weld[v] = found->second;
					continue;
				}
				const uint32_t particle = system.AddParticle(p, 1.0f);
				welded[key] = particle;
				state.Weld[v] = particle;
				state.Source.push_back(uint32_t(v));
			}
			const uint32_t surface = uint32_t(system.Count());
			Vector3 centroid;
			for (uint32_t p = 0; p < surface; ++p)
				centroid = centroid + system.Positions[p];
			centroid = surface ? centroid / float(surface) : centroid;
			state.Centre = system.AddParticle(centroid, 1.0f);
			const float inverseMass = float(system.Count()) / std::max(row.Mass, 1e-6f);
			std::fill(system.InverseMasses.begin(), system.InverseMasses.end(), inverseMass);

			std::vector<float> softness(system.Count()), crease(system.Count());
			for (uint32_t p = 0; p < system.Count(); ++p)
				LayerEffect(layers, system.Positions[p], softness[p], crease[p]);
			state.Retention.assign(system.Count(), 0.0f);
			for (uint32_t p = 0; p < system.Count(); ++p)
				state.Retention[p] = std::clamp(row.ShapeRetention, 0.0f, 1.0f) * (1.0f - softness[p]);
			state.BuiltRetention = state.Retention;
			state.Pinned.clear();

			// Edges, and the two corners opposite each shared edge.
			const float stretch = StretchCompliance(1.0f - std::clamp(row.Stiffness, 0.0f, 1.0f));
			std::map<std::pair<uint32_t, uint32_t>, std::vector<uint32_t>> edges;
			const auto &indices = state.Topology.Indices;
			state.TriangleLinks.assign(indices.size() / 3 * 3, UINT32_MAX);
			state.DrawnTorn = 0;
			for (size_t t = 0; t + 2 < indices.size(); t += 3) {
				const uint32_t c[3] = {state.Weld[indices[t]], state.Weld[indices[t + 1]], state.Weld[indices[t + 2]]};
				if (c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
				for (int k = 0; k < 3; ++k) {
					const uint32_t a = c[k], b = c[(k + 1) % 3], opposite = c[(k + 2) % 3];
					edges[{std::min(a, b), std::max(a, b)}].push_back(opposite);
				}
				// The tetrahedron this triangle closes with the centre.
				const float rest =
					(system.Positions[c[1]] - system.Positions[c[0]])
						.Cross(system.Positions[c[2]] - system.Positions[c[0]])
						.Dot(system.Positions[state.Centre] - system.Positions[c[0]]) /
					6.0f;
				const float give = 1.0f - std::clamp(row.Pressure, 0.0f, 1.0f);
				if (row.KeepVolume)
					system.Volumes.push_back({{c[0], c[1], c[2], state.Centre}, rest, give * give * 1e-1f});
			}
			std::map<std::pair<uint32_t, uint32_t>, uint32_t> edgeLinks;
			for (const auto &[pair, opposites] : edges) {
				const float soft = std::max(softness[pair.first], softness[pair.second]);
				edgeLinks[pair] = uint32_t(system.Links.size());
				system.Connect(pair.first, pair.second, stretch + soft * soft * 1e-2f, LinkKind::Stretch);
				if (opposites.size() == 2) {
					const float fold = std::max(crease[opposites[0]], crease[opposites[1]]);
					system.Connect(opposites[0], opposites[1], BendCompliance(row.Stiffness * (1.0f - fold)), LinkKind::Bend);
				}
			}
			for (size_t t = 0; t + 2 < indices.size(); t += 3) {
				const uint32_t c[3] = {state.Weld[indices[t]], state.Weld[indices[t + 1]], state.Weld[indices[t + 2]]};
				if (c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
				for (int k = 0; k < 3; ++k)
					state.TriangleLinks[t + k] = edgeLinks[{std::min(c[k], c[(k + 1) % 3]), std::max(c[k], c[(k + 1) % 3])}];
			}
		}

		// Triangles whose edges all hold. Returns the number of torn edges.
		size_t Untorn(BodyState &state, std::vector<uint32_t> &indices) {
			const auto &links = state.System.Links;
			size_t torn = 0;
			for (const Link &link : links) {
				if (!link.Torn) continue;
				++torn;
			}
			const auto &all = state.Topology.Indices;
			indices.clear();
			for (size_t t = 0; t + 2 < all.size(); t += 3) {
				bool holds = true;
				for (int k = 0; k < 3; ++k) {
					const uint32_t l = state.TriangleLinks[t + k];
					holds = holds && (l == UINT32_MAX || !links[l].Torn);
				}
				if (holds) indices.insert(indices.end(), {all[t], all[t + 1], all[t + 2]});
			}
			return torn;
		}

		std::vector<Collider> Colliders(ecs::Store &store, const ParticleSystem &system, float margin) {
			std::vector<Collider> out;
			if (system.Positions.empty()) return out;
			Vector3 low = system.Positions[0], high = low;
			for (const Vector3 &p : system.Positions) {
				low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
				high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
			}
			store.Query<const scene::Transform, const scene::Collider, const scene::Bounds>().Each(
				[&](ecs::Entity, const scene::Transform &transform, const scene::Collider &collider, const scene::Bounds &bounds) {
					if (collider.Trigger) return;
					const Vector3 &c = transform.Frame.Position;
					const float r = Length(bounds.HalfExtent) + margin;
					if (c.X + r < low.X || c.X - r > high.X || c.Y + r < low.Y || c.Y - r > high.Y || c.Z + r < low.Z ||
						c.Z - r > high.Z)
						return;
					Collider shape;
					shape.Frame = transform.Frame;
					if (collider.Shape == scene::ShapeKind::Sphere) {
						shape.Shape = ColliderShape::Sphere;
						shape.Size = Vector3(collider.Extent.X, 0, 0);
					} else if (collider.Shape == scene::ShapeKind::Cylinder) {
						shape.Shape = ColliderShape::Capsule;
						shape.Size = Vector3(collider.Extent.X, std::max(0.0f, collider.Extent.Y - collider.Extent.X), 0);
					} else {
						shape.Shape = ColliderShape::Box;
						shape.Size = collider.Extent;
					}
					out.push_back(shape);
				}
			);
			return out;
		}

		// Puts the captured shape back into the Mesh and lifts the fit box
		// this body added.
		void Restore(ecs::Store &store, BodyState &state) {
			const ecs::Entity editable = state.Captured.Editable;
			if (state.Written && store.Alive(editable) && store.Get<scene::EditableMesh>(editable) &&
				store.Get<scene::EditableMesh>(editable)->Positions.size() == state.Captured.Local.size()) {
				(void)scene::SetEditableVertexStream(
					store, editable, scene::EditableVertexStream::Position, std::as_bytes(std::span(state.Captured.Local))
				);
				if (state.AddedFit) store.Remove<scene::EditableMeshFit>(editable);
			}
			state.Written = state.AddedFit = false;
		}

		// `m` inverted, or nullopt when it is (nearly) singular.
		std::optional<scene::VertexLinear> Inverse(const scene::VertexLinear &m) {
			const Vector3 &a = m.X, &b = m.Y, &c = m.Z;
			const Vector3 r0 = b.Cross(c), r1 = c.Cross(a), r2 = a.Cross(b);
			const float det = a.Dot(r0);
			if (!(std::abs(det) > 1e-12f)) return std::nullopt;
			const float inv = 1.0f / det;
			// Rows of the inverse are r0, r1, r2 over det; return its columns.
			return scene::VertexLinear{
				Vector3(r0.X, r1.X, r2.X) * inv, Vector3(r0.Y, r1.Y, r2.Y) * inv, Vector3(r0.Z, r1.Z, r2.Z) * inv
			};
		}

		// Writes the deformed shape (or, previewing Rest, the captured one)
		// into the Mesh: each vertex's world offset from its posed rest place,
		// taken back through its own local-to-world map.
		void PublishInPlace(ecs::Store &store, ecs::Entity body, BodyState &state, scene::SoftBodyPreview preview) {
			const ecs::Entity editable = state.Captured.Editable;
			const scene::EditableMesh *mesh = store.Alive(editable) ? store.Get<scene::EditableMesh>(editable) : nullptr;
			const size_t n = state.Captured.Local.size();
			if (mesh == nullptr || mesh->Positions.size() != n || state.Linear.size() != n || state.Rest.size() != n) return;
			if (!state.Written && store.Get<scene::EditableMeshFit>(editable) == nullptr) {
				// Fit by the rest box from now on, so moving vertices do not
				// move the whole mesh.
				Vector3 low = n ? state.Captured.Local[0] : Vector3(), high = low;
				for (const Vector3 &p : state.Captured.Local) {
					low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
					high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
				}
				store.Set(editable, scene::EditableMeshFit{low, high});
				state.AddedFit = true;
			}
			std::vector<Vector3> local(state.Captured.Local);
			if (preview != scene::SoftBodyPreview::Rest) {
				for (size_t v = 0; v < n; ++v) {
					const Vector3 offset = state.System.Positions[state.Weld[v]] - state.Rest[v];
					const std::optional<scene::VertexLinear> inverse = Inverse(state.Linear[v]);
					if (!inverse) continue;
					local[v] = local[v] + inverse->X * offset.X + inverse->Y * offset.Y + inverse->Z * offset.Z;
				}
			}
			(void)scene::SetEditableVertexStream(store, editable, scene::EditableVertexStream::Position, std::as_bytes(std::span(local)));
			state.Written = true;
			// The Mesh is what is seen; the body draws nothing of its own.
			(void)scene::SetLocalTransparency(store, state.Mesh, 0.0f);
			(void)scene::SetLocalTransparency(store, body, 1.0f);
		}

		void Publish(ecs::Store &store, ecs::Entity body, BodyState &state, scene::SoftBodyPreview preview) {
			const auto &topology = state.Topology;
			std::vector<Vector3> positions(topology.Positions.size());
			for (size_t v = 0; v < positions.size(); ++v)
				positions[v] = state.System.Positions[state.Weld[v]];
			std::vector<uint32_t> indices;
			const size_t torn = Untorn(state, indices);
			if (!state.MeshBuilt || torn != state.DrawnTorn) {
				state.DrawnTorn = torn;
				scene::EditableMeshGeometry geometry;
				geometry.Positions = positions;
				geometry.Normals.assign(positions.size(), Vector3(0, 1, 0));
				geometry.UVs = topology.UVs;
				geometry.Colours.assign(positions.size(), core::Color3(1, 1, 1));
				geometry.Alphas.assign(positions.size(), 1.0f);
				geometry.Indices = std::move(indices);
				state.MeshBuilt = scene::ReplaceEditableMesh(store, body, std::move(geometry)) != scene::EditableMeshCommit::Invalid;
			} else {
				(void)scene::SetEditableVertexStream(
					store, body, scene::EditableVertexStream::Position, std::as_bytes(std::span(positions))
				);
			}
			(void)scene::RecalculateEditableMeshNormals(store, body);

			Vector3 low = positions.empty() ? Vector3() : positions[0], high = low;
			for (const Vector3 &p : positions) {
				low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
				high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
			}
			const Vector3 half = (high - low) * 0.5f;
			if (auto *transform = store.GetMutable<scene::Transform>(body)) {
				if (auto *previous = store.GetMutable<scene::PreviousTransform>(body)) previous->Frame = transform->Frame;
				transform->Frame = CFrame((low + high) * 0.5f);
			}
			if (auto *bounds = store.GetMutable<scene::Bounds>(body))
				bounds->HalfExtent = Vector3(std::max(half.X, 1e-3f), std::max(half.Y, 1e-3f), std::max(half.Z, 1e-3f));
			if (auto *visual = store.GetMutable<scene::Visual>(body)) {
				const core::Name name = scene::EditableMeshContentName(store, body);
				if (visual->Mesh != name) visual->Mesh = name;
			}

			// Which of the two shapes this viewer sees.
			const float soft = preview == scene::SoftBodyPreview::Rest ? 1.0f : 0.0f;
			const float rest = preview == scene::SoftBodyPreview::Deformed ? 1.0f : (preview == scene::SoftBodyPreview::Both ? 0.75f : 0.0f);
			(void)scene::SetLocalTransparency(store, body, soft);
			(void)scene::SetLocalTransparency(store, state.Mesh, rest);
		}

		BodyState *Find(const ecs::Store &store, ecs::Entity body) {
			WorldState *world = WorldOf(store, false);
			if (world == nullptr) return nullptr;
			const auto found = world->Bodies.find(body.Id);
			return found == world->Bodies.end() || found->second.System.Positions.empty() ? nullptr : &found->second;
		}
	}

	size_t StepSoftBodies(ecs::Store &store, float dt, bool present) {
		WorldState &world = *WorldOf(store, true);
		std::vector<ecs::Entity> bodies;
		store.Query<const scene::SoftBody>().Each([&](ecs::Entity e, const scene::SoftBody &) { bodies.push_back(e); });
		std::sort(bodies.begin(), bodies.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });

		// A body that is gone gives its Mesh back to the viewer.
		for (auto it = world.Bodies.begin(); it != world.Bodies.end();) {
			const bool alive = std::any_of(bodies.begin(), bodies.end(), [&](ecs::Entity b) { return b.Id == it->first; });
			if (!alive && present && store.Alive(it->second.Mesh)) {
				(void)scene::SetLocalTransparency(store, it->second.Mesh, 0.0f);
				Restore(store, it->second);
			}
			it = alive ? std::next(it) : world.Bodies.erase(it);
		}

		size_t stepped = 0;
		for (const ecs::Entity body : bodies) {
			const scene::SoftBody row = *store.Get<scene::SoftBody>(body);
			BodyState &state = world.Bodies[body.Id];
			// Leaving in place, or switched off: the Mesh gets its shape back.
			if (state.Written && (!row.DeformInPlace || !row.Enabled || state.Captured.Editable == ecs::NULL_ENTITY ||
								  row.Mesh != state.Mesh)) {
				if (present) Restore(store, state);
				state.Written = false;
			}
			std::vector<Vector3> rest;
			if (row.DeformInPlace) {
				// Posed from the shape captured before any write, so writing
				// the Mesh never feeds back into where it is pulled to.
				if (state.Captured.Local.empty() || state.Mesh != row.Mesh ||
					!scene::PoseRest(store, row.Mesh, state.Captured, rest, &state.Linear)) {
					if (state.Written && present) Restore(store, state);
					if (!scene::CaptureRestPose(store, row.Mesh, state.Captured)) continue;
					if (!scene::PoseRest(store, row.Mesh, state.Captured, rest, &state.Linear)) continue;
				}
			} else {
				state.Captured = scene::RestPose{};
				state.Linear.clear();
				if (!scene::PoseMesh(store, row.Mesh, rest)) continue;
			}

			std::vector<std::pair<scene::SoftBodyLayer, CFrame>> layers;
			const scene::Transform *meshTransform = store.Get<scene::Transform>(row.Mesh);
			const CFrame meshFrame = meshTransform ? meshTransform->Frame : CFrame();
			const size_t count = rest.size();
			std::vector<ecs::Entity> layerEntities;
			store.EachChild(body, [&](ecs::Entity e) {
				if (store.Get<scene::SoftBodyLayer>(e)) layerEntities.push_back(e);
			});
			std::sort(layerEntities.begin(), layerEntities.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
			for (const ecs::Entity e : layerEntities) {
				layers.push_back({*store.Get<scene::SoftBodyLayer>(e), meshFrame});
			}
			// What the solver keeps across steps does not change these.
			scene::SoftBody structural = row;
			structural.Gravity = Vector3();
			structural.Damping = structural.Friction = structural.Thickness = structural.TearStretch = 0.0f;
			structural.Substeps = structural.Iterations = 0;
			structural.PreviewMode = scene::SoftBodyPreview::Deformed;
			structural.Enabled = structural.CollideWithParts = false;
			uint64_t signature = Mix(Mix(1469598103934665603ull, &structural, sizeof(structural)), &count, sizeof(count));
			for (const auto &[layer, frame] : layers)
				signature = Mix(signature, &layer, sizeof(layer));

			if (signature != state.Signature || state.System.Positions.empty()) {
				if (!scene::TopologyOf(store, row.Mesh, state.Topology)) continue;
				state.Rest = rest;
				state.Mesh = row.Mesh;
				Build(state, row, layers);
				state.Signature = signature;
				state.MeshBuilt = false;
			}
			if (!row.Enabled) continue;

			// Pull each particle toward where the Mesh puts it now.
			ParticleSystem &system = state.System;
			system.Anchors.clear();
			Vector3 centroid;
			for (uint32_t p = 0; p < state.Source.size(); ++p) {
				const Vector3 target = rest[state.Source[p]];
				centroid = centroid + target;
				// A pinned particle stays where a script put it.
				if (state.Retention[p] > 0.0f && !state.Pinned.contains(p)) system.Anchors.push_back({p, target, state.Retention[p]});
			}
			if (!state.Source.empty() && state.Retention[state.Centre] > 0.0f)
				system.Anchors.push_back({state.Centre, centroid / float(state.Source.size()), state.Retention[state.Centre]});
			state.Rest = rest;

			Settings settings;
			settings.Gravity = row.Gravity;
			settings.Damping = row.Damping;
			settings.Thickness = row.Thickness;
			settings.Friction = row.Friction;
			settings.TearStretch = row.TearStretch;
			settings.Substeps = std::clamp(row.Substeps, 1, 64);
			settings.Iterations = std::clamp(row.Iterations, 1, 64);
			std::vector<Collider> colliders;
			if (row.CollideWithParts) {
				colliders = Colliders(store, system, 1.0f + row.Thickness);
				// Never collide with the part this body is the soft copy of.
				if (const scene::Collider *own = store.Get<scene::Collider>(row.Mesh)) {
					(void)own;
					const scene::Transform *transform = store.Get<scene::Transform>(row.Mesh);
					colliders.erase(
						std::remove_if(colliders.begin(), colliders.end(), [&](const Collider &c) {
							return transform && c.Frame.Position == transform->Frame.Position;
						}),
						colliders.end()
					);
				}
			}
			state.Substep = dt / float(settings.Substeps);
			if (system.Step(dt, settings, colliders) > 0) {
				// Let go of a torn edge's ends so the tear gapes instead of
				// being pulled shut.
				for (const Link &link : system.Links)
					if (link.Torn) state.Retention[link.A] = state.Retention[link.B] = 0.0f;
			}
			++stepped;
			if (present) {
				if (row.DeformInPlace)
					PublishInPlace(store, body, state, row.PreviewMode);
				else
					Publish(store, body, state, row.PreviewMode);
			}
		}
		return stepped;
	}

	void RegisterSoftBodySystem(ecs::Scheduler &scheduler, bool present) {
		if (scheduler.HasSystem("deform.softbody", ecs::Phase::Simulation)) return;
		scheduler.Add("deform.softbody", ecs::Phase::Simulation, [present](ecs::Store &store) {
			(void)StepSoftBodies(store, store.Time().Delta, present);
		});
	}

	std::optional<std::vector<Vector3>> DeformedVertices(const ecs::Store &store, ecs::Entity body) {
		const BodyState *state = Find(store, body);
		if (state == nullptr) return std::nullopt;
		std::vector<Vector3> out(state->Weld.size());
		for (size_t v = 0; v < out.size(); ++v)
			out[v] = state->System.Positions[state->Weld[v]];
		return out;
	}

	std::optional<std::vector<float>> Displacements(const ecs::Store &store, ecs::Entity body) {
		const BodyState *state = Find(store, body);
		if (state == nullptr) return std::nullopt;
		std::vector<float> out(state->Weld.size());
		for (size_t v = 0; v < out.size(); ++v)
			out[v] = Length(state->System.Positions[state->Weld[v]] - state->Rest[v]);
		return out;
	}

	size_t Poke(ecs::Store &store, ecs::Entity body, const Vector3 &point, float radius, const Vector3 &velocity) {
		BodyState *state = Find(store, body);
		if (state == nullptr || !(radius > 0.0f)) return 0;
		size_t moved = 0;
		ParticleSystem &system = state->System;
		for (size_t p = 0; p < system.Count(); ++p) {
			const float reach = 1.0f - Length(system.Positions[p] - point) / radius;
			if (reach <= 0.0f || system.InverseMasses[p] == 0.0f) continue;
			system.Previous[p] = system.Previous[p] - velocity * (state->Substep * reach);
			++moved;
		}
		return moved;
	}

	namespace {
		BodyState *MutableFind(const ecs::Store &store, ecs::Entity body) {
			return const_cast<BodyState *>(Find(store, body));
		}

		float SignedVolume(const ParticleSystem &system, const Volume &volume) {
			const Vector3 &a = system.Positions[volume.Particles[0]];
			return (system.Positions[volume.Particles[1]] - a)
					   .Cross(system.Positions[volume.Particles[2]] - a)
					   .Dot(system.Positions[volume.Particles[3]] - a) /
				   6.0f;
		}
	}

	std::optional<NearestVertex> FindNearestVertex(const ecs::Store &store, ecs::Entity body, const Vector3 &point) {
		const BodyState *state = Find(store, body);
		if (state == nullptr || state->Weld.empty()) return std::nullopt;
		NearestVertex best;
		float bestSquared = INFINITY;
		for (uint32_t v = 0; v < state->Weld.size(); ++v) {
			const float d = (state->System.Positions[state->Weld[v]] - point).MagnitudeSquared();
			if (d < bestSquared) {
				bestSquared = d;
				best.Vertex = v;
			}
		}
		best.Distance = std::sqrt(bestSquared);
		return best;
	}

	std::optional<Vector3> VertexVelocity(const ecs::Store &store, ecs::Entity body, uint32_t vertex) {
		const BodyState *state = Find(store, body);
		if (state == nullptr || vertex >= state->Weld.size()) return std::nullopt;
		const uint32_t p = state->Weld[vertex];
		return (state->System.Positions[p] - state->System.Previous[p]) / state->Substep;
	}

	bool PlaceVertex(ecs::Store &store, ecs::Entity body, uint32_t vertex, const Vector3 &position) {
		BodyState *state = MutableFind(store, body);
		if (state == nullptr || vertex >= state->Weld.size()) return false;
		const uint32_t p = state->Weld[vertex];
		state->System.Positions[p] = state->System.Previous[p] = position;
		return true;
	}

	bool PinVertex(ecs::Store &store, ecs::Entity body, uint32_t vertex, bool pinned) {
		BodyState *state = MutableFind(store, body);
		if (state == nullptr || vertex >= state->Weld.size()) return false;
		const uint32_t p = state->Weld[vertex];
		auto &masses = state->System.InverseMasses;
		const auto held = state->Pinned.find(p);
		if (pinned && held == state->Pinned.end()) {
			state->Pinned[p] = masses[p];
			masses[p] = 0.0f;
			state->System.Previous[p] = state->System.Positions[p];
		} else if (!pinned && held != state->Pinned.end()) {
			masses[p] = held->second;
			state->Pinned.erase(held);
		}
		return true;
	}

	size_t TornEdges(const ecs::Store &store, ecs::Entity body) {
		const BodyState *state = Find(store, body);
		if (state == nullptr) return 0;
		return size_t(std::count_if(state->System.Links.begin(), state->System.Links.end(), [](const Link &l) { return l.Torn; }));
	}

	size_t MendSoftBody(ecs::Store &store, ecs::Entity body) {
		BodyState *state = MutableFind(store, body);
		if (state == nullptr) return 0;
		size_t mended = 0;
		for (Link &link : state->System.Links) {
			if (!link.Torn) continue;
			link.Torn = false;
			++mended;
		}
		if (mended > 0) state->Retention = state->BuiltRetention;
		return mended;
	}

	bool ResetSoftBody(ecs::Store &store, ecs::Entity body) {
		WorldState *world = WorldOf(store, false);
		return world != nullptr && world->Bodies.erase(body.Id) > 0;
	}

	std::optional<float> VolumeRatio(const ecs::Store &store, ecs::Entity body) {
		const BodyState *state = Find(store, body);
		if (state == nullptr) return std::nullopt;
		float now = 0.0f, rest = 0.0f;
		for (const Volume &volume : state->System.Volumes) {
			now += SignedVolume(state->System, volume);
			rest += volume.Rest;
		}
		if (std::abs(rest) < 1e-12f) return std::nullopt;
		return now / rest;
	}
}

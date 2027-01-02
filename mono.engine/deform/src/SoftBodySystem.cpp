// See `engine/deform/SoftBodySystem.hpp`.

#include "BodySurface.hpp"
#include "ClothHandoff.hpp"
#include "DeformColliders.hpp"
#include "Inertia.hpp"
#include "LinkBatches.hpp"
#include "OriginShift.hpp"
#include "PartColliders.hpp"
#include "ParticleView.hpp"
#include "Proxy.hpp"
#include "StepCapture.hpp"
#include "TissueLattice.hpp"
#include "WorldLease.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/deform/Lattice.hpp>
#include <engine/deform/Presentation.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/editable/EditableMeshMotion.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <tuple>

namespace engine::deform {

	namespace {
		// Where each particle was last found clear of a closed surface, and
		// what `BodySurface::Travelled` may come to, less how far the particle
		// has gone, before it could be nearer than that: particles well off the
		// surface are passed over until then.
		struct ClearOfSurface {
			uint64_t Pose = 0;
			std::vector<std::pair<Vector3, double>> Particles;
		};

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
			// Whether the last draw added the particle spheres.
			bool DrewParticles = false;
			// Whether the body's own mesh is only those, deformed in place.
			bool DrewSpheres = false;
			// Whether this world has drawn the body, so a step that draws
			// nothing (`Presentation.hpp`) still gives its Mesh back.
			bool Drawn = false;
			// In place: the Mesh's shape as captured before anything was
			// written, each vertex's local-to-world map this step, whether
			// the Mesh now holds written positions, and whether this body
			// put the Mesh's fit box there.
			scene::RestPose Captured;
			std::vector<scene::VertexLinear> Linear;
			bool Written = false;
			bool AddedFit = false;
			// The Mesh's revision right after this body last wrote it: a
			// different one means something else has written it since.
			uint32_t WrittenRevision = 0;
			float Substep = 1.0f / 240.0f;
			bool MeshBuilt = false;
			// Bend stiffness, or below 0 to bend as stiff as the edges.
			float Rigidity = -1.0f;
			// A split copy: the two vertices each added vertex sits between,
			// in the order they were added after the Mesh's own.
			std::vector<std::array<uint32_t, 2>> Split;
			// A MeshCloth: free except where its pins (world centre, radius,
			// strength at build) hold it.
			bool Cloth = false;
			std::vector<std::array<float, 5>> Pins;
			// A SoftTissue's lumps: each region's member particles and the
			// share its shape is matched by.
			std::vector<std::pair<std::vector<uint32_t>, float>> Lumps;
			// Against a Body: the triangle each particle was nearest last, and
			// which particles were built inside it (a garment sewn a little
			// under the skin), left there until they first come out.
			std::vector<uint32_t> Hints;
			std::vector<uint8_t> SewnUnder;
			ClearOfSurface Clear;
			bool SewnKnown = false;
			// As a layer under others: whether its triangles face the body (so
			// they are turned over to face away); unknown until it first has one.
			std::optional<bool> FacesBody;
			// One particle's mass, for how hard a layer over it pushes back.
			float ParticleMass = 0.0f;
			// The same against each cloth under this one, by that cloth.
			std::map<uint64_t, std::pair<std::vector<uint32_t>, std::vector<uint8_t>>> Under;
			// Each collider part's frame and each anchor's target at the last
			// step, so this step sweeps from them.
			std::map<uint64_t, CFrame> LastFrames;
			std::map<uint64_t, CFrame> LastColliderFrames;
			std::vector<Vector3> LastTargets;
			// The part's frame at the last step, for the inertia block.
			std::optional<CFrame> Reference;
			// A MeshCloth's per-particle weights from its WeightAttribute:
			// (move, max distance scale, backstop scale, friction scale).
			std::vector<std::array<float, 4>> Weighting;
			// With a proxy, how each drawn vertex rides it, and its triangles.
			std::vector<detail::ProxyBinding> Binding;
			std::vector<uint32_t> ProxyTriangles;
			// A SoftTissue on lattices: its regions, nodes and embedding, and the
			// rest offsets set for its regions (kept over rebuilds).
			std::optional<detail::TissueLattice> Tissue;
			std::map<size_t, std::vector<std::pair<Vector3, std::vector<Vector3>>>> TissueOffsets;
		};

		// One body to step: a SoftBody as authored, or a MeshSoftBody read as
		// one (its parent is the Mesh, Recovery the shape retention).
		struct Job {
			ecs::Entity Body;
			scene::SoftBody Row;
			float Rigidity = -1.0f;
			int32_t Resolution = 0;
			// The part whose look a drawn copy takes, or null.
			ecs::Entity Look;
			// A MeshCloth's air and pins.
			bool Cloth = false;
			Vector3 Wind;
			float WindDrag = 0.0f;
			bool SelfCollision = false;
			SolverKind Solver = SolverKind::XPBD;
			// The part whose posed surface the cloth stays outside of.
			ecs::Entity Contact;
			std::vector<scene::ClothPin> Pins;
			// A SoftTissue's regions.
			std::vector<scene::SoftTissueRegion> Regions;
			// Debug drawing, link-against-shape tests, and where the Body's
			// regions come from.
			bool ShowParticles = false;
			bool EdgeCollision = false;
			bool PushParts = false;
			int32_t RegionAttribute = -1;
			// The inertia block and, for a MeshCloth, its limits.
			scene::DeformInertia Inertia;
			scene::ClothLimits Limits;
			// A SoftTissue's support, and its inertia block for its regions.
			float Support = 1.0f;
			scene::DeformInertia TissueInertia;
		};

		// Each triangle split in four `levels` times, midpoints shared along
		// edges; `split` gets each added vertex's two ends.
		void SplitTopology(
			scene::MeshTopology &topology, int32_t levels, std::vector<std::array<uint32_t, 2>> &split
		) {
			split.clear();
			for (int32_t level = 0; level < levels; ++level) {
				std::map<std::pair<uint32_t, uint32_t>, uint32_t> middles;
				std::vector<uint32_t> indices;
				indices.reserve(topology.Indices.size() * 4);
				auto middle = [&](uint32_t a, uint32_t b) {
					const auto key = std::pair(std::min(a, b), std::max(a, b));
					const auto found = middles.find(key);
					if (found != middles.end()) return found->second;
					const uint32_t made = uint32_t(topology.Positions.size());
					topology.Positions.push_back((topology.Positions[a] + topology.Positions[b]) * 0.5f);
					const core::Vector2 ua = a < topology.UVs.size() ? topology.UVs[a] : core::Vector2();
					const core::Vector2 ub = b < topology.UVs.size() ? topology.UVs[b] : core::Vector2();
					topology.UVs.push_back(core::Vector2((ua.X + ub.X) * 0.5f, (ua.Y + ub.Y) * 0.5f));
					split.push_back({a, b});
					middles.emplace(key, made);
					return made;
				};
				for (size_t t = 0; t + 2 < topology.Indices.size(); t += 3) {
					const uint32_t a = topology.Indices[t], b = topology.Indices[t + 1],
								   c = topology.Indices[t + 2];
					const uint32_t ab = middle(a, b), bc = middle(b, c), ca = middle(c, a);
					indices.insert(indices.end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
				}
				topology.Indices = std::move(indices);
			}
		}

		// `rest` grown by the split vertices, each the middle of its two ends.
		void ExtendRest(std::vector<Vector3> &rest, const std::vector<std::array<uint32_t, 2>> &split) {
			rest.reserve(rest.size() + split.size());
			for (const auto &[a, b] : split)
				rest.push_back((rest[a] + rest[b]) * 0.5f);
		}

		// A built-in mesh (`engine.Cube`, `engine.Sphere` and the rest, or no
		// name, which draws the cube) recorded in the world's catalogue so it
		// can be read like a loaded one.
		void EnsureBuiltin(ecs::Store &store, ecs::Entity part) {
			const scene::Visual *visual = store.Get<scene::Visual>(part);
			if (visual == nullptr || store.Get<scene::EditableMesh>(part) != nullptr) return;
			static const core::Name CUBE("engine.Cube");
			const core::Name name = visual->Mesh.IsValid() ? visual->Mesh : CUBE;
			if (scene::MeshSourceOf(store, name)) return;
			assets::BuiltinMesh which;
			if (!assets::BuiltinFromName(name.Text(), which)) return;
			const assets::MeshData data = assets::MakeBuiltin(which);
			auto source = std::make_shared<scene::MeshSource>();
			source->VertexCount = uint32_t(data.Vertices.size());
			for (const assets::MeshVertex &v : data.Vertices) {
				source->Positions.insert(
					source->Positions.end(), {v.Position[0], v.Position[1], v.Position[2]}
				);
				source->Normals.insert(source->Normals.end(), {v.Normal[0], v.Normal[1], v.Normal[2]});
				source->UVs.insert(source->UVs.end(), {v.TexCoord[0], v.TexCoord[1]});
			}
			source->Indices = data.Indices;
			source->Submeshes.push_back({0, uint32_t(data.Indices.size())});
			(void)scene::RecordMeshSource(store, name, std::move(source));
		}

		struct WorldState {
			std::map<uint64_t, BodyState> Bodies;
			// Each part some MeshCloth names as its Body, posed once a step and
			// shared by every cloth on it.
			std::map<uint64_t, BodySurface> Surfaces;
			// Each MeshCloth on a Body as a surface for the layers above it,
			// by cloth, and this step's finished layers by Body: (layer,
			// cloth, thickness), in the order they stepped.
			std::map<uint64_t, BodySurface> Layers;
			std::map<uint64_t, std::vector<std::tuple<int32_t, uint64_t, float>>> Finished;
		};

		std::mutex &Lock() {
			static std::mutex lock;
			return lock;
		}

		// Never destroyed, since a world in a static outlives statics made after
		// it and forgets itself here as it goes.
		std::map<uint64_t, WorldState> &Worlds() {
			static auto &worlds = *new std::map<uint64_t, WorldState>;
			return worlds;
		}

		WorldState *WorldOf(const ecs::Store &store, bool create) {
			std::lock_guard guard(Lock());
			auto &worlds = Worlds();
			const auto found = worlds.find(store.Identity());
			if (found != worlds.end()) return &found->second;
			return create ? &worlds[store.Identity()] : nullptr;
		}

		void ForgetSoftBodyWorld(uint64_t identity) {
			std::lock_guard guard(Lock());
			Worlds().erase(identity);
		}

		void MoveSoftBodyWorld(uint64_t from, uint64_t to) {
			std::lock_guard guard(Lock());
			detail::Rekey(Worlds(), from, to);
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
		void LayerEffect(
			const std::vector<std::pair<scene::SoftBodyLayer, CFrame>> &layers,
			const Vector3 &p,
			float &softness,
			float &crease
		) {
			softness = crease = 0.0f;
			for (const auto &[layer, frame] : layers) {
				if (layer.Radius <= 0.0f) continue;
				const float reach = 1.0f - Length(p - frame.PointToWorldSpace(layer.Center)) / layer.Radius;
				if (reach <= 0.0f) continue;
				softness = std::max(softness, layer.Softness * reach);
				crease = std::max(crease, layer.Crease * reach);
			}
		}

		// `proxyEdge` above 0 simulates a cloth's reduced mesh (see Proxy.hpp).
		void Build(
			BodyState &state,
			const scene::SoftBody &row,
			const std::vector<std::pair<scene::SoftBodyLayer, CFrame>> &layers,
			float proxyEdge
		) {
			ParticleSystem &system = state.System;
			system = ParticleSystem();
			const size_t vertices = state.Rest.size();
			float extent = 0.0f;
			for (const Vector3 &p : state.Rest)
				extent = std::max(extent, std::abs(p.X) + std::abs(p.Y) + std::abs(p.Z));
			const float cell = std::max(extent, 1.0f) * 1e-5f;

			// Weld seam duplicates so the body stays closed.
			std::map<std::array<int64_t, 3>, uint32_t> welded;
			std::vector<uint32_t> weld(vertices, 0), first;
			std::vector<Vector3> at;
			for (size_t v = 0; v < vertices; ++v) {
				const Vector3 &p = state.Rest[v];
				const std::array<int64_t, 3> key{
					int64_t(std::llround(p.X / cell)),
					int64_t(std::llround(p.Y / cell)),
					int64_t(std::llround(p.Z / cell))
				};
				const auto [found, added] = welded.emplace(key, uint32_t(at.size()));
				if (added) {
					at.push_back(p);
					first.push_back(uint32_t(v));
				}
				weld[v] = found->second;
			}
			// A cloth with a proxy edge simulates a coarser mesh: short edges
			// collapsed, never removing a pinned vertex.
			std::vector<uint32_t> into(at.size());
			for (uint32_t w = 0; w < into.size(); ++w)
				into[w] = w;
			if (state.Cloth && proxyEdge > 0.0f) {
				std::vector<uint32_t> triangles;
				const auto &indices = state.Topology.Indices;
				for (size_t t = 0; t + 2 < indices.size(); t += 3) {
					const uint32_t a = weld[indices[t]], b = weld[indices[t + 1]], c = weld[indices[t + 2]];
					if (a != b && b != c && a != c) triangles.insert(triangles.end(), {a, b, c});
				}
				std::vector<uint8_t> keep(at.size(), 0);
				for (uint32_t w = 0; w < at.size(); ++w)
					for (const auto &pin : state.Pins)
						if (Length(at[w] - Vector3(pin[0], pin[1], pin[2])) <= pin[3]) keep[w] = 1;
				into = detail::ReduceMesh(at, triangles, keep, proxyEdge);
			}
			std::vector<uint32_t> particleOf(at.size(), UINT32_MAX);
			state.Source.clear();
			for (uint32_t w = 0; w < at.size(); ++w) {
				if (into[w] != w) continue;
				particleOf[w] = system.AddParticle(at[w], 1.0f);
				state.Source.push_back(first[w]);
			}
			state.Weld.assign(vertices, 0);
			for (size_t v = 0; v < vertices; ++v)
				state.Weld[v] = particleOf[into[weld[v]]];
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
			if (state.Cloth) {
				// Cloth hangs free except inside its pins; the centre point,
				// which no link holds, rides the part.
				for (uint32_t p = 0; p < system.Count(); ++p) {
					float held = 0.0f;
					for (const auto &pin : state.Pins) {
						const Vector3 centre(pin[0], pin[1], pin[2]);
						if (Length(system.Positions[p] - centre) <= pin[3]) held = std::max(held, pin[4]);
					}
					state.Retention[p] = held;
				}
				state.Retention[state.Centre] = 1.0f;
			}
			state.BuiltRetention = state.Retention;
			state.Pinned.clear();

			// Edges, and the two corners opposite each shared edge.
			const float stretch = StretchCompliance(1.0f - std::clamp(row.Stiffness, 0.0f, 1.0f));
			std::map<std::pair<uint32_t, uint32_t>, std::vector<uint32_t>> edges;
			const auto &indices = state.Topology.Indices;
			state.TriangleLinks.assign(indices.size() / 3 * 3, UINT32_MAX);
			state.DrawnTorn = 0;
			for (size_t t = 0; t + 2 < indices.size(); t += 3) {
				const uint32_t c[3] = {
					state.Weld[indices[t]], state.Weld[indices[t + 1]], state.Weld[indices[t + 2]]
				};
				if (c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
				for (int k = 0; k < 3; ++k) {
					const uint32_t a = c[k], b = c[(k + 1) % 3], opposite = c[(k + 2) % 3];
					edges[{std::min(a, b), std::max(a, b)}].push_back(opposite);
				}
				// The tetrahedron this triangle closes with the centre.
				const float rest = (system.Positions[c[1]] - system.Positions[c[0]])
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
				float compliance = stretch + soft * soft * 1e-2f;
				// Cloth stretches by the same share at any resolution and mass,
				// as a lattice does.
				if (state.Cloth)
					compliance = SheetCompliance(
						compliance,
						Length(system.Positions[pair.second] - system.Positions[pair.first]),
						state.Source.size(),
						row.Mass
					);
				system.Connect(pair.first, pair.second, compliance, LinkKind::Stretch);
				if (opposites.size() == 2) {
					const float fold = std::max(crease[opposites[0]], crease[opposites[1]]);
					const float rigidity = state.Rigidity >= 0.0f ? state.Rigidity : row.Stiffness;
					system.Connect(
						opposites[0],
						opposites[1],
						BendCompliance(std::clamp(rigidity, 0.0f, 1.0f) * (1.0f - fold)),
						LinkKind::Bend
					);
				}
			}
			// A body's links go in colours rather than by corner, so a pass is
			// not one long chain (see `ColourOrder`): the ball in ClothBench
			// pulls them in half the time, as stretched as before. Cloth keeps
			// the corner order, whose pass carries a pin's hold down a hanging
			// sheet: in colours the skirt there ends a quarter more stretched.
			if (!state.Cloth) {
				const std::vector<uint32_t> order = detail::ColourOrder(system.Links, system.Count());
				std::vector<uint32_t> placeOf(order.size());
				std::vector<Link> coloured;
				coloured.reserve(order.size());
				for (uint32_t place = 0; place < uint32_t(order.size()); ++place) {
					placeOf[order[place]] = place;
					coloured.push_back(system.Links[order[place]]);
				}
				system.Links = std::move(coloured);
				for (auto &[pair, link] : edgeLinks)
					link = placeOf[link];
			}
			for (size_t t = 0; t + 2 < indices.size(); t += 3) {
				const uint32_t c[3] = {
					state.Weld[indices[t]], state.Weld[indices[t + 1]], state.Weld[indices[t + 2]]
				};
				if (c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
				for (int k = 0; k < 3; ++k)
					state.TriangleLinks[t + k] =
						edgeLinks[{std::min(c[k], c[(k + 1) % 3]), std::max(c[k], c[(k + 1) % 3])}];
			}
			// A cloth's faces, for shapes smaller than a cell (each once, by
			// its welded corners).
			if (state.Cloth) {
				std::set<std::array<uint32_t, 3>> seen;
				for (size_t t = 0; t + 2 < indices.size(); t += 3) {
					std::array<uint32_t, 3> c{
						state.Weld[indices[t]], state.Weld[indices[t + 1]], state.Weld[indices[t + 2]]
					};
					if (c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
					std::array<uint32_t, 3> key = c;
					std::sort(key.begin(), key.end());
					if (seen.insert(key).second) system.Faces.push_back(c);
				}
			}
			// A cloth vertex no edge holds (a bounds marker, a stray point)
			// rides the part instead of falling on its own.
			if (state.Cloth) {
				std::vector<uint8_t> linked(system.Count(), 0);
				for (const Link &link : system.Links)
					linked[link.A] = linked[link.B] = 1;
				for (uint32_t p = 0; p < uint32_t(state.Source.size()); ++p)
					if (!linked[p]) state.Retention[p] = state.BuiltRetention[p] = 1.0f;
				// Tethers along the cloth to what its pins hold fully, loose by
				// what it stretches under its own weight.
				std::vector<uint32_t> held;
				for (uint32_t p = 0; p < uint32_t(state.Source.size()); ++p)
					if (linked[p] && state.Retention[p] >= 1.0f) held.push_back(p);
				system.Tether(held, TetherSlack(1.0f - std::clamp(row.Stiffness, 0.0f, 1.0f)), true);
			}
		}

		// How many of a body's links are torn.
		size_t TornLinks(const BodyState &state) {
			return size_t(std::ranges::count_if(state.System.Links, [](const Link &link) {
				return link.Torn;
			}));
		}

		// Triangles whose edges all hold.
		void Untorn(const BodyState &state, std::vector<uint32_t> &indices) {
			const auto &links = state.System.Links;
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
		}

		// How far from a body a part's frame is remembered: as far as a
		// collider may move in a step and still be swept (Settings::SweepLimit).
		constexpr float SWEEP_REACH = 20.0f;

		// Whether a part at `c` is remembered by a body whose particles span
		// `low` to `high`, with `r` its reach as a collider. A NaN is remembered.
		bool Remembered(const Vector3 &c, float r, const Vector3 &low, const Vector3 &high) {
			const float memory = r + SWEEP_REACH;
			return !(
				c.X + memory < low.X || c.X - memory > high.X || c.Y + memory < low.Y ||
				c.Y - memory > high.Y || c.Z + memory < low.Z || c.Z - memory > high.Z
			);
		}

		// The parts near the body as colliders (`CollectPartColliders`), but
		// `skip` (the part a body is the soft copy of); with `push`, a dynamic
		// part's collider carries its mass so the body can push it back.
		// `parts` gets each collider's part, and `box` the span of the
		// particles the parts were measured against.
		std::vector<Collider> Colliders(
			ecs::Store &store,
			const ParticleSystem &system,
			float margin,
			std::map<uint64_t, CFrame> &last,
			ecs::Entity skip,
			bool push,
			float friction,
			std::vector<ecs::Entity> &parts,
			std::pair<Vector3, Vector3> &box,
			float dt
		) {
			std::vector<Collider> out;
			if (!system.Positions.empty()) {
				Vector3 low = system.Positions[0], high = low;
				for (const Vector3 &p : system.Positions) {
					low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
					high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
				}
				box = {low, high};
			}
			detail::CollectPartColliders(
				store,
				system.Positions,
				{.Margin = margin,
				 .Skip = skip,
				 .Push = push,
				 .Turns = false,
				 .Friction = friction,
				 .Ties = 0.0f},
				last,
				out,
				parts,
				dt
			);
			return out;
		}

		// Puts the captured shape back into the Mesh and lifts the fit box
		// this body added.
		// Whether something other than this body has written its Mesh since
		// this body last did.
		bool EditedElsewhere(const ecs::Store &store, const BodyState &state) {
			const scene::EditableMesh *mesh = store.Alive(state.Captured.Editable)
												  ? store.Get<scene::EditableMesh>(state.Captured.Editable)
												  : nullptr;
			return state.Written && mesh != nullptr && mesh->Revision != state.WrittenRevision;
		}

		void Restore(ecs::Store &store, BodyState &state) {
			const ecs::Entity editable = state.Captured.Editable;
			// A mesh someone else has rewritten keeps what they wrote.
			if (state.Written && !EditedElsewhere(store, state) && store.Alive(editable) &&
				store.Get<scene::EditableMesh>(editable) &&
				store.Get<scene::EditableMesh>(editable)->Positions.size() == state.Captured.Local.size()) {
				// The author's shape again, so the content key from before
				// the first picture stands.
				const uint64_t held =
					scene::EditableMeshContentKey(*store.Get<scene::EditableMesh>(editable));
				(void)scene::SetEditableVertexStream(
					store,
					editable,
					scene::EditableVertexStream::Position,
					std::as_bytes(std::span(state.Captured.Local))
				);
				scene::NotePresentedEdit(store, editable, held);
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
				Vector3(r0.X, r1.X, r2.X) * inv,
				Vector3(r0.Y, r1.Y, r2.Y) * inv,
				Vector3(r0.Z, r1.Z, r2.Z) * inv
			};
		}

		// Each Mesh vertex where the body has it now: on its particle, or riding
		// the proxy.
		std::vector<Vector3> DrawnPositions(const BodyState &state) {
			std::vector<Vector3> out;
			if (state.Tissue) {
				detail::EmbedTissue(state.System, *state.Tissue, state.Rest, out);
				return out;
			}
			if (!state.Binding.empty()) {
				const std::span<const Vector3> proxy(state.System.Positions.data(), state.Source.size());
				detail::EvaluateBinding(state.Binding, proxy, state.ProxyTriangles, out);
				return out;
			}
			out.resize(state.Weld.size());
			for (size_t v = 0; v < out.size(); ++v)
				out[v] = state.System.Positions[state.Weld[v]];
			return out;
		}

		// The surface particles (not the centre) and how each is drawn with
		// ShowParticles: pinned where held fully, touching where it met
		// something this step.
		void ParticleLooks(
			const BodyState &state, std::vector<Vector3> &positions, std::vector<detail::ParticleLook> &looks
		) {
			const ParticleSystem &system = state.System;
			// A lattice's particles are all its nodes.
			const size_t n = state.Tissue ? system.Count() : state.Source.size();
			positions.assign(system.Positions.begin(), system.Positions.begin() + long(n));
			looks.assign(n, detail::ParticleLook::Free);
			for (size_t p = 0; p < n; ++p) {
				if (system.InverseMasses[p] == 0.0f ||
					(p < state.Retention.size() && state.Retention[p] >= 1.0f))
					looks[p] = detail::ParticleLook::Pinned;
				else if (p < system.Touching.size() && system.Touching[p])
					looks[p] = detail::ParticleLook::Touching;
			}
		}

		// What a body draws, worked out from its own state alone, so the
		// worker that solved it can make it and the stepping thread only
		// writes it.
		struct Picture {
			// Each drawn vertex: in the world for a copy; in the Mesh's own
			// space for a body deformed in place, empty when its sizes disagree.
			std::vector<Vector3> Vertices;
			// With ShowParticles, each particle and how it is drawn.
			std::vector<Vector3> Centres;
			std::vector<detail::ParticleLook> Looks;
			// The box round `Vertices`, and for a drawn copy that was only moved its
			// mesh's next positions and normals (`BeginPicture`).
			Vector3 Low, High;
			scene::EditableMeshMotion Motion;
			// The colours the mesh wears, which a pin or its release changes.
			core::SharedArray<core::Color3> Colours;
		};

		// Shares with the picture of a body's copy what drawing it reads. On the
		// thread that owns the store.
		Picture BeginPicture(const ecs::Store &store, const BodyState &state, const Job &job) {
			Picture picture;
			if (!job.Row.DeformInPlace && state.MeshBuilt &&
				scene::BeginEditableMeshMotion(store, job.Body, picture.Motion))
				picture.Colours = store.Get<scene::EditableMesh>(job.Body)->Colours;
			return picture;
		}

		// A body deformed in place: each vertex's world offset from its posed
		// rest place, taken back through its own local-to-world map (or,
		// previewing Rest, the captured shape).
		std::vector<Vector3> InPlace(const BodyState &state, scene::SoftBodyPreview preview) {
			const size_t n = state.Captured.Local.size();
			if (state.Linear.size() != n || state.Rest.size() != n) return {};
			std::vector<Vector3> local(state.Captured.Local);
			if (preview == scene::SoftBodyPreview::Rest) return local;
			const std::vector<Vector3> drawn = DrawnPositions(state);
			for (size_t v = 0; v < n; ++v) {
				const Vector3 offset = drawn[v] - state.Rest[v];
				const std::optional<scene::VertexLinear> inverse = Inverse(state.Linear[v]);
				if (!inverse) continue;
				local[v] = local[v] + inverse->X * offset.X + inverse->Y * offset.Y + inverse->Z * offset.Z;
			}
			return local;
		}

		void Paint(const BodyState &state, const Job &job, Picture &picture) {
			if (job.ShowParticles) ParticleLooks(state, picture.Centres, picture.Looks);
			if (job.Row.DeformInPlace) {
				picture.Vertices = InPlace(state, job.Row.PreviewMode);
				return;
			}
			picture.Vertices = DrawnPositions(state);
			picture.Vertices.resize(state.Topology.Positions.size());
			picture.Low = picture.High = picture.Vertices.empty() ? Vector3() : picture.Vertices[0];
			for (const Vector3 &p : picture.Vertices) {
				Vector3 &low = picture.Low, &high = picture.High;
				low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
				high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
			}
			const size_t drawn = picture.Motion.OldPositions.size();
			if (drawn == 0) return;
			std::vector<Vector3> next = picture.Vertices;
			if (!job.ShowParticles ||
				detail::SpherePositions(
					next, drawn, picture.Colours.Read(), picture.Centres, picture.Looks, job.Row.Thickness
				))
				(void)scene::WorkEditableMeshMotion(
					picture.Motion, std::move(next), uint32_t(picture.Vertices.size())
				);
		}

		// Writes the deformed shape into the Mesh.
		void PublishInPlace(
			ecs::Store &store,
			ecs::Entity body,
			BodyState &state,
			const Picture &picture,
			bool particles,
			float thickness
		) {
			const ecs::Entity editable = state.Captured.Editable;
			const scene::EditableMesh *mesh =
				store.Alive(editable) ? store.Get<scene::EditableMesh>(editable) : nullptr;
			const size_t n = state.Captured.Local.size();
			if (mesh == nullptr || mesh->Positions.size() != n || picture.Vertices.size() != n) return;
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
			// A picture in the author's mesh, which replication does not take
			// for an edit (`EditableMeshContentKey`).
			// Read again: adding the fit above may have moved the row.
			const uint64_t held = scene::EditableMeshContentKey(*store.Get<scene::EditableMesh>(editable));
			(void)scene::SetEditableVertexStream(
				store,
				editable,
				scene::EditableVertexStream::Position,
				std::as_bytes(std::span(picture.Vertices))
			);
			scene::NotePresentedEdit(store, editable, held);
			state.Written = true;
			state.WrittenRevision = store.Get<scene::EditableMesh>(editable)->Revision;
			// The Mesh is what is seen; the body draws nothing of its own but
			// its particles when asked.
			(void)scene::SetLocalTransparency(store, state.Mesh, 0.0f);
			if (particles) {
				detail::PublishParticleSpheres(
					store, body, picture.Centres, picture.Looks, thickness, state.DrewSpheres
				);
				state.DrewSpheres = true;
			}
			(void)scene::SetLocalTransparency(store, body, particles ? 0.0f : 1.0f);
		}

		void Publish(
			ecs::Store &store,
			ecs::Entity body,
			BodyState &state,
			Picture &picture,
			scene::SoftBodyPreview preview,
			ecs::Entity look,
			bool particles,
			float thickness
		) {
			// A MeshSoftBody's copy wears its parent's look.
			if (look != ecs::NULL_ENTITY && store.Alive(look)) {
				if (const scene::Visual *from = store.Get<scene::Visual>(look))
					if (scene::Visual *to = store.GetMutable<scene::Visual>(body)) {
						const core::Name mesh = to->Mesh, fitted = to->Fitted;
						*to = *from;
						to->Mesh = mesh;
						to->Fitted = fitted;
					}
				// Only a difference is written: a write makes the next frame
				// resolve every material again.
				const scene::SurfaceAppearance *from = store.Get<scene::SurfaceAppearance>(look);
				const scene::SurfaceAppearance *held = store.Get<scene::SurfaceAppearance>(body);
				if (from != nullptr && held != nullptr) {
					scene::SurfaceAppearance copied = *from;
					// A copy, which no Material of this body's own dressed.
					copied.Dressed = false;
					if (*held != copied) *store.GetMutable<scene::SurfaceAppearance>(body) = copied;
				}
			}
			state.DrewSpheres = false;
			const auto &topology = state.Topology;
			const std::vector<Vector3> &positions = picture.Vertices;
			// The triangles are listed only when the mesh is built again: a
			// step that moves its vertices keeps the ones it has.
			const size_t torn = TornLinks(state);
			const std::vector<Vector3> &centres = picture.Centres;
			const std::vector<detail::ParticleLook> &looks = picture.Looks;
			const bool same = state.MeshBuilt && torn == state.DrawnTorn && state.DrewParticles == particles;
			// Worked out where the body was solved, normals and all, unless
			// something wrote the mesh meanwhile.
			const bool worked = same && scene::CommitEditableMeshMotion(store, body, picture.Motion);
			const bool moved =
				worked ||
				(same &&
				 (particles ? detail::MoveParticleSpheres(store, body, positions, centres, looks, thickness)
							: scene::SetEditableVertexStream(
								  store,
								  body,
								  scene::EditableVertexStream::Position,
								  std::as_bytes(std::span(positions))
							  )));
			if (!moved) {
				state.DrawnTorn = torn;
				state.DrewParticles = particles;
				scene::EditableMeshGeometry geometry;
				geometry.Positions = positions;
				geometry.Normals.assign(positions.size(), Vector3(0, 1, 0));
				geometry.UVs = topology.UVs;
				// Opaque white: Alphas holds transparency, so the part's texture shows.
				geometry.Colours.assign(positions.size(), core::Color3(1, 1, 1));
				geometry.Alphas.assign(positions.size(), 0.0f);
				Untorn(state, geometry.Indices);
				if (particles) detail::AppendParticleSpheres(geometry, centres, looks, thickness);
				state.MeshBuilt = scene::ReplaceEditableMesh(store, body, std::move(geometry)) !=
								  scene::EditableMeshCommit::Invalid;
			}
			// The spheres keep the normals they were made with.
			if (!worked)
				(void)scene::RecalculateEditableMeshNormals(store, body, 0, uint32_t(positions.size()));

			const Vector3 low = picture.Low, high = picture.High;
			const Vector3 half = (high - low) * 0.5f;
			if (auto *transform = store.GetMutable<scene::Transform>(body)) {
				if (auto *previous = store.GetMutable<scene::PreviousTransform>(body))
					previous->Frame = transform->Frame;
				transform->Frame = CFrame((low + high) * 0.5f);
			}
			if (auto *bounds = store.GetMutable<scene::Bounds>(body))
				bounds->HalfExtent =
					Vector3(std::max(half.X, 1e-3f), std::max(half.Y, 1e-3f), std::max(half.Z, 1e-3f));
			if (auto *visual = store.GetMutable<scene::Visual>(body)) {
				const core::Name name = scene::EditableMeshContentName(store, body);
				if (visual->Mesh != name) visual->Mesh = name;
			}

			// Which of the two shapes this viewer sees.
			const float soft = preview == scene::SoftBodyPreview::Rest ? 1.0f : 0.0f;
			const float rest = preview == scene::SoftBodyPreview::Deformed
								   ? 1.0f
								   : (preview == scene::SoftBodyPreview::Both ? 0.75f : 0.0f);
			(void)scene::SetLocalTransparency(store, body, soft);
			(void)scene::SetLocalTransparency(store, state.Mesh, rest);
		}

		// Keeps each free particle at least `thickness` outside `surface` as it
		// stands `to` of the way through the step: a particle inside however
		// deep is lifted out along the nearest feature's pseudo-normal, except
		// one built inside (`sewn`), which is left until it first comes out.
		// Friction is Coulomb on the slide relative to the surface's own
		// motion, so cloth rides a moving limb and stays put on a still one.
		// Held particles go where their pins put them. As a `backstop` (behind
		// VBD's own contact with the surface) only a particle inside it is
		// moved.
		void SurfaceContact(
			const BodySurface &surface,
			ParticleSystem &system,
			std::span<const float> retention,
			std::span<const std::array<float, 4>> weighting,
			std::vector<uint32_t> &hints,
			std::vector<uint8_t> &sewn,
			float thickness,
			float friction,
			float from,
			float to,
			bool backstop,
			float reach = INFINITY,
			const std::function<void(const BodySurface::Hit &, float)> &pushed = {},
			ClearOfSurface *clear = nullptr
		) {
			const size_t n = system.Count();
			if (clear != nullptr && !surface.Closed()) clear = nullptr;
			if (clear != nullptr && (clear->Pose != surface.Pose() || clear->Particles.size() != n)) {
				clear->Pose = surface.Pose();
				clear->Particles.assign(n, {});
			}
			const double travelled = surface.Travelled(to);
			hints.resize(n, UINT32_MAX);
			sewn.resize(n, 0);
			const float mu = std::max(0.0f, friction);
			for (size_t p = 0; p < n; ++p) {
				if (system.InverseMasses[p] == 0.0f || (p < retention.size() && retention[p] >= 1.0f))
					continue;
				Vector3 &x = system.Positions[p];
				if (clear != nullptr) {
					// Last found far enough outside that neither its own motion
					// since nor the surface's could have brought it within reach.
					const auto &[at, until] = clear->Particles[p];
					const double left = until - travelled - double(Length(x - at));
					// With room for what the floats round.
					const double rounding = 1e-4 + 1e-5 * double(Length(x));
					if (left > double(thickness) + rounding) continue;
				}
				if (!surface.Near(x, thickness)) {
					sewn[p] = 0;
					continue;
				}
				// An open surface (a cloth under this one) has no inside away from
				// it, so only what is within reach of it counts there.
				const std::optional<BodySurface::Hit> hit = surface.Nearest(x, to, hints[p], -1, reach);
				if (!hit) continue;
				hints[p] = hit->Triangle;
				if (hit->Distance >= 0.0f) sewn[p] = 0;
				if (clear != nullptr)
					clear->Particles[p] = {
						x, hit->Distance >= thickness ? travelled + double(hit->Distance) : -INFINITY
					};
				if (hit->Distance >= (backstop ? 0.0f : thickness)) continue;
				if (sewn[p]) continue;
				// A cloth under this one (a finite reach) is always under it, the
				// layers' order says so: what is inside it comes out whatever side
				// it was on, except beside its open edges (past a hem), where
				// nothing is under it.
				if (std::isfinite(reach) && hit->Boundary) continue;
				float push = thickness - hit->Distance;
				Vector3 placed = x + hit->Normal * push;
				if (surface.RegionCount() > 1) {
					// In a fold where skinning passes the body into itself (a hip
					// crease): inside another region too, facing the other way.
					// Pushed out of one it would go into the other, so it lies on
					// the middle of the two surfaces instead.
					const float foldReach = std::max(-hit->Distance, 0.0f) + 4.0f * thickness;
					const std::optional<BodySurface::Hit> other =
						surface.Nearest(x, to, UINT32_MAX, int(hit->Region), foldReach);
					if (other && other->Distance < thickness && hit->Normal.Dot(other->Normal) < -0.3f) {
						// Across the fold only, onto the middle; along the fold it
						// keeps its place (moving it to the middle of the two nearest
						// points would spread it out to the fold's rim).
						const Vector3 across = (hit->Normal - other->Normal).Unit();
						const Vector3 middle = (hit->Point + other->Point) * 0.5f;
						placed = x + across * (middle - x).Dot(across);
						push = Length(placed - x);
					}
				}
				// The slide: this substep's motion less the surface's under it.
				const Vector3 surfaceMotion = hit->Motion * (to - from);
				const Vector3 motion = (placed - system.Previous[p]) - surfaceMotion;
				const Vector3 slide = motion - hit->Normal * motion.Dot(hit->Normal);
				const float length = Length(slide);
				const float rub = p < weighting.size() ? mu * std::max(weighting[p][3], 0.0f) : mu;
				if (length > 1e-12f && rub > 0.0f)
					placed = placed - slide * std::min(rub * push / length, 1.0f);
				x = placed;
				if (p < system.Touching.size()) system.Touching[p] = 1;
				if (pushed) pushed(*hit, push);
			}
		}

		BodyState *Find(const ecs::Store &store, ecs::Entity body) {
			WorldState *world = WorldOf(store, false);
			if (world == nullptr) return nullptr;
			const auto found = world->Bodies.find(body.Id);
			return found == world->Bodies.end() || found->second.System.Positions.empty() ? nullptr
																						  : &found->second;
		}

		// One body's step, readied on the stepping thread.
		struct BodyStep {
			const Job *Work = nullptr;
			BodyState *State = nullptr;
			Settings Solve;
			std::vector<Collider> Colliders;
			// The part behind each of `Colliders` that Colliders found.
			std::vector<ecs::Entity> Parts;
			// Whether parts were gathered, against which span of particles and
			// with what margin, so a part moved after can be remembered again.
			bool Gathered = false;
			std::pair<Vector3, Vector3> Box;
			float Margin = 0.0f;
			std::vector<detail::TissueRegionInput> Regions;
			// The surface of the Body it presses on, and the cloths under it
			// there, each with its entity and thickness.
			const BodySurface *Surface = nullptr;
			std::vector<std::pair<const BodySurface *, std::pair<uint64_t, float>>> Under;
			// Held to its animated places: where each particle's was last step
			// and is now, and the animated normal there for a backstop.
			bool Limited = false;
			std::vector<Vector3> LastPlaces, Places, PlaceNormals;
			// How far the body reaches from its middle at rest, which its leash
			// is measured in; 0 for a cloth or a lattice tissue, which has none.
			float Reach = 0.0f;
			size_t Torn = 0;
			// What it draws, made beside the solve when the world draws.
			Picture Drawn;
		};

		// Gives a solved body's push back to the parts it met.
		void GiveBack(ecs::Store &store, BodyStep &step) {
			BodyState &state = *step.State;
			ParticleSystem &system = state.System;
			// What the body was pushed by, it pushes back, as an impulse only.
			for (size_t c = 0; c < step.Parts.size() && c < system.ColliderImpulses.size(); ++c) {
				const Collider &collider = step.Colliders[c];
				if (collider.Mass <= 0.0f) continue;
				const bool told = system.ColliderImpulses[c].MagnitudeSquared() > 0.0f;
				if (!told && system.ColliderShoves[c].MagnitudeSquared() <= 0.0f) continue;
				if (told && !physics::ApplyImpulse(store, step.Parts[c], system.ColliderImpulses[c]))
					continue;
				// And placed where the solver left it, so the overlap it resolved
				// stays resolved, and met there next step. The place adds no
				// speed: the impulse above is all the speed the body gave it.
				const ecs::Entity part = step.Parts[c];
				if (const scene::Transform *placed = store.Get<scene::Transform>(part)) {
					CFrame moved = placed->Frame;
					moved.Position = moved.Position + system.ColliderShoves[c];
					(void)scene::BulkMoveTo(store, std::span(&part, 1), std::span(&moved, 1));
				}
				if (const auto last = state.LastFrames.find(part.Id); last != state.LastFrames.end())
					last->second.Position = last->second.Position + system.ColliderShoves[c];
			}
		}

		// What a solved body does to itself after its solve: a lattice shapes
		// its motion, and a torn edge's ends are let go. Touches nothing but the
		// body, so it runs on the worker that solved it.
		void Settle(BodyStep &step) {
			BodyState &state = *step.State;
			ParticleSystem &system = state.System;
			if (state.Tissue)
				detail::ShapeTissueMotion(system, *state.Tissue, step.Regions, step.Work->Support);
			if (step.Torn > 0) {
				// Let go of a torn edge's ends so the tear gapes instead of
				// being pulled shut.
				for (const Link &link : system.Links)
					if (link.Torn) state.Retention[link.A] = state.Retention[link.B] = 0.0f;
			}
		}

		void Draw(ecs::Store &store, BodyStep &step) {
			const Job &job = *step.Work;
			const scene::SoftBody &row = job.Row;
			if (row.DeformInPlace)
				PublishInPlace(store, job.Body, *step.State, step.Drawn, job.ShowParticles, row.Thickness);
			else
				Publish(
					store,
					job.Body,
					*step.State,
					step.Drawn,
					row.PreviewMode,
					job.Look,
					job.ShowParticles,
					row.Thickness
				);
			step.State->Drawn = true;
		}

		// A surface edge of a soft body is never longer than its rest and this
		// share of the body's reach. A share of the edge alone would let a fine
		// mesh dent less deep than a coarse one: the skin then climbs the press.
		// Without it a ball swung through a post stays hooked on it, drawn into
		// spikes across the whole circle (edges at 60 times their rest).
		constexpr float EDGE_ROOM = 0.2f;
		// How far past TearStretch that is put for a body that tears, so an edge
		// is torn by its stretch before the limit takes the stretch away.
		constexpr float TEAR_ROOM = 1.25f;
		// The furthest a particle may be from its place on the Mesh, in the
		// body's reaches: across the whole body for one that is pulled there, less
		// for the let-go end of a torn edge, so a rip gapes and its scraps come
		// along instead of being left behind.
		constexpr float LEASH = 2.0f, TORN_LEASH = 0.75f;

		// Draws each particle of a soft body that its Mesh holds back to within
		// its leash, `from` to `to` of the way through the step. One the leash
		// draws moves as its place does and keeps no other speed, so nothing is
		// thrown by it.
		void HoldLeash(BodyStep &step, float from, float to) {
			BodyState &state = *step.State;
			ParticleSystem &system = state.System;
			const std::vector<Vector3> &was =
				step.LastPlaces.size() == step.Places.size() ? step.LastPlaces : step.Places;
			for (uint32_t p = 0; p < uint32_t(step.Places.size()); ++p) {
				if (system.InverseMasses[p] == 0.0f || !(state.BuiltRetention[p] > 0.0f)) continue;
				const float most = step.Reach * (state.Retention[p] > 0.0f ? LEASH : TORN_LEASH);
				const Vector3 way = step.Places[p] - was[p], place = was[p] + way * to;
				const Vector3 away = system.Positions[p] - place;
				const float squared = away.MagnitudeSquared();
				if (squared <= most * most) continue;
				system.Positions[p] = place + away * (most / std::sqrt(squared));
				system.Previous[p] = system.Positions[p] - way * (to - from);
			}
		}

		// Solves a readied body, after every substep held against the body's
		// surface as it stands then, the cloths under it, and its limits. It
		// writes the body's own state, and with LayerCoupling the cloths under
		// it, so bodies on different surfaces can be solved side by side.
		void SolveBody(WorldState &world, BodyStep &step, float dt) {
			const Job &job = *step.Work;
			const scene::SoftBody &row = job.Row;
			BodyState &state = *step.State;
			ParticleSystem &system = state.System;
			const Settings &settings = step.Solve;
			const BodySurface *bodySurface = step.Surface;
			const bool limited = step.Limited;
			if (bodySurface == nullptr && !limited) {
				if (step.Reach > 0.0f)
					step.Torn = system.Step(dt, settings, step.Colliders, [&](float, float from, float to) {
						HoldLeash(step, from, to);
					});
				else
					step.Torn = system.Step(dt, settings, step.Colliders);
				return;
			}
			const scene::ClothLimits &limits = job.Limits;
			const std::vector<Vector3> &lastPlaces = step.LastPlaces, &places = step.Places,
									   &placeNormals = step.PlaceNormals;
			const auto &under = step.Under;
			// Keeps each free particle within MaxDistance of its animated place
			// and outside its backstop sphere, `to` of the way through the step.
			auto limit = [&](float to) {
				for (uint32_t p = 0; p < state.Source.size(); ++p) {
					if (system.InverseMasses[p] == 0.0f || state.Retention[p] >= 1.0f) continue;
					const std::array<float, 4> w =
						p < state.Weighting.size() ? state.Weighting[p] : std::array<float, 4>{1, 1, 1, 1};
					const Vector3 place = lastPlaces[p] + (places[p] - lastPlaces[p]) * to;
					Vector3 &x = system.Positions[p];
					const float most = limits.MaxDistance * std::max(w[1], 0.0f);
					if (limits.MaxDistance > 0.0f) {
						const Vector3 away = x - place;
						const float distance = Length(away);
						if (distance > most) {
							const Vector3 back = away * (most / std::max(distance, 1e-9f)) - away;
							x = x + back;
							system.Previous[p] = system.Previous[p] + back;
						}
					}
					const float radius = limits.BackstopRadius * std::max(w[2], 0.0f);
					if (radius > 0.0f && p < placeNormals.size()) {
						const Vector3 centre = place - placeNormals[p] * (radius + limits.BackstopDistance *
																					   std::max(w[2], 0.0f));
						const Vector3 out = x - centre;
						const float distance = Length(out);
						if (distance < radius && distance > 1e-9f) x = centre + out * (radius / distance);
					}
				}
			};

			// VBD holds the cloth off the body and the layers under it as
			// contact planes inside its iterations, each from the nearest point
			// of that surface to where the particle is when contact is searched;
			// the push after each substep is then only a backstop for what still
			// ends inside (an animated body can move through a particle).
			const bool backstop = settings.Solver == SolverKind::VBD;
			ParticleSystem::PlaneSource planes;
			if (backstop && (bodySurface != nullptr || !under.empty()))
				planes = [&](float from, float to, std::vector<ContactPlane> &out) {
					state.Hints.resize(system.Count(), UINT32_MAX);
					state.SewnUnder.resize(system.Count(), 0);
					for (uint32_t p = 0; p < state.Source.size(); ++p) {
						if (system.InverseMasses[p] == 0.0f || state.Retention[p] >= 1.0f) continue;
						const Vector3 &x = system.Positions[p];
						// What the particle could reach this substep.
						const float travel = 2.0f * Length(x - system.Previous[p]);
						const float rub = p < state.Weighting.size()
											  ? row.Friction * std::max(state.Weighting[p][3], 0.0f)
											  : row.Friction;
						auto add = [&](const BodySurface::Hit &hit, uint32_t surface, float offset) {
							out.push_back(
								{p, surface, hit.Point, hit.Normal, hit.Motion * (to - from), offset, rub}
							);
						};
						if (bodySurface != nullptr && !state.SewnUnder[p]) {
							const float reach = 2.0f * row.Thickness + travel;
							if (bodySurface->Near(x, reach))
								if (const auto hit = bodySurface->Nearest(x, to, state.Hints[p]);
									hit && hit->Distance < reach) {
									state.Hints[p] = hit->Triangle;
									add(*hit, 0, row.Thickness);
								}
						}
						for (size_t k = 0; k < under.size(); ++k) {
							const auto &[layer, info] = under[k];
							const float apart = row.Thickness + info.second;
							auto &[hints, sewn] = state.Under[info.first];
							hints.resize(system.Count(), UINT32_MAX);
							const float reach = 2.0f * apart + travel;
							if (!layer->Near(x, reach)) continue;
							const auto hit = layer->Nearest(x, to, hints[p], -1, reach);
							if (!hit) continue;
							hints[p] = hit->Triangle;
							// An open surface keeps sides: one already well under it is
							// left there rather than drawn back through.
							if (hit->Distance < -apart) continue;
							add(*hit, uint32_t(k + 1), apart);
						}
					}
				};
			step.Torn = system.Step(
				dt,
				settings,
				step.Colliders,
				[&](float, float from, float to) {
					for (const auto &[layer, info] : under) {
						// Kept off by both thicknesses, within a few of them.
						const float apart = row.Thickness + info.second;
						auto &[hints, sewn] = state.Under[info.first];
						// Two-way: the cloth under is pushed back by LayerCoupling of the
						// push, by this cloth's share of the two particles' mass.
						std::function<void(const BodySurface::Hit &, float)> pushBack;
						const auto lower = world.Bodies.find(info.first);
						if (job.Limits.LayerCoupling > 0.0f && lower != world.Bodies.end()) {
							BodyState &other = lower->second;
							const float mine = row.Mass / float(std::max<size_t>(state.Source.size(), 1));
							const float share =
								job.Limits.LayerCoupling * mine / std::max(mine + other.ParticleMass, 1e-9f);
							pushBack = [&other, share](const BodySurface::Hit &hit, float push) {
								ParticleSystem &under = other.System;
								for (int k = 0; k < 3; ++k) {
									const uint32_t q = hit.Corners[k];
									if (q >= under.Count() || under.InverseMasses[q] == 0.0f) continue;
									const float w =
										k == 0 ? hit.Weights.X : (k == 1 ? hit.Weights.Y : hit.Weights.Z);
									under.Positions[q] = under.Positions[q] - hit.Normal * (push * share * w);
								}
							};
						}
						SurfaceContact(
							*layer,
							system,
							state.Retention,
							state.Weighting,
							hints,
							sewn,
							apart,
							row.Friction,
							from,
							to,
							backstop,
							apart * 4.0f,
							pushBack
						);
					}
					if (bodySurface != nullptr)
						SurfaceContact(
							*bodySurface,
							system,
							state.Retention,
							state.Weighting,
							state.Hints,
							state.SewnUnder,
							row.Thickness,
							row.Friction,
							from,
							to,
							backstop,
							INFINITY,
							{},
							&state.Clear
						);
					if (limited) limit(to);
				},
				planes
			);
		}

		// The cloths under this one on the same Body, finished this step.
		void FindUnder(WorldState &world, BodyStep &step) {
			const Job &job = *step.Work;
			BodyState &state = *step.State;
			auto &under = step.Under;
			if (step.Surface != nullptr)
				for (const auto &[layer, cloth, thickness] : world.Finished.at(job.Contact.Id))
					if (layer < job.Limits.Layer)
						if (const auto found = world.Layers.find(cloth); found != world.Layers.end())
							under.push_back({&found->second, {cloth, thickness}});
			std::erase_if(state.Under, [&](const auto &held) {
				return std::none_of(under.begin(), under.end(), [&](const auto &u) {
					return u.second.first == held.first;
				});
			});
		}

		// Makes a finished cloth on a Body a surface for the layers over it.
		void PublishLayer(WorldState &world, const BodyStep &step) {
			const Job &job = *step.Work;
			if (!job.Cloth || step.Surface == nullptr) return;
			const scene::SoftBody &row = job.Row;
			BodyState &state = *step.State;
			const ParticleSystem &system = state.System;
			// Built from the particles themselves, so the surface's corners are
			// particle numbers and a layer over it can push them back.
			std::vector<Vector3> drawn(
				system.Positions.begin(), system.Positions.begin() + long(state.Source.size())
			);
			std::vector<uint32_t> welded;
			welded.reserve(state.Topology.Indices.size());
			for (const uint32_t v : state.Topology.Indices)
				welded.push_back(v < state.Weld.size() ? state.Weld[v] : 0);
			// Outside, for the layers over it, is away from the body,
			// whichever way the mesh happens to be wound.
			if (!state.FacesBody) {
				float facing = 0.0f;
				for (size_t t = 0; t + 2 < welded.size(); t += 3) {
					const Vector3 a = drawn[welded[t]], b = drawn[welded[t + 1]], c = drawn[welded[t + 2]];
					const auto hit = step.Surface->Nearest((a + b + c) / 3.0f, 1.0f);
					if (hit) facing += (b - a).Cross(c - a).Dot(hit->Normal);
				}
				state.FacesBody = facing < 0.0f;
			}
			std::vector<uint32_t> indices = std::move(welded);
			if (*state.FacesBody)
				for (size_t t = 0; t + 2 < indices.size(); t += 3)
					std::swap(indices[t + 1], indices[t + 2]);
			world.Layers.at(job.Body.Id).Update(drawn, indices, {});
			world.Finished.at(job.Contact.Id).push_back({job.Limits.Layer, job.Body.Id, row.Thickness});
			state.ParticleMass = row.Mass / float(std::max<size_t>(state.Source.size(), 1));
		}

		// Whether readying these bodies could read what the cloth step left to
		// finish writes: a part it may push (moved, and given speed) within any
		// body's reach of colliders, or one a body hangs from, presses on or
		// takes a bone or deform collider from; or a drawn lattice or tracked
		// point a deform collider rides. A body not yet stepped has no place to
		// measure, so it counts as reached.
		bool ClothMayReach(
			ecs::Store &store, WorldState &world, std::span<const Job> jobs, const detail::ClothHandoff &cloth
		) {
			bool reads = false;
			store.Query<const scene::DeformCollider>().Each([&](ecs::Entity e,
																const scene::DeformCollider &) {
				for (ecs::Entity up = store.ParentOf(e); !reads && up != ecs::NULL_ENTITY;
					 up = store.ParentOf(up))
					reads = store.Get<scene::ClothLattice>(up) != nullptr ||
							store.Get<scene::TrackedVertex>(up) != nullptr ||
							store.Get<scene::TrackedTriangle>(up) != nullptr ||
							std::ranges::any_of(cloth.Pushed, [&](const detail::PushedSphere &part) {
								return part.Part == up;
							});
			});
			if (reads) return true;
			if (cloth.Pushed.empty()) return false;
			for (const Job &job : jobs) {
				for (const scene::SoftTissueRegion &region : job.Regions)
					if (region.Bone != ecs::NULL_ENTITY) return true;
				for (const ecs::Entity named : {job.Row.Mesh, job.Contact})
					if (named != ecs::NULL_ENTITY &&
						(store.Get<scene::ClothLattice>(named) != nullptr ||
						 std::ranges::any_of(cloth.Pushed, [&](const detail::PushedSphere &part) {
							 return part.Part == named;
						 })))
						return true;
				const auto found = world.Bodies.find(job.Body.Id);
				if (found == world.Bodies.end() || found->second.System.Positions.empty()) return true;
				// Where its particles are, and where a rebuild would put them.
				Vector3 low = found->second.System.Positions[0], high = low;
				auto take = [&](const Vector3 &p, float r) {
					low =
						Vector3(std::min(low.X, p.X - r), std::min(low.Y, p.Y - r), std::min(low.Z, p.Z - r));
					high = Vector3(
						std::max(high.X, p.X + r), std::max(high.Y, p.Y + r), std::max(high.Z, p.Z + r)
					);
				};
				for (const Vector3 &p : found->second.System.Positions)
					take(p, 0.0f);
				const scene::Transform *mesh = store.Get<scene::Transform>(job.Row.Mesh);
				const scene::Bounds *bounds = store.Get<scene::Bounds>(job.Row.Mesh);
				if (mesh == nullptr || bounds == nullptr) return true;
				take(mesh->Frame.Position, Length(bounds->HalfExtent));
				// As far as `Colliders` gathers a part swept from where it was
				// remembered, and a push may carry it. One remembered but not
				// gathered is remembered again where the push left it
				// (`Remember`).
				const float margin = 1.0f + job.Row.Thickness + cloth.Shove;
				for (const detail::PushedSphere &part : cloth.Pushed) {
					const float r = part.Radius + margin;
					const Vector3 &a = part.Position;
					const auto last = found->second.LastFrames.find(part.Part.Id);
					const Vector3 &b = last != found->second.LastFrames.end() ? last->second.Position : a;
					// Written so that a NaN counts as near.
					auto apart = [&](float low, float high, float from, float to) {
						return std::max(from, to) + r < low || std::min(from, to) - r > high;
					};
					if (!(apart(low.X, high.X, a.X, b.X) || apart(low.Y, high.Y, a.Y, b.Y) ||
						  apart(low.Z, high.Z, a.Z, b.Z)))
						return true;
				}
			}
			return false;
		}

		// Once the cloth has finished, a body readied before it remembers each
		// part the cloth pushed as `Colliders` would have seen it there.
		// Returns how many pushed parts it would have gathered, which
		// `ClothMayReach` lets through only for a push beyond its reach.
		size_t Remember(ecs::Store &store, BodyStep &step, std::span<const detail::PushedSphere> pushed) {
			if (!step.Gathered) return 0;
			std::map<uint64_t, CFrame> &last = step.State->LastFrames;
			size_t late = 0;
			for (const detail::PushedSphere &part : pushed) {
				const scene::Transform *transform = store.Get<scene::Transform>(part.Part);
				const scene::Collider *collider = store.Get<scene::Collider>(part.Part);
				const scene::Bounds *bounds = store.Get<scene::Bounds>(part.Part);
				if (transform == nullptr || collider == nullptr || bounds == nullptr || collider->Trigger ||
					part.Part == step.Work->Row.Mesh)
					continue;
				const float r = Length(bounds->HalfExtent) + step.Margin;
				const auto &[low, high] = step.Box;
				const Vector3 &c = transform->Frame.Position;
				if (Remembered(c, r, low, high))
					last[part.Part.Id] = transform->Frame;
				else
					last.erase(part.Part.Id);
				late +=
					!(c.X + r < low.X || c.X - r > high.X || c.Y + r < low.Y || c.Y - r > high.Y ||
					  c.Z + r < low.Z || c.Z - r > high.Z);
			}
			return late;
		}

		// Whether a body could read what another body's step writes besides
		// the parts it pushes: two bodies on one Mesh, two whose Meshes show
		// one EditableMesh that a body deforms in place, or a deform collider
		// riding a drawn body, lattice or tracked point. Bodies are then
		// readied only after the bodies before them have finished.
		bool ReadsOtherBodies(ecs::Store &store, std::span<const Job> jobs) {
			std::vector<uint64_t> meshes;
			for (const Job &job : jobs)
				meshes.push_back(job.Row.Mesh.Id);
			std::sort(meshes.begin(), meshes.end());
			if (std::adjacent_find(meshes.begin(), meshes.end()) != meshes.end()) return true;
			std::map<core::Name, std::pair<size_t, bool>> shown;
			for (const Job &job : jobs) {
				const scene::Visual *visual = store.Get<scene::Visual>(job.Row.Mesh);
				const core::Name name = store.Get<scene::EditableMesh>(job.Row.Mesh) != nullptr
											? scene::EditableMeshContentName(store, job.Row.Mesh)
											: (visual != nullptr ? visual->Mesh : core::Name());
				auto &[bodies, written] = shown[name];
				++bodies;
				written = written || job.Row.DeformInPlace;
				if (bodies > 1 && written) return true;
			}
			bool reads = false;
			store.Query<const scene::DeformCollider>().Each([&](ecs::Entity e,
																const scene::DeformCollider &) {
				const ecs::Entity parent = store.ParentOf(e);
				reads = reads || store.Get<scene::SoftBody>(parent) != nullptr ||
						store.Get<scene::ClothLattice>(parent) != nullptr ||
						store.Get<scene::TrackedVertex>(parent) != nullptr ||
						store.Get<scene::TrackedTriangle>(parent) != nullptr;
			});
			return reads;
		}
	}

	// Every body, cloth and tissue of the world as one kind of job, inner cloth layers first.
	static std::vector<Job> ListJobs(ecs::Store &store) {
		ENGINE_PROFILE_CAT("soft body list", core::ProfileCategory::Cloth);
		std::vector<Job> jobs;
		store.Query<const scene::SoftBody>().Each([&](ecs::Entity e, const scene::SoftBody &row) {
			Job job;
			job.Body = e;
			job.Row = row;
			job.ShowParticles = row.ShowParticles;
			jobs.push_back(std::move(job));
		});
		store.Query<const scene::MeshSoftBody>().Each([&](ecs::Entity e, const scene::MeshSoftBody &mesh) {
			const ecs::Entity parent = store.ParentOf(e);
			if (parent == ecs::NULL_ENTITY || store.Get<scene::Visual>(parent) == nullptr) return;
			EnsureBuiltin(store, parent);
			Job job;
			job.Body = e;
			scene::SoftBody &row = job.Row;
			row.Mesh = parent;
			row.Gravity = mesh.Gravity;
			row.Stiffness = mesh.Stiffness;
			row.Pressure = mesh.Pressure;
			row.ShapeRetention = mesh.Recovery;
			row.Damping = mesh.Damping;
			row.Mass = mesh.Mass;
			row.Thickness = mesh.Thickness;
			row.Friction = mesh.Friction;
			row.TearStretch = mesh.TearStretch;
			row.Substeps = mesh.Substeps;
			row.Iterations = mesh.Iterations;
			row.PreviewMode = mesh.PreviewMode;
			row.Enabled = mesh.Enabled;
			row.CollideWithParts = mesh.CollideWithParts;
			row.KeepVolume = mesh.KeepVolume;
			job.ShowParticles = mesh.ShowParticles;
			// Its own EditableMesh is deformed where it is; anything else is
			// drawn as a split copy in the parent's look.
			row.DeformInPlace = scene::MeshIsEditable(store, parent);
			job.Rigidity = mesh.Rigidity;
			job.Resolution = row.DeformInPlace ? 0 : std::clamp(mesh.Resolution, 0, 4);
			job.Look = row.DeformInPlace ? ecs::NULL_ENTITY : parent;
			jobs.push_back(job);
		});
		store.Query<const scene::MeshCloth>().Each([&](ecs::Entity e, const scene::MeshCloth &cloth) {
			const ecs::Entity parent = store.ParentOf(e);
			if (parent == ecs::NULL_ENTITY || store.Get<scene::Visual>(parent) == nullptr) return;
			EnsureBuiltin(store, parent);
			Job job;
			job.Body = e;
			scene::SoftBody &row = job.Row;
			row.Mesh = parent;
			row.Gravity = cloth.Gravity;
			row.Stiffness = 1.0f - std::clamp(cloth.Elasticity, 0.0f, 1.0f);
			row.Pressure = 0.0f;
			row.ShapeRetention = 0.0f;
			row.Damping = cloth.Damping;
			row.Mass = cloth.Mass;
			row.Thickness = cloth.Thickness;
			row.Friction = cloth.Friction;
			row.TearStretch = cloth.TearStretch;
			row.Substeps = cloth.Substeps;
			row.Iterations = cloth.Iterations;
			row.Enabled = cloth.Enabled;
			row.CollideWithParts = cloth.CollideWithParts;
			row.KeepVolume = false;
			row.DeformInPlace = scene::MeshIsEditable(store, parent);
			job.Rigidity = cloth.Rigidity;
			job.Resolution = row.DeformInPlace ? 0 : std::clamp(cloth.Resolution, 0, 4);
			job.Look = row.DeformInPlace ? ecs::NULL_ENTITY : parent;
			job.Cloth = true;
			job.Wind = cloth.Wind;
			job.WindDrag = cloth.WindDrag;
			job.SelfCollision = cloth.SelfCollision;
			job.Solver = detail::SolverOf(cloth.Solver);
			job.Contact = cloth.Body;
			job.ShowParticles = cloth.ShowParticles;
			job.EdgeCollision = cloth.CollisionMode == scene::ClothCollisionMode::Edge;
			job.RegionAttribute = cloth.RegionAttribute;
			job.PushParts = cloth.PushParts;
			if (const auto *inertia = store.Get<scene::DeformInertia>(e)) job.Inertia = *inertia;
			if (const auto *limits = store.Get<scene::ClothLimits>(e)) job.Limits = *limits;
			if (cloth.Body != ecs::NULL_ENTITY && store.Alive(cloth.Body)) EnsureBuiltin(store, cloth.Body);
			std::vector<ecs::Entity> pins;
			store.EachChild(e, [&](ecs::Entity c) {
				if (store.Get<scene::ClothPin>(c)) pins.push_back(c);
			});
			std::sort(pins.begin(), pins.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
			for (const ecs::Entity pin : pins)
				job.Pins.push_back(*store.Get<scene::ClothPin>(pin));
			jobs.push_back(std::move(job));
		});
		store.Query<const scene::SoftTissue>().Each([&](ecs::Entity e, const scene::SoftTissue &tissue) {
			const ecs::Entity parent = store.ParentOf(e);
			if (parent == ecs::NULL_ENTITY || store.Get<scene::Visual>(parent) == nullptr) return;
			EnsureBuiltin(store, parent);
			Job job;
			job.Body = e;
			scene::SoftBody &row = job.Row;
			row.Mesh = parent;
			row.Gravity = tissue.Gravity;
			row.Stiffness = tissue.Stiffness;
			row.Pressure = 0.0f;
			row.ShapeRetention = tissue.Recovery;
			row.Damping = tissue.Damping;
			row.Mass = tissue.Mass;
			row.Thickness = tissue.Thickness;
			row.Friction = tissue.Friction;
			row.Substeps = tissue.Substeps;
			row.Iterations = tissue.Iterations;
			row.Enabled = tissue.Enabled;
			row.CollideWithParts = tissue.CollideWithParts;
			job.ShowParticles = tissue.ShowParticles;
			job.Support = tissue.Support;
			if (const auto *inertia = store.Get<scene::DeformInertia>(e)) job.TissueInertia = *inertia;
			row.KeepVolume = false;
			row.DeformInPlace = scene::MeshIsEditable(store, parent);
			job.Look = row.DeformInPlace ? ecs::NULL_ENTITY : parent;
			std::vector<ecs::Entity> regions;
			store.EachChild(e, [&](ecs::Entity c) {
				if (store.Get<scene::SoftTissueRegion>(c)) regions.push_back(c);
			});
			std::sort(regions.begin(), regions.end(), [](ecs::Entity a, ecs::Entity b) {
				return a.Id < b.Id;
			});
			for (const ecs::Entity region : regions)
				job.Regions.push_back(*store.Get<scene::SoftTissueRegion>(region));
			jobs.push_back(std::move(job));
		});
		// Inner layers first, so each finished cloth is there for the ones over it.
		std::sort(jobs.begin(), jobs.end(), [](const Job &a, const Job &b) {
			return a.Limits.Layer != b.Limits.Layer ? a.Limits.Layer < b.Limits.Layer : a.Body.Id < b.Body.Id;
		});
		return jobs;
	}

	// Whether there is any row that `ListJobs` makes a body of.
	static bool HasSoftBodies(ecs::Store &store) {
		return store.CountMatching<scene::SoftBody>() != 0 ||
			   store.CountMatching<scene::MeshSoftBody>() != 0 ||
			   store.CountMatching<scene::MeshCloth>() != 0 || store.CountMatching<scene::SoftTissue>() != 0;
	}

	size_t StepSoftBodies(ecs::Store &store, float dt, bool present) {
		WorldState &world = *WorldOf(store, true);
		world.Finished.clear();
		if (world.Bodies.empty() && world.Surfaces.empty() && !HasSoftBodies(store)) {
			detail::FinishLeftCloth(store.Identity());
			return 0;
		}
		std::vector<Job> jobs = ListJobs(store);
		const scene::WorldGravity pulls = scene::WorldGravityOf(store);
		for (Job &job : jobs)
			if (const auto *placed = store.Get<scene::Transform>(job.Row.Mesh))
				job.Row.Gravity =
					scene::TurnedGravity(store, pulls, job.Row.Mesh, placed->Frame.Position, job.Row.Gravity);

		// What the cloth step left is solved beside these bodies when nothing
		// they read before it finishes could differ; else it is finished now,
		// as it would have been before them.
		std::optional<detail::ClothHandoff> cloth = detail::TakeCloth(store.Identity());
		if (cloth && (jobs.empty() || ClothMayReach(store, world, jobs, *cloth))) {
			detail::RunCloth(*cloth);
			cloth.reset();
		}
		core::FrameGraph::Count("cloth beside soft bodies", core::ProfileCategory::Cloth, cloth ? 1.0 : 0.0);

		// Every Body some cloth presses on, posed once for all of them, and
		// what a body that is gone or a copied look needs, before any is readied.
		auto prepare = [&] {
			ENGINE_PROFILE_CAT("soft body prepare", core::ProfileCategory::Cloth);
			// One no cloth names any more is forgotten.
			std::map<uint64_t, std::pair<ecs::Entity, int32_t>> named;
			for (const Job &job : jobs)
				if (job.Contact != ecs::NULL_ENTITY && store.Alive(job.Contact) && job.Row.Enabled)
					named.emplace(job.Contact.Id, std::pair(job.Contact, job.RegionAttribute));
			for (auto it = world.Surfaces.begin(); it != world.Surfaces.end();)
				it = named.contains(it->first) ? std::next(it) : world.Surfaces.erase(it);
			for (const auto &[id, named_] : named) {
				BodySurface &surface = world.Surfaces[id];
				surface.SetRegionSource(named_.second);
				ENGINE_PROFILE_CAT("cloth body surface", core::ProfileCategory::Cloth);
				if (!surface.Update(store, named_.first)) world.Surfaces.erase(id);
			}
			std::vector<ecs::Entity> bodies;
			for (const Job &job : jobs)
				bodies.push_back(job.Body);

			// A body that is gone gives its Mesh back to the viewer.
			for (auto it = world.Bodies.begin(); it != world.Bodies.end();) {
				const bool alive = std::any_of(bodies.begin(), bodies.end(), [&](ecs::Entity b) {
					return b.Id == it->first;
				});
				if (!alive && (present || it->second.Drawn) && store.Alive(it->second.Mesh)) {
					(void)scene::SetLocalTransparency(store, it->second.Mesh, 0.0f);
					Restore(store, it->second);
				}
				it = alive ? std::next(it) : world.Bodies.erase(it);
			}

			// The look a body copies has to hold its Material's maps, which a row
			// that just arrived or was just pointed at one does not yet.
			const bool copiesLook =
				std::ranges::any_of(jobs, [](const Job &job) { return job.Look != ecs::NULL_ENTITY; });
			if (present && copiesLook) (void)scene::SyncMaterials(store);
		};

		// Bodies are readied in turn and solved side by side, then finished in
		// turn. A body that can push parts is finished before the next is
		// readied. Cloths on one Body go one after another on one worker: each
		// meets the layers under it, and a surface answers one thread at a time.
		const bool together = !ReadsOtherBodies(store, jobs);
		std::vector<BodyStep> pending;
		pending.reserve(jobs.size());
		size_t solved = 0, finished = 0;
		// The bodies readied since the last solve, in chains by the Body they
		// press on.
		auto chains = [&] {
			std::vector<std::vector<size_t>> runs;
			std::map<uint64_t, size_t> onBody;
			for (size_t k = solved; k < pending.size(); ++k) {
				const ecs::Entity contact = pending[k].Work->Contact;
				const auto [run, added] = contact != ecs::NULL_ENTITY
											  ? onBody.try_emplace(contact.Id, runs.size())
											  : std::pair(onBody.end(), true);
				if (added)
					runs.push_back({k});
				else
					runs[run->second].push_back(k);
			}
			return runs;
		};
		auto solveRun = [&](const std::vector<size_t> &run) {
			for (const size_t k : run) {
				FindUnder(world, pending[k]);
				SolveBody(world, pending[k], dt);
				PublishLayer(world, pending[k]);
				Settle(pending[k]);
			}
			// Painted once the whole chain is solved: a layer over a cloth can
			// still push it back until then.
			if (present)
				for (const size_t k : run)
					Paint(*pending[k].State, *pending[k].Work, pending[k].Drawn);
		};
		auto finish = [&] {
			if (finished == pending.size()) return;
			ENGINE_PROFILE_CAT("soft body finish", core::ProfileCategory::Cloth);
			for (; finished < pending.size(); ++finished) {
				GiveBack(store, pending[finished]);
				if (present) Draw(store, pending[finished]);
			}
		};
		auto flush = [&] {
			if (solved < pending.size()) {
				ENGINE_PROFILE_CAT("soft body solve", core::ProfileCategory::Cloth);
				const std::vector<std::vector<size_t>> runs = chains();
				parallel::Jobs::For(
					runs.size(),
					1,
					[&](size_t begin, size_t end) {
						for (size_t at = begin; at < end; ++at)
							solveRun(runs[at]);
					},
					2
				);
				solved = pending.size();
			}
			finish();
		};
		size_t stepped = 0;
		auto ready = [&](const Job &job) -> bool {
			ENGINE_PROFILE_CAT("soft body ready", core::ProfileCategory::Cloth);
			const ecs::Entity body = job.Body;
			const scene::SoftBody &row = job.Row;
			BodyState &state = world.Bodies[body.Id];
			state.Rigidity = job.Rigidity;
			// Leaving in place, or switched off: the Mesh gets its shape back.
			if (state.Written && (!row.DeformInPlace || !row.Enabled ||
								  state.Captured.Editable == ecs::NULL_ENTITY || row.Mesh != state.Mesh)) {
				Restore(store, state);
				state.Written = false;
			}
			std::vector<Vector3> rest;
			if (row.DeformInPlace) {
				// Posed from the shape captured before any write, so writing
				// the Mesh never feeds back into where it is pulled to.
				// Rewritten by someone else (a new shape): that is the rest now.
				if (EditedElsewhere(store, state)) {
					if (state.AddedFit) store.Remove<scene::EditableMeshFit>(state.Captured.Editable);
					state.Captured = scene::RestPose{};
					state.Written = state.AddedFit = false;
				}
				if (state.Captured.Local.empty() || state.Mesh != row.Mesh ||
					!scene::PoseRest(store, row.Mesh, state.Captured, rest, &state.Linear)) {
					if (state.Written) Restore(store, state);
					if (!scene::CaptureRestPose(store, row.Mesh, state.Captured)) return false;
					if (!scene::PoseRest(store, row.Mesh, state.Captured, rest, &state.Linear)) return false;
				}
			} else {
				state.Captured = scene::RestPose{};
				state.Linear.clear();
				if (!scene::PoseMesh(store, row.Mesh, rest)) return false;
			}

			const size_t count = rest.size();

			std::vector<std::pair<scene::SoftBodyLayer, CFrame>> layers;
			const scene::Transform *meshTransform = store.Get<scene::Transform>(row.Mesh);
			const CFrame meshFrame = meshTransform ? meshTransform->Frame : CFrame();
			std::vector<ecs::Entity> layerEntities;
			store.EachChild(body, [&](ecs::Entity e) {
				if (store.Get<scene::SoftBodyLayer>(e)) layerEntities.push_back(e);
			});
			std::sort(layerEntities.begin(), layerEntities.end(), [](ecs::Entity a, ecs::Entity b) {
				return a.Id < b.Id;
			});
			for (const ecs::Entity e : layerEntities) {
				layers.push_back({*store.Get<scene::SoftBodyLayer>(e), meshFrame});
			}
			// A tissue region loosens the surface like a layer does.
			for (const scene::SoftTissueRegion &region : job.Regions) {
				scene::SoftBodyLayer layer;
				layer.Center = region.Center;
				layer.Radius = region.Radius;
				layer.Softness = region.Softness;
				layers.push_back({layer, meshFrame});
			}
			// What the solver keeps across steps does not change these.
			scene::SoftBody structural = row;
			structural.Gravity = Vector3();
			structural.Damping = structural.Friction = structural.Thickness = structural.TearStretch = 0.0f;
			structural.Substeps = structural.Iterations = 0;
			structural.PreviewMode = scene::SoftBodyPreview::Deformed;
			structural.Enabled = structural.CollideWithParts = false;
			uint64_t signature =
				Mix(Mix(1469598103934665603ull, &structural, sizeof(structural)), &count, sizeof(count));
			signature = Mix(signature, &job.Rigidity, sizeof(job.Rigidity));
			signature = Mix(signature, &job.Resolution, sizeof(job.Resolution));
			signature = Mix(signature, &job.Cloth, sizeof(job.Cloth));
			signature = Mix(signature, &job.Limits.WeightAttribute, sizeof(job.Limits.WeightAttribute));
			signature = Mix(signature, &job.Limits.ProxyEdge, sizeof(job.Limits.ProxyEdge));
			for (const scene::ClothPin &pin : job.Pins)
				signature = Mix(signature, &pin, sizeof(pin));
			for (const scene::SoftTissueRegion &region : job.Regions)
				signature = Mix(signature, &region, sizeof(region));
			for (const auto &[layer, frame] : layers)
				signature = Mix(signature, &layer, sizeof(layer));

			// A tissue with any region given a Resolution runs on lattices; each
			// region moves with its bone's frame, or the part's.
			const bool lattice = std::any_of(job.Regions.begin(), job.Regions.end(), [](const auto &r) {
				return r.Resolution > 0;
			});
			std::vector<detail::TissueRegionInput> regionInputs;
			if (lattice)
				for (const scene::SoftTissueRegion &region : job.Regions) {
					detail::TissueRegionInput input;
					input.Frame = meshFrame;
					if (region.Bone != ecs::NULL_ENTITY)
						if (const auto frame = scene::TargetFrameOf(store, region.Bone)) input.Frame = *frame;
					input.Centre = meshFrame.PointToWorldSpace(region.Center);
					input.Radius = region.Radius;
					input.Softness = region.Softness;
					input.Jiggle = region.Jiggle;
					input.Volume = region.Volume;
					input.Squash = region.Squash;
					input.Anisotropy = region.Anisotropy;
					input.Resolution = region.Resolution;
					regionInputs.push_back(input);
				}

			if (signature != state.Signature || state.System.Positions.empty()) {
				if (!scene::TopologyOf(store, row.Mesh, state.Topology)) return false;
				SplitTopology(state.Topology, job.Resolution, state.Split);
				ExtendRest(rest, state.Split);
				state.Rest = rest;
				state.Mesh = row.Mesh;
				state.Cloth = job.Cloth;
				state.Pins.clear();
				for (const scene::ClothPin &pin : job.Pins) {
					const Vector3 centre = meshFrame.PointToWorldSpace(pin.Center);
					state.Pins.push_back(
						{centre.X, centre.Y, centre.Z, pin.Radius, std::clamp(pin.Strength, 0.0f, 1.0f)}
					);
				}
				if (lattice) {
					// Only the lattices are particles; each vertex names the node
					// that moves it most, for scripts that ask about vertices.
					state.Tissue.emplace();
					detail::BuildTissueLattice(
						state.System,
						*state.Tissue,
						rest,
						regionInputs,
						row.Mass,
						row.Stiffness,
						row.ShapeRetention
					);
					for (const auto &[index, offsets] : state.TissueOffsets)
						if (index < state.Tissue->Regions.size())
							state.Tissue->Regions[index].Offsets = offsets;
					state.Source.clear();
					state.Weld.assign(rest.size(), 0);
					for (size_t v = 0; v < rest.size(); ++v) {
						const auto &embed = state.Tissue->Embeds[v];
						const auto heaviest = std::max_element(embed.Weights.begin(), embed.Weights.end());
						state.Weld[v] =
							embed.Blend > 0.0f ? embed.Nodes[size_t(heaviest - embed.Weights.begin())] : 0;
					}
					state.Retention.assign(state.System.Count(), 0.0f);
					state.BuiltRetention = state.Retention;
					state.Centre = 0;
					state.Pinned.clear();
				} else {
					state.Tissue.reset();
					Build(state, row, layers, job.Cloth ? job.Limits.ProxyEdge : 0.0f);
				}
				// The drawn mesh rides the proxy when the two differ.
				state.Binding.clear();
				state.ProxyTriangles.clear();
				if (state.Source.size() < state.Weld.size() && job.Cloth && job.Limits.ProxyEdge > 0.0f) {
					std::set<std::array<uint32_t, 3>> seen;
					const auto &indices = state.Topology.Indices;
					for (size_t t = 0; t + 2 < indices.size(); t += 3) {
						const uint32_t a = state.Weld[indices[t]], b = state.Weld[indices[t + 1]],
									   c = state.Weld[indices[t + 2]];
						if (a == b || b == c || a == c) continue;
						std::array<uint32_t, 3> key{a, b, c};
						std::rotate(key.begin(), std::min_element(key.begin(), key.end()), key.end());
						if (seen.insert(key).second)
							state.ProxyTriangles.insert(state.ProxyTriangles.end(), {a, b, c});
					}
					const std::span<const Vector3> proxy(state.System.Positions.data(), state.Source.size());
					state.Binding = detail::BindToProxy(state.Rest, proxy, state.ProxyTriangles);
				}
				// A weight attribute fixes, frees or loosens each vertex; a
				// particle takes the most held of the vertices welded into it.
				state.Weighting.clear();
				std::vector<std::array<float, 4>> weights;
				if (job.Cloth && job.Limits.WeightAttribute >= 0 &&
					scene::VertexAttributes(store, row.Mesh, job.Limits.WeightAttribute, weights)) {
					state.Weighting.assign(state.System.Count(), {1.0f, 1.0f, 1.0f, 1.0f});
					std::vector<uint8_t> seen(state.System.Count(), 0);
					for (size_t v = 0; v < weights.size() && v < state.Weld.size(); ++v) {
						const uint32_t p = state.Weld[v];
						auto &w = state.Weighting[p];
						const auto &read = weights[v];
						w = seen[p]
								? std::array<
									  float,
									  4>{std::min(w[0], read[0]), std::min(w[1], read[1]), std::min(w[2], read[2]), std::min(w[3], read[3])}
								: read;
						seen[p] = 1;
					}
					for (uint32_t p = 0; p < uint32_t(state.Source.size()); ++p) {
						const float move = state.Weighting[p][0];
						const float hold = move < 0.0f ? 1.0f : 1.0f - std::clamp(move, 0.0f, 1.0f);
						state.Retention[p] = state.BuiltRetention[p] = std::max(state.Retention[p], hold);
					}
				}
				// Each region's lump: the particles inside it at rest.
				state.Lumps.clear();
				for (const scene::SoftTissueRegion &region : job.Regions) {
					const Vector3 centre = meshFrame.PointToWorldSpace(region.Center);
					std::vector<uint32_t> members;
					for (uint32_t p = 0; p < state.Source.size(); ++p)
						if (Length(state.System.Positions[p] - centre) <= region.Radius) members.push_back(p);
					if (members.size() >= 2)
						state.Lumps.push_back({std::move(members), std::clamp(region.Jiggle, 0.0f, 1.0f)});
				}
				state.Signature = signature;
				state.MeshBuilt = false;
				state.DrewSpheres = false;
				state.SewnKnown = false;
				state.FacesBody.reset();
				state.LastTargets.clear();
			} else if (!state.Split.empty()) {
				// A split copy's added vertices, posed as the middles of their ends.
				ExtendRest(rest, state.Split);
			}
			if (!row.Enabled) return false;

			// Pull each particle toward where the Mesh puts it now, from where
			// the Mesh put it last step.
			ParticleSystem &system = state.System;
			system.Anchors.clear();
			const bool knownTargets = state.LastTargets.size() == state.Source.size() + 1;
			// Where the part put each particle last step, for the limits and
			// local inertia.
			const std::vector<Vector3> lastPlaces =
				knownTargets ? std::vector<Vector3>(state.LastTargets.begin(), state.LastTargets.end() - 1)
							 : std::vector<Vector3>();
			state.LastTargets.resize(state.Source.size() + 1);
			auto pull = [&](uint32_t p, size_t slot, const Vector3 &target, float strength) {
				Anchor anchor{p, target, strength, std::nullopt};
				if (knownTargets && !(state.LastTargets[slot] == target))
					anchor.From = state.LastTargets[slot];
				system.Anchors.push_back(anchor);
			};
			Vector3 centroid;
			for (uint32_t p = 0; p < state.Source.size(); ++p) {
				const Vector3 target = rest[state.Source[p]];
				centroid = centroid + target;
				// A pinned particle stays where a script put it.
				if (state.Retention[p] > 0.0f && !state.Pinned.contains(p))
					pull(p, p, target, state.Retention[p]);
				state.LastTargets[p] = target;
			}
			if (!state.Source.empty()) {
				const Vector3 middle = centroid / float(state.Source.size());
				if (state.Retention[state.Centre] > 0.0f)
					pull(state.Centre, state.Source.size(), middle, state.Retention[state.Centre]);
				state.LastTargets[state.Source.size()] = middle;
			}
			// Each lump keeps the shape it has posed now, wherever it lags to.
			// (A lattice's clusters are its own, built with it.)
			if (!state.Tissue) system.Clusters.resize(state.Lumps.size());
			for (size_t l = 0; l < state.Lumps.size(); ++l) {
				const auto &[members, share] = state.Lumps[l];
				Cluster &cluster = system.Clusters[l];
				cluster.Members = members;
				cluster.Share = share;
				Vector3 middle;
				for (const uint32_t p : members)
					middle = middle + rest[state.Source[p]];
				middle = middle / float(members.size());
				cluster.Shape.resize(members.size());
				for (size_t k = 0; k < members.size(); ++k)
					cluster.Shape[k] = rest[state.Source[members[k]]] - middle;
			}
			state.Rest = rest;

			Settings settings;
			settings.Gravity = row.Gravity;
			settings.Damping = row.Damping;
			settings.Thickness = row.Thickness;
			settings.Friction = row.Friction;
			settings.TearStretch = row.TearStretch;
			settings.Wind = job.Wind;
			settings.WindDrag = job.WindDrag;
			settings.SelfCollision = job.SelfCollision;
			settings.EdgeCollision = job.EdgeCollision;
			settings.Solver = job.Solver;
			settings.Substeps = SubstepsForStep(row.Substeps, dt);
			settings.Iterations = std::clamp(row.Iterations, 1, 64);
			float reach = 0.0f;
			if (!state.Cloth && !state.Tissue && !state.Source.empty()) {
				const Vector3 middle = centroid / float(state.Source.size());
				for (const uint32_t v : state.Source)
					reach = std::max(reach, (rest[v] - middle).MagnitudeSquared());
				reach = std::sqrt(reach);
				settings.StretchLimit = std::max(row.TearStretch * TEAR_ROOM - 1.0f, 0.01f);
				settings.StretchRoom = reach * EDGE_ROOM;
			}
			std::vector<Collider> colliders;
			std::vector<ecs::Entity> colliderParts;
			std::pair<Vector3, Vector3> colliderBox;
			bool gathered = false;
			const scene::DeformColliderGroup *colliderGroup = store.Get<scene::DeformColliderGroup>(body);
			if (row.CollideWithParts) {
				gathered = !system.Positions.empty();
				colliders = Colliders(
					store,
					system,
					1.0f + row.Thickness,
					state.LastFrames,
					row.Mesh,
					job.PushParts,
					row.Friction,
					colliderParts,
					colliderBox,
					dt
				);
			}
			detail::AppendDeformColliders(
				store,
				body,
				colliderGroup ? colliderGroup->Group : core::Name(),
				state.LastColliderFrames,
				colliders
			);
			state.Substep = dt / float(settings.Substeps);
			// The inertia block, against the part the body hangs from.
			std::vector<Vector3> places(state.Source.size());
			for (uint32_t p = 0; p < state.Source.size(); ++p)
				places[p] = rest[state.Source[p]];
			if (const scene::Transform *reference = store.Get<scene::Transform>(row.Mesh)) {
				const std::optional<CFrame> was = state.Reference;
				std::vector<Vector3> carried = lastPlaces;
				const detail::InertiaOutcome outcome = detail::ApplyInertia(
					system, job.Inertia, state.Reference, reference->Frame, dt, carried, settings
				);
				if (outcome == detail::InertiaOutcome::Reset) {
					for (uint32_t p = 0; p < state.Source.size(); ++p)
						system.Positions[p] = system.Previous[p] = places[p];
				} else if (outcome == detail::InertiaOutcome::Felt && was &&
						   lastPlaces.size() == places.size()) {
					std::vector<uint32_t> particles(places.size());
					for (uint32_t p = 0; p < particles.size(); ++p)
						particles[p] = p;
					detail::ApplyLocalInertia(
						system,
						job.Inertia.LocalInertia,
						*was,
						reference->Frame,
						particles,
						lastPlaces,
						places
					);
				}
			}

			// A lattice tissue's nodes are pulled toward where their regions'
			// frames carry them, each region feeling its own frame's motion.
			if (state.Tissue) {
				settings.PullFirst = true;
				detail::AnchorTissueLattice(system, *state.Tissue, regionInputs, row.Gravity);
				for (size_t r = 0; r < state.Tissue->Regions.size() && r < regionInputs.size(); ++r) {
					detail::TissueRegion &region = state.Tissue->Regions[r];
					std::vector<Vector3> none;
					(void)detail::ApplyInertia(
						system,
						job.TissueInertia,
						region.Reference,
						regionInputs[r].Frame,
						dt,
						none,
						settings,
						region.Nodes
					);
				}
			}

			// The animated normal at each particle's place, for the backstop.
			const scene::ClothLimits &limits = job.Limits;
			const bool limited = job.Cloth && lastPlaces.size() == places.size() &&
								 (limits.MaxDistance > 0.0f || limits.BackstopRadius > 0.0f);
			std::vector<Vector3> placeNormals;
			if (limited && limits.BackstopRadius > 0.0f) {
				std::vector<Vector3> normals(rest.size());
				const auto &indices = state.Topology.Indices;
				for (size_t t = 0; t + 2 < indices.size(); t += 3) {
					const uint32_t a = indices[t], b = indices[t + 1], c = indices[t + 2];
					if (a >= rest.size() || b >= rest.size() || c >= rest.size()) continue;
					const Vector3 n = (rest[b] - rest[a]).Cross(rest[c] - rest[a]);
					normals[a] = normals[a] + n;
					normals[b] = normals[b] + n;
					normals[c] = normals[c] + n;
				}
				placeNormals.resize(state.Source.size());
				for (uint32_t v = 0; v < state.Weld.size() && v < normals.size(); ++v)
					placeNormals[state.Weld[v]] = placeNormals[state.Weld[v]] + normals[v];
				for (Vector3 &n : placeNormals)
					n = n.MagnitudeSquared() > 1e-18f ? n.Unit() : Vector3(0, 1, 0);
			}
			const auto surface =
				job.Contact != ecs::NULL_ENTITY ? world.Surfaces.find(job.Contact.Id) : world.Surfaces.end();
			const BodySurface *bodySurface =
				surface != world.Surfaces.end() && !surface->second.Empty() ? &surface->second : nullptr;
			if (bodySurface != nullptr && !state.SewnKnown) {
				// What is inside the body's surface when first met was sewn there.
				state.SewnUnder.assign(system.Count(), 0);
				state.Hints.assign(system.Count(), UINT32_MAX);
				for (size_t p = 0; p < system.Count(); ++p) {
					const auto hit = bodySurface->Nearest(system.Positions[p], 0.0f);
					if (hit && hit->Distance < 0.0f) state.SewnUnder[p] = 1;
				}
				state.SewnKnown = true;
			}
			// Its place among the layers is made here: the cloths of one Body are
			// finished on a worker, and only a thread alone may add to the maps.
			if (bodySurface != nullptr) {
				(void)world.Finished[job.Contact.Id];
				if (job.Cloth) (void)world.Layers[body.Id];
			}
			const bool pushes = std::any_of(colliders.begin(), colliders.end(), [](const Collider &c) {
				return c.Mass > 0.0f;
			});
			detail::OfferStep(store, body, system, settings, colliders, dt);
			BodyStep &step = pending.emplace_back();
			step.Work = &job;
			step.State = &state;
			if (present) step.Drawn = BeginPicture(store, state, job);
			step.Solve = settings;
			step.Colliders = std::move(colliders);
			step.Parts = std::move(colliderParts);
			step.Gathered = gathered;
			step.Box = colliderBox;
			step.Margin = 1.0f + row.Thickness;
			step.Regions = std::move(regionInputs);
			step.Surface = bodySurface;
			step.Limited = limited;
			step.Reach = reach;
			if (limited || reach > 0.0f) {
				step.LastPlaces = lastPlaces;
				step.Places = std::move(places);
			}
			if (limited) {
				step.PlaceNormals = std::move(placeNormals);
			}
			++stepped;
			return pushes || !together;
		};
		size_t next = 0;
		if (cloth) {
			// Readied while the cloth's groups solve, which read nothing of the
			// store and none of these bodies, so every answer is as it was.
			// Item 0 readies the bodies up to the first that must be finished
			// before the next is readied; the chains wait for it. Jobs::For runs
			// its first range on the calling thread (or all of it there, in
			// order), so the store is written where it always was. Nothing here
			// waits for another item to be taken: under a busy pool the caller
			// is one of few threads solving.
			ENGINE_PROFILE_CAT("soft body solve", core::ProfileCategory::Cloth);
			const size_t groups = cloth->Groups;
			std::vector<std::vector<size_t>> runs;
			std::atomic<bool> readied = false;
			parallel::Jobs::For(
				1 + groups + jobs.size(),
				1,
				[&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; ++at) {
						if (at > groups) {
							readied.wait(false, std::memory_order_acquire);
							if (at - 1 - groups < runs.size()) solveRun(runs[at - 1 - groups]);
						} else if (at > 0) {
							cloth->Solve(at - 1);
						} else {
							// Lets the chains go even if readying throws.
							struct Release {
								std::atomic<bool> &Flag;
								~Release() {
									Flag.store(true, std::memory_order_release);
									Flag.notify_all();
								}
							} release{readied};
							prepare();
							while (next < jobs.size())
								if (ready(jobs[next++])) break;
							runs = chains();
						}
					}
				},
				2
			);
			solved = pending.size();
			cloth->Finish();
			size_t late = 0;
			for (BodyStep &step : pending)
				late += Remember(store, step, cloth->Pushed);
			core::FrameGraph::Count(
				"cloth pushed into a soft body late", core::ProfileCategory::Cloth, double(late)
			);
			cloth.reset();
			finish();
		} else {
			prepare();
		}
		while (next < jobs.size())
			if (ready(jobs[next++])) flush();
		flush();
		size_t particles = 0;
		for (const auto &[id, state] : world.Bodies)
			particles += state.System.Count();
		ENGINE_DELTA_ROWS("deform.softbodies.step", jobs.size(), stepped);
		core::FrameGraph::Count("soft bodies", core::ProfileCategory::Cloth, static_cast<double>(stepped));
		core::FrameGraph::Count(
			"soft body particles", core::ProfileCategory::Cloth, static_cast<double>(particles)
		);
		return stepped;
	}

	namespace {
		// Moves this world's soft bodies, and the surfaces they press on, with
		// its origin.
		void ShiftSoftBodies(ecs::Store &store, const Vector3 &delta) {
			WorldState *world = WorldOf(store, false);
			if (world == nullptr) return;
			const auto stays = [&](uint64_t id) { return scene::HasOwnSpace(store, ecs::Entity{id}); };
			for (auto &[id, state] : world->Bodies) {
				if (stays(id)) continue;
				state.System.Translate(delta);
				detail::MovePoints(state.Rest, delta);
				for (std::array<float, 5> &pin : state.Pins) {
					pin[0] += delta.X;
					pin[1] += delta.Y;
					pin[2] += delta.Z;
				}
				detail::MoveFrames(state.LastFrames, delta);
				detail::MoveFrames(state.LastColliderFrames, delta);
				detail::MovePoints(state.LastTargets, delta);
				detail::MoveFrame(state.Reference, delta);
				if (!state.Tissue) continue;
				detail::MovePoints(state.Tissue->Targets, delta);
				detail::MovePoints(state.Tissue->Places, delta);
				for (detail::TissueRegion &region : state.Tissue->Regions) {
					detail::MovePoints(region.LastTargets, delta);
					detail::MoveFrame(region.Reference, delta);
				}
			}
			for (auto *surfaces : {&world->Surfaces, &world->Layers})
				for (auto &[id, surface] : *surfaces)
					if (!stays(id)) surface.Translate(delta);
		}
	}

	void RegisterSoftBodySystem(ecs::Scheduler &scheduler, bool present) {
		if (scheduler.HasSystem("deform.softbody", ecs::Phase::Simulation)) return;
		// Registered straight after `deform.cloth`, which runs just before this
		// in their wave: the cloth's last solve may then wait for this one and
		// go beside it (`ClothHandoff.hpp`).
		if (scheduler.HasSystem("deform.cloth", ecs::Phase::Simulation))
			(void)scheduler.Replace("deform.cloth", 2, detail::ClothSystemBody(present, true));
		(void)world::RegisterOriginShift("deform.softbody", ShiftSoftBodies);
		// After physics and scripts have moved what soft bodies press against.
		scheduler.Add(
			"deform.softbody",
			ecs::Phase::Simulation,
			[present, lease = std::make_shared<detail::WorldLease>(&ForgetSoftBodyWorld, &MoveSoftBodyWorld)](
				ecs::Store &store
			) {
				lease->Note(store.Identity(), store.Time().Tick);
				(void)StepSoftBodies(store, store.Time().Delta, Presents(store, present));
			},
			ecs::SystemOrder{{}, {}, {}, {"physics.simulation", "script-heartbeat"}}
		);
		scheduler.SetCategory("deform.softbody", core::ProfileCategory::Cloth);
	}

	std::optional<std::vector<Vector3>> DeformedVertices(const ecs::Store &store, ecs::Entity body) {
		const BodyState *state = Find(store, body);
		if (state == nullptr) return std::nullopt;
		return DrawnPositions(*state);
	}

	std::optional<std::vector<float>> Displacements(const ecs::Store &store, ecs::Entity body) {
		const BodyState *state = Find(store, body);
		if (state == nullptr) return std::nullopt;
		const std::vector<Vector3> drawn = DrawnPositions(*state);
		std::vector<float> out(state->Weld.size());
		for (size_t v = 0; v < out.size(); ++v)
			out[v] = Length(drawn[v] - state->Rest[v]);
		return out;
	}

	size_t
	Poke(ecs::Store &store, ecs::Entity body, const Vector3 &point, float radius, const Vector3 &velocity) {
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

	std::optional<NearestVertex>
	FindNearestVertex(const ecs::Store &store, ecs::Entity body, const Vector3 &point) {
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

	std::optional<std::vector<Vector3>>
	TissueLatticeNodes(const ecs::Store &store, ecs::Entity tissue, size_t region) {
		const BodyState *state = Find(store, tissue);
		if (state == nullptr || !state->Tissue || region >= state->Tissue->Regions.size())
			return std::nullopt;
		return state->Tissue->Regions[region].Local;
	}

	bool SetTissueRestOffsets(
		ecs::Store &store,
		ecs::Entity tissue,
		size_t region,
		const Vector3 &direction,
		std::vector<Vector3> offsets
	) {
		BodyState *state = MutableFind(store, tissue);
		if (state == nullptr || !state->Tissue || region >= state->Tissue->Regions.size()) return false;
		if (offsets.size() != state->Tissue->Regions[region].Nodes.size() ||
			direction.MagnitudeSquared() < 1e-12f)
			return false;
		const Vector3 unit = direction.Unit();
		auto &set = state->TissueOffsets[region];
		auto same = std::find_if(set.begin(), set.end(), [&](const auto &entry) {
			return entry.first.Dot(unit) > 0.9999f;
		});
		if (same != set.end())
			same->second = std::move(offsets);
		else if (set.size() < 6)
			set.push_back({unit, std::move(offsets)});
		else
			return false;
		state->Tissue->Regions[region].Offsets = set;
		return true;
	}

	std::optional<size_t> ParticleCount(const ecs::Store &store, ecs::Entity body) {
		const BodyState *state = Find(store, body);
		if (state == nullptr) return std::nullopt;
		return state->Source.size();
	}

	size_t TornEdges(const ecs::Store &store, ecs::Entity body) {
		const BodyState *state = Find(store, body);
		if (state == nullptr) return 0;
		return size_t(
			std::count_if(state->System.Links.begin(), state->System.Links.end(), [](const Link &l) {
				return l.Torn;
			})
		);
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
		// A lattice's regions, whose volume is held as a sum.
		for (const VolumeGroup &group : state->System.VolumeGroups) {
			for (const auto &tet : group.Tets) {
				const Vector3 &a = state->System.Positions[tet[0]];
				now += (state->System.Positions[tet[1]] - a)
						   .Cross(state->System.Positions[tet[2]] - a)
						   .Dot(state->System.Positions[tet[3]] - a) /
					   6.0f;
			}
			rest += group.Rest;
		}
		if (std::abs(rest) < 1e-12f) return std::nullopt;
		return now / rest;
	}
}

#include <engine/assets/Builtin.hpp>
#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/assets/DeliveryProfile.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionShapes.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::game {

	namespace {
		// A mesh's vertex positions, which is all either shape needs.
		//
		// `assets::MeshVertex` carries a normal and a texture coordinate too,
		// and neither means anything to a collider: a hull is its corners and a
		// soup is its triangles.
		std::vector<core::Vector3> PositionsOf(const assets::MeshData &mesh) {
			std::vector<core::Vector3> points;
			points.reserve(mesh.Vertices.size());
			for (const assets::MeshVertex &vertex : mesh.Vertices) {
				points.push_back(core::Vector3{vertex.Position[0], vertex.Position[1], vertex.Position[2]});
			}
			return points;
		}

		collision::ConvexHull
		BuiltinSphereHull(std::span<const core::Vector3> points, const core::Vector3 &centre) {
			double radiusSquared = 0.0;
			for (const core::Vector3 &point : points) {
				const double x = static_cast<double>(point.X) - centre.X;
				const double y = static_cast<double>(point.Y) - centre.Y;
				const double z = static_cast<double>(point.Z) - centre.Z;
				radiusSquared = std::max(radiusSquared, x * x + y * y + z * z);
			}
			const float radius = std::nextafter(
				static_cast<float>(std::sqrt(radiusSquared)), std::numeric_limits<float>::infinity()
			);

			// These 48 corners circumscribe the sphere with axis, edge and diagonal
			// tangent planes, avoiding an underbounding render-mesh hull at the 64-corner cap.
			const std::array<float, 3> coordinates{
				radius,
				radius * (std::numbers::sqrt2_v<float> - 1.0f),
				radius * (std::numbers::sqrt3_v<float> - std::numbers::sqrt2_v<float>),
			};
			constexpr std::array<std::array<size_t, 3>, 6> PERMUTATIONS{
				{{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}}
			};
			std::array<core::Vector3, 48> proxy;
			size_t corner = 0;
			for (const auto &permutation : PERMUTATIONS) {
				for (uint32_t signs = 0; signs < 8; signs++) {
					const core::Vector3 offset{
						coordinates[permutation[0]] * ((signs & 1) != 0 ? -1.0f : 1.0f),
						coordinates[permutation[1]] * ((signs & 2) != 0 ? -1.0f : 1.0f),
						coordinates[permutation[2]] * ((signs & 4) != 0 ? -1.0f : 1.0f),
					};
					proxy[corner++] = centre + offset;
				}
			}
			return collision::BuildConvexHull(proxy);
		}

		// The shapes of the meshes some table of this process still holds, by what they
		// were baked from.
		//
		// A bake is a pure function of the points and the triangles, so an answer from
		// here is the bytes a new bake gives, and which world or which name asked first
		// changes nothing. The key is a digest nobody can make a second mesh for, or one
		// game's content could choose another's collider. It keeps nothing alive: a mesh
		// no table has any more is baked again.
		class BakedShapes {
		  public:
			// Bakes into `into`, or hands over what is there. On any thread.
			void
			Add(scene::CollisionShapes &into,
				core::Name name,
				std::span<const core::Vector3> points,
				std::span<const uint32_t> indices) {
				const assets::ContentHash key = KeyOf(points, indices);
				{
					const std::lock_guard lock(Guard);
					if (const auto found = Held.find(key); found != Held.end()) {
						auto hull = found->second.Hull.lock();
						auto mesh = found->second.Mesh.lock();
						if (hull != nullptr && mesh != nullptr) {
							into.SetHull(name, std::move(hull));
							into.SetMesh(name, std::move(mesh));
							core::Metrics::Count("content.collision.shared", 1);
							return;
						}
					}
				}
				// Outside the lock, so meshes bake side by side. Two threads with one mesh
				// both bake it, to the same bytes.
				scene::CollisionShapes baked;
				scene::BakeCollisionShapes(baked, name, points, indices);
				const auto *hull = baked.HullRowOf(name);
				const auto *mesh = baked.MeshRowOf(name);
				if (hull == nullptr || mesh == nullptr) return;
				into.SetHull(name, hull->Shape);
				into.SetMesh(name, mesh->Shape);
				const std::lock_guard lock(Guard);
				if (Held.size() >= Tidy) {
					std::erase_if(Held, [](const auto &entry) {
						return entry.second.Hull.expired() || entry.second.Mesh.expired();
					});
					Tidy = std::max<size_t>(256, 2 * Held.size());
				}
				Held.insert_or_assign(key, Entry{hull->Shape, mesh->Shape});
			}

		  private:
			struct Entry {
				std::weak_ptr<const collision::ConvexHull> Hull;
				std::weak_ptr<const collision::TriangleMesh> Mesh;
			};

			static assets::ContentHash
			KeyOf(std::span<const core::Vector3> points, std::span<const uint32_t> indices) {
				static_assert(sizeof(core::Vector3) == 3 * sizeof(float));
				const uint64_t counts[2] = {points.size(), indices.size()};
				assets::Hasher hasher;
				hasher.Update(std::as_bytes(std::span(counts)));
				hasher.Update(std::as_bytes(points));
				hasher.Update(std::as_bytes(indices));
				return hasher.Finish();
			}

			std::mutex Guard;
			std::map<assets::ContentHash, Entry> Held;
			// How many entries there may be before the dead ones go.
			size_t Tidy = 256;
		};

		BakedShapes &Baked() {
			static BakedShapes shapes;
			return shapes;
		}

		// The world's table, or an empty one. The caller writes it back.
		scene::CollisionShapes Held(ecs::Store &store) {
			if (const scene::CollisionShapes *held = scene::CollisionShapesOf(store)) {
				return *held;
			}
			return scene::CollisionShapes{};
		}
	}

	void AddCollisionShapes(scene::CollisionShapes &into, core::Name name, const assets::MeshData &mesh) {
		if (!name.IsValid()) {
			// An unnamed shape is one nothing can ever ask for, and registering
			// it would put a row in the table that every lookup walks past.
			// `CollisionShapes::FindHull` refuses an invalid name at the other
			// end for the matching reason.
			return;
		}

		if (mesh.Vertices.empty()) {
			// **A mesh with no vertices registers nothing, rather than an empty
			// shape.** `collision::SupportPoint` answers the origin for a hull
			// with no points, so an empty hull is a collider that is a single
			// point at the part's own position - which stops nothing and says
			// nothing. Leaving the name unresolved makes the collider fall back
			// to the part's bound instead, which `ShapeInstance` states as the
			// behaviour for a name that does not resolve.
			return;
		}

		// **By `scene::BakeCollisionShapes` in the end, the one place either
		// shape is built.** A script that builds a mesh at run time bakes the
		// same two out of the same arrays - see
		// `scene::RefreshEditableMeshCollision` - and a second copy of
		// "quickhull the points, then soup the triangles" is two places for the
		// two paths to disagree about tolerance or winding.
		Baked().Add(into, name, PositionsOf(mesh), mesh.Indices);
	}

	bool AddCollisionShapes(scene::CollisionShapes &into, core::Name name, std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		assets::MeshData mesh;
		if (!assets::Mesh::Read(reader, mesh)) {
			ENGINE_WARN("collision: {} is not a mesh this engine reads", name.Text());
			return false;
		}
		AddCollisionShapes(into, name, mesh);
		return !mesh.Vertices.empty();
	}

	void AddBuiltinCollisionShapes(scene::CollisionShapes &into) {
		// **Baked once per process, not once per call.** The built-ins are generated
		// from a description rather than read, and a studio with four viewports
		// on four worlds would otherwise run quickhull twenty-four times to
		// produce the same hulls.
		//
		// A function-local static rather than a namespace one, so the work
		// happens on the first thread that asks rather than during static
		// initialisation, where the order between translation units is nobody's
		// to control.
		struct Builtin {
			core::Name Name;
			std::shared_ptr<const collision::ConvexHull> Hull;
			std::shared_ptr<const collision::TriangleMesh> Mesh;
		};

		static const std::vector<Builtin> BUILTINS = [] {
			std::vector<Builtin> baked;
			baked.reserve(assets::BUILTIN_MESH_COUNT);

			for (uint8_t index = 0; index < assets::BUILTIN_MESH_COUNT; index++) {
				const auto which = static_cast<assets::BuiltinMesh>(index);
				const assets::MeshData mesh = assets::MakeBuiltin(which);
				const std::vector<core::Vector3> points = PositionsOf(mesh);

				baked.push_back(
					Builtin{
						core::Name(assets::BuiltinName(which)),
						std::make_shared<collision::ConvexHull>(
							which == assets::BuiltinMesh::Sphere
								? BuiltinSphereHull(points, (mesh.Minimum + mesh.Maximum) * 0.5f)
								: collision::BuildConvexHull(points)
						),
						std::make_shared<collision::TriangleMesh>(
							collision::BuildTriangleMesh(points, mesh.Indices)
						),
					}
				);
			}
			return baked;
		}();

		for (const Builtin &builtin : BUILTINS) {
			into.SetHull(builtin.Name, builtin.Hull);
			into.SetMesh(builtin.Name, builtin.Mesh);
		}
	}

	size_t AddCollisionShapesFrom(
		scene::CollisionShapes &into, const assets::ChunkStore &chunks, const assets::Manifest &manifest
	) {
		size_t baked = 0;
		for (const assets::AssetEntry &entry : manifest.Assets()) {
			// Nothing collides with a level of detail: every machine reads the
			// one base mesh. A packaged name is answered by its shipped file only.
			if (entry.Kind != assets::AssetKind::Mesh || !assets::IsAuthored(entry.Name) ||
				assets::IsPackagedName(entry.Name)) {
				continue;
			}

			const core::Name name(entry.Name);
			if (!name.IsValid()) {
				continue;
			}

			// **The whole asset, because a hull needs every vertex.** This is
			// the one pass in the engine that reads a mesh it is not going to
			// draw, and it is a startup cost paid once rather than per world.
			const std::optional<std::vector<std::byte>> bytes = chunks.ReadAsset(entry);
			if (!bytes) {
				ENGINE_WARN("collision: {} is in the manifest and not in the store", entry.Name);
				continue;
			}

			baked += AddCollisionShapes(into, name, *bytes) ? 1 : 0;
		}
		return baked;
	}

	namespace {
		// Gives `into` the shapes of `from`, which both hold after that.
		void AddRows(scene::CollisionShapes &into, const scene::CollisionShapes &from) {
			for (const scene::CollisionShapes::HullRow &row : from.Hulls) {
				into.SetHull(row.Name, row.Shape);
			}
			for (const scene::CollisionShapes::MeshRow &row : from.Meshes) {
				into.SetMesh(row.Name, row.Shape);
			}
			// After the meshes, because a new mesh drops the compound split from the
			// one before it.
			for (const scene::CollisionShapes::CompoundRow &row : from.Compounds) {
				into.SetCompound(row.Name, row.Shape);
			}
		}
	}

	void MergeCollisionShapes(scene::CollisionShapes &into, const scene::CollisionShapes &from) {
		AddRows(into, from);
		// No collider points into a table that is in no world.
		into.ReleaseReplaced();
	}

	void RecordBuiltinCollisionShapes(ecs::Store &store) {
		scene::CollisionShapes shapes = Held(store);
		AddBuiltinCollisionShapes(shapes);
		store.SetResource(std::move(shapes));
	}

	void MergeCollisionShapes(ecs::Store &store, const scene::CollisionShapes &shapes) {
		// In place: a client calls this for each mesh that arrives, and a copy walks every mesh so far.
		if (!store.HasResource<scene::CollisionShapes>()) store.SetResource(scene::CollisionShapes{});
		scene::CollisionShapes &held = *store.ResourceMutable<scene::CollisionShapes>();
		const uint64_t before = held.Edition();
		AddRows(held, shapes);
		// A world prepared again already has all of them.
		if (held.Edition() == before) return;
		// Physics lets go of what was replaced once its index was built again.
		if (!physics::HasPhysicsWorld(store)) held.ReleaseReplaced();
		// A static part that was there before its mesh stands in the index as its box.
		physics::MarkCollisionShapesChanged(store, before);
	}

	ArrivingCollision::ArrivingCollision()
		: Scope("content.collision", parallel::TaskLane::Background, core::ProfileCategory::Assets) {}

	void ArrivingCollision::Bake(core::Name name, std::shared_ptr<const assets::MeshData> mesh) {
		if (!name.IsValid() || mesh == nullptr || mesh->Vertices.empty()) return;
		auto bake = [name, mesh = std::move(mesh)] {
			auto baked = std::make_shared<scene::CollisionShapes>();
			AddCollisionShapes(*baked, name, *mesh);
			return std::shared_ptr<const scene::CollisionShapes>(std::move(baked));
		};
		Baking.push_back(Entry{name, Scope.Start("mesh collision", std::move(bake))});
	}

	void ArrivingCollision::Forget(core::Name name) {
		for (Entry &entry : Baking)
			if (entry.Name == name) entry.Name = {};
	}

	size_t ArrivingCollision::Collect(const std::function<void(const scene::CollisionShapes &)> &give) {
		if (Baking.empty()) return 0;
		Scope.Poll();
		size_t given = 0;
		while (!Baking.empty() && Baking.front().Shapes.Ready()) {
			const bool wanted = Baking.front().Name.IsValid();
			const auto baked = Baking.front().Shapes.Take();
			Baking.pop_front();
			if (!wanted) continue;
			give(*baked);
			given++;
		}
		return given;
	}
}

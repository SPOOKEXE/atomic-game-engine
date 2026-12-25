#include <engine/assets/Builtin.hpp>
#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/DeliveryProfile.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/collision/ConvexHull.hpp>
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionShapes.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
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

		// **Through `scene::BakeCollisionShapes`, which is the one place either
		// shape is built.** A script that builds a mesh at run time bakes the
		// same two out of the same arrays - see
		// `scene::RefreshEditableMeshCollision` - and a second copy of
		// "quickhull the points, then soup the triangles" is two places for the
		// two paths to disagree about tolerance or winding.
		scene::BakeCollisionShapes(into, name, PositionsOf(mesh), mesh.Indices);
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
		struct Baked {
			core::Name Name;
			collision::ConvexHull Hull;
			collision::TriangleMesh Mesh;
		};

		static const std::vector<Baked> BUILTINS = [] {
			std::vector<Baked> baked;
			baked.reserve(assets::BUILTIN_MESH_COUNT);

			for (uint8_t index = 0; index < assets::BUILTIN_MESH_COUNT; index++) {
				const auto which = static_cast<assets::BuiltinMesh>(index);
				const assets::MeshData mesh = assets::MakeBuiltin(which);
				const std::vector<core::Vector3> points = PositionsOf(mesh);

				baked.push_back(
					Baked{
						core::Name(assets::BuiltinName(which)),
						which == assets::BuiltinMesh::Sphere
							? BuiltinSphereHull(points, (mesh.Minimum + mesh.Maximum) * 0.5f)
							: collision::BuildConvexHull(points),
						collision::BuildTriangleMesh(points, mesh.Indices),
					}
				);
			}
			return baked;
		}();

		for (const Baked &builtin : BUILTINS) {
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

	void MergeCollisionShapes(scene::CollisionShapes &into, const scene::CollisionShapes &from) {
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

	void RecordBuiltinCollisionShapes(ecs::Store &store) {
		scene::CollisionShapes shapes = Held(store);
		AddBuiltinCollisionShapes(shapes);
		store.SetResource(std::move(shapes));
	}

	void MergeCollisionShapes(ecs::Store &store, const scene::CollisionShapes &shapes) {
		// In place: a client calls this for each mesh that arrives, and a copy holds every mesh so far.
		if (!store.HasResource<scene::CollisionShapes>()) store.SetResource(scene::CollisionShapes{});
		MergeCollisionShapes(*store.ResourceMutable<scene::CollisionShapes>(), shapes);
		// A static part that was there before its mesh stands in the index as its box.
		physics::MarkCollisionShapesChanged(store);
	}

	ArrivingCollision::ArrivingCollision()
		: Scope("content.collision", parallel::TaskLane::Background, core::ProfileCategory::Assets) {}

	void ArrivingCollision::Bake(core::Name name, const assets::MeshData &mesh) {
		if (!name.IsValid() || mesh.Vertices.empty()) return;
		Baking.push_back(
			Scope.Start("mesh collision", [name, points = PositionsOf(mesh), indices = mesh.Indices] {
				auto baked = std::make_shared<scene::CollisionShapes>();
				scene::BakeCollisionShapes(*baked, name, points, indices);
				return std::shared_ptr<const scene::CollisionShapes>(std::move(baked));
			})
		);
	}

	size_t ArrivingCollision::Collect(const std::function<void(const scene::CollisionShapes &)> &give) {
		if (Baking.empty()) return 0;
		Scope.Poll();
		size_t given = 0;
		for (; !Baking.empty() && Baking.front().Ready(); ++given) {
			const auto baked = Baking.front().Take();
			Baking.pop_front();
			give(*baked);
		}
		return given;
	}
}

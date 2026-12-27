// The kept lists of mesh-shaped colliders, and the shapes baked from them, against
// a walk of the whole world.

#include <engine/core/Random.hpp>
#include <engine/core/math/Boxes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/ShapedColliders.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.scene.shapedcolliders");

namespace {
	using engine::core::AABB;
	using engine::core::CFrame;
	using engine::core::Name;
	using engine::core::Random;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using namespace engine::scene;

	// The wishes by a walk over every collider and every body.
	std::map<uint64_t, ShapedColliders::Wish> Walk(Store &store) {
		const auto boundsOf = [&](Entity entity, const Collider &row) {
			return engine::core::OrientedBoxBounds(store.Get<Transform>(entity)->Frame, row.Extent * 0.5f);
		};
		std::vector<AABB> movers;
		store.Query<const Collider, const Transform, const Motion>().Without<OutsideWorld>().Each(
			[&](Entity entity, const Collider &row, const Transform &, const Motion &motion) {
				const float reach = 4.0f + motion.Linear.Magnitude() * 0.25f;
				const AABB box = boundsOf(entity, row);
				const Vector3 margin{reach, reach, reach};
				movers.push_back({box.Minimum - margin, box.Maximum + margin});
			}
		);
		std::map<uint64_t, ShapedColliders::Wish> wishes;
		store.Query<const Collider>().Without<OutsideWorld>().Each([&](Entity entity, const Collider &row) {
			uint64_t mesh = 0;
			if (row.Shape == ShapeKind::Box || !EditableMeshInstanceOf(row.Geometry, mesh)) return;
			ShapedColliders::Wish &wish = wishes[mesh];
			wish.Owners++;
			wish.Resident += store.Has<PhysicsRootMember>(entity) ? 0 : 1;
			if (row.Trigger && row.TouchDisabled && !row.CanQuery) return;
			if (!row.CanQuery && !store.Has<Motion>(entity)) {
				if (!store.Has<Transform>(entity)) return;
				const AABB box = boundsOf(entity, row);
				if (std::ranges::none_of(movers, [&](const AABB &mover) { return mover.Overlaps(box); }))
					return;
			}
			wish.Shapes++;
			wish.Hulls += row.Shape == ShapeKind::Hull ? 1 : 0;
			wish.Compounds += row.Shape == ShapeKind::Compound ? 1 : 0;
		});
		for (auto &[id, wish] : wishes) {
			const auto *mesh = store.Alive(Entity{id}) ? store.Get<EditableMesh>(Entity{id}) : nullptr;
			if (mesh != nullptr && wish.Resident != 0)
				wish.Elements = mesh->Positions.size() + mesh->Indices.size();
		}
		return wishes;
	}

	void CheckAgainstWalk(Store &store, const std::vector<Entity> &meshes) {
		std::set<std::string_view> compounds;
		std::vector<Entity> owners;
		store.Query<const Collider>().Without<OutsideWorld>().Each([&](Entity entity, const Collider &row) {
			if (row.Shape != ShapeKind::Compound || !row.Geometry.IsValid()) return;
			compounds.insert(row.Geometry.Text());
			owners.push_back(entity);
		});
		std::ranges::sort(owners, {}, &Entity::Id);

		const auto wanted = Walk(store);
		const ShapedColliders &kept = ShapedCollidersMet(store);
		CHECK(std::ranges::equal(kept.CompoundOwners(), owners));
		CHECK(std::ranges::equal(kept.Compounds(), compounds, {}, &Name::Text));
		uint64_t elements = 0;
		for (const auto &[id, wish] : wanted) {
			INFO("mesh " << id);
			const auto *held = kept.WishOf(id);
			REQUIRE(held != nullptr);
			CHECK(held->Owners == wish.Owners);
			CHECK(held->Resident == wish.Resident);
			CHECK(held->Shapes == wish.Shapes);
			CHECK(held->Hulls == wish.Hulls);
			CHECK(held->Compounds == wish.Compounds);
			CHECK(held->Elements == wish.Elements);
			elements += wish.Elements;
		}
		CHECK(kept.ResidentElements() == elements);
		for (const Entity mesh : meshes)
			CHECK((kept.WishOf(mesh.Id) != nullptr) == wanted.contains(mesh.Id));

		// What the bake leaves is what a bake of the whole world would.
		RefreshEditableMeshCollision(store);
		std::vector<EditableMeshCollision::Baked> rows;
		for (const auto &[id, wish] : wanted) {
			const auto *mesh = store.Alive(Entity{id}) ? store.Get<EditableMesh>(Entity{id}) : nullptr;
			if (wish.Shapes == 0 || mesh == nullptr || mesh->Indices.size() < 3) continue;
			rows.push_back({id, mesh->Revision});
			const auto *shapes = CollisionShapesOf(store);
			REQUIRE(shapes != nullptr);
			const auto *shape = shapes->FindMesh(EditableMeshContentName(store, Entity{id}));
			REQUIRE(shape != nullptr);
			CHECK(shape->Indices.size() == mesh->Indices.size());
			if (wish.Hulls != 0)
				CHECK(shapes->FindHull(EditableMeshContentName(store, Entity{id})) != nullptr);
		}
		const auto *ledger = store.Resource<EditableMeshCollision>();
		REQUIRE((ledger != nullptr || rows.empty()));
		if (ledger != nullptr) {
			CHECK(std::ranges::equal(ledger->Rows, rows, [](const auto &left, const auto &right) {
				return left.Instance == right.Instance && left.Revision == right.Revision;
			}));
			const auto *shapes = CollisionShapesOf(store);
			CHECK((shapes == nullptr ? 0 : shapes->Meshes.size()) == rows.size());
		}
		// Whoever looks again finds nothing to do.
		CHECK(RefreshEditableMeshCollision(store) == 0);
	}

	// A pyramid, or two corners of one that is not finished.
	void Shape(EditableMesh &mesh, bool whole, float height) {
		mesh.Positions = {{0, 0, 0}, {2, 0, 0}};
		mesh.Indices.clear();
		if (whole) {
			mesh.Positions.insert(mesh.Positions.end(), {{0, 0, 2}, {0, height, 0}});
			mesh.Indices = {0, 1, 2, 0, 3, 1, 0, 2, 3, 1, 3, 2};
		}
		mesh.Revision++;
	}

	TEST_CASE("the kept lists of shaped colliders are what a walk finds", "[scene][collision]") {
		RegisterSceneComponents();
		// Once in a world that marks writes and once in one that does not.
		for (const bool observed : {true, false}) {
			Store store("shaped");
			if (observed) {
				store.Observe<Collider>();
				store.Observe<EditableMesh>();
			}
			uint32_t drawn = 0;
			const auto below = [&](size_t count) { return Random::Bits(drawn++, 0x5AFE) % count; };
			std::vector<Entity> meshes;
			std::vector<Entity> parts;
			const auto mesh = [&] {
				EditableMesh made;
				Shape(made, below(4) != 0, 1.0f + float(below(3)));
				const Entity entity = store.Create();
				store.Set(entity, std::move(made));
				return entity;
			};
			for (int at = 0; at < 6; at++)
				meshes.push_back(mesh());
			const auto shape = [&] {
				constexpr std::array KINDS{
					ShapeKind::Box, ShapeKind::Mesh, ShapeKind::Mesh, ShapeKind::Hull, ShapeKind::Compound
				};
				Collider row;
				row.Shape = KINDS[below(KINDS.size())];
				const size_t named = below(meshes.size() + 2);
				row.Geometry = named < meshes.size()	? EditableMeshContentName(store, meshes[named])
							   : named == meshes.size() ? Name("rock.amesh")
														: Name();
				row.CanQuery = below(2) == 0;
				row.Trigger = below(3) == 0;
				row.TouchDisabled = below(2) == 0;
				return row;
			};
			const auto place = [&] { return Transform{CFrame(Vector3{float(below(60)), 0, 0})}; };
			const auto flip = [&]<typename T>(Entity part, T row) {
				if (store.Has<T>(part))
					store.Remove<T>(part);
				else
					store.Set(part, row);
			};
			for (int step = 0; step < 600; step++) {
				const size_t action = below(14);
				if (action < 3 || parts.empty()) {
					parts.push_back(store.Create());
					store.Set(parts.back(), place());
					store.Set(parts.back(), shape());
				} else if (action < 6) {
					const size_t at = below(meshes.size());
					if (action == 3) {
						store.Destroy(meshes[at]);
						meshes[at] = mesh();
					} else {
						Shape(*store.GetMutable<EditableMesh>(meshes[at]), below(4) != 0, 1.0f + float(step));
					}
				} else {
					const size_t at = below(parts.size());
					const Entity part = parts[at];
					if (action < 8) {
						store.Set(part, shape());
					} else if (action == 8) {
						flip(part, OutsideWorld{});
					} else if (action == 9) {
						flip(part, Motion{});
					} else if (action == 10) {
						flip(part, PhysicsRootMember{});
					} else if (action == 11) {
						store.Set(part, place());
					} else if (action == 12) {
						store.Remove<Collider>(part);
					} else {
						store.Destroy(part);
						parts.erase(parts.begin() + std::ptrdiff_t(at));
					}
				}
				// Looked at now and then, and the marks cleared at other times, so
				// some writes are cleared before anybody looked.
				if (below(5) == 0) store.ClearChanges();
				if (below(3) == 0) CheckAgainstWalk(store, meshes);
			}
			CHECK(parts.size() > 20);
			CHECK(CollisionShapesOf(store)->Meshes.size() > 1);
		}
	}

	TEST_CASE("a world of baked meshes that stand still has none to look at", "[scene][collision]") {
		RegisterSceneComponents();
		Store store("still");
		store.Observe<Collider>();
		store.Observe<EditableMesh>();
		std::vector<Entity> meshes;
		for (int at = 0; at < 300; at++) {
			const Entity entity = store.Create();
			EditableMesh made;
			Shape(made, true, 1.0f);
			store.Set(entity, std::move(made));
			store.Set(entity, Transform{});
			Collider row;
			row.Shape = ShapeKind::Mesh;
			row.Geometry = EditableMeshContentName(store, entity);
			store.Set(entity, row);
			meshes.push_back(entity);
		}
		CHECK(RefreshEditableMeshCollision(store) == 300);
		CHECK(ShapedCollidersMet(store).Unsettled().empty());
		// What is cleared is listed once more, and found done.
		store.ClearChanges();
		CHECK(RefreshEditableMeshCollision(store) == 0);
		CHECK(ShapedCollidersMet(store).Unsettled().empty());

		// A part that moves changes nothing about the mesh it wears.
		store.GetMutable<Transform>(meshes[7])->Frame.Position.X = 3.0f;
		CHECK(ShapedCollidersMet(store).Unsettled().empty());

		// One that is written is the only one looked at, and so is one whose
		// shape somebody else took away.
		Shape(*store.GetMutable<EditableMesh>(meshes[7]), true, 2.0f);
		CHECK(std::ranges::equal(ShapedCollidersMet(store).Unsettled(), std::array{meshes[7].Id}));
		CHECK(RefreshEditableMeshCollision(store) == 1);
		store.ResourceMutable<CollisionShapes>()->Forget(EditableMeshContentName(store, meshes[9]));
		CHECK(std::ranges::equal(ShapedCollidersMet(store).Unsettled(), std::array{meshes[9].Id}));
		CHECK(RefreshEditableMeshCollision(store) == 1);

		// One put off stays listed, and stays as it was.
		Shape(*store.GetMutable<EditableMesh>(meshes[4]), true, 3.0f);
		const std::array later{meshes[4].Id};
		CHECK(RefreshEditableMeshCollision(store, later) == 0);
		CHECK(std::ranges::equal(ShapedCollidersMet(store).Unsettled(), later));
		store.ClearChanges();
		CHECK(RefreshEditableMeshCollision(store) == 1);
		CHECK(ShapedCollidersMet(store).Unsettled().empty());
	}
}

// The kept lists of mesh-shaped colliders, against a walk of the whole world.

#include <engine/core/Random.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/ShapedColliders.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.scene.shapedcolliders");

namespace {
	using engine::core::Name;
	using engine::core::Random;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using namespace engine::scene;

	void CheckAgainstWalk(Store &store) {
		std::vector<Entity> editable;
		std::set<std::string_view> compounds;
		std::vector<Entity> owners;
		store.Query<const Collider>().Without<OutsideWorld>().Each([&](Entity entity, const Collider &row) {
			if (!row.Geometry.IsValid()) return;
			const bool shaped = row.Shape == ShapeKind::Mesh || row.Shape == ShapeKind::Hull ||
								row.Shape == ShapeKind::Compound;
			if (shaped && row.Geometry.Text().starts_with("editable-mesh://")) editable.push_back(entity);
			if (row.Shape != ShapeKind::Compound) return;
			compounds.insert(row.Geometry.Text());
			owners.push_back(entity);
		});
		std::ranges::sort(editable, {}, &Entity::Id);
		std::ranges::sort(owners, {}, &Entity::Id);
		const ShapedColliders &kept = ShapedCollidersOf(store);
		CHECK(std::ranges::equal(kept.Editable(), editable));
		CHECK(std::ranges::equal(kept.CompoundOwners(), owners));
		CHECK(std::ranges::equal(kept.Compounds(), compounds, {}, &Name::Text));
	}

	TEST_CASE("the kept lists of shaped colliders are what a walk finds", "[scene][collision]") {
		RegisterSceneComponents();
		const std::array geometries{
			Name(),
			Name("editable-mesh://7"),
			Name("editable-mesh://12"),
			Name("rock.amesh"),
			Name("tree.amesh")
		};
		const std::array shapes{ShapeKind::Box, ShapeKind::Mesh, ShapeKind::Hull, ShapeKind::Compound};
		// Once in a world that marks collider writes and once in one that does not.
		for (const bool observed : {true, false}) {
			Store store("shaped");
			if (observed) store.Observe<Collider>();
			uint32_t drawn = 0;
			const auto below = [&](size_t count) { return Random::Bits(drawn++, 0x5AFE) % count; };
			std::vector<Entity> parts;
			const auto shape = [&] {
				Collider row;
				row.Shape = shapes[below(4)];
				row.Geometry = geometries[below(5)];
				return row;
			};
			for (int step = 0; step < 400; step++) {
				const size_t action = below(10);
				if (action < 3 || parts.empty()) {
					parts.push_back(store.Create());
					store.Set(parts.back(), shape());
				} else {
					const size_t at = below(parts.size());
					const Entity part = parts[at];
					if (action < 6) {
						store.Set(part, shape());
					} else if (action == 6 && store.Has<OutsideWorld>(part)) {
						store.Remove<OutsideWorld>(part);
					} else if (action == 6) {
						store.Set(part, OutsideWorld{});
					} else if (action == 7) {
						store.Remove<Collider>(part);
					} else if (action == 8) {
						store.Destroy(part);
						parts.erase(parts.begin() + std::ptrdiff_t(at));
					}
				}
				// Looked at now and then, and the marks cleared at other times, so
				// some writes are cleared before anybody looked.
				if (below(5) == 0) store.ClearChanges();
				if (below(3) == 0) CheckAgainstWalk(store);
			}
			CHECK(ShapedCollidersOf(store).Editable().size() > 10);
			CHECK(ShapedCollidersOf(store).Compounds().size() == 4);
		}
	}
}

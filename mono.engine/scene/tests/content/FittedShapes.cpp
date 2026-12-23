// Baked shapes placed as their parts draw them: which colliders get a copy, when
// it is made again, and who shares it.

#include <engine/core/Random.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

TEST_SUITE_ID("engine.scene.fittedshapes")
TEST_DEPENDS("engine.scene.compoundshapes")
TEST_DEPENDS("engine.scene.shapedcolliders")

namespace {
	using engine::core::AABB;
	using engine::core::Name;
	using engine::core::Random;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::MembershipJournal;
	using engine::ecs::Store;
	using namespace engine::scene;

	constexpr std::array<uint32_t, 36> SIDES{0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
											 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5};

	std::vector<Vector3> Corners(const Vector3 &low, const Vector3 &high) {
		std::vector<Vector3> corners;
		for (int corner = 0; corner < 8; corner++)
			corners.push_back({
				(corner & 1) != 0 ? high.X : low.X,
				(corner & 2) != 0 ? high.Y : low.Y,
				(corner & 4) != 0 ? high.Z : low.Z,
			});
		return corners;
	}

	void Watch(Store &store) {
		store.Observe<Collider>();
		store.Observe<Visual>();
		store.Observe<Bounds>();
		store.Observe<EditableMesh>();
		store.Observe<EditableMeshFit>();
	}

	Entity Draw(Store &store, Name mesh, Name geometry, ShapeKind kind, const Vector3 &size) {
		const Entity part = store.Create();
		Visual visual;
		visual.Mesh = mesh;
		store.Set(part, visual);
		store.Set(part, Bounds{size * 0.5f});
		Collider collider;
		collider.Shape = kind;
		collider.Geometry = geometry;
		collider.Extent = size * 0.5f;
		store.Set(part, collider);
		return part;
	}

	// The box of the geometry a collider has now.
	AABB BoxOf(const Store &store, Entity part) {
		const ColliderGeometry held = ColliderShapes(store).Of(part, *store.Get<Collider>(part));
		if (held.Hull != nullptr) return held.Hull->Bounds;
		if (held.Mesh != nullptr) return held.Mesh->Bounds;
		if (held.Compound != nullptr) return held.Compound->Bounds;
		return {};
	}

	bool Near(const AABB &box, const Vector3 &low, const Vector3 &high) {
		return (box.Minimum - low).Magnitude() < 1e-3f && (box.Maximum - high).Magnitude() < 1e-3f;
	}

	bool Fills(const Store &store, Entity part) {
		const Vector3 half = store.Get<Bounds>(part)->HalfExtent;
		return Near(BoxOf(store, part), half * -1.0f, half);
	}
}

TEST_CASE("a baked shape is placed as its part draws its mesh", "[scene][collision]") {
	RegisterSceneComponents();
	// A world that marks writes and one that does not: the second reads every
	// collider each time and has to answer the same.
	for (const bool observed : {true, false}) {
		CAPTURE(observed);
		Store store("fitted");
		if (observed) Watch(store);
		CollisionShapes shapes;
		const Vector3 low{2, 0, -1}, high{6, 1, 1};
		BakeCollisionShapes(shapes, Name("crate"), Corners(low, high), SIDES);
		// Half the crate, authored over it.
		BakeCollisionShapes(shapes, Name("simple"), Corners(low, {4, 1, 1}), SIDES);
		BakeCollisionShapes(shapes, Name("middle"), Corners({-2, -1, -1}, {2, 1, 1}), SIDES);
		store.SetResource(shapes);

		const Vector3 size{8, 3, 1};
		const Name crate("crate"), simple("simple"), middle("middle");
		std::vector<Entity> parts;
		for (const ShapeKind kind : {ShapeKind::Hull, ShapeKind::Mesh, ShapeKind::Compound})
			parts.push_back(Draw(store, crate, crate, kind, size));
		const Entity twin = Draw(store, crate, crate, ShapeKind::Mesh, size);
		const Entity natural = Draw(store, middle, middle, ShapeKind::Mesh, {4, 2, 2});
		const Entity simpler = Draw(store, crate, simple, ShapeKind::Hull, size);
		const Entity blank = Draw(store, Name{}, crate, ShapeKind::Hull, size);
		const Entity unknown = Draw(store, Name("not here"), crate, ShapeKind::Hull, size);
		RefreshCompoundShapes(store);
		CHECK(RefreshFittedShapes(store).Moved().size() == 5);

		for (const Entity part : parts)
			CHECK(Fills(store, part));
		// The simple mesh keeps its place over the drawn one: its left half.
		CHECK(Near(BoxOf(store, simpler), {-4, -1.5f, -0.5f}, {0, 1.5f, 0.5f}));
		// Nothing drawn to follow, or nothing known of it.
		CHECK(Near(BoxOf(store, blank), low, high));
		CHECK(Near(BoxOf(store, unknown), low, high));

		// One copy for two parts alike, and none for a part of the mesh's own size.
		const auto meshOf = [&](Entity part) {
			return ColliderShapes(store).Of(part, *store.Get<Collider>(part)).Mesh;
		};
		CHECK(meshOf(parts[1]) == meshOf(twin));
		CHECK(meshOf(natural) == CollisionShapesOf(store)->FindMesh(middle));
		CHECK(RefreshFittedShapes(store).CopyCount() == 4);
		CHECK(RefreshFittedShapes(store).Moved().empty());

		// Resized, and drawn as another mesh.
		store.ClearChanges();
		store.Set(parts[0], Bounds{{1, 1, 1}});
		Visual other;
		other.Mesh = middle;
		store.Set(simpler, other);
		CHECK(RefreshFittedShapes(store).Moved().size() == 2);
		CHECK(Fills(store, parts[0]));
		CHECK(Near(BoxOf(store, simpler), {4, 0, -0.5f}, {8, 1.5f, 0.5f}));

		// The mesh arrives again with another shape: everyone who draws it or
		// collides as it follows, and the one whose mesh was missing too.
		store.ClearChanges();
		BakeCollisionShapes(
			*store.ResourceMutable<CollisionShapes>(), crate, Corners({0, 0, 0}, {1, 1, 1}), SIDES
		);
		BakeCollisionShapes(
			*store.ResourceMutable<CollisionShapes>(), Name("not here"), Corners({0, 0, 0}, {2, 2, 2}), SIDES
		);
		RefreshCompoundShapes(store);
		RefreshFittedShapes(store);
		for (const Entity part : parts)
			CHECK(Fills(store, part));
		CHECK(Near(BoxOf(store, unknown), {-4, -1.5f, -0.5f}, {0, 0, 0}));

		// A whole new table, as a host that installs its content again writes.
		store.SetResource(shapes);
		RefreshCompoundShapes(store);
		RefreshFittedShapes(store);
		for (const Entity part : parts)
			CHECK(Fills(store, part));

		// Out of the world, back in, another kind, and gone.
		store.Set(twin, OutsideWorld{});
		RefreshFittedShapes(store);
		CHECK(Near(BoxOf(store, twin), low, high));
		store.Remove<OutsideWorld>(twin);
		Collider hull = *store.Get<Collider>(parts[1]);
		hull.Shape = ShapeKind::Hull;
		store.Set(parts[1], hull);
		RefreshFittedShapes(store);
		CHECK(Fills(store, twin));
		CHECK(Fills(store, parts[1]));
		for (const Entity part : {parts[0], parts[1], parts[2], twin, natural, simpler, blank, unknown})
			store.Destroy(part);
		RefreshFittedShapes(store);
		CHECK(RefreshFittedShapes(store).CopyCount() == 0);
	}
}

TEST_CASE("a script's mesh is fitted by the box it is drawn by", "[scene][collision]") {
	RegisterSceneComponents();
	Store store("fitted.editable");
	Watch(store);
	const Entity mesh = store.CreateInstance(EditableMeshClass(), "Mesh");
	for (const Vector3 &corner : Corners({10, 0, 0}, {12, 1, 4}))
		(void)AddVertex(store, mesh, corner);
	for (size_t at = 0; at < SIDES.size(); at += 3)
		(void)AddTriangle(store, mesh, SIDES[at], SIDES[at + 1], SIDES[at + 2]);
	const Name name = EditableMeshContentName(store, mesh);
	const Entity part = Draw(store, name, name, ShapeKind::Mesh, {6, 6, 6});
	const auto refresh = [&] {
		RefreshEditableMeshCollision(store);
		RefreshFittedShapes(store);
	};
	refresh();
	CHECK(Fills(store, part));

	// A vertex no triangle uses still widens the drawn box: 2 of 4 metres are
	// then the crate, on the left.
	store.ClearChanges();
	(void)AddVertex(store, mesh, {14, 0, 0});
	refresh();
	CHECK(Near(BoxOf(store, part), {-3, -3, -3}, {0, 3, 3}));

	// A box the mesh names wins, and taking it away gives the measured one back
	// though the mesh itself was not written.
	store.ClearChanges();
	store.Set(mesh, EditableMeshFit{{10, 0, 0}, {12, 1, 4}});
	refresh();
	CHECK(Fills(store, part));
	store.ClearChanges();
	store.Remove<EditableMeshFit>(mesh);
	refresh();
	CHECK(Near(BoxOf(store, part), {-3, -3, -3}, {0, 3, 3}));

	store.Destroy(mesh);
	refresh();
	CHECK(ColliderShapes(store).Of(part, *store.Get<Collider>(part)).Mesh == nullptr);
}

TEST_CASE("fitting more shapes than a tick has room for takes turns", "[scene][collision]") {
	RegisterSceneComponents();
	Store store("fitted.turns");
	Watch(store);
	CollisionShapes shapes;
	BakeCollisionShapes(shapes, Name("crate"), Corners({0, 0, 0}, {1, 1, 1}), SIDES);
	store.SetResource(shapes);
	std::vector<Entity> parts;
	for (int at = 0; at < 12; at++)
		parts.push_back(
			Draw(store, Name("crate"), Name("crate"), ShapeKind::Mesh, Vector3{2, 2, 2} * float(at + 1))
		);
	// Room for one shape a call. The rest are their bounds meanwhile and not the
	// shape in the wrong place.
	const auto fitted = [&] {
		return std::ranges::count_if(parts, [&](Entity part) { return Fills(store, part); });
	};
	RefreshFittedShapes(store, 1);
	CHECK(fitted() == 1);
	CHECK(ColliderShapes(store).Of(parts.back(), *store.Get<Collider>(parts.back())).Mesh == nullptr);
	for (int call = 2; call <= 12; call++) {
		store.ClearChanges();
		// The first part never stops asking and may not starve the others.
		store.Set(parts[0], Bounds{Vector3{1, 1, 1} * (1.0f + 0.1f * float(call))});
		RefreshFittedShapes(store, 1);
	}
	CHECK(fitted() >= 11);
	RefreshFittedShapes(store);
	CHECK(fitted() == 12);
}

TEST_CASE("what changed gives the copies a fresh look gives", "[scene][collision]") {
	RegisterSceneComponents();
	Store store("fitted.random");
	Watch(store);
	const std::array names{Name("a"), Name("b"), Name("c"), Name{}};
	const std::array kinds{ShapeKind::Box, ShapeKind::Hull, ShapeKind::Mesh, ShapeKind::Compound};
	store.SetResource(CollisionShapes{});
	uint32_t drawn = 0;
	const auto below = [&](size_t count) { return Random::Bits(drawn++, 0xF17) % count; };
	const auto some = [&] { return 1.0f + float(below(4)); };
	const auto bake = [&] {
		const Vector3 low{some(), some(), some()};
		BakeCollisionShapes(
			*store.ResourceMutable<CollisionShapes>(),
			names[below(3)],
			Corners(low, low + Vector3{some(), some(), some()}),
			SIDES
		);
	};
	std::vector<Entity> parts;
	for (int step = 0; step < 500; step++) {
		const size_t action = below(12);
		if (action < 3 || parts.empty()) {
			parts.push_back(Draw(store, names[below(4)], names[below(4)], kinds[below(4)], {some(), 2, 2}));
		} else {
			const size_t at = below(parts.size());
			const Entity part = parts[at];
			if (action < 5) {
				store.Set(part, Bounds{{some(), some(), some()}});
			} else if (action == 5) {
				Visual visual;
				visual.Mesh = names[below(4)];
				store.Set(part, visual);
			} else if (action == 6) {
				Collider collider = *store.Get<Collider>(part);
				collider.Shape = kinds[below(4)];
				collider.Geometry = names[below(4)];
				store.Set(part, collider);
			} else if (action == 7) {
				if (store.Has<OutsideWorld>(part))
					store.Remove<OutsideWorld>(part);
				else
					store.Set(part, OutsideWorld{});
			} else if (action == 8) {
				store.Destroy(part);
				parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(at));
			} else if (action == 9) {
				bake();
			} else if (action == 10) {
				store.ResourceMutable<CollisionShapes>()->Forget(names[below(3)]);
			} else {
				store.ClearChanges();
			}
		}
		if (below(3) != 0) continue;
		RefreshCompoundShapes(store);
		RefreshFittedShapes(store);
		const auto boxes = [&] {
			std::vector<AABB> held;
			for (const Entity part : parts)
				held.push_back(BoxOf(store, part));
			return held;
		};
		const std::vector<AABB> kept = boxes();
		// The kept copies and their place in the journal are put back afterwards.
		const FittedShapes held = *store.Resource<FittedShapes>();
		const MembershipJournal journal = *store.Resource<MembershipJournal>();
		store.ResourceMutable<MembershipJournal>()->Readers.clear();
		store.SetResource(FittedShapes{});
		RefreshFittedShapes(store);
		const std::vector<AABB> whole = boxes();
		store.SetResource(held);
		store.SetResource(journal);
		REQUIRE(kept.size() == whole.size());
		for (size_t at = 0; at < kept.size(); at++)
			CHECK((kept[at].Minimum == whole[at].Minimum && kept[at].Maximum == whole[at].Maximum));
	}
}

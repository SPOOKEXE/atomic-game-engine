// What is hit is what is seen: a part that names baked geometry is asked with
// rays, volumes and falling bodies, and the answer is the drawn triangles'.
//
// `scene::RaycastSurface` meets the drawn mesh and knows no collider, so it is
// what every ray here is compared with.

#include "../../../../mono.engine/collision/tests/fixtures/ConcaveMeshes.hpp"

#include <engine/core/Random.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

TEST_SUITE_ID("engine.physics.fittedcollision")
TEST_DEPENDS("engine.scene.fittedshapes")
TEST_DEPENDS("engine.physics.bakedshapes")

using namespace engine;
using namespace engine::physics;

namespace {
	using core::Vector3;

	constexpr double TICK = 1.0 / 60.0;

	// A world that ticks as a host's does.
	struct Range {
		ecs::Store Store{"physics.fitted"};
		ecs::Scheduler Systems;

		Range() {
			scene::RegisterSceneComponents();
			PreparePhysicsWorld(Store);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Systems);
			RegisterPhysicsSystems(Systems);
			Store.SetResource(scene::CollisionShapes{});
		}
		void Tick() {
			// The frame boundary a host draws.
			Store.ClearChanges();
			Store.AdvanceTick(static_cast<float>(TICK));
			Systems.Tick(Store, TICK);
		}
		void Bake(core::Name name, const concave_fixture::Mesh &mesh) {
			scene::BakeCollisionShapes(
				*Store.ResourceMutable<scene::CollisionShapes>(), name, mesh.Vertices, mesh.Indices
			);
		}
		ecs::Entity
		Part(core::Name mesh, scene::ShapeKind kind, const core::CFrame &frame, const Vector3 &size) {
			const ecs::Entity part = Store.Create();
			Store.Set(part, scene::Transform{frame});
			scene::Visual visual;
			visual.Mesh = mesh;
			Store.Set(part, visual);
			scene::Collider collider;
			collider.Shape = kind;
			collider.Geometry = mesh;
			Store.Set(part, collider);
			Resize(part, size);
			return part;
		}
		void Resize(ecs::Entity part, const Vector3 &size) {
			Store.Set(part, scene::Bounds{size * 0.5f});
			scene::Collider collider = *Store.Get<scene::Collider>(part);
			collider.Extent = size * 0.5f;
			Store.Set(part, collider);
		}
		// Rays from all round at the part's box. Each has to end where the drawn
		// surface is, or miss where nothing is drawn.
		//
		// @return How many met it.
		size_t Compare(ecs::Entity part, uint32_t salt) {
			const core::CFrame frame = Store.Get<scene::Transform>(part)->Frame;
			const Vector3 half = Store.Get<scene::Bounds>(part)->HalfExtent;
			size_t met = 0, wrong = 0;
			float worst = 0.0f;
			for (uint32_t draw = 0; draw < 300; draw++) {
				const auto unit = [&](uint32_t axis) {
					return core::Random::Range(draw * 6 + axis, salt, -1.0f, 1.0f);
				};
				const Vector3 from =
					Vector3{unit(0), unit(1), unit(2)}.Unit() * (half.Magnitude() * 2.0f + 5.0f);
				const Vector3 to = half * Vector3{unit(3), unit(4), unit(5)};
				const core::Ray ray{
					frame.PointToWorldSpace(from), frame.VectorToWorldSpace((to - from).Unit())
				};
				const auto drawn = scene::RaycastSurface(Store, ray, 1000.0f, part);
				const auto solid = Raycast(Store, ray, 1000.0f);
				if (drawn) met++;
				if (drawn.has_value() != solid.has_value()) {
					wrong++;
					continue;
				}
				if (drawn) worst = std::max(worst, std::abs(drawn->Distance - solid->Distance));
			}
			// A ray along a silhouette may fall either side by rounding.
			CHECK(wrong <= 2);
			CHECK(worst < 0.01f);
			return met;
		}
	};

	// A ring lying well away from the origin of the space it was modelled in.
	concave_fixture::Mesh FarRing() {
		concave_fixture::Mesh mesh;
		mesh.Append(concave_fixture::Torus(1.0f, 0.35f, 32, 12), {20.0f, 3.0f, -9.0f});
		return mesh;
	}
}

TEST_CASE("a ray meets a mesh collider where the mesh is drawn", "[physics][fitted]") {
	Range range;
	const core::Name ring("ring");
	range.Bake(ring, FarRing());
	const core::CFrame turned = core::CFrame{Vector3{5, 30, -4}} * core::CFrame::Angles(0.4f, 1.1f, -0.7f);
	const ecs::Entity part = range.Part(ring, scene::ShapeKind::Mesh, turned, {6, 2, 9});
	range.Tick();
	CHECK(range.Compare(part, 1) > 100);

	// Every way the picture changes: size, place, mesh, and the mesh's own shape.
	range.Resize(part, {1, 4, 3});
	range.Tick();
	CHECK(range.Compare(part, 2) > 100);
	range.Store.Set(part, scene::Transform{core::CFrame{Vector3{-40, 2, 11}}});
	range.Tick();
	CHECK(range.Compare(part, 3) > 100);
	concave_fixture::Mesh box;
	box.Append(concave_fixture::Box({1, 2, 3}), {0, 50, 0});
	range.Bake(ring, box);
	range.Tick();
	CHECK(range.Compare(part, 4) > 200);

	// A script's mesh, drawn and hit by the same box, and one so large that it is
	// hit through cells.
	for (const uint32_t around : {24u, 400u}) {
		CAPTURE(around);
		concave_fixture::Mesh made;
		made.Append(concave_fixture::Torus(1.0f, 0.3f, around, 16), {-8, 1, 2});
		scene::EditableMesh mesh;
		mesh.Positions = made.Vertices;
		mesh.Indices = made.Indices;
		mesh.Revision = 1;
		const ecs::Entity source = range.Store.Create();
		range.Store.Set(source, mesh);
		const core::Name name = scene::EditableMeshContentName(range.Store, source);
		const ecs::Entity scripted =
			range.Part(name, scene::ShapeKind::Mesh, core::CFrame{Vector3{100, 0, 0}} * turned, {3, 5, 2});
		range.Tick();
		CHECK(range.Compare(scripted, 5) > 100);
		CHECK((range.Store.Query<const scene::SplitCollisionCell>().Count() != 0) == (around == 400));
		range.Resize(scripted, {900, 300, 500});
		range.Tick();
		CHECK(range.Compare(scripted, 6) > 100);
		range.Store.Destroy(scripted);
		range.Tick();
	}
}

TEST_CASE("a hull and a compound are where the mesh is drawn", "[physics][fitted]") {
	Range range;
	const core::Name crate("crate"), ring("ring");
	concave_fixture::Mesh box;
	box.Append(concave_fixture::Box({1, 1, 1}), {0, 7, 30});
	range.Bake(crate, box);
	range.Bake(ring, FarRing());

	// A box is its own hull and its own compound, so both are exact.
	const ecs::Entity hull =
		range.Part(crate, scene::ShapeKind::Hull, core::CFrame{Vector3{0, 5, 0}}, {4, 1, 2});
	const ecs::Entity compound =
		range.Part(crate, scene::ShapeKind::Compound, core::CFrame{Vector3{50, 5, 0}}, {2, 6, 1});
	const ecs::Entity hollow =
		range.Part(ring, scene::ShapeKind::Compound, core::CFrame{Vector3{0, 5, 60}}, {10, 2, 10});
	range.Tick();
	CHECK(range.Compare(hull, 7) > 200);
	CHECK(range.Compare(compound, 8) > 200);

	// Through the hole of the ring, and onto its rim.
	CHECK_FALSE(Raycast(range.Store, {{0, 20, 60}, {0, -1, 0}}, 100));
	const auto rim = Raycast(range.Store, {{3.7f, 20, 60}, {0, -1, 0}}, 100);
	REQUIRE(rim);
	CHECK(rim->Owner == hollow);

	// A question asked with a part's own shape asks with it as it is drawn.
	std::array<ecs::Entity, 4> found;
	const ecs::Entity probe = range.Store.Create();
	scene::Collider small;
	small.Extent = {0.1f, 0.1f, 0.1f};
	range.Store.Set(probe, small);
	range.Store.Set(probe, scene::Transform{core::CFrame{Vector3{1.8f, 5, 0}}});
	range.Tick();
	const scene::Collider asked = *range.Store.Get<scene::Collider>(hull);
	const std::array itself{hull};
	PhysicsQueryParams params;
	params.Ignore = itself;
	const core::CFrame here{Vector3{0, 5, 0}};
	CHECK(OverlapShape(range.Store, asked, here, params, found, hull).Written == 1);
	CHECK(found[0] == probe);
	const auto cast =
		ShapeCast(range.Store, asked, here * core::CFrame{Vector3{0, 4, 0}}, {0, -9, 0}, params, hull);
	REQUIRE(cast);
	CHECK(cast->Distance == Catch::Approx(3.4f).margin(0.01));
	const auto near = ClosestPointOn(range.Store, hull, {0, 9, 0});
	REQUIRE(near);
	CHECK(near->SignedDistance == Catch::Approx(3.5f).margin(1e-3));

	// The weight is that of the size, and so is the balance.
	const scene::ColliderShapes shapes(range.Store);
	const scene::Collider tall = *range.Store.Get<scene::Collider>(compound);
	CHECK(scene::VolumeOf(tall, shapes, compound) == Catch::Approx(12.0f).epsilon(1e-3));
	CHECK(shapes.Of(compound, tall).Compound->Mass.Centre.Magnitude() < 1e-3f);
}

TEST_CASE("bodies rest on what is drawn and fall as what is drawn", "[physics][fitted]") {
	// The same scene twice: once with meshes modelled where and as large as they
	// are drawn, which need no fit, and once with them modelled elsewhere at
	// another size. Both have to move alike.
	struct Scene {
		Range World;
		ecs::Entity Floor;
		std::vector<ecs::Entity> Crates;
		bool Away = false;

		// A box of this size centred on the part, as this scene models it.
		void Model(core::Name name, const Vector3 &half, const Vector3 &shrink, const Vector3 &offset) {
			concave_fixture::Mesh mesh;
			const Vector3 made =
				Away ? Vector3{half.X / shrink.X, half.Y / shrink.Y, half.Z / shrink.Z} : half;
			mesh.Append(concave_fixture::Box(made), Away ? offset : Vector3{});
			World.Bake(name, mesh);
		}
		explicit Scene(bool away) : Away(away) {
			const core::Name slab("slab"), crate("crate");
			Model(slab, {20, 1, 20}, {20, 2, 5}, {0, 40, 0});
			Model(crate, {1, 0.5f, 1.5f}, {4, 1, 3}, {9, 0, 0});
			Floor = World.Part(slab, scene::ShapeKind::Mesh, core::CFrame{Vector3{0, -1, 0}}, {40, 2, 40});
			for (const scene::ShapeKind kind : {scene::ShapeKind::Hull, scene::ShapeKind::Compound}) {
				const ecs::Entity part = World.Part(
					crate, kind, core::CFrame{Vector3{float(Crates.size()) * 6.0f - 3.0f, 2.0f, 0}}, {2, 1, 3}
				);
				World.Store.Set(part, scene::RigidBody{});
				World.Store.Set(part, scene::Motion{});
				World.Store.Set(part, scene::Simulated{});
				Crates.push_back(part);
			}
		}
	};
	Scene plain(false), fitted(true);
	const auto settle = [&](float height) {
		float apart = 0.0f;
		for (int tick = 0; tick < 240; tick++) {
			plain.World.Tick();
			fitted.World.Tick();
			for (size_t at = 0; at < plain.Crates.size(); at++)
				apart = std::max(
					apart,
					(plain.World.Store.Get<scene::Transform>(plain.Crates[at])->Frame.Position -
					 fitted.World.Store.Get<scene::Transform>(fitted.Crates[at])->Frame.Position)
						.Magnitude()
				);
		}
		CHECK(apart < 0.01f);
		for (const ecs::Entity part : fitted.Crates)
			CHECK(
				fitted.World.Store.Get<scene::Transform>(part)->Frame.Position.Y ==
				Catch::Approx(height).margin(0.1)
			);
	};
	CHECK(plain.World.Store.Resource<scene::FittedShapes>() == nullptr);
	settle(0.5f);
	CHECK(plain.World.Store.Resource<scene::FittedShapes>()->CopyCount() == 0);
	CHECK(fitted.World.Store.Resource<scene::FittedShapes>()->CopyCount() == 3);

	// The floor made thinner under them. In the fitted scene nothing is written
	// but its size, and they come down with the picture.
	plain.Model(core::Name("slab"), {20, 0.5f, 20}, {1, 1, 1}, {});
	plain.World.Resize(plain.Floor, {40, 1, 40});
	fitted.World.Resize(fitted.Floor, {40, 1, 40});
	settle(0.0f);
}

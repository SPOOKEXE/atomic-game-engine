// The inertia block as motion: WorldInertia 0 carries a point exactly with
// its frame over any split of the step, speed limits carry only the excess, a
// jump past TeleportDistance or TeleportRotation is a teleport, a carried turn
// pulls outward by its spin squared, and a particle's speed is clamped. The
// DeformColliders a deformable meets are its group's in its own model, and a
// point's depth in each shape is measured from its surface.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/InertiaShaping.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>

TEST_SUITE_ID("engine.scene.inertiashaping")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Vector3;

namespace {
	float Distance(const Vector3 &a, const Vector3 &b) {
		return (a - b).Magnitude();
	}

	const CFrame LAST = CFrame(Vector3(1, 2, 3));
	const CFrame NOW =
		CFrame(Vector3(1.5f, 2, 2.6f)) * CFrame(Vector3(), glm::angleAxis(0.3f, glm::vec3(0, 1, 0)));
}

TEST_CASE("WorldInertia 0 carries a point with its frame over any split of the step", "[deform]") {
	scene::DeformInertia inertia;
	inertia.WorldInertia = 0.0f;
	const scene::InertiaMotion motion = scene::ShapeInertia(inertia, LAST, NOW, 1.0f / 60.0f);
	REQUIRE_FALSE(motion.Teleported);
	CHECK(scene::Carries(motion));
	const Vector3 point(3, 0, -1);
	Vector3 split = point;
	for (int k = 0; k < 7; ++k)
		split = scene::CarryPoint(motion, split, float(k) / 7.0f, float(k + 1) / 7.0f);
	const Vector3 fixed = NOW.PointToWorldSpace(LAST.PointToObjectSpace(point));
	CHECK(Distance(split, fixed) < 1e-5f);
	CHECK(Distance(scene::CarryPoint(motion, point, 0.0f, 1.0f), fixed) < 1e-5f);
}

TEST_CASE(
	"speed limits carry only the motion past them, and WorldInertia 1 carries nothing more", "[deform]"
) {
	const float dt = 0.1f;
	scene::DeformInertia inertia;
	inertia.WorldSpeedLimit = 2.0f;
	inertia.WorldRotationLimit = 90.0f;
	// 10 studs a second along X and 3 radians a second about Y.
	const CFrame now = CFrame(Vector3(1, 0, 0)) * CFrame(Vector3(), glm::angleAxis(0.3f, glm::vec3(0, 1, 0)));
	const scene::InertiaMotion motion = scene::ShapeInertia(inertia, CFrame(), now, dt);
	CHECK(motion.CarriedTranslation.X == Approx(1.0f - 2.0f * dt).margin(1e-5));
	CHECK(motion.CarriedAngle == Approx(0.3f - 90.0f * 3.14159265f / 180.0f * dt).margin(1e-5));
	CHECK(motion.Axis.Y == Approx(1.0f).margin(1e-5));
	inertia.WorldSpeedLimit = inertia.WorldRotationLimit = 0.0f;
	CHECK_FALSE(scene::Carries(scene::ShapeInertia(inertia, CFrame(), now, dt)));
}

TEST_CASE("a jump past TeleportDistance or TeleportRotation is a teleport", "[deform]") {
	scene::DeformInertia inertia;
	inertia.TeleportDistance = 1.0f;
	inertia.TeleportRotation = 30.0f;
	CHECK_FALSE(scene::ShapeInertia(inertia, LAST, NOW, 1.0f / 60.0f).Teleported);
	CHECK(scene::ShapeInertia(inertia, LAST, CFrame(Vector3(5, 2, 3)), 1.0f / 60.0f).Teleported);
	const CFrame turned = LAST * CFrame(Vector3(), glm::angleAxis(0.6f, glm::vec3(1, 0, 0)));
	const scene::InertiaMotion motion = scene::ShapeInertia(inertia, LAST, turned, 1.0f / 60.0f);
	CHECK(motion.Teleported);
	const Vector3 point(0, 5, 0);
	CHECK(
		Distance(
			motion.Delta.PointToWorldSpace(point), turned.PointToWorldSpace(LAST.PointToObjectSpace(point))
		) < 1e-5f
	);
}

TEST_CASE("a carried turn pulls outward by its spin squared, and a particle's speed is clamped", "[deform]") {
	scene::DeformInertia inertia;
	inertia.WorldInertia = 0.0f;
	inertia.CentrifugalScale = 1.0f;
	const float dt = 0.1f;
	const CFrame now = CFrame(Vector3(), glm::angleAxis(0.4f, glm::vec3(0, 1, 0)));
	const scene::InertiaMotion motion = scene::ShapeInertia(inertia, CFrame(), now, dt);
	const Vector3 pull = scene::CentrifugalAt(motion, Vector3(2, 7, 0), 0.5f);
	CHECK(pull.X == Approx(2.0f * 4.0f * 4.0f).margin(1e-3));
	CHECK(std::abs(pull.Y) < 1e-3f);
	CHECK(std::abs(pull.Z) < 1e-3f);

	Vector3 previous(0, 0, 0);
	scene::LimitParticleSpeed(Vector3(1, 0, 0), previous, 5.0f, 0.1f);
	CHECK(previous.X == Approx(0.5f));
	scene::LimitParticleSpeed(Vector3(1, 0, 0), previous, 0.0f, 0.1f);
	CHECK(previous.X == Approx(0.5f));
}

TEST_CASE("a deformable meets its group's DeformColliders in its own model, each at its depth", "[deform]") {
	scene::RegisterSceneClasses();
	ecs::Store store("colliders");
	const ecs::Entity root = store.CreateInstance(ecs::Classes::Find(core::Name("Folder")));
	ecs::Entity models[2];
	for (ecs::Entity &model : models) {
		model = store.CreateInstance(ecs::Classes::Find(core::Name("Model")));
		store.SetParent(model, root);
	}
	const ecs::Entity owner = store.CreateInstance(scene::PartClass());
	store.SetParent(owner, models[0]);
	auto place = [&](ecs::Entity model, const char *group, scene::DeformColliderShape shape) {
		const ecs::Entity holder = store.CreateInstance(scene::PartClass());
		store.SetParent(holder, model);
		store.GetMutable<scene::Transform>(holder)->Frame = CFrame(Vector3(0, 10, 0));
		const ecs::Entity collider = store.CreateInstance(scene::DeformColliderClass());
		auto *row = store.GetMutable<scene::DeformCollider>(collider);
		row->Group = core::Name(group);
		row->Shape = shape;
		row->Radius = 1.0f;
		row->Length = 2.0f;
		row->Size = Vector3(2, 4, 6);
		store.SetParent(collider, holder);
		return collider;
	};
	const ecs::Entity capsule = place(models[0], "Legs", scene::DeformColliderShape::Capsule);
	(void)place(models[1], "Legs", scene::DeformColliderShape::Sphere);
	(void)place(models[0], "Arms", scene::DeformColliderShape::Sphere);
	const auto found = scene::DeformCollidersOf(store, owner, core::Name("Legs"));
	REQUIRE(found.size() == 1);
	CHECK(found[0].Entity == capsule);
	CHECK(Distance(found[0].Frame.Position, Vector3(0, 10, 0)) < 1e-6f);
	CHECK(scene::DeformCollidersOf(store, owner, core::Name()).empty());

	Vector3 normal;
	scene::DeformCollider row = found[0].Row;
	// 0.25 inside the capsule's side, 0.5 outside its top cap.
	CHECK(scene::DeformColliderDepth(row, found[0].Frame, Vector3(0.75f, 10.5f, 0), normal) == Approx(0.25f));
	CHECK(normal.X == Approx(1.0f));
	CHECK(scene::DeformColliderDepth(row, found[0].Frame, Vector3(0, 12.5f, 0), normal) == Approx(-0.5f));
	row.Shape = scene::DeformColliderShape::Box;
	CHECK(scene::DeformColliderDepth(row, found[0].Frame, Vector3(0.9f, 10, 0), normal) == Approx(0.1f));
	CHECK(normal.X == Approx(1.0f));
	row.Shape = scene::DeformColliderShape::Plane;
	CHECK(scene::DeformColliderDepth(row, found[0].Frame, Vector3(4, 9, 0), normal) == Approx(1.0f));
	CHECK(normal.Y == Approx(1.0f));
}

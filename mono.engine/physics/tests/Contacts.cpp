#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <type_traits>

TEST_SUITE_ID("engine.physics.contacts")
// A manifold names two entities, and the ordering it promises is the entity
// id's.
TEST_DEPENDS("engine.ecs.store")

using engine::core::Vector3;
using engine::physics::ContactEvent;
using engine::physics::ContactManifold;
using engine::physics::ContactPoint;

// These cases pin the properties the narrow phase and the solver are written
// against. They were here before either existed, because discovering one of
// them wrong afterwards is a rewrite of both rather than an edit to one; they
// stay because the two now have a producer that has to keep them true.

TEST_CASE(
	"a manifold holds several points, starts empty and stays trivially copyable", "[physics][contacts]"
) {
	// A single-point manifold cannot hold a resting box still. One point is one
	// constraint, so a box on a floor pivots about it and rocks, and the
	// rocking never damps because every tick is a fresh single constraint.
	STATIC_REQUIRE(ContactManifold::MAXIMUM_POINTS >= 4);

	// The lists are cleared and refilled every tick, and a manifold that grew a
	// vector of points would allocate per contact per tick. A fixed array is
	// what makes "cleared, not freed" true of the manifold list.
	STATIC_REQUIRE(std::is_trivially_copyable_v<ContactPoint>);
	STATIC_REQUIRE(std::is_trivially_copyable_v<ContactManifold>);
	STATIC_REQUIRE(std::is_trivially_copyable_v<ContactEvent>);

	// The default has to be "no contact", not "one contact at the origin with
	// no depth". A solver handed the second pushes two bodies apart along a
	// zero normal, which is a NaN a long way from here.
	const ContactManifold manifold;
	CHECK(manifold.PointCount == 0);
	CHECK_FALSE(manifold.Trigger);
	CHECK(manifold.Normal == Vector3::Zero);
	CHECK(manifold.A == engine::ecs::NULL_ENTITY);
	CHECK(manifold.B == engine::ecs::NULL_ENTITY);
}

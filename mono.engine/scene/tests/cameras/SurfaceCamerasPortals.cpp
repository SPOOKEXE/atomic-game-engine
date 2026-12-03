// Portal cameras and crossings: where a portal camera stands, bodies and
// cameras carried through a hole, and panes that stop solving contacts.

#include "SurfaceCamerasFixture.hpp"

#include <engine/scene/SurfaceAppearance.hpp>

TEST_SUITE_ID("engine.scene.surfacecamerasportals")
TEST_DEPENDS("engine.scene.surfacecameras")

TEST_CASE("a portal stands at the far pane and looks out of it", "[scene][surfacecameras]") {
	// **Worked through by hand, not read off the run**, for the reason the
	// mirror placement case gives: a number taken from what the code printed
	// would agree with the code about a mistake they were both making.
	//
	// Pane A is at the origin with a half extent of 0.2 along Z and its `Front`
	// face, so that face is at `z = -0.2` with an outward normal of `-Z`. The eye
	// is at `z = 20`, which is the pane's **back** side.
	//
	// Pane B is a hundred units along X, unrotated and the same size, so its
	// `Front` face is at `(100, 0, -0.2)` with an outward normal of `-Z` too.
	//
	// **The numbers below moved once, and the old ones were the bug.** This case
	// used to build its expectation from a source frame that *flipped with the
	// viewer's side* - "`facing` is -1, so the source looks along `+Z`" - which
	// is two maps for one pane and is exactly what `SeamMapping` stopped doing at
	// v0.15, because two maps that are not each other's inverse send a body that
	// walks in the back of a hole to where one that walked in the front goes.
	// `AimSurfaceCameras` was left composing the old one, and a **cross-world**
	// pane is the only thing still drawn from it - so the immersive scene, which
	// spawns you behind its pane, got a camera forty studs from where a body
	// crossing lands and showed the half of the far room with nothing in it.
	//
	// So: the map is `destination · half-turn · source⁻¹` with `source` built
	// from **the pane's own normal**. It carries A's back hemisphere to B's
	// front, so an eye 20.2 behind A's face lands 20.2 in front of B's - at
	// `(100, 0, -20.4)` - and turns to look back through B along `+Z`.
	//
	// **Which is the half a traveller arrives in, and that is the check that
	// matters.** Looking through A from behind it is looking into A's *front*
	// hemisphere, and A's front is identified with B's *back*. A body that walks
	// through ends in B's back. The picture and the crossing therefore agree,
	// which is the whole property, and the assertion below states it against
	// `SeamMapping` rather than against a hand-worked coordinate.
	Mirror mirror;

	const Entity far =
		mirror.World.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Far");
	mirror.World.Set<Transform>(far, Transform{CFrame(Vector3{100.0f, 0.0f, 0.0f})});
	mirror.World.Set<Bounds>(far, Bounds{Vector3{8.0f, 4.5f, 0.2f}});

	mirror.World.Set<engine::scene::Portal>(mirror.Reflection, engine::scene::Portal{far});

	REQUIRE(AimSurfaceCameras(mirror.World) == 1);

	const Vector3 placed = mirror.Placed();
	CHECK_THAT(placed.X, Catch::Matchers::WithinAbs(100.0f, TOLERANCE));
	CHECK_THAT(placed.Y, Catch::Matchers::WithinAbs(0.0f, TOLERANCE));
	CHECK_THAT(placed.Z, Catch::Matchers::WithinAbs(-20.4f, TOLERANCE));

	// **Where the seam's own map says, and not a second derivation of it.** This
	// is the assertion the old numbers could not make: one statement of what a
	// hole does, checked against the pass that draws the picture.
	std::vector<engine::scene::PortalSeam> seams;
	REQUIRE(engine::scene::GatherPortalSeams(mirror.World, seams) == 1);

	const Vector3 mapped =
		engine::scene::SeamMapping(seams[0]).Point(mirror.World.Get<Transform>(mirror.Eye)->Frame.Position);
	CHECK_THAT(placed.X, Catch::Matchers::WithinAbs(mapped.X, 1e-2f));
	CHECK_THAT(placed.Z, Catch::Matchers::WithinAbs(mapped.Z, 1e-2f));

	// **Looking back through the far pane, not away from it.** The camera lands
	// on the far side of B from the room it has to show, so it has to turn round
	// to see through the hole. Pointing it the other way gives a portal that
	// works and leads somewhere wrong.
	const CFrame &frame = mirror.World.Get<Transform>(mirror.Reflection)->Frame;
	CHECK_THAT(frame.LookVector().Z, Catch::Matchers::WithinAbs(1.0f, 1e-3f));

	// And the oblique clip is at the far pane's plane, keeping the half a
	// traveller arrives in and dropping the wall B is set into. Without this the
	// hole shows the back of that wall, which is the failure the parallel-plane
	// approximation never revealed on a mirror.
	const SurfaceLens *fitted = mirror.World.Get<SurfaceLens>(mirror.Reflection);
	REQUIRE(fitted != nullptr);
	CHECK_THAT(fitted->ClipNormal.Z, Catch::Matchers::WithinAbs(1.0f, 1e-3f));

	// **The kept half-space is the one a crossing body lands in**, which is the
	// invariant rather than the coordinate: `examples/tests/Scene.cpp` states the
	// same thing about a room's middle, and this states it about the one point
	// the engine can derive for itself.
	const Vector3 landed = engine::scene::SeamMapping(seams[0]).Point(Vector3{0.0f, 0.0f, -2.0f});
	CHECK(landed.Dot(fitted->ClipNormal) >= fitted->ClipDistance);
}

TEST_CASE("a portal with no destination is a mirror", "[scene][surfacecameras]") {
	// **The fallback is a mirror rather than a blank**, so a portal whose target
	// was deleted reads as a surface that stopped working rather than as a pane
	// that vanished. Same answer for a destination never set.
	Mirror mirror;
	mirror.World.Set<engine::scene::Portal>(mirror.Reflection, engine::scene::Portal{});

	REQUIRE(AimSurfaceCameras(mirror.World) == 1);
	CHECK_THAT(mirror.Placed().Z, Catch::Matchers::WithinAbs(-20.4f, TOLERANCE));

	// A destination that existed and was destroyed takes the same path, which is
	// the case a scene actually hits.
	const Entity far =
		mirror.World.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Far");
	mirror.World.Set<Transform>(far, Transform{CFrame(Vector3{100.0f, 0.0f, 0.0f})});
	mirror.World.Set<Bounds>(far, Bounds{Vector3{8.0f, 4.5f, 0.2f}});
	mirror.World.Set<engine::scene::Portal>(mirror.Reflection, engine::scene::Portal{far});

	REQUIRE(AimSurfaceCameras(mirror.World) == 1);
	REQUIRE_THAT(mirror.Placed().X, Catch::Matchers::WithinAbs(100.0f, TOLERANCE));

	mirror.World.Destroy(far);

	REQUIRE(AimSurfaceCameras(mirror.World) == 1);
	CHECK_THAT(mirror.Placed().Z, Catch::Matchers::WithinAbs(-20.4f, TOLERANCE));
}

TEST_CASE("a portal pair need not describe one space", "[scene][surfacecameras]") {
	// **The non-Euclidean claim, as an assertion.** Nothing constrains the two
	// frames to be consistent: turning the destination turns what comes out of
	// the hole, which is how a corridor gets to bend more than the room it is in
	// allows. `docs/retired/NON-EUCLIDEAN.md` is the investigation, and this is the one
	// line of it that the engine actually had to gain.
	//
	// A destination yawed by 90° maps the eye's 20.2 units of clearance along
	// the far pane's rotated normal instead of along `+Z`, so the camera lands
	// on a different axis entirely - with no separate feature and no maths past
	// the matrix multiply.
	Mirror straight;
	Mirror turned;

	for (Mirror *mirror : {&straight, &turned}) {
		const Entity far =
			mirror->World.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Far");

		const CFrame frame =
			mirror == &turned ? CFrame(Vector3{100.0f, 0.0f, 0.0f}) * CFrame::Angles(0.0f, 1.5707963f, 0.0f)
							  : CFrame(Vector3{100.0f, 0.0f, 0.0f});

		mirror->World.Set<Transform>(far, Transform{frame});
		mirror->World.Set<Bounds>(far, Bounds{Vector3{8.0f, 4.5f, 0.2f}});
		mirror->World.Set<engine::scene::Portal>(mirror->Reflection, engine::scene::Portal{far});

		REQUIRE(AimSurfaceCameras(mirror->World) == 1);
	}

	// Square on, the clearance runs along Z. Yawed a quarter turn, it runs along
	// X - the same portal, the same eye, a different space on the other side.
	//
	// The straight number is `-20.4` and not `20` for the reason the case above
	// records at length: the map is built from the pane's own normal now, so an
	// eye behind A lands in front of B rather than behind it.
	CHECK_THAT(straight.Placed().Z, Catch::Matchers::WithinAbs(-20.4f, TOLERANCE));
	CHECK_THAT(turned.Placed().Z, Catch::Matchers::WithinAbs(0.0f, 1e-3f));
	CHECK(std::abs(turned.Placed().X - 100.0f) > 15.0f);
}

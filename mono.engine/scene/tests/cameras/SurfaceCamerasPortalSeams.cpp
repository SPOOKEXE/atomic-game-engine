// Portal seams: near planes and clips at a hole, scaled holes, landing
// clearance, which hole is crossed, and rows cut and cloned through a seam.

#include "SurfaceCamerasFixture.hpp"

TEST_SUITE_ID("engine.scene.surfacecamerasseams")
TEST_DEPENDS("engine.scene.surfacecameras")

TEST_CASE("a portal in the plane of the viewer keeps drawing", "[scene][surfacecameras]") {
	// **The band is a mirror's fix and it was being applied to holes.** Which
	// way a *reflected* camera looks depends on which side of the plane the
	// viewer is, both answers are right, and nothing joins them - so a mirror
	// blanks across `EDGE_ON_MARGIN` rather than flashing. A linked portal has
	// no such discontinuity: the frame the viewer's side flips is the frame the
	// viewer is carried through the pane, and the two cancel.
	//
	// What the band cost there is the whole of the feature. It is 0.3 metres
	// either side of the plane, which is exactly where somebody walking through
	// a hole spends the crossing - so the picture went dark on the one frame it
	// mattered.
	Mirror portal;
	const Entity far =
		portal.World.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Far");
	portal.World.Set<Transform>(far, Transform{CFrame(Vector3{100.0f, 0.0f, 0.0f})});
	portal.World.Set<Bounds>(far, Bounds{Vector3{8.0f, 4.5f, 0.2f}});
	portal.World.Set<engine::scene::Portal>(portal.Reflection, engine::scene::Portal{far});

	// In the plane of the pane's front face, which is `z = -0.2`.
	portal.World.GetMutable<Transform>(portal.Eye)->Frame = CFrame(Vector3{0.0f, 0.0f, -0.2f});

	REQUIRE(AimSurfaceCameras(portal.World) == 1);

	// **And it is a real frustum, not a bounded one.** The floors that keep the
	// matrix finite at the plane - `MINIMUM_DEPTH` and `FIT_MINIMUM_SPAN` -
	// were already there for the mirror case just outside the band, and they
	// are what carries a portal across it.
	const SurfaceLens *lens = portal.World.Get<SurfaceLens>(portal.Reflection);
	REQUIRE(lens != nullptr);
	CHECK(std::isfinite(lens->Left));
	CHECK(std::isfinite(lens->Right));
	CHECK(lens->Right > lens->Left);
	CHECK(lens->Top > lens->Bottom);

	// The pane keeps its slot, which is the half a viewer actually sees: a
	// camera placed perfectly into a texture nothing samples looks exactly like
	// a portal that does not work.
	const Visual *pane = portal.World.Get<Visual>(portal.Pane);
	REQUIRE(pane != nullptr);
	CHECK(pane->Surface >= 0);

	// **And the same geometry without the link still blanks**, so this is an
	// exemption for holes rather than the band being deleted.
	portal.World.Remove<engine::scene::Portal>(portal.Reflection);
	CHECK(AimSurfaceCameras(portal.World) == 0);
}

TEST_CASE("a portal's camera moves smoothly up to its own plane", "[scene][surfacecameras]") {
	// **What the band was standing in for, asserted instead of assumed.** A
	// flash is a discontinuity, so the thing to check is not that the camera is
	// in some particular place but that it never *jumps* - and the interesting
	// stretch is the last third of a metre, which used to draw nothing at all.
	Mirror portal;
	const Entity far =
		portal.World.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Far");
	portal.World.Set<Transform>(far, Transform{CFrame(Vector3{100.0f, 0.0f, 0.0f})});
	portal.World.Set<Bounds>(far, Bounds{Vector3{8.0f, 4.5f, 0.2f}});
	portal.World.Set<engine::scene::Portal>(portal.Reflection, engine::scene::Portal{far});

	// Walking at the pane along -Z in centimetre steps, from well outside the
	// old band to within a millimetre of the glass.
	Vector3 previous;
	bool first = true;

	for (int step = 60; step >= 1; step--) {
		const float z = -0.2f + static_cast<float>(step) * 0.01f;
		portal.World.GetMutable<Transform>(portal.Eye)->Frame = CFrame(Vector3{0.0f, 0.0f, z});

		REQUIRE(AimSurfaceCameras(portal.World) == 1);

		const Vector3 placed = portal.Placed();
		if (!first) {
			// **A centimetre of eye is a centimetre of camera**, because the map
			// is a rigid one for a matched pair. A flip would move it by twice
			// its distance from the pane, which at this range is metres.
			CHECK((placed - previous).Magnitude() < 0.05f);
		}

		previous = placed;
		first = false;
	}
}

TEST_CASE("portal crossing preserves full seam paths after scene edits", "[scene][surfacecameras]") {
	Mirror mirror;
	auto &world = mirror.World;
	const Entity far = world.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Far");
	world.Set<Transform>(far, Transform{CFrame(Vector3{100.0f, 0.0f, 0.0f})});
	world.Set<Bounds>(far, Bounds{Vector3{16.0f, 9.0f, 0.2f}});
	world.Set<engine::scene::Portal>(mirror.Reflection, engine::scene::Portal{far});

	const Vector3 from{0.0f, 0.0f, 1.0f};
	const Vector3 to{0.0f, 0.0f, -1.0f};
	const auto checkCrossing = [&] {
		std::vector<engine::scene::PortalSeam> seams;
		REQUIRE(engine::scene::GatherPortalSeams(world, seams) == 1);
		engine::scene::PortalHop expected;
		size_t index = 0;
		REQUIRE(engine::scene::NearestPortalCrossing(seams, from, to, false, expected, index));
		engine::scene::PortalHop actual;
		REQUIRE(engine::scene::PortalCrossing(world, from, to, actual));
		CHECK(actual.Pane == expected.Pane);
		CHECK(actual.Far == expected.Far);
		CHECK(actual.Share == expected.Share);
		CHECK(actual.Through.Point(from) == expected.Through.Point(from));
		CHECK(actual.Through.Rotate(to - from) == expected.Through.Rotate(to - from));
		CHECK(actual.Through.Scale == expected.Through.Scale);
	};
	checkCrossing();

	const Entity parent =
		world.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "RenamedParent");
	REQUIRE(world.SetParent(mirror.Pane, parent));
	REQUIRE(world.SetInstanceName(mirror.Pane, "RenamedPane"));
	REQUIRE(world.SetInstanceName(far, "RenamedFar"));
	checkCrossing();
	std::vector<engine::scene::PortalSeam> seams;
	REQUIRE(engine::scene::GatherPortalSeams(world, seams) == 1);
	CHECK(seams[0].PanePath == "RenamedParent.RenamedPane");
	CHECK(seams[0].FarPath == "RenamedFar");
}

TEST_CASE("a repeated crossing query sees every edit to the seams it reuses", "[scene][surfacecameras]") {
	// `PortalCrossing` reuses its gathered seams between calls. Each input the
	// seams are built from is edited in turn, and the next call must answer
	// from the edited world rather than the remembered one.
	Mirror mirror;
	auto &world = mirror.World;
	const Entity far = world.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Far");
	world.Set<Transform>(far, Transform{CFrame(Vector3{100.0f, 0.0f, 0.0f})});
	world.Set<Bounds>(far, Bounds{Vector3{16.0f, 9.0f, 0.2f}});
	world.Set<engine::scene::Portal>(mirror.Reflection, engine::scene::Portal{far});

	const Vector3 from{0.0f, 0.0f, 1.0f};
	const Vector3 to{0.0f, 0.0f, -1.0f};
	engine::scene::PortalHop hop;
	REQUIRE(engine::scene::PortalCrossing(world, from, to, hop));
	CHECK(hop.Through.Point(to).X == Catch::Approx(100.0f).margin(1.0f));
	REQUIRE(engine::scene::PortalCrossing(world, from, to, hop));

	// The far pane moves: the remembered destination is stale.
	world.Set<Transform>(far, Transform{CFrame(Vector3{-50.0f, 0.0f, 0.0f})});
	REQUIRE(engine::scene::PortalCrossing(world, from, to, hop));
	CHECK(hop.Through.Point(to).X == Catch::Approx(-50.0f).margin(1.0f));

	// The near pane moves out of the segment's way.
	world.Set<Transform>(mirror.Pane, Transform{CFrame(Vector3{0.0f, 40.0f, 0.0f})});
	CHECK_FALSE(engine::scene::PortalCrossing(world, from, to, hop));
	world.Set<Transform>(mirror.Pane, Transform{CFrame{}});
	REQUIRE(engine::scene::PortalCrossing(world, from, to, hop));

	// The pane shrinks below the point the segment passes through.
	world.Set<Bounds>(mirror.Pane, Bounds{Vector3{0.0f, 0.0f, 0.2f}});
	CHECK_FALSE(engine::scene::PortalCrossing(world, from, to, hop));
	world.Set<Bounds>(mirror.Pane, Bounds{Vector3{16.0f, 9.0f, 0.2f}});
	REQUIRE(engine::scene::PortalCrossing(world, from, to, hop));

	// The link is removed, then the destination is destroyed.
	world.Remove<engine::scene::Portal>(mirror.Reflection);
	CHECK_FALSE(engine::scene::PortalCrossing(world, from, to, hop));
	world.Set<engine::scene::Portal>(mirror.Reflection, engine::scene::Portal{far});
	REQUIRE(engine::scene::PortalCrossing(world, from, to, hop));
	world.DestroyInstance(far);
	CHECK_FALSE(engine::scene::PortalCrossing(world, from, to, hop));
}

TEST_CASE("a matched pair of panes changes nothing about what crosses", "[scene][surfacecameras]") {
	// **The regression guard for every world already built.** The scale is
	// derived from two measurements rather than authored, so the ordinary pair
	// has to come out at exactly one - not nearly one - or every portal in the
	// repository quietly starts resizing whatever walks through it.
	Mirror mirror;
	const Entity far =
		mirror.World.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Far");
	mirror.World.Set<Transform>(far, Transform{CFrame(Vector3{100.0f, 0.0f, 0.0f})});
	mirror.World.Set<Bounds>(far, Bounds{Vector3{8.0f, 4.5f, 0.2f}});
	mirror.World.Set<engine::scene::Portal>(mirror.Reflection, engine::scene::Portal{far});

	std::vector<engine::scene::PortalSeam> seams;
	REQUIRE(engine::scene::GatherPortalSeams(mirror.World, seams) == 1);
	CHECK(seams[0].Scale == 1.0f);

	// And a mirror, which has no destination to be measured against at all.
	Mirror plain;
	REQUIRE(AimSurfaceCameras(plain.World) == 1);
	CHECK(plain.World.Get<SurfaceLens>(plain.Reflection)->MappingScale == 1.0f);
}

TEST_CASE("the near plane and the clip follow the eye into a hole", "[scene][surfacecameras]") {
	// **What makes the last hand's width of an approach seamless.** A near plane
	// is a floor on how close geometry may be drawn, so walking up to a pane with
	// an authored one slices it open and the wall beside the doorway disappears -
	// on the one frame the whole feature is judged. CodeParade's demo drives the
	// near plane down from the nearest hole's distance and pulls the oblique clip
	// back by the same measure; these are those two numbers.
	constexpr float FAR_AWAY = std::numeric_limits<float>::infinity();

	// **The rectangle and not its plane.** An eye level with a doorway but well
	// to the side of it is standing in a wall, and a plane says zero for both -
	// which would spend the depth range on nothing.
	const Vector3 centre{0.0f, 0.0f, -0.2f};
	const Vector3 first{8.0f, 0.0f, 0.0f};
	const Vector3 second{0.0f, 4.5f, 0.0f};
	CHECK_THAT(
		engine::scene::RectangleDistance(centre, first, second, Vector3{0.0f, 0.0f, 4.8f}),
		Catch::Matchers::WithinAbs(5.0f, TOLERANCE)
	);
	CHECK_THAT(
		engine::scene::RectangleDistance(centre, first, second, Vector3{40.0f, 0.0f, -0.2f}),
		Catch::Matchers::WithinAbs(32.0f, TOLERANCE)
	);

	// The same, asked of a world rather than of four vectors.
	Mirror mirror;
	const Entity far =
		mirror.World.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Far");
	mirror.World.Set<Transform>(far, Transform{CFrame(Vector3{100.0f, 0.0f, 0.0f})});
	mirror.World.Set<Bounds>(far, Bounds{Vector3{8.0f, 4.5f, 0.2f}});
	mirror.World.Set<engine::scene::Portal>(mirror.Reflection, engine::scene::Portal{far});

	CHECK_THAT(
		engine::scene::NearestSeamDistance(mirror.World, Vector3{0.0f, 0.0f, 4.8f}),
		Catch::Matchers::WithinAbs(5.0f, TOLERANCE)
	);

	// **The authored value survives, which is the reason this is a function and
	// not a write-back.** A world with no holes in it, and an eye well away from
	// the one hole there is, both draw with exactly what the scene asked for -
	// so the depth range is only ever spent when something needs it.
	CHECK_THAT(engine::scene::PortalNearPlane(0.1f, FAR_AWAY), Catch::Matchers::WithinAbs(0.1f, TOLERANCE));
	CHECK_THAT(engine::scene::PortalNearPlane(0.1f, 5.0f), Catch::Matchers::WithinAbs(0.1f, TOLERANCE));

	// Half the distance once half the distance is the smaller number, so the
	// pane is never inside the near plane.
	CHECK_THAT(engine::scene::PortalNearPlane(0.1f, 0.08f), Catch::Matchers::WithinAbs(0.04f, TOLERANCE));
	for (const float authored : {0.0001f, 0.001f, engine::scene::PORTAL_NEAR_MIN}) {
		for (const float distance : {0.0f, 0.00001f, 0.002f, 1.0f, FAR_AWAY}) {
			CAPTURE(authored, distance);
			const float near = engine::scene::PortalNearPlane(authored, distance);
			CHECK(near > 0.0f);
			CHECK(near <= authored);
			if (distance > 0.0f && std::isfinite(distance)) {
				engine::scene::Camera camera;
				camera.NearPlane = near;
				const auto matrices = engine::scene::ResolveCamera(CFrame{}, camera, 1.0f);
				const auto clip = matrices.ViewProjection * glm::vec4(0, 0, -distance, 1);
				CHECK(clip.z >= 0);
				CHECK(clip.z <= clip.w);
			}
		}
	}

	// And a floor, because an eye pressed against the glass would otherwise ask
	// for a near plane of zero and get a projection of infinities.
	CHECK_THAT(
		engine::scene::PortalNearPlane(0.1f, 0.0f),
		Catch::Matchers::WithinAbs(engine::scene::PORTAL_NEAR_MIN, TOLERANCE)
	);

	// The clip bias is the same halving, capped by the width inside which a
	// pane's construction is degenerate anyway, and nothing at all when there is
	// no hole to bias against.
	CHECK_THAT(engine::scene::PortalClipBias(FAR_AWAY), Catch::Matchers::WithinAbs(0.0f, TOLERANCE));
	CHECK_THAT(engine::scene::PortalClipBias(0.08f), Catch::Matchers::WithinAbs(0.04f, TOLERANCE));
	CHECK_THAT(engine::scene::PortalClipBias(50.0f), Catch::Matchers::WithinAbs(0.3f, TOLERANCE));
}

TEST_CASE("a hole's pane samples the image its own camera drew", "[scene][surfacecameras]") {
	// **The last thing between a correct camera and a correct picture.** A pane
	// does not read its texture by UV: `opaque.frag` projects the fragment's
	// world position through `SurfaceViewProjection · SurfaceMapping` and tests
	// the result against the `0..1` rectangle, falling through to the plainly-lit
	// pane outside it. So a camera standing in exactly the right place still
	// shows nothing if that product does not land the *source* pane inside the
	// image - and what that looks like is a pane drawing its own material, flat,
	// which reads as "the other world does not render" rather than as a matrix.
	//
	// The three matrices come from one place and must therefore agree: the fit
	// and the oblique clip are built against the *mapped* rectangle, and the
	// mapping carries the source pane onto exactly that rectangle. This case is
	// the assertion that they do, stated where a suite can reach it - the
	// renderer needs a device and this arithmetic does not.
	//
	// The geometry is `examples/CrossWorldSeam.luau`'s, which is the scene the
	// cross-world report was captured from: a ten by eight pane at the origin,
	// its stand-in destination a little behind it, and the eye on the pane's
	// **back** side where a player spawns.
	Mirror mirror(NormalId::Front, CFrame(Vector3{0.0f, 4.0f, 0.0f}));
	mirror.World.Set<Bounds>(mirror.Pane, Bounds{Vector3{5.0f, 4.0f, 0.2f}});
	mirror.World.Set<Transform>(mirror.Eye, Transform{CFrame(Vector3{0.0f, 5.0f, 16.0f})});

	const Entity beyond =
		mirror.World.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Part")), "Beyond");
	mirror.World.Set<Transform>(beyond, Transform{CFrame(Vector3{0.0f, 4.0f, -0.6f})});
	mirror.World.Set<Bounds>(beyond, Bounds{Vector3{5.0f, 4.0f, 0.2f}});
	mirror.World.Set<engine::scene::Portal>(mirror.Reflection, engine::scene::Portal{beyond});

	REQUIRE(AimSurfaceCameras(mirror.World) == 1);

	const CFrame &frame = mirror.World.Get<Transform>(mirror.Reflection)->Frame;
	const SurfaceLens *lens = mirror.World.Get<SurfaceLens>(mirror.Reflection);
	REQUIRE(lens != nullptr);

	// Exactly what `render::Renderer` composes for the pane: the camera's own
	// matrices, then the map the pane reads the image back through.
	const glm::mat4 sampling =
		engine::scene::ResolveSurfaceCamera(frame, engine::scene::SurfaceProjection(*lens, frame))
			.ViewProjection *
		engine::scene::SurfaceMapping(*lens);

	// The source pane's own face, which is what the fragment shader projects:
	// `Front` puts it at `z = -0.2`, five wide and four tall about `y = 4`.
	const auto lands = [&sampling](float x, float y) {
		const glm::vec4 clip = sampling * glm::vec4{x, y, -0.2f, 1.0f};

		// Behind the camera is the loudest way to miss: `w` turns negative and
		// the divide flips the coordinate to the other side of the image.
		if (!(clip.w > 0.0f)) {
			return false;
		}

		const float u = (clip.x / clip.w) * 0.5f + 0.5f;
		const float v = 0.5f - (clip.y / clip.w) * 0.5f;
		return u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f;
	};

	CHECK(lands(-5.0f, 0.0f));
	CHECK(lands(5.0f, 0.0f));
	CHECK(lands(-5.0f, 8.0f));
	CHECK(lands(5.0f, 8.0f));
	CHECK(lands(0.0f, 4.0f));
}

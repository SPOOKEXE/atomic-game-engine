// The presentation layers are retained and invalidated independently.

#include <engine/render/presentation/PresentationDamage.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.render.presentation-damage")

using engine::render::ParticleLayerVisibility;
using engine::render::PresentationCacheApplicability;
using engine::render::PresentationCacheLayer;
using engine::render::PresentationDamage;
using engine::render::PresentationDamageTracker;
using engine::render::PresentationSignatures;

namespace {
	PresentationSignatures Settled() {
		return {
			.Scene = {.Objects = 11, .Particles = 12, .Environment = 13, .Portals = 14},
			.GameInterface = 22,
			.HostInterface = 33,
			.Viewport = 44,
		};
	}
}

// Each case commits the settled packet, changes one signature and inspects.
TEST_CASE(
	"the tracker damages each retained layer from its own signature", "[render][presentation][damage]"
) {
	PresentationDamageTracker first;
	const PresentationDamage initial = first.Inspect(Settled());
	CHECK(initial.Scene);
	CHECK(initial.GameInterface);
	CHECK(initial.HostInterface);
	CHECK(initial.Viewport);
	CHECK(initial.SceneImage());
	CHECK(initial.Any());

	const auto inspect = [](auto change) {
		PresentationDamageTracker tracker;
		tracker.Commit(Settled());
		PresentationSignatures changed = Settled();
		change(changed);
		return tracker.Inspect(changed);
	};
	const PresentationDamage unchanged = inspect([](PresentationSignatures &) {});
	CHECK_FALSE(unchanged.Scene);
	CHECK_FALSE(unchanged.GameInterface);
	CHECK_FALSE(unchanged.HostInterface);
	CHECK_FALSE(unchanged.Viewport);
	CHECK_FALSE(unchanged.SceneImage());
	CHECK_FALSE(unchanged.Any());

	// Scene pixels invalidate only the scene image.
	const PresentationDamage objects =
		inspect([](PresentationSignatures &changed) { changed.Scene.Objects++; });
	CHECK(objects.Scene);
	CHECK(objects.Objects);
	CHECK_FALSE(objects.Particles);
	CHECK_FALSE(objects.Environment);
	CHECK_FALSE(objects.Portals);
	CHECK_FALSE(objects.GameInterface);
	CHECK_FALSE(objects.HostInterface);
	CHECK_FALSE(objects.Viewport);
	CHECK(objects.SceneImage());

	// Scene source causes stay separate before their image cascades.
	const PresentationDamage environment =
		inspect([](PresentationSignatures &changed) { changed.Scene.Environment++; });
	CHECK(environment.Scene);
	CHECK_FALSE(environment.Objects);
	CHECK_FALSE(environment.Particles);
	CHECK(environment.Environment);
	CHECK_FALSE(environment.Portals);

	// Game UI has a signature separate from its scene, and still redraws the game image.
	const PresentationDamage game = inspect([](PresentationSignatures &changed) { changed.GameInterface++; });
	CHECK_FALSE(game.Scene);
	CHECK(game.GameInterface);
	CHECK_FALSE(game.HostInterface);
	CHECK_FALSE(game.Viewport);
	CHECK(game.SceneImage());

	// Host UI does not invalidate the game image.
	const PresentationDamage host = inspect([](PresentationSignatures &changed) { changed.HostInterface++; });
	CHECK_FALSE(host.Scene);
	CHECK_FALSE(host.GameInterface);
	CHECK(host.HostInterface);
	CHECK_FALSE(host.Viewport);
	CHECK_FALSE(host.SceneImage());

	// Resizing a viewport rebuilds every layer that uses its geometry.
	const PresentationDamage viewport = inspect([](PresentationSignatures &changed) { changed.Viewport++; });
	CHECK(viewport.Scene);
	CHECK(viewport.GameInterface);
	CHECK(viewport.HostInterface);
	CHECK(viewport.Viewport);
}

TEST_CASE(
	"damage stays until committed, and a committed named camera packet damages the restored one",
	"[render][presentation][damage]"
) {
	PresentationDamageTracker tracker;
	tracker.Commit(Settled());
	PresentationSignatures changed = Settled();
	changed.Scene.Objects++;
	// A failed presentation inspects without committing and must not consume it.
	CHECK(tracker.Inspect(changed).Scene);
	CHECK(tracker.Inspect(changed).Scene);
	tracker.Commit(changed);
	CHECK_FALSE(tracker.Inspect(changed).Any());

	PresentationSignatures normal = Settled();
	PresentationSignatures named = normal;
	named.Scene.Objects++;
	named.Scene.Portals++;
	named.GameInterface++;
	tracker.Commit(normal);
	CHECK(tracker.Inspect(named).Scene);
	tracker.Commit(named);
	const PresentationDamage restored = tracker.Inspect(normal);
	CHECK(restored.Scene);
	CHECK(restored.Objects);
	CHECK(restored.Portals);
	CHECK(restored.GameInterface);
}

TEST_CASE(
	"cache accounting cascades each write through the layers composed from it",
	"[render][presentation][cache]"
) {
	using engine::render::PresentationCacheActivity;
	const auto record = [](PresentationDamage damage, bool studio, bool surfacePlan = false) {
		PresentationDamageTracker tracker;
		tracker.Commit(Settled());
		tracker.CacheProfile().Record(damage, studio, surfacePlan);
		const auto activities = tracker.CacheProfile().Activities();
		return std::vector<engine::render::PresentationCacheActivity>(activities.begin(), activities.end());
	};
	const auto wrote = [](const auto &activities, PresentationCacheLayer layer) {
		return activities[static_cast<size_t>(layer)].Wrote();
	};

	// A steady frame then a game UI write.
	PresentationDamageTracker tracker;
	tracker.Commit(Settled());
	PresentationDamage damage = tracker.Inspect(Settled());
	tracker.CacheProfile().Record(damage, true);
	damage.GameInterface = true;
	tracker.CacheProfile().Record(damage, true);
	const auto activities = tracker.CacheProfile().Activities();
	const auto row = [&](PresentationCacheLayer layer) -> const PresentationCacheActivity & {
		return activities[static_cast<size_t>(layer)];
	};
	CHECK(row(PresentationCacheLayer::Objects).Hits == 2);
	CHECK(row(PresentationCacheLayer::Objects).Writes == 0);
	CHECK(row(PresentationCacheLayer::SceneImage).Hits == 2);
	CHECK(row(PresentationCacheLayer::GameInterface).Hits == 1);
	CHECK(row(PresentationCacheLayer::GameInterface).Writes == 1);
	CHECK(row(PresentationCacheLayer::ViewportGeometry).Hits == 2);
	CHECK(row(PresentationCacheLayer::ViewportOverlay).Hits == 2);
	CHECK(row(PresentationCacheLayer::GameComposition).Writes == 1);
	CHECK(row(PresentationCacheLayer::StudioComposition).Writes == 1);
	CHECK(row(PresentationCacheLayer::FinalImage).Writes == 1);

	// Viewport causes stay visible.
	const auto viewport = record(PresentationDamage{.Viewport = true, .Overlay = true}, true);
	CHECK(wrote(viewport, PresentationCacheLayer::ViewportGeometry));
	CHECK(wrote(viewport, PresentationCacheLayer::ViewportOverlay));
	CHECK(wrote(viewport, PresentationCacheLayer::GameComposition));
	CHECK(wrote(viewport, PresentationCacheLayer::FinalImage));

	// A client has no Studio composition.
	const auto client = record(PresentationDamage{.HostInterface = true}, false);
	CHECK_FALSE(wrote(client, PresentationCacheLayer::FinalImage));
	CHECK_FALSE(wrote(client, PresentationCacheLayer::StudioComposition));

	// Portal input writes cascade to the scene image.
	const auto portals = record(PresentationDamage{.Scene = true, .Portals = true}, true);
	CHECK(wrote(portals, PresentationCacheLayer::PortalInputs));
	CHECK(wrote(portals, PresentationCacheLayer::SceneImage));
	CHECK(wrote(portals, PresentationCacheLayer::FinalImage));

	// A surface capture plan write cascades through the presentation, and an
	// unchanged plan is a hit.
	PresentationDamageTracker planned;
	planned.Commit(Settled());
	planned.CacheProfile().Record(PresentationDamage{}, true, true);
	const auto plan = planned.CacheProfile().Activities();
	CHECK(wrote(plan, PresentationCacheLayer::SurfaceCapturePlan));
	CHECK(wrote(plan, PresentationCacheLayer::SceneImage));
	CHECK(wrote(plan, PresentationCacheLayer::GameComposition));
	CHECK(wrote(plan, PresentationCacheLayer::StudioComposition));
	CHECK(wrote(plan, PresentationCacheLayer::FinalImage));
	planned.CacheProfile().Record(PresentationDamage{}, true, false);
	CHECK(
		plan[static_cast<size_t>(PresentationCacheLayer::SurfaceCapturePlan)].Last ==
		PresentationCacheActivity::Decision::Hit
	);
}

TEST_CASE(
	"absent layers are reported as not applicable rather than cache hits", "[render][presentation][cache]"
) {
	const auto check = [](PresentationCacheApplicability applicable,
						  std::initializer_list<PresentationCacheLayer> absent,
						  PresentationCacheLayer present) {
		PresentationDamageTracker tracker;
		for (size_t frame = 0; frame < 128; frame++)
			tracker.CacheProfile().Record(PresentationDamage{}, true, false, applicable);
		const auto activities = tracker.CacheProfile().Activities();
		for (const PresentationCacheLayer layer : absent) {
			CAPTURE(static_cast<size_t>(layer));
			const auto &activity = activities[static_cast<size_t>(layer)];
			CHECK(activity.Hits == 0);
			CHECK(activity.Writes == 0);
			CHECK(activity.Last == engine::render::PresentationCacheActivity::Decision::NotApplicable);
		}
		CHECK(activities[static_cast<size_t>(present)].Hits == 128);
	};
	PresentationCacheApplicability noPortals;
	noPortals.Portals = false;
	check(noPortals, {PresentationCacheLayer::PortalInputs}, PresentationCacheLayer::SceneImage);

	PresentationCacheApplicability noSources;
	noSources.Objects = false;
	noSources.Particles = false;
	noSources.Environment = false;
	noSources.Portals = false;
	noSources.GameInterface = false;
	noSources.HostInterface = false;
	check(
		noSources,
		{
			PresentationCacheLayer::Objects,
			PresentationCacheLayer::Particles,
			PresentationCacheLayer::Environment,
			PresentationCacheLayer::PortalInputs,
			PresentationCacheLayer::GameInterface,
			PresentationCacheLayer::HostInterface,
		},
		PresentationCacheLayer::FinalImage
	);
}

TEST_CASE("steady Studio presentation writes no retained layer", "[render][presentation][cache]") {
	PresentationDamageTracker tracker;
	tracker.Commit(Settled());

	for (size_t opportunity = 0; opportunity < 41'247; opportunity++) {
		tracker.CacheProfile().Record(tracker.Inspect(Settled()), true);
	}

	auto activities = tracker.CacheProfile().Activities();
	for (const engine::render::PresentationCacheActivity &activity : activities) {
		CHECK(activity.Writes == 0);
		CHECK(activity.Hits == 41'247);
	}

	PresentationSignatures statusChanged = Settled();
	statusChanged.HostInterface++;
	tracker.CacheProfile().Record(tracker.Inspect(statusChanged), true);
	tracker.Commit(statusChanged);

	activities = tracker.CacheProfile().Activities();
	CHECK(activities[static_cast<size_t>(PresentationCacheLayer::HostInterface)].Writes == 1);
	CHECK(activities[static_cast<size_t>(PresentationCacheLayer::StudioComposition)].Writes == 1);
	CHECK(activities[static_cast<size_t>(PresentationCacheLayer::FinalImage)].Writes == 1);
	CHECK(activities[static_cast<size_t>(PresentationCacheLayer::SceneImage)].Writes == 0);
}

TEST_CASE("an invisible resident particle layer keeps its retained image", "[render][presentation][cache]") {
	ParticleLayerVisibility visibility;
	CHECK(visibility.RequiresImage(true, false, 41));

	visibility.Commit(41, false);
	CHECK_FALSE(visibility.RequiresImage(true, false, 41));
	PresentationDamage simulationOnly;
	simulationOnly.Scene = true;
	simulationOnly.Particles = true;
	visibility.Refine(simulationOnly, true, false, false, 41);
	CHECK_FALSE(simulationOnly.Particles);
	CHECK_FALSE(simulationOnly.Scene);
	CHECK(visibility.RequiresImage(true, false, 42));
	CHECK(visibility.RequiresImage(true, true, 41));

	visibility.Commit(42, true);
	CHECK(visibility.RequiresImage(true, false, 42));
	visibility.Reset();
	CHECK(visibility.RequiresImage(true, false, 42));
}

TEST_CASE("ribbons that stand still keep the retained image", "[render][presentation][cache]") {
	ParticleLayerVisibility visibility;
	visibility.Commit(41, false);
	// What the layer's signature says, and whether the picture is made again for it.
	const auto drawn = [&](bool signedAnew, bool particles, bool ribbons, bool moving, uint64_t candidate) {
		PresentationDamage damage;
		damage.Scene = damage.Particles = signedAnew;
		visibility.Refine(damage, particles, ribbons, moving, candidate);
		CHECK(damage.Scene == damage.Particles);
		return damage.Scene;
	};
	CHECK_FALSE(drawn(false, false, true, false, 41));
	// A moved eye is told by the objects' signature, and moves no ribbon that lies on a face.
	CHECK_FALSE(drawn(false, false, true, false, 42));
	CHECK(drawn(true, false, true, false, 41));
	CHECK(drawn(false, false, true, true, 41));
	// Beside particles that nobody saw, and beside some that were seen.
	CHECK_FALSE(drawn(false, true, true, false, 41));
	CHECK(drawn(true, true, true, false, 41));
	CHECK(drawn(false, true, true, false, 42));
	visibility.Commit(41, true);
	CHECK(drawn(false, true, true, false, 41));
}

TEST_CASE(
	"cache diagnostics retain exact source dirty bits and reset to unobserved",
	"[render][presentation][cache]"
) {
	engine::render::PresentationCacheProfile profile;
	CHECK_FALSE(profile.HasObservations());
	const PresentationDamage damage{
		.Scene = false,
		.GameInterface = true,
		.HostInterface = true,
		.Viewport = true,
		.Overlay = true,
		.Objects = true,
		.Particles = true,
		.Environment = true,
		.Portals = true,
	};
	profile.Record(damage, true);
	REQUIRE(profile.HasObservations());
	const PresentationDamage &recorded = profile.LastDamage();
	CHECK_FALSE(recorded.Scene);
	CHECK(recorded.GameInterface);
	CHECK(recorded.HostInterface);
	CHECK(recorded.Viewport);
	CHECK(recorded.Overlay);
	CHECK(recorded.Objects);
	CHECK(recorded.Particles);
	CHECK(recorded.Environment);
	CHECK(recorded.Portals);
	CHECK(profile.Activities()[static_cast<size_t>(PresentationCacheLayer::SceneImage)].Wrote());
	profile.Reset();
	CHECK_FALSE(profile.HasObservations());
	CHECK_FALSE(profile.LastDamage().Any());
	for (const engine::render::PresentationCacheActivity &activity : profile.Activities()) {
		CHECK(activity.Hits == 0);
		CHECK(activity.Writes == 0);
		CHECK_FALSE(activity.Wrote());
		CHECK(activity.Last == engine::render::PresentationCacheActivity::Decision::NotObserved);
	}
}

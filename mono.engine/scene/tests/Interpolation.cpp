// The two halves of "what a frame between two ticks is drawn at", and the one
// case where the answer is "do not blend at all".
//
// `SnapPortalTransit` exists because the blend is wrong across a teleport and a
// replica has no way to know one happened without being told.
// `scene::PortalTransitSeen` carries the whole argument.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.scene.interpolation")

using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::PortalTransit;
using engine::scene::PortalTransitSeen;
using engine::scene::PreviousTransform;
using engine::scene::Transform;

namespace {
	// A body somewhere, with a previous frame somewhere else - which is what a
	// replica holds on the frame a teleport arrives.
	Entity Body(Store &store, const Vector3 &was, const Vector3 &now) {
		const Entity entity = store.Create();
		store.Set(entity, Transform{CFrame(now)});
		store.Set(entity, PreviousTransform{CFrame(was)});
		return entity;
	}
}

TEST_CASE("limbs keep to their root however many ticks a frame holds", "[scene][interpolation]") {
	engine::scene::RegisterSceneComponents();
	Store store("interpolation.ticks");
	const Entity walker = Body(store, Vector3{0.0f, 3.0f, 0.0f}, Vector3{0.0f, 3.0f, 0.0f});
	const Vector3 bent{0.0f, 0.5f, 0.25f};
	const Entity shoulder = store.Create();
	store.Set(shoulder, engine::scene::Bone{});
	const Entity arm = Body(store, {}, {});
	const CFrame offset(Vector3{1.0f, -0.5f, 0.0f});
	store.Set(arm, engine::scene::CharacterLimb{.Root = walker, .Bone = shoulder, .Offset = offset});
	REQUIRE(engine::scene::PoseCharacters(store) == 1);

	const auto apart = [&](const CFrame &one, const CFrame &other) {
		return (one.Position - other.Position).Magnitude() +
			   (one.LookVector() - other.LookVector()).Magnitude() +
			   (one.UpVector() - other.UpVector()).Magnitude();
	};
	float at = 0.0f;
	CFrame posed;
	for (const int ticks : {1, 2, 0, 3, 1, 5, 2}) {
		for (int tick = 0; tick < ticks; ++tick) {
			engine::scene::CapturePreviousTransforms(store);
			posed = engine::scene::CharacterLimbFrame(store, *store.Get<engine::scene::CharacterLimb>(arm));
			at += 0.15f;
			store.Set(walker, Transform{CFrame(Vector3{at, 3.0f, 0.0f}) * CFrame::Angles(0.0f, at, 0.0f)});
		}
		// The sampler moves the bone once a frame, before the pose.
		store.GetMutable<engine::scene::Bone>(shoulder)->Transform =
			CFrame::Angles(at, 0.0f, 0.0f) * CFrame(bent);
		REQUIRE(engine::scene::PoseCharacters(store) == 1);
		INFO(ticks << " ticks, the root at " << at);
		// Both ends of the blend are a pose about the root's own two ends, the older one as it
		// was last seen.
		const CFrame rootBefore = store.Get<PreviousTransform>(walker)->Frame;
		CHECK(apart(store.Get<PreviousTransform>(arm)->Frame, rootBefore * posed) < 1e-4f);
	}

	// One whose root stands still keeps what it had, wherever that is.
	const CFrame aside(Vector3{7.0f, 7.0f, 7.0f});
	engine::scene::CapturePreviousTransforms(store);
	store.Set(arm, Transform{aside});
	engine::scene::CapturePreviousTransforms(store);
	CHECK(apart(store.Get<PreviousTransform>(arm)->Frame, aside) == 0.0f);
}

TEST_CASE("a body that has not crossed anything is left alone", "[scene][interpolation]") {
	engine::scene::RegisterSceneComponents();

	Store store("interpolation.quiet");
	const Entity walker = Body(store, Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f});

	// **No `PortalTransit` at all, which is every body in every scene that has
	// no holes in it.** The archetype filter is what makes this free rather than
	// a branch, and the count is what says so.
	CHECK(engine::scene::SnapPortalTransit(store) == 0);
	CHECK(store.Get<PreviousTransform>(walker)->Frame.Position.X == 0.0f);
}

TEST_CASE("a crossing collapses the blend onto where the body is now", "[scene][interpolation]") {
	engine::scene::RegisterSceneComponents();

	Store store("interpolation.crossed");

	// A hundred units apart, which is the shape a portal pair makes: the two
	// rooms are nowhere near each other and the body is in both across one tick.
	const Entity walker = Body(store, Vector3{0.0f, 6.0f, 0.0f}, Vector3{100.0f, 6.0f, 0.0f});
	store.Set(walker, PortalTransit{.Frame = {}, .Scale = 1.0f, .Serial = 1});

	REQUIRE(engine::scene::SnapPortalTransit(store) == 1);

	// The blend now spans nothing, so every frame until the next tick draws the
	// body in the room it arrived in rather than somewhere in the fifty units
	// between the panes.
	CHECK(store.Get<PreviousTransform>(walker)->Frame.Position.X == 100.0f);

	// **And it is taken, so a second frame is not a second snap.** The counter
	// is what makes this idempotent across however many frames a tick lasts.
	const PortalTransitSeen *seen = store.Get<PortalTransitSeen>(walker);
	REQUIRE(seen != nullptr);
	CHECK(seen->Serial == 1);
	CHECK(engine::scene::SnapPortalTransit(store) == 0);
}

TEST_CASE("a snapped character's limbs snap with it", "[scene][interpolation]") {
	engine::scene::RegisterSceneComponents();

	Store store("interpolation.limbs");
	const Entity walker = Body(store, Vector3{0.0f, 3.0f, 0.0f}, Vector3{100.0f, 3.0f, 0.0f});
	store.Set(walker, PortalTransit{.Frame = {}, .Scale = 1.0f, .Serial = 1});

	// A head still posed in the room the root left, which is what a replica
	// holds until `PoseCharacters` runs.
	const Entity head = Body(store, Vector3{0.0f, 4.5f, 0.0f}, Vector3{0.0f, 4.5f, 0.0f});
	store.Set(
		head, engine::scene::CharacterLimb{.Root = walker, .Offset = CFrame(Vector3{0.0f, 1.5f, 0.0f})}
	);

	REQUIRE(engine::scene::SnapPortalTransit(store) == 1);

	// Without this the head blends from the old room to the new one while the
	// root stands still, and the figure comes apart for the crossing frame.
	const Vector3 before = store.Get<PreviousTransform>(head)->Frame.Position;
	CHECK(before.X == 100.0f);
	CHECK(before.Y == 4.5f);
}

TEST_CASE("a second crossing snaps again", "[scene][interpolation]") {
	engine::scene::RegisterSceneComponents();

	Store store("interpolation.again");
	const Entity walker = Body(store, Vector3{0.0f, 0.0f, 0.0f}, Vector3{100.0f, 0.0f, 0.0f});
	store.Set(walker, PortalTransit{.Frame = {}, .Scale = 1.0f, .Serial = 1});
	REQUIRE(engine::scene::SnapPortalTransit(store) == 1);

	// Back the other way. **A serial rather than a flag is what makes this
	// work**: nobody had to clear anything, and a delta that never arrived
	// would leave the counters further apart rather than losing the crossing.
	store.Set(walker, Transform{CFrame(Vector3{-40.0f, 0.0f, 0.0f})});
	store.Set(walker, PortalTransit{.Frame = {}, .Scale = 1.0f, .Serial = 2});

	CHECK(engine::scene::SnapPortalTransit(store) == 1);
	CHECK(store.Get<PreviousTransform>(walker)->Frame.Position.X == -40.0f);
}

TEST_CASE("a viewer that has already seen the crossing does nothing", "[scene][interpolation]") {
	engine::scene::RegisterSceneComponents();

	Store store("interpolation.authority");

	// **This is the authority's state, and it is the case the design turns
	// on.** The crossing maps `PreviousTransform` through the throat - which
	// keeps the whole tick's motion, expressed in the destination room - and
	// then takes the counter itself. A snap here would throw that away and
	// stand the body still for the rest of the tick, which is the behaviour
	// CodeParade's `prev_pos = pos` has and the one this deliberately does not.
	const Entity walker = Body(store, Vector3{99.0f, 0.0f, 0.0f}, Vector3{100.0f, 0.0f, 0.0f});
	store.Set(walker, PortalTransit{.Frame = {}, .Scale = 1.0f, .Serial = 1});
	store.Set(walker, PortalTransitSeen{1});

	CHECK(engine::scene::SnapPortalTransit(store) == 0);
	CHECK(store.Get<PreviousTransform>(walker)->Frame.Position.X == 99.0f);
}

namespace {
	std::vector<std::pair<uint64_t, CFrame>> Previous(Store &store) {
		std::vector<std::pair<uint64_t, CFrame>> rows;
		store.Each<const PreviousTransform>([&](Entity entity, const PreviousTransform &previous) {
			rows.emplace_back(entity.Id, previous.Frame);
		});
		std::ranges::sort(rows, {}, &std::pair<uint64_t, CFrame>::first);
		return rows;
	}
}

TEST_CASE("a capture that looks only at what moved ends where a whole copy does", "[scene][interpolation]") {
	engine::scene::RegisterSceneComponents();
	Store listed("interpolation.listed"), whole("interpolation.whole");
	listed.Observe<Transform>();
	listed.Observe<PreviousTransform>();
	std::vector<Entity> rows;
	const auto both = [&](auto &&act) {
		act(listed);
		act(whole);
	};
	const auto spawn = [&](const Vector3 &at, bool body) {
		Entity made;
		both([&](Store &store) {
			made = Body(store, {}, at);
			if (body) store.Set(made, engine::scene::Motion{});
		});
		rows.push_back(made);
	};
	for (int index = 0; index < 400; ++index)
		spawn(Vector3{float(index), 0.0f, 0.0f}, index % 5 == 0);

	std::mt19937 random(7);
	for (int tick = 0; tick < 300; ++tick) {
		INFO("tick " << tick);
		both([](Store &store) { engine::scene::CapturePreviousTransforms(store); });
		const auto kept = Previous(listed);
		REQUIRE(kept.size() == rows.size());
		const auto copied = Previous(whole);
		for (size_t at = 0; at < kept.size(); ++at) {
			REQUIRE(kept[at].first == copied[at].first);
			REQUIRE(std::memcmp(&kept[at].second, &copied[at].second, sizeof(CFrame)) == 0);
		}
		// Some ticks clear the marks between the writes, and some clear them late.
		for (int act = int(random() % 6); act > 0; --act) {
			const size_t index = random() % rows.size();
			const Entity row = rows[index];
			const CFrame to(Vector3{float(random() % 100), float(tick), 0.0f});
			switch (random() % 9) {
			case 0:
				both([&](Store &store) { store.Set(row, Transform{to}); });
				break;
			case 1:
				both([&](Store &store) { store.GetMutable<Transform>(row)->Frame = to; });
				break;
			case 2:
				both([&](Store &store) { store.Set(row, PreviousTransform{to}); });
				break;
			case 3:
				both([&](Store &store) { store.Set(row, engine::scene::Motion{}); });
				break;
			case 4:
				both([&](Store &store) { store.Remove<engine::scene::Motion>(row); });
				break;
			case 5:
				both([](Store &store) { store.ClearChanges(); });
				break;
			case 6:
				spawn(to.Position, random() % 2 == 0);
				break;
			case 7:
				both([&](Store &store) { store.Destroy(row); });
				rows.erase(rows.begin() + std::ptrdiff_t(index));
				break;
			default:
				// As the solver moves bodies, which nobody counts.
				both([&](Store &store) {
					store.Each<Transform, const engine::scene::Motion>(
						[&](Entity, Transform &placed, const engine::scene::Motion &) {
							placed.Frame.Position.Y += 1.0f;
						}
					);
				});
			}
		}
		if (tick % 3 != 0) both([](Store &store) { store.ClearChanges(); });
	}

	const auto capture = [&] { engine::scene::CapturePreviousTransforms(listed); };
	for (const Entity row : rows)
		both([&](Store &store) { store.Remove<engine::scene::Motion>(row); });
	capture();
	listed.ClearChanges();
	capture();
	CHECK(engine::testing::CountWork(capture)["scene.previous.capture"].Hits == 0);
	listed.Set(rows[3], Transform{CFrame(Vector3{0.0f, -9.0f, 0.0f})});
	const auto moved = engine::testing::CountWork(capture)["scene.previous.capture"];
	CHECK(moved.Changed == 1);
	CHECK(moved.Visited <= 2);
}
